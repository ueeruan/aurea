import test from 'node:test';
import assert from 'node:assert/strict';
import { presetShareRoute, newShareId, validSharedPreset, PRESET_SHARE_ID, PRESET_SHARE_MAX_BYTES } from '../preset_share.js';
import { rotaDeContas, sha256hex } from '../contas.js';
import { d1Falso, kvFalso, pedido } from './falsos.mjs';

const preset = (extra = {}) => ({ aurea_preset: 1, kind: 'effects', name: 'Brilho neon', fps: 30,
  effects: [{ key: 'aurea.light.glow', params: [{ id: 'radius', v: [12, 0, 0, 0] }] }], ...extra });

async function fixture(envExtra = {}) {
  const env = { AUREA_DB: d1Falso(), AUREA_KV: kvFalso(), ...envExtra };
  const users = [];
  for (let i = 0; i < 2; i++) {
    const uid = crypto.randomUUID(), token = String(i + 1).repeat(43);
    env.AUREA_DB.sqlite.prepare('INSERT INTO users(id,email,password_hash,created_at) VALUES(?,?,?,?)').run(uid, `u${i}@example.com`, 'x', 1);
    env.AUREA_DB.sqlite.prepare('INSERT INTO sessions(token_hash,uid,email,created_at,expires_at) VALUES(?,?,?,?,?)')
      .run(await sha256hex(token), uid, `u${i}@example.com`, Date.now(), Date.now() + 1e9);
    users.push({ uid, token });
  }
  const call = async (path, { user = 0, method = 'GET', body, ip, raw = false } = {}) => {
    const req = pedido(path, { metodo: method, corpo: body, token: user === null ? undefined : users[user].token, ...(ip ? { ip } : {}) });
    const r = await presetShareRoute(req, env, {}, new URL(req.url));
    if (r === null) return null;
    return { status: r.status, headers: r.headers, data: raw ? await r.text() : await r.json() };
  };
  return { env, users, call };
}

test('id curto, sem caracteres ambíguos, e validação do preset', () => {
  for (let i = 0; i < 200; i++) assert.match(newShareId(), PRESET_SHARE_ID);
  assert.ok(!PRESET_SHARE_ID.test('abc0O1lIii'));
  assert.equal(validSharedPreset(null), null);
  assert.equal(validSharedPreset([preset()]), null);
  assert.equal(validSharedPreset(preset({ aurea_preset: 2 })), null);
  assert.equal(validSharedPreset(preset({ kind: 'plugin' })), null);
  assert.equal(validSharedPreset(preset({ name: '  ' + 'x'.repeat(100) })).name.length, 64);
  assert.equal(validSharedPreset(preset({ blob: 'x'.repeat(PRESET_SHARE_MAX_BYTES) })), null);
});

test('publicar exige conta; o link volta e qualquer um baixa o preset', async () => {
  const f = await fixture();
  assert.equal((await f.call('/api/presets/share', { user: null, method: 'POST', body: preset() })).status, 401);
  const r = await f.call('/api/presets/share', { method: 'POST', body: preset() });
  assert.equal(r.status, 201, JSON.stringify(r.data));
  assert.match(r.data.id, PRESET_SHARE_ID);
  assert.equal(r.data.url, `https://aurea-ai-discovery.aureaapp.workers.dev/p/${r.data.id}`);
  assert.equal(r.data.kind, 'effects');
  assert.equal(r.data.name, 'Brilho neon');
  const got = await f.call(`/api/presets/share/${r.data.id}`, { user: null });
  assert.equal(got.status, 200);
  assert.deepEqual(got.data.preset, preset());
  assert.equal(got.data.kind, 'effects');
  // Maiúsculas (digitado à mão) valem; id estranho é 404 sem tocar no banco.
  assert.equal((await f.call(`/api/presets/share/${r.data.id.toUpperCase()}`, { user: null })).status, 200);
  assert.equal((await f.call('/api/presets/share/x%2F..%2Fy', { user: null })).status, 404);
  assert.equal((await f.call('/api/presets/share/aaaaaaaaaa', { user: null })).status, 404);
  const row = f.env.AUREA_DB.sqlite.prepare('SELECT downloads FROM preset_shares WHERE id=?').get(r.data.id);
  assert.equal(row.downloads, 2);
});

test('o mesmo preset da mesma conta devolve o mesmo id; outra conta ganha outro', async () => {
  const f = await fixture();
  const a = await f.call('/api/presets/share', { method: 'POST', body: preset() });
  const again = await f.call('/api/presets/share', { method: 'POST', body: preset() });
  assert.equal(again.status, 200);
  assert.equal(again.data.id, a.data.id);
  const other = await f.call('/api/presets/share', { user: 1, method: 'POST', body: preset() });
  assert.equal(other.status, 201);
  assert.notEqual(other.data.id, a.data.id);
});

