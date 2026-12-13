import SwiftUI

// =============================================================================
// 1.2.0 (F9) — DEFORMADORES estilo Live2D no palco e no cartão do efeito
// (aurea.rig.deformers). Port de editor/DeformerStage.kt (Android).
//
// O motor guarda e resolve tudo (Engine::query_deformers / deformer_edit;
// effects/Deformers.hpp): a árvore de warps (pai → filho), as keyforms ligadas
// a parâmetros, os parâmetros (o ÚNICO keyframe do rig) e os pêndulos. Aqui só
// dedo, desenho e controles.
//
// Palco: com "Editar grade" ligado, as grades visíveis aparecem sobre a camada;
// a do deformador escolhido tem os pontos. Arrastar um ponto dobra a camada (a
// forma vai para a keyform do valor atual do parâmetro ligado); arrastar dentro
// da grade (fora dos pontos) move a grade inteira; tocar num ponto de outra
// grade escolhe aquele deformador. Cada arrasto = um passo de desfazer.
// =============================================================================

/// Engine.hpp: kDeformerHeader / ParamFloats / PendulumFloats / NodeFloats e Engine::DeformerOp.
enum DeformerOp {
    static let header = 8
    static let param = 8
    static let pend = 6
    static let node = 16
    static let maxParams = 8

    static let add: Int32 = 0
    static let delete: Int32 = 1
    static let setParent: Int32 = 2
    static let setGrid: Int32 = 3
    static let setBox: Int32 = 4
    static let movePoint: Int32 = 5
    static let moveAll: Int32 = 6
    static let resetShape: Int32 = 7
    static let link: Int32 = 8
    static let addKey: Int32 = 9
    static let deleteKey: Int32 = 10
    static let setVisible: Int32 = 11
    static let addParam: Int32 = 12
    static let deleteParam: Int32 = 13
    static let setParamValue: Int32 = 14
    static let setParamRange: Int32 = 15
    static let toggleParamKey: Int32 = 16
    static let addPendulum: Int32 = 17
    static let deletePendulum: Int32 = 18
    static let setPendulum: Int32 = 19
    static let template: Int32 = 20

    // Campos de setPendulum.
    static let pendOn = 0
    static let pendInput = 1
    static let pendOutput = 2
    static let pendDuration = 3
    static let pendReaction = 4
    static let pendDamping = 5
}

/// Leitura da consulta do motor (layout no Engine.hpp).
struct DeformerInfo {
    struct Node {
        let index: Int
        let parent: Int
        let cols: Int
        let rows: Int
        let paramA: Int
        let paramB: Int
        let visible: Bool
        let keyHere: Int
        let depth: Int
        /// Pontos (u, v) como aparecem, linha a linha.
        let points: [Float]
        /// Pares (a, b) das keyforms.
        let keys: [Float]
        var count: Int { (cols + 1) * (rows + 1) }
        var keyCount: Int { keys.count / 2 }
    }

    let raw: [Float]
    let ok: Bool
    let nodes: [Node]
    let pendulums: Int
    private let pendBase = DeformerOp.header + DeformerOp.maxParams * DeformerOp.param

    init(raw: [Float]) {
        self.raw = raw
        ok = raw.count >= DeformerOp.header && raw[0] > 0.5
        pendulums = ok ? Int(raw[3]) : 0
        var list: [Node] = []
        if ok {
            var o = DeformerOp.header + DeformerOp.maxParams * DeformerOp.param + pendulums * DeformerOp.pend
            for i in 0..<max(0, Int(raw[1])) {
                if o + DeformerOp.node > raw.count { break }
                let cols = Int(raw[o + 1]), rows = Int(raw[o + 2]), keys = Int(raw[o + 9])
                let pts = (cols + 1) * (rows + 1)
                let start = o + DeformerOp.node
                if start + pts * 2 + keys * 2 > raw.count { break }
                list.append(Node(index: i, parent: Int(raw[o]), cols: cols, rows: rows,
                                 paramA: Int(raw[o + 7]), paramB: Int(raw[o + 8]), visible: raw[o + 10] > 0.5,
                                 keyHere: Int(raw[o + 11]), depth: Int(raw[o + 12]),
                                 points: Array(raw[start..<(start + pts * 2)]),
                                 keys: Array(raw[(start + pts * 2)..<(start + pts * 2 + keys * 2)])))
                o = start + pts * 2 + keys * 2
            }
        }
        nodes = list
    }

    private func p(_ i: Int) -> Int { DeformerOp.header + i * DeformerOp.param }
    func paramUsed(_ i: Int) -> Bool { ok && i >= 0 && i < DeformerOp.maxParams && raw[p(i)] > 0.5 }
    func params() -> [Int] { (0..<DeformerOp.maxParams).filter { paramUsed($0) } }
    func paramMin(_ i: Int) -> Float { raw[p(i) + 1] }
    func paramMax(_ i: Int) -> Float { raw[p(i) + 2] }
    func paramKeyed(_ i: Int) -> Float { raw[p(i) + 4] }
    func paramEffective(_ i: Int) -> Float { raw[p(i) + 5] }
    func paramKeyHere(_ i: Int) -> Bool { raw[p(i) + 6] > 0.5 }
    func paramAnimated(_ i: Int) -> Bool { raw[p(i) + 7] > 0.5 }

