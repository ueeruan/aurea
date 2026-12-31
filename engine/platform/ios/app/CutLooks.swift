// =============================================================================
//  Aurea / platform / ios / app / CutLooks.swift
//
//  AUREACUT · efeitos, filtros, ajustes e transições (par do cut/CutLooks.kt).
//  Sem clipe escolhido, o efeito e o filtro viram uma faixa própria sobre o
//  vídeo, com começo e fim.
// =============================================================================
import ImageIO
import SwiftUI
import UIKit

private let cutGridColumns: [GridItem] = [GridItem(.adaptive(minimum: 78), spacing: 8)]
private let cutGradeType: UInt32 = fxEffectTypeId("aurea.color.grade")
private let cutSoundNames: [String] = [
    "voice_changer", "gate", "leveler", "room_reverb", "delay", "parametric_eq", "bass_treble", "distortion",
    "flange_chorus", "high_low_pass", "stereo_mixer", "modulator", "tone", "backwards",
]
private let cutSoundTypes: Set<UInt32> = Set(cutSoundNames.map { fxEffectTypeId("aurea.audio." + $0) })

/// Apaga a faixa criada pelo painel.
@MainActor func cutRemoveLayer(_ model: AureaModel, _ id: Int64) {
    model.pause()
    model.engine.deleteLayers([NSNumber(value: id)])
    model.clearSelection()
    model.refreshModel(force: true)
}

@MainActor private func cutRemoveEffect(_ model: AureaModel, _ effect: UInt32) {
    guard let layer = model.primarySelection else { return }
    model.mutate { $0.removeEffect(effect, fromLayer: layer) }
    model.refreshModel(force: true)
}

/// Uma camada de ajuste nova no cabeçote, já escolhida; `fill` corre dentro do mesmo passo de desfazer.
@MainActor private func cutNewBand(_ model: AureaModel, _ name: String, _ fill: (Int64) -> Void = { _ in }) -> Int64 {
    let made: Int64 = model.cutCreate {
        let layer: Int64 = model.cutAddAdjustment(name: name)
        if layer >= 0 { fill(layer) }
        return layer
    }
    if made >= 0 && model.primarySelection != made { model.select(layerId: made, openOptions: false) }
    return made
}

// --- Catálogo de efeitos -------------------------------------------------------------------

private let cutPopularTab = "*"

/// O que mais se usa em vídeo curto, do mais pedido para o menos.
private let cutPopularEffects: [UInt32] = [
    "light.glow", "distort.shake", "color.rgb_split", "blur.gaussian", "blur.zoom", "glitch.video_glitch", "stylize.strobe_light",
    "light.light_leak", "glitch.vhs", "light.rays", "color.chromatic_aberration", "stylize.vignette", "stylize.grain", "stylize.motion_tile",
    "distort.mirror", "blur.radial", "light.lens_flare", "stylize.film_damage", "time.echo", "blur.lens", "stylize.mosaic",
    "distort.wave_warp", "light.starglow", "stylize.halftone", "blur.directional", "blur.sharpen", "light.deep_glow", "glitch.datamosh",
    "stylize.pixel_sort", "motion.spin",
].map { (key: String) -> UInt32 in fxEffectTypeId("aurea." + key) }

@MainActor struct CutEffectsPanel: View {
    @EnvironmentObject private var model: AureaModel
    @EnvironmentObject private var state: CutState
    let clip: Bool
    let sound: Bool
    let done: () -> Void
    /// "" = todos; em som não há populares.
    @State private var category: String
    @State private var query = ""
    @State private var popular: [EffectCatalogItem] = []
    /// O catálogo deste painel, já na ordem; refeito só quando a camada muda de tipo.
    @State private var arranged: [EffectCatalogItem] = []
    @State private var categories: [String] = []
    @State private var haystack: [UInt32: String] = [:]

    init(clip: Bool, sound: Bool, done: @escaping () -> Void) {
        self.clip = clip
        self.sound = sound
        self.done = done
        _category = State(initialValue: sound ? "" : cutPopularTab)
    }

    private var kind: UInt32 { clip ? (model.selectedLayer?.effectCatalogKind ?? 0) : 7 }
    private var wanted: String { fxNormalizeSearch(query.trimmingCharacters(in: .whitespaces)) }

    private var shown: [EffectCatalogItem] {
        let text: String = wanted
        if !text.isEmpty { return arranged.filter { haystack[$0.typeId]?.contains(text) == true } }
        if category == cutPopularTab { return popular }
        return category.isEmpty ? arranged : arranged.filter { $0.category == category }
    }

    var body: some View {
        let rows: [EffectCatalogItem] = shown
        CutPanelFrame(title: AureaText.t(sound ? "ac_tool_sound_effects" : "ac_tool_effects"), tag: "effects", onDone: done) {
            if clip { CutAppliedEffects(sound: sound) }
            if !sound { CutSearch(text: $query, hint: AureaText.t("ac_search_effects"), tag: "cut.effects.search") }
            if wanted.isEmpty && categories.count > 1 { tabs }
            if rows.isEmpty { CutEmpty(AureaText.t("ac_nothing_found")) }
            ScrollView {
                LazyVGrid(columns: cutGridColumns, spacing: 4) {
                    ForEach(rows) { entry in tile(entry) }
                }
                .padding(12)
            }
            .accessibilityIdentifier("cut.effects.grid")
        }
        .onAppear { arrange() }
        .onChange(of: kind) { _ in arrange() }
        .onChange(of: model.effectCatalog.count) { _ in arrange() }
        .onChange(of: query) { _ in index() }
    }

    private var tabs: some View {
        let first: [String] = sound ? [""] : [cutPopularTab, ""]
        let keys: [String] = first + categories
        let labels: [String] = keys.map { key in
            if key == cutPopularTab { return AureaText.t("ac_popular") }
            return key.isEmpty ? AureaText.t("ac_all") : fxEffectCategoryLabel(key)
        }
        return CutTabs(labels: labels, selected: keys.firstIndex(of: category) ?? 0, tag: "cut.effects.category") { category = keys[$0] }
    }

