// =============================================================================
//  AutoEditView.swift — Edição automática (1.0.8)
//
//  A tela só escolhe as opções, transcreve (Whisper local, como as legendas) e
//  manda tudo ao motor: as regras (cortes, zoom, sons, música, voz, cor,
//  legendas) moram em engine/src/autoedit e a montagem em Engine::auto_edit.
//  O par do Android é autoedit/AutoEdit.kt, com os mesmos identificadores de
//  teste ("autoedit.*", "edit.dock.autoEdit", "newProject.autoEdit").
// =============================================================================
import CoreText
import SwiftUI
import UIKit

/// As opções da folha = o bloco "options" do pedido ao motor.
struct AutoEditOptions: Equatable {
    var intensity = 1      // 0 leve, 1 média, 2 forte
    var recording = 0      // 0 com retomadas, 1 contínua (entrevista)
    var language = CaptionLanguages.preferred()
    var cuts = true, zoom = true, sounds = true, music = true, voice = true, color = true, captions = true
    var style = "estilo1"   // 1.1.4: AutoEditStylePicker (os presets de legenda saíram)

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
            "style": options.style,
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
                AutoEditStylePicker(selectedId: state.options.style, enabled: !state.running) { state.options.style = $0 }
                toggle("autoedit_captions", "captions", \.captions)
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

// -----------------------------------------------------------------------------
// 1.1.4: estilos da edição automática. Os presets de legenda da 1.0.8 saíram;
// a lista recomeça com o Estilo 1 (regras em engine/src/autoedit/AutoEditStyle.cpp).
// Par do Android: autoedit/AutoEditStylePicker.kt.
// -----------------------------------------------------------------------------

/// Ids do motor (aurea::autoedit::style::style_ids), na ordem da tela.
struct AutoEditStyleItem: Identifiable { let id: String; let key: String }
let autoEditStyles = [AutoEditStyleItem(id: "estilo1", key: "autoedit_style_1")]

/// Montserrat embutida (Fonts/, OFL) registrada só para a miniatura do estilo.
private enum StyleFonts {
    static let ready: Bool = {
        for name in ["Montserrat-SemiBold", "Montserrat-Bold"] {
            guard let url = Bundle.main.url(forResource: name, withExtension: "ttf", subdirectory: "Fonts") else { continue }
            CTFontManagerRegisterFontsForURL(url as CFURL, .process, nil)
        }
        return true
    }()
    static func font(_ name: String, _ size: CGFloat) -> Font {
        _ = ready
        return UIFont(name: name, size: size) != nil ? .custom(name, size: size) : .system(size: size, weight: .bold)
    }
}

/// Curvas do Estilo 1 (as mesmas do motor, aurea::autoedit::style): subida,
/// escala e desfoque em easeOutQuint (1,2 s; o desfoque em 0,8 s), opacidade em
/// easeOutQuart (0,36 s).
private func styleEase(_ t: Double, _ x1: Double, _ y1: Double, _ x2: Double, _ y2: Double) -> Double {
    let t = max(0, min(1, t))
    func b(_ a: Double, _ c: Double, _ u: Double) -> Double { let v = 1 - u; return 3 * v * v * u * a + 3 * v * u * u * c + u * u * u }
    var lo = 0.0, hi = 1.0, u = t
    for _ in 0..<30 { u = (lo + hi) / 2; if b(x1, x2, u) < t { lo = u } else { hi = u } }
    return b(y1, y2, u)
}

/// Estado de uma palavra `e` segundos depois de entrar.
private struct StyleWordPose {
    let opacity: Double, rise: Double, blur: Double, scale: Double
    init(_ e: Double, hero: Bool) {
        guard e > 0 else { opacity = 0; rise = 1; blur = 1; scale = hero ? 1.08 : 1; return }
        let move = styleEase(e / 1.2, 0.22, 1, 0.36, 1)
        opacity = styleEase(e / 0.36, 0.25, 1, 0.5, 1)
        rise = 1 - move
        blur = 1 - styleEase(e / 0.8, 0.22, 1, 0.36, 1)
        scale = hero ? 1.08 - 0.08 * move : 1
    }
}

@MainActor
struct AutoEditStylePicker: View {
    let selectedId: String
    let enabled: Bool
    let onSelect: (String) -> Void