    private func q(_ i: Int) -> Int { pendBase + i * DeformerOp.pend }
    func pendOn(_ i: Int) -> Bool { raw[q(i)] > 0.5 }
    func pendInput(_ i: Int) -> Int { Int(raw[q(i) + 1]) }
    func pendOutput(_ i: Int) -> Int { Int(raw[q(i) + 2]) }
    func pendDuration(_ i: Int) -> Float { raw[q(i) + 3] }
    func pendReaction(_ i: Int) -> Float { raw[q(i) + 4] }
    func pendDamping(_ i: Int) -> Float { raw[q(i) + 5] }

    /// Os nós na ordem da árvore (pai antes dos filhos), como o painel do Live2D.
    func treeOrder() -> [Node] {
        var out: [Node] = []
        func visit(_ parent: Int, _ guardDepth: Int) {
            if guardDepth > nodes.count { return }
            for n in nodes where n.parent == parent {
                out.append(n)
                visit(n.index, guardDepth + 1)
            }
        }
        visit(-1, 0)
        for n in nodes where !out.contains(where: { $0.index == n.index }) { out.append(n) }   // nada some da lista
        return out
    }

    /// O deformador escolhido de fato (o primeiro quando nada foi escolhido).
    func chosen(_ selected: Int) -> Node? { nodes.first { $0.index == selected } ?? nodes.first }
}

@MainActor final class DeformerStageState: ObservableObject {
    static let shared = DeformerStageState()
    static var type: UInt32 { fxEffectTypeId("aurea.rig.deformers") }

    @Published var layer: Int64 = 0
    @Published var effect: Int32 = -1
    @Published var editing = false
    /// Deformador escolhido (−1 = o primeiro).
    @Published var selected = -1
    /// Aba do cartão: 0 deformadores, 1 parâmetros, 2 pêndulo.
    @Published var tab = 0
    @Published var param = -1
    @Published var pendulum = -1
    @Published var revision = 0

    func open(_ layerId: Int64, _ effectId: Int32) {
        if layer != layerId || effect != effectId { selected = -1; editing = true; param = -1; pendulum = -1 }
        layer = layerId
        effect = effectId
    }
    func close(_ effectId: Int32) {
        guard effect == effectId else { return }
        effect = -1
        editing = false
        selected = -1
    }
    func active(_ model: AureaModel) -> Bool {
        guard editing, effect >= 0, model.selection.count == 1, model.primarySelection == layer,
              let l = model.selectedLayer else { return false }
        return !l.locked
    }
}

private let gridInk = Color(red: 0.50, green: 0.89, blue: 1.0)
private let gridFaint = Color(red: 0.50, green: 0.89, blue: 1.0).opacity(0.6)

private func deformerToComp(_ c: [Float], _ u: Float, _ v: Float) -> CGPoint {
    CGPoint(x: CGFloat(c[0] + u * (c[2] - c[0]) + v * (c[6] - c[0])),
            y: CGFloat(c[1] + u * (c[3] - c[1]) + v * (c[7] - c[1])))
}

private func deformerToUv(_ c: [Float], _ x: Float, _ y: Float) -> (Float, Float)? {
    let ax = c[2] - c[0], ay = c[3] - c[1], bx = c[6] - c[0], by = c[7] - c[1]
    let det = ax * by - ay * bx
    guard abs(det) > 1e-6 else { return nil }
    let px = x - c[0], py = y - c[1]
    return ((px * by - py * bx) / det, (ax * py - ay * px) / det)
}

/// Grades + pontos. Cobre o preview só com "Editar grade" ligado.
@MainActor struct DeformerStageOverlay: View {
    @EnvironmentObject private var model: AureaModel
    @ObservedObject private var stage = DeformerStageState.shared
    @ObservedObject private var viewZoom = StageViewZoom.shared
    @State private var started = false
    @State private var hit = -1
    @State private var other = -1
    @State private var inside = false
    @State private var moved = false
    @State private var sent = false
    @State private var last: (Float, Float) = (0, 0)

    var body: some View {
        if stage.active(model) {
            GeometryReader { geo in
                let placed = StageZoomMath.fit(size: geo.size,
                                               composition: CGSize(width: CGFloat(model.compositionWidth), height: CGFloat(model.compositionHeight)),
                                               zoom: viewZoom.zoom, pan: viewZoom.pan)
                Canvas { context, _ in
                    _ = stage.revision
                    _ = model.status.playhead
                    draw(&context, info(), placed.scale, placed.origin)
                }
                .contentShape(Rectangle())
                .gesture(DragGesture(minimumDistance: 0)
                    .onChanged { v in changed(v, placed.scale, placed.origin) }
                    .onEnded { v in ended(v, placed.scale, placed.origin) })
                .accessibilityElement()
                .accessibilityLabel(AureaText.t("fx_name_deformers"))
                .accessibilityHint(AureaText.t("deformer_hint"))
                .accessibilityIdentifier("deformer.stage")
            }
        }
    }

    private func info() -> DeformerInfo { DeformerInfo(raw: model.deformers(stage.layer, effect: stage.effect)) }

    private func corners() -> [Float]? {
        var c: [Float] = []
        return StageGeom.corners(model.detail, &c) && c.count == 8 ? c : nil
    }

    private func screen(_ n: DeformerInfo.Node, _ k: Int, _ c: [Float], _ fit: CGFloat, _ origin: CGPoint) -> CGPoint {
        let q = deformerToComp(c, n.points[k * 2], n.points[k * 2 + 1])
        return CGPoint(x: origin.x + q.x * fit, y: origin.y + q.y * fit)
    }