    private func arrange() {
        let target: UInt32 = kind
        let entries: [EffectCatalogItem] = model.effectCatalog.filter { entry in
            guard entry.typeId != cutGradeType, cutSoundTypes.contains(entry.typeId) == sound else { return false }
            return sound || entry.supportsLayer(target, textModel: nil, shapeModel: nil)
        }
        categories = fxEffectCategories(entries)
        arranged = fxArrangeCatalog(entries, categories)
        popular = cutPopularEffects.compactMap { id in entries.first { $0.typeId == id } }
        haystack = [:]
        index()
    }

    /// O texto de busca de cada efeito, montado na primeira busca.
    private func index() {
        guard haystack.isEmpty, !query.isEmpty else { return }
        var next: [UInt32: String] = [:]
        for entry in arranged { next[entry.typeId] = fxEffectSearchText(entry.typeId, entry.name, entry.category) }
        haystack = next
    }

    private func tile(_ entry: EffectCatalogItem) -> some View {
        let name: String = fxEffectDisplayName(entry.typeId, entry.name)
        let locked: Bool = HyperEffectGate.locked(typeId: entry.typeId)
        return CutTile(label: name, on: false, tag: "cut.effect.\(entry.typeId)", badge: locked ? "PRO" : nil,
                       action: { add(entry.typeId, name, locked) }) {
            if sound { CutGlyph(icon: .voice, color: AureaColors.text, size: 26) }
            else { CutEffectPicture(typeId: entry.typeId, store: model.effectPreviews) }
        }
    }

    private func add(_ type: UInt32, _ name: String, _ locked: Bool) {
        model.pause()
        if locked { model.toast = AureaText.t("hyper_effect_locked"); return }
        if clip {
            guard let layer = model.primarySelection else { return }
            model.addCatalogEffect(type, layers: [layer])
        } else {
            _ = cutNewBand(model, name) { model.addCatalogEffect(type, layers: [$0]) }
        }
        guard let added = model.effects.last(where: { $0.typeId == type }) else { return }
        state.push(.effectControls(effectId: Int(added.effectId)))
    }
}

/// A miniatura do efeito: só a metade "com efeito" da prévia do motor.
private struct CutEffectPicture: View {
    let typeId: UInt32
    let store: EffectPreviewStore
    @State private var image: UIImage?

    init(typeId: UInt32, store: EffectPreviewStore) {
        self.typeId = typeId
        self.store = store
    }

    var body: some View {
        ZStack {
            if let image {
                Image(uiImage: image).resizable().scaledToFill()
            } else {
                CutGlyph(icon: .effects, color: AureaColors.subtle, size: 22)
            }
        }
        .task(id: typeId) {
            let shape = CGSize(width: 4, height: 3)
            if let ready = store.cachedImage(for: typeId) { image = fxAfterOnly(ready, size: shape); return }
            // Quem só passou na rolagem não chega a pedir desenho.
            try? await Task.sleep(nanoseconds: 200_000_000)
            guard !Task.isCancelled else { return }
            let made: UIImage? = await store.image(for: typeId)
            if !Task.isCancelled { image = fxAfterOnly(made, size: shape) }
        }
    }
}

/// O que o clipe já tem: tocar abre os controles; o olho liga e desliga.
@MainActor private struct CutAppliedEffects: View {
    @EnvironmentObject private var model: AureaModel
    @EnvironmentObject private var state: CutState
    let sound: Bool

    init(sound: Bool) { self.sound = sound }

    var body: some View {
        let list: [EffectItem] = model.effects.filter { $0.typeId != cutGradeType && cutSoundTypes.contains($0.typeId) == sound }
        if !list.isEmpty {
            ScrollView(.horizontal, showsIndicators: false) {
                HStack(spacing: 8) {
                    ForEach(list) { effect in row(effect) }
                }
                .padding(.horizontal, 14).padding(.vertical, 4)
            }
        }
    }

    private func row(_ effect: EffectItem) -> some View {
        HStack(spacing: 0) {
            CutIconButton(icon: effect.enabled ? .eye : .eyeOff, label: AureaText.t(effect.enabled ? "ac_tool_hide" : "ac_tool_show"),
                          tag: "cut.applied.eye.\(effect.effectId)", size: 38, glyph: 17) {
                guard let layer = model.primarySelection else { return }
                let on: Bool = !effect.enabled
                model.mutate { $0.setEffect(effect.effectId, forLayer: layer, enabled: on) }
                model.refreshModel(force: true)
            }
            CutHeadAction(label: fxEffectDisplayName(effect.typeId, effect.name), tag: "cut.applied.\(effect.effectId)") {
                state.push(.effectControls(effectId: Int(effect.effectId)))
            }
        }
        .background(AureaColors.accentDim, in: RoundedRectangle(cornerRadius: 10))
    }
}

// --- Os controles de qualquer efeito -------------------------------------------------------------

@MainActor struct CutEffectControls: View {
    @EnvironmentObject private var model: AureaModel
    @EnvironmentObject private var state: CutState
    let effect: UInt32
    let title: String?
    /// Marca de desfazer de logo depois de criado: sair sem mexer tira o efeito (-1 = fica).
    let idle: Int64
    let done: () -> Void
    @State private var chosen = -1

    init(effect: UInt32, title: String?, idle: Int64, done: @escaping () -> Void) {
        self.effect = effect
        self.title = title
        self.idle = idle
        self.done = done
    }

    private struct Row: Identifiable {
        let param: EffectParamItem
        /// Título da seção que começa nesta linha.
        let header: String?
        var id: UInt32 { param.index }
    }

    private var item: EffectItem? { model.effects.first { $0.effectId == effect } }
    private var rows: [Row] {
        guard model.selectedEffectId == effect else { return [] }
        var section = ""
        var out: [Row] = []
        for param in model.effectParams where param.flags & 16 == 0 {
            var header: String?
            if param.sectionId != section {
                section = param.sectionId
                if !param.sectionLabel.isEmpty { header = param.sectionLabel }
            }
            out.append(Row(param: param, header: header))
        }
        return out
    }

