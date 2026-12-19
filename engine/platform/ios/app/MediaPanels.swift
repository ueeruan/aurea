import SwiftUI
import AVFoundation
import UniformTypeIdentifiers
import Security
import CryptoKit
import os

struct NativeCaptionBlock: Codable, Equatable, Identifiable {
    var id: Int64; var start: Int32; var end: Int32; var text: String
    /// 0.4.6: estilo próprio do bloco (JSON das opções); nulo = o da faixa.
    var look: String?
}
struct NativeCaptionTrack: Codable, Equatable {
    var layer: Int64; var source: Int64; var segments: [NativeCaptionBlock]
    /// 0.5.3: quadro local do bloco + shift = quadro da timeline.
    var shift: Int32? = nil
}

/// 0.5.3: estilo próprio só das legendas escolhidas na aba Legendas (aba Estilo,
/// "Aplicar em: Escolhidas"). Os mesmos controles da faixa, mandados ao motor (op "look").
@MainActor
struct CaptionBlockStyleView: View {
    @EnvironmentObject private var model: AureaModel
    let track: NativeCaptionTrack
    let selected: Set<Int64>
    @State private var error: String?
    @State private var blockStyle = 2
    @State private var blockMotion = 0
    @State private var blockHighlight = true
    @State private var blockUppercase = false
    @State private var blockLook = CaptionLook()
    @State private var fontsOpen = false
    @StateObject private var live = CaptionLive()
    /// O que este painel mandou por último (no fluxo novo, desfazer relê o bloco).
    @State private var sentLook: String?
    @Environment(\.amParams) private var am
    private func edit(_ op: String, _ fields: [String: Any] = [:]) {
        error = captionEdit(model, layer: track.layer, op: op, ids: Array(selected), fields: fields) ? nil : AureaText.t("ios_caption_edit_invalid")
    }
    var body: some View {
        VStack(alignment: .leading, spacing: 8) {
            if am { amControls } else { blockStyleControls }
            if let error { Text(error).font(.aurea(size: 13)).foregroundStyle(AureaColors.danger) }
        }.padding(.vertical, am ? 0 : 6)
        .onAppear { loadBlockStyle() }
        .onChange(of: blockSource) { source in
            if am && !live.dragging && source != sentLook { loadBlockStyle() }
        }
        .onChange(of: selected) { _ in loadBlockStyle() }
        .fullScreenCover(isPresented: $fontsOpen) {
            FontBrowserView(onPick: { f in
                let path = (f.imported || f.path.hasPrefix(AureaPaths.documents.path)) ? f.path : ""
                blockLook.font(family: f.family, weight: Int(f.weight), italic: f.italic, path: path)
                FontPrefs.shared.recordUse(f)
                fontsOpen = false; blockCustomized()
            }, onDismiss: { fontsOpen = false }).environmentObject(model)
        }
    }

    /// O estilo guardado do primeiro bloco marcado (nulo = o da faixa).
    private var blockSource: String? { track.segments.first { selected.contains($0.id) }?.look }
    /// Fluxo novo: os mesmos cartões da faixa.
    private var amControls: some View {
        let own = track.segments.contains { selected.contains($0.id) && $0.look != nil }
        return VStack(alignment: .leading, spacing: 0) {
            CaptionStyleAm(look: $blockLook, style: $blockStyle, motion: $blockMotion, highlight: $blockHighlight, uppercase: $blockUppercase,
                           preview: CaptionPreview(json: model.engine.captionPreview(blockOptionsJSON)), enabled: true, live: live,
                           openFonts: { fontsOpen = true }, commit: { _ in live.send { pushBlockStyle() } })
            AmNavRow(glyph: CupertinoGlyph.ArrowCounterclockwise, label: AureaText.t("cap046_block_use_track"), tag: "captions.useTrack",
                     enabled: own, chevron: false) { edit("clear_look"); loadBlockStyle() }
        }
    }
    /// Aparência só dos blocos marcados.
    private var blockStyleControls: some View {
        let own = track.segments.contains { selected.contains($0.id) && $0.look != nil }
        return VStack(alignment: .leading, spacing: 0) {
            Text(AureaText.t("cap046_block_style_n", selected.count)).font(.aurea(size: 13, weight: .bold)).foregroundStyle(AureaColors.muted).padding(.top, 6)
            Text(AureaText.t("caption_star_motion")).font(.aurea(size: 13, weight: .bold)).foregroundStyle(AureaColors.muted)
            CaptionChips(options: ["caption_star_cut", "pn_caption_style_highlight", "edt_tp_pop"].map { AureaText.t($0) },
                         selected: blockStyle == 5 ? 2 : blockHighlight ? 1 : 0) { index in
                blockStyle = [0, 2, 5][index]; blockMotion = 0; blockHighlight = index != 0; pushBlockStyle()
            }
            CaptionAction(label: AureaText.t("caption_star_impact")) { applyBlockTemplate("comic") }
            blockToggle("pn_caption_highlight_word", blockHighlight) { blockHighlight = $0; pushBlockStyle() }
            blockToggle("pn_caption_uppercase", blockUppercase) { blockUppercase = $0; pushBlockStyle() }
            CaptionCustomizeView(look: $blockLook, highlight: blockHighlight, preview: CaptionPreview(json: model.engine.captionPreview(blockOptionsJSON)),
                                 openFonts: { fontsOpen = true }, onChange: blockCustomized, startOpen: true)
            Text(AureaText.t("cap053_text_box")).font(.aurea(size: 15, weight: .bold)).padding(.top, 10).accessibilityAddTraits(.isHeader)
            CaptionTextBoxView(look: $blockLook, onChange: blockCustomized)
            CaptionAction(label: AureaText.t("cap046_block_use_track"), enabled: own) { edit("clear_look"); loadBlockStyle() }
        }
    }
    private func blockToggle(_ key: String, _ value: Bool, _ set: @escaping (Bool) -> Void) -> some View {
        HStack {
            Text(AureaText.t(key)).font(.aurea(size: 13)).frame(maxWidth: .infinity, alignment: .leading)
            AureaToggle(checked: value, onCheckedChange: set)
        }.frame(height: 44)
    }
    /// Só a aparência (estilo, destaque, caixa alta e `look`): o agrupamento é o da faixa.
    private var blockOptionsJSON: String {
        var dict: [String: Any] = ["style": blockStyle, "motion": blockMotion, "highlight": blockHighlight, "uppercase": blockUppercase]
        dict.merge(blockLook.dictionary) { _, fresh in fresh }
        guard let data = try? JSONSerialization.data(withJSONObject: dict), let text = String(data: data, encoding: .utf8) else { return "{}" }
        return text
    }
    private func loadBlock(json: String) {
        guard let data = json.data(using: .utf8), let v = (try? JSONSerialization.jsonObject(with: data)) as? [String: Any] else { return }
        blockStyle = ((v["style"] as? NSNumber)?.intValue ?? blockStyle).clamped(to: 0...7)
        blockMotion = (v["motion"] as? NSNumber)?.intValue ?? 0
        blockHighlight = (v["highlight"] as? NSNumber)?.boolValue ?? blockHighlight
        blockUppercase = (v["uppercase"] as? NSNumber)?.boolValue ?? blockUppercase
        blockLook = CaptionLook(dictionary: v, fallback: CaptionLook())
    }
    /// Começa no estilo do primeiro bloco marcado (o dele ou o da faixa).
    private func loadBlockStyle() {
        let first = track.segments.first { selected.contains($0.id) }
        loadBlock(json: first?.look ?? model.engine.captionOptions(track.layer))
    }
    private func pushBlockStyle() {
        guard !selected.isEmpty else { return }
        edit("look", ["options": blockOptionsJSON])
        if am { sentLook = model.captionTracks.first { $0.layer == track.layer }?.segments.first { selected.contains($0.id) }?.look }
    }
    private func blockCustomized() { pushBlockStyle() }
    private func applyBlockTemplate(_ id: String) {
        let json = model.engine.captionOptions(blockOptionsJSON, withTemplate: id)
        guard !json.isEmpty else { return }
        loadBlock(json: json); pushBlockStyle()
    }
}

@MainActor
struct CameraTrackerPanel: View {
    @EnvironmentObject private var model: AureaModel
    @State private var mode: UInt32 = 1
    @State private var status: [String: Any] = [:]
    @State private var sourceLayer: Int64? = nil
    @State private var advanced = false
    @State private var showReconstruction = false
    @State private var cameraMotion: UInt32 = 0
    @State private var knownFov: Float = 0
    @State private var distanceText = "100"
    /// 0.3.0 (TrackingPanel.kt): tipo de tomada (0 fixo, 1 zoom, 2 informado) e estimar a lente.
    @State private var shotType: UInt32 = 0
    @State private var lens = false
    private let objectTitles = ["cam_create_null_anchor", "cam_create_camera_shape", "cam_create_camera_text", "cam_create_camera_solid"]
    private var state: Int { (status["state"] as? NSNumber)?.intValue ?? 0 }
    var body: some View {
        VStack(spacing: 0) {
            PanelHeader(title: AureaText.t("cam_tracker_title"), onBack: { model.panel = .none })
            ScrollView {
                VStack(alignment: .leading, spacing: 12) {
                    if model.selectedLayer?.kind == 1 { cameraSection }
                    else { note(AureaText.t("trk_video_required")) }
                }.padding(.init(top: 10, leading: 14, bottom: 20, trailing: 14))
            }
        }.foregroundStyle(AureaColors.text).background(AureaColors.editorPanel)
            .accessibilityIdentifier("tracker.camera.panel")
            .onAppear { restore(); reload() }
            .onChange(of: model.primarySelection) { _ in advanced = false; restore(); reload() }
            .onChange(of: model.cameraTrackerProgress) { _ in reload() }
            .onDisappear { model.cameraFeatures = []; model.cameraTarget = []; model.cameraTargetMode = false }
            .sheet(isPresented: $showReconstruction) {
                if let sourceLayer {
                    CameraReconstructionView(source: sourceLayer).environmentObject(model)
                }
            }
    }

    @ViewBuilder private var cameraSection: some View {
        if state == 1 {
            let progress = number("progress").clamped(to: 0...1)
            Text(AureaText.t(progress < 0.5 ? "cam_stage_features" : "cam_stage_solve"))
                .font(.aurea(size: 14, weight: .semibold))
            ProgressView(value: progress).tint(AureaColors.accent)
                .accessibilityValue(AureaText.t("ios_analyzing_motion_pct", Int(progress * 100)))
            Button(AureaText.t("common_cancel")) { model.engine.cancelCameraTracking(); reload() }
                .frame(minHeight: 44)
        } else if state == 2 {
            action("panel_criar_camera", "cam_create_camera_desc", primary: true) { model.createTrackedObject(0); reload() }
                .accessibilityIdentifier("cam.create.camera")
            let quality = AureaText.t(number("solved") != number("frames") || number("error") > 2 ? "cam_quality_poor" : number("error") > 1 ? "cam_quality_fair" : number("error") > 0.5 ? "cam_quality_good" : "cam_quality_excellent")
            note(AureaText.t("cam_solve_quality", quality, model.cameraSelectedCount))
            if flag("rotationOnly") {
                note(AureaText.t("panel_camera_so_gira_lugar_sem_profundidade"))
            } else {
                note(AureaText.t(model.cameraTargetMode ? "cam_drag_surface" : "cam_tap_hint"))
                Menu {
                    ForEach(Array(objectTitles.enumerated()), id: \.offset) { index, title in
                        Button(AureaText.t(title)) { model.createTrackedObject(UInt32(index + 1)); reload() }
                    }
                } label: {
                    HStack {
                        Text(AureaText.t("cam_place_selected"))
                        Spacer()
                        AureaSymbol(systemName: "chevron.down").accessibilityHidden(true)
                    }
                    .font(.aurea(size: 14, weight: .semibold))
                    .padding(.horizontal, 14).frame(minHeight: 44)
                    .background(AureaColors.chip, in: RoundedRectangle(cornerRadius: 12))
                    .opacity(model.cameraSelectedCount > 0 ? 1 : 0.55)
                }.disabled(model.cameraSelectedCount == 0).accessibilityIdentifier("cam.place.selected")
            }
            options
        } else {
            if state == 3 || state == 4 {
                note(state == 4 ? AureaText.t("panel_analise_cancelada") : AureaText.t("ios_camera_solve_failed", AureaEngineText.reason(status["message"] as? String)))
            }
            action("panel_analisar_camera", "panel_acha_movimento_camera_video_roda_segundo", primary: true, run: analyze)
                .accessibilityIdentifier("tracker.camera.analyze")
            options
        }
    }
    private var options: some View {
        DisclosureGroup(AureaText.t(advanced ? "trk_hide_advanced" : "trk_show_advanced"), isExpanded: $advanced) {
            if advanced { cameraOptions }
        }.font(.aurea(size: 13)).tint(AureaColors.accent).accessibilityIdentifier("cam.analyze.options")
    }
    private var cameraOptions: some View {
        VStack(alignment: .leading, spacing: 10) {
            if state == 2 {
                note(solveSummary).accessibilityIdentifier("cam.average_error")
                note(AureaText.t("cam_stats_short", Int(number("solved")), Int(number("frames")), String(format: "%.2f", number("error")), Int(number("fovDeg").rounded())))
                Button(AureaText.t("trk_reconstruction")) { showReconstruction = true }
                    .frame(minHeight: 44).accessibilityIdentifier("cam.reconstruction")
                Toggle(AureaText.t("cam_multi_select"), isOn: $model.cameraMultiSelect)
                Toggle(AureaText.t("cam_good_points"), isOn: $model.cameraGoodPointsOnly)
                Toggle(AureaText.t("cam_drag_surface_toggle"), isOn: $model.cameraTargetMode)
                HStack {
                    Text(AureaText.t("fx_tamanho_ponto"))
                    Slider(value: $model.cameraPointSize, in: 2...8)
                        .accessibilityLabel(AureaText.t("fx_tamanho_ponto"))
                }
                if flag("lensSolved") {
                    action("cam_lens_remove", "cam_lens_remove_desc") { model.addCameraLensEffect(redistort: false, trackedLayer: sourceLayer) }
                    action("cam_lens_apply", "cam_lens_apply_desc") { model.addCameraLensEffect(redistort: true, trackedLayer: sourceLayer) }
                }
                if model.cameraSelectedCount > 0 && !flag("rotationOnly") { referenceControls }
            }
            qualityPicker
            solveOptions
            if state == 2 {
                action("cam_resolve", "cam_resolve_desc") { resolveSelected(remove: false) }
                if model.cameraSelectedCount > 0 {
                    action("cam_delete_resolve", "cam_delete_resolve_desc") { resolveSelected(remove: true) }
                }
                action("panel_analisar_novo", "panel_modo_escolhido_acima", run: analyze)
            }
        }.padding(.top, 8)
    }
    @ViewBuilder private var referenceControls: some View {
        Text(AureaText.t("cam_reference_controls")).font(.aurea(size: 13, weight: .semibold))
        Button(AureaText.t("cam_set_origin")) { model.calibrateCamera(0) }.frame(minHeight: 44)
        if model.cameraSelectedCount >= 3 { Button(AureaText.t("cam_set_ground")) { model.calibrateCamera(1) }.frame(minHeight: 44) }
        if model.cameraSelectedCount == 2 {
            TextField(AureaText.t("cam_distance"), text: $distanceText).keyboardType(.decimalPad).textFieldStyle(.roundedBorder)
            Button(AureaText.t("cam_set_scale")) {
                if let distance = Float(distanceText.replacingOccurrences(of: ",", with: ".")) {
                    model.calibrateCamera(2, distance: distance)
                }
            }.frame(minHeight: 44)
        }
        ForEach(model.editingLayers.filter { $0.kind == 10 }) { layer in
            Button(AureaText.t("cam_place_3d", layer.name)) { model.placeTrackedModel(layer.id) }.frame(minHeight: 44)
        }
    }
    private func resolveSelected(remove: Bool) {
        guard model.engine.refineCameraTrack(remove, motion: cameraMotion, fov: knownFov, shotType: shotType, lens: lens ? 1 : 0) else {
            model.toast = AureaText.t("app_cam_refine_failed")
            reload()
            return
        }
        if remove { model.cameraSelectedCount = 0 }
        if let sourceLayer { model.monitorCameraTracker(source: sourceLayer) }
        reload()
    }
    private func number(_ key: String) -> Double {
        let value = (status[key] as? NSNumber)?.doubleValue ?? 0
        return value.isFinite ? value : 0
    }
    private func flag(_ key: String) -> Bool { (status[key] as? NSNumber)?.boolValue ?? false }
    private func note(_ text: String) -> some View {
        Text(text).font(.aurea(size: 12)).lineSpacing(2).foregroundStyle(AureaColors.muted)
    }
    private func reload() {
        guard let sourceLayer, sourceLayer == model.primarySelection else { status = [:]; model.cameraFeatures = []; model.cameraTarget = []; return }
        status = model.engine.cameraTrackingStatus()
        if state == 2 { model.refreshCameraTrackPoints() } else { model.cameraFeatures = []; model.cameraTarget = [] }
    }
    private func restore() {
        guard let id = model.primarySelection else { sourceLayer = nil; return }
        if model.cameraTrackerSource == id && (model.engine.cameraTrackingStatus()["state"] as? NSNumber)?.intValue == 1 {
            sourceLayer = id
        } else {
            sourceLayer = model.engine.restoreCameraTrack(forLayer: id) ? id : nil
            model.cameraSelectedCount = 0
        }
    }
    private func analyze() {
        guard model.landmarkProgress == nil else { return }
        guard let id = model.primarySelection else { return }
        // Não começou (outra análise rodando, clipe curto): avisa e NÃO adota a
        // camada — antes o painel desta camada mostrava a análise de outra.
        guard model.engine.startCameraTrack(id, mode: mode, motion: cameraMotion, fov: knownFov, shotType: shotType, lens: lens ? 1 : 0) else {
            model.toast = AureaText.t("msg_nao_foi_possivel_analisar_esta_camada")
            reload()
            return
        }
        sourceLayer = id
        model.monitorCameraTracker(source: id)
        reload()
    }
    private var solveSummary: String {
        var text = AureaText.t("cam_average_error", String(format: "%.2f", number("averageErrorPx")))
        if Int(number("shotType")) == 1 { text += " · " + AureaText.t("cam_zoom_range", Int(number("fovStartDeg").rounded()), Int(number("fovEndDeg").rounded())) }
        if flag("lensSolved") { text += " · " + AureaText.t("cam_lens_values", String(format: "%.3f", number("k1")), flag("k2Solved") ? String(format: "%.3f", number("k2")) : "0") }
        return text
    }
    /// 0.3.0: tipo de tomada, método (códigos do motor: 0 auto, 1 típico, 2 tripé, 3 quase plana) e lente.
    @ViewBuilder private var solveOptions: some View {
        note(AureaText.t("cam_shot_type")).padding(.top, 8)
        Picker(AureaText.t("cam_shot_type"), selection: Binding(get: { shotType }, set: { v in
            shotType = v
            knownFov = v == 2 ? (knownFov > 0 ? knownFov : (number("fovDeg") > 0 ? Float(number("fovDeg")).clamped(to: 10...120) : 50)) : 0
        })) {
            Text(AureaText.t("cam_shot_fixed")).tag(UInt32(0)); Text(AureaText.t("cam_shot_zoom")).tag(UInt32(1)); Text(AureaText.t("cam_shot_known")).tag(UInt32(2))
        }.pickerStyle(.segmented).accessibilityIdentifier("cam.shot")
        if shotType == 2 {
            note(AureaText.t("cam_fov_value", Int(knownFov.rounded())))
            Slider(value: $knownFov, in: 10...120).tint(AureaColors.accent)
        }
        note(AureaText.t("cam_method")).padding(.top, 6)
        Picker(AureaText.t("cam_method"), selection: $cameraMotion) {
            Text(AureaText.t("trk_auto")).tag(UInt32(0)); Text(AureaText.t("cam_method_typical")).tag(UInt32(1))
            Text(AureaText.t("cam_method_flat")).tag(UInt32(3)); Text(AureaText.t("cam_tripod")).tag(UInt32(2))
        }.pickerStyle(.segmented).accessibilityIdentifier("cam.method")
        Toggle(isOn: $lens) {
            VStack(alignment: .leading, spacing: 2) {
                Text(AureaText.t("cam_lens_estimate")).font(.aurea(size: 13))
                Text(AureaText.t("cam_lens_hint")).font(.aurea(size: 12)).foregroundStyle(AureaColors.muted)
            }
        }.tint(AureaColors.accent).frame(minHeight: 48).accessibilityIdentifier("cam.lens")
    }
    private var qualityPicker: some View {
        HStack(spacing: 8) {
            ForEach(Array(["panel_rapido", "panel_equilibrado", "panel_alta_qualidade"].enumerated()), id: \.offset) { index, key in
                Button { mode = UInt32(index) } label: {
                    Text(AureaText.t(key)).font(.aurea(size: 12)).multilineTextAlignment(.center)
                        .foregroundStyle(mode == UInt32(index) ? AureaColors.accent : AureaColors.text)
                        .padding(8).frame(maxWidth: .infinity, minHeight: 44)
                        .background(mode == UInt32(index) ? AureaColors.accentDim : AureaColors.chip, in: RoundedRectangle(cornerRadius: 8))
                }.buttonStyle(AureaPressStyle()).accessibilityAddTraits(mode == UInt32(index) ? .isSelected : [])
            }
        }
    }
    private func action(_ title: String, _ subtitle: String, enabled: Bool = true, primary: Bool = false, run: @escaping () -> Void) -> some View {
        Button(action: run) {
            VStack(alignment: .leading, spacing: 2) {
                Text(AureaText.t(title)).font(.aurea(size: 14, weight: .semibold))
                    .foregroundStyle(primary ? AureaColors.accent : AureaColors.text)
                Text(AureaText.t(subtitle)).font(.aurea(size: 12)).foregroundStyle(AureaColors.muted)
            }.frame(maxWidth: .infinity, alignment: .leading).padding(.horizontal, 14).padding(.vertical, 12)
                .background(primary ? AureaColors.accentDim : AureaColors.chip, in: RoundedRectangle(cornerRadius: 12))
        }.buttonStyle(AureaPressStyle()).disabled(!enabled)
    }
}

