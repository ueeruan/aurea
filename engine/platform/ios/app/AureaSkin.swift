// =============================================================================
//  Aurea / platform / ios / app / AureaSkin.swift
//
//  O visual próprio do AUREA (31/12/2026), por cima da interface de sempre: nada muda de lugar.
//  Três formas saem da logo: o TUBO (degradê azul com a borda de baixo escura), a BOLINHA (luz no
//  alto à direita) e a FOLHA (dois cantos opostos bem redondos). As cores saem do tema.
//  Par do Android: `ui/theme/AureaSkin.kt`.
// =============================================================================
import SwiftUI
import UIKit

/// Mistura de duas cores em sRGB: `t` = 0 devolve `a`; 1, `b`. Guarda a transparência de `a`.
func aureaMix(_ a: Color, _ b: Color, _ t: Double) -> Color {
    func parts(_ c: Color) -> (CGFloat, CGFloat, CGFloat, CGFloat) {
        var r: CGFloat = 0, g: CGFloat = 0, b: CGFloat = 0, o: CGFloat = 1
        UIColor(c).getRed(&r, green: &g, blue: &b, alpha: &o)
        return (r, g, b, o)
    }
    let p = parts(a), q = parts(b)
    let k: CGFloat = CGFloat(min(max(t, 0), 1))
    let r: CGFloat = p.0 + (q.0 - p.0) * k
    let g: CGFloat = p.1 + (q.1 - p.1) * k
    let u: CGFloat = p.2 + (q.2 - p.2) * k
    return Color(.sRGB, red: Double(r), green: Double(g), blue: Double(u), opacity: Double(p.3))
}

enum AureaSkin {
    static var on: Bool { UiV2.shared.ligada }

    /// A cor do tubo, da bolinha e do play: a marca do tema. Sobre ela o texto é sempre branco, então
    /// uma marca clara (Old Aurea, temas personalizados) escurece até o branco ficar legível.
    static var brand: Color { underWhite(AureaColors.brand) }

    private static var layerBrand: Color?
    private static var layerTable: [UInt32] = []

    /// O tom da camada do tipo `kind` no tema atual (`AmClipColors`), refeito só quando a marca muda.
    static func layerArgb(kind: Int) -> UInt32 {
        let brand: Color = AureaColors.brand
        if layerTable.isEmpty || layerBrand != brand {
            let p = rgb(brand)
            func byte(_ v: Double) -> UInt32 { UInt32(min(max(Int(v * 255 + 0.5), 0), 255)) }
            let argb: UInt32 = 0xFF000000 | (byte(p.0) << 16) | (byte(p.1) << 8) | byte(p.2)
            layerBrand = brand
            layerTable = AmClipColors.table(brand: argb)
        }
        return layerTable[layerTable.indices.contains(kind) ? kind : 0]
    }

    private static func rgb(_ c: Color) -> (Double, Double, Double) {
        var r: CGFloat = 0, g: CGFloat = 0, b: CGFloat = 0, o: CGFloat = 1
        UIColor(c).getRed(&r, green: &g, blue: &b, alpha: &o)
        return (Double(r), Double(g), Double(b))
    }

    private static func luminance(_ c: Color) -> Double {
        func linear(_ v: Double) -> Double { v <= 0.03928 ? v / 12.92 : pow((v + 0.055) / 1.055, 2.4) }
        let p = rgb(c)
        let r: Double = 0.2126 * linear(p.0), g: Double = 0.7152 * linear(p.1), b: Double = 0.0722 * linear(p.2)
        return r + g + b
    }

    private static func underWhite(_ c: Color) -> Color {
        var out: Color = c
        var dark: Double = 0
        while 1.05 / (luminance(out) + 0.05) < 3.2 && dark < 0.6 {
            dark += 0.05
            out = aureaMix(c, .black, dark)
        }
        return out
    }

    private static func near(_ a: Color, _ b: Color) -> Bool {
        let p = rgb(a), q = rgb(b)
        let red: Double = abs(p.0 - q.0), green: Double = abs(p.1 - q.1), blue: Double = abs(p.2 - q.2)
        return red + green + blue < 0.06
    }

    /// A folha solta. Em tema em que o painel tem a cor do fundo ela clareia um pouco, para aparecer.
    static var panel: Color {
        guard near(AureaColors.editorPanel, AureaColors.editorCanvas) else { return AureaColors.editorPanel }
        return aureaMix(AureaColors.editorCanvas, AureaColors.text, 0.045)
    }

    /// O tubo da logo, de cima para baixo.
    static var tubeGradient: Gradient {
        let brand: Color = AureaSkin.brand
        return Gradient(stops: [
            .init(color: aureaMix(brand, .white, 0.32), location: 0),
            .init(color: brand, location: 0.3),
            .init(color: brand, location: 0.62),
            .init(color: aureaMix(brand, .black, 0.5), location: 0.93),
            .init(color: brand, location: 1),
        ])
    }
    static var tube: LinearGradient { LinearGradient(gradient: tubeGradient, startPoint: .top, endPoint: .bottom) }

    /// A bolinha cheia (o "+" do Início), num círculo de `size`.
    static func ball(_ size: CGFloat) -> RadialGradient {
        let c: Color = AureaSkin.brand
        let stops: [Gradient.Stop] = [.init(color: aureaMix(c, .white, 0.6), location: 0), .init(color: c, location: 0.45),
                                      .init(color: aureaMix(c, .black, 0.28), location: 1)]
        return RadialGradient(gradient: Gradient(stops: stops), center: UnitPoint(x: 0.64, y: 0.3), startRadius: 0, endRadius: size * 0.8)
    }

