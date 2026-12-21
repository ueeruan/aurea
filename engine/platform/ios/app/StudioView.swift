import SwiftUI
import UIKit
import UniformTypeIdentifiers

// =============================================================================
//  A EDIÇÃO (1.1.5), par do StudioScreen.kt: a segunda interface do editor,
//  escolhida ao criar o projeto ou em Ajustes do projeto › Edição. Prévia em cima, barra de
//  reprodução, faixas da frente para o fundo e, no rodapé, o que dá para
//  adicionar ou as ferramentas da camada escolhida.
//
//  As regras são do motor; os painéis são os do AUREA, menos Transformar e Som
//  (StudioPanels.swift). As faixas moram em StudioTimeline.swift.
// =============================================================================

private enum StudioBar {
    static let project: CGFloat = 50
    static let panel: CGFloat = 44
    static let text: CGFloat = 52
    static let play: CGFloat = 40
    static let levels: CGFloat = 40
    static let strip: CGFloat = 78
    static let quick: CGFloat = 44
    static let maxDepth = 5
}

/// Um item do rodapé (adicionar ou ferramenta da camada).
private struct StudioTool: Identifiable {
    let id: String
    let icon: EditIcon
    let label: String
    let action: () -> Void
}

private enum StudioChoice: Int, Identifiable {
    case speed, interpolate
    var id: Int { rawValue }
}

/// As alturas de cada pedaço da tela, numa conta só.
private struct StudioLayout {
    let top: CGFloat
    let preview: CGFloat
    let lower: CGFloat
    let timeline: CGFloat
    let panel: CGFloat
    let footer: CGFloat

    init(total: CGFloat, wide: Bool, fullscreen: Bool, texting: Bool, panelOpen: Bool, levels: CGFloat, footer: CGFloat) {
        self.footer = footer
        let bar: CGFloat = panelOpen ? StudioBar.panel : StudioBar.project
        top = fullscreen ? 0 : texting ? StudioBar.text : bar
        let room: CGFloat = max(0, total - top)
        let wanted: CGFloat = min(max(total * 0.42, 190), 380)
        let largest: CGFloat = max(0, total - bar - StudioBar.play - StudioBar.strip - 96)
        let panelH: CGFloat = min(wanted, largest)
        let lanes: CGFloat = min(256, max(total * 0.36, 132))
        if fullscreen {
            preview = max(0, room - StudioBar.play); lower = 0; timeline = 0; panel = 0
        } else if wide {
            preview = max(0, room - StudioBar.play); lower = room
            timeline = max(0, room - levels - footer)
            panel = max(0, room - StudioBar.strip)
        } else if texting {
            let half: CGFloat = min(total * 0.32, room - 180)
            preview = min(room, max(72, half)); lower = max(0, room - preview); timeline = 0; panel = 0
        } else {
            lower = panelOpen ? StudioBar.strip + panelH : levels + lanes + footer
            preview = max(0, room - StudioBar.play - lower)
            timeline = lanes; panel = panelH
        }
    }
}

struct StudioView: View {
    @EnvironmentObject private var model: AureaModel
    @EnvironmentObject private var shell: ShellPresentation
    @State private var choice: StudioChoice?
    @State private var replaceTarget: LayerRef?
    @State private var pickingOverlay = false
    /// A biblioteca de transições do corte ao lado da camada escolhida.
    @State private var transitions = false
    /// A última ferramenta tocada: o rodapé volta nela quando o painel fecha.
    @State private var lastTool: String?
    @ScaledMetric(relativeTo: .caption) private var fontScale: CGFloat = 1

    private var depth: Int { Int(model.engine.precompDepth) }
    private var layer: LayerItem? { model.selectedLayer }
    private var picking: Bool { model.timelineLayerSelectMode }
    private var panelOpen: Bool { model.panel != .none && model.panel != .dock && !model.fullscreen }
    private var texting: Bool { model.textModeActive && !model.fullscreen }

    var body: some View {
        GeometryReader { geometry in
            let width: CGFloat = geometry.size.width
            let height: CGFloat = geometry.size.height
            let wide: Bool = width >= 600 && width > height && !model.fullscreen
            let scale: CGFloat = min(max(fontScale, 1), 2)
            let layout = StudioLayout(total: height, wide: wide, fullscreen: model.fullscreen, texting: texting, panelOpen: panelOpen,
                                      levels: depth > 0 ? StudioBar.levels : 0, footer: 86 + 24 * (scale - 1))
            let curveOver: Bool = panelOpen && model.panel == .curve && !wide
            screen(layout, wide: wide, width: width, curveOver: curveOver)
                .overlay(alignment: .top) {
                    if curveOver {
                        NativeCurvePanel(studio: StudioCurveFrame(preview: layout.preview, gap: StudioBar.play + StudioBar.strip))
                            .frame(height: max(0, height - layout.top))
                            .padding(.top, layout.top)
                    }
                }
        }
        .overlay(alignment: .top) { if texting { TextStylePopupLayer(top: StudioBar.text) } }
        .background(AureaColors.editorCanvas.ignoresSafeArea())
        .onAppear { ViewModeState.shared.columnOpen = false }
        .onChange(of: model.primarySelection) { _ in lastTool = nil }
        .sheet(item: $choice) { kind in
            StudioChoiceSheet(choice: kind) { mode in pick(kind, mode) }
                .environmentObject(model)
                .presentationDetents([.height(kind == .speed ? 300 : 240)])
        }
        .sheet(item: $replaceTarget) { target in
            ShellMediaPicker(selectionLimit: 1, filter: .any(of: [.images, .videos])) { items in
                replaceTarget = nil
                if let (url, video) = items.first { model.replaceMedia(layer: target.id, url: url, video: video) }
            }
        }
        .background(Color.clear.sheet(isPresented: $pickingOverlay) {
            // Sobreposição: luzes, poeira e vazamentos filmados no preto entram em Tela (4).
            ShellMediaPicker(selectionLimit: 0, filter: .any(of: [.images, .videos])) { items in
                pickingOverlay = false
                model.pendingOverlayImport = false
                model.importMediaBatch(items, blendMode: 4)
            }
        })
        .background(Color.clear.fullScreenCover(isPresented: $transitions) {
            CutTransitionLibraryView(onDismiss: { transitions = false }, onApply: { transitions = false }).environmentObject(model)
        })
        .accessibilityElement(children: .contain)
        .accessibilityIdentifier("studio")
    }

