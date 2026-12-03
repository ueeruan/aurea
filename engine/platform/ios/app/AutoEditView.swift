// =============================================================================
//  AutoEditView.swift — Edição automática (1.0.8)
//
//  A tela só escolhe as opções, transcreve (Whisper local, como as legendas) e
//  manda tudo ao motor: as regras (cortes, zoom, sons, música, voz, cor,
//  legendas) moram em engine/src/autoedit e a montagem em Engine::auto_edit.
//  O par do Android é autoedit/AutoEdit.kt, com os mesmos identificadores de
//  teste ("autoedit.*", "edit.dock.autoEdit", "newProject.autoEdit").
// =============================================================================
import SwiftUI

/// As opções da folha = o bloco "options" do pedido ao motor.
struct AutoEditOptions: Equatable {
    var intensity = 1      // 0 leve, 1 média, 2 forte
    var recording = 0      // 0 com retomadas, 1 contínua (entrevista)
    var language = CaptionLanguages.preferred()
    var cuts = true, zoom = true, sounds = true, music = true, voice = true, color = true, captions = true
    var captionPreset = "signal"

    var dictionary: [String: Any] {
        ["intensity": intensity, "recording": recording, "language": language.isEmpty ? "auto" : language, "cuts": cuts, "zoom": zoom,
         "sounds": sounds, "music": music, "voice": voice, "color": color, "captions": captions]
    }
}

/// Etapas mostradas (−1 = transcrevendo; 0..10 = as do motor, Engine::autoEditProgress).
let autoEditStepKeys = ["autoedit_step_prepare", "autoedit_step_audio", "autoedit_step_cuts", "autoedit_step_faces",
                        "autoedit_step_zoom", "autoedit_step_sounds", "autoedit_step_music", "autoedit_step_voice",
                        "autoedit_step_color", "autoedit_step_build", "autoedit_step_build"]

/// "aurea.light.light_leak" → id do tipo (FNV-1a 32, o mesmo de effect_type_id no motor).
func autoEditEffectTypeId(_ key: String) -> UInt32 {
    var h: UInt32 = 0x811C9DC5
    for b in key.utf8 { h ^= UInt32(b); h = h &* 16777619 }
    return h
}

@MainActor
final class AutoEditState: ObservableObject {
    private static let languageKey = "aurea.autoedit.speechLanguage"
    @Published var options = AutoEditOptions(language: AutoEditState.initialLanguage())
    @Published private(set) var running = false
    /// −1 transcrevendo, 0..10 etapas do motor, nil parado.
    @Published private(set) var step: Int?
    @Published private(set) var percent = 0
    @Published private(set) var error: String?
    /// Relatório do motor da última edição que deu certo.
    @Published private(set) var report: [String: Any]?
    private var task: Task<Void, Never>?
    /// Home › Edição automática: abre a folha no 1º vídeo do projeto criado agora.
    private var armedAt: Date?

    private static func initialLanguage() -> String {
        guard let saved = UserDefaults.standard.string(forKey: languageKey) else { return CaptionLanguages.preferred() }
        return CaptionLanguages.canonicalCode(saved) ?? ""
    }

    func selectLanguage(_ code: String) {
        options.language = CaptionLanguages.canonicalCode(code) ?? ""
        UserDefaults.standard.set(options.language, forKey: Self.languageKey)
    }

    func open(_ layer: Int64, model: AureaModel) {
        guard !running else { return }
        error = nil; report = nil; step = nil
        model.autoEditTarget = layer
    }

    func close(model: AureaModel) {
        if running { cancel(model: model) }
        model.autoEditTarget = nil
    }

    func arm() { armedAt = Date() }

    /// Chamado quando as camadas mudam: o vídeo importado pela Home abre a folha.
    func onLayers(model: AureaModel) {
        guard let at = armedAt else { return }
        if Date().timeIntervalSince(at) > 180 { armedAt = nil; return }
        if let video = model.layers.first(where: { $0.kind == 1 }) { armedAt = nil; open(video.id, model: model) }
    }

    func cancel(model: AureaModel) {
        task?.cancel()
        _ = model.engine.captionProgress(true)
        _ = model.engine.autoEditProgress(true)
    }

