import SwiftUI

// =============================================================================
// OSSOS no palco (20/12/2026; nasceu como o "Rig 2D" da 0.0.2) — par de
// editor/RigStage.kt (Android). O painel é o BonesPanelView (BonesPanel.swift).
//
//  - MONTAR (a prévia mostra o desenho parado): tocar no vazio = raiz nova
//    (nada escolhido) ou junta nova ligada à escolhida; ARRASTAR no vazio = osso
//    novo saindo da junta escolhida (ou raiz + osso) até onde o dedo sobe;
//    tocar numa junta ou num osso escolhe (de novo = solta); arrastar a ponta
//    gira e estica o osso (as de baixo vão junto); arrastar a raiz leva tudo.
//  - ANIMAR / PRENDER: arrastar a ponta posa no cabeçote com keyframe (a ponta
//    de uma corrente dobra por IK; junta do meio gira por FK; a raiz anda).
//
// Cada gesto = UM passo de desfazer. Malha, pesos e pose são do motor
// (Engine::query_rig e família); aqui só dedo e desenho.
// =============================================================================
@MainActor final class RigStageState: ObservableObject {
    static let shared = RigStageState()
    enum Mode { case off, setup, animate }
    static let floats = 5

    @Published var mode: Mode = .off
    @Published var layer: Int64 = 0
    /// Id da junta escolhida (−1 = nenhuma). O painel lê e escreve.
    @Published var selected: Int32 = -1
    @Published var grabbed: Int32 = -1
    @Published var revision = 0

    /// Abre o palco dos ossos na camada: Animar se já há osso; senão, Montar.
    func open(_ model: AureaModel, layer id: Int64) {
        if layer != id { selected = -1 }
        layer = id
        setMode(model, model.engine.rigJoints(id, bind: true).count >= 2 * Self.floats ? .animate : .setup)
    }
    func setMode(_ model: AureaModel, _ m: Mode) {
        mode = m
        model.engine.setRigSetupLayer(m == .setup ? layer : 0)
        revision += 1
    }
    func close(_ model: AureaModel) {
        guard mode != .off else { return }
        mode = .off
        grabbed = -1
        model.engine.setRigSetupLayer(0)
    }
    /// Camadas que aceitam ossos (o motor diz o mesmo: rig_kind): imagem, texto, forma, nulo e grupo.
    static func accepts(kind: UInt32) -> Bool { kind == 2 || kind == 4 || kind == 5 || kind == 6 || kind == 12 }
    /// O palco está nos ossos da camada escolhida (destravada)?
    func active(_ model: AureaModel) -> Bool {
        guard mode != .off, model.selection.count == 1, model.primarySelection == layer,
              let l = model.selectedLayer else { return false }
        return Self.accepts(kind: l.kind) && !l.locked
    }
    func joints(_ model: AureaModel) -> [Float] {
        model.engine.rigJoints(layer, bind: mode == .setup).map(\.floatValue)
    }
    static func index(_ j: [Float], _ id: Int32) -> Int? {
        stride(from: 0, to: j.count - floats + 1, by: floats).first { Int32(j[$0]) == id }.map { $0 / floats }
    }
}

private let rigBoneColor = Color(hex: 0xFFFFD166)
private let rigBoneEdge = Color(hex: 0xFF6B4E00)

/// Esqueleto desenhado + dedo. Cobre o preview só com o painel Ossos aberto.
@MainActor struct RigStageOverlay: View {
    @EnvironmentObject private var model: AureaModel
    @ObservedObject private var rig = RigStageState.shared
    @ObservedObject private var viewZoom = StageViewZoom.shared
    @State private var started = false
    @State private var hit: Int32 = -1
    @State private var moved = false
    @State private var sent = false
    @State private var created: Int32 = -1
    @State private var downJoints: [Float] = []

    var body: some View {
        if rig.active(model) {
            GeometryReader { geo in
                let placed = StageZoomMath.fit(size: geo.size,
                                               composition: CGSize(width: CGFloat(model.compositionWidth), height: CGFloat(model.compositionHeight)),
                                               zoom: viewZoom.zoom, pan: viewZoom.pan)
                Canvas { context, _ in
                    _ = rig.revision
                    _ = model.status.playhead
                    draw(&context, rig.joints(model), placed.scale, placed.origin)
                }
                .contentShape(Rectangle())
                .gesture(DragGesture(minimumDistance: 0)
                    .onChanged { v in changed(v, placed.scale, placed.origin) }
                    .onEnded { v in ended(v, placed.scale, placed.origin) })
                .accessibilityElement()
                .accessibilityLabel(AureaText.t("bones2d_title"))
                .accessibilityHint(AureaText.t(rig.mode == .setup ? "bones2d_hint_setup" : "bones2d_hint_animate"))
                .accessibilityIdentifier("bones.stage")
            }
        }
    }