    private func screen(_ layout: StudioLayout, wide: Bool, width: CGFloat, curveOver: Bool) -> some View {
        let arrange: AnyLayout = wide ? AnyLayout(HStackLayout(spacing: 0)) : AnyLayout(VStackLayout(spacing: 0))
        return VStack(spacing: 0) {
            if !model.fullscreen { topBar.frame(height: layout.top) }
            arrange {
                VStack(spacing: 0) {
                    preview(layout.preview)
                    if wide || !texting { StudioPlayBar() }
                }
                .frame(maxWidth: .infinity)
                if !model.fullscreen {
                    lower(layout, curveOver: curveOver)
                        .frame(width: wide ? width / 2 : nil, height: layout.lower, alignment: .top)
                }
            }
        }
    }

    @ViewBuilder private var topBar: some View {
        if texting { TextStyleBar() }
        else if panelOpen { StudioPanelBar(layer: layer) }
        else if let layer, !picking { StudioLayerBar(layer: layer) }
        else { StudioProjectBar() }
    }

    private func preview(_ height: CGFloat) -> some View {
        let camera: Bool = model.layers.contains { $0.kind == 8 }
        let sceneView: Bool = camera && !model.fullscreen && !panelOpen && !texting && depth == 0
        return PreviewStage(height: height)
            .environment(\.layoutDirection, .leftToRight)
            .accessibilityIdentifier("studio.preview")
            .overlay { if model.layers.isEmpty && !model.fullscreen { addMediaButton } }
            .overlay(alignment: .bottomLeading) { if sceneView { sceneViewButton } }
    }

    private var addMediaButton: some View {
        Button(action: addMedia) {
            VStack(spacing: 8) {
                EditToolIcon(icon: .plus, color: AureaColors.accent, size: 24)
                    .frame(width: 52, height: 52)
                    .background(AureaColors.accentDim, in: RoundedRectangle(cornerRadius: 14))
                Text(AureaText.t("studio_add_media")).font(.aurea(size: 13, weight: .semibold)).foregroundColor(AureaColors.text)
            }
            .padding(20).contentShape(Rectangle())
        }
        .buttonStyle(AureaPressStyle(shrink: 0.95))
        .accessibilityIdentifier("studio.addMedia")
    }

    /// Com uma câmera no projeto: abre a cena 3D vista por fora da câmera.
    private var sceneViewButton: some View {
        Button { model.pause(); model.enterSceneEditor() } label: {
            HStack(spacing: 7) {
                EditToolIcon(icon: .cube, size: 18)
                Text(AureaText.t("studio_scene_view")).font(.aurea(size: 13, weight: .bold)).foregroundColor(AureaColors.text).lineLimit(1)
            }
            .padding(.horizontal, 12).frame(height: 38)
            .background(AureaColors.editorRowPill, in: Capsule())
        }
        .buttonStyle(AureaPressStyle(shrink: 0.95))
        .padding(10)
        .accessibilityIdentifier("studio.sceneView")
    }

    @ViewBuilder private func lower(_ layout: StudioLayout, curveOver: Bool) -> some View {
        if texting {
            TextEditPanel().frame(height: layout.lower)
        } else if panelOpen {
            VStack(spacing: 0) {
                StudioTimeline(single: layer != nil).frame(height: StudioBar.strip)
                if curveOver { Color.clear.frame(height: layout.panel) } else { panelBody.frame(height: layout.panel) }
            }
        } else {
            VStack(spacing: 0) {
                if depth > 0 { StudioLevels(depth: depth) }
                lanes.frame(height: layout.timeline)
                footer.frame(height: layout.footer)
            }
        }
    }

    private var panelBody: some View {
        ContextSheet(metrics: EditorMetrics(topBar: 0, preview: 0, strip: 0, transport: 0, timeline: 0, sheet: 0))
            .background(AureaColors.editorPanel)
            .accessibilityElement(children: .contain)
            .accessibilityIdentifier("studio.panel")
    }

    private var lanes: some View {
        let quick: LayerItem? = picking ? nil : layer
        let music: (() -> Void)? = depth == 0 ? { addMusic() } : nil
        return StudioTimeline(single: false, bottomInset: quick != nil ? 52 : 0, onMusic: music)
            .overlay(alignment: .bottom) {
                if let quick { StudioQuickBar(clock: model.playheadClock, layer: quick).padding(.bottom, 4) }
            }
    }

    // --- Rodapé ---------------------------------------------------------------

    @ViewBuilder private var footer: some View {
        if picking { pickingFooter }
        else {
            let tools: [StudioTool] = layer.map { layerTools($0) } ?? addTools
            ScrollViewReader { proxy in
                ScrollView(.horizontal, showsIndicators: false) {
                    HStack(spacing: 0) {
                        ForEach(tools) { tool in footerButton(tool) }
                    }
                    .padding(.horizontal, 8)
                    .frame(maxHeight: .infinity)
                }
                .onAppear { if let lastTool { proxy.scrollTo(lastTool, anchor: .center) } }
            }
            .id(layer?.id ?? 0)
            .background(AureaColors.editorBar)
            .accessibilityElement(children: .contain)
            .accessibilityIdentifier("studio.footer")
        }
    }

    @ViewBuilder private func footerButton(_ tool: StudioTool) -> some View {
        if layer == nil { StudioAddButton(tool: tool).id(tool.id) }
        else {
            StudioToolButton(tool: StudioTool(id: tool.id, icon: tool.icon, label: tool.label) { lastTool = tool.id; tool.action() }).id(tool.id)
        }
    }