@MainActor
struct MotionTrackerPanel: View {
    @EnvironmentObject private var model: AureaModel
    var body: some View {
        VStack(spacing: 0) {
            PanelHeader(title: AureaText.t(model.motionPanelTool == 5 ? "trk_tool_stabilizer" : "trk_motion_title"), onBack: { model.panel = .none })
            ScrollView {
                if model.selectedLayer?.kind == 1 { MotionTrackingSection().padding(14) }
                else { Text(AureaText.t("trk_video_required")).foregroundStyle(AureaColors.muted).padding(14) }
            }
        }.foregroundStyle(AureaColors.text).background(AureaColors.editorPanel)
            .accessibilityIdentifier("tracker.motion.panel")
            .onDisappear { if model.pointPick != nil { model.cancelMotionPick() } }
    }
}

/// 1.1.6: a 🗑 da barra da seção nos painéis dos rastreadores (par do
/// `TrackerRemoveAction` do TrackingPanel.kt). É o "apagar" que os outros efeitos
/// têm na ficha: tocar a linha de um rastreador abre o painel, não a ficha. Pede
/// confirmação dizendo o que sai (a análise do vídeo) e o que fica (câmera, nulos,
/// o que já foi aplicado); apaga com Desfazer no aviso e fecha o painel.
/// Ids `tracker.camera.remove` / `tracker.motion.remove` (iguais no Android).
@MainActor
struct TrackerRemoveButton: View {
    @EnvironmentObject private var model: AureaModel
    let camera: Bool

    var body: some View {
        let tool: FxEffectTool = camera ? .cameraTrack : .tracking
        let effectId = model.effects.first(where: { $0.typeId == tool.typeId })?.effectId
        let locked = model.selectedLayer?.locked == true
        let label = AureaText.t("trk_remove_tracker")
        SectionBarButton(label: label, tag: camera ? "tracker.camera.remove" : "tracker.motion.remove", on: false,
                         enabled: effectId != nil && !locked, action: {
            guard let effectId else { return }
            model.actionSheet = ActionSheetRequest(
                title: AureaText.t(camera ? "cam_tracker_title" : "trk_motion_title"),
                message: AureaText.t(camera ? "trk_remove_camera_msg" : "trk_remove_motion_msg"),
                actions: [SheetAction(label, destructive: true) {
                    model.removeEffectWithUndo(effectId)
                    model.panel = .none
                }])
        }) { tint in
            CupertinoGlyph.text(CupertinoGlyph.Trash, size: 20, color: tint)
        }
    }
}

@MainActor
struct TrackerStageProgress: View {
    @EnvironmentObject private var model: AureaModel
    var body: some View {
        let camera = model.cameraTrackerProgress
        let motion = (model.motionStatus["state"] as? NSNumber)?.intValue == 1
        let motionProgress = (model.motionStatus["progress"] as? NSNumber)?.doubleValue ?? 0
        if let raw = camera ?? (motion ? motionProgress : model.landmarkProgress.map { Double($0) }), raw.isFinite {
            let progress = min(1, max(0, raw))
            let label = camera != nil ? (progress < 0.5 ? "cam_stage_features" : "cam_stage_solve")
                : "trk_motion_title"
            VStack(alignment: .leading, spacing: 4) {
                Text(AureaText.t(label)).font(.aurea(size: 12, weight: .semibold))
                ProgressView(value: progress).tint(AureaColors.accent)
                Text(AureaText.t("edt_track_analyzing", Int((progress * 100).rounded())))
                    .font(.aurea(size: 11)).foregroundStyle(AureaColors.muted)
            }
            .padding(.horizontal, 12).padding(.vertical, 8).frame(maxWidth: 230, alignment: .leading)
            .background(AureaColors.editorPanelHigh, in: RoundedRectangle(cornerRadius: 12))
            .accessibilityElement(children: .combine).accessibilityIdentifier("stage.tracker.progress")
            .allowsHitTesting(false)
        }
    }
}

@MainActor
private struct MotionTrackingSection: View {
    @EnvironmentObject private var model: AureaModel
    @State private var lock = false
    @State private var smooth: Float = 0.5
    @State private var zoom: Float = 1.15
    @State private var crop: UInt32 = 1
    @State private var advanced = false
    @State private var resultAdvanced = false
    @State private var setup = false

    private let methods = ["trk_tool_point", "trk_tool_two_points", "trk_object", "trk_surface_quick",
                           "trk_tool_corner_pin", "trk_tool_stabilizer", "trk_tool_planar"]
    private var tool: Int { methods.indices.contains(model.motionPanelTool) ? model.motionPanelTool : 0 }
    private var state: Int { Int(n("state")) }
    private var resultTool: Int { Int(n("tool")) }
    private var referenceStabilization: Bool { tool == 5 && resultTool <= 1 }
    private func n(_ key: String) -> Double {
        let number = (model.motionStatus[key] as? NSNumber)?.doubleValue ?? 0
        return number.isFinite ? number : 0
    }

    var body: some View {
        VStack(alignment: .leading, spacing: 12) {
            if let progress = model.landmarkProgress {
                ProgressView(value: progress)
                Text(AureaText.t("ios_analyzing_pct", Int(progress * 100)))
                button(AureaText.t("common_cancel")) { model.cancelLandmarks() }
            } else if model.pointPick != nil {
                pointSelection
            } else if state == 1 {
                let progress = n("progress").clamped(to: 0...1)
                ProgressView(value: progress)
                    .accessibilityValue(AureaText.t("ios_analyzing_pct", Int(progress * 100)))
                HStack(spacing: 8) {
                    button(AureaText.t(n("paused") != 0 ? "trk_resume" : "trk_pause")) {
                        model.engine.pauseMotionTrack(n("paused") == 0)
                        model.refreshMotionStatus()
                    }
                    button(AureaText.t("common_cancel")) { model.engine.cancelMotionTrack() }
                }
            } else if state == 5 {
                Text(AureaText.t("motion_repair_ready"))
                button(AureaText.t("common_apply"), primary: true) { model.finishMotionRepair(true) }
                button(AureaText.t("common_cancel")) { model.finishMotionRepair(false) }
            } else if state == 2 && !setup {
                result
            } else {
                if let message = model.motionStatus["message"] as? String, !message.isEmpty {
                    Text(AureaEngineText.sentence(message)).foregroundStyle(AureaColors.muted)
                }
                configuration
                if state == 2 {
                    Button(AureaText.t("trk_back_to_result")) { setup = false }
                        .frame(minHeight: 44)
                }
            }
        }.font(.aurea(size: 13)).tint(AureaColors.accent)
            .onAppear {
                model.refreshMotionStatus()
                setup = tool == 5 && state == 2 && resultTool != 4
            }
            .onChange(of: model.primarySelection) { _ in
                if model.pointPick != nil { model.cancelMotionPick() }
                setup = false
                advanced = false
                resultAdvanced = false
                model.refreshMotionStatus()
            }
            .onChange(of: state) { value in
                if value == 1 { setup = false; resultAdvanced = false }
            }
    }

    private var configuration: some View {
        VStack(alignment: .leading, spacing: 10) {
            HStack(spacing: 6) {
                quickMethod(0, symbol: "scope")
                quickMethod(3, symbol: "viewfinder")
                quickMethod(5, symbol: "move.3d")
            }
            Menu {
                ForEach([1, 2, 4, 6], id: \.self) { option in
                    Button(AureaText.t(methods[option])) { model.motionPanelTool = option }
                }
            } label: {
                HStack {
                    Text(AureaText.t([0, 3, 5].contains(tool) ? "trk_more_methods" : methods[tool]))
                    Spacer()
                    AureaSymbol(systemName: "chevron.down").accessibilityHidden(true)
                }.frame(minHeight: 44)
            }.accessibilityIdentifier("tracker.motion.method")
            let hint = tool == 2 ? "trk_object_hint" : tool == 3 ? "trk_surface_hint"
                : tool == 5 ? "edt_track_global_motion" : "edt_track_pick_points"
            let title = AureaText.t(methods[tool]) + ((2...4).contains(tool) || tool == 6 ? " · " + AureaText.t("hyper_title") : "")
            Button(action: startTracking) {
                VStack(alignment: .leading, spacing: 3) {
                    Text(title).font(.aurea(size: 14, weight: .semibold)).foregroundStyle(AureaColors.accent)
                    Text(AureaText.t(hint)).foregroundStyle(AureaColors.muted)
                }.frame(maxWidth: .infinity, alignment: .leading).padding(12)
                    .background(AureaColors.accentDim, in: RoundedRectangle(cornerRadius: 12))
            }.buttonStyle(AureaPressStyle()).accessibilityIdentifier("tracker.motion.start")
            if tool == 5 {
                button(AureaText.t("editor_estabilizar_pelo_ponto")) { model.beginMotionPick(0, confirm: true) }
                    .accessibilityIdentifier("tracking.stabilize.point")
            }
            DisclosureGroup(AureaText.t(advanced ? "trk_hide_advanced" : "trk_show_advanced"), isExpanded: $advanced) {
                if advanced { analysisOptions.padding(.top, 8) }
            }.accessibilityIdentifier("tracking.advanced")
        }
    }

    private func quickMethod(_ index: Int, symbol: String) -> some View {
        let selected = tool == index
        return Button { model.motionPanelTool = index } label: {
            VStack(spacing: 4) {
                AureaSymbol(systemName: symbol).accessibilityHidden(true)
                Text(AureaText.t(methods[index]))
                    .font(.aurea(size: 12, weight: selected ? .semibold : .medium))
                    .multilineTextAlignment(.center)
            }.padding(6).frame(maxWidth: .infinity, minHeight: 56)
                .foregroundStyle(selected ? AureaColors.accent : AureaColors.text)
                .background(selected ? AureaColors.accentDim : AureaColors.chip, in: RoundedRectangle(cornerRadius: 10))
        }.buttonStyle(AureaPressStyle())
            .accessibilityAddTraits(selected ? .isSelected : [])
            .accessibilityIdentifier("tracking.method.\(index)")
    }

    private func startTracking() {
        if (2...3).contains(tool) {
            model.beginMotionPick(2, rectangle: true, confirm: true, modelOverride: UInt32(tool))
        } else {
            let mode = UInt32(tool <= 1 ? tool : tool == 4 ? 3 : tool == 5 ? 4 : 2)
            model.beginMotionPick(mode, confirm: true)
        }
    }

    private var analysisOptions: some View {
        VStack(alignment: .leading, spacing: 10) {
            if tool != 5 {
                Picker(AureaText.t("trk_backward"), selection: $model.motionBackward) {
                    Text(AureaText.t("trk_direction_forward")).tag(false)
                    Text(AureaText.t("trk_direction_backward")).tag(true)
                }.pickerStyle(.menu)
                Picker(AureaText.t("trk_motion"), selection: $model.motionModel) {
                    Text(AureaText.t("trk_auto")).tag(UInt32(0))
                    Text(AureaText.t("trk_motion_position")).tag(UInt32(1))
                    Text(AureaText.t("trk_motion_prs")).tag(UInt32(2))
                    Text(AureaText.t("trk_motion_perspective")).tag(UInt32(3))
                }
            }
            if tool <= 1 {
                Button(AureaText.t("trk_auto_point")) { model.beginMotionPick(UInt32(tool), auto: true) }
                    .frame(minHeight: 44).accessibilityIdentifier("tracking.autoPoint")
                Text(AureaText.t("trk_feature_radius", Int(model.motionFeature)))
                Slider(value: $model.motionFeature, in: 6...48)
                    .accessibilityLabel(AureaText.t("trk_feature_radius", Int(model.motionFeature)))
                Text(AureaText.t("trk_search_radius", Int(model.motionSearch)))
                Slider(value: $model.motionSearch, in: 16...192)
                    .accessibilityLabel(AureaText.t("trk_search_radius", Int(model.motionSearch)))
                Text(AureaText.t("trk_min_confidence", Int((model.motionConfidence * 100).rounded())))
                Slider(value: $model.motionConfidence, in: 0.4...0.95)
                    .accessibilityLabel(AureaText.t("trk_min_confidence", Int((model.motionConfidence * 100).rounded())))
                Toggle(AureaText.t("trk_validate_backward"), isOn: $model.motionValidateBack)
            }
            Button(AureaText.t("trk_restore")) { model.restoreMotion(); setup = false }.frame(minHeight: 44)
            Button(AureaText.t("trk_face") + " · " + AureaText.t("hyper_title")) { model.trackLandmarks(face: true) }
                .frame(minHeight: 44).accessibilityIdentifier("tracking.face")
            Button(AureaText.t("trk_body") + " · " + AureaText.t("hyper_title")) { model.trackLandmarks(face: false) }
                .frame(minHeight: 44).accessibilityIdentifier("tracking.body")
        }
    }

    private var pointSelection: some View {
        VStack(alignment: .leading, spacing: 10) {
            Text(AureaText.t("ios_motion_points_selected", model.motionPicked))
            button(AureaText.t("trk_track_selection"), primary: true) { model.confirmMotionPoints() }
                .disabled(!model.motionPointsReady).opacity(model.motionPointsReady ? 1 : 0.55)
                .accessibilityIdentifier("tracking.confirm")
            HStack(spacing: 8) {
                button(AureaText.t("trk_remove_last_point")) { model.removeMotionPoint() }.disabled(model.motionPicked == 0)
                button(AureaText.t("editor_cancelar_selecao")) { model.cancelMotionPick() }
            }
        }
    }

    private var usableTargets: [LayerItem] {
        model.editingLayers.filter { layer in
            layer.id != model.primarySelection && !layer.threeD && layer.parentIndex < 0 && !layer.adjustment
                && [1, 2, 4, 5, 6, 11, 12].contains(layer.kind)
        }
    }

    @ViewBuilder private var result: some View {
        if n("frames") > 0 {
            if resultTool == 4 {
                button(AureaText.t("trk_apply_stabilization"), primary: true) {
                    model.applyMotion(3, lock: lock, smooth: smooth, maxScale: zoom, crop: crop)
                }
                Text(AureaText.t("trk_smoothness", String(format: "%.1f", smooth)))
                Slider(value: $smooth, in: 0.1...2)
                    .accessibilityLabel(AureaText.t("trk_smoothness", String(format: "%.1f", smooth)))
            } else {
                if referenceStabilization {
                    button(AureaText.t("trk_apply_stabilization"), primary: true) { applyReferenceStabilization() }
                } else {
                    button(AureaText.t("trk_create_null"), primary: true) { model.applyMotion(0) }
                }
                if !usableTargets.isEmpty {
                    Menu {
                        ForEach(usableTargets) { layer in
                            Button(layer.name) { model.applyMotion(1, target: layer.id) }
                        }
                    } label: {
                        Label(AureaText.t("trk_link_layer"), systemImage: "link").frame(minHeight: 44)
                    }
                }
            }
        }
        if n("lost") > 0 {
            Text(AureaText.t("track_lost_frames_note", Int(n("lost")))).foregroundStyle(AureaColors.muted)
        }
        Button(AureaText.t("panel_analisar_novo")) { setup = true }
            .frame(minHeight: 44)
        DisclosureGroup(AureaText.t(resultAdvanced ? "trk_hide_advanced" : "trk_show_advanced"), isExpanded: $resultAdvanced) {
            if resultAdvanced { resultOptions.padding(.top, 8) }
        }.accessibilityIdentifier("tracking.result.options")
    }

