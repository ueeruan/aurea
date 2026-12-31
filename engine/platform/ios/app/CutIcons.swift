// =============================================================================
//  Aurea / platform / ios / app / CutIcons.swift
//
//  Os ícones do AUREACUT: desenho próprio, traço de 1,7 numa grade 24×24, com
//  cantos redondos. A mesma tabela está em cut/CutIcons.kt.
// =============================================================================
import SwiftUI

enum CutIcon: Hashable {
    case close, back, check, plus, minus, play, pause, undo, redo, full
    case shrink, settings, export, key, keyFull, scissors, music, text, sticker, overlay
    case effects, captions, filter, adjust, ratio, background, speed, volume, muted, trash
    case animation, mask, cutout, chroma, crop, move, opacity, replace, copy, freeze
    case reverse, detach, toOverlay, toMain, blur, voice, beats, fade, edit, style
    case link, magnet, rotate, flipH, flipV, search, film, photo, folder, record
    case reset, eye, eyeOff, transition, layout, up, down, diamond3D

    var filled: Bool { self == .play || self == .pause || self == .keyFull || self == .record }

    /// O traço na grade 24×24 (montado uma vez por ícone).
    @MainActor var path: Path {
        if let made = Self.made[self] { return made }
        let path = CutPathReader.path(data)
        Self.made[self] = path
        return path
    }
    @MainActor private static var made: [CutIcon: Path] = [:]