    private func screen(_ j: [Float], _ i: Int, _ fit: CGFloat, _ origin: CGPoint) -> CGPoint {
        CGPoint(x: origin.x + CGFloat(j[i * RigStageState.floats + 2]) * fit, y: origin.y + CGFloat(j[i * RigStageState.floats + 3]) * fit)
    }

    private func draw(_ context: inout GraphicsContext, _ j: [Float], _ fit: CGFloat, _ origin: CGPoint) {
        let n = j.count / RigStageState.floats
        let chosen = rig.grabbed >= 0 ? rig.grabbed : rig.selected
        // Osso = losango da junta pai até a ponta (largo perto do pai, fino na ponta).
        for i in 0..<n {
            guard let p = RigStageState.index(j, Int32(j[i * RigStageState.floats + 1])) else { continue }
            let a = screen(j, p, fit, origin), b = screen(j, i, fit, origin)
            let len = hypot(b.x - a.x, b.y - a.y)
            guard len >= 2 else { continue }
            let ux = (b.x - a.x) / len, uy = (b.y - a.y) / len
            let w = min(9, max(3, len * 0.14))
            let reach = min(len * 0.2, 18)
            let k = CGPoint(x: a.x + ux * reach, y: a.y + uy * reach)
            var bone = Path()
            bone.move(to: a)
            bone.addLine(to: CGPoint(x: k.x - uy * w, y: k.y + ux * w))
            bone.addLine(to: b)
            bone.addLine(to: CGPoint(x: k.x + uy * w, y: k.y - ux * w))
            bone.closeSubpath()
            let on = Int32(j[i * RigStageState.floats]) == chosen
            context.stroke(bone, with: .color(StageInk.outlineUnder), lineWidth: 3)
            context.fill(bone, with: .color((on ? AureaColors.accent : rigBoneColor).opacity(on ? 0.95 : 0.8)))
            context.stroke(bone, with: .color(rigBoneEdge.opacity(0.6)), lineWidth: 1)
        }
        for i in 0..<n {
            let id = Int32(j[i * RigStageState.floats])
            let c = screen(j, i, fit, origin)
            let on = id == chosen
            let root = j[i * RigStageState.floats + 1] < 0
            let r: CGFloat = on ? 8 : 6
            dot(&context, c, r + 1.5, StageInk.outlineUnder)
            dot(&context, c, r, on ? AureaColors.accent : .white)
            if root {   // raiz: miolo escuro e um anel (por ela o esqueleto inteiro anda)
                dot(&context, c, r * 0.4, StageInk.outlineUnder)
                ring(&context, c, r + 4, .white, 1.5)
            }
            if rig.mode != .setup && j[i * RigStageState.floats + 4] > 0.5 {   // keyframe no cabeçote
                ring(&context, c, r + (root ? 7 : 4), rigBoneColor, 2)
            }
        }
    }
    private func dot(_ context: inout GraphicsContext, _ c: CGPoint, _ r: CGFloat, _ color: Color) {
        context.fill(Path(ellipseIn: CGRect(x: c.x - r, y: c.y - r, width: 2 * r, height: 2 * r)), with: .color(color))
    }
    private func ring(_ context: inout GraphicsContext, _ c: CGPoint, _ r: CGFloat, _ color: Color, _ width: CGFloat) {
        context.stroke(Path(ellipseIn: CGRect(x: c.x - r, y: c.y - r, width: 2 * r, height: 2 * r)), with: .color(color), lineWidth: width)
    }

    /// Junta sob o dedo (id), a mais próxima a até 22 pt; −1 = nenhuma.
    private func pickJoint(_ j: [Float], _ p: CGPoint, _ fit: CGFloat, _ origin: CGPoint) -> Int32 {
        var best: CGFloat = 22   // com 28 o toque para a próxima junta caía na anterior
        var found: Int32 = -1
        for i in 0..<(j.count / RigStageState.floats) {
            let c = screen(j, i, fit, origin)
            let d = hypot(p.x - c.x, p.y - c.y)
            if d < best { best = d; found = Int32(j[i * RigStageState.floats]) }
        }
        return found
    }
    /// Osso sob o dedo (id da junta da ponta), pela distância ao segmento; −1 = nenhum.
    private func pickBone(_ j: [Float], _ p: CGPoint, _ fit: CGFloat, _ origin: CGPoint) -> Int32 {
        var best: CGFloat = 14
        var found: Int32 = -1
        for i in 0..<(j.count / RigStageState.floats) {
            guard let pi = RigStageState.index(j, Int32(j[i * RigStageState.floats + 1])) else { continue }
            let a = screen(j, pi, fit, origin), b = screen(j, i, fit, origin)
            let dx = b.x - a.x, dy = b.y - a.y
            let l2 = dx * dx + dy * dy
            let t = l2 > 1e-6 ? max(0, min(1, ((p.x - a.x) * dx + (p.y - a.y) * dy) / l2)) : 0
            let d = hypot(p.x - (a.x + dx * t), p.y - (a.y + dy * t))
            if d < best { best = d; found = Int32(j[i * RigStageState.floats]) }
        }
        return found
    }