    var body: some View {
        VStack(alignment: .leading, spacing: 0) {
            Text(AureaText.t("autoedit_style"))
                .font(.system(size: 12, weight: .semibold)).foregroundColor(AureaColors.muted)
                .padding(.leading, 20).padding(.top, 14).padding(.bottom, 4)
            ScrollView(.horizontal, showsIndicators: false) {
                HStack(spacing: 10) {
                    ForEach(autoEditStyles) { style in
                        let active = style.id == selectedId
                        let name = AureaText.t(style.key)
                        Button { onSelect(style.id) } label: {
                            VStack(spacing: 6) {
                                Style1Preview(active: active, animate: enabled)
                                Text(name).font(.system(size: 12, weight: .semibold))
                                    .foregroundColor(active ? AureaColors.text : AureaColors.muted)
                            }
                        }
                        .buttonStyle(AureaPressStyle(shrink: 0.97))
                        .disabled(!enabled)
                        .accessibilityElement(children: .ignore)
                        .accessibilityLabel(name)
                        .accessibilityAddTraits(active ? [.isButton, .isSelected] : [.isButton])
                        .accessibilityIdentifier("autoedit.style.\(style.id)")
                    }
                }
                .padding(.horizontal, 16).padding(.vertical, 6)
            }
            .accessibilityIdentifier("autoedit.styles")
        }
    }
}

/// Miniatura viva do Estilo 1: em cima, destaque e embaixo entram no tempo, em laço.
private struct Style1Preview: View {
    @Environment(\.accessibilityReduceMotion) private var reduceMotion
    let active: Bool
    let animate: Bool
    @State private var started = Date()
    private let loop = 3.0

    var body: some View {
        SwiftUI.TimelineView(.animation(paused: reduceMotion || !animate)) { context in
            let t = reduceMotion || !animate ? loop : context.date.timeIntervalSince(started).truncatingRemainder(dividingBy: loop)
            // No tempo da fala da referência: em cima, destaque 0,45 s depois, embaixo 0,7 s.
            let a = StyleWordPose(t - 0.25, hero: false), b = StyleWordPose(t - 0.70, hero: true), c = StyleWordPose(t - 0.95, hero: false)
            ZStack {
                LinearGradient(colors: [Color(red: 0.22, green: 0.26, blue: 0.31), Color(red: 0.08, green: 0.09, blue: 0.11)],
                               startPoint: .top, endPoint: .bottom)
                VStack(alignment: .leading, spacing: 0) {
                    Text(AureaText.t("autoedit_style1_top")).font(StyleFonts.font("Montserrat-SemiBold", 8))
                        .blur(radius: a.blur * 1.2).opacity(a.opacity).offset(y: a.rise * 6)
                    Text(AureaText.t("autoedit_style1_hero")).font(StyleFonts.font("Montserrat-Bold", 15)).lineLimit(1)
                        .blur(radius: b.blur * 3).opacity(b.opacity).scaleEffect(b.scale).offset(y: b.rise * 6)
                    HStack { Spacer(minLength: 0); Text(AureaText.t("autoedit_style1_bottom")).font(StyleFonts.font("Montserrat-SemiBold", 8)) }
                        .blur(radius: c.blur * 1.2).opacity(c.opacity).offset(y: c.rise * 6)
                }
                .foregroundColor(.white)
                .fixedSize()
                .padding(.horizontal, 8)
            }
        }
        .frame(width: 96, height: 140)
        .clipShape(RoundedRectangle(cornerRadius: 12))
        .overlay(RoundedRectangle(cornerRadius: 12).stroke(active ? AureaColors.accent : Color.clear, lineWidth: 2))
        .accessibilityHidden(true)
    }
}

// =============================================================================
// 1.2.0 Biblioteca de edits: edits de LETRA aplicados à música que o usuário
// escolhe. A letra vem do Whisper do aparelho (nada sai do aparelho); a
// montagem é do motor (Engine::lyric_edit). Par do Android: autoedit/LyricEdits.kt.
// =============================================================================

/// Um edit da biblioteca (o id é o do motor, autoedit/LyricEdit.hpp).
struct LyricEditTemplate: Identifiable { let id: String; let title: String; let description: String }
let lyricEditTemplates = [LyricEditTemplate(id: "tipografia", title: "edits_tipografia", description: "edits_tipografia_desc")]

final class LyricEditState: ObservableObject {
    private static let languageKey = "aurea.edits.lyricLanguage"
    @Published var edit = lyricEditTemplates[0].id
    @Published private(set) var language = LyricEditState.initialLanguage()
    /// Letra colada (a letra ou a tradução); vazia = as palavras ouvidas.
    @Published var lyrics = ""
    @Published private(set) var running = false
    /// true ouvindo a letra; false montando.
    @Published private(set) var listening = false
    @Published private(set) var percent = 0
    @Published private(set) var error: String?
    private var task: Task<Void, Never>?
    /// Home › Edit de música: abre a folha na 1ª música do projeto criado agora.
    private var armedAt: Date?

