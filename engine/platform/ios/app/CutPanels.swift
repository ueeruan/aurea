// =============================================================================
//  Aurea / platform / ios / app / CutPanels.swift
//
//  AUREACUT · o painel aberto e os painéis do clipe escolhido (par do
//  cut/CutPanels.kt). O motor edita; aqui só saem valores, um passo de
//  desfazer por arrasto.
// =============================================================================
import SwiftUI
import UIKit

@MainActor struct CutPanelHost: View {
    @EnvironmentObject private var model: AureaModel
    @EnvironmentObject private var state: CutState
    let board: CutBoard

    private func done() { leavePanel(model, state) }

    var body: some View {
        if let panel = state.panel {
            if panel.ofClip { clipPanel(panel).id(model.primarySelection ?? 0) } else { projectPanel(panel) }
        }
    }

    @ViewBuilder private func projectPanel(_ panel: CutPanel) -> some View {
        switch panel {
        case .media(let overlay, let replace): CutMediaPanel(overlay: overlay, replace: replace, done: done)
        case .audio: CutAudioPanel(done: done)
        case .voice: CutVoicePanel(done: done)
        case .text(let tab): CutTextPanel(start: tab, done: done)
        case .stickers: CutStickerPanel(done: done)
        case .captions: CutCaptionsPanel(board: board, done: done)
        case .ratio: CutRatioPanel(done: done)
        case .background: CutBackgroundPanel(board: board, done: done)
        case .project: CutProjectPanel(done: done)
        default: lookPanel(panel)
        }
    }

    @ViewBuilder private func lookPanel(_ panel: CutPanel) -> some View {
        switch panel {
        case .effects(let clip, let sound): CutEffectsPanel(clip: clip, sound: sound, done: done)
        case .effectControls(let effect, let title, let idle):
            CutEffectControls(effect: UInt32(max(0, effect)), title: title, idle: idle, done: done).id(effect)
        case .filters(let clip): CutFiltersPanel(clip: clip, done: done)
        case .adjust(let clip): CutAdjustPanel(clip: clip, done: done)
        case .transition(let outgoing, let incoming):
            CutTransitionPanel(board: board, outgoing: outgoing, incoming: incoming, done: done).id(incoming)
        default: EmptyView()
        }
    }

    @ViewBuilder private func clipPanel(_ panel: CutPanel) -> some View {
        switch panel {
        case .speed: CutSpeedPanel(done: done)
        case .volume: CutVolumePanel(done: done)
        case .animation: CutAnimationPanel(done: done)
        case .mask: CutMaskPanel(done: done)
        case .transform: CutTransformPanel(done: done)
        case .blend: CutBlendPanel(done: done)
        case .shapeColor: CutShapePanel(done: done)
        default: EmptyView()
        }
    }
}

private extension CutPanel {
    /// Vale para o clipe escolhido: recomeça quando a escolha muda.
    var ofClip: Bool {
        switch self {
        case .speed, .volume, .animation, .mask, .transform, .blend, .shapeColor: return true
        default: return false
        }
    }
}

// --- Leitura do clipe escolhido ---------------------------------------------------

func cutPercent(_ v: Float) -> String { "\(Int(v.rounded()))%" }
func cutDegrees(_ v: Float) -> String { "\(Int(v.rounded()))°" }
func cutTenths(_ v: Float) -> String { String(format: "%.1fs", v) }

/// O detalhe da camada escolhida, nas unidades do motor.
@MainActor enum CutDetail {
    static func value(_ model: AureaModel, _ key: String, _ fallback: Float = 0) -> Float {
        (model.detail[key] as? NSNumber)?.floatValue ?? fallback
    }
    static func bits(_ model: AureaModel, _ key: String) -> UInt32 {
        (model.detail[key] as? NSNumber)?.uint32Value ?? 0
    }
    /// Componente `index` de um vetor do detalhe (posição, escala, giro).
    static func part(_ model: AureaModel, _ key: String, _ index: Int, _ fallback: Float = 0) -> Float {
        let values: [Float] = StageGeom.floats(model.detail[key])
        return values.indices.contains(index) ? values[index] : fallback
    }
    static func fps(_ model: AureaModel) -> Float {
        let fps = Float(model.compositionFps)
        return fps > 0 ? fps : 30
    }
    static func start(_ model: AureaModel) -> Int { Int(model.selectedLayer?.startFrame ?? 0) }
    static func end(_ model: AureaModel) -> Int { Int(model.selectedLayer?.endFrame ?? 0) }
    static func length(_ model: AureaModel) -> Int { max(1, end(model) - start(model)) }

    /// Há keyframe de alguma destas propriedades no cabeçote.
    static func keyed(_ model: AureaModel, _ properties: [UInt32]) -> Bool {
        guard let id = model.primarySelection else { return false }
        let at: Int32 = model.localPlayhead
        let keys: [KeyframeItem] = model.keysForLayer(id) ?? []
        return keys.contains { key in
            key.time == at && key.effectIndex == UInt32.max && properties.contains(key.property)
        }
    }

    /// O valor atual de uma propriedade de transformação.
    static func transform(_ model: AureaModel, _ property: UInt32) -> Float {
        switch property {
        case 0...2: return part(model, "position", Int(property))
        case 3...5: return part(model, "scale", Int(property) - 3, 1)
        case 6...8: return part(model, "rotation", Int(property) - 6)
        case 12: return value(model, "opacity", 1)
        case 32: return value(model, "audioVolume", 1)
        default: return 0
        }
    }

