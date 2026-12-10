import SwiftUI

/// 1.1.6 "Cena 3D (IA)" (par de `DepthScene.kt` no Android): um toque monta a
/// cena pelo motor (`Engine::depth_scene`) — relevo 3D pela profundidade da IA,
/// o sujeito numa camada própria, câmera com movimento e a luz (Luz 3D no escuro
/// ou feixes e névoa). Tudo
/// vira camadas e efeitos comuns, editáveis depois; um Desfazer volta tudo.
struct DepthScenePresentation: ViewModifier {
    @ObservedObject var model: AureaModel

    func body(content: Content) -> some View {
        content.background(Color.clear.sheet(item: $model.depthSceneTarget) { target in
            DepthSceneSheet(layer: target.id)
                .environmentObject(model)
                .presentationDetents([.large])
        })
    }
}

/// O movimento da câmera; `rawValue` é o nome que o motor entende.
enum DepthSceneMove: String, CaseIterable {
    case none, dolly, truck, orbit, crane
    var title: String { "depth_scene_move_\(rawValue)" }
}

/// O estilo da luz; `rawValue` é o nome que o motor entende.
enum DepthSceneLight: String, CaseIterable {
    case dark3d, volumetric
    var title: String { "depth_scene_light_\(rawValue)" }
}

/// O pedido JSON do motor (conta pura, testável): os mesmos campos do Android.
func depthSceneRequest(separate: Bool, light: Bool, fog: Bool, dust: Bool, move: DepthSceneMove,
                       strength: Double, depth: Double, lens: Bool = true,
                       lightStyle: DepthSceneLight = .dark3d, sweep: Bool = true, light2: Bool = false) -> String {
    let volumetric = lightStyle == .volumetric
    let fields: [String: Any] = [
        "separate": separate,
        "light": light,
        "lightStyle": lightStyle.rawValue,
        "fog": light && volumetric && fog,
        "dust": light && volumetric && dust,
        "sweep": light && !volumetric && sweep,
        "light2": light && !volumetric && light2,
        "lens": move != .none && lens,
        "move": move.rawValue,
        "strength": strength,
        "depth": depth,
        "subjectName": AureaText.t("depth_scene_subject"),
        "cameraName": AureaText.t("depth_scene_camera"),
    ]
    guard let data = try? JSONSerialization.data(withJSONObject: fields, options: [.sortedKeys]) else { return "{}" }
    return String(decoding: data, as: UTF8.self)
}

private struct DepthSceneSheet: View {
    @EnvironmentObject private var model: AureaModel
    let layer: Int64
    @State private var separate = true
    @State private var light = true
    @State private var fog = true
    @State private var dust = true
    @State private var lightStyle: DepthSceneLight = .dark3d
    @State private var sweep = true
    @State private var light2 = false
    @State private var lens = true
    @State private var move: DepthSceneMove = .dolly
    @State private var strength = 50.0
    @State private var depth = 50.0
    @State private var running = false
    @State private var issue: String?

    private var item: LayerItem? { model.editingLayers.first { $0.id == layer } }

    var body: some View {
        ScrollView {
            VStack(alignment: .leading, spacing: 18) {
                header
                Text(AureaText.t("depth_scene_intro"))
                    .font(.aurea(size: 14)).foregroundStyle(AureaColors.muted)
                    .fixedSize(horizontal: false, vertical: true)
                if let name = item?.name, !name.isEmpty {
                    Text(name).font(.aurea(size: 13, weight: .semibold)).lineLimit(1)
                }
                toggle("depth_scene_separate", $separate, "depthScene.separate")
                toggle("depth_scene_light", $light, "depthScene.light")
                if light {
                    choices("depth_scene_light_style", DepthSceneLight.allCases, $lightStyle,
                            id: { "depthScene.lightStyle.\($0.rawValue)" }, title: { $0.title })
                    if lightStyle == .dark3d {
                        toggle("depth_scene_sweep", $sweep, "depthScene.sweep")
                        toggle("depth_scene_light2", $light2, "depthScene.light2")
                    } else {
                        toggle("depth_scene_fog", $fog, "depthScene.fog")
                        toggle("depth_scene_dust", $dust, "depthScene.dust")
                    }
                }
                movePicker
                if move != .none {
                    toggle("depth_scene_lens", $lens, "depthScene.lens")
                    slider("depth_scene_strength", $strength, "depthScene.strength")
                }
                slider("depth_scene_depth", $depth, "depthScene.depth")
                if let issue {
                    Text(issue).font(.aurea(size: 14)).foregroundStyle(AureaColors.text)
                        .accessibilityIdentifier("depthScene.error")
                }
            }
            .padding(22)
        }
        .safeAreaInset(edge: .bottom, spacing: 0) { actions }
        .background(AureaColors.editorPanel.ignoresSafeArea())
        .foregroundStyle(AureaColors.text)
        .interactiveDismissDisabled(running)
        .accessibilityIdentifier("depthScene.sheet")
    }

    private var header: some View {
        HStack(spacing: 10) {
            AureaSymbol(systemName: "cube.transparent")
                .font(.system(size: 18, weight: .semibold))
                .foregroundStyle(AureaColors.accent)
                .accessibilityHidden(true)
            Text(AureaText.t("depth_scene_title"))
                .font(.aurea(size: 24, weight: .semibold))
                .accessibilityAddTraits(.isHeader)
            Spacer()
            Button { model.depthSceneTarget = nil } label: {
                AureaSymbol(systemName: "xmark").frame(width: 44, height: 44)
            }
            .buttonStyle(.plain)
            .accessibilityLabel(AureaText.t("common_close"))
            .disabled(running)
        }
    }

