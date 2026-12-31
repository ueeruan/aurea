"""Gera os ícones encorpados da UI v2 para Android e iOS, de uma fonte só.

  bold_kit.py   medidas, caminhos e o registro
  bold_core.py  barra de reprodução e painel da camada
  bold_aurea.py o visual de 31/12/2026: os botões principais com a bolinha da logo
  bold_app.py   o resto do app, e o mapa glifo da fonte -> ícone novo

Gera:
  android/app/src/main/java/com/aurea/aurea/ui/theme/AureaBoldIcons.kt
  engine/platform/ios/app/AureaBoldIcons.swift
  e, com --preview <png>, uma folha para conferir o desenho.

Desenho próprio do AUREA (nenhum ícone de outro app foi copiado).
Uso: python tools/icons/build_bold_icons.py [--preview saida.png]
"""
from __future__ import annotations

import math
import re
import sys
from pathlib import Path

import bold_core  # noqa: F401  (registra os ícones)
import bold_app
from bold_kit import DASH, DOT, ICONS, LINE_W, SOFT_W, STYLES, TONE_ALPHA, P

ROOT = Path(__file__).resolve().parents[2]
KT_OUT = ROOT / "android/app/src/main/java/com/aurea/aurea/ui/theme/AureaBoldIcons.kt"
SWIFT_OUT = ROOT / "engine/platform/ios/app/AureaBoldIcons.swift"
GLYPH_SOURCES = [
    ROOT / "android/app/src/main/java/com/aurea/aurea/ui/theme/CupertinoIcons.kt",
    ROOT / "android/app/src/main/java/com/aurea/aurea/editor/ShellTokens.kt",
]

bold_app.finish()
import bold_aurea  # noqa: E402,F401  (troca os principais pelo desenho novo)


def without_tone(parts):
    """1.2.0 (pedido do dono, opção B): sem o meio-tom cinza dentro do contorno; fica
    só a linha. Ícone feito só de meio-tom continua como era (não some)."""
    kept = [(s, p) for s, p in parts if s != "tone"]
    return kept if kept else parts


def glyph_map() -> list[tuple[int, str, str]]:
    """(codepoint, nome do glifo, ícone novo) de todo glifo da fonte usado pelo app."""
    seen: dict[int, tuple[str, str]] = {}
    missing = []
    for src in GLYPH_SOURCES:
        for name, cp in re.findall(r"const val (\w+) = '\\u([0-9A-Fa-f]{4})'", src.read_text(encoding="utf-8")):
            cp = int(cp, 16)
            target = bold_app.NAME_MAP.get(name)
            if target is None:
                missing.append(name)
                continue
            if target not in ICONS:
                raise SystemExit(f"{name} -> {target}: ícone não existe")
            if cp in seen and seen[cp][1] != target:
                print(f"aviso: U+{cp:04X} {seen[cp][0]}->{seen[cp][1]} e {name}->{target}; fica o primeiro")
                continue
            seen.setdefault(cp, (name, target))
    if missing:
        raise SystemExit("glifos sem ícone novo: " + ", ".join(sorted(set(missing))))
    for k, v in bold_app.SF_MAP.items():
        if v not in ICONS:
            raise SystemExit(f"SF {k} -> {v}: ícone não existe")
    return sorted((cp, n, t) for cp, (n, t) in seen.items())


# ---------------------------------------------------------------------------
# Saída
# ---------------------------------------------------------------------------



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


def packed(name: str) -> str:
    """O ícone como texto: partes separadas por ';', cada uma 'estilo:n,n,n...'."""
    return ";".join(f"{STYLES[st]}:" + ",".join(num(v, "") for v in encode(p)) for st, p in ICONS[name])


def lower_first(s: str) -> str:
    return s[0].lower() + s[1:]