    /// ◆: liga ou tira o keyframe do grupo no cabeçote, num passo só.
    static func toggleKey(_ model: AureaModel, _ properties: [UInt32]) {
        guard let id = model.primarySelection else { return }
        let here: Bool = keyed(model, properties)
        let at: Int32 = model.localPlayhead
        let values: [Float] = properties.map { transform(model, $0) }
        model.beginGesture(here ? "remover keyframe" : "adicionar keyframe")
        model.mutate { core in
            for (i, property) in properties.enumerated() {
                if here { core.deleteKeyframe(forLayer: id, property: property, time: at) }
                else { core.insertKeyframe(forLayer: id, property: property, time: at, value: values[i]) }
            }
        }
        model.endGesture()
    }
}

/// Fileira horizontal de fichas dos painéis.
@MainActor struct CutStrip<Content: View>: View {
    var spacing: CGFloat = 10
    @ViewBuilder let content: () -> Content
    var body: some View {
        ScrollView(.horizontal, showsIndicators: false) {
            HStack(alignment: .top, spacing: spacing, content: content).padding(.vertical, 8)
        }
    }
}

// --- Velocidade ----------------------------------------------------------------------

private let cutCurveNames: [String] = ["ac_curve_flat", "ac_curve_montage", "ac_curve_hero", "ac_curve_bullet",
                                       "ac_curve_fast_in", "ac_curve_fast_out", "ac_curve_jump", "ac_curve_smooth"]
private let cutSpeedPresets: [Float] = [0.25, 0.5, 1, 1.5, 2, 4, 8]

private func cutTimes(_ v: Float) -> String {
    let whole: Float = v.rounded()
    return abs(v - whole) < 0.005 ? "\(Int(whole))×" : String(format: "%.2f×", v)
}

@MainActor private struct CutSpeedPanel: View {
    @EnvironmentObject private var model: AureaModel
    let done: () -> Void
    @State private var picked: Int?
    @State private var fromSpeed: Float = 1
    @State private var fromLength = 1
    /// Cabeçalho de 8, amostras e chaves (tempo, ×, interpolação) do motor.
    @State private var curve: [Float] = []

    private var id: Int64 { model.primarySelection ?? 0 }
    private var flags: UInt32 { CutDetail.bits(model, "timeFlags") }
    /// Velocidade em curva (64) ou tempo remapeado (4).
    private var varies: Bool { flags & (64 | 4) != 0 }
    private var tab: Int { picked ?? (varies ? 1 : 0) }

    var body: some View {
        if model.selectedLayer != nil {
            CutPanelFrame(title: AureaText.t("ac_tool_speed"), tag: "speed", onDone: done) {
                VStack(spacing: 0) {
                    CutTabs(labels: [AureaText.t("ac_speed_normal"), AureaText.t("ac_speed_curve")], selected: tab, tag: "cut.speed.tab") { i in
                        picked = i
                        if i == 0 && varies { setMode(0) }
                    }
                    CutPanelBody {
                        if tab == 0 { normal } else { curves }
                        CutSwitchRow(label: AureaText.t("ac_keep_pitch"), on: flags & 128 != 0, tag: "cut.speed.pitch") { on in
                            let layer: Int64 = id
                            model.mutate { $0.setKeepPitch(forLayer: layer, on: on) }
                            model.refreshModel(force: true)
                        }
                    }
                }
            }
            .onAppear { reload() }
            .onChange(of: model.status.modelRevision) { _ in reload() }
        }
    }

    /// A barra é logarítmica: 1× fica no meio do caminho entre 0,1× e 10×.
    @ViewBuilder private var normal: some View {
        let speed: Float = CutDetail.value(model, "speed", 1)
        let shown: Float = logf(speed.clamped(to: 0.1...10))
        let length: Int = CutDetail.length(model)
        CutSlider(label: AureaText.t("ac_tool_speed"), value: shown, range: logf(0.1)...logf(10), tag: "cut.speed.value",
                  origin: 0, reset: 0, format: { cutTimes(expf($0)) },
                  onStart: {
                      fromSpeed = speed
                      fromLength = length
                      model.beginGesture("velocidade")
                  },
                  onEnd: { model.endGesture() },
                  onChange: { model.cutSpeed(id, from: fromSpeed, length: fromLength, speed: expf($0)) })
        let chosen: Int = cutSpeedPresets.firstIndex { abs($0 - speed) < 0.01 } ?? -1
        CutChips(labels: cutSpeedPresets.map(cutTimes), selected: chosen, tag: "cut.speed.preset") { i in
            model.cutSpeed(id, from: speed, length: length, speed: cutSpeedPresets[i])
        }
        CutNote(AureaText.t("ac_speed_length", CutModel.seconds(length, model.compositionFps)))
    }

    @ViewBuilder private var curves: some View {
        CutChips(labels: cutCurveNames.map { AureaText.t($0) }, selected: -1, tag: "cut.speed.curve") { i in
            model.beginGesture("curva de velocidade")
            setMode(1)
            if model.engine.applySpeedCurve(UInt32(i), forLayer: id) { model.unaliasThumbs(id) }
            model.endGesture()
            reload()
        }
        if curve.count > 8 && Int(curve[5]) == 1 {
            CutSpeedGraph(layer: id, data: curve, reload: reload)
            CutNote(AureaText.t("ac_speed_graph_hint"))
        } else {
            CutNote(AureaText.t("ac_speed_curve_hint"))
        }
    }