    private func toggle(_ key: String, _ value: Binding<Bool>, _ id: String) -> some View {
        Toggle(AureaText.t(key), isOn: value)
            .font(.aurea(size: 15))
            .tint(AureaColors.accent)
            .frame(minHeight: 44)
            .disabled(running)
            .accessibilityIdentifier(id)
    }

    private func slider(_ key: String, _ value: Binding<Double>, _ id: String) -> some View {
        VStack(alignment: .leading, spacing: 4) {
            HStack {
                Text(AureaText.t(key)).font(.aurea(size: 14))
                Spacer()
                Text("\(Int(value.wrappedValue))%").font(.aurea(size: 14)).foregroundStyle(AureaColors.muted)
            }
            Slider(value: value, in: 0...100, step: 1)
                .tint(AureaColors.accent)
                .disabled(running)
                .accessibilityLabel(AureaText.t(key))
                .accessibilityValue("\(Int(value.wrappedValue))%")
                .accessibilityIdentifier(id)
        }
    }

    private var movePicker: some View {
        choices("depth_scene_move", DepthSceneMove.allCases, $move,
                id: { "depthScene.move.\($0.rawValue)" }, title: { $0.title })
    }

    /// Escolha única em pílulas (movimento da câmera, estilo da luz).
    private func choices<T: Hashable>(_ heading: String, _ items: [T], _ value: Binding<T>,
                                      id: @escaping (T) -> String, title: @escaping (T) -> String) -> some View {
        VStack(alignment: .leading, spacing: 8) {
            Text(AureaText.t(heading)).font(.aurea(size: 14, weight: .semibold))
                .accessibilityAddTraits(.isHeader)
            HStack(spacing: 4) {
                ForEach(items, id: \.self) { choice in
                    let selected = value.wrappedValue == choice
                    Button { value.wrappedValue = choice } label: {
                        Text(AureaText.t(title(choice)))
                            .font(.aurea(size: 12, weight: .semibold))
                            .multilineTextAlignment(.center)
                            .lineLimit(2)
                            .minimumScaleFactor(0.8)
                            .padding(.horizontal, 2)
                            .frame(maxWidth: .infinity, minHeight: 48)
                            .background(selected ? AureaColors.accent : AureaColors.editorRowPill,
                                        in: RoundedRectangle(cornerRadius: 9))
                            .foregroundStyle(selected ? AureaColors.onAccent : AureaColors.text)
                    }
                    .buttonStyle(AureaPressStyle())
                    .accessibilityAddTraits(selected ? .isSelected : [])
                    .accessibilityIdentifier(id(choice))
                }
            }
            .padding(4)
            .background(AureaColors.editorRowPill, in: RoundedRectangle(cornerRadius: 12))
            .disabled(running)
        }
    }

    private var actions: some View {
        VStack(alignment: .leading, spacing: 12) {
            if running {
                ProgressView {
                    Text(AureaText.t(item?.kind == 1 && separate ? "depth_scene_running_video" : "depth_scene_running"))
                }
                .tint(AureaColors.accent)
                .accessibilityIdentifier("depthScene.progress")
            }
            Button(action: start) {
                Text(AureaText.t("depth_scene_action"))
                    .font(.aurea(size: 15, weight: .semibold))
                    .frame(maxWidth: .infinity, minHeight: 48)
                    .background(running ? AureaColors.editorRowPill : AureaColors.accent, in: RoundedRectangle(cornerRadius: 12))
                    .foregroundStyle(running ? AureaColors.muted : AureaColors.onAccent)
            }
            .buttonStyle(AureaPressStyle())
            .disabled(running)
            .accessibilityIdentifier("depthScene.start")
        }
        .padding(.horizontal, 22)
        .padding(.vertical, 12)
        .background(AureaColors.editorPanel)
    }

    private static func errorKey(_ code: String) -> String {
        switch code {
        case "source", "media", "project": return "depth_scene_error_source"
        case "exists": return "depth_scene_error_exists"
        case "busy": return "depth_scene_error_busy"
        default: return "depth_scene_error_generic"
        }
    }

    private func start() {
        guard !running else { return }
        guard let item, item.kind == 1 || item.kind == 2, !item.locked else {
            issue = AureaText.t("depth_scene_error_source")
            return
        }
        if model.status.playing != 0 { model.pause() }
        let request = depthSceneRequest(separate: separate, light: light, fog: fog, dust: dust, move: move,
                                        strength: strength, depth: depth, lens: lens,
                                        lightStyle: lightStyle, sweep: sweep, light2: light2)
        let engine = model.engine
        let project = model.projectURL
        let target = layer
        running = true
        issue = nil
        Task { @MainActor in
            // O motor monta a cena (e, no vídeo, recorta o sujeito) fora da main.
            let raw = await Task.detached(priority: .userInitiated) { engine.depthScene(target, request: request) }.value
            running = false
            let result = (try? JSONSerialization.jsonObject(with: Data(raw.utf8))) as? [String: Any]
            guard model.projectURL == project, model.depthSceneTarget?.id == target else { return }
            guard result?["ok"] as? Bool == true else {
                issue = AureaText.t(Self.errorKey(result?["error"] as? String ?? ""))
                return
            }
            model.depthSceneTarget = nil
            model.openDepthSceneResult(target, cameraKept: result?["cameraKept"] as? Bool == true)
        }
    }
}
