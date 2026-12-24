// Configuração remota assinada: GET /api/app-config e POST /api/admin/app-config.
// Roda com: node --import ./test/cf-stub.mjs --test test/*.test.mjs (em discovery/)
import { test } from "node:test";
import assert from "node:assert/strict";
import { webcrypto } from "node:crypto";

import worker from "../worker.js";
import { esquecerMemo } from "../contas.js";
import { LIMITE_ADMIN_CONFIG, MIGRACAO_BETA_ID, URL_PADRAO, montarPayload } from "../appconfig.js";
import { kvFalso, d1Falso, pedido } from "./falsos.mjs";

const SEGREDO = "segredo-do-admin-de-teste-0123456789";
const par = await webcrypto.subtle.generateKey({ name: "ECDSA", namedCurve: "P-256" }, true, ["sign", "verify"]);
const PRIVADA = Buffer.from(await webcrypto.subtle.exportKey("pkcs8", par.privateKey)).toString("base64");

function ambiente(extra = {}) {
  esquecerMemo();
  return { AUREA_KV: kvFalso(), AUREA_DB: d1Falso(), AUREA_ADMIN_SECRET: SEGREDO, AUREA_CONFIG_SIGNING_KEY: PRIVADA, ...extra };
}
const ctx = { waitUntil: (p) => p };
const chamar = async (env, caminho, opcoes) => {
  const r = await worker.fetch(pedido(caminho, opcoes), env, ctx);
  return { status: r.status, corpo: await r.json(), cabecalhos: r.headers };
};
const config = (env, plataforma = "android", versao = 2226) => chamar(env, `/api/app-config?platform=${plataforma}&version=${versao}`);
const admin = (env, corpo, token = SEGREDO, ip) => chamar(env, "/api/admin/app-config", { metodo: "POST", corpo, token, ip });

const rotaPc = async (env) => {
  const p = pedido("/api/app-config?platform=android&version=2247");
  const r = await worker.fetch(new Request(p.url, { headers: { "user-agent": "Java/21.0.12" } }), env, ctx);
  return JSON.parse((await r.json()).payload);
};

async function confere(resposta, chave = par.publicKey) {
  const assinatura = Buffer.from(resposta.signature, "base64");
  assert.equal(assinatura.length, 64, "assinatura crua r||s de 64 bytes");
  return webcrypto.subtle.verify({ name: "ECDSA", hash: "SHA-256" }, chave, assinatura, new TextEncoder().encode(resposta.payload));
}

test("migração só é assinada para o bridge ativo; loja e Beta legado mantêm suas regras", async () => {
  const env = ambiente();
  await env.AUREA_KV.put("appconfig:android", JSON.stringify({ minVersionCode: 2225, latestVersionCode: 0, hyperMode: "entitled" }));
  const notice = { "pt-BR": "Faça backup dos projetos no Beta antes de instalar o Aurea da loja." };
  const original = JSON.parse((await config(env, "android", 2237)).corpo.payload);
  const toggled = await admin(env, { platform: "android", betaMigrationEnabled: true, betaLegacyNotice: notice });
  assert.equal(toggled.status, 200);

  const ordinary = JSON.parse((await config(env, "android", 2237)).corpo.payload);
  for (const key of ["minVersionCode", "latestVersionCode", "updateUrl", "message", "hyper"]) {
    assert.deepEqual(ordinary[key], original[key]);
  }
  assert.equal(ordinary.betaMigration, undefined);
  const legacy = JSON.parse((await config(env, "android", 2220)).corpo.payload);
  assert.equal(legacy.minVersionCode, 0);
  assert.deepEqual(legacy.message, notice);
  assert.equal(legacy.betaMigration, undefined);

  const migrationQuery = `&migration=${MIGRACAO_BETA_ID}`;
  const bridge = (platform) => chamar(env, `/api/app-config?platform=${platform}&version=2237${migrationQuery}`);
  const r = await bridge("android");
  assert.ok(await confere(r.corpo));
  const payload = JSON.parse(r.corpo.payload);
  assert.deepEqual(payload.betaMigration, { id: MIGRACAO_BETA_ID, graceSeconds: 600 });
  assert.equal(payload.minVersionCode, 0);
  assert.equal(payload.message, original.message);
  assert.equal(JSON.parse((await bridge("ios")).corpo.payload).betaMigration, undefined);
  await admin(env, { platform: "ios", betaMigrationEnabled: true, betaLegacyNotice: notice });
  assert.equal(JSON.parse((await bridge("ios")).corpo.payload).betaMigration, undefined);
  const legacyIOS = JSON.parse((await config(env, "ios", 2220)).corpo.payload);
  assert.equal(legacyIOS.betaMigration, undefined);
  assert.deepEqual(legacyIOS.message, notice);
  assert.equal(JSON.parse((await config(env, "ios", 2221)).corpo.payload).message, null);
  assert.equal(JSON.parse((await config(env, "ios", 2197)).corpo.payload).message, null);
  await admin(env, { platform: "android", betaMigrationEnabled: false, betaLegacyNotice: null });
  assert.equal(JSON.parse((await bridge("android")).corpo.payload).betaMigration, undefined);
  assert.equal(JSON.parse((await config(env, "android", 2220)).corpo.payload).message, original.message);
});

