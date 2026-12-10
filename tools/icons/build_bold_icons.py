"""Ícones encorpados da UI v2 (barra de reprodução e painel da camada).

Uma fonte só para as duas plataformas: cada ícone é uma lista de partes na
caixa 24 × 24 (y para baixo), e cada parte tem um estilo:

  line  traço grosso (LINE_W), pontas e cantos redondos
  dash  o mesmo traço, tracejado (o trecho que sai / o trecho novo)
  solid cheio, com a borda arredondada por um traço fino da mesma cor
  tone  cheio com a cor a TONE_ALPHA (o "volume" do ícone)
  dot   pontilhado redondo (um rastro)

Gera:
  android/app/src/main/java/com/aurea/aurea/ui/theme/AureaBoldIcons.kt
  engine/platform/ios/app/AureaBoldIcons.swift
  e, com --preview <png>, uma folha para conferir o desenho.

Desenho próprio do AUREA (nenhum ícone de outro app foi copiado).
Uso: python tools/icons/build_bold_icons.py [--preview saida.png]
"""
from __future__ import annotations

import math
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
KT_OUT = ROOT / "android/app/src/main/java/com/aurea/aurea/ui/theme/AureaBoldIcons.kt"
SWIFT_OUT = ROOT / "engine/platform/ios/app/AureaBoldIcons.swift"

LINE_W = 2.2
SOFT_W = 1.2
TONE_ALPHA = 0.34
DASH = (2.3, 2.5)
DOT = (0.01, 3.5)
K = 0.5522847498

# ---------------------------------------------------------------------------
# Construção dos caminhos (comandos absolutos: M, L, C, Z)
# ---------------------------------------------------------------------------


class P:
    def __init__(self):
        self.ops: list[tuple] = []

    def M(self, x, y):
        self.ops.append(("M", x, y)); return self

    def L(self, x, y):
        self.ops.append(("L", x, y)); return self

    def C(self, x1, y1, x2, y2, x, y):
        self.ops.append(("C", x1, y1, x2, y2, x, y)); return self

    def Q(self, cx, cy, x, y):
        x0, y0 = self.last()
        return self.C(x0 + 2 / 3 * (cx - x0), y0 + 2 / 3 * (cy - y0), x + 2 / 3 * (cx - x), y + 2 / 3 * (cy - y), x, y)

    def Z(self):
        self.ops.append(("Z",)); return self

    def last(self):
        for op in reversed(self.ops):
            if op[0] != "Z":
                return op[-2], op[-1]
        return 0.0, 0.0

    def poly(self, pts, close=False):
        self.M(*pts[0])
        for p in pts[1:]:
            self.L(*p)
        if close:
            self.Z()
        return self

    def arc(self, cx, cy, r, a0, a1, move=True):
        """Arco em graus (y para baixo: ângulo crescente = sentido horário na tela)."""
        n = max(1, math.ceil(abs(a1 - a0) / 90 - 1e-9))
        step = (a1 - a0) / n
        t0 = math.radians(a0)
        if move:
            self.M(cx + r * math.cos(t0), cy + r * math.sin(t0))
        else:
            self.L(cx + r * math.cos(t0), cy + r * math.sin(t0))
        for i in range(n):
            s = math.radians(a0 + step * i)
            e = math.radians(a0 + step * (i + 1))
            k = 4 / 3 * math.tan((e - s) / 4) * r
            p0 = (cx + r * math.cos(s), cy + r * math.sin(s))
            p3 = (cx + r * math.cos(e), cy + r * math.sin(e))
            self.C(p0[0] - k * math.sin(s), p0[1] + k * math.cos(s),
                   p3[0] + k * math.sin(e), p3[1] - k * math.cos(e), *p3)
        return self


def circle(cx, cy, r):
    return P().arc(cx, cy, r, 0, 360).Z()


def rrect(x, y, w, h, r):
    r = min(r, w / 2, h / 2)
    k = r * K
    p = P().M(x + r, y).L(x + w - r, y)
    p.C(x + w - r + k, y, x + w, y + r - k, x + w, y + r).L(x + w, y + h - r)
    p.C(x + w, y + h - r + k, x + w - r + k, y + h, x + w - r, y + h).L(x + r, y + h)
    p.C(x + r - k, y + h, x, y + h - r + k, x, y + h - r).L(x, y + r)
    p.C(x, y + r - k, x + r - k, y, x + r, y).Z()
    return p