    /// Começa. `injected` pula a transcrição (testes: a fala vem pronta, em segundos da mídia).
    func start(model: AureaModel, injected: [CaptionWord]? = nil) {
        guard let layer = model.autoEditTarget, !running else { return }
        running = true; error = nil; report = nil; percent = 0
        step = injected == nil ? -1 : 0
        let opts = options, engine = model.engine
        let lightLeak = !HyperEffectGate.locked(typeId: autoEditEffectTypeId("aurea.light.light_leak"))
        task = Task { @MainActor in
            defer { running = false; step = nil }
            do {
                let words: [CaptionWord]
                if let injected { words = injected } else { words = try await transcribe(layer: layer, language: opts.language, engine: engine) }
                try Task.checkCancellation()
                step = 0
                let request = Self.request(options: opts, words: words, lightLeak: lightLeak)
                let ticker = Task { @MainActor in
                    while !Task.isCancelled {
                        try? await Task.sleep(nanoseconds: 250_000_000)
                        let p = Int(engine.autoEditProgress(false))
                        if p >= 0 && p < 1000 { step = min(10, p / 100); percent = p % 100 }
                    }
                }
                defer { ticker.cancel() }
                let raw = await withTaskCancellationHandler {
                    await Task.detached(priority: .userInitiated) { engine.autoEdit(layer, request: request) }.value
                } onCancel: { _ = engine.autoEditProgress(true) }
                let result = (try? JSONSerialization.jsonObject(with: Data(raw.utf8))) as? [String: Any]
                if let result, (result["ok"] as? Bool) == true {
                    report = result
                    running = false; step = nil
                    model.autoEditTarget = nil
                    let id = (result["layer"] as? NSNumber)?.int64Value ?? 0
                    if model.status.playing != 0 { model.pause() }
                    if id != 0 && model.openGroup(id) {
                        model.setUiMode(AureaUiMode.edit, announce: false)
                        model.seek(toFrame: 0)
                    } else {
                        model.refreshModel(force: true)
                        if id != 0 { model.select(layerId: id, openOptions: false) }
                    }
                    model.toast = AureaText.t("autoedit_done", Self.clock(result["sourceSeconds"]), Self.clock(result["editSeconds"]))
                } else {
                    error = Self.message(result?["error"] as? String ?? "", result?["message"] as? String ?? "")
                }
            } catch is CancellationError {
                error = AureaText.t("autoedit_cancelled")
            } catch {
                self.error = AureaText.t("autoedit_failed", error.localizedDescription)
            }
        }
    }

    private static func message(_ code: String, _ detail: String) -> String {
        switch code {
        case "speed": return AureaText.t("autoedit_error_speed")
        case "short": return AureaText.t("autoedit_error_short")
        case "layer": return AureaText.t("autoedit_need_video")
        case "cancelled": return AureaText.t("autoedit_cancelled")
        default: return AureaText.t("autoedit_failed", detail.isEmpty ? code : detail)
        }
    }

    /// Whisper local (o mesmo modelo das legendas): nenhum áudio sai do aparelho.
    private func transcribe(layer: Int64, language: String, engine: AureaEngine) async throws -> [CaptionWord] {
        let quality = WhisperQuality.initial().usable()
        let modelFile = try await CaptionTranscriber.prepareModel(quality) { _ in }
        try Task.checkCancellation()
        let ticker = Task { @MainActor in
            while !Task.isCancelled {
                try? await Task.sleep(nanoseconds: 300_000_000)
                percent = max(0, min(99, Int(engine.captionProgress(false))))
            }
        }
        defer { ticker.cancel() }
        return try await withTaskCancellationHandler {
            try await Task.detached(priority: .utility) {
                try engine.transcribeLocal(layer, model: modelFile.path, language: language, translateEnglish: false).compactMap(CaptionWord.init)
            }.value
        } onCancel: { _ = engine.captionProgress(true) }
    }