    private var data: String {
        switch self {
        case .close: return "M6 6L18 18M18 6L6 18"
        case .back: return "M14.5 5L7.5 12L14.5 19"
        case .check: return "M4.5 12.5L10 18L19.5 7"
        case .plus: return "M12 5V19M5 12H19"
        case .minus: return "M5 12H19"
        case .play: return "M8 5.2C8 4.3 9 3.8 9.7 4.3L18.9 10.9C19.6 11.4 19.6 12.6 18.9 13.1L9.7 19.7C9 20.2 8 19.7 8 18.8Z"
        case .pause: return "M7 5H9.5V19H7ZM14.5 5H17V19H14.5Z"
        case .undo: return "M8 5L4 9L8 13M4 9H14.5A5.5 5.5 0 0 1 14.5 20H9"
        case .redo: return "M16 5L20 9L16 13M20 9H9.5A5.5 5.5 0 0 0 9.5 20H15"
        case .full: return "M9 4H4V9M15 4H20V9M20 15V20H15M4 15V20H9"
        case .shrink: return "M4 9H9V4M20 9H15V4M15 20V15H20M9 20V15H4"
        case .settings: return "M4 7H13M17 7H20M4 17H7M11 17H20M15 5A2 2 0 1 0 15 9A2 2 0 1 0 15 5M9 15A2 2 0 1 0 9 19A2 2 0 1 0 9 15"
        case .export: return "M12 15V4M8 8L12 4L16 8M5 14V18A2 2 0 0 0 7 20H17A2 2 0 0 0 19 18V14"
        case .key: return "M12 4L20 12L12 20L4 12Z"
        case .keyFull: return "M12 4L20 12L12 20L4 12Z"
        case .scissors: return "M8.4 15.6L19 5M8.4 8.4L19 19M6 3.5A2.5 2.5 0 1 0 6 8.5A2.5 2.5 0 1 0 6 3.5M6 15.5A2.5 2.5 0 1 0 6 20.5A2.5 2.5 0 1 0 6 15.5"
        case .music: return "M9 17.5V6L19 4V15.5M9 17.5A2.5 2.5 0 1 1 4 17.5A2.5 2.5 0 1 1 9 17.5M19 15.5A2.5 2.5 0 1 1 14 15.5A2.5 2.5 0 1 1 19 15.5"
        case .text: return "M5 8V5H19V8M12 5V19M9 19H15"
        case .sticker: return "M20 12A8 8 0 1 0 12 20L20 12M20 12H16A4 4 0 0 0 12 16V20M9 9.5V10M14.5 9.5V10"
        case .overlay: return "M4 5H15V14H4ZM18 9H20V19H9V17"
        case .effects: return "M12 3L13.8 9.2L20 11L13.8 12.8L12 19L10.2 12.8L4 11L10.2 9.2ZM19 3.5V7M17.2 5.2H20.8M18.5 17V20M17 18.5H20"
        case .captions: return "M4 6H20V18H4ZM7 12H11M7 15H15M14 12H17"
        case .filter: return "M12 4A5 5 0 1 0 12 14A5 5 0 1 0 12 4M8.5 10A5 5 0 1 0 8.5 20A5 5 0 1 0 8.5 10M15.5 10A5 5 0 1 0 15.5 20A5 5 0 1 0 15.5 10"
        case .adjust: return "M6 4V9M6 13V20M4 11H8M12 4V13M12 17V20M10 15H14M18 4V7M18 11V20M16 9H20"
        case .ratio: return "M5 8V5H8M16 5H19V8M19 16V19H16M8 19H5V16M9 9H15V15H9Z"
        case .background: return "M4 4H20V20H4ZM4 12L12 4M4 20L20 4M12 20L20 12"
        case .speed: return "M4.5 17A9 9 0 1 1 19.5 17M12 14L16.5 9M12 12.5A1.5 1.5 0 1 0 12 15.5A1.5 1.5 0 1 0 12 12.5"
        case .volume: return "M4 9.5H7L12 5.5V18.5L7 14.5H4ZM15.5 9.5A4 4 0 0 1 15.5 14.5M18 7A8 8 0 0 1 18 17"
        case .muted: return "M4 9.5H7L12 5.5V18.5L7 14.5H4ZM15.5 9.5L20.5 14.5M20.5 9.5L15.5 14.5"
        case .trash: return "M5 7H19M9.5 7V4.5H14.5V7M6.5 7L7.5 19.5H16.5L17.5 7M10.5 11V16M13.5 11V16"
        case .animation: return "M4 16C7 6 10 6 12 12S17 18 20 8M4 20H20"
        case .mask: return "M4 4H20V20H4ZM12 7.5A4.5 4.5 0 1 0 12 16.5A4.5 4.5 0 1 0 12 7.5"
        case .cutout: return "M12 5A3.2 3.2 0 1 0 12 11.4A3.2 3.2 0 1 0 12 5M6 20C6 16 8.5 14 12 14S18 16 18 20M3 8V4H7M17 4H21V8"
        case .chroma: return "M15.5 4.5L19.5 8.5L10 18L5 19L6 14ZM13 7L17 11"
        case .crop: return "M7 3V17H21M3 7H17V21"
        case .move: return "M12 3V21M3 12H21M9 6L12 3L15 6M9 18L12 21L15 18M6 9L3 12L6 15M18 9L21 12L18 15"
        case .opacity: return "M12 3.5C16 8 18 11 18 14A6 6 0 0 1 6 14C6 11 8 8 12 3.5ZM6.5 15H17.5"
        case .replace: return "M4 9H17M13.5 5.5L17 9L13.5 12.5M20 15H7M10.5 11.5L7 15L10.5 18.5"
        case .copy: return "M9 9H20V20H9ZM5 15H4V4H15V5"
        case .freeze: return "M12 3V21M4.2 7.5L19.8 16.5M19.8 7.5L4.2 16.5M9.5 4.5L12 7L14.5 4.5M9.5 19.5L12 17L14.5 19.5"
        case .reverse: return "M11 6L4 12L11 18V6M20 6L13 12L20 18V6"
        case .detach: return "M4 6H14V13H4ZM17 20V11L21 10M17 20A2 2 0 1 1 13 20A2 2 0 1 1 17 20M7 17H9"
        case .toOverlay: return "M4 13H20V20H4ZM12 10V3M8.5 6.5L12 3L15.5 6.5"
        case .toMain: return "M4 13H20V20H4ZM12 3V10M8.5 6.5L12 10L15.5 6.5"
        case .blur: return "M10 6A6 6 0 1 0 10 18A6 6 0 1 0 10 6M14 6A6 6 0 0 1 14 18M18 7.5A7 7 0 0 1 18 16.5"
        case .voice: return "M12 4A2.8 2.8 0 0 1 14.8 6.8V11.5A2.8 2.8 0 0 1 9.2 11.5V6.8A2.8 2.8 0 0 1 12 4ZM6 11.5A6 6 0 0 0 18 11.5M12 17.5V20.5"
        case .beats: return "M4 14V10M8 18V6M12 15V9M16 20V4M20 14V10"
        case .fade: return "M4 19L12 6H20M4 19H20"
        case .edit: return "M5 19L6 14.5L15.5 5L19 8.5L9.5 18ZM13 7.5L16.5 11"
        case .style: return "M5 19L10.5 5H13.5L19 19M7.5 14H16.5"
        case .link: return "M10 14L14 10M9 10.5L6.5 13A3.3 3.3 0 0 0 11 17.5L13.5 15M15 13.5L17.5 11A3.3 3.3 0 0 0 13 6.5L10.5 9"
        case .magnet: return "M5 5V12A7 7 0 0 0 19 12V5H15V12A3 3 0 0 1 9 12V5ZM5 8H9M15 8H19"
        case .rotate: return "M19 12A7 7 0 1 1 16.5 6.6M19 4V8H15"
        case .flipH: return "M12 4V20M9 7L4 17H9ZM15 7L20 17H15Z"
        case .flipV: return "M4 12H20M7 9L17 4V9ZM7 15L17 20V15Z"
        case .search: return "M10.5 4A6.5 6.5 0 1 0 10.5 17A6.5 6.5 0 1 0 10.5 4M15.5 15.5L20 20"
        case .film: return "M4 5H20V19H4ZM8 5V19M16 5V19M4 9.5H8M4 14.5H8M16 9.5H20M16 14.5H20"
        case .photo: return "M4 5H20V19H4ZM4 16L9 11L13 15L15.5 12.5L20 17M15.5 8V8.5"
        case .folder: return "M4 6H10L12 8H20V18H4Z"
        case .record: return "M12 5A7 7 0 1 0 12 19A7 7 0 1 0 12 5"
        case .reset: return "M5 12A7 7 0 1 0 7.5 6.6M5 4V8H9"
        case .eye: return "M3 12C6 7.5 9 6 12 6S18 7.5 21 12C18 16.5 15 18 12 18S6 16.5 3 12ZM12 9.5A2.5 2.5 0 1 0 12 14.5A2.5 2.5 0 1 0 12 9.5"
        case .eyeOff: return "M3 12C6 7.5 9 6 12 6S18 7.5 21 12C18 16.5 15 18 12 18S6 16.5 3 12ZM5 4L19 20"
        case .transition: return "M4 6L11 12L4 18ZM20 6L13 12L20 18Z"
        case .layout: return "M4 5H20V19H4ZM4 12H20M12 5V12"
        case .up: return "M6 14.5L12 8.5L18 14.5"
        case .down: return "M6 9.5L12 15.5L18 9.5"
        case .diamond3D: return "M12 3L20 7.5V16.5L12 21L4 16.5V7.5ZM4 7.5L12 12L20 7.5M12 12V21"
        }
    }
}