    private func reload() {
        let next: [Float] = model.engine.speedCurve(id, samples: 96).map { $0.floatValue }
        if next != curve { curve = next }
    }

    /// 0 constante, 1 em curva.
    private func setMode(_ mode: Int) {
        let layer: Int64 = id
        let info: [NSNumber] = model.engine.speedCurve(layer, samples: 2)
        let now: Int = info.count > 5 ? info[5].intValue : 0
        guard mode != now else { return }
        let before: UInt32 = flags
        model.beginGesture("modo do tempo")
        if before & 4 != 0 { model.mutate { $0.setTimeRemap(false, forLayer: layer) } }
        if mode == 0 { _ = model.engine.applySpeedCurve(8, forLayer: layer) }
        else if before & 64 == 0 { _ = model.engine.applySpeedCurve(0, forLayer: layer) }
        model.endGesture()
        model.unaliasThumbs(layer)
        reload()
    }
}

/// O gráfico da velocidade: arrastar um ponto muda, tocar na linha cria, segurar apaga.
@MainActor private struct CutSpeedGraph: View {
    @EnvironmentObject private var model: AureaModel
    let layer: Int64
    let data: [Float]
    let reload: () -> Void

    private struct Grab {
        var index: Int32
        let fresh: Bool
        let began: Date
        var moved = false
    }
    @State private var grab: Grab?
    @GestureState private var touching = false

    private var samples: Int { Int(data[0]) }
    private var keys: Int { Int(data[1]) }
    private var from: Float { data[2] }
    private var length: Float { max(1, data[3] - data[2]) }

    private func x(_ time: Float, _ width: CGFloat) -> CGFloat { CGFloat((time - from) / length) * width }
    private func y(_ speed: Float, _ height: CGFloat) -> CGFloat {
        let unit: Float = logf(speed.clamped(to: 0.1...10)) / logf(10)
        return height / 2 - CGFloat(unit) * height / 2 * 0.9
    }
    private func speed(_ at: CGFloat, _ height: CGFloat) -> Float {
        let unit: CGFloat = (height / 2 - at) / (height / 2 * 0.9)
        return expf(Float(unit) * logf(10)).clamped(to: 0.1...10)
    }
    private func time(_ at: CGFloat, _ width: CGFloat) -> Int64 {
        Int64((from + Float(at / max(1, width)) * length).rounded())
    }
    private func point(_ key: Int, _ size: CGSize) -> CGPoint? {
        let o: Int = 8 + samples + key * 3
        guard o + 1 < data.count else { return nil }
        return CGPoint(x: x(data[o], size.width), y: y(data[o + 1], size.height))
    }

    var body: some View {
        GeometryReader { box in
            Canvas { context, size in draw(context, size) }
                .contentShape(Rectangle())
                .highPriorityGesture(drag(box.size))
        }
        .frame(height: 120)
        .background(AureaColors.chip)
        .clipShape(RoundedRectangle(cornerRadius: 12))
        .padding(.vertical, 8)
        .accessibilityElement()
        .accessibilityLabel(AureaText.t("ac_speed_curve"))
        .accessibilityIdentifier("cut.speed.graph")
        .onChange(of: touching) { on in if !on { finish() } }
        .onDisappear { finish() }
    }

    private func drag(_ size: CGSize) -> some Gesture {
        DragGesture(minimumDistance: 0)
            .updating($touching) { _, on, _ in on = true }
            .onChanged { value in
                if grab == nil { begin(value.startLocation, size) }
                guard var held = grab else { return }
                if !held.moved && hypot(value.translation.width, value.translation.height) < 8 { return }
                held.moved = true
                if held.index >= 0 {
                    held.index = model.engine.editSpeedKey(layer, index: held.index, time: time(value.location.x, size.width),
                                                           speed: speed(value.location.y, size.height), interpolation: -1)
                    reload()
                }
                grab = held
            }
            .onEnded { _ in
                if let held = grab, !held.moved, !held.fresh, held.index >= 0, Date().timeIntervalSince(held.began) > 0.45 {
                    if model.engine.removeSpeedKey(layer, index: UInt32(held.index)) { model.unaliasThumbs(layer) }
                }
                finish()
            }
    }

    private func begin(_ at: CGPoint, _ size: CGSize) {
        var index: Int32 = -1
        var best: CGFloat = .greatestFiniteMagnitude
        for key in 0..<max(0, keys) {
            guard let p = point(key, size) else { continue }
            let dx: CGFloat = abs(p.x - at.x), dy: CGFloat = abs(p.y - at.y)
            if dx < 24 && dy < 34 && dx + dy < best { best = dx + dy; index = Int32(key) }
        }
        let fresh: Bool = index < 0
        model.pause()
        model.beginGesture("curva de velocidade")
        if fresh {
            index = model.engine.editSpeedKey(layer, index: -1, time: time(at.x, size.width), speed: 0, interpolation: -1)
            reload()
        }
        grab = Grab(index: index, fresh: fresh, began: Date())
    }

    /// Também quando o sistema cancela o toque: o grupo de desfazer nunca fica aberto.
    private func finish() {
        guard grab != nil else { return }
        grab = nil
        model.endGesture()
        reload()
    }