    private func draw(_ context: inout GraphicsContext, _ info: DeformerInfo, _ fit: CGFloat, _ origin: CGPoint) {
        guard info.ok, let c = corners() else { return }
        let sel = info.chosen(stage.selected)
        for n in info.nodes {
            if !n.visible && n.index != sel?.index { continue }
            var path = Path()
            for r in 0...n.rows {
                for col in 0...n.cols {
                    let k = r * (n.cols + 1) + col
                    let a = screen(n, k, c, fit, origin)
                    if col < n.cols { path.move(to: a); path.addLine(to: screen(n, k + 1, c, fit, origin)) }
                    if r < n.rows { path.move(to: a); path.addLine(to: screen(n, k + n.cols + 1, c, fit, origin)) }
                }
            }
            let mine = n.index == sel?.index
            context.stroke(path, with: .color(StageInk.outlineUnder), lineWidth: mine ? 3.5 : 2.5)
            context.stroke(path, with: .color(mine ? gridInk : gridFaint), lineWidth: mine ? 1.5 : 1)
        }
        guard let s = sel else { return }
        let r: CGFloat = 5
        for k in 0..<s.count {
            let o = screen(s, k, c, fit, origin)
            dot(&context, o, r + 1.5, StageInk.outlineUnder)
            dot(&context, o, r, .white)
        }
        // Keyform no valor atual: anel de destaque no centro da grade.
        if s.keyHere >= 0 {
            let o = screen(s, s.count / 2, c, fit, origin), k = r + 6
            context.stroke(Path(ellipseIn: CGRect(x: o.x - k, y: o.y - k, width: 2 * k, height: 2 * k)),
                           with: .color(AureaColors.keyframe), lineWidth: 2)
        }
    }
    private func dot(_ context: inout GraphicsContext, _ c: CGPoint, _ r: CGFloat, _ color: Color) {
        context.fill(Path(ellipseIn: CGRect(x: c.x - r, y: c.y - r, width: 2 * r, height: 2 * r)), with: .color(color))
    }

    /// Ponto do escolhido sob o dedo; senão, outra grade visível (toque = escolhe ela); senão, dentro do escolhido.
    private func pick(_ p: CGPoint, _ fit: CGFloat, _ origin: CGPoint) {
        hit = -1; other = -1; inside = false
        let info = info()
        guard info.ok, let c = corners(), let sel = info.chosen(stage.selected) else { return }
        var best: CGFloat = 26
        for k in 0..<sel.count {
            let q = screen(sel, k, c, fit, origin)
            let d = hypot(p.x - q.x, p.y - q.y)
            if d < best { best = d; hit = k }
        }
        if hit >= 0 { return }
        var best2: CGFloat = 26
        for n in info.nodes where n.index != sel.index && n.visible {
            for k in 0..<n.count {
                let q = screen(n, k, c, fit, origin)
                let d = hypot(p.x - q.x, p.y - q.y)
                if d < best2 { best2 = d; other = n.index }
            }
        }
        if other >= 0 { return }
        var minX = CGFloat.greatestFiniteMagnitude, minY = CGFloat.greatestFiniteMagnitude
        var maxX = -CGFloat.greatestFiniteMagnitude, maxY = -CGFloat.greatestFiniteMagnitude
        for k in 0..<sel.count {
            let q = screen(sel, k, c, fit, origin)
            minX = min(minX, q.x); maxX = max(maxX, q.x); minY = min(minY, q.y); maxY = max(maxY, q.y)
        }
        inside = p.x >= minX && p.x <= maxX && p.y >= minY && p.y <= maxY
    }

    private func uvAt(_ p: CGPoint, _ fit: CGFloat, _ origin: CGPoint) -> (Float, Float)? {
        guard fit > 0, let c = corners() else { return nil }
        return deformerToUv(c, Float((p.x - origin.x) / fit), Float((p.y - origin.y) / fit))
    }

    private func changed(_ v: DragGesture.Value, _ fit: CGFloat, _ origin: CGPoint) {
        if !started {
            started = true
            moved = false
            sent = false
            pick(v.startLocation, fit, origin)
            last = uvAt(v.startLocation, fit, origin) ?? (0, 0)
        }
        if !moved && hypot(v.translation.width, v.translation.height) < 6 { return }
        moved = true
        guard let sel = info().chosen(stage.selected), let uv = uvAt(v.location, fit, origin) else { return }
        if hit >= 0 {
            if model.deformerEdit(stage.layer, effect: stage.effect, op: DeformerOp.movePoint, a: Int32(sel.index), b: Int32(hit),
                                  values: [uv.0, uv.1], continuing: sent) >= 0 {
                sent = true
                stage.revision += 1
            }
        } else if inside {
            if model.deformerEdit(stage.layer, effect: stage.effect, op: DeformerOp.moveAll, a: Int32(sel.index), b: 0,
                                  values: [uv.0 - last.0, uv.1 - last.1], continuing: sent) >= 0 {
                sent = true
                stage.revision += 1
            }
            last = uv
        }
    }