    private var pickingFooter: some View {
        let count = model.selection.count
        return HStack(spacing: 0) {
            Text(AureaText.t("studio_selected", count)).font(.aurea(size: 13, weight: .semibold)).foregroundColor(AureaColors.text)
                .padding(.leading, 6)
            Spacer(minLength: 0)
            if depth < StudioBar.maxDepth {
                StudioToolButton(tool: tool("group", .groupLayers, "studio_group") {
                    model.changeTimelineLayerSelectMode(false)
                    model.groupSelection()
                }, enabled: count > 0)
            }
            StudioToolButton(tool: tool("duplicate", .duplicate, "edit_clip_duplicate") {
                model.duplicateSelectedLayers()
                model.changeTimelineLayerSelectMode(false)
            }, enabled: count > 0)
            StudioToolButton(tool: tool("delete", .delete, "edit_clip_delete") {
                model.deleteSelectedLayers()
                model.changeTimelineLayerSelectMode(false)
            }, enabled: count > 0)
            StudioIconButton(icon: .close, label: AureaText.t("common_cancel"), tag: "studio.picking.cancel") {
                model.clearSelection()
                model.changeTimelineLayerSelectMode(false)
            }
        }
        .padding(.horizontal, 8)
        .frame(maxHeight: .infinity)
        .background(AureaColors.editorBar)
        .accessibilityElement(children: .contain)
        .accessibilityIdentifier("studio.picking")
    }

    private func tool(_ id: String, _ icon: EditIcon, _ key: String, _ action: @escaping () -> Void) -> StudioTool {
        StudioTool(id: id, icon: icon, label: AureaText.t(key), action: action)
    }

    private func addMedia() {
        model.pause()
        model.pendingOverlayImport = false
        shell.addPicker = .gallery
    }

    private func addMusic() {
        model.pause()
        shell.addPicker = .audioFile
    }

    private func openCategory(_ index: Int) {
        shell.addCategory = index
        model.openAddLayer()
    }

    private var addTools: [StudioTool] {
        var out: [StudioTool] = [tool("media", .media, "studio_media") { addMedia() }]
        if depth == 0 { out.append(tool("music", .music, "edit_audio_music") { addMusic() }) }
        out.append(tool("fx", .effects, "studio_fx") { model.pause(); model.addAdjustmentLayer() })
        out.append(tool("text", .text, "edit_dock_text") { openCategory(3) })
        out.append(tool("shapes", .shapes, "studio_shapes") { openCategory(0) })
        out.append(tool("models", .cube, "studio_models") { openCategory(5) })
        out.append(tool("particles", .particles, "panel_particulas") {
            model.pause()
            model.addParticles(20)
            if model.selectedLayer?.kind == 11 { model.openPanel(.particles) }
        })
        out.append(tool("null", .nullObject, "sh_add_null") { model.pause(); model.addNull(threeD: false) })
        out.append(tool("camera", .cameraView, "app_layer_type_camera") { model.pause(); model.addCamera() })
        out.append(tool("overlays", .overlay, "studio_overlays") { model.pause(); pickingOverlay = true })
        out.append(tool("sounds", .waveform, "studio_sounds") { model.pause(); model.omegaAudioBrowser = true })
        return out
    }

    private func layerTools(_ layer: LayerItem) -> [StudioTool] {
        let id = layer.id
        let transform = tool("transform", .transform, "edit_clip_transform") { model.openPanel(.transform) }
        let fx = tool("fx", .effects, "studio_fx") { model.openPanel(.effects) }
        let preset = tool("preset", .presets, "studio_preset") { model.openPanel(.presets) }
        let blend = tool("blend", .blend, "studio_blend") { model.openPanel(.appearance) }
        let volume = tool("volume", .speaker, "edit_clip_volume") { StudioRequests.shared.fades = false; model.openPanel(.audio) }
        let cutout = tool("cutout", .cutout, "studio_cutout") { model.removeBackground(id) }
        let swap = tool("replace", .replace, "edit_clip_replace") { replace(layer) }
        var out: [StudioTool] = []
        if layer.kind == 3 {
            out = [swap, tool("fade", .fade, "studio_fade") { StudioRequests.shared.fades = true; model.openPanel(.audio) }, volume]
        } else if layer.adjustment || layer.kind == 7 {
            out = [fx, blend]
        } else {
            switch layer.kind {
            case 2: out = [transform, fx, preset, cutout, swap, blend]
            case 1:
                out = [transform, fx, preset, cutout, swap]
                out.append(tool("speed", .speed, "edit_clip_speed") { model.pause(); choice = .speed })
                if depth == 0 { out.append(tool("splitAudio", .extract, "studio_split_audio") { splitAudio(id) }) }
                out.append(volume)
                out.append(tool("interpolate", .interpolate, "studio_interpolate") { model.pause(); choice = .interpolate })
                out.append(blend)
            case 4: out = [edit { editText() }, textMotion, transform, fx, preset, blend]
            case 5: out = [edit { editShape() }, transform, fx, preset, blend]
            case 12:
                out = [tool("enter", .enterGroup, "studio_enter_group") { model.pause(); _ = model.openGroup(id) },
                       tool("ungroup", .ungroup, "studio_ungroup") { model.pause(); model.ungroup(id) }]
                out += [transform, fx, preset, blend, volume]
            case 11: out = [edit { model.openPanel(.particles) }, transform]
            case 10:
                out = [edit { model.openPanel(.layer3D) }]
                if model.engine.text3D(forLayer: id) != nil { out.append(textMotion) }
                out += [transform, fx, preset, blend]
            default: out = [transform, fx, preset]
            }
        }
        if layer.kind != 3 && depth < StudioBar.maxDepth {
            out.append(tool("group", .groupLayers, "studio_group") { model.pause(); model.groupSelection() })
        }
        return out + ownTools(layer)
    }

