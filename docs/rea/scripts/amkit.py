"""Kit de medição da UI v2: gestos reprodutíveis, hierarquia de UI e gravação de tela.

Uso: python -I docs/rea/scripts/amkit.py <comando> [args]  (ou importar como módulo)

Gestos são injetados como eventos multitouch reais (protocolo B) pelo console do
emulador (`event send`), um quadro a cada `dt` ms, para que fling, pinça e arrastes
tenham tempo e velocidade controlados. Vale para o AM e para o AUREA igualmente: o kit
não toca no código de nenhum dos dois apps.
"""
from __future__ import annotations

import json
import os
import re
import struct
import subprocess
import sys
import time

ADB = os.environ.get("ADB", r"D:\Users\Ruan\AppData\Local\Android\Sdk\platform-tools\adb.exe")
SERIAL = os.environ.get("ANDROID_SERIAL", "emulator-5554")
TOUCH_DEV = os.environ.get("AMKIT_TOUCH", "/dev/input/event2")
try:
    sys.stdout.reconfigure(encoding="utf-8", errors="replace")
except Exception:
    pass

W, H = 1080, 2400
DENSITY = 420
DP = DENSITY / 160.0  # px por dp
CAPT = os.path.join(os.path.dirname(__file__), "..", "captures")

EV_SYN, EV_KEY, EV_ABS = 0, 1, 3
SYN_REPORT = 0
BTN_TOUCH = 0x14A
ABS_MT_SLOT, ABS_MT_TOUCH_MAJOR, ABS_MT_POSITION_X, ABS_MT_POSITION_Y = 0x2F, 0x30, 0x35, 0x36
ABS_MT_TRACKING_ID, ABS_MT_PRESSURE = 0x39, 0x3A


def adb(*args: str, text: bool = True, check: bool = False, timeout: float = 120):
    r = subprocess.run([ADB, "-s", SERIAL, *args], capture_output=True, timeout=timeout)
    if check and r.returncode != 0:
        raise RuntimeError(r.stderr.decode(errors="replace"))
    return r.stdout.decode("utf-8", errors="replace") if text else r.stdout


def sh(cmd: str, **kw):
    return adb("shell", cmd, **kw)


# ---------- hierarquia de UI ----------
_NODE = re.compile(r"<node [^>]*?/?>")


def _attr(n: str, k: str) -> str:
    m = re.search(r' %s="([^"]*)"' % re.escape(k), n)
    return m.group(1) if m else ""


def dump() -> list[dict]:
    sh("uiautomator dump /sdcard/amkit_ui.xml >/dev/null 2>&1")
    x = sh("cat /sdcard/amkit_ui.xml")
    out = []
    for m in _NODE.finditer(x):
        n = m.group(0)
        b = [int(v) for v in re.findall(r"\d+", _attr(n, "bounds"))]
        if len(b) != 4:
            continue
        out.append({
            "text": _attr(n, "text"), "desc": _attr(n, "content-desc"),
            "id": _attr(n, "resource-id").split("/")[-1], "cls": _attr(n, "class").split(".")[-1],
            "pkg": _attr(n, "package"),
            "clickable": _attr(n, "clickable") == "true", "long": _attr(n, "long-clickable") == "true",
            "scroll": _attr(n, "scrollable") == "true", "sel": _attr(n, "selected") == "true",
            "b": b, "w_dp": round((b[2] - b[0]) / DP, 1), "h_dp": round((b[3] - b[1]) / DP, 1),
        })
    return out


def show(nodes=None, only_labeled: bool = False):
    nodes = nodes if nodes is not None else dump()
    for n in nodes:
        lab = n["text"] or n["desc"] or n["id"]
        if only_labeled and not lab:
            continue
        flags = "".join(c for c, f in (("C", n["clickable"]), ("L", n["long"]), ("S", n["scroll"]), ("*", n["sel"])) if f)
        print(f"{lab[:40]:40s} {n['cls'][:18]:18s} {flags:4s} {n['b']} {n['w_dp']}x{n['h_dp']}dp")


def find(q: str, nodes=None) -> dict | None:
    nodes = nodes if nodes is not None else dump()
    ql = q.lower()
    for n in nodes:
        if ql in (n["text"] + "|" + n["desc"] + "|" + n["id"]).lower():
            return n
    return None


def center(n: dict) -> tuple[int, int]:
    b = n["b"]
    return (b[0] + b[2]) // 2, (b[1] + b[3]) // 2


# ---------- gestos (evdev multitouch) ----------
def _ev(t: int, c: int, v: int) -> bytes:
    return struct.pack("<qqHHi", 0, 0, t, c, v)


def _sx(x: float) -> int:
    return max(0, min(32767, round(x * 32767 / (W - 1))))


def _sy(y: float) -> int:
    return max(0, min(32767, round(y * 32767 / (H - 1))))