    var body: some View {
        content
            .onAppear { load() }
            .onDisappear { if idle > 0 && item != nil && model.cutMark() == idle { model.undo() } }
            .task(id: item == nil) {
                // Desfazer pode tirar o efeito com o painel aberto.
                guard item == nil else { return }
                try? await Task.sleep(nanoseconds: 250_000_000)
                if !Task.isCancelled && item == nil { state.close() }
            }
    }

    private func load() {
        guard let layer = model.primarySelection else { return }
        model.loadParams(layerId: layer, effectId: effect)
    }

    @ViewBuilder private var content: some View {
        if let item {
            CutPanelFrame(title: title ?? fxEffectDisplayName(item.typeId, item.name), tag: "effect", onDone: done, leading: {
                CutHeadAction(label: AureaText.t("ac_remove"), tag: "cut.effect.remove", action: remove)
            }, content: {
                CutPanelBody { controls(item) }
            })
        } else {
            CutPanelFrame(title: "", tag: "effect", onDone: done) { Color.clear }
        }
    }

    @ViewBuilder private func controls(_ item: EffectItem) -> some View {
        let list: [Row] = rows
        presets(item)
        if list.isEmpty { CutNote(AureaText.t("ac_effect_no_controls")) }
        ForEach(list) { row in
            VStack(alignment: .leading, spacing: 0) {
                if let header = row.header { CutSection(header) }
                CutParam(effect: effect, typeId: item.typeId, param: row.param)
            }
        }
    }

    @ViewBuilder private func presets(_ item: EffectItem) -> some View {
        let names: [String] = presetNames(item.typeId)
        if !names.isEmpty {
            CutChips(labels: names, selected: chosen, tag: "cut.effect.preset") { i in
                guard let layer = model.primarySelection else { return }
                chosen = i
                if model.engine.applyEffectPreset(UInt32(i), effect: effect, forLayer: layer) { model.refreshModel(force: true) }
            }
        }
    }

    /// Pares [id, nome] do motor, no idioma do app.
    private func presetNames(_ type: UInt32) -> [String] {
        let pairs: [String] = model.engine.effectPresets(type)
        let catalog: Bool = type == fxColorStudioLookType || type == fxEffectTypeId("aurea.3d.explode")
        return stride(from: 0, to: pairs.count - 1, by: 2).map { (i: Int) -> String in
            catalog ? fxPresetName(type, pairs[i], pairs[i + 1]) : fxPresetLabel(pairs[i], pairs[i + 1])
        }
    }

    private func remove() {
        // A faixa que só existe por causa deste efeito sai junto com ele.
        let row: LayerItem? = model.selectedLayer
        let band: Bool = row?.adjustment == true || row?.kind == 7
        if band, model.effects.count == 1, let layer = model.primarySelection {
            cutRemoveLayer(model, layer)
            state.closeAll()
        } else {
            cutRemoveEffect(model, effect)
            state.close()
        }
    }
}

/// Um parâmetro de efeito qualquer; `param` vem do efeito carregado em `model.effectParams`.
@MainActor struct CutParam: View {
    @EnvironmentObject private var model: AureaModel
    let effect: UInt32
    let typeId: UInt32
    let param: EffectParamItem
    let name: String?

    init(effect: UInt32, typeId: UInt32, param: EffectParamItem, name: String? = nil) {
        self.effect = effect
        self.typeId = typeId
        self.param = param
        self.name = name
    }

    private var type: Int { Int(param.type) }
    private var tag: String { "cut.param.\(param.index)" }
    private var canKey: Bool { param.flags & 1 != 0 && fxComponentCount(type) > 0 }
    private var display: FxParamDisplay {
        let slot = FxParamSlot(index: Int(param.index), type: type, min: param.minValue, max: param.maxValue,
                               label: param.label, unit: param.unit, enumLabels: param.enumLabels)
        return fxParamDisplay(typeId, slot, step: param.step, rowFlags: param.rowFlags)
    }

    var body: some View {
        let shown: FxParamDisplay = display
        let label: String = name ?? shown.label
        switch type {
        case fxParamFloat, fxParamInt, fxParamAngle:
            slider(shown, label, 0)
        case fxParamPoint2D:
            slider(shown, label + " X", 0)
            slider(shown, label + " Y", 1)
        case fxParamPoint3D:
            slider(shown, label + " X", 0)
            slider(shown, label + " Y", 1)
            slider(shown, label + " Z", 2)
        case fxParamBool:
            CutSwitchRow(label: label, on: param.scalar > 0.5, tag: tag, enabled: param.enabled) { write(0, $0 ? 1 : 0) }
        case fxParamEnum:
            CutSection(label)
            CutChips(labels: options, selected: Int(param.scalar.rounded()), tag: tag, onSelect: pick)
        case fxParamColor:
            CutColorRow(label: label, color: AureaColorSpace.engineToDisplay(param.value), tag: tag, onChange: setColor)
        default:
            EmptyView()
        }
    }

    private var options: [String] {
        if !param.enumLabels.isEmpty { return param.enumLabels }
        let span: Float = param.maxValue - param.minValue
        guard span.isFinite else { return ["1"] }
        let last: Int = Int(span.clamped(to: 0...255).rounded())
        return (0...last).map { String($0 + 1) }
    }

    private func slider(_ shown: FxParamDisplay, _ label: String, _ component: Int) -> some View {
        let a: Float = shown.toDisplay(param.minValue), b: Float = shown.toDisplay(param.maxValue)
        let low: Float = min(a, b)
        let high: Float = a == b ? low + 1 : max(a, b)
        let ha: Float = shown.toDisplay(param.hardMin), hb: Float = shown.toDisplay(param.hardMax)
        let typed: ClosedRange<Float> = min(ha, hb)...max(ha, hb)
        let value: Float = param.value.indices.contains(component) ? param.value[component] : 0
        let reset: Float = param.defaultValue.indices.contains(component) ? param.defaultValue[component] : 0
        let origin: Float = shown.toDisplay(param.origin).clamped(to: low...high)
        let keyed: Bool = canKey && component == 0
        let onKey: (() -> Void)? = keyed ? { toggleKey() } : nil
        let pattern: String = "%.\(max(0, shown.decimals))f"
        let whole: Bool = type == fxParamInt
        return CutSlider(label: label, value: shown.toDisplay(value), range: low...high, tag: "\(tag).\(component)",
                         origin: origin, reset: shown.toDisplay(reset), enabled: param.enabled, typed: typed,
                         format: { String(format: pattern, $0) + shown.suffix },
                         key: keyed ? keyHere : nil, onKey: onKey,
                         onStart: { model.beginGesture("efeito") }, onEnd: { model.endGesture() },
                         onChange: { v in
                             let next: Float = shown.toEngine(v)
                             write(component, whole ? next.rounded() : next)
                         })
    }

