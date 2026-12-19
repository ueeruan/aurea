"""Ícones da barra de reprodução e do painel da camada (desenho próprio do AUREA)."""
from __future__ import annotations

from bold_kit import ICONS, P, circle, icon, mirror_parts, rrect, star4

# ---------------------------------------------------------------------------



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


# Tela no desenho da UI v2 (19/12/2026): pular até a borda, sair do projeto e exportar.
@icon("JumpStart")
def _jump_start():
    return [
        ("line", P().poly([(4.4, 5), (4.4, 19)])),
        ("line", P().poly([(20, 12), (8.6, 12)])),
        ("line", P().poly([(13, 7.4), (8.4, 12), (13, 16.6)])),
    ]


ICONS["JumpEnd"] = mirror_parts(ICONS["JumpStart"])


@icon("ExitProject")
def _exit_project():
    return [
        ("line", P().M(9.4, 6.6).L(9.4, 5.6).C(9.4, 4.4, 10.2, 3.6, 11.4, 3.6).L(18.4, 3.6).C(19.6, 3.6, 20.4, 4.4, 20.4, 5.6)
         .L(20.4, 18.4).C(20.4, 19.6, 19.6, 20.4, 18.4, 20.4).L(11.4, 20.4).C(10.2, 20.4, 9.4, 19.6, 9.4, 18.4).L(9.4, 17.4)),
        ("line", P().poly([(15.4, 12), (3.8, 12)])),
        ("line", P().poly([(7.8, 8), (3.8, 12), (7.8, 16)])),
    ]


@icon("ExportBox")
def _export_box():
    return [
        ("line", P().M(11, 4.4).L(6.4, 4.4).C(5, 4.4, 4, 5.4, 4, 6.8).L(4, 17.6).C(4, 19, 5, 20, 6.4, 20).L(17.2, 20)
         .C(18.6, 20, 19.6, 19, 19.6, 17.6).L(19.6, 13)),
        ("line", P().poly([(11.6, 12.4), (20, 4)])),
        ("line", P().poly([(14.8, 4), (20, 4), (20, 9.2)])),
    ]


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


