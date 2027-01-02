// Element3DPanel.kt: o painel 3D, refeito em 16/12/2026. Cada botão da camada abre um
// ASSUNTO (Face3D) com poucas abas: Cor 3D (Visual · Cor · Imagem · Luz, iguais em todo
// objeto), Ambiente 3D (Prontos · Luz · Chão · Efeitos · Qualidade, Scene3DPanels.swift),
// Objeto 3D (forma, partes, animação, céu da nuvem) e Rig. Os comandos do motor são os de antes.
import SwiftUI
import UniformTypeIdentifiers

/// 0.4.6: pedido de aba ao abrir o painel 3D (par do Element3DRequest do Android).
enum Panel3DRequest { @MainActor static var tab: Panel3DTab? }

/// F6 (13/11/2026; par do `Face3D` do Android): os quatro assuntos do 3D, um botão cada —
/// Cor e preenchimento → Cor 3D; Editar → Objeto 3D; Ambiente 3D, Opções da luz e a câmera →
/// Ambiente 3D; Rig e mocap → Rig. `.all` = sem assunto pedido (`AureaModel.shownFace3D`
/// resolve); volta a ele quando o painel fecha.
enum Face3D: CaseIterable {
    case all, material, object, rig, scene
    var tabs: Set<Panel3DTab>? {
        switch self {
        case .all: return nil
        case .material: return [.look, .material, .texture, .shadow]
        case .object: return [.shape, .parts, .anim, .sky]
        case .rig: return [.rig]
        case .scene: return Set(Panel3DTab.scene)
        }
    }
    /// O assunto que tem a aba `tab`.
    static func of(_ tab: Panel3DTab) -> Face3D { allCases.first { $0.tabs?.contains(tab) == true } ?? .material }
    var titleKey: String {
        switch self {
        case .all, .material: return "c3d_title"
        case .object: return "fn_3d_object"
        case .rig: return "rig3d_tab"
        case .scene: return "s3d_env_title"
        }
    }
}

extension AureaModel {
    /// O assunto que o painel 3D mostra: a câmera (8) e a luz (9) só têm o ambiente; um objeto
    /// aberto sem assunto pedido mostra a cor dele.
    var shownFace3D: Face3D {
        if selectedLayer?.kind == 8 || selectedLayer?.kind == 9 { return .scene }
        return face3D == .all ? .material : face3D
    }
}

/// As abas do painel 3D (par do `Tab3D` do Android). A ordem na tela é a das listas.
enum Panel3DTab: String, CaseIterable {
    case look, material, shape, anim, parts, rig, texture, shadow, sky
    // Ambiente 3D:
    case mood, light, floor, fx, render
    static let scene: [Panel3DTab] = [.mood, .light, .floor, .fx, .render]
    var id: String { rawValue }
    var key: String {
        switch self {
        case .look: return "m3d_look"
        case .material: return "panel_cor"
        case .shape: return "ui3d_tab_shape"
        case .anim: return "ui3d_tab_anim"
        case .parts: return "shape3d_parts"
        case .rig: return "rig3d_tab"
        case .texture: return "c3d_tab_image"
        case .shadow, .light: return "s3d_tab_light"
        case .sky: return "cloud3d_tab"
        case .mood: return "s3d_tab_moods"
        case .floor: return "s3d_tab_floor"
        case .fx: return "s3d_tab_fx"
        case .render: return "s3d_tab_quality"
        }
    }
    var glyph: Character {
        switch self {
        case .look: return CupertinoGlyph.CubeFill
        case .material, .sky: return CupertinoGlyph.Drop
        case .shape: return CupertinoGlyph.Textformat
        case .anim, .fx: return CupertinoGlyph.Sparkles
        case .parts, .mood: return CupertinoGlyph.SquareOnSquare
        case .rig: return CupertinoGlyph.PersonCropCircle
        case .texture: return CupertinoGlyph.Photo
        case .shadow: return CupertinoGlyph.CircleLefthalfFill
        case .light: return CupertinoGlyph.Lightbulb
        case .floor: return CupertinoGlyph.ArrowDownToLine
        case .render: return CupertinoGlyph.Camera
        }
    }
}

struct Panel3DView: View {
    @EnvironmentObject private var model: AureaModel
    /// A linha escolhida no Material/Animação do modelo importado (o ◆ do trilho marca nela).
    @ObservedObject private var keyTarget = Model3DKeyTarget.shared
    @State private var text3D: [String: Any] = [:]
    /// Receita da Imagem 3D (scene3d::image3d_to_fields); vazia = não é Imagem 3D.
    @State private var image3D: [Float] = []
    /// 0.5.4 Cartoon: o contorno no cabeçote (Engine::query_text3d_outline); vazio = não é Cartoon.
    @State private var outline: [Float] = []
    /// 1.1.6: ◆ do material do texto 3D (Engine::query_text3d_material_keys, 16 floats); vazio = sem linhas.
    @State private var materialKeys: [Float] = []
    /// 1.1.6: luz do objeto no cabeçote (Engine::query_object_light: 4 valores + 4 estados do ◆).
    @State private var objectLight: [Float] = []
    @State private var draft = ""
    @State private var objectEnvironment: [NSNumber] = []
    @State private var importedMaterials: [[Float]] = []
    @State private var shadows: [Float] = []
    /// Mostrar interior: 1/0; −1 = não é objeto 3D (câmera).
    @State private var interior: Int32 = -1
    @ObservedObject private var thumbs = MaterialThumbStore.shared
    /// 0.3.6: a parte escolhida da forma 3D decide qual material a Textura cobre.
    @ObservedObject private var shapeState = Shape3DState.shared
    /// 1.1.5 Terreno 3D da camada escolhida (TerrainPanel.swift).
    @ObservedObject private var terrainModel = TerrainModel.shared
    @State private var pickingTextTexture = false
    @State private var pending: Text3DChange?
    @State private var rebuild: DispatchWorkItem?
    @State private var closeTyping: DispatchWorkItem?
    @State private var typingActive = false
    @State private var gestureOpen = false
    @State private var tab: Panel3DTab?
    /// Seções que a pessoa recolheu ou abriu, em relação ao padrão delas.
    @State private var flippedSections: Set<String> = []
    /// 0.3.6 textura do material: o material que o seletor de imagem cobre
    /// (nulo = a textura do texto 3D, o uso de antes do mesmo seletor).
    @State private var materialTextureTarget: UInt32?
    @State private var selectedScalar: String?
    /// Face escolhida da Imagem 3D (0 frente, 1 lateral, 2 borda, 3 verso).
    @State private var imageFace = 0
    /// Parte escolhida do MODELO importado (forma 3D usa a do palco).
    @State private var modelPart = 0
    @FocusState private var editingText: Bool
    /// Efeitos e 3D sem caixas (31/12/2026): um painel só, com todas as abas do objeto e a Cena.
    @Environment(\.aureaMin) private var bare
    @State private var sceneFold: Panel3DTab?
    @State private var lightEnvOpen = false
    @State private var lightMoreOpen = false

    private var layerId: Int64 { model.primarySelection ?? 0 }
    private let presetKeys = ["pn_t3d_preset_chrome", "pn_t3d_preset_gold", "pn_t3d_preset_brushed",
                              "pn_t3d_preset_glossy", "pn_t3d_preset_matte", "pn_t3d_preset_neon", "pn_t3d_preset_cinematic",
                              // 0.4.0: estilos de tipografia 3D (motor 7..13).
                              "pn_t3d_preset_puffy", "pn_t3d_preset_retro80", "pn_t3d_preset_neon_edge", "pn_t3d_preset_block",
                              "pn_t3d_preset_ice", "pn_t3d_preset_stone", "pn_t3d_preset_rose_gold",
                              // 0.5.4: Cartoon (motor 14 — cel chapado + contorno; só no texto 3D).
                              "pn_t3d_preset_cartoon", "pn_t3d_preset_ink_poster",
                              // 2.0.0: Halo (motor 16 e 17 — frente acesa, lateral escura e halo; só no texto 3D).
                              "pn_t3d_preset_glow", "pn_t3d_preset_glow_block"]
    /// A ordem na fileira: os estilos novos primeiro.
    private var shownPresets: [Int] { (isText ? [16, 17] : []) + [6, 0, 1, 2, 3, 4, 5] + Array(7...(isText ? 15 : 13)) }
    /// Cor da amostra de cada material pronto (a mesma ordem do motor).
    private let presetSwatches: [[Float]] = [[0.95, 0.96, 0.98], [1, 0.77, 0.34], [0.78, 0.79, 0.8], [0.9, 0.1, 0.12],
                                             [0.85, 0.85, 0.86], [0.1, 1, 0.85], [0.66, 0.68, 0.72],
                                             [1, 0.45, 0.72], [0.75, 0.1, 0.62], [1, 0.2, 0.85], [1, 0.82, 0.2],
                                             [0.78, 0.92, 1], [0.55, 0.53, 0.5], [0.98, 0.68, 0.6], [0.96, 0.45, 0.57], [1, 1, 1],
                                             [0.95, 0.72, 0.97], [0.8, 0.25, 0.86]]
    private let finishKeys = ["ui3d_finish_smooth", "ui3d_finish_brushed", "ui3d_finish_scratched",
                              "ui3d_finish_hammered", "ui3d_finish_weathered"]

    /// Câmera (8) e luz (9) não são objetos: só a cena (Ambiente e Render).
    private var isCamera: Bool { model.selectedLayer?.kind == 8 || model.selectedLayer?.kind == 9 }
    private var isShape: Bool { !isCamera && !model.engine.shape3D(layerId).isEmpty }
    private var isText: Bool { !isCamera && !text3D.isEmpty }
    private var isImage: Bool { !isCamera && !image3D.isEmpty }
    /// 1.1.5 Terreno 3D: Forma (gerar, esculpir, mapa de altura) e Material (por altura e inclinação).
    private var isTerrain: Bool { !isCamera && terrainModel.layer == layerId && !terrainModel.recipe.isEmpty }
    /// 13/11/2026 (conceito do dono): o MODELO IMPORTADO é uma camada com um painel simples —
    /// Visual · Cor · Imagem · Luz em "Cor 3D" e Partes · Animação em "Objeto 3D".
    private var isCloud: Bool { isShape && model.shape3DInfo(layerId)?.kind == Shape3DState.cloud }
    private var isImported: Bool { !isCamera && !isShape && !isText && !isImage && !isTerrain && model.selectedLayer?.kind == 10 }
    /// Modelo e forma 3D: o ◆ da coluna esquerda marca a linha escolhida na Cor (e na Imagem, Partes e Animação do modelo).
    private var modelKeyed: Bool {
        (isImported && (currentTab == .material || currentTab == .texture || currentTab == .parts || currentTab == .anim))
            || (isShape && !isCloud && currentTab == .material)
    }
    private var face: Face3D { model.shownFace3D }
    private var tabs: [Panel3DTab] {
        if bare { return objectTabs + [.mood] }
        let wanted = face.tabs ?? []
        // O texto 3D leva a Forma junto (o Editar dele é o teclado).
        let shown = allTabs.filter { wanted.contains($0) || (isText && face == .material && $0 == .shape) }
        return !shown.isEmpty ? shown : isCamera ? Panel3DTab.scene : objectTabs
    }
    private var allTabs: [Panel3DTab] { objectTabs + Panel3DTab.scene }
    private var objectTabs: [Panel3DTab] {
        if isCamera { return [] }
        if isTerrain { return [.shape, .material] }
        if isImage { return [.look, .material, .shadow, .shape] }
        // O Cartoon não usa imagem.
        if isText { return isCartoon ? [.look, .material, .shadow, .shape] : [.look, .material, .texture, .shadow, .shape] }
        // 0.3.6: modelo importado ganha a aba Esqueleto (AutoRig 3D, ossos, IK, Motion Capture).
        if isImported { return [.look, .material, .texture, .shadow, .parts, .anim, .rig] }
        // 10/12/2026: a nuvem 3D abre no Céu (tipo, forma, luz, movimento e qualidade).
        if isCloud { return [.sky, .material, .shadow, .parts] }
        return [.look, .material, .texture, .shadow, .parts]
    }
    private var currentTab: Panel3DTab {
        if let tab, tabs.contains(tab) { return tab }
        // Luz, Chão, Efeitos e Qualidade da cena moram dentro da aba Cena.
        if bare, let tab, Panel3DTab.scene.contains(tab) { return .mood }
        return tabs[0]
    }
    private var title: String {
        if face == .object && isTerrain { return "terrain_add" }
        return face == .object && isText ? "text_options" : face.titleKey
    }

    /// Fluxo novo: a moldura dos parâmetros do Alight Motion (AmParams.swift).
    private var am: Bool { UiV2.shared.ligada }
    private func tabLabel(_ t: Panel3DTab) -> String {
        if bare && t == .look { return AureaText.t("ui3d_tab_material") }
        if bare && t == .mood { return AureaText.t("amin_scene") }
        return AureaText.t(t == .material && isTerrain ? "ui3d_tab_material" : t.key)
    }
    private func pickTab(_ id: String) {
        guard let next = tabs.first(where: { $0.id == id }) else { return }
        tab = next
        if bare { model.face3D = Face3D.of(next) }
    }
    /// Outra tela pediu um assunto (Cor, Objeto, Rig ou Cena): abre na aba dele.
    private func followFace() {
        guard bare else { return }
        if let asked = tab, Panel3DTab.scene.contains(asked), asked != .mood { sceneFold = asked; tab = .mood }
        guard let wanted = model.face3D.tabs, !wanted.contains(currentTab), let first = tabs.first(where: { wanted.contains($0) }) else { return }
        tab = first
    }
    private var objectName: String? {
        let name: String = model.editingLayers.first { $0.id == layerId }?.name ?? ""
        return name.trimmingCharacters(in: .whitespaces).isEmpty ? nil : name
    }
    private func close() { finishEditing(); model.panel = .none }

    /// Trilho ‹ ◆ à esquerda, cartões no meio e as abas numa coluna de ícones à direita (par do Element3DPanel.kt).
    private var amFrame: some View {
        let frameTabs = tabs.map { PanelTab(id: $0.id, label: tabLabel($0), glyph: $0.glyph, tag: "panel3d.tab.\($0.id)") }
        let sky = currentTab == .sky && model.effects.contains { $0.typeId == CloudSkyTab.effectType }
        var mark: (() -> Void)? = nil
        if let toggle = keyTarget.toggle { mark = { finishEditing(); toggle() } }
        let rail = PanelRail(onBack: close, keyframeLook: keyTarget.look, onKeyframe: mark)
        return Group {
            if sky {
                // O Céu da nuvem é o efeito Nuvem 3D: o ◆ e a curva do trilho são os dele.
                CloudSkyTab(layerId: layerId, hostTabs: frameTabs, hostTab: currentTab.id, onHostTab: pickTab)
            } else {
                PanelFrame(rail: rail, tabs: frameTabs, selectedTab: currentTab.id, onTab: pickTab, scrollContent: false) {
                    if currentTab == .sky { CloudSkyTab(layerId: layerId) }
                    else {
                        ScrollView {
                            AnyView(bare ? AnyView(minContent) : AnyView(tabContent)).padding(.horizontal, bare ? 0 : 6).padding(.bottom, 24)
                                .frame(maxWidth: .infinity, alignment: .leading)
                        }
                        .id(currentTab)
                        .accessibilityIdentifier("text3d.materialScroll")
                    }
                }
            }
        }
        .amParams(true)
        .modifier(PanelTitleIfMin(on: bare, title: objectName))
        .onAppear { keyTarget.clear() }
        .onDisappear { keyTarget.clear() }
        .onChange(of: currentTab) { _ in keyTarget.clear() }
        .onChange(of: layerId) { _ in keyTarget.clear() }
    }

    private var classicFrame: some View {
        VStack(spacing: 0) {
            PanelHeader(title: AureaText.t(title), onBack: {
                finishEditing(); model.panel = .none
            })
            if tabs.count > 1 {
                // 18/12/2026: controle segmentado (par do Android `Segmented3DTabs`).
                Segmented3DTabs(tabs: tabs.map { PanelIconTab(glyph: $0.glyph, label: AureaText.t($0 == .material && isTerrain ? "ui3d_tab_material" : $0.key), id: "panel3d.tab.\($0.id)") },
                              selected: tabs.firstIndex(of: currentTab) ?? 0, group: AureaText.t("ui3d_tabs")) { tab = tabs[$0] }
            }
            HStack(spacing: 0) {
              LeftRail(keyframeLook: modelKeyed ? keyTarget.look : .none,
                       onKeyframe: modelKeyed ? { keyTarget.toggle?() } : nil,
                       onBack: { finishEditing(); model.panel = .none })
              AureaColors.contentStrongLine.frame(width: 0.7)
            // O Céu tem o próprio rolar (o cartão do efeito embaixo das fichas).
            if currentTab == .sky {
                CloudSkyTab(layerId: layerId)
            } else {
            ScrollView {
                AnyView(tabContent)
                .padding(.bottom, 24)
                .frame(maxWidth: .infinity, alignment: .leading)
            }
            // Cada aba começa no topo (antes herdava a rolagem da anterior).
            .id(currentTab)
            .onChange(of: currentTab) { _ in keyTarget.clear() }
            .accessibilityIdentifier("text3d.materialScroll")
            }
            }
        }
    }

    /// Sem caixas: Material, Luz e Cena têm página própria; as outras abas são as de sempre.
    @ViewBuilder private var minContent: some View {
        switch currentTab {
        case .look, .shadow, .mood:
            VStack(alignment: .leading, spacing: 0) {
                if isText && Text3DGate.locked() { text3DLockedNotice }
                if currentTab == .look { AnyView(lookMin) }
                else if currentTab == .shadow { AnyView(lightMin) }
                else { Environment3DView(tab: .mood, fold: $sceneFold) }
            }
        case .material where isTerrain:
            VStack(alignment: .leading, spacing: 0) { TerrainMaterialView(); AnyView(lightMin) }
        default:
            tabContent.environment(\.minTabTitles, [AureaText.t("ui3d_tab_material"), AureaText.t(currentTab.key)])
        }
    }

    /// MATERIAL: uma fileira de bolas (um toque troca a aparência inteira), metálico e rugosidade.
    private var lookMin: some View {
        let metals = isText && !isFlat
        return VStack(alignment: .leading, spacing: 0) {
            if isText || isImage {
                MinStrip(tag: "panel3d.readyMaterials") {
                    ForEach(shownPresets, id: \.self) { index in
                        LookBall(label: AureaText.t(presetKeys[index]), image: presetThumb(index), fallback: presetSwatches[index] + [1], on: index == readyPreset,
                                 id: "\(isText ? "text3d" : "image3d").materialPreset.\(index)", paid: index == 15 && Text3DGate.locked()) { applyPreset(index) }
                    }
                    if metals {
                        ModelLookGallery(layerId: layerId, look: model.engine.modelMaterialPreset(layerId), presets: [0] + Array(8..<38)) { applyLook($0) }
                    }
                }
                if metals {
                    keyedTextRow("pn_t3d_metallic", key: "metallic", reset: 0, gesture: "metalico", row: 1, at: 9, id: "text3d.material.metallic.key")
                    keyedTextRow("pn_t3d_roughness", key: "roughness", reset: 0.35, gesture: "rugosidade", row: 2, at: 10, id: "text3d.material.roughness.key")
                } else if isImage {
                    imageRow("pn_t3d_metallic", field: 7, max: 1, reset: 0, gesture: "metalico da frente")
                    imageRow("pn_t3d_roughness", field: 8, max: 1, reset: 0.45, gesture: "rugosidade da frente")
                }
            } else {
                let kind: Int? = isShape ? model.shape3DInfo(layerId)?.kind : nil
                ModelLookCards(layerId: layerId, shapeKind: kind) { finishEditing(); refresh() }
                Model3DColorView(layerId: layerId, shapeKind: kind, brief: true) { _ in AnyView(EmptyView()) }
            }
        }
        .accessibilityElement(children: .contain).accessibilityIdentifier("panel3d.lookTab")
    }