    private func ended(_ v: DragGesture.Value, _ fit: CGFloat, _ origin: CGPoint) {
        defer { started = false }
        if !started { pick(v.startLocation, fit, origin); moved = false; sent = false }
        if sent {
            if let sel = info().chosen(stage.selected) { stage.selected = sel.index }
            stage.revision += 1
            model.refreshModel(force: true)
            return
        }
        if !moved && other >= 0 { stage.selected = other }
    }
}

// --- Cartão ------------------------------------------------------------------------

private func deformerFmt(_ v: Float, _ digits: Int) -> String {
    digits == 0 ? String(Int(v.rounded())) : String(format: "%.\(digits)f", v)
}

/// Régua com faixa, keyframe e leitor de tela. `onValue(v, continuing)`.
private struct DeformerSliderRow: View {
    let label: String
    let value: Float
    let min: Float
    let max: Float
    var digits = 0
    let identifier: String
    var look: KeyframeLook = .none
    var enabled = true
    var onKey: (() -> Void)? = nil
    let onValue: (Float, Bool) -> Void
    let onEnd: () -> Void
    @State private var sent = false

    private var text: String { deformerFmt(value, digits) }

    var body: some View {
        VStack(alignment: .leading, spacing: 2) {
            HStack(spacing: 6) {
                Text(label).font(.system(size: 12.5, weight: .semibold)).foregroundStyle(AureaColors.text)
                Spacer(minLength: 0)
                Text(text).font(.system(size: 12, design: .monospaced)).foregroundStyle(AureaColors.muted)
                if let onKey {
                    Button(action: onKey) { KeyframeDiamondIcon(look: look, enabled: enabled).frame(minWidth: 44, minHeight: ParamRowDims.labelH) }
                        .buttonStyle(.plain)
                        .frame(minWidth: 44, minHeight: 44)
                        .accessibilityLabel(AureaText.t("panel_marcar_keyframe_aqui"))
                        .accessibilityAddTraits(look == .keyHere ? [.isSelected] : [])
                        .accessibilityIdentifier(identifier + ".key")
                }
            }
            AureaSlider(value: value, min: min, max: max, enabled: enabled, identifier: identifier,
                        accessibilityLabel: label, accessibilityValue: text,
                        onBegin: { sent = false },
                        onValue: { v in onValue(v, sent); sent = true },
                        onEnd: { if sent { onEnd() }; sent = false })
        }
        .padding(.vertical, 2)
    }
}

private struct DeformerToggleRow: View {
    let label: String
    let on: Bool
    let identifier: String
    let onChange: (Bool) -> Void
    var body: some View {
        HStack {
            Text(label).font(.system(size: 14, weight: .semibold)).foregroundStyle(AureaColors.text)
            Spacer(minLength: 0)
            AureaToggle(checked: on, onCheckedChange: onChange)
        }
        .frame(minHeight: 44)
        .accessibilityElement(children: .combine)
        .accessibilityIdentifier(identifier)
    }
}

private struct DeformerChip: View {
    let label: String
    let on: Bool
    let identifier: String
    let action: () -> Void
    var body: some View {
        Button(action: action) {
            Text(label).font(.system(size: 12)).foregroundStyle(on ? AureaColors.accent : AureaColors.text).lineLimit(1)
                .padding(.horizontal, 12).frame(minHeight: 44)
                .background(on ? AureaColors.accentDim : AureaColors.chip, in: RoundedRectangle(cornerRadius: 8))
                .contentShape(Rectangle())
        }
        .buttonStyle(.plain)
        .accessibilityAddTraits(on ? [.isSelected] : [])
        .accessibilityIdentifier(identifier)
    }
}

private struct DeformerChipRow<Content: View>: View {
    @ViewBuilder let content: () -> Content
    var body: some View {
        ScrollView(.horizontal, showsIndicators: false) { HStack(spacing: 6) { content() } }
    }
}

private func deformerHint(_ key: String) -> some View {
    Text(AureaText.t(key))
        .font(.system(size: 11.5))
        .foregroundStyle(AureaColors.muted)
        .fixedSize(horizontal: false, vertical: true)
}

private func deformerTitle(_ key: String) -> some View {
    Text(AureaText.t(key))
        .font(.system(size: 13, weight: .bold))
        .foregroundStyle(AureaColors.muted)
        .padding(.top, 6)
}

/// Cartão do efeito: "Editar grade" liga o palco; abas Deformadores (árvore,
/// grade, parâmetro ligado, keyforms), Parâmetros e Pêndulo.
@MainActor struct DeformerCardTools: View {
    @EnvironmentObject private var model: AureaModel
    @ObservedObject private var stage = DeformerStageState.shared
    let effectId: UInt32
    @State private var renaming = false
    @State private var renameKind: Int32 = 0
    @State private var renameIndex = -1
    @State private var newName = ""
    private var id32: Int32 { Int32(truncatingIfNeeded: effectId) }
    private var locked: Bool { model.selectedLayer?.locked == true }

