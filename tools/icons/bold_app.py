"""O resto do app no estilo encorpado (desenho próprio do AUREA).

NAME_MAP liga o nome de cada glifo da fonte (CupertinoGlyph / ShellGlyph, os
mesmos nomes no Kotlin e no Swift) ao ícone novo. O gerador lê os codepoints
dos arquivos Kotlin e avisa de qualquer glifo sem par.
"""
from __future__ import annotations

import math

from bold_kit import (ICONS, P, arrow, circle, head, icon, ln, mirror_parts, place, regular,
                      rotate, rotate_parts, rrect, star4, tl)

# --- peças repetidas --------------------------------------------------------


def chev(*pts):
    return [ln(*pts)]


def square():
    return rrect(3.5, 3.5, 17, 17, 4)


def big_circle():
    return circle(12, 12, 8.8)


def check(x0=7.4, y0=12.4, x1=10.6, y1=15.6, x2=16.6, y2=9):
    return P().poly([(x0, y0), (x1, y1), (x2, y2)])


def doc():
    return P().M(7.5, 2.8).L(13.8, 2.8).L(18.8, 7.8).L(18.8, 19.2).C(18.8, 20.3, 17.9, 21.2, 16.8, 21.2) \
        .L(7.5, 21.2).C(6.4, 21.2, 5.5, 20.3, 5.5, 19.2).L(5.5, 4.8).C(5.5, 3.7, 6.4, 2.8, 7.5, 2.8).Z()


def doc_fold():
    return ("line", P().M(13.8, 2.8).L(13.8, 6.8).C(13.8, 7.35, 14.25, 7.8, 14.8, 7.8).L(18.8, 7.8))


def bubble():
    return P().M(6.5, 4).L(17.5, 4).C(19.4, 4, 21, 5.6, 21, 7.5).L(21, 13.5).C(21, 15.4, 19.4, 17, 17.5, 17) \
        .L(11, 17).L(6.5, 20.6).L(6.5, 17).C(4.6, 17, 3, 15.4, 3, 13.5).L(3, 7.5).C(3, 5.6, 4.6, 4, 6.5, 4).Z()


def folder():
    return P().M(2.8, 7).C(2.8, 5.6, 3.9, 4.5, 5.3, 4.5).L(9.2, 4.5).L(11.4, 6.8).L(18.7, 6.8) \
        .C(20.1, 6.8, 21.2, 7.9, 21.2, 9.3).L(21.2, 17).C(21.2, 18.4, 20.1, 19.5, 18.7, 19.5).L(5.3, 19.5) \
        .C(3.9, 19.5, 2.8, 18.4, 2.8, 17).Z()


def eye():
    return P().M(2.4, 12).C(4.6, 7.7, 8, 5.4, 12, 5.4).C(16, 5.4, 19.4, 7.7, 21.6, 12) \
        .C(19.4, 16.3, 16, 18.6, 12, 18.6).C(8, 18.6, 4.6, 16.3, 2.4, 12).Z()


def heart():
    return P().M(12, 20.6).C(12, 20.6, 2.8, 15.3, 2.8, 9.1).C(2.8, 6.3, 5, 4.2, 7.7, 4.2) \
        .C(9.5, 4.2, 11.1, 5.2, 12, 6.7).C(12.9, 5.2, 14.5, 4.2, 16.3, 4.2).C(19, 4.2, 21.2, 6.3, 21.2, 9.1) \
        .C(21.2, 15.3, 12, 20.6, 12, 20.6).Z()


def star5():
    return regular(5, 9.6, 4.3, 12, 12.8)


def drop():
    return P().M(12, 2.6).C(12, 2.6, 19.2, 10.2, 19.2, 14.5).C(19.2, 18.5, 16, 21.4, 12, 21.4) \
        .C(8, 21.4, 4.8, 18.5, 4.8, 14.5).C(4.8, 10.2, 12, 2.6, 12, 2.6).Z()


def lock_body():
    return rrect(4.5, 10.5, 15, 10.5, 3)


def cloud():
    return P().M(6.6, 18.6).C(4.1, 18.6, 2.2, 16.7, 2.2, 14.3).C(2.2, 12.2, 3.7, 10.5, 5.7, 10.2) \
        .C(6.3, 7.2, 8.9, 5, 12, 5).C(15.1, 5, 17.6, 7.1, 18.3, 10).C(20.4, 10.3, 21.8, 12.1, 21.8, 14.2) \
        .C(21.8, 16.6, 20, 18.6, 17.6, 18.6).Z()


def corners(inset=3.5, arm=4.6, r=2.4):
    a, b = inset, 24 - inset
    out = []
    for (x, y, sx, sy) in ((a, a, 1, 1), (b, a, -1, 1), (a, b, 1, -1), (b, b, -1, -1)):
        out.append(("line", P().M(x, y + sy * arm).L(x, y + sy * r).C(x, y + sy * r * 0.45, x + sx * r * 0.45, y, x + sx * r, y)
                    .L(x + sx * arm, y)))
    return out


def mountains(x0, y0, w, h):
    s = w / 14.4
    pts = [(0, 6), (4.8, 0), (8.4, 3.8), (10.8, 1.4), (14.4, 6)]
    return P().poly([(x0 + px * s, y0 + py * s) for px, py in pts], close=True)


def gear(r_out=9.6, r_in=7.2, teeth=8):
    pts = []
    for i in range(teeth):
        a = i * 360 / teeth
        for da, r in ((-15, r_in), (-8.5, r_out), (8.5, r_out), (15, r_in)):
            t = math.radians(a + da - 90)
            pts.append((12 + r * math.cos(t), 12 + r * math.sin(t)))
    return P().poly(pts, close=True)


# --- setas e navegação ------------------------------------------------------