    private var resultOptions: some View {
        VStack(alignment: .leading, spacing: 10) {
            if resultTool == 4 {
                Toggle(AureaText.t("trk_lock_camera"), isOn: $lock)
                Text(AureaText.t("trk_max_zoom", Int((zoom - 1) * 100)))
                Slider(value: $zoom, in: 1...1.5)
                    .accessibilityLabel(AureaText.t("trk_max_zoom", Int((zoom - 1) * 100)))
                Picker(AureaText.t("trk_crop"), selection: $crop) {
                    Text(AureaText.t("trk_crop_none")).tag(UInt32(0))
                    Text(AureaText.t("trk_crop_static")).tag(UInt32(1))
                    Text(AureaText.t("trk_crop_dynamic")).tag(UInt32(2))
                }
            } else {
                Toggle(AureaText.t("trk_show_trails"), isOn: $model.motionTrailVisible)
                if referenceStabilization {
                    button(AureaText.t("trk_create_null")) { model.applyMotion(0) }
                } else if resultTool <= 1 {
                    button(AureaText.t("editor_estabilizar_pelo_ponto")) { applyReferenceStabilization() }
                }
                if usableTargets.isEmpty {
                    Text(AureaText.t("track_no_target")).foregroundStyle(AureaColors.muted)
                }
                if resultTool >= 2 {
                    button(AureaText.t("trk_create_mask")) { model.applyMotion(6) }
                    Text(AureaText.t("trk_create_mask_hint")).foregroundStyle(AureaColors.muted)
                    ForEach(usableTargets.filter { $0.kind == 1 || $0.kind == 2 }) { layer in
                        Button(AureaText.t("track_corner_pin_to", layer.name)) { model.applyMotion(2, target: layer.id) }
                            .frame(minHeight: 44)
                    }
                }
            }
            Text(AureaText.t("trk_stats", Int(n("validFrames")), Int(n("frames")), Int(n("confidence") * 100), String(format: "%.2f", n("error"))))
                .foregroundStyle(AureaColors.muted)
            if let source = model.primarySelection {
                MotionTrackReview(source: source, revision: n("confidence"), planar: (2...3).contains(resultTool))
            }
        }
    }

    private func applyReferenceStabilization() {
        model.applyMotion(3, lock: true, smooth: 0.5, maxScale: 1, crop: 0)
    }

    private func button(_ title: String, primary: Bool = false, run: @escaping () -> Void) -> some View {
        Button(action: run) {
            Text(title).font(.aurea(size: 14, weight: .semibold))
                .foregroundStyle(primary ? AureaColors.accent : AureaColors.text)
                .padding(.horizontal, 12).padding(.vertical, 8)
                .frame(maxWidth: .infinity, minHeight: 44, alignment: .leading)
                .background(primary ? AureaColors.accentDim : AureaColors.chip, in: RoundedRectangle(cornerRadius: 12))
        }.buttonStyle(AureaPressStyle())
    }
}

@MainActor private struct MotionTrackReview: View {
    @EnvironmentObject private var model: AureaModel
    let source: Int64
    let revision: Double
    let planar: Bool
    @State private var bins: [Float] = []
    @State private var export: MotionCsvDocument?
    @State private var saving = false
    @State private var exporting = false
    @State private var repairFirst: Int64?

    var body: some View {
        VStack(alignment: .leading, spacing: 4) {
            // 1.0.6 (par do TrackingPanel.kt): NaN ou faixa invertida do motor não derrubam o painel.
            if bins.count > 2, bins[0].isFinite, bins[1].isFinite {
                let first = Int64(bins[0]), last = max(Int64(bins[0]), Int64(bins[1]))
                let playhead = model.status.playhead
                let range = max(1, last - first)
                let label = AureaText.t("trk_review")
                Text(label)
                Canvas { graphics, size in
                    let width = size.width / CGFloat(bins.count - 2)
                    for i in 2..<bins.count {
                        let confidence = CGFloat(bins[i].clamped(to: 0...1))
                        let h = size.height * (0.18 + 0.82 * confidence)
                        let color: Color = bins[i] < 0 ? Color(red: 0.8, green: 0.36, blue: 0.38) : AureaColors.accent.opacity(0.35 + 0.65 * confidence)
                        graphics.fill(Path(CGRect(x: CGFloat(i - 2)*width, y: size.height - h, width: width, height: h)), with: .color(color))
                    }
                    let x = size.width * CGFloat((playhead - first).clamped(to: 0...range)) / CGFloat(range)
                    var line = Path()
                    line.move(to: CGPoint(x: x, y: 0)); line.addLine(to: CGPoint(x: x, y: size.height))
                    graphics.stroke(line, with: .color(.red), lineWidth: 2)
                }
                .frame(height: 42)
                .overlay {
                    GeometryReader { geo in
                        Color.clear.contentShape(Rectangle()).gesture(DragGesture(minimumDistance: 0).onChanged { value in
                            let fraction = (value.location.x / max(1, geo.size.width)).clamped(to: 0...1)
                            model.seek(toFrame: first + Int64((CGFloat(range) * fraction).rounded()))
                        })
                    }
                }
                .accessibilityElement()
                .accessibilityLabel(label)
                .accessibilityIdentifier("tracking.review")
                .accessibilityAdjustableAction { direction in
                    let delta: Int64 = direction == .increment ? 1 : -1
                    model.seek(toFrame: (playhead + delta).clamped(to: first...last))
                }
                Button(AureaText.t("trk_export_csv")) {
                    let engine = model.engine
                    exporting = true
                    Task {
                        let csv = await Task.detached { engine.motionTrackCsv(source) }.value
                        exporting = false
                        guard let csv else { model.toast = AureaText.t("trk_csv_failed"); return }
                        export = MotionCsvDocument(data: Data(csv.utf8))
                        saving = true
                    }
                }.disabled(exporting).frame(minHeight: 44)
                if planar && model.pointPick == nil {
                    if let start = repairFirst {
                        Text(AureaText.t("motion_repair_end")).foregroundStyle(AureaColors.muted)
                        Button(AureaText.t("motion_repair_corners")) {
                            model.beginMotionRepair(first: start, last: playhead)
                            repairFirst = nil
                        }.disabled(playhead <= start || playhead > last).frame(minHeight: 44)
                        Button(AureaText.t("common_cancel")) { repairFirst = nil }.frame(minHeight: 44)
                    } else {
                        Button(AureaText.t("motion_repair_range")) { repairFirst = playhead }
                            .disabled(playhead < first || playhead >= last).frame(minHeight: 44)
                            .accessibilityIdentifier("tracking.repair.start")
                    }
                }
            }
        }
        .task(id: "\(source):\(revision):\(model.status.modelRevision)") { bins = model.engine.motionTrackReview(source).map(\.floatValue) }
        .onChange(of: source) { _ in repairFirst = nil }
        .fileExporter(isPresented: $saving, document: export, contentType: .commaSeparatedText, defaultFilename: "aurea-motion") { result in
            if case .failure = result { model.toast = AureaText.t("trk_csv_failed") }
        }
    }
}

@MainActor private struct CameraReconstructionView: View {
    @EnvironmentObject private var model: AureaModel
    @Environment(\.dismiss) private var dismiss
    let source: Int64
    @State private var rows: [Float] = []
    @State private var yaw = -0.35
    @State private var pitch = -0.20
    @State private var zoom = 1.0
    @State private var pan = CGSize.zero
    @State private var panning = false
    @GestureState private var drag = CGSize.zero
    @GestureState private var pinch = 1.0
    @State private var revision = 0

    var body: some View {
        VStack(alignment: .leading, spacing: 12) {
            PanelHeader(title: AureaText.t("trk_reconstruction"), onBack: { dismiss() })
            GeometryReader { geo in
                Canvas { graphics, size in
                    var previous: CGPoint?
                    var gridStart: CGPoint?
                    var frustum: [CGPoint] = []
                    var axes: [CGPoint] = []
                    for i in stride(from: 0, to: rows.count, by: 6) {
                        let at = project(i, in: size)
                        switch Int(rows[i]) {
                        case 0:
                            let selected = rows[i + 5] > 0
                            let r: CGFloat = selected ? 3.5 : 1.8
                            graphics.fill(Path(ellipseIn: CGRect(x: at.x-r, y: at.y-r, width: 2*r, height: 2*r)),
                                          with: .color(selected ? .green : AureaColors.accent))
                        case 1:
                            if let previous { line(graphics, previous, at, rows[i + 5] > 2 ? .orange : .purple, 1.5) }
                            previous = at
                        case 2: frustum.append(at)
                        case 3:
                            if let start = gridStart {
                                line(graphics, start, at, AureaColors.muted.opacity(0.3))
                                gridStart = nil
                            } else { gridStart = at }
                        case 4: axes.append(at)
                        default: break
                        }
                    }
                    if frustum.count == 5 {
                        for i in 1...4 {
                            line(graphics, frustum[0], frustum[i], .white)
                            line(graphics, frustum[i], frustum[i == 4 ? 1 : i + 1], .white)
                        }
                    }
                    if axes.count == 4 {
                        for (i, color) in [Color.red, .green, .blue].enumerated() {
                            line(graphics, axes[0], axes[i + 1], color, 1.8)
                        }
                    }
                }
                .background(AureaColors.chip, in: RoundedRectangle(cornerRadius: 8))
                .clipShape(RoundedRectangle(cornerRadius: 8))
                .contentShape(Rectangle())
                .gesture(DragGesture().updating($drag) { value, state, _ in state = value.translation }
                    .onEnded { value in
                        if panning {
                            pan.width += value.translation.width
                            pan.height += value.translation.height
                        } else {
                            yaw += Double(value.translation.width) * 0.009
                            pitch = (pitch + Double(value.translation.height) * 0.009).clamped(to: -1.55...1.55)
                        }
                    })
                .simultaneousGesture(MagnificationGesture().updating($pinch) { value, state, _ in state = Double(value) }
                    .onEnded { zoom = (zoom * Double($0)).clamped(to: 0.35...5) })
                .simultaneousGesture(SpatialTapGesture().onEnded { select($0.location, in: geo.size) })
                .accessibilityLabel(AureaText.t("trk_reconstruction"))
                .accessibilityIdentifier("cam.reconstruction.canvas")
            }.frame(minHeight: 180, maxHeight: .infinity)
            Picker(AureaText.t("trk_reconstruction"), selection: $panning) {
                Text(AureaText.t("trk_orbit")).tag(false)
                Text(AureaText.t("trk_pan")).tag(true)
            }.pickerStyle(.segmented)
            Slider(value: $zoom, in: 0.35...5).accessibilityLabel("Zoom")
            let path = stride(from: 0, to: rows.count, by: 6).filter { rows[$0] == 1 }
            if let first = path.first, let last = path.last, rows[last + 1] > rows[first + 1] {
                let limits = Double(rows[first + 1])...Double(rows[last + 1])
                Slider(value: Binding(get: { Double(model.status.playhead).clamped(to: limits) },
                    set: { model.seek(toFrame: Int64($0.rounded())) }), in: limits)
                    .accessibilityLabel(AureaText.t("trk_camera_frame"))
            }
            Toggle(AureaText.t("cam_multi_select"), isOn: $model.cameraMultiSelect)
            if model.cameraSelectedCount > 0 {
                HStack {
                    Button(AureaText.t("cam_set_origin")) { model.calibrateCamera(0); revision += 1 }
                    Button(AureaText.t("cam_set_ground")) { model.calibrateCamera(1); revision += 1 }.disabled(model.cameraSelectedCount < 3)
                    Button(AureaText.t("cam_create_null_anchor")) { model.createTrackedObject(1); dismiss() }
                }.frame(minHeight: 44)
            }
        }
        .padding(16).background(AureaColors.editorPanel)
        .task(id: "\(source):\(model.status.playhead):\(revision)") {
            let engine = model.engine, frame = model.status.playhead
            let data = await Task.detached { engine.cameraTrackReconstruction(source, frame: frame).map(\.floatValue) }.value
            if !Task.isCancelled { rows = data }
        }
    }

    private func project(_ i: Int, in size: CGSize) -> CGPoint {
        let x = Double(rows[i + 2]), y = Double(rows[i + 3]), z = Double(rows[i + 4])
        let a = yaw + (panning ? 0 : Double(drag.width) * 0.009)
        let b = (pitch + (panning ? 0 : Double(drag.height) * 0.009)).clamped(to: -1.55...1.55)
        let horizontal = cos(a)*x + sin(a)*z
        let depth = -sin(a)*x + cos(a)*z
        let vertical = cos(b)*y - sin(b)*depth
        let scale = min(size.width, size.height)*0.31*CGFloat((zoom*pinch).clamped(to: 0.35...5))
        return CGPoint(x: size.width/2 + pan.width + (panning ? drag.width : 0) + scale*CGFloat(horizontal),
                       y: size.height/2 + pan.height + (panning ? drag.height : 0) + scale*CGFloat(vertical))
    }

    private func line(_ graphics: GraphicsContext, _ a: CGPoint, _ b: CGPoint, _ color: Color, _ width: CGFloat = 1) {
        var path = Path()
        path.move(to: a)
        path.addLine(to: b)
        graphics.stroke(path, with: .color(color), lineWidth: width)
    }

    private func select(_ at: CGPoint, in size: CGSize) {
        func distance(_ i: Int) -> CGFloat {
            let p = project(i, in: size)
            return hypot(at.x - p.x, at.y - p.y)
        }
        guard let i = stride(from: 0, to: rows.count, by: 6).filter({ rows[$0] == 0 }).min(by: { distance($0) < distance($1) }),
              distance(i) < 24 else { return }
        model.cameraSelectedCount = engineSelection(rows[i + 1])
        model.refreshCameraTrackPoints()
        revision += 1
    }

    private func engineSelection(_ id: Float) -> UInt32 {
        model.engine.selectCameraTrackPoints([NSNumber(value: id)], operation: model.cameraMultiSelect ? 1 : 0)
    }
}

private struct MotionCsvDocument: FileDocument {
    static let readableContentTypes: [UTType] = [.commaSeparatedText]
    let data: Data
    init(data: Data) { self.data = data }
    init(configuration: ReadConfiguration) throws { data = configuration.file.regularFileContents ?? Data() }
    func fileWrapper(configuration: WriteConfiguration) throws -> FileWrapper { FileWrapper(regularFileWithContents: data) }
}

struct CaptionWord: Codable, Identifiable {
    var id = UUID()
    var word: String
    var start: Double
    var end: Double
    var native: [String: Any] { ["word": word, "start": start, "end": end] }
    init(word: String, start: Double, end: Double) { self.word = word; self.start = start; self.end = end }
    init?(_ row: [String: Any]) {
        guard let word = row["word"] as? String,
              let start = (row["start"] as? NSNumber)?.doubleValue,
              let end = (row["end"] as? NSNumber)?.doubleValue,
              start.isFinite, end.isFinite, end > start, !word.trimmingCharacters(in: .whitespacesAndNewlines).isEmpty else { return nil }
        self.init(word: word, start: start, end: end)
    }
}

enum CaptionKeychain {
    private static let query: [String: Any] = [kSecClass as String: kSecClassGenericPassword,
        kSecAttrService as String: "com.aurea.captions", kSecAttrAccount as String: "groq_api_key"]
    static func read() -> String {
        var q = query; q[kSecReturnData as String] = true; q[kSecMatchLimit as String] = kSecMatchLimitOne
        var result: CFTypeRef?
        guard SecItemCopyMatching(q as CFDictionary, &result) == errSecSuccess, let data = result as? Data else { return "" }
        return String(data: data, encoding: .utf8) ?? ""
    }
    static func save(_ key: String) -> Bool {
        let value = key.trimmingCharacters(in: .whitespacesAndNewlines)
        if value.isEmpty { let status = SecItemDelete(query as CFDictionary); return status == errSecSuccess || status == errSecItemNotFound }
        let attrs: [String: Any] = [kSecValueData as String: Data(value.utf8), kSecAttrAccessible as String: kSecAttrAccessibleAfterFirstUnlockThisDeviceOnly]
        let status = SecItemUpdate(query as CFDictionary, attrs as CFDictionary)
        if status == errSecItemNotFound { return SecItemAdd(query.merging(attrs) { _, new in new } as CFDictionary, nil) == errSecSuccess }
        return status == errSecSuccess
    }
}

/// Qualidade da transcrição = tamanho do modelo Whisper (pesos oficiais q5_1
/// do ggerganov/whisper.cpp; tamanho e SHA-256 do ponteiro LFS publicado).
/// O mesmo trio existe no Android (`WhisperQuality` em WhisperModels.kt).
enum WhisperQuality: Int, CaseIterable, Identifiable {
    case fast = 0, balanced = 1, accurate = 2
    var id: Int { rawValue }
    var model: String { ["tiny", "base", "small"][rawValue] }
    var bytes: Int { [32152673, 59707625, 190085487][rawValue] }
    var megabytes: Int { [32, 60, 190][rawValue] }
    var sha256: String {
        ["818710568da3ca15689e31a743197b520007872ff9576237bda97bd1b469c3d7",
         "422f1ae452ade6f30a004d7e5c6a43195e4433bc370bf23fac9cc591f01a8898",
         "ae85e4a935d7a567bd102fe55afc16bb595bdb618e11b2fc7591bc08120411bb"][rawValue]
    }
    var fileName: String { "ggml-\(model)-q5_1.bin" }
    var label: String { AureaText.t(["cap025_quality_fast", "cap025_quality_balanced", "cap025_quality_accurate"][rawValue]) }
    var hint: String { AureaText.t(["cap025_quality_fast_hint", "cap025_quality_balanced_hint", "cap025_quality_accurate_hint"][rawValue]) }
    /// Cabe agora? O jetsam corta o app pelo limite do processo, não pela RAM
    /// total: `os_proc_available_memory` é o que ainda dá para usar (base usa
    /// ~350 MB e small ~650 MB durante a transcrição, com o editor aberto).
    var fits: Bool {
        if self == .fast { return true }
        let physical = ProcessInfo.processInfo.physicalMemory
        let reported = UInt64(os_proc_available_memory())
        let available = reported > 0 ? reported : physical / 2   // simulador: sem limite informado
        let gib: UInt64 = 1 << 30
        switch self {
        case .balanced: return physical >= 3 * gib && available >= 600 << 20
        case .accurate: return physical >= gib * 11 / 2 && available >= 1200 << 20
        case .fast: return true
        }
    }
    var downloaded: Bool {
        let url = AureaPaths.documents.appendingPathComponent("Whisper", isDirectory: true).appendingPathComponent(fileName)
        return ((try? FileManager.default.attributesOfItem(atPath: url.path)[.size]) as? NSNumber)?.intValue == bytes
    }
    static var best: WhisperQuality { allCases.last { $0.fits } ?? .fast }
    /// A pedida, ou a melhor abaixo dela que ainda cabe (a memória livre muda).
    func usable() -> WhisperQuality { WhisperQuality.allCases.filter { $0.rawValue <= rawValue }.last { $0.fits } ?? .fast }
    private static let key = "aurea.captions.whisperQuality"
    /// Guardada ou a melhor que cabe (em Modo de Pouca Energia, no máximo a equilibrada).
    static func initial() -> WhisperQuality {
        if let saved = UserDefaults.standard.object(forKey: key) as? Int, let quality = WhisperQuality(rawValue: saved) { return quality }
        let best = WhisperQuality.best
        return ProcessInfo.processInfo.isLowPowerModeEnabled && best == .accurate ? .balanced : best
    }
    static func save(_ quality: WhisperQuality) { UserDefaults.standard.set(quality.rawValue, forKey: key) }
}