    /// O play: azul chapado, entre a marca e o destaque.
    static var play: Color { underWhite(aureaMix(AureaColors.brand, AureaColors.accent, 0.24)) }
    static let playShape = AureaLeaf(topLeft: 13, topRight: 5, bottomRight: 14, bottomLeft: 5)

    static let sheet: CGFloat = 24
    static let well: CGFloat = 18
    static let tileRadius: CGFloat = 15

    /// Raio de cartão e campo: o do visual novo, ou o de sempre com a interface antiga.
    static func radius(_ old: CGFloat, _ new: CGFloat = 14) -> CGFloat { on ? new : old }

    /// Fundo dos blocos (ferramentas, trilhos, campos).
    static var tile: Color {
        let sheet: Color = panel
        return near(AureaColors.chipHigh, sheet) ? aureaMix(sheet, AureaColors.text, 0.07) : AureaColors.chipHigh
    }
    static var wellFill: Color { AureaColors.fieldFilled }

    /// A folha das camadas: alto à esquerda e baixo à direita bem redondos.
    static func leaf(_ rect: CGRect) -> Path {
        let limit: CGFloat = max(0, min(rect.width, rect.height)) / 2
        let big: CGFloat = min(11, limit), small: CGFloat = min(4, limit)
        return AureaLeaf(topLeft: big, topRight: small, bottomRight: big, bottomLeft: small).path(in: rect)
    }
}

/// Retângulo com um raio por canto (o iOS 16 não tem `UnevenRoundedRectangle`).
struct AureaLeaf: Shape {
    var topLeft: CGFloat
    var topRight: CGFloat
    var bottomRight: CGFloat
    var bottomLeft: CGFloat

    func path(in rect: CGRect) -> Path {
        let limit: CGFloat = max(0, min(rect.width, rect.height)) / 2
        let tl = min(topLeft, limit), tr = min(topRight, limit), br = min(bottomRight, limit), bl = min(bottomLeft, limit)
        var p = Path()
        p.move(to: CGPoint(x: rect.minX + tl, y: rect.minY))
        p.addLine(to: CGPoint(x: rect.maxX - tr, y: rect.minY))
        p.addArc(center: CGPoint(x: rect.maxX - tr, y: rect.minY + tr), radius: tr, startAngle: .degrees(270), endAngle: .degrees(0), clockwise: false)
        p.addLine(to: CGPoint(x: rect.maxX, y: rect.maxY - br))
        p.addArc(center: CGPoint(x: rect.maxX - br, y: rect.maxY - br), radius: br, startAngle: .degrees(0), endAngle: .degrees(90), clockwise: false)
        p.addLine(to: CGPoint(x: rect.minX + bl, y: rect.maxY))
        p.addArc(center: CGPoint(x: rect.minX + bl, y: rect.maxY - bl), radius: bl, startAngle: .degrees(90), endAngle: .degrees(180), clockwise: false)
        p.addLine(to: CGPoint(x: rect.minX, y: rect.minY + tl))
        p.addArc(center: CGPoint(x: rect.minX + tl, y: rect.minY + tl), radius: tl, startAngle: .degrees(180), endAngle: .degrees(270), clockwise: false)
        p.closeSubpath()
        return p
    }
}

/// Em cima do tubo azul a bolinha dos ícones é branca (par do `LocalBoldBall`).
private struct BoldBallKey: EnvironmentKey { static let defaultValue: Color? = nil }
extension EnvironmentValues {
    var boldBall: Color? {
        get { self[BoldBallKey.self] }
        set { self[BoldBallKey.self] = newValue }
    }
}

extension View {
    /// Fundo em tubo.
    func aureaTube<S: InsettableShape>(_ shape: S) -> some View { background { shape.fill(AureaSkin.tube) } }

    /// Fundo da aba/escolha: ligada em tubo; desligada em `idle`.
    func aureaPick<S: InsettableShape>(_ on: Bool, _ shape: S, idle: Color = .clear) -> some View {
        background {
            if on { shape.fill(AureaSkin.tube) } else { shape.fill(idle) }
        }
    }

    /// Escolha ligada: tubo, ícone branco e bolinha branca.
    func aureaPicked<S: InsettableShape>(_ on: Bool, _ shape: S, idle: Color = .clear) -> some View {
        aureaPick(on, shape, idle: idle).environment(\.boldBall, on ? Color.white : nil)
    }

    /// A folha solta dos painéis (par do `looseSheet` do Android).
    @ViewBuilder func aureaLooseSheet(_ show: Bool) -> some View {
        if show {
            frame(maxWidth: .infinity, maxHeight: .infinity)
                .background(AureaSkin.panel)
                .clipShape(RoundedRectangle(cornerRadius: AureaSkin.sheet))
                .padding(.horizontal, 8).padding(.top, 8).padding(.bottom, 6)
        } else { self }
    }

    /// O disco atrás dos botões soltos das barras.
    @ViewBuilder func aureaDisc(_ show: Bool = AureaSkin.on, size: CGFloat = 34) -> some View {
        if show { background { Circle().fill(AureaColors.chip).frame(width: size, height: size) } } else { self }
    }
}