ICONS["ChevronDown"] = chev((6, 9), (12, 15), (18, 9))
ICONS["ChevronUp"] = chev((6, 15), (12, 9), (18, 15))
ICONS["ChevronLeft"] = chev((15, 5.5), (8.5, 12), (15, 18.5))
ICONS["ChevronRight"] = mirror_parts(ICONS["ChevronLeft"])
ICONS["ChevronLeft2"] = chev((12.2, 6), (6.2, 12), (12.2, 18)) + chev((18.6, 6), (12.6, 12), (18.6, 18))
ICONS["ArrowUp"] = arrow(12, 20, 12, 4.5, 5)
ICONS["ArrowDown"] = arrow(12, 4, 12, 19.5, 5)
ICONS["ArrowLeftRight"] = [ln((4, 12), (20, 12)), ("line", head(4, 12, -1, 0, 4)), ("line", head(20, 12, 1, 0, 4))]
ICONS["ArrowUpArrowDown"] = arrow(8, 19.5, 8, 4.5, 3.8) + arrow(16, 4.5, 16, 19.5, 3.8)
ICONS["Swap"] = arrow(4, 8, 20, 8, 3.8) + arrow(20, 16, 4, 16, 3.8)
ICONS["ArrowLeftToLine"] = [ln((4.2, 5), (4.2, 19))] + arrow(20, 12, 8.5, 12, 4.4)
ICONS["ArrowRightToLine"] = mirror_parts(ICONS["ArrowLeftToLine"])
ICONS["ArrowUpToLine"] = rotate_parts(ICONS["ArrowLeftToLine"], 90)
ICONS["ArrowDownToLine"] = rotate_parts(ICONS["ArrowLeftToLine"], -90)
ICONS["ArrowTurnLeftDown"] = [("line", P().M(19.5, 6).L(11, 6).C(8.8, 6, 7, 7.8, 7, 10).L(7, 19)), ("line", head(7, 19, 0, 1, 4))]
ICONS["ArrowTurnUpRight"] = [("line", P().M(5, 19.5).L(5, 12).C(5, 9.8, 6.8, 8, 9, 8).L(19, 8)), ("line", head(19, 8, 1, 0, 4))]
ICONS["Reset"] = [("line", P().arc(12, 12.4, 8, 215, 505)), ("line", head(12 + 8 * math.cos(math.radians(215)),
                                                                       12.4 + 8 * math.sin(math.radians(215)), -0.57, 0.82, 4))]
ICONS["Loop"] = [
    ("line", P().M(4.5, 11.5).L(4.5, 9.5).C(4.5, 7.6, 6.1, 6, 8, 6).L(19, 6)), ("line", head(19, 6, 1, 0, 3.8)),
    ("line", P().M(19.5, 12.5).L(19.5, 14.5).C(19.5, 16.4, 17.9, 18, 16, 18).L(5, 18)), ("line", head(5, 18, -1, 0, 3.8)),
]
ICONS["SquareArrowDownRight"] = tl(square) + arrow(8.4, 8.4, 15.6, 15.6, 4.2)
ICONS["SquareArrowLeftRight"] = tl(square) + [ln((7.6, 12), (16.4, 12)), ("line", head(7.6, 12, -1, 0, 3)), ("line", head(16.4, 12, 1, 0, 3))]
ICONS["SquareArrowUpDown"] = rotate_parts(ICONS["SquareArrowLeftRight"], 90)
ICONS["SquareArrowLeft"] = tl(square) + arrow(16.5, 12, 7.8, 12, 3.6)
ICONS["SquareArrowRight"] = mirror_parts(ICONS["SquareArrowLeft"])
ICONS["Share"] = [
    ("tone", rrect(4.5, 9.5, 15, 11.5, 2.8)),
    ("line", P().M(8.2, 9.5).L(7.3, 9.5).C(5.75, 9.5, 4.5, 10.75, 4.5, 12.3).L(4.5, 18.2).C(4.5, 19.75, 5.75, 21, 7.3, 21)
     .L(16.7, 21).C(18.25, 21, 19.5, 19.75, 19.5, 18.2).L(19.5, 12.3).C(19.5, 10.75, 18.25, 9.5, 16.7, 9.5).L(15.8, 9.5)),
] + arrow(12, 15, 12, 2.8, 3.8)
ICONS["DocExport"] = tl(doc) + [doc_fold()] + arrow(12, 18, 12, 11, 3.2)
ICONS["Download"] = tl(big_circle) + arrow(12, 6.8, 12, 16.6, 4)
ICONS["CloudDownload"] = tl(cloud) + arrow(12, 9.6, 12, 16, 3)
ICONS["TriangleDown"] = [("solid", P().poly([(6.2, 8.8), (17.8, 8.8), (12, 15.6)], close=True))]
ICONS["TriangleRight"] = [("solid", P().poly([(8.8, 6.2), (15.6, 12), (8.8, 17.8)], close=True))]
ICONS["Fullscreen"] = [ln((13.6, 10.4), (19.6, 4.4)), ln((14, 4.4), (19.6, 4.4), (19.6, 10)),
                       ln((10.4, 13.6), (4.4, 19.6)), ln((4.4, 14), (4.4, 19.6), (10, 19.6))]
ICONS["FullscreenExit"] = [ln((19.6, 4.4), (14, 10)), ln((14, 4.8), (14, 10), (19.2, 10)),
                           ln((4.4, 19.6), (10, 14)), ln((4.8, 14), (10, 14), (10, 19.2))]
ICONS["RectExpand"] = tl(lambda: rrect(2.5, 5, 19, 14, 3.2)) + [
    ln((13.4, 8.6), (16.4, 8.6), (16.4, 11.6)), ln((16.4, 8.6), (13.2, 11.8)),
    ln((10.6, 15.4), (7.6, 15.4), (7.6, 12.4)), ln((7.6, 15.4), (10.8, 12.2)),
]
ICONS["Exit"] = [("line", P().M(13, 3.8).L(17, 3.8).C(18.8, 3.8, 20.2, 5.2, 20.2, 7).L(20.2, 17).C(20.2, 18.8, 18.8, 20.2, 17, 20.2)
                  .L(13, 20.2))] + arrow(15.5, 12, 4, 12, 4)

# --- reprodução -------------------------------------------------------------