    /// O pedido ao motor: opções, a fala e a biblioteca de sons do usuário (pastas =
    /// categorias; o motor escolhe por papel e sintetiza os papéis que faltarem).
    static func request(options: AutoEditOptions, words: [CaptionWord], lightLeak: Bool) -> String {
        var library: [[String: Any]] = []
        for folder in SoundLibrary.load() {
            for sound in folder.sounds {
                library.append(["path": sound.url.path, "name": sound.title, "category": folder.name, "duration": sound.duration])
            }
        }
        let body: [String: Any] = [
            "options": options.dictionary,
            "words": words.map { w -> [String: Any] in ["text": w.word, "start": w.start, "end": w.end] },
            "library": library,
            "captionPreset": options.captionPreset,
            "labels": ["edit": AureaText.t("autoedit_title"), "voice": AureaText.t("voice_layer_prefix"),
                       "music": AureaText.t("autoedit_music"), "sound": AureaText.t("panel_som")],
            "openInEditMode": true,
            "lightLeak": lightLeak,
        ]
        guard let data = try? JSONSerialization.data(withJSONObject: body), let text = String(data: data, encoding: .utf8) else { return "{}" }
        return text
    }

    private static func clock(_ value: Any?) -> String {
        guard let seconds = (value as? NSNumber)?.doubleValue, seconds.isFinite else { return "—" }
        return String(format: "%d:%02d", Int(seconds / 60), Int(seconds.truncatingRemainder(dividingBy: 60)))
    }
}

// -----------------------------------------------------------------------------
// A folha
// -----------------------------------------------------------------------------

/// A apresentação da folha no editor (e o vídeo que a Home acabou de importar).
struct AutoEditPresentation: ViewModifier {
    @ObservedObject var model: AureaModel
    func body(content: Content) -> some View {
        content
            .background(Color.clear.sheet(isPresented: Binding(get: { model.autoEditTarget != nil },
                                                               set: { if !$0 { model.autoEdit.close(model: model) } })) {
                AutoEditSheet(state: model.autoEdit).environmentObject(model).presentationDetents([.large])
            })
            .onChange(of: model.layers.first(where: { $0.kind == 1 })?.id) { _ in model.autoEdit.onLayers(model: model) }
    }
}

struct AutoEditSheet: View {
    @EnvironmentObject private var model: AureaModel
    @ObservedObject var state: AutoEditState

    var body: some View {
        ScrollView {
            VStack(alignment: .leading, spacing: 0) {
                Text(AureaText.t("autoedit_title"))
                    .font(.system(size: 17, weight: .semibold)).foregroundColor(AureaColors.text)
                    .accessibilityAddTraits(.isHeader)
                    .padding(.horizontal, 20).padding(.top, 14)
                Text(AureaText.t("autoedit_subtitle"))
                    .font(.system(size: 12)).foregroundColor(AureaColors.muted)
                    .padding(.horizontal, 20).padding(.vertical, 4)
                toggle("autoedit_captions", "captions", \.captions)
                if state.options.captions {
                    AutoEditCaptionPicker(templates: CaptionTemplates.list(model.engine), selectedId: state.options.captionPreset,
                                          enabled: !state.running) { state.options.captionPreset = $0 }
                }
                section("autoedit_intensity")
                segmented(["autoedit_light", "autoedit_medium", "autoedit_strong"], selected: state.options.intensity, tag: "autoedit.intensity") {
                    state.options.intensity = $0
                }
                section("autoedit_recording")
                segmented(["autoedit_retakes", "autoedit_continuous"], selected: state.options.recording, tag: "autoedit.recording") {
                    state.options.recording = $0
                }
                CaptionSpeechLanguagePicker(language: state.options.language, enabled: !state.running,
                                            label: AureaText.t("autoedit_language"), onPick: state.selectLanguage)
                    .padding(.horizontal, 20)
                    .accessibilityIdentifier("autoedit.language")
                section("autoedit_steps")
                toggle("autoedit_cuts", "cuts", \.cuts)
                toggle("autoedit_zoom", "zoom", \.zoom)
                toggle("autoedit_sounds", "sounds", \.sounds)
                toggle("autoedit_music", "music", \.music)
                toggle("autoedit_voice", "voice", \.voice)
                toggle("autoedit_color", "color", \.color)
                status.padding(.top, 10)
                buttons
            }
            .padding(.bottom, 16)
        }
        .background(AureaColors.editorPanel.ignoresSafeArea())
        .accessibilityIdentifier("autoedit.sheet")
    }