def star4(cx, cy, r, pinch=0.16):
    """Brilho de 4 pontas com os lados curvos para dentro."""
    c = r * pinch
    p = P().M(cx, cy - r)
    p.Q(cx + c, cy - c, cx + r, cy)
    p.Q(cx + c, cy + c, cx, cy + r)
    p.Q(cx - c, cy + c, cx - r, cy)
    p.Q(cx - c, cy - c, cx, cy - r)
    return p.Z()


def mirror(path: P) -> P:
    out = P()
    for op in path.ops:
        if op[0] == "Z":
            out.ops.append(op)
        else:
            vals = list(op[1:])
            for i in range(0, len(vals), 2):
                vals[i] = 24 - vals[i]
            out.ops.append((op[0], *vals))
    return out


def mirror_parts(parts):
    return [(s, mirror(p)) for s, p in parts]


# ---------------------------------------------------------------------------
# Os ícones
# ---------------------------------------------------------------------------

ICONS: dict[str, list[tuple[str, P]]] = {}


def icon(name):
    def deco(fn):
        ICONS[name] = fn()
        return fn
    return deco


# --- Barra de reprodução ---------------------------------------------------

@icon("Undo")
def _undo():
    return [
        ("line", P().poly([(8.6, 3.4), (4, 8), (8.6, 12.6)])),
        ("line", P().M(4.6, 8).L(14, 8).C(17.3, 8, 20, 10.7, 20, 14).C(20, 17.3, 17.3, 20, 14, 20).L(9.5, 20)),
    ]


ICONS["Redo"] = mirror_parts(ICONS["Undo"])


@icon("Previous")
def _prev():
    return [
        ("solid", rrect(3.8, 4.6, 3.2, 14.8, 1.4)),
        ("solid", P().poly([(19.6, 5.4), (9.6, 12), (19.6, 18.6)], close=True)),
    ]


ICONS["Next"] = mirror_parts(ICONS["Previous"])


@icon("Play")
def _play():
    return [("solid", P().poly([(7.2, 4.8), (19.6, 12), (7.2, 19.2)], close=True))]


@icon("Pause")
def _pause():
    return [("solid", rrect(5.8, 4.6, 4.4, 14.8, 1.7)), ("solid", rrect(13.8, 4.6, 4.4, 14.8, 1.7))]


def _bookmark_path():
    return P().M(6, 5.6).C(6, 4.4, 6.9, 3.5, 8.1, 3.5).L(15.9, 3.5).C(17.1, 3.5, 18, 4.4, 18, 5.6) \
        .L(18, 20.4).L(12, 16.2).L(6, 20.4).Z()


@icon("Bookmark")
def _bookmark():
    return [("tone", _bookmark_path()), ("line", _bookmark_path())]


@icon("BookmarkFill")
def _bookmark_fill():
    return [("solid", _bookmark_path())]


@icon("Copy")
def _copy():
    front = rrect(8.6, 8.6, 12, 12, 2.6)
    return [
        ("line", P().M(3.6, 13.4).L(3.6, 6.2).C(3.6, 4.76, 4.76, 3.6, 6.2, 3.6).L(13.4, 3.6)),
        ("tone", front), ("line", rrect(8.6, 8.6, 12, 12, 2.6)),
    ]


@icon("Sidebar")
def _sidebar():
    return [
        ("tone", P().M(9.6, 4.5).L(6, 4.5).C(4.34, 4.5, 3, 5.84, 3, 7.5).L(3, 16.5).C(3, 18.16, 4.34, 19.5, 6, 19.5).L(9.6, 19.5).Z()),
        ("line", rrect(3, 4.5, 18, 15, 3)),
        ("line", P().M(9.6, 4.5).L(9.6, 19.5)),
    ]


# --- Painel da camada: fileira de cima --------------------------------------

@icon("Close")
def _close():
    return [("line", P().M(6.2, 6.2).L(17.8, 17.8)), ("line", P().M(17.8, 6.2).L(6.2, 17.8))]


@icon("Speed")
def _speed():
    face = P().arc(12, 14.2, 8.6, 150, 390).Z()
    return [
        ("tone", face),
        ("line", P().arc(12, 14.2, 8.6, 150, 390)),
        ("line", P().M(12, 14.2).L(16.4, 9.2)),
        ("solid", circle(12, 14.2, 2.1)),
    ]