    /// O que só o AUREA tem.
    private func ownTools(_ layer: LayerItem) -> [StudioTool] {
        let id = layer.id
        let video: Bool = layer.kind == 1
        let colored: [UInt32] = [1, 2, 4, 5, 7, 10, 12]
        let cuttable: [UInt32] = [1, 2, 12]
        var out: [StudioTool] = []
        // Na ordem: cor (toda camada com imagem), depois o que é de vídeo e de corte.
        if video { out.append(tool("autoEdit", .sequence, "autoedit_title") { model.pause(); model.autoEdit.open(id, model: model) }) }
        // 1.2.0: Biblioteca de edits — o edit de letra sobre esta música.
        if video || layer.kind == 3 { out.append(tool("edits", .textMotion, "edits_tool") { model.pause(); model.lyricEdits.open(id, model: model) }) }
        if !layer.cutAdjustment && (layer.adjustment || colored.contains(layer.kind)) {
            out.append(tool("filters", .filters, "edit_dock_filters") { model.openPanel(.filters) })
            out.append(tool("adjust", .adjust, "edit_dock_adjust") { model.openPanel(.adjust) })
        }
        if video { out.append(tool("freeze", .freeze, "edit_clip_freeze") { freeze(id) }) }
        if !layer.adjustment && cuttable.contains(layer.kind) {
            out.append(tool("transitions", .fade, "ae_transitions") { model.pause(); transitions = true })
        }
        if layer.cutAdjustment {
            out.append(tool("transition", .sequence, "cut_library_edit_transition") { model.transitionEditorTarget = LayerRef(id: layer.id) })
        }
        if layer.kind == 4 || layer.kind == 5 {
            out.append(tool("color", .adjust, "studio_color") {
                if model.isVectorLayer { model.vectorFace = .fill; model.openPanel(.vector) } else { model.openPanel(.shape) }
            })
        }
        if layer.kind == 8 { out.append(tool("lens", .cameraView, "om_ap_cam_title") { model.openPanel(.camera) }) }
        let maskable: [UInt32] = [1, 2, 4, 5, 12]
        if !layer.adjustment && maskable.contains(layer.kind) { out.append(tool("mask", .mask, "edit_clip_mask") { model.openPanel(.mask) }) }
        return out
    }

    private func freeze(_ id: Int64) {
        model.pause()
        let created = model.engine.freezeFrame(forLayer: id, frame: Int32(clamping: model.status.playhead),
                                               hold: Int32(max(1, model.compositionFps * 3)))
        guard created >= 0 else { model.toast = AureaText.t("msg_posicione_o_cabecote_sobre_o_video"); return }
        model.refreshModel(force: true)
        model.select(layerId: created)
        model.toast = AureaText.t("msg_quadro_congelado_por_3_s")
    }

    private var textMotion: StudioTool {
        tool("textMotion", .textMotion, "studio_text_animation") {
            StudioRequests.shared.textTab = 3
            StudioRequests.shared.textMotion = 0
            model.openPanel(.text)
        }
    }

    /// O painel fica por baixo do teclado: fechar o teclado cai nas abas do texto.
    private func editText() {
        model.pause()
        StudioRequests.shared.textTab = 0
        model.openPanel(.text)
        _ = model.openTextEdit()
    }

    private func edit(_ action: @escaping () -> Void) -> StudioTool { tool("edit", .pencil, "studio_edit", action) }

    private func editShape() {
        if model.isDrawingLayer { model.openPanel(.drawing) }
        else if model.isVectorLayer { EditPointsState.shared.reset(); model.openPanel(.editPoints) }
        else { model.openPanel(.shapeEdit) }
    }

    private func splitAudio(_ id: Int64) {
        model.pause()
        _ = model.engine.extractAudio(fromLayer: id)
        model.refreshModel(force: true)
    }

    private func replace(_ layer: LayerItem) {
        model.pause()
        let id = layer.id
        guard layer.kind == 3 else { replaceTarget = LayerRef(id: id); return }
        DocumentImportPicker.present(types: [.audio, .movie, .data]) { urls in
            if let url = urls?.first { model.replaceMedia(layer: id, url: url, video: true) }
        }
    }

    // --- Folhas de escolha ------------------------------------------------------

    private func pick(_ kind: StudioChoice, _ mode: Int) {
        choice = nil
        guard let id = model.primarySelection else { return }
        if kind == .speed {
            setSpeedMode(id, mode)
            model.openPanel(.speed)
        } else {
            model.mutate { $0.setFrameBlendForLayer(id, mode: UInt32(mode)) }
            model.refreshModel(force: true)
        }
    }

    /// Linear (0), curva de velocidade (1) ou remapear o tempo (2), num passo de desfazer.
    private func setSpeedMode(_ id: Int64, _ mode: Int) {
        guard model.selectedLayer?.locked != true, StudioChoiceSheet.speedMode(model, id) != mode else { return }
        let flags: UInt32 = (model.detail["timeFlags"] as? NSNumber)?.uint32Value ?? 0
        let remapped: Bool = flags & 4 != 0
        model.beginGesture("velocidade")
        switch mode {
        case 0:
            if remapped { model.mutate { $0.setTimeRemap(false, forLayer: id) } }
            _ = model.engine.applySpeedCurve(8, forLayer: id)
        case 1:
            if remapped { model.mutate { $0.setTimeRemap(false, forLayer: id) } }
            if flags & 64 == 0 { _ = model.engine.applySpeedCurve(0, forLayer: id) }
        default:
            model.mutate { $0.setTimeRemap(true, forLayer: id) }
        }
        model.endGesture()
        model.unaliasThumbs(id)
        model.refreshModel(force: true)
    }
}

// =============================================================================
// Botões
// =============================================================================

private struct StudioIconButton: View {
    let icon: EditIcon
    let label: String
    let tag: String
    var enabled = true
    var active = false
    var width: CGFloat = 44
    var height: CGFloat = 44
    let action: () -> Void