/// Lê o caminho da tabela acima: M L H V C S A Z, só coordenadas absolutas e arcos de círculo.
private enum CutPathReader {
    static func path(_ data: String) -> Path {
        var path = Path()
        var at = CGPoint.zero
        var first = CGPoint.zero
        var control = CGPoint.zero
        for (op, n) in tokens(data) {
            var smooth = false
            switch op {
            case "M":
                at = CGPoint(x: n[0], y: n[1]); first = at
                path.move(to: at)
            case "L":
                for i in stride(from: 0, to: n.count - 1, by: 2) {
                    at = CGPoint(x: n[i], y: n[i + 1])
                    path.addLine(to: at)
                }
            case "H":
                for x in n { at.x = x; path.addLine(to: at) }
            case "V":
                for y in n { at.y = y; path.addLine(to: at) }
            case "C":
                for i in stride(from: 0, to: n.count - 5, by: 6) {
                    let c1 = CGPoint(x: n[i], y: n[i + 1])
                    control = CGPoint(x: n[i + 2], y: n[i + 3])
                    at = CGPoint(x: n[i + 4], y: n[i + 5])
                    path.addCurve(to: at, control1: c1, control2: control)
                }
                smooth = true
            case "S":
                for i in stride(from: 0, to: n.count - 3, by: 4) {
                    let c1 = CGPoint(x: 2 * at.x - control.x, y: 2 * at.y - control.y)
                    control = CGPoint(x: n[i], y: n[i + 1])
                    at = CGPoint(x: n[i + 2], y: n[i + 3])
                    path.addCurve(to: at, control1: c1, control2: control)
                }
                smooth = true
            case "A":
                for i in stride(from: 0, to: n.count - 6, by: 7) {
                    let to = CGPoint(x: n[i + 5], y: n[i + 6])
                    arc(&path, from: at, to: to, radius: n[i], large: n[i + 3] != 0, sweep: n[i + 4] != 0)
                    at = to
                }
            default:
                path.closeSubpath(); at = first
            }
            if !smooth { control = at }
        }
        return path
    }