ICONS["PlayCircle"] = tl(big_circle) + [("solid", P().poly([(9.8, 7.8), (16.6, 12), (9.8, 16.2)], close=True))]
ICONS["PauseCircle"] = tl(big_circle) + [ln((9.6, 8.2), (9.6, 15.8)), ln((14.4, 8.2), (14.4, 15.8))]
ICONS["PlayRectangle"] = tl(lambda: rrect(2.5, 5, 19, 14, 3.5)) + [("solid", P().poly([(10, 9), (15.6, 12), (10, 15)], close=True))]

# --- formas e estados -------------------------------------------------------

ICONS["Circle"] = [("line", big_circle())]
ICONS["CircleFill"] = [("solid", big_circle())]
ICONS["Square"] = [("line", rrect(4, 4, 16, 16, 3.4))]
ICONS["SquareFill"] = [("solid", rrect(4, 4, 16, 16, 3.4))]
ICONS["Rhombus"] = [("line", P().poly([(12, 3), (21, 12), (12, 21), (3, 12)], close=True))]
ICONS["RhombusFill"] = [("solid", P().poly([(12, 3), (21, 12), (12, 21), (3, 12)], close=True))]
ICONS["Diamond"] = [("line", P().poly([(12, 2.6), (19.2, 12), (12, 21.4), (4.8, 12)], close=True))]
ICONS["DiamondFill"] = [("solid", P().poly([(12, 2.6), (19.2, 12), (12, 21.4), (4.8, 12)], close=True))]
ICONS["SoloOff"] = [("line", big_circle()), ("line", circle(12, 12, 3.4))]
ICONS["SoloOn"] = [("line", big_circle()), ("solid", circle(12, 12, 4))]
ICONS["Star"] = tl(star5)
ICONS["StarFill"] = [("solid", star5())]
ICONS["Heart"] = tl(heart)
ICONS["HeartFill"] = [("solid", heart())]

# --- confirmação, somar, tirar ----------------------------------------------

ICONS["Check"] = [("line", P().poly([(4.4, 12.6), (9.4, 17.6), (19.6, 6.6)]))]
ICONS["CheckCircle"] = tl(big_circle) + [("line", check())]
ICONS["CheckCircleFill"] = [("solid", big_circle()), ("cut", check())]
ICONS["CheckSeal"] = tl(lambda: regular(12, 9.8, 8.2)) + [("line", check())]
ICONS["CheckSquare"] = tl(square) + [("line", check())]
ICONS["CheckSquareFill"] = [("solid", square()), ("cut", check())]
ICONS["XCircle"] = tl(big_circle) + [ln((8.8, 8.8), (15.2, 15.2)), ln((15.2, 8.8), (8.8, 15.2))]
ICONS["XCircleFill"] = [("solid", big_circle()), ("cut", P().M(8.8, 8.8).L(15.2, 15.2)), ("cut", P().M(15.2, 8.8).L(8.8, 15.2))]
ICONS["Plus"] = [ln((12, 4.2), (12, 19.8)), ln((4.2, 12), (19.8, 12))]
ICONS["PlusCircle"] = tl(big_circle) + [ln((12, 7.6), (12, 16.4)), ln((7.6, 12), (16.4, 12))]
ICONS["PlusSquare"] = tl(square) + [ln((12, 7.8), (12, 16.2)), ln((7.8, 12), (16.2, 12))]
ICONS["PlusOnSquare"] = [
    ("line", P().M(3.6, 13.4).L(3.6, 6.2).C(3.6, 4.76, 4.76, 3.6, 6.2, 3.6).L(13.4, 3.6)),
    ("tone", rrect(8.6, 8.6, 12, 12, 2.6)), ("line", rrect(8.6, 8.6, 12, 12, 2.6)),
    ln((14.6, 11.6), (14.6, 17.6)), ln((11.6, 14.6), (17.6, 14.6)),
]
ICONS["Minus"] = [ln((4.2, 12), (19.8, 12))]
ICONS["MinusCircle"] = tl(big_circle) + [ln((7.6, 12), (16.4, 12))]
ICONS["DeleteLeft"] = tl(lambda: P().M(8.6, 5).L(18.4, 5).C(19.9, 5, 21.2, 6.3, 21.2, 7.8).L(21.2, 16.2)
                         .C(21.2, 17.7, 19.9, 19, 18.4, 19).L(8.6, 19).L(2.8, 12).Z()) + \
    [ln((11.6, 9.6), (16.4, 14.4)), ln((16.4, 9.6), (11.6, 14.4))]
ICONS["NoSign"] = [("line", big_circle()), ln((5.8, 5.8), (18.2, 18.2))]

# --- avisos e conversa ------------------------------------------------------

ICONS["Info"] = tl(big_circle) + [ln((12, 11), (12, 16.6)), ("solid", circle(12, 7.7, 1.4))]
ICONS["InfoFill"] = [("solid", big_circle()), ("cut", P().M(12, 11).L(12, 16.6)), ("hole", circle(12, 7.7, 1.4))]
ICONS["Question"] = tl(big_circle) + [
    ("line", P().M(9.3, 9.6).C(9.3, 8.1, 10.5, 6.9, 12.1, 6.9).C(13.7, 6.9, 14.9, 8.1, 14.9, 9.5).C(14.9, 11.4, 12.1, 11.7, 12.1, 13.6)),
    ("solid", circle(12.1, 16.9, 1.4)),
]
ICONS["Warning"] = tl(lambda: P().poly([(12, 3.4), (21.6, 19.8), (2.4, 19.8)], close=True)) + \
    [ln((12, 9.4), (12, 13.8)), ("solid", circle(12, 16.9, 1.35))]
ICONS["Bubble"] = tl(bubble)
ICONS["BubbleWarning"] = tl(bubble) + [ln((12, 7.4), (12, 10.8)), ("solid", circle(12, 13.6, 1.25))]
ICONS["Captions"] = tl(bubble) + [ln((7.6, 9), (16.4, 9)), ln((7.6, 12.6), (13, 12.6))]

# --- mídia ------------------------------------------------------------------

