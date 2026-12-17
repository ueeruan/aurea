import SwiftUI

// =============================================================================
// CONTROLES NA TELA do Aurea Live2D: quadradinhos dos dois lados do personagem,
// cada um com um ponto no meio e uma linha até a parte que ele mexe. Arrastar o
// quadradinho (ou a própria parte, pela bolinha) mexe; dois toques centralizam. O
// cabelo puxado com força balança e volta sozinho. Quais existem, onde cada parte
// está e o que o dedo faz são do motor (Engine::query_character_pads e
// character_pad_move); gêmeo Android: CharacterPads.kt.
// =============================================================================
@MainActor final class CharacterPadsSwitch: ObservableObject {
    static let shared = CharacterPadsSwitch()
    /// "Controles na tela" (painel do personagem).
    @Published var on = true
    /// Há quadradinhos à mostra; separado da leitura, que muda a cada quadro com o cabelo balançando.
    @Published fileprivate(set) var shown = false

    func open(_ model: AureaModel) -> Bool {
        on && model.panel == .character && !model.sceneEditor && model.selection.count == 1
    }
    /// O palco é dos quadradinhos: as alças da camada e os botões do canto saem.
    func active(_ model: AureaModel) -> Bool { shown && open(model) }
}

@MainActor final class CharacterPadsState: ObservableObject {
    static let shared = CharacterPadsState()
    static let hair = 3
    private static let header = 2, stride = 8
    /// Na ordem de Engine::CharacterPad.
    private static let names = ["l2d_pad_head", "l2d_pad_gaze", "l2d_part_mouth", "l2d_part_hair", "l2d_sway",
                                "l2d_arm_left", "l2d_arm_right", "l2d_leg_left", "l2d_leg_right"]

    struct Pad: Identifiable, Equatable {
        let index: Int
        let id: Int
        let u: Float, v: Float
        let right: Bool
        let x: Float, y: Float
        let keyed: Float
        let flat: Bool
        @MainActor var label: String { AureaText.t(CharacterPadsState.names.indices.contains(id) ? CharacterPadsState.names[id] : "l2d_pad_head") }
    }

    /// O que está sob o dedo (CharacterPad); −1 = nada.
    @Published var held = -1
    @Published private(set) var pads: [Pad] = [] {
        didSet {
            let shown = !pads.isEmpty
            if CharacterPadsSwitch.shared.shown != shown { CharacterPadsSwitch.shared.shown = shown }
        }
    }
    private var last: [Float] = []
    private var still = 0
    private var moving = false

    func clear() {
        last = []
        still = 0
        if held != -1 { held = -1 }
        if !pads.isEmpty { pads = [] }
    }

    /// Parado há alguns quadros: só volta a ler quando algo muda.
    var resting: Bool { still >= 3 && !moving }
    func wake() { still = 0 }

    func read(_ model: AureaModel, _ layer: Int64) {
        let raw = model.engine.characterPads(layer).map(\.floatValue)
        moving = raw.count > 1 && raw[1] > 0.5
        guard raw != last else { still += 1; return }
        still = 0
        last = raw
        guard raw.count >= Self.header else { pads = []; return }
        let count = min(Int(raw[0]), (raw.count - Self.header) / Self.stride)
        pads = (0..<max(count, 0)).map { i in
            let o = Self.header + i * Self.stride
            return Pad(index: i, id: Int(raw[o]), u: raw[o + 1], v: raw[o + 2], right: raw[o + 3] > 0.5,
                       x: raw[o + 4], y: raw[o + 5], keyed: raw[o + 6], flat: raw[o + 7] > 0.5)
        }
    }
}

extension AureaModel {
    /// Um quadradinho do palco; `phase` 0 = começou, 1 = continua, 2 = soltou. Puxar o cabelo não para a reprodução.
    func characterPad(_ layer: Int64, _ pad: Int, _ x: Float, _ y: Float, phase: Int32) {
        if status.playing != 0 && pad != CharacterPadsState.hair { pause() }
        guard engine.characterPadMove(layer, pad: Int32(pad), x: x, y: y, phase: phase) else { return }
        CharacterPadsState.shared.wake()
        characterRevision += 1
        if phase == 2 { refreshModel(force: true) }
    }
}