    private func draw(_ context: GraphicsContext, _ size: CGSize) {
        var middle = Path()
        middle.move(to: CGPoint(x: 0, y: size.height / 2))
        middle.addLine(to: CGPoint(x: size.width, y: size.height / 2))
        context.stroke(middle, with: .color(AureaColors.hairline), lineWidth: 1)
        var line = Path()
        let last: CGFloat = CGFloat(max(1, samples - 1))
        for i in 0..<max(0, samples) where 8 + i < data.count {
            let p = CGPoint(x: CGFloat(i) / last * size.width, y: y(data[8 + i], size.height))
            if i == 0 { line.move(to: p) } else { line.addLine(to: p) }
        }
        context.stroke(line, with: .color(AureaColors.accent), lineWidth: 2)
        let head: CGFloat = x(Float(model.localPlayhead), size.width)
        if head >= 0 && head <= size.width {
            var mark = Path()
            mark.move(to: CGPoint(x: head, y: 0))
            mark.addLine(to: CGPoint(x: head, y: size.height))
            context.stroke(mark, with: .color(.white.opacity(0.7)), lineWidth: 1)
        }
        for key in 0..<max(0, keys) {
            guard let p = point(key, size) else { continue }
            context.fill(Path(ellipseIn: CGRect(x: p.x - 6, y: p.y - 6, width: 12, height: 12)), with: .color(.white))
            context.fill(Path(ellipseIn: CGRect(x: p.x - 4, y: p.y - 4, width: 8, height: 8)), with: .color(AureaColors.accent))
        }
    }
}

// --- Volume --------------------------------------------------------------------------

@MainActor private struct CutVolumePanel: View {
    @EnvironmentObject private var model: AureaModel
    let done: () -> Void

    private var id: Int64 { model.primarySelection ?? 0 }
    private var flags: UInt32 { CutDetail.bits(model, "audioFlags") }

    private func write(_ body: (AureaEngine) -> Void) {
        model.mutate(body)
        model.refreshModel(force: true)
    }

    var body: some View {
        let layer: Int64 = id
        let fps: Float = CutDetail.fps(model)
        let most: Float = (Float(CutDetail.length(model)) / fps).clamped(to: 0.1...10)
        let muted: Bool = flags & 1 != 0
        CutPanelFrame(title: AureaText.t("ac_tool_volume"), tag: "volume", onDone: done) {
            CutPanelBody {
                CutSlider(label: AureaText.t("ac_tool_volume"), value: CutDetail.value(model, "audioVolume", 1) * 100, range: 0...200,
                          tag: "cut.volume.value", reset: 100, enabled: !muted, format: cutPercent,
                          key: CutDetail.keyed(model, [32]), onKey: { CutDetail.toggleKey(model, [32]) },
                          onStart: { model.beginGesture("volume") }, onEnd: { model.endGesture() }, onChange: setVolume)
                CutSlider(label: AureaText.t("ac_fade_in"), value: CutDetail.value(model, "audioFadeIn") / fps, range: 0...most,
                          tag: "cut.volume.in", reset: 0, format: cutTenths,
                          onStart: { model.beginGesture("fade") }, onEnd: { model.endGesture() },
                          onChange: { v in write { $0.setLayer(layer, fadeIn: Int32((v * fps).rounded())) } })
                CutSlider(label: AureaText.t("ac_fade_out"), value: CutDetail.value(model, "audioFadeOut") / fps, range: 0...most,
                          tag: "cut.volume.out", reset: 0, format: cutTenths,
                          onStart: { model.beginGesture("fade") }, onEnd: { model.endGesture() },
                          onChange: { v in write { $0.setLayer(layer, fadeOut: Int32((v * fps).rounded())) } })
                CutSlider(label: AureaText.t("ac_pan"), value: CutDetail.value(model, "audioPan") * 100, range: -100...100,
                          tag: "cut.volume.pan", origin: 0, reset: 0,
                          onStart: { model.beginGesture("balanço") }, onEnd: { model.endGesture() },
                          onChange: { v in write { $0.setLayer(layer, audioPan: v / 100) } })
                CutSwitchRow(label: AureaText.t("ac_mute"), on: muted, tag: "cut.volume.mute") { on in
                    write { $0.setLayer(layer, audioMuted: on) }
                }
            }
        }
    }

    private func setVolume(_ percent: Float) {
        let layer: Int64 = id
        let value: Float = (percent / 100).clamped(to: 0...2)
        let at: Int32 = model.localPlayhead
        let animated: Bool = flags & 8 != 0
        write { core in
            if animated { core.insertKeyframe(forLayer: layer, property: 32, time: at, value: value) }
            else { core.setLayer(layer, audioVolume: value) }
        }
    }
}

// --- Animação de entrada e saída --------------------------------------------------------

private let cutMotionNames: [String] = ["ac_none", "ae_transition_dissolve", "ae_transition_slide_up", "ae_transition_slide_left",
                                        "ae_transition_zoom", "ae_transition_spin"]

@MainActor private struct CutAnimationPanel: View {
    @EnvironmentObject private var model: AureaModel
    let done: () -> Void
    @State private var tab = 0

    private var out: Bool { tab == 1 }
    /// Tipo de entrada bits 0..3, de saída 4..7; quadros de entrada 8..19, de saída 20..31.
    private var packed: UInt32 { CutDetail.bits(model, "transitions") }
    private var type: Int { Int(out ? (packed >> 4) & 0xF : packed & 0xF) }
    private var frames: Int { Int(out ? packed >> 20 : (packed >> 8) & 0xFFF) }