    /// LUZ: arrasta-se a luz na bola; intensidade, claridade e sombra ao lado; o resto em "Mais ajustes".
    private var lightMin: some View {
        VStack(alignment: .leading, spacing: 0) {
            if !isCamera && objectEnvironment.count >= 5 {
                let source = objectLightSource
                let rotation: Float = source.own ? lightValue(1, objectNumber(3)) : 0
                let elevation: Float = source.own ? lightValue(3, 0) : 0
                LightMinFrame {
                    LightBall(rotation: rotation, elevation: elevation, lit: source.own, enabled: model.selectedLayer?.locked != true,
                              onStart: { beginContinuous("luz do objeto"); ensureOwnLight() },
                              onMove: { setObjectLightParam(1, $0); setObjectLightParam(3, $1) }, onEnd: finishEditing)
                } rows: {
                    AnyView(VStack(alignment: .leading, spacing: 0) {
                        minLightRow(0, key: "panel_intensidade", value: (source.own ? lightValue(0, objectNumber(2)) : 1) * 100, range: 0...400,
                                    unit: "%", reset: 100, scale: 100, id: "intensity")
                        minLightRow(2, key: "s3d_brightness", value: (source.own ? lightValue(2, objectNumber(4)) : 1) * 100, range: 5...400,
                                    unit: "%", reset: 100, scale: 100, id: "exposure")
                        castShadowRow
                    })
                }
                MinFold(label: AureaText.t("amin_light_env"), value: objectLightName(source), tag: "panel3d.objlight", open: lightEnvOpen,
                        onOpen: { lightEnvOpen = $0 }) { AnyView(objectLightCards(source)) }
                MinFold(label: AureaText.t("amin_more_settings"), tag: "panel3d.more", open: lightMoreOpen, onOpen: { lightMoreOpen = $0 }) {
                    AnyView(minLightRow(1, key: "pn_env_rotate_light", value: rotation, range: -360...360, unit: "°", reset: 0, scale: 1, id: "rotation"))
                    AnyView(minLightRow(3, key: "m3d_obj_light_elevation", value: elevation, range: -90...90, unit: "°", reset: 0, scale: 1, id: "elevation"))
                    AnyView(minLightExtras)
                }
            } else {
                castShadowRow
                minLightExtras
            }
        }
        .accessibilityElement(children: .contain).accessibilityIdentifier("panel3d.lightTab")
    }
    @ViewBuilder private var castShadowRow: some View {
        if !isCamera && shadows.count == 2 {
            Panel3DToggle(key: "amin_shadow", on: shadows[0] > 0.5, id: "panel3d.shadow.cast") { value in
                finishEditing()
                _ = model.engine.setModelShadows(layerId, cast: value, receive: shadows[1] > 0.5)
                refresh()
            }
        }
    }
    @ViewBuilder private var minLightExtras: some View {
        if !isCamera && shadows.count == 2 {
            Panel3DToggle(key: "pn_t3d_receive_shadow", on: shadows[1] > 0.5, id: "panel3d.shadow.receive") { value in
                finishEditing()
                _ = model.engine.setModelShadows(layerId, cast: shadows[0] > 0.5, receive: value)
                refresh()
            }
        }
        objectExtras
    }
    /// Mexer na luz de quem usa a da cena dá ao objeto uma luz própria (estúdio Produto), no mesmo Desfazer.
    private func ensureOwnLight() { if objectNumber(0) < 0.5 { setObjectStudio(2) } }
    private func minLightRow(_ param: UInt32, key: String, value: Float, range: ClosedRange<Float>, unit: String, reset: Float, scale: Float,
                             id: String) -> some View {
        sceneRow(key, value: value, range: range, unit: unit, reset: reset, gesture: "luz do objeto", look: lightLook(Int(param)),
                 keyTag: "panel3d.objlight.\(id).key", toggle: {
                     beginContinuous("luz do objeto"); ensureOwnLight()
                     _ = model.engine.toggleObjectLightKey(layerId, param: param)
                     finishEditing(); refresh()
                 }) { ensureOwnLight(); setObjectLightParam(param, $0 / scale) }
    }

    /// O conteúdo da aba, igual nas duas molduras.
    private var tabContent: some View {
                VStack(alignment: .leading, spacing: 0) {
                    // 0.5.4: texto 3D é pago. O que já está no projeto segue como um efeito pago já
                    // aplicado (abre, edita, prévia e export iguais); sem o acesso, só o cadeado (Text3DGate).
                    if isText && Text3DGate.locked() { text3DLockedNotice }
                    switch currentTab {
                    case .look: AnyView(lookTab.kitSide(12))
                    case .material: AnyView(colorTab)
                    case .texture: AnyView(imageTab)
                    case .shadow: AnyView(lightTab.kitSide(12))
                    case .mood, .light, .floor, .fx, .render:
                        Environment3DView(tab: currentTab)
                    case .shape:
                        AnyView(Group {
                        if isTerrain { TerrainShapeView() }
                        else if isImage { imageShapeTab }
                        else if isText {
                            textShapeTab
                            actionCard("la_animators") { finishEditing(); AnimationPanelRequest.tab = .text; model.openPanel(.animation) }.padding(am ? 0 : 10)
                        }
                        })
                    case .anim:
                        if isImported { Model3DAnimationView(layerId: layerId) }
                    case .parts:
                        AnyView(partsTab.kitSide(10))
                    case .rig:
                        AnyView(Rig3DSection(layerId: layerId).kitSide(10))
                    case .sky:
                        EmptyView()
                    }
                }
    }

    var body: some View {
        Group { if am { AnyView(amFrame) } else { AnyView(classicFrame) } }
        .id("panel3d:\(model.projectGeneration):\(model.composition[AureaCompositionId] ?? ""):\(layerId)")
        .background(AureaColors.background)
        // 13/11/2026 (pedido do dono: deslizantes do 3D compactos): no 3D o rótulo fica em cima e
        // a régua ocupa a largura toda (par do Element3DPanel.kt, LocalParamRowStacked).
        .environment(\.paramRowStacked, !am)
        // 18/12/2026: linha enxuta (rótulo e valor numa linha, régua embaixo).
        .environment(\.paramRowMinimal, !am)
        .sheet(isPresented: $pickingTextTexture) {
            ShellMediaPicker(selectionLimit: 1, filter: .images) { items in
                pickingTextTexture = false
                // 0.3.6: o mesmo seletor serve à textura do material (um `.sheet`
                // só: dois encadeados aqui calavam um dos dois).
                let material = materialTextureTarget
                materialTextureTarget = nil
                if let (url, _) = items.first {
                    if let material { model.setShapePartImage(layerId, part: 0, url: url, material: material) }
                    else { model.setShapePartImage(layerId, part: -1, url: url, textTexture: true) }
                }
            }
        }
        // HDRI pelo seletor do UIKit (DocumentImportPicker, em pickSceneHdri): o
        // `.fileImporter` daqui ficava sob o da raiz do editor e não abria.
        // A fonte vem pelo seletor do UIKit (FontImportPicker): um segundo
        // `.fileImporter` encadeado aqui calava um dos dois.
        .onAppear {
            load()
            // 0.4.6: a Cena 3D abre o painel direto numa aba (Motion Capture → Esqueleto).
            if let requested = Panel3DRequest.tab {
                // Aba pedida fora do assunto atual: vai para o assunto dela.
                // (A nuvem e o terreno não têm Material: ficam no assunto pedido.)
                if model.face3D.tabs?.contains(requested) != true && (requested != .look || allTabs.contains(requested)) { model.face3D = Face3D.of(requested) }
                if allTabs.contains(requested) { tab = requested }
                Panel3DRequest.tab = nil
            }
            followFace()
        }
        .onChange(of: model.face3D) { _ in followFace() }
        .onChange(of: model.status.modelRevision) { _ in load() }
        .onChange(of: model.localPlayhead) { _ in loadMaterials() }
        .onChange(of: layerId) { _ in finishEditing(); editingText = false; load() }
        .onChange(of: editingText) { focused in if !focused && typingActive { finishEditing() } }
        .onChange(of: tab) { _ in finishEditing(); followFace() }
        .onDisappear {
            finishEditing()
            model.text3DFontSheet = nil
            model.face3D = .all
        }
    }

    // --- Texto 3D -------------------------------------------------------------

    /// 0.5.4: o aviso do texto 3D sem o acesso (o par do selo da linha de um efeito pago já aplicado).
    private var text3DLockedNotice: some View {
        Button { model.hyperLockedPrompt = true } label: {
            HStack(spacing: 8) {
                HyperLockBadge()
                Text(AureaText.t("text3d_locked_existing")).font(.aurea(size: 12)).foregroundStyle(AureaColors.muted)
                    .multilineTextAlignment(.leading)
                Spacer(minLength: 0)
            }.padding(10).background(AureaColors.surfaceHigh, in: RoundedRectangle(cornerRadius: 10))
        }.buttonStyle(.plain).padding(.horizontal, 10).padding(.vertical, 6)
            .accessibilityElement(children: .combine).accessibilityIdentifier("text3d.locked")
    }

    /// VISUAL: as bolas dos materiais; um toque troca a aparência inteira.
    private var lookTab: some View {
        let look = model.engine.modelMaterialPreset(layerId)
        let cards = am && !isText && !isImage
        return VStack(alignment: .leading, spacing: 0) {
            if !cards {
            AmGroup("ui3d_ready_materials", id: "panel3d.readyMaterials", classicTitle: true) {
            if isText || isImage {
                // O Cartoon e o Pôster são só do texto 3D (o motor recusa na Imagem 3D).
                LazyVGrid(columns: Array(repeating: GridItem(.flexible(), spacing: 8, alignment: .top), count: 5), spacing: 10) {
                    ForEach(shownPresets, id: \.self) { index in
                        LookBall(label: AureaText.t(presetKeys[index]), image: presetThumb(index), fallback: presetSwatches[index] + [1], on: index == readyPreset,
                                 id: "\(isText ? "text3d" : "image3d").materialPreset.\(index)", paid: index == 15 && Text3DGate.locked()) { applyPreset(index) }
                    }
                }.padding(.vertical, am ? 4 : 8).padding(.horizontal, am ? 8 : 0)
            } else {
                ModelLookGallery(layerId: layerId, look: look, presets: Array(0..<8), compact: true) { applyLook($0) }
            }
            }
            }
            // Fluxo em cartões: a parte escolhida, os metais e a biblioteca de materiais realistas.
            if am && !isImage && !isFlat {
                ModelLookCards(layerId: layerId, shapeKind: isShape ? model.shape3DInfo(layerId)?.kind : nil, isText: isText) { finishEditing(); refresh() }
            } else if !isImage && !isFlat {
                AmGroup("m3d_metal_finishes", id: "panel3d.metals", classicTitle: true) {
                    ModelLookGallery(layerId: layerId, look: look, presets: (isText ? [0] : []) + Array(8..<18)) { applyLook($0) }
                        .accessibilityElement(children: .contain).accessibilityIdentifier("panel3d.metalFinishes")
                }
            }
        }
        .accessibilityElement(children: .contain).accessibilityIdentifier("panel3d.lookTab")
    }
    private func applyPreset(_ index: Int) {
        guard index != 15 || model.requireHyperSubscription() else { return }
        finishEditing()
        let engine = model.engine, id = layerId, text = isText
        rebuildAll { text ? engine.applyText3DPreset(id, preset: UInt32(index)) : engine.applyImage3DPreset(id, preset: UInt32(index)) }
    }
    private func applyLook(_ preset: Int) {
        finishEditing()
        model.commitPendingCommands()
        if model.engine.applyModelMaterialPreset(layerId, preset: UInt32(preset)) { refresh() }
    }

    /// COR: a cor e as réguas (metal, rugosidade, brilho).
    @ViewBuilder private var colorTab: some View {
        if isTerrain {
            TerrainMaterialView()
            AnyView(lightTab.kitSide(12))
        } else if isText {
            AnyView((isCartoon ? AnyView(textCartoonSection) : isGlow ? AnyView(textGlowSection) : AnyView(textColors)).kitSide(12).padding(.top, am ? 0 : 6))
        } else if isImage {
            AnyView(VStack(alignment: .leading, spacing: 0) { imageColors; if am { MaterialLobeCards(layerId: layerId) } }.kitSide(12).padding(.top, am ? 0 : 6))
        } else if isCloud {
            Shape3DPanelSection(layerId: layerId, page: .material).kitSide(12).padding(.top, am ? 0 : 6)
        } else {
            Model3DColorView(layerId: layerId, shapeKind: isShape ? model.shape3DInfo(layerId)?.kind : nil) { material in
                let values = importedMaterials.first(where: { UInt32($0[0]) == material }) ?? [Float](repeating: 1, count: 8)
                return AnyView(AmGroup("env3d_texture", id: "panel3d.materialTexture") {
                    materialTextureRow(material, thumb: layerMaterialThumb(material),
                                       fallback: AureaColorSpace.color([values[2], values[3], values[4], 1]))
                })
            }
        }
    }

    /// IMAGEM: a foto, o vídeo ou a camada que cobre o objeto.
    @ViewBuilder private var imageTab: some View {
        if isText {
            let has = !(text3D["texturePath"] as? String ?? "").isEmpty
            VStack(alignment: .leading, spacing: 0) {
                AmGroup("c3d_tab_image", id: "text3d.image") {
                    ImagePickRows(has: has, tag: "text3d.texture", onPick: { finishEditing(); pickingTextTexture = true }) {
                        finishEditing()
                        let engine = model.engine, id = layerId
                        model.rebuildMesh({ engine.setText3D(forLayer: id, property: "texturePath", stringValue: "", numberValue: 0) }) { _ in refresh() }
                    }
                }
                if !am { Panel3DNote("c3d_image_hint") }
            }.kitSide(12)
        } else if isShape {
            // Uma camada da timeline (vídeo, texto…) cobre uma parte de cada vez; objeto de uma parte só: ela.
            let part = shapeState.part(model)
            let covered = part < 0 && model.shape3DInfo(layerId)?.colors.count == 1 ? 0 : part
            AmGroup("c3d_tab_image", id: "shape3d.imageCard") {
                Shape3DPanelSection(layerId: layerId, page: .image)
                if covered >= 0 {
                    materialTextureRow(UInt32(covered), thumb: layerMaterialThumb(UInt32(covered)), fallback: AureaColors.chip, allowFile: false)
                } else {
                    Panel3DNote("c3d_image_part_hint")
                }
            }.kitSide(12).padding(.top, am ? 0 : 6)
        } else {
            Model3DTextureView(layerId: layerId)
        }
    }

    /// LUZ: a luz só deste objeto, a sombra, o interior e o atalho para o Ambiente 3D.
    private var lightTab: some View {
        VStack(alignment: .leading, spacing: 0) {
            AnyView(objectLightSection)
            AnyView(objectShadowSection)
            AmGroup("c3d_more", id: "panel3d.more", classicTitle: true) {
            objectExtras
            NavRow3D(glyph: CupertinoGlyph.Lightbulb, title: AureaText.t("s3d_env_title"), detail: am ? nil : AureaText.t("c3d_open_scene_hint"),
                     id: "panel3d.openScene") { finishEditing(); model.face3D = .scene }
                .padding(.top, am ? 0 : 2)
            }
        }
        .accessibilityElement(children: .contain).accessibilityIdentifier("panel3d.lightTab")
    }


    @ViewBuilder private var objectExtras: some View {
            if interior >= 0 {
                // MOSTRAR INTERIOR (dupla face): as faces de dentro com a mesma textura.
                Panel3DToggle(key: "ui3d_show_interior", on: interior == 1, id: "panel3d.interior") { value in
                    finishEditing()
                    _ = model.engine.setModelInterior(layerId, on: value)
                    refresh()
                }
            }
            if !isText && !isImage {
                Panel3DToggle(key: "c3d_unlit", on: model.engine.modelUnlitColors(layerId), id: "panel3d.material.unlit") { value in
                    guard model.selectedLayer?.locked != true else { return }
                    if model.engine.setModelUnlitColors(layerId, enabled: value) { refresh() }
                }
            }
    }

    private var isCartoon: Bool { isText && Int(number("style")) == 1 }
    private var isGlow: Bool { isText && Int(number("style")) == 2 }
    /// Cor de exibição (Cartoon e Halo): os acabamentos metálicos e realistas não se aplicam.
    private var isFlat: Bool { isCartoon || isGlow }
    /// O material pronto que está no texto, para a fileira marcar (-1: acabamento comum). Par do `readyPreset` do Kotlin.
    private var readyPreset: Int {
        if isGlow { return number("dropLength") > 0 ? 17 : 16 }
        if isCartoon { return number("toonSideAuto") < 0.5 && number("toonHighlight") <= 0 ? 15 : 14 }
        return -1
    }

    /// 2.0.0 HALO (par do Color3DPanel.kt `GlowColors`): a frente, o halo, a lateral e o
    /// bloco comprido na diagonal. Regra no motor.
    private var textGlowSection: some View {
        AmGroup("ui3d_tab_material", id: "text3d.material") {
            colorRow("panel_cor", key: "color", region: 0, height: 48)
                .accessibilityIdentifier("text3d.glow.front")
            colorRow("t3d_glow_color", key: "glowColor", region: 6)
                .accessibilityIdentifier("text3d.glow.color")
            colorRow("t3d_glow_edge", key: "glowEdgeColor", region: 7)
                .accessibilityIdentifier("text3d.glow.edge")
            textRow("t3d_glow_size", key: "glowSize", max: 2, reset: 0.75, gesture: "tamanho do halo")
                .accessibilityIdentifier("text3d.glow.size")
            textRow("t3d_glow_strength", key: "glowStrength", max: 1, reset: 0.75, gesture: "força do halo")
                .accessibilityIdentifier("text3d.glow.strength")
            textRow("t3d_drop_length", key: "dropLength", max: 20, reset: 0, gesture: "comprimento do bloco", step: 2)
                .accessibilityIdentifier("text3d.glow.length")
            Group {
                if number("dropLength") > 0 {
                    textRow("t3d_drop_angle", key: "dropAngle", max: 180, reset: 45, gesture: "direção do bloco",
                            step: 1, min: -180, factor: 1, unit: "°")
                        .accessibilityIdentifier("text3d.glow.angle")
                }
                toggleRow("t3d_glow_side", on: number("toonSideAuto") > 0.5) { set3D("toonSideAuto", value: $0 ? 1 : 0) }
                    .accessibilityIdentifier("text3d.glow.sideAuto")
                if number("toonSideAuto") < 0.5 {
                    colorRow("t3d_cartoon_side", key: "toonSideColor", region: 4)
                        .accessibilityIdentifier("text3d.glow.side")
                }
            }
        }
    }

    /// 0.5.4 CARTOON (par do Element3DPanel.kt Text3DCartoonSection): frente, lateral
    /// (automática = tom mais escuro), brilho e o contorno — cor e largura em px da
    /// composição, cada um com ◆ (trilha TrackProperty::Text3DOutline). Regra no motor.
    private var textCartoonSection: some View {
        let widthLook = outlineLook(4), colorLook = outlineLook(5)
        let width = outline.count >= 6 ? outline[0] : number("outlineWidth")
        let ink: [Float] = outline.count >= 6 ? [outline[1], outline[2], outline[3], 1] : colorValues("outlineColor")
        return VStack(alignment: .leading, spacing: 0) {
            AmGroup("ui3d_tab_material", id: "text3d.material") {
            colorRow("panel_cor", key: "color", region: 0, height: 48)
            toggleRow("t3d_cartoon_side_auto", on: number("toonSideAuto") > 0.5) { set3D("toonSideAuto", value: $0 ? 1 : 0) }
                .accessibilityIdentifier("text3d.cartoon.sideAuto")
            if number("toonSideAuto") < 0.5 {
                colorRow("t3d_cartoon_side", key: "toonSideColor", region: 4)
            }
            textRow("t3d_cartoon_highlight", key: "toonHighlight", max: 1, reset: 0.45, gesture: "brilho do cartoon")
                .accessibilityIdentifier("text3d.cartoon.highlight")
            }
            AmGroup("t3d_cartoon_outline_width", id: "text3d.cartoon.outline") {
            if am {
                AmColorRow(label: AureaText.t("panel_cor"), rgba: ink, tag: "text3d.cartoon.outlineColor", look: colorLook,
                           onKey: { toggleOutlineKey(1) }, onTap: { openOutlineColor(ink, keyed: colorLook != .none) })
            } else {
            HStack(spacing: 0) {
                row("t3d_cartoon_outline_color", height: 48) {
                    Button { openOutlineColor(ink, keyed: colorLook != .none) } label: {
                        ColorDot3D(rgba: ink)
                    }.buttonStyle(AureaPressStyle()).accessibilityLabel(AureaText.t("t3d_cartoon_outline_color"))
                }
                outlineKeyButton(colorLook, label: "t3d_cartoon_outline_color", id: "text3d.cartoon.outlineColor.key") { toggleOutlineKey(1) }
            }
            }
            HStack(alignment: .bottom, spacing: 0) {
                T3DRow(label: AureaText.t("t3d_cartoon_outline_width"), value: width, step: 0.5, range: 0...64, unit: "px", decimals: 1,
                       reset: 8, selected: selectedScalar == "outlineWidth", look: widthLook, toggleKey: { toggleOutlineKey(0) }, rowTag: "outlineWidth", keyTag: "text3d.cartoon.outlineWidth.key",
                       onSelect: { selectedScalar = "outlineWidth" },
                       onStart: { beginContinuous("largura do contorno") },
                       onValue: { setOutlineWidth($0, keyed: widthLook != .none, lazy: true) }, onEnd: finishEditing,
                       onCommit: { value in beginContinuous("largura do contorno"); setOutlineWidth(value, keyed: widthLook != .none, lazy: false); finishEditing() })
                    .accessibilityIdentifier("text3d.cartoon.outlineWidth")
                if !am { outlineKeyButton(widthLook, label: "t3d_cartoon_outline_width", id: "text3d.cartoon.outlineWidth.key") { toggleOutlineKey(0) } }
            }
            }
            note("t3d_cartoon_hint")
        }
    }

