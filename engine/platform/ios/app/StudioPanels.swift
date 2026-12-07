import SwiftUI
import UIKit

// =============================================================================
//  OS PAINÉIS PRÓPRIOS DO ESTÚDIO (1.1.5), par do StudioPanels.kt: Transformar,
//  com uma régua por eixo, e Som (Volume ou Suavizar). Os outros são os painéis
//  do AUREA na mesma moldura.
// =============================================================================

/// O que o rodapé pediu aos painéis.
@MainActor final class StudioRequests: ObservableObject {
    static let shared = StudioRequests()
    @Published var fades = false
    /// Aba de Editar texto (Fonte, Estilo, Tipografia, Animação) e o cartão de animação aberto.
    @Published var textTab = 0
    @Published var textMotion = 0
}

// --- Desfoque de movimento da camada -----------------------------------------

@MainActor enum StudioBlur {
    static func isOn(_ model: AureaModel) -> Bool {
        let flags: UInt32 = (model.detail["timeFlags"] as? NSNumber)?.uint32Value ?? 0
        return flags & 2 != 0
    }

    /// O ângulo do desfoque da camada escolhida (0 = desligado).
    static func angle(_ model: AureaModel, _ layer: Int64) -> Int {
        guard isOn(model), model.compMotionBlur else { return 0 }
        let length: Float = model.engine.layerMotionBlurLength(layer)
        return Int((length * model.shutterAngle).rounded())
    }

    /// Liga o desfoque da camada em `angle` graus; liga também o da composição, sem mexer no obturador dela.
    static func set(_ model: AureaModel, _ layer: Int64, angle: Int) {
        let on = isOn(model)
        if angle == 0 {
            if on {
                model.mutate { $0.setMotionBlur(false, forLayer: layer) }
                model.refreshModel(force: true)
            }
            return
        }
        let length: Float = Float(angle) / max(1, model.shutterAngle)
        model.beginGesture("desfoque de movimento")
        if !model.compMotionBlur { model.setCompositionMotionBlur(true) }
        if !on { model.mutate { $0.setMotionBlur(true, forLayer: layer) } }
        model.engine.setLayerMotionBlurLength(length, forLayer: layer)
        model.endGesture()
    }
}

/// O botão do desfoque com o menu 0/90/180/270/360, usado na barra da camada e em Transformar.
struct StudioBlurButton: View {
    @EnvironmentObject private var model: AureaModel
    let tag: String
    @State private var menu = false

    var body: some View {
        let layer: Int64 = model.primarySelection ?? 0
        let angle: Int = StudioBlur.angle(model, layer)
        let enabled: Bool = model.selectedLayer?.locked != true
        let color: Color = !enabled ? AureaColors.disabled : angle > 0 ? AureaColors.accent : AureaColors.text
        Button { menu = true } label: {
            EditToolIcon(icon: .motionBlur, color: color, size: 21).frame(width: 44, height: 44).contentShape(Rectangle())
        }
        .buttonStyle(AureaPressStyle(shrink: 0.9))
        .disabled(!enabled)
        .accessibilityLabel(AureaText.t("panel_desfoque_movimento"))
        .accessibilityValue("\(angle)°")
        .accessibilityAddTraits(angle > 0 ? .isSelected : [])
        .accessibilityIdentifier(tag)
        .aureaAnchoredMenu(isPresented: $menu, width: 120) {
            [0, 90, 180, 270, 360].map { (value: Int) -> MenuEntry in
                .item("\(value)°", selected: value == angle, tag: "\(tag).\(value)") { StudioBlur.set(model, layer, angle: value) }
            }
        }
    }
}

// --- Peças comuns -------------------------------------------------------------

/// A barra do painel: à esquerda o que a tela pedir, no meio curva + keyframe, à direita restaurar.
private struct StudioKeyBar<Leading: View>: View {
    let look: KeyframeLook
    let curveReady: Bool
    let enabled: Bool
    let onCurve: () -> Void
    let onKey: () -> Void
    let onReset: () -> Void
    @ViewBuilder let leading: () -> Leading