/// Idiomas dos modelos Whisper multilíngues Tiny, Base e Small, com os mesmos identificadores do Android.
enum CaptionLanguages {
    static let codes = [
        "pt", "en", "es", "ru", "hi", "ar", "id", "fr", "de", "it", "ja", "ko", "zh", "tr",
        "af", "am", "as", "az", "ba", "be", "bg", "bn", "bo", "br", "bs", "ca", "cs", "cy", "da", "el", "et", "eu",
        "fa", "fi", "fo", "gl", "gu", "ha", "haw", "he", "hr", "ht", "hu", "hy", "is", "jw", "ka", "kk", "km", "kn",
        "la", "lb", "ln", "lo", "lt", "lv", "mg", "mi", "mk", "ml", "mn", "mr", "ms", "mt", "my", "ne", "nl", "nn",
        "no", "oc", "pa", "pl", "ps", "ro", "sa", "sd", "si", "sk", "sl", "sn", "so", "sq", "sr", "su", "sv", "sw",
        "ta", "te", "tg", "th", "tk", "tl", "tt", "uk", "ur", "uz", "vi", "yi", "yo",
    ]
    private static let names = ["pt": "Português", "en": "English", "es": "Español", "ru": "Русский", "hi": "हिन्दी",
                                "ar": "العربية", "id": "Bahasa Indonesia", "fr": "Français", "de": "Deutsch", "it": "Italiano",
                                "ja": "日本語", "ko": "한국어", "zh": "中文", "tr": "Türkçe"]
    private static let localeAliases = ["fil": "tl", "in": "id", "iw": "he", "ji": "yi", "jv": "jw", "nb": "no"]
    private static func localeCode(_ code: String) -> String { code == "jw" ? "jv" : code }

    static func canonicalCode(_ tag: String) -> String? {
        guard let language = tag.split(whereSeparator: { $0 == "-" || $0 == "_" }).first?.lowercased() else { return nil }
        let code = localeAliases[language] ?? language
        return codes.contains(code) ? code : nil
    }

    static func endonym(_ code: String) -> String {
        if let name = names[code] { return name }
        let language = localeCode(code)
        let locale = Locale(identifier: language)
        guard let name = locale.localizedString(forLanguageCode: language) else { return code }
        return String(name.prefix(1)).uppercased(with: locale) + String(name.dropFirst())
    }
    /// Para o VoiceOver: o nome no idioma do app junto do nativo ("Japonês (日本語)").
    static func spoken(_ code: String) -> String {
        let app = AureaText.language.resolved.rawValue
        guard let local = Locale(identifier: app).localizedString(forLanguageCode: localeCode(code)), local != endonym(code) else { return endonym(code) }
        return "\(local.prefix(1).uppercased())\(local.dropFirst()) (\(endonym(code)))"
    }
    private static let key = "aurea.captions.speechLanguage"
    /// Idioma escolhido no app ou, seguindo o sistema, o do aparelho — quando o Whisper o tem; "" = automático.
    static func preferred() -> String {
        let chosen = AureaText.language == .system ? nil : canonicalCode(AureaText.language.rawValue)
        return chosen ?? Locale.preferredLanguages.first.flatMap(canonicalCode) ?? ""
    }
    static func initial() -> String {
        guard let saved = UserDefaults.standard.string(forKey: key) else { return preferred() }
        return canonicalCode(saved) ?? ""
    }
    static func save(_ code: String) { UserDefaults.standard.set(code, forKey: key) }
}

enum CaptionTranscriber {
    struct Failure: LocalizedError { var message: String; var errorDescription: String? { message } }
    static func cacheURL(_ path: String) -> URL {
        let size = ((try? FileManager.default.attributesOfItem(atPath: path)[.size]) as? NSNumber)?.int64Value ?? 0
        let hash = SHA256.hash(data: Data("\(path)|\(size)".utf8)).map { String(format: "%02x", $0) }.joined()
        return AureaPaths.documents.appendingPathComponent("Captions", isDirectory: true).appendingPathComponent(hash + ".json")
    }
    static func load(_ path: String) -> [CaptionWord] {
        guard let data = try? Data(contentsOf: cacheURL(path)) else { return [] }
        return (try? JSONDecoder().decode([CaptionWord].self, from: data)) ?? []
    }
    static func save(_ words: [CaptionWord], path: String) {
        guard !path.isEmpty else { return }
        let url = cacheURL(path)
        try? FileManager.default.createDirectory(at: url.deletingLastPathComponent(), withIntermediateDirectories: true)
        if let data = try? JSONEncoder().encode(words) { try? data.write(to: url, options: .atomic) }
    }
    /// Baixa (uma vez) e confere o modelo da qualidade pedida. `progress` recebe 0…100.
    static func prepareModel(_ quality: WhisperQuality, progress: @escaping @Sendable (Int) -> Void) async throws -> URL {
        try Task.checkCancellation()
        let folder = AureaPaths.documents.appendingPathComponent("Whisper", isDirectory: true)
        try FileManager.default.createDirectory(at: folder, withIntermediateDirectories: true)
        let target = folder.appendingPathComponent(quality.fileName)
        func valid(_ url: URL) throws -> Bool {
            guard (try FileManager.default.attributesOfItem(atPath: url.path)[.size] as? NSNumber)?.intValue == quality.bytes else { return false }
            let file = try FileHandle(forReadingFrom: url); defer { try? file.close() }
            var digest = SHA256()
            while let data = try file.read(upToCount: 65536), !data.isEmpty {
                try Task.checkCancellation()
                digest.update(data: data)
            }
            return digest.finalize().map { String(format: "%02x", $0) }.joined() == quality.sha256
        }
        if (try? valid(target)) == true { return target }
        try Task.checkCancellation()
        let free = (try? folder.resourceValues(forKeys: [.volumeAvailableCapacityForImportantUsageKey]))?.volumeAvailableCapacityForImportantUsage ?? Int64.max
        if free < Int64(quality.bytes) * 2 { throw Failure(message: AureaText.t("app_whisper_no_space", quality.model)) }
        let remote = URL(string: "https://huggingface.co/ggerganov/whisper.cpp/resolve/main/\(quality.fileName)")!
        let partial = folder.appendingPathComponent(quality.fileName + ".part")
        defer { try? FileManager.default.removeItem(at: partial) }
        do { try await download(remote, to: partial, progress: progress) }
        catch let failure as Failure { throw failure }
        catch {
            // Sem rede, DNS, tempo esgotado: "não deu para baixar", não "falha na transcrição".
            if Task.isCancelled { throw CancellationError() }
            throw Failure(message: AureaText.t("app_whisper_download_failed"))
        }
        try Task.checkCancellation()
        guard try valid(partial) else { throw Failure(message: AureaText.t("ios_whisper_verify_failed")) }
        if FileManager.default.fileExists(atPath: target.path) { try FileManager.default.removeItem(at: target) }
        try FileManager.default.moveItem(at: partial, to: target)
        var values = URLResourceValues(); values.isExcludedFromBackup = true
        var local = target; try local.setResourceValues(values)
        return target
    }
    /// O handler move o arquivo antes de o URLSession apagá-lo; o progresso
    /// vem do `Progress` da tarefa (o modelo preciso tem 190 MB).
    private final class ModelDownload: @unchecked Sendable {
        var task: URLSessionDownloadTask?
        var observation: NSKeyValueObservation?
        var shown = -1
    }
    private static func download(_ remote: URL, to destination: URL, progress: @escaping @Sendable (Int) -> Void) async throws {
        let box = ModelDownload()
        try await withTaskCancellationHandler {
            try await withCheckedThrowingContinuation { (continuation: CheckedContinuation<Void, Error>) in
                let task = URLSession.shared.downloadTask(with: remote) { url, response, error in
                    box.observation?.invalidate()
                    if let error { continuation.resume(throwing: error); return }
                    guard let url, (response as? HTTPURLResponse)?.statusCode == 200 else {
                        continuation.resume(throwing: Failure(message: AureaText.t("app_whisper_download_failed"))); return
                    }
                    do {
                        if FileManager.default.fileExists(atPath: destination.path) { try FileManager.default.removeItem(at: destination) }
                        try FileManager.default.moveItem(at: url, to: destination)
                        continuation.resume()
                    } catch { continuation.resume(throwing: error) }
                }
                box.task = task
                box.observation = task.progress.observe(\.fractionCompleted) { value, _ in
                    let percent = Int(value.fractionCompleted * 100)
                    if percent != box.shown { box.shown = percent; progress(percent) }
                }
                task.resume()
                if Task.isCancelled { task.cancel() }
            }
        } onCancel: { box.task?.cancel() }
    }
    // Mesma combinação de palavras e pontuação de Captions.kt no Android.
    static func parse(_ object: [String: Any]) -> [CaptionWord] {
        var words = (object["words"] as? [[String: Any]] ?? []).compactMap(CaptionWord.init)
        let segments = object["segments"] as? [[String: Any]] ?? []
        if !words.isEmpty {
            func letters(_ text: String) -> String { String(text.lowercased().filter { $0.isLetter || $0.isNumber }) }
            var wi = 0
            for segment in segments {
                let end = (segment["end"] as? NSNumber)?.doubleValue ?? 0
                let tokens = (segment["text"] as? String ?? "").split(whereSeparator: \.isWhitespace).map(String.init).filter { !letters($0).isEmpty }
                var ti = 0
                while wi < words.count && words[wi].start < end + 0.05 && ti < tokens.count {
                    if letters(words[wi].word) == letters(tokens[ti]) { words[wi].word = tokens[ti]; ti += 1 }
                    wi += 1
                }
            }
            return words
        }
        for segment in segments {
            let tokens = (segment["text"] as? String ?? "").split(whereSeparator: \.isWhitespace).map(String.init)
            var time = (segment["start"] as? NSNumber)?.doubleValue ?? 0
            let end = (segment["end"] as? NSNumber)?.doubleValue ?? time
            let duration = end - time, total = Double(tokens.reduce(0) { $0 + $1.count + 1 })
            guard duration > 0, total > 0 else { continue }
            for token in tokens { let d = duration * Double(token.count + 1) / total; words.append(CaptionWord(word: token, start: time, end: time + d)); time += d }
        }
        return words
    }
}

@MainActor
struct CaptionsPanel: View {
    @State private var communityOpen = false
    @EnvironmentObject private var model: AureaModel
    @State private var capTab = 0
    @State private var showTranscript = false
    @State private var presetsOnBlocks = false
    @State private var savePresetOpen = false
    @State private var presetName = ""
    @State private var personalPresets: [CaptionLocalPreset] = []
    /// Estilo: faixa toda (falso) ou só as legendas escolhidas na aba Legendas.
    @State private var styleOnChosen = false
    @State private var minDurationSec: Float = 0.8
    @State private var gapFrames = 0
    @State private var breakOnSentence = false
    @State private var words: [CaptionWord] = []
    @State private var sourcePath = ""
    @State private var transcriptSource: String?
    @State private var translateEnglish = false
    @State private var hasKey = false
    @State private var language: String = CaptionLanguages.initial()
    @State private var quality: WhisperQuality = WhisperQuality.initial()
    /// Aviso sem erro (a qualidade pedida não coube na memória livre e outra foi usada).
    @State private var notice: String?
    /// O .srt escolhido (DocumentImportPicker: o `.fileImporter` aninhado não abria).
    @State private var srtPick: URL?
    @State private var busy: String?
    @State private var error: String?
    @State private var job: Task<Void, Never>?
    @State private var jobRevision = UUID()
    @State private var loading: Task<Void, Never>?
    @State private var fillers: Set<UUID> = []
    @State private var wordRevision = UUID()
    @State private var editing: UUID?
    @State private var captionCount = 0
    @State private var mode = 0
    @State private var style = 2
    @State private var motion = 0
    @State private var maxWords = 4
    @State private var maxChars = 18
    @State private var maxLines = 2
    @State private var highlight = true
    @State private var uppercase = false
    @State private var breakOnPause = true
    @State private var removeFillers = true
    @State private var posY: Float = 0.78
    @State private var size: Float = 0.065
    /// 0.4.6: aparência própria (fonte, cores, contorno, fundo, sombra) e o modelo escolhido.
    @State private var look = CaptionLook()
    @State private var templateId: String? = "highlight"
    @State private var fontsOpen = false
    /// 0.4.1: "Mais opções" e a lista de idiomas começam fechadas.
    @State private var moreOptions = false
    @StateObject private var live = CaptionLive()
    /// As opções da faixa como o motor as tem (no fluxo novo, desfazer relê o painel).
    @State private var seenOptions = ""
    private var am: Bool { UiV2.shared.ligada }
    private var usable: Bool { model.primarySelection != nil && ([1, 3].contains(model.selectedLayer?.kind ?? 0) || captionTrack != nil) }
    private var captionTrack: NativeCaptionTrack? { model.captionTracks.first { $0.layer == model.primarySelection || $0.source == model.primarySelection } }
    private var id: Int64 { captionTrack?.source ?? model.primarySelection ?? 0 }
    private var path: String { model.engine.layerMediaPath(id) }
    var body: some View {
        Group {
            if am { AnyView(amFrame) } else { AnyView(classicFrame) }
        }
        .foregroundStyle(AureaColors.text).background(AureaColors.editorPanel)
        .onAppear { loadOptions() }
        .modifier(PanelEvents(id: id, revision: model.status.modelRevision, onOpen: opened, onRevision: revised))
        .alert(AureaText.t("caption_star_save"), isPresented: $savePresetOpen) {
            TextField(AureaText.t("edt_cp_name"), text: $presetName)
                .accessibilityIdentifier("captions.preset.name")
            Button(AureaText.t("edt_cp_save_private"), action: savePreset)
                .disabled(presetName.trimmingCharacters(in: .whitespacesAndNewlines).isEmpty)
            Button(AureaText.t("common_cancel"), role: .cancel) { }
        }
        .sheet(isPresented: $communityOpen) { communitySheet }
        .fullScreenCover(isPresented: $fontsOpen) {
            FontBrowserView(onPick: { f in
                let path = (f.imported || f.path.hasPrefix(AureaPaths.documents.path)) ? f.path : ""
                look.font(family: f.family, weight: Int(f.weight), italic: f.italic, path: path)
                FontPrefs.shared.recordUse(f)
                fontsOpen = false; customized()
            }, onDismiss: { fontsOpen = false }).environmentObject(model)
        }
        .onChange(of: language) { CaptionLanguages.save($0) }
        .onChange(of: quality) { notice = nil; WhisperQuality.save($0) }
        .onDisappear { _ = model.engine.captionProgress(true); job?.cancel(); loading?.cancel(); persist(); model.captionOptions = options; CaptionLook.draft = optionsJSON }
        .onChange(of: srtPick) { picked in
            guard let url = picked else { return }
            srtPick = nil
            importSRT(.success(url))
        }
    }
    /// Os dois avisos do modelo num só lugar (o `body` já tem muitos modificadores para o compilador).
    private struct PanelEvents: ViewModifier {
        let id: Int64
        let revision: UInt32
        let onOpen: () -> Void
        let onRevision: () -> Void
        func body(content: Content) -> some View {
            content.task(id: id) { onOpen() }.onChange(of: revision) { _ in onRevision() }
        }
    }
    private func opened() {
        communityOpen = false; showTranscript = false; presetsOnBlocks = false; capTab = 0
        open(); loadTrackOptions()
    }
    private func revised() {
        captionCount = Int(model.engine.captionCount(id))
        // Desfazer, refazer ou outra tela mudou a faixa: o painel mostra o que o motor tem.
        guard am, !live.dragging, busy == nil, let track = captionTrack else { return }
        if model.engine.captionOptions(track.layer) != seenOptions { loadTrackOptions() }
    }
    private var communitySheet: some View {
        let project = model.projectGeneration
        let target = captionTrack?.layer
        return NavigationStack {
            HomeCommunityPresets(onUse: { bundle in
                guard model.projectGeneration == project, target == captionTrack?.layer, let target else { return }
                if model.engine.applyCaptionBundle(target, data: bundle) {
                    model.refreshModel(force: true); loadTrackOptions(); communityOpen = false
                } else { error = AureaText.t("app_caption_preset_incompatible"); communityOpen = false }
            })
            .toolbar { ToolbarItem(placement: .cancellationAction) {
                Button(AureaText.t("common_close")) { communityOpen = false }
            } }
        }
    }

    // MARK: fluxo novo (moldura e parâmetros do Alight Motion; peças em CaptionAmPanel.swift)