def _speaker_body():
    return P().M(3.8, 9.4).C(3.8, 8.6, 4.4, 8, 5.2, 8).L(7.9, 8).L(12.1, 4.5).C(12.8, 3.9, 13.8, 4.4, 13.8, 5.3) \
        .L(13.8, 18.7).C(13.8, 19.6, 12.8, 20.1, 12.1, 19.5).L(7.9, 16).L(5.2, 16).C(4.4, 16, 3.8, 15.4, 3.8, 14.6).Z()


@icon("Speaker")
def _speaker():
    return [
        ("solid", _speaker_body()),
        ("line", P().arc(13.8, 12, 3.6, -48, 48)),
        ("line", P().arc(13.8, 12, 7.2, -50, 50)),
    ]


@icon("SpeakerMute")
def _speaker_mute():
    return [
        ("solid", _speaker_body()),
        ("line", P().M(16.6, 9.4).L(21.2, 14.6)),
        ("line", P().M(21.2, 9.4).L(16.6, 14.6)),
    ]


# --- Fileira de tempo (aparar, dividir, mover, esticar) ----------------------

def _playhead(x):
    return [
        ("line", P().M(x, 4.6).L(x, 21)),
        ("solid", P().poly([(x - 2.4, 2.6), (x + 2.4, 2.6), (x, 5.4)], close=True)),
    ]


def _clip(x0, x1):
    return [("solid", rrect(x0, 7.6, x1 - x0, 8.8, 2))]


@icon("TrimStart")
def _trim_start():
    return [("dash", rrect(2.4, 7.5, 6.8, 9, 2))] + _clip(14.8, 21.6) + _playhead(12)


@icon("Split")
def _split():
    return _clip(2.4, 9.2) + _clip(14.8, 21.6) + _playhead(12)


ICONS["TrimEnd"] = mirror_parts(ICONS["TrimStart"])


@icon("MoveStart")
def _move_start():
    return _playhead(3.4) + _clip(12.6, 21.6) + [
        ("line", P().M(10.4, 12).L(6.4, 12)),
        ("line", P().poly([(8.7, 9.6), (6.3, 12), (8.7, 14.4)])),
    ]


@icon("ExtendStart")
def _extend_start():
    return _playhead(3.4) + _clip(12.6, 21.6) + [
        ("dash", P().M(12.6, 7.5).L(8, 7.5).C(6.9, 7.5, 6, 8.4, 6, 9.5).L(6, 14.5).C(6, 15.6, 6.9, 16.5, 8, 16.5).L(12.6, 16.5)),
    ]


ICONS["MoveEnd"] = mirror_parts(ICONS["MoveStart"])
ICONS["ExtendEnd"] = mirror_parts(ICONS["ExtendStart"])


# --- Painel da camada: a grade ---------------------------------------------

@icon("ColorFill")
def _color_fill():
    a, b, c, d = (3.2, 11.4), (10.6, 4), (18, 11.4), (10.6, 18.8)
    return [
        ("tone", P().poly([a, c, d], close=True)),
        ("line", P().poly([a, b, c, d], close=True)),
        ("solid", P().M(20.3, 13).C(20.3, 13, 22.5, 15.9, 22.5, 17.4).C(22.5, 18.6, 21.5, 19.6, 20.3, 19.6)
         .C(19.1, 19.6, 18.1, 18.6, 18.1, 17.4).C(18.1, 15.9, 20.3, 13, 20.3, 13).Z()),
    ]


@icon("BorderShadow")
def _border_shadow():
    shadow = P().M(16, 8.2).L(18, 8.2).C(19.38, 8.2, 20.5, 9.32, 20.5, 10.7).L(20.5, 18).C(20.5, 19.38, 19.38, 20.5, 18, 20.5) \
        .L(10.7, 20.5).C(9.32, 20.5, 8.2, 19.38, 8.2, 18).L(8.2, 16).L(13, 16).C(14.66, 16, 16, 14.66, 16, 13).Z()
    return [("tone", shadow), ("tone", shadow), ("line", rrect(3.5, 3.5, 12.5, 12.5, 3))]


@icon("BlendOpacity")
def _blend():
    return [
        ("solid", P().arc(12, 12, 8.6, 90, 270).Z()),
        ("tone", P().arc(12, 12, 8.6, 270, 450).Z()),
        ("line", circle(12, 12, 8.6)),
    ]