    var body: some View {
        let _ = stage.revision
        let _ = model.status.playhead
        let layer = model.primarySelection ?? 0
        let editing = stage.editing && stage.effect == id32 && stage.layer == layer
        let info = DeformerInfo(raw: model.deformers(layer, effect: id32))
        VStack(alignment: .leading, spacing: 6) {
            deformerHint("deformer_hint")
            Button {
                stage.editing = !editing
            } label: {
                Text(AureaText.t(editing ? "puppet_done" : "deformer_edit"))
                    .font(.system(size: 12, weight: .semibold))
                    .foregroundStyle(editing ? Color.black : AureaColors.text)
                    .padding(.horizontal, 12)
                    .frame(minHeight: 36)
                    .background(RoundedRectangle(cornerRadius: 8).fill(editing ? AureaColors.accent : AureaColors.chip))
            }
            .buttonStyle(.plain)
            .frame(minHeight: 44)
            .accessibilityIdentifier("deformer.edit")
            if info.ok {
                DeformerChipRow {
                    ForEach(0..<3, id: \.self) { i in
                        DeformerChip(label: AureaText.t(["deformer_tab_tree", "deformer_tab_params", "deformer_tab_physics"][i]),
                                     on: stage.tab == i, identifier: "deformer.tab.\(i)") { stage.tab = i }
                    }
                }
                switch stage.tab {
                case 0: treeTab(info, layer)
                case 1: paramsTab(info, layer)
                default: pendulumTab(info, layer)
                }
            }
        }
        .frame(maxWidth: .infinity, alignment: .leading)
        .padding(.bottom, 6)
        .onAppear { if let l = model.primarySelection { stage.open(l, id32) } }
        .onDisappear { stage.close(id32) }
        .alert(AureaText.t("deformer_rename"), isPresented: $renaming) {
            TextField(AureaText.t("deformer_rename"), text: $newName)
                .accessibilityIdentifier(renameKind == 0 ? "deformer.name" : "deformer.paramName")
            Button(AureaText.t("common_save")) {
                if renameIndex >= 0 {
                    model.deformerRename(layer, effect: id32, kind: renameKind, index: Int32(renameIndex), name: String(newName.prefix(64)))
                }
                stage.revision += 1
            }
            Button(AureaText.t("common_cancel"), role: .cancel) {}
        }
    }

    @discardableResult
    private func edit(_ layer: Int64, _ op: Int32, _ a: Int, _ b: Int = 0, _ values: [Float] = [], _ continuing: Bool = false,
                      autoKey: Bool? = nil) -> Int32 {
        let r = model.deformerEdit(layer, effect: id32, op: op, a: Int32(a), b: Int32(b), values: values, continuing: continuing,
                                   autoKey: autoKey)
        if r >= 0 { stage.revision += 1 }
        return r
    }
    private func end() { stage.revision += 1; model.refreshModel(force: true) }

    private func addDeformer(_ info: DeformerInfo, _ layer: Int64, parent: Int) {
        let i = edit(layer, DeformerOp.add, 0, parent)
        if i == -2 { model.toast = AureaText.t("deformer_full") }
        if i >= 0 {
            model.deformerRename(layer, effect: id32, kind: 0, index: i, name: AureaText.t("deformer_name", info.nodes.count + 1))
            stage.selected = Int(i)
            stage.editing = true
        }
    }

    // --- Aba Deformadores ------------------------------------------------------------

    @ViewBuilder private func treeTab(_ info: DeformerInfo, _ layer: Int64) -> some View {
        if info.nodes.isEmpty {
            deformerHint("deformer_empty_hint")
            if !locked {
                DeformerChipRow {
                    DeformerChip(label: AureaText.t("deformer_template"), on: false, identifier: "deformer.template") {
                        if edit(layer, DeformerOp.template, 0) >= 0 { stage.selected = 1; stage.editing = true }
                    }
                    DeformerChip(label: AureaText.t("deformer_add"), on: false, identifier: "deformer.add") {
                        addDeformer(info, layer, parent: -1)
                    }
                }
            }
        } else if let sel = info.chosen(stage.selected) {
            let names = model.deformerNames(layer, effect: id32, kind: 0)
            treeList(info, layer, names, sel)
            if !locked {
                DeformerChipRow {
                    DeformerChip(label: AureaText.t("deformer_add"), on: false, identifier: "deformer.add") { addDeformer(info, layer, parent: -1) }
                    DeformerChip(label: AureaText.t("deformer_add_child"), on: false, identifier: "deformer.addChild") {
                        addDeformer(info, layer, parent: sel.index)
                    }
                }
            }
            parentRow(info, layer, names, sel)
            DeformerSliderRow(label: AureaText.t("deformer_columns"), value: Float(sel.cols), min: 3, max: 10,
                              identifier: "deformer.columns", enabled: !locked,
                              onValue: { v, c in _ = edit(layer, DeformerOp.setGrid, sel.index, 0, [v.rounded(), Float(sel.rows)], c) },
                              onEnd: end)
            DeformerSliderRow(label: AureaText.t("deformer_rows"), value: Float(sel.rows), min: 3, max: 10,
                              identifier: "deformer.rows", enabled: !locked,
                              onValue: { v, c in _ = edit(layer, DeformerOp.setGrid, sel.index, 0, [Float(sel.cols), v.rounded()], c) },
                              onEnd: end)
            linkSection(info, layer, sel)
            if !locked {
                DeformerChipRow {
                    DeformerChip(label: AureaText.t("deformer_reset_shape"), on: false, identifier: "deformer.reset") {
                        _ = edit(layer, DeformerOp.resetShape, sel.index)
                    }
                    DeformerChip(label: AureaText.t("deformer_rename"), on: false, identifier: "deformer.rename") {
                        renameKind = 0
                        renameIndex = sel.index
                        newName = sel.index < names.count ? names[sel.index] : ""
                        renaming = true
                    }
                    DeformerChip(label: AureaText.t("deformer_delete"), on: false, identifier: "deformer.delete") {
                        edit(layer, DeformerOp.delete, sel.index)
                        stage.selected = -1
                    }
                }
            }
        }
    }