    /// ◆ de uma linha do material do texto 3D (0 não, 1 animada, 2 aqui; par do Android `text3dKeyLook`).
    private func materialLook(_ row: Int) -> KeyframeLook {
        guard materialKeys.count >= 16 else { return .none }
        return materialKeys[row] >= 1.5 ? .keyHere : materialKeys[row] >= 0.5 ? .animated : .none
    }
    private func keyedTextRow(_ label: String, key: String, reset: Float, gesture: String, row: Int, at: Int, id: String,
                              localized: Bool = false) -> AnyView {
        let look = materialLook(row)
        if am {
            return AnyView(textRow(label, key: key, max: 1, reset: reset, gesture: gesture, localized: localized,
                                   shown: look != .none ? materialKeys[at] : nil, look: look, keyTag: id,
                                   toggle: materialKeys.count >= 16 ? { toggleMaterialKey(UInt32(row)) } : nil))
        }
        return AnyView(HStack(alignment: .bottom, spacing: 0) {
            textRow(label, key: key, max: 1, reset: reset, gesture: gesture, localized: localized,
                    shown: look != .none ? materialKeys[at] : nil)
            if materialKeys.count >= 16 {
                outlineKeyButton(look, label: localized ? label : AureaText.t(label), id: id, localized: true) {
                    toggleMaterialKey(UInt32(row))
                }
            }
        })
    }
    private func keyedColorRow(_ title: String, key: String, region: UInt32, row: Int, at: Int, id: String) -> AnyView {
        let look = materialLook(row)
        let shown: [Float]? = look != .none ? [materialKeys[at], materialKeys[at + 1], materialKeys[at + 2], 1] : nil
        if am {
            return AnyView(colorRow(title, key: key, region: region, shown: shown, look: look,
                                    toggle: materialKeys.count >= 16 ? { toggleMaterialKey(UInt32(row)) } : nil))
        }
        return AnyView(HStack(spacing: 0) {
            colorRow(title, key: key, region: region, height: 48, shown: shown)
            if materialKeys.count >= 16 {
                outlineKeyButton(look, label: title, id: id) { toggleMaterialKey(UInt32(row)) }
            }
        })
    }
    private func toggleMaterialKey(_ row: UInt32) {
        finishEditing()
        _ = model.engine.toggleText3DMaterialKey(layerId, row: row)
        refresh()
    }
    private func outlineLook(_ index: Int) -> KeyframeLook {
        guard outline.count >= 6 else { return .none }
        return outline[index] >= 1.5 ? .keyHere : outline[index] >= 0.5 ? .animated : .none
    }
    private func outlineKeyButton(_ look: KeyframeLook, label: String, id: String, localized: Bool = false,
                                  action: @escaping () -> Void) -> some View {
        let verb = AureaText.t(look == .keyHere ? "panel_tirar_keyframe_daqui" : "panel_marcar_keyframe_aqui")
        return Button(action: action) { KeyframeDiamondIcon(look: look, enabled: true).frame(width: 44, height: 48) }
            .buttonStyle(.plain).accessibilityLabel(verb + " · " + (localized ? label : AureaText.t(label))).accessibilityIdentifier(id)
    }
    /// Sem ◆: a receita (o mesmo caminho atrasado das réguas). Com ◆: o keyframe no cabeçote (motor).
    private func setOutlineWidth(_ value: Float, keyed: Bool, lazy: Bool) {
        if keyed {
            applyPending()
            model.reportText3D(model.engine.setText3DOutline(layerId, param: 0, value: value))
            if outline.count >= 6 { outline[0] = value }
            model.refreshModel(force: true)
        } else if lazy {
            lazyNumber("outlineWidth", value)
        } else {
            model.reportText3D(model.engine.setText3D(forLayer: layerId, property: "outlineWidth", stringValue: nil, numberValue: value))
            refresh()
        }
    }
    private func openOutlineColor(_ initial: [Float], keyed: Bool) {
        beginContinuous("cor do contorno")
        let target = layerId
        model.colorSheet = ColorSheetRequest(title: AureaText.t("t3d_cartoon_outline_color"), initial: initial, onChange: { r, g, b, _ in
            guard layerId == target else { return }
            if keyed {
                _ = model.engine.setText3DOutline(target, param: 1, value: r)
                _ = model.engine.setText3DOutline(target, param: 2, value: g)
                _ = model.engine.setText3DOutline(target, param: 3, value: b)
                outline = model.engine.text3DOutline(target).map(\.floatValue)
                model.refreshModel(force: true)
            } else {
                let value: [Float] = [r, g, b, 1]
                text3D["outlineColor"] = value.map { NSNumber(value: $0) }
                schedule(.color(target, 5, value), delay: 0.09)
            }
        }, onDone: finishEditing)
    }
    private func toggleOutlineKey(_ group: UInt32) {
        finishEditing()
        _ = model.engine.toggleText3DOutlineKey(layerId, group: group)
        refresh()
    }

    // 1.1.6 (2242): o tipo aninhado destas seções estourava a pilha principal do iPhone ao
    // abrir Cor e preenchimento do texto 3D (recursão do runtime montando o tipo genérico).
    // AnyView corta o aninhamento em cada seção e linha com ◆.
    private var textColors: some View {
        VStack(alignment: .leading, spacing: 0) {
            // 1.1.6: ◆ do material (trilhas MaterialParam da malha). Com keyframe a linha mostra o
            // valor no cabeçote e a régua grava no keyframe (o motor segue a receita).
            AnyView(AmGroup("ui3d_tab_material", id: "text3d.material") {
            keyedColorRow("panel_cor", key: "color", region: 0, row: 0, at: 6, id: "text3d.material.color.key")
            if !bare {
                keyedTextRow("pn_t3d_metallic", key: "metallic", reset: 0, gesture: "metalico", row: 1, at: 9,
                             id: "text3d.material.metallic.key")
                keyedTextRow("pn_t3d_roughness", key: "roughness", reset: 0.35, gesture: "rugosidade", row: 2, at: 10,
                             id: "text3d.material.roughness.key")
            }
            textRow("pn_t3d_specular", key: "specular", max: 1, reset: 1, gesture: "especular")
            if am {
                AmChoiceRow(label: AureaText.t("ui3d_finish"), options: finishKeys.map { AureaText.t($0) }, selected: Int(number("surfaceFinish")),
                            tag: "text3d.finish") { set3D("surfaceFinish", value: Float($0)) }
            } else {
            Panel3DTitle("ui3d_finish")
            horizontal {
                ForEach(Array(finishKeys.enumerated()), id: \.offset) { item in
                    chip(item.element, on: Int(number("surfaceFinish")) == item.offset) {
                        set3D("surfaceFinish", value: Float(item.offset))
                    }
                }
            }
            }
            })
            AnyView(AmGroup("m3d_glow", id: "text3d.glow", classicTitle: true) {
            colorRow("m3d_glow_color", key: "emissive", region: 3)
            textRow("panel_intensidade", key: "emissiveStrength", max: 8, reset: 1, gesture: "forca da emissao", step: 2)
            })
            if am {
                AnyView(AmCard(AureaText.t("c3d_sides"), id: "text3d.regions", on: number("regionMaterials") > 0.5,
                               onSwitch: { set3D("regionMaterials", value: $0 ? 1 : 0) }) { sideRows })
            } else {
                toggleRow("c3d_sides", on: number("regionMaterials") > 0.5) { set3D("regionMaterials", value: $0 ? 1 : 0) }
                    .accessibilityIdentifier("text3d.regions")
                if number("regionMaterials") > 0.5 { sideRows }
            }
            if am { AnyView(MaterialLobeCards(layerId: layerId)) }
        }
    }
    /// Frente = a cor do material. Aqui vão o chanfro e a lateral.
    private var sideRows: some View {
            VStack(alignment: .leading, spacing: 0) {
                keyedColorRow("pn_t3d_region_bevel", key: "bevelColor", region: 2, row: 4, at: 12, id: "text3d.material.bevelColor.key")
                keyedTextRow(AureaText.t("pn_t3d_metallic") + " · " + AureaText.t("pn_t3d_region_bevel"), key: "bevelMetallic",
                             reset: 0, gesture: "metalico do chanfro", row: 5, at: 15, id: "text3d.material.bevelMetallic.key",
                             localized: true)
                keyedTextRow(AureaText.t("pn_t3d_roughness") + " · " + AureaText.t("pn_t3d_region_side"), key: "sideRoughness",
                             reset: 0.35, gesture: "rugosidade da lateral", row: 3, at: 11, id: "text3d.material.sideRoughness.key",
                             localized: true)
            }
    }

    private var textShapeTab: some View {
        VStack(alignment: .leading, spacing: 0) {
            envSection("ui3d_text", id: "text3d.text") {
                // 18/12/2026: a fonte atual à vista; alinhamento num controle segmentado.
                NavRow3D(glyph: CupertinoGlyph.Textformat, title: AureaText.t("t3d_font"), detail: currentFontName,
                         id: "text3d.font") { openFonts() }
                NavRow3D(glyph: CupertinoGlyph.Plus, title: AureaText.t("t3d_import_font"), id: "text3d.importFont") {
                    finishEditing()
                    let target = layerId
                    FontImportPicker.presentMultiple { urls in
                        // F11: 2+ variantes da mesma família → "Agrupar em uma pasta?".
                        FontPrefs.shared.offerGrouping(urls.compactMap { importFont($0, target: urls.count == 1 ? target : nil) })
                    }
                }
                choiceLine("panel_alinhamento", ["panel_esquerda", "panel_centro", "panel_direita"].map { AureaText.t($0) },
                           selected: Int(number("alignment")), id: "text3d.align") { set3D("alignment", value: Float($0)) }
            }
            textPathSections
            if number("tubular") <= 0.5 {
                envSection("ui3d_extrusion", id: "text3d.extrusion") {
                    // 100 % = a altura da letra (a malha é gerada de novo a cada passo).
                    textRow("pn_depth", key: "depth", max: 3, reset: 0.25, gesture: "profundidade do texto 3D")
                    note("ui3d_depth_hint")
                }
                // O chanfro é GEOMETRIA: frente/fundo recuados e o anel do chanfro.
                envSection("pn_t3d_bevel", id: "text3d.bevel", on: number("bevel") > 0.5, onSwitch: { set3D("bevel", value: $0 ? 1 : 0) }) {
                    textRow("pn_t3d_bevel_width", key: "bevelWidth", max: 0.2, reset: 0.02, gesture: "chanfro", step: 0.05, decimals: 1)
                    textRow("pn_t3d_bevel_depth", key: "bevelDepth", max: 0.2, reset: 0.02, gesture: "chanfro", step: 0.05, decimals: 1)
                    textRow("pn_t3d_bevel_roundness", key: "bevelRoundness", max: 1, reset: 1, gesture: "arredondamento")
                    choiceLine("pn_t3d_bevel_segments", Self.bevelSegments.map { "\($0)" },
                               selected: Self.bevelSegments.firstIndex(of: Int(number("bevelSegments"))) ?? -1,
                               id: "text3d.bevelSegments") { set3D("bevelSegments", value: Float(Self.bevelSegments[$0])) }
                }
            }
            actionCard("ui3d_deform_letters") {
                finishEditing()
                let type = fxEffectTypeId("aurea.text3d.layout")
                let target = layerId
                if !model.effects.contains(where: { $0.typeId == type }) {
                    model.mutate { $0.addEffect(type, toLayer: target, at: UInt32.max) }
                }
                model.openPanel(.effects)
            }
            .kitSide(10).padding(.top, am ? 6 : 12)
            Explode3DCard(layerId: layerId, beforeAction: finishEditing).kitSide(10)
            Scene3DToolsCard(layerId: layerId, beforeAction: finishEditing).kitSide(10)
        }
    }
    /// Uma escolha entre poucas opções: segmentos no visual antigo, a linha do Alight Motion no novo.
    @ViewBuilder private func choiceLine(_ title: String, _ options: [String], selected: Int, id: String, pick: @escaping (Int) -> Void) -> some View {
        if am { AmChoiceRow(label: AureaText.t(title), options: options, selected: selected, tag: id, onPick: pick) }
        else { ChoiceLine3D(title: AureaText.t(title)) { Segment3D(options: options, selected: selected, id: id, onPick: pick) } }
    }
    /// Segmentos do chanfro oferecidos (texto e imagem 3D).
    private static let bevelSegments = [1, 2, 3, 5, 8]
    /// Nome da fonte do texto 3D (o arquivo sem a extensão) ou "Fonte padrão".
    private var currentFontName: String {
        let path = text3D["fontPath"] as? String ?? ""
        guard !path.isEmpty else { return AureaText.t("t3d_default_font") }
        let file = path.split(whereSeparator: { $0 == "/" || $0 == "\\" || $0 == ":" }).last.map(String.init) ?? path
        return (file as NSString).deletingPathExtension
    }

    private var textPathSections: some View {
        VStack(alignment: .leading, spacing: 0) {
            envSection("t3d_helix_layout", hint: "t3d_helix_hint", id: "text3d.helix",
                       on: number("helix") > 0.5, onSwitch: { set3D("helix", value: $0 ? 1 : 0) }) {
                textRow("t3d_helix_radius", key: "helixRadius", max: 24, reset: 2.25, gesture: "raio da hélice",
                        step: 5, min: 0.25)
                textRow("t3d_helix_turns", key: "helixTurns", max: 8, reset: 1.5, gesture: "voltas da hélice",
                        step: 0.1, decimals: 2, min: 0.25, factor: 1, unit: "")
                textRow("t3d_helix_pitch", key: "helixPitch", max: 12, reset: 1.1, gesture: "altura por volta",
                        step: 5, min: -12)
                textRow("t3d_helix_phase", key: "helixPhase", max: 360, reset: 0, gesture: "ângulo inicial",
                        step: 3, min: -360, factor: 1, unit: "°")
            }
            envSection("t3d_tube_style", id: "text3d.tube", on: number("tubular") > 0.5,
                       onSwitch: { set3D("tubular", value: $0 ? 1 : 0) }) {
                textRow("t3d_tube_radius", key: "tubeRadius", max: 0.25, reset: 0.045, gesture: "raio do tubo",
                        step: 0.2, decimals: 1, min: 0.008)
            }
        }
    }

    // --- Imagem 3D (PNG para 3D) ------------------------------------------------
    // Índices: scene3d::image3d_to_fields (Image3DField no Android).

    /// Uma face por vez (a cor da frente é a própria foto, então ela só tem as réguas).
    private var imageColors: some View {
        AmGroup("ui3d_tab_material", id: "image3d.material") {
            // 18/12/2026: as faces no mesmo seletor do material (a frente é a própria foto: bola branca).
            MaterialPickerView(
                title: AureaText.t("mat3d_face"),
                options: ["image3d_front", "pn_t3d_region_side", "pn_t3d_region_bevel", "image3d_back"].enumerated().map { item in
                    let at = [-1, 9, 14, 19][item.offset]
                    return MaterialOption(id: item.offset, label: AureaText.t(item.element), image: nil,
                                          fallback: at < 0 ? .white : AureaColorSpace.color([imageNumber(at), imageNumber(at + 1), imageNumber(at + 2), 1]),
                                          tag: "image3d.face.\(item.offset)")
                },
                selected: imageFace, tag: "image3d.facePicker") { finishEditing(); imageFace = $0 }
            if imageFace == 0 {
                imageRow("pn_t3d_metallic", field: 7, max: 1, reset: 0, gesture: "metalico da frente")
                imageRow("pn_t3d_roughness", field: 8, max: 1, reset: 0.45, gesture: "rugosidade da frente")
            } else {
                let at = [0, 9, 14, 19][imageFace]
                if am {
                    AmColorRow(label: AureaText.t("panel_cor"), rgba: [imageNumber(at), imageNumber(at + 1), imageNumber(at + 2), 1],
                               tag: "image3d.color") { openImageColor(at: at) }
                } else {
                row("panel_cor", height: 48) {
                    Button { openImageColor(at: at) } label: {
                        ColorDot3D(rgba: [imageNumber(at), imageNumber(at + 1), imageNumber(at + 2), 1])
                    }.buttonStyle(AureaPressStyle()).accessibilityLabel(AureaText.t("panel_cor"))
                }
                }
                imageRow("pn_t3d_metallic", field: at + 3, max: 1, reset: 0, gesture: "metalico da imagem 3D")
                imageRow("pn_t3d_roughness", field: at + 4, max: 1, reset: 0.35, gesture: "rugosidade da imagem 3D")
            }
        }
    }

    private var imageShapeTab: some View {
        VStack(alignment: .leading, spacing: 0) {
            envSection("ui3d_extrusion", id: "image3d.extrusion") {
                imageRow("pn_depth", field: 0, max: 2, reset: 0.14, gesture: "profundidade da imagem 3D")
                note("image3d_depth_hint")
            }
            envSection("image3d_silhouette", id: "image3d.silhouette") {
                imageRow("image3d_threshold", field: 1, max: 0.95, reset: 0.5, gesture: "corte do alfa")
                note("image3d_threshold_hint")
            }
            envSection("pn_t3d_bevel", id: "image3d.bevel", on: imageNumber(2) > 0.5, onSwitch: { on in setImage { $0[2] = on ? 1 : 0 } }) {
                imageRow("pn_t3d_bevel_width", field: 3, max: 0.1, reset: 0.012, gesture: "chanfro", step: 0.05, decimals: 1)
                imageRow("pn_t3d_bevel_depth", field: 4, max: 0.1, reset: 0.012, gesture: "chanfro", step: 0.05, decimals: 1)
                imageRow("pn_t3d_bevel_roundness", field: 5, max: 1, reset: 1, gesture: "arredondamento")
                choiceLine("pn_t3d_bevel_segments", Self.bevelSegments.map { "\($0)" },
                           selected: Self.bevelSegments.firstIndex(of: Int(imageNumber(6))) ?? -1,
                           id: "image3d.bevelSegments") { i in setImage { $0[6] = Float(Self.bevelSegments[i]) } }
            }
        }
    }

    private func imageRow(_ label: String, field: Int, max: Float, reset: Float, gesture: String,
                          step: Float = 0.5, decimals: Int = 0) -> some View {
        let key = "image3d.\(field)"
        return T3DRow(label: AureaText.t(label), value: imageNumber(field) * 100, step: step, range: 0...(max * 100),
               unit: "%", decimals: decimals, reset: reset * 100, selected: selectedScalar == key, rowTag: key, onSelect: { selectedScalar = key },
               onStart: { beginContinuous(gesture) }, onValue: { value in lazyImage { $0[field] = value / 100 } }, onEnd: finishEditing,
               onCommit: { value in beginContinuous(gesture); lazyImage { $0[field] = value / 100 }; finishEditing() })
    }
    private func imageNumber(_ index: Int) -> Float { image3D.indices.contains(index) ? image3D[index] : 0 }
    private func lazyImage(_ change: (inout [Float]) -> Void) {
        guard !image3D.isEmpty else { return }
        change(&image3D)
        schedule(.image(layerId, image3D), delay: 0.09)
    }
    private func setImage(_ change: (inout [Float]) -> Void) {
        finishEditing()
        guard !image3D.isEmpty else { return }
        change(&image3D)
        let engine = model.engine, id = layerId, values = image3D.map { NSNumber(value: $0) }
        rebuildAll { engine.setImage3D(id, values: values) }
    }
    private func openImageColor(at: Int) {
        beginContinuous("cor da imagem 3D")
        let target = layerId
        model.colorSheet = ColorSheetRequest(title: AureaText.t("ds_cor"), initial: [imageNumber(at), imageNumber(at + 1), imageNumber(at + 2), 1], onChange: { r, g, b, _ in
            guard layerId == target else { return }
            lazyImage { $0[at] = r; $0[at + 1] = g; $0[at + 2] = b }
        }, onDone: finishEditing)
    }