class _Console:
    """Console do emulador (localhost:porta do serial). O SELinux do Android bloqueia a
    escrita do shell em /dev/input, então os toques entram pelo lado do host, no mesmo
    dispositivo virtio multitouch que o mouse da janela do emulador usa."""

    _inst = None

    def __init__(self):
        import socket
        port = int(SERIAL.split("-")[-1])
        self.s = socket.create_connection(("127.0.0.1", port))
        self.s.settimeout(3)
        self._read()
        tok_path = os.path.expanduser(r"~/.emulator_console_auth_token")
        with open(tok_path) as fh:
            tok = fh.read().strip()
        self.s.sendall(f"auth {tok}\n".encode())
        self._read()

    def _read(self) -> str:
        b = b""
        while not (b.endswith(b"OK\r\n") or b"KO:" in b):
            chunk = self.s.recv(4096)
            if not chunk:
                break
            b += chunk
        if b"KO:" in b:
            raise RuntimeError(b.decode(errors="replace"))
        return b.decode(errors="replace")

    def send(self, events: list[str]):
        self.s.sendall(("event send " + " ".join(events) + "\n").encode())
        self._read()

    @classmethod
    def get(cls):
        if cls._inst is None:
            cls._inst = cls()
        return cls._inst


def gesture(frames: list[list[tuple[float, float] | None]], dt_ms: float = 16.0, tag: str = "g") -> float:
    """frames[i][s] = posição do dedo s no quadro i, ou None (levantado).

    Envia cada quadro como um comando `event send` e agenda os quadros a cada dt_ms
    pelo relógio do host. Devolve o tempo de parede (s) do gesto.
    """
    con = _Console.get()
    nslots = max(len(f) for f in frames)
    down = [False] * nslots
    tid = 100
    t0 = time.perf_counter()
    for i, f in enumerate(frames + [[None] * nslots]):
        ev: list[str] = []
        for s in range(nslots):
            p = f[s] if s < len(f) else None
            if p is not None:
                ev.append(f"EV_ABS:ABS_MT_SLOT:{s}")
                if not down[s]:
                    tid += 1
                    ev += [f"EV_ABS:ABS_MT_TRACKING_ID:{tid}", "EV_ABS:ABS_MT_TOUCH_MAJOR:5", "EV_ABS:ABS_MT_PRESSURE:512"]
                    if not any(down):
                        ev.append(f"EV_KEY:{BTN_TOUCH}:1")
                    down[s] = True
                ev += [f"EV_ABS:ABS_MT_POSITION_X:{_sx(p[0])}", f"EV_ABS:ABS_MT_POSITION_Y:{_sy(p[1])}"]
            elif down[s]:
                ev += [f"EV_ABS:ABS_MT_SLOT:{s}", "EV_ABS:ABS_MT_TRACKING_ID:-1"]
                down[s] = False
                if not any(down):
                    ev.append(f"EV_KEY:{BTN_TOUCH}:0")
        ev.append("EV_SYN:0:0")
        target = t0 + i * dt_ms / 1000.0
        while time.perf_counter() < target:
            pass
        con.send(ev)
    return time.perf_counter() - t0


def lerp(a, b, t):
    return a + (b - a) * t


def path(p0, p1, n: int, ease=None):
    pts = []
    for i in range(n):
        t = i / max(1, n - 1)
        if ease:
            t = ease(t)
        pts.append((lerp(p0[0], p1[0], t), lerp(p0[1], p1[1], t)))
    return pts


def drag(p0, p1, ms: float = 400, dt_ms: float = 16, hold_ms: float = 0, release_hold_ms: float = 0, tag="drag"):
    n = max(2, int(ms / dt_ms))
    frames = [[p0]] * max(1, int(hold_ms / dt_ms)) if hold_ms else []
    frames += [[p] for p in path(p0, p1, n)]
    frames += [[p1]] * int(release_hold_ms / dt_ms)
    return gesture(frames, dt_ms, tag)


def fling(p0, p1, ms: float = 120, dt_ms: float = 8, tag="fling"):
    n = max(3, int(ms / dt_ms))
    return gesture([[p] for p in path(p0, p1, n)], dt_ms, tag)


def tap(x, y, ms: float = 60, tag="tap"):
    return gesture([[(x, y)]] * max(1, int(ms / 16)), 16, tag)


def longpress(x, y, ms: float = 900, tag="long"):
    return gesture([[(x, y)]] * max(1, int(ms / 16)), 16, tag)


def pinch(cx, cy, d0, d1, ms: float = 1000, dt_ms: float = 16, axis: str = "x", hold_ms: float = 150, tag="pinch"):
    """Dois dedos simétricos em torno de (cx, cy), distância d0 → d1 (px)."""
    n = max(2, int(ms / dt_ms))
    frames = []
    for i in range(n):
        d = lerp(d0, d1, i / (n - 1)) / 2
        a, b = ((cx - d, cy), (cx + d, cy)) if axis == "x" else ((cx, cy - d), (cx, cy + d))
        frames.append([a, b])
    frames += [frames[-1]] * int(hold_ms / dt_ms)
    return gesture(frames, dt_ms, tag)


# ---------- tela ----------
def shot(name: str) -> str:
    os.makedirs(CAPT, exist_ok=True)
    p = os.path.join(CAPT, name if name.endswith(".png") else name + ".png")
    with open(p, "wb") as fh:
        fh.write(adb("exec-out", "screencap -p", text=False))
    return os.path.abspath(p)