test("bloqueio iOS encaminha apenas os Betas 2198–2220 para a App Store", async () => {
  const env = ambiente();
  const notice = { en: "Install the official Aurea from the App Store." };
  const original = JSON.parse((await config(env, "ios", 2221)).corpo.payload);
  const active = await admin(env, { platform: "ios", betaLegacyLock: true, betaLegacyNotice: notice });
  assert.equal(active.status, 200);
  for (const version of [2198, 2220]) {
    const response = await config(env, "ios", version);
    assert.ok(await confere(response.corpo));
    const locked = JSON.parse(response.corpo.payload);
    assert.equal(locked.minVersionCode, 2221);
    assert.match(locked.updateUrl, /^https:\/\/apps\.apple\.com\/.*\/id6835459251$/);
    assert.deepEqual(locked.message, notice);
    assert.deepEqual(locked.hyper, original.hyper);
    assert.equal(locked.betaMigration, undefined);
  }
  for (const query of ["", "&version=2197", "&version=2221", "&version=2237", "&version=2220x"]) {
    const response = await chamar(env, `/api/app-config?platform=ios${query}`);
    const unchanged = JSON.parse(response.corpo.payload);
    for (const key of ["minVersionCode", "latestVersionCode", "updateUrl", "message", "hyper"]) {
      assert.deepEqual(unchanged[key], original[key]);
    }
    assert.equal(unchanged.betaMigration, undefined);
  }
  assert.equal(JSON.parse((await config(env, "android", 2220)).corpo.payload).minVersionCode, 0);
  assert.equal((await admin(env, { platform: "android", betaLegacyLock: true })).status, 400);
  assert.equal((await admin(env, { platform: "ios", betaLegacyLock: "true" })).status, 400);
  assert.equal((await admin(env, { platform: "ios", betaLegacyLock: false })).status, 200);
  const unlocked = JSON.parse((await config(env, "ios", 2220)).corpo.payload);
  assert.equal(unlocked.minVersionCode, original.minVersionCode);
  assert.equal(unlocked.updateUrl, original.updateUrl);
  assert.deepEqual(unlocked.message, notice);
});