    var body: some View {
        let color: Color = !enabled ? AureaColors.disabled : active ? AureaColors.accent : AureaColors.text
        Button(action: action) {
            EditToolIcon(icon: icon, color: color, size: 21).frame(width: width, height: height).contentShape(Rectangle())
        }
        .buttonStyle(AureaPressStyle(shrink: 0.9))
        .disabled(!enabled)
        .accessibilityLabel(label)
        .accessibilityAddTraits(active ? .isSelected : [])
        .accessibilityIdentifier(tag)
    }
}

/// Os botões da barra do projeto: ícone numa caixa arredondada.
private struct StudioBoxButton: View {
    let icon: EditIcon
    let label: String
    let tag: String
    var fill: Color = AureaColors.editorRowPill
    var tint: Color = AureaColors.text
    let action: () -> Void

    var body: some View {
        Button(action: action) {
            EditToolIcon(icon: icon, color: tint, size: 20)
                .frame(width: 38, height: 38)
                .background(fill, in: RoundedRectangle(cornerRadius: 10))
                .frame(width: 44, height: 44).contentShape(Rectangle())
        }
        .buttonStyle(AureaPressStyle(shrink: 0.92))
        .accessibilityLabel(label)
        .accessibilityIdentifier(tag)
    }
}

private struct StudioAddButton: View {
    let tool: StudioTool

    var body: some View {
        Button {
            UIImpactFeedbackGenerator(style: .light).impactOccurred()
            tool.action()
        } label: {
            VStack(spacing: 8) {
                EditToolIcon(icon: tool.icon, size: 24)
                Text(tool.label).font(.aurea(size: 10.5, weight: .medium)).foregroundColor(AureaColors.muted).lineLimit(1)
            }
            .padding(.horizontal, 6)
            .frame(minWidth: 68, maxWidth: 112).frame(height: 76)
            .background(AureaColors.editorRowPill, in: RoundedRectangle(cornerRadius: 12))
            .contentShape(Rectangle())
        }
        .buttonStyle(AureaPressStyle(shrink: 0.92))
        .padding(.horizontal, 2)
        .accessibilityLabel(tool.label)
        .accessibilityIdentifier("studio.add.\(tool.id)")
    }
}

private struct StudioToolButton: View {
    let tool: StudioTool
    var enabled = true

    var body: some View {
        let color: Color = enabled ? AureaColors.text : AureaColors.disabled
        Button {
            UIImpactFeedbackGenerator(style: .light).impactOccurred()
            tool.action()
        } label: {
            VStack(spacing: 5) {
                EditToolIcon(icon: tool.icon, color: color, size: 23)
                Text(tool.label).font(.aurea(size: 11, weight: .medium)).foregroundColor(color).lineLimit(1)
            }
            .padding(.horizontal, 6)
            .frame(minWidth: 62, maxWidth: 120).frame(maxHeight: .infinity)
            .contentShape(Rectangle())
        }
        .buttonStyle(AureaPressStyle(shrink: 0.92))
        .disabled(!enabled)
        .accessibilityLabel(tool.label)
        .accessibilityIdentifier("studio.tool.\(tool.id)")
    }
}

// =============================================================================
// As barras de cima
// =============================================================================

private struct StudioProjectBar: View {
    @EnvironmentObject private var model: AureaModel
    @EnvironmentObject private var shell: ShellPresentation
    @State private var menu = false

    var body: some View {
        let short: Int = Int(min(model.compositionWidth, model.compositionHeight))
        HStack(spacing: 0) {
            StudioBoxButton(icon: .close, label: AureaText.t("common_close"), tag: "studio.close") { model.closeProject() }
            Spacer(minLength: 0)
            StudioBoxButton(icon: .more, label: AureaText.t("edit_more"), tag: "studio.more") { menu = true }
                .aureaAnchoredMenu(isPresented: $menu, alignEnd: true, tag: "studio.menu") { entries }
            Button { model.showProjectSettings = true } label: {
                HStack(spacing: 5) {
                    Text("\(short)p").font(Font.studioItalic(12.5, .bold)).foregroundColor(AureaColors.text).lineLimit(1)
                    EditToolIcon(icon: .chevronDown, size: 10)
                }
                .padding(.horizontal, 11).frame(height: 38)
                .background(AureaColors.editorRowPill, in: RoundedRectangle(cornerRadius: 10))
                .frame(height: 44).contentShape(Rectangle())
            }
            .buttonStyle(AureaPressStyle(shrink: 0.96))
            .padding(.horizontal, 4)
            .accessibilityLabel("\(short)p \(AureaText.t("editor_ajustes_projeto"))")
            .accessibilityIdentifier("studio.resolution")
            // AureaEdita (AutoEditView.swift): antes do exportar, como na Composição.
            Button { model.pause(); model.modelEdit.open(model: model) } label: {
                CupertinoGlyph.text(CupertinoGlyph.WandStars, size: 19, color: AureaColors.accent)
                    .frame(width: 38, height: 38)
                    .background(AureaColors.editorRowPill, in: RoundedRectangle(cornerRadius: 10))
                    .frame(width: 44, height: 44).contentShape(Rectangle())
            }
            .buttonStyle(AureaPressStyle(shrink: 0.92))
            .padding(.trailing, 4)
            .accessibilityLabel(AureaText.t("aureaedita_title"))
            .accessibilityIdentifier("studio.aureaEdita")
            StudioBoxButton(icon: .save, label: AureaText.t("edit_export"), tag: "studio.export",
                            fill: AureaColors.accent, tint: AureaColors.onAccent) { model.pause(); model.openExport() }
        }
        .padding(.horizontal, 6)
        .frame(height: StudioBar.project)
        .background(AureaColors.editorTopBar)
    }

