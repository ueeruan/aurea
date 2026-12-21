import SwiftUI

// =============================================================================
// OSSOS (20/12/2026, pedido dos usuários aprovado pelo dono) — par de
// editor/panels/BonesPanel.kt (Android). Criador de ossos 2D para camadas de
// imagem, forma, texto, grupo e nulo, no padrão de edição do AUREA
// (docs/rea/AM_fluxo_edicao_5.0.273.md §§ 9–14): trilho ‹ ◆ à esquerda, cartões
// que recolhem e abas em coluna de ícones à direita — Montar, Animar e Prender.
//
//  · Montar: árvore dos ossos, nome, apagar, raio de influência da pele (imagem)
//    e o esqueleto automático de personagem. Na prévia: tocar cria a raiz,
//    arrastar cria cada osso (RigStage.swift).
//  · Animar: rotação do osso (posição na raiz) em régua, com o ◆ do trilho.
//  · Prender: camadas presas ao osso escolhido ("Prender a um osso" 2D).
//
// Regras no motor (EngineRig.cpp, timeline/Rig.hpp); aqui só comandos.
// =============================================================================

/// Uma junta lida de Engine::query_rig_bones (layout no Engine.hpp).
struct BoneJoint {
    let index: Int
    let id: Int32
    let parent: Int32
    let depth: Int
    let angle: Float
    let angleKeyHere: Bool
    let angleAnimated: Bool
    let moveX: Float
    let moveY: Float
    let rootKeyHere: Bool
    let rootAnimated: Bool
    let attached: Int
    var root: Bool { parent < 0 }
}

/// O esqueleto de uma camada: cabeçalho, juntas e nomes.
struct BoneRows {
    static let header = 8, floats = 11
    var rows: [BoneJoint] = []
    var names: [String] = []
    var radius: Float = 0
    var autoRadius = true
    var deforms = false
    var side: Float = 64

    static func read(_ model: AureaModel, layer: Int64) -> BoneRows {
        let f = model.engine.rigBones(layer).map(\.floatValue)
        var out = BoneRows()
        guard f.count >= header else { return out }
        out.radius = f[2]
        out.autoRadius = f[3] > 0.5
        out.deforms = f[4] > 0.5
        out.side = max(f[5], f[6], 64)
        let n = Int(f[1])
        for i in 0..<n where header + (i + 1) * floats <= f.count {
            let o = header + i * floats
            out.rows.append(BoneJoint(index: i, id: Int32(f[o]), parent: Int32(f[o + 1]), depth: Int(f[o + 2]), angle: f[o + 3],
                                      angleKeyHere: f[o + 4] > 0.5, angleAnimated: f[o + 5] > 0.5, moveX: f[o + 6], moveY: f[o + 7],
                                      rootKeyHere: f[o + 8] > 0.5, rootAnimated: f[o + 9] > 0.5, attached: Int(f[o + 10])))
        }
        out.names = model.engine.rigJointNames(layer)
        return out
    }
    /// O nome da junta: o dado pela pessoa, "Raiz" ou "Osso N".
    func label(_ j: BoneJoint) -> String {
        if names.indices.contains(j.index), !names[j.index].trimmingCharacters(in: .whitespaces).isEmpty { return names[j.index] }
        return j.root ? AureaText.t("bones2d_root") : AureaText.t("bones2d_bone_n", j.index)
    }
    func labelOf(_ id: Int32) -> String? { rows.first { $0.id == id }.map(label) }
    /// Ordem de árvore: cada junta logo abaixo do pai.
    var tree: [BoneJoint] {
        var out: [BoneJoint] = []
        func walk(_ parent: Int32, _ guardDepth: Int) {
            guard guardDepth <= 64 else { return }
            for r in rows where (r.root ? -1 : r.parent) == parent && !out.contains(where: { $0.id == r.id }) {
                out.append(r)
                walk(r.id, guardDepth + 1)
            }
        }
        walk(-1, 0)
        for r in rows where !out.contains(where: { $0.id == r.id }) { out.append(r) }   // dado sem raiz: não some
        return out
    }
}

@MainActor struct BonesPanelView: View {
    @EnvironmentObject private var model: AureaModel
    @ObservedObject private var rig = RigStageState.shared
    @State private var attachTab = false
    @State private var renaming = false
    @State private var newName = ""
    @State private var clearing = false
    @State private var rulerSent = false

    private static let setup = "bones.setup", animate = "bones.animate", attach = "bones.attach"

