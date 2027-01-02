"""Ilustrações do catálogo para os efeitos que não agem sobre uma foto (1.1.5).

Áudio, texto, 3D, controles de expressão e tempo: aplicados na foto das prévias
eles não mudam nada, então o catálogo mostra um desenho do que fazem. Tudo é
desenhado por este script (formas de onda calculadas, texto, sólidos simples e
a foto das prévias do app); nada vem de outro aplicativo.

Saída: engine/src/render/EffectThumbnailArt.cpp (JPEG embutido no motor; Android
e iOS recebem a mesma imagem). Uso:
    python tools/gerar_imagens_efeitos.py [pasta para ver os PNGs]
"""
from __future__ import annotations

import io
import math
import sys
from pathlib import Path

import numpy as np
from PIL import Image, ImageChops, ImageDraw, ImageEnhance, ImageFilter, ImageFont

RAIZ = Path(__file__).resolve().parents[1]
FOTO = RAIZ / "android/app/src/main/assets/previa_efeitos.jpg"
MASCARA = RAIZ / "tools/previa_efeitos_mascara.png"
SAIDA = RAIZ / "engine/src/render/EffectThumbnailArt.cpp"
N, K = 256, 2
S = N * K

CLARO = (236, 242, 250)
CINZA = (120, 134, 156)
AZUL = (64, 196, 255)
OURO = (255, 190, 64)
ROSA = (255, 84, 148)
VERDE = (92, 220, 140)
ARTE: dict[str, callable] = {}


def arte(*chaves):
    def registra(f):
        for c in chaves:
            ARTE[c] = f
        return f
    return registra


def fonte(tam):
    return ImageFont.truetype(str(RAIZ / "engine/assets/fonts/Montserrat-Bold.ttf"), int(tam * K))


def fundo(a=(30, 40, 62), b=(10, 14, 24)):
    t = np.linspace(0, 1, S)[:, None, None]
    g = np.asarray(a) * (1 - t) + np.asarray(b) * t
    return Image.fromarray(np.broadcast_to(g, (S, S, 3)).astype(np.uint8), "RGB")


def foto(lado=S):
    return Image.open(FOTO).convert("RGB").resize((lado, lado), Image.LANCZOS)


def mascara(lado=S):
    """O recorte da pessoa da foto (tools/previa_efeitos_mascara.png)."""
    return Image.open(MASCARA).convert("L").resize((lado, lado), Image.LANCZOS)


def pessoa(lado):
    """A pessoa recortada, justa na caixa dela."""
    im = foto(S).convert("RGBA")
    im.putalpha(mascara(S))
    im = im.crop(mascara(S).point(lambda a: 255 if a > 40 else 0).getbbox())
    return im.resize((int(lado * K * im.width / im.height), int(lado * K)), Image.LANCZOS)


def cola(im, peca, cx, cy, ang=0.0, alfa=1.0):
    if ang:
        peca = peca.rotate(ang, Image.BICUBIC, expand=True)
    if alfa < 1:
        peca = peca.copy()
        peca.putalpha(peca.getchannel("A").point(lambda a: int(a * alfa)))
    im.paste(peca, (int(cx * K - peca.width / 2), int(cy * K - peca.height / 2)), peca)