    private func section(_ key: String) -> some View {
        Text(AureaText.t(key))
            .font(.system(size: 12, weight: .semibold)).foregroundColor(AureaColors.muted)
            .padding(.leading, 20).padding(.top, 14).padding(.bottom, 4)
    }

    private func segmented(_ keys: [String], selected: Int, tag: String, onSelect: @escaping (Int) -> Void) -> some View {
        HStack(spacing: 0) {
            ForEach(Array(keys.enumerated()), id: \.offset) { index, key in
                let on = index == selected
                let label = AureaText.t(key)
                Button { onSelect(index) } label: {
                    Text(label).font(.system(size: 13, weight: .semibold)).lineLimit(1)
                        .foregroundColor(on ? AureaColors.onAccent : AureaColors.text)
                        .frame(maxWidth: .infinity, minHeight: 30)
                        .background(RoundedRectangle(cornerRadius: 8).fill(on ? AureaColors.accent : Color.clear))
                        .contentShape(Rectangle())
                }
                .buttonStyle(AureaPressStyle(shrink: 1))
                .disabled(state.running)
                .accessibilityLabel(label)
                .accessibilityAddTraits(on ? [.isSelected] : [])
                .accessibilityIdentifier("\(tag).\(index)")
            }
        }
        .padding(3)
        .background(RoundedRectangle(cornerRadius: 10).fill(AureaColors.chip))
        .padding(.horizontal, 16).padding(.vertical, 4)
    }

    private func toggle(_ key: String, _ id: String, _ path: WritableKeyPath<AutoEditOptions, Bool>) -> some View {
        HStack {
            Text(AureaText.t(key)).font(.system(size: 15)).foregroundColor(AureaColors.text)
            Spacer()
            AureaToggle(checked: state.options[keyPath: path], enabled: !state.running) { state.options[keyPath: path] = $0 }
        }
        .frame(minHeight: 44)
        .padding(.horizontal, 20)
        .accessibilityElement(children: .combine)
        .accessibilityLabel(AureaText.t(key))
        .accessibilityValue(state.options[keyPath: path] ? "on" : "off")
        .accessibilityIdentifier("autoedit.toggle.\(id)")
    }

    @ViewBuilder private var status: some View {
        if let step = state.step {
            let label = step < 0 ? AureaText.t("autoedit_step_transcribe") : AureaText.t(autoEditStepKeys[max(0, min(10, step))])
            VStack(alignment: .leading, spacing: 6) {
                Text("\(label) · \(state.percent)%").font(.system(size: 13)).foregroundColor(AureaColors.text)
                ProgressView(value: Double(state.percent), total: 100).tint(AureaColors.accent)
            }
            .padding(.horizontal, 20).padding(.vertical, 6)
            .accessibilityElement(children: .combine)
            .accessibilityIdentifier("autoedit.progress")
        }
        if let error = state.error {
            Text(error).font(.system(size: 13)).foregroundColor(AureaColors.warning)
                .padding(.horizontal, 20).padding(.vertical, 6)
                .accessibilityIdentifier("autoedit.error")
        }
    }

    private var buttons: some View {
        HStack(spacing: 10) {
            if state.running {
                actionButton("autoedit_cancel", "autoedit.cancel", primary: false) { state.cancel(model: model) }
            } else {
                actionButton("autoedit_close", "autoedit.close", primary: false) { state.close(model: model) }
                actionButton("autoedit_start", "autoedit.start", primary: true) {
                    state.start(model: model)
                }
            }
        }
        .padding(.horizontal, 16).padding(.vertical, 8)
    }

    private func actionButton(_ key: String, _ id: String, primary: Bool, action: @escaping () -> Void) -> some View {
        Button(action: action) {
            Text(AureaText.t(key)).font(.system(size: 15, weight: .semibold))
                .foregroundColor(primary ? AureaColors.onAccent : AureaColors.text)
                .frame(maxWidth: .infinity, minHeight: 46)
                .background(RoundedRectangle(cornerRadius: 12).fill(primary ? AureaColors.accent : AureaColors.chip))
                .contentShape(Rectangle())
        }
        .buttonStyle(AureaPressStyle(shrink: 1))
        .accessibilityLabel(AureaText.t(key))
        .accessibilityIdentifier(id)
    }
}

