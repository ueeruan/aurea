"""Análise quadro a quadro das gravações do estudo da UI v2 (caixa-preta, sem tocar no app).

Usa os tempos reais de apresentação (pts) de cada quadro, porque o screenrecord do
Android grava com taxa variável: um quadro só existe quando a tela muda.
"""
from __future__ import annotations

import json
import subprocess
import sys

import cv2
import numpy as np

try:
    sys.stdout.reconfigure(encoding="utf-8", errors="replace")
except Exception:
    pass

SCREEN_W = 1080
FFPROBE = r"D:\Users\Ruan\Documents\Aureabeta\build\astra-ffmpeg\host-dev\ffmpeg-8.1.2-full_build-shared\bin\ffprobe.exe"


def pts_ms(path: str) -> list[float]:
    out = subprocess.run([FFPROBE, "-v", "error", "-select_streams", "v:0", "-show_entries", "frame=pts_time",
                          "-of", "json", path], capture_output=True, text=True).stdout
    return [float(f["pts_time"]) * 1000.0 for f in json.loads(out)["frames"]]


def frames(path: str, roi=None, gray: bool = True):
    """Gera (t_ms, quadro). roi = (x0, y0, x1, y1) em px da tela."""
    ts = pts_ms(path)
    cap = cv2.VideoCapture(path)
    k = cap.get(cv2.CAP_PROP_FRAME_WIDTH) / SCREEN_W  # gravação reduzida → volta para px da tela
    i = 0
    while True:
        ok, f = cap.read()
        if not ok:
            break
        if gray:
            f = cv2.cvtColor(f, cv2.COLOR_BGR2GRAY)
        if roi:
            x0, y0, x1, y1 = (int(round(c * k)) for c in roi)
            f = f[y0:y1, x0:x1]
            if k != 1:
                f = cv2.resize(f, (roi[2] - roi[0], roi[3] - roi[1]), interpolation=cv2.INTER_LINEAR)
        yield (ts[i] if i < len(ts) else ts[-1] + 16.7 * (i - len(ts) + 1)), f
        i += 1
    cap.release()


def _best_dx(a: np.ndarray, b: np.ndarray, pred: float, rng: int) -> tuple[float, float]:
    """dx tal que b(x) ≈ a(x + dx). Erro médio absoluto com leve preferência pela previsão."""
    a = a.astype(np.float32)
    b = b.astype(np.float32)
    w = a.shape[1]
    best, bestv = 0, 1e18
    c = int(round(pred))
    for dx in range(c - rng, c + rng + 1):
        if abs(dx) > w // 2:
            continue
        if dx >= 0:
            d = np.abs(b[:, : w - dx] - a[:, dx:])
        else:
            d = np.abs(b[:, -dx:] - a[:, : w + dx])
        v = float(d.mean()) + 0.002 * abs(dx - pred)
        if v < bestv:
            best, bestv = dx, v
    return float(best), bestv


def shift_series(path: str, roi, rng: int = 160, step_y: int = 2, axis: str = "x"):
    """Deslocamento acumulado do conteúdo (px) por quadro. axis='x' ou 'y'."""
    out = []
    prev = None
    acc = 0.0
    pred = 0.0
    for t, f in frames(path, roi):
        f = f[::step_y, :] if axis == "x" else f[:, ::step_y].T
        if prev is not None:
            dx, err = _best_dx(prev, f, pred, rng)
            acc += dx
            pred = dx
            out.append((t, dx, acc, err))
        else:
            out.append((t, 0.0, 0.0, 0.0))
        prev = f
    return out


def first_change(path: str, roi, after_ms: float = 0.0, thresh: float = 2.0):
    """Primeiro quadro (t_ms) depois de after_ms cujo ROI difere do quadro anterior."""
    prev = None
    for t, f in frames(path, roi):
        if prev is not None and t > after_ms:
            if float(np.abs(f.astype(np.int16) - prev.astype(np.int16)).mean()) > thresh:
                return t
        prev = f
    return None


def change_curve(path: str, roi):
    """(t_ms, diferença média com o quadro anterior) para achar início e fim de animações."""
    out, prev = [], None
    for t, f in frames(path, roi):
        out.append((t, 0.0 if prev is None else float(np.abs(f.astype(np.int16) - prev.astype(np.int16)).mean())))
        prev = f
    return out


def touch_dot_times(path: str, roi=None, min_area: int = 300):
    """Quadros em que o círculo de 'Mostrar toques' aparece (cinza claro semitransparente).

    Devolve [(t_ms, (cx, cy) | None)]. Requer show_touches=1 durante a gravação.
    """
    out = []
    for t, f in frames(path, roi, gray=False):
        hsv = cv2.cvtColor(f, cv2.COLOR_BGR2HSV)
        # o indicador do sistema é um disco branco/cinza de baixa saturação e alto brilho
        m = cv2.inRange(hsv, (0, 0, 150), (180, 40, 255))
        n, lab, st, cen = cv2.connectedComponentsWithStats(m)
        best = None
        for i in range(1, n):
            x, y, w, h, a = st[i]
            if a >= min_area and 0.7 < w / max(h, 1) < 1.4 and 30 <= w <= 140:
                best = (float(cen[i][0]), float(cen[i][1]))
                break
        out.append((t, best))
    return out