    var body: some View {
        let _ = (rig.revision, model.status.playhead, model.layers.count)
        let layer = model.primarySelection ?? 0
        let row = model.selectedLayer
        let ok = row.map { RigStageState.accepts(kind: $0.kind) } ?? false
        let data = ok ? BoneRows.read(model, layer: layer) : BoneRows()
        let chosen = data.rows.first { $0.id == rig.selected }
        let tab = rig.mode == .setup ? Self.setup : (attachTab ? Self.attach : Self.animate)
        let locked = row?.locked ?? true
        PanelFrame(rail: rail(layer, chosen, locked: locked, setup: tab == Self.setup),
                   tabs: ok ? tabs : [], selectedTab: tab, onTab: { next in
                       attachTab = next == Self.attach
                       rig.setMode(model, next == Self.setup ? .setup : .animate)
                   }) {
            VStack(alignment: .leading, spacing: 0) {
                if !ok {
                    AmNote(text: AureaText.t("bones2d_desc"))
                } else {
                    skeleton(data, tab: tab)
                    if tab == Self.setup { setupCards(layer, data, chosen, locked: locked) }
                    else if tab == Self.animate { animateCards(layer, data, chosen, locked: locked) }
                    else { attachCards(layer, data, chosen) }
                }
            }
            .padding(.horizontal, 6).padding(.bottom, 24)
            .amParams(true)
        }
        .accessibilityIdentifier("bones.panel")
        .onAppear { attachTab = false; if ok { rig.open(model, layer: layer) } }
        .onDisappear { rig.close(model) }
        .onChange(of: data.rows.count) { _ in
            if rig.selected >= 0 && !data.rows.contains(where: { $0.id == rig.selected }) { rig.selected = -1 }
        }
        .alert(AureaText.t("bones2d_rename"), isPresented: $renaming) {
            TextField(AureaText.t("bones2d_name"), text: $newName).accessibilityIdentifier("bones.rename.field")
            Button(AureaText.t("common_save")) {
                if rig.selected >= 0, model.engine.rigRenameJoint(layer, joint: rig.selected, name: String(newName.prefix(64))) {
                    rig.revision += 1
                    model.refreshModel(force: true)
                }
            }
            Button(AureaText.t("common_cancel"), role: .cancel) {}
        }
        .alert(AureaText.t("bones2d_clear"), isPresented: $clearing) {
            Button(AureaText.t("bones2d_clear"), role: .destructive) {
                rig.selected = -1
                if model.engine.rigClear(layer) { rig.revision += 1; model.refreshModel(force: true) }
            }
            Button(AureaText.t("common_cancel"), role: .cancel) {}
        } message: {
            Text(AureaText.t("bones2d_clear_confirm"))
        }
    }

    private var tabs: [PanelTab] {
        [PanelTab(id: Self.setup, label: AureaText.t("bones2d_tab_setup"), glyph: CupertinoGlyph.Wrench, tag: "bones.tab.setup"),
         PanelTab(id: Self.animate, label: AureaText.t("bones2d_tab_animate"), glyph: CupertinoGlyph.Rhombus, tag: "bones.tab.animate"),
         PanelTab(id: Self.attach, label: AureaText.t("bones2d_tab_attach"), glyph: CupertinoGlyph.Link, tag: "bones.tab.attach")]
    }

    /// O ◆ do trilho é o do osso escolhido (ângulo; na raiz, a posição).
    private func rail(_ layer: Int64, _ chosen: BoneJoint?, locked: Bool, setup: Bool) -> PanelRail {
        let look: KeyframeLook
        if let c = chosen {
            let here = c.root ? c.rootKeyHere : c.angleKeyHere
            let animated = c.root ? c.rootAnimated : c.angleAnimated
            look = here ? .keyHere : animated ? .animated : .none
        } else { look = .none }
        return PanelRail(onBack: { model.panel = .none }, keyframeLook: look,
                         onKeyframe: chosen != nil && !locked && !setup ? { toggleKey(layer, chosen!.id) } : nil,
                         supportsAnimation: !setup)
    }

    private func toggleKey(_ layer: Int64, _ joint: Int32) {
        if model.engine.rigBoneEdit(layer, op: 4, joint: joint, a: 0, b: 0, continuing: false) >= 0 {
            rig.revision += 1
            model.refreshModel(force: true)
        }
    }

    /// Uma edição da régua: o 1º valor abre o passo de desfazer, os outros continuam nele.
    private func edit(_ layer: Int64, op: Int32, joint: Int32, _ a: Float, _ b: Float, commit: Bool = false) {
        if model.status.playing != 0 { model.pause() }
        let continuing = !commit && rulerSent
        if model.engine.rigBoneEdit(layer, op: op, joint: joint, a: a, b: b, continuing: continuing) >= 0 { rig.revision += 1 }
        if !commit { rulerSent = true } else { model.refreshModel(force: true) }
    }
    private func endRuler() {
        rulerSent = false
        rig.revision += 1
        model.refreshModel(force: true)
    }

    // MARK: cartões

