// =============================================================================
//  Presets por QR (1.1.5): mandar um preset para alguém sem mandar o projeto.
//
//  O app publica o JSON do preset (o mesmo arquivo de "Meus presets") e recebe
//  um id curto; o QR leva o link público. Quem lê o QR (ou abre o link) no Aurea
//  baixa o preset e ele entra em "Meus presets" depois de confirmar.
//
//    POST   /api/presets/share        Bearer <sessão>, corpo = o preset → {id, url, kind, name}
//    GET    /api/presets/share/<id>   público → {id, kind, name, createdAt, preset}
//    DELETE /api/presets/share/<id>   o dono → {ok}
//    GET    /p/<id>                   página curta "abra no Aurea" (link aurea://preset/<id>)
//
//  Preset é dado puro (aurea_preset 1, um dos cinco tipos), até 256 KB: nada de
//  script nem mídia. O mesmo preset da mesma conta devolve o mesmo id. Limites:
//  30 publicações/hora e 500 links por conta; leitura limitada por IP.
//  PRESET_SHARE_BASE (opcional) = a origem do link público (ex.: https://aureaeditor.com
//  quando a rota aureaeditor.com/p/* apontar para este Worker); sem ela, a do Worker.
//  Migração: 0018_preset_shares.sql.
// =============================================================================
import { lerSessao, lerJson, json, dentroDoLimite, sha256hex } from './contas.js';

export const PRESET_SHARE_MAX_BYTES = 256 * 1024;
export const PRESET_SHARE_MAX_PER_ACCOUNT = 500;
const KINDS = new Set(['effects', 'text', 'animation', 'caption', 'curve']);
// Sem 0/o, 1/l/i: o id também é digitado à mão quando o QR não lê.
const ALPHABET = '23456789abcdefghjkmnpqrstuvwxyz';
const ID_LENGTH = 10;
export const PRESET_SHARE_ID = new RegExp(`^[${ALPHABET}]{${ID_LENGTH}}$`);
const PLAY_URL = 'https://play.google.com/store/apps/details?id=com.aurea.editor';
const APP_STORE_URL = 'https://apps.apple.com/app/id6835459251';

const problem = (error, status = 400) => json({ error }, status);
const stmt = (env, sql, ...params) => env.AUREA_DB.prepare(sql).bind(...params);
const ip = (req) => req.headers.get('cf-connecting-ip') ?? 'local';

/** Id aleatório sem viés (rejeição: só bytes < 31 × 8 = 248). */
export function newShareId() {
  let out = '';
  while (out.length < ID_LENGTH) {
    const bytes = new Uint8Array(16);
    crypto.getRandomValues(bytes);
    for (const b of bytes) {
      if (b >= 248 || out.length >= ID_LENGTH) continue;
      out += ALPHABET[b % ALPHABET.length];
    }
  }
  return out;
}

/** O preset que pode ser compartilhado, normalizado; null = recusado. */
export function validSharedPreset(value) {
  if (!value || typeof value !== 'object' || Array.isArray(value)) return null;
  if (value.aurea_preset !== 1 || !KINDS.has(value.kind)) return null;
  const name = typeof value.name === 'string' ? value.name.trim().slice(0, 64) : '';
  const text = JSON.stringify({ ...value, name });
  if (new TextEncoder().encode(text).length > PRESET_SHARE_MAX_BYTES) return null;
  return { kind: value.kind, name, text };
}

/** Origem do link público (`PRESET_SHARE_BASE` ou a do próprio Worker). */
function base(env, url) {
  const configured = typeof env.PRESET_SHARE_BASE === 'string' ? env.PRESET_SHARE_BASE.trim().replace(/\/+$/, '') : '';
  return /^https:\/\/[a-z0-9.-]+$/i.test(configured) ? configured : url.origin;
}

