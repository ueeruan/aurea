// 1.1.5: perfil com foto, bio, banner (parado ou GIF) e até 3 posts em destaque.
import test from 'node:test';
import assert from 'node:assert/strict';
import { communityRoute } from '../community.js';
import { gifMime, GIF_LIMITS } from '../community_media.js';
import { rotaDeContas, sha256hex } from '../contas.js';
import { d1Falso, kvFalso, pedido } from './falsos.mjs';

const PNG = Buffer.from('iVBORw0KGgoAAAANSUhEUgAAAAEAAAABCAQAAAC1HAwCAAAAC0lEQVR42mNk+A8AAQUBAScY42YAAAAASUVORK5CYII=', 'base64');

/** GIF mínimo e válido: tela, paleta global de 2 cores e `frames` quadros de 1 pixel. */
function gif({ width = 600, height = 200, frames = 2, delay = 10, tail = [0x3b] } = {}) {
  const u16 = n => [n & 255, n >> 8];
  const frame = [0x21, 0xf9, 4, 0, ...u16(delay), 0, 0, 0x2c, 0, 0, 0, 0, 1, 0, 1, 0, 0, 2, 2, 0x44, 1, 0];
  return Buffer.from([...Buffer.from('GIF89a'), ...u16(width), ...u16(height), 0x80, 0, 0, 0, 0, 0, 255, 255, 255,
    ...Array(frames).fill(frame).flat(), ...tail]);
}

function bucket() {
  const files = new Map();
  return {
    files,
    async put(key, data) { files.set(key, data); return { size: data.length }; },
    async get(key) { const b = files.get(key); return b && { body: b, size: b.length }; },
    async delete(keys) { for (const k of [].concat(keys)) files.delete(k); },
  };
}

async function fixture() {
  const env = { AUREA_DB: d1Falso(), AUREA_KV: kvFalso(), COMMUNITY_FILES: bucket(), COMMUNITY_MEDIA: bucket(),
    COMMUNITY_MEDIA_URL: 'https://media.example.com' };
  const users = [];
  for (let i = 0; i < 4; i++) {
    const uid = crypto.randomUUID(), token = String(i + 1).repeat(43);
    env.AUREA_DB.sqlite.prepare('INSERT INTO users(id,email,password_hash,created_at) VALUES(?,?,?,?)').run(uid, `private${i}@example.com`, 'x', 1);
    env.AUREA_DB.sqlite.prepare('INSERT INTO sessions(token_hash,uid,email,created_at,expires_at) VALUES(?,?,?,?,?)')
      .run(await sha256hex(token), uid, 'x@example.com', Date.now(), Date.now() + 3600000);
    users.push({ uid, token });
  }
  env.AUREA_DB.sqlite.prepare("INSERT INTO account_roles(uid,role) VALUES(?,'community_admin')").run(users[0].uid);
  const call = async (path, user, method = 'GET', body) => {
    const req = pedido('/api/community' + path, { metodo: method, corpo: body, token: users[user].token });
    const r = await communityRoute(req, env, {}, new URL(req.url));
    return { status: r.status, data: await r.json() };
  };
  const send = async (user, query, bytes) => {
    const req = new Request(`https://test.local/api/community/${query}`, {
      method: 'POST', headers: { authorization: `Bearer ${users[user].token}`, 'content-length': String(bytes.length) }, body: bytes,
    });
    const r = await communityRoute(req, env, {}, new URL(req.url));
    return { status: r.status, data: await r.json() };
  };
  const banner = (user, bytes, name = 'banner.gif') => send(user, `media?kind=image&purpose=banner&name=${name}`, bytes);
  const open = async path => {
    const req = new Request('https://test.local/api/community' + path);
    return communityRoute(req, env, {}, new URL(req.url));
  };
  const save = (user, fields = {}) => call('/me', user, 'PUT', { username: `user_${user}`, name: `User ${user}`, bio: 'Bio', ...fields });
  return { env, users, call, send, banner, open, save };
}

