import SwiftUI

// =============================================================================
// MATERIAL AVANÇADO do painel 3D (22/12/2026): a biblioteca de materiais
// realistas (Visual) e os cartões Vidro e verniz, Tecido/pele/brilho e Marcas e
// desgaste (Cor). Cada linha é um canal do material no motor (scene3d::MaterialLobe),
// com ◆ e um passo de desfazer por arrasto; o padrão da linha é o valor que não
// muda nada. A regra mora no motor. Par do Android: MaterialLobesPanel.kt.
// =============================================================================

/// A parte escolhida no modelo importado, a mesma nas abas Visual e Cor (−1 = o modelo inteiro).
@MainActor final class ModelPartPick: ObservableObject {
    static let shared = ModelPartPick()
    @Published private var layer: Int64 = 0
    @Published private var part = -1
    func of(_ layer: Int64) -> Int { self.layer == layer ? part : -1 }
    func choose(_ layer: Int64, _ part: Int) { self.layer = layer; self.part = part }
}

/// O seletor "modelo inteiro ou uma parte" (some com um material só).
@MainActor
struct MaterialTargetPicker: View {
    let layerId: Int64
    let shapeKind: Int?
    let materials: [[Float]]
    let target: Int
    let tag: String
    var titleKey = "ui3d_tab_material"
    @EnvironmentObject private var model: AureaModel
    @ObservedObject private var thumbs = MaterialThumbStore.shared

    @ViewBuilder var body: some View {
        if materials.count > 1 { AnyView(picker) }
    }
    private var picker: some View {
        let first = materials[0]
        let whole = MaterialOption(id: -1, label: AureaText.t("shape3d_whole"), image: thumb(Int(first[0])),
                                   fallback: AureaColorSpace.color([first[2], first[3], first[4], 1]), tag: "panel3d.adjust.all")
        let parts = materials.map { values -> MaterialOption in
            let id = Int(values[0])
            let name = shapeKind.map { Shape3DState.partLabel(kind: $0, part: id) } ?? AureaText.t("m3d_material_n", id + 1)
            return MaterialOption(id: id, label: name, image: thumb(id),
                                  fallback: AureaColorSpace.color([values[2], values[3], values[4], 1]), tag: "panel3d.adjust.\(id)")
        }
        return MaterialPickerView(title: AureaText.t(titleKey), options: [whole] + parts, selected: target, tag: tag) { part in
            if shapeKind != nil { Shape3DState.shared.choose(model, part) } else { ModelPartPick.shared.choose(layerId, part) }
        }
    }
    private func thumb(_ id: Int) -> UIImage? {
        let key = "m:\(layerId):\(id)"
        let engine = model.engine, owner = layerId
        thumbs.request(key, revision: model.status.modelRevision) { engine.materialPreview(owner, material: UInt32(id), size: materialThumbSide) }
        return thumbs.image(key)
    }
}

/// VISUAL no fluxo em cartões: "Aplicar em" (com mais de um material) e as bolas prontas, os metais e a biblioteca.
@MainActor
struct ModelLookCards: View {
    let layerId: Int64
    /// A forma 3D (nula = modelo importado ou texto 3D).
    let shapeKind: Int?
    /// O texto 3D já mostra os visuais dele em cima: aqui só os metais e a biblioteca, no texto inteiro.
    var isText = false
    let refresh: () -> Void
    @EnvironmentObject private var model: AureaModel
    @ObservedObject private var pick = ModelPartPick.shared
    @ObservedObject private var shape = Shape3DState.shared
    @Environment(\.aureaMin) private var bare

    private var materials: [[Float]] {
        guard !isText else { return [] }
        let flat = model.engine.materials(forLayer: layerId).map(\.floatValue)
        return stride(from: 0, to: flat.count - flat.count % 8, by: 8).map { Array(flat[$0..<($0 + 8)]) }
    }