    /// Música: idioma automático por padrão (a música costuma ser de outro idioma que o do aparelho).
    private static func initialLanguage() -> String {
        guard let saved = UserDefaults.standard.string(forKey: languageKey) else { return "" }
        return CaptionLanguages.canonicalCode(saved) ?? ""
    }

    func selectLanguage(_ code: String) {
        language = CaptionLanguages.canonicalCode(code) ?? ""
        UserDefaults.standard.set(language, forKey: Self.languageKey)
    }

    @MainActor func open(_ layer: Int64, model: AureaModel) {
        guard !running else { return }
        error = nil; percent = 0
        model.lyricEditTarget = layer
    }

    @MainActor func close(model: AureaModel) {
        if running { cancel(model: model) }
        model.lyricEditTarget = nil
    }

    func arm() { armedAt = Date() }

    /// Chamado quando as camadas mudam: a música importada pela Home abre a folha.
    @MainActor func onLayers(model: AureaModel) {
        guard let at = armedAt else { return }
        if Date().timeIntervalSince(at) > 180 { armedAt = nil; return }
        if let music = model.layers.first(where: { $0.kind == 3 }) { armedAt = nil; open(music.id, model: model) }
    }

    @MainActor func cancel(model: AureaModel) {
        task?.cancel()
        _ = model.engine.captionProgress(true)
    }

    @MainActor func start(model: AureaModel) {
        guard let layer = model.lyricEditTarget, !running else { return }
        running = true; listening = true; error = nil; percent = 0
        let lang = language, editId = edit, engine = model.engine
        let pasted = lyrics.trimmingCharacters(in: .whitespacesAndNewlines)
        let label = AureaText.t(lyricEditTemplates.first(where: { $0.id == editId })?.title ?? "edits_tipografia")
        task = Task { @MainActor in
            defer { running = false; listening = false }
            do {
                let words = try await transcribe(layer: layer, language: lang, engine: engine)
                try Task.checkCancellation()
                guard !words.isEmpty else { error = AureaText.t("edits_no_words"); return }
                listening = false
                var body: [String: Any] = [
                    "edit": editId, "language": lang.isEmpty ? "pt" : lang, "label": label,
                    "seed": Int(Date().timeIntervalSince1970) & 0x7fffffff,
                    "words": words.map { w -> [String: Any] in ["text": w.word, "start": w.start, "end": w.end] },
                ]
                if !pasted.isEmpty { body["lyrics"] = pasted }
                guard let data = try? JSONSerialization.data(withJSONObject: body), let request = String(data: data, encoding: .utf8) else {
                    error = AureaText.t("edits_failed"); return
                }
                let raw = await Task.detached(priority: .userInitiated) { engine.lyricEdit(layer, request: request) }.value
                let result = (try? JSONSerialization.jsonObject(with: Data(raw.utf8))) as? [String: Any]
                if let result, (result["ok"] as? Bool) == true {
                    running = false
                    model.lyricEditTarget = nil
                    if model.status.playing != 0 { model.pause() }
                    model.refreshModel(force: true)
                    let id = (result["layer"] as? NSNumber)?.int64Value ?? 0
                    if id != 0 { model.select(layerId: id, openOptions: false) }
                    model.toast = AureaText.t("edits_done")
                } else {
                    switch result?["error"] as? String ?? "" {
                    case "words": error = AureaText.t("edits_no_words")
                    case "layer": error = AureaText.t("edits_need_music")
                    default: error = AureaText.t("edits_failed")
                    }
                }
            } catch is CancellationError {
                error = AureaText.t("autoedit_cancelled")
            } catch {
                self.error = AureaText.t("edits_failed")
            }
        }
    }

    /// Whisper local (o mesmo modelo das legendas), em segundos da mídia.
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
                try engine.transcribeLyrics(layer, model: modelFile.path, language: language, hint: "").compactMap(CaptionWord.init)
            }.value
        } onCancel: { _ = engine.captionProgress(true) }
    }
}