test('gif check walks every block and enforces size, duration, frames and a clean end', () => {
  assert.equal(gifMime(gif()), 'image/gif');
  assert.equal(gifMime(gif({ tail: [0x3b, 0, 0] })), 'image/gif');
  assert.equal(gifMime(gif({ tail: [] })), null, 'truncated');
  assert.equal(gifMime(gif().subarray(0, 40)), null, 'cut inside a frame');
  assert.equal(gifMime(gif({ tail: [0x3b, ...Buffer.from('<script>')] })), null, 'polyglot');
  assert.equal(gifMime(gif({ frames: 0 })), null);
  assert.equal(gifMime(gif({ width: GIF_LIMITS.side + 1 })), null);
  assert.equal(gifMime(gif({ width: 1280, height: 1280 })), null, 'too many pixels');
  assert.equal(gifMime(gif({ frames: 15, delay: 100 })), 'image/gif');
  assert.equal(gifMime(gif({ frames: 16, delay: 100 })), null, 'longer than 15 s');
  assert.equal(gifMime(gif({ frames: 301, delay: 2 })), null);
  assert.equal(gifMime(PNG), null);
});

test('banner: upload before the first username, publish, replace and remove; old apps never touch it', async () => {
  const { env, users, call, send, banner, open, save } = await fixture();
  const files = env.COMMUNITY_MEDIA.files;
  const upload = await banner(1, gif());
  assert.equal(upload.status, 201);
  const id = upload.data.id, key = `community/media/${id}.gif`;
  assert.deepEqual([...files.keys()], [key]);
  assert.equal((await open('/media/' + id)).status, 404, 'not public before it is the banner of a profile');
  assert.equal((await save(2, { banner: id })).data.error, 'invalid_banner');
  const saved = await save(1, { banner: id });
  assert.deepEqual(saved.data.profile.banner, { id, kind: 'image', name: 'banner.gif', bytes: gif().length, animated: true });
  const redirect = await open('/media/' + id);
  assert.equal(redirect.status, 302);
  assert.equal(redirect.headers.get('location'), `https://media.example.com/${key}`);
  assert.equal((await call('/posts', 1, 'POST', { body: '', media: id })).status, 400, 'a banner is not a post attachment');
  await call('/media/' + id, 1, 'DELETE');
  assert.ok(files.has(key), 'the banner in use is not deleted as an abandoned upload');
  // O app antigo salva o perfil sem o campo: o banner fica.
  assert.equal((await save(1)).data.profile.banner.id, id);
  const seen = (await call('/profiles/' + users[1].uid, 2)).data;
  assert.equal(seen.profile.banner.id, id);
  assert.equal(JSON.stringify(seen).includes('@'), false, 'no e-mail in the public profile');
  assert.equal('highlights' in seen, false, 'only when asked');

  const still = await banner(1, PNG, 'banner.png');
  assert.equal((await save(1, { banner: still.data.id })).data.profile.banner.animated, false);
  assert.deepEqual([...files.keys()], [`community/media/${still.data.id}.png`], 'the replaced file is gone');
  assert.equal((await save(1, { banner: null })).data.profile.banner, null);
  assert.equal(files.size, 0);

  assert.equal((await banner(1, Buffer.from('GIF89a<html>not a gif at all</html>'))).status, 400);
  assert.equal((await banner(1, Buffer.concat([PNG, Buffer.alloc(3 * 1024 * 1024)]), 'big.png')).status, 413);
  assert.equal((await banner(1, Buffer.alloc(GIF_LIMITS.bytes + 1))).status, 413);
  assert.equal((await send(1, 'media?kind=video&purpose=banner&name=a.mp4', Buffer.alloc(64))).status, 400);
  assert.equal((await send(1, 'media?kind=image&name=post.gif', gif())).status, 400, 'posts still refuse GIF');
  assert.equal(files.size, 0);
});