    @ViewBuilder var body: some View {
        let parts = materials
        let wanted = isText ? -1 : shapeKind != nil ? shape.part(model) : pick.of(layerId)
        let target = parts.contains(where: { Int($0[0]) == wanted }) ? wanted : -1
        let look = target < 0 ? model.engine.modelMaterialPreset(layerId) : model.engine.modelMaterialPreset(layerId, material: UInt32(target))
        if bare {
            // Sem caixas: tudo numa fileira só (prontos, metais e a biblioteca).
            MinStrip(tag: "panel3d.readyMaterials") {
                ModelLookGallery(layerId: layerId, look: look, presets: Array(0..<(shapeKind == Shape3DState.cloud ? 18 : 38))) { apply($0, target) }
            }
        } else {
        VStack(alignment: .leading, spacing: 0) {
            if parts.count > 1 {
                AmCard(AureaText.t("m3d_apply_to"), id: "panel3d.applyTo") {
                    MaterialTargetPicker(layerId: layerId, shapeKind: shapeKind, materials: parts, target: target, tag: "panel3d.lookTarget")
                }
            }
            if !isText {
                AmCard(AureaText.t("ui3d_ready_materials"), id: "panel3d.readyMaterials") {
                    ModelLookGallery(layerId: layerId, look: look, presets: Array(0..<8), compact: true) { apply($0, target) }
                }
            }
            AmCard(AureaText.t("m3d_metal_finishes"), id: "panel3d.metals") {
                ModelLookGallery(layerId: layerId, look: look, presets: (isText ? [0] : []) + Array(8..<18)) { apply($0, target) }
                    .accessibilityElement(children: .contain).accessibilityIdentifier("panel3d.metalFinishes")
            }
            if shapeKind != Shape3DState.cloud {
                AmCard(AureaText.t("mat_library"), id: "panel3d.libraryCard") {
                    ModelLookGallery(layerId: layerId, look: look, presets: Array(18..<38)) { apply($0, target) }
                        .accessibilityElement(children: .contain).accessibilityIdentifier("panel3d.library")
                }
            }
        }
        }
    }
    private func apply(_ preset: Int, _ target: Int) {
        guard model.selectedLayer?.locked != true else { return }
        model.commitPendingCommands()
        let done = target < 0 ? model.engine.applyModelMaterialPreset(layerId, preset: UInt32(preset))
                              : model.engine.applyModelMaterialPreset(layerId, preset: UInt32(preset), material: UInt32(target))
        if done { refresh() }
    }
}

/// Uma linha: canal, nome, valor na régua = valor do motor × `scale`.
private struct Lobe {
    let param: UInt32
    let label: String
    let tag: String
    var neutral: Float = 0
    var range: ClosedRange<Float> = 0...100
    var scale: Float = 100
    var unit = "%"
    var decimals = 0
    var step: Float = 0.5
    var at: Int { Int(param) - 10 }

    static let count = 20
    static let transmission = Lobe(param: 12, label: "mat_transmission", tag: "transmission")
    static let glass = [
        Lobe(param: 13, label: "mat_ior", tag: "ior", neutral: 1.5, range: 1...2.5, scale: 1, unit: "", decimals: 2, step: 0.01),
        Lobe(param: 22, label: "mat_thickness", tag: "thickness"),
        Lobe(param: 21, label: "mat_dispersion", tag: "dispersion"),
    ]
    static let coat = Lobe(param: 10, label: "mat_coat", tag: "coat")
    static let coatRough = Lobe(param: 11, label: "mat_coat_rough", tag: "coatRough", neutral: 5)
    static let sheen = Lobe(param: 14, label: "mat_sheen", tag: "sheen")
    static let sheenRough = Lobe(param: 15, label: "mat_sheen_rough", tag: "sheenRough", neutral: 50, range: 30...100)
    static let subsurface = Lobe(param: 20, label: "mat_subsurface", tag: "subsurface")
    static let film = Lobe(param: 18, label: "mat_film", tag: "film")
    static let filmNm = Lobe(param: 19, label: "mat_film_nm", tag: "filmNm", neutral: 400, range: 0...1200, scale: 1, unit: "nm", step: 5)
    static let brushed = Lobe(param: 16, label: "mat_brushed", tag: "brushed")
    static let brushedAngle = Lobe(param: 17, label: "mat_brushed_angle", tag: "brushedAngle", range: 0...180, scale: 180, unit: "°", step: 1)
    static let pattern = Lobe(param: 23, label: "mat_pattern", tag: "pattern")
    static let patternScale = Lobe(param: 24, label: "mat_pattern_scale", tag: "patternScale", neutral: 1, range: 0.1...8, scale: 1, unit: "×", decimals: 2, step: 0.03)
    static let marks = [
        Lobe(param: 25, label: "mat_scratches", tag: "scratches"),
        Lobe(param: 26, label: "mat_dust", tag: "dust"),
        Lobe(param: 27, label: "mat_prints", tag: "prints"),
        Lobe(param: 28, label: "mat_wear", tag: "wear"),
    ]
    static let wearScale = Lobe(param: 29, label: "mat_wear_scale", tag: "wearScale", neutral: 1, range: 0.1...8, scale: 1, unit: "×", decimals: 2, step: 0.03)
}