ICONS["Viewfinder"] = corners() + [("tone", circle(12, 12, 5)), ("solid", circle(12, 12, 2.6))]
ICONS["CameraViewfinder"] = corners() + tl(lambda: rrect(7, 8.6, 10, 7.6, 2)) + [("solid", circle(12, 12.4, 1.8))]
ICONS["Videocam"] = tl(lambda: rrect(2.4, 6.4, 13.2, 11.2, 3)) + \
    [("solid", P().poly([(16.6, 10.4), (21.4, 7.6), (21.4, 16.4), (16.6, 13.6)], close=True))]
ICONS["Film"] = tl(lambda: rrect(3.5, 3, 17, 18, 2.6)) + [
    ln((8.2, 3), (8.2, 21)), ln((15.8, 3), (15.8, 21)),
    ln((3.5, 8), (8.2, 8)), ln((3.5, 12), (8.2, 12)), ln((3.5, 16), (8.2, 16)),
    ln((15.8, 8), (20.5, 8)), ln((15.8, 12), (20.5, 12)), ln((15.8, 16), (20.5, 16)),
]
ICONS["Photo"] = tl(lambda: rrect(2.5, 4, 19, 16, 3.2)) + [("solid", mountains(5, 11.6, 14, 6.2)), ("solid", circle(16.2, 8.6, 1.8))]
ICONS["PhotoStack"] = [
    ("line", P().M(6.4, 3).L(17.2, 3).C(19.3, 3, 21, 4.7, 21, 6.8).L(21, 16.4)),
] + tl(lambda: rrect(2.8, 7, 15, 13.6, 2.8)) + [("solid", mountains(5, 13.4, 10.8, 4.8))]
ICONS["Tv"] = tl(lambda: rrect(2.5, 4.6, 19, 13, 3)) + [ln((8.4, 21), (15.6, 21))]
ICONS["MusicNote"] = [("solid", circle(8, 17.6, 3.2)), ln((11.1, 17.6), (11.1, 3.8)),
                      ("line", P().M(11.1, 3.8).C(12.6, 6.6, 17.6, 6.4, 17.6, 10.4))]
ICONS["MusicNotes"] = [("solid", circle(6.6, 17.8, 2.8)), ("solid", circle(16.6, 15.8, 2.8)),
                       ln((9.4, 17.8), (9.4, 6.2)), ln((19.4, 15.8), (19.4, 4.2)), ln((9.4, 6.2), (19.4, 4.2))]
ICONS["Mic"] = tl(lambda: rrect(8.4, 2.4, 7.2, 12.4, 3.6)) + [
    ("line", P().M(5, 11.2).C(5, 15.1, 8.1, 18.2, 12, 18.2).C(15.9, 18.2, 19, 15.1, 19, 11.2)),
    ln((12, 18.2), (12, 21.6)),
]
ICONS["Waveform"] = [ln((3.6, 10.4), (3.6, 13.6)), ln((7.7, 7), (7.7, 17)), ln((11.8, 3.8), (11.8, 20.2)),
                     ln((15.9, 8), (15.9, 16)), ln((20, 5.8), (20, 18.2))]
ICONS["Pulse"] = [ln((2.4, 12), (6.4, 12), (8.6, 6.2), (12, 18.6), (14.6, 9), (16.4, 12), (21.6, 12))]
ICONS["Metronome"] = tl(lambda: P().poly([(9, 3.4), (15, 3.4), (19.6, 20.6), (4.4, 20.6)], close=True)) + \
    [ln((12, 15.6), (17.2, 6.4)), ("solid", circle(12, 15.6, 1.7))]

# --- ferramentas ------------------------------------------------------------

ICONS["Crop"] = [("tone", rrect(6.5, 6.5, 11, 11, 0.01)),
                 ("line", P().M(6.5, 2.5).L(6.5, 15.5).C(6.5, 16.6, 7.4, 17.5, 8.5, 17.5).L(21.5, 17.5)),
                 ("line", P().M(2.5, 6.5).L(15.5, 6.5).C(16.6, 6.5, 17.5, 7.4, 17.5, 8.5).L(17.5, 21.5))]
ICONS["Scissors"] = tl(lambda: circle(6.6, 17.4, 3)) + tl(lambda: circle(17.4, 17.4, 3)) + \
    [ln((8.7, 15.2), (17.6, 3.4)), ln((15.3, 15.2), (6.4, 3.4))]
ICONS["Paintbrush"] = [
    ln((20.4, 3.6), (12.4, 11.6)),
    ("solid", P().M(10.6, 11.9).C(8.3, 11.6, 6.4, 13.3, 6.2, 15.6).C(6.1, 17.4, 5.2, 18.6, 3.4, 19.4)
     .C(6, 20.8, 9.6, 20.7, 11.5, 18.7).C(12.9, 17.2, 12.9, 14.5, 10.6, 11.9).Z()),
]
ICONS["Eyedropper"] = tl(lambda: P().poly([(3.8, 20.2), (5, 16), (12.8, 8.2), (15.8, 11.2), (8, 19)], close=True)) + \
    [ln((11.2, 6.6), (17.4, 12.8)), ("solid", circle(17.6, 6.4, 3))]
ICONS["ColorFilter"] = tl(lambda: circle(12, 8.2, 5.2)) + tl(lambda: circle(8.3, 14.8, 5.2)) + tl(lambda: circle(15.7, 14.8, 5.2))
ICONS["Drop"] = tl(drop)
ICONS["DropFill"] = [("solid", drop())]
ICONS["TextFormat"] = [
    ln((2.6, 19), (7.8, 5), (13, 19)), ln((4.6, 14.2), (11, 14.2)),
    ("line", circle(17.4, 15.6, 3.3)), ln((20.7, 11.4), (20.7, 19)),
]
ICONS["Squiggle"] = [("line", P().M(3.4, 15.4).C(6, 9, 8, 7, 9.6, 9.2).C(11.1, 11.4, 8.4, 17, 10.8, 17.6)
                      .C(13.2, 18.2, 14.6, 9, 17, 9.4).C(19.4, 9.8, 18, 15.2, 20.6, 15.2))]