def stats(xs):
    xs = sorted(x for x in xs if x is not None)
    if not xs:
        return {"median": None, "p90": None, "n": 0}
    a = np.array(xs, dtype=float)
    return {"median": round(float(np.median(a)), 2), "p90": round(float(np.percentile(a, 90)), 2), "n": len(xs),
            "min": round(float(a.min()), 2), "max": round(float(a.max()), 2)}


# ---------- leitura do relógio central (mm:ss:qq) ----------
TC_ROI = (446, 1650, 634, 1694)
_TPL_PATH = __file__.replace("vidkit.py", "tc_templates.npz")


TC_CELLS = [(26, 46), (46, 66), (75, 95), (95, 115), (124, 144), (144, 164)]  # dígitos tabulares, px dentro de TC_ROI


def tc_glyphs(f: np.ndarray):
    """Os 6 dígitos do relógio em células fixas (fonte tabular). Quadro já recortado em TC_ROI."""
    out = []
    for a, b in TC_CELLS:
        g = (f[:, a:b].astype(np.float32) / 255.0)
        out.append((a, b, cv2.resize(g, (16, 24), interpolation=cv2.INTER_AREA), b - a, f.shape[0]))
    return out


def _load_tpl():
    try:
        d = np.load(_TPL_PATH)
        return {k: d[k] for k in d.files}
    except FileNotFoundError:
        return {}


def tc_read(f: np.ndarray, tpl=None):
    """Lê o relógio; devolve (texto 'mmssqq', distância máxima) ou (None, inf)."""
    tpl = tpl if tpl is not None else _load_tpl()
    gs = tc_glyphs(f)
    if len(gs) != 6 or not tpl:
        return None, float("inf")
    s, worst = "", 0.0
    for *_, g, _w, _h in gs:
        best, bd = None, 1e9
        for k, ts in tpl.items():
            d = float(np.min(((ts - g) ** 2).reshape(len(ts), -1).mean(axis=1)))
            if d < bd:
                best, bd = k, d
        s += best
        worst = max(worst, bd)
    return s, worst


def tc_seconds(s: str, fps: float = 30.0) -> float:
    return int(s[0:2]) * 60 + int(s[2:4]) + int(s[4:6]) / fps


def tc_series(path: str):
    """[(t_ms, segundos do relógio)] lendo o relógio central em cada quadro."""
    tpl = _load_tpl()
    out = []
    for t, f in frames(path, TC_ROI):
        s, d = tc_read(f, tpl)
        if s is not None and d < 0.05:
            out.append((t, tc_seconds(s)))
    return out


def fling_fit(series, px_per_s: float):
    """Ajusta x(t) = x_inf - B·exp(-t/τ) na fase de desaceleração. Devolve dict em px e ms."""
    ts = np.array([t for t, _ in series])
    xs = np.array([x for _, x in series]) * px_per_s
    moving = np.where(np.diff(xs) != 0)[0]
    if len(moving) < 3:
        return None
    i0, i1 = moving[0], moving[-1] + 1
    x_inf = xs[i1]
    # desaceleração: do pico de velocidade até 1 quadro antes de parar
    v = np.diff(xs[i0:i1 + 1]) / np.maximum(np.diff(ts[i0:i1 + 1]), 1)
    ipk = i0 + int(np.argmax(v))
    seg = slice(ipk, i1)
    r = x_inf - xs[seg]
    ok = r > 2
    tau = None
    if ok.sum() >= 3:
        a, _b = np.polyfit(ts[seg][ok], np.log(r[ok]), 1)
        tau = -1.0 / a if a < 0 else None
    return {"start_ms": float(ts[i0]), "stop_ms": float(ts[i1]), "dur_ms": float(ts[i1] - ts[i0]),
            "dist_px": float(x_inf - xs[i0]), "peak_px_s": float(v.max() * 1000), "tau_ms": tau}


# --- Relógio do AUREA v1 (fonte e posição próprias; moldes em tc_templates_aurea.npz) ---
_AV = None


def _av_tpl():
    global _AV
    if _AV is None:
        d = np.load(__file__.replace("vidkit.py", "tc_templates_aurea.npz"))
        t = d["tpl"].astype(np.float32)
        t = (t - t.mean(axis=(1, 2), keepdims=True)) / (t.std(axis=(1, 2), keepdims=True) + 1e-6)
        _AV = (t, [tuple(int(v) for v in c) for c in d["cells"]], tuple(int(v) for v in d["roi"]))
    return _AV


def av_tc_read(f: np.ndarray):
    """Lê o relógio do AUREA num recorte (cinza, px de tela) da ROI própria. Devolve (texto, pior distância)."""
    tpl, cells, _roi = _av_tpl()
    s, worst = "", 0.0
    for a, b in cells:
        g = cv2.resize(f[8:40, a:b].astype(np.float32), (16, 24))
        g = (g - g.mean()) / (g.std() + 1e-6)
        d = ((tpl - g) ** 2).reshape(10, -1).mean(axis=1)
        k = int(np.argmin(d))
        s += str(k)
        worst = max(worst, float(d[k]))
    return s, worst


def av_tc_series(path: str, max_dist: float = 0.6):
    """[(t_ms, segundos)] do relógio do AUREA em cada quadro da gravação."""
    _t, _c, roi = _av_tpl()
    out = []
    for t, f in frames(path, roi):
        s, d = av_tc_read(f)
        if d < max_dist:
            out.append((t, tc_seconds(s)))
    return out