    private var entries: [MenuEntry] {
        var out: [MenuEntry] = []
        out.append(.item(AureaText.t("studio_to_composition"), tag: "studio.toComposition") { model.setUiMode(AureaUiMode.composition) })
        out.append(.item(AureaText.t("editor_ajustes_projeto"), tag: "studio.settings") { model.showProjectSettings = true })
        out.append(.divider)
        out.append(.item(AureaText.t("fxl_view"), checked: ViewModeState.shared.columnOpen) { ViewModeState.shared.columnOpen.toggle() })
        out.append(.item(AureaText.t(model.autoKeyTransforms ? "i18n_autokey_on" : "i18n_autokey_off")) { model.autoKeyTransforms.toggle() })
        out.append(.item(AureaText.t("edit_dock_captions")) { model.openPanel(.captions) })
        out.append(.item(AureaText.t("edit_audio_voice")) { model.pause(); shell.voiceRecorder = true })
        out.append(.item(AureaText.t("ae_project_import")) { model.pause(); shell.addPicker = .aeProjectImport })
        out.append(.item(AureaText.t("ae_import_menu")) { model.pause(); shell.addPicker = .aeImport })
        return out + PluginRuntime.shared.editorMenuEntries()
    }
}

private struct StudioLayerBar: View {
    @EnvironmentObject private var model: AureaModel
    @EnvironmentObject private var shell: ShellPresentation
    let layer: LayerItem

    var body: some View {
        let name: String = layer.name.isEmpty ? AureaText.t("edt_unnamed_layer") : layer.name
        HStack(spacing: 0) {
            StudioIconButton(icon: .back, label: AureaText.t("edit_back"), tag: "studio.layer.back") { model.clearSelection() }
                .mirrorsInRtl()
            Button(action: rename) {
                Text(name).font(.aurea(size: 14, weight: .semibold)).foregroundColor(AureaColors.text).lineLimit(1)
                    .padding(.horizontal, 6)
                    .frame(maxWidth: .infinity, minHeight: 44, alignment: .leading)
                    .contentShape(Rectangle())
            }
            .buttonStyle(.plain)
            .disabled(layer.locked)
            .accessibilityHint(AureaText.t("common_rename"))
            .accessibilityIdentifier("studio.layer.name")
            if layer.kind != 3 {
                parentButton
                StudioBlurButton(tag: "studio.layer.blur")
                StudioThreeD(layer: layer)
            }
        }
        .padding(.horizontal, 6)
        .frame(height: StudioBar.project)
        .background(AureaColors.editorTopBar)
    }

    private var parentButton: some View {
        GeometryReader { bounds in
            StudioIconButton(icon: .link, label: AureaText.t("studio_parent"), tag: "studio.layer.parent",
                             enabled: !layer.locked, active: layer.parentIndex >= 0) {
                model.pause()
                shell.linkIds = [layer.id]
                shell.linkAnchor = bounds.frame(in: .global)
            }
        }
        .frame(width: 44, height: 44)
    }

    private func rename() {
        let id = layer.id
        model.namePrompt = NamePromptRequest(title: AureaText.t("common_rename"), initial: layer.name) { value in
            model.mutate { $0.setLayer(id, name: value) }
            model.refreshModel(force: true)
        }
    }
}

/// 3D da camada; câmera, luz e objeto 3D já são 3D e não desligam.
private struct StudioThreeD: View {
    @EnvironmentObject private var model: AureaModel
    let layer: LayerItem

    var body: some View {
        let intrinsic: Bool = (8...10).contains(layer.kind)
        let on: Bool = layer.threeD || intrinsic
        let color: Color = on ? AureaColors.accent : AureaColors.text
        Button {
            _ = model.engine.setLayer3D(!on, forLayer: layer.id)
            model.refreshModel(force: true)
        } label: {
            Text("3D").font(.aurea(size: 11, weight: .bold)).foregroundColor(color)
                .padding(.horizontal, 5).padding(.vertical, 3)
                .overlay(RoundedRectangle(cornerRadius: 5).strokeBorder(color, lineWidth: 1.5))
                .frame(width: 44, height: 44).contentShape(Rectangle())
        }
        .buttonStyle(AureaPressStyle(shrink: 0.9))
        .disabled(layer.locked || intrinsic)
        .accessibilityLabel(AureaText.t("studio_threed"))
        .accessibilityAddTraits(on ? .isSelected : [])
        .accessibilityIdentifier("studio.layer.3d")
    }
}

private struct StudioPanelBar: View {
    @EnvironmentObject private var model: AureaModel
    let layer: LayerItem?
    @State private var menu = false

    var body: some View {
        HStack(spacing: 0) {
            StudioIconButton(icon: .back, label: AureaText.t("edit_back"), tag: "studio.panel.back", action: back).mirrorsInRtl()
            Text(model.sectionTitle ?? "").font(.aurea(size: 14, weight: .semibold)).foregroundColor(AureaColors.text).lineLimit(1)
                .padding(.horizontal, 6)
                .frame(maxWidth: .infinity, alignment: .leading)
                .accessibilityAddTraits(.isHeader)
            // As ações que o painel pede (modo do Editar pontos, chaves do Editar forma, ⋯).
            ContentSectionTrailing(panel: model.panel)
            if let more = model.panelBarMore {
                StudioIconButton(icon: .more, label: AureaText.t("edit_more"), tag: "studio.panel.more") { menu = true }
                    .aureaAnchoredMenu(isPresented: $menu, alignEnd: true, tag: "studio.panel.menu", entries: more)
            }
            if let layer, model.panel == .transform { StudioThreeD(layer: layer) }
        }
        .padding(.horizontal, 6)
        .frame(height: StudioBar.panel)
        .background(AureaColors.editorTopBar)
    }

    private func back() {
        if model.panel == .curve { model.openPanel(model.curveReturnPanel == .curve ? .none : model.curveReturnPanel) }
        else { model.panel = .none }
    }
}

// =============================================================================
// Reprodução, níveis e edição rápida
// =============================================================================

private struct StudioPlayBar: View {
    @EnvironmentObject private var model: AureaModel
    @ObservedObject private var view = ViewModeState.shared
    @State private var quality = false

    /// "Auto", "Completa" ou a fração da prévia.
    private var scale: UInt32 {
        if model.status.previewAuto != 0 { return 0 }
        let n: UInt32 = max(1, model.status.previewNumerator), d: UInt32 = max(1, model.status.previewDenominator)
        return max(1, d / n)
    }
    private func title(_ value: UInt32) -> String {
        value == 0 ? "Auto" : value == 1 ? AureaText.t("i18n_preview_full") : "1/\(value)"
    }