    /// Linha de valor do texto 3D (por padrão 1 = 100 %): arrasto em passos leves (a
    /// malha acompanha), um passo de desfazer por gesto; teclado e ↺ gravam.
    private func textRow(_ label: String, key: String, max: Float, reset: Float, gesture: String,
                         step: Float = 0.5, decimals: Int = 0, localized: Bool = false, min: Float = 0,
                         factor: Float = 100, unit: String = "%", shown: Float? = nil,
                         look: KeyframeLook = .none, keyTag: String? = nil, toggle: (() -> Void)? = nil) -> some View {
        return T3DRow(label: localized ? label : AureaText.t(label), value: (shown ?? number(key)) * factor, step: step, range: (min * factor)...(max * factor),
               unit: unit, decimals: decimals, reset: reset * factor, selected: selectedScalar == key,
               look: look, toggleKey: toggle, rowTag: key, keyTag: keyTag, onSelect: { selectedScalar = key },
               onStart: { beginContinuous(gesture) }, onValue: { lazyNumber(key, $0 / factor) }, onEnd: finishEditing,
               onCommit: { value in beginContinuous(gesture); lazyNumber(key, value / factor); finishEditing() })
    }

    // --- Luz e cena -----------------------------------------------------------

    /// SOMBRA do objeto: projeta e recebe. Par do Android: `ObjectShadowSection`.
    @ViewBuilder private var objectShadowSection: some View {
        if !isCamera && shadows.count == 2 {
            AmGroup("m3d_tab_shadow", id: "panel3d.shadow", classicTitle: true) {
            Panel3DToggle(key: "pn_t3d_cast_shadow", on: shadows[0] > 0.5, id: "panel3d.shadow.cast") { value in
                finishEditing()
                _ = model.engine.setModelShadows(layerId, cast: value, receive: shadows[1] > 0.5)
                refresh()
            }
            Panel3DToggle(key: "pn_t3d_receive_shadow", on: shadows[1] > 0.5, id: "panel3d.shadow.receive") { value in
                finishEditing()
                _ = model.engine.setModelShadows(layerId, cast: shadows[0] > 0.5, receive: value)
                refresh()
            }
            }
        }
    }

    private typealias LightSource = (own: Bool, studio: Int, hdr: Bool)
    /// De onde vem a luz do objeto: a da cena, um estúdio pronto (1..5) ou a imagem 360° dele.
    private var objectLightSource: LightSource {
        guard objectEnvironment.count >= 5 else { return (false, 0, false) }
        let own = objectNumber(0) >= 0.5
        let asset = UInt64(bitPattern: objectEnvironment[1].int64Value)
        // Estúdio pronto: a chave "STUD" + o número do estúdio (1..5) no lugar do asset.
        let studio = own && (asset & 0xFFFF_FFFF_0000_0000) == objectStudioKey ? Int(asset & 0xFFFF_FFFF) : 0
        return (own, studio, own && studio == 0 && asset != 0)
    }
    private func objectLightName(_ source: LightSource) -> String {
        if !source.own { return AureaText.t("s3d_light_scene") }
        if source.hdr || !studioLightKeys.indices.contains(source.studio) { return AureaText.t("s3d_light_yours") }
        return AureaText.t(studioLightKeys[source.studio])
    }
    private func objectLightCards(_ source: LightSource) -> some View {
        SceneCardRow {
            SceneCardTile(label: AureaText.t("s3d_light_scene"), glyph: CupertinoGlyph.Cube, on: !source.own, id: "panel3d.objlight.scene",
                          width: SceneCardTile.rowWidth) { if source.own { finishEditing(); setObjectEnvironment(0) } }
            ForEach(1..<studioLightKeys.count, id: \.self) { i in
                SceneCardTile(label: AureaText.t(studioLightKeys[i]), kind: .light, index: i, on: source.studio == i, id: "panel3d.objlight.\(i)",
                              width: SceneCardTile.rowWidth) { if source.studio != i { finishEditing(); setObjectStudio(i) } }
            }
            // Acesa, toca de novo para trocar a imagem.
            SceneCardTile(label: AureaText.t("s3d_light_yours"), glyph: CupertinoGlyph.Photo, on: source.hdr, id: "panel3d.objlight.hdr",
                          width: SceneCardTile.rowWidth) { finishEditing(); pickSceneHdri(model, object: layerId) }
        }
    }

    /// LUZ DO OBJETO (v76; par do Android `ObjectLightSection`): a luz que ilumina e REFLETE só
    /// este objeto — a da cena, um estúdio ou uma imagem 360° própria —, em cartões.
    @ViewBuilder private var objectLightSection: some View {
        if !isCamera && objectEnvironment.count >= 5 {
            let source = objectLightSource
            let own = source.own
            AmGroup("m3d_obj_light", id: "env3d.objectLight", classicTitle: true) {
            objectLightCards(source)
            if own {
                // 1.1.6: cada régua com ◆ (TrackProperty::ObjectLight). O giro e a altura giram o
                // mapa inteiro: a luz principal e os reflexos andam juntos. Regra no motor.
                objectLightRow(0, key: "panel_intensidade", value: lightValue(0, objectNumber(2)) * 100,
                               range: 0...2000, unit: "%", reset: 100, scale: 100, id: "panel3d.objlight.intensity")
                objectLightRow(1, key: "pn_env_rotate_light", value: lightValue(1, objectNumber(3)),
                               range: -360...360, unit: "°", reset: 0, scale: 1, id: "panel3d.objlight.rotation")
                objectLightRow(3, key: "m3d_obj_light_elevation", value: lightValue(3, 0),
                               range: -90...90, unit: "°", reset: 0, scale: 1, id: "panel3d.objlight.elevation")
                objectLightRow(2, key: "s3d_brightness", value: lightValue(2, objectNumber(4)) * 100,
                               range: 5...400, unit: "%", reset: 100, scale: 100, id: "panel3d.objlight.exposure")
            }
            }
        }
    }

    private func lightValue(_ param: Int, _ fallback: Float) -> Float {
        objectLight.count >= 8 ? objectLight[param] : fallback
    }
    private func lightLook(_ param: Int) -> KeyframeLook {
        guard objectLight.count >= 8 else { return .none }
        let state = objectLight[4 + param]
        return state >= 1.5 ? .keyHere : state >= 0.5 ? .animated : .none
    }
    /// Régua da luz do objeto com o ◆ ao lado (par do Android `EnvValueRow` com keyframe).
    private func objectLightRow(_ param: Int, key: String, value: Float, range: ClosedRange<Float>, unit: String,
                                reset: Float, scale: Float, id: String) -> some View {
        HStack(alignment: .bottom, spacing: 0) {
            sceneRow(key, value: value, range: range, unit: unit, reset: reset, gesture: "luz do objeto",
                     look: lightLook(param), toggle: { toggleObjectLightKey(UInt32(param)) }) { v in
                setObjectLightParam(UInt32(param), v / scale)
            }.accessibilityIdentifier(id)
            if !am { outlineKeyButton(lightLook(param), label: key, id: id + ".key") { toggleObjectLightKey(UInt32(param)) } }
        }
    }
    private func setObjectLightParam(_ param: UInt32, _ value: Float) {
        _ = model.engine.setObjectLight(layerId, param: param, value: value)
        objectLight = model.engine.objectLight(layerId).map(\.floatValue)
        objectEnvironment = model.engine.objectEnvironment(forLayer: layerId)
        model.refreshModel(force: true)
    }
    private func toggleObjectLightKey(_ param: UInt32) {
        finishEditing()
        _ = model.engine.toggleObjectLightKey(layerId, param: param)
        refresh()
    }

    /// TEXTURA do material `material` (0.3.6; par do Android: `MaterialTextureRow`):
    /// a bola do motor (com a textura nova) e o que cobre o material agora — o
    /// mapa do modelo, uma imagem ou uma camada da timeline — com Arquivo ·
    /// Timeline · Remover. `allowFile` falso na forma 3D (a imagem do arquivo ela
    /// já escolhe na linha "Imagem" da parte).
    /// `thumb`: a MESMA bola das fichas acima (mesma chave e revisão no
    /// MaterialThumbStore — revisões diferentes na mesma chave se pediriam sem fim).
    private func materialTextureRow(_ material: UInt32, thumb: UIImage?, fallback: Color, allowFile: Bool = true) -> some View {
        let info = model.engine.materialTexture(layerId, material: material)
        let kind = (info["kind"] as? NSNumber)?.intValue ?? 0
        let name = info["name"] as? String ?? ""
        let value: String = kind == 1 ? AureaText.t("env3d_texture_image")
            : kind == 2 ? AureaText.t("env3d_texture_layer_value", name.isEmpty ? AureaText.t("env3d_layer_unnamed") : name)
            : AureaText.t("env3d_texture_original")
        let fromFile = { finishEditing(); materialTextureTarget = material; pickingTextTexture = true }
        let remove = {
            finishEditing()
            _ = model.engine.clearMaterialTexture(layerId, material: material)
            refresh()
        }
        if am {
            return AnyView(VStack(spacing: 0) {
                if allowFile {
                    AmNavRow(glyph: CupertinoGlyph.Photo, label: AureaText.t("env3d_texture_from_file"), tag: "panel3d.texture.file",
                             value: kind == 1 ? value : nil, action: fromFile)
                }
                AmNavRow(glyph: CupertinoGlyph.SquareOnSquare, label: AureaText.t("env3d_texture_from_timeline"), tag: "panel3d.texture.timeline",
                         value: kind == 2 ? value : nil) { chooseTextureLayer(material) }
                if kind != 0 {
                    AmNavRow(glyph: CupertinoGlyph.Trash, label: AureaText.t("env3d_texture_remove"), tag: "panel3d.texture.remove",
                             chevron: false, action: remove)
                }
            }
            .accessibilityElement(children: .contain)
            .accessibilityIdentifier("panel3d.texture.\(material)"))
        }
        return AnyView(VStack(alignment: .leading, spacing: 4) {
            HStack(spacing: 12) {
                MaterialBallView(image: thumb, fallback: fallback, size: 44)
                VStack(alignment: .leading, spacing: 1) {
                    Text(AureaText.t("env3d_texture")).font(.aurea(size: PanelMetrics.label, weight: .semibold)).foregroundStyle(AureaColors.text)
                    Text(value).font(.aurea(size: PanelMetrics.note)).foregroundStyle(kind != 0 ? AureaColors.accent : AureaColors.muted)
                        .lineLimit(1).truncationMode(.middle)
                }
                Spacer(minLength: 0)
            }
            .frame(minHeight: 56)
            .accessibilityElement(children: .ignore)
            .accessibilityLabel(AureaText.t("env3d_texture_desc", Int(material) + 1) + ": " + value)
            HStack(spacing: 8) {
                if allowFile {
                    envChoice(AureaText.t("env3d_texture_from_file"), on: false, id: "panel3d.texture.file", action: fromFile)
                }
                envChoice(AureaText.t("env3d_texture_from_timeline"), on: kind == 2, id: "panel3d.texture.timeline") {
                    chooseTextureLayer(material)
                }
                if kind != 0 {
                    envChoice(AureaText.t("env3d_texture_remove"), on: false, id: "panel3d.texture.remove", action: remove)
                }
            }
        }
        .padding(.top, 6)
        .accessibilityElement(children: .contain)
        .accessibilityIdentifier("panel3d.texture.\(material)"))
    }

    /// As camadas que podem cobrir o material (o motor filtra: nunca o próprio
    /// objeto nem o que mora na cena 3D), na folha de ações.
    private func chooseTextureLayer(_ material: UInt32) {
        finishEditing()
        let target = layerId
        let ids = model.engine.materialTextureLayers(target).map(\.int64Value)
        let names = Dictionary(model.editingLayers.map { ($0.id, $0.name) }, uniquingKeysWith: { first, _ in first })
        let actions = ids.map { id in
            SheetAction(names[id].flatMap { $0.isEmpty ? nil : $0 } ?? AureaText.t("env3d_layer_unnamed")) {
                guard model.primarySelection == target else { return }
                if !model.engine.setMaterialTextureLayer(target, material: material, source: id) {
                    model.toast = AureaText.t("env3d_texture_error")
                }
                refresh()
            }
        }
        model.actionSheet = ActionSheetRequest(title: AureaText.t("env3d_texture_layer_title"),
            message: AureaText.t(ids.isEmpty ? "env3d_texture_no_layers" : "env3d_texture_layer_hint"), actions: actions)
    }

    // --- Peças do Ambiente (medidas de PanelMetrics: título 15, rótulo 13, nota 12, chip 36/14, toque 44) ---

    /// Seção do painel: uma faixa de 43 pt com a seta, o título e, se a seção liga e
    /// desliga, o interruptor. Tocar recolhe; os controles ficam soltos embaixo dela.
    @ViewBuilder private func envSection<Content: View>(_ title: String, hint: String? = nil, id: String, startsClosed: Bool = false,
                                           on: Bool? = nil, onSwitch: ((Bool) -> Void)? = nil,
                                           @ViewBuilder content: @escaping () -> Content) -> some View {
        if am { AnyView(AmCard(AureaText.t(title), id: id, startOpen: !startsClosed, on: on, onSwitch: onSwitch, content: content)) }
        else { classicSection(title, hint: hint, id: id, startsClosed: startsClosed, on: on, onSwitch: onSwitch, content: content) }
    }
    private func classicSection<Content: View>(_ title: String, hint: String?, id: String, startsClosed: Bool,
                                               on: Bool?, onSwitch: ((Bool) -> Void)?,
                                               @ViewBuilder content: () -> Content) -> some View {
        let open = flippedSections.contains(title) == startsClosed
        return VStack(alignment: .leading, spacing: 0) {
            // 18/12/2026: título pequeno em maiúsculas, sem a faixa; seta só com a seção ligada
            // (par do Android `Section3DHeader`, Panel3DStyle.kt).
            HStack(spacing: 8) {
                Text(AureaText.t(title).uppercased()).font(.aurea(size: 11, weight: .bold)).tracking(0.8)
                    .foregroundStyle(on == false ? AureaColors.muted.opacity(0.7) : AureaColors.muted).lineLimit(1)
                    .frame(maxWidth: .infinity, alignment: .leading)
                if let on, let onSwitch {
                    Toggle(AureaText.t(title), isOn: Binding(get: { on }, set: { onSwitch($0) }))
                        .labelsHidden().tint(AureaColors.accent).accessibilityIdentifier("\(id).switch")
                }
                if on != false {
                    CupertinoGlyph.text(CupertinoGlyph.ChevronRight, size: 11, color: AureaColors.muted)
                        .rotationEffect(.degrees(open ? 90 : 0))
                }
            }
            .padding(.horizontal, 12).frame(minHeight: 44)
            .padding(.top, 10)
            .contentShape(Rectangle())
            .onTapGesture {
                withAnimation(.easeInOut(duration: 0.3)) {
                    if flippedSections.contains(title) { flippedSections.remove(title) } else { flippedSections.insert(title) }
                }
            }
            .accessibilityAddTraits([.isHeader, .isButton])
            if open && on != false {
                VStack(alignment: .leading, spacing: 0) {
                    if let hint {
                        HStack(alignment: .top, spacing: 6) {
                            CupertinoGlyph.text(CupertinoGlyph.InfoCircle, size: 14, color: AureaColors.muted)
                            Text(AureaText.t(hint)).font(.aurea(size: PanelMetrics.note)).lineSpacing(2).foregroundStyle(AureaColors.muted)
                                .fixedSize(horizontal: false, vertical: true)
                        }.padding(.bottom, 4)
                    }
                    content()
                }
                .padding(.horizontal, 10).padding(.vertical, 2)
                .frame(maxWidth: .infinity, alignment: .leading)
            }
        }
        .accessibilityElement(children: .contain)
        .accessibilityIdentifier(id)
    }
    /// Ficha de escolha: 36 de desenho, 44 de toque; "selecionado" para o VoiceOver.
    private func envChoice(_ label: String, on: Bool, id: String, action: @escaping () -> Void) -> some View {
        Button(action: action) {
            Text(label).font(.aurea(size: 12.5, weight: on ? .semibold : .regular))
                .foregroundStyle(on ? AureaColors.accent : AureaColors.text).lineLimit(1)
                .padding(.horizontal, 10).frame(minHeight: 30)
                .background(on ? AureaColors.accentDim : AureaColors.chip, in: RoundedRectangle(cornerRadius: 5))
                .frame(minHeight: PanelMetrics.touch).contentShape(Rectangle())
        }
        .buttonStyle(AureaPressStyle(shrink: 1))
        .accessibilityAddTraits(on ? [.isSelected] : [])
        .accessibilityIdentifier(id)
    }
    /// PARTES do objeto 3D (Element3DPanel.kt `PartsTab`): escolher a parte e
    /// pôr um efeito nela. Os ajustes e keyframes ficam no painel de Efeitos.
    @ViewBuilder private var partsTab: some View {
        let names = isShape ? [] : model.engine.modelPartNames(layerId, includeJoints: true)
        if am { AnyView(amParts(names)) } else {
        VStack(alignment: .leading, spacing: 0) {
            ModelPlaceRow(layerId: layerId)
            partEffectCard("aurea.3d.spacing", name: "fx3d_name_spacing", detail: "fx3d_desc_spacing", wholeModel: true)
                .accessibilityIdentifier("panel3d.fx.spacing")
            if !isShape && !names.isEmpty {
                // O modelo importado tem as abas Textura e Animação; isto sobra para um objeto 3D
                // sem forma pronta que não é modelo importado (par do Android).
                Parts3DEditor(layerId: layerId, names: names, animationOnly: true)
                gap(8)
                Explode3DCard(layerId: layerId, beforeAction: finishEditing)
                Scene3DToolsCard(layerId: layerId, beforeAction: finishEditing)
            } else {
            if isShape {
                Shape3DPanelSection(layerId: layerId, page: .shape)
            }
            gap(6)
            note("fx3d_parts_hint")
            gap(8)
            partEffectCard("aurea.3d.part_transform", name: "fx3d_name_part_transform", detail: "fx3d_desc_part_transform")
            partEffectCard("aurea.3d.part_hide", name: "fx3d_name_part_hide", detail: "fx3d_desc_part_hide")
            partEffectCard("aurea.3d.part_texture", name: "fx3d_name_part_texture", detail: "fx3d_desc_part_texture")
            Explode3DCard(layerId: layerId, beforeAction: finishEditing)
            Scene3DToolsCard(layerId: layerId, beforeAction: finishEditing)
            }
            if isShape {
                shapeLayoutButton
                // Animações prontas por parte (entrada/saída/loop).
                Text3DAnimSection(layerId: layerId, parts: true)
            }
        }
        }
    }
    /// Jeito do Alight Motion: as partes em cima, os efeitos delas num cartão recolhido.
    private func amParts(_ names: [String]) -> some View {
        VStack(alignment: .leading, spacing: 0) {
            ModelPlaceRow(layerId: layerId)
            if isShape {
                Shape3DPanelSection(layerId: layerId, page: .shape)
                Text3DAnimSection(layerId: layerId, parts: true)
            } else if !names.isEmpty {
                Parts3DEditor(layerId: layerId, names: names, animationOnly: true)
            }
            Scene3DToolsCard(layerId: layerId, beforeAction: finishEditing)
            AmCard(AureaText.t("panel_efeitos"), id: "panel3d.partEffects", startOpen: false) {
                if isShape || names.isEmpty {
                    partEffectRow("aurea.3d.part_transform", "fx3d_name_part_transform")
                    partEffectRow("aurea.3d.part_hide", "fx3d_name_part_hide")
                    partEffectRow("aurea.3d.part_texture", "fx3d_name_part_texture")
                }
                partEffectRow("aurea.3d.spacing", "fx3d_name_spacing", wholeModel: true)
                if isShape { AmNavRow(label: AureaText.t("shape3d_layout_effect"), tag: "panel3d.fx.layout") { addWholeEffect("aurea.shape3d.layout") } }
                Explode3DCard(layerId: layerId, beforeAction: finishEditing)
            }
        }
    }
    private func partEffectRow(_ key: String, _ name: String, wholeModel: Bool = false) -> some View {
        AmNavRow(label: AureaText.t(name), tag: "panel3d.fx.\(key.replacingOccurrences(of: "aurea.3d.", with: ""))") {
            if wholeModel { addWholeEffect(key) } else { addPart(key) }
        }
    }
    /// Efeito do objeto inteiro (uma vez por camada); já aplicado, só abre os Efeitos.
    private func addWholeEffect(_ key: String) {
        finishEditing()
        let type = fxEffectTypeId(key)
        if !model.effects.contains(where: { $0.typeId == type }) { model.addCatalogEffect(type, layers: [layerId]) }
        model.openPanel(.effects)
    }
    private func addPart(_ key: String) {
        finishEditing()
        let part = isShape ? max(0, Shape3DState.shared.part(model)) : modelPart
        if model.addPartEffect(key, part: part) { model.openPanel(.effects) }
    }