ICONS["Hand"] = tl(lambda: P().M(7.5, 12.6).L(7.5, 7).C(7.5, 6.2, 8.2, 5.5, 9, 5.5).C(9.8, 5.5, 10.5, 6.2, 10.5, 7)
                   .L(10.5, 4.8).C(10.5, 4, 11.2, 3.3, 12, 3.3).C(12.8, 3.3, 13.5, 4, 13.5, 4.8).L(13.5, 5.8)
                   .C(13.5, 5, 14.2, 4.3, 15, 4.3).C(15.8, 4.3, 16.5, 5, 16.5, 5.8).L(16.5, 9).C(16.5, 8.2, 17.2, 7.5, 18, 7.5)
                   .C(18.8, 7.5, 19.5, 8.2, 19.5, 9).L(19.5, 14.4).C(19.5, 18.2, 16.8, 20.8, 13.2, 20.8)
                   .C(10.8, 20.8, 9.2, 19.8, 8, 18.2).L(4.6, 13.9).C(4, 13.1, 4.2, 12.1, 5, 11.6).C(5.8, 11.1, 6.8, 11.4, 7.3, 12.1).Z())
ICONS["Bolt"] = tl(lambda: P().poly([(13.6, 2.4), (5.2, 13.6), (11.4, 13.6), (10.4, 21.6), (18.8, 10.4), (12.6, 10.4)], close=True))


def _snow():
    arm = [ln((12, 3), (12, 21)), ln((9.4, 4.4), (12, 6.6), (14.6, 4.4)), ln((9.4, 19.6), (12, 17.4), (14.6, 19.6))]
    return arm + rotate_parts(arm, 60) + rotate_parts(arm, 120)


ICONS["Snow"] = _snow()
def _wrench_head():
    cx, cy, r = 15.2, 8.8, 5.6
    e1 = (cx + r * math.cos(math.radians(-15)), cy + r * math.sin(math.radians(-15)))
    notch = (cx + 1.4, cy - 1.4)
    return P().arc(cx, cy, r, -15, 285).L(*notch).L(*e1)


ICONS["Wrench"] = [("tone", _wrench_head()), ("line", _wrench_head()), ln((4.2, 19.8), (11.2, 12.8))]
ICONS["Sliders"] = [ln((3.4, 6), (20.6, 6)), ln((3.4, 12), (20.6, 12)), ln((3.4, 18), (20.6, 18)),
                    ("solid", circle(15.4, 6, 2.6)), ("solid", circle(8.6, 12, 2.6)), ("solid", circle(13.2, 18, 2.6))]
ICONS["SliderBelowRect"] = tl(lambda: rrect(3.4, 3.4, 17.2, 10.2, 2.6)) + [ln((3.4, 18.6), (20.6, 18.6)), ("solid", circle(14, 18.6, 2.5))]
ICONS["Timer"] = tl(lambda: circle(12, 13.6, 7.8)) + [ln((9.8, 2.6), (14.2, 2.6)), ln((12, 2.6), (12, 5.8)), ln((12, 13.6), (15.2, 10.4))]
ICONS["Clock"] = tl(big_circle) + [ln((12, 6.8), (12, 12), (15.6, 14.2))]
ICONS["Tortoise"] = tl(lambda: P().M(3.8, 16).C(3.8, 10.6, 7.4, 7, 12, 7).C(16.6, 7, 20.2, 10.6, 20.2, 16).Z()) + \
    [ln((7, 16), (7, 19.2)), ln((17, 16), (17, 19.2)), ("solid", circle(21, 12.4, 1.8)), ln((12, 7), (12, 16))]
ICONS["Hare"] = tl(lambda: rrect(3.2, 11, 14, 8.6, 4.3)) + tl(lambda: circle(17.6, 10.6, 3.2)) + \
    [ln((16.4, 7.6), (14.8, 2.8)), ln((19.2, 7.7), (19.8, 2.9)), ("solid", circle(2.8, 13.4, 1.3))]

# --- objetos e arrumação ----------------------------------------------------

ICONS["RectStack"] = tl(lambda: rrect(3, 8, 18, 12.6, 3)) + [ln((5.6, 5), (18.4, 5)), ln((8.2, 2.2), (15.8, 2.2))]
ICONS["Grid3x2"] = [("tone", rrect(2.4, 5.4, 5.4, 5.8, 1.4))] + \
    [("line", rrect(x, y, 5.4, 5.8, 1.4)) for y in (5.4, 12.8) for x in (2.4, 9.3, 16.2)]
ICONS["Split2x2"] = [("tone", P().M(12, 3.5).L(7.5, 3.5).C(5.3, 3.5, 3.5, 5.3, 3.5, 7.5).L(3.5, 12).L(12, 12).Z()),
                     ("line", square()), ln((12, 3.5), (12, 20.5)), ln((3.5, 12), (20.5, 12))]
ICONS["Grid"] = [("line", rrect(3, 3, 18, 18, 3.4)), ln((9, 3), (9, 21)), ln((15, 3), (15, 21)), ln((3, 9), (21, 9)), ln((3, 15), (21, 15))]
ICONS["PixelGrid"] = [(("solid" if (i + j) % 2 == 0 else "tone"), rrect(3.2 + i * 6.5, 3.2 + j * 6.5, 4.6, 4.6, 1.1))
                      for i in range(3) for j in range(3)]
ICONS["DotGrid"] = [("solid", circle(x, y, 1.9)) for x in (5, 12, 19) for y in (5, 12, 19)]
ICONS["DotHex"] = [("solid", circle(12, 12, 2))] + [("solid", circle(12 + 7 * math.cos(math.radians(a)), 12 + 7 * math.sin(math.radians(a)), 2))
                                                    for a in range(30, 390, 60)]
ICONS["Table"] = [("tone", P().M(3, 9.5).L(3, 7.2).C(3, 5.4, 4.4, 4, 6.2, 4).L(17.8, 4).C(19.6, 4, 21, 5.4, 21, 7.2).L(21, 9.5).Z()),
                  ("line", rrect(3, 4, 18, 16, 3.2)), ln((3, 9.5), (21, 9.5)), ln((9.5, 9.5), (9.5, 20))]
