"""Avisos que se perdem: fim de job antes do WebSocket e log do tunel sem leitor."""
import asyncio
import json
import sys

import pytest
from aiohttp import web

from aurea_ai.comfy import Comfy
from aurea_ai.tunnel import QuickTunnelCloudflare

SAIDAS = {"16": {"videos": [{"filename": "v.mp4", "subfolder": "", "type": "output"}]}}


@pytest.mark.parametrize("queda", [False, True])
async def test_job_que_terminou_sem_o_websocket_ver_nao_espera_o_tempo_maximo(queda):
    """Resultado em cache termina antes de o WS abrir; com `queda`, o WS fecha limpo no meio."""
    pronto = {"p": {"status": {"status_str": "success"}, "outputs": SAIDAS}}
    historico = {} if queda else pronto
    conexoes = 0

    async def ws(req):
        nonlocal conexoes, historico
        conexoes += 1
        s = web.WebSocketResponse()
        await s.prepare(req)
        if queda and conexoes == 1:
            await s.send_str(json.dumps({"type": "executing", "data": {"node": "11", "prompt_id": "p"}}))
            historico = pronto
        else:
            await s.receive()   # o aviso de fim ja passou: nada mais chega
        await s.close()
        return s

    async def hist(_):
        return web.json_response(historico)

    app = web.Application()
    app.add_routes([web.get("/ws", ws), web.get("/history/p", hist)])
    runner = web.AppRunner(app, shutdown_timeout=0.1)
    await runner.setup()
    site = web.TCPSite(runner, "127.0.0.1", 0)
    await site.start()
    comfy = Comfy(f"http://127.0.0.1:{site._server.sockets[0].getsockname()[1]}")
    try:
        saidas = await asyncio.wait_for(comfy.acompanhar("p", lambda *_: None, lambda: False, 60), 5)
        assert saidas == SAIDAS
    finally:
        await comfy.fechar()
        await runner.cleanup()


async def test_tunel_continua_lendo_o_log_depois_do_endereco(tmp_path, monkeypatch):
    """Com o pipe cheio o cloudflared para em `write` e o tunel morre no meio da sessao."""
    marca = tmp_path / "escreveu"
    codigo = ("import pathlib, sys, time\n"
              "print('https://abc-def.trycloudflare.com', flush=True)\n"
              "[print('x' * 200, flush=True) for _ in range(5000)]\n"
              f"pathlib.Path({str(marca)!r}).write_text('ok')\n"
              "time.sleep(30)\n")
    original = asyncio.create_subprocess_exec
    monkeypatch.setattr(QuickTunnelCloudflare, "disponivel", staticmethod(lambda binario="": True))
    monkeypatch.setattr(asyncio, "create_subprocess_exec",
                        lambda *_, **k: original(sys.executable, "-c", codigo, **k))
    tunel = QuickTunnelCloudflare()
    try:
        assert await tunel.abrir(1) == "https://abc-def.trycloudflare.com"
        for _ in range(100):
            if marca.exists():
                break
            await asyncio.sleep(0.1)
        assert marca.exists()
    finally:
        await tunel.fechar()