def kotlin() -> str:
    names = list(ICONS)
    cut = [n for n in names if {"cut", "hole"} & {st for st, _ in ICONS[n]}]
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
        "import androidx.compose.ui.geometry.Rect",
        "import androidx.compose.ui.geometry.Size",
        "import androidx.compose.ui.graphics.BlendMode",
        "import androidx.compose.ui.graphics.Brush",
        "import androidx.compose.ui.graphics.Color",
        "import androidx.compose.ui.graphics.Paint",
        "import androidx.compose.ui.graphics.Path",
        "import androidx.compose.ui.graphics.PathEffect",
        "import androidx.compose.ui.graphics.SolidColor",
        "import androidx.compose.ui.graphics.StrokeCap",
        "import androidx.compose.ui.graphics.StrokeJoin",
        "import androidx.compose.ui.graphics.drawscope.DrawScope",
        "import androidx.compose.ui.graphics.drawscope.Stroke",
        "import androidx.compose.ui.graphics.drawscope.scale",
        "import androidx.compose.ui.graphics.drawscope.translate",
        "import androidx.compose.ui.graphics.lerp",
        "import androidx.compose.ui.graphics.luminance",
        "import androidx.compose.ui.unit.Dp",
        "",
        "/**",
        " * UI v2: os ícones encorpados do app (traço grosso, cantos redondos e meio-tom).",
        " * Mesma geometria do `AureaBoldIcons.swift`. [boldGlyphFor] troca cada glifo da",
        " * fonte CupertinoIcons pelo desenho novo.",
        " */",
        "enum class BoldGlyph { " + ", ".join(names) + " }",
        "",
        "@Composable",
        "fun BoldIcon(glyph: BoldGlyph, size: Dp, tint: Color, modifier: Modifier = Modifier, ball: Color = LocalBoldBall.current ?: boldBallColor(tint)) {",
        "    Canvas(modifier.size(size)) {",
        "        val side = this.size.minDimension",
        "        drawBoldIcon(glyph, side, tint, Offset((this.size.width - side) / 2f, (this.size.height - side) / 2f), ball)",
        "    }",
        "}",
        "",
        "/** A cor da bolinha num trecho da tela (branca em cima do tubo azul). */",
        "val LocalBoldBall = androidx.compose.runtime.staticCompositionLocalOf<Color?> { null }",
        "",
        "/** A bolinha da logo: na cor de destaque do tema quando o ícone é claro; senão, na cor do ícone. */",
        "fun boldBallColor(tint: Color): Color =",
        "    if (tint.alpha >= 0.85f && tint.luminance() > 0.7f) AureaColors.Accent else tint",
        "",
        "/** Desenha o ícone numa caixa `sizePx`×`sizePx` com o canto em [topLeft] (a timeline usa direto). */",
        "fun DrawScope.drawBoldIcon(glyph: BoldGlyph, sizePx: Float, tint: Color, topLeft: Offset = Offset.Zero, ball: Color = tint) {",
        "    val parts = BoldIconData.parts(glyph)",
        "    val k = sizePx / 24f",
        "    val layer = glyph in BoldIconData.Hollow",
        "    if (layer) drawContext.canvas.saveLayer(Rect(topLeft, Size(sizePx, sizePx)), Paint())",
        "    translate(topLeft.x, topLeft.y) {",
        "        scale(k, k, pivot = Offset.Zero) {",
        "            for (p in parts) when (p.style) {",
        "                BoldIconData.LINE -> drawPath(p.path, tint, style = BoldIconData.Line)",
        "                BoldIconData.DASH -> drawPath(p.path, tint, style = BoldIconData.Dash)",
        "                BoldIconData.SOLID -> { drawPath(p.path, tint); drawPath(p.path, tint, style = BoldIconData.Soft) }",
        "                BoldIconData.DOT -> drawPath(p.path, tint, style = BoldIconData.Dot)",
        "                BoldIconData.CUT -> drawPath(p.path, Color.Black, style = BoldIconData.Line, blendMode = BlendMode.Clear)",
        "                BoldIconData.BALL -> drawPath(p.path, if (ball == tint) SolidColor(tint) else BoldIconData.ballBrush(p.path.getBounds(), ball))",
        "                BoldIconData.HOLE -> drawPath(p.path, Color.Black, blendMode = BlendMode.Clear)",
        "                else -> drawPath(p.path, tint.copy(alpha = tint.alpha * BoldIconData.TONE_ALPHA))",
        "            }",
        "        }",
        "    }",
        "    if (layer) drawContext.canvas.restore()",
        "}",
        "",
        "/** O ícone novo de um glifo da fonte CupertinoIcons (os codepoints de CupertinoGlyph e ShellGlyph). */",
        "fun boldGlyphFor(c: Char): BoldGlyph? = when (c.code) {",
    ]
    for cp, n, t in glyph_map():
        lines.append(f"    0x{cp:04X} -> BoldGlyph.{t} // {n}")
    lines += [
        "    else -> null",
        "}",
        "",
        "internal class BoldPart(val style: Int, val path: Path)",
        "",
        "internal object BoldIconData {",
        "    const val LINE = 0",
        "    const val DASH = 1",
        "    const val SOLID = 2",
        "    const val DOT = 4",
        "    const val CUT = 5",
        "    const val HOLE = 6",
        "    const val BALL = 7",
        "    /** Luz no alto à direita e sombra embaixo, como a bolinha da logo. */",
        "    fun ballBrush(b: Rect, c: Color): Brush = Brush.radialGradient(",
        "        0f to lerp(c, Color.White, 0.6f), 0.45f to c, 1f to lerp(c, Color.Black, 0.28f),",
        "        center = Offset(b.left + b.width * 0.64f, b.top + b.height * 0.3f), radius = b.width * 0.8f,",
        "    )",
        f"    const val TONE_ALPHA = {num(TONE_ALPHA, 'f')}",
        f"    val Line = Stroke({num(LINE_W, 'f')}, cap = StrokeCap.Round, join = StrokeJoin.Round)",
        f"    val Dash = Stroke({num(LINE_W, 'f')}, cap = StrokeCap.Round, join = StrokeJoin.Round, "
        f"pathEffect = PathEffect.dashPathEffect(floatArrayOf({num(DASH[0], 'f')}, {num(DASH[1], 'f')})))",
        f"    val Soft = Stroke({num(SOFT_W, 'f')}, join = StrokeJoin.Round)",
        f"    val Dot = Stroke({num(LINE_W, 'f')}, cap = StrokeCap.Round, join = StrokeJoin.Round, "
        f"pathEffect = PathEffect.dashPathEffect(floatArrayOf({num(DOT[0], 'f')}, {num(DOT[1], 'f')})))",
        "    /** Os que têm parte vazada (precisam de uma camada própria). */",
        "    val Hollow: Set<BoldGlyph> = setOf(" + ", ".join(f"BoldGlyph.{n}" for n in cut) + ")",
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
        "    private fun raw(g: BoldGlyph): List<Pair<Int, FloatArray>> =",
        "        Packed[g.ordinal].split(';').map { part ->",
        "            val colon = part.indexOf(':')",
        "            part.substring(0, colon).toInt() to part.substring(colon + 1).split(',').map { it.toFloat() }.toFloatArray()",
        "        }",
        "",
        "    /** Um texto por ícone, na ordem do [BoldGlyph]: partes 'estilo:números' separadas por ';'. */",
        "    private val Packed = arrayOf(",
    ]
    for name in names:
        lines.append(f'        "{packed(name)}", // {name}')
    lines += ["    )", "}", ""]
    return "\n".join(lines)