    var body: some View {
        let fps: Float = CutDetail.fps(model)
        let most: Float = (Float(CutDetail.length(model)) / 2 / fps).clamped(to: 0.1...5)
        CutPanelFrame(title: AureaText.t("ac_tool_animation"), tag: "animation", onDone: done) {
            VStack(spacing: 0) {
                CutTabs(labels: [AureaText.t("ac_animation_in"), AureaText.t("ac_animation_out")], selected: tab, tag: "cut.animation.tab") { tab = $0 }
                CutPanelBody {
                    CutStrip {
                        ForEach(cutMotionNames.indices, id: \.self) { i in
                            CutTile(label: AureaText.t(cutMotionNames[i]), on: type == i, tag: "cut.animation.\(i)", badge: nil,
                                    action: { pick(i) }) { CutMotionPicture(type: i, out: out) }
                                .frame(width: 66)
                        }
                    }
                    if type != 0 {
                        CutSlider(label: AureaText.t("ac_duration"), value: Float(frames) / fps, range: 0.1...most, tag: "cut.animation.length",
                                  format: cutTenths, onStart: { model.beginGesture("duração") }, onEnd: { model.endGesture() },
                                  onChange: { set(type, max(1, Int(($0 * fps).rounded()))) })
                    }
                }
            }
        }
    }

    private func set(_ type: Int, _ length: Int) {
        guard let id = model.primarySelection else { return }
        let leaving: Bool = out
        model.engine.setTransition(forLayer: id, out: leaving, type: UInt32(type), frames: UInt32(max(0, length)))
        model.refreshModel(force: true)
    }

    private func pick(_ i: Int) {
        let half: Int = Int((CutDetail.fps(model) * 0.5).rounded())
        let length: Int = frames > 0 ? frames : half
        set(i, length)
        guard i != 0 else { return }
        let first: Int = CutDetail.start(model)
        model.pause()
        model.seek(toFrame: Int64(out ? max(first, CutDetail.end(model) - length) : first))
        model.play()
    }
}

/// O desenho de cada movimento, em laço.
@MainActor private struct CutMotionPicture: View {
    @Environment(\.accessibilityReduceMotion) private var reduceMotion
    let type: Int
    let out: Bool

    var body: some View {
        if type == 0 {
            CutGlyph(icon: .close, color: AureaColors.muted, size: 22)
        } else {
            SwiftUI.TimelineView(.animation(paused: reduceMotion)) { clock in
                let loop: Double = clock.date.timeIntervalSinceReferenceDate.truncatingRemainder(dividingBy: 1.5)
                let t: Double = reduceMotion ? 1 : min(1, loop / 0.7)
                Canvas { context, size in draw(context, size, CGFloat(t)) }
            }
            .frame(width: 38, height: 38)
        }
    }

    private func draw(_ base: GraphicsContext, _ size: CGSize, _ t: CGFloat) {
        let rest: CGFloat = 1 - t
        let eased: CGFloat = 1 - rest * rest * rest
        let k: CGFloat = out ? 1 - eased : eased
        var context = base
        let dx: CGFloat = type == 3 ? (1 - k) * size.width : 0
        let dy: CGFloat = type == 2 ? (1 - k) * size.height : 0
        context.translateBy(x: size.width / 2 + dx, y: size.height / 2 + dy)
        if type == 4 || type == 5 { context.scaleBy(x: max(0.02, k), y: max(0.02, k)) }
        if type == 5 { context.rotate(by: .degrees(Double(1 - k) * -180)) }
        if type == 1 { context.opacity = Double(k) }
        let box = CGRect(x: -size.width * 0.38, y: -size.height * 0.3, width: size.width * 0.76, height: size.height * 0.6)
        context.fill(Path(roundedRect: box, cornerRadius: 5), with: .color(AureaColors.accent))
    }
}

// --- Máscara -------------------------------------------------------------------------

/// Forma do motor → desenho (preset de forma) e nome.
private struct CutMaskKind: Identifiable {
    let id: Int
    let picture: Int
    let name: String
}
private let cutMaskKinds: [CutMaskKind] = [
    CutMaskKind(id: 0, picture: 10, name: "ac_mask_rect"), CutMaskKind(id: 1, picture: 0, name: "ac_mask_circle"),
    CutMaskKind(id: 8, picture: 25, name: "sh_shape_diamond"), CutMaskKind(id: 3, picture: 4, name: "sh_shape_triangle"),
    CutMaskKind(id: 4, picture: 16, name: "sh_shape_pentagon"), CutMaskKind(id: 5, picture: 6, name: "mask_hexagon"),
    CutMaskKind(id: 6, picture: 15, name: "sh_shape_octagon"), CutMaskKind(id: 7, picture: 11, name: "editor_estrela"),
]

/// A silhueta de um preset de forma na cor do painel.
@MainActor struct CutShapePicture: View {
    let preset: Int
    var color: Color = AureaColors.text
    var size: CGFloat = 34
    var body: some View {
        color.mask { ShellShapeGlyph(preset: preset) }.frame(width: size, height: size)
    }
}

@MainActor private struct CutMaskPanel: View {
    @EnvironmentObject private var model: AureaModel
    let done: () -> Void

    private var id: Int64 { model.primarySelection ?? 0 }

    private func start() { model.beginGesture("máscara") }
    private func end() { model.endGesture(); model.refreshMasks() }