    @ViewBuilder private func skeleton(_ data: BoneRows, tab: String) -> some View {
        AmCard(AureaText.t("bones2d_skeleton"), id: "bones.tree") {
            if data.rows.isEmpty {
                AmNote(text: AureaText.t("bones2d_empty"))
            } else {
                ForEach(data.tree, id: \.id) { j in
                    let label = data.label(j)
                    let on = j.id == rig.selected
                    let keyed = tab != Self.setup && (j.root ? j.rootKeyHere : j.angleKeyHere)
                    Button { rig.selected = on ? -1 : j.id } label: {
                        HStack(spacing: 10) {
                            Circle().fill(j.root ? AureaColors.text : Color(hex: 0xFFFFD166)).frame(width: j.root ? 10 : 8, height: j.root ? 10 : 8)
                            Text(label).font(.aurea(size: 14)).foregroundStyle(on ? AureaColors.accent : AureaColors.text)
                                .lineLimit(1).truncationMode(.tail).frame(maxWidth: .infinity, alignment: .leading)
                            if j.attached > 0 {
                                CupertinoGlyph.text(CupertinoGlyph.Link, size: 12, color: AureaColors.fxTipText)
                                Text("\(j.attached)").font(.aurea(size: 12)).foregroundStyle(AureaColors.fxTipText)
                            }
                            if keyed { Text("◆").font(.aurea(size: 12)).foregroundStyle(AureaColors.accent) }
                        }
                        .padding(.leading, CGFloat(10 + 14 * min(j.depth, 8))).padding(.trailing, 10)
                        .frame(minHeight: 44)
                        .background(on ? AureaColors.fxSegmentPick : Color.clear, in: RoundedRectangle(cornerRadius: 5))
                        .contentShape(Rectangle())
                    }
                    .buttonStyle(AureaPressStyle(shrink: 1))
                    .padding(.horizontal, 6).padding(.vertical, 1)
                    .accessibilityElement(children: .ignore)
                    .accessibilityLabel(label)
                    .accessibilityValue(AureaText.t("bones2d_a11y_level", j.depth)
                                        + (j.attached > 0 ? " · " + AureaText.t("bones2d_a11y_attached", j.attached) : ""))
                    .accessibilityAddTraits(on ? [.isButton, .isSelected] : .isButton)
                    .accessibilityIdentifier("bones.row.\(j.id)")
                }
            }
        }
    }

    @ViewBuilder private func setupCards(_ layer: Int64, _ data: BoneRows, _ chosen: BoneJoint?, locked: Bool) -> some View {
        if let c = chosen {
            AmCard(AureaText.t("bones2d_selected"), id: "bones.selected") {
                AmNavRow(glyph: CupertinoGlyph.Pencil, label: AureaText.t("bones2d_name"), tag: "bones.rename", value: data.label(c), enabled: !locked) {
                    newName = data.names.indices.contains(c.index) ? data.names[c.index] : ""
                    renaming = true
                }
                AmNavRow(glyph: CupertinoGlyph.Trash, label: AureaText.t("bones2d_delete"), tag: "bones.delete", enabled: !locked, danger: true, chevron: false) {
                    if model.engine.rigRemoveJoint(layer, joint: c.id) { rig.revision += 1; model.refreshModel(force: true) }
                    rig.selected = -1
                }
            }
        } else if !data.rows.isEmpty {
            AmNote(text: AureaText.t("bones2d_pick_bone"))
        }
        AmCard(AureaText.t("bones2d_skin"), id: "bones.skin") {
            if !data.deforms {
                AmNote(text: AureaText.t("bones2d_no_skin"))
            } else {
                T3DRow(label: AureaText.t("bones2d_influence"), value: data.radius, step: 0.5, range: 1...data.side, unit: "px", decimals: 0,
                       reset: data.radius, rowTag: "bones.influence",
                       onStart: { rulerSent = false },
                       onValue: { if !locked { edit(layer, op: 5, joint: -1, $0, 0) } },
                       onEnd: endRuler,
                       onCommit: { if !locked { edit(layer, op: 5, joint: -1, $0, 0, commit: true) } })
                AmToggleRow(label: AureaText.t("bones2d_influence_auto"), on: data.autoRadius, id: "bones.influence.auto", enabled: !locked) { on in
                    edit(layer, op: 5, joint: -1, on ? 0 : data.radius, 0, commit: true)
                }
            }
        }
        AmCard(AureaText.t("bones2d_ready"), id: "bones.ready", startOpen: data.rows.isEmpty) {
            if model.selectedLayer?.kind == 2 {
                AmNavRow(glyph: CupertinoGlyph.Person3, label: AureaText.t("bones2d_auto_skeleton"), tag: "bones.auto", enabled: !locked, chevron: false) {
                    rig.selected = -1
                    _ = model.engine.rigAutoHumanoid(layer)
                    rig.revision += 1
                    model.refreshModel(force: true)
                }
            }
            if !data.rows.isEmpty {
                AmNavRow(glyph: CupertinoGlyph.XmarkCircle, label: AureaText.t("bones2d_clear"), tag: "bones.clear", enabled: !locked, danger: true, chevron: false) {
                    clearing = true
                }
            }
        }
    }