    // --- Keyframe -------------------------------------------------------------------

    private var keys: [KeyframeItem] {
        guard let layer = model.primarySelection else { return [] }
        let at: Int32 = model.localPlayhead
        let all: [KeyframeItem] = model.keysForLayer(layer) ?? []
        return all.filter { key in
            guard key.property == 31, key.effectIndex == effect, key.time == at else { return false }
            return key.paramIndex / 4 == param.index
        }
    }
    private var keyHere: Bool { param.animated && !keys.isEmpty }

    private func toggleKey() {
        guard let layer = model.primarySelection, model.selectedLayer?.locked != true else { return }
        let here: [KeyframeItem] = keys
        let at: Int32 = model.localPlayhead
        model.beginGesture("keyframe de efeito")
        if here.isEmpty {
            for component in 0..<fxComponentCount(type) {
                let value: Float = param.value.indices.contains(component) ? param.value[component] : 0
                model.engine.keyParameter(layer, property: 31, effect: effect, param: param.index * 4 + UInt32(component), time: at, value: value)
            }
        } else {
            for key in here {
                model.engine.deleteKeyframe(forLayer: layer, property: 31, effectIndex: key.effectIndex, paramIndex: key.paramIndex, time: key.time)
            }
        }
        model.endGesture()
    }

    // --- Escrita ----------------------------------------------------------------------

    /// O valor mais novo: o da linha pode ser de antes do passo anterior do arrasto.
    private var live: EffectParamItem {
        guard model.selectedEffectId == effect else { return param }
        return model.effectParams.first { $0.index == param.index } ?? param
    }

    private func pick(_ option: Int) {
        if HyperEffectGate.optionLocked(typeId: typeId, param: param.index, value: Float(option)) {
            model.toast = AureaText.t("hyper_option_locked")
            model.hyperOptionSubscriptionOnly = false
            model.hyperOptionPrompt = true
            return
        }
        write(0, Float(option))
    }

    private func write(_ component: Int, _ value: Float) {
        guard value.isFinite, let layer = model.primarySelection, model.selectedLayer?.locked != true else { return }
        let now: EffectParamItem = live
        if now.animated {
            model.engine.keyParameter(layer, property: 31, effect: effect, param: param.index * 4 + UInt32(component),
                                      time: model.localPlayhead, value: value)
        } else if fxComponentCount(type) > 1 {
            var v: [Float] = Array((now.value + [0, 0, 0, 1]).prefix(4))
            v[component] = value
            model.engine.setEffectColor(effect, forLayer: layer, paramIndex: param.index, r: v[0], g: v[1], b: v[2], a: v[3])
        } else {
            model.engine.setEffect(effect, forLayer: layer, paramIndex: param.index, value: value)
        }
        model.commitPendingCommands()
        model.refreshModel(force: true)
    }

    /// A cor inteira num comando só; o alfa do efeito não muda. A paleta fala sRGB, o motor linear.
    private func setColor(_ rgba: [Float]) {
        guard rgba.count >= 3, let layer = model.primarySelection, model.selectedLayer?.locked != true else { return }
        let now: EffectParamItem = live
        let alpha: Float = now.value.count > 3 ? now.value[3] : 1
        let v: [Float] = AureaColorSpace.displayToEngine(rgba[0], rgba[1], rgba[2], alpha)
        if now.animated {
            let at: Int32 = model.localPlayhead
            for component in 0..<4 {
                model.engine.keyParameter(layer, property: 31, effect: effect, param: param.index * 4 + UInt32(component), time: at, value: v[component])
            }
        } else {
            model.engine.setEffectColor(effect, forLayer: layer, paramIndex: param.index, r: v[0], g: v[1], b: v[2], a: v[3])
        }
        model.commitPendingCommands()
        model.refreshModel(force: true)
    }
}

// --- Filtros --------------------------------------------------------------------------------

private let cutLookNames: [String] = ["look_cinema", "look_warm", "look_cool", "look_vintage", "look_mono", "look_noir", "look_vivid",
                                      "look_faded", "look_sunset", "look_teal", "look_film", "look_anime", "look_matte"]
/// Papéis da Correção de cor (o número mora no parâmetro escondido 77).
enum CutGradeRole {
    static let filter = 1, adjust = 2
    static let param = 77
}

/// O efeito de cor deste papel na camada escolhida, sem criar nada (a barra acende Filtros e Ajustar por aqui).
@MainActor func gradeOf(_ model: AureaModel, role: Int) -> UInt32? {
    guard let layer = model.primarySelection else { return nil }
    for item in model.effects where item.typeId == cutGradeType {
        for row in model.engine.effectParams(forLayer: layer, effectId: item.effectId) {
            guard (row["index"] as? NSNumber)?.intValue == CutGradeRole.param else { continue }
            let value: Float = (row["value"] as? [NSNumber])?.first?.floatValue ?? 0
            if Int(value.rounded()) == role { return item.effectId }
        }
    }
    return nil
}

/// O efeito em uso num painel de cor: segue a seleção e o desfazer.
@MainActor private func cutFollowGrade(_ model: AureaModel, role: Int, active: Bool, current: UInt32?) -> UInt32? {
    guard active, let layer = model.primarySelection else { return nil }
    var found: UInt32?
    if let current, model.effects.contains(where: { $0.effectId == current }) { found = current }
    if found == nil { found = gradeOf(model, role: role) }
    if let found { model.loadParams(layerId: layer, effectId: found) }
    return found
}

@MainActor struct CutFiltersPanel: View {
    @EnvironmentObject private var model: AureaModel
    let clip: Bool
    let done: () -> Void
    /// Sem clipe: a primeira escolha cria a faixa do filtro, e as seguintes trocam o filtro dela.
    @State private var made: Int64 = -1
    @State private var effect: UInt32?
    @State private var pictures: [UIImage] = []