ICONS["Dock"] = [("tone", P().M(2.5, 15).L(21.5, 15).L(21.5, 16.8).C(21.5, 18.6, 20.1, 20, 18.3, 20).L(5.7, 20)
                  .C(3.9, 20, 2.5, 18.6, 2.5, 16.8).Z()), ("line", rrect(2.5, 4, 19, 16, 3.2)), ln((2.5, 15), (21.5, 15))]
ICONS["Lines3"] = [ln((4, 6.5), (20, 6.5)), ln((4, 12), (20, 12)), ln((4, 17.5), (20, 17.5))]
ICONS["Ellipsis"] = [("solid", circle(x, 12, 2.1)) for x in (5.2, 12, 18.8)]
ICONS["EllipsisVertical"] = [("solid", circle(12, y, 2.1)) for y in (5.2, 12, 18.8)]
ICONS["Search"] = tl(lambda: circle(10.4, 10.4, 6.6)) + [ln((15.2, 15.2), (20.6, 20.6))]
ICONS["ZoomIn"] = ICONS["Search"] + [ln((10.4, 7.6), (10.4, 13.2)), ln((7.6, 10.4), (13.2, 10.4))]
ICONS["ZoomOut"] = ICONS["Search"] + [ln((7.6, 10.4), (13.2, 10.4))]

# --- documentos e app -------------------------------------------------------

ICONS["Book"] = tl(lambda: P().M(12, 6.4).C(10, 4.9, 7.4, 4.4, 3.2, 4.7).L(3.2, 18.6).C(7.4, 18.3, 10, 18.8, 12, 20.3).Z()) + \
    tl(lambda: P().M(12, 6.4).C(14, 4.9, 16.6, 4.4, 20.8, 4.7).L(20.8, 18.6).C(16.6, 18.3, 14, 18.8, 12, 20.3).Z())
ICONS["Clipboard"] = tl(lambda: rrect(4.5, 4.4, 15, 17.2, 3)) + [("solid", rrect(8.4, 2.4, 7.2, 4.2, 1.6)),
                                                               ln((8.4, 11), (15.6, 11)), ln((8.4, 15.2), (13.2, 15.2))]
ICONS["DocText"] = tl(doc) + [doc_fold(), ln((8.6, 12.6), (15.6, 12.6)), ln((8.6, 16.6), (13.4, 16.6))]
ICONS["Folder"] = tl(folder)
ICONS["FolderPlus"] = tl(folder) + [ln((12, 10.2), (12, 16.4)), ln((8.9, 13.3), (15.1, 13.3))]
ICONS["Trash"] = [
    ("tone", P().M(5.5, 6.5).L(6.6, 19).C(6.7, 20.1, 7.6, 21, 8.7, 21).L(15.3, 21).C(16.4, 21, 17.3, 20.1, 17.4, 19).L(18.5, 6.5).Z()),
    ("line", P().M(5.5, 6.5).L(6.6, 19).C(6.7, 20.1, 7.6, 21, 8.7, 21).L(15.3, 21).C(16.4, 21, 17.3, 20.1, 17.4, 19).L(18.5, 6.5)),
    ln((3.4, 6.5), (20.6, 6.5)),
    ("line", P().M(9, 6.5).L(9, 4.8).C(9, 4.1, 9.6, 3.5, 10.3, 3.5).L(13.7, 3.5).C(14.4, 3.5, 15, 4.1, 15, 4.8).L(15, 6.5)),
    ln((10.1, 10.6), (10.1, 16.8)), ln((13.9, 10.6), (13.9, 16.8)),
]
ICONS["Gear"] = tl(gear) + [("line", circle(12, 12, 3.2))]
ICONS["House"] = [
    ("tone", P().M(5.5, 9.8).L(12, 4.2).L(18.5, 9.8).L(18.5, 18.4).C(18.5, 19.6, 17.6, 20.5, 16.4, 20.5).L(7.6, 20.5)
     .C(6.4, 20.5, 5.5, 19.6, 5.5, 18.4).Z()),
    ("line", P().M(5.5, 10).L(5.5, 18.4).C(5.5, 19.6, 6.4, 20.5, 7.6, 20.5).L(16.4, 20.5).C(17.6, 20.5, 18.5, 19.6, 18.5, 18.4).L(18.5, 10)),
    ln((2.8, 11.6), (12, 3.6), (21.2, 11.6)),
    ("line", P().M(10, 20.5).L(10, 15.6).C(10, 14.7, 10.7, 14, 11.6, 14).L(12.4, 14).C(13.3, 14, 14, 14.7, 14, 15.6).L(14, 20.5)),
]
ICONS["Flag"] = [ln((5, 21.2), (5, 3.4))] + tl(lambda: P().M(5, 4.4).C(8.5, 2.4, 11, 6.4, 14.5, 4.4).C(16.5, 3.3, 18.5, 3.7, 19.6, 4.4)
                                                    .L(19.6, 13).C(18.5, 12.3, 16.5, 11.9, 14.5, 13).C(11, 15, 8.5, 11, 5, 13).Z())
ICONS["Link"] = [("line", rotate(rrect(1.8, 8.8, 11.6, 6.4, 3.2), -45)), ("line", rotate(rrect(10.6, 8.8, 11.6, 6.4, 3.2), -45))]
ICONS["LinkCircle"] = tl(big_circle) + place(ICONS["Link"], 0.52, 5.76, 5.76)
ICONS["Lock"] = tl(lock_body) + [("line", P().M(8, 10.5).L(8, 7.5).C(8, 5.3, 9.8, 3.5, 12, 3.5).C(14.2, 3.5, 16, 5.3, 16, 7.5).L(16, 10.5)),
                                 ("solid", circle(12, 15.6, 1.7))]
ICONS["LockOpen"] = tl(lock_body) + [("line", P().M(8, 10.5).L(8, 7.5).C(8, 5.3, 9.8, 3.5, 12, 3.5).C(13.8, 3.5, 15.3, 4.7, 15.8, 6.3)),
                                     ("solid", circle(12, 15.6, 1.7))]