/// A apresentação da folha no editor (e a música que a Home acabou de importar).
struct LyricEditsPresentation: ViewModifier {
    @ObservedObject var model: AureaModel
    func body(content: Content) -> some View {
        content
            .background(Color.clear.sheet(isPresented: Binding(get: { model.lyricEditTarget != nil },
                                                               set: { if !$0 { model.lyricEdits.close(model: model) } })) {
                LyricEditsSheet(state: model.lyricEdits).environmentObject(model).presentationDetents([.large])
            })
            .onChange(of: model.layers.first(where: { $0.kind == 3 })?.id) { _ in model.lyricEdits.onLayers(model: model) }
    }
}

struct LyricEditsSheet: View {
    @EnvironmentObject private var model: AureaModel
    @ObservedObject var state: LyricEditState

    var body: some View {
        ScrollView {
            VStack(alignment: .leading, spacing: 0) {
                Text(AureaText.t("edits_title"))
                    .font(.system(size: 17, weight: .semibold)).foregroundColor(AureaColors.text)
                    .accessibilityAddTraits(.isHeader)
                    .padding(.horizontal, 20).padding(.top, 14)
                Text(AureaText.t("edits_subtitle"))
                    .font(.system(size: 12)).foregroundColor(AureaColors.muted)
                    .padding(.horizontal, 20).padding(.vertical, 4)
                HStack(spacing: 12) {
                    ForEach(lyricEditTemplates) { template in
                        templateCard(template)
                    }
                    Spacer(minLength: 0)
                }
                .padding(.horizontal, 16).padding(.vertical, 10)
                CaptionSpeechLanguagePicker(language: state.language, enabled: !state.running,
                                            label: AureaText.t("edits_language"), onPick: state.selectLanguage)
                    .padding(.horizontal, 20)
                    .accessibilityIdentifier("edits.language")
                lyricsField
                status.padding(.top, 10)
                buttons
            }
            .padding(.bottom, 16)
        }
        .background(AureaColors.editorPanel.ignoresSafeArea())
        .accessibilityIdentifier("edits.sheet")
    }

    private var lyricsField: some View {
        VStack(alignment: .leading, spacing: 4) {
            Text(AureaText.t("edits_lyrics")).font(.system(size: 12, weight: .semibold)).foregroundColor(AureaColors.muted)
            ZStack(alignment: .topLeading) {
                if state.lyrics.isEmpty {
                    Text(AureaText.t("edits_lyrics_hint")).font(.system(size: 12)).foregroundColor(AureaColors.muted)
                        .padding(.horizontal, 5).padding(.vertical, 8)
                }
                TextEditor(text: Binding(get: { state.lyrics }, set: { state.lyrics = String($0.prefix(20000)) }))
                    .font(.system(size: 14)).foregroundColor(AureaColors.text)
                    .scrollContentBackground(.hidden)
                    .frame(minHeight: 72, maxHeight: 140)
                    .disabled(state.running)
            }
            .padding(6)
            .background(RoundedRectangle(cornerRadius: 10).stroke(AureaColors.muted.opacity(0.5), lineWidth: 1))
            .accessibilityElement(children: .contain)
            .accessibilityLabel(AureaText.t("edits_lyrics"))
            .accessibilityIdentifier("edits.lyrics")
        }
        .padding(.horizontal, 20).padding(.top, 12)
    }

    private func templateCard(_ template: LyricEditTemplate) -> some View {
        let active = template.id == state.edit
        return Button { state.edit = template.id } label: {
            VStack(alignment: .leading, spacing: 4) {
                TipografiaPreview(active: active, enabled: !state.running)
                Text(AureaText.t(template.title)).font(.system(size: 13, weight: .semibold))
                    .foregroundColor(active ? AureaColors.text : AureaColors.muted)
                Text(AureaText.t(template.description)).font(.system(size: 11)).foregroundColor(AureaColors.muted)
                    .fixedSize(horizontal: false, vertical: true)
            }
            .frame(width: 176, alignment: .leading)
            .contentShape(Rectangle())
        }
        .buttonStyle(AureaPressStyle(shrink: 0.97))
        .disabled(state.running)
        .accessibilityElement(children: .combine)
        .accessibilityLabel("\(AureaText.t(template.title)). \(AureaText.t(template.description))")
        .accessibilityAddTraits(active ? [.isSelected] : [])
        .accessibilityIdentifier("edits.template.\(template.id)")
    }