    var body: some View {
        let playing: Bool = model.status.playing != 0
        ZStack {
            HStack(spacing: 0) {
                icon(.undo, "common_undo", "studio.undo", enabled: model.status.canUndo != 0) { model.undo() }
                icon(.redo, "common_redo", "studio.redo", enabled: model.status.canRedo != 0) { model.redo() }
                qualityButton
                Spacer(minLength: 0)
                icon(.groupLayers, "studio_multi", "studio.multi", active: model.timelineLayerSelectMode, action: toggleMulti)
                icon(.grid, "studio_grid", "studio.grid", active: view.grid) { view.grid.toggle() }
                StudioMarkerButton(clock: model.playheadClock)
            }
            HStack(spacing: 0) {
                icon(.framePrev, "studio_prev_frame", "studio.prev") { step(-1) }
                StudioIconButton(icon: playing ? .pause : .play, label: AureaText.t(playing ? "editor_pausar" : "editor_reproduzir"),
                                 tag: "studio.play", height: StudioBar.play) { model.playPause() }
                    .modifier(PlaybackShortcut(enabled: !model.textModeActive))
                icon(.frameNext, "studio_next_frame", "studio.next") { step(1) }
            }
        }
        .padding(.horizontal, 4)
        .frame(height: StudioBar.play)
        .background(AureaColors.editorBar)
        .keepLtr()
    }

    private func icon(_ icon: EditIcon, _ key: String, _ tag: String, enabled: Bool = true, active: Bool = false,
                      action: @escaping () -> Void) -> some View {
        StudioIconButton(icon: icon, label: AureaText.t(key), tag: tag, enabled: enabled, active: active,
                         width: 38, height: StudioBar.play, action: action)
    }

    private func step(_ frames: Int32) {
        if model.status.playing != 0 { model.pause() }
        model.step(frames)
    }

    private func toggleMulti() {
        let on = !model.timelineLayerSelectMode
        model.panel = .none
        if !on { model.clearSelection() }
        model.changeTimelineLayerSelectMode(on)
    }

    private var qualityButton: some View {
        let now = scale
        return Button { quality = true } label: {
            Text(title(now)).font(Font.studioItalic(10.5, .bold)).foregroundColor(AureaColors.text)
                .lineLimit(1).minimumScaleFactor(0.7)
                .padding(.horizontal, 4).padding(.vertical, 1)
                .overlay(RoundedRectangle(cornerRadius: 5).strokeBorder(AureaColors.text, lineWidth: 1.5))
                .frame(width: 44, height: StudioBar.play).contentShape(Rectangle())
        }
        .buttonStyle(AureaPressStyle(shrink: 0.9))
        .accessibilityLabel(AureaText.t("studio_quality"))
        .accessibilityValue(title(now))
        .accessibilityIdentifier("studio.quality")
        .aureaAnchoredMenu(isPresented: $quality, width: 180) {
            var entries: [MenuEntry] = [.header(AureaText.t("studio_quality"))]
            for value in [UInt32(0), 1, 2, 4, 8] {
                entries.append(.item(title(value), selected: value == now) {
                    model.setPreviewScale(num: 1, den: max(1, value), auto: value == 0)
                })
            }
            return entries
        }
    }
}

/// Toque marca ou desmarca o quadro atual; segurar abre a marca.
private struct StudioMarkerButton: View {
    @EnvironmentObject private var model: AureaModel
    @ObservedObject var clock: PlayheadClock

    var body: some View {
        let frame = clock.frame
        let marked: Bool = model.markerFrames.contains(frame)
        EditToolIcon(icon: .marker, color: marked ? AureaColors.accent : AureaColors.text, size: 21)
            .frame(width: 38, height: StudioBar.play)
            .contentShape(Rectangle())
            .onTapGesture { model.toggleMarkerAt(frame) }
            .onLongPressGesture {
                UIImpactFeedbackGenerator(style: .medium).impactOccurred()
                model.openMarkerEditor(frame)
            }
            .accessibilityElement()
            .accessibilityLabel(AureaText.t("studio_marker"))
            .accessibilityAddTraits(marked ? [.isButton, .isSelected] : .isButton)
            .accessibilityAction { model.toggleMarkerAt(frame) }
            .accessibilityAction(named: Text(AureaText.t("marker_edit"))) { model.openMarkerEditor(frame) }
            .accessibilityIdentifier("studio.marker")
    }
}

/// Principal · Nível 1 · Nível 2…: tocar num nível sai dos grupos até ele.
private struct StudioLevels: View {
    @EnvironmentObject private var model: AureaModel
    let depth: Int

    var body: some View {
        ScrollView(.horizontal, showsIndicators: false) {
            HStack(spacing: 6) {
                ForEach(Array(0...depth), id: \.self) { level in chip(level) }
            }
            .padding(.horizontal, 10)
        }
        .frame(height: StudioBar.levels)
        .background(AureaColors.editorCanvas)
        .accessibilityElement(children: .contain)
        .accessibilityIdentifier("studio.levels")
    }

    private func chip(_ level: Int) -> some View {
        let here: Bool = level == depth
        let title: String = level == 0 ? AureaText.t("studio_level_main") : AureaText.t("studio_level", level)
        return Button { model.closeGroups(to: level) } label: {
            Text(title).font(.aurea(size: 12, weight: .semibold)).lineLimit(1)
                .foregroundColor(here ? AureaColors.accent : AureaColors.text)
                .padding(.horizontal, 12).padding(.vertical, 6)
                .background(here ? AureaColors.accentDim : AureaColors.editorRowPill, in: RoundedRectangle(cornerRadius: 8))
                .frame(height: 40).contentShape(Rectangle())
        }
        .buttonStyle(AureaPressStyle(shrink: 0.95))
        .disabled(here)
        .accessibilityAddTraits(here ? .isSelected : [])
        .accessibilityIdentifier("studio.level.\(level)")
    }
}

