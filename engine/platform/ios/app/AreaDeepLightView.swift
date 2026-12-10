import SwiftUI

let areaDeepLightMapsOutput: Float = 9

struct AreaDeepLightPresentation: ViewModifier {
    @ObservedObject var model: AureaModel

    func body(content: Content) -> some View {
        content.background(Color.clear.sheet(item: $model.areaDeepLightTarget) { target in
            AreaDeepLightSheet(layer: target.id)
                .environmentObject(model)
                .presentationDetents([.large])
        })
    }
}

private struct AreaDeepLightSheet: View {
    private enum Output: String, CaseIterable {
        case relight
        case passes
        case cinematic
        case maps

        var title: String { "deep_light_tab_\(rawValue)" }
        var generatesPasses: Bool { self == .passes || self == .cinematic }

        var action: String {
            switch self {
            case .relight: return "deep_light_relight_action"
            case .passes: return "deep_light_passes_action"
            case .cinematic: return "deep_light_cinematic_action"
            case .maps: return "deep_light_maps_action"
            }
        }
        var progress: String { generatesPasses ? "deep_light_passes_running" : "deep_light_running" }
        var done: String {
            switch self {
            case .passes: return "deep_light_passes_done"
            case .cinematic: return "deep_light_cinematic_done"
            default: return "deep_light_done"
            }
        }
    }

    private static let passTiles = [
        ("deep_light_pass_source", "photo"),
        ("deep_light_pass_alpha", "person.crop.rectangle"),
        ("deep_light_pass_depth", "square.3.layers.3d"),
        ("deep_light_pass_normal", "cube"),
        ("deep_light_pass_base_color", "paintpalette"),
        ("deep_light_pass_roughness", "circle.lefthalf.filled"),
        ("deep_light_pass_specular", "sparkles"),
        ("deep_light_pass_metallic", "circle.hexagongrid"),
    ]

    @EnvironmentObject private var model: AureaModel
    let layer: Int64
    @State private var output: Output = .relight
    @State private var sceneFrame: Bool
    @State private var hideBackground = false
    @State private var hideCinematicBackground = true
    @State private var running = false
    @State private var cancelling = false
    @State private var progress = 0
    @State private var issue: String?
    @State private var work: Task<Void, Never>?

    init(layer: Int64) {
        self.layer = layer
        _sceneFrame = State(initialValue: layer == 0)
    }

    var body: some View {
        ScrollView {
            VStack(alignment: .leading, spacing: 20) {
                header
                outputPicker
                if output != .maps { source }
                if output.generatesPasses {
                    passList
                }
                if output != .maps {
                    Toggle(AureaText.t(output == .cinematic ? "deep_light_cinematic_cutout" : "deep_light_hide_background"),
                           isOn: output == .cinematic ? $hideCinematicBackground : $hideBackground)
                        .tint(AureaColors.accent)
                        .accessibilityIdentifier("deepLight.hideBackground")
                        .disabled(running)
                }
                if let issue {
                    Text(issue).font(.aurea(size: 14)).foregroundStyle(AureaColors.text)
                        .accessibilityIdentifier("deepLight.error")
                }
            }
            .padding(22)
        }
        .safeAreaInset(edge: .bottom, spacing: 0) { actions }
        .background(AureaColors.editorPanel.ignoresSafeArea())
        .foregroundStyle(AureaColors.text)
        .interactiveDismissDisabled(running)
        .accessibilityIdentifier("deepLight.sheet")
        .onDisappear {
            if running {
                work?.cancel()
                _ = model.engine.areaDeepLightProgress(true)
            }
        }
    }

    private var actions: some View {
        VStack(alignment: .leading, spacing: 12) {
            if running {
                ProgressView(value: Double(progress), total: 100) {
                    Text(AureaText.t(cancelling ? "deep_light_cancelling" : output.progress))
                }
                .tint(AureaColors.accent)
                .accessibilityIdentifier("deepLight.progress")
            }
            Button(action: running ? cancel : analyze) {
                Text(AureaText.t(running ? "common_cancel" : output.action))
                    .font(.aurea(size: 15, weight: .semibold))
                    .frame(maxWidth: .infinity, minHeight: 48)
                    .background(running ? AureaColors.editorRowPill : AureaColors.accent, in: RoundedRectangle(cornerRadius: 12))
                    .foregroundStyle(running ? AureaColors.text : AureaColors.onAccent)
            }
            .buttonStyle(AureaPressStyle())
            .disabled(cancelling || (output == .maps && layer == 0))
            .accessibilityIdentifier(running ? "deepLight.cancel" : "deepLight.start")
        }
        .padding(.horizontal, 22)
        .padding(.vertical, 12)
        .background(AureaColors.editorPanel)
    }