class Record:
    """screenrecord em segundo plano: with Record('t1') as r: ...  → r.path"""

    def __init__(self, name: str, bitrate: int = 8_000_000, limit_s: int = 60, size: str = "540x1200"):
        self.name, self.bitrate, self.limit, self.size = name, bitrate, limit_s, size
        self.remote = f"/sdcard/amkit_{name}.mp4"
        self.path = os.path.abspath(os.path.join(CAPT, f"{name}.mp4"))

    def __enter__(self):
        sh(f"rm -f {self.remote}")
        self.p = subprocess.Popen([ADB, "-s", SERIAL, "shell", f"screenrecord --size {self.size} --bit-rate {self.bitrate} --time-limit {self.limit} {self.remote}"],
                                  stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
        time.sleep(1.2)
        return self

    def __exit__(self, *a):
        time.sleep(0.8)
        sh("pkill -INT screenrecord")
        try:
            self.p.wait(timeout=15)
        except subprocess.TimeoutExpired:
            self.p.kill()
        time.sleep(0.8)
        os.makedirs(CAPT, exist_ok=True)
        adb("pull", self.remote, self.path)


def gfx_reset(pkg: str):
    sh(f"dumpsys gfxinfo {pkg} reset")


def gfx(pkg: str) -> dict:
    """Resumo do dumpsys gfxinfo (janela atual)."""
    t = sh(f"dumpsys gfxinfo {pkg}")
    out = {}
    for k, pat in {"frames": r"Total frames rendered: (\d+)", "janky": r"Janky frames: (\d+)",
                   "p50": r"50th percentile: (\d+)ms", "p90": r"90th percentile: (\d+)ms",
                   "p95": r"95th percentile: (\d+)ms", "p99": r"99th percentile: (\d+)ms"}.items():
        m = re.search(pat, t)
        if m:
            out[k] = int(m.group(1))
    return out


def front() -> str:
    t = sh("dumpsys window | grep -E 'mCurrentFocus'")
    return t.strip()


if __name__ == "__main__":
    cmd, *rest = sys.argv[1:] or ["show"]
    if cmd == "show":
        show(only_labeled=bool(rest))
    elif cmd == "json":
        print(json.dumps(dump(), ensure_ascii=False, indent=1))
    elif cmd == "shot":
        print(shot(rest[0]))
    elif cmd == "tap":
        tap(float(rest[0]), float(rest[1]))
    elif cmd == "front":
        print(front())
    else:
        raise SystemExit(f"comando desconhecido: {cmd}")


# ---------- Alight Motion: navegação ----------
AM = "com.alightcreative.motion"


def am_is_home(n=None) -> bool:
    """Sem camada selecionada: a pilha da barra de cima tem só a navBar (nenhum navBack)."""
    n = n if n is not None else dump()
    return not any(x["id"] == "navBack" for x in n) and not find("addPopup", n) and not find("closeIcon", n)


def am_home():
    for _ in range(8):
        n = dump()
        if am_is_home(n):
            return n
        c = find("buttonCloseAdd", n) or (find("Close", n) if find("closeIcon", n) else None)
        if c:
            tap(*center(c))
        else:
            backs = [x for x in n if x["id"] == "navBack"]
            tap(*center(backs[-1]))
        time.sleep(1.2)
    raise RuntimeError("não voltei ao editor do AM: " + front())


def am_add(tab: str, xy=None, node: str | None = None):
    am_home()
    tap(984, 2241)
    time.sleep(1.2)
    tap(*center(find(tab)))
    time.sleep(1.6)
    if node:
        tap(*center(find(node)))
    else:
        tap(*xy)
    time.sleep(2.2)


def am_add_text(txt: str):
    am_home()
    tap(984, 2241)
    time.sleep(1.2)
    tap(*center(find("buttonAddText")))
    time.sleep(1.8)
    tap(540, 1560)  # foca o campo de texto
    time.sleep(0.6)
    sh(f"input text '{txt.replace(' ', '%s')}'")
    time.sleep(0.6)
    tap(1020, 183)  # confirma no visto
    time.sleep(1.2)


def am_add_shape(i: int):
    am_home()
    tap(984, 2241)
    time.sleep(1.2)
    tap(*center(find("tabAddShape")))
    time.sleep(1.4)
    shapes = [x for x in dump() if x["id"] == "shapeThumbnail"]
    tap(*center(shapes[i % len(shapes)]))
    time.sleep(2.0)


def haptics(pkg: str = "com.alightcreative.motion") -> list[str]:
    """Vibrações recentes do app (histórico do VibratorManagerService): 'hora | motivo | efeito'."""
    out = []
    for line in sh("dumpsys vibrator_manager").splitlines():
        if pkg in line:
            parts = [p.strip() for p in line.split("|")]
            when = parts[0].split()[-1] if parts else ""
            reason = next((p for p in parts if p.startswith("reason:")), "")
            played = next((p for p in parts if p.startswith("played:")), "")
            out.append(f"{when} | {reason} | {played}")
    return out