@MainActor
private struct AutoEditCaptionPicker: View {
    @Environment(\.accessibilityReduceMotion) private var reduceMotion
    @State private var group = 0
    @State private var started: Date?
    let templates: [CaptionTemplateItem]
    let selectedId: String
    let enabled: Bool
    let onSelect: (String) -> Void
    private let duration = 2.6
    private let previewSize: CGFloat = 22
    private let sampleBackground = LinearGradient(
        colors: [Color(red: 0.16, green: 0.20, blue: 0.29), Color(red: 0.09, green: 0.11, blue: 0.16)],
        startPoint: .top, endPoint: .bottom)

    var body: some View {
        let styles = templates.filter { $0.motion != nil }
        let current = styles.first { $0.id == selectedId } ?? styles.first
        let words = AureaText.t("cap_auto_preview_words").split(separator: " ").map(String.init)
        if let current {
            VStack(alignment: .leading, spacing: 0) {
                Text(AureaText.t("cap046_templates")).font(.aurea(size: 12, weight: .semibold))
                    .foregroundStyle(AureaColors.muted).padding(.leading, 20).padding(.top, 14).padding(.bottom, 4)
                    .accessibilityAddTraits(.isHeader)
                previewStage(current, words: words)
                filters
                catalog(styles, words: words)
            }
            .onAppear { if enabled && !reduceMotion { started = Date() } }
            .onChange(of: enabled) { if !$0 { started = nil } }
            .task(id: started) {
                guard let start = started else { return }
                try? await Task.sleep(nanoseconds: 2_600_000_000)
                if !Task.isCancelled && started == start { started = nil }
            }
        }
    }

    private var filters: some View {
        let keys = ["common_all", "cap_auto_one_word", "cap_auto_two_words", "cap_auto_many_words"]
        return ScrollView(.horizontal, showsIndicators: false) {
            HStack(spacing: 6) {
                ForEach(keys.indices, id: \.self) { index in
                    let active = index == group
                    Button { group = index } label: {
                        Text(AureaText.t(keys[index])).font(.aurea(size: 12)).lineLimit(1)
                            .foregroundStyle(active ? AureaColors.onAccent : AureaColors.text)
                            .padding(.horizontal, 10).frame(height: 36)
                            .background(active ? AureaColors.accent : AureaColors.chip, in: RoundedRectangle(cornerRadius: 9))
                            .frame(minHeight: 44).contentShape(Rectangle())
                    }
                    .buttonStyle(AureaPressStyle()).disabled(!enabled)
                    .accessibilityAddTraits(active ? .isSelected : [])
                    .accessibilityIdentifier("autoedit.captionPreset.group.\(index)")
                }
            }.padding(.horizontal, 16).padding(.vertical, 2)
        }
        .accessibilityIdentifier("autoedit.captionPreset.filters")
    }

    private func catalog(_ styles: [CaptionTemplateItem], words: [String]) -> some View {
        let visible = styles.filter { group == 0 || min(3, $0.motion?.groupSize ?? 3) == group }
        return ScrollView(.horizontal, showsIndicators: false) {
            LazyHStack(alignment: .top, spacing: 8) {
                ForEach(visible) { template in
                    let selected = selectedId == template.id
                    let shape = RoundedRectangle(cornerRadius: 12)
                    Button {
                        onSelect(template.id)
                        if !reduceMotion { started = Date() }
                    } label: {
                        VStack(spacing: 0) {
                            captionText(template, line: sample(template, words), size: 13)
                                .frame(maxWidth: .infinity).frame(height: 56)
                                .background(sampleBackground)
                                .accessibilityHidden(true)
                            Text(template.label).font(.aurea(size: 12, weight: .semibold)).lineLimit(1)
                                .foregroundStyle(selected ? AureaColors.accent : AureaColors.text)
                                .padding(.horizontal, 6).padding(.vertical, 7)
                        }
                        .frame(width: 106)
                        .background(AureaColors.surfaceHigh, in: shape).clipShape(shape)
                        .overlay { shape.strokeBorder(selected ? AureaColors.accent : AureaColors.hairline).allowsHitTesting(false) }
                    }
                    .buttonStyle(AureaPressStyle()).disabled(!enabled)
                    .accessibilityLabel(template.label)
                    .accessibilityAddTraits(selected ? .isSelected : [])
                    .accessibilityIdentifier("autoedit.captionPreset.\(template.id)")
                }
            }.padding(.horizontal, 16).padding(.vertical, 4)
        }
        .id(group)
        .accessibilityIdentifier("autoedit.captionPresets")
    }