async function publish(req, env, url, session) {
  if (!(await dentroDoLimite(env, 'preset-share', session.uid, { max: 30, janela: 3600 }))) return problem('rate_limited', 429);
  const { valor, erro } = await lerJson(req, PRESET_SHARE_MAX_BYTES + 4096);
  if (erro) return problem(erro === 'corpo_grande' ? 'preset_too_large' : erro, erro === 'corpo_grande' ? 413 : 400);
  const preset = validSharedPreset(valor);
  if (!preset) return problem('invalid_preset');
  const hash = await sha256hex(preset.text);
  const link = (id) => `${base(env, url)}/p/${id}`;
  // Compartilhar de novo o mesmo preset devolve o mesmo id (o QR não muda).
  const known = await stmt(env, 'SELECT id FROM preset_shares WHERE uid=? AND sha256=?', session.uid, hash).first();
  if (known) return json({ id: known.id, url: link(known.id), kind: preset.kind, name: preset.name });
  const count = await stmt(env, 'SELECT COUNT(*) AS n FROM preset_shares WHERE uid=?', session.uid).first();
  if (Number(count?.n ?? 0) >= PRESET_SHARE_MAX_PER_ACCOUNT) return problem('share_quota', 429);
  for (let attempt = 0; attempt < 4; ++attempt) {
    const id = newShareId();
    try {
      await stmt(env, `INSERT INTO preset_shares(id,uid,kind,name,payload,bytes,sha256,created_at) VALUES(?,?,?,?,?,?,?,?)`,
        id, session.uid, preset.kind, preset.name, preset.text, new TextEncoder().encode(preset.text).length, hash, Date.now()).run();
      return json({ id, url: link(id), kind: preset.kind, name: preset.name }, 201);
    } catch {
      // Id repetido (raríssimo) tenta outro; o mesmo preset publicado ao mesmo tempo devolve o que entrou.
      const raced = await stmt(env, 'SELECT id FROM preset_shares WHERE uid=? AND sha256=?', session.uid, hash).first();
      if (raced) return json({ id: raced.id, url: link(raced.id), kind: preset.kind, name: preset.name });
    }
  }
  return problem('share_unavailable', 503);
}

async function fetchShare(env, ctx, id) {
  const row = await stmt(env, 'SELECT id,kind,name,payload,created_at FROM preset_shares WHERE id=?', id).first();
  if (!row) return problem('not_found', 404);
  const update = stmt(env, 'UPDATE preset_shares SET downloads=downloads+1 WHERE id=?', id).run().catch(() => {});
  if (ctx?.waitUntil) ctx.waitUntil(update); else await update;
  // O payload foi normalizado por JSON.stringify na publicação: entra como está.
  const body = `{"id":${JSON.stringify(row.id)},"kind":${JSON.stringify(row.kind)},"name":${JSON.stringify(row.name)},`
    + `"createdAt":${Number(row.created_at)},"preset":${row.payload}}`;
  return new Response(body, { headers: {
    'content-type': 'application/json; charset=utf-8',
    'cache-control': 'no-store',
    'x-content-type-options': 'nosniff',
    'strict-transport-security': 'max-age=31536000',
    'referrer-policy': 'no-referrer',
  } });
}

async function removeShare(env, session, id) {
  const row = await stmt(env, 'SELECT uid FROM preset_shares WHERE id=?', id).first();
  if (!row) return problem('not_found', 404);
  if (row.uid !== session.uid) return problem('forbidden', 403);
  await stmt(env, 'DELETE FROM preset_shares WHERE id=?', id).run();
  return json({ ok: true });
}