ICONS["Person"] = tl(big_circle) + [("line", circle(12, 9.6, 3.3)),
                                    ("line", P().M(6.4, 18.2).C(7.6, 15.9, 9.6, 14.6, 12, 14.6).C(14.4, 14.6, 16.4, 15.9, 17.6, 18.2))]
ICONS["People"] = tl(lambda: circle(12, 8, 3.1)) + tl(lambda: P().M(6.4, 19.6).C(6.4, 16.3, 8.9, 14, 12, 14).C(15.1, 14, 17.6, 16.3, 17.6, 19.6).Z()) + \
    [("line", circle(5, 9.8, 2.2)), ("line", circle(19, 9.8, 2.2)),
     ("line", P().M(1.8, 17.6).C(2, 15.5, 3.3, 14.2, 5.2, 14.1)), ("line", P().M(22.2, 17.6).C(22, 15.5, 20.7, 14.2, 18.8, 14.1))]
ICONS["Phone"] = tl(lambda: rrect(6.4, 2.4, 11.2, 19.2, 3)) + [ln((10.4, 18.4), (13.6, 18.4))]
ICONS["Chart"] = [("solid", rrect(3.4, 12, 4.2, 8.6, 1.3)), ("solid", rrect(9.9, 7, 4.2, 13.6, 1.3)), ("solid", rrect(16.4, 3.4, 4.2, 17.2, 1.3))]
ICONS["Eye"] = tl(eye) + [("solid", circle(12, 12, 3.2))]
ICONS["EyeSlash"] = [("line", eye()), ("solid", circle(12, 12, 3.2)), ("cut", P().M(4.4, 2.8).L(19.6, 21.2)), ln((4.8, 4.2), (19.2, 19.8))]
ICONS["MotionBlur"] = [("solid", circle(16.4, 12, 4.8)), ln((2.4, 7.4), (9.4, 7.4)), ln((1.6, 12), (9.4, 12)), ln((3.2, 16.6), (9.4, 16.6))]


# --- o mapa: glifo da fonte -> ícone novo -----------------------------------