    var body: some View {
        let mask: MaskItem? = model.masks.last
        CutPanelFrame(title: AureaText.t("ac_tool_mask"), tag: "mask", onDone: done, leading: {
            if let mask {
                CutHeadAction(label: AureaText.t("ac_remove"), tag: "cut.mask.remove", enabled: true) {
                    if model.engine.removeMask(id, mask: mask.id) { update() }
                }
            }
        }) {
            CutPanelBody {
                CutStrip {
                    ForEach(cutMaskKinds) { kind in
                        CutTile(label: AureaText.t(kind.name), on: false, tag: "cut.mask.\(kind.id)", badge: nil,
                                action: { pick(kind.id) }) { CutShapePicture(preset: kind.picture) }
                            .frame(width: 62)
                    }
                }
                if let mask { controls(mask) } else { CutNote(AureaText.t("ac_mask_hint")) }
            }
        }
        .onAppear { model.refreshMasks() }
        .onChange(of: model.status.modelRevision) { _ in model.refreshMasks() }
    }

    private func update() {
        model.refreshModel(force: true)
        model.refreshMasks()
    }

    /// Uma máscara por clipe: a forma nova troca a antiga no mesmo passo.
    private func pick(_ shape: Int) {
        model.pause()
        let w: Float = max(1, StageGeom.width(model.detail)), h: Float = max(1, StageGeom.height(model.detail))
        let mark: Int64 = model.cutMark()
        if let old = model.masks.last { _ = model.engine.removeMask(id, mask: old.id) }
        let made: Int32 = model.engine.addMaskPreset(id, preset: UInt32(shape), width: w, height: h)
        model.refreshMasks()
        if made < 0 {
            model.toast = AureaText.t("ios_mask_add_failed")
        } else if shape != 0, let new = model.masks.last, let box = MaskBox.of(new) {
            // Só o retângulo acompanha a proporção do clipe: círculo nasce círculo.
            let side: Float = min(box.width, box.height)
            cutMoveMask(model, id, new, box.scaled(side / box.width, side / box.height))
        }
        model.cutMerge(mark)
        update()
    }

    private func props(_ mask: MaskItem, inverted: Bool? = nil, feather: Float? = nil, grow: Float? = nil, opacity: Float? = nil) {
        _ = model.engine.setMaskProps(id, mask: mask.id, operation: mask.operation, inverted: inverted ?? mask.inverted,
                                      feather: feather ?? mask.feather, expansion: grow ?? mask.expansion, opacity: opacity ?? mask.opacity)
        model.refreshMasks()
    }

    @ViewBuilder private func controls(_ mask: MaskItem) -> some View {
        CutSwitchRow(label: AureaText.t("ac_mask_invert"), on: mask.inverted, tag: "cut.mask.invert") { props(mask, inverted: $0) }
        CutSlider(label: AureaText.t("ac_mask_feather"), value: mask.feather, range: 0...300, tag: "cut.mask.feather", reset: 0,
                  onStart: start, onEnd: end, onChange: { props(mask, feather: $0) })
        CutMaskShape(layer: id, mask: mask).id(mask.id)
        CutSlider(label: AureaText.t("ac_mask_grow"), value: mask.expansion, range: -200...200, tag: "cut.mask.grow", origin: 0, reset: 0,
                  onStart: start, onEnd: end, onChange: { props(mask, grow: $0) })
        CutSlider(label: AureaText.t("ac_opacity"), value: mask.opacity * 100, range: 0...100, tag: "cut.mask.opacity", reset: 100,
                  format: cutPercent, onStart: start, onEnd: end, onChange: { props(mask, opacity: $0 / 100) })
    }
}

/// O retângulo que envolve os pontos da máscara, no espaço do clipe.
struct MaskBox {
    let left: Float
    let top: Float
    let width: Float
    let height: Float
    var cx: Float { left + width / 2 }
    var cy: Float { top + height / 2 }

    /// A afim que muda o tamanho sem tirar a máscara do lugar.
    func scaled(_ sx: Float, _ sy: Float) -> [Float] { [sx, 0, 0, sy, cx * (1 - sx), cy * (1 - sy)] }

    static func of(_ mask: MaskItem) -> MaskBox? {
        let points: [Float] = mask.points
        guard points.count >= 6 else { return nil }
        var minX: Float = points[0], maxX: Float = points[0], minY: Float = points[1], maxY: Float = points[1]
        for i in stride(from: 6, to: points.count - 5, by: 6) {
            minX = min(minX, points[i]); maxX = max(maxX, points[i])
            minY = min(minY, points[i + 1]); maxY = max(maxY, points[i + 1])
        }
        return MaskBox(left: minX, top: minY, width: max(1, maxX - minX), height: max(1, maxY - minY))
    }
}

/// `m` = [a, b, c, d, x, y]: ponto pela afim inteira, tangentes só pela parte linear.
@MainActor private func cutMoveMask(_ model: AureaModel, _ layer: Int64, _ mask: MaskItem, _ m: [Float]) {
    var next: [Float] = mask.points
    guard m.allSatisfy(\.isFinite), next.count >= 6 else { return }
    for i in stride(from: 0, to: next.count - 5, by: 6) {
        for part in stride(from: 0, to: 6, by: 2) {
            let px: Float = next[i + part], py: Float = next[i + part + 1]
            next[i + part] = m[0] * px + m[2] * py + (part == 0 ? m[4] : 0)
            next[i + part + 1] = m[1] * px + m[3] * py + (part == 0 ? m[5] : 0)
        }
    }
    _ = model.engine.setMaskPath(layer, mask: mask.id, points: next.map { NSNumber(value: $0) }, closed: mask.closed, undo: true)
    model.refreshMasks()
}