test('photo: removing or replacing it deletes the file and a stale device keeps the current one', async () => {
  const { env, users, send, save, open } = await fixture();
  const photo = async user => (await send(user, 'assets?kind=avatar&name=a.png', PNG)).data.id;
  const first = await photo(1);
  await save(1, { avatar: first });
  assert.equal((await open('/assets/' + first)).status, 200);
  const second = await photo(1);
  assert.equal((await save(1, { avatar: second })).data.profile.avatar, second);
  assert.deepEqual([...env.COMMUNITY_FILES.files.keys()], [second]);
  assert.equal((await save(1, { avatar: first })).data.profile.avatar, second);
  assert.equal((await save(2, { avatar: second })).status, 400, 'photo of another account');
  assert.equal((await save(1, { avatar: 7 })).status, 400);
  assert.equal((await save(1, { avatar: null })).data.profile.avatar, null);
  assert.equal(env.COMMUNITY_FILES.files.size, 0);
  assert.equal(env.AUREA_DB.sqlite.prepare('SELECT COUNT(*) n FROM community_assets WHERE uid=?').get(users[1].uid).n, 0);
});

test('highlights: up to three own posts; deleted, reported and blocked ones leave the row', async () => {
  const { users, call, save } = await fixture();
  for (const user of [0, 1, 2, 3]) await save(user);
  const ids = [];
  for (let i = 0; i < 4; i++) ids.push((await call('/posts', 1, 'POST', { body: `Post ${i}` })).data.id);
  const row = async viewer => (await call(`/profiles/${users[1].uid}?highlights=1`, viewer)).data.highlights.map(p => p.id).sort();
  assert.equal((await call(`/posts/${ids[0]}/highlight`, 2, 'PUT')).status, 403);
  assert.equal((await call(`/posts/${crypto.randomUUID()}/highlight`, 1, 'PUT')).status, 404);
  for (const id of [ids[0], ids[0], ids[1], ids[2]]) {
    assert.deepEqual((await call(`/posts/${id}/highlight`, 1, 'PUT')).data, { highlighted: true });
  }
  const full = await call(`/posts/${ids[3]}/highlight`, 1, 'PUT');
  assert.equal(full.status, 409);
  assert.equal(full.data.error, 'highlight_limit');
  assert.equal((await call(`/posts/${ids[2]}/highlight`, 1, 'PUT')).status, 200, 'repeating with a full row is fine');
  assert.deepEqual(await row(2), ids.slice(0, 3).sort());
  assert.deepEqual((await call('/me?highlights=1', 1)).data.highlights.map(p => p.id).sort(), ids.slice(0, 3).sort());
  // Só o dono recebe a marca no feed (o menu "Tirar do destaque").
  assert.equal((await call('/posts', 1)).data.items.filter(p => p.highlighted).length, 3);
  assert.equal((await call('/posts', 2)).data.items.some(p => 'highlighted' in p), false);

  await call(`/posts/${ids[0]}`, 1, 'DELETE');
  assert.deepEqual(await row(2), ids.slice(1, 3).sort());
  for (const user of [0, 2, 3]) await call('/reports', user, 'POST', { kind: 'post', id: ids[1], reason: 'spam' });
  assert.deepEqual(await row(2), [ids[2]]);
  await call(`/reports/post/${ids[1]}`, 0, 'PUT', { status: 'removed' });
  assert.deepEqual(await row(1), [ids[2]]);
  await call(`/profiles/${users[1].uid}/block`, 2, 'PUT');
  assert.deepEqual(await row(2), []);
  assert.deepEqual((await call(`/posts/${ids[2]}/highlight`, 1, 'DELETE')).data, { highlighted: false });
  assert.deepEqual(await row(3), []);
});

