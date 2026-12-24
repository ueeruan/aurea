// Corpo sem Content-Length: o teto vale do mesmo jeito, sem ler tudo.
import test from "node:test";
import assert from "node:assert/strict";
import { lerBytes } from "../contas.js";

function fluxo(blocos) {
  let lidos = 0;
  const body = new ReadableStream({ pull(c) { if (lidos >= blocos) return c.close(); lidos++; c.enqueue(new Uint8Array(1024)); } }, { highWaterMark: 0 });
  return { req: new Request("https://x.dev/", { method: "POST", body, duplex: "half" }), lidos: () => lidos };
}

test("lerBytes para no limite em vez de ler o corpo inteiro", async () => {
  const f = fluxo(10_000);
  assert.equal(await lerBytes(f.req, 8192), null);
  assert.ok(f.lidos() <= 10, String(f.lidos()));
});

test("lerBytes devolve o corpo dentro do limite e vazio sem corpo", async () => {
  assert.equal((await lerBytes(fluxo(3).req, 8192)).length, 3072);
  assert.equal((await lerBytes(new Request("https://x.dev/"), 8192)).length, 0);
});