private enum PadLook {
    static let glass = Color(red: 0.094, green: 0.106, blue: 0.133).opacity(0.85)
    static let wire = Color.white.opacity(0.95)
    /// O dedo anda isto (a partir do ponto) para ir do meio à borda.
    static let travel: CGFloat = 34, partTravel: CGFloat = 64, partReach: CGFloat = 44
}

@MainActor struct CharacterPadsOverlay: View {
    @EnvironmentObject private var model: AureaModel
    @ObservedObject private var state = CharacterPadsState.shared
    @ObservedObject private var viewZoom = StageViewZoom.shared
    @ObservedObject private var stage = CharacterPadsSwitch.shared

    var body: some View {
        if stage.open(model), let layer = model.primarySelection {
            GeometryReader { geo in
                let placed = StageZoomMath.fit(size: geo.size,
                                               composition: CGSize(width: CGFloat(model.compositionWidth), height: CGFloat(model.compositionHeight)),
                                               zoom: viewZoom.zoom, pan: viewZoom.pan)
                let grid = Self.place(state.pads, geo.size)
                ZStack(alignment: .topLeading) {
                    Canvas { context, _ in
                        for p in state.pads where grid.centers.indices.contains(p.index) {
                            guard let part = part(p, placed.scale, placed.origin) else { continue }
                            wire(&context, grid.centers[p.index], grid.box / 2, left: !p.right, part, held: state.held == p.id)
                        }
                    }
                    .allowsHitTesting(false)
                    .accessibilityHidden(true)
                    ForEach(state.pads) { p in
                        if let at = part(p, placed.scale, placed.origin) {
                            // A bolinha em cima do personagem também arrasta a parte.
                            Color.clear.frame(width: PadLook.partReach, height: PadLook.partReach).contentShape(Circle())
                                .modifier(PadDrag(layer: layer, pad: p, travel: PadLook.partTravel))
                                .position(at)
                                .accessibilityHidden(true)
                        }
                    }
                    ForEach(state.pads) { p in
                        if grid.centers.indices.contains(p.index) {
                            PadBox(layer: layer, pad: p, side: grid.box).position(grid.centers[p.index])
                        }
                    }
                }
                .environment(\.layoutDirection, .leftToRight)
            }
            .accessibilityElement(children: .contain)
            .accessibilityIdentifier("live2d.palco")
            .background(PadReader(layer: layer).id(layer))
        }
    }

    /// Duas colunas, na ordem do motor; cabem todos na altura que sobrar.
    private static func place(_ pads: [CharacterPadsState.Pad], _ size: CGSize) -> (box: CGFloat, centers: [CGPoint]) {
        let gap: CGFloat = 6, margin: CGFloat = 8
        let rows = CGFloat(max(1, pads.filter { !$0.right }.count, pads.filter(\.right).count))
        let box = min(max((size.height - gap * (rows + 1)) / rows, 34), 58)
        var centers = [CGPoint](repeating: .zero, count: pads.count)
        for right in [false, true] {
            let mine = pads.filter { $0.right == right }
            guard !mine.isEmpty else { continue }
            let step = min((size.height - gap) / CGFloat(mine.count), box + 26)
            let top = (size.height - step * CGFloat(mine.count)) / 2
            for (k, p) in mine.enumerated() {
                centers[p.index] = CGPoint(x: right ? size.width - margin - box / 2 : margin + box / 2, y: top + step * (CGFloat(k) + 0.5))
            }
        }
        return (box, centers)
    }

    private func part(_ p: CharacterPadsState.Pad, _ fit: CGFloat, _ origin: CGPoint) -> CGPoint? {
        var c: [Float] = []
        guard StageGeom.corners(model.detail, &c), c.count == 8 else { return nil }
        let x = c[0] + p.u * (c[2] - c[0]) + p.v * (c[6] - c[0])
        let y = c[1] + p.u * (c[3] - c[1]) + p.v * (c[7] - c[1])
        return CGPoint(x: origin.x + CGFloat(x) * fit, y: origin.y + CGFloat(y) * fit)
    }