    private func comp(_ p: CGPoint, _ fit: CGFloat, _ origin: CGPoint) -> (Float, Float) {
        (Float((p.x - origin.x) / fit), Float((p.y - origin.y) / fit))
    }

    private func changed(_ v: DragGesture.Value, _ fit: CGFloat, _ origin: CGPoint) {
        if !started {
            started = true
            moved = false
            sent = false
            created = -1
            downJoints = rig.joints(model)
            let joint = pickJoint(downJoints, v.startLocation, fit, origin)
            hit = joint >= 0 ? joint : pickBone(downJoints, v.startLocation, fit, origin)
            rig.grabbed = hit
        }
        if !moved && hypot(v.translation.width, v.translation.height) < 8 { return }
        moved = true
        guard fit > 0 else { return }
        let (x, y) = comp(v.location, fit, origin)
        let layer = rig.layer
        if hit >= 0, let gi = RigStageState.index(downJoints, hit) {
            // Junta ou corpo do osso: a ponta anda o mesmo tanto que o dedo.
            let (x0, y0) = comp(v.startLocation, fit, origin)
            let tx = downJoints[gi * RigStageState.floats + 2] + (x - x0)
            let ty = downJoints[gi * RigStageState.floats + 3] + (y - y0)
            if rig.mode == .setup {
                if model.engine.rigBoneEdit(layer, op: 1, joint: hit, a: tx, b: ty, continuing: sent) >= 0 { rig.revision += 1 }
            } else {
                if model.status.playing != 0 { model.playPause() }
                if model.engine.rigPoseJoint(layer, joint: hit, x: tx, y: ty, continuing: sent) { rig.revision += 1 }
            }
            sent = true
            return
        }
        guard rig.mode == .setup else { return }
        // Montar: osso novo do escolhido (ou de uma raiz nova onde o dedo desceu) até o dedo.
        if created < 0 {
            var parent: Int32 = rig.selected >= 0 && RigStageState.index(downJoints, rig.selected) != nil ? rig.selected : -1
            if parent < 0 {
                let (x0, y0) = comp(v.startLocation, fit, origin)
                parent = model.engine.rigBoneEdit(layer, op: 0, joint: -1, a: x0, b: y0, continuing: false)
                guard parent >= 0 else { return }
                sent = true
            }
            created = model.engine.rigBoneEdit(layer, op: 0, joint: parent, a: x, b: y, continuing: sent)
            guard created >= 0 else { return }
            sent = true
            rig.grabbed = created
        } else {
            _ = model.engine.rigBoneEdit(layer, op: 1, joint: created, a: x, b: y, continuing: true)
        }
        rig.revision += 1
    }

    private func ended(_ v: DragGesture.Value, _ fit: CGFloat, _ origin: CGPoint) {
        defer { started = false; rig.grabbed = -1; created = -1 }
        if !started {
            downJoints = rig.joints(model)
            let joint = pickJoint(downJoints, v.startLocation, fit, origin)
            hit = joint >= 0 ? joint : pickBone(downJoints, v.startLocation, fit, origin)
            moved = false; sent = false
        }
        if sent {
            rig.selected = created >= 0 ? created : hit
            rig.revision += 1
            model.refreshModel(force: true)
            return
        }
        guard !moved, fit > 0 else { return }
        // Toque: junta/osso = escolhe (de novo = solta); vazio no Montar = junta nova.
        if hit >= 0 { rig.selected = rig.selected == hit ? -1 : hit; return }
        if rig.mode == .setup {
            let parent: Int32 = rig.selected >= 0 && RigStageState.index(downJoints, rig.selected) != nil ? rig.selected : -1
            let (x, y) = comp(v.startLocation, fit, origin)
            let id = model.engine.rigBoneEdit(rig.layer, op: 0, joint: parent, a: x, b: y, continuing: false)
            if id >= 0 { rig.selected = id }
            rig.revision += 1
            model.refreshModel(force: true)
        } else {
            rig.selected = -1
        }
    }
}

/// A dica do modo em cima da prévia (os comandos moram no painel Ossos).
@MainActor struct RigModeBar: View {
    @EnvironmentObject private var model: AureaModel
    @ObservedObject private var rig = RigStageState.shared

    var body: some View {
        let active = rig.active(model)
        Group {
            if active {
                Text(AureaText.t(rig.mode == .setup ? "bones2d_hint_setup" : "bones2d_hint_animate"))
                    .font(.aurea(size: 11, weight: .semibold)).foregroundStyle(.white).lineLimit(2)
                    .multilineTextAlignment(.center)
                    .padding(.horizontal, 8).padding(.vertical, 3)
                    .background(StageInk.outlineUnder, in: RoundedRectangle(cornerRadius: 6))
                    .accessibilityIdentifier("bones.stage.hint")
            }
        }
        // Trocou de camada, travou ou apagou: o modo fecha (a prévia volta a deformar).
        .onChange(of: active) { now in if !now { rig.close(model) } }
    }
}