/// Subir/descer · cortar início, dividir, cortar fim (ou trazer/esticar até o cabeçote) · duplicar/excluir.
private struct StudioQuickBar: View {
    @EnvironmentObject private var model: AureaModel
    @ObservedObject var clock: PlayheadClock
    let layer: LayerItem

    var body: some View {
        let frame = clock.frame
        let inside: Bool = frame >= Int64(layer.startFrame) && frame < Int64(layer.endFrame)
        HStack(spacing: 0) {
            icon(.moveUp, "studio_up", "up") { StudioOps.shift(model, layer: layer.id, up: true) }
            icon(.moveDown, "studio_down", "down") { StudioOps.shift(model, layer: layer.id, up: false) }
            divider
            if inside {
                icon(.cutHead, "studio_cut_start", "cutStart") { report(model.trimToPlayhead(layer.id, start: true)) }
                icon(.splitHere, "edit_clip_split", "split") { model.splitAtPlayhead([layer.id]) }
                icon(.cutTail, "studio_cut_end", "cutEnd") { report(model.trimToPlayhead(layer.id, start: false)) }
            } else {
                icon(.moveHere, "studio_move_here", "moveHere", width: 60) {
                    model.pause()
                    StudioOps.moveTo(model, layer, start: Int32(clamping: clock.frame))
                }
                icon(.stretchHere, "studio_stretch_here", "stretchHere", width: 60, action: stretch)
            }
            divider
            icon(.duplicate, "edit_clip_duplicate", "duplicate", enabled: true) { model.duplicateSelectedLayers([layer.id]) }
            icon(.delete, "edit_clip_delete", "delete") { model.deleteSelectedLayers() }
        }
        .padding(.horizontal, 4)
        .frame(height: StudioBar.quick)
        .background(AureaColors.editorPanel, in: RoundedRectangle(cornerRadius: 12))
        .overlay(RoundedRectangle(cornerRadius: 12).strokeBorder(AureaColors.editorBarLine, lineWidth: 1))
        .keepLtr()
        .accessibilityElement(children: .contain)
        .accessibilityIdentifier("studio.quick")
    }

    private var divider: some View {
        Rectangle().fill(AureaColors.editorBarLine).frame(width: 1, height: 20).padding(.horizontal, 4)
    }

    private func icon(_ icon: EditIcon, _ key: String, _ tag: String, enabled: Bool? = nil, width: CGFloat = 40,
                      action: @escaping () -> Void) -> some View {
        StudioIconButton(icon: icon, label: AureaText.t(key), tag: "studio.quick.\(tag)", enabled: enabled ?? !layer.locked, width: width, action: action)
    }

    private func report(_ ok: Bool) {
        if !ok { model.toast = AureaText.t("timeline_cut_failed") }
    }

    private func stretch() {
        model.pause()
        let at = clock.frame
        report(at < Int64(layer.startFrame) ? model.trimStart(layer.id, at: at) : model.trimEnd(layer.id, at: at + 1))
    }
}

// =============================================================================
// Velocidade (Linear, Curva, Remapear) e Interpolar (o quadro entre dois quadros da fonte)
// =============================================================================

private struct StudioChoiceSheet: View {
    @EnvironmentObject private var model: AureaModel
    let choice: StudioChoice
    let onPick: (Int) -> Void

    @MainActor static func speedMode(_ model: AureaModel, _ id: Int64) -> Int {
        let info = model.engine.speedCurve(id, samples: 2)
        return info.count > 5 ? info[5].intValue : 0
    }

    private var current: Int {
        if choice == .speed { return Self.speedMode(model, model.primarySelection ?? 0) }
        let flags: UInt32 = (model.detail["timeFlags"] as? NSNumber)?.uint32Value ?? 0
        return flags & 16 != 0 ? 2 : flags & 8 != 0 ? 1 : 0
    }

    private var options: [(title: String, hint: String?)] {
        if choice == .interpolate { return [("panel_repetir_quadro", nil), ("panel_misturar", nil), ("panel_movimento_suave", nil)] }
        return [("studio_speed_linear", "studio_speed_linear_hint"), ("panel_curva", "studio_speed_curve_hint"),
                ("remap_linha_tempo", "studio_speed_remap_hint")]
    }

    var body: some View {
        let now = current
        AureaModalSheet {
            VStack(alignment: .leading, spacing: 8) {
                Text(AureaText.t(choice == .speed ? "edit_clip_speed" : "studio_interpolate"))
                    .font(.aurea(size: 16, weight: .bold)).foregroundColor(AureaColors.text)
                    .accessibilityAddTraits(.isHeader)
                ForEach(0..<3, id: \.self) { mode in option(mode, on: mode == now) }
                Spacer(minLength: 0)
            }
            .padding(.horizontal, 16).padding(.bottom, 12)
        }
        .accessibilityElement(children: .contain)
        .accessibilityIdentifier("studio.sheet")
    }

    private func option(_ mode: Int, on: Bool) -> some View {
        let item = options[mode]
        return Button { onPick(mode) } label: {
            VStack(alignment: .leading, spacing: 2) {
                Text(AureaText.t(item.title)).font(.aurea(size: 14, weight: .semibold)).foregroundColor(on ? AureaColors.accent : AureaColors.text)
                if let hint = item.hint { Text(AureaText.t(hint)).font(.aurea(size: 12)).foregroundColor(AureaColors.muted) }
            }
            .padding(.horizontal, 14).padding(.vertical, 12)
            .frame(maxWidth: .infinity, alignment: .leading)
            .background(on ? AureaColors.accentDim : AureaColors.surfaceHigh, in: RoundedRectangle(cornerRadius: 12))
            .contentShape(Rectangle())
        }
        .buttonStyle(AureaPressStyle(shrink: 0.98))
        .accessibilityAddTraits(on ? .isSelected : [])
        .accessibilityIdentifier("studio.sheet.\(mode)")
    }
}