    private var amFrame: some View {
        let tabs: [PanelTab] = usable ? [
            PanelTab(id: "0", label: AureaText.t("fn_cap_tab_list"), glyph: CupertinoGlyph.CaptionsBubble, tag: "captions.tab.list"),
            PanelTab(id: "1", label: AureaText.t("tx_tab_style"), glyph: CupertinoGlyph.Paintbrush, tag: "captions.tab.style"),
            PanelTab(id: "2", label: AureaText.t("caption_star_setup"), glyph: CupertinoGlyph.Gear, tag: "captions.tab.setup"),
            PanelTab(id: "3", label: AureaText.t("home_presets_short"), glyph: CupertinoGlyph.Sparkles, tag: "captions.tab.presets"),
        ] : []
        return PanelFrame(rail: PanelRail(onBack: { model.panel = .none }, supportsAnimation: false), tabs: tabs, selectedTab: String(capTab),
                          onTab: { capTab = Int($0) ?? 0 }, scrollContent: false) { amContent }
            .amParams(true)
            .accessibilityIdentifier("captions.panel")
            // As linhas daqui não têm keyframe: o ◆ de outro painel não pode ficar aceso no trilho.
            .onAppear { Model3DKeyTarget.shared.clear() }
            .onDisappear { Model3DKeyTarget.shared.clear() }
    }
    private var amContent: AnyView {
        guard usable else { return AnyView(amPickLayer) }
        switch capTab {
        case 0: return AnyView(amList)
        case 1: return AnyView(CapPage("style") { amStatus; amStyle })
        case 2: return AnyView(CapPage("setup") { amStatus; AnyView(amSpeech); AnyView(amLayout) })
        default: return AnyView(CapPage("presets") { amStatus; AnyView(amTemplates); AnyView(amLibrary) })
        }
    }
    /// Andamento, erro e aviso (o mesmo em todas as abas).
    @ViewBuilder private var amStatus: some View {
        if let busy {
            AmNote(text: busy)
            AmNavRow(glyph: CupertinoGlyph.Xmark, label: AureaText.t("common_cancel"), tag: "captions.cancel", chevron: false) {
                _ = model.engine.captionProgress(true); job?.cancel()
            }
        }
        if let error { AmNote(text: error, color: AureaColors.danger) }
        if let notice { AmNote(text: notice, color: AureaColors.fxTipText) }
    }
    /// Nenhuma camada com fala escolhida: as faixas de legenda e os clipes, uma linha para cada.
    private var amPickLayer: some View {
        let tracks = Set(model.captionTracks.map(\.layer))
        let layers = model.editingLayers.filter { tracks.contains($0.id) } + model.editingLayers.filter { !tracks.contains($0.id) && ($0.kind == 1 || $0.kind == 3) }
        return CapPage("pick") {
            AmCard(AureaText.t("cap053_create_title"), id: "captions.pick") {
                AmNote(text: AureaText.t("sh_add_captions_need_speech"))
                ForEach(layers) { layer in
                    AmNavRow(glyph: tracks.contains(layer.id) ? CupertinoGlyph.CaptionsBubble : nil, label: layer.name, tag: "captions.pick.\(layer.id)") {
                        model.select(layerId: layer.id); model.panel = .captions
                    }
                }
            }
        }
    }
    private var amList: some View {
        VStack(spacing: 0) {
            if !words.isEmpty {
                FxSegmented(options: [AureaText.t("fn_cap_tab_list"), AureaText.t("fn_cap_tab_transcript")], selected: showTranscript ? 1 : 0,
                            identifier: "captions.list.mode") { showTranscript = $0 == 1 }
                    .padding(.horizontal, 6).padding(.top, FxParamMath.LIST_GAP)
            }
            CapPage(showTranscript && !words.isEmpty ? "transcript" : captionTrack != nil ? "list" : "prepare") {
                amStatus
                if captionTrack != nil || (showTranscript && !words.isEmpty) { captionsTab.padding(.vertical, 6) } else { amPrepare }
            }
        }
    }
    /// Sem legendas ainda: gerar pela fala ou trazer um arquivo.
    private var amPrepare: some View {
        AmCard(AureaText.t("cap053_create_title"), id: "captions.create") {
            AmNote(text: AureaText.t("cap053_no_captions"))
            AmNavRow(glyph: CupertinoGlyph.CaptionsBubble, label: AureaText.t("panel_gerar_legendas"), tag: "captions.generate", enabled: busy == nil, chevron: false) {
                if words.isEmpty { transcribe() } else { apply() }
            }
            AmNavRow(glyph: CupertinoGlyph.ArrowDownToLine, label: AureaText.t("cap053_import"), tag: "captions.import", enabled: busy == nil, action: pickSRT)
        }
    }
    @ViewBuilder private var amStyle: some View {
        let chosen = model.captionSelection
        let onChosen = styleOnChosen && !chosen.isEmpty && captionTrack != nil
        if captionTrack != nil && !chosen.isEmpty {
            CapScope(count: chosen.count, onBlocks: onChosen, tag: "captions.scope") { styleOnChosen = $0 }
                .background(AureaColors.fxListSurface, in: RoundedRectangle(cornerRadius: AmMetrics.radius))
                .padding(.top, FxParamMath.LIST_GAP)
        }
        if onChosen, let captionTrack {
            AnyView(CaptionBlockStyleView(track: captionTrack, selected: chosen))
        } else {
            AnyView(CaptionStyleAm(look: $look, style: $style, motion: $motion, highlight: $highlight, uppercase: $uppercase,
                                   preview: preview, enabled: busy == nil, live: live,
                                   track: CaptionStyleAm.Track(size: $size, posY: $posY, words: mode == 1 ? 1 : maxWords, onWords: setWordsPerBlock),
                                   openFonts: { fontsOpen = true }, commit: commitStyle))
            amSavePreset
        }
    }
    private func commitStyle(_ custom: Bool) {
        if custom { templateId = nil }
        live.send { pushLive() }
    }
    private var amSavePreset: some View {
        AmNavRow(glyph: CupertinoGlyph.Bookmark, label: AureaText.t("caption_star_save"), tag: "captions.savePreset", enabled: busy == nil && captionTrack != nil) {
            presetName = ""; savePresetOpen = true
        }
    }
    private var amSpeech: some View {
        let idle = busy == nil
        let qualities = WhisperQuality.allCases
        return AmCard(AureaText.t("cap053_transcribe_title"), id: "captions.speech") {
            CaptionSpeechLanguagePicker(language: language, enabled: idle) { language = $0 }.padding(.horizontal, AmMetrics.inset)
            AmChoiceRow(label: AureaText.t("cap_am_quality"), options: qualities.map(\.label), selected: quality.rawValue, tag: "captions.quality", enabled: idle) { i in
                if qualities[i].fits { quality = qualities[i] }
            }
            if !quality.fits { AmNote(text: AureaText.t("cap025_quality_unavailable"), color: AureaColors.danger) }
            else if !quality.downloaded { AmNote(text: AureaText.t("cap025_quality_needs_download", quality.megabytes), color: AureaColors.fxTipText) }
            AmToggleRow(label: AureaText.t("beta_translate_english"), on: translateEnglish, id: "captions.translate", enabled: idle) { translateEnglish = $0 }
            AmNavRow(glyph: CupertinoGlyph.CaptionsBubble, label: AureaText.t(words.isEmpty ? "panel_gerar_legendas" : "panel_transcrever_novo"),
                     tag: "captions.transcribe", enabled: idle, chevron: false, action: transcribe)
            AmNavRow(glyph: CupertinoGlyph.ArrowDownToLine, label: AureaText.t("cap053_import"), tag: "captions.import", enabled: idle, action: pickSRT)
        }
    }
    private var amLayout: some View {
        let idle = busy == nil
        return AmCard(AureaText.t("cap053_create_title"), id: "captions.layout") {
            if mode == 0 {
                AmChoiceRow(label: AureaText.t("pn_caption_lines"), options: ["1", "2"], selected: maxLines - 1, tag: "captions.lines") { maxLines = $0 + 1; commitStyle(false) }
                CapCount(label: AureaText.t("pn_caption_chars_per_line"), value: maxChars, range: 8...60, reset: 18, tag: "captions.chars",
                         gesture: "letras por linha", live: live) { maxChars = $0; commitStyle(false) }
            }
            CapRuler(label: AureaText.t("cap053_min_duration"), value: minDurationSec, range: 0.1...5, reset: 0.8, tag: "captions.minDuration",
                     gesture: "duração mínima da legenda", live: live, scale: 1, unit: "s", decimals: 1, step: 0.01) {
                minDurationSec = ($0 * 10).rounded() / 10; commitStyle(false)
            }
            CapCount(label: AureaText.t("cap_am_gap"), value: gapFrames, range: 0...30, reset: 0, tag: "captions.gap",
                     gesture: "intervalo entre legendas", live: live) { gapFrames = $0; commitStyle(false) }
            AmToggleRow(label: AureaText.t("cap053_break_sentence"), on: breakOnSentence, id: "captions.breakSentence") { breakOnSentence = $0; commitStyle(false) }
            AmToggleRow(label: AureaText.t("pn_caption_break_pauses"), on: breakOnPause, id: "captions.breakPause") { breakOnPause = $0; commitStyle(false) }
            AmToggleRow(label: AureaText.t("pn_caption_remove_fillers"), on: removeFillers, id: "captions.fillers") { removeFillers = $0; commitStyle(false) }
            // Linhas, duração e intervalo só valem ao criar ou refazer: o botão fica junto delas.
            AmNavRow(glyph: CupertinoGlyph.Arrow2Squarepath, label: AureaText.t(captionCount == 0 ? "pn_caption_create" : "pn_caption_redo"), tag: "captions.redo",
                     enabled: !words.isEmpty && idle, chevron: false, action: apply)
            if captionCount > 0 {
                AmNavRow(glyph: CupertinoGlyph.Trash, label: AureaText.t("pn_caption_remove_n", captionCount), tag: "captions.removeAll",
                         enabled: idle, danger: true, chevron: false, action: removeAll)
            }
        }
    }
    private func removeAll() {
        model.engine.removeCaptions(id); model.refreshModel(force: true)
        captionCount = Int(model.engine.captionCount(id)); model.captionSelection = []
    }
    private var amTemplates: some View {
        let chosen = model.captionSelection
        let onBlocks = presetsOnBlocks && !chosen.isEmpty && captionTrack != nil
        return AmCard(AureaText.t("cap046_templates"), id: "captions.templates") {
            if !chosen.isEmpty { CapScope(count: chosen.count, onBlocks: onBlocks, tag: "captions.templates.scope") { presetsOnBlocks = $0 } }
            CaptionTemplateGrid(selected: onBlocks ? nil : templateId, enabled: busy == nil) { pickTemplate($0, onBlocks: onBlocks) }
        }
    }
    private var amLibrary: some View {
        let ready = busy == nil && captionTrack != nil
        return AmCard(AureaText.t("edt_cp_title"), id: "captions.library") {
            amSavePreset
            if personalPresets.isEmpty { AmNote(text: AureaText.t("caption_star_empty_presets"), color: AureaColors.fxTipText) }
            ForEach(personalPresets) { preset in
                AmNavRow(label: preset.name, tag: "captions.mine." + preset.id, enabled: ready, chevron: false) { usePersonal(preset) }
            }
            AmNavRow(glyph: CupertinoGlyph.Sparkles, label: AureaText.t("home_community_title"), tag: "captions.community", enabled: ready) { communityOpen = true }
        }
        .task { personalPresets = await Task.detached(priority: .utility) { CaptionLocalPreset.list() }.value }
    }
    private func pickTemplate(_ template: String, onBlocks: Bool) {
        guard onBlocks, let track = captionTrack else { applyTemplate(template); return }
        let chosen = model.captionSelection
        let base = track.segments.first { chosen.contains($0.id) }?.look ?? model.engine.captionOptions(track.layer)
        let options = model.engine.captionOptions(base, withTemplate: template)
        error = captionEdit(model, layer: track.layer, op: "look", ids: Array(chosen), fields: ["options": options])
            ? nil : AureaText.t("ios_caption_edit_invalid")
    }
    private func usePersonal(_ preset: CaptionLocalPreset) {
        guard let track = captionTrack else { return }
        if model.engine.applyCaptionBundle(track.layer, data: preset.bundle) {
            error = nil; model.captionSelection = []
            model.refreshModel(force: true); loadTrackOptions()
        } else { error = AureaText.t("app_caption_preset_incompatible") }
    }

    // MARK: fluxo de antes

    private var classicFrame: some View {
        VStack(spacing: 0) {
            PanelHeader(title: AureaText.t("caption_star_title"), onBack: { model.panel = .none })
            if usable { captionTabs }
            ScrollView {
                LazyVStack(alignment: .leading, spacing: 0) {
                    if !usable {
                        Text(AureaText.t("sh_add_captions_need_speech")).font(.aurea(size: 13))
                        let tracks = Set(model.captionTracks.map(\.layer))
                        ForEach(model.editingLayers.filter { tracks.contains($0.id) || $0.kind == 1 || $0.kind == 3 }) { layer in
                            CaptionAction(label: layer.name) {
                                model.select(layerId: layer.id)
                                model.panel = .captions
                            }
                        }
                    } else { controls }
                    Spacer().frame(height: 24)
                }.padding(.horizontal, 18).padding(.vertical, 10)
            }
        }
    }
    private var captionTabs: some View {
        let tabs: [(Character, String, String)] = [
            (CupertinoGlyph.CaptionsBubble, "fn_cap_tab_list", "list"),
            (CupertinoGlyph.Paintbrush, "tx_tab_style", "style"),
            (CupertinoGlyph.Gear, "caption_star_setup", "setup"),
            (CupertinoGlyph.Sparkles, "home_presets_short", "presets"),
        ]
        return HStack(spacing: 4) {
            ForEach(tabs.indices, id: \.self) { index in
                let (glyph, key, identifier) = tabs[index]
                let selected = capTab == index
                let tint = selected ? AureaColors.accent : AureaColors.muted
                Button { capTab = index } label: {
                    VStack(spacing: 2) {
                        CupertinoGlyph.text(glyph, size: 17, color: tint).accessibilityHidden(true)
                        Text(AureaText.t(key)).font(.aurea(size: 11)).lineLimit(1).minimumScaleFactor(0.8).foregroundStyle(tint)
                    }
                    .frame(maxWidth: .infinity).frame(height: 48)
                    .background(selected ? AureaColors.accentDim : AureaColors.chip, in: RoundedRectangle(cornerRadius: 10))
                    .contentShape(Rectangle())
                }.buttonStyle(AureaPressStyle()).accessibilityAddTraits(selected ? .isSelected : [])
                .accessibilityIdentifier("captions.tab.\(identifier)")
            }
        }.padding(.horizontal, 12).padding(.vertical, 4)
    }

    private var controls: some View {
        return VStack(alignment: .leading, spacing: 0) {
            // Estado do trabalho (vale em qualquer aba).
            if let busy {
                note(busy, color: AureaColors.accent)
                CaptionAction(label: AureaText.t("common_cancel")) { _ = model.engine.captionProgress(true); job?.cancel() }
            }
            if let error { note(error, color: AureaColors.danger) }
            if let notice { note(notice, color: AureaColors.muted) }
            switch capTab {
            case 0: captionsTab
            case 1: styleTab
            case 2: createTab
            default: presetsTab
            }
        }
    }
    private var captionsTab: some View {
        VStack(alignment: .leading, spacing: 8) {
            if !words.isEmpty && !am {
                CaptionChips(options: [AureaText.t("fn_cap_tab_list"), AureaText.t("fn_cap_tab_transcript")],
                             selected: showTranscript ? 1 : 0) { showTranscript = $0 == 1 }
            }
            if showTranscript && !words.isEmpty {
                CaptionTranscriptView(words: words, fillers: fillers, struckOn: removeFillers, source: transcriptSource, busy: busy != nil,
                                      onSeek: seek(to:), onEdit: { edit($0, text: $1) }, onReplace: replaceInTranscript, onCreate: createFromWords)
            } else if let captionTrack {
                CaptionAction(label: AureaText.t("caption_star_to_layers"), primary: true, enabled: busy == nil) {
                    guard captionEdit(model, layer: captionTrack.layer, op: "to_layers", ids: []) else {
                        error = AureaText.t("caption_star_to_layers_failed")
                        return
                    }
                    model.captionSelection = []
                    model.select(layerId: captionTrack.layer, openOptions: false)
                    model.panel = .none
                }
                .accessibilityIdentifier("captions.convertToLayers")
                CaptionListView(track: captionTrack, onOwnStyle: { styleOnChosen = true; capTab = 1 })
            } else {
                note(AureaText.t("cap053_no_captions"), color: AureaColors.muted)
                CaptionAction(label: AureaText.t("panel_gerar_legendas"), primary: true, enabled: busy == nil) {
                    if words.isEmpty { transcribe() } else { apply() }
                }
                CaptionAction(label: AureaText.t("cap053_import"), enabled: busy == nil, action: pickSRT)
            }
        }
    }
    /// CRIAR: transcrever e a janela "Criar legendas" (valem ao criar ou refazer).
    private var createTab: some View {
        let idle = busy == nil
        return VStack(alignment: .leading, spacing: 0) {
            sectionTitle("cap053_transcribe_title")
            languageControls
            captionToggle("beta_translate_english", value: $translateEnglish).disabled(!idle)
            HStack(spacing: 8) {
                CaptionAction(label: AureaText.t(words.isEmpty ? "panel_gerar_legendas" : "panel_transcrever_novo"), primary: words.isEmpty, enabled: idle, action: transcribe)
                CaptionAction(label: AureaText.t("cap053_import"), enabled: idle, action: pickSRT)
            }.padding(.vertical, 8)
            label("cap041_offline_model")
            qualityControls
            sectionTitle("cap053_create_title")
            if mode == 0 { groupingControls }
            label("cap053_min_duration")
            let mins: [Float] = [0.5, 0.8, 1.2, 2]
            CaptionChips(options: mins.map { AureaText.t("cap053_seconds", numeroPtBr($0, casas: 1)) },
                         selected: mins.firstIndex { abs($0 - minDurationSec) < 0.01 } ?? -1) { minDurationSec = mins[$0] }
            label("cap053_gap")
            let gaps = [0, 2, 4, 8]
            CaptionChips(options: gaps.map(String.init), selected: gaps.firstIndex(of: gapFrames) ?? -1) { gapFrames = gaps[$0] }
            captionToggle("cap053_break_sentence", value: $breakOnSentence)
            captionToggle("pn_caption_break_pauses", value: $breakOnPause)
            captionToggle("pn_caption_remove_fillers", value: $removeFillers)
            note(AureaText.t("cap053_create_note"), color: AureaColors.muted)
            HStack(spacing: 8) {
                if captionCount == 0 {
                    CaptionAction(label: AureaText.t("pn_caption_create"), primary: true, enabled: !words.isEmpty && idle, action: apply)
                } else {
                    CaptionAction(label: AureaText.t("pn_caption_redo"), primary: true, enabled: !words.isEmpty && idle, action: apply)
                    CaptionAction(label: AureaText.t("pn_caption_remove_n", captionCount), enabled: idle) {
                        model.engine.removeCaptions(id); model.refreshModel(force: true)
                        captionCount = Int(model.engine.captionCount(id)); model.captionSelection = []
                    }
                }
            }.padding(.vertical, 8)
        }
    }
    private var styleTab: some View {
        let chosen = model.captionSelection
        let onChosen = styleOnChosen && !chosen.isEmpty && captionTrack != nil
        let idle = busy == nil
        return VStack(alignment: .leading, spacing: 0) {
            if captionTrack != nil && !chosen.isEmpty {
                label("cap053_apply_to")
                CaptionChips(options: [AureaText.t("cap053_scope_track"), AureaText.t("cap053_scope_selected", chosen.count)],
                             selected: onChosen ? 1 : 0) { styleOnChosen = $0 == 1 }
            }
            if onChosen, let captionTrack {
                CaptionBlockStyleView(track: captionTrack, selected: chosen)
            } else {
                label("pn_caption_words_per_caption")
                CaptionChips(options: (1...8).map(String.init), selected: mode == 1 ? 0 : maxWords - 1,
                             enabled: { _ in idle }) { setWordsPerBlock($0 + 1) }
                savePresetButton
                label("caption_star_motion")
                CaptionChips(options: ["caption_star_cut", "pn_caption_style_highlight", "edt_tp_pop"].map { AureaText.t($0) },
                             selected: style == 5 ? 2 : highlight ? 1 : 0, enabled: { _ in idle }) { index in
                    style = [0, 2, 5][index]; motion = 0; highlight = index != 0; customized()
                }
                CaptionAction(label: AureaText.t("caption_star_impact"), enabled: idle) { applyTemplate("comic") }
                captionToggle("pn_caption_highlight_word", value: instant($highlight))
                captionToggle("pn_caption_uppercase", value: instant($uppercase))
                CaptionCustomizeView(look: $look, highlight: highlight, preview: preview, openFonts: { fontsOpen = true }, onChange: customized, startOpen: true)
                sectionTitle("cap053_text_box")
                CaptionTextBoxView(look: $look, onChange: customized)
                sectionTitle("cap053_position")
                label("pn_caption_screen_height")
                CaptionChips(options: ["pn_caption_pos_top", "pn_caption_pos_middle", "pn_caption_pos_bottom"].map { AureaText.t($0) },
                    selected: [Float(0.2), 0.5, 0.78].firstIndex(where: { abs($0 - posY) < 0.01 }) ?? -1) { posY = [0.2, 0.5, 0.78][$0]; pushLive() }
                label("panel_tamanho")
                CaptionChips(options: ["pn_size_small_short", "pn_size_medium_short", "pn_size_large_short"].map { AureaText.t($0) },
                    selected: [Float(0.045), 0.065, 0.09].firstIndex(where: { abs($0 - size) < 0.001 }) ?? -1) { size = [0.045, 0.065, 0.09][$0]; pushLive() }
            }
        }
    }