    @ViewBuilder private func animateCards(_ layer: Int64, _ data: BoneRows, _ chosen: BoneJoint?, locked: Bool) -> some View {
        if let c = chosen {
            AmCard(data.label(c), id: "bones.pose") {
                if c.root {
                    let look: KeyframeLook = c.rootKeyHere ? .keyHere : c.rootAnimated ? .animated : .none
                    T3DRow(label: AureaText.t("bones2d_pos_x"), value: c.moveX, step: 1, range: -10000...10000, unit: "px", decimals: 1,
                           reset: 0, look: look, rowTag: "bones.root.x",
                           onStart: { rulerSent = false },
                           onValue: { if !locked { edit(layer, op: 3, joint: c.id, $0, c.moveY) } },
                           onEnd: endRuler,
                           onCommit: { if !locked { edit(layer, op: 3, joint: c.id, $0, c.moveY, commit: true) } })
                    T3DRow(label: AureaText.t("bones2d_pos_y"), value: c.moveY, step: 1, range: -10000...10000, unit: "px", decimals: 1,
                           reset: 0, look: look, rowTag: "bones.root.y",
                           onStart: { rulerSent = false },
                           onValue: { if !locked { edit(layer, op: 3, joint: c.id, c.moveX, $0) } },
                           onEnd: endRuler,
                           onCommit: { if !locked { edit(layer, op: 3, joint: c.id, c.moveX, $0, commit: true) } })
                } else {
                    T3DRow(label: AureaText.t("bones2d_rotation"), value: c.angle, step: 0.5, range: -720...720, unit: "°", decimals: 1,
                           reset: 0, look: c.angleKeyHere ? .keyHere : c.angleAnimated ? .animated : .none, rowTag: "bones.angle",
                           onStart: { rulerSent = false },
                           onValue: { if !locked { edit(layer, op: 2, joint: c.id, $0, 0) } },
                           onEnd: endRuler,
                           onCommit: { if !locked { edit(layer, op: 2, joint: c.id, $0, 0, commit: true) } })
                }
                AmNote(text: AureaText.t("bones2d_animate_note"))
            }
        } else {
            AmNote(text: AureaText.t("bones2d_pick_bone"))
        }
    }

    @ViewBuilder private func attachCards(_ layer: Int64, _ data: BoneRows, _ chosen: BoneJoint?) -> some View {
        if let c = chosen {
            let attached = Set(model.engine.rigAttachedLayers(layer, joint: c.id).map(\.int64Value))
            let rows = model.editingLayers
            AmCard(AureaText.t("bones2d_attached"), id: "bones.attached") {
                let mine = rows.filter { attached.contains($0.id) }
                if mine.isEmpty { AmNote(text: AureaText.t("bones2d_attach_none")) }
                ForEach(mine, id: \.id) { l in
                    AmNavRow(glyph: CupertinoGlyph.Link, label: l.name.isEmpty ? "#\(l.id)" : l.name, tag: "bones.attached.\(l.id)",
                             value: AureaText.t("bones2d_release"), enabled: !l.locked, chevron: false) {
                        model.setLayerParentBone(l.id, model: layer, node: -1)
                        rig.revision += 1
                    }
                }
            }
            AmCard(AureaText.t("bones2d_attach_layer"), id: "bones.attach") {
                let blocked = ancestors(of: layer, in: rows)
                ForEach(rows.filter { !blocked.contains($0.id) && !attached.contains($0.id) && $0.kind != 3 && $0.kind != 8 }, id: \.id) { l in
                    AmNavRow(label: l.name.isEmpty ? "#\(l.id)" : l.name, tag: "bones.attach.\(l.id)", enabled: !l.locked) {
                        model.setLayerParentBone(l.id, model: layer, node: c.id, label: data.label(c))
                        rig.revision += 1
                    }
                }
            }
        } else {
            AmNote(text: AureaText.t("bones2d_pick_bone"))
        }
    }

    /// A camada e as que estão acima dela na cadeia de pais (prender nelas faria um ciclo).
    private func ancestors(of layer: Int64, in rows: [LayerItem]) -> Set<Int64> {
        var out = Set<Int64>()
        var cur = rows.first { $0.id == layer }
        var guardCount = 0
        while let c = cur, guardCount < 256 {
            out.insert(c.id)
            guardCount += 1
            cur = c.parentIndex >= 0 && Int(c.parentIndex) < rows.count ? rows[Int(c.parentIndex)] : nil
        }
        return out
    }
}