test("atualizacao disponivel: so as versoes da loja atras da ultima recebem o aviso", async () => {
  const env = ambiente();
  const aviso = { en: "Aviso comum" };
  const ler = async (p, v) => {
    const r = v === undefined ? await chamar(env, `/api/app-config?platform=${p}`) : await chamar(env, `/api/app-config?platform=${p}&version=${v}`);
    assert.ok(await confere(r.corpo));
    return JSON.parse(r.corpo.payload);
  };
  for (const p of ["android", "ios"]) {
    await admin(env, { platform: p, message: aviso });
    assert.deepEqual((await ler(p, 2247)).message, aviso);   // desligado: nada muda
    assert.equal((await admin(env, { platform: p, latestVersionCode: 2248, latestVersionName: "1.2.3" })).status, 200);
    for (const v of [2221, 2247]) {
      const c = await ler(p, v);
      assert.equal(c.message["pt-BR"], `Atualização disponível: Aurea 1.2.3. Atualize pela ${p === "ios" ? "App Store" : "Google Play"}.`);
      for (const idioma of ["en", "es", "hi", "id", "ru", "ar", "zh-Hans"]) assert.match(c.message[idioma], /Aurea 1\.2\.3/);
      assert.equal(c.minVersionCode, 0);   // aviso, nunca bloqueio
      assert.match(c.updateUrl, p === "ios" ? /^https:\/\/apps\.apple\.com\// : /^https:\/\/play\.google\.com\//);
    }
    for (const v of [2248, 2300, "2247x", undefined]) assert.deepEqual((await ler(p, v)).message, aviso);
  }
  const pc = await rotaPc(env);
  assert.deepEqual(pc.message, aviso);   // Aurea PC: sem aviso da Google Play
  assert.equal(pc.latestVersionCode, 0);
  assert.deepEqual((await ler("android", 2220)).message, aviso);   // Beta legado segue com o fluxo dele
  assert.equal((await admin(env, { platform: "ios", latestVersionName: "1.2.3 <b>" })).status, 400);
});

test("app-config: sem nada guardado -> padroes assinados, validade de 7 dias, no-store", async () => {
  const env = ambiente();
  const antes = Math.floor(Date.now() / 1000);
  const r = await config(env);
  assert.equal(r.status, 200);
  assert.equal(r.cabecalhos.get("cache-control"), "no-store");
  assert.ok(await confere(r.corpo));
  const p = JSON.parse(r.corpo.payload);
  assert.deepEqual(Object.keys(p), ["v", "platform", "minVersionCode", "latestVersionCode", "updateUrl", "hyper", "message",
    "issuedAt", "expiresAt"]);
  assert.equal(p.v, 1);
  assert.equal(p.platform, "android");
  assert.equal(p.minVersionCode, 0);
  assert.equal(p.hyper.mode, "free");
  assert.equal(p.message, null);
  assert.equal(p.updateUrl, URL_PADRAO.android);
  assert.ok(p.issuedAt >= antes && p.issuedAt <= antes + 5);
  assert.equal(p.expiresAt - p.issuedAt, 7 * 86400);
  const ios = JSON.parse((await config(env, "ios")).corpo.payload);
  assert.equal(ios.platform, "ios");
});

test("app-config: a assinatura cobre os bytes exatos (payload ou chave trocados nao conferem)", async () => {
  const env = ambiente();
  const r = (await config(env)).corpo;
  assert.ok(await confere(r));
  const adulterado = { ...r, payload: r.payload.replace('"free"', '"off"') };
  assert.equal(await confere(adulterado), false);
  const outra = await webcrypto.subtle.generateKey({ name: "ECDSA", namedCurve: "P-256" }, true, ["sign", "verify"]);
  assert.equal(await confere(r, outra.publicKey), false);
});

test("app-config: plataforma invalida -> 400; sem a chave de assinatura -> 503 (nunca config sem assinatura)", async () => {
  const env = ambiente();
  assert.equal((await chamar(env, "/api/app-config")).status, 400);
  assert.equal((await chamar(env, "/api/app-config?platform=windows")).status, 400);
  const semChave = ambiente({ AUREA_CONFIG_SIGNING_KEY: undefined });
  const r = await config(semChave);
  assert.equal(r.status, 503);
  assert.equal(r.corpo.signature, undefined);
  const chaveRuim = ambiente({ AUREA_CONFIG_SIGNING_KEY: "A".repeat(64) });
  assert.equal((await config(chaveRuim)).status, 503);
  assert.equal((await chamar(env, "/api/app-config?platform=android", { metodo: "POST", corpo: {} })).status, 404);
});

test("app-config: KV fora -> 503, sem assinar os padroes nem gravar por cima da config", async () => {
  const env = ambiente();
  await env.AUREA_KV.put("appconfig:android", JSON.stringify({ minVersionCode: 2225, latestVersionCode: 2230, hyperMode: "entitled" }));
  const guardado = env.AUREA_KV.mapa.get("appconfig:android").valor, ler = env.AUREA_KV.get;
  env.AUREA_KV.get = async () => { throw new Error("KV fora"); };
  assert.equal((await config(env)).status, 503);
  assert.equal((await admin(env, { platform: "android", latestVersionCode: 2240 })).status, 503);
  env.AUREA_KV.get = ler;
  assert.equal(env.AUREA_KV.mapa.get("appconfig:android").valor, guardado);
});

test("app-config admin: segredo ausente, errado ou de outro lugar -> recusado", async () => {
  assert.equal((await admin(ambiente({ AUREA_ADMIN_SECRET: undefined }), { platform: "android", minVersionCode: 1 })).status, 503);
  assert.equal((await admin(ambiente({ AUREA_ADMIN_SECRET: "curto" }), { platform: "android", minVersionCode: 1 })).status, 503);
  const env = ambiente();
  assert.equal((await admin(env, { platform: "android", minVersionCode: 1 }, "x".repeat(SEGREDO.length))).status, 401);
  assert.equal((await admin(env, { platform: "android", minVersionCode: 1 }, null)).status, 401);
  // Nada mudou.
  assert.equal(JSON.parse((await config(env)).corpo.payload).minVersionCode, 0);
});

test("app-config admin: forca atualizacao, troca o modo do Hyper e o aviso; o GET assina o novo valor", async () => {
  const env = ambiente();
  const r = await admin(env, { platform: "android", minVersionCode: 2200, updateUrl: "https://example.com/aurea.apk",
    hyperMode: "entitled", message: { "pt-BR": "Atualize o Aurea", en: "Update Aurea" }, ttlDays: 3 });
  assert.equal(r.status, 200);
  assert.equal(r.corpo.config.minVersionCode, 2200);
  assert.equal(r.corpo.config.latestVersionCode, 2200, "latest nunca abaixo do minimo");
  const c = (await config(env)).corpo;
  assert.ok(await confere(c));
  const p = JSON.parse(c.payload);
  assert.equal(p.minVersionCode, 2200);
  assert.equal(p.hyper.mode, "entitled");
  assert.equal(p.updateUrl, "https://example.com/aurea.apk");
  assert.deepEqual(p.message, { "pt-BR": "Atualize o Aurea", en: "Update Aurea" });
  assert.equal(p.expiresAt - p.issuedAt, 3 * 86400);
  // A outra plataforma não muda.
  assert.equal(JSON.parse((await config(env, "ios")).corpo.payload).minVersionCode, 0);
  // Atualização parcial preserva o resto; message null apaga o aviso.
  await admin(env, { platform: "android", hyperMode: "off", message: null });
  const q = JSON.parse((await config(env)).corpo.payload);
  assert.equal(q.minVersionCode, 2200);
  assert.equal(q.hyper.mode, "off");
  assert.equal(q.message, null);
  await admin(env, { platform: "android", hyperMode: "free", minVersionCode: 0 });
  assert.equal(JSON.parse((await config(env)).corpo.payload).hyper.mode, "free");
});

test("app-config assina avisos em chinês simplificado e aceita o alias zh-CN", async () => {
  for (const locale of ["zh-Hans", "zh-CN"]) {
    const env = ambiente();
    const message = { [locale]: "更新 Aurea", en: "Update Aurea" };
    assert.equal((await admin(env, { platform: "android", message })).status, 200);
    const response = await config(env);
    assert.ok(await confere(response.corpo));
    assert.deepEqual(JSON.parse(response.corpo.payload).message, message);
  }
});

test("app-config admin: entradas invalidas -> 400 sem gravar", async () => {
  const env = ambiente();
  const casos = [
    [{ platform: "web", minVersionCode: 1 }, "plataforma_invalida"],
    [{ platform: "android", minVersionCode: -1 }, "versao_invalida"],
    [{ platform: "android", minVersionCode: 1.5 }, "versao_invalida"],
    [{ platform: "android", latestVersionCode: "10" }, "versao_invalida"],
    [{ platform: "android", hyperMode: "pago" }, "modo_invalido"],
    [{ platform: "android", updateUrl: "http://inseguro.example.com" }, "url_invalida"],
    [{ platform: "android", updateUrl: "javascript:alert(1)" }, "url_invalida"],
    [{ platform: "android", message: { fr: "Bonjour" } }, "mensagem_invalida"],
    [{ platform: "android", message: { en: "x".repeat(501) } }, "mensagem_invalida"],
    [{ platform: "android", message: "texto" }, "mensagem_invalida"],
    [{ platform: "android", ttlDays: 0 }, "validade_invalida"],
    [{ platform: "android", ttlDays: 31 }, "validade_invalida"],
    [{ platform: "android", betaMigrationEnabled: "true" }, "migracao_beta_invalida"],
    [{ platform: "android", betaLegacyNotice: { en: 12 } }, "mensagem_invalida"],
  ];
  for (const [corpo, erro] of casos) {
    const r = await admin(env, corpo);
    assert.equal(r.status, 400, JSON.stringify(corpo));
    assert.equal(r.corpo.error, erro);
  }
  assert.equal(env.AUREA_KV.escritas, 0);
  const malformado = await chamar(env, "/api/admin/app-config", { metodo: "POST", corpo: "{nao json", token: SEGREDO });
  assert.equal(malformado.status, 400);
});

test("app-config admin: limite por IP conta todas as tentativas", async () => {
  const env = ambiente();
  for (let i = 0; i < LIMITE_ADMIN_CONFIG.max; i++) await admin(env, { platform: "android" }, "errado-" + "x".repeat(30), "203.0.113.9");
  const r = await admin(env, { platform: "android", minVersionCode: 5 }, SEGREDO, "203.0.113.9");
  assert.equal(r.status, 429);
  assert.equal((await admin(env, { platform: "android", minVersionCode: 5 }, SEGREDO, "203.0.113.10")).status, 200);
});

test("app-config: payload canonico estavel (mesmas entradas -> mesmos bytes)", () => {
  const a = montarPayload("ios", { minVersionCode: 3, hyperMode: "entitled", message: { en: "hi", "pt-BR": "oi" } }, 1000);
  const b = montarPayload("ios", { message: { "pt-BR": "oi", en: "hi" }, hyperMode: "entitled", minVersionCode: 3 }, 1000);
  assert.equal(a, b);
  assert.equal(JSON.parse(a).message["pt-BR"], "oi");
  assert.equal(Object.keys(JSON.parse(a).message)[0], "pt-BR");
});

test("app-config: betas do Android (APK direto, <= 2220) nunca recebem a atualizacao obrigatoria", async () => {
  const env = ambiente();
  await admin(env, { platform: "android", minVersionCode: 2225 });
  for (const v of [2199, 2219, 2220]) {
    const r = await config(env, "android", v);
    assert.ok(await confere(r.corpo));
    assert.equal(JSON.parse(r.corpo.payload).minVersionCode, 0, `beta ${v}`);
  }
  for (const v of [2221, 2224]) assert.equal(JSON.parse((await config(env, "android", v)).corpo.payload).minVersionCode, 2225, `play ${v}`);
  // Sem versao ou versao estranha: segue a regra normal.
  assert.equal(JSON.parse((await chamar(env, "/api/app-config?platform=android")).corpo.payload).minVersionCode, 2225);
  assert.equal(JSON.parse((await chamar(env, "/api/app-config?platform=android&version=abc")).corpo.payload).minVersionCode, 2225);
  // iOS nao tem esta excecao.
  await admin(env, { platform: "ios", minVersionCode: 2225 });
  assert.equal(JSON.parse((await config(env, "ios", 2219)).corpo.payload).minVersionCode, 2225);
});