/// Posição, tamanho e giro da máscara: cada passo leva só a diferença aos pontos.
@MainActor private struct CutMaskShape: View {
    @EnvironmentObject private var model: AureaModel
    let layer: Int64
    let mask: MaskItem
    @State private var turned: Float = 0

    init(layer: Int64, mask: MaskItem) {
        self.layer = layer
        self.mask = mask
    }

    private func start() { model.beginGesture("máscara") }
    private func end() { model.endGesture(); model.refreshMasks() }
    private func apply(_ m: [Float]) { cutMoveMask(model, layer, mask, m) }

    var body: some View {
        if let box = MaskBox.of(mask) { sliders(box) }
    }

    @ViewBuilder private func sliders(_ box: MaskBox) -> some View {
        let w: Float = max(1, StageGeom.width(model.detail)), h: Float = max(1, StageGeom.height(model.detail))
        CutSlider(label: AureaText.t("ac_position_x"), value: box.cx / w * 100 - 50, range: -100...100, tag: "cut.mask.x", origin: 0, reset: 0,
                  format: cutPercent, onStart: start, onEnd: end,
                  onChange: { apply([1, 0, 0, 1, ($0 + 50) / 100 * w - box.cx, 0]) })
        CutSlider(label: AureaText.t("ac_position_y"), value: box.cy / h * 100 - 50, range: -100...100, tag: "cut.mask.y", origin: 0, reset: 0,
                  format: cutPercent, onStart: start, onEnd: end,
                  onChange: { apply([1, 0, 0, 1, 0, ($0 + 50) / 100 * h - box.cy]) })
        CutSlider(label: AureaText.t("ac_width"), value: box.width / w * 100, range: 2...200, tag: "cut.mask.w",
                  format: cutPercent, onStart: start, onEnd: end,
                  onChange: { scale(box, $0 / 100 * w / box.width, 1) })
        CutSlider(label: AureaText.t("ac_height"), value: box.height / h * 100, range: 2...200, tag: "cut.mask.h",
                  format: cutPercent, onStart: start, onEnd: end,
                  onChange: { scale(box, 1, $0 / 100 * h / box.height) })
        CutSlider(label: AureaText.t("ac_rotation"), value: turned, range: -180...180, tag: "cut.mask.turn", origin: 0, reset: 0,
                  format: cutDegrees, onStart: start, onEnd: end, onChange: { turn($0) })
    }

    private func scale(_ box: MaskBox, _ sx: Float, _ sy: Float) {
        apply(box.scaled(sx, sy))
    }

    /// O giro soma diferenças: parte sempre dos pontos de agora, não dos desenhados.
    private func turn(_ to: Float) {
        guard let now = model.masks.first(where: { $0.id == mask.id }), let box = MaskBox.of(now) else { return }
        let angle: Float = (to - turned) * Float.pi / 180
        turned = to
        let c: Float = cosf(angle), s: Float = sinf(angle)
        let tx: Float = box.cx - c * box.cx + s * box.cy
        let ty: Float = box.cy - s * box.cx - c * box.cy
        cutMoveMask(model, layer, now, [c, s, -s, c, tx, ty])
    }
}

// --- Posição, tamanho e giro ---------------------------------------------------------------

@MainActor private struct CutTransformPanel: View {
    @EnvironmentObject private var model: AureaModel
    let done: () -> Void

    private var id: Int64 { model.primarySelection ?? 0 }
    private var width: Float { max(1, Float(model.compositionWidth)) }
    private var height: Float { max(1, Float(model.compositionHeight)) }

    private func start() { model.beginGesture("transformar") }
    private func end() { model.endGesture() }

    var body: some View {
        CutPanelFrame(title: AureaText.t("ac_tool_transform"), tag: "transform", onDone: done) {
            CutPanelBody {
                CutStrip(spacing: 8) { buttons }
                sizeSliders
                placeSliders
            }
        }
    }

    @ViewBuilder private var buttons: some View {
        action("ac_fit", "cut.transform.fit", .shrink) { fit(cover: false) }
        action("ac_fill", "cut.transform.fill", .full) { fit(cover: true) }
        action("ac_flip_h", "cut.transform.flipH", .flipH) { model.flipLayer(id, vertical: false) }
        action("ac_flip_v", "cut.transform.flipV", .flipV) { model.flipLayer(id, vertical: true) }
        CutButton(label: "90°", tag: "cut.transform.turn", strong: false, enabled: true, icon: .rotate) {
            model.setTransform(8, value: CutDetail.part(model, "rotation", 2) + 90, layer: id)
        }
        .fixedSize(horizontal: true, vertical: false)
    }

    private func action(_ key: String, _ tag: String, _ icon: CutIcon, _ run: @escaping () -> Void) -> some View {
        CutButton(label: AureaText.t(key), tag: tag, strong: false, enabled: true, icon: icon, action: run)
            .fixedSize(horizontal: true, vertical: false)
    }