@icon("Mask")
def _mask():
    return [("tone", rrect(3.5, 3.5, 17, 17, 4.2)), ("line", rrect(3.5, 3.5, 17, 17, 4.2)), ("solid", circle(12, 12, 4.4))]


@icon("MoveTransform")
def _move():
    heads = [
        [(12, 2), (15, 5.6), (9, 5.6)],
        [(12, 22), (9, 18.4), (15, 18.4)],
        [(2, 12), (5.6, 9), (5.6, 15)],
        [(22, 12), (18.4, 15), (18.4, 9)],
    ]
    return [("line", P().M(12, 5).L(12, 19)), ("line", P().M(5, 12).L(19, 12))] + \
        [("solid", P().poly(h, close=True)) for h in heads] + [("tone", circle(12, 12, 3.4))]


@icon("MotionSculpt")
def _sculpt():
    return [
        ("dot", P().M(3.4, 20.4).C(8.6, 20.4, 8.4, 12.6, 12.6, 10.8)),
        ("tone", circle(17, 7.6, 5.4)),
        ("solid", circle(17, 7.6, 3.4)),
    ]


@icon("EditText")
def _edit_text():
    return [
        ("line", P().M(3.8, 7.2).L(3.8, 5).L(15.6, 5).L(15.6, 7.2)),
        ("line", P().M(9.7, 5).L(9.7, 19.4)),
        ("line", P().M(7.4, 19.4).L(12, 19.4)),
        ("line", P().M(19.6, 6.4).L(19.6, 19.6)),
        ("line", P().M(17.6, 5).C(18.7, 5, 19.6, 5.6, 19.6, 6.4).C(19.6, 5.6, 20.5, 5, 21.6, 5)),
        ("line", P().M(17.6, 21).C(18.7, 21, 19.6, 20.4, 19.6, 19.6).C(19.6, 20.4, 20.5, 21, 21.6, 21)),
    ]


@icon("EditPoints")
def _edit_points():
    return [
        ("line", P().M(4.5, 18.5).C(9, 5, 15, 19, 19.5, 5.5)),
        ("line", P().M(12, 12).L(16.6, 9.2)),
        ("solid", rrect(2.3, 16.3, 4.4, 4.4, 1.1)),
        ("solid", rrect(17.3, 3.3, 4.4, 4.4, 1.1)),
        ("solid", circle(12, 12, 2.2)),
        ("solid", circle(17.2, 8.8, 1.3)),
    ]


@icon("EditDrawing")
def _edit_drawing():
    body = P().poly([(14.8, 4.4), (19.6, 9.2), (9.2, 19.6), (3.6, 20.4), (4.4, 14.8)], close=True)
    return [("tone", body), ("line", P().poly([(14.8, 4.4), (19.6, 9.2), (9.2, 19.6), (3.6, 20.4), (4.4, 14.8)], close=True)),
            ("line", P().M(12.8, 6.4).L(17.6, 11.2))]


@icon("EditShape")
def _edit_shape():
    return [("tone", circle(15.4, 15.4, 5.4)), ("line", circle(15.4, 15.4, 5.4)), ("line", rrect(3.4, 3.4, 10.6, 10.6, 2.4))]


@icon("Group")
def _group():
    top = P().poly([(12, 3.4), (20.6, 8), (12, 12.6), (3.4, 8)], close=True)
    return [
        ("tone", top), ("line", P().poly([(12, 3.4), (20.6, 8), (12, 12.6), (3.4, 8)], close=True)),
        ("line", P().poly([(3.4, 12.2), (12, 16.8), (20.6, 12.2)])),
        ("line", P().poly([(3.4, 16.2), (12, 20.8), (20.6, 16.2)])),
    ]


@icon("Camera")
def _camera():
    return [
        ("line", rrect(2.5, 6.6, 19, 13.4, 3)),
        ("line", P().M(8, 6.6).L(9.3, 4.4).L(14.7, 4.4).L(16, 6.6)),
        ("tone", circle(12, 13.3, 4)), ("line", circle(12, 13.3, 4)),
        ("solid", circle(18.1, 9.6, 1.1)),
    ]


@icon("Light")
def _light():
    bulb = P().arc(12, 9.4, 6.4, 135, 405).L(14.8, 16.6).L(9.2, 16.6).Z()
    return [
        ("tone", bulb), ("line", P().arc(12, 9.4, 6.4, 135, 405).L(14.8, 16.6).L(9.2, 16.6).Z()),
        ("line", P().M(9.4, 19.3).L(14.6, 19.3)),
        ("line", P().M(10.4, 21.6).L(13.6, 21.6)),
    ]