    init(clip: Bool, done: @escaping () -> Void) {
        self.clip = clip
        self.done = done
    }

    private var active: Bool { clip || (made >= 0 && model.primarySelection == made) }
    private var look: Int {
        guard let effect, model.selectedEffectId == effect, let value = model.gradeParam(GradeParam.look)?.scalar else { return -1 }
        return Int(value.rounded())
    }
    private var pictureKey: Int64 { model.status.playing != 0 ? -1 : Int64(model.status.playhead) / 30 }

    var body: some View {
        let chosen: Int = look
        CutPanelFrame(title: AureaText.t("ac_tool_filters"), tag: "filters", onDone: done, leading: {
            if chosen >= 0 { CutHeadAction(label: AureaText.t("ac_remove"), tag: "cut.filters.remove", action: remove) }
        }, content: {
            if chosen >= 0, let effect, let mix = model.gradeParam(GradeParam.mix) {
                CutParam(effect: effect, typeId: cutGradeType, param: mix, name: AureaText.t("grade_intensity")).padding(.horizontal, 16)
            }
            grid(chosen)
        })
        .onAppear { follow() }
        .onChange(of: model.primarySelection) { _ in effect = nil; follow() }
        .onChange(of: model.effects) { _ in follow() }
        .task(id: pictureKey) { await loadPictures() }
    }

    private func grid(_ chosen: Int) -> some View {
        ScrollView {
            LazyVGrid(columns: cutGridColumns, spacing: 4) {
                ForEach(-1..<cutLookNames.count, id: \.self) { i in tile(i, chosen == i) }
            }
            .padding(12)
        }
        .accessibilityIdentifier("cut.filters.grid")
    }

    private func follow() { effect = cutFollowGrade(model, role: CutGradeRole.filter, active: active, current: effect) }

    private func tile(_ i: Int, _ on: Bool) -> some View {
        CutTile(label: AureaText.t(i < 0 ? "ac_none" : cutLookNames[i]), on: on, tag: "cut.filter.\(i)", action: { choose(i) }) {
            if i < 0 {
                CutGlyph(icon: .close, color: AureaColors.muted, size: 22)
            } else if pictures.indices.contains(i + 1) {
                Image(uiImage: pictures[i + 1]).resizable().scaledToFill()
            } else {
                CutGlyph(icon: .filter, color: AureaColors.subtle, size: 22)
            }
        }
    }

    private func choose(_ i: Int) {
        model.pause()
        let mark: Int64 = model.cutMark()
        if i >= 0 {
            let name: String = AureaText.t(cutLookNames[i])
            if !active {
                made = cutNewBand(model, name)
                effect = nil
            } else if !clip {
                let layer: Int64 = made
                model.mutate { $0.setLayer(layer, name: name) }
            }
        }
        let target: UInt32? = effect ?? (i >= 0 ? model.colorGrade(role: UInt32(CutGradeRole.filter)) : nil)
        effect = target
        if let target { model.applyColorLook(Int32(i), effect: target) }
        model.cutMerge(mark)
    }

    private func remove() {
        if !clip && made >= 0 {
            cutRemoveLayer(model, made)
            made = -1
            effect = nil
        } else if let effect {
            cutRemoveEffect(model, effect)
        }
    }

    /// O quadro do cabeçote com cada filtro, só com o play parado: a captura prende a GPU.
    private func loadPictures() async {
        guard pictureKey >= 0 else { return }
        try? await Task.sleep(nanoseconds: 120_000_000)
        guard !Task.isCancelled else { return }
        let engine: AureaEngine = model.engine
        let next: [UIImage]? = await withCheckedContinuation { (continuation: CheckedContinuation<[UIImage]?, Never>) in
            DispatchQueue.global(qos: .userInitiated).async {
                var dict: [String: Any]?
                for attempt in 0..<6 {
                    dict = engine.colorLookThumbnails(120)
                    if dict != nil { break }
                    Thread.sleep(forTimeInterval: 0.16 * Double(attempt + 1))
                }
                continuation.resume(returning: AureaModel.lookImages(from: dict))
            }
        }
        if let next, !Task.isCancelled { pictures = next }
    }
}

// --- Ajustes de cor ----------------------------------------------------------------------------

private struct CutAdjustment: Identifiable {
    let id: UInt32
    let name: String
}
private let cutAdjustments: [CutAdjustment] = [
    CutAdjustment(id: GradeParam.brightness, name: "grade_brightness"), CutAdjustment(id: GradeParam.contrast, name: "grade_contrast"),
    CutAdjustment(id: GradeParam.saturation, name: "grade_saturation"), CutAdjustment(id: GradeParam.exposure, name: "grade_exposure"),
    CutAdjustment(id: GradeParam.temperature, name: "grade_temperature"), CutAdjustment(id: GradeParam.tint, name: "grade_tint"),
    CutAdjustment(id: GradeParam.highlights, name: "grade_highlights"), CutAdjustment(id: GradeParam.shadows, name: "grade_shadows"),
    CutAdjustment(id: GradeParam.whites, name: "grade_whites"), CutAdjustment(id: GradeParam.blacks, name: "grade_blacks"),
    CutAdjustment(id: GradeParam.vibrance, name: "grade_vibrance"), CutAdjustment(id: GradeParam.fade, name: "grade_fade"),
    CutAdjustment(id: GradeParam.sharpen, name: "grade_sharpen"), CutAdjustment(id: GradeParam.vignette, name: "grade_vignette"),
    CutAdjustment(id: GradeParam.grain, name: "grade_grain"),
]

@MainActor struct CutAdjustPanel: View {
    @EnvironmentObject private var model: AureaModel
    let clip: Bool
    let done: () -> Void
    @State private var made: Int64 = -1
    @State private var effect: UInt32?
    /// Marca do desfazer logo depois de criar o ajuste; -1 = nada criado aqui.
    @State private var fresh: Int64 = -1

    init(clip: Bool, done: @escaping () -> Void) {
        self.clip = clip
        self.done = done
    }