    /// A linha que sai do quadradinho, faz a curva e termina na bolinha da parte.
    private func wire(_ context: inout GraphicsContext, _ center: CGPoint, _ half: CGFloat, left: Bool, _ part: CGPoint, held: Bool) {
        let from = CGPoint(x: center.x + (left ? half : -half), y: center.y)
        let mid = (from.x + part.x) / 2
        var path = Path()
        path.move(to: from)
        path.addCurve(to: part, control1: CGPoint(x: mid, y: from.y), control2: CGPoint(x: mid, y: part.y))
        let w: CGFloat = held ? 2.4 : 1.6
        context.stroke(path, with: .color(.black.opacity(0.35)), style: StrokeStyle(lineWidth: w + 2, lineCap: .round))
        context.stroke(path, with: .color(held ? AureaColors.accent : PadLook.wire.opacity(0.85)), style: StrokeStyle(lineWidth: w, lineCap: .round))
        let r: CGFloat = held ? 6 : 4.5
        func disc(_ r: CGFloat, _ color: Color) {
            context.fill(Path(ellipseIn: CGRect(x: part.x - r, y: part.y - r, width: 2 * r, height: 2 * r)), with: .color(color))
        }
        disc(r + 1.5, .black.opacity(0.35))
        disc(r, PadLook.wire)
        disc(r * 0.58, AureaColors.accent)
    }
}

/// Relê o motor só enquanto algo anda (dedo, cabelo, reprodução); parado, espera a próxima mudança.
@MainActor private struct PadReader: View {
    @EnvironmentObject private var model: AureaModel
    @ObservedObject private var state = CharacterPadsState.shared
    let layer: Int64
    @State private var awake = true

    var body: some View {
        SwiftUI.TimelineView(.animation(minimumInterval: nil, paused: !awake)) { time in
            Color.clear.onChange(of: time.date) { _ in
                state.read(model, layer)
                if model.status.playing == 0 && state.resting { awake = false }
            }
        }
        .allowsHitTesting(false)
        .accessibilityHidden(true)
        .onAppear { wake() }
        .onChange(of: model.characterRevision) { _ in wake() }
        .onChange(of: model.status.playhead) { _ in wake() }
        .onChange(of: model.status.playing) { _ in wake() }
        .onDisappear { state.clear() }
    }

    private func wake() {
        state.wake()
        awake = true
    }
}

/// Um arrasto de quadradinho, ou da parte dele em cima do personagem.
@MainActor private struct PadDrag: ViewModifier {
    @EnvironmentObject private var model: AureaModel
    let layer: Int64
    let pad: CharacterPadsState.Pad
    let travel: CGFloat
    @State private var from: CGPoint? = nil
    @State private var sent = false
    @GestureState private var touching = false

    func body(content: Content) -> some View {
        content
            .gesture(DragGesture(minimumDistance: 0)
                .updating($touching) { _, on, _ in on = true }
                .onChanged(changed))
            // Também quando o sistema cancela o gesto (aí `onEnded` não vem).
            .onChange(of: touching) { on in if !on { finish() } }
            .onDisappear(perform: finish)
    }

    private func changed(_ g: DragGesture.Value) {
        if from == nil {
            from = CGPoint(x: CGFloat(pad.x), y: CGFloat(pad.y))
            CharacterPadsState.shared.held = pad.id
        }
        guard let from, sent || hypot(g.translation.width, g.translation.height) >= 4 else { return }
        if !sent { UISelectionFeedbackGenerator().selectionChanged() }
        model.characterPad(layer, pad.id, Float(min(max(from.x + g.translation.width / travel, -1), 1)),
                           Float(min(max(from.y + g.translation.height / travel, -1), 1)), phase: sent ? 1 : 0)
        sent = true
    }

    private func finish() {
        guard from != nil else { return }
        from = nil
        CharacterPadsState.shared.held = -1
        if sent { model.characterPad(layer, pad.id, 0, 0, phase: 2) }
        sent = false
    }
}

@MainActor private struct PadBox: View {
    @EnvironmentObject private var model: AureaModel
    @ObservedObject private var state = CharacterPadsState.shared
    let layer: Int64
    let pad: CharacterPadsState.Pad
    let side: CGFloat

    var body: some View {
        Canvas { context, size in draw(&context, size) }
            .frame(width: side, height: side)
            .contentShape(Rectangle())
            .modifier(PadDrag(layer: layer, pad: pad, travel: PadLook.travel))
            .simultaneousGesture(TapGesture(count: 2).onEnded { put(0, 0) })
            .accessibilityElement()
            .accessibilityLabel(pad.label)
            .accessibilityValue("\(Int((pad.x * 100).rounded())), \(Int((pad.y * 100).rounded()))")
            .accessibilityIdentifier("live2d.palco.\(pad.id)")
            .accessibilityAction(named: AureaText.t("l2d_dir_left")) { put(pad.x - 0.25, pad.y) }
            .accessibilityAction(named: AureaText.t("l2d_dir_right")) { put(pad.x + 0.25, pad.y) }
            .modifier(PadUpDown(on: !pad.flat, up: { put(pad.x, pad.y - 0.25) }, down: { put(pad.x, pad.y + 0.25) }))
            .accessibilityAction(named: AureaText.t("l2d_pad_center")) { put(0, 0) }
    }