@icon("Particles")
def _particles():
    return [
        ("solid", star4(12.4, 11.6, 4.2)),
        ("solid", circle(5.6, 6.4, 2.2)),
        ("solid", circle(18.6, 5.2, 1.5)),
        ("solid", circle(19, 16.6, 2.4)),
        ("solid", circle(7.6, 18.4, 1.6)),
        ("solid", circle(3.8, 13, 1.1)),
    ]


@icon("Material")
def _material():
    top = P().poly([(12, 2.8), (20.2, 7.4), (12, 12), (3.8, 7.4)], close=True)
    return [
        ("tone", top),
        ("line", P().poly([(12, 2.8), (20.2, 7.4), (20.2, 16.6), (12, 21.2), (3.8, 16.6), (3.8, 7.4)], close=True)),
        ("line", P().poly([(3.8, 7.4), (12, 12), (20.2, 7.4)])),
        ("line", P().M(12, 12).L(12, 21.2)),
    ]


@icon("Presets")
def _presets():
    return [
        ("line", P().M(3.8, 20.2).L(13, 11)),
        ("solid", star4(16.6, 7.4, 4.6)),
        ("solid", star4(7.6, 4.6, 2.3)),
        ("solid", star4(20.2, 15.4, 2)),
    ]


@icon("Effects")
def _effects():
    return [
        ("tone", star4(9.8, 13.2, 7.6, 0.2)),
        ("line", star4(9.8, 13.2, 7.6, 0.2)),
        ("solid", star4(18.4, 5.6, 3.6)),
        ("solid", star4(19, 17.4, 2.3)),
    ]


@icon("CutTransition")
def _cut_transition():
    left = P().M(10.2, 19).L(6, 19).C(4.34, 19, 3, 17.66, 3, 16).L(3, 8).C(3, 6.34, 4.34, 5, 6, 5).L(13.8, 5).Z()
    return [("tone", left), ("line", rrect(3, 5, 18, 14, 3)), ("line", P().M(13.8, 5).L(10.2, 19))]


@icon("Ungroup")
def _ungroup():
    cells = [rrect(x, y, 7.6, 7.6, 2) for x, y in ((3.2, 3.2), (13.2, 3.2), (3.2, 13.2), (13.2, 13.2))]
    return [("tone", rrect(3.2, 3.2, 7.6, 7.6, 2))] + [("line", c) for c in cells]


# ---------------------------------------------------------------------------
# Saída
# ---------------------------------------------------------------------------

STYLES = {"line": 0, "dash": 1, "solid": 2, "tone": 3, "dot": 4}


def encode(path: P) -> list[float]:
    out: list[float] = []
    for op in path.ops:
        code = {"M": 0, "L": 1, "C": 2, "Z": 3}[op[0]]
        out.append(code)
        out.extend(round(v, 3) for v in op[1:])
    return out


def num(v: float, suffix: str) -> str:
    s = f"{v:.3f}".rstrip("0").rstrip(".")
    if s in ("-0", ""):
        s = "0"
    return s + suffix


def lower_first(s: str) -> str:
    return s[0].lower() + s[1:]