    var body: some View {
        ZStack {
            HStack(spacing: 0) {
                leading()
                Spacer(minLength: 0)
                Button(action: onReset) {
                    EditToolIcon(icon: .reset, color: enabled ? AureaColors.text : AureaColors.disabled, size: 20)
                        .frame(width: 44, height: 44).contentShape(Rectangle())
                }
                .disabled(!enabled)
                .accessibilityLabel(AureaText.t("studio_reset"))
                .accessibilityIdentifier("studio.reset")
            }
            HStack(spacing: 0) {
                Button(action: onCurve) {
                    EditToolIcon(icon: .curve, color: curveReady ? AureaColors.text : AureaColors.disabled, size: 21)
                        .frame(width: 48, height: 44).contentShape(Rectangle())
                }
                .disabled(!curveReady)
                .accessibilityLabel(AureaText.t("panel_curva"))
                .accessibilityIdentifier("studio.curve")
                Button {
                    UIImpactFeedbackGenerator(style: .light).impactOccurred()
                    onKey()
                } label: {
                    KeyframeDiamondIcon(look: look, enabled: enabled).frame(width: 48, height: 44).contentShape(Rectangle())
                }
                .disabled(!enabled)
                .accessibilityLabel(AureaText.t(look == .keyHere ? "panel_tirar_keyframe_daqui" : "panel_marcar_keyframe_aqui"))
                .accessibilityIdentifier("studio.key")
            }
        }
        .buttonStyle(AureaPressStyle(shrink: 0.9))
        .padding(.horizontal, 8)
        .frame(height: 44)
        .background(AureaColors.editorBar)
    }
}

struct StudioTabs: View {
    let labels: [String]
    let current: Int
    let tag: String
    let onPick: (Int) -> Void

    var body: some View {
        HStack(spacing: 0) {
            ForEach(labels.indices, id: \.self) { i in tab(i) }
        }
        .frame(height: 40)
        .background(AureaColors.editorBar)
    }

    private func tab(_ i: Int) -> some View {
        let on: Bool = i == current
        return Button { onPick(i) } label: {
            Text(labels[i])
                .font(.aurea(size: 12, weight: on ? .bold : .medium))
                .foregroundColor(on ? AureaColors.accent : AureaColors.text)
                .lineLimit(1).minimumScaleFactor(0.8)
                .padding(.horizontal, 2)
                .frame(maxWidth: .infinity, maxHeight: .infinity)
                .overlay(alignment: .bottom) {
                    if on { Rectangle().fill(AureaColors.accent).frame(width: 24, height: 2) }
                }
                .contentShape(Rectangle())
        }
        .buttonStyle(.plain)
        .accessibilityAddTraits(on ? [.isSelected] : [])
        .accessibilityIdentifier("\(tag).\(i)")
    }
}

/// Uma linha de valor: rótulo, régua e caixa (toque = teclado). Um arrasto = um passo de desfazer.
struct StudioRulerRow: View {
    @EnvironmentObject private var model: AureaModel
    let label: String
    let value: Float
    let step: Float
    var min: Float = -.infinity
    var max: Float = .infinity
    let unit: String
    let decimals: Int
    let tag: String
    var active = false
    var enabled = true
    var snaps: [Float] = []
    var onSelect: () -> Void = {}
    let onValue: (Float) -> Void

    var body: some View {
        let shown: String = numeroPtBr(value, casas: decimals) + unit
        HStack(spacing: 0) {
            FxParamLabel(label: label, height: 45, active: active, enabled: enabled, onTap: onSelect)
                .padding(FxParamMath.LABEL_MARGIN)
            FxRuler(value: value, step: step, min: min, max: max, snaps: snaps, enabled: enabled,
                    identifier: tag + ".ruler", accessibilityLabel: AureaText.t("om_fx_ruler", label), accessibilityValue: shown,
                    onBegin: begin, onValue: onValue, onEnd: { model.endGesture() })
                .frame(height: FxParamMath.ROW_RULER - 12)
            FxValueBox(text: shown, height: 45, enabled: enabled, onTap: keypad)
                .padding(FxParamMath.LABEL_MARGIN)
                .accessibilityIdentifier(tag + ".value")
        }
        .frame(height: FxParamMath.ROW_RULER)
        .accessibilityElement(children: .contain)
        .accessibilityIdentifier(tag)
    }