    @ViewBuilder private var status: some View {
        if state.running {
            let label = AureaText.t(state.listening ? "edits_listening" : "edits_building")
            VStack(alignment: .leading, spacing: 6) {
                Text(state.listening ? "\(label) · \(state.percent)%" : label).font(.system(size: 13)).foregroundColor(AureaColors.text)
                if state.listening { ProgressView(value: Double(state.percent), total: 100).tint(AureaColors.accent) }
                else { ProgressView().progressViewStyle(.linear).tint(AureaColors.accent) }
            }
            .padding(.horizontal, 20).padding(.vertical, 6)
            .accessibilityElement(children: .combine)
            .accessibilityIdentifier("edits.progress")
        }
        if let error = state.error {
            Text(error).font(.system(size: 13)).foregroundColor(AureaColors.warning)
                .padding(.horizontal, 20).padding(.vertical, 6)
                .accessibilityIdentifier("edits.error")
        }
    }

    private var buttons: some View {
        HStack(spacing: 10) {
            if state.running {
                actionButton("autoedit_cancel", "edits.cancel", primary: false) { state.cancel(model: model) }
            } else {
                actionButton("autoedit_close", "edits.close", primary: false) { state.close(model: model) }
                actionButton("edits_apply", "edits.start", primary: true) { state.start(model: model) }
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

/// Fontes do edit Tipografia (Fonts/, OFL) registradas para a miniatura.
private enum LyricFonts {
    static let ready: Bool = {
        for name in ["BarlowSemiCondensed-Regular", "GreatVibes-Regular"] {
            guard let url = Bundle.main.url(forResource: name, withExtension: "ttf", subdirectory: "Fonts") else { continue }
            CTFontManagerRegisterFontsForURL(url as CFURL, .process, nil)
        }
        return true
    }()
    static func font(_ name: String, _ size: CGFloat) -> Font {
        _ = ready
        return UIFont(name: name, size: size) != nil ? .custom(name, size: size) : .system(size: size)
    }
}

/// Miniatura viva da Tipografia (16:9), no tempo da referência: "era" no claro,
/// "dezembro" no preto, o destaque digitado letra a letra com o fundo trocando a
/// cada letra e o zoom de entrada quando completa; o claro tremula.
private struct TipografiaPreview: View {
    let active: Bool
    let enabled: Bool
    @Environment(\.accessibilityReduceMotion) private var reduceMotion
    @State private var start = Date()

    var body: some View {
        SwiftUI.TimelineView(.animation(paused: reduceMotion || !enabled)) { context in
            TipografiaFrame(t: (reduceMotion || !enabled) ? 3.2 : context.date.timeIntervalSince(start).truncatingRemainder(dividingBy: 3.2))
        }
        .frame(width: 176, height: 99)
        .clipShape(RoundedRectangle(cornerRadius: 12))
        .overlay(RoundedRectangle(cornerRadius: 12).stroke(active ? AureaColors.accent : Color.clear, lineWidth: 2))
        .accessibilityHidden(true)
    }
}

private struct TipografiaFrame: View {
    let t: Double

    var body: some View {
        let small = AureaText.t("edits_preview_small")
        let hero = AureaText.t("edits_preview_hero")
        let shownSmall = t < 0.3 ? "" : (t < 0.6 ? String(small.split(separator: " ").first ?? "") : small)
        let letters = hero.count
        let typed = t < 0.9 ? 0 : max(1, min(letters, Int((t - 0.9) / 0.6 * Double(letters))))
        let shownHero = String(hero.prefix(typed))
        let step = t < 0.3 ? 0 : (t < 0.6 ? 1 : 2 + typed)
        let light = step % 2 == 1
        let frameIndex = Int(t * 30)
        let gray: Double = light ? 0.62 + 0.3 * Double((frameIndex * 7919) % 97) / 97.0 : 0
        let ink = light ? Color(white: 0.04) : Color(white: 0.8)
        let punch: Double = t >= 1.5 ? max(1, 4 - (t - 1.5) / 0.1 * 3) : 1
        return ZStack {
            Color(white: gray)
            if !shownHero.isEmpty {
                Text(shownHero).font(LyricFonts.font("GreatVibes-Regular", 34)).foregroundColor(ink).lineLimit(1)
                    .scaleEffect(punch).offset(y: 6)
            }
            if !shownSmall.isEmpty {
                Text(shownSmall).font(LyricFonts.font("BarlowSemiCondensed-Regular", 11)).foregroundColor(ink).lineLimit(1)
                    .offset(y: shownHero.isEmpty ? 0 : -6)
            }
        }
    }
}

// =============================================================================
// Model Edit by Aurea (aba Modelos) e AureaEdita (botão do editor): o estilo
// medido de uma edit — rampa de velocidade por batida, zoom alternando, chicote
// com borrão e queda de exposição no corte, cor que alterna, Motion Tile, RGB no
// tempo numa camada de ajuste e o AureaEnchance opcional (Hyper). As regras e a
// montagem moram no motor (Engine::model_edit, um passo de desfazer); a tela só
// escolhe as opções e pede. Par do Android: autoedit/ModelEdit.kt e o cartão de
// community/TemplatesScreen.kt, com as mesmas chaves (modeledit_*, aureaedita_*) e
// identificadores ("models.modelEdit", "models.use.modelEdit", "editor.aureaEdita",
// "studio.aureaEdita", "aureaEdita.sheet/.card/.beats/.toggle.*/.apply").
// =============================================================================

/// O efeito pago que o pedido liga com "enchance" (o portão é o do efeito).
let modelEditEnchanceType = "aurea.hyper.enchance"

/// As opções da folha do AureaEdita (= campos do pedido ao motor).
struct AureaEditaOptions: Equatable {
    var enchance = false
    var motionTile = true
    var rgbTime = true
    var muteClips = true
}

@MainActor
final class ModelEditState: ObservableObject {
    @Published var options = AureaEditaOptions()
    @Published private(set) var running = false
    /// true = montando pela aba Modelos (projeto novo); false = AureaEdita no editor.
    @Published private(set) var fromModels = false
    /// A frase do alerta de erro (nil = sem alerta).
    @Published var error: String?
    private var task: Task<Void, Never>?

    /// AureaEnchance é recurso Hyper pago: a interface decide (o motor só obedece ao pedido).
    static var enchanceLocked: Bool { HyperEffectGate.locked(typeId: fxEffectTypeId(modelEditEnchanceType)) }

    /// Abre a folha do AureaEdita. "Silenciar o som dos clipes" nasce ligado só com camada de áudio.
    func open(model: AureaModel) {
        guard !running else { return }
        error = nil
        options.muteClips = model.layers.contains { $0.kind == 3 }
        if Self.enchanceLocked { options.enchance = false }
        model.aureaEditaOpen = true
    }

    func close(model: AureaModel) {
        guard !running else { return }
        model.aureaEditaOpen = false
    }

    /// AureaEdita: os clipes ficam como estão e os cortes são puxados para a batida.
    func apply(model: AureaModel) {
        guard !running else { return }
        let o = options
        let body: [String: Any] = ["arrange": false, "enchance": o.enchance && !Self.enchanceLocked,
                                   "motionTile": o.motionTile, "rgbTime": o.rgbTime, "muteClips": o.muteClips]
        running = true; fromModels = false; error = nil
        task = Task { @MainActor in
            defer { running = false }
            if await perform(model: model, body: body, doneKey: "aureaedita_done") { model.aureaEditaOpen = false }
        }
    }

    /// Model Edit by Aurea (aba Modelos): projeto novo 1080×1440 a 30 qps, a música (se houver)
    /// e os clipes na ordem escolhida; os clipes viram voltas de 4 batidas em ciclo.
    func create(model: AureaModel, clips: [URL], music: URL?) {
        guard !running, !clips.isEmpty else { return }
        let hyper = !Self.enchanceLocked
        guard model.newProject(width: 1080, height: 1440, fps: 30, title: AureaText.t("modeledit_title")) else { return }
        running = true; fromModels = true; error = nil
        let generation = model.projectGeneration
        var items: [(URL, Bool)] = []
        if let music { items.append((music, false)) }
        items += clips.map { ($0, true) }
        model.importMediaBatch(items)
        task = Task { @MainActor in
            defer { running = false }
            // A importação (e a gravação que vem depois dela) corre na fila de mídia: espera as duas.
            while model.importingMedia || model.projectOperationsBusy {
                try? await Task.sleep(nanoseconds: 120_000_000)
                guard model.projectGeneration == generation else { return }
            }
            guard model.projectGeneration == generation else { return }
            let imported = model.lastImportResult.imported
            let videos = model.layers.filter { $0.kind == 1 }.count
            guard imported > 0, videos > 0 else { error = AureaText.t("modeledit_failed_generic"); return }
            let hasMusic = model.layers.contains { $0.kind == 3 }
            let body: [String: Any] = ["arrange": true, "blocks": max(4, clips.count), "enchance": hyper, "muteClips": hasMusic]
            if await perform(model: model, body: body, doneKey: "modeledit_done") {
                _ = model.saveProject(writeThumbnail: false)
            }
        }
    }

    /// Manda o pedido ao motor fora da thread principal e atualiza o editor (o mesmo do AutoEdit).
    private func perform(model: AureaModel, body: [String: Any], doneKey: String) async -> Bool {
        guard let data = try? JSONSerialization.data(withJSONObject: body), let request = String(data: data, encoding: .utf8) else {
            error = AureaText.t("modeledit_failed_generic"); return false
        }
        if model.status.playing != 0 { model.pause() }
        let engine = model.engine
        let raw = await Task.detached(priority: .userInitiated) { engine.modelEdit(request) }.value
        let result = (try? JSONSerialization.jsonObject(with: Data(raw.utf8))) as? [String: Any]
        guard let result, (result["ok"] as? Bool) == true else {
            let message = (result?["message"] as? String) ?? ""
            error = message.isEmpty ? AureaText.t("modeledit_failed_generic") : AureaText.t("modeledit_failed", message)
            return false
        }
        model.refreshModel(force: true)
        model.seek(toFrame: 0)
        let clips = (result["clips"] as? NSNumber)?.intValue ?? 0
        let bpm = Int(((result["bpm"] as? NSNumber)?.doubleValue ?? 0).rounded())
        model.toast = AureaText.t(doneKey, clips, bpm)
        return true
    }
}

/// A folha do AureaEdita, o aviso "montando" do Model Edit e o alerta de erro, no editor
/// (a Composição e a Edição/Studio estão dentro dele).
struct AureaEditaPresentation: ViewModifier {
    @ObservedObject var model: AureaModel
    @ObservedObject var state: ModelEditState
    func body(content: Content) -> some View {
        content
            .background(Color.clear.sheet(isPresented: Binding(get: { model.aureaEditaOpen },
                                                               set: { if !$0 { state.close(model: model) } })) {
                AureaEditaSheet(state: state).environmentObject(model).presentationDetents([.medium, .large])
            })
            .overlay { if state.running && state.fromModels { ModelEditBusy() } }
            .alert(AureaText.t(state.fromModels ? "modeledit_title" : "aureaedita_title"),
                   isPresented: Binding(get: { state.error != nil && !model.aureaEditaOpen }, set: { if !$0 { state.error = nil } })) {
                Button(AureaText.t("common_ok"), role: .cancel) { state.error = nil }
            } message: { Text(state.error ?? "") }
    }
}

/// O Model Edit montando: o editor fica coberto até o motor responder.
private struct ModelEditBusy: View {
    var body: some View {
        ZStack {
            Color.black.opacity(0.45).ignoresSafeArea()
            VStack(spacing: 12) {
                ProgressView().tint(AureaColors.accent)
                Text(AureaText.t("modeledit_building")).font(.aurea(size: 14, weight: .semibold)).foregroundStyle(AureaColors.text)
                    .multilineTextAlignment(.center)
            }
            .padding(22)
            .background(AureaColors.editorPanel, in: RoundedRectangle(cornerRadius: 14))
            .accessibilityElement(children: .combine)
            .accessibilityAddTraits(.isModal)
            .accessibilityIdentifier("models.modelEdit.progress")
        }
    }
}

/// A folha "AureaEdita" no padrão dos parâmetros (cartões que recolhem e linhas de 52).
struct AureaEditaSheet: View {
    @EnvironmentObject private var model: AureaModel
    @ObservedObject var state: ModelEditState
    /// Relê o cadeado do AureaEnchance quando a assinatura muda (compra no paywall).
    @ObservedObject private var entitlements = HyperEntitlements.shared
    @State private var paywall: PaidItem?

    var body: some View {
        let locked = ModelEditState.enchanceLocked
        let beats = model.markerFrames.count
        ScrollView {
            VStack(alignment: .leading, spacing: 0) {
                HStack(spacing: 8) {
                    CupertinoGlyph.text(CupertinoGlyph.WandStars, size: 18, color: AureaColors.accent).accessibilityHidden(true)
                    Text(AureaText.t("aureaedita_title")).font(.aurea(size: 17, weight: .semibold)).foregroundStyle(AureaColors.text)
                        .accessibilityAddTraits(.isHeader)
                    Spacer(minLength: 0)
                }
                .padding(.horizontal, 6).padding(.top, 16).padding(.bottom, 4)
                AmNote(text: AureaText.t("aureaedita_intro"))
                    .accessibilityIdentifier("aureaEdita.intro")
                AmCard(AureaText.t("aureaedita_options"), id: "aureaEdita.card") {
                    AmNote(text: beats > 0 ? AureaText.t("aureaedita_beats", beats) : AureaText.t("aureaedita_no_beats"),
                           color: beats > 0 ? AureaColors.accent : AureaColors.fxTipText)
                        .accessibilityIdentifier("aureaEdita.beats")
                    if locked {
                        // Sem o acesso: o cadeado e o paywall de sempre (a assinatura do efeito ou o AureaHyper).
                        AmNavRow(glyph: CupertinoGlyph.LockFill, label: AureaText.t("aureaedita_enchance"), tag: "aureaEdita.toggle.enchance",
                                 enabled: !state.running) {
                            paywall = PaidItem.effect(fxEffectTypeId(modelEditEnchanceType), name: "AureaEnchance")
                        }
                        AmNote(text: AureaText.t("aureaedita_locked"), color: AureaColors.fxTipText)
                    } else {
                        AmToggleRow(label: AureaText.t("aureaedita_enchance"), on: state.options.enchance, id: "aureaEdita.toggle.enchance",
                                    enabled: !state.running) { state.options.enchance = $0 }
                    }
                    AmToggleRow(label: AureaText.t("aureaedita_motion_tile"), on: state.options.motionTile, id: "aureaEdita.toggle.motionTile",
                                enabled: !state.running) { state.options.motionTile = $0 }
                    AmToggleRow(label: AureaText.t("aureaedita_rgb_time"), on: state.options.rgbTime, id: "aureaEdita.toggle.rgbTime",
                                enabled: !state.running) { state.options.rgbTime = $0 }
                    AmToggleRow(label: AureaText.t("aureaedita_mute"), on: state.options.muteClips, id: "aureaEdita.toggle.mute",
                                enabled: !state.running) { state.options.muteClips = $0 }
                }
                if state.running {
                    HStack(spacing: 10) {
                        ProgressView().tint(AureaColors.accent)
                        Text(AureaText.t("aureaedita_applying")).font(.aurea(size: 13)).foregroundStyle(AureaColors.text)
                    }
                    .padding(.horizontal, AmMetrics.inset).padding(.top, 14)
                    .accessibilityElement(children: .combine)
                    .accessibilityIdentifier("aureaEdita.progress")
                }
                HStack(spacing: 10) {
                    button("autoedit_close", "aureaEdita.close", primary: false, enabled: !state.running) { state.close(model: model) }
                    button("aureaedita_apply", "aureaEdita.apply", primary: true, enabled: !state.running) {
                        state.apply(model: model)
                    }
                }
                .padding(.top, 14)
            }
            .padding(.horizontal, 10).padding(.bottom, 16)
        }
        .background(AureaColors.fxPanel.ignoresSafeArea())
        .amParams(true)
        .interactiveDismissDisabled(state.running)
        .sheet(item: $paywall) { item in PaywallSheet(item: item) { paywall = nil } }
        .alert(AureaText.t("aureaedita_title"), isPresented: Binding(get: { state.error != nil }, set: { if !$0 { state.error = nil } })) {
            Button(AureaText.t("common_ok"), role: .cancel) { state.error = nil }
        } message: { Text(state.error ?? "") }
        .accessibilityIdentifier("aureaEdita.sheet")
    }

    private func button(_ key: String, _ id: String, primary: Bool, enabled: Bool, action: @escaping () -> Void) -> some View {
        Button(action: action) {
            Text(AureaText.t(key)).font(.system(size: 15, weight: .semibold))
                .foregroundColor(primary ? AureaColors.onAccent : AureaColors.text)
                .frame(maxWidth: .infinity, minHeight: 46)
                .background(RoundedRectangle(cornerRadius: 12).fill(primary ? AureaColors.accent : AureaColors.chip))
                .opacity(enabled ? 1 : 0.45)
                .contentShape(Rectangle())
        }
        .buttonStyle(AureaPressStyle(shrink: 1))
        .disabled(!enabled)
        .accessibilityLabel(AureaText.t(key))
        .accessibilityIdentifier(id)
    }
}
