// O PAINEL 3D SEM CAIXAS (31/12/2026): a bola em que se arrasta a luz e a página dela. A
// posição vira giro e altura da luz do objeto (as regras seguem no motor). Par do Android:
// Element3DMin.kt. A moldura e as páginas ficam no Panel3DView.swift.
import SwiftUI

/// O nome do objeto na barra de cima, só no desenho sem caixas.
struct PanelTitleIfMin: ViewModifier {
    let on: Bool
    let title: String?
    func body(content: Content) -> some View {
        if on { content.modifier(PublishBarTitle(title: title)) } else { content }
    }
}

/// A posição da luz na bola: giro e altura viram um ponto; atrás do objeto, o ponto fica vazado.
enum LightBallMath {
    /// (x, y) de −1 a 1 (y para baixo).
    static func point(rotation: Float, elevation: Float) -> CGPoint {
        let r: Double = Double(rotation) * .pi / 180
        let e: Double = Double(max(-90, min(90, elevation))) * .pi / 180
        return CGPoint(x: sin(r) * cos(e), y: -sin(e))
    }
    static func behind(_ rotation: Float) -> Bool { cos(Double(rotation) * .pi / 180) < -1e-4 }
    /// O giro e a altura do ponto tocado, na frente do objeto (fora da bola encosta na borda).
    static func light(x: Double, y: Double) -> (rotation: Float, elevation: Float) {
        let d: Double = hypot(x, y)
        let k: Double = d > 1 ? 1 / d : 1
        let e: Double = asin(max(-1, min(1, -y * k)))
        let c: Double = cos(e)
        let r: Double = c < 1e-3 ? 0 : asin(max(-1, min(1, x * k / c)))
        return (Float(r * 180 / .pi), Float(e * 180 / .pi))
    }
}

/// A bola em que se arrasta a luz.
struct LightBall: View {
    let rotation: Float
    let elevation: Float
    let lit: Bool
    let enabled: Bool
    let onStart: () -> Void
    let onMove: (Float, Float) -> Void
    let onEnd: () -> Void
    @State private var live: CGPoint?
    @State private var active = false
    @GestureState private var touching = false

    var body: some View {
        let turn: Float = live.map { Float($0.x) } ?? rotation
        let height: Float = live.map { Float($0.y) } ?? elevation
        GeometryReader { geo in
            face(turn, height, side: min(geo.size.width, geo.size.height))
                .contentShape(Rectangle())
                .highPriorityGesture(drag(side: min(geo.size.width, geo.size.height)), including: enabled ? .all : .subviews)
        }
        .aspectRatio(1, contentMode: .fit)
        .onChange(of: touching) { now in if !now { finish() } }
        .onDisappear(perform: finish)
        .accessibilityElement(children: .ignore)
        .accessibilityLabel(AureaText.t("amin_light_position"))
        .accessibilityValue("\(Int(turn.rounded()))°, \(Int(height.rounded()))°")
        .accessibilityAction(named: AureaText.t("amin_left")) { nudge(-10, 0) }
        .accessibilityAction(named: AureaText.t("amin_right")) { nudge(10, 0) }
        .accessibilityAction(named: AureaText.t("amin_up")) { nudge(0, 10) }
        .accessibilityAction(named: AureaText.t("amin_down")) { nudge(0, -10) }
        .accessibilityIdentifier("panel3d.light.ball")
    }

    private func drag(side: CGFloat) -> some Gesture {
        DragGesture(minimumDistance: 0)
            .updating($touching) { _, state, _ in state = true }
            .onChanged { value in
                let radius: CGFloat = max(1, side / 2 * 0.92)
                let at = LightBallMath.light(x: Double((value.location.x - side / 2) / radius), y: Double((value.location.y - side / 2) / radius))
                if !active { active = true; onStart() }
                live = CGPoint(x: CGFloat(at.rotation), y: CGFloat(at.elevation))
                onMove(at.rotation, at.elevation)
            }
            .onEnded { _ in finish() }
    }
    private func finish() {
        guard active else { return }
        active = false; live = nil; onEnd()
    }
    private func nudge(_ turn: Float, _ height: Float) {
        guard enabled else { return }
        onStart(); onMove(rotation + turn, max(-90, min(90, elevation + height))); onEnd()
    }

    private func face(_ turn: Float, _ height: Float, side: CGFloat) -> some View {
        let r: CGFloat = side / 2 * 0.92
        let at = LightBallMath.point(rotation: turn, elevation: height)
        let behind: Bool = LightBallMath.behind(turn)
        let bright: Double = behind ? 0.25 : lit ? 1 : 0.55
        let gray: Double = 0x5C / 255
        let hot = Color(red: 0xF1 / 255 * bright + gray * (1 - bright), green: 0xF5 / 255 * bright + gray * (1 - bright),
                        blue: 0xFA / 255 * bright + gray * (1 - bright))
        let middle = Color(red: 0x8D / 255, green: 0x9A / 255, blue: 0xA9 / 255)
        let dark = Color(red: 0x2B / 255, green: 0x36 / 255, blue: 0x41 / 255)
        return Canvas { context, size in
            let center = CGPoint(x: side / 2, y: side / 2)
            let spot = CGPoint(x: center.x + at.x * r * 0.72, y: center.y + at.y * r * 0.72)
            let disc = Path(ellipseIn: CGRect(x: center.x - r, y: center.y - r, width: r * 2, height: r * 2))
            let shade = Gradient(stops: [.init(color: hot, location: 0), .init(color: middle, location: 0.45), .init(color: dark, location: 1)])
            context.fill(disc, with: .radialGradient(shade, center: spot, startRadius: 0, endRadius: r * 1.75))
            let knob = CGPoint(x: center.x + at.x * r * 0.86, y: center.y + at.y * r * 0.86)
            func ring(_ radius: CGFloat) -> Path { Path(ellipseIn: CGRect(x: knob.x - radius, y: knob.y - radius, width: radius * 2, height: radius * 2)) }
            if behind { context.stroke(ring(8), with: .color(AureaSkin.brand), lineWidth: 2.5) }
            else { context.fill(ring(10), with: .color(AureaSkin.brand)); context.fill(ring(6), with: .color(.white)) }
        }
        .frame(width: side, height: side)
    }
}

/// A aba Luz: a bola à esquerda e os ajustes à direita.
struct LightMinFrame<Ball: View, Rows: View>: View {
    @ViewBuilder let ball: () -> Ball
    @ViewBuilder let rows: () -> Rows
    @State private var width: CGFloat = 340
    var body: some View {
        HStack(spacing: 0) {
            VStack(spacing: 6) {
                ball().frame(maxWidth: 150)
                Text(AureaText.t("amin_drag_light")).font(minFont(false, 12)).foregroundStyle(AureaColors.muted).lineLimit(1).minimumScaleFactor(0.8)
            }
            .padding(.leading, 12)
            .frame(width: width * 0.36)
            rows().frame(maxWidth: .infinity)
        }
        .padding(.top, 4)
        .background(GeometryReader { geo in
            Color.clear.onAppear { width = geo.size.width }.onChange(of: geo.size.width) { width = $0 }
        })
    }
}