    private func begin() {
        if model.status.playing != 0 { model.pause() }
        onSelect()
        model.beginGesture(label)
    }

    private func keypad() {
        guard enabled else { return }
        let project = model.projectGeneration
        let layer = model.primarySelection
        model.numericKeypad = KeypadRequest(title: label, value: value, unit: unit, min: min, max: max, decimals: decimals) { next in
            guard model.projectGeneration == project, model.primarySelection == layer else { return }
            begin()
            onValue(next)
            model.endGesture()
        }
    }
}

// --- Transformar ---------------------------------------------------------------

private enum StudioFace: String {
    case position, scale, rotation, skew, anchor

    var title: String {
        switch self {
        case .position: return AureaText.t("studio_position")
        case .scale: return AureaText.t("om_ap_tf_scale")
        case .rotation: return AureaText.t("studio_rotation")
        case .skew: return AureaText.t("studio_skew")
        case .anchor: return AureaText.t("studio_anchor")
        }
    }
    /// A primeira propriedade do motor do grupo.
    var base: UInt32 {
        switch self {
        case .position: return 0
        case .scale: return 3
        case .rotation: return 6
        case .skew: return 13
        case .anchor: return 9
        }
    }
    var unit: String {
        switch self {
        case .scale: return "%"
        case .rotation, .skew: return "°"
        default: return "px"
        }
    }
    var step: Float {
        switch self {
        case .scale, .rotation: return 0.5
        case .skew: return 0.2
        default: return 1
        }
    }
}

/// Transformar do Estúdio: aba por grupo e uma régua por eixo (Z quando a camada usa 3D).
struct StudioTransformPanel: View {
    @EnvironmentObject private var model: AureaModel
    @State private var picked: StudioFace = .position
    @State private var active = 0
    /// A escala presa parte sempre do começo do gesto: não acumula arredondamento.
    @State private var held: [Float] = [1, 1, 1]

    private var id: Int64 { model.primarySelection ?? 0 }
    private var kind: UInt32 { model.selectedLayer?.kind ?? 0 }
    private var camera: Bool { kind == 8 }
    private var locked: Bool { model.selectedLayer?.locked ?? false }
    private var animatedMask: UInt32 { (model.detail["animatedMask"] as? NSNumber)?.uint32Value ?? 0 }
    private var keyMask: UInt32 { (model.detail["keyAtPlayhead"] as? NSNumber)?.uint32Value ?? 0 }
    private var faces: [StudioFace] { camera ? [.position, .scale, .rotation, .anchor] : [.position, .scale, .rotation, .skew, .anchor] }
    private var face: StudioFace { faces.contains(picked) ? picked : .position }
    /// Escala da câmera é a lente: a régua edita o ângulo de visão.
    private var lens: Bool { camera && face == .scale }

    private func values(_ face: StudioFace) -> [Float] { StageGeom.floats(model.detail[face.rawValue]) }
    private func component(_ face: StudioFace, _ axis: Int) -> Float {
        let all = values(face)
        return all.indices.contains(axis) ? all[axis] : 0
    }

    private var threeD: Bool {
        if (model.detail["force2D"] as? NSNumber)?.boolValue == true { return false }
        if (8...10).contains(kind) || model.selectedLayer?.threeD == true { return true }
        if abs(component(.position, 2)) > 0.01 || abs(component(.rotation, 0)) > 0.01 || abs(component(.rotation, 1)) > 0.01 { return true }
        let depthTracks: UInt32 = (1 << 2) | (1 << 6) | (1 << 7)
        return animatedMask & depthTracks != 0
    }

    private var props: [UInt32] {
        if lens { return [16] }
        switch face {
        case .skew: return [13, 14]
        case .rotation: return threeD ? [6, 7, 8] : [8]
        default: return threeD ? [face.base, face.base + 1, face.base + 2] : [face.base, face.base + 1]
        }
    }

    private func keys(_ property: UInt32) -> [KeyframeItem] {
        let all: [KeyframeItem] = model.keysForLayer(id) ?? []
        return all.filter { $0.property == property && $0.effectIndex == UInt32.max }.sorted { $0.time < $1.time }
    }