    private var header: some View {
        VStack(alignment: .leading, spacing: 8) {
            HStack(spacing: 10) {
                AureaSymbol(systemName: "sparkles")
                    .font(.system(size: 18, weight: .semibold))
                    .foregroundStyle(AureaColors.accent)
                    .accessibilityHidden(true)
                Text(AureaText.t("deep_light_title"))
                    .font(.aurea(size: 24, weight: .semibold))
                    .accessibilityAddTraits(.isHeader)
                Spacer()
                Button { model.areaDeepLightTarget = nil } label: {
                    AureaSymbol(systemName: "xmark").frame(width: 44, height: 44)
                }
                .buttonStyle(.plain)
                .accessibilityLabel(AureaText.t("common_close"))
                .disabled(running)
            }
        }
    }

    private var outputPicker: some View {
        VStack(alignment: .leading, spacing: 10) {
            LazyVGrid(columns: [GridItem(.flexible(), spacing: 4), GridItem(.flexible())], spacing: 4) {
                ForEach(Output.allCases, id: \.self) { choice in
                    let selected = output == choice
                    Button {
                        output = choice
                        issue = nil
                    } label: {
                        Text(AureaText.t(choice.title))
                            .font(.aurea(size: 14, weight: .semibold))
                            .multilineTextAlignment(.center)
                            .fixedSize(horizontal: false, vertical: true)
                            .padding(8)
                            .frame(maxWidth: .infinity, minHeight: 48)
                            .background(selected ? AureaColors.accent : AureaColors.editorRowPill,
                                        in: RoundedRectangle(cornerRadius: 9))
                            .foregroundStyle(selected ? AureaColors.onAccent : AureaColors.text)
                    }
                    .buttonStyle(AureaPressStyle())
                    .disabled(choice == .cinematic && layer == 0)
                    .accessibilityAddTraits(selected ? .isSelected : [])
                    .accessibilityIdentifier("deepLight.mode.\(choice.rawValue)")
                }
            }
            .padding(4)
            .background(AureaColors.editorRowPill, in: RoundedRectangle(cornerRadius: 12))
            .disabled(running)
            .accessibilityIdentifier("deepLight.output")

            Text(AureaText.t(outputIntro))
                .font(.aurea(size: 14))
                .foregroundStyle(AureaColors.muted)
                .fixedSize(horizontal: false, vertical: true)
        }
    }

    private var outputIntro: String {
        switch output {
        case .relight: return "deep_light_relight_intro"
        case .passes: return "deep_light_passes_intro"
        case .cinematic: return "deep_light_cinematic_intro"
        case .maps: return layer == 0 ? "deep_light_maps_select" : "deep_light_maps_intro"
        }
    }

    private var source: some View {
        VStack(alignment: .leading, spacing: 9) {
            Text(AureaText.t("deep_light_source")).font(.aurea(size: 14, weight: .semibold))
            if output == .cinematic {
                Label(AureaText.t("deep_light_source_layer"), systemImage: "film")
                    .font(.aurea(size: 14, weight: .medium))
            } else if layer != 0 {
                Picker(AureaText.t("deep_light_source"), selection: $sceneFrame) {
                    Text(AureaText.t("deep_light_source_layer")).tag(false)
                    Text(AureaText.t("deep_light_source_scene")).tag(true)
                }
                .pickerStyle(.segmented)
                .disabled(running)
                .accessibilityIdentifier("deepLight.source")
            } else {
                Label(AureaText.t("deep_light_source_scene"), systemImage: "viewfinder")
                    .font(.aurea(size: 14, weight: .medium))
            }
            if output != .cinematic && sceneFrame {
                Text(AureaText.t("deep_light_source_scene_hint"))
                    .font(.aurea(size: 13)).foregroundStyle(AureaColors.muted)
            } else if let name = model.editingLayers.first(where: { $0.id == layer })?.name {
                Text(name).font(.aurea(size: 13)).foregroundStyle(AureaColors.muted).lineLimit(1)
            }
        }
    }

    private var passList: some View {
        LazyVGrid(columns: [GridItem(.adaptive(minimum: 132), spacing: 8)], spacing: 8) {
            ForEach(Self.passTiles.indices, id: \.self) { index in
                let tile = Self.passTiles[index]
                Label {
                    Text(AureaText.t(tile.0)).fixedSize(horizontal: false, vertical: true)
                } icon: {
                    AureaSymbol(systemName: tile.1).foregroundStyle(AureaColors.accent)
                }
                .font(.aurea(size: 13, weight: .medium))
                .frame(maxWidth: .infinity, minHeight: 44, alignment: .leading)
                .padding(.horizontal, 10)
                .background(AureaColors.editorRowPill, in: RoundedRectangle(cornerRadius: 10))
            }
        }
    }

    private func cancel() {
        guard !cancelling else { return }
        cancelling = true
        work?.cancel()
        _ = model.engine.areaDeepLightProgress(true)
    }

