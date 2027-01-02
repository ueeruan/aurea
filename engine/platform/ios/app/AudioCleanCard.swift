import SwiftUI

/// Uma limpeza em andamento na camada `layer`; `split` = separar voz e música.
struct AudioCleanJob: Equatable {
    let id = UUID()
    let layer: Int64
    let split: Bool
    let denoise: Float
    let voice: Float
    var progress: Float = 0
}

extension AureaModel {
    /// Remove o ruído e melhora a voz (0..1 cada). Os dois em 0 voltam ao som original na hora.
    /// Par do `EditorStore.cleanLayerAudio`.
    func cleanLayerAudio(_ layer: Int64, denoise: Float, voice: Float) {
        if denoise <= 0 && voice <= 0 {
            guard started, audioClean == nil else { return }
            let code = Int(engine.cleanLayerAudio(layer, denoise: 0, voice: 0, folder: ""))
            refreshModel(force: true)
            if code != 0 { toast = AureaModel.projectFileError(code) }
            return
        }
        runAudioClean(AudioCleanJob(layer: layer, split: false, denoise: denoise, voice: voice), done: "aclean_done") { engine, folder in
            Int(engine.cleanLayerAudio(layer, denoise: denoise, voice: voice, folder: folder))
        }
    }

    /// Voz e instrumental em duas camadas; o som original fica mudo. Um desfazer.
    func splitLayerVoice(_ layer: Int64) {
        let voiceName = AureaText.t("aclean_layer_voice"), musicName = AureaText.t("aclean_layer_music")
        runAudioClean(AudioCleanJob(layer: layer, split: true, denoise: 0, voice: 0), done: "aclean_split_done") { engine, folder in
            Int(engine.splitLayerVoice(layer, folder: folder, voiceName: voiceName, musicName: musicName))
        }
    }

    func cancelAudioClean() {
        if audioClean != nil { _ = engine.audioCleanProgress(true) }
    }

    /// Fora da fila de mídia: um som longo leva minutos e importar ou salvar não pode esperar.
    private func runAudioClean(_ job: AudioCleanJob, done: String, work: @escaping @Sendable (AureaEngine, String) -> Int) {
        guard started, !importingMedia, !exporting, audioClean == nil else { return }
        let project = projectGeneration
        audioClean = job
        pollAudioClean(job.id, project: project)
        let native = engine
        let folder = AureaPaths.media
        DispatchQueue.global(qos: .utility).async { [weak self] in
            AureaPaths.ensureDirectories()
            let code = work(native, folder.path)
            DispatchQueue.main.async {
                guard let self else { return }
                if self.audioClean?.id == job.id { self.audioClean = nil }
                guard self.started, self.projectGeneration == project else { return }
                self.refreshModel(force: true)
                self.toast = code == 0 ? AureaText.t(done) : AureaModel.projectFileError(code)
                if code == 0 { _ = self.saveProject(writeThumbnail: false) }
            }
        }
    }

    private func pollAudioClean(_ id: UUID, project: UUID) {
        DispatchQueue.main.asyncAfter(deadline: .now() + 0.2) { [weak self] in
            guard let self, self.audioClean?.id == id else { return }
            // Outro projeto aberto: o resultado não serve mais.
            let now = self.engine.audioCleanProgress(self.projectGeneration != project)
            if now >= 0 { self.audioClean?.progress = min(1, now) }
            self.pollAudioClean(id, project: project)
        }
    }
}

/// Limpar o som da camada: remover ruído, melhorar a voz e separar a voz da música. O motor
/// (`Engine::clean_layer_audio` / `split_layer_voice`) faz fora da main; soltar a régua aplica,
/// desligar volta ao original na hora. Par do Android: AudioCleanCard.kt.
struct AudioCleanCard: View {
    @EnvironmentObject private var model: AureaModel
    let layer: Int64
    let tag: String
    @State private var row = ""
    /// O valor da régua enquanto o dedo arrasta (nil = o que está aplicado ou pedido), 0..100.
    @State private var dragged: Float?

    /// Onde cada ajuste começa ao ligar.
    private static let start: Float = 70

    private var locked: Bool { model.editingLayers.first { $0.id == layer }?.locked == true }

    var body: some View {
        let job = model.audioClean
        let state = model.engine.audioCleanState(layer).map(\.floatValue)
        // Com o trabalho andando a tela mostra o que foi pedido, não o que ainda toca.
        let asked = job.flatMap { $0.layer == layer && !$0.split ? $0 : nil }
        let denoise = (asked?.denoise ?? (state.count == 3 ? state[0] : 0)) * 100
        let voice = (asked?.voice ?? (state.count == 3 ? state[1] : 0)) * 100
        let free = job == nil && !locked
        AmCard(AureaText.t("aclean_title"), id: tag + ".card") {
            tool("denoise", "aclean_denoise", denoise, free: free) { apply($0, voice) }
            tool("voice", "aclean_voice", voice, free: free) { apply(denoise, $0) }
            if let job {
                AmNavRow(glyph: CupertinoGlyph.Mic,
                         label: AureaText.t(job.split ? "aclean_splitting" : "aclean_working", Int((job.progress * 100).rounded())),
                         tag: tag + ".cancel", value: AureaText.t("aclean_cancel"), chevron: false) { model.cancelAudioClean() }
                    .accessibilityAddTraits(.updatesFrequently)
            } else {
                if state.count == 3 && state[2] > 0 {
                    AmNavRow(glyph: CupertinoGlyph.Mic, label: AureaText.t("aclean_refresh"), tag: tag + ".refresh", enabled: free, chevron: false) {
                        apply(denoise, voice)
                    }
                }
                AmNavRow(glyph: CupertinoGlyph.Mic, label: AureaText.t("aclean_split"), tag: tag + ".split", enabled: free, chevron: false) {
                    model.splitLayerVoice(layer)
                }
            }
        }
        .amParams(true)
        .accessibilityIdentifier(tag)
    }

    private func apply(_ denoise: Float, _ voice: Float) {
        model.cleanLayerAudio(layer, denoise: denoise / 100, voice: voice / 100)
    }

    @ViewBuilder private func tool(_ id: String, _ key: String, _ value: Float, free: Bool, set: @escaping (Float) -> Void) -> some View {
        let label = AureaText.t(key)
        AmToggleRow(label: label, on: value > 0, id: "\(tag).\(id).on", enabled: free) { set($0 ? Self.start : 0) }
        if value > 0 {
            let shown = row == id ? dragged ?? value : value
            AmRuler(label: AureaText.t("aclean_amount"), value: shown, step: 0.4, range: 1...100,
                    text: comUnidade(numeroPtBr(shown, casas: 0), "%"), reset: Self.start,
                    selected: row == id, enabled: free, identifier: "\(tag).\(id)", spokenName: label,
                    onSelect: { row = id }, onBegin: { row = id; dragged = value }, onValue: { row = id; dragged = $0 },
                    onEnd: {
                        let v = dragged
                        dragged = nil
                        if let v, v != value { set(v) }
                    },
                    onKeypad: {
                        model.numericKeypad = KeypadRequest(title: label, value: value, unit: "%", min: 1, max: 100, decimals: 0) { set($0) }
                    },
                    onReset: { set(Self.start) })
        }
    }
}