    private func put(_ x: Float, _ y: Float) {
        model.characterPad(layer, pad.id, min(max(x, -1), 1), min(max(y, -1), 1), phase: 0)
        model.characterPad(layer, pad.id, 0, 0, phase: 2)
    }

    private func draw(_ context: inout GraphicsContext, _ size: CGSize) {
        let held = state.held == pad.id
        let s = min(size.width, size.height)
        let edge: CGFloat = held ? 2 : 1.2
        let shape = Path(roundedRect: CGRect(origin: .zero, size: size).insetBy(dx: edge / 2, dy: edge / 2), cornerRadius: s * 0.26)
        context.fill(shape, with: .color(PadLook.glass))
        context.stroke(shape, with: .color(held ? AureaColors.accent : PadLook.wire.opacity(0.55)), lineWidth: edge)
        // O nome fica no rodapé quando há espaço; a pista do ponto, no meio.
        let named = s >= 44
        let c = CGPoint(x: size.width / 2, y: size.height / 2 - (named ? 4 : 0))
        let reach = s * 0.27
        var groove = Path()
        groove.move(to: CGPoint(x: c.x - reach, y: c.y)); groove.addLine(to: CGPoint(x: c.x + reach, y: c.y))
        if !pad.flat { groove.move(to: CGPoint(x: c.x, y: c.y - reach)); groove.addLine(to: CGPoint(x: c.x, y: c.y + reach)) }
        context.stroke(groove, with: .color(PadLook.wire.opacity(0.18)), style: StrokeStyle(lineWidth: 1.5, lineCap: .round))
        let dot = CGPoint(x: c.x + CGFloat(min(max(pad.x, -1), 1)) * reach, y: c.y + CGFloat(min(max(pad.y, -1), 1)) * reach)
        let r = s * (held ? 0.15 : 0.125)
        func disc(_ r: CGFloat, _ color: Color) {
            context.fill(Path(ellipseIn: CGRect(x: dot.x - r, y: dot.y - r, width: 2 * r, height: 2 * r)), with: .color(color))
        }
        disc(r * 1.65, AureaColors.accent.opacity(0.28))
        disc(r, AureaColors.accent)
        disc(r * 0.42, .white)
        if named {
            let label = Text(pad.label).font(.aurea(size: 8.5, weight: .semibold)).foregroundColor(PadLook.wire.opacity(0.8))
            context.draw(context.resolve(label), in: Self.footer(context.resolve(label).measure(in: CGSize(width: size.width - 6, height: 12)), size))
        }
        if pad.keyed > 0.5 {
            let k = CGPoint(x: size.width - 8, y: 8), q: CGFloat = 3
            var diamond = Path()
            diamond.move(to: CGPoint(x: k.x, y: k.y - q)); diamond.addLine(to: CGPoint(x: k.x + q, y: k.y))
            diamond.addLine(to: CGPoint(x: k.x, y: k.y + q)); diamond.addLine(to: CGPoint(x: k.x - q, y: k.y)); diamond.closeSubpath()
            if pad.keyed > 1.5 { context.fill(diamond, with: .color(AureaColors.accent)) }
            else { context.stroke(diamond, with: .color(AureaColors.accent), lineWidth: 1) }
        }
    }

    private static func footer(_ text: CGSize, _ size: CGSize) -> CGRect {
        CGRect(x: (size.width - text.width) / 2, y: size.height - text.height - 3, width: text.width, height: text.height)
    }
}

/// "Para cima" e "Para baixo" no VoiceOver, só nos controles que sobem e descem.
private struct PadUpDown: ViewModifier {
    let on: Bool
    let up: () -> Void
    let down: () -> Void
    func body(content: Content) -> some View {
        if on {
            content.accessibilityAction(named: AureaText.t("l2d_dir_up"), up).accessibilityAction(named: AureaText.t("l2d_dir_down"), down)
        } else {
            content
        }
    }
}