def kotlin() -> str:
    names = list(ICONS)
    lines = [
        "package com.aurea.aurea.ui.theme",
        "",
        "// GERADO por tools/icons/build_bold_icons.py. Não edite à mão: mude o script e rode de novo.",
        "",
        "import androidx.compose.foundation.Canvas",
        "import androidx.compose.foundation.layout.size",
        "import androidx.compose.runtime.Composable",
        "import androidx.compose.ui.Modifier",
        "import androidx.compose.ui.geometry.Offset",
        "import androidx.compose.ui.graphics.Color",
        "import androidx.compose.ui.graphics.Path",
        "import androidx.compose.ui.graphics.PathEffect",
        "import androidx.compose.ui.graphics.StrokeCap",
        "import androidx.compose.ui.graphics.StrokeJoin",
        "import androidx.compose.ui.graphics.drawscope.Stroke",
        "import androidx.compose.ui.graphics.drawscope.scale",
        "import androidx.compose.ui.unit.Dp",
        "",
        "/**",
        " * UI v2: ícones encorpados (traço grosso, cantos redondos e meio-tom) da barra de",
        " * reprodução e do painel da camada. Mesma geometria do `AureaBoldIcons.swift`.",
        " */",
        "enum class BoldGlyph { " + ", ".join(names) + " }",
        "",
        "@Composable",
        "fun BoldIcon(glyph: BoldGlyph, size: Dp, tint: Color, modifier: Modifier = Modifier) {",
        "    val parts = BoldIconData.parts(glyph)",
        "    Canvas(modifier.size(size)) {",
        "        val k = this.size.minDimension / 24f",
        "        scale(k, k, pivot = Offset.Zero) {",
        "            for (p in parts) when (p.style) {",
        "                BoldIconData.LINE -> drawPath(p.path, tint, style = BoldIconData.Line)",
        "                BoldIconData.DASH -> drawPath(p.path, tint, style = BoldIconData.Dash)",
        "                BoldIconData.SOLID -> { drawPath(p.path, tint); drawPath(p.path, tint, style = BoldIconData.Soft) }",
        "                BoldIconData.DOT -> drawPath(p.path, tint, style = BoldIconData.Dot)",
        "                else -> drawPath(p.path, tint.copy(alpha = tint.alpha * BoldIconData.TONE_ALPHA))",
        "            }",
        "        }",
        "    }",
        "}",
        "",
        "internal class BoldPart(val style: Int, val path: Path)",
        "",
        "internal object BoldIconData {",
        "    const val LINE = 0",
        "    const val DASH = 1",
        "    const val SOLID = 2",
        "    const val DOT = 4",
        f"    const val TONE_ALPHA = {num(TONE_ALPHA, 'f')}",
        f"    val Line = Stroke({num(LINE_W, 'f')}, cap = StrokeCap.Round, join = StrokeJoin.Round)",
        f"    val Dash = Stroke({num(LINE_W, 'f')}, cap = StrokeCap.Round, join = StrokeJoin.Round, "
        f"pathEffect = PathEffect.dashPathEffect(floatArrayOf({num(DASH[0], 'f')}, {num(DASH[1], 'f')})))",
        f"    val Soft = Stroke({num(SOFT_W, 'f')}, join = StrokeJoin.Round)",
        f"    val Dot = Stroke({num(LINE_W, 'f')}, cap = StrokeCap.Round, join = StrokeJoin.Round, "
        f"pathEffect = PathEffect.dashPathEffect(floatArrayOf({num(DOT[0], 'f')}, {num(DOT[1], 'f')})))",
        "",
        "    private val cache = HashMap<BoldGlyph, List<BoldPart>>()",
        "",
        "    fun parts(g: BoldGlyph): List<BoldPart> = cache.getOrPut(g) {",
        "        raw(g).map { (style, ops) -> BoldPart(style, decode(ops)) }",
        "    }",
        "",
        "    /** 0 = M x y · 1 = L x y · 2 = C x1 y1 x2 y2 x y · 3 = Z */",
        "    private fun decode(o: FloatArray): Path = Path().apply {",
        "        var i = 0",
        "        while (i < o.size) {",
        "            when (o[i].toInt()) {",
        "                0 -> { moveTo(o[i + 1], o[i + 2]); i += 3 }",
        "                1 -> { lineTo(o[i + 1], o[i + 2]); i += 3 }",
        "                2 -> { cubicTo(o[i + 1], o[i + 2], o[i + 3], o[i + 4], o[i + 5], o[i + 6]); i += 7 }",
        "                else -> { close(); i += 1 }",
        "            }",
        "        }",
        "    }",
        "",
        "    private fun raw(g: BoldGlyph): List<Pair<Int, FloatArray>> = when (g) {",
    ]
    for name in names:
        lines.append(f"        BoldGlyph.{name} -> listOf(")
        for style, path in ICONS[name]:
            vals = ", ".join(num(v, "f") for v in encode(path))
            lines.append(f"            {STYLES[style]} to floatArrayOf({vals}),")
        lines.append("        )")
    lines += ["    }", "}", ""]
    return "\n".join(lines)