    private static func tokens(_ data: String) -> [(Character, [CGFloat])] {
        var out: [(Character, [CGFloat])] = []
        var number = ""
        func flush() {
            if let v = Double(number), !out.isEmpty { out[out.count - 1].1.append(CGFloat(v)) }
            number = ""
        }
        for c in data {
            if c.isLetter { flush(); out.append((c, [])) }
            else if c == " " { flush() }
            else { number.append(c) }
        }
        flush()
        return out
    }

    /// Arco de círculo do SVG em curvas de até 90°.
    private static func arc(_ path: inout Path, from a: CGPoint, to b: CGPoint, radius: CGFloat, large: Bool, sweep: Bool) {
        let dx: CGFloat = b.x - a.x
        let dy: CGFloat = b.y - a.y
        let d: CGFloat = sqrt(dx * dx + dy * dy)
        guard d > 0.0001 else { return }
        let r: CGFloat = max(radius, d / 2)
        let h: CGFloat = sqrt(max(0, r * r - d * d / 4))
        let side: CGFloat = large == sweep ? -1 : 1
        let cx: CGFloat = (a.x + b.x) / 2 - side * h * dy / d
        let cy: CGFloat = (a.y + b.y) / 2 + side * h * dx / d
        let a0: CGFloat = atan2(a.y - cy, a.x - cx)
        var span: CGFloat = atan2(b.y - cy, b.x - cx) - a0
        if sweep && span < 0 { span += 2 * .pi }
        if !sweep && span > 0 { span -= 2 * .pi }
        let parts = max(1, Int((abs(span) / (.pi / 2)).rounded(.up)))
        let step: CGFloat = span / CGFloat(parts)
        let k: CGFloat = 4 / 3 * tan(step / 4)
        for i in 0..<parts {
            let t0: CGFloat = a0 + step * CGFloat(i)
            let t1: CGFloat = t0 + step
            let p0 = CGPoint(x: cx + r * cos(t0), y: cy + r * sin(t0))
            let p1 = CGPoint(x: cx + r * cos(t1), y: cy + r * sin(t1))
            let c0 = CGPoint(x: p0.x - k * r * sin(t0), y: p0.y + k * r * cos(t0))
            let c1 = CGPoint(x: p1.x + k * r * sin(t1), y: p1.y - k * r * cos(t1))
            path.addCurve(to: p1, control1: c0, control2: c1)
        }
    }
}

@MainActor func drawCutIcon(_ context: GraphicsContext, _ icon: CutIcon, at: CGPoint, size: CGFloat, color: Color) {
    let k: CGFloat = size / 24
    let path = icon.path.applying(CGAffineTransform(a: k, b: 0, c: 0, d: k, tx: at.x, ty: at.y))
    if icon.filled {
        context.fill(path, with: .color(color))
    } else {
        context.stroke(path, with: .color(color), style: StrokeStyle(lineWidth: 1.7 * k, lineCap: .round, lineJoin: .round))
    }
}

private struct CutIconShape: Shape {
    let path: Path
    func path(in rect: CGRect) -> Path {
        let k: CGFloat = rect.width / 24
        return path.applying(CGAffineTransform(a: k, b: 0, c: 0, d: k, tx: rect.minX, ty: rect.minY))
    }
}

struct CutGlyph: View {
    let icon: CutIcon
    let color: Color
    var size: CGFloat = 24
    var body: some View {
        let shape = CutIconShape(path: icon.path)
        Group {
            if icon.filled {
                shape.fill(color)
            } else {
                shape.stroke(color, style: StrokeStyle(lineWidth: 1.7 * size / 24, lineCap: .round, lineJoin: .round))
            }
        }
        .frame(width: size, height: size)
        .accessibilityHidden(true)
    }
}