const escape = (text) => String(text).replace(/[&<>"']/g, (c) => ({ '&': '&amp;', '<': '&lt;', '>': '&gt;', '"': '&quot;', "'": '&#39;' })[c]);
const KIND_LABEL = {
  effects: ['Efeitos', 'Effects'], text: ['Texto', 'Text'], animation: ['Animação', 'Animation'],
  caption: ['Legenda', 'Caption'], curve: ['Curva', 'Curve'],
};

/** A página do link: o nome do preset e "Abrir no Aurea" (o app lê o mesmo id). */
function page(row, id) {
  const found = !!row;
  const [pt, en] = found ? KIND_LABEL[row.kind] ?? ['Preset', 'Preset'] : ['', ''];
  const title = found ? `${escape(row.name || 'Preset')} · Aurea` : 'Aurea';
  const html = `<!doctype html><html lang="pt-BR"><head><meta charset="utf-8">
<meta name="viewport" content="width=device-width, initial-scale=1"><meta name="robots" content="noindex">
<title>${title}</title><style>
:root{color-scheme:light dark;--fg:#1b1f24;--bg:#fff;--muted:#5b6470;--accent:#7c5cff}
@media (prefers-color-scheme:dark){:root{--fg:#e9edf2;--bg:#0f141a;--muted:#9aa4b1}}
body{margin:0;background:var(--bg);color:var(--fg);font:16px/1.5 system-ui,-apple-system,"Segoe UI",Roboto,sans-serif}
main{max-width:480px;margin:0 auto;padding:40px 16px;text-align:center}
h1{font-size:1.5rem;margin:8px 0}.muted{color:var(--muted)}
a.open{display:block;margin:24px 0 12px;padding:14px;border-radius:12px;background:var(--accent);color:#fff;font-weight:600;text-decoration:none}
nav{display:flex;gap:16px;justify-content:center;flex-wrap:wrap}nav a{color:var(--accent)}
code{font-size:1.1rem;letter-spacing:.08em}
</style></head><body><main>
${found ? `<p class="muted">Preset de ${escape(pt)} · ${escape(en)} preset</p>
<h1>${escape(row.name || 'Preset')}</h1>
<p>Abra no Aurea para guardar este preset em Meus presets.<br><span class="muted">Open it in Aurea to save this preset to My presets.</span></p>
<a class="open" href="aurea://preset/${id}">Abrir no Aurea · Open in Aurea</a>
<p class="muted">No app: Presets → Ler QR → colar o link, ou o código <code>${id}</code>.</p>`
    : `<h1>Preset não encontrado</h1><p class="muted">Preset not found. O link pode ter sido apagado por quem compartilhou.</p>`}
<p class="muted">Ainda não tem o Aurea? · Don't have Aurea yet?</p>
<nav><a href="${PLAY_URL}">Google Play</a><a href="${APP_STORE_URL}">App Store</a></nav>
</main></body></html>`;
  return new Response(html, { status: found ? 200 : 404, headers: {
    'content-type': 'text/html; charset=utf-8',
    'cache-control': 'no-store',
    'x-content-type-options': 'nosniff',
    'referrer-policy': 'no-referrer',
    'content-security-policy': "default-src 'none'; style-src 'unsafe-inline'; base-uri 'none'; form-action 'none'; frame-ancestors 'none'",
  } });
}

export async function presetShareRoute(req, env, ctx, url) {
  const path = url.pathname.replace(/\/+$/, '');
  const pageMatch = /^\/p\/([^/]+)$/.exec(path);
  if (!path.startsWith('/api/presets/share') && !pageMatch) return null;
  if (url.protocol !== 'https:' && !['localhost', '127.0.0.1'].includes(url.hostname)) return problem('https_required', 403);
  if (!env.AUREA_DB) return problem('share_unavailable', 503);
  try {
    if (pageMatch) {
      if (!['GET', 'HEAD'].includes(req.method)) return problem('not_found', 404);
      const id = pageMatch[1].toLowerCase();
      if (!PRESET_SHARE_ID.test(id)) return page(null, '');
      if (!(await dentroDoLimite(env, 'preset-page', ip(req), { max: 300, janela: 3600 }))) return problem('rate_limited', 429);
      return page(await stmt(env, 'SELECT kind,name FROM preset_shares WHERE id=?', id).first(), id);
    }
    if (path === '/api/presets/share' && req.method === 'POST') {
      const session = await lerSessao(env, req);
      if (!session) return problem('unauthorized', 401);
      return await publish(req, env, url, session);
    }
    const one = /^\/api\/presets\/share\/([^/]+)$/.exec(path);
    if (!one) return problem('not_found', 404);
    const id = one[1].toLowerCase();
    if (!PRESET_SHARE_ID.test(id)) return problem('not_found', 404);
    if (req.method === 'GET') {
      if (!(await dentroDoLimite(env, 'preset-get', ip(req), { max: 300, janela: 3600 }))) return problem('rate_limited', 429);
      return await fetchShare(env, ctx, id);
    }
    if (req.method === 'DELETE') {
      const session = await lerSessao(env, req);
      if (!session) return problem('unauthorized', 401);
      return await removeShare(env, session, id);
    }
    return problem('not_found', 404);
  } catch {
    return problem('share_unavailable', 503);
  }
}