def swift() -> str:
    names = list(ICONS)
    lines = [
        "// GERADO por tools/icons/build_bold_icons.py. Não edite à mão: mude o script e rode de novo.",
        "",
        "import SwiftUI",
        "",
        "/// UI v2: ícones encorpados (traço grosso, cantos redondos e meio-tom) da barra de",
        "/// reprodução e do painel da camada. Mesma geometria do `AureaBoldIcons.kt`.",
        "enum BoldGlyph: CaseIterable {",
        "    case " + ", ".join(lower_first(n) for n in names),
        "}",
        "",
        "struct BoldIcon: View {",
        "    let glyph: BoldGlyph",
        "    var size: CGFloat",
        "    var tint: Color",
        "",
        "    var body: some View {",
        "        Canvas { context, canvas in",
        "            let k = min(canvas.width, canvas.height) / 24",
        "            context.scaleBy(x: k, y: k)",
        "            for part in BoldIconData.parts(glyph) {",
        "                switch part.style {",
        "                case 0: context.stroke(part.path, with: .color(tint), style: BoldIconData.line)",
        "                case 1: context.stroke(part.path, with: .color(tint), style: BoldIconData.dash)",
        "                case 2:",
        "                    context.fill(part.path, with: .color(tint))",
        "                    context.stroke(part.path, with: .color(tint), style: BoldIconData.soft)",
        "                case 4: context.stroke(part.path, with: .color(tint), style: BoldIconData.dot)",
        "                default: context.fill(part.path, with: .color(tint.opacity(BoldIconData.toneAlpha)))",
        "                }",
        "            }",
        "        }",
        "        .frame(width: size, height: size)",
        "        .accessibilityHidden(true)",
        "    }",
        "}",
        "",
        "struct BoldPart {",
        "    let style: Int",
        "    let path: Path",
        "}",
        "",
        "enum BoldIconData {",
        f"    static let toneAlpha: Double = {num(TONE_ALPHA, '')}",
        f"    static let line = StrokeStyle(lineWidth: {num(LINE_W, '')}, lineCap: .round, lineJoin: .round)",
        f"    static let dash = StrokeStyle(lineWidth: {num(LINE_W, '')}, lineCap: .round, lineJoin: .round, "
        f"dash: [{num(DASH[0], '')}, {num(DASH[1], '')}])",
        f"    static let soft = StrokeStyle(lineWidth: {num(SOFT_W, '')}, lineJoin: .round)",
        f"    static let dot = StrokeStyle(lineWidth: {num(LINE_W, '')}, lineCap: .round, lineJoin: .round, "
        f"dash: [{num(DOT[0], '')}, {num(DOT[1], '')}])",
        "",
        "    private static let cache: [BoldGlyph: [BoldPart]] = Dictionary(uniqueKeysWithValues: BoldGlyph.allCases.map { glyph in",
        "        (glyph, raw(glyph).map { BoldPart(style: $0.0, path: decode($0.1)) })",
        "    })",
        "",
        "    static func parts(_ glyph: BoldGlyph) -> [BoldPart] { cache[glyph] ?? [] }",
        "",
        "    /// 0 = M x y · 1 = L x y · 2 = C x1 y1 x2 y2 x y · 3 = Z",
        "    private static func decode(_ o: [CGFloat]) -> Path {",
        "        var p = Path()",
        "        var i = 0",
        "        while i < o.count {",
        "            switch Int(o[i]) {",
        "            case 0: p.move(to: CGPoint(x: o[i + 1], y: o[i + 2])); i += 3",
        "            case 1: p.addLine(to: CGPoint(x: o[i + 1], y: o[i + 2])); i += 3",
        "            case 2:",
        "                p.addCurve(to: CGPoint(x: o[i + 5], y: o[i + 6]),",
        "                           control1: CGPoint(x: o[i + 1], y: o[i + 2]), control2: CGPoint(x: o[i + 3], y: o[i + 4]))",
        "                i += 7",
        "            default: p.closeSubpath(); i += 1",
        "            }",
        "        }",
        "        return p",
        "    }",
        "",
        "    private static func raw(_ glyph: BoldGlyph) -> [(Int, [CGFloat])] {",
        "        switch glyph {",
    ]
    for name in names:
        lines.append(f"        case .{lower_first(name)}: return [")
        for style, path in ICONS[name]:
            vals = ", ".join(num(v, "") for v in encode(path))
            lines.append(f"            ({STYLES[style]}, [{vals}]),")
        lines.append("        ]")
    lines += ["        }", "    }", "}", ""]
    return "\n".join(lines)


# ---------------------------------------------------------------------------
# Folha de conferência (PIL, sem depender do app)
# ---------------------------------------------------------------------------