    private var presetsTab: some View {
        let chosen = model.captionSelection
        let onBlocks = presetsOnBlocks && !chosen.isEmpty && captionTrack != nil
        return VStack(alignment: .leading, spacing: 8) {
            label("cap046_templates")
            if !chosen.isEmpty {
                CaptionChips(options: [AureaText.t("cap053_scope_track"), AureaText.t("cap053_scope_selected", chosen.count)],
                             selected: onBlocks ? 1 : 0) { presetsOnBlocks = $0 == 1 }
            }
            CaptionTemplateRow(selected: onBlocks ? nil : templateId, enabled: busy == nil) { template in
                if onBlocks, let track = captionTrack {
                    let base = track.segments.first { chosen.contains($0.id) }?.look ?? model.engine.captionOptions(track.layer)
                    let options = model.engine.captionOptions(base, withTemplate: template)
                    error = captionEdit(model, layer: track.layer, op: "look", ids: Array(chosen), fields: ["options": options])
                        ? nil : AureaText.t("ios_caption_edit_invalid")
                } else { applyTemplate(template) }
            }
            sectionTitle("edt_cp_tab_mine")
            savePresetButton
            if personalPresets.isEmpty {
                note(AureaText.t("caption_star_empty_presets"), color: AureaColors.muted)
            }
            ForEach(personalPresets) { preset in
                CaptionAction(label: preset.name, enabled: busy == nil && captionTrack != nil) {
                    guard let track = captionTrack else { return }
                    if model.engine.applyCaptionBundle(track.layer, data: preset.bundle) {
                        error = nil; model.captionSelection = []
                        model.refreshModel(force: true); loadTrackOptions()
                    } else { error = AureaText.t("app_caption_preset_incompatible") }
                }
            }
            CaptionAction(label: AureaText.t("home_community_title"), enabled: busy == nil && captionTrack != nil) {
                communityOpen = true
            }
        }.task {
            personalPresets = await Task.detached(priority: .utility) { CaptionLocalPreset.list() }.value
        }
    }

    private var savePresetButton: some View {
        CaptionAction(label: AureaText.t("caption_star_save"), enabled: busy == nil && captionTrack != nil) {
            presetName = ""; savePresetOpen = true
        }
    }

    private func savePreset() {
        guard let track = captionTrack else { return }
        let name = String(presetName.trimmingCharacters(in: .whitespacesAndNewlines).prefix(80))
        guard !name.isEmpty else { return }
        let project = model.projectGeneration
        let bundle = model.engine.saveCaptionBundle(track.layer, name: name)
        Task {
            do {
                let presets = try await Task.detached(priority: .utility) {
                    try CaptionLocalPreset.save(bundle)
                    return CaptionLocalPreset.list()
                }.value
                guard model.projectGeneration == project else { return }
                error = nil; personalPresets = presets; capTab = 3
            } catch {
                guard model.projectGeneration == project else { return }
                self.error = AureaText.t("caption_star_save_failed")
            }
        }
    }

    private func setWordsPerBlock(_ count: Int) {
        guard busy == nil else { return }
        if let track = captionTrack {
            guard captionEdit(model, layer: track.layer, op: "layout", ids: [], fields: ["words": count]) else {
                error = AureaText.t("caption_star_reflow_failed")
                return
            }
            model.captionSelection = []
            loadTrackOptions()
        } else {
            mode = count == 1 ? 1 : 0
            maxWords = count
        }
        error = nil
    }
    private func sectionTitle(_ key: String) -> some View {
        Text(AureaText.t(key)).font(.aurea(size: 15, weight: .bold)).foregroundStyle(AureaColors.text).padding(.top, 10).accessibilityAddTraits(.isHeader)
    }
    /// O motor resolve o tempo da mídia com velocidade, reverso e remapeamento.
    private func seek(to word: CaptionWord) {
        let frame = model.engine.captionWordFrame(id, seconds: word.start)
        if frame >= 0 { model.seek(toFrame: frame) }
    }
    /// Buscar e substituir na transcrição (o tempo das palavras fica).
    private func replaceInTranscript(_ find: String, _ with: String, _ exact: Bool) -> Int {
        let (next, n) = CaptionWorkspace.replaceWords(words, find: find, replacement: with, matchCase: exact)
        guard n > 0 else { return 0 }
        setWords(next, from: transcriptSource); persist()
        return n
    }
    /// Legendas só do trecho: com a faixa pronta, o motor refaz os blocos que ele cobre; sem faixa, ela nasce com o trecho.
    private func createFromWords(_ range: ClosedRange<Int>) {
        guard busy == nil, !words.isEmpty else { return }
        let r = max(0, range.lowerBound)...min(words.count - 1, range.upperBound)
        let part = Array(words[r]).filter { !(removeFillers && fillers.contains($0.id)) }
        guard !part.isEmpty else { return }
        guard let track = captionTrack else { apply(only: part); return }
        let list: [[String: Any]] = part.map { ["text": $0.word, "start": $0.start, "end": $0.end] }
        error = captionEdit(model, layer: track.layer, op: "from_words", ids: [], fields: ["words": list]) ? nil : AureaText.t("cap053_selection_failed")
    }
    private func pickSRT() {
        DocumentImportPicker.present(types: [UTType(filenameExtension: "srt") ?? .plainText, UTType(filenameExtension: "vtt") ?? .plainText, .plainText, .data]) { urls in srtPick = urls?.first }
    }
    /// 0.4.1: idioma da fala num chip só; tocar abre a lista.
    private var languageControls: some View {
        CaptionSpeechLanguagePicker(language: language, enabled: busy == nil) { language = $0 }
            .padding(.top, 6)
    }
    /// O modelo do aparelho (usado sem internet ou sem conta): qualidade e download.
    /// Qualidade que não cabe na memória livre aparece desligada, com o motivo para o VoiceOver.
    private var qualityControls: some View {
        let qualities = WhisperQuality.allCases
        let fits = qualities.map(\.fits)
        let unavailable = AureaText.t("cap025_quality_unavailable")
        let explained: [String] = qualities.map { q in
            let reason = fits[q.rawValue] ? "" : " " + unavailable
            return q.label + ". " + q.hint + reason
        }
        let idle = busy == nil
        return VStack(alignment: .leading, spacing: 0) {
            label("cap025_quality")
            CaptionChips(options: qualities.map(\.label), selected: quality.rawValue, descriptions: explained,
                         enabled: { idle && fits[$0] }) { quality = qualities[$0] }
            note(quality.hint, color: AureaColors.muted)
            if !fits[quality.rawValue] { note(unavailable, color: AureaColors.danger) }
            else if quality.downloaded { note(AureaText.t("cap025_quality_ready"), color: AureaColors.muted) }
            else { note(AureaText.t("cap025_quality_needs_download", quality.megabytes), color: AureaColors.muted) }
        }
    }
    private var groupingControls: some View {
        VStack(alignment: .leading, spacing: 0) {
            label("pn_caption_lines")
            CaptionChips(options: ["1", "2"], selected: maxLines - 1) { maxLines = $0 + 1 }
            label("pn_caption_chars_per_line")
            CaptionChips(options: ["12", "18", "24", "32", "42"], selected: [12, 18, 24, 32, 42].firstIndex(of: maxChars) ?? -1) { maxChars = [12, 18, 24, 32, 42][$0] }
        }
    }
    private func label(_ key: String) -> some View {
        Text(AureaText.t(key)).font(.aurea(size: 13, weight: .bold)).foregroundStyle(AureaColors.muted).padding(.top, 8)
    }
    private func note(_ text: String, color: Color) -> some View {
        Text(text).font(.aurea(size: 13)).foregroundStyle(color).padding(.vertical, 6)
    }
    private func captionToggle(_ key: String, value: Binding<Bool>) -> some View {
        HStack {
            Text(AureaText.t(key)).font(.aurea(size: 13)).frame(maxWidth: .infinity, alignment: .leading)
            AureaToggle(checked: value.wrappedValue, onCheckedChange: { value.wrappedValue = $0 })
        }.frame(height: 44)
    }
    private func open() {
        jobRevision = UUID()
        loading?.cancel(); job?.cancel(); busy = nil; error = nil; editing = nil
        let source = path, sourceId = id, project = model.projectGeneration
        sourcePath = source; words = []; fillers = []; transcriptSource = nil; wordRevision = UUID()
        hasKey = !CaptionKeychain.read().isEmpty; captionCount = Int(model.engine.captionCount(sourceId))
        guard !source.isEmpty else { return }
        loading = Task {
            let cached = await Task.detached(priority: .userInitiated) { CaptionTranscriber.load(source) }.value
            guard !Task.isCancelled, model.projectGeneration == project, id == sourceId, words.isEmpty else { return }
            setWords(cached, from: cached.isEmpty ? nil : AureaText.t("i18n_caption_source_cache"))
        }
    }
    private func setWords(_ value: [CaptionWord], from source: String?) {
        words = value; transcriptSource = source; editing = nil; fillers = []
        let revision = UUID(); wordRevision = revision
        let engine = model.engine
        Task {
            let marked = await Task.detached(priority: .userInitiated) {
                Set(value.filter { engine.isFillerWord($0.word) }.map(\.id))
            }.value
            if wordRevision == revision {
                let current = Dictionary(uniqueKeysWithValues: words.map { ($0.id, $0.word) })
                let unchanged = Set(value.filter { marked.contains($0.id) && current[$0.id] == $0.word }.map(\.id))
                let edited = Set(value.filter { current[$0.id] != $0.word }.map(\.id))
                fillers = unchanged.union(fillers.intersection(edited))
            }
        }
    }
    private func persist() {
        let source = sourcePath, snapshot = words
        guard !source.isEmpty else { return }
        Task.detached(priority: .utility) { CaptionTranscriber.save(snapshot, path: source) }
    }
    private func edit(_ wordId: UUID, text: String) {
        guard let index = words.firstIndex(where: { $0.id == wordId }) else { return }
        let text = text.trimmingCharacters(in: .whitespacesAndNewlines)
        if text.isEmpty { words.remove(at: index) }
        else { words[index].word = text }
        fillers.remove(wordId)
        if !text.isEmpty && model.engine.isFillerWord(text) { fillers.insert(wordId) }
        editing = nil; persist()
    }
    private func importSRT(_ result: Result<URL, Error>) {
        guard busy == nil else { return }
        let sourceId = id, engine = model.engine, project = model.projectGeneration
        job?.cancel()
        let revision = UUID(); jobRevision = revision
        job = Task {
            do {
                let url = try result.get()
                let parsed = try await Task.detached(priority: .userInitiated) {
                    let access = url.startAccessingSecurityScopedResource()
                    defer { if access { url.stopAccessingSecurityScopedResource() } }
                    let file = try FileHandle(forReadingFrom: url)
                    defer { try? file.close() }
                    var bytes = Data()
                    while let chunk = try file.read(upToCount: 65_536), !chunk.isEmpty {
                        guard bytes.count + chunk.count <= 4 * 1024 * 1024 else { throw CocoaError(.fileReadTooLarge) }
                        bytes.append(chunk)
                    }
                    guard let text = String(data: bytes, encoding: .utf8) else { throw CocoaError(.fileReadInapplicableStringEncoding) }
                    return engine.parseSRT(text).compactMap(CaptionWord.init)
                }.value
                guard !Task.isCancelled, jobRevision == revision, model.projectGeneration == project, id == sourceId else { return }
                if parsed.isEmpty { error = AureaText.t("ios_srt_unreadable"); return }
                error = nil; setWords(parsed, from: "SRT"); persist()
            } catch { if !Task.isCancelled && jobRevision == revision { self.error = error.localizedDescription } }
        }
    }
    /// 0.4.1: primeiro a NUVEM (Whisper large-v3-turbo, CloudCaptions) quando há conta;
    /// qualquer falha (sem rede, limite, servidor) cai no Whisper local sem perguntar.
    /// A tradução para o inglês continua só no local.
    private func transcribe() {
        guard busy == nil else { return }
        guard !path.isEmpty else { error = AureaText.t("ios_no_audio_media"); return }
        notice = nil
        guard !translateEnglish, CloudCaptions.available else { transcribeOnDevice(); return }
        let sourceId = id, engine = model.engine, selectedLanguage = language, project = model.projectGeneration
        busy = AureaText.t("cap041_cloud_progress", 0); error = nil
        let revision = UUID(); jobRevision = revision
        job = Task {
            do {
                let result: [CaptionWord]
                do {
                    let operation = model.beginProjectOperation()
                    defer { model.endProjectOperation(operation) }
                    result = try await CloudCaptions.transcribe(engine: engine, layer: sourceId, language: selectedLanguage) { percent in
                        Task { @MainActor in
                            if jobRevision == revision && busy != nil { busy = AureaText.t("cap041_cloud_progress", percent) }
                        }
                    }
                }
                try Task.checkCancellation()
                guard jobRevision == revision else { return }
                guard model.projectGeneration == project, id == sourceId else { busy = nil; return }
                busy = nil
                if result.isEmpty { error = AureaText.t("app_caption_no_speech"); return }
                setWords(result, from: AureaText.t("cap041_cloud_source")); persist(); apply()
            } catch {
                guard jobRevision == revision else { return }
                busy = nil
                guard !Task.isCancelled, model.projectGeneration == project, id == sourceId else { return }
                notice = AureaText.t("cap041_cloud_fallback")
                transcribeOnDevice()
            }
        }
    }
    /// Whisper local (o modelo baixado no aparelho): nenhum áudio vai para a rede.
    private func transcribeOnDevice() {
        guard busy == nil else { return }
        let sourceId = id, engine = model.engine, selectedLanguage = language, translate = translateEnglish, project = model.projectGeneration
        guard !path.isEmpty else { error = AureaText.t("ios_no_audio_media"); return }
        // A memória livre muda: a qualidade pedida cai para a melhor que cabe agora.
        let chosen = quality.usable()
        if chosen != quality { notice = AureaText.t("cap025_quality_fallback", chosen.label) }
        busy = AureaText.t("ios_whisper_preparing"); error = nil
        let revision = UUID(); jobRevision = revision
        job = Task {
            do {
                let preparation = Task.detached(priority: .utility) {
                    try await CaptionTranscriber.prepareModel(chosen) { percent in
                        Task { @MainActor in
                            if jobRevision == revision && !Task.isCancelled { busy = AureaText.t("app_whisper_downloading", chosen.model, percent) }
                        }
                    }
                }
                let modelFile = try await withTaskCancellationHandler {
                    try await preparation.value
                } onCancel: { preparation.cancel() }
                try Task.checkCancellation()
                guard jobRevision == revision, model.projectGeneration == project else { return }
                let operation = model.beginProjectOperation()
                defer { model.endProjectOperation(operation) }
                busy = AureaText.t("ios_transcribing_on_device")
                let ticker = Task { @MainActor in
                    while !Task.isCancelled && jobRevision == revision {
                        try? await Task.sleep(nanoseconds: 400_000_000)
                        if !Task.isCancelled && jobRevision == revision { busy = AureaText.t("app_caption_whisper_progress", Int(engine.captionProgress(false))) }
                    }
                }
                defer { ticker.cancel() }
                let result = try await withTaskCancellationHandler {
                    try await Task.detached(priority: .utility) {
                        try engine.transcribeLocal(sourceId, model: modelFile.path, language: selectedLanguage, translateEnglish: translate).compactMap(CaptionWord.init)
                    }.value
                } onCancel: { _ = engine.captionProgress(true) }
                try Task.checkCancellation()
                guard jobRevision == revision else { return }
                guard model.projectGeneration == project, id == sourceId else { busy = nil; return }
                setWords(result, from: AureaText.t("i18n_caption_source_whisper")); busy = nil; persist(); apply()
            } catch {
                if jobRevision == revision {
                    if !Task.isCancelled { self.error = error.localizedDescription }
                    busy = nil
                }
            }
        }
    }
    private func apply() { apply(only: nil) }
    /// Cria (ou refaz) a faixa; `only` = só um trecho da transcrição (a faixa nasce com ele).
    private func apply(only: [CaptionWord]?) {
        let source = only ?? words
        guard busy == nil, !source.isEmpty else { return }
        guard source.allSatisfy({ $0.start.isFinite && $0.end.isFinite && $0.start >= 0 && $0.end > $0.start && !$0.word.isEmpty }) else {
            error = AureaText.t("ios_check_word_times"); return
        }
        persist(); model.captionOptions = options; busy = AureaText.t("ios_creating_captions"); error = nil; model.captionSelection = []
        let sourceId = id, engine = model.engine, snapshot = source.map(\.native), settings = optionsJSON, project = model.projectGeneration
        let operation = model.beginProjectOperation()
        let revision = UUID(); jobRevision = revision
        job = Task {
            defer {
                model.endProjectOperation(operation)
                if jobRevision == revision { busy = nil }
            }
            let result = await Task.detached(priority: .userInitiated) {
                engine.createCaptions(sourceId, words: snapshot, optionsJSON: settings)
            }.value
            guard !Task.isCancelled, jobRevision == revision, model.projectGeneration == project else { return }
            model.refreshModel(force: true)
            guard id == sourceId else { busy = nil; return }
            busy = nil; error = result.isEmpty ? nil : AureaEngineText.sentence(result); captionCount = Int(engine.captionCount(sourceId))
        }
    }
    private var options: [String: NSNumber] {
        var result = model.captionOptions
        result.merge(["mode": NSNumber(value: mode), "style": NSNumber(value: style), "motion": NSNumber(value: motion), "maxWords": NSNumber(value: maxWords),
            "maxChars": NSNumber(value: maxChars), "maxLines": NSNumber(value: maxLines), "highlight": NSNumber(value: highlight),
            "uppercase": NSNumber(value: uppercase), "breakOnPause": NSNumber(value: breakOnPause), "removeFillers": NSNumber(value: removeFillers),
            "posY": NSNumber(value: posY), "sizeFrac": NSNumber(value: size)]) { _, fresh in fresh }
        return result
    }
    private func loadOptions() {
        let v = model.captionOptions
        mode = (v["mode"]?.intValue ?? 0).clamped(to: 0...1); style = (v["style"]?.intValue ?? 2).clamped(to: 0...7)
        motion = v["motion"]?.intValue ?? 0
        maxWords = (v["maxWords"]?.intValue ?? 4).clamped(to: 1...12); maxChars = (v["maxChars"]?.intValue ?? 18).clamped(to: 6...60); maxLines = (v["maxLines"]?.intValue ?? 2).clamped(to: 1...4)
        highlight = v["highlight"]?.boolValue ?? true; uppercase = v["uppercase"]?.boolValue ?? false
        breakOnPause = v["breakOnPause"]?.boolValue ?? true; removeFillers = v["removeFillers"]?.boolValue ?? true
        posY = (v["posY"]?.floatValue ?? 0.78).clamped(to: 0.1...0.9); size = (v["sizeFrac"]?.floatValue ?? 0.065).clamped(to: 0.02...0.25)
        if let draft = CaptionLook.draft { load(json: draft) }
    }