    private var look: KeyframeLook {
        if lens {
            let own = keys(16)
            if own.contains(where: { $0.time == model.localPlayhead }) { return .keyHere }
            return own.isEmpty ? .none : .animated
        }
        let mask = keyMask, moving = animatedMask
        let here: [UInt32] = props.filter { mask & (1 << $0) != 0 }
        let keyed: Bool = props.count == 3 ? here.count == 3 : !here.isEmpty
        if keyed { return .keyHere }
        return props.contains { moving & (1 << $0) != 0 } ? .animated : .none
    }

    var body: some View {
        let track: [KeyframeItem] = preferredCurveTrack(props.map { keys($0) })
        VStack(spacing: 0) {
            StudioTabs(labels: faces.map { $0.title }, current: faces.firstIndex(of: face) ?? 0, tag: "studio.transform.tab") { index in
                picked = faces[index]
                active = 0
            }
            ScrollView {
                VStack(spacing: 0) {
                    if lens { lensRow } else { axes }
                }
                .padding(.horizontal, 10).padding(.vertical, 6)
            }
            .frame(maxHeight: .infinity)
            StudioKeyBar(look: look, curveReady: track.count >= 2, enabled: !locked,
                         onCurve: { openCurve(track) }, onKey: toggleKey, onReset: reset) {
                StudioBlurButton(tag: "studio.transform.blur")
            }
        }
        .keepLtr()
        .onAppear(perform: focus)
        .onChange(of: props) { _ in focus() }
        .onChange(of: model.primarySelection) { _ in active = 0; focus() }
        .onDisappear { model.timelineFocus = nil }
        .accessibilityElement(children: .contain)
        .accessibilityIdentifier("studio.transform")
    }

    private func focus() {
        model.timelineFocus = props.map { TimelineTrack(property: Int($0), effect: .max, param: 0) }
    }

    @ViewBuilder private var axes: some View {
        let single: Bool = face == .rotation && props.count == 1
        ForEach(Array(props.enumerated()), id: \.element) { i, property in
            axisRow(i, property, axis: single ? 2 : i)
        }
        if face == .scale { linkRow }
    }

    private func axisRow(_ index: Int, _ property: UInt32, axis: Int) -> some View {
        let shown: Float = component(face, axis) * (face == .scale ? 100 : 1)
        let names: [String] = ["X", "Y", "Z"]
        return StudioRulerRow(label: names[axis], value: shown, step: face.step, unit: face.unit, decimals: 1,
                              tag: "studio.transform.\(face.rawValue).\(axis)", active: index == active, enabled: !locked,
                              onSelect: { active = index; hold() },
                              onValue: { write(axis, property, $0) })
    }

    private var linkRow: some View {
        HStack(spacing: 8) {
            EditToolIcon(icon: .link, color: model.scaleAxesLinked ? AureaColors.accent : AureaColors.muted, size: 18)
            Text(AureaText.t("om_ap_tf_link")).font(.aurea(size: 13)).foregroundColor(AureaColors.text)
            Spacer(minLength: 0)
            AureaToggle(checked: model.scaleAxesLinked) { model.scaleAxesLinked = $0 }
                .accessibilityLabel(AureaText.t("om_ap_tf_link"))
                .accessibilityIdentifier("studio.scale.link")
        }
        .frame(height: 44)
    }

    private var lensRow: some View {
        let now = model.cameraLens
        let focal: Float = now.first ?? CameraLensMath.defaultFocalMm
        let angle: Float = now.count >= 2 ? now[1] : CameraLensMath.fovFromFocal(focal)
        return StudioRulerRow(label: AureaText.t("om_ap_cam_view_angle"), value: angle, step: 0.2,
                              min: CameraLensMath.angleMin, max: CameraLensMath.angleMax, unit: "°", decimals: 1,
                              tag: "studio.transform.scale.lens", active: true, enabled: !locked) { next in
            model.setCameraLens(AureaModel.cameraLensFocal, value: CameraLensMath.focalForAngle(next))
        }
    }

    private func hold() {
        let now = values(.scale)
        if now.count >= 3 { held = Array(now.prefix(3)) }
    }