    @ViewBuilder private var sizeSliders: some View {
        let sx: Float = CutDetail.part(model, "scale", 0, 1), sy: Float = CutDetail.part(model, "scale", 1, 1)
        CutSlider(label: AureaText.t("ac_scale"), value: abs(sx) * 100, range: 1...400, tag: "cut.transform.scale", reset: 100,
                  typed: 1...5000, format: cutPercent, key: CutDetail.keyed(model, [3]), onKey: { CutDetail.toggleKey(model, [3, 4]) },
                  onStart: start, onEnd: end,
                  onChange: { v in
                      let ratio: Float = abs(sx) > 0.0001 ? sy / sx : 1
                      let x: Float = sx < 0 ? -v / 100 : v / 100
                      model.setTransform2(3, x, 4, x * ratio, layer: id)
                  })
        CutSlider(label: AureaText.t("ac_rotation"), value: CutDetail.part(model, "rotation", 2), range: -180...180, tag: "cut.transform.rotation",
                  origin: 0, reset: 0, typed: -3600...3600, format: cutDegrees, key: CutDetail.keyed(model, [8]),
                  onKey: { CutDetail.toggleKey(model, [8]) }, onStart: start, onEnd: end,
                  onChange: { model.setTransform(8, value: $0, layer: id) })
    }

    @ViewBuilder private var placeSliders: some View {
        let w: Float = width, h: Float = height
        CutSlider(label: AureaText.t("ac_position_x"), value: CutDetail.part(model, "position", 0) - w / 2, range: -w...w, tag: "cut.transform.x",
                  origin: 0, reset: 0, typed: -20000...20000, key: CutDetail.keyed(model, [0]), onKey: { CutDetail.toggleKey(model, [0, 1]) },
                  onStart: start, onEnd: end, onChange: { model.setTransform(0, value: $0 + w / 2, layer: id) })
        CutSlider(label: AureaText.t("ac_position_y"), value: CutDetail.part(model, "position", 1) - h / 2, range: -h...h, tag: "cut.transform.y",
                  origin: 0, reset: 0, typed: -20000...20000, key: CutDetail.keyed(model, [1]), onKey: { CutDetail.toggleKey(model, [0, 1]) },
                  onStart: start, onEnd: end, onChange: { model.setTransform(1, value: $0 + h / 2, layer: id) })
    }

    /// Cabe inteira (ou cobre) a tela, no centro e sem giro.
    private func fit(cover: Bool) {
        let sw: Float = max(1, StageGeom.width(model.detail)), sh: Float = max(1, StageGeom.height(model.detail))
        let kx: Float = width / sw, ky: Float = height / sh
        let k: Float = cover ? max(kx, ky) : min(kx, ky)
        let flipX: Bool = CutDetail.part(model, "scale", 0, 1) < 0, flipY: Bool = CutDetail.part(model, "scale", 1, 1) < 0
        model.beginGesture("ajustar à tela")
        model.setTransform2(3, flipX ? -k : k, 4, flipY ? -k : k, layer: id)
        model.setTransform(8, value: 0, layer: id)
        model.setTransform2(0, width / 2, 1, height / 2, layer: id)
        model.endGesture()
    }
}

// --- Opacidade e mistura ----------------------------------------------------------------

private let cutBlends: [(mode: UInt32, name: String)] = [
    (0, "particular_blend_normal"), (4, "pn_blend_screen"), (3, "pn_blend_multiply"), (5, "pn_blend_overlay"),
    (11, "pn_blend_soft_light"), (10, "pn_blend_hard_light"), (1, "pn_blend_add"), (8, "pn_blend_color_dodge"),
    (9, "pn_blend_color_burn"), (7, "pn_blend_lighten"), (6, "pn_blend_darken"),
]

@MainActor private struct CutBlendPanel: View {
    @EnvironmentObject private var model: AureaModel
    let done: () -> Void

    var body: some View {
        let id: Int64 = model.primarySelection ?? 0
        let mode: UInt32 = model.selectedLayer?.blendMode ?? 0
        let chosen: Int = cutBlends.firstIndex { $0.mode == mode } ?? -1
        CutPanelFrame(title: AureaText.t("ac_tool_blend"), tag: "blend", onDone: done) {
            CutPanelBody {
                CutSlider(label: AureaText.t("ac_opacity"), value: CutDetail.value(model, "opacity", 1) * 100, range: 0...100, tag: "cut.blend.opacity",
                          reset: 100, format: cutPercent, key: CutDetail.keyed(model, [12]), onKey: { CutDetail.toggleKey(model, [12]) },
                          onStart: { model.beginGesture("opacidade") }, onEnd: { model.endGesture() },
                          onChange: { model.setTransform(12, value: $0 / 100, layer: id) })
                CutSection(AureaText.t("ac_blend_mode"))
                CutChips(labels: cutBlends.map { AureaText.t($0.name) }, selected: chosen, tag: "cut.blend.mode") { i in
                    let next: UInt32 = cutBlends[i].mode
                    model.mutate { $0.setLayer(id, blendMode: next) }
                    model.refreshModel(force: true)
                }
            }
        }
    }
}

// --- Forma -----------------------------------------------------------------------------

@MainActor private struct CutShapePanel: View {
    @EnvironmentObject private var model: AureaModel
    let done: () -> Void

    var body: some View {
        let color: [Float] = model.shapeFillColor(at: ShapeFillIndex.color)
        CutPanelFrame(title: AureaText.t("ac_tool_color"), tag: "shapeColor", onDone: done) {
            CutPanelBody {
                if color.count < 4 {
                    CutNote(AureaText.t("ac_shape_no_color"))
                } else {
                    CutColorRow(label: AureaText.t("ac_tool_color"), color: color, tag: "cut.shape.fill", allowNone: false) { next in
                        model.setShapeFillValue(ShapeFillIndex.groupColor, next)
                    }
                }
            }
        }
    }
}