def swift() -> str:
    names = list(ICONS)
    lines = [
        "// GERADO por tools/icons/build_bold_icons.py. Não edite à mão: mude o script e rode de novo.",
        "",
        "import SwiftUI",
        "",
        "/// UI v2: os ícones encorpados do app (traço grosso, cantos redondos e meio-tom).",
        "/// Mesma geometria do `AureaBoldIcons.kt`. `BoldGlyph.forGlyph` troca cada glifo da",
        "/// fonte CupertinoIcons pelo desenho novo.",
        "enum BoldGlyph: CaseIterable {",
        "    case " + ", ".join(lower_first(n) for n in names),
        "",
        "    /// O ícone novo de um glifo da fonte (os codepoints de `CupertinoGlyph`/`ShellGlyph`).",
        "    static func forGlyph(_ c: Character) -> BoldGlyph? {",
        "        guard let v = c.unicodeScalars.first?.value else { return nil }",
        "        switch v {",
    ]
    for cp, n, t in glyph_map():
        lines.append(f"        case 0x{cp:04X}: return .{lower_first(t)} // {n}")
    lines += [
        "        default: return nil",
        "        }",
        "    }",
        "",
        "    /// O ícone novo de um SF Symbol que algumas telas do iOS ainda usam.",
        "    static func forSystemName(_ name: String) -> BoldGlyph? {",
        "        switch name {",
    ] + [f'        case "{k}": return .{lower_first(v)}' for k, v in sorted(bold_app.SF_MAP.items())] + [
        "        default: return nil",
        "        }",
        "    }",
        "}",
        "",
        "/// `Image(systemName:)` que, com a UI v2 ligada, desenha o ícone encorpado no lugar do",
        "/// SF Symbol: o símbolo continua dando o tamanho (pela fonte) e a cor vem do",
        "/// `foregroundStyle`, então nenhuma tela muda de medida.",
        "struct AureaSymbol: View {",
        "    let systemName: String",
        "    @ObservedObject private var v2 = UiV2.shared",
        "    init(systemName: String) { self.systemName = systemName }",
        "",
        "    var body: some View {",
        "        if v2.ligada, let glyph = BoldGlyph.forSystemName(systemName) {",
        "            Image(systemName: systemName).hidden().overlay(",
        "                GeometryReader { box in",
        "                    let side = max(box.size.width, box.size.height) * 1.15",
        "                    Canvas { context, canvas in",
        "                        BoldIconData.draw(glyph, in: &context, rect: CGRect(origin: .zero, size: canvas), shading: .foreground)",
        "                    }",
        "                    .frame(width: side, height: side)",
        "                    .position(x: box.size.width / 2, y: box.size.height / 2)",
        "                }",
        "            )",
        "            .accessibilityElement(children: .ignore)",
        "        } else {",
        "            Image(systemName: systemName)",
        "        }",
        "    }",
        "}",
        "",
        "struct BoldIcon: View {",
        "    let glyph: BoldGlyph",
        "    var size: CGFloat",
        "    var tint: Color",
        "    /// A bolinha da logo; nil = destaque do tema no ícone claro, senão a cor do ícone.",
        "    var ball: Color? = nil",
        "    @Environment(\\.boldBall) private var pickedBall",
        "",
        "    var body: some View {",
        "        Canvas { context, canvas in",
        "            let side = min(canvas.width, canvas.height)",
        "            BoldIconData.draw(glyph, in: &context,",
        "                              rect: CGRect(x: (canvas.width - side) / 2, y: (canvas.height - side) / 2, width: side, height: side),",
        "                              shading: .color(tint), ball: ball ?? pickedBall ?? BoldIconData.ballColor(tint))",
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
        "    /// Desenha o ícone na caixa `rect` (a timeline usa direto). Numa camada própria:",
        "    /// as partes vazadas apagam só o ícone, não o que está embaixo.",
        "    static func draw(_ glyph: BoldGlyph, in context: inout GraphicsContext, rect: CGRect, tint: Color) {",
        "        draw(glyph, in: &context, rect: rect, shading: .color(tint))",
        "    }",
        "",
        "    static func draw(_ glyph: BoldGlyph, in context: inout GraphicsContext, rect: CGRect, shading: GraphicsContext.Shading,",
        "                     ball: Color? = nil) {",
        "        let k = min(rect.width, rect.height) / 24",
        "        context.drawLayer { layer in",
        "            layer.translateBy(x: rect.minX, y: rect.minY)",
        "            layer.scaleBy(x: k, y: k)",
        "            for part in parts(glyph) {",
        "                switch part.style {",
        "                case 0: layer.stroke(part.path, with: shading, style: line)",
        "                case 1: layer.stroke(part.path, with: shading, style: dash)",
        "                case 2:",
        "                    layer.fill(part.path, with: shading)",
        "                    layer.stroke(part.path, with: shading, style: soft)",
        "                case 4: layer.stroke(part.path, with: shading, style: dot)",
        "                case 5:",
        "                    layer.blendMode = .destinationOut",
        "                    layer.stroke(part.path, with: .color(.black), style: line)",
        "                    layer.blendMode = .normal",
        "                case 7:",
        "                    if let ball { layer.fill(part.path, with: ballShading(part.path.boundingRect, ball)) }",
        "                    else { layer.fill(part.path, with: shading) }",
        "                case 6:",
        "                    layer.blendMode = .destinationOut",
        "                    layer.fill(part.path, with: .color(.black))",
        "                    layer.blendMode = .normal",
        "                default:",
        "                    layer.drawLayer { tone in",
        "                        tone.opacity = toneAlpha",
        "                        tone.fill(part.path, with: shading)",
        "                    }",
        "                }",
        "            }",
        "        }",
        "    }",
        "",
        "    /// Na cor de destaque do tema quando o ícone é claro; senão nil (a cor do ícone).",
        "    static func ballColor(_ tint: Color) -> Color? {",
        "        var r: CGFloat = 0, g: CGFloat = 0, b: CGFloat = 0, a: CGFloat = 0",
        "        guard UIColor(tint).getRed(&r, green: &g, blue: &b, alpha: &a), a >= 0.85 else { return nil }",
        "        return 0.2126 * r + 0.7152 * g + 0.0722 * b > 0.85 ? AureaColors.accent : nil",
        "    }",
        "",
        "    /// Luz no alto à direita e sombra embaixo, como a bolinha da logo.",
        "    static func ballShading(_ b: CGRect, _ c: Color) -> GraphicsContext.Shading {",
        "        .radialGradient(Gradient(stops: [.init(color: aureaMix(c, .white, 0.6), location: 0), .init(color: c, location: 0.45),",
        "                                         .init(color: aureaMix(c, .black, 0.28), location: 1)]),",
        "                        center: CGPoint(x: b.minX + b.width * 0.64, y: b.minY + b.height * 0.3), startRadius: 0, endRadius: b.width * 0.8)",
        "    }",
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
        "        let index = BoldGlyph.allCases.firstIndex(of: glyph) ?? 0",
        "        return packed[index].split(separator: \";\").map { part in",
        "            let pieces = part.split(separator: \":\")",
        "            return (Int(pieces[0]) ?? 0, pieces[1].split(separator: \",\").map { CGFloat(Double($0) ?? 0) })",
        "        }",
        "    }",
        "",
        "    /// Um texto por ícone, na ordem do `BoldGlyph`: partes 'estilo:números' separadas por ';'.",
        "    private static let packed: [String] = [",
    ]
    for name in names:
        lines.append(f'        "{packed(name)}", // {name}')
    lines += ["    ]", "}", ""]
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
        if style == "ball":
            for pts, _ in subs:
                d.polygon([(x * s, y * s) for x, y in pts], fill=(63, 146, 255, 255))
        elif style in ("solid", "tone"):
            for pts, _ in subs:
                d.polygon([(x * s, y * s) for x, y in pts], fill=fg + (255,))
            if style == "solid":
                for pts, _ in subs:
                    stroke(d, pts, SOFT_W)
            else:
                layer.putalpha(layer.getchannel("A").point(lambda a: int(a * TONE_ALPHA)))
        elif style in ("cut", "hole"):
            mask = Image.new("L", img.size, 0)
            md = ImageDraw.Draw(mask)
            for pts, _ in subs:
                q = [(x * s, y * s) for x, y in pts]
                if style == "hole":
                    md.polygon(q, fill=255)
                else:
                    md.line(q, fill=255, width=max(1, round(LINE_W * s)), joint="curve")
                    r = LINE_W * s / 2
                    for x, y in (q[0], q[-1]):
                        md.ellipse((x - r, y - r, x + r, y + r), fill=255)
            img.paste(Image.new("RGBA", img.size, bg + (255,)), mask=mask)
            continue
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
    cols, big, small = 10, 84, 24
    cell_w, cell_h = 150, 140
    rows = math.ceil(len(names) / cols)
    sheet = Image.new("RGB", (cols * cell_w, rows * cell_h), (29, 33, 41))
    d = ImageDraw.Draw(sheet)
    for i, n in enumerate(names):
        x, y = i % cols * cell_w, i // cols * cell_h
        sheet.paste(render_icon(ICONS[n], big), (x + 8, y + 8))
        sheet.paste(render_icon(ICONS[n], small), (x + 104, y + 38))
        d.text((x + 8, y + 116), n, fill=(200, 205, 215))
    sheet.save(out)


def main(argv):
    for name in list(ICONS):
        # A sombra e os pixels cinza SÃO o desenho desses dois: ficam.
        if name not in ("BorderShadow", "PixelGrid"):
            ICONS[name] = without_tone(ICONS[name])
    KT_OUT.write_text(kotlin(), encoding="utf-8", newline="\n")
    SWIFT_OUT.write_text(swift(), encoding="utf-8", newline="\n")
    print(f"{len(ICONS)} ícones -> {KT_OUT.relative_to(ROOT)} e {SWIFT_OUT.relative_to(ROOT)}")
    if "--preview" in argv:
        out = Path(argv[argv.index("--preview") + 1])
        preview(out)
        print(f"folha: {out}")


if __name__ == "__main__":
    main(sys.argv[1:])