    private func partEffectCard(_ key: String, name: String, detail: String, wholeModel: Bool = false) -> some View {
        Button { if wholeModel { addWholeEffect(key) } else { addPart(key) } } label: {
            VStack(alignment: .leading, spacing: 2) {
                Text(AureaText.t(name)).font(.aurea(size: 14, weight: .semibold)).foregroundStyle(AureaColors.text)
                Text(AureaText.t(detail)).font(.aurea(size: 12)).foregroundStyle(AureaColors.muted)
                    .fixedSize(horizontal: false, vertical: true)
            }
            .frame(maxWidth: .infinity, alignment: .leading)
            .padding(.horizontal, 14).padding(.vertical, 11)
            .background(AureaColors.chip, in: RoundedRectangle(cornerRadius: 12))
        }
        .buttonStyle(AureaPressStyle())
        .padding(.bottom, 6)
        .accessibilityIdentifier("panel3d.fx.\(key.replacingOccurrences(of: "aurea.3d.", with: ""))")
    }

    /// Linha de valor da cena/ambiente: um passo de desfazer por arrasto (quando há `gesture`).
    private func sceneRow(_ key: String, value: Float, range: ClosedRange<Float>, unit: String, reset: Float,
                          gesture: String?, step: Float = 1, decimals: Int = 0,
                          look: KeyframeLook = .none, keyTag: String? = nil, toggle: (() -> Void)? = nil,
                          onValue: @escaping (Float) -> Void) -> some View {
        T3DRow(label: AureaText.t(key), value: value, step: step, range: range, unit: unit, decimals: decimals, reset: reset,
               selected: selectedScalar == key, look: look, toggleKey: toggle, rowTag: key, keyTag: keyTag, onSelect: { selectedScalar = key },
               onStart: { if let gesture { beginContinuous(gesture) } }, onValue: onValue,
               onEnd: { if gesture != nil { finishEditing() } },
               onCommit: { v in if let gesture { beginContinuous(gesture) }; onValue(v); if gesture != nil { finishEditing() } })
    }

    // --- Peças comuns ---------------------------------------------------------

    /// Explicação de um ajuste: no fluxo novo a linha fala por si (par do `KitNote`).
    @ViewBuilder private func note(_ key: String) -> some View {
        if !am {
            Text(AureaText.t(key)).font(.aurea(size: 12)).lineSpacing(2)
                .foregroundStyle(AureaColors.muted).fixedSize(horizontal: false, vertical: true)
        }
    }
    private func gap(_ height: CGFloat) -> some View { Spacer().frame(height: height) }
    private func actionCard(_ key: String, action: @escaping () -> Void) -> some View {
        // 18/12/2026: linha com ícone e seta, como as do resto do painel 3D.
        NavRow3D(glyph: CupertinoGlyph.WandStars, title: AureaText.t(key), id: "action.\(key)", action: action)
    }
    /// Bola de um material pronto do texto 3D (não depende do projeto).
    private func presetThumb(_ index: Int) -> UIImage? {
        let key = "p:\(index)"
        let engine = model.engine
        thumbs.request(key, revision: 0) { engine.text3DPresetPreview(UInt32(index), size: materialThumbSide) }
        return thumbs.image(key)
    }
    /// Bola do material `id` (na forma 3D, da parte): pedida de novo quando o modelo muda (a anterior
    /// fica na tela até a nova chegar). Mesma chave e revisão de Model3DColorView e Shape3DPanelSection.
    private func layerMaterialThumb(_ id: UInt32) -> UIImage? {
        let key = "m:\(layerId):\(id)"
        let engine = model.engine, target = layerId
        thumbs.request(key, revision: model.status.modelRevision) {
            engine.materialPreview(target, material: id, size: materialThumbSide)
        }
        return thumbs.image(key)
    }
    @ViewBuilder private func toggleRow(_ key: String, on: Bool, onChange: @escaping (Bool) -> Void) -> some View {
        if am { AmToggleRow(label: AureaText.t(key), on: on, onChange: onChange) } else { classicToggle(key, on: on, onChange: onChange) }
    }
    private func classicToggle(_ key: String, on: Bool, onChange: @escaping (Bool) -> Void) -> some View {
        HStack(spacing: 0) {
            Text(AureaText.t(key)).font(.aurea(size: 14, weight: .semibold)).foregroundStyle(AureaColors.text)
                .frame(maxWidth: .infinity, alignment: .leading)
            AureaToggle(checked: on, onCheckedChange: onChange)
        }
        .frame(height: 48).contentShape(Rectangle())
        .onTapGesture { onChange(!on) }
        .accessibilityElement(children: .combine)
    }
    /// "Efeito das partes" (forma 3D): põe o Shape 3D Layout (uma vez) e abre os efeitos.
    private var shapeLayoutButton: some View {
        VStack(alignment: .leading, spacing: 2) {
            Button(AureaText.t("shape3d_layout_effect")) {
                let type = fxEffectTypeId("aurea.shape3d.layout")
                let target = layerId
                if !model.effects.contains(where: { $0.typeId == type }) {
                    model.mutate { $0.addEffect(type, toLayer: target, at: UInt32.max) }
                }
                model.openPanel(.effects)
            }
            .font(.aurea(size: 14)).frame(minHeight: 44)
            .accessibilityIdentifier("shape3d.layout")
            Text(AureaText.t("shape3d_layout_hint")).font(.aurea(size: 12)).foregroundStyle(AureaColors.muted)
                .fixedSize(horizontal: false, vertical: true)
        }.padding(.top, 10)
    }
    private func chip(_ key: String, on: Bool = false, action: @escaping () -> Void) -> some View {
        T3DChip(label: AureaText.t(key), on: on, action: action)
    }
    private func horizontal<Content: View>(@ViewBuilder content: () -> Content) -> some View {
        ScrollView(.horizontal, showsIndicators: false) { HStack(spacing: 6, content: content) }
    }
    private func row<Content: View>(_ key: String, height: CGFloat = 44,
                                    @ViewBuilder content: () -> Content) -> some View {
        HStack(spacing: 0) {
            Text(AureaText.t(key)).font(.aurea(size: 13)).foregroundStyle(AureaColors.text)
                .frame(maxWidth: .infinity, alignment: .leading)
            content().fixedSize(horizontal: true, vertical: false)
        }.frame(height: height)
    }
    @ViewBuilder private func colorRow(_ title: String, key: String, region: UInt32, height: CGFloat = 48, shown: [Float]? = nil,
                                       look: KeyframeLook = .none, toggle: (() -> Void)? = nil) -> some View {
        if am {
            AmColorRow(label: AureaText.t(title), rgba: shown ?? colorValues(key), tag: "text3d.color.\(key)", look: look, onKey: toggle) {
                openColor(key, region: region, initial: shown)
            }
        } else {
        row(title, height: height) {
            // Element3DPanel passes these material channels directly as sRGB.
            Button { openColor(key, region: region, initial: shown) } label: {
                ColorDot3D(rgba: shown ?? colorValues(key))
            }.buttonStyle(AureaPressStyle()).accessibilityLabel(AureaText.t(title))
        }
        }
    }

    private func number(_ key: String) -> Float { (text3D[key] as? NSNumber)?.floatValue ?? 0 }
    private func objectNumber(_ index: Int) -> Float {
        // A selection refresh may clear the query while a gesture is ending.
        guard objectEnvironment.indices.contains(index) else { return index == 2 || index == 4 ? 1 : 0 }
        return objectEnvironment[index].floatValue
    }
    private func colorValues(_ key: String) -> [Float] {
        let values = (text3D[key] as? [NSNumber] ?? []).map(\.floatValue)
        return (0..<4).map { $0 < values.count ? values[$0] : $0 == 3 ? 1 : 0 }
    }

    private func set3D(_ key: String, value: Float) {
        finishEditing()
        let engine = model.engine, id = layerId
        rebuildAll { engine.setText3D(forLayer: id, property: key, stringValue: nil, numberValue: value) }
    }
    /// Troca de uma vez (fonte, hélice, chanfro, material pronto): a malha inteira fora da main.
    private func rebuildAll(_ work: @escaping () -> Bool) {
        model.rebuildMesh(work) { applied in
            model.reportText3D(applied)
            refresh()
        }
    }
    private func lazyNumber(_ key: String, _ value: Float) {
        text3D[key] = NSNumber(value: value)
        schedule(.number(layerId, key, value), delay: 0.09)
    }
    private func openColor(_ key: String, region: UInt32, initial: [Float]? = nil) {
        beginContinuous("cor do texto 3D")
        let target = layerId
        model.colorSheet = ColorSheetRequest(title: AureaText.t("ds_cor"), initial: initial ?? colorValues(key), onChange: { r, g, b, _ in
            guard layerId == target else { return }
            let value: [Float] = [r, g, b, 1]
            text3D[key] = value.map { NSNumber(value: $0) }
            schedule(.color(target, region, value), delay: 0.09)
        }, onDone: finishEditing)
    }
    private func setObjectEnvironment(_ source: UInt32, intensity: Float? = nil,
                                      rotation: Float? = nil, exposure: Float? = nil) {
        guard objectEnvironment.count >= 5 else { return }
        // Keep the asset handle as Int64, rather than round it through Float.
        _ = model.engine.setObjectEnvironment(forLayer: layerId, source: source,
                                               hdri: objectEnvironment[1].int64Value,
                                               intensity: intensity ?? objectNumber(2),
                                               rotation: rotation ?? objectNumber(3),
                                               exposure: exposure ?? objectNumber(4))
        refresh()
    }
    /// v76: um estúdio pronto só para este objeto (1 escuro … 5 fotográfico; motor StudioEnvironment.hpp).
    private func setObjectStudio(_ preset: Int) {
        guard (1..<studioLightKeys.count).contains(preset) else { return }
        _ = model.engine.setObjectEnvironment(forLayer: layerId, source: 1,
                                               hdri: Int64(bitPattern: objectStudioKey | UInt64(preset)),
                                               intensity: objectNumber(2), rotation: objectNumber(3), exposure: objectNumber(4))
        refresh()
    }
    private func openFonts() {
        finishEditing()
        let target = layerId
        model.text3DFontSheet = Text3DFontRequest(fonts: model.engine.availableFonts(),
                                                current: text3D["fontPath"] as? String ?? "") { path in
            guard model.primarySelection == target else { return }
            let engine = model.engine
            rebuildAll { engine.setText3D(forLayer: target, property: "fontPath", stringValue: path, numberValue: 0) }
        }
    }

    // EditorStore.setText3D: 90 ms for a drag, 250 ms for mesh typing and one
    // undo step for the typing burst, closed after 1 s without another key.
    private func changeText(_ content: String) {
        draft = content
        if !typingActive {
            finishEditing()
            typingActive = true; gestureOpen = true
            model.beginGesture("editar texto 3D")
        }
        closeTyping?.cancel()
        let close = DispatchWorkItem { finishEditing() }
        closeTyping = close
        DispatchQueue.main.asyncAfter(deadline: .now() + 1, execute: close)
        schedule(.content(layerId, content), delay: 0.25)
    }
    private func beginContinuous(_ label: String) {
        finishEditing(); editingText = false; gestureOpen = true; model.beginGesture(label)
    }
    private func schedule(_ change: Text3DChange, delay: Double) {
        // Relatório #27: no arrasto (90 ms) a malha anda em passos — o envio já marcado
        // leva o valor mais novo; antes cada movimento cancelava e só o soltar aplicava.
        model.flushPanel3D = { finishEditing() }
        if delay < 0.2, rebuild != nil { pending = change; return }
        rebuild?.cancel(); pending = change
        let work = DispatchWorkItem { applyPending() }
        rebuild = work
        DispatchQueue.main.asyncAfter(deadline: .now() + delay, execute: work)
    }
    private func applyPending() {
        rebuild?.cancel(); rebuild = nil
        if !gestureOpen { model.flushPanel3D = nil }
        guard let change = pending else { return }
        pending = nil
        switch change {
        case let .number(id, key, value):
            model.reportText3D(model.engine.setText3D(forLayer: id, property: key, stringValue: nil, numberValue: value))
        case let .color(id, region, value):
            model.reportText3D(model.engine.setText3DColor(id, region: region, values: value.map { NSNumber(value: $0) }))
        case let .image(id, values):
            model.reportText3D(model.engine.setImage3D(id, values: values.map { NSNumber(value: $0) }))
        case let .content(id, content):
            if !content.trimmingCharacters(in: .whitespacesAndNewlines).isEmpty {
                model.reportText3D(model.engine.setText3D(forLayer: id, property: "content", stringValue: content, numberValue: 0))
            }
        }
        refresh()
    }
    private func finishEditing() {
        closeTyping?.cancel(); closeTyping = nil
        applyPending()
        typingActive = false
        if gestureOpen { gestureOpen = false; model.endGesture() }
        model.flushPanel3D = nil
    }
    private func refresh() { model.refreshModel(force: true); load() }
    private func load() {
        if pending == nil {
            text3D = model.engine.text3D(forLayer: layerId) ?? [:]
            image3D = (model.engine.image3D(forLayer: layerId) ?? []).map(\.floatValue)
            terrainModel.load(model, layer: layerId)
            if !typingActive && !editingText { draft = text3D["content"] as? String ?? "" }
        }
        shadows = model.engine.modelShadows(layerId).map(\.floatValue)
        interior = isCamera ? -1 : model.engine.modelInterior(layerId)
        objectEnvironment = model.engine.objectEnvironment(forLayer: layerId)
        loadMaterials()
    }
    private func loadMaterials() {
        outline = isCamera ? [] : model.engine.text3DOutline(layerId).map(\.floatValue)
        materialKeys = isCamera ? [] : model.engine.text3DMaterialKeys(layerId).map(\.floatValue)
        objectLight = isCamera ? [] : model.engine.objectLight(layerId).map(\.floatValue)
        let materials = model.engine.materials(forLayer: layerId).map(\.floatValue)
        importedMaterials = stride(from: 0, to: materials.count - materials.count % 8, by: 8).map { Array(materials[$0..<($0 + 8)]) }
    }
    /// Devolve a face importada (F11: o lote vira sugestão de pasta por família).
    @discardableResult
    private func importFont(_ url: URL, target: Int64?) -> ContentFontItem? {
        // 0.1.8: coleções (TTC/OTC) e WOFF também — o motor converte em TTF/OTF.
        guard ["ttf", "otf", "ttc", "otc", "woff"].contains(url.pathExtension.lowercased()) else {
            model.toast = AureaText.t("msg_use_uma_fonte_ttf_ou_otf"); return nil
        }
        let scoped = url.startAccessingSecurityScopedResource()
        defer { if scoped { url.stopAccessingSecurityScopedResource() } }
        AureaPaths.ensureDirectories()
        let destination = AureaPaths.mediaDestination(for: url.lastPathComponent)
        do {
            try AureaPaths.copyImport(url, to: destination)
            guard let font = model.engine.importFont(atPath: destination.path) else {
                try? FileManager.default.removeItem(at: destination)
                model.toast = AureaText.t("msg_nao_deu_para_ler_essa_fonte"); return nil
            }
            if let target = target, model.primarySelection == target {
                let engine = model.engine
                let path = "docs:Media/\((font["path"] as? String).map { URL(fileURLWithPath: $0).lastPathComponent } ?? destination.lastPathComponent)"
                rebuildAll { engine.setText3D(forLayer: target, property: "fontPath", stringValue: path, numberValue: 0) }
            }
            model.toast = AureaText.t("msg_fonte_importada", font["family"] as? String ?? "")
            return ContentFontItem(font)
        } catch { model.toast = AureaText.t("msg_nao_deu_para_ler_essa_fonte"); return nil }
    }
}

/// FormaKit.HumanRow do painel 3D: rótulo, régua, valor (teclado) e ↺ ao padrão.
/// 1.1.5: também usada pelo Terreno 3D (TerrainPanel.swift).
struct T3DRow: View {
    @EnvironmentObject private var model: AureaModel
    let label: String
    let value: Float
    let step: Float
    let range: ClosedRange<Float>
    var unit = ""
    var decimals = 0
    let reset: Float
    var selected = false
    var onSelect: () -> Void = {}
    let onStart: () -> Void
    let onValue: (Float) -> Void
    let onEnd: () -> Void
    let onCommit: (Float) -> Void
    /// Fluxo novo: o ◆ desta linha (vai para o trilho) e o nome dela quando o rótulo se repete na aba.
    private let look: KeyframeLook
    private let toggleKey: (() -> Void)?
    private let rowTag: String
    private let keyTag: String?
    @Environment(\.amParams) private var am
    @State private var dragging = false
    @State private var live: Float = 0
    /// Explícito: com as propriedades privadas o memberwise ficaria restrito a este arquivo.
    init(label: String, value: Float, step: Float, range: ClosedRange<Float>, unit: String = "", decimals: Int = 0, reset: Float,
         selected: Bool = false, look: KeyframeLook = .none, toggleKey: (() -> Void)? = nil, rowTag: String = "", keyTag: String? = nil,
         onSelect: @escaping () -> Void = {}, onStart: @escaping () -> Void,
         onValue: @escaping (Float) -> Void, onEnd: @escaping () -> Void, onCommit: @escaping (Float) -> Void) {
        self.look = look; self.toggleKey = toggleKey; self.rowTag = rowTag; self.keyTag = keyTag
        self.label = label; self.value = value; self.step = step; self.range = range; self.unit = unit; self.decimals = decimals
        self.reset = reset; self.selected = selected; self.onSelect = onSelect; self.onStart = onStart; self.onValue = onValue
        self.onEnd = onEnd; self.onCommit = onCommit
    }
    private var shown: Float { dragging ? live : value }
    private var resetVisible: Bool { abs(shown - reset) > 0.001 * max(1, abs(reset)) }
    // 13/11/2026 (pedido do dono: "os deslizantes tão muito compactos"): o rótulo fica EM CIMA
    // e a régua (52) ocupa a largura toda, como a linha empilhada do AUREA (par do Android).
    var body: some View {
        if am { AnyView(amRow) } else { AnyView(classicRow) }
    }
    private var amRow: some View {
        AmRowHost(row: "row.\(label).\(rowTag)", look: look, toggle: toggleKey) { lit, focus in
            AmRuler(label: label, value: shown, step: step, range: range, text: comUnidade(numeroPtBr(shown, casas: decimals), unit),
                    reset: reset, selected: lit || dragging, look: look, onSelect: { focus(); onSelect() },
                    onBegin: { live = value; dragging = true; onStart() }, onValue: { live = $0; onValue($0) }, onEnd: finish,
                    onKeypad: { focus(); openKeypad() }, onReset: { if resetVisible { onCommit(reset) } },
                    onKey: toggleKey.map { key in { focus(); key() } }, keyTag: keyTag)
        }
        .onDisappear(perform: finish)
    }
    private func openKeypad() {
        guard !dragging else { return }
        onSelect()
        let project = model.projectGeneration, layer = model.primarySelection
        let composition = (model.composition[AureaCompositionId] as? NSNumber)?.uint64Value
        model.numericKeypad = KeypadRequest(title: label, value: value, unit: unit, min: range.lowerBound, max: range.upperBound,
                                            decimals: decimals) {
            guard model.projectGeneration == project, model.primarySelection == layer,
                  (model.composition[AureaCompositionId] as? NSNumber)?.uint64Value == composition else { return }
            onCommit($0.clamped(to: range))
        }
    }
    private var classicRow: some View {
        VStack(alignment: .leading, spacing: 2) {
            PropertyLabelChip(label, expression: .none, keyframe: .none, onTap: onSelect).aureaSelectedProperty(selected ? label : nil)
                .contextMenu { Button(AureaText.t("panel_voltar_padrao")) { onCommit(reset) }.disabled(!resetVisible) }
        HStack(spacing: 0) {
            TickRuler(value: { shown }, unitsPerDp: step, active: selected || dragging, height: ParamRowDims.labelH, verticalPadding: 4)
                .frame(maxWidth: .infinity).padding(.vertical, 4)
                .valueDrag(enabled: true, start: { value }, unitsPerDp: { step }, min: range.lowerBound, max: range.upperBound,
                           onStart: { live = value; dragging = true; onSelect(); onStart() }, onValue: { live = $0; onValue($0) },
                           onEnd: finish)
                .accessibilityElement().accessibilityLabel(label)
                .accessibilityValue(comUnidade(numeroPtBr(shown, casas: decimals), unit))
                .accessibilityAdjustableAction { direction in
                    let delta = step * 10 * (direction == .increment ? 1 : direction == .decrement ? -1 : 0)
                    guard delta != 0 else { return }
                    onSelect(); onCommit((value + delta).clamped(to: range))
                }
            Color.clear.frame(width: 6)
            ParamValueBox(comUnidade(numeroPtBr(shown, casas: decimals), unit), onTap: openKeypad)
        }.frame(height: ParamRowDims.row)
        }.padding(.vertical, 3).environment(\.paramRowStacked, true).onDisappear(perform: finish)
    }
    private func finish() { if dragging { dragging = false; onEnd() } }
}

