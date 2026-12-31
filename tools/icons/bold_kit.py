"""Base dos ícones encorpados da UI v2: medidas, caminhos e o registro.

Cada ícone é uma lista de partes na caixa 24 × 24 (y para baixo); cada parte
tem um estilo (ver STYLES):

  line  traço grosso (LINE_W), pontas e cantos redondos
  dash  o mesmo traço, tracejado (o trecho que sai / o trecho novo)
  solid cheio, com a borda arredondada por um traço fino da mesma cor
  tone  cheio com a cor a TONE_ALPHA (o "volume" do ícone)
  dot   pontilhado redondo (um rastro)
  cut   apaga um traço (o vazado de um ícone cheio: o ✓ dentro do círculo)
  hole  apaga uma área cheia
  ball  a bolinha da logo: na cor de destaque quando o ícone é claro; senão, na cor do ícone
"""
from __future__ import annotations

import math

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


def svg(d: str) -> P:
    """Caminho SVG (M L H V C S Q A Z, absoluto ou relativo) nos comandos do kit."""
    import re
    toks = re.findall(r"[A-Za-z]|[-+]?(?:\d*\.\d+|\d+\.?)", d)
    p, i, cmd = P(), 0, ""
    x = y = sx = sy = px = py = 0.0
    size = {"M": 2, "L": 2, "H": 1, "V": 1, "C": 6, "S": 4, "Q": 4, "A": 7, "Z": 0}
    while i < len(toks):
        if toks[i].isalpha():
            cmd = toks[i]; i += 1
        up, rel = cmd.upper(), cmd.islower()
        n = size[up]
        v = [float(t) for t in toks[i:i + n]]; i += n
        ox, oy = (x, y) if rel else (0.0, 0.0)
        if up == "Z":
            p.Z(); x, y = sx, sy; continue
        if up == "M":
            x, y = v[0] + ox, v[1] + oy; sx, sy = x, y; p.M(x, y); cmd = "l" if rel else "L"
        elif up == "L":
            x, y = v[0] + ox, v[1] + oy; p.L(x, y)
        elif up == "H":
            x = v[0] + ox; p.L(x, y)
        elif up == "V":
            y = v[0] + oy; p.L(x, y)
        elif up in "CS":
            if up == "S":
                v = [2 * x - px - ox, 2 * y - py - oy] + v
            a = [v[j] + (ox if j % 2 == 0 else oy) for j in range(6)]
            p.C(*a); px, py, x, y = a[2], a[3], a[4], a[5]; continue
        elif up == "Q":
            p.Q(v[0] + ox, v[1] + oy, v[2] + ox, v[3] + oy); x, y = v[2] + ox, v[3] + oy
        elif up == "A":
            x1, y1 = v[5] + ox, v[6] + oy
            r, large, sweep = v[0], v[3] != 0, v[4] != 0          # só arcos de círculo
            dx, dy = x1 - x, y1 - y
            dist = math.hypot(dx, dy)
            if dist > 1e-9:
                r = max(r, dist / 2)
                h = math.sqrt(max(0.0, r * r - dist * dist / 4)) * (1 if large != sweep else -1)
                cx, cy = (x + x1) / 2 - dy / dist * h, (y + y1) / 2 + dx / dist * h
                a0 = math.degrees(math.atan2(y - cy, x - cx)); a1 = math.degrees(math.atan2(y1 - cy, x1 - cx))
                if sweep and a1 < a0: a1 += 360
                if not sweep and a1 > a0: a1 -= 360
                q = P().arc(cx, cy, r, a0, a1)
                p.ops.extend(q.ops[1:])
            x, y = x1, y1
        px, py = x, y
    return p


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


def transform(path: P, fn) -> P:
    """Aplica fn(x, y) -> (x, y) a todos os pontos (afim: vale para as curvas)."""
    out = P()
    for op in path.ops:
        if op[0] == "Z":
            out.ops.append(op)
            continue
        vals = list(op[1:])
        for i in range(0, len(vals), 2):
            vals[i], vals[i + 1] = fn(vals[i], vals[i + 1])
        out.ops.append((op[0], *vals))
    return out


def rotate(path: P, deg, cx=12.0, cy=12.0) -> P:
    a = math.radians(deg)
    ca, sa = math.cos(a), math.sin(a)
    return transform(path, lambda x, y: (cx + (x - cx) * ca - (y - cy) * sa, cy + (x - cx) * sa + (y - cy) * ca))


def place(parts, scale, dx, dy):
    """Encolhe/move um ícone inteiro (para usar dentro de outro)."""
    return [(st, transform(p, lambda x, y: (x * scale + dx, y * scale + dy))) for st, p in parts]


def rotate_parts(parts, deg, cx=12.0, cy=12.0):
    return [(st, rotate(p, deg, cx, cy)) for st, p in parts]


def head(x, y, dx, dy, h=3.4):
    """A ponta de seta (chevron) em (x, y) apontando para (dx, dy)."""
    n = math.hypot(dx, dy)
    ux, uy = dx / n, dy / n
    a = (x - h * (ux + uy) * 0.7071, y - h * (uy - ux) * 0.7071)
    b = (x - h * (ux - uy) * 0.7071, y - h * (uy + ux) * 0.7071)
    return P().poly([a, (x, y), b])


def arrow(x0, y0, x1, y1, h=3.4):
    return [("line", P().M(x0, y0).L(x1, y1)), ("line", head(x1, y1, x1 - x0, y1 - y0, h))]


def ln(*pts):
    return ("line", P().poly(list(pts)))


def tl(path_fn):
    """Meio-tom + contorno do mesmo caminho."""
    return [("tone", path_fn()), ("line", path_fn())]


def regular(n, r_out, r_in, cx=12.0, cy=12.0, start=-90.0):
    pts = []
    for i in range(n * 2):
        r = r_out if i % 2 == 0 else r_in
        a = math.radians(start + i * 180.0 / n)
        pts.append((cx + r * math.cos(a), cy + r * math.sin(a)))
    return P().poly(pts, close=True)


def mirror_parts(parts):
    return [(s, mirror(p)) for s, p in parts]


ICONS: dict[str, list[tuple[str, P]]] = {}


def icon(name):
    def deco(fn):
        ICONS[name] = fn()
        return fn
    return deco


def part_styles(name):
    return {s for s, _ in ICONS[name]}


STYLES = {"line": 0, "dash": 1, "solid": 2, "tone": 3, "dot": 4, "cut": 5, "hole": 6, "ball": 7}