test('preset inválido, grande demais ou sem JSON é recusado', async () => {
  const f = await fixture();
  assert.equal((await f.call('/api/presets/share', { method: 'POST', body: { kind: 'effects' } })).data.error, 'invalid_preset');
  assert.equal((await f.call('/api/presets/share', { method: 'POST', body: preset({ kind: 'project' }) })).status, 400);
  const big = await f.call('/api/presets/share', { method: 'POST', body: preset({ blob: 'x'.repeat(PRESET_SHARE_MAX_BYTES + 8192) }) });
  assert.equal(big.status, 413);
  const req = new Request('https://aurea-ai-discovery.aureaapp.workers.dev/api/presets/share', { method: 'POST', body: 'oi',
    headers: { authorization: `Bearer ${f.users[0].token}`, 'content-type': 'text/plain' } });
  assert.equal((await presetShareRoute(req, f.env, {}, new URL(req.url))).status, 400);
});

test('limite por hora na publicação e por IP na leitura', async () => {
  const f = await fixture();
  for (let i = 0; i < 30; i++)
    assert.ok([200, 201].includes((await f.call('/api/presets/share', { method: 'POST', body: preset({ name: `p${i}` }) })).status));
  assert.equal((await f.call('/api/presets/share', { method: 'POST', body: preset({ name: 'mais um' }) })).status, 429);
  const id = f.env.AUREA_DB.sqlite.prepare('SELECT id FROM preset_shares LIMIT 1').get().id;
  for (let i = 0; i < 300; i++) await f.call(`/api/presets/share/${id}`, { user: null, ip: '203.0.113.9' });
  assert.equal((await f.call(`/api/presets/share/${id}`, { user: null, ip: '203.0.113.9' })).status, 429);
  assert.equal((await f.call(`/api/presets/share/${id}`, { user: null, ip: '203.0.113.10' })).status, 200);
});

test('só o dono apaga o link; depois a página e a API dizem que não existe', async () => {
  const f = await fixture();
  const { data } = await f.call('/api/presets/share', { method: 'POST', body: preset() });
  assert.equal((await f.call(`/api/presets/share/${data.id}`, { user: 1, method: 'DELETE' })).status, 403);
  assert.equal((await f.call(`/api/presets/share/${data.id}`, { user: null, method: 'DELETE' })).status, 401);
  assert.equal((await f.call(`/api/presets/share/${data.id}`, { method: 'DELETE' })).status, 200);
  assert.equal((await f.call(`/api/presets/share/${data.id}`, { user: null })).status, 404);
  assert.equal((await f.call(`/p/${data.id}`, { user: null, raw: true })).status, 404);
});

test('a página pública escapa o nome e aponta para o app', async () => {
  const f = await fixture();
  const { data } = await f.call('/api/presets/share', { method: 'POST', body: preset({ name: '<script>alert(1)</script>' }) });
  const page = await f.call(`/p/${data.id}`, { user: null, raw: true });
  assert.equal(page.status, 200);
  assert.match(page.headers.get('content-type'), /text\/html/);
  assert.match(page.headers.get('content-security-policy'), /default-src 'none'/);
  assert.ok(!page.data.includes('<script>alert'));
  assert.ok(page.data.includes('&lt;script&gt;'));
  assert.ok(page.data.includes(`aurea://preset/${data.id}`));
  assert.equal((await f.call('/p/nao-existe', { user: null, raw: true })).status, 404);
  // Rotas de fora não são desta: devolve null para o próximo módulo.
  assert.equal(await f.call('/api/community/feed', { user: null }), null);
});

test('PRESET_SHARE_BASE troca a origem do link público', async () => {
  const f = await fixture({ PRESET_SHARE_BASE: 'https://aureaeditor.com/' });
  const r = await f.call('/api/presets/share', { method: 'POST', body: preset() });
  assert.equal(r.data.url, `https://aureaeditor.com/p/${r.data.id}`);
  const g = await fixture({ PRESET_SHARE_BASE: 'javascript:alert(1)' });
  const s = await g.call('/api/presets/share', { method: 'POST', body: preset() });
  assert.ok(s.data.url.startsWith('https://aurea-ai-discovery.aureaapp.workers.dev/p/'));
});

test('excluir a conta apaga os presets compartilhados dela', async () => {
  const f = await fixture();
  await f.call('/api/presets/share', { method: 'POST', body: preset() });
  assert.equal(f.env.AUREA_DB.sqlite.prepare('SELECT COUNT(*) AS n FROM preset_shares').get().n, 1);
  const req = pedido('/api/auth/delete', { metodo: 'POST', corpo: { confirm: true }, token: f.users[0].token });
  const r = await rotaDeContas(req, f.env, {}, new URL(req.url));
  assert.equal(r.status, 200, await r.clone().text());
  assert.equal(f.env.AUREA_DB.sqlite.prepare('SELECT COUNT(*) AS n FROM preset_shares').get().n, 0);
});