private enum Text3DChange {
    case number(Int64, String, Float)
    case color(Int64, UInt32, [Float])
    case content(Int64, String)
    case image(Int64, [Float])
}

struct T3DChip: View {
    let label: String
    var on: Bool = false
    let action: () -> Void
    @Environment(\.amParams) private var am
    /// Explícito: o `@Environment` privado deixaria o memberwise restrito a este arquivo.
    init(label: String, on: Bool = false, action: @escaping () -> Void) { self.label = label; self.on = on; self.action = action }
    var body: some View {
        if am { AmChip(label: label, on: on, action: action) } else { classic }
    }
    private var classic: some View {
        Button(action: action) {
            Text(label).font(.aurea(size: 12)).foregroundStyle(on ? AureaColors.accent : AureaColors.text)
                .padding(.horizontal, 12).padding(.vertical, 6)
                .frame(minHeight: 44)
                .background(on ? AureaColors.accentDim : AureaColors.chip, in: RoundedRectangle(cornerRadius: 8))
                .contentShape(Rectangle())
        }.buttonStyle(AureaPressStyle())
        // VoiceOver: "selecionado" no chip aceso (par do `selected` do KitChip).
        .accessibilityAddTraits(on ? [.isSelected] : [])
    }
}

struct Text3DFontRequest: Identifiable {
    let id = UUID()
    let fonts: [[String: Any]]
    let current: String
    let onPick: (String) -> Void
}

// The source uses a Material AlertDialog for 3D fonts, with a 400 dp list.
// Present at the app root so the veil covers the stage and timeline as well.
struct T3DFontSheet: View {
    let request: Text3DFontRequest
    let onDismiss: () -> Void

    var body: some View {
        GeometryReader { geometry in
            ZStack {
                Color.black.opacity(0.60).ignoresSafeArea().onTapGesture(perform: onDismiss)
                VStack(alignment: .leading, spacing: 0) {
                    Text(AureaText.t("t3d_font")).font(.aurea(size: 24))
                        .foregroundStyle(AureaColors.text).frame(minHeight: 32).padding(.bottom, 16)
                    ScrollView {
                        LazyVStack(alignment: .leading, spacing: 0) {
                            fontButton(AureaText.t("t3d_default_font"), path: "", selected: false)
                            ForEach(Array(request.fonts.enumerated()), id: \.offset) { _, font in
                                if let path = font["path"] as? String {
                                    fontButton("\(font["family"] as? String ?? "") \(font["style"] as? String ?? "")",
                                               path: path, selected: sameFont(path))
                                }
                            }
                        }.frame(maxWidth: .infinity, alignment: .leading)
                    }
                    .frame(height: min(400, min(CGFloat(request.fonts.count + 1) * 48, max(48, geometry.size.height - 200))))
                    .padding(.bottom, 24)
                    HStack {
                        Spacer(minLength: 0)
                        Button(action: onDismiss) {
                            Text(AureaText.t("t3d_close")).font(.aurea(size: 14, weight: .medium))
                                .foregroundStyle(AureaColors.text).padding(.horizontal, 12).frame(height: 48)
                        }.buttonStyle(AureaPressStyle())
                    }
                }
                .padding(24)
                .frame(width: min(280, geometry.size.width - 48))
                .background(AureaColors.surfaceHigh, in: RoundedRectangle(cornerRadius: 28))
            }.frame(maxWidth: .infinity, maxHeight: .infinity)
        }
    }
    private func fontButton(_ title: String, path: String, selected: Bool) -> some View {
        Button { onDismiss(); request.onPick(path) } label: {
            Text(title).font(.aurea(size: 14, weight: .medium)).multilineTextAlignment(.leading)
                .foregroundStyle(selected ? AureaColors.accent : AureaColors.text)
                .padding(.horizontal, 12).padding(.vertical, 8).frame(minHeight: 48)
        }.buttonStyle(AureaPressStyle())
    }
    private func sameFont(_ path: String) -> Bool {
        if request.current == path { return true }
        if request.current.hasPrefix("docs:") {
            let resolved = AureaPaths.documents.appendingPathComponent(String(request.current.dropFirst(5))).path
            return resolved == path
        }
        return false
    }
}

/// TextAnimSection / Text3DAnimSection.kt: animação de texto do texto 3D — grade
/// de presets (um toque aplica), entrada / saída / loop, unidade, duração e
/// atraso. São os animadores de camada por letra do motor (preview = export).
/// `parts` = forma 3D: a mesma seção, cada parte no papel de uma letra (o
/// motor força a unidade "parte").
struct Text3DAnimSection: View {
    @EnvironmentObject private var model: AureaModel
    let layerId: Int64
    var parts = false
    @State private var anim: [Float] = []
    @State private var mode = 0
    @State private var unit = 1
    @State private var duration: Float = 0.6
    @State private var stagger: Float = 60

    private static let floats = 5   // Engine::kText3DAnimFloats
    @Environment(\.amParams) private var am
    private let presetKeys = ["t3a_none", "t3a_fade", "t3a_rise", "t3a_drop", "t3a_pop", "t3a_spin_y", "t3a_flip_x",
                              "t3a_typewriter", "t3a_wave", "t3a_cascade", "t3a_zoom", "t3a_swing",
                              "t3a_ignite", "t3a_drift"]
    private var current: Int { anim.count >= 15 ? Int((anim[mode * Self.floats]).rounded()) : -1 }

    var body: some View {
        Group { if am { AnyView(amCard) } else { AnyView(classic) } }
        .onAppear { load() }
        .onChange(of: layerId) { _ in load() }
        .onChange(of: model.status.modelRevision) { _ in load() }
    }
    private func modeLabel(_ index: Int) -> String {
        let used = anim.count >= 15 && anim[index * Self.floats] >= 0
        return AureaText.t(["t3a_in", "t3a_out", "t3a_loop"][index]) + (used ? " \u{2022}" : "")
    }
    private var amCard: some View {
        AmCard(AureaText.t(parts ? "s3a_title" : "t3a_title"), id: "panel3d.textAnim", startOpen: !parts) {
            AmChoiceRow(label: AureaText.t("am3d_anim_when"), options: (0..<3).map(modeLabel), selected: mode, tag: "panel3d.textAnim.mode") { mode = $0; sync() }
            AmChoiceRow(label: AureaText.t("ui3d_tab_anim"), options: presetKeys.map { AureaText.t($0) }, selected: current + 1,
                        tag: "panel3d.textAnim.preset") { apply($0 - 1) }
            if !parts {
                AmChoiceRow(label: AureaText.t("panel_anima_cada"), options: ["panel_letra", "panel_palavra", "panel_linha"].map { AureaText.t($0) },
                            selected: unit - 1, tag: "panel3d.textAnim.unit") { unit = $0 + 1; reapply() }
            }
            T3DRow(label: AureaText.t("t3a_duration"), value: duration, step: 0.015, range: 0.1...3, unit: "s", decimals: 1, reset: 0.6,
                   onStart: {}, onValue: { duration = $0 }, onEnd: reapply, onCommit: { duration = $0; reapply() })
            T3DRow(label: AureaText.t("t3a_stagger"), value: stagger, step: 2.5, range: 0...500, unit: "ms", reset: 60,
                   onStart: {}, onValue: { stagger = $0 }, onEnd: reapply, onCommit: { stagger = $0; reapply() })
        }
    }
    private var classic: some View {
        VStack(alignment: .leading, spacing: 6) {
            Spacer().frame(height: 14)
            Text(AureaText.t(parts ? "s3a_title" : "t3a_title")).font(.aurea(size: 13, weight: .bold)).foregroundStyle(AureaColors.muted)
            Text(AureaText.t(parts ? "s3a_hint" : "t3a_hint")).font(.aurea(size: 12)).foregroundStyle(AureaColors.muted)
                .fixedSize(horizontal: false, vertical: true)
            ScrollView(.horizontal, showsIndicators: false) {
                HStack(spacing: 6) {
                    ForEach(Array(["t3a_in", "t3a_out", "t3a_loop"].enumerated()), id: \.offset) { index, key in
                        let used = anim.count >= 15 && anim[index * Self.floats] >= 0
                        T3DChip(label: AureaText.t(key) + (used ? " \u{2022}" : ""), on: mode == index) { mode = index; sync() }
                    }
                }
            }
            ScrollView(.horizontal, showsIndicators: false) {
                HStack(spacing: 6) {
                    Text(AureaText.t("panel_anima_cada")).font(.aurea(size: 12)).foregroundStyle(AureaColors.muted)
                    if parts {
                        T3DChip(label: AureaText.t("shape3d_parts"), on: true) {}
                    } else {
                        ForEach(Array(["panel_letra", "panel_palavra", "panel_linha"].enumerated()), id: \.offset) { index, key in
                            T3DChip(label: AureaText.t(key), on: unit == index + 1) { unit = index + 1; reapply() }
                        }
                    }
                }
            }
            // Grade de presets: três por linha; um toque aplica (ou troca) o do modo.
            ForEach(0..<((presetKeys.count + 2) / 3), id: \.self) { row in
                HStack(spacing: 6) {
                    ForEach(row * 3..<min(presetKeys.count, row * 3 + 3), id: \.self) { index in
                        T3DChip(label: AureaText.t(presetKeys[index]), on: current == index - 1) { apply(index - 1) }
                    }
                }
            }
            slider("t3a_duration", value: $duration, range: 0.1...3, shown: String(format: "%.1f s", duration))
            slider("t3a_stagger", value: $stagger, range: 0...500, shown: "\(Int(stagger.rounded())) ms")
        }
    }

    /// 13/11/2026: a régua do AUREA no lugar do Slider de sistema (par do `AnimSlider` do
    /// Android): rótulo em cima, régua de 52 em toda a largura e o valor; aplica ao soltar.
    private func slider(_ key: String, value: Binding<Float>, range: ClosedRange<Float>, shown: String) -> some View {
        let step = (range.upperBound - range.lowerBound) / 180
        return VStack(alignment: .leading, spacing: 2) {
            Text(AureaText.t(key)).font(.aurea(size: 12, weight: .semibold)).foregroundStyle(AureaColors.text)
            HStack(spacing: 6) {
                TickRuler(value: { value.wrappedValue }, unitsPerDp: step, active: true, height: ParamRowDims.labelH, verticalPadding: 4)
                    .frame(maxWidth: .infinity)
                    .valueDrag(enabled: true, start: { value.wrappedValue }, unitsPerDp: { step }, min: range.lowerBound, max: range.upperBound,
                               onStart: {}, onValue: { value.wrappedValue = $0 }, onEnd: { reapply() })
                ParamValueBox(shown, onTap: nil)
            }
        }.padding(.vertical, 3)
            .accessibilityElement(children: .ignore).accessibilityLabel(AureaText.t(key)).accessibilityValue(shown)
            .accessibilityAdjustableAction { direction in
                let delta = step * 10 * (direction == .increment ? 1 : direction == .decrement ? -1 : 0)
                guard delta != 0 else { return }
                value.wrappedValue = (value.wrappedValue + delta).clamped(to: range); reapply()
            }
    }
    private func load() {
        anim = model.engine.text3DAnim(layerId).map(\.floatValue)
        sync()
    }
    /// O modo escolhido mostra o que já está aplicado nele.
    private func sync() {
        guard anim.count >= 15, anim[mode * Self.floats] >= 0 else { return }
        let row = mode * Self.floats
        unit = min(3, max(1, Int(anim[row + 1].rounded())))
        duration = min(3, max(0.1, anim[row + 2]))
        stagger = min(500, max(0, anim[row + 3]))
    }
    private func apply(_ preset: Int) {
        _ = model.engine.applyText3DAnim(layerId, preset: Int32(preset), mode: UInt32(mode), unit: UInt32(unit),
                                          duration: duration, stagger: stagger)
        model.refreshModel(force: true)
        load()
    }
    private func reapply() { if current >= 0 { apply(current) } }
}

// =============================================================================
// MINIATURAS DE MATERIAL — port de editor/panels/MaterialThumbs.kt. A bola de
// estúdio é do MOTOR (Engine::material_preview, scene3d/MaterialPreview.hpp):
// cor, metal, rugosidade e a imagem do mapa de cor. Pedida numa fila de um só,
// fora da main thread; o motor guarda as prontas por receita (pedir de novo
// depois de uma edição só recalcula o material que mudou) e aqui fica a ÚLTIMA
// de cada item, para a lista reabrir já com as bolas e não piscar.
// =============================================================================

/// Lado da bola em px (nítida em 30 pt até 3×).
let materialThumbSide: UInt32 = 96

@MainActor final class MaterialThumbStore: ObservableObject {
    static let shared = MaterialThumbStore()
    @Published private(set) var images: [String: UIImage] = [:]
    /// Revisão já pedida por item: a mesma revisão não pede de novo.
    private var asked: [String: AnyHashable] = [:]
    private let queue = DispatchQueue(label: "aurea.material-thumbs", qos: .utility)

    func image(_ key: String) -> UIImage? { images[key] }

    /// Pede a bola quando `revision` muda. `render` roda na fila (fora da main
    /// thread) e devolve RGBA8 de alfa reto, `materialThumbSide` de lado.
    /// `size` = os pixels de `render` quando não é a bola quadrada (os cartões da cena).
    func request(_ key: String, revision: AnyHashable, size: (Int, Int)? = nil, render: @escaping () -> Data?) {
        if asked[key] == revision { return }
        asked[key] = revision
        let (width, height) = size ?? (Int(materialThumbSide), Int(materialThumbSide))
        queue.async { [weak self] in
            guard let data = render(), let image = UIImage.fromRGBA(data, width: width, height: height) else { return }
            DispatchQueue.main.async {
                guard let self else { return }
                if self.images.count > 160 { self.images.removeAll() }
                self.images[key] = image
            }
        }
    }

    /// Aviso de memória: solta as bolas (refeitas sob demanda).
    func trimMemory() {
        images.removeAll()
        asked.removeAll()
    }
}

/// A bola desenhada: a miniatura do motor ou, enquanto ela não chega, a
/// bolinha da cor do material. Decorativa para o VoiceOver — o nome ao lado
/// já diz o que é.
struct MaterialBallView: View {
    let image: UIImage?
    let fallback: Color
    let size: CGFloat
    var body: some View {
        Group {
            if let image {
                Image(uiImage: image).resizable().interpolation(.high)
            } else {
                Circle().fill(fallback).padding(size * 0.08)
            }
        }
        .frame(width: size, height: size)
        .accessibilityHidden(true)
    }
}

/// 1.2.0 (relatório #22): uma cor do ambiente (chão, neblina). `parameter` = o caso do R em
/// setSceneSetting (G e B logo depois); o seletor inteiro é um passo de desfazer.
/// Par do Android: `EnvColorRow` (Scene3DEnvironment.kt).
struct EnvColorRow: View {
    @EnvironmentObject private var model: AureaModel
    let key: String
    let linear: [Float]
    let parameter: UInt32
    let gesture: String
    let tag: String
    let write: (UInt32, Float) -> Void
    @Environment(\.amParams) private var am
    private func pick(_ display: [Float]) {
        model.beginGesture(gesture)
        model.colorSheet = ColorSheetRequest(title: AureaText.t(key), initial: display, withAlpha: false, onChange: { r, g, b, _ in
            let next = AureaColorSpace.displayToEngine(r, g, b, 1)
            for c in 0..<3 { write(parameter + UInt32(c), next[c]) }
        }, onDone: { model.endGesture() })
    }
    var body: some View {
        let display = AureaColorSpace.engineToDisplay([linear[0], linear[1], linear[2], 1])
        if am { AmColorRow(label: AureaText.t(key), rgba: display, tag: tag) { pick(display) } } else { classic(display) }
    }
    private func classic(_ display: [Float]) -> some View {
        HStack {
            Text(AureaText.t(key)).font(.aurea(size: 14, weight: .medium)).frame(maxWidth: .infinity, alignment: .leading)
                .accessibilityHidden(true)
            Button { pick(display) } label: {
                // 18/12/2026: código + bolinha, como as outras cores do painel 3D (par do Android).
                ColorDot3D(rgba: display)
            }
            .buttonStyle(AureaPressStyle()).accessibilityLabel(AureaText.t(key)).accessibilityIdentifier(tag)
        }
        .frame(minHeight: 44)
    }
}

// =============================================================================
// PEÇAS DO MODELO 3D (13/11/2026; par do Model3DPanel.kt e do Parts3DEditor.kt do Android):
//   Imagem   — Aplicar em: modelo inteiro / uma parte › (textura e Esconder da parte).
//   Animação — clipe do arquivo, EVOLUÇÃO (0–100 %, com ◆), Repetir e Velocidade.
// Visual, Cor e Posição: Scene3DPanels.swift. A regra mora no motor (EngineModelPanel.cpp).
// =============================================================================

extension AureaModel {
    /// A camada escolhida é um MODELO IMPORTADO (não forma, texto ou imagem 3D).
    var importedModelSelected: Bool {
        guard let id = primarySelection, selectedLayer?.kind == 10 else { return false }
        return engine.shape3D(id).isEmpty && engine.text3D(forLayer: id) == nil && engine.image3D(forLayer: id) == nil
    }
}

/// Chave de um estúdio pronto no lugar do HDRI do objeto (motor: scene3d::studio_environment_key).
private let objectStudioKey: UInt64 = 0x5354_5544_0000_0000

/// 14/11/2026 (pedido do dono: "não é só tocar e marcar no normal?"): sem ◆ em cada linha.
/// Toca-se na linha (ou se mexe nela) para escolhê-la; o ◆ da coluna da esquerda marca nela.
@MainActor
final class Model3DKeyTarget: ObservableObject {
    static let shared = Model3DKeyTarget()
    @Published var tag: String? = nil
    @Published var look: KeyframeLook = .none
    var toggle: (() -> Void)? = nil
    func clear() { tag = nil; look = .none; toggle = nil }
    func claim(_ tag: String, look: KeyframeLook, toggle: @escaping () -> Void) {
        self.tag = tag; self.look = look; self.toggle = toggle
    }
    /// Mantém o ◆ do trilho em dia com a linha escolhida (o estado muda com o cabeçote).
    func sync(_ tag: String, look: KeyframeLook, toggle: @escaping () -> Void) {
        // Fluxo novo (AmParams.swift): sem nenhuma linha escolhida, a primeira animável vem escolhida.
        if self.tag == nil && UiV2.shared.ligada { claim(tag, look: look, toggle: toggle); return }
        guard self.tag == tag else { return }
        if self.look != look { self.look = look }
        self.toggle = toggle
    }
}

@MainActor
struct Model3DTextureView: View {
    let layerId: Int64
    @EnvironmentObject private var model: AureaModel
    @State private var onePart = false
    @Environment(\.amParams) private var am
    var body: some View {
        let names = model.engine.modelPartNames(layerId)
        VStack(alignment: .leading, spacing: 0) {
            if names.isEmpty {
                Text(AureaText.t("m3d_texture_no_parts")).font(.aurea(size: 12)).foregroundStyle(AureaColors.muted)
                    .fixedSize(horizontal: false, vertical: true).padding(.top, 10).kitInset()
            } else if am {
                AmCard(AureaText.t("c3d_tab_image"), id: "panel3d.texture.card") {
                    AmChoiceRow(label: AureaText.t("m3d_apply_to"), options: [AureaText.t("m3d_whole_model"), AureaText.t("m3d_one_part")],
                                selected: onePart ? 1 : 0, tag: "panel3d.texture.target") { onePart = $0 == 1 }
                    if !onePart { Parts3DEditor(layerId: layerId, names: names, wholeModel: true) }
                }
                if onePart { Parts3DEditor(layerId: layerId, names: names) }
            } else {
                Text(AureaText.t("m3d_apply_to")).font(.aurea(size: 13, weight: .bold)).foregroundStyle(AureaColors.muted)
                    .padding(.top, 8).padding(.bottom, 4).accessibilityAddTraits(.isHeader)
                HStack(spacing: 8) {
                    NativePanelChip(AureaText.t("m3d_whole_model"), selected: !onePart, horizontal: 12, height: 36, radius: 9, fontSize: 12.5) { onePart = false }
                        .frame(minHeight: 44).accessibilityIdentifier("panel3d.texture.whole")
                    NativePanelChip(AureaText.t("m3d_one_part") + " ›", selected: onePart, horizontal: 12, height: 36, radius: 9, fontSize: 12.5) { onePart = true }
                        .frame(minHeight: 44).accessibilityIdentifier("panel3d.texture.part")
                }
                .accessibilityElement(children: .contain)
                Color.clear.frame(height: 6)
                Parts3DEditor(layerId: layerId, names: names, wholeModel: !onePart)
            }
        }
        .kitSide(12)
        .accessibilityElement(children: .contain)
        .accessibilityIdentifier("panel3d.modelTexture")
        .onChange(of: layerId) { _ in onePart = false }
    }
}