    private var active: Bool { clip || (made >= 0 && model.primarySelection == made) }

    var body: some View {
        CutPanelFrame(title: AureaText.t("ac_tool_adjust"), tag: "adjust", onDone: done, leading: {
            if let effect {
                CutHeadAction(label: AureaText.t("ac_reset"), tag: "cut.adjust.reset") { model.resetColorGrade(effect: effect) }
            }
        }, content: {
            if let effect, model.selectedEffectId == effect {
                CutPanelBody {
                    if !clip { CutNote(AureaText.t("ac_adjust_hint")) }
                    ForEach(cutAdjustments) { item in
                        if let param = model.gradeParam(item.id) {
                            CutParam(effect: effect, typeId: cutGradeType, param: param, name: AureaText.t(item.name))
                        }
                    }
                }
            }
        })
        .onAppear { enter() }
        .onDisappear { leave() }
        .onChange(of: model.primarySelection) { _ in
            effect = nil
            if clip { leave(); enter() } else { follow() }
        }
        .onChange(of: model.effects) { _ in follow() }
    }

    private func follow() { effect = cutFollowGrade(model, role: CutGradeRole.adjust, active: active, current: effect) }

    /// As réguas já abrem prontas: o ajuste nasce aqui se ainda não houver.
    private func enter() {
        let missing: Bool = clip ? gradeOf(model, role: CutGradeRole.adjust) == nil : !active
        guard missing else { follow(); return }
        if clip && model.primarySelection == nil { return }
        model.pause()
        let mark: Int64 = model.cutMark()
        if !clip { made = cutNewBand(model, AureaText.t("ac_tool_adjust")) }
        effect = model.colorGrade(role: UInt32(CutGradeRole.adjust))
        model.cutMerge(mark)
        fresh = model.cutMark()
    }

    /// Quem sai sem mexer em nada não deixa rastro.
    private func leave() {
        let mark: Int64 = fresh
        fresh = -1
        if mark > 0 && model.cutMark() == mark { model.undo() }
    }
}

// --- Transições ------------------------------------------------------------------------------

private struct CutTransitionItem: Decodable, Identifiable, Sendable {
    let id: UInt32
    let category: String
    let name: String
    let namePt: String?
    let duration: Double?

    static let none = CutTransitionItem(id: 0, category: "", name: "", namePt: nil, duration: nil)

    var seconds: Double {
        guard let duration, duration.isFinite, duration > 0 else { return 0.5 }
        return duration
    }
    func label(_ portuguese: Bool) -> String { portuguese ? (namePt ?? name) : name }

    static func load() -> [CutTransitionItem] {
        guard let url = Bundle.main.url(forResource: "transition_catalog", withExtension: "json"),
              let data = try? Data(contentsOf: url) else { return [] }
        return (try? JSONDecoder().decode([CutTransitionItem].self, from: data)) ?? []
    }
}

/// As transições simples do motor (tipos 1 a 5), que mexem na ponta dos próprios clipes.
private let cutBasicTransitions: [(id: UInt32, name: String)] = [
    (1, "ac_transition_fade"), (4, "ae_transition_zoom"), (3, "ae_transition_slide_left"), (2, "ae_transition_slide_up"),
    (5, "ae_transition_spin"),
]

private let cutTransitionTabs: [(category: String, name: String)] = [
    ("basic", "ac_transition_basic"), ("", "ac_all"), ("camera", "ac_transition_camera"), ("pan", "ac_transition_pan"), ("glitch", "ac_transition_glitch"),
]

@MainActor struct CutTransitionPanel: View {
    @EnvironmentObject private var model: AureaModel
    let board: CutBoard
    let outgoing: Int64
    let incoming: Int64
    let done: () -> Void
    @State private var all: [CutTransitionItem] = []
    @State private var tab = 0
    @State private var query = ""
    /// O que a emenda tem agora, relido a cada mudança do projeto.
    @State private var current: UInt32 = 0
    @State private var frames: UInt32 = 0
    /// A prévia toca só a emenda: o quadro em que ela para e o instante a partir do qual vale olhar.
    @State private var until: Int64 = -1
    @State private var watching = Date.distantPast

    init(board: CutBoard, outgoing: Int64, incoming: Int64, done: @escaping () -> Void) {
        self.board = board
        self.outgoing = outgoing
        self.incoming = incoming
        self.done = done
    }

    private var portuguese: Bool { AureaText.language.resolved == .pt }
    private var seam: CutSeam? { board.seams.first { $0.incoming == incoming && $0.outgoing == outgoing } }
    private var fps: Double { Double(CutDetail.fps(model)) }
    /// Segundos de cada lado da emenda.
    private var seconds: Double { Double(frames) / fps }
    private var longest: Double {
        guard let a = board.find(outgoing), let b = board.find(incoming) else { return 1 }
        return Double(min(a.length, b.length)) / 2 / fps
    }
    private var shown: [CutTransitionItem] {
        let category: String = cutTransitionTabs[tab].category
        let text: String = fxNormalizeSearch(query.trimmingCharacters(in: .whitespaces))
        let pt: Bool = portuguese
        let basics: [CutTransitionItem] = cutBasicTransitions.map { basic in
            CutTransitionItem(id: basic.id, category: "basic", name: AureaText.t(basic.name), namePt: nil, duration: 0.4)
        }
        // A busca procura em todas as abas.
        let rows: [CutTransitionItem] = (basics + all).filter { item in
            if !text.isEmpty { return fxNormalizeSearch(item.label(pt)).contains(text) }
            return category.isEmpty || item.category == category
        }
        return [CutTransitionItem.none] + rows
    }