test('profile moderation: reports hide photo, bio and banner, removal erases them, blocks hide the banner', async () => {
  const { env, users, call, send, banner, open, save } = await fixture();
  for (const user of [0, 2, 3]) await save(user);
  const image = (await banner(1, gif())).data.id, avatar = (await send(1, 'assets?kind=avatar&name=a.png', PNG)).data.id;
  await save(1, { banner: image, avatar });
  const path = '/profiles/' + users[1].uid;
  const view = async viewer => (await call(path, viewer)).data.profile;
  await call(path + '/block', 2, 'PUT');
  assert.equal((await view(2)).banner, null);
  await call(path + '/block', 2, 'DELETE');
  await call(`/profiles/${users[2].uid}/block`, 1, 'PUT');
  assert.equal((await view(2)).banner, null, 'blocked by the owner');
  await call(`/profiles/${users[2].uid}/block`, 1, 'DELETE');
  assert.equal((await view(2)).banner.id, image);

  for (const user of [0, 2, 3]) await call('/reports', user, 'POST', { kind: 'user', id: users[1].uid, reason: 'nudity' });
  const hidden = await view(2);
  assert.deepEqual([hidden.banner, hidden.avatar, hidden.bio, hidden.username], [null, null, '', 'user_1']);
  assert.equal((await view(1)).banner.id, image, 'the owner still sees the profile');
  assert.equal((await open('/media/' + image)).status, 404);
  assert.equal((await open('/assets/' + avatar)).status, 404);
  await call(`/reports/user/${users[1].uid}`, 0, 'PUT', { status: 'dismissed' });
  assert.equal((await view(2)).avatar, avatar);
  await call(`/reports/user/${users[1].uid}`, 0, 'PUT', { status: 'removed' });
  const erased = await view(1);
  assert.deepEqual([erased.banner, erased.avatar, erased.bio, erased.name], [null, null, '', 'User 1']);
  assert.equal(env.COMMUNITY_MEDIA.files.size + env.COMMUNITY_FILES.files.size, 0);
});

test('deleting the account removes photo, banner, post media and highlights from both buckets', async () => {
  const { env, users, call, send, banner, save } = await fixture();
  await save(1);
  const image = (await banner(1, gif())).data.id, avatar = (await send(1, 'assets?kind=avatar&name=a.png', PNG)).data.id;
  await save(1, { banner: image, avatar });
  const media = (await send(1, 'media?kind=image&name=post.png', PNG)).data.id;
  const post = (await call('/posts', 1, 'POST', { body: '', media })).data.id;
  await call(`/posts/${post}/highlight`, 1, 'PUT');
  const req = pedido('/api/auth/delete', { metodo: 'POST', corpo: { confirm: true }, token: users[1].token });
  assert.equal((await rotaDeContas(req, env, {}, new URL(req.url))).status, 200);
  assert.equal(env.COMMUNITY_MEDIA.files.size + env.COMMUNITY_FILES.files.size, 0);
  for (const table of ['community_profiles', 'community_media', 'community_highlights', 'community_posts']) {
    assert.equal(env.AUREA_DB.sqlite.prepare(`SELECT COUNT(*) n FROM ${table} WHERE uid=?`).get(users[1].uid).n, 0, table);
  }
});

test('opening a profile with highlights costs four D1 queries, each through an index', async () => {
  const { env, users, call, save } = await fixture();
  await save(1);
  const seen = [];
  const prepare = env.AUREA_DB.prepare.bind(env.AUREA_DB);
  env.AUREA_DB.prepare = sql => { seen.push(sql); return prepare(sql); };
  assert.equal((await call(`/profiles/${users[1].uid}?highlights=1`, 1)).status, 200);
  assert.equal(seen.length, 4);
  for (const sql of seen) {
    const plan = env.AUREA_DB.sqlite.prepare('EXPLAIN QUERY PLAN ' + sql).all().map(r => r.detail);
    assert.deepEqual(plan.filter(line => /^SCAN (?!CONSTANT)/.test(line)), [], sql.slice(0, 60));
  }
});