@MainActor
struct Model3DAnimationView: View {
    let layerId: Int64
    @EnvironmentObject private var model: AureaModel
    @State private var clips: [String] = []
    @State private var anim: [Float] = []
    @Environment(\.amParams) private var am
    private var locked: Bool { model.selectedLayer?.locked == true }

    var body: some View {
        AmGroup("ae_model_clip", id: "panel3d.modelAnim.card") {
            if !am { title("ae_model_clip") }
            if clips.isEmpty {
                note2(AureaText.t("ae_model_clip_empty"))
            } else if anim.count >= 8 {
                let clip = Int(anim[0])
                if am {
                    AmChoiceRow(label: AureaText.t("ui3d_tab_anim"),
                                options: [AureaText.t("ae_model_clip_none")] + clips.indices.map { clips[$0].isEmpty ? AureaText.t("ae_model_clip_n", $0 + 1) : clips[$0] },
                                selected: clip + 1, tag: "model3d.clip") { setClip(Int32($0 - 1)) }
                } else {
                ScrollView(.horizontal, showsIndicators: false) {
                    HStack(spacing: 6) {
                        clipChip(AureaText.t("ae_model_clip_none"), on: clip < 0, id: "model3d.clip.none") { setClip(-1) }
                        ForEach(clips.indices, id: \.self) { i in
                            clipChip(clips[i].isEmpty ? AureaText.t("ae_model_clip_n", i + 1) : clips[i], on: clip == i, id: "model3d.clip.\(i)") { setClip(Int32(i)) }
                        }
                    }
                }
                }
                if clip < 0 {
                    note("m3d_anim_pick_clip").padding(.top, 6)
                } else {
                    if !am {
                        note2(AureaText.t("m3d_anim_duration", numeroPtBr(anim[1], casas: 2)))
                        Color.clear.frame(height: 10)
                    }
                    // EVOLUÇÃO: onde o clipe está (0–100 %), com ◆ — a animação do arquivo por keyframes.
                    let keyed = anim[6] > 0.5
                    let look: KeyframeLook = anim[7] > 0.5 ? .keyHere : keyed ? .animated : .none
                    let keys = Model3DKeyTarget.shared
                    // A Evolução vem escolhida (v76: a Velocidade também tem ◆; tocar nela a escolhe).
                    let _ = DispatchQueue.main.async {
                        if keys.tag?.hasPrefix("panel3d.anim.") != true { keys.claim("panel3d.anim.progress", look: look, toggle: { toggleKey() }) }
                        else { keys.sync("panel3d.anim.progress", look: look, toggle: { toggleKey() }) }
                    }
                    NativePanelRuler(label: AureaText.t("m3d_anim_progress"), value: anim[3] * 100, step: 0.25, range: 0...100, unit: "%", decimals: 1,
                                     keypad: true, look: look, toggleKey: am ? { toggleKey() } : nil, selected: keys.tag == "panel3d.anim.progress",
                                     onSelect: { keys.claim("panel3d.anim.progress", look: look, toggle: { toggleKey() }) },
                                     identifier: "panel3d.anim.progress") {
                        keys.claim("panel3d.anim.progress", look: look, toggle: { toggleKey() }); set(0, $0 / 100)
                    }
                    note("m3d_anim_progress_hint")
                    if !am { Color.clear.frame(height: 10) }
                    if anim[2] >= 0 || keyed {
                        PanelItemRow(glyph: CupertinoGlyph.PlayFill, title: AureaText.t("m3d_anim_auto"), tag: "panel3d.anim.auto") { set(0, -1) }
                        note("m3d_anim_auto_hint")
                    } else {
                        // Tocando sozinho: Repetir, Velocidade (com ◆), Começar em, De trás para frente e
                        // Ida e volta (com a Evolução marcada, quem manda é ela).
                        NativePanelToggle(AureaText.t("m3d_anim_loop"), checked: anim[4] > 0.5) { set(1, $0 ? 1 : 0) }
                            .accessibilityIdentifier("panel3d.anim.loop")
                        playingAloneExtras(keys)
                    }
                }
            }
        }
        .kitSide(12)
        .accessibilityElement(children: .contain)
        .accessibilityIdentifier("panel3d.modelAnim")
        .onAppear(perform: load)
        .onChange(of: model.status.modelRevision) { _ in load() }
        .onChange(of: model.localPlayhead) { _ in load() }
        .onChange(of: layerId) { _ in load() }
    }

    /// Velocidade com ◆ e, na v76, Começar em (segundos do clipe), De trás para frente e Ida e volta.
    @ViewBuilder private func playingAloneExtras(_ keys: Model3DKeyTarget) -> some View {
        let extras = anim.count >= 14
        let speedTag = "panel3d.anim.speed"
        let speedLook: KeyframeLook = extras && anim[12] > 0.5 ? .keyHere : extras && anim[11] > 0.5 ? .animated : .none
        let _ = DispatchQueue.main.async { keys.sync(speedTag, look: speedLook, toggle: { toggleSpeedKey() }) }
        NativePanelRuler(label: AureaText.t("m3d_anim_speed"), value: (extras ? anim[13] : anim[5]) * 100, step: 1, range: 5...400, unit: "%", decimals: 0,
                         reset: 100, keypad: true, look: speedLook, toggleKey: am ? { toggleSpeedKey() } : nil, selected: keys.tag == speedTag,
                         onSelect: { keys.claim(speedTag, look: speedLook, toggle: { toggleSpeedKey() }) },
                         identifier: speedTag) {
            keys.claim(speedTag, look: speedLook, toggle: { toggleSpeedKey() }); set(2, $0 / 100)
        }
        note("m3d_anim_speed_hint")
        if extras {
            let duration = max(anim[1], 0.01)
            NativePanelRuler(label: AureaText.t("m3d_anim_start"), value: anim[8] * duration, step: 0.01, range: 0...duration, unit: "s",
                             decimals: 2, reset: 0, keypad: true, identifier: "panel3d.anim.start") { set(3, $0 / duration) }
            NativePanelToggle(AureaText.t("m3d_anim_reverse"), checked: anim[9] > 0.5) { set(4, $0 ? 1 : 0) }
                .accessibilityIdentifier("panel3d.anim.reverse")
            NativePanelToggle(AureaText.t("m3d_anim_pingpong"), checked: anim[10] > 0.5) { set(5, $0 ? 1 : 0) }
                .accessibilityIdentifier("panel3d.anim.pingpong")
        }
    }

    private func load() {
        clips = model.engine.modelAnimationClips(layerId)
        anim = model.engine.modelAnimation(layerId).map(\.floatValue)
    }
    private func toggleSpeedKey() {
        guard !locked else { return }
        model.commitPendingCommands()
        if model.engine.toggleModelAnimationParamKey(layerId, param: 2) { refresh() }
    }
    private func refresh() { model.refreshModel(force: true); load() }
    private func set(_ param: UInt32, _ value: Float) {
        guard !locked, value.isFinite else { return }
        if model.engine.setModelAnimationParam(layerId, param: param, value: value) { refresh() }
    }
    private func toggleKey() {
        guard !locked else { return }
        model.commitPendingCommands()
        if model.engine.toggleModelAnimationKey(layerId) { refresh() }
    }
    private func setClip(_ clip: Int32) {
        guard !locked else { return }
        model.commitPendingCommands()
        if model.engine.setModelAnimationClip(layerId, clip: clip) { refresh() }
    }
    private func clipChip(_ label: String, on: Bool, id: String, action: @escaping () -> Void) -> some View {
        NativePanelChip(label, selected: on, horizontal: 12, height: 36, radius: 9, fontSize: 12.5, action: action)
            .frame(minHeight: 44).accessibilityAddTraits(on ? [.isSelected] : []).accessibilityIdentifier(id)
    }
    private func title(_ key: String) -> some View {
        Text(AureaText.t(key)).font(.aurea(size: 13, weight: .bold)).foregroundStyle(AureaColors.muted)
            .padding(.top, 8).padding(.bottom, 4).accessibilityAddTraits(.isHeader)
    }
    @ViewBuilder private func note(_ key: String) -> some View { if !am { note2(AureaText.t(key)) } }
    private func note2(_ text: String) -> some View {
        Text(text).font(.aurea(size: 12)).lineSpacing(2).foregroundStyle(AureaColors.muted).fixedSize(horizontal: false, vertical: true).kitInset()
    }
}

// =============================================================================
// TEXTURA POR PARTE (par do Parts3DEditor.kt): com `wholeModel`, a imagem do modelo
// inteiro (Trocar textura 3D com "todas as partes"), Repetir e Voltar à textura
// original; senão a lista de partes → parte aberta com a textura DELA (vale por cima
// da do modelo inteiro) e Esconder esta parte. Por baixo, os mesmos efeitos do motor
// (`aurea.3d.part_texture`, `part_hide`): o 1º ajuste cria o efeito.
// =============================================================================

@MainActor
struct Parts3DEditor: View {
    let layerId: Int64
    let names: [String]
    var wholeModel = false
    var animationOnly = false
    @EnvironmentObject private var model: AureaModel
    @State private var open: Int?
    @State private var picking = false
    @Environment(\.amParams) private var am
    private static let textureKey = "aurea.3d.part_texture"
    private static let hideKey = "aurea.3d.part_hide"

    var body: some View {
        VStack(alignment: .leading, spacing: 0) {
            if wholeModel { wholeBody }
            else if let part = open, names.indices.contains(part) { openBody(part) } else { listBody }
        }
        .onChange(of: layerId) { _ in open = nil }
        .sheet(isPresented: $picking) {
            ShellMediaPicker(selectionLimit: 1, filter: .images) { items in
                picking = false
                guard let (url, _) = items.first else { return }
                let fx = wholeModel ? ensureWhole() : open.flatMap { ensure(Self.textureKey, part: $0) }
                guard let fx else { return }
                model.setEffectImage(layerId, effect: fx, url: url)
            }
        }
    }

    // ---- Leitura dos efeitos ----------------------------------------------------------
    private func params(_ effect: UInt32) -> [[String: Any]] { model.engine.effectParams(forLayer: layerId, effectId: effect) }
    private func number(_ p: [String: Any]?, _ key: String, _ fallback: Float) -> Float { (p?[key] as? NSNumber)?.floatValue ?? fallback }
    private func value(_ p: [String: Any]?, _ fallback: Float) -> Float {
        ((p?[AureaParamValue] as? [NSNumber])?.first?.floatValue) ?? fallback
    }
    /// "Todas as partes" (parâmetro 2) ligado: é a textura do modelo inteiro.
    private func coversAll(_ e: EffectItem) -> Bool {
        let ps = params(e.effectId)
        return value(ps.count > 2 ? ps[2] : nil, 0) >= 0.5
    }
    private func effect(_ key: String, part: Int) -> EffectItem? {
        let type = fxEffectTypeId(key)
        return model.effects.first { e in
            guard e.typeId == type else { return false }
            let ps = params(e.effectId)
            let first = Int(value(ps.first, 0).rounded())
            if key == Self.hideKey { return first == part + 1 && Int(value(ps.count > 1 ? ps[1] : nil, 0).rounded()) == part + 1 }
            return first == part + 1 && (key != Self.textureKey || !coversAll(e))
        }
    }
    private func ensure(_ key: String, part: Int) -> UInt32? {
        if let fx = effect(key, part: part) { return fx.effectId }
        guard model.addPartEffect(key, part: part) else { return nil }
        return effect(key, part: part)?.effectId
    }
    private var whole: EffectItem? {
        let type = fxEffectTypeId(Self.textureKey)
        return model.effects.first { $0.typeId == type && coversAll($0) }
    }
    /// Cria a textura do modelo inteiro ANTES das de parte (no motor, a de baixo vence):
    /// a imagem de uma parte continua valendo por cima.
    private func ensureWhole() -> UInt32? {
        if let fx = whole { return fx.effectId }
        let type = fxEffectTypeId(Self.textureKey)
        let before = Set(model.effects.map(\.effectId))
        guard model.addPartEffect(Self.textureKey, part: 0),
              let fx = model.effects.first(where: { $0.typeId == type && !before.contains($0.effectId) }) else { return nil }
        model.engine.setEffect(fx.effectId, forLayer: layerId, paramIndex: 2, value: 1)
        if let first = model.effects.firstIndex(where: { $0.typeId == type }),
           let at = model.effects.firstIndex(where: { $0.effectId == fx.effectId }), at > first {
            model.engine.moveEffect(fx.effectId, inLayer: layerId, to: UInt32(first))
        }
        model.commitPendingCommands(); model.refreshModel(force: true)
        return fx.effectId
    }
    /// Animado = keyframe no cabeçote; senão o valor parado (o contrato do EffectsView).
    private func write(_ fx: UInt32, index: UInt32, _ v: Float) {
        guard v.isFinite else { return }
        let ps = params(fx)
        let p = ps.indices.contains(Int(index)) ? ps[Int(index)] : nil
        if (p?[AureaParamAnimated] as? NSNumber)?.boolValue == true {
            model.engine.keyParameter(layerId, property: 31, effect: fx, param: index * 4, time: model.localPlayhead, value: v)
        } else {
            model.engine.setEffect(fx, forLayer: layerId, paramIndex: index, value: v)
        }
        model.commitPendingCommands(); model.refreshModel(force: true)
    }

    // ---- Modelo inteiro --------------------------------------------------------------
    @ViewBuilder private var wholeBody: some View {
        if !am {
            Text(AureaText.t("m3d_texture_hint")).font(.aurea(size: 12)).foregroundStyle(AureaColors.muted)
                .fixedSize(horizontal: false, vertical: true).padding(.bottom, 6)
        }
        textureRows(whole, tag: "panel3d.texture.whole")
    }

    /// As linhas comuns: escolher a imagem, Repetir e voltar à textura do arquivo.
    @ViewBuilder private func textureRows(_ fx: EffectItem?, tag: String) -> some View {
        let filename = fx.map { model.engine.effectImageName($0.effectId, forLayer: layerId) } ?? ""
        PanelItemRow(glyph: CupertinoGlyph.Photo, title: AureaText.t(filename.isEmpty ? "m3d_texture_pick" : "shape3d_image_change"), tag: "\(tag).pick",
                     detail: filename.isEmpty ? AureaText.t("fn_part_texture_none") : filename, chevron: true) { picking = true }
        if let fx {
            let ps = params(fx.effectId)
            // 14/11/2026 (v76): Repetir, Deslocar X/Y e Girar com ◆ (toca na linha, marca no ◆ da
            // esquerda); ROLAR X/Y faz a textura andar sozinha com o tempo (esteira, água, tela).
            textureRuler(fx.effectId, ps, index: 3, key: "fxo_repeat", unit: "%", step: 0.5, decimals: 0, reset: 100,
                         id: "\(tag).repeat", keyable: true)
            if ps.count > 8 {
                sectionTitle("m3d_tex_transform")
                textureRuler(fx.effectId, ps, index: 4, key: "m3d_tex_offset_x", unit: "%", step: 0.5, decimals: 1, reset: 0,
                             id: "\(tag).offsetX", keyable: true)
                textureRuler(fx.effectId, ps, index: 5, key: "m3d_tex_offset_y", unit: "%", step: 0.5, decimals: 1, reset: 0,
                             id: "\(tag).offsetY", keyable: true)
                textureRuler(fx.effectId, ps, index: 6, key: "m3d_tex_rotation", unit: "°", step: 1, decimals: 0, reset: 0,
                             id: "\(tag).rotation", keyable: true)
                sectionTitle("m3d_tex_scroll")
                textureRuler(fx.effectId, ps, index: 7, key: "m3d_tex_scroll_x", unit: "%/s", step: 1, decimals: 0, reset: 0,
                             id: "\(tag).scrollX", keyable: false)
                textureRuler(fx.effectId, ps, index: 8, key: "m3d_tex_scroll_y", unit: "%/s", step: 1, decimals: 0, reset: 0,
                             id: "\(tag).scrollY", keyable: false)
                if !am {
                    Text(AureaText.t("m3d_tex_scroll_hint")).font(.aurea(size: 12)).foregroundStyle(AureaColors.muted)
                        .fixedSize(horizontal: false, vertical: true)
                }
            }
            PanelItemRow(glyph: CupertinoGlyph.ArrowCounterclockwise, title: AureaText.t("m3d_texture_original"), tag: "\(tag).remove") {
                model.engine.removeEffect(fx.effectId, fromLayer: layerId); model.refreshModel(force: true)
            }
        }
    }

    private func sectionTitle(_ key: String) -> some View { Panel3DTitle(key) }
    /// Uma régua da textura (parâmetro `index` do efeito). `keyable`: tocar/arrastar escolhe a
    /// linha e o ◆ da coluna da esquerda marca o keyframe dela (Model3DKeyTarget, como no Material).
    @ViewBuilder private func textureRuler(_ fx: UInt32, _ ps: [[String: Any]], index: Int, key: String, unit: String, step: Float,
                                           decimals: Int, reset: Float, id: String, keyable: Bool) -> some View {
        if ps.indices.contains(index) {
            let p = ps[index]
            let keys = Model3DKeyTarget.shared
            let look: KeyframeLook = keyable ? effectLook(fx, UInt32(index)) : .none
            let toggle = { toggleEffectKey(fx, UInt32(index)) }
            let _ = { if keyable { DispatchQueue.main.async { keys.sync(id, look: look, toggle: toggle) } } }()
            NativePanelRuler(label: AureaText.t(key), value: value(p, reset), step: step,
                             range: number(p, AureaParamMin, -100)...number(p, AureaParamMax, 100), unit: unit, decimals: decimals,
                             reset: reset, keypad: true, look: look, toggleKey: am && keyable ? toggle : nil, selected: keyable && keys.tag == id,
                             onSelect: keyable ? ({ keys.claim(id, look: look, toggle: toggle) } as () -> Void) : nil,
                             identifier: id) {
                if keyable { keys.claim(id, look: look, toggle: toggle) }
                write(fx, index: UInt32(index), $0)
            }
        }
    }
    private func effectLook(_ fx: UInt32, _ index: UInt32) -> KeyframeLook {
        let keys = (model.keysForLayer(layerId) ?? []).filter { $0.property == 31 && $0.effectIndex == fx && $0.paramIndex / 4 == index }
        return keys.contains { $0.time == model.localPlayhead } ? .keyHere : keys.isEmpty ? .none : .animated
    }
    /// ◆ do parâmetro no cabeçote (o mesmo caminho da lista de efeitos), num passo de desfazer.
    private func toggleEffectKey(_ fx: UInt32, _ index: UInt32) {
        guard model.selectedLayer?.locked != true else { return }
        let time = model.localPlayhead
        let here = (model.keysForLayer(layerId) ?? []).filter {
            $0.property == 31 && $0.effectIndex == fx && $0.paramIndex / 4 == index && $0.time == time
        }
        model.beginGesture("keyframe da textura 3D")
        if here.isEmpty {
            let ps = params(fx)
            let v = value(ps.indices.contains(Int(index)) ? ps[Int(index)] : nil, 0)
            model.engine.keyParameter(layerId, property: 31, effect: fx, param: index * 4, time: time, value: v)
        } else {
            for key in here {
                model.engine.editTrackKey(layerId, property: key.property, effect: key.effectIndex, param: key.paramIndex, time: key.time,
                                          action: 1, value: key.value, targetTime: key.time, interpolation: key.interpolation, handles: [])
            }
        }
        model.commitPendingCommands()
        model.endGesture()
        model.refreshModel(force: true)
    }

    // ---- Lista -------------------------------------------------------------------