    private func previewStage(_ template: CaptionTemplateItem, words: [String]) -> some View {
        let playing = started != nil && enabled && !reduceMotion
        let canPlay = enabled && !reduceMotion
        let shape = RoundedRectangle(cornerRadius: 14)
        return VStack(spacing: 0) {
            HStack(spacing: 8) {
                Text(template.label).font(.aurea(size: 13, weight: .semibold)).foregroundStyle(AureaColors.text)
                    .lineLimit(1).frame(maxWidth: .infinity, alignment: .leading)
                Button {
                    started = playing ? nil : Date()
                } label: {
                    Image(systemName: playing ? "stop.fill" : "play.fill")
                        .font(.system(size: 15, weight: .semibold))
                        .foregroundStyle(canPlay ? AureaColors.accent : AureaColors.muted)
                        .frame(width: 44, height: 44).contentShape(Rectangle())
                }
                .buttonStyle(AureaPressStyle()).disabled(!canPlay)
                .accessibilityLabel(AureaText.t(playing ? "cap_auto_stop" : "cap_auto_play"))
                .accessibilityIdentifier("autoedit.captionPreview.play")
            }.padding(.leading, 12).padding(.trailing, 2)
            Group {
                if playing, let started, let motion = template.motion {
                    SwiftUI.TimelineView(.animation(minimumInterval: 1.0 / 30)) { timeline in
                        let progress = (timeline.date.timeIntervalSince(started) / duration).clamped(to: 0...1)
                        playback(template, motion: motion, words: words, progress: progress)
                            .frame(maxWidth: .infinity, maxHeight: .infinity)
                            .overlay(alignment: .bottom) {
                                GeometryReader { geometry in
                                    AureaColors.accent.frame(width: geometry.size.width * CGFloat(progress))
                                }.frame(height: 2)
                            }
                    }
                } else {
                    captionText(template, line: sample(template, words), size: previewSize)
                }
            }
            .frame(maxWidth: .infinity).frame(height: template.motion?.layout == "cascade" ? 86 : 70).background(sampleBackground)
            .accessibilityHidden(true)
        }
        .background(AureaColors.surfaceHigh, in: shape).clipShape(shape)
        .overlay { shape.strokeBorder(AureaColors.hairline).allowsHitTesting(false) }
        .padding(.horizontal, 16).padding(.vertical, 4)
        .accessibilityIdentifier("autoedit.captionPreview")
    }

    private func sample(_ template: CaptionTemplateItem, _ words: [String]) -> String {
        words.prefix(template.motion?.groupSize ?? 3).joined(separator: " ")
    }