def xadrez():
    c = 12 * K
    y, x = np.mgrid[0:S, 0:S]
    g = np.where(((x // c) + (y // c)) % 2, 74, 50).astype(np.uint8)
    return Image.fromarray(np.stack([g, g, (g * 1.08).astype(np.uint8)], -1), "RGB")


def linha(d, pts, cor, w):
    d.line([(x * K, y * K) for x, y in pts], fill=cor, width=int(w * K), joint="curve")


def disco(d, x, y, r, cor, borda=None, w=2):
    d.ellipse([(x - r) * K, (y - r) * K, (x + r) * K, (y + r) * K], fill=cor, outline=borda, width=int(w * K))


def caixa(d, x0, y0, x1, y1, cor, r=10, borda=None, w=2):
    d.rounded_rectangle([x0 * K, y0 * K, x1 * K, y1 * K], r * K, fill=cor, outline=borda, width=int(w * K))


def escreve(d, txt, cx, cy, tam, cor=CLARO):
    d.text((cx * K, cy * K), txt, font=fonte(tam), fill=cor, anchor="mm")


def letra(c, tam, cor=CLARO):
    f = fonte(tam)
    x0, y0, x1, y1 = f.getbbox(c, anchor="ls")
    im = Image.new("RGBA", (int(f.getlength(c)) + 4 * K, int(tam * K * 1.2)), (0, 0, 0, 0))
    ImageDraw.Draw(im).text((im.width / 2, im.height * 0.78), c, font=f, fill=cor, anchor="ms")
    return im


# --- Áudio ------------------------------------------------------------------
T = np.linspace(0, 1, 4096)


def toques(inst=(0.04, 0.38, 0.66), amp=(1, .6, .85), queda=14):
    e = np.zeros_like(T)
    for t0, a in zip(inst, amp):
        d = T - t0
        e = np.maximum(e, np.where(d >= 0, a * np.exp(-np.maximum(d, 0) * queda), 0))
    return e


def onda(d, env, y, h, cor, x0=20, x1=236, n=54):
    """Barras com o contorno do som (como a onda da linha do tempo)."""
    p = (x1 - x0) / n
    for i in range(n):
        a = float(env[int((i + .5) / n * (len(env) - 1))])
        a *= 0.72 + 0.28 * math.sin(i * 2.4) ** 2
        k = max(1.2, a * h)
        x = x0 + (i + .5) * p
        d.rounded_rectangle([(x - p * .3) * K, (y - k) * K, (x + p * .3) * K, (y + k) * K], int(p * .3 * K), fill=cor)


def antes_depois(a, b, cor=AZUL):
    im = fundo()
    d = ImageDraw.Draw(im)
    onda(d, a, 72, 38, CINZA)
    linha(d, [(20, 128), (236, 128)], (52, 64, 88), 1.5)
    onda(d, b, 188, 48, cor)
    return im


@arte("aurea.audio.backwards")
def _():
    e = toques()
    im = antes_depois(e, e[::-1])
    d = ImageDraw.Draw(im)
    linha(d, [(150, 128), (106, 128)], OURO, 5)
    d.polygon([(92 * K, 128 * K), (112 * K, 116 * K), (112 * K, 140 * K)], fill=OURO)
    return im


@arte("aurea.audio.delay", "aurea.audio.echo")
def _():
    e = toques((.06,), (1,), 30)
    return antes_depois(e, toques((.06, .28, .50, .72), (1, .62, .38, .23), 30))


@arte("aurea.audio.room_reverb", "aurea.audio.reverb")
def _():
    return antes_depois(toques((.06,), (1,), 34), np.maximum(toques((.06,), (1,), 34), .62 * toques((.08,), (1,), 3.2)))


@arte("aurea.audio.gate")
def _():
    e = np.maximum(toques(queda=12), .16 + .05 * np.sin(T * 60))
    im = antes_depois(e, np.where(e > .3, e, 0))
    d = ImageDraw.Draw(im)
    for x in range(20, 236, 12):
        linha(d, [(x, 59), (x + 6, 59)], ROSA, 2)
        linha(d, [(x, 85), (x + 6, 85)], ROSA, 2)
    return im


def curva(f, y, h, cor, w=4, x0=20, x1=236, d=None):
    linha(d, [(x0 + (x1 - x0) * i / 300, y - h * f(i / 300)) for i in range(301)], cor, w)


@arte("aurea.audio.voice_changer")
def _():
    im = fundo(); d = ImageDraw.Draw(im)
    env = lambda t: math.exp(-((t - .5) * 3.2) ** 2)
    curva(lambda t: env(t) * math.sin(t * 14 * math.pi), 72, 38, CINZA, 4, d=d)
    curva(lambda t: env(t) * math.sin(t * 38 * math.pi), 184, 46, ROSA, 4, d=d)
    return im


@arte("aurea.audio.leveler")
def _():
    e = toques((.04, .30, .56, .80), (.30, 1, .22, .70), 14)
    return antes_depois(e, np.minimum(e * 2.6, .55 + .12 * e))


@arte("aurea.audio.distortion")
def _():
    im = fundo(); d = ImageDraw.Draw(im)
    curva(lambda t: math.sin(t * 6 * math.pi), 72, 34, CINZA, 4, d=d)
    curva(lambda t: max(-.62, min(.62, 2.6 * math.sin(t * 6 * math.pi))) / .62, 184, 40, ROSA, 5, d=d)
    return im


@arte("aurea.audio.modulator")
def _():
    im = fundo(); d = ImageDraw.Draw(im)
    curva(lambda t: math.sin(t * 32 * math.pi), 72, 30, CINZA, 3, d=d)
    curva(lambda t: (.2 + .8 * (.5 - .5 * math.cos(t * 6 * math.pi))) * math.sin(t * 32 * math.pi), 184, 46, AZUL, 3.5, d=d)
    curva(lambda t: .2 + .8 * (.5 - .5 * math.cos(t * 6 * math.pi)), 184, 50, OURO, 2, d=d)
    return im


@arte("aurea.audio.flange_chorus", "aurea.audio.flanger")
def _():
    im = fundo(); d = ImageDraw.Draw(im)
    for k, cor in ((-.10, ROSA), (.10, OURO), (0, AZUL)):
        curva(lambda t: math.sin((t * 5 + k * (1 + math.sin(t * 5))) * 2 * math.pi), 128, 62, cor, 4, d=d)
    return im


@arte("aurea.audio.tone")
def _():
    im = fundo(); d = ImageDraw.Draw(im)
    linha(d, [(20, 128), (236, 128)], (60, 74, 100), 2)
    curva(lambda t: math.sin(t * 8 * math.pi), 128, 66, AZUL, 6, d=d)
    return im


@arte("aurea.audio.stereo_mixer")
def _():
    im = fundo(); d = ImageDraw.Draw(im)
    e = toques()
    escreve(d, "L", 30, 72, 30, AZUL); escreve(d, "R", 30, 184, 30, OURO)
    onda(d, e, 72, 46, AZUL, 56, 236, 44)
    onda(d, e * .4, 184, 46, OURO, 56, 236, 44)
    return im


def equalizador(f, nos):
    im = fundo(); d = ImageDraw.Draw(im)
    for x in range(20, 237, 36):
        linha(d, [(x, 30), (x, 226)], (40, 52, 76), 1)
    for y in range(44, 225, 42):
        linha(d, [(20, y), (236, y)], (40, 52, 76), 1)
    pts = [(20 + 216 * i / 200, 128 - 80 * f(i / 200)) for i in range(201)]
    c = Image.new("RGBA", im.size, (0, 0, 0, 0))
    ImageDraw.Draw(c).polygon([(x * K, min(max(y, 24), 232) * K) for x, y in pts] + [(236 * K, 232 * K), (20 * K, 232 * K)], fill=(*AZUL, 70))
    im.paste(c, (0, 0), c)
    d = ImageDraw.Draw(im)
    linha(d, [(x, min(max(y, 24), 232)) for x, y in pts], AZUL, 5)
    for t, cor in nos:
        disco(d, 20 + 216 * t, 128 - 80 * f(t), 9, cor, CLARO, 3)
    return im


def sino(t, c, l):
    return math.exp(-((t - c) / l) ** 2)


@arte("aurea.audio.parametric_eq")
def _():
    return equalizador(lambda t: .85 * sino(t, .2, .1) - .75 * sino(t, .52, .09) + .6 * sino(t, .8, .1), ((.2, OURO), (.52, ROSA), (.8, VERDE)))


@arte("aurea.audio.bass_treble")
def _():
    return equalizador(lambda t: .8 / (1 + math.exp((t - .28) * 22)) + .5 / (1 + math.exp((.74 - t) * 22)) - .2, ((.1, OURO), (.9, VERDE)))


@arte("aurea.audio.high_low_pass")
def _():
    return equalizador(lambda t: .55 - 1.7 / (1 + math.exp((.82 - t) * 26)), ((.7, OURO),))


@arte("aurea.generate.audio_waveform")
def _():
    im = ImageEnhance.Brightness(foto()).enhance(.6); d = ImageDraw.Draw(im)
    curva(lambda t: math.sin(t * math.pi) * (math.sin(t * 46) * .6 + math.sin(t * 113) * .4), 128, 74, (180, 200, 255), 9, 14, 242, d)
    curva(lambda t: math.sin(t * math.pi) * (math.sin(t * 46) * .6 + math.sin(t * 113) * .4), 128, 74, (255, 255, 255), 4, 14, 242, d)
    return im


@arte("aurea.generate.spectrum_analyzer", "aurea.generate.audio_spectrum")
def _():
    im = ImageEnhance.Brightness(foto()).enhance(.6); d = ImageDraw.Draw(im)
    for i in range(22):
        h = 18 + 112 * abs(math.sin(i * 1.7) * .5 + math.sin(i * .6 + .8) * .5) * (1 - i / 34)
        caixa(d, 16 + i * 10.2, 214 - h, 23 + i * 10.2, 214, (255, 255, 255) if i % 1 else tuple(int(a + (b - a) * i / 21) for a, b in zip(AZUL, ROSA)), 3)
    return im


# --- Controles de expressão --------------------------------------------------
def controle():
    im = fundo(); d = ImageDraw.Draw(im)
    caixa(d, 22, 48, 234, 208, (40, 50, 74), 24, (74, 90, 124), 2)
    return im, d


@arte("aurea.control.slider")
def _():
    im, d = controle()
    escreve(d, "72", 128, 92, 44)
    linha(d, [(50, 158), (206, 158)], (84, 100, 134), 8); linha(d, [(50, 158), (162, 158)], AZUL, 8)
    disco(d, 162, 158, 15, CLARO)
    return im


@arte("aurea.control.angle")
def _():
    im, d = controle()
    disco(d, 128, 128, 58, (28, 36, 56), (84, 100, 134), 5)
    d.arc([70 * K, 70 * K, 186 * K, 186 * K], -90, -30, fill=AZUL, width=9 * K)
    linha(d, [(128, 128), (128 + 50 * math.cos(math.radians(-30)), 128 + 50 * math.sin(math.radians(-30)))], CLARO, 7)
    disco(d, 128, 128, 8, CLARO)
    escreve(d, "60°", 120, 158, 22, AZUL)
    return im


@arte("aurea.control.checkbox")
def _():
    im, d = controle()
    caixa(d, 84, 84, 172, 172, AZUL, 20)
    linha(d, [(104, 130), (122, 148), (154, 108)], (10, 20, 34), 12)
    return im


@arte("aurea.control.color")
def _():
    im, d = controle()
    h = Image.new("HSV", (S, S))
    y, x = np.mgrid[0:S, 0:S]
    a = ((np.arctan2(y - S / 2, x - S / 2) / (2 * np.pi)) % 1 * 255).astype(np.uint8)
    r = np.clip(np.hypot(x - S / 2, y - S / 2) / (62 * K), 0, 1)
    roda = Image.fromarray(np.stack([a, (r * 255).astype(np.uint8), np.full_like(a, 255)], -1), "HSV").convert("RGB")
    m = Image.new("L", (S, S), 0); disco(ImageDraw.Draw(m), 128, 128, 62, 255)
    im.paste(roda, (0, 0), m)
    disco(d, 160, 104, 12, (255, 120, 170), CLARO, 4)
    return im


def mira(d, x, y, cor=AZUL):
    disco(d, x, y, 17, None, cor, 5)
    for dx, dy in ((1, 0), (-1, 0), (0, 1), (0, -1)):
        linha(d, [(x + dx * 10, y + dy * 10), (x + dx * 30, y + dy * 30)], cor, 5)


@arte("aurea.control.point")
def _():
    im, d = controle()
    for k in range(1, 6):
        linha(d, [(22 + k * 35.3, 60), (22 + k * 35.3, 196)], (58, 70, 98), 1.5)
    for k in range(1, 4):
        linha(d, [(34, 48 + k * 40), (222, 48 + k * 40)], (58, 70, 98), 1.5)
    mira(d, 152, 112)
    escreve(d, "X 820  Y 430", 118, 182, 19, OURO)
    return im


@arte("aurea.control.point3d")
def _():
    im, d = controle()
    o = (112, 150)
    for (x, y), cor, n in (((206, 164), ROSA, "X"), ((112, 66), VERDE, "Y"), ((52, 190), AZUL, "Z")):
        linha(d, [o, (x, y)], cor, 6); escreve(d, n, x + (14 if n == "X" else 16), y - 4, 18, cor)
    disco(d, 160, 104, 12, OURO, CLARO, 3)
    return im


@arte("aurea.control.dropdown")
def _():
    im, d = controle()
    caixa(d, 46, 66, 210, 100, (64, 80, 114), 9); linha(d, [(182, 79), (190, 88), (198, 79)], CLARO, 4)
    for i, cor in enumerate(((120, 136, 170), AZUL, (120, 136, 170))):
        if i == 1:
            caixa(d, 46, 136, 210, 162, (46, 88, 124), 7)
        caixa(d, 60, 115 + i * 30, 60 + (90, 110, 74)[i], 123 + i * 30, cor, 4)
    caixa(d, 60, 79, 150, 87, CLARO, 4)
    return im


@arte("aurea.control.layer")
def _():
    im, d = controle()
    for i, cor in enumerate(((88, 104, 140), AZUL, (88, 104, 140))):
        y = 152 - i * 34
        d.polygon([(128 * K, (y - 26) * K), (204 * K, y * K), (128 * K, (y + 26) * K), (52 * K, y * K)], fill=cor, outline=(24, 32, 50))
    return im


# --- Texto -------------------------------------------------------------------
def palavra(im, txt="AUREA", tam=58, y=128, passo=44, f=None):
    for i, c in enumerate(txt):
        o = dict(dx=0, dy=0, ang=0, alfa=1, esc=1, cor=CLARO)
        if f:
            o.update(f(i))
        if o["alfa"] > 0:
            cola(im, letra(c, tam * o["esc"], (*o["cor"], 255)), 128 + (i - (len(txt) - 1) / 2) * passo + o["dx"], y + o["dy"], o["ang"], o["alfa"])
    return im


@arte("aurea.text.transform")
def _():
    return palavra(fundo(), f=lambda i: dict(dy=[-44, -22, 0, 0, 0][i] * -1 + [10, 4, 0, 0, 0][i], ang=[38, 18, 0, 0, 0][i], esc=[.7, .85, 1, 1, 1][i], cor=[OURO, OURO, CLARO, CLARO, CLARO][i]))


@arte("aurea.text.animator")
def _():
    return palavra(fundo(), f=lambda i: dict(dy=[0, 0, 12, 40, 66][i], alfa=[1, 1, .8, .45, .18][i]))


@arte("aurea.text.animator_pro")
def _():
    im = palavra(fundo(), f=lambda i: dict(dy=[14, -20, 18, -14, 8][i], ang=[12, -14, 9, -10, 15][i], cor=[CLARO, AZUL, AZUL, AZUL, CLARO][i]))
    d = ImageDraw.Draw(im)
    for x, s in ((62, 1), (194, -1)):
        linha(d, [(x + 10 * s, 66), (x, 66), (x, 192), (x + 10 * s, 192)], OURO, 4)
    return im


@arte("aurea.text.spacing")
def _():
    im = fundo()
    palavra(im, tam=40, y=74, passo=27, f=lambda i: dict(cor=CINZA))
    palavra(im, tam=40, y=168, passo=49)
    d = ImageDraw.Draw(im)
    for s in (1, -1):
        x = 128 + s * 96
        linha(d, [(128 + s * 20, 212), (x, 212)], AZUL, 4); linha(d, [(x - s * 10, 203), (x, 212), (x - s * 10, 221)], AZUL, 4)
    return im


@arte("aurea.text.progress")
def _():
    im = palavra(fundo(), f=lambda i: dict(alfa=1 if i < 3 else .10))
    caixa(ImageDraw.Draw(im), 152, 98, 157, 158, AZUL, 2)
    return im


@arte("aurea.text.randomizer")
def _():
    return palavra(fundo(), "AU#7%", f=lambda i: dict(cor=CLARO if i < 2 else VERDE))


@arte("aurea.text.prism")
def _():
    m = palavra(Image.new("RGB", (S, S)), f=None, tam=62).convert("L")
    x = np.linspace(0, 1, S)
    cores = np.array([ROSA, OURO, VERDE, AZUL, (170, 120, 255)], float)
    g = np.stack([np.interp(x, np.linspace(.08, .92, 5), cores[:, c]) for c in range(3)], -1)
    im = fundo(); im.paste(Image.fromarray(np.broadcast_to(g, (S, S, 3)).astype(np.uint8), "RGB"), (0, 0), m)
    return im


# --- 3D ----------------------------------------------------------------------
def cubo(im, cx, cy, r, cor, alfa=255, ang=0.0, topo=None):
    """Cubo isométrico girado em torno do eixo vertical."""
    c = Image.new("RGBA", im.size, (0, 0, 0, 0)); d = ImageDraw.Draw(c)
    q = [(math.cos(math.radians(73 + ang + 90 * i)), math.sin(math.radians(73 + ang + 90 * i))) for i in range(4)]
    cima = [((cx + x * r) * K, (cy - r * .55 + z * r * .5) * K) for x, z in q]
    baixo = [((cx + x * r) * K, (cy + r * .55 + z * r * .5) * K) for x, z in q]
    for i in range(4):
        j = (i + 1) % 4
        nx, nz = q[i][0] + q[j][0], q[i][1] + q[j][1]
        if nz > 1e-6:
            k = .55 + .3 * (-nx / 1.5)
            d.polygon([cima[i], cima[j], baixo[j], baixo[i]], fill=(*[int(v * max(.3, min(1, k))) for v in cor], alfa))
    d.polygon(cima, fill=(*[min(255, int(v * 1.12)) for v in (topo or cor)], alfa))
    im.paste(c, (0, 0), c)


def pilha(im, pecas):
    for x, y, r, cor, alfa, ang in pecas:
        cubo(im, x, y, r, cor, alfa, ang)
    return im


@arte("aurea.3d.replicator")
def _():
    im = fundo()
    for j in range(4):
        for i in range(5):
            t = (i + j) / 7
            cubo(im, 48 + i * 40, 66 + j * 44, 17, tuple(int(a + (b - a) * t) for a, b in zip(AZUL, ROSA)), 255, 12 * (i - j))
    return im


@arte("aurea.3d.part_transform")
def _():
    return pilha(fundo(), [(100, 186, 44, CINZA, 255, 0), (166, 108, 44, OURO, 255, 28), (100, 84, 0.1, CINZA, 255, 0)])


@arte("aurea.3d.part_hide")
def _():
    return pilha(fundo(), [(128, 192, 42, AZUL, 255, 0), (128, 134, 42, AZUL, 46, 0), (128, 76, 42, AZUL, 255, 0)])


@arte("aurea.3d.spacing")
def _():
    im = fundo()
    pilha(im, [(x, y, 24, CINZA, 255, 0) for x, y in ((36, 178), (36, 144), (36, 110))])
    pilha(im, [(170, 204, 34, AZUL, 255, 0), (170, 130, 34, AZUL, 255, 0), (170, 56, 34, AZUL, 255, 0)])
    d = ImageDraw.Draw(im); linha(d, [(78, 138), (110, 138)], OURO, 5); d.polygon([(124 * K, 138 * K), (106 * K, 127 * K), (106 * K, 149 * K)], fill=OURO)
    return im


@arte("aurea.3d.deform")
def _():
    """Barra torcida: fatias giradas de baixo para cima."""
    im = fundo()
    for i in range(110):
        t = i / 109
        cubo(im, 128, 196 - 146 * t, 44, tuple(int(a + (b - a) * t) for a, b in zip(AZUL, ROSA)), 255, 100 * t)
    return im


@arte("aurea.3d.scatter_surface")
def _():
    """Bola coberta de cubinhos."""
    im = fundo(); d = ImageDraw.Draw(im)
    disco(d, 128, 134, 74, (58, 74, 108)); disco(d, 108, 110, 40, (70, 88, 126))
    pontos = []
    for i in range(90):
        y = 1 - (2 * i + 1) / 90; r = math.sqrt(1 - y * y); a = 2.39996 * i
        if math.sin(a) * r > -.15:
            pontos.append((math.sin(a) * r, math.cos(a) * r, y, i))
    for z, x, y, i in sorted(pontos):
        cubo(im, 128 + 80 * x, 134 - 80 * y, 9 + 3 * (i % 3) / 2, (OURO, VERDE, AZUL)[i % 3], 255, i * 31 % 90)
    return im


@arte("aurea.3d.physics")
def _():
    """Blocos caindo e empilhando no chão."""
    im = fundo(); d = ImageDraw.Draw(im)
    d.polygon([(128 * K, 150 * K), (250 * K, 206 * K), (128 * K, 250 * K), (6 * K, 206 * K)], fill=(44, 56, 84))
    pilha(im, [(92, 188, 24, AZUL, 255, 10), (150, 184, 24, OURO, 255, 40), (118, 208, 24, ROSA, 255, -18), (124, 162, 24, VERDE, 255, 25)])
    pilha(im, [(170, 96, 22, AZUL, 255, 55), (92, 54, 22, OURO, 255, 20)])
    d = ImageDraw.Draw(im)
    for x, y in ((170, 60), (92, 18)):
        linha(d, [(x - 12, y), (x - 12, y - 22)], CINZA, 3); linha(d, [(x + 12, y - 4), (x + 12, y - 26)], CINZA, 3)
    return im


@arte("aurea.3d.force_field")
def _():
    """Bola no meio puxando blocos que giram em volta dela."""
    im = fundo(); d = ImageDraw.Draw(im)
    for k, cor in ((1.0, (52, 72, 112)), (.72, (70, 98, 150))):
        d.ellipse([(128 - 108 * k) * K, (132 - 58 * k) * K, (128 + 108 * k) * K, (132 + 58 * k) * K], outline=cor, width=2 * K)
    pecas = []
    for i in range(8):
        a = math.radians(45 * i + 14); r = 1.0 if i % 2 else .72
        pecas.append((132 + 58 * r * math.sin(a), 128 + 108 * r * math.cos(a), 11 + 4 * math.sin(a), (AZUL, ROSA, VERDE)[i % 3], 37 * i % 90))
    for y, x, t, cor, g in sorted(p for p in pecas if p[0] < 132):
        cubo(im, x, y, t, cor, 255, g)
    d = ImageDraw.Draw(im)
    for i in range(36):
        t = i / 35; disco(d, 128 - 9 * t, 130 - 11 * t, 36 * (1 - t) + 4, tuple(int(a + (b - a) * t) for a, b in zip((196, 112, 28), (255, 232, 176))))
    for y, x, t, cor, g in sorted(p for p in pecas if p[0] >= 132):
        cubo(im, x, y, t, cor, 255, g)
    return im


@arte("aurea.camera.motion")
def _():
    """A câmera em órbita, mirando o objeto."""
    im = fundo(); d = ImageDraw.Draw(im)
    d.ellipse([28 * K, 92 * K, 228 * K, 196 * K], outline=(84, 104, 146), width=3 * K)
    cubo(im, 128, 128, 34, OURO, 255, 20)
    d = ImageDraw.Draw(im)
    linha(d, [(128, 144), (66, 184)], CINZA, 2)
    caixa(d, 34, 176, 84, 208, AZUL, 7); d.polygon([(80 * K, 188 * K), (98 * K, 172 * K), (98 * K, 200 * K)], fill=AZUL)
    disco(d, 50, 168, 11, CLARO); disco(d, 72, 168, 11, CLARO)
    d.polygon([(214 * K, 170 * K), (196 * K, 168 * K), (208 * K, 188 * K)], fill=CLARO)
    return im


@arte("aurea.shape3d.layout")
def _():
    return pilha(fundo(), [(128 + 34 * math.sin(i * .55 - 1.1), 212 - i * 34, 30, tuple(int(a + (b - a) * i / 4) for a, b in zip(AZUL, OURO)), 255, i * 20) for i in range(5)])


def perspectiva(tex, quad):
    """Textura quadrada -> quadrilátero (px do quadro)."""
    w, h = tex.size
    m, b = [], []
    for (x, y), (u, v) in zip(quad, ((0, 0), (w, 0), (w, h), (0, h))):
        x, y = x * K, y * K
        m += [[x, y, 1, 0, 0, 0, -u * x, -u * y], [0, 0, 0, x, y, 1, -v * x, -v * y]]; b += [u, v]
    return tex.convert("RGBA").transform((S, S), Image.PERSPECTIVE, np.linalg.solve(np.array(m, float), np.array(b, float)), Image.BICUBIC)


@arte("aurea.3d.part_texture")
def _():
    im = fundo(); cubo(im, 128, 132, 92, (150, 160, 180))
    q = [(128 + 92 * math.cos(math.radians(73 + g)), 132 + 46 * math.sin(math.radians(73 + g))) for g in (90, 0, -90)]
    h = 92 * .55
    for (x0, y0), (x1, y1), luz in ((q[0], q[1], 1), (q[1], q[2], .6)):
        f = perspectiva(ImageEnhance.Brightness(foto()).enhance(luz * 1.2), [(x0, y0 - h), (x1, y1 - h), (x1, y1 + h), (x0, y0 + h)])
        im.paste(f, (0, 0), f)
    return im


@arte("aurea.3d.toon")
def _():
    y, x = np.mgrid[0:S, 0:S] / K
    im = np.asarray(fundo()).copy()
    dx, dy = (x - 128) / 82, (y - 128) / 82
    r2 = dx * dx + dy * dy
    n = np.sqrt(np.clip(1 - r2, 0, 1))
    luz = np.clip(-dx * .5 - dy * .6 + n * .62, 0, 1)
    faixa = np.digitize(luz, [.28, .62, .93])
    tons = np.array([(18, 70, 120), (28, 122, 196), (70, 190, 255), (235, 250, 255)], np.uint8)
    im[r2 < 1.12] = (6, 8, 14)
    im[r2 < 1] = tons[faixa][r2 < 1]
    return Image.fromarray(im, "RGB")


def extrusao(im, peca, cx, cy, passos, dx, dy, cor):
    """A silhueta repetida para trás: a espessura; a frente por cima."""
    lado = Image.new("RGBA", peca.size, (*cor, 255)); lado.putalpha(peca.getchannel("A"))
    for i in range(passos * K, 0, -1):
        k = 1 - .55 * i / (passos * K)
        s = Image.new("RGBA", peca.size, (*[int(c * k) for c in cor], 255)); s.putalpha(peca.getchannel("A"))
        cola(im, s, cx + dx * i / (passos * K), cy + dy * i / (passos * K))
    cola(im, peca, cx, cy)
    return im


@arte("aurea.generate.raster_extrude")
def _():
    return extrusao(fundo(), pessoa(176), 106, 138, 44, 44, -22, (200, 140, 60))


@arte("aurea.generate.extrude_reference")
def _():
    p = palavra(Image.new("RGB", (S, S)), "AE", 112, 128, 88).convert("L")
    t = Image.new("RGBA", (S, S), (*CLARO, 255)); t.putalpha(p)
    return extrusao(fundo(), t, 112, 142, 44, 38, -34, ROSA)


@arte("aurea.text3d.layout")
def _():
    im = fundo()
    for i, c in enumerate("AUREA"):
        a = (i - 2) * -17
        l = letra(c, 54, (*CLARO, 255)).rotate(a, Image.BICUBIC, expand=True)
        extrusao(im, l, 128 + (i - 2) * 43, 112 + (i - 2) ** 2 * 11, 12, 7, 9, OURO)
    return im


# --- Movimento e tempo ---------------------------------------------------------
def caminho(t):
    return 30 + 196 * t, 150 - 62 * math.sin(t * 2 * math.pi)


def tracejado(d):
    for i in range(0, 60, 2):
        linha(d, [caminho(i / 60), caminho((i + 1) / 60)], OURO, 3)


@arte("aurea.move.path")
def _():
    im = fundo(); tracejado(ImageDraw.Draw(im))
    for t, a in ((.06, .18), (.24, .32), (.44, .5)):
        cola(im, pessoa(60), *caminho(t), alfa=a)
    cola(im, pessoa(84), *caminho(.74))
    return im


@arte("aurea.repeat.path")
def _():
    im = fundo(); tracejado(ImageDraw.Draw(im))
    for i in range(7):
        cola(im, pessoa(56), *caminho(i / 6))
    return im


@arte("aurea.move.autobeat")
def _():
    im = fundo()
    cola(im, pessoa(176), 128, 98, alfa=.22); cola(im, pessoa(152), 128, 98, alfa=.4); cola(im, pessoa(126), 128, 98)
    d = ImageDraw.Draw(im)
    for i in range(27):
        b = i % 6 == 1
        caixa(d, 20 + i * 8, 226 - (20 if b else 5), 24 + i * 8, 226 + (12 if b else 5), OURO if b else CINZA, 2)
    return im


@arte("aurea.transform.parenting_helper")
def _():
    im = fundo()
    p = Image.new("RGBA", (170 * K, 170 * K), (0, 0, 0, 0))
    ImageDraw.Draw(p).rounded_rectangle([3 * K, 3 * K, 167 * K, 167 * K], 14 * K, fill=(64, 196, 255, 40), outline=(*AZUL, 255), width=5 * K)
    cola(im, p, 128, 128, 24)
    cola(im, pessoa(112), 128, 130)
    return im


def tira(d, y, cores, rot=None, n=6):
    w = 216 / n
    for i in range(n):
        caixa(d, 20 + i * w + 2, y - 26, 20 + (i + 1) * w - 2, y + 26, cores[i], 5)
        if rot:
            escreve(d, rot[i], 20 + (i + .5) * w, y, 22, (14, 20, 32))


def bolas(im, y, pos, cor, n):
    d = ImageDraw.Draw(im); w = 216 / n
    for i in range(n):
        caixa(d, 20 + i * w + 1.5, y - 38, 20 + (i + 1) * w - 1.5, y + 38, (46, 58, 86), 4)
        disco(d, 20 + (i + .5) * w, y + 26 - 52 * pos[i], min(8, w * .32), cor)


@arte("aurea.time.posterize_reference", "aurea.time.posterize", "aurea.time.low_fps")
def _():
    im = fundo()
    bolas(im, 74, [i / 8 for i in range(9)], CINZA, 9)
    bolas(im, 182, [i // 3 * 3 / 8 for i in range(9)], OURO, 9)
    return im


@arte("aurea.time.optical_retime", "aurea.hyper.motion")
def _():
    im = fundo()
    bolas(im, 74, [0, .5, 1], CINZA, 3)
    bolas(im, 182, [i / 8 for i in range(9)], AZUL, 9)
    d = ImageDraw.Draw(im)
    for i in (0, 4, 8):
        disco(d, 20 + (i + .5) * 24, 182 + 26 - 52 * i / 8, 7.7, CINZA)
    return im


@arte("aurea.time.random_edits")
def _():
    im = fundo(); d = ImageDraw.Draw(im)
    c = [AZUL, VERDE, OURO, (255, 140, 90), ROSA, (170, 130, 255)]
    o = [3, 0, 5, 2, 4, 1]
    tira(d, 78, c, "123456"); tira(d, 178, [c[i] for i in o], [str(i + 1) for i in o])
    return im


@arte("aurea.time.remap")
def _():
    im = fundo(); d = ImageDraw.Draw(im)
    for k in range(5):
        linha(d, [(34, 34 + k * 46), (226, 34 + k * 46)], (42, 54, 80), 1); linha(d, [(34 + k * 48, 34), (34 + k * 48, 218)], (42, 54, 80), 1)
    linha(d, [(34, 218), (226, 34)], CINZA, 2)
    curva(lambda t: (t * .45 / .35 if t < .35 else .45 if t < .68 else .45 + (t - .68) / .32 * .55), 218, 184, AZUL, 6, 34, 226, d)
    for t, v in ((0, 0), (.35, .45), (.68, .45), (1, 1)):
        disco(d, 34 + 192 * t, 218 - 184 * v, 8, OURO, CLARO, 2.5)
    return im


@arte("aurea.motion.cartoon_moblur")
def _():
    im = fundo()
    v = pessoa(120)
    for i in range(46):
        t = i / 45
        s = Image.new("RGBA", v.size, (*[int(a + (b - a) * t) for a, b in zip((20, 80, 255), (255, 70, 40))], 255))
        s.putalpha(v.getchannel("A"))
        cola(im, s, 62 + 124 * t, 178 - 96 * math.sin(t * math.pi / 2))
    cola(im, v, 190, 82)
    return im


@arte("aurea.motion.blink")
def _():
    im = fundo(); d = ImageDraw.Draw(im)
    for i in range(4):
        x, y = 70 + i % 2 * 116, 70 + i // 2 * 116
        caixa(d, x - 52, y - 52, x + 52, y + 52, (44, 56, 84), 10)
        if i in (0, 3):
            cola(im, pessoa(88), x, y)
    return im


# --- Recorte e camadas -----------------------------------------------------------
def metade(a, b):
    im = a.copy(); im.paste(b.crop((S // 2, 0, S, S)), (S // 2, 0))
    ImageDraw.Draw(im).line([(S // 2, 0), (S // 2, S)], fill=(205, 205, 205), width=K)
    return im


def recortado(base):
    base = base.copy(); base.paste(foto(), (0, 0), mascara()); return base


@arte("aurea.key.background_remove")
def _():
    return metade(foto(), recortado(xadrez()))


@arte("aurea.key.difference_matte")
def _():
    return metade(foto(), recortado(xadrez()))


@arte("aurea.key.rotobrush")
def _():
    im = metade(foto(), recortado(xadrez()))
    borda = mascara().filter(ImageFilter.MaxFilter(9))
    borda = ImageChops.subtract(borda, mascara().filter(ImageFilter.MinFilter(3)))
    im.paste((255, 70, 200), (0, 0), borda)
    linha(ImageDraw.Draw(im), [(92 + 2 * i, 150 + 16 * math.sin(i / 4)) for i in range(20)], (70, 230, 110), 11)
    return im


@arte("aurea.key.solid_matte")
def _():
    return metade(recortado(xadrez()), recortado(Image.new("RGB", (S, S), (236, 92, 92))))


@arte("aurea.color.remove_color_matting")
def _():
    halo = xadrez(); halo.paste((255, 255, 255), (0, 0), mascara().filter(ImageFilter.MaxFilter(17)).filter(ImageFilter.GaussianBlur(3)))
    return metade(recortado(halo), recortado(xadrez()))


@arte("aurea.utility.copy_background")
def _():
    im = foto()
    j = im.resize((20, 20), Image.BOX).resize((S, S), Image.NEAREST)
    m = Image.new("L", (S, S), 0); caixa(ImageDraw.Draw(m), 74, 78, 182, 186, 255, 22)
    im.paste(j, (0, 0), m)
    caixa(ImageDraw.Draw(im), 74, 78, 182, 186, None, 22, CLARO, 4)
    return im


def ruim(lado, ruido):
    """A foto com poucos pixels e/ou ruído de câmera."""
    a = np.asarray(foto().resize((lado, lado), Image.BOX).resize((S, S), Image.BICUBIC)).astype(float)
    r = np.random.default_rng(7).normal(0, 1, (N, N)).repeat(K, 0).repeat(K, 1)[..., None]
    return Image.fromarray(np.clip(a + r * ruido, 0, 255).astype(np.uint8), "RGB")


@arte("aurea.enhance.video", "aurea.hyper.enchance")
def _():
    return metade(ImageEnhance.Contrast(ruim(64, 12)).enhance(.8), foto())


@arte("aurea.hyper.upscale")
def _():
    return metade(foto().resize((44, 44), Image.BOX).resize((S, S), Image.NEAREST), foto())


@arte("aurea.hyper.clean")
def _():
    return metade(ruim(320, 30), foto())


@arte("aurea.color.blend_layers")
def _():
    y, x = np.mgrid[0:S, 0:S] / S
    g = np.stack([255 * x, 60 + 120 * (1 - y), 255 * (1 - x)], -1).astype(np.uint8)
    return ImageChops.screen(foto(), Image.fromarray(g, "RGB").point(lambda v: int(v * .75)))


@arte("aurea.color.cube_lut")
def _():
    a = np.asarray(foto()).astype(float) / 255
    l = a.mean(-1, keepdims=True)
    q = np.clip((a - .02) * 1.35, 0, 1) ** .82
    q = q * (1 - .35) + .35 * (l * np.array([1.45, 1.05, .62]) + (1 - l) * np.array([.02, .16, .20]))
    return metade(foto(), Image.fromarray((np.clip(q, 0, 1) * 255).astype(np.uint8), "RGB"))


@arte("aurea.distort.smear_mask_reference")
def _():
    a = np.asarray(foto())
    y, x = np.mgrid[0:S, 0:S].astype(float)
    cx, cy, r = 118 * K, 150 * K, 46 * K
    f = np.clip(1 - np.hypot(x - cx - 34 * K, y - cy + 26 * K) / (r * 1.7), 0, 1) ** 1.2
    sx = np.clip(x - 44 * K * f, 0, S - 1).astype(int); sy = np.clip(y + 34 * K * f, 0, S - 1).astype(int)
    im = Image.fromarray(a[sy, sx], "RGB"); d = ImageDraw.Draw(im)
    disco(d, 118, 150, 30, None, OURO, 3); disco(d, 160, 116, 30, None, AZUL, 3)
    linha(d, [(128, 142), (150, 124)], CLARO, 4)
    return im


# --- Camadas, 3D e quadros (01/01/2027) ------------------------------------------
@arte("aurea.light.scene_flare")
def _():
    a = np.asarray(foto()).astype(float) * .78
    y, x = np.mgrid[0:S, 0:S] / K
    fx, fy = 196.0, 54.0
    r = np.hypot(x - fx, y - fy)
    luz = 255 * np.exp(-(r / 15) ** 2)[..., None] * np.array([1, .98, .92]) + 190 * np.exp(-r / 34)[..., None] * np.array([1, .74, .42])
    luz += 170 * (np.exp(-np.abs(y - fy) / 1.6) * np.exp(-np.abs(x - fx) / 78))[..., None] * np.array([.55, .78, 1])
    for t, raio, cor in ((.55, 12, (.5, .8, 1)), (.95, 22, (1, .62, .3)), (1.35, 9, (.5, 1, .7)), (1.7, 30, (.5, .6, 1))):
        q = np.hypot(x - fx - (128 - fx) * t, y - fy - (128 - fy) * t)
        luz += 62 * np.clip((raio - q) / 2, 0, 1)[..., None] * (.45 + .55 * np.clip(q / raio, 0, 1))[..., None] * np.array(cor)
    return Image.fromarray(np.clip(a + luz, 0, 255).astype(np.uint8), "RGB")


def quadros(celulas):
    im = fundo(); d = ImageDraw.Draw(im)
    for x0, y0, x1, y1, usada in celulas:
        if usada:
            w, h = int((x1 - x0) * K), int((y1 - y0) * K); lado = max(w, h)
            f = foto(lado).crop(((lado - w) // 2, 0, (lado - w) // 2 + w, h))
            m = Image.new("L", (w, h), 0); ImageDraw.Draw(m).rounded_rectangle([0, 0, w - 1, h - 1], 9 * K, fill=255)
            im.paste(f, (int(x0 * K), int(y0 * K)), m)
        else:
            caixa(d, x0, y0, x1, y1, (46, 58, 88), 9)
    return im


@arte("aurea.layout.grid_builder")
def _():
    return quadros([(20, 20, 150, 150, 1), (160, 20, 236, 80, 1), (160, 90, 236, 150, 1), (20, 160, 90, 236, 1), (100, 160, 236, 236, 1)])


@arte("aurea.layout.grid_item")
def _():
    im = quadros([(20, 20, 124, 124, 0), (132, 20, 236, 124, 1), (20, 132, 124, 236, 0), (132, 132, 236, 236, 0)])
    caixa(ImageDraw.Draw(im), 132, 20, 236, 124, None, 9, AZUL, 5)
    return im


@arte("aurea.tool.tracking")
def _():
    im = ImageEnhance.Brightness(foto()).enhance(.72); d = ImageDraw.Draw(im)
    pts = [(38, 196), (62, 168), (84, 150), (104, 126), (126, 104)]
    linha(d, pts, OURO, 3)
    for x, y in pts[:-1]:
        disco(d, x, y, 5, OURO)
    x, y, r = 126, 104, 38
    for sx in (-1, 1):
        for sy in (-1, 1):
            linha(d, [(x + sx * r, y + sy * (r - 16)), (x + sx * r, y + sy * r), (x + sx * (r - 16), y + sy * r)], AZUL, 5)
    linha(d, [(x - 9, y), (x + 9, y)], CLARO, 3); linha(d, [(x, y - 9), (x, y + 9)], CLARO, 3)
    return im


@arte("aurea.tool.camera_track")
def _():
    im = ImageEnhance.Brightness(foto()).enhance(.72); d = ImageDraw.Draw(im)
    r = np.random.default_rng(5)
    for i, (x, y) in enumerate(r.uniform(18, 238, (34, 2))):
        cor = (AZUL, VERDE, OURO, ROSA)[i % 4]; t = 3.5 + 3.5 * y / 256
        linha(d, [(x - t, y - t), (x + t, y + t)], cor, 2.6); linha(d, [(x - t, y + t), (x + t, y - t)], cor, 2.6)
    for k in range(6):
        t = (k / 5) ** 1.7
        linha(d, [(0, 172 + 84 * t), (256, 172 + 84 * t)], (150, 196, 232), 1.6)
    for k in range(-5, 6):
        linha(d, [(128 + k * 16, 172), (128 + k * 52, 256)], (150, 196, 232), 1.6)
    return im


@arte("aurea.key.set_matte", "aurea.composite.matte_ops_comp", "aurea.composite.matte_ops_edges")
def _():
    m = Image.new("L", (S, S), 0); d = ImageDraw.Draw(m)
    d.polygon([((128 + (124 if i % 2 == 0 else 78) * math.sin(i * math.pi / 5)) * K, (120 - (124 if i % 2 == 0 else 78) * math.cos(i * math.pi / 5)) * K) for i in range(10)], fill=255)
    im = xadrez(); im.paste(foto(), (0, 0), m.filter(ImageFilter.GaussianBlur(K)))
    return im


def duas(mistura):
    """Duas camadas que se cruzam: a foto e um cartão de cor."""
    im = fundo(); a = foto(150 * K); b = np.zeros((150 * K, 150 * K, 3))
    t = np.linspace(0, 1, 150 * K)
    b[...] = np.array([64, 196, 255]) * (1 - t)[:, None, None] + np.array([255, 84, 148]) * t[:, None, None]
    im.paste(a, (18 * K, 18 * K)); base = np.asarray(im).astype(float)
    p = slice(88 * K, 238 * K); q = base.copy(); q[p, p] = b
    dentro = slice(88 * K, 168 * K); corte = slice(0, 80 * K)
    q[dentro, dentro] = mistura(base[dentro, dentro] / 255, b[corte, corte] / 255) * 255
    return Image.fromarray(np.clip(q, 0, 255).astype(np.uint8), "RGB")


@arte("aurea.composite.layer_blend_modes")
def _():
    return duas(lambda a, b: 1 - (1 - a) * (1 - b))


@arte("aurea.composite.math_ops_layers")
def _():
    im = duas(lambda a, b: np.abs(a - b)); d = ImageDraw.Draw(im)
    for x, y, g in ((206, 46, "+"), (48, 210, "x")):
        disco(d, x, y, 20, (46, 58, 88))
        for u, v in (((1, 0), (0, 1)) if g == "+" else ((.72, .72), (.72, -.72))):
            linha(d, [(x - 10 * u, y - 10 * v), (x + 10 * u, y + 10 * v)], CLARO, 5)
    return im


@arte("aurea.composite.z_comp_depth")
def _():
    im = fundo(); d = ImageDraw.Draw(im)
    disco(d, 150, 96, 62, OURO)
    cola(im, pessoa(196), 128, 158)
    disco(d, 62, 196, 38, AZUL)
    return im


@arte("aurea.composite.edge_flash_light")
def _():
    y, x = np.mgrid[0:S, 0:S] / S
    luz = np.exp(-(((x - .72) / .42) ** 2 + ((y - .3) / .42) ** 2))[..., None]
    f = luz * np.array([255, 196, 120]) + (1 - luz) * np.array([70, 34, 60])
    im = Image.fromarray(f.astype(np.uint8), "RGB"); m = mascara(); im.paste(foto(), (0, 0), m)
    borda = ImageChops.subtract(m, m.filter(ImageFilter.GaussianBlur(11 * K)).point(lambda v: int(v * .92)))
    a = np.asarray(im).astype(float); k = np.asarray(borda)[..., None] / 255 * 2.1
    return Image.fromarray(np.clip(a + f * k * np.asarray(m)[..., None] / 255, 0, 255).astype(np.uint8), "RGB")


@arte("aurea.rig.face")
def _():
    im = ImageEnhance.Brightness(foto()).enhance(.72); d = ImageDraw.Draw(im)
    p = {"topo": (136, 12), "te": (106, 24), "td": (166, 38), "se": (110, 40), "sm": (135, 44), "sd": (160, 54),
         "oe": (115, 55), "om": (136, 62), "od": (151, 66), "n": (136, 84), "le": (114, 92), "lc": (130, 92), "ld": (146, 100), "lb": (128, 107),
         "fe": (96, 56), "fd": (166, 72), "me": (98, 92), "md": (158, 104), "q": (124, 134), "qe": (106, 118), "qd": (144, 128)}
    ligas = ("topo te|topo td|topo sm|te se|td sd|se sm|sm sd|te fe|td fd|se oe|sm om|sd od|oe om|om od|fe oe|od fd|om n|oe n|od n|"
             "fe me|fd md|n le|n lc|n ld|le lc|lc ld|le lb|ld lb|me le|md ld|me qe|md qd|qe q|qd q|lb q|qe le|qd ld")
    for a, b in (x.split() for x in ligas.split("|")):
        linha(d, [p[a], p[b]], (120, 206, 255), 1.5)
    for k, (x, y) in p.items():
        disco(d, x, y, 3.4, ROSA if k[0] == "l" else OURO if k[0] == "s" else AZUL)
    return im


@arte("aurea.rig.part")
def _():
    im = ImageEnhance.Brightness(foto()).enhance(.55); d = ImageDraw.Draw(im)
    for (x0, y0, x1, y1), cor in (((100, 46, 130, 62), AZUL), ((138, 58, 162, 72), AZUL), ((112, 84, 148, 110), ROSA), ((108, 28, 138, 43), OURO), ((142, 43, 164, 55), OURO)):
        p = foto().crop((x0 * K, y0 * K, x1 * K, y1 * K)); im.paste(p, (x0 * K, y0 * K)); caixa(d, x0, y0, x1, y1, None, 6, cor, 4)
    return im


@arte("aurea.ai.depth_relief")
def _():
    im = fundo((66, 78, 108), (18, 24, 40)); f = foto(214 * K)
    im.paste(perspectiva(f, [(34, 30), (204, 50), (204, 222), (34, 242)]).convert("RGB"), (0, 0), perspectiva(Image.new("RGBA", f.size, (255, 255, 255, 255)), [(34, 30), (204, 50), (204, 222), (34, 242)]).getchannel("A"))
    v = pessoa(208); s = Image.new("RGBA", v.size, (0, 0, 0, 255)); s.putalpha(v.getchannel("A").filter(ImageFilter.GaussianBlur(7 * K)))
    cola(im, s, 134, 148, alfa=.6); cola(im, v, 156, 136)
    return im


@arte("aurea.shape3d.cloud")
def _():
    y, x = np.mgrid[0:S, 0:S] / K
    f = np.linspace(0, 1, S)[:, None, None]; a = np.array([36, 92, 168]) * (1 - f) + np.array([150, 200, 238]) * f
    a = np.broadcast_to(a, (S, S, 3)).copy(); r = np.random.default_rng(3)
    bolas3 = [(128 + 78 * math.cos(t) * q, 138 + 34 * math.sin(t) * q - 26 * (1 - q), 14 + 30 * (1 - .55 * q)) for t, q in zip(r.uniform(0, 6.28, 150), r.uniform(0, 1, 150) ** .6)]
    for cx, cy, rr in sorted(bolas3, key=lambda b: -b[1]):
        h = np.hypot(x - cx, y - cy) / rr
        m = np.clip((1 - h) * 2.2, 0, 1)[..., None] * .62
        t = np.clip(.5 + ((cy - y) * .8 + (cx - x) * .35) / rr * .5 + (150 - cy) / 130, 0, 1)[..., None]
        a = a * (1 - m) + (np.array([140, 158, 192]) * (1 - t) + np.array([255, 253, 248]) * t) * m
    return Image.fromarray(np.clip(a, 0, 255).astype(np.uint8), "RGB")


@arte("aurea.blur.deband_diffuse")
def _():
    y, x = np.mgrid[0:S, 0:S] / S
    t = np.clip(np.hypot(x - .5, y - 1.05) / 1.1, 0, 1)
    def cor(t):
        return Image.fromarray((np.array([255, 150, 92]) * (1 - t)[..., None] + np.array([26, 30, 84]) * t[..., None]).astype(np.uint8), "RGB")
    return metade(cor(np.floor(t * 9) / 8.5), cor(t))


def luzes(antes, depois):
    """Seis quadros: em cima a luz pisca; embaixo, como o efeito deixa."""
    im = fundo()
    for y, valores in ((74, antes), (182, depois)):
        for i, v in enumerate(valores):
            f = ImageEnhance.Brightness(foto(76 * K).crop((20 * K, 0, 54 * K, 76 * K))).enhance(v)
            m = Image.new("L", f.size, 0); ImageDraw.Draw(m).rounded_rectangle([0, 0, f.width - 1, f.height - 1], 5 * K, fill=255)
            im.paste(f, (int((20 + i * 36.4) * K), (y - 38) * K), m)
    return im


PISCA = (1.0, .42, 1.55, .6, 1.4, .48)


@arte("aurea.time.flicker_light")
def _():
    return luzes((1.05,) * 6, PISCA)


@arte("aurea.time.flicker_remove_level", "aurea.time.flicker_remove_color", "aurea.time.flicker_remove_matte", "aurea.time.flicker_remove_matte_color")
def _():
    return luzes(PISCA, (1.05,) * 6)


@arte("aurea.time.flicker_match_level", "aurea.time.flicker_match_color", "aurea.time.flicker_match_matte", "aurea.time.flicker_match_matte_color")
def _():
    return luzes((.55,) * 6, (1.25,) * 6)


CORES6 = [AZUL, VERDE, OURO, (255, 140, 90), ROSA, (170, 130, 255)]


def ordem(o):
    im = fundo(); d = ImageDraw.Draw(im)
    tira(d, 78, CORES6, "123456"); tira(d, 178, [CORES6[i] for i in o], [str(i + 1) for i in o])
    return im


@arte("aurea.time.freeze_frames")
def _():
    return ordem([0, 1, 2, 2, 2, 2])


@arte("aurea.time.get_frame")
def _():
    return ordem([2] * 6)


@arte("aurea.time.jitter_frames")
def _():
    return ordem([1, 0, 3, 1, 5, 3])


@arte("aurea.time.reverse_clip")
def _():
    return ordem([5, 4, 3, 2, 1, 0])


@arte("aurea.time.reverse_edits")
def _():
    return ordem([2, 1, 0, 5, 4, 3])


@arte("aurea.time.repair_frames")
def _():
    im = fundo(); d = ImageDraw.Draw(im)
    tira(d, 78, [c if i != 3 else (46, 58, 88) for i, c in enumerate(CORES6)], "123 56"); tira(d, 178, CORES6, "123456")
    linha(d, [(140, 70), (152, 86)], ROSA, 4); linha(d, [(152, 70), (140, 86)], ROSA, 4)
    caixa(d, 128, 150, 164, 206, None, 7, CLARO, 4)
    return im


@arte("aurea.time.cut_to_dissolve")
def _():
    im = fundo(); d = ImageDraw.Draw(im)
    for y, macia in ((78, 0), (178, 1)):
        for x in range(20 * K, 236 * K):
            t = (x / K - 128) / 44 + .5; t = min(1, max(0, t)) if macia else float(x / K > 128)
            d.line([(x, (y - 30) * K), (x, (y + 30) * K)], fill=tuple(int(a + (b - a) * t) for a, b in zip(AZUL, ROSA)))
    linha(d, [(128, 42), (128, 114)], CLARO, 3)
    return im


@arte("aurea.transition.flutter_cut_frames")
def _():
    im = fundo()
    for i in range(6):
        f = foto(150 * K).crop((40 * K, 0, 74 * K, 150 * K))
        f = f if i in (0, 1, 3) else Image.blend(f.convert("L").convert("RGB"), Image.new("RGB", f.size, ROSA), .55)
        m = Image.new("L", f.size, 0); ImageDraw.Draw(m).rounded_rectangle([0, 0, f.width - 1, f.height - 1], 6 * K, fill=255)
        im.paste(f, (int((20 + i * 36.4) * K), 53 * K), m)
    return im


@arte("aurea.stylize.zfog_linear_depth", "aurea.stylize.zfog_exponential_depth")
def _():
    a = np.asarray(foto()).astype(float); m = np.asarray(mascara().filter(ImageFilter.GaussianBlur(2 * K)))[..., None] / 255
    y = np.linspace(1, .62, S)[:, None, None]; q = (1 - m) * .84 * y + m * .1
    return Image.fromarray((a * (1 - q) + np.array([186, 200, 222]) * q).astype(np.uint8), "RGB")


def mascara_cpp():
    """O recorte que as cenas Cutout/Green/... usam, em JPEG cinza."""
    buf = io.BytesIO(); mascara(N).save(buf, "JPEG", quality=92, optimize=True)
    b = buf.getvalue()
    return "constexpr u8 kMask[]{\n" + ",\n".join(",".join(str(v) for v in b[k:k + 1000]) for k in range(0, len(b), 1000)) + "};\n"


def main():
    ver = Path(sys.argv[1]) if len(sys.argv) > 1 else None
    partes, linhas, total = [], [], 0
    prontas: dict = {}
    for i, (chave, f) in enumerate(sorted(ARTE.items())):
        if f not in prontas:
            im = f().convert("RGB").resize((N, N), Image.LANCZOS)
            buf = io.BytesIO(); im.save(buf, "JPEG", quality=80, optimize=True)
            b = buf.getvalue(); total += len(b)
            prontas[f] = f"kArt{len(prontas)}"
            corpo = ",\n".join(",".join(str(v) for v in b[k:k + 1000]) for k in range(0, len(b), 1000))
            partes.append(f"constexpr u8 {prontas[f]}[]{{\n{corpo}}};")
            if ver:
                ver.mkdir(parents=True, exist_ok=True); im.save(ver / f"{chave}.png")
        linhas.append(f'    {{"{chave}", {prontas[f]}}},')
    SAIDA.write_text(
        "// GERADO por tools/gerar_imagens_efeitos.py: não edite à mão.\n#include \"EffectThumbnails.hpp\"\n\n#include <iterator>\n\n"
        "namespace aurea {\nnamespace {\n" + "\n".join(partes) +
        "\n\nstruct Art { std::string_view key; std::span<const u8> jpeg; };\nconstexpr Art kArt[]{\n" + "\n".join(linhas) +
        "\n};\n" + mascara_cpp() + "} // namespace\n\nstd::span<const u8> effect_thumb_mask() noexcept { return kMask; }\n\nstd::span<const u8> effect_thumb_art(std::string_view key) noexcept {\n"
        "    for (const Art& a : kArt) if (a.key == key) return a.jpeg;\n    return {};\n}\n\n"
        "u32 effect_thumb_art_count() noexcept { return static_cast<u32>(std::size(kArt)); }\n} // namespace aurea\n",
        encoding="utf-8", newline="\n")
    print(len(ARTE), "efeitos,", len(prontas), "imagens,", total // 1024, "KB")


if __name__ == "__main__":
    main()