    /// Árvore (pai → filhos recuados), com o "olho" de mostrar/ocultar a grade.
    @ViewBuilder private func treeList(_ info: DeformerInfo, _ layer: Int64, _ names: [String], _ sel: DeformerInfo.Node) -> some View {
        VStack(alignment: .leading, spacing: 2) {
            ForEach(info.treeOrder(), id: \.index) { n in
                treeRow(n, layer, n.index < names.count ? names[n.index] : "", n.index == sel.index)
            }
        }
        .accessibilityIdentifier("deformer.tree")
    }

    private func treeRow(_ n: DeformerInfo.Node, _ layer: Int64, _ name: String, _ on: Bool) -> some View {
        HStack(spacing: 4) {
            Button { stage.selected = n.index } label: {
                Text(n.depth > 0 ? "└ " + name : name)
                    .font(.system(size: 13.5, weight: on ? .bold : .medium))
                    .foregroundStyle(on ? AureaColors.accent : AureaColors.text)
                    .lineLimit(1)
                    .frame(maxWidth: .infinity, minHeight: 44, alignment: .leading)
                    .padding(.leading, CGFloat(8 + 16 * min(n.depth, 6)))
                    .contentShape(Rectangle())
            }
            .buttonStyle(.plain)
            .accessibilityLabel(name)
            .accessibilityAddTraits(on ? [.isSelected] : [])
            .accessibilityIdentifier("deformer.node.\(n.index)")
            Button {
                if !locked { _ = edit(layer, DeformerOp.setVisible, n.index, 0, [n.visible ? 0 : 1]) }
            } label: {
                Circle().fill(n.visible ? gridInk : AureaColors.chip).frame(width: 14, height: 14)
                    .frame(width: 44, height: 44).contentShape(Rectangle())
            }
            .buttonStyle(.plain)
            .accessibilityLabel(AureaText.t("deformer_toggle_grid"))
            .accessibilityValue(n.visible ? "1" : "0")
            .accessibilityIdentifier("deformer.visible.\(n.index)")
        }
        .background(RoundedRectangle(cornerRadius: 8).fill(on ? AureaColors.accentDim : Color.clear))
    }

    /// Pai (sem ciclo: o motor recusa; aqui só os que servem).
    @ViewBuilder private func parentRow(_ info: DeformerInfo, _ layer: Int64, _ names: [String], _ sel: DeformerInfo.Node) -> some View {
        deformerTitle("deformer_parent")
        let candidates = info.nodes.filter { (n: DeformerInfo.Node) -> Bool in
            if n.index == sel.index { return false }
            var q = n.parent, guardSteps = 0
            while q >= 0 && guardSteps <= info.nodes.count {
                if q == sel.index { return false }
                q = q < info.nodes.count ? info.nodes[q].parent : -1
                guardSteps += 1
            }
            return true
        }
        DeformerChipRow {
            DeformerChip(label: AureaText.t("deformer_parent_none"), on: sel.parent < 0, identifier: "deformer.parent.none") {
                if !locked { _ = edit(layer, DeformerOp.setParent, sel.index, -1) }
            }
            ForEach(candidates, id: \.index) { n in
                DeformerChip(label: n.index < names.count ? names[n.index] : "", on: sel.parent == n.index,
                             identifier: "deformer.parent.\(n.index)") {
                    if !locked { _ = edit(layer, DeformerOp.setParent, sel.index, n.index) }
                }
            }
        }
    }

    /// Parâmetro ligado (A), o segundo da grade 2D (B) e as keyforms.
    @ViewBuilder private func linkSection(_ info: DeformerInfo, _ layer: Int64, _ sel: DeformerInfo.Node) -> some View {
        let params = info.params()
        let names = model.deformerNames(layer, effect: id32, kind: 1)
        deformerTitle("deformer_link")
        DeformerChipRow {
            DeformerChip(label: AureaText.t("deformer_link_none"), on: sel.paramA < 0, identifier: "deformer.link.none") {
                if !locked { _ = edit(layer, DeformerOp.link, sel.index, -1, [0]) }
            }
            ForEach(params, id: \.self) { p in
                DeformerChip(label: p < names.count ? names[p] : "", on: sel.paramA == p, identifier: "deformer.link.\(p)") {
                    if !locked { _ = edit(layer, DeformerOp.link, sel.index, p, [0]) }
                }
            }
        }
        if sel.paramA < 0 {
            deformerHint("deformer_link_hint")
        } else {
            if params.count > 1 {
                deformerTitle("deformer_link_2d")
                DeformerChipRow {
                    DeformerChip(label: AureaText.t("deformer_link_none"), on: sel.paramB < 0, identifier: "deformer.link2d.none") {
                        if !locked { _ = edit(layer, DeformerOp.link, sel.index, -1, [1]) }
                    }
                    ForEach(params.filter { $0 != sel.paramA }, id: \.self) { p in
                        DeformerChip(label: p < names.count ? names[p] : "", on: sel.paramB == p, identifier: "deformer.link2d.\(p)") {
                            if !locked { _ = edit(layer, DeformerOp.link, sel.index, p, [1]) }
                        }
                    }
                }
            }
            // O parâmetro ligado aqui mesmo, para gravar as formas sem trocar de aba.
            paramSlider(info, layer, sel.paramA, sel.paramA < names.count ? names[sel.paramA] : "", "deformer.linkedValue")
            if sel.paramB >= 0 {
                paramSlider(info, layer, sel.paramB, sel.paramB < names.count ? names[sel.paramB] : "", "deformer.linkedValueB")
            }
            deformerTitle("deformer_keyforms")
            keyformRow(layer, sel)
            deformerHint("deformer_keyforms_hint")
        }
    }