    private func playback(_ template: CaptionTemplateItem, motion: CaptionTemplateMotion, words: [String], progress: Double) -> some View {
        let phraseCount = max(1, (words.count + motion.groupSize - 1) / motion.groupSize)
        let time = progress * Double(phraseCount)
        let index = min(Int(time), phraseCount - 1)
        let partDuration = duration * 1000 / Double(phraseCount)
        let elapsed = ((time - Double(index)) * partDuration).clamped(to: 0...partDuration)
        let spokenWords = Array(words.dropFirst(index * motion.groupSize).prefix(motion.groupSize))
        let wordTime = elapsed / partDuration * Double(spokenWords.count)
        let active = min(Int(wordTime), max(0, spokenWords.count - 1))
        let fullLine = spokenWords.joined(separator: " ")
        let enterDuration = min(partDuration * 0.4, Double(motion.enterMs))
        let exitDuration = min(partDuration * 0.25, Double(motion.exitMs))
        let entry = (elapsed / max(1, enterDuration)).clamped(to: 0...1)
        let exit = (1 - (partDuration - elapsed) / max(1, exitDuration)).clamped(to: 0...1)
        let pose: CaptionPreviewPose
        if enterDuration > 0 && entry < 1 {
            pose = CaptionPreviewPose(samples: motion.enterPoses, progress: entry)
        } else if exitDuration > 0 && exit > 0 {
            pose = CaptionPreviewPose(samples: motion.exitPoses, progress: exit)
        } else {
            pose = CaptionPreviewPose()
        }
        let visibleCharacters: Int?
        if motion.entry == "type" {
            visibleCharacters = max(1, Int(ceil(Double(fullLine.count) * entry)))
        } else if motion.words == "progressive" {
            visibleCharacters = spokenWords.prefix(active + 1).joined(separator: " ").count
        } else {
            visibleCharacters = nil
        }
        let blur = motion.entry == "focus" ? previewSize * CGFloat(max(0.15 * (1 - entry), 0.12 * exit)) : 0
        let wordAge = elapsed - Double(active) * partDuration / Double(max(1, spokenWords.count))
        let wordScale = motion.words == "pulse" ? CGFloat(1 + 0.10 * (1 - wordAge / 100).clamped(to: 0...1)) : 1
        return captionText(template, line: fullLine, size: previewSize, activeWord: motion.words == "none" ? -1 : active,
                           cumulative: motion.words == "karaoke", visibleCharacters: visibleCharacters, wordScale: wordScale)
            .padding(.horizontal, 24).scaleEffect(x: CGFloat(pose.scaleX), y: CGFloat(pose.scaleY)).opacity(pose.alpha)
            .offset(x: CGFloat(pose.xEm) * previewSize, y: CGFloat(pose.yEm) * previewSize).blur(radius: blur)
    }

    @ViewBuilder private func captionText(_ template: CaptionTemplateItem, line: String, size: CGFloat, activeWord: Int? = nil,
                                         cumulative: Bool = false, visibleCharacters: Int? = nil, wordScale: CGFloat = 1) -> some View {
        if let layout = template.motion?.layout, layout == "stack" || layout == "cascade",
           let split = line.lastIndex(of: " ") {
            let rows = layout == "cascade" ? line.split(separator: " ", maxSplits: 2).map(String.init) :
                [String(line[..<split]), String(line[line.index(after: split)...])]
            let emphasis = activeWord ?? line.filter { $0 == " " }.count
            VStack(spacing: 0) {
                ForEach(rows.indices, id: \.self) { index in
                    let prefix = rows.prefix(index)
                    let words = prefix.reduce(0) { $0 + $1.filter { $0 == " " }.count + 1 }
                    let characters = prefix.reduce(0) { $0 + $1.count + 1 }
                    let indent: CGFloat = layout == "cascade" ? (CGFloat(index) - CGFloat(rows.count - 1) / 2) * 8 : 0
                    CaptionSampleView(preview: template.preview, text: rows[index], size: index == rows.count - 1 ? size : size * 0.65,
                                      activeWord: emphasis - words, cumulative: cumulative,
                                      visibleCharacters: visibleCharacters.map { $0 - characters }, wordScale: wordScale).offset(x: indent)
                }
            }
        } else {
            CaptionSampleView(preview: template.preview, text: line, size: size, activeWord: activeWord,
                              cumulative: cumulative, visibleCharacters: visibleCharacters, wordScale: wordScale)
        }
    }
}

private struct CaptionPreviewPose {
    var scaleX = 1.0, scaleY = 1.0, xEm = 0.0, yEm = 0.0, alpha = 1.0
    init() {}

    /// Interpola a curva de entrada ou saída que o motor publicou no catálogo.
    init(samples: [Double], progress: Double) {
        guard !samples.isEmpty else { return }
        let last = samples.count / 5 - 1
        let position = progress * Double(last)
        let index = Int(position)
        let next = min(index + 1, last)
        let mix = position - Double(index)
        func blend(_ channel: Int) -> Double {
            let a = samples[index * 5 + channel]
            return a + (samples[next * 5 + channel] - a) * mix
        }
        scaleX = blend(0); scaleY = blend(1); xEm = blend(2); yEm = blend(3); alpha = blend(4)
    }
}
