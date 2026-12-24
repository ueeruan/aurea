// =============================================================================
//  Contas do Aurea — cadastro OBRIGATÓRIO com e-mail e senha.
//
//  Rotas (JSON; só HTTPS — o workers.dev entrega o TLS):
//    POST /api/auth/signup   {email, password} → 201 {token, email, users}
//    POST /api/auth/login    {email, password} → 200 {token, email}
//    POST /api/auth/firebase {idToken}         → 200 {token, email, created}
//                            Login com Google pelo Firebase Auth (0.4.1; firebase.js
//                            confere o token). Mesmo e-mail = mesma conta Aurea; e-mail
//                            novo cria a conta sem senha (senha só pelo Google).
//    GET  /api/auth/session  Bearer <token>    → 200 {email} | 401
//    POST /api/auth/logout   Bearer <token>    → 200 {ok}
//    POST /api/auth/delete   Bearer <token>  {confirm:true} → 200 {ok, deleted}
//                            EXCLUI a conta e os dados dela (Google Play exige
//                            exclusão dentro do app). Ver `excluirConta`.
//    GET  /api/stats/users                     → 200 {count}  (público, cache curto)
//
//  Onde mora cada coisa:
//    D1 (AUREA_DB)  users(id, email UNIQUE, password_hash, created_at, last_login_at)
//                   counters('users') — somado NA MESMA transação do INSERT, então
//                   o número de cadastrados é exato mesmo com cadastros simultâneos.
//    KV (AUREA_KV)  sess:<sha256(token)>  a sessão (TTL 30 dias). O token em si
//                   NUNCA é gravado: só o hash dele. Vazou o KV, não vazou sessão.
//                   rl:<escopo>:<sha256(id)>:<janela>  contadores de limite (TTL).
//    D1 (AUREA_DB)  entitlements(user_id, product, ...) — direitos pagos, lidos e
//                   concedidos em entitlements.js (/api/entitlements). Apagados
//                   junto com a conta em `excluirConta`.
//
//  Senha: PBKDF2-SHA256 pelo WebCrypto, sal aleatório de 16 bytes por usuário,
//  100 000 iterações (o teto do Workers). Guardada como
//  `pbkdf2_sha256$<iter>$<sal b64>$<hash b64>` — nada em texto puro, nada no log.
// =============================================================================

import { conferirTokenFirebase } from "./firebase.js";
import { mediaKeys } from "./community_media.js";

export const PBKDF2_ITERACOES = 100000;
export const SENHA_MIN = 8;
export const SENHA_MAX = 128;
export const SESSAO_TTL_S = 30 * 24 * 3600;
// 20/12/2026: a sessão vencia 30 dias depois do LOGIN, mesmo com uso diário, e a turma que entrou no
// lançamento (18/11) foi deslogada em massa (442 contas em 19/12). Agora ela se renova no uso (no máximo
// uma gravação por dia) e, vencida só pelo tempo (não revogada: logout e troca de senha gravam 0), ainda
// vale por SESSAO_FOLGA_S antes de ser recusada. Ou seja: cai só depois de ~60 dias sem abrir o app.
export const SESSAO_FOLGA_S = 30 * 24 * 3600;
export const SESSAO_RENOVA_S = 24 * 3600;
/** Teto absoluto desde o login (sessão roubada não vale para sempre), mesmo com uso. */
export const SESSAO_MAX_S = 365 * 24 * 3600;
const CORPO_MAX = 4096;

// Limites (tentativas por janela). Contam TODAS as tentativas, certas ou não.
// O de IP é folgado de propósito: rede móvel põe milhares de aparelhos atrás
// do mesmo IP (CGNAT). Quem segura a força bruta numa conta é o limite por e-mail.
export const LIMITES = {
  cadastroIp: { max: 20, janela: 3600 },
  cadastroEmail: { max: 5, janela: 3600 },
  loginIp: { max: 60, janela: 900 },
  loginEmail: { max: 8, janela: 900 },
};

const enc = (s) => new TextEncoder().encode(s);

export function json(corpo, status = 200, extra = {}) {
  return new Response(JSON.stringify(corpo), {
    status,
    headers: {
      "content-type": "application/json; charset=utf-8",
      "cache-control": "no-store",
      "x-content-type-options": "nosniff",
      "strict-transport-security": "max-age=31536000",
      "referrer-policy": "no-referrer",
      ...extra,
    },
  });
}

export function aleatorio(n) {
  const b = new Uint8Array(n);
  crypto.getRandomValues(b);
  return b;
}

export function b64(bytes) {
  let s = "";
  for (let i = 0; i < bytes.length; i += 0x8000) s += String.fromCharCode(...bytes.subarray(i, i + 0x8000));
  return btoa(s);
}