    @ViewBuilder private func keyformRow(_ layer: Int64, _ sel: DeformerInfo.Node) -> some View {
        DeformerChipRow {
            ForEach(0..<sel.keyCount, id: \.self) { k in
                let a = sel.keys[k * 2], b = sel.keys[k * 2 + 1]
                let label = sel.paramB >= 0 ? deformerFmt(a, 2) + " · " + deformerFmt(b, 2) : deformerFmt(a, 2)
                // Tocar leva o parâmetro àquela keyform (sem keyframe de tempo).
                DeformerChip(label: label, on: sel.keyHere == k, identifier: "deformer.key.\(k)") {
                    guard !locked else { return }
                    edit(layer, DeformerOp.setParamValue, sel.paramA, 0, [a], autoKey: false)
                    if sel.paramB >= 0 { _ = edit(layer, DeformerOp.setParamValue, sel.paramB, 0, [b], autoKey: false) }
                }
            }
            if !locked {
                DeformerChip(label: AureaText.t("deformer_add_key"), on: false, identifier: "deformer.addKey") {
                    if edit(layer, DeformerOp.addKey, sel.index) == -2 { model.toast = AureaText.t("deformer_full") }
                }
                if sel.keyHere >= 0 && sel.keyCount > 1 {
                    DeformerChip(label: AureaText.t("deformer_delete_key"), on: false, identifier: "deformer.deleteKey") {
                        _ = edit(layer, DeformerOp.deleteKey, sel.index, sel.keyHere)
                    }
                }
            }
        }
    }

    /// Régua do parâmetro com a faixa dele e o losango de keyframe no cabeçote.
    @ViewBuilder private func paramSlider(_ info: DeformerInfo, _ layer: Int64, _ p: Int, _ name: String, _ tag: String) -> some View {
        if info.paramUsed(p) {
            let look: KeyframeLook = info.paramKeyHere(p) ? .keyHere : info.paramAnimated(p) ? .animated : .none
            let lo = info.paramMin(p), hi = info.paramMax(p)
            DeformerSliderRow(label: name.isEmpty ? AureaText.t("deformer_link") : name, value: info.paramKeyed(p),
                              min: lo, max: hi, digits: hi - lo > 10 ? 1 : 2, identifier: tag, look: look, enabled: !locked,
                              onKey: { if !locked { _ = edit(layer, DeformerOp.toggleParamKey, p) } },
                              onValue: { v, c in _ = edit(layer, DeformerOp.setParamValue, p, 0, [v], c) }, onEnd: end)
        }
    }

    // --- Aba Parâmetros ---------------------------------------------------------------

    @ViewBuilder private func paramsTab(_ info: DeformerInfo, _ layer: Int64) -> some View {
        let params = info.params()
        let names = model.deformerNames(layer, effect: id32, kind: 1)
        DeformerChipRow {
            ForEach(params, id: \.self) { p in
                DeformerChip(label: p < names.count ? names[p] : "", on: stage.param == p, identifier: "deformer.param.\(p)") {
                    stage.param = p
                }
            }
            if !locked {
                DeformerChip(label: AureaText.t("deformer_param_add"), on: false, identifier: "deformer.paramAdd") {
                    let slot = edit(layer, DeformerOp.addParam, 0, 0, [-1, 1, 0])
                    if slot == -2 { model.toast = AureaText.t("deformer_full") }
                    if slot >= 0 {
                        model.deformerRename(layer, effect: id32, kind: 1, index: slot,
                                             name: AureaText.t("deformer_param_name", params.count + 1))
                        stage.param = Int(slot)
                    }
                }
            }
        }
        if let p = params.contains(stage.param) ? stage.param : params.first {
            let name = p < names.count ? names[p] : ""
            paramSlider(info, layer, p, name, "deformer.paramValue")
            deformerTitle("deformer_param_range")
            rangeRow(info, layer, p)
            deformerHint("deformer_param_hint")
            if !locked {
                DeformerChipRow {
                    DeformerChip(label: AureaText.t("deformer_rename"), on: false, identifier: "deformer.paramRename") {
                        renameKind = 1
                        renameIndex = p
                        newName = name
                        renaming = true
                    }
                    DeformerChip(label: AureaText.t("deformer_param_delete"), on: false, identifier: "deformer.paramDelete") {
                        edit(layer, DeformerOp.deleteParam, p)
                        stage.param = -1
                    }
                }
            }
        } else {
            deformerHint("deformer_param_hint")
        }
    }