NAME_MAP = {
    # setas
    "ChevronDown": "ChevronDown", "ChevronUp": "ChevronUp", "ChevronLeft": "ChevronLeft", "ChevronBack": "ChevronLeft",
    "ChevronRight": "ChevronRight", "ChevronLeft2": "ChevronLeft2",
    "ArrowUp": "ArrowUp", "ArrowDown": "ArrowDown", "ArrowLeftRight": "ArrowLeftRight", "ArrowUpArrowDown": "ArrowUpArrowDown",
    "ArrowRightArrowLeft": "Swap", "ArrowLeftToLine": "ArrowLeftToLine", "ArrowRightToLine": "ArrowRightToLine",
    "ArrowUpToLine": "ArrowUpToLine", "ArrowDownToLine": "ArrowDownToLine", "ArrowTurnLeftDown": "ArrowTurnLeftDown",
    "ArrowTurnUpRight": "ArrowTurnUpRight", "ArrowUturnLeft": "Undo", "ArrowUturnRight": "Redo",
    "ArrowCounterclockwise": "Reset", "Arrow2Squarepath": "Loop", "Repeat": "Loop",
    "ArrowDownRightSquare": "SquareArrowDownRight", "ArrowLeftRightSquare": "SquareArrowLeftRight",
    "ArrowUpDownSquare": "SquareArrowUpDown", "ArrowLeftSquare": "SquareArrowLeft", "ArrowRightSquare": "SquareArrowRight",
    "SquareArrowUp": "Share", "ArrowUpDoc": "DocExport", "ArrowDownCircle": "Download", "ArrowDownCircleFill": "Download",
    "CloudDownload": "CloudDownload", "ArrowtriangleDownFill": "TriangleDown", "ArrowtriangleRightFill": "TriangleRight",
    "Fullscreen": "Fullscreen", "ArrowUpLeftArrowDownRight": "Fullscreen", "FullscreenExit": "FullscreenExit",
    "RectangleArrowUpRightArrowDownLeft": "RectExpand", "ExitBox": "Exit",
    # reprodução
    "BackwardEnd": "Previous", "BackwardEndAlt": "Previous", "ForwardEnd": "Next", "ForwardEndAlt": "Next",
    "Play": "Play", "PlayFill": "Play", "PauseFill": "Pause", "PlayCircle": "PlayCircle", "PauseCircle": "PauseCircle",
    "PlayRectangle": "PlayRectangle",
    # formas e estados
    "Circle": "Circle", "CircleFill": "CircleFill", "Square": "Square", "SquareFill": "SquareFill",
    "Rhombus": "Rhombus", "RhombusFill": "RhombusFill", "SuitDiamond": "Diamond", "SuitDiamondFill": "DiamondFill",
    "SmallcircleCircle": "SoloOff", "SoloOff": "SoloOff", "SoloOn": "SoloOn", "CircleLefthalfFill": "BlendOpacity",
    "Star": "Star", "StarFill": "StarFill", "Heart": "Heart", "HeartFill": "HeartFill",
    # confirmar, somar, tirar
    "CheckmarkAlt": "Check", "CheckmarkCircle": "CheckCircle", "CheckmarkCircleFill": "CheckCircleFill",
    "CheckmarkSeal": "CheckSeal", "CheckmarkSquare": "CheckSquare", "CheckmarkSquareFill": "CheckSquareFill",
    "Xmark": "Close", "XmarkCircle": "XCircle", "XmarkCircleFill": "XCircleFill",
    "Plus": "Plus", "AddCircled": "PlusCircle", "PlusSquare": "PlusSquare", "PlusSquareOnSquare": "PlusOnSquare",
    "Minus": "Minus", "MinusCircle": "MinusCircle", "DeleteLeft": "DeleteLeft", "Nosign": "NoSign",
    # avisos e conversa
    "InfoCircle": "Info", "InfoCircleFill": "InfoFill", "QuestionCircle": "Question",
    "ExclamationmarkTriangle": "Warning", "ExclamationmarkBubble": "BubbleWarning", "BubbleLeft": "Bubble",
    "CaptionsBubble": "Captions", "CaptionsBubbleFill": "Captions",
    # mídia
    "Camera": "Camera", "CameraFill": "Camera", "CameraViewfinder": "CameraViewfinder", "Viewfinder": "Viewfinder",
    "Videocam": "Videocam", "VideocamFill": "Videocam", "Film": "Film", "Photo": "Photo", "PhotoFill": "Photo",
    "PhotoOnRectangle": "PhotoStack", "Tv": "Tv", "MusicNote": "MusicNote", "MusicNote2": "MusicNotes",
    "Mic": "Mic", "MicFill": "Mic", "Speaker2": "Speaker", "SpeakerSlash": "SpeakerMute", "Waveform": "Waveform",
    "WaveformPathEcg": "Pulse", "Metronome": "Metronome",
    # ferramentas
    "Crop": "Crop", "Scissors": "Scissors", "ScissorsAlt": "Scissors", "Paintbrush": "Paintbrush",
    "PaintbrushFill": "Paintbrush", "Pencil": "EditDrawing", "PencilOutline": "EditDrawing", "Eyedropper": "Eyedropper",
    "ColorFilter": "ColorFilter", "Drop": "Drop", "DropFill": "Drop", "Textformat": "TextFormat",
    "TextformatAlt": "TextFormat", "Scribble": "Squiggle", "Move": "MoveTransform", "HandRaised": "Hand",
    "WandStars": "Presets", "WandRaysInverse": "Presets", "Sparkles": "Effects", "Bolt": "Bolt", "Lightbulb": "Light",
    "Snow": "Snow", "Wrench": "Wrench", "SliderHorizontal3": "Sliders", "SliderHorizontalBelowRectangle": "SliderBelowRect",
    "Speedometer": "Speed", "Timer": "Timer", "Clock": "Clock", "Tortoise": "Tortoise", "Hare": "Hare",
    # objetos e arrumação
    "Cube": "Material", "CubeFill": "Material", "CubeBox": "Material", "CubeBoxFill": "Material",
    "SquareStack3dDownRight": "Group", "SquareStack3dDownRightFill": "Group", "SquareStack3dUp": "Group",
    "SquareStack3dDownDottedline": "Group", "RectangleStack": "RectStack", "SquareOnSquare": "Copy",
    "SquareOnCircle": "EditShape", "SquareGrid2x2": "Ungroup", "SquareGrid3x2": "Grid3x2", "SquareSplit2x2": "Split2x2",
    "Grid": "Grid", "PixelGrid": "PixelGrid", "CircleGrid3x3": "DotGrid", "CircleGridHex": "DotHex", "Table": "Table",
    "RectangleDock": "Dock", "SidebarRight": "SidebarRight", "LineHorizontal3": "Lines3", "Ellipsis": "Ellipsis",
    "EllipsisVertical": "EllipsisVertical", "Search": "Search", "ZoomIn": "ZoomIn", "ZoomOut": "ZoomOut",
    # documentos e app
    "Book": "Book", "Bookmark": "Bookmark", "BookmarkSolid": "BookmarkFill", "DocOnClipboard": "Clipboard",
    "DocOnDoc": "Copy", "DocText": "DocText", "Folder": "Folder", "FolderFill": "Folder", "FolderBadgePlus": "FolderPlus",
    "Trash": "Trash", "Gear": "Gear", "GearAltFill": "Gear", "House": "House", "HouseFill": "House", "Flag": "Flag",
    "Link": "Link", "LinkCircle": "LinkCircle", "LinkCircleFill": "LinkCircle", "Lock": "Lock", "LockFill": "Lock",
    "LockOpen": "LockOpen", "LockOpenFill": "LockOpen", "PersonCropCircle": "Person", "Person3": "People",
    "Person3Fill": "People", "DevicePhonePortrait": "Phone", "ChartBarAltFill": "Chart", "Eye": "Eye", "EyeFill": "Eye",
    "EyeSlash": "EyeSlash", "MotionBlur": "MotionBlur",
}


# Os SF Symbols que o iOS ainda usa em algumas telas -> o mesmo desenho novo.
SF_MAP = {
    "xmark": "Close", "lock": "Lock", "lock.fill": "Lock", "chevron.down": "ChevronDown", "chevron.up": "ChevronUp",
    "chevron.left": "ChevronLeft", "chevron.right": "ChevronRight", "ellipsis": "Ellipsis",
    "checkmark.circle.fill": "CheckCircleFill", "checkmark": "Check", "checkmark.seal": "CheckSeal", "camera": "Camera",
    "video.fill": "Videocam", "star": "Star", "star.fill": "StarFill", "sparkles": "Effects",
    "slider.horizontal.3": "Sliders", "play.fill": "Play", "photo": "Photo", "photo.on.rectangle": "PhotoStack",
    "minus.circle": "MinusCircle", "minus": "Minus", "magnifyingglass": "Search", "info.circle": "Info",
    "heart": "Heart", "heart.fill": "HeartFill", "cube.transparent": "Material", "circle": "Circle",
    "arrow.down.circle": "Download", "arrow.up": "ArrowUp", "arrow.down": "ArrowDown",
    "arrow.down.to.line": "ArrowDownToLine", "circle.hexagongrid": "DotHex", "circle.lefthalf.filled": "BlendOpacity",
    "diamond": "Rhombus", "diamond.fill": "RhombusFill", "hand.raised": "Hand", "line.3.horizontal": "Lines3",
    "move.3d": "MoveTransform", "person.crop.circle": "Person", "person.crop.rectangle": "Person",
    "plus.square": "PlusSquare", "square.3.layers.3d": "Group", "square.and.arrow.up": "Share",
    "square.grid.2x2": "Ungroup", "square.stack": "RectStack", "wand.and.stars": "Presets", "viewfinder": "Viewfinder",
    "scope": "Viewfinder",
}


def finish():
    """Ícones que dependem dos do painel (registrados em bold_core)."""
    ICONS["SidebarRight"] = mirror_parts(ICONS["Sidebar"])