    // MARK: 0.4.6 — aparência própria e modelos (o motor resolve as regras)

    /// O bloco "caption" do preset (presets::caption_options_json): a forma que o motor lê.
    private var optionsJSON: String {
        var dict: [String: Any] = ["mode": mode, "style": style, "motion": motion, "maxWords": maxWords, "maxChars": maxChars, "maxLines": maxLines,
            "highlight": highlight, "uppercase": uppercase, "breakOnPause": breakOnPause, "removeFillers": removeFillers,
            "pauseSec": Double(model.captionOptions["pauseSec"]?.floatValue ?? 0.6), "posY": Double(posY), "sizeFrac": Double(size),
            "minDurationSec": Double(minDurationSec), "gapFrames": gapFrames, "breakOnSentence": breakOnSentence]
        dict.merge(look.dictionary) { _, fresh in fresh }
        guard let data = try? JSONSerialization.data(withJSONObject: dict), let text = String(data: data, encoding: .utf8) else { return "{}" }
        return text
    }
    private func load(json: String) {
        guard let data = json.data(using: .utf8), let v = (try? JSONSerialization.jsonObject(with: data)) as? [String: Any] else { return }
        func int(_ k: String, _ d: Int) -> Int { (v[k] as? NSNumber)?.intValue ?? d }
        func bool(_ k: String, _ d: Bool) -> Bool { (v[k] as? NSNumber)?.boolValue ?? d }
        mode = int("mode", mode).clamped(to: 0...1); style = int("style", style).clamped(to: 0...7)
        motion = int("motion", 0)
        maxWords = int("maxWords", maxWords).clamped(to: 1...12); maxChars = int("maxChars", maxChars).clamped(to: 6...60)
        maxLines = int("maxLines", maxLines).clamped(to: 1...4)
        highlight = bool("highlight", highlight); uppercase = bool("uppercase", uppercase); breakOnPause = bool("breakOnPause", breakOnPause)
        posY = ((v["posY"] as? NSNumber)?.floatValue ?? posY).clamped(to: 0.1...0.9)
        size = ((v["sizeFrac"] as? NSNumber)?.floatValue ?? size).clamped(to: 0.02...0.25)
        minDurationSec = ((v["minDurationSec"] as? NSNumber)?.floatValue ?? minDurationSec).clamped(to: 0.1...10)
        gapFrames = int("gapFrames", gapFrames).clamped(to: 0...600)
        breakOnSentence = bool("breakOnSentence", breakOnSentence)
        look = CaptionLook(dictionary: v, fallback: look)
    }
    /// Amostra da aparência atual (estilo + personalização).
    private var preview: CaptionPreview? { CaptionPreview(json: model.engine.captionPreview(optionsJSON)) }
    /// Com a faixa pronta, estilo, aparência, tamanho e altura mudam na hora (um passo de desfazer).
    private func pushLive() {
        guard let track = captionTrack else { return }
        if model.engine.setCaptionOptions(track.layer, json: optionsJSON) {
            if am { seenOptions = model.engine.captionOptions(track.layer); error = nil }
            model.refreshModel(force: true)
        }
    }
    private func instant(_ value: Binding<Bool>) -> Binding<Bool> {
        Binding(get: { value.wrappedValue }, set: { value.wrappedValue = $0; pushLive() })
    }
    private func customized() { templateId = nil; pushLive() }
    private func applyTemplate(_ templateId: String) {
        let json = model.engine.captionOptions(optionsJSON, withTemplate: templateId)
        guard !json.isEmpty else { return }
        load(json: json); self.templateId = templateId; pushLive()
    }
    /// As opções guardadas na faixa (o painel mostra o que está na tela).
    private func loadTrackOptions() {
        guard let track = captionTrack else { return }
        let json = model.engine.captionOptions(track.layer)
        guard !json.isEmpty else { return }
        seenOptions = json
        let before = optionsJSON
        let keep = removeFillers
        load(json: json); removeFillers = keep
        if optionsJSON != before { templateId = nil }
    }
}

private struct CaptionLocalPreset: Identifiable, Sendable {
    let id: String
    let name: String
    let bundle: String

    private static var directory: URL {
        AureaPaths.documents.appendingPathComponent("caption-presets/mine", isDirectory: true)
    }

    static func save(_ bundle: String) throws {
        let data = Data(bundle.utf8)
        guard data.count <= 128 * 1024,
              var options = try JSONSerialization.jsonObject(with: data) as? [String: Any],
              options["schema"] as? Int == 1 else { throw CocoaError(.fileWriteInapplicableStringEncoding) }
        options["reflowWords"] = true
        let saved = try JSONSerialization.data(withJSONObject: options)
        guard saved.count <= 128 * 1024 else { throw CocoaError(.fileWriteOutOfSpace) }
        try FileManager.default.createDirectory(at: directory, withIntermediateDirectories: true)
        try saved.write(to: directory.appendingPathComponent(UUID().uuidString + ".json"), options: .atomic)
    }

    static func list() -> [Self] {
        let urls = (try? FileManager.default.contentsOfDirectory(at: directory, includingPropertiesForKeys: [.fileSizeKey])) ?? []
        return urls.filter { $0.pathExtension == "json" }.compactMap { url in
            guard let size = try? url.resourceValues(forKeys: [.fileSizeKey]).fileSize, size <= 128 * 1024,
                  let data = try? Data(contentsOf: url), let options = (try? JSONSerialization.jsonObject(with: data)) as? [String: Any],
                  let name = options["name"] as? String else { return nil }
            return Self(id: url.lastPathComponent, name: name, bundle: String(decoding: data, as: UTF8.self))
        }.sorted { $0.name.localizedStandardCompare($1.name) == .orderedAscending }
    }
}

/// 0.4.6: aparência própria da legenda (espelha text::CaptionOptions; bits iguais a kCaptionLook*).
struct CaptionLook: Equatable {
    static let font = 1, fill = 2, stroke = 4, box = 8, shadow = 16
    /// 0.5.3: alinhamento e entrelinha (text::kCaptionLookLayout).
    static let layout = 32
    var align = 1
    var lineSpacing: Float = 1.15
    var boxPadding: Float = 0.3
    var boxRadius: Float = 0.25
    var shadowColor: [Float] = [0, 0, 0, 0.6]
    var shadowBlur: Float = 0.12
    /// Última aparência usada (o painel volta com ela).
    @MainActor static var draft: String?
    var bits = 0
    var fontFamily = "", fontWeight = 700, fontItalic = false, fontPath = ""
    var fillColor: [Float] = [1, 1, 1, 1]
    var strokeColor: [Float] = [0, 0, 0, 1]
    var strokeFrac: Float = 0.08
    var boxOn = false
    var boxColor: [Float] = [0, 0, 0, 0.7]
    var shadowOn = false
    var highlightColor: [Float] = [1, 0.83, 0, 1]
    func has(_ bit: Int) -> Bool { bits & bit != 0 }
    mutating func set(_ bit: Int, _ on: Bool) { bits = on ? bits | bit : bits & ~bit }
    mutating func font(family: String, weight: Int, italic: Bool, path: String) {
        set(Self.font, true); fontFamily = family; fontWeight = weight; fontItalic = italic; fontPath = path
    }
    var dictionary: [String: Any] {
        func c(_ v: [Float]) -> [Double] { (0..<4).map { Double(v.indices.contains($0) ? v[$0] : 1).clamped(to: 0...1) } }
        return ["look": bits, "fontFamily": fontFamily, "fontWeight": fontWeight, "fontItalic": fontItalic, "fontPath": fontPath,
                "fill": c(fillColor), "stroke": c(strokeColor), "strokeFrac": Double(strokeFrac), "box": boxOn, "boxColor": c(boxColor),
                "shadow": shadowOn, "highlightColor": c(highlightColor),
                "align": align, "lineSpacing": Double(lineSpacing), "boxPadding": Double(boxPadding), "boxRadius": Double(boxRadius),
                "shadowColor": c(shadowColor), "shadowBlur": Double(shadowBlur)]
    }
    init() {}
    init(dictionary v: [String: Any], fallback: CaptionLook) {
        self = fallback
        func color(_ k: String, _ d: [Float]) -> [Float] {
            guard let a = v[k] as? [NSNumber], a.count >= 4 else { return d }
            return a.prefix(4).map(\.floatValue)
        }
        bits = (v["look"] as? NSNumber)?.intValue ?? bits
        fontFamily = v["fontFamily"] as? String ?? fontFamily
        fontWeight = (v["fontWeight"] as? NSNumber)?.intValue ?? fontWeight
        fontItalic = (v["fontItalic"] as? NSNumber)?.boolValue ?? fontItalic
        fontPath = v["fontPath"] as? String ?? fontPath
        fillColor = color("fill", fillColor); strokeColor = color("stroke", strokeColor)
        strokeFrac = (v["strokeFrac"] as? NSNumber)?.floatValue ?? strokeFrac
        boxOn = (v["box"] as? NSNumber)?.boolValue ?? boxOn; boxColor = color("boxColor", boxColor)
        shadowOn = (v["shadow"] as? NSNumber)?.boolValue ?? shadowOn
        highlightColor = color("highlightColor", highlightColor)
        align = ((v["align"] as? NSNumber)?.intValue ?? align).clamped(to: 0...2)
        lineSpacing = (v["lineSpacing"] as? NSNumber)?.floatValue ?? lineSpacing
        boxPadding = (v["boxPadding"] as? NSNumber)?.floatValue ?? boxPadding
        boxRadius = (v["boxRadius"] as? NSNumber)?.floatValue ?? boxRadius
        shadowColor = color("shadowColor", shadowColor)
        shadowBlur = (v["shadowBlur"] as? NSNumber)?.floatValue ?? shadowBlur
    }
}

/// Aparência resolvida pelo motor (presets::caption_preview_json), para desenhar a amostra.
struct CaptionPreview: Equatable {
    var fontFamily = ""
    var weight = 700, italic = false, fill: [Float] = [1, 1, 1, 1], stroke: [Float] = [0, 0, 0, 1], strokeFrac: Float = 0
    var box = false, boxColor: [Float] = [0, 0, 0, 0.7], shadow = false, shadowColor: [Float] = [0, 0, 0, 0.6], glow = false
    var highlight = false, highlightColor: [Float] = [1, 1, 1, 1], uppercase = false
    init?(json: String) {
        guard let data = json.data(using: .utf8), let v = (try? JSONSerialization.jsonObject(with: data)) as? [String: Any] else { return nil }
        self.init(dictionary: v)
    }
    init(dictionary v: [String: Any]) {
        func c(_ k: String, _ d: [Float]) -> [Float] { (v[k] as? [NSNumber]).map { $0.prefix(4).map(\.floatValue) } ?? d }
        fontFamily = v["fontFamily"] as? String ?? ""
        weight = (v["weight"] as? NSNumber)?.intValue ?? 700; italic = (v["italic"] as? NSNumber)?.boolValue ?? false
        fill = c("fill", fill); stroke = c("stroke", stroke); strokeFrac = (v["strokeFrac"] as? NSNumber)?.floatValue ?? 0
        box = (v["box"] as? NSNumber)?.boolValue ?? false; boxColor = c("boxColor", boxColor)
        shadow = (v["shadow"] as? NSNumber)?.boolValue ?? false; shadowColor = c("shadowColor", shadowColor)
        glow = (v["glow"] as? NSNumber)?.boolValue ?? false
        highlight = (v["highlight"] as? NSNumber)?.boolValue ?? false; highlightColor = c("highlightColor", highlightColor)
        uppercase = (v["uppercase"] as? NSNumber)?.boolValue ?? false
    }
}

private extension Array where Element == Float {
    var color: Color { Color(.sRGB, red: Double(self[0]), green: Double(self[1]), blue: Double(self[2]), opacity: Double(count > 3 ? self[3] : 1)) }
}

/// A amostra "Aa" com a aparência que o motor resolveu (o "a" leva a cor do destaque).
struct CaptionSampleView: View {
    let preview: CaptionPreview
    let text: String
    let size: CGFloat
    var activeWord: Int? = nil
    var cumulative = false
    var visibleCharacters: Int? = nil
    var wordScale: CGFloat = 1
    var body: some View {
        let shown = preview.uppercase ? text.uppercased() : text
        let split = shown.lastIndex(of: " ").map { shown.index(after: $0) }
            ?? (shown.isEmpty ? shown.endIndex : shown.index(before: shown.endIndex))
        let fill = preview.fill.color
        let accent = preview.highlight ? preview.highlightColor.color : fill
        let styled = highlightedText(shown, split: split, fill: fill, accent: accent)
        let width = size * CGFloat(preview.strokeFrac)
        return ZStack {
            if width > 0.3 {
                // Contorno: a mesma linha deslocada em oito direções, na cor do contorno.
                let outline = highlightedText(shown, split: split, fill: preview.stroke.color, accent: preview.stroke.color)
                ForEach(0..<8, id: \.self) { i in
                    let a = Double(i) * .pi / 4
                    outline.offset(x: cos(a) * width, y: sin(a) * width)
                }
            }
            styled
                .shadow(color: preview.shadow ? preview.shadowColor.color : .clear,
                        radius: preview.glow ? size * 0.4 : size * 0.12, x: 0, y: preview.glow ? 0 : size * 0.08)
        }
        .lineLimit(1)
        .padding(.horizontal, 6).padding(.vertical, 2)
        .background(preview.box ? preview.boxColor.color : .clear, in: RoundedRectangle(cornerRadius: 6))
    }
    private func font(_ pointSize: CGFloat) -> Font {
        let design: Font.Design
        switch preview.fontFamily {
        case "serif": design = .serif
        case "monospace": design = .monospaced
        default: design = .default
        }
        let upright = Font.system(size: pointSize, weight: Self.weight(preview.weight), design: design)
        return preview.italic ? upright.italic() : upright
    }

    private func highlightedText(_ shown: String, split: String.Index, fill: Color, accent: Color) -> Text {
        guard let activeWord else {
            return Text(String(shown[..<split])).font(font(size)).foregroundColor(fill)
                + Text(String(shown[split...])).font(font(size)).foregroundColor(accent)
        }
        var offset = 0
        return shown.split(separator: " ", omittingEmptySubsequences: false).enumerated().reduce(Text("")) { result, item in
            let (index, word) = item
            if index > 0 { offset += 1 }
            let count = (visibleCharacters.map { $0 - offset } ?? word.count).clamped(to: 0...word.count)
            offset += word.count
            let color = index == activeWord || (cumulative && index <= activeWord) ? accent : fill
            let wordFont = font(index == activeWord ? size * wordScale : size)
            let gap = index == 0 ? Text("") : Text(" ").font(font(size))
            let visible = Text(String(word.prefix(count))).font(wordFont).foregroundColor(color)
            let hidden = Text(String(word.dropFirst(count))).font(wordFont).foregroundColor(.clear)
            return result + gap + visible + hidden
        }
    }
    static func weight(_ w: Int) -> Font.Weight {
        switch w { case ..<250: return .thin; case ..<350: return .light; case ..<450: return .regular; case ..<550: return .medium
        case ..<650: return .semibold; case ..<750: return .bold; case ..<850: return .heavy; default: return .black }
    }
}

/// Nome de cada modelo do motor (o id é estável; o texto, do idioma do app).
struct CaptionTemplateMotion {
    let entry: String, words: String, layout: String
    let enterMs: Int, exitMs: Int, groupSize: Int
    let enterPoses: [Double], exitPoses: [Double]

    init(dictionary: [String: Any]) {
        entry = dictionary["entry"] as? String ?? ""
        words = dictionary["words"] as? String ?? ""
        layout = dictionary["layout"] as? String ?? "inline"
        enterMs = ((dictionary["enterMs"] as? NSNumber)?.intValue ?? 0).clamped(to: 0...1000)
        exitMs = ((dictionary["exitMs"] as? NSNumber)?.intValue ?? 0).clamped(to: 0...1000)
        groupSize = ((dictionary["groupSize"] as? NSNumber)?.intValue ?? 3).clamped(to: 1...6)
        func poses(_ key: String) -> [Double] {
            guard let list = dictionary[key] as? [NSNumber], list.count == 45 else { return [] }
            let values = list.map(\.doubleValue)
            return values.allSatisfy(\.isFinite) ? values : []
        }
        enterPoses = poses("enterPoses")
        exitPoses = poses("exitPoses")
    }
}