    private func write(_ axis: Int, _ property: UInt32, _ shown: Float) {
        guard shown.isFinite, !locked else { return }
        let layer = id
        guard face == .scale else { model.setTransform(property, value: shown, layer: layer); return }
        let v: Float = shown / 100
        guard model.scaleAxesLinked else { model.setTransform(property, value: v, layer: layer); return }
        let from = held
        let base: Float = from[axis]
        if props.count == 3 {
            var next: [Float] = [v, v, v]
            if base != 0 {
                let scaled = model.engine.gestureScale3D(Int32(kind), scaleX: from[0], scaleY: from[1], scaleZ: from[2], axis: 3, factor: v / base)
                next = scaled.map { $0.floatValue }
            }
            model.gizmoSetComponents(layer, base: 3, values: next)
        } else if base != 0 {
            model.setTransform2(3, from[0] * v / base, 4, from[1] * v / base, layer: layer)
        } else {
            model.setTransform2(3, v, 4, v, layer: layer)
        }
    }

    private func openCurve(_ track: [KeyframeItem]) {
        guard track.count >= 2 else { return }
        let local = model.localPlayhead
        let key: KeyframeItem = track.dropLast().last { $0.time <= local } ?? track[0]
        model.openCurve(property: key.property, effect: key.effectIndex, param: key.paramIndex, time: key.time)
    }

    private func toggleKey() {
        guard !locked else { return }
        if lens { model.toggleCameraLensKey(AureaModel.cameraLensFocal); return }
        let layer = id, local = model.localPlayhead
        let own = props
        let present: Int = own.filter { property in keys(property).contains { $0.time == local } }.count
        let remove: Bool = own.count == 3 ? present == 3 : present > 0
        let snapshot: [(UInt32, Float)] = own.map { ($0, component(face, Int($0 - face.base))) }
        model.mutate { core in
            core.beginUndoGroup()
            for (property, value) in snapshot {
                if remove { core.deleteKeyframe(forLayer: layer, property: property, time: local) }
                else { core.insertKeyframe(forLayer: layer, property: property, time: local, value: value) }
            }
            core.endUndoGroup()
        }
        model.refreshModel(force: true)
    }

    private func reset() {
        guard !locked else { return }
        let layer = id
        if lens { model.setCameraLens(AureaModel.cameraLensFocal, value: CameraLensMath.defaultFocalMm); return }
        model.beginGesture("restaurar")
        switch face {
        case .position: model.mutate { _ = $0.resetLayerPosition(layer) }
        case .scale:
            if threeD { model.gizmoSetComponents(layer, base: 3, values: [1, 1, 1]) } else { model.setTransform2(3, 1, 4, 1, layer: layer) }
        case .rotation:
            if threeD { model.gizmoSetComponents(layer, base: 6, values: [0, 0, 0]) } else { model.setTransform(8, value: 0, layer: layer) }
        case .skew: model.setTransform2(13, 0, 14, 0, layer: layer)
        case .anchor:
            let size = StageGeom.floats(model.detail["sourceSize"])
            if size.count >= 2 { model.setTransform2(9, size[0] / 2, 10, size[1] / 2, layer: layer) }
            if threeD { model.setTransform(11, value: 0, layer: layer) }
        }
        model.endGesture()
    }
}

// --- Som ------------------------------------------------------------------------

/// Som do Estúdio: Volume (0 a 200 %, com keyframe e curva) ou Suavizar (entrada e saída).
struct StudioSoundPanel: View {
    @EnvironmentObject private var model: AureaModel
    @ObservedObject private var requests = StudioRequests.shared

    private var id: Int64 { model.primarySelection ?? 0 }
    private var locked: Bool { model.selectedLayer?.locked ?? false }
    private var fps: Float { Float(max(1, model.compositionFps)) }
    private var flags: UInt32 { (model.detail["audioFlags"] as? NSNumber)?.uint32Value ?? 0 }
    private func scalar(_ key: String, _ fallback: Float = 0) -> Float { (model.detail[key] as? NSNumber)?.floatValue ?? fallback }
    private var keys: [KeyframeItem] {
        let all: [KeyframeItem] = model.keysForLayer(id) ?? []
        return all.filter { $0.property == 32 && $0.effectIndex == UInt32.max && $0.paramIndex == 0 }.sorted { $0.time < $1.time }
    }