    var body: some View {
        CutPanelFrame(title: AureaText.t("ac_transition"), tag: "transition", onDone: done, leading: {
            if current != 0 && board.seams.count > 1 {
                CutHeadAction(label: AureaText.t("ac_apply_all"), tag: "cut.transition.all", action: applyAll)
            }
        }, content: {
            if current != 0 { length.padding(.horizontal, 16) }
            CutSearch(text: $query, hint: AureaText.t("ac_search_transitions"), tag: "cut.transition.search")
            CutTabs(labels: cutTransitionTabs.map { AureaText.t($0.name) }, selected: tab, tag: "cut.transition.tab") { tab = $0 }
            grid
        })
        .onAppear { reload() }
        .onChange(of: model.status.modelRevision) { _ in reload() }
        .onReceive(model.playheadClock.$frame) { frame in stopAfterSeam(frame) }
        .onChange(of: model.status.playing) { playing in if playing == 0 { until = -1 } }
        .task {
            let items: [CutTransitionItem] = await Task.detached(priority: .userInitiated) { CutTransitionItem.load() }.value
            all = items
        }
        .task(id: seam == nil) {
            guard seam == nil else { return }
            try? await Task.sleep(nanoseconds: 250_000_000)
            if !Task.isCancelled && seam == nil { done() }
        }
    }

    private var grid: some View {
        ScrollView {
            LazyVGrid(columns: cutGridColumns, spacing: 4) {
                ForEach(shown) { item in tile(item) }
            }
            .padding(12)
        }
        .accessibilityIdentifier("cut.transition.grid")
    }

    private var length: some View {
        let most: Float = Float(longest * 2).clamped(to: 0.2...5)
        return CutSlider(label: AureaText.t("ac_duration"), value: Float(seconds * 2), range: 0.1...most, tag: "cut.transition.length",
                         format: cutTenths, onStart: { model.beginGesture("duração da transição") },
                         onEnd: { model.endGesture(); reload(); show(seconds) },
                         onChange: { set(outgoing, incoming, current, Double($0) / 2, longest) })
    }

    private func tile(_ item: CutTransitionItem) -> some View {
        let label: String = item.id == 0 ? AureaText.t("ac_none") : item.label(portuguese)
        return CutTile(label: label, on: current == item.id, tag: "cut.transition.\(item.id)", action: { choose(item) }) {
            if item.id == 0 { CutGlyph(icon: .close, color: AureaColors.muted, size: 22) }
            else if item.category == "basic" { CutBasicTransitionPicture(type: item.id) }
            else { CutTransitionPicture(preset: item.id) }
        }
    }

    private func reload() {
        let now: UInt32 = model.engine.cutTransition(into: incoming)
        let info: TransitionLayerInfo? = model.transitionLayerInfo(model.engine.cutTransitionLayer(into: incoming))
        var count: UInt32 = info?.frames ?? 0
        if info == nil && (1...5).contains(now) {
            // As simples não têm camada própria: os quadros moram na entrada do clipe (bits 8 a 19).
            let packed: UInt32 = (model.engine.layerDetail(incoming)?["transitions"] as? NSNumber)?.uint32Value ?? 0
            count = (packed >> 8) & 0xFFF
        }
        if now != current { current = now }
        if count != frames { frames = count }
    }

    /// Toca só a passagem, de um pouco antes a um pouco depois dela.
    private func show(_ perSide: Double) {
        guard let seam else { return }
        let side: Int = Int((perSide * fps).rounded())
        let first: Int = max(0, seam.frame - side - 4)
        let last: Int = seam.frame + side + 6
        model.seek(toFrame: Int64(first))
        // O motor aplica o seek depois: até lá o relógio ainda pode mostrar o quadro antigo.
        watching = Date().addingTimeInterval(Double(last - first) / fps / 4)
        until = Int64(last)
        model.play()
    }

    private func stopAfterSeam(_ frame: Int64) {
        guard until >= 0, frame >= until, model.status.playing != 0, Date() >= watching else { return }
        until = -1
        model.pause()
    }

    /// Direto no motor: `setCatalogCutTransition` do modelo escolheria a camada da transição.
    private func set(_ from: Int64, _ to: Int64, _ type: UInt32, _ perSide: Double, _ limit: Double) {
        if model.status.playing != 0 { model.pause() }
        let count: UInt32 = model.cutTransitionFrames(min(perSide, max(0.04, limit)))
        let name: String = all.first { $0.id == type }?.label(portuguese) ?? ""
        if type == 0 || name.isEmpty {
            _ = model.engine.setCutTransition(from: from, to: to, type: type, frames: count)
        } else {
            _ = model.engine.setCatalogCutTransition(from: from, to: to, type: type, frames: count, name: name)
        }
        model.refreshModel(force: true)
        reload()
    }

    private func choose(_ item: CutTransitionItem) {
        model.pause()
        let kept: Double = seconds
        set(outgoing, incoming, item.id, kept > 0 && current != 0 ? kept : item.seconds, longest)
        if item.id != 0 { show(kept > 0 ? kept : item.seconds) }
    }

    private func applyAll() {
        let mark: Int64 = model.cutMark()
        let type: UInt32 = current
        let perSide: Double = max(0.04, seconds)
        for other in board.seams where other.incoming != incoming { set(other.outgoing, other.incoming, type, perSide, perSide) }
        model.cutMerge(mark)
    }
}

// --- A prévia da transição no cartão ---------------------------------------------------------

/// Uma folha de quadros 128×72 em 4 colunas, do pacote que vem no app.
private final class CutSprite {
    let image: CGImage
    let rects: [CGRect]
    let seconds: Double

    init(image: CGImage, frames: Int, fps: Double) {
        self.image = image
        seconds = Double(frames) / fps
        let w = CGFloat(image.width), h = CGFloat(image.height)
        rects = (0..<frames).map { (i: Int) -> CGRect in
            let x: CGFloat = CGFloat((i % 4) * 128), y: CGFloat = CGFloat((i / 4) * 72)
            return CGRect(x: (x + 0.5) / w, y: (y + 0.5) / h, width: 127 / w, height: 71 / h)
        }
    }

    private static let queue = DispatchQueue(label: "com.aurea.cut-transition-previews", qos: .userInitiated)
    private static let pack: URL? = Bundle.main.url(forResource: "transition_grid_previews", withExtension: "jpgpack")
    private static let index: [String: [UInt64]] = {
        guard let url = Bundle.main.url(forResource: "transition_grid_preview_index", withExtension: "json"),
              let data = try? Data(contentsOf: url) else { return [:] }
        return (try? JSONDecoder().decode([String: [UInt64]].self, from: data)) ?? [:]
    }()
    private static let cache: NSCache<NSNumber, CutSprite> = {
        let cache = NSCache<NSNumber, CutSprite>()
        cache.totalCostLimit = 8 * 1024 * 1024
        return cache
    }()