    /// Faixa: as comuns do Live2D (Angle −30..30, Breath 0..1...).
    @ViewBuilder private func rangeRow(_ info: DeformerInfo, _ layer: Int64, _ p: Int) -> some View {
        let ranges: [(Float, Float)] = [(-1, 1), (0, 1), (-10, 10), (-30, 30)]
        DeformerChipRow {
            ForEach(0..<ranges.count, id: \.self) { i in
                let (lo, hi) = ranges[i]
                let on = abs(info.paramMin(p) - lo) < 1e-4 && abs(info.paramMax(p) - hi) < 1e-4
                DeformerChip(label: deformerFmt(lo, 0) + " … " + deformerFmt(hi, 0), on: on,
                             identifier: "deformer.range.\(deformerFmt(lo, 0))_\(deformerFmt(hi, 0))") {
                    if !locked { _ = edit(layer, DeformerOp.setParamRange, p, 0, [lo, hi, lo < 0 ? 0 : lo]) }
                }
            }
        }
    }

    // --- Aba Pêndulo ---------------------------------------------------------------------

    @ViewBuilder private func pendulumTab(_ info: DeformerInfo, _ layer: Int64) -> some View {
        let params = info.params()
        DeformerChipRow {
            ForEach(0..<info.pendulums, id: \.self) { i in
                DeformerChip(label: AureaText.t("deformer_pendulum", i + 1), on: stage.pendulum == i, identifier: "deformer.pendulum.\(i)") {
                    stage.pendulum = i
                }
            }
            if !locked {
                DeformerChip(label: AureaText.t("deformer_pendulum_add"), on: false, identifier: "deformer.pendulumAdd") {
                    if params.count < 2 { model.toast = AureaText.t("deformer_need_params"); return }
                    let i = edit(layer, DeformerOp.addPendulum, 0)
                    if i == -2 { model.toast = AureaText.t("deformer_full") }
                    if i >= 0 { stage.pendulum = Int(i) }
                }
            }
        }
        if let q = (stage.pendulum >= 0 && stage.pendulum < info.pendulums) ? stage.pendulum : (info.pendulums > 0 ? 0 : nil) {
            pendulumControls(info, layer, q)
        } else {
            deformerHint("deformer_pendulum_hint")
        }
    }

    @ViewBuilder private func pendulumControls(_ info: DeformerInfo, _ layer: Int64, _ q: Int) -> some View {
        let params = info.params()
        let names = model.deformerNames(layer, effect: id32, kind: 1)
        DeformerToggleRow(label: AureaText.t("deformer_pendulum_on"), on: info.pendOn(q), identifier: "deformer.pendulumOn") { on in
            if !locked { _ = edit(layer, DeformerOp.setPendulum, q, DeformerOp.pendOn, [on ? 1 : 0]) }
        }
        deformerTitle("deformer_pendulum_input")
        DeformerChipRow {
            ForEach(params, id: \.self) { p in
                DeformerChip(label: p < names.count ? names[p] : "", on: info.pendInput(q) == p, identifier: "deformer.pendulumInput.\(p)") {
                    if !locked { _ = edit(layer, DeformerOp.setPendulum, q, DeformerOp.pendInput, [Float(p)]) }
                }
            }
        }
        deformerTitle("deformer_pendulum_output")
        DeformerChipRow {
            ForEach(params.filter { $0 != info.pendInput(q) }, id: \.self) { p in
                DeformerChip(label: p < names.count ? names[p] : "", on: info.pendOutput(q) == p, identifier: "deformer.pendulumOutput.\(p)") {
                    if !locked { _ = edit(layer, DeformerOp.setPendulum, q, DeformerOp.pendOutput, [Float(p)]) }
                }
            }
        }
        Group {
        DeformerSliderRow(label: AureaText.t("deformer_duration"), value: info.pendDuration(q), min: 0.05, max: 3, digits: 2,
                          identifier: "deformer.duration", enabled: !locked,
                          onValue: { v, c in _ = edit(layer, DeformerOp.setPendulum, q, DeformerOp.pendDuration, [v], c) }, onEnd: end)
        DeformerSliderRow(label: AureaText.t("deformer_reaction"), value: info.pendReaction(q), min: 0, max: 1, digits: 2,
                          identifier: "deformer.reaction", enabled: !locked,
                          onValue: { v, c in _ = edit(layer, DeformerOp.setPendulum, q, DeformerOp.pendReaction, [v], c) }, onEnd: end)
        DeformerSliderRow(label: AureaText.t("deformer_damping"), value: info.pendDamping(q), min: 0, max: 1, digits: 2,
                          identifier: "deformer.damping", enabled: !locked,
                          onValue: { v, c in _ = edit(layer, DeformerOp.setPendulum, q, DeformerOp.pendDamping, [v], c) }, onEnd: end)
        }
        // O valor que sai agora (o atraso do peso), só leitura.
        let out = info.pendOutput(q)
        if info.paramUsed(out) {
            HStack {
                Text(out < names.count ? names[out] : "").font(.system(size: 12.5)).foregroundStyle(AureaColors.muted)
                Spacer(minLength: 8)
                Text(deformerFmt(info.paramEffective(out), 2)).font(.system(size: 12.5, weight: .semibold))
                    .foregroundStyle(AureaColors.text)
                    .accessibilityIdentifier("deformer.pendulumValue")
            }
            .padding(.vertical, 4)
        }
        deformerHint("deformer_pendulum_hint")
        if !locked {
            DeformerChip(label: AureaText.t("deformer_pendulum_delete"), on: false, identifier: "deformer.pendulumDelete") {
                edit(layer, DeformerOp.deletePendulum, q)
                stage.pendulum = -1
            }
        }
    }
}