    var body: some View {
        let own = keys
        let here: Bool = own.contains { $0.time == model.localPlayhead }
        let look: KeyframeLook = here ? .keyHere : flags & 8 != 0 ? .animated : .none
        VStack(spacing: 0) {
            StudioTabs(labels: [AureaText.t("panel_volume"), AureaText.t("studio_fade")], current: requests.fades ? 1 : 0, tag: "studio.sound.tab") {
                requests.fades = $0 == 1
            }
            ScrollView {
                VStack(spacing: 0) {
                    if requests.fades { fadeRows } else { volumeRows }
                }
                .padding(.horizontal, 10).padding(.vertical, 6)
            }
            .frame(maxHeight: .infinity)
            if !requests.fades {
                StudioKeyBar(look: look, curveReady: own.count >= 2, enabled: !locked,
                             onCurve: { openCurve(own) }, onKey: { toggleKey(here) }, onReset: { setVolume(1) }) { EmptyView() }
            }
        }
        .keepLtr()
        .onAppear(perform: focus)
        .onChange(of: requests.fades) { _ in focus() }
        .onDisappear { model.timelineFocus = nil }
        .accessibilityElement(children: .contain)
        .accessibilityIdentifier("studio.sound")
    }

    private func focus() {
        model.timelineFocus = requests.fades ? nil : [TimelineTrack(property: 32, effect: .max, param: 0)]
    }

    @ViewBuilder private var volumeRows: some View {
        StudioRulerRow(label: AureaText.t("panel_volume"), value: scalar("audioVolume", 1) * 100, step: 0.5, min: 0, max: 200,
                       unit: "%", decimals: 0, tag: "studio.sound.volume", active: true, enabled: !locked, snaps: [100]) { setVolume($0 / 100) }
        HStack(spacing: 8) {
            Text(AureaText.t("panel_mudo")).font(.aurea(size: 13)).foregroundColor(AureaColors.text)
            Spacer(minLength: 0)
            AureaToggle(checked: flags & 1 != 0) { muted in
                let layer = id
                change { $0.setLayer(layer, audioMuted: muted) }
            }
            .accessibilityLabel(AureaText.t("panel_mudo"))
            .accessibilityIdentifier("studio.sound.mute")
        }
        .frame(height: 44)
    }

    @ViewBuilder private var fadeRows: some View {
        let longest: Float = max(0, Float(model.selectedLayer?.duration ?? 0) / fps / 2)
        let rate = fps, layer = id
        StudioRulerRow(label: AureaText.t("panel_entrada_suave"), value: scalar("audioFadeIn") / rate, step: 0.02, min: 0, max: longest,
                       unit: "s", decimals: 2, tag: "studio.sound.in", enabled: !locked) { v in
            change { $0.setLayer(layer, fadeIn: Int32((v * rate).rounded())) }
        }
        StudioRulerRow(label: AureaText.t("panel_saida_suave"), value: scalar("audioFadeOut") / rate, step: 0.02, min: 0, max: longest,
                       unit: "s", decimals: 2, tag: "studio.sound.out", enabled: !locked) { v in
            change { $0.setLayer(layer, fadeOut: Int32((v * rate).rounded())) }
        }
    }

    private func change(_ action: (AureaEngine) -> Void) {
        model.mutate(action)
        model.refreshModel(force: true)
    }

    private func setVolume(_ value: Float) {
        let layer = id, local = model.localPlayhead
        let animated: Bool = flags & 8 != 0
        change { core in
            if animated { core.insertKeyframe(forLayer: layer, property: 32, time: local, value: value) }
            else { core.setLayer(layer, audioVolume: value) }
        }
    }

    private func toggleKey(_ here: Bool) {
        let layer = id, local = model.localPlayhead
        let value: Float = scalar("audioVolume", 1)
        change { core in
            if here { core.deleteKeyframe(forLayer: layer, property: 32, time: local) }
            else { core.insertKeyframe(forLayer: layer, property: 32, time: local, value: value) }
        }
    }

    private func openCurve(_ track: [KeyframeItem]) {
        guard track.count >= 2 else { return }
        let local = model.localPlayhead
        let key: KeyframeItem = track.dropLast().last { $0.time <= local } ?? track[0]
        model.openCurve(property: 32, time: key.time)
    }
}