struct CaptionTemplateItem: Identifiable {
    let id: String
    let preview: CaptionPreview
    let name: String
    let motion: CaptionTemplateMotion?

    var label: String {
        if let localized = CaptionTemplates.names[id] { return AureaText.t(localized) }
        return name.isEmpty ? AureaText.t("panel_estilo") : name
    }
}

enum CaptionTemplates {
    static let names: [String: String] = [
        "highlight": "pn_caption_style_highlight", "classic": "pn_caption_style_classic", "box": "panel_caixa",
        "neon": "pn_caption_style_neon", "karaoke": "pn_karaoke", "pop": "edt_tp_pop", "soft": "pack_text_4", "glow": "pack_text_5",
        "gold": "cap046_tpl_gold", "bubble": "cap046_tpl_bubble", "mint": "cap046_tpl_mint",
        "comic": "cap046_tpl_comic", "tag": "cap046_tpl_tag", "minimal": "cap046_tpl_minimal",
        "news": "cap053_tpl_news", "cinema": "cap053_tpl_cinema",
        "signal": "cap_auto_tpl_signal", "paper": "cap_auto_tpl_paper",
        "midnight": "cap_auto_tpl_midnight", "impact": "cap_auto_tpl_impact",
        "rose_karaoke": "cap_auto_tpl_rose_karaoke", "editorial": "cap_auto_tpl_editorial",
    ]
    @MainActor static var cached: [CaptionTemplateItem]?
    @MainActor static func list(_ engine: AureaEngine) -> [CaptionTemplateItem] {
        if let cached { return cached }
        guard let data = engine.captionTemplates().data(using: .utf8),
              let array = (try? JSONSerialization.jsonObject(with: data)) as? [[String: Any]] else { return [] }
        let list = array.compactMap { o -> CaptionTemplateItem? in
            guard let id = o["id"] as? String, let p = o["preview"] as? [String: Any] else { return nil }
            let motion = (o["motion"] as? [String: Any]).map(CaptionTemplateMotion.init(dictionary:))
            return CaptionTemplateItem(id: id, preview: CaptionPreview(dictionary: p), name: o["name"] as? String ?? "", motion: motion)
        }
        cached = list
        return list
    }
}

/// Modelos prontos: o cartão desenha o próprio estilo.
@MainActor
struct CaptionTemplateRow: View {
    @EnvironmentObject private var model: AureaModel
    let selected: String?
    let enabled: Bool
    let onPick: (String) -> Void
    var body: some View {
        ScrollView(.horizontal, showsIndicators: false) {
            HStack(spacing: 8) {
                ForEach(CaptionTemplates.list(model.engine), id: \.id) { t in
                    let name = t.label
                    let on = selected == t.id
                    Button { onPick(t.id) } label: {
                        VStack(spacing: 6) {
                            CaptionSampleView(preview: t.preview, text: "Aa", size: 22)
                                .frame(maxWidth: .infinity, minHeight: 40).background(Color(red: 0.23, green: 0.25, blue: 0.28))
                            Text(name).font(.aurea(size: 11)).lineLimit(1).foregroundStyle(on ? AureaColors.accent : AureaColors.text)
                        }
                        .frame(width: 92).padding(.vertical, 10)
                        .background(AureaColors.chip, in: RoundedRectangle(cornerRadius: 10))
                        .overlay(RoundedRectangle(cornerRadius: 10).stroke(on ? AureaColors.accent : .clear, lineWidth: 2))
                    }
                    .buttonStyle(AureaPressStyle()).disabled(!enabled)
                    .accessibilityLabel(name)
                    .accessibilityAddTraits(on ? .isSelected : [])
                }
            }.padding(.vertical, 8)
        }
    }
}

/// "Personalizar estilo": fonte, cor do texto, contorno, fundo, sombra e cor do destaque.
@MainActor
struct CaptionCustomizeView: View {
    @Binding var look: CaptionLook
    let highlight: Bool
    let preview: CaptionPreview?
    let openFonts: () -> Void
    let onChange: () -> Void
    /// 0.5.3: a aba Estilo abre já aberto (tudo editável à vista).
    var startOpen = false
    @State private var opened: Bool?
    private var open: Bool { opened ?? startOpen }
    private static let swatches: [(UInt32, String)] = [
        (0xFFFFFF, "cap046_color_white"), (0x000000, "cap046_color_black"), (0xFFE34D, "cap046_color_yellow"),
        (0xFFC23D, "cap046_color_gold"), (0xFF8A00, "cap046_color_orange"), (0xE5252A, "cap046_color_red"),
        (0xFF3D7F, "cap046_color_pink"), (0xA259FF, "cap046_color_purple"), (0x2F7BFF, "cap046_color_blue"),
        (0x3DE0FF, "cap046_color_cyan"), (0x4CD964, "cap046_color_green"), (0x7CFFB2, "cap046_color_mint"),
    ]
    private static func rgba(_ hex: UInt32, _ a: Float = 1) -> [Float] {
        [Float((hex >> 16) & 255) / 255, Float((hex >> 8) & 255) / 255, Float(hex & 255) / 255, a]
    }
    private func change(_ f: (inout CaptionLook) -> Void) { f(&look); onChange() }
    var body: some View {
        let fromStyle = AureaText.t("cap046_from_style")
        VStack(alignment: .leading, spacing: 0) {
            Button { opened = !open } label: {
                HStack {
                    Text(AureaText.t("cap046_customize")).font(.aurea(size: 13, weight: .semibold)).frame(maxWidth: .infinity, alignment: .leading)
                    Text(open ? "▴" : "▾").font(.aurea(size: 13)).foregroundStyle(AureaColors.muted)
                }.frame(minHeight: 48).contentShape(Rectangle())
            }.buttonStyle(AureaPressStyle()).accessibilityAddTraits(open ? .isSelected : [])
            if open {
                if let preview {
                    CaptionSampleView(preview: preview, text: AureaText.t("cap046_sample"), size: 20)
                        .frame(maxWidth: .infinity).padding(.vertical, 14)
                        .background(Color(red: 0.23, green: 0.25, blue: 0.28), in: RoundedRectangle(cornerRadius: 10)).padding(.vertical, 6)
                }
                HStack {
                    Text(AureaText.t("panel_fonte")).font(.aurea(size: 13)).frame(maxWidth: .infinity, alignment: .leading)
                    if look.has(CaptionLook.font) { chip(fromStyle, on: false) { change { $0.set(CaptionLook.font, false) } } }
                    Button(action: openFonts) {
                        Text((look.has(CaptionLook.font) && !look.fontFamily.isEmpty ? look.fontFamily : fromStyle) + "  ›")
                            .font(.aurea(size: 13)).foregroundStyle(AureaColors.accent)
                    }.buttonStyle(AureaPressStyle())
                }.frame(minHeight: 48)
                section("cap046_text_color")
                swatchRow(current: look.has(CaptionLook.fill) ? look.fillColor : nil, styleLabel: fromStyle) { hex in
                    change { l in if let hex { l.set(CaptionLook.fill, true); l.fillColor = Self.rgba(hex) } else { l.set(CaptionLook.fill, false) } }
                }
                section("panel_contorno")
                let widths: [Float] = [0, 0.05, 0.09, 0.14]
                let strokeIndex = look.has(CaptionLook.stroke) ? (widths.firstIndex { abs($0 - look.strokeFrac) < 0.005 } ?? -1) + 1 : 0
                chipRow([fromStyle, AureaText.t("cap046_none"), AureaText.t("cap046_thin"), AureaText.t("cap046_medium"), AureaText.t("cap046_thick")], selected: strokeIndex) { i in
                    change { l in if i == 0 { l.set(CaptionLook.stroke, false) } else { l.set(CaptionLook.stroke, true); l.strokeFrac = widths[i - 1] } }
                }
                if look.has(CaptionLook.stroke) && look.strokeFrac > 0 {
                    swatchRow(current: look.strokeColor, styleLabel: nil) { hex in if let hex { change { $0.strokeColor = Self.rgba(hex) } } }
                }
                section("panel_fundo")
                chipRow([fromStyle, AureaText.t("cap046_none"), AureaText.t("cap046_on")],
                        selected: !look.has(CaptionLook.box) ? 0 : look.boxOn ? 2 : 1) { i in
                    change { l in if i == 0 { l.set(CaptionLook.box, false) } else { l.set(CaptionLook.box, true); l.boxOn = i == 2 } }
                }
                if look.has(CaptionLook.box) && look.boxOn {
                    swatchRow(current: look.boxColor, styleLabel: nil) { hex in if let hex { change { $0.boxColor = Self.rgba(hex, hex == 0 ? 0.7 : 0.9) } } }
                }
                section("panel_sombra")
                chipRow([fromStyle, AureaText.t("cap046_none"), AureaText.t("cap046_on")],
                        selected: !look.has(CaptionLook.shadow) ? 0 : look.shadowOn ? 2 : 1) { i in
                    change { l in if i == 0 { l.set(CaptionLook.shadow, false) } else { l.set(CaptionLook.shadow, true); l.shadowOn = i == 2 } }
                }
                if highlight {
                    section("cap046_highlight_color")
                    swatchRow(current: look.highlightColor, styleLabel: nil) { hex in if let hex { change { $0.highlightColor = Self.rgba(hex) } } }
                }
                Spacer().frame(height: 6)
            }
        }
    }
    private func section(_ key: String) -> some View {
        Text(AureaText.t(key)).font(.aurea(size: 12)).foregroundStyle(AureaColors.muted).padding(.top, 6)
    }
    private func chip(_ label: String, on: Bool, action: @escaping () -> Void) -> some View {
        Button(action: action) {
            Text(label).font(.aurea(size: 12)).foregroundStyle(on ? AureaColors.accent : AureaColors.text)
                .padding(.horizontal, 10).padding(.vertical, 6)
                .background(on ? AureaColors.accentDim : AureaColors.chip, in: RoundedRectangle(cornerRadius: 8))
        }.buttonStyle(AureaPressStyle()).accessibilityAddTraits(on ? .isSelected : [])
    }
    private func chipRow(_ options: [String], selected: Int, onPick: @escaping (Int) -> Void) -> some View {
        ScrollView(.horizontal, showsIndicators: false) {
            HStack(spacing: 6) { ForEach(options.indices, id: \.self) { i in chip(options[i], on: i == selected) { onPick(i) } } }
        }.frame(minHeight: 44)
    }
    /// Paleta: `current` nulo = "do estilo" (o primeiro chip, quando `styleLabel` existe).
    private func swatchRow(current: [Float]?, styleLabel: String?, onPick: @escaping (UInt32?) -> Void) -> some View {
        ScrollView(.horizontal, showsIndicators: false) {
            HStack(spacing: 8) {
                if let styleLabel { chip(styleLabel, on: current == nil) { onPick(nil) } }
                ForEach(Self.swatches, id: \.0) { item in
                    let hex = item.0, key = item.1
                    let c = Self.rgba(hex)
                    let on = current.map { cur in (0..<3).allSatisfy { abs(cur[$0] - c[$0]) < 0.01 } } ?? false
                    Button { onPick(hex) } label: {
                        Circle().fill(c.color).frame(width: 32, height: 32)
                            .overlay(Circle().stroke(on ? AureaColors.accent : Color.white.opacity(0.33), lineWidth: on ? 3 : 1))
                    }.buttonStyle(AureaPressStyle())
                    .accessibilityLabel(AureaText.t(key))
                    .accessibilityAddTraits(on ? .isSelected : [])
                }
            }
        }.frame(minHeight: 48)
    }
}

struct CaptionSpeechLanguagePicker: View {
    let language: String
    let enabled: Bool
    var label = AureaText.t("panel_idioma_fala")
    let onPick: (String) -> Void
    @State private var expanded = false
    @State private var query = ""
    @Environment(\.amParams) private var am

    private var auto: String { AureaText.t("cap025_lang_auto") }
    private func name(_ code: String) -> String { code.isEmpty ? auto : CaptionLanguages.endonym(code) }
    private func spoken(_ code: String) -> String { code.isEmpty ? auto : CaptionLanguages.spoken(code) }

    private var matches: [String] {
        let search = query.trimmingCharacters(in: .whitespacesAndNewlines)
        let codes = [""] + CaptionLanguages.codes
        guard !search.isEmpty else { return codes }
        return codes.filter { code in
            search.caseInsensitiveCompare(code.isEmpty ? "auto" : code) == .orderedSame ||
                name(code).localizedStandardContains(search) || spoken(code).localizedStandardContains(search)
        }
    }

    var body: some View {
        VStack(alignment: .leading, spacing: 6) {
            HStack {
                Text(label).font(.aurea(size: 13)).frame(maxWidth: .infinity, alignment: .leading)
                Button { query = ""; expanded.toggle() } label: {
                    Text(name(language) + "  ▾").font(.aurea(size: 12))
                        .foregroundStyle(expanded ? AureaColors.accent : enabled ? AureaColors.text : AureaColors.muted)
                        .padding(.horizontal, 10).padding(.vertical, 6)
                        .background(am ? AureaColors.fxLowSurface : expanded ? AureaColors.accentDim : AureaColors.chip.opacity(enabled ? 1 : 0.4),
                                    in: RoundedRectangle(cornerRadius: am ? AmMetrics.radius : 8))
                }
                .buttonStyle(AureaPressStyle()).disabled(!enabled)
                .accessibilityLabel(label).accessibilityValue(spoken(language))
                .accessibilityAddTraits(expanded ? .isSelected : [])
            }.frame(minHeight: 44)
            if expanded && enabled {
                TextField(AureaText.t("common_search"), text: $query)
                    .font(.aurea(size: 13)).foregroundStyle(AureaColors.text).tint(AureaColors.accent)
                    .padding(.horizontal, 10).frame(minHeight: 44)
                    .background(am ? AureaColors.fxLowSurface : AureaColors.chip, in: RoundedRectangle(cornerRadius: am ? AmMetrics.radius : 8))
                let choices = matches
                ScrollView {
                    LazyVStack(alignment: .leading, spacing: 0) {
                        ForEach(choices, id: \.self) { code in
                            let selected = language == code
                            Button {
                                onPick(code)
                                expanded = false
                            } label: {
                                HStack {
                                    Text(name(code)).font(.aurea(size: 13))
                                    Spacer()
                                    if selected { AureaSymbol(systemName: "checkmark").accessibilityHidden(true) }
                                }
                                .foregroundStyle(selected ? AureaColors.accent : AureaColors.text)
                                .padding(.horizontal, 10).frame(minHeight: 44)
                                .contentShape(Rectangle())
                            }
                            .buttonStyle(AureaPressStyle())
                            .accessibilityLabel(spoken(code))
                            .accessibilityAddTraits(selected ? .isSelected : [])
                        }
                    }
                }.frame(height: min(CGFloat(choices.count) * 44, 232))
            }
        }
    }
}

struct CaptionChips: View {
    let options: [String]
    let selected: Int
    /// Rótulo para o VoiceOver (nome do idioma no idioma do app, motivo de estar desligada).
    var descriptions: [String]? = nil
    var enabled: (Int) -> Bool = { _ in true }
    /// Quebra em linhas (a lista de idiomas inteira à vista) em vez de rolar.
    var wrap = false
    let onPick: (Int) -> Void
    @Environment(\.amParams) private var am
    var body: some View {
        if wrap {
            AureaFlowLayout(hGap: 6, vGap: 6) { chips }.padding(.vertical, 6)
        } else {
            ScrollView(.horizontal, showsIndicators: false) {
                HStack(spacing: 6) { chips }.frame(height: 44)
            }.frame(height: 44)
        }
    }
    private var chips: some View {
        ForEach(Array(options.enumerated()), id: \.offset) { index, title in
            let on = index == selected, active = enabled(index)
            Button { onPick(index) } label: {
                Text(title).font(.aurea(size: 12)).foregroundStyle(on ? AureaColors.accent : active ? AureaColors.text : AureaColors.muted)
                    .padding(.horizontal, 10).padding(.vertical, 6)
                    .background(am ? (on ? AureaColors.fxSegmentPick : AureaColors.fxLowSurface) : on ? AureaColors.accentDim : AureaColors.chip.opacity(active ? 1 : 0.4),
                                in: RoundedRectangle(cornerRadius: am ? AmMetrics.radius : 8))
            }.buttonStyle(AureaPressStyle()).disabled(!active)
            .accessibilityLabel(descriptions.flatMap { index < $0.count ? $0[index] : nil } ?? title)
            .accessibilityAddTraits(on ? .isSelected : [])
        }
    }
}

struct CaptionAction: View {
    let label: String
    var primary = false
    var enabled = true
    let action: () -> Void
    @Environment(\.amParams) private var am
    private var fill: Color {
        if am { return primary && enabled ? AureaColors.fxSegmentPick : AureaColors.fxLowSurface }
        return !enabled ? AureaColors.chip.opacity(0.4) : primary ? AureaColors.accentDim : AureaColors.chip
    }
    var body: some View {
        Button(action: action) {
            Text(label).font(.aurea(size: 13, weight: am ? .medium : .semibold))
                .foregroundStyle(!enabled ? AureaColors.muted : primary ? AureaColors.accent : AureaColors.text)
                .padding(.horizontal, 14).padding(.vertical, 10)
                .background(fill, in: RoundedRectangle(cornerRadius: am ? AmMetrics.radius : 10))
        }.buttonStyle(AureaPressStyle()).disabled(!enabled)
    }
}

/// A palavra escolhida na Transcrição: corrigir (o tempo fica), tirar, ou começar um trecho a partir dela.
struct CaptionWordEditor: View {
    let word: CaptionWord
    let onDone: (String) -> Void
    var onExtend: (() -> Void)? = nil
    @State private var text = ""
    @Environment(\.amParams) private var am
    var body: some View {
        VStack(alignment: .leading, spacing: 6) {
            HStack(spacing: 8) {
                Text(ltrIsolado(numeroPtBr(Float(word.start), casas: 2) + " s")).font(.aurea(size: 12)).foregroundStyle(AureaColors.muted)
                TextField("", text: $text).font(.aurea(size: 14)).foregroundStyle(AureaColors.text)
                    .tint(AureaColors.accent).padding(10)
                    .background(am ? AureaColors.fxLowSurface : AureaColors.chip, in: RoundedRectangle(cornerRadius: am ? AmMetrics.radius : 8))
                    .submitLabel(.done).onSubmit { onDone(text) }
            }
            HStack(spacing: 6) {
                CaptionAction(label: AureaText.t("pn_ok"), primary: true) { onDone(text) }
                CaptionAction(label: AureaText.t("pn_caption_delete_word")) { onDone("") }
                if let onExtend { CaptionAction(label: AureaText.t("cap053_select_from_here"), action: onExtend) }
            }
        }.padding(.top, 8).onAppear { text = word.word }
    }
}