def flatten(path: P, steps=28):
    subs, cur = [], []
    x0 = y0 = 0.0
    for op in path.ops:
        if op[0] == "M":
            if cur:
                subs.append((cur, False))
            cur = [(op[1], op[2])]; x0, y0 = op[1], op[2]
        elif op[0] == "L":
            cur.append((op[1], op[2])); x0, y0 = op[1], op[2]
        elif op[0] == "C":
            _, x1, y1, x2, y2, x3, y3 = op
            for i in range(1, steps + 1):
                t = i / steps; u = 1 - t
                cur.append((u**3 * x0 + 3 * u * u * t * x1 + 3 * u * t * t * x2 + t**3 * x3,
                            u**3 * y0 + 3 * u * u * t * y1 + 3 * u * t * t * y2 + t**3 * y3))
            x0, y0 = x3, y3
        else:
            if cur:
                subs.append((cur + [cur[0]], True)); cur = []
    if cur:
        subs.append((cur, False))
    return subs


def dashed(pts, on, off):
    out, acc, drawing, seg = [], 0.0, True, [pts[0]]
    lim = on
    for a, b in zip(pts, pts[1:]):
        d = math.dist(a, b); pos = 0.0
        while pos < d:
            take = min(lim - acc, d - pos)
            pos += take; acc += take
            t = pos / d if d else 1
            p = (a[0] + (b[0] - a[0]) * t, a[1] + (b[1] - a[1]) * t)
            if drawing:
                seg.append(p)
            if acc >= lim - 1e-9:
                if drawing:
                    out.append(seg)
                drawing = not drawing; acc = 0.0; lim = on if drawing else off
                seg = [p]
    if drawing and len(seg) > 1:
        out.append(seg)
    return out


def render_icon(parts, px, fg=(255, 255, 255), bg=(29, 33, 41)):
    from PIL import Image, ImageDraw
    ss = 4
    s = px * ss / 24
    img = Image.new("RGBA", (px * ss, px * ss), bg + (255,))

    def stroke(draw, pts, w):
        q = [(x * s, y * s) for x, y in pts]
        draw.line(q, fill=fg + (255,), width=max(1, round(w * s)), joint="curve")
        r = w * s / 2
        for x, y in (q[0], q[-1]):
            draw.ellipse((x - r, y - r, x + r, y + r), fill=fg + (255,))

    for style, path in parts:
        layer = Image.new("RGBA", img.size, (0, 0, 0, 0))
        d = ImageDraw.Draw(layer)
        subs = flatten(path)
        if style in ("solid", "tone"):
            for pts, _ in subs:
                d.polygon([(x * s, y * s) for x, y in pts], fill=fg + (255,))
            if style == "solid":
                for pts, _ in subs:
                    stroke(d, pts, SOFT_W)
            else:
                layer.putalpha(layer.getchannel("A").point(lambda a: int(a * TONE_ALPHA)))
        elif style == "line":
            for pts, _ in subs:
                stroke(d, pts, LINE_W)
        else:
            for pts, _ in subs:
                for seg in dashed(pts, *(DOT if style == "dot" else DASH)):
                    if len(seg) > 1:
                        stroke(d, seg, LINE_W)
        img = Image.alpha_composite(img, layer)
    return img.resize((px, px), Image.LANCZOS)


def preview(out: Path):
    from PIL import Image, ImageDraw
    names = list(ICONS)
    cols, big, small = 6, 120, 28
    cell_w, cell_h = 200, 190
    rows = math.ceil(len(names) / cols)
    sheet = Image.new("RGB", (cols * cell_w, rows * cell_h), (29, 33, 41))
    d = ImageDraw.Draw(sheet)
    for i, n in enumerate(names):
        x, y = i % cols * cell_w, i // cols * cell_h
        sheet.paste(render_icon(ICONS[n], big), (x + 12, y + 10))
        sheet.paste(render_icon(ICONS[n], small), (x + 150, y + 56))
        d.text((x + 12, y + 162), n, fill=(200, 205, 215))
    sheet.save(out)


def main(argv):
    KT_OUT.write_text(kotlin(), encoding="utf-8", newline="\n")
    SWIFT_OUT.write_text(swift(), encoding="utf-8", newline="\n")
    print(f"{len(ICONS)} ícones -> {KT_OUT.relative_to(ROOT)} e {SWIFT_OUT.relative_to(ROOT)}")
    if "--preview" in argv:
        out = Path(argv[argv.index("--preview") + 1])
        preview(out)
        print(f"folha: {out}")


if __name__ == "__main__":
    main(sys.argv[1:])