function deB64(s) {
  try {
    const bin = atob(s);
    const out = new Uint8Array(bin.length);
    for (let i = 0; i < bin.length; i++) out[i] = bin.charCodeAt(i);
    return out;
  } catch {
    return null;
  }
}

const b64url = (bytes) => b64(bytes).replace(/\+/g, "-").replace(/\//g, "_").replace(/=+$/, "");

export async function sha256hex(texto) {
  const d = new Uint8Array(await crypto.subtle.digest("SHA-256", enc(texto)));
  return Array.from(d, (n) => n.toString(16).padStart(2, "0")).join("");
}

/** Comparação em tempo constante (o tamanho do hash é fixo: 32 bytes). */
export function iguais(a, b) {
  if (!(a instanceof Uint8Array) || !(b instanceof Uint8Array) || a.length !== b.length) return false;
  let dif = 0;
  for (let i = 0; i < a.length; i++) dif |= a[i] ^ b[i];
  return dif === 0;
}

async function derivar(senha, sal, iteracoes) {
  const chave = await crypto.subtle.importKey("raw", enc(senha), "PBKDF2", false, ["deriveBits"]);
  const bits = await crypto.subtle.deriveBits({ name: "PBKDF2", hash: "SHA-256", salt: sal, iterations: iteracoes }, chave, 256);
  return new Uint8Array(bits);
}

export async function hashSenha(senha, sal = aleatorio(16), iteracoes = PBKDF2_ITERACOES) {
  const h = await derivar(senha, sal, iteracoes);
  return `pbkdf2_sha256$${iteracoes}$${b64(sal)}$${b64(h)}`;
}

export async function conferirSenha(senha, guardado) {
  const p = String(guardado ?? "").split("$");
  if (p.length !== 4 || p[0] !== "pbkdf2_sha256") return false;
  const iteracoes = Number(p[1]);
  if (!Number.isInteger(iteracoes) || iteracoes < 1 || iteracoes > PBKDF2_ITERACOES) return false;
  const sal = deB64(p[2]);
  const esperado = deB64(p[3]);
  if (!sal || !esperado || sal.length < 16 || esperado.length !== 32) return false;
  return iguais(await derivar(senha, sal, iteracoes), esperado);
}

// Hash de mentira: um e-mail sem conta gasta o MESMO tempo de PBKDF2 que uma
// senha errada. Sem isso, o tempo da resposta diria quais e-mails existem.
const HASH_FALSO = `pbkdf2_sha256$${PBKDF2_ITERACOES}$${"A".repeat(22)}==$${"A".repeat(43)}=`;

/** trim + minúsculas + formato. Devolve null quando não é um e-mail. */
export function normalizarEmail(valor) {
  if (typeof valor !== "string") return null;
  const e = valor.trim().toLowerCase();
  if (e.length < 6 || e.length > 254) return null;
  const arroba = e.indexOf("@");
  if (arroba < 1 || arroba !== e.lastIndexOf("@")) return null;
  const local = e.slice(0, arroba);
  const dominio = e.slice(arroba + 1);
  if (local.length > 64 || local.startsWith(".") || local.endsWith(".") || local.includes("..")) return null;
  if (!/^[a-z0-9.!#$%&'*+/=?^_`{|}~-]+$/.test(local)) return null;
  const rotulos = dominio.split(".");
  if (rotulos.length < 2) return null;
  for (const r of rotulos) if (!/^[a-z0-9](?:[a-z0-9-]{0,61}[a-z0-9])?$/.test(r)) return null;
  if (!/^[a-z]{2,63}$/.test(rotulos[rotulos.length - 1])) return null;
  return e;
}

/** A senha não é aparada: espaço é caractere dela. Conta pontos de código. */
export function erroDaSenha(senha) {
  if (typeof senha !== "string") return "senha_invalida";
  const n = [...senha].length;
  if (n < SENHA_MIN) return "senha_curta";
  if (n > SENHA_MAX) return "senha_longa";
  return null;
}

/** A storage failure must never silently disable brute-force protection. */
export async function dentroDoLimite(env, escopo, id, { max, janela }, agoraMs = Date.now()) {
  const bloco = Math.floor(agoraMs / 1000 / janela);
  const chave = `rl:${escopo}:${await sha256hex("aurea-rl:" + id)}:${bloco}`;
  try {
    const r = await env.AUREA_DB.prepare(
      "INSERT INTO rate_limits (key, count, expires_at) VALUES (?, 1, ?) " +
      "ON CONFLICT(key) DO UPDATE SET count = count + 1 RETURNING count")
      .bind(chave, agoraMs + janela * 2000).first();
    const count = Number(r?.count);
    if (!Number.isSafeInteger(count) || count < 1) throw new Error('invalid_limit_state');
    return count <= max;
  } catch {
    throw new Error("security_storage_unavailable");
  }
}

/** Prazo das chamadas a serviços externos (lojas, e-mail, Google): sem ele, um serviço mudo prende o pedido do app. */
export const PRAZO_EXTERNO_MS = 15_000;

/**
 * O corpo cru com teto, lido em pedaços: null = passou do limite. Vale também sem
 * Content-Length (chunked), em que `req.text()`/`arrayBuffer()` leriam até 100 MB.
 */
export async function lerBytes(req, limite) {
  const declarado = Number(req.headers.get("content-length"));
  if (Number.isFinite(declarado) && declarado > limite) return null;
  if (!req.body) return new Uint8Array(0);
  const leitor = req.body.getReader();
  const partes = [];
  let total = 0;
  try {
    for (;;) {
      const { done, value } = await leitor.read();
      if (done) break;
      total += value.length;
      if (total > limite) return null;
      partes.push(value);
    }
  } finally {
    leitor.cancel().catch(() => {});
  }
  const bytes = new Uint8Array(total);
  let o = 0;
  for (const p of partes) { bytes.set(p, o); o += p.length; }
  return bytes;
}

/** Corpo JSON com teto de tamanho, lido em pedaços (nunca um corpo gigante na memória). */
export async function lerJson(req, limite) {
  if (!(req.headers.get("content-type") ?? "").toLowerCase().startsWith("application/json")) return { erro: "content_type" };
  const bytes = await lerBytes(req, limite);
  if (!bytes) return { erro: "corpo_grande" };
  try {
    const valor = JSON.parse(new TextDecoder("utf-8", { fatal: true }).decode(bytes));
    if (!valor || typeof valor !== "object" || Array.isArray(valor)) return { erro: "json_invalido" };
    return { valor };
  } catch {
    return { erro: "json_invalido" };
  }
}

const ip = (req) => req.headers.get("cf-connecting-ip") ?? "local";

function tokenDoCabecalho(req) {
  const m = /^Bearer ([A-Za-z0-9_-]{43})$/.exec(req.headers.get("authorization") ?? "");
  return m ? m[1] : null;
}

async function criarSessao(env, usuario, checkedPasswordHash = null) {
  const token = b64url(aleatorio(32));
  const registro = { uid: usuario.id, email: usuario.email, criado: Date.now() };
  const row = [await sha256hex(token), usuario.id, usuario.email, registro.criado, registro.criado + SESSAO_TTL_S * 1000];
  if (checkedPasswordHash != null) {
    const inserted = await env.AUREA_DB.prepare(
      "INSERT INTO sessions (token_hash, uid, email, created_at, expires_at) SELECT ?, ?, ?, ?, ? " +
      "FROM users WHERE id = ? AND password_hash = ?"
    ).bind(...row, usuario.id, checkedPasswordHash).run();
    if (inserted.meta.changes !== 1) return null;
  } else {
    await env.AUREA_DB.prepare("INSERT INTO sessions (token_hash, uid, email, created_at, expires_at) VALUES (?, ?, ?, ?, ?)")
      .bind(...row).run();
  }
  return token;
}

/** A sessão do cabeçalho Authorization, ou null. Usada também pelo crash.js. */
export async function lerSessao(env, req) {
  const token = tokenDoCabecalho(req);
  if (!token) return null;
  const hash = await sha256hex(token);
  const now = Date.now();
  // Read even expired/revoked rows: they are authoritative tombstones and must
  // not fall through to an eventually-consistent legacy KV session.
  // 1.0.9: sessão e conta numa consulta só. O D1 fica longe (WEUR) e cada ida
  // e volta custava ~160 ms em todo pedido autenticado.
  const comConta = "SELECT s.uid, s.created_at, s.expires_at, u.id AS account, u.email, u.password_changed_at " +
    "FROM sessions s LEFT JOIN users u ON u.id = s.uid WHERE s.token_hash = ?";
  let d = await env.AUREA_DB.prepare(comConta).bind(hash).first();
  if (!d && env.AUREA_KV) {
    const legacy = await env.AUREA_KV.get("sess:" + hash, "json");
    if (!legacy || typeof legacy.uid !== 'string' || !Number.isSafeInteger(legacy.criado) ||
        legacy.criado > now || legacy.criado + SESSAO_TTL_S * 1000 <= now) return null;
    const account = await env.AUREA_DB.prepare("SELECT email FROM users WHERE id = ?").bind(legacy.uid).first();
    if (!account) return null;
    await env.AUREA_DB.prepare("INSERT OR IGNORE INTO sessions (token_hash,uid,email,created_at,expires_at) VALUES (?,?,?,?,?)")
      .bind(hash, legacy.uid, account.email, legacy.criado, legacy.criado + SESSAO_TTL_S * 1000).run();
    // A concurrent logout may have written a tombstone while KV was loading.
    d = await env.AUREA_DB.prepare(comConta).bind(hash).first();
  }
  // expires_at 0 = revogada (logout, troca de senha, exclusão): nunca volta.
  if (!d || !(d.expires_at > 0) || d.created_at > now || d.expires_at + SESSAO_FOLGA_S * 1000 <= now ||
      d.created_at + SESSAO_MAX_S * 1000 <= now) return null;
  if (!(d.account && d.created_at >= d.password_changed_at)) return null;
  if (d.expires_at - now < (SESSAO_TTL_S - SESSAO_RENOVA_S) * 1000) {
    // Renova só se ninguém revogou no meio (o WHERE não ressuscita um 0 gravado agora).
    await env.AUREA_DB.prepare("UPDATE sessions SET expires_at = ? WHERE token_hash = ? AND expires_at > 0")
      .bind(Math.min(now + SESSAO_TTL_S * 1000, d.created_at + SESSAO_MAX_S * 1000), hash).run()
      .catch(() => console.error("contas: renovar sessão falhou"));
  }
  return { uid: d.uid, email: d.email, hash };
}

async function contarUsuarios(env) {
  const r = await env.AUREA_DB.prepare("SELECT value FROM counters WHERE name = 'users'").first();
  return Number(r?.value ?? 0);
}

// Memo por isolate: o app pede o número a cada abertura; o D1 não precisa ver todas.
let memo = { valor: -1, ate: 0 };
export function esquecerMemo() { memo = { valor: -1, ate: 0 }; }

function localOuHttps(url) {
  return url.protocol === "https:" || url.hostname === "127.0.0.1" || url.hostname === "localhost";
}

async function cadastrar(req, env) {
  if (!(await dentroDoLimite(env, "signup-ip", ip(req), LIMITES.cadastroIp))) {
    return json({ error: "muitas_tentativas" }, 429, { "retry-after": "3600" });
  }
  const { valor, erro } = await lerJson(req, CORPO_MAX);
  if (erro) return json({ error: erro }, erro === "corpo_grande" ? 413 : 400);
  const email = normalizarEmail(valor.email);
  if (!email) return json({ error: "email_invalido" }, 400);
  const erroSenha = erroDaSenha(valor.password);
  if (erroSenha) return json({ error: erroSenha }, 400);
  if (!(await dentroDoLimite(env, "signup-email", email, LIMITES.cadastroEmail))) {
    return json({ error: "muitas_tentativas" }, 429, { "retry-after": "3600" });
  }

  const usuario = { id: crypto.randomUUID(), email };
  const hash = await hashSenha(valor.password);
  try {
    // Uma transação: o usuário e o contador entram juntos ou não entram.
    await env.AUREA_DB.batch([
      env.AUREA_DB.prepare("INSERT INTO users (id, email, password_hash, created_at) VALUES (?, ?, ?, ?)")
        .bind(usuario.id, email, hash, Date.now()),
      env.AUREA_DB.prepare("INSERT INTO counters (name, value) VALUES ('users', 1) ON CONFLICT(name) DO UPDATE SET value = value + 1"),
    ]);
  } catch (e) {
    if (/UNIQUE/i.test(String(e?.message ?? e))) return json({ error: "email_em_uso" }, 409);
    console.error("contas: cadastro falhou no D1");
    return json({ error: "contas_indisponiveis" }, 503);
  }
  esquecerMemo();
  const token = await criarSessao(env, usuario);
  const users = await contarUsuarios(env).catch(() => undefined);
  return json({ token, email, users }, 201);
}

async function entrar(req, env, ctx) {
  if (!(await dentroDoLimite(env, "login-ip", ip(req), LIMITES.loginIp))) {
    return json({ error: "muitas_tentativas" }, 429, { "retry-after": "900" });
  }
  const { valor, erro } = await lerJson(req, CORPO_MAX);
  if (erro) return json({ error: erro }, erro === "corpo_grande" ? 413 : 400);
  const email = normalizarEmail(valor.email);
  if (!email) return json({ error: "email_invalido" }, 400);
  if (typeof valor.password !== "string" || valor.password.length === 0 || [...valor.password].length > SENHA_MAX) {
    return json({ error: "credenciais_invalidas" }, 401);
  }
  if (!(await dentroDoLimite(env, "login-email", email, LIMITES.loginEmail))) {
    return json({ error: "muitas_tentativas" }, 429, { "retry-after": "900" });
  }
  let linha;
  try {
    linha = await env.AUREA_DB.prepare("SELECT id, email, password_hash FROM users WHERE email = ?").bind(email).first();
  } catch (e) {
    console.error("contas: login falhou no D1");
    return json({ error: "contas_indisponiveis" }, 503);
  }
  // Mesma mensagem e o mesmo trabalho para "não existe" e "senha errada".
  const confere = await conferirSenha(valor.password, linha?.password_hash ?? HASH_FALSO);
  if (!linha || !confere) return json({ error: "credenciais_invalidas" }, 401);

  const atualizar = env.AUREA_DB.prepare("UPDATE users SET last_login_at = ? WHERE id = ?").bind(Date.now(), linha.id).run()
    .catch(() => {});
  if (ctx?.waitUntil) ctx.waitUntil(atualizar); else await atualizar;
  const token = await criarSessao(env, { id: linha.id, email: linha.email }, linha.password_hash);
  if (!token) return json({ error: "credenciais_invalidas" }, 401);
  return json({ token, email: linha.email });
}

/**
 * 0.4.1: login com Google (Firebase Auth). O e-mail verificado do Google é a
 * chave: conta existente entra; conta nova é criada com um hash que NÃO é de
 * PBKDF2 ("firebase$…"), então o login por senha nunca confere nela.
 */
async function entrarComFirebase(req, env, ctx) {
  if (!(await dentroDoLimite(env, "login-ip", ip(req), LIMITES.loginIp))) {
    return json({ error: "muitas_tentativas" }, 429, { "retry-after": "900" });
  }
  const { valor, erro } = await lerJson(req, CORPO_MAX * 4);
  if (erro) return json({ error: erro }, erro === "corpo_grande" ? 413 : 400);
  const conferido = await conferirTokenFirebase(valor.idToken, env.FIREBASE_PROJECT_ID);
  if (conferido.erro) {
    const status = conferido.erro === "firebase_desativado" || conferido.erro === "firebase_indisponivel" ? 503 : 401;
    return json({ error: conferido.erro }, status);
  }
  const email = normalizarEmail(conferido.email);
  if (!email) return json({ error: "email_invalido" }, 400);
  let linha;
  try {
    linha = await env.AUREA_DB.prepare("SELECT id, email FROM users WHERE email = ?").bind(email).first();
  } catch (e) {
    console.error("contas: login google falhou no D1");
    return json({ error: "contas_indisponiveis" }, 503);
  }
  let created = false;
  if (!linha) {
    linha = { id: crypto.randomUUID(), email };
    try {
      await env.AUREA_DB.batch([
        env.AUREA_DB.prepare("INSERT INTO users (id, email, password_hash, created_at) VALUES (?, ?, ?, ?)")
          .bind(linha.id, email, `firebase$${await sha256hex(conferido.uid)}`, Date.now()),
        env.AUREA_DB.prepare("INSERT INTO counters (name, value) VALUES ('users', 1) ON CONFLICT(name) DO UPDATE SET value = value + 1"),
      ]);
      created = true;
      esquecerMemo();
    } catch (e) {
      // Corrida com outro aparelho criando a mesma conta: usa a que ganhou.
      linha = await env.AUREA_DB.prepare("SELECT id, email FROM users WHERE email = ?").bind(email).first().catch(() => null);
      if (!linha) return json({ error: "contas_indisponiveis" }, 503);
    }
  }
  const atualizar = env.AUREA_DB.prepare("UPDATE users SET last_login_at = ? WHERE id = ?").bind(Date.now(), linha.id).run()
    .catch(() => {});
  if (ctx?.waitUntil) ctx.waitUntil(atualizar); else await atualizar;
  const token = await criarSessao(env, { id: linha.id, email: linha.email });
  return json({ token, email: linha.email, created });
}

async function solicitarRecuperacao(req, env, ctx) {
  if (!env.RESEND_API_KEY || !env.ACCOUNT_EMAIL_FROM)
    return json({ error: "contas_indisponiveis" }, 503);
  if (!(await dentroDoLimite(env, "reset-ip", ip(req), { max: 20, janela: 900 })))
    return json({ error: "muitas_tentativas" }, 429);
  const { valor, erro } = await lerJson(req, CORPO_MAX);
  if (erro) return json({ error: erro }, 400);
  const email = normalizarEmail(valor?.email);
  if (!email) return json({ error: "email_invalido" }, 400);
  if (!(await dentroDoLimite(env, "reset-email", email, { max: 3, janela: 900 })))
    return json({ ok: true });
  const deliver = async () => {
    const user = await env.AUREA_DB.prepare("SELECT id FROM users WHERE email = ?").bind(email).first();
    if (!user) return;
    const code = b64url(aleatorio(16));
    const hash = await sha256hex(code);
    await env.AUREA_DB.prepare(
      "INSERT INTO password_resets (uid, token_hash, expires_at) VALUES (?, ?, ?) " +
      "ON CONFLICT(uid) DO UPDATE SET token_hash = excluded.token_hash, expires_at = excluded.expires_at"
    ).bind(user.id, hash, Date.now() + 15 * 60 * 1000).run();
    const response = await fetch("https://api.resend.com/emails", {
      method: "POST",
      headers: { authorization: `Bearer ${env.RESEND_API_KEY}`, "content-type": "application/json" },
      signal: AbortSignal.timeout(PRAZO_EXTERNO_MS),
      body: JSON.stringify({
        from: env.ACCOUNT_EMAIL_FROM,
        to: [email],
        subject: "Aurea · Password reset / Recuperação de senha",
        text: `Paste this code into Aurea within 15 minutes. Cole este código no Aurea em até 15 minutos.\n\n${code}\n\nIgnore this email if you did not request it. Ignore este e-mail se você não fez o pedido.`,
      }),
    }).catch(() => null);
    if (!response?.ok) {
      await env.AUREA_DB.prepare("DELETE FROM password_resets WHERE token_hash = ?").bind(hash).run();
      console.error("contas: envio de recuperação falhou");
    }
  };
  const delivery = deliver().catch(() => console.error("contas: recuperação indisponível"));
  if (ctx?.waitUntil) ctx.waitUntil(delivery); else await delivery;
  return json({ ok: true });
}

async function confirmarRecuperacao(req, env) {
  if (!(await dentroDoLimite(env, "reset-confirm-ip", ip(req), { max: 20, janela: 900 })))
    return json({ error: "muitas_tentativas" }, 429);
  const { valor, erro } = await lerJson(req, CORPO_MAX);
  if (erro) return json({ error: erro }, 400);
  const code = typeof valor?.code === "string" ? valor.code.trim() : "";
  const password = valor?.password;
  if (!/^[A-Za-z0-9_-]{22}$/.test(code)) return json({ error: "codigo_recuperacao_invalido" }, 400);
  const passwordError = erroDaSenha(password);
  if (passwordError) return json({ error: passwordError }, 400);
  const hash = await sha256hex(code);
  const db = env.AUREA_DB;
  const reset = await db.prepare("SELECT uid FROM password_resets WHERE token_hash = ? AND expires_at > ?")
    .bind(hash, Date.now()).first();
  if (!reset) return json({ error: "codigo_recuperacao_invalido" }, 400);
  const nextPassword = await hashSenha(password);
  const now = Date.now();
  const eligible = "SELECT uid FROM password_resets WHERE token_hash = ? AND expires_at > ?";
  const [updated] = await db.batch([
    db.prepare(`UPDATE users SET password_hash = ?, password_changed_at = ? WHERE id IN (${eligible})`).bind(nextPassword, now, hash, now),
    db.prepare(`UPDATE sessions SET expires_at = 0 WHERE uid IN (${eligible})`).bind(hash, now),
    db.prepare("DELETE FROM password_resets WHERE token_hash = ? AND expires_at > ?").bind(hash, now),
  ]);
  return updated.meta.changes === 1 ? json({ ok: true }) : json({ error: "codigo_recuperacao_invalido" }, 400);
}

async function sessao(req, env) {
  const s = await lerSessao(env, req);
  if (!s) return json({ error: "nao_autorizado" }, 401);
  return json({ email: s.email });
}

async function sair(req, env) {
  const s = await lerSessao(env, req);
  if (s) await apagarSessao(env, s);
  return json({ ok: true });
}

async function apagarSessao(env, s) {
  await env.AUREA_DB.prepare("UPDATE sessions SET expires_at = 0 WHERE token_hash = ?").bind(s.hash).run();
  if (env.AUREA_KV) await env.AUREA_KV.delete("sess:" + s.hash).catch(() => {});
}

// -----------------------------------------------------------------------------
//  Exclusão de conta (Google Play: "Account deletion" + App Store 5.1.1(v)).
//
//  Só com sessão válida e `{confirm: true}` no corpo (um POST acidental não
//  apaga nada). Apaga, nesta ordem:
//    1. os arquivos da comunidade no R2 (avatar, presets, projetos, mídias dos posts, banner);
//    2. numa transação do D1: verificações, curtidas, comentários (os dela e os
//       feitos nas publicações dela), publicações, seguidores, arquivos,
//       perfil, papéis, direitos pagos (entitlements), tokens do AureaMCP, TODAS as sessões,
//       relatos de problema com o e-mail da conta e, por fim, o usuário — e
//       desconta 1 do contador de cadastrados.
//  Os relatórios de crash no KV não são indexados por conta e expiram sozinhos
//  em CRASH_TTL_DAYS (30 dias). O que já foi enviado por e-mail ao dono não
//  volta — a política de privacidade precisa dizer isso.
// -----------------------------------------------------------------------------
/** Migração ainda não aplicada (tabela ausente). Qualquer outro erro do D1 é passageiro. */
const semTabela = (e) => /no such table/i.test(String(e?.message ?? e));

/** A tabela existe? Erro passageiro do D1 sobe (vira 503) em vez de passar por "não existe". */
async function existeTabela(db, nome) {
  try {
    await db.prepare(`SELECT 1 FROM ${nome} LIMIT 1`).first();
    return true;
  } catch (e) {
    if (semTabela(e)) return false;
    throw e;
  }
}

/**
 * Exclusão completa. Um erro passageiro do D1 no meio da leitura NÃO pode virar "não há
 * nada a apagar": a conta sumiria e os arquivos dela ficariam no R2 sem dono para sempre.
 * Nesse caso responde 503 com a conta intacta, e a pessoa tenta de novo.
 */
async function excluirConta(req, env) {
  const s = await lerSessao(env, req);
  if (!s) return json({ error: "nao_autorizado" }, 401);
  const { valor, erro } = await lerJson(req, CORPO_MAX);
  if (erro) return json({ error: erro }, erro === "corpo_grande" ? 413 : 400);
  if (valor.confirm !== true) return json({ error: "confirmacao_obrigatoria" }, 400);

  const db = env.AUREA_DB;
  const q = (sql, ...p) => db.prepare(sql).bind(...p);
  const ids = async (tabela) => {
    try {
      const r = await q(`SELECT id FROM ${tabela} WHERE uid = ?`, s.uid).all();
      return (r?.results ?? []).map((x) => x.id).filter((id) => typeof id === "string");
    } catch (e) {
      if (semTabela(e)) return [];
      throw e;
    }
  };
  const arquivos = [], midias = [];
  let temDireitos, temMcp, temPresetsQr;
  try {
    arquivos.push(...await ids("community_assets"));
    // Pacotes e fotos da Loja da Comunidade: as linhas caem em cascata, os arquivos não.
    arquivos.push(...await ids("community_store_files"));
    // Os vídeos do Mural vão junto (o registro cai em cascata com o perfil).
    for (const id of await ids("mural_posts")) arquivos.push(`mural/${id}/video.mp4`, `mural/${id}/thumb.jpg`);
    for (const id of await ids("community_media")) {
      arquivos.push(`community/media/${id}`);
      midias.push(...mediaKeys(id));   // posts e banner no bucket da CDN (1.0.9/1.1.5)
    }
    // Sondadas antes: um banco sem estas migrações não pode derrubar a transação principal.
    temDireitos = await existeTabela(db, "entitlements");      // 0007
    temMcp = await existeTabela(db, "mcp_tokens");             // 0010
    temPresetsQr = await existeTabela(db, "preset_shares");    // 0018
  } catch {
    console.error("contas: leitura da exclusao falhou no D1");
    return json({ error: "contas_indisponiveis" }, 503);
  }
  if (arquivos.length && env.COMMUNITY_FILES) {
    for (let i = 0; i < arquivos.length; i += 1000) {
      await env.COMMUNITY_FILES.delete(arquivos.slice(i, i + 1000));
    }
  }
  if (midias.length && env.COMMUNITY_MEDIA) {
    for (let i = 0; i < midias.length; i += 1000) await env.COMMUNITY_MEDIA.delete(midias.slice(i, i + 1000));
  }

  // Moderação (migração 0006): denúncias feitas pela conta, as contra o perfil
  // dela e os bloqueios nos dois sentidos. Banco sem a migração: nada a apagar.
  try {
    await db.batch([
      q("DELETE FROM community_reports WHERE reporter = ? OR (target_kind = 'user' AND target_id = ?)", s.uid, s.uid),
      q("DELETE FROM community_blocks WHERE blocker = ? OR blocked = ?", s.uid, s.uid),
    ]);
  } catch {
    // Tabelas de moderação ausentes.
  }

  // Direitos pagos.
  const direitos = temDireitos ? [q("DELETE FROM entitlements WHERE user_id = ?", s.uid)] : [];
  // AureaMCP: tokens dos agentes e pareamentos da conta.
  if (temMcp) direitos.push(q("DELETE FROM mcp_tokens WHERE uid = ?", s.uid), q("DELETE FROM mcp_auth_requests WHERE uid = ?", s.uid));
  // 1.1.5: presets compartilhados por QR.
  if (temPresetsQr) direitos.push(q("DELETE FROM preset_shares WHERE uid = ?", s.uid));

  const minhasPublicacoes = "SELECT id FROM community_posts WHERE uid = ?";
  const comunidade = [
    q("DELETE FROM community_verifications WHERE uid = ? OR admin = ?", s.uid, s.uid),
    q(`DELETE FROM community_likes WHERE uid = ? OR post IN (${minhasPublicacoes})`, s.uid, s.uid),
    q(`DELETE FROM community_comments WHERE uid = ? OR post IN (${minhasPublicacoes})`, s.uid, s.uid),
    // Publicação de outra pessoa que aponte para um arquivo desta conta perde o anexo.
    q("UPDATE community_posts SET asset = NULL WHERE asset IN (SELECT id FROM community_assets WHERE uid = ?)", s.uid),
    q("DELETE FROM community_posts WHERE uid = ?", s.uid),
    q("DELETE FROM community_follows WHERE follower = ? OR followed = ?", s.uid, s.uid),
    q("DELETE FROM community_assets WHERE uid = ?", s.uid),
    q("DELETE FROM community_profiles WHERE uid = ?", s.uid),
  ];
  const conta = [
    q("DELETE FROM account_roles WHERE uid = ?", s.uid),
    ...direitos,
    q("DELETE FROM sessions WHERE uid = ?", s.uid),
    // Prefixo exato, não LIKE: "_" e "%" valem num e-mail e apagariam relatos de outras contas.
    q("DELETE FROM user_reports WHERE email = ? OR substr(email, 1, ?) = ?", s.email, s.email.length + 2, `${s.email} (`),
    q("DELETE FROM users WHERE id = ?", s.uid),
    q("UPDATE counters SET value = MAX(value - 1, 0) WHERE name = 'users'"),
  ];
  try {
    await db.batch([...comunidade, ...conta]);
  } catch (e) {
    if (!semTabela(e)) {
      console.error("contas: exclusao falhou no D1");
      return json({ error: "contas_indisponiveis" }, 503);
    }
    // Sem as tabelas da comunidade/papéis (migrações antigas): só a conta.
    try {
      await db.batch([
        ...direitos,
        q("DELETE FROM sessions WHERE uid = ?", s.uid),
        q("DELETE FROM users WHERE id = ?", s.uid),
        q("UPDATE counters SET value = MAX(value - 1, 0) WHERE name = 'users'"),
      ]);
    } catch {
      console.error("contas: exclusao falhou no D1");
      return json({ error: "contas_indisponiveis" }, 503);
    }
  }
  if (env.AUREA_KV) await env.AUREA_KV.delete("sess:" + s.hash).catch(() => {});
  // O relay do AureaMCP guarda o token de push, o nome do projeto e a fila da conta.
  if (env.AUREA_MCP) {
    try { await env.AUREA_MCP.get(env.AUREA_MCP.idFromName("mcp:" + s.uid)).wipe(); }
    catch { console.error("contas: limpeza do relay falhou"); }
  }
  esquecerMemo();
  return json({ ok: true, deleted: true });
}

async function estatisticas(env) {
  const agora = Date.now();
  if (memo.valor < 0 || agora > memo.ate) {
    try {
      memo = { valor: await contarUsuarios(env), ate: agora + 30_000 };
    } catch {
      return json({ error: "contas_indisponiveis" }, 503);
    }
  }
  return json({ count: memo.valor }, 200, { "cache-control": "public, max-age=60" });
}

/** Devolve a resposta quando a rota é de contas; null para o Worker seguir. */
export async function rotaDeContas(req, env, ctx, url) {
  const rota = url.pathname.replace(/\/+$/, "");
  const conhecida = rota === "/api/stats/users" || rota.startsWith("/api/auth/");
  if (!conhecida) return null;
  if (!localOuHttps(url)) return json({ error: "https_obrigatorio" }, 403);
  if (!env.AUREA_DB) return json({ error: "contas_indisponiveis" }, 503);

  if (rota === "/api/stats/users" && (req.method === "GET" || req.method === "HEAD")) return estatisticas(env);
  if (rota === "/api/auth/signup" && req.method === "POST") return cadastrar(req, env);
  if (rota === "/api/auth/login" && req.method === "POST") return entrar(req, env, ctx);
  if (rota === "/api/auth/firebase" && req.method === "POST") return entrarComFirebase(req, env, ctx);
  if (rota === "/api/auth/password/reset" && req.method === "POST") return solicitarRecuperacao(req, env, ctx);
  if (rota === "/api/auth/password/confirm" && req.method === "POST") return confirmarRecuperacao(req, env);
  if (rota === "/api/auth/session" && req.method === "GET") return sessao(req, env);
  if (rota === "/api/auth/logout" && req.method === "POST") return sair(req, env);
  if (rota === "/api/auth/delete" && req.method === "POST") return excluirConta(req, env);
  return json({ error: "nao_encontrado" }, 404);
}