    private func analyze() {
        guard !running else { return }
        if output == .maps {
            if model.applyAreaDeepLightMaps(layer) { model.areaDeepLightTarget = nil }
            else { issue = AureaText.t("deep_light_maps_error") }
            return
        }
        if model.status.playing != 0 { model.pause() }
        let analysis = output
        let cinematic = analysis == .cinematic
        let target = sceneFrame && !cinematic ? 0 : layer
        var fields: [String: Any] = [
            "passOutput": analysis.generatesPasses ? Output.passes.rawValue : analysis.rawValue,
            "groupName": AureaText.t(analysis.generatesPasses ? analysis.title : "deep_light_title"),
            "foregroundName": AureaText.t("deep_light_foreground"),
            "backgroundName": AureaText.t("deep_light_background"),
            "foregroundOnly": cinematic ? hideCinematicBackground : hideBackground,
            "relightName": AureaText.t("deep_light_tab_relight"),
            "passNames": Self.passTiles.map { AureaText.t($0.0) },
        ]
        if cinematic {
            fields["cinematic"] = true
            fields["stageName"] = AureaText.t("deep_light_cinematic_stage")
            fields["particlesName"] = AureaText.t("deep_light_cinematic_particles")
            fields["gradeName"] = AureaText.t("deep_light_cinematic_grade")
        }
        guard let data = try? JSONSerialization.data(withJSONObject: fields) else { return }
        let request = String(decoding: data, as: UTF8.self)
        let engine = model.engine
        let project = model.projectURL
        let depth = engine.precompDepth
        running = true
        cancelling = false
        progress = 0
        issue = nil

        work = Task { @MainActor in
            let ticker = Task { @MainActor in
                while !Task.isCancelled {
                    let value = Int(engine.areaDeepLightProgress(cancelling))
                    if value >= 0 { progress = max(progress, min(100, value)) }
                    try? await Task.sleep(nanoseconds: 180_000_000)
                }
            }
            defer {
                ticker.cancel()
                running = false
                cancelling = false
                work = nil
            }
            if Task.isCancelled { return }
            let raw = await withTaskCancellationHandler {
                await Task.detached(priority: .userInitiated) { engine.areaDeepLight(target, request: request) }.value
            } onCancel: { _ = engine.areaDeepLightProgress(true) }
            let result = (try? JSONSerialization.jsonObject(with: Data(raw.utf8))) as? [String: Any]
            guard result?["ok"] as? Bool == true, let group = (result?["layer"] as? NSNumber)?.int64Value else {
                let code = result?["error"] as? String ?? ""
                if code == "cancelled" || Task.isCancelled {
                    running = false
                    model.areaDeepLightTarget = nil
                } else {
                    issue = AureaText.t(Self.errorKey(code, cinematic: cinematic))
                }
                return
            }
            guard model.areaDeepLightTarget?.id == layer, model.projectURL == project, engine.precompDepth == depth else { return }
            running = false
            model.areaDeepLightTarget = nil
            if model.openGroup(group) {
                model.seek(toFrame: (result?["contentFrame"] as? NSNumber)?.int64Value ?? 0)
                if analysis != .passes, let subject = (result?["foreground"] as? NSNumber)?.int64Value, subject != 0 {
                    model.select(layerId: subject, openOptions: false)
                    model.pendingEffectFocus = AureaModel.EffectFocusRequest(layer: subject, type: fxEffectTypeId("aurea.color.area_deep_light"), previous: [])
                    model.openPanel(.effects)
                } else {
                    model.openPanel(.none)
                }
            } else {
                model.refreshModel(force: true)
            }
            model.toast = AureaText.t(analysis.done)
        }
    }

    private static func errorKey(_ code: String, cinematic: Bool) -> String {
        switch code {
        case "busy": return "deep_light_error_busy"
        case "source", "target", "layer", "stale", "changed", "locked", "media", "capture", "project": return "deep_light_error_source"
        case "no_subject", "subject", "matte", "empty", "model", "analysis":
            return cinematic ? "deep_light_cinematic_matte_error" : "deep_light_error_subject"
        case "effects": return "deep_light_error_effects"
        default: return "deep_light_error_generic"
        }
    }
}

/// Que controles do efeito Area Deep Light aparecem em cada saída (o seletor de
/// saída é o parâmetro 12). Fora de EffectsView.swift de propósito: lá os tipos de
/// parâmetro só podem ser despachados pelas constantes fxParam (check_effect_contract).
enum AreaDeepLightControls {
    static func shows(_ index: UInt32, output: Float, point: Bool, hasMap: (UInt32) -> Bool) -> Bool {
        switch Int(output) {
        case 1: return (index <= 18 && (index != 17 || point)) || (index >= 28 && index <= 37)
        case 2, 3, 4: return false
        case 5: return index == 11 || index == 18
        case 6: return index == 13
        case 7: return index == 14
        case 8: return index == 15
        case Int(areaDeepLightMapsOutput):
            switch index {
            case 11, 18: return false
            case 13: return !hasMap(21)
            case 14: return !hasMap(22)
            case 15: return !hasMap(25)
            case 17: return point
            case 26: return hasMap(23)
            default: return true
            }
        default: return index < 12
        }
    }
}