/// Os três cartões. `materialLobes` devolve 20 valores, 20 estados de ◆ (0/1/2) e o desenho em uso.
@MainActor
struct MaterialLobeCards: View {
    let layerId: Int64
    /// −1 = o objeto inteiro (texto e imagem 3D sempre).
    var target = -1
    @EnvironmentObject private var model: AureaModel
    @Environment(\.amParams) private var am
    @State private var values: [Float] = []
    private var engineTarget: UInt32 { target < 0 ? UInt32.max : UInt32(target) }

    var body: some View {
        VStack(alignment: .leading, spacing: 0) {
            if am && values.count > 2 * Lobe.count {
                AmCard(AureaText.t("mat_card_glass"), id: "panel3d.glass", startOpen: false) {
                    row(.transmission)
                    if on(.transmission) { rows(Lobe.glass) }
                    row(.coat)
                    if on(.coat) { row(.coatRough) }
                }
                AmCard(AureaText.t("mat_card_surface"), id: "panel3d.surface", startOpen: false) {
                    row(.subsurface)
                    row(.sheen)
                    if on(.sheen) { row(.sheenRough) }
                    row(.film)
                    if on(.film) { row(.filmNm) }
                    row(.brushed)
                    if on(.brushed) { row(.brushedAngle) }
                }
                AmCard(AureaText.t("mat_card_wear"), id: "panel3d.wear", startOpen: false) {
                    if values[2 * Lobe.count] > 0.5 {
                        row(.pattern)
                        if on(.pattern) { row(.patternScale) }
                    }
                    rows(Lobe.marks)
                    if Lobe.marks.contains(where: { on($0) }) { row(.wearScale) }
                }
            }
        }
        .onAppear(perform: load)
        .onChange(of: model.curveRevision) { _ in load() }
        .onChange(of: model.localPlayhead) { _ in load() }
        .onChange(of: layerId) { _ in load() }
        .onChange(of: target) { _ in load() }
    }

    private func load() { values = am ? model.engine.materialLobes(layerId, material: engineTarget).map(\.floatValue) : [] }
    private func look(_ l: Lobe) -> KeyframeLook {
        let state = values[Lobe.count + l.at]
        return state >= 1.5 ? .keyHere : state >= 0.5 ? .animated : .none
    }
    /// As linhas que dependem de outra só aparecem com ela ligada (ou animada).
    private func on(_ l: Lobe) -> Bool { values[l.at] > 0 || look(l) != .none }
    private func rows(_ list: [Lobe]) -> some View { ForEach(list, id: \.param) { row($0) } }
    private func row(_ l: Lobe) -> some View {
        let id = "panel3d.mat.\(l.tag)"
        let keys = Model3DKeyTarget.shared
        let state = look(l)
        let toggle = {
            guard model.selectedLayer?.locked != true else { return }
            model.commitPendingCommands()
            if model.engine.toggleMaterialKeys(layerId, material: engineTarget, paramMask: 1 << l.param) { model.refreshModel(force: true); load() }
        }
        DispatchQueue.main.async { keys.sync(id, look: state, toggle: toggle) }
        return NativePanelRuler(label: AureaText.t(l.label), value: values[l.at] * l.scale, step: l.step, range: l.range, unit: l.unit,
                                decimals: l.decimals, reset: l.neutral, keypad: true, look: state, toggleKey: toggle,
                                selected: keys.tag == id, onSelect: { keys.claim(id, look: state, toggle: toggle) }, identifier: id) { shown in
            keys.claim(id, look: state, toggle: toggle)
            guard shown.isFinite, model.selectedLayer?.locked != true else { return }
            _ = model.engine.setMaterial(forLayer: layerId, index: engineTarget, param: l.param, value: shown / l.scale)
            model.refreshModel(force: true)
            load()
        }
    }
}