    @ViewBuilder private var listBody: some View {
        if am {
            AmCard(AureaText.t("shape3d_parts"), id: "panel3d.parts") {
                ForEach(Array(names.enumerated()), id: \.offset) { i, n in
                    let state = stateOf(i)
                    AmNavRow(glyph: CupertinoGlyph.CubeBox, label: n.isEmpty ? AureaText.t("fx3d_part_n", i + 1) : n, tag: "panel3d.part.\(i)",
                             value: state.isEmpty ? nil : state) { open = i }
                }
            }
        } else { classicList }
    }
    /// O que a parte tem: textura própria, escondida.
    private func stateOf(_ i: Int) -> String {
        let textured = effect(Self.textureKey, part: i) != nil
        let hidden = effect(Self.hideKey, part: i)?.enabled == true
        return [textured ? AureaText.t("m3d_part_own_texture") : nil, hidden ? AureaText.t("m3d_part_hidden") : nil]
            .compactMap { $0 }.joined(separator: " · ")
    }
    @ViewBuilder private var classicList: some View {
        Text(AureaText.t("fn_part_list_hint")).font(.aurea(size: 12)).foregroundStyle(AureaColors.muted)
            .fixedSize(horizontal: false, vertical: true).padding(.bottom, 4)
        ForEach(Array(names.enumerated()), id: \.offset) { i, n in
            let name = n.isEmpty ? AureaText.t("fx3d_part_n", i + 1) : n
            let hidden = effect(Self.hideKey, part: i)?.enabled == true
            let state = stateOf(i)
            Button { open = i } label: {
                HStack(spacing: 10) {
                    CupertinoGlyph.text(CupertinoGlyph.CubeBox, size: 18, color: hidden ? AureaColors.muted : AureaColors.text)
                    Text(name).font(.aurea(size: 14, weight: .semibold)).foregroundStyle(AureaColors.text).lineLimit(1)
                        .frame(maxWidth: .infinity, alignment: .leading)
                    if !state.isEmpty { Text(state).font(.aurea(size: 12)).foregroundStyle(AureaColors.accent).lineLimit(1) }
                    CupertinoGlyph.text(CupertinoGlyph.ChevronRight, size: 14, color: AureaColors.muted).mirrorsInRtl()
                }.padding(.horizontal, 12).frame(minHeight: 48).contentShape(Rectangle())
                    .background(AureaColors.fxLowSurface, in: RoundedRectangle(cornerRadius: 6))
            }
            .buttonStyle(AureaPressStyle(shrink: 1)).padding(.vertical, 2)
            .accessibilityLabel(name)
            .accessibilityValue(state)
            .accessibilityIdentifier("panel3d.part.\(i)")
        }
    }

    // ---- Parte aberta ------------------------------------------------------------------
    @ViewBuilder private func openBody(_ part: Int) -> some View {
        let name = names[part].isEmpty ? AureaText.t("fx3d_part_n", part + 1) : names[part]
        HStack(spacing: 0) {
            Button { open = nil } label: {
                CupertinoGlyph.text(CupertinoGlyph.ChevronLeft, size: 18, color: AureaColors.text).mirrorsInRtl()
                    .frame(width: 48, height: 48).contentShape(Rectangle())
            }.buttonStyle(.plain).accessibilityLabel(AureaText.t("fn_part_back")).accessibilityIdentifier("panel3d.part.back")
            Text(name).font(.aurea(size: 15, weight: .bold)).lineLimit(1).frame(maxWidth: .infinity, alignment: .leading)
        }.accessibilityElement(children: .contain).accessibilityIdentifier("panel3d.part.open")
        AmGroup("fx3d_name_part_transform", id: "panel3d.part.transformCard") { transformRows(part) }
        if !animationOnly {
            AmGroup("c3d_tab_image", id: "panel3d.part.textureCard") { textureBody(part) }
        }
    }
    @ViewBuilder private func transformRows(_ part: Int) -> some View {
        let transformKey = "aurea.3d.part_transform"
        if let transform = effect(transformKey, part: part) {
            let ps = params(transform.effectId)
            if !am { sectionTitle("fx3d_name_part_transform") }
            ForEach(Array(ps.indices.dropFirst()), id: \.self) { index in
                let parameter = ps[index]
                partTransformRuler(transform.effectId, parameter, index: index)
            }
        } else {
            PanelItemRow(glyph: CupertinoGlyph.CubeBox, title: AureaText.t("fx3d_name_part_transform"), tag: "panel3d.part.animate") {
                _ = ensure(transformKey, part: part)
            }
        }
    }
    @ViewBuilder private func textureBody(_ part: Int) -> some View {
        textureRows(effect(Self.textureKey, part: part), tag: "panel3d.part.texture")
        let hide = effect(Self.hideKey, part: part)
        NativePanelToggle(AureaText.t("fn_part_hide"), checked: hide?.enabled == true) { on in
            if on, hide == nil {
                if let fx = ensure(Self.hideKey, part: part) {
                    model.engine.setEffect(fx, forLayer: layerId, paramIndex: 1, value: Float(part + 1))
                    model.commitPendingCommands(); model.refreshModel(force: true)
                }
            } else if let hide {
                model.engine.setEffect(hide.effectId, forLayer: layerId, enabled: on); model.refreshModel(force: true)
            }
        }.padding(.top, am ? 0 : 6).accessibilityIdentifier("panel3d.part.hide")
    }

    private func partTransformRuler(_ effect: UInt32, _ parameter: [String: Any], index: Int) -> some View {
        let id = "panel3d.part.transform.\(index)"
        let look = effectLook(effect, UInt32(index))
        let toggle = { toggleEffectKey(effect, UInt32(index)) }
        let keys = Model3DKeyTarget.shared
        let _ = DispatchQueue.main.async { keys.sync(id, look: look, toggle: toggle) }
        let axes = ["X", "Y", "Z"]
        let label: String
        switch index {
        case 1...3: label = AureaText.t("part_position_axis", axes[index - 1])
        case 4...6: label = AureaText.t("edt_rotation_axis", axes[index - 4])
        case 7: label = AureaText.t("fxl_scale")
        case 8...10: label = AureaText.t("part_pivot_axis", axes[index - 8])
        default: label = AureaText.t("part_scale_axis", axes[index - 11])
        }
        return NativePanelRuler(label: label, value: value(parameter, 0),
            step: (4...6).contains(index) ? 1 : 0.5,
            range: number(parameter, AureaParamMin, -300)...number(parameter, AureaParamMax, 400),
            unit: (4...6).contains(index) ? "°" : "%", decimals: 1,
            reset: (index == 7 || index >= 11) ? 100 : 0, keypad: true, look: look, toggleKey: am ? toggle : nil,
            selected: keys.tag == id, onSelect: { keys.claim(id, look: look, toggle: toggle) }, identifier: id) {
                keys.claim(id, look: look, toggle: toggle)
                write(effect, index: UInt32(index), $0)
            }
    }
}

/// EXPLOSÃO (`aurea.3d.explode`): o objeto 3D INTEIRO (modelo, forma ou texto 3D) em
/// pedaços — efeito do objeto, não de uma parte (por isso `addCatalogEffect`, não
/// `addPartEffect`, que gravaria a parte no 1º parâmetro). Uma vez por camada: já
/// aplicado, só abre os Efeitos. Pago (o motor decide, HyperEffectGate): sem o acesso
/// o cartão leva o cadeado e abre o paywall. Par de `Explode3DCard` (Element3DPanel.kt),
/// id `panel3d.fx.explode`.
private struct Explode3DCard: View {
    @EnvironmentObject private var model: AureaModel
    @ObservedObject private var entitlements = HyperEntitlements.shared
    @State private var paywall: PaidItem?
    @Environment(\.amParams) private var am
    private let layerId: Int64
    private let beforeAction: () -> Void
    init(layerId: Int64, beforeAction: @escaping () -> Void = {}) { self.layerId = layerId; self.beforeAction = beforeAction }

    private var type: UInt32 { fxEffectTypeId("aurea.3d.explode") }
    private func press(_ locked: Bool) {
        beforeAction()
        if model.effects.contains(where: { $0.typeId == type }) {
            model.openPanel(.effects)
        } else if locked {
            paywall = .effect(type, name: AureaText.t("fx3d_name_explode"))
        } else {
            model.addCatalogEffect(type, layers: [layerId])
            model.openPanel(.effects)
        }
    }

    var body: some View {
        let locked = HyperEffectGate.locked(typeId: type)
        Group { if am { AnyView(amRow(locked)) } else { AnyView(classic(locked)) } }
            .sheet(item: $paywall) { item in PaywallSheet(item: item) { paywall = nil } }
    }
    /// A linha acaba numa seta: o cadeado fica antes dela, não por cima.
    private func amRow(_ locked: Bool) -> some View {
        AmNavRow(label: AureaText.t("fx3d_name_explode"), tag: "panel3d.fx.explode") { press(locked) }
            .overlay(alignment: .trailing) { if locked { HyperLockBadge().padding(.trailing, 38).allowsHitTesting(false) } }
            .accessibilityValue(locked ? AureaText.t("hyper_effect_locked") : "")
    }
    private func classic(_ locked: Bool) -> some View {
        Button { press(locked) } label: {
            // 18/12/2026: linha com ícone e seta (par do `ActionCard` 3D no Android).
            HStack(spacing: 12) {
                Text(String(CupertinoGlyph.WandStars)).font(CupertinoFont.font(18)).foregroundStyle(AureaColors.accent).accessibilityHidden(true)
                VStack(alignment: .leading, spacing: 2) {
                    Text(AureaText.t("fx3d_name_explode")).font(.aurea(size: 14, weight: .semibold)).foregroundStyle(AureaColors.text)
                    Text(AureaText.t("fx3d_desc_explode")).font(.aurea(size: 12)).foregroundStyle(AureaColors.muted).lineLimit(2)
                }.frame(maxWidth: .infinity, alignment: .leading)
                Text(String(CupertinoGlyph.ChevronRight)).font(CupertinoFont.font(13)).foregroundStyle(AureaColors.muted).accessibilityHidden(true)
            }
            .padding(.horizontal, 14).padding(.vertical, 8)
            .frame(minHeight: 52)
            .background(AureaColors.chip, in: RoundedRectangle(cornerRadius: 14))
            .overlay(alignment: .topTrailing) { if locked { HyperLockBadge().padding(6) } }
            .contentShape(Rectangle())
        }
        .buttonStyle(AureaPressStyle())
        .padding(.vertical, 4)
        .accessibilityElement(children: .combine)
        .accessibilityLabel(AureaText.t("fx3d_name_explode") + (locked ? " · " + AureaText.t("hyper_effect_locked") : ""))
        .accessibilityHint(AureaText.t("fx3d_desc_explode"))
        .accessibilityIdentifier("panel3d.fx.explode")
    }
}

// MARK: - Céu (nuvem 3D)

/// Os 20 tipos da nuvem, na ordem do motor (cloud3d::kTypeCount), em cinco grupos.
private let cloudSkyGroups: [(key: String, types: [(value: Int, key: String)])] = [
    ("cloud3d_group_low", [(0, "fxo_cloud_cumulus"), (1, "fxo_cloud_towering_cumulus"), (2, "fxo_cloud_stratus"),
                           (3, "fxo_cloud_stratocumulus"), (4, "fxo_cloud_nimbostratus")]),
    ("cloud3d_group_mid", [(5, "fxo_cloud_altocumulus"), (6, "fxo_cloud_altostratus"), (7, "fxo_cloud_lenticular")]),
    ("cloud3d_group_high", [(8, "fxo_cloud_cirrus"), (9, "fxo_cloud_cirrostratus"), (10, "fxo_cloud_cirrocumulus")]),
    ("cloud3d_group_storm", [(11, "fxo_cloud_cumulonimbus"), (12, "fxo_cloud_mammatus"), (13, "fxo_cloud_shelf"),
                             (14, "fxo_cloud_roll")]),
    ("cloud3d_group_ground", [(15, "fxo_cloud_fog_bank"), (16, "fxo_cloud_mist"), (17, "fxo_cloud_smoke"),
                              (18, "fxo_cloud_dust"), (19, "fxo_cloud_ash")]),
]

/// Aba CÉU da nuvem 3D (10/12/2026): o tipo em fichas por grupo (baixas, médias,
/// altas, tempestade, rasteiras), "Sortear" outra forma do mesmo tipo e, abaixo,
/// o efeito Nuvem 3D do motor (Forma · Luz · Movimento · Realismo), com os
/// keyframes de qualquer efeito. Nuvem antiga (sem o efeito) continua igual até
/// a pessoa escolher um tipo. Par do Android: CloudSkyTab.kt.
struct CloudSkyTab: View {
    @EnvironmentObject private var model: AureaModel
    let layerId: Int64
    /// Fluxo novo: as abas do painel 3D, levadas para a moldura do efeito.
    var hostTabs: [PanelTab] = []
    var hostTab: String? = nil
    var onHostTab: (String) -> Void = { _ in }
    @State private var shownGroup: Int?
    @State private var pending: Int?
    @Environment(\.amParams) private var am
    @Environment(\.aureaMin) private var bare

    static var effectType: UInt32 { fxEffectTypeId("aurea.shape3d.cloud") }
    private var type: UInt32 { Self.effectType }
    private var effect: EffectItem? { model.effects.first { $0.typeId == type } }

    /// (valor, animado) do parâmetro `index` do efeito da nuvem.
    private func param(_ index: Int) -> (value: Float, animated: Bool)? {
        guard let effect else { return nil }
        guard let row = model.engine.effectParams(forLayer: layerId, effectId: effect.effectId)
            .first(where: { ($0["index"] as? NSNumber)?.intValue == index }) else { return nil }
        let value = (row["value"] as? [NSNumber])?.first?.floatValue ?? 0
        return (value, row["animated"] as? Bool ?? false)
    }
    /// Mesmo contrato do EffectsView: parâmetro animado ganha keyframe no cabeçote.
    private func write(_ index: Int, _ value: Float) {
        guard let effect, model.selectedLayer?.locked != true, let current = param(index) else { return }
        if current.animated {
            model.engine.keyParameter(layerId, property: 31, effect: effect.effectId, param: UInt32(index) * 4,
                                      time: model.localPlayhead, value: value)
        } else {
            model.engine.setEffect(effect.effectId, forLayer: layerId, paramIndex: UInt32(index), value: value)
        }
        model.commitPendingCommands(); model.refreshSelectedLayer()
    }
    private func pick(_ value: Int) {
        if effect != nil { write(0, Float(value)) }
        else {
            pending = value
            model.engine.run { $0.addEffect(type, toLayer: layerId, at: UInt32.max) }
            model.commitPendingCommands(); model.refreshSelectedLayer()
        }
    }
    private func applyPending() {
        guard let value = pending, effect != nil, param(0) != nil else { return }
        pending = nil
        write(0, Float(value))
    }
    private func reroll(_ value: Int) {
        var next = Int.random(in: 1...99_999)
        if next == value { next = next % 99_999 + 1 }
        write(1, Float(next))
    }

    var body: some View {
        Group { if am { AnyView(amBody) } else { AnyView(classic) } }
            .onChange(of: model.effects) { _ in applyPending() }
            .onChange(of: layerId) { _ in pending = nil; shownGroup = nil }
    }
    /// Jeito do Alight Motion: o tipo numa faixa no alto e, embaixo, as seções do efeito.
    @ViewBuilder private var amBody: some View {
        if effect != nil {
            EffectsView(focusedType: type, embedded: true, hostTabs: hostTabs, hostTab: hostTab, onHostTab: onHostTab, hostHead: AnyView(amHead))
        } else {
            VStack(alignment: .leading, spacing: 0) {
                amHead
                AmNote(text: AureaText.t("cloud3d_legacy_hint"))
                Spacer(minLength: 0)
            }.frame(maxWidth: .infinity, maxHeight: .infinity, alignment: .topLeading)
        }
    }
    private var amHead: some View {
        let current = pending ?? Int((param(0)?.value ?? -1).rounded())
        let types = cloudSkyGroups.flatMap { $0.types }
        let at = types.firstIndex { $0.value == current } ?? -1
        var headers: [Int: String] = [:]
        var start = 0
        for group in cloudSkyGroups { headers[start] = AureaText.t(group.key); start += group.types.count }
        let names = types.map { AureaText.t($0.key) }
        return HStack(spacing: 0) {
            AmLabel(label: AureaText.t("cloud3d_type_title"))
            FxDropdownBox(text: names.indices.contains(at) ? names[at] : "—", options: names, selected: at, tag: "panel3d.sky.type",
                          label: AureaText.t("cloud3d_type_title"), headers: headers) { pick(types[$0].value) }
            if effect != nil, let seed = param(1) {
                Button { reroll(Int(seed.value.rounded())) } label: {
                    CupertinoGlyph.text(CupertinoGlyph.Arrow2Squarepath, size: 19, color: AureaColors.accent)
                        .frame(width: 48, height: AmMetrics.row).contentShape(Rectangle())
                }
                .buttonStyle(AureaPressStyle())
                .accessibilityLabel(AureaText.t("cloud3d_reroll")).accessibilityHint(AureaText.t("cloud3d_reroll_desc"))
                .accessibilityIdentifier("panel3d.sky.reroll")
            } else { Color.clear.frame(width: 6, height: 1) }
        }
        .frame(minHeight: AmMetrics.row)
        .background(bare ? Color.clear : AureaColors.fxListSurface, in: RoundedRectangle(cornerRadius: AmMetrics.radius))
        .padding(.horizontal, bare ? 0 : 6).padding(.top, bare ? 0 : 6)
        .accessibilityElement(children: .contain).accessibilityIdentifier("panel3d.sky")
    }
    private var classic: some View {
        let current = Int((param(0)?.value ?? -1).rounded())
        let currentGroup = cloudSkyGroups.firstIndex { $0.types.contains { $0.value == current || $0.value == pending } } ?? 0
        let shown = shownGroup ?? currentGroup
        return VStack(alignment: .leading, spacing: 0) {
            VStack(alignment: .leading, spacing: 0) {
                HStack {
                    Text(AureaText.t("cloud3d_type_title"))
                        .font(.aurea(size: 12)).foregroundStyle(AureaColors.muted)
                    Spacer(minLength: 8)
                    if effect != nil, let seed = param(1) {
                        let value = Int(seed.value.rounded())
                        Text("\(AureaText.t("cloud3d_seed")) \(value)")
                            .font(.aurea(size: 11.5)).foregroundStyle(AureaColors.muted)
                        Button { reroll(value) } label: {
                            Text(AureaText.t("cloud3d_reroll"))
                                .font(.aurea(size: 12)).foregroundStyle(AureaColors.text)
                                .padding(.horizontal, 12).padding(.vertical, 6)
                                .background(AureaColors.chip, in: RoundedRectangle(cornerRadius: 8))
                        }
                        .buttonStyle(.plain)
                        .accessibilityLabel(AureaText.t("cloud3d_reroll"))
                        .accessibilityHint(AureaText.t("cloud3d_reroll_desc"))
                        .accessibilityIdentifier("panel3d.sky.reroll")
                    }
                }
                if effect == nil {
                    Text(AureaText.t("cloud3d_legacy_hint"))
                        .font(.aurea(size: 12)).foregroundStyle(AureaColors.muted)
                        .padding(.top, 6)
                }
                // Duas linhas: o grupo (abre no do tipo atual) e os tipos dele.
                ScrollView(.horizontal, showsIndicators: false) {
                    HStack(spacing: 6) {
                        ForEach(Array(cloudSkyGroups.enumerated()), id: \.offset) { entry in
                            let on = entry.offset == shown
                            Button { shownGroup = entry.offset } label: {
                                Text(AureaText.t(entry.element.key))
                                    .font(.aurea(size: 11.5))
                                    .foregroundStyle(on ? AureaColors.text : AureaColors.muted)
                                    .padding(.horizontal, 10).padding(.vertical, 4)
                                    .background(on ? AureaColors.contentStrongLine : Color.clear, in: RoundedRectangle(cornerRadius: 14))
                            }
                            .buttonStyle(.plain)
                            .accessibilityAddTraits(on ? .isSelected : [])
                            .accessibilityIdentifier("panel3d.sky.group.\(entry.offset)")
                        }
                    }
                }
                .padding(.top, 8)
                if cloudSkyGroups.indices.contains(shown) {
                    let group = cloudSkyGroups[shown]
                    ScrollView(.horizontal, showsIndicators: false) {
                        HStack(spacing: 6) {
                            ForEach(Array(group.types.enumerated()), id: \.offset) { entry in
                                let item = entry.element
                                let on = item.value == current || item.value == pending
                                Button { pick(item.value) } label: {
                                    Text(AureaText.t(item.key))
                                        .font(.aurea(size: 12))
                                        .foregroundStyle(on ? AureaColors.onAccent : AureaColors.text)
                                        .padding(.horizontal, 11).padding(.vertical, 6)
                                        .background(on ? AureaColors.accent : AureaColors.chip, in: RoundedRectangle(cornerRadius: 8))
                                }
                                .buttonStyle(.plain)
                                .accessibilityLabel("\(AureaText.t(group.key)): \(AureaText.t(item.key))")
                                .accessibilityAddTraits(on ? .isSelected : [])
                                .accessibilityIdentifier("panel3d.sky.type.\(item.value)")
                            }
                        }
                    }
                    .padding(.top, 6)
                }
                if effect != nil {
                    Text(AureaText.t("cloud3d_hint"))
                        .font(.aurea(size: 11.5)).foregroundStyle(AureaColors.muted)
                        .padding(.top, 8)
                }
            }
            .padding(.init(top: 10, leading: 14, bottom: 4, trailing: 14))
            // Forma, Luz, Movimento e Realismo: o cartão do efeito (seções, ◆ e curvas de sempre).
            if effect != nil {
                EffectsView(focusedType: type, embedded: true)
            } else {
                Spacer(minLength: 0)
            }
        }
        .frame(maxWidth: .infinity, maxHeight: .infinity, alignment: .topLeading)
        .accessibilityIdentifier("panel3d.sky")
    }
}