    static func load(_ preset: UInt32, _ ready: @escaping (CutSprite?) -> Void) {
        queue.async {
            let sprite: CutSprite? = read(preset)
            DispatchQueue.main.async { ready(sprite) }
        }
    }

    /// Entrada do índice: [começo, tamanho, quadros, fps].
    private static func read(_ preset: UInt32) -> CutSprite? {
        let key = NSNumber(value: preset)
        if let hit = cache.object(forKey: key) { return hit }
        guard let entry = index[String(preset)], entry.count == 4, entry[1] > 0, entry[1] <= 2 * 1024 * 1024,
              (1...240).contains(entry[2]), (1...60).contains(entry[3]), let pack,
              let file = try? FileHandle(forReadingFrom: pack) else { return nil }
        defer { try? file.close() }
        let length = Int(entry[1]), frames = Int(entry[2])
        guard (try? file.seek(toOffset: entry[0])) != nil,
              let data = try? file.read(upToCount: length), data.count == length,
              let source = CGImageSourceCreateWithData(data as CFData, nil),
              let image = CGImageSourceCreateImageAtIndex(source, 0, [kCGImageSourceShouldCacheImmediately: true] as CFDictionary),
              image.width == 512, image.height == (frames + 3) / 4 * 72 else { return nil }
        let sprite = CutSprite(image: image, frames: frames, fps: Double(entry[3]))
        cache.setObject(sprite, forKey: key, cost: image.bytesPerRow * image.height)
        return sprite
    }
}

private struct CutTransitionPicture: View {
    @Environment(\.accessibilityReduceMotion) private var reduceMotion
    let preset: UInt32

    init(preset: UInt32) { self.preset = preset }

    var body: some View {
        ZStack {
            CutGlyph(icon: .transition, color: AureaColors.muted, size: 20)
            CutSpriteTile(preset: preset, moving: !reduceMotion).aspectRatio(16.0 / 9.0, contentMode: .fill)
        }
        .allowsHitTesting(false)
    }
}

/// Dois cartões trocando de lugar como a transição simples faz.
private struct CutBasicTransitionPicture: View {
    @Environment(\.accessibilityReduceMotion) private var reduceMotion
    let type: UInt32

    init(type: UInt32) { self.type = type }

    var body: some View {
        SwiftUI.TimelineView(.animation(minimumInterval: 1.0 / 30.0, paused: reduceMotion)) { clock in
            let loop: Double = clock.date.timeIntervalSinceReferenceDate.truncatingRemainder(dividingBy: 1.8) / 1.8
            let phase: CGFloat = reduceMotion ? 0 : CGFloat(loop)
            Canvas { context, size in draw(context, size, phase) }
        }
        .allowsHitTesting(false)
        .accessibilityHidden(true)
    }

    /// Parado, sai, entra, parado.
    private func draw(_ base: GraphicsContext, _ size: CGSize, _ phase: CGFloat) {
        let leaving: Bool = phase < 0.5
        let t: CGFloat = min(1, abs(phase - 0.5) / 0.32)
        let u: CGFloat = t * t * (3 - 2 * t)
        let away: CGFloat = leaving ? u - 1 : 1 - u
        let dx: CGFloat = type == 3 ? -away * size.width * 0.25 : 0
        let dy: CGFloat = type == 2 ? away * size.height * 0.25 : 0
        var context: GraphicsContext = base
        context.translateBy(x: size.width / 2 + dx, y: size.height / 2 + dy)
        if type == 5 { context.rotate(by: .degrees(Double(away) * 90)) }
        let scale: CGFloat = type == 4 ? 0.6 + 0.4 * u : type == 5 ? 0.5 + 0.5 * u : 1
        context.scaleBy(x: scale, y: scale)
        context.opacity = Double(u)
        let w: CGFloat = size.width * 0.52, h: CGFloat = size.height * 0.56
        let card = Path(roundedRect: CGRect(x: -w / 2, y: -h / 2, width: w, height: h), cornerRadius: 5)
        context.fill(card, with: .color(leaving ? AureaColors.accent : .white))
    }
}

private struct CutSpriteTile: UIViewRepresentable {
    let preset: UInt32
    let moving: Bool
    func makeUIView(context: Context) -> CutSpriteView { CutSpriteView() }
    func updateUIView(_ view: CutSpriteView, context: Context) { view.show(preset, moving: moving) }
}

/// O laço é uma animação da própria camada: nenhum relógio na tela para dezenas de cartões.
private final class CutSpriteView: UIView {
    private var preset: UInt32?
    private var moving = true
    private var sprite: CutSprite?

    func show(_ next: UInt32, moving on: Bool) {
        if next == preset {
            if on != moving { moving = on; animate() }
            return
        }
        preset = next
        moving = on
        sprite = nil
        layer.removeAllAnimations()
        layer.contents = nil
        CutSprite.load(next) { [weak self] made in
            guard let self, self.preset == next, let made else { return }
            self.sprite = made
            self.layer.contentsGravity = .resize
            self.layer.contents = made.image
            self.animate()
        }
    }

    /// Sair da janela derruba a animação: recomeça ao voltar.
    override func didMoveToWindow() {
        super.didMoveToWindow()
        if window != nil { animate() }
    }

    private func animate() {
        layer.removeAnimation(forKey: "cut.sprite")
        guard let sprite, let preset, !sprite.rects.isEmpty else { return }
        layer.contentsRect = sprite.rects[sprite.rects.count / 2]
        guard moving, sprite.rects.count > 1 else { return }
        let loop = CAKeyframeAnimation(keyPath: "contentsRect")
        loop.values = sprite.rects.map { NSValue(cgRect: $0) }
        loop.calculationMode = .discrete
        loop.duration = sprite.seconds
        loop.repeatCount = .infinity
        loop.isRemovedOnCompletion = false
        // Os cartões vizinhos não cortam todos no mesmo instante.
        loop.timeOffset = sprite.seconds * Double(preset % 17) / 17
        layer.add(loop, forKey: "cut.sprite")
    }
}
