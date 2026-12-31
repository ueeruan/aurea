// =============================================================================
//  Aurea / platform / ios / app / CutAdd.swift
//
//  AUREACUT · o que entra no vídeo: mídia, som, voz, figurinha, legenda; e o
//  formato, o fundo e os ajustes do projeto (par do cut/CutAdd.kt).
// =============================================================================
import SwiftUI
import UIKit
import Photos
import UniformTypeIdentifiers

// --- Fotos e vídeos ---------------------------------------------------------------------

@MainActor struct CutMediaPanel: View {
    @EnvironmentObject private var model: AureaModel
    @EnvironmentObject private var state: CutState
    @StateObject private var library = OmegaPhotoLibrary()
    let overlay: Bool
    let replace: Int64?
    let done: () -> Void
    @State private var kind = 0
    @State private var chosen: [PHAsset] = []
    @State private var list: Listing?
    @State private var listRun = 0
    @State private var exporting = false

    init(overlay: Bool, replace: Int64?, done: @escaping () -> Void) {
        self.overlay = overlay
        self.replace = replace
        self.done = done
    }

    /// Os índices valem só para o resultado de onde saíram.
    private struct Listing {
        let assets: PHFetchResult<PHAsset>
        let indexes: [Int]
    }

    private var single: Bool { replace != nil }

    var body: some View {
        let title: String = AureaText.t(single ? "ac_tool_replace" : overlay ? "ac_tool_overlay" : "ac_add_media")
        CutPanelFrame(title: title, tag: "media", onDone: done, leading: {
            CutHeadAction(label: AureaText.t("ac_files"), tag: "cut.media.files", action: openFiles)
        }, content: {
            CutTabs(labels: ["ac_all", "ac_videos", "ac_photos"].map { AureaText.t($0) }, selected: kind, tag: "cut.media.kind") { kind = $0 }
            albums
            middle
            if library.granted && !single { addButton }
        })
        .onAppear { library.reload() }
        .onChange(of: library.assets) { _ in arrange() }
        .onChange(of: kind) { _ in arrange() }
    }

    @ViewBuilder private var albums: some View {
        let all: [OmegaAlbum] = library.albums
        if all.count > 2 {
            CutChips(labels: all.map { $0.id.isEmpty ? AureaText.t("ac_all") : $0.title },
                     selected: all.firstIndex { $0.id == library.albumID } ?? 0, tag: "cut.media.album") { library.select(all[$0]) }
                .padding(.horizontal, 14)
        }
    }

    @ViewBuilder private var middle: some View {
        if library.status == .notDetermined {
            Color.clear
        } else if !library.granted {
            VStack(alignment: .leading, spacing: 12) {
                CutNote(AureaText.t("ac_media_permission"))
                CutButton(label: AureaText.t("ac_allow"), tag: "cut.media.allow") { library.manage() }
                CutButton(label: AureaText.t("ac_files"), tag: "cut.media.files2", strong: false, icon: .folder, action: openFiles)
                Spacer(minLength: 0)
            }
            .padding(16)
        } else if let list {
            if list.indexes.isEmpty { CutEmpty(AureaText.t("ac_media_empty")) } else { grid(list) }
        } else {
            Color.clear
        }
    }

    private func grid(_ list: Listing) -> some View {
        ScrollView {
            LazyVGrid(columns: [GridItem(.adaptive(minimum: 92), spacing: 2)], spacing: 2) {
                ForEach(list.indexes, id: \.self) { i in
                    let asset: PHAsset = list.assets.object(at: i)
                    CutMediaCell(asset: asset, order: order(asset), numbered: !single) { tap(asset) }
                }
            }
            .padding(2)
        }
        .accessibilityIdentifier("cut.media.grid")
    }

    private var addButton: some View {
        let label: String = chosen.isEmpty ? AureaText.t("ac_add") : AureaText.t("ac_add_count", chosen.count)
        return CutButton(label: label, tag: "cut.media.add", enabled: !chosen.isEmpty && !exporting) { use(chosen) }
            .padding(.horizontal, 14).padding(.vertical, 8)
    }

    private func order(_ asset: PHAsset) -> Int? { chosen.firstIndex { $0.localIdentifier == asset.localIdentifier } }

    private func tap(_ asset: PHAsset) {
        guard !exporting else { return }
        if single { use([asset]) } else if let at = order(asset) { chosen.remove(at: at) } else { chosen.append(asset) }
    }

    /// Só vídeos ou só fotos: a varredura de uma galeria grande não segura a tela.
    private func arrange() {
        listRun += 1
        guard let assets = library.assets else { list = nil; return }
        guard kind != 0 else { list = Listing(assets: assets, indexes: Array(0..<assets.count)); return }
        let run: Int = listRun
        let wanted: PHAssetMediaType = kind == 1 ? .video : .image
        DispatchQueue.global(qos: .userInitiated).async {
            var found: [Int] = []
            assets.enumerateObjects { asset, i, _ in if asset.mediaType == wanted { found.append(i) } }
            let indexes: [Int] = found
            DispatchQueue.main.async { if listRun == run { list = Listing(assets: assets, indexes: indexes) } }
        }
    }

    private func use(_ assets: [PHAsset]) {
        guard !assets.isEmpty, !exporting else { return }
        exporting = true
        let project: UUID = model.projectGeneration
        OmegaAssetExporter.export(assets) { files in
            Task { @MainActor in
                exporting = false
                guard model.projectGeneration == project else { return }
                let ready: [(URL, Bool)] = files.compactMap { $0 }
                if ready.count < assets.count { model.toast = AureaText.t("msg_nao_consegui_ler_esse_arquivo") }
                guard !ready.isEmpty else { return }
                OmegaMediaRecents.markUsed(assets)
                bring(ready)
            }
        }
    }

    private func openFiles() {
        let project: UUID = model.projectGeneration
        let one: Bool = single
        let types: [UTType] = one ? [.image, .movie] : OmegaPickedMedia.types
        DocumentImportPicker.present(types: types, multiple: !one) { urls in
            Task { @MainActor in
                guard let urls, let first = urls.first, model.projectGeneration == project else { return }
                if one && OmegaPickedMedia.kind(first) == .audio { model.toast = AureaText.t("msg_nao_consegui_ler_esse_arquivo"); return }
                bring(urls.map { ($0, OmegaPickedMedia.kind($0) == .video) })
            }
        }
    }

    private func bring(_ items: [(URL, Bool)]) {
        if let replace, let first = items.first {
            model.replaceMedia(layer: replace, url: first.0, video: first.1)
        } else {
            model.cutImport(items, overlay: overlay)
        }
        state.closeAll()
    }
}

private struct CutMediaCell: View {
    let asset: PHAsset
    /// A ordem do toque é a ordem em que os clipes entram.
    let order: Int?
    let numbered: Bool
    let action: () -> Void

    private var video: Bool { asset.mediaType == .video }
    private var label: String {
        let date: String = asset.creationDate.map { DateFormatter.localizedString(from: $0, dateStyle: .medium, timeStyle: .short) } ?? ""
        let what: String = AureaText.t(video ? "ac_videos" : "ac_photos")
        let length: String = video ? omegaDuration(asset.duration) : ""
        return [what, date, length].filter { !$0.isEmpty }.joined(separator: ", ")
    }

    var body: some View {
        Button(action: action) {
            Color.clear
                .aspectRatio(1, contentMode: .fit)
                .overlay { OmegaAssetThumb(asset: asset) }
                .overlay { if order != nil { Color.black.opacity(0.35).border(AureaColors.accent, width: 2) } }
                .overlay(alignment: .bottomTrailing) { if video { duration } }
                .overlay(alignment: .topTrailing) { if numbered { badge } }
                .clipped()
                .contentShape(Rectangle())
        }
        .buttonStyle(.plain)
        .accessibilityLabel(label)
        .accessibilityAddTraits(order != nil ? .isSelected : [])
        .accessibilityIdentifier("cut.media.item")
    }

    private var duration: some View {
        Text(omegaDuration(asset.duration)).font(.aurea(size: 11, weight: .semibold)).foregroundColor(.white)
            .padding(.horizontal, 4)
            .background(Color.black.opacity(0.5), in: RoundedRectangle(cornerRadius: 4))
            .padding(4)
    }

    private var badge: some View {
        ZStack {
            Circle().fill(order != nil ? AureaColors.accent : Color.black.opacity(0.3))
            Circle().strokeBorder(Color.white, lineWidth: 1.5)
            if let order { Text("\(order + 1)").font(.aurea(size: 11, weight: .bold)).foregroundColor(AureaColors.onAccent) }
        }
        .frame(width: 22, height: 22)
        .padding(5)
    }
}

// --- Som ------------------------------------------------------------------------------------

@MainActor struct CutAudioPanel: View {
    @EnvironmentObject private var model: AureaModel
    @EnvironmentObject private var state: CutState
    @ObservedObject private var preview = OmegaAudioPreview.shared
    let done: () -> Void
    @State private var query = ""
    @State private var list: [OmegaAudioEntry]?

    init(done: @escaping () -> Void) { self.done = done }

    private var wanted: String { fxNormalizeSearch(query.trimmingCharacters(in: .whitespaces)) }
    private var shown: [OmegaAudioEntry] {
        let all: [OmegaAudioEntry] = list ?? []
        let text: String = wanted
        return text.isEmpty ? all : all.filter { fxNormalizeSearch("\($0.title) \($0.artist) \($0.album)").contains(text) }
    }

    var body: some View {
        let entries: [OmegaAudioEntry] = shown
        CutPanelFrame(title: AureaText.t("ac_tool_audio"), tag: "audio", onDone: done) {
            HStack(spacing: 8) {
                CutButton(label: AureaText.t("ac_audio_files"), tag: "cut.audio.files", strong: false, icon: .folder, action: openFiles)
                CutButton(label: AureaText.t("ac_record_voice"), tag: "cut.audio.record", strong: false, icon: .record) {
                    preview.stop()
                    state.open(.voice)
                }
            }
            .padding(.horizontal, 14).padding(.vertical, 4)
            if (list?.count ?? 0) > 8 { CutSearch(text: $query, hint: AureaText.t("ac_search_audio"), tag: "cut.audio.search") }
            if list != nil && entries.isEmpty {
                CutEmpty(AureaText.t(wanted.isEmpty ? "ac_audio_empty" : "ac_nothing_found"))
            } else {
                ScrollView {
                    LazyVStack(spacing: 0) { ForEach(entries) { entry in row(entry) } }
                        .padding(.horizontal, 14).padding(.vertical, 4)
                }
                .accessibilityIdentifier("cut.audio.list")
            }
        }
        .task {
            let found: [OmegaAudioEntry] = await Task.detached(priority: .userInitiated) { OmegaAudioLibrary.load() }.value
            if !Task.isCancelled { list = found }
        }
        .onDisappear { preview.stop() }
    }

    private func row(_ entry: OmegaAudioEntry) -> some View {
        let playing: Bool = preview.playing == entry.url
        let detail: String = [entry.artist, omegaDuration(entry.duration)].filter { !$0.isEmpty }.joined(separator: " · ")
        return HStack(spacing: 0) {
            CutIconButton(icon: playing ? .pause : .play, label: playing ? AureaText.t("ac_pause") : AureaText.t("ac_audio_listen", entry.title),
                          tag: "cut.audio.play") {
                model.pause()
                preview.toggle(entry.url) { model.toast = AureaText.t("ac_audio_cant_play") }
            }
            VStack(alignment: .leading, spacing: 0) {
                Text(entry.title).font(.aurea(size: 14)).foregroundColor(AureaColors.text).lineLimit(1)
                Text(detail).font(.aurea(size: 12)).foregroundColor(AureaColors.muted).lineLimit(1)
            }
            .frame(maxWidth: .infinity, alignment: .leading)
            .padding(.horizontal, 6)
            CutButton(label: AureaText.t("ac_add"), tag: "cut.audio.add") { add(entry) }
                .fixedSize(horizontal: true, vertical: false)
        }
        .frame(minHeight: 54)
    }

    private func add(_ entry: OmegaAudioEntry) {
        preview.stop()
        OmegaAudioLibrary.markUsed(entry.url)
        model.cutImportAudio(entry.url, name: entry.title)
        state.closeAll()
    }

    private func openFiles() {
        preview.stop()
        let project: UUID = model.projectGeneration
        DocumentImportPicker.present(types: [.audio, .movie, .data]) { urls in
            Task { @MainActor in
                guard let url = urls?.first, model.projectGeneration == project else { return }
                model.cutImportAudio(url)
                state.closeAll()
            }
        }
    }
}

/// Gravar narração por cima do vídeo: ele toca enquanto a pessoa fala.
@MainActor struct CutVoicePanel: View {
    @EnvironmentObject private var model: AureaModel
    @Environment(\.scenePhase) private var scenePhase
    @StateObject private var recorder = VoiceRecorderController()
    let done: () -> Void
    @State private var levels: [Float] = []
    /// O toque que pediu a permissão começa a gravar quando ela chega.
    @State private var asked = false

    init(done: @escaping () -> Void) { self.done = done }

    private var recording: Bool { recorder.phase == .recording }

    var body: some View {
        CutPanelFrame(title: AureaText.t("ac_record_voice"), tag: "voice", onDone: finish) {
            VStack(spacing: 10) {
                wave
                Text(clock).font(.aurea(size: 22, weight: .semibold)).monospacedDigit().foregroundColor(AureaColors.text)
                button
                CutNote(AureaText.t("ac_voice_hint"))
            }
            .padding(16)
            .frame(maxWidth: .infinity, maxHeight: .infinity)
        }
        .onAppear {
            recorder.attach(model: model, close: {})
            recorder.refreshPermission()
        }
        .onDisappear { recorder.dispose() }
        .onChange(of: recorder.elapsed) { _ in sample() }
        .onChange(of: recorder.permission) { now in answered(now) }
        .onChange(of: scenePhase) { phase in
            // Segundo plano: para e guarda; a tomada entra quando o app volta.
            if phase == .background { recorder.finish(keep: true, importNow: false, interrupted: true) }
            if phase == .active { recorder.refreshPermission(); recorder.resumed() }
        }
    }

    private var clock: String {
        let s: Double = max(0, recorder.elapsed)
        return String(format: "%d:%04.1f", locale: Locale(identifier: "en_US_POSIX"), Int(s / 60), s.truncatingRemainder(dividingBy: 60))
    }

    private var wave: some View {
        let bars: [Float] = levels
        return Canvas { context, size in
            for (i, v) in bars.enumerated() {
                let x: CGFloat = size.width - CGFloat(bars.count - i) * 4
                guard x >= 0 else { continue }
                let height: CGFloat = size.height * CGFloat(v)
                let rect = CGRect(x: x, y: (size.height - height) / 2, width: 2.4, height: height)
                context.fill(Path(roundedRect: rect, cornerRadius: 1.2), with: .color(AureaColors.accent))
            }
        }
        .frame(maxWidth: .infinity).frame(height: 56)
        .accessibilityHidden(true)
    }

    private var button: some View {
        let side: CGFloat = recording ? 28 : 54
        return Button(action: tap) {
            ZStack {
                Circle().strokeBorder(Color.white, lineWidth: 3)
                RoundedRectangle(cornerRadius: recording ? 7 : 27).fill(AureaColors.danger).frame(width: side, height: side)
            }
            .frame(width: 70, height: 70)
            .contentShape(Circle())
        }
        .buttonStyle(AureaPressStyle())
        .accessibilityLabel(AureaText.t(recording ? "ac_voice_stop" : "ac_voice_start"))
        .accessibilityIdentifier("cut.voice.toggle")
    }

    private func sample() {
        guard recording else { return }
        levels.append(max(0.03, min(1, recorder.level)))
        if levels.count > 120 { levels.removeFirst(levels.count - 120) }
    }

    private func answered(_ now: VoiceRecorderController.Permission) {
        guard asked, now != .undetermined else { return }
        asked = false
        if now == .granted { begin() } else { model.toast = AureaText.t("ac_voice_denied") }
    }

    private func tap() {
        if recording { finish(); return }
        switch recorder.permission {
        case .granted: begin()
        case .undetermined: asked = true; recorder.requestPermission()
        case .denied: model.toast = AureaText.t("ac_voice_denied")
        }
    }

    private func begin() {
        levels = []
        let at: Int64 = model.status.playhead
        recorder.arm(withCountdown: false, playVideo: model.layers.contains { Int64($0.endFrame) > at })
    }

    private func finish() {
        recorder.finish(keep: true, importNow: true)
        done()
    }
}

// --- Figurinhas: formas e emoji -----------------------------------------------------------------

private let cutStickerShapes: [(preset: Int, name: String)] = [
    (26, "sh_shape_heart"), (11, "editor_estrela"), (0, "sh_shape_circle"), (10, "sh_shape_square"), (1, "sh_shape_rounded"),
    (12, "sh_shape_capsule"), (29, "sh_shape_bubble"), (8, "sh_shape_arrow"), (22, "sh_shape_double_arrow"), (30, "sh_shape_bolt"),
    (23, "sh_shape_burst"), (27, "sh_shape_seal"), (24, "sh_shape_line"), (3, "sh_shape_ring"), (4, "sh_shape_triangle"),
    (25, "sh_shape_diamond"), (16, "sh_shape_pentagon"), (6, "editor_poligono"), (15, "sh_shape_octagon"), (19, "sh_shape_star4"),
    (20, "sh_shape_star6"), (7, "sh_shape_flower"), (2, "sh_shape_cross"), (21, "sh_shape_gear"), (28, "sh_shape_arc"),
    (31, "sh_shape_wave"), (32, "sh_shape_blob"), (33, "sh_shape_moon"), (34, "sh_shape_teardrop"),
]

private let cutEmoji: [String] = [
    "😂", "❤️", "🔥", "😍", "😭", "😎", "🥰", "🤣", "😱", "🤯", "😅", "🙏", "👏", "👍", "👎", "👀", "💀", "🤔", "🙄", "😴", "🥳", "😡", "😢", "😘",
    "🤩", "😏", "🤡", "👻", "💯", "✨", "⭐", "⚡", "💥", "💫", "🎉", "🎶", "🎵", "🎬", "📸", "🎮", "⚽", "🏀", "🏆", "🥇", "🚀", "✈️", "🚗", "🏠",
    "🌍", "🌙", "☀️", "🌈", "☁️", "❄️", "🌊", "🌹", "🌸", "🍀", "🍕", "🍔", "🍿", "🍺", "☕", "🎂", "💰", "💸", "💎", "👑", "🎁", "📱", "💻", "⏰",
    "✅", "❌", "❗", "❓", "➡️", "⬅️", "⬆️", "⬇️", "💙", "💚", "💛", "🧡", "💜", "🖤", "🤍", "💔", "👉", "👈", "👇", "👆", "✌️", "🤞", "🤝", "💪",
    "🫶", "🙌", "🐶", "🐱", "🦁", "🐸", "🦋",
]

extension AureaModel {
    /// O emoji como imagem: a fonte do sistema desenha, porque o texto do motor não tem emoji colorido.
    @discardableResult
    func cutSticker(_ emoji: String) -> Int64 {
        guard started, !importingMedia else { return -1 }
        guard let file = Self.cutEmojiFile(emoji) else {
            toast = AureaText.t("msg_nao_foi_possivel_importar_a_imagem")
            return -1
        }
        let mark: Int64 = cutMark()
        let id: Int64 = cutCreate { engine.importImageFile(file.path, name: emoji) }
        guard id >= 0, let detail = engine.layerDetail(id) else {
            toast = AureaText.t("msg_nao_foi_possivel_importar_a_imagem")
            return id
        }
        let side: Float = Float(min(compositionWidth, compositionHeight))
        let scale: Float = side * 0.3 / max(1, StageGeom.width(detail))
        setTransform2(3, scale, 4, scale, layer: id)
        cutMerge(mark)
        refreshModel(force: true)
        return id
    }

    /// Um PNG de 512 px por emoji, na pasta das mídias importadas; repetir o emoji reaproveita o arquivo.
    private static func cutEmojiFile(_ emoji: String) -> URL? {
        let code: String = emoji.unicodeScalars.map { String($0.value, radix: 16) }.joined(separator: "-")
        let file: URL = AureaPaths.media.appendingPathComponent("emoji-\(code).png")
        if FileManager.default.fileExists(atPath: file.path) { return file }
        let side: CGFloat = 512
        let text = emoji as NSString
        let probe: CGSize = text.size(withAttributes: [.font: UIFont.systemFont(ofSize: 100)])
        guard probe.width > 0, probe.height > 0 else { return nil }
        let font: UIFont = .systemFont(ofSize: 100 * side * 0.96 / max(probe.width, probe.height))
        let size: CGSize = text.size(withAttributes: [.font: font])
        let format = UIGraphicsImageRendererFormat()
        format.scale = 1
        format.opaque = false
        let data: Data = UIGraphicsImageRenderer(size: CGSize(width: side, height: side), format: format).pngData { _ in
            text.draw(at: CGPoint(x: (side - size.width) / 2, y: (side - size.height) / 2), withAttributes: [.font: font])
        }
        do {
            try FileManager.default.createDirectory(at: AureaPaths.media, withIntermediateDirectories: true)
            try data.write(to: file, options: .atomic)
            return file
        } catch {
            NSLog("Aurea figurinha nao gravada: %@", error.localizedDescription)
            return nil
        }
    }
}

@MainActor struct CutStickerPanel: View {
    @EnvironmentObject private var model: AureaModel
    @EnvironmentObject private var state: CutState
    let done: () -> Void
    @State private var tab = 0

    init(done: @escaping () -> Void) { self.done = done }

    var body: some View {
        CutPanelFrame(title: AureaText.t("ac_tool_stickers"), tag: "stickers", onDone: done, leading: {
            CutHeadAction(label: AureaText.t("ac_image"), tag: "cut.sticker.image") { state.open(.media(overlay: true)) }
        }, content: {
            CutTabs(labels: [AureaText.t("ac_emoji"), AureaText.t("ac_shapes")], selected: tab, tag: "cut.sticker.tab") { tab = $0 }
            ScrollView {
                LazyVGrid(columns: [GridItem(.adaptive(minimum: tab == 0 ? 52 : 72), spacing: 8)], spacing: 6) {
                    if tab == 0 { emojis } else { shapes }
                }
                .padding(12)
            }
            .accessibilityIdentifier("cut.sticker.grid")
        })
    }

    private var emojis: some View {
        ForEach(cutEmoji, id: \.self) { e in
            Button { model.cutSticker(e); state.closeAll() } label: {
                Text(e).font(.system(size: 30)).frame(width: 52, height: 52).contentShape(Rectangle())
            }
            .buttonStyle(AureaPressStyle())
            .accessibilityIdentifier("cut.emoji")
        }
    }

    private var shapes: some View {
        ForEach(cutStickerShapes.indices, id: \.self) { i in
            let shape = cutStickerShapes[i]
            CutTile(label: AureaText.t(shape.name), on: false, tag: "cut.shape.\(shape.preset)", action: { addShape(shape.preset) }) {
                CutShapePicture(preset: shape.preset, size: 38)
            }
        }
    }

    private func addShape(_ preset: Int) {
        model.cutCreate {
            let before: Int64? = model.primarySelection
            model.addShape(UInt32(preset))
            guard let id = model.primarySelection, id != before else { return -1 }
            return id
        }
        state.closeAll()
    }
}

// --- Legendas ------------------------------------------------------------------------------------

/// A transcrição e as opções da legenda (no iOS elas moram na tela da Composição, não no modelo).
@MainActor private final class CutCaptions: ObservableObject {
    @Published private(set) var source: Int64?
    @Published private(set) var busy: String?
    @Published private(set) var error: String?
    @Published private(set) var notice: String?
    @Published private(set) var count = 0
    @Published private(set) var options: [String: Any] = CutCaptions.defaults()
    @Published private(set) var template: String? = "highlight"
    @Published private(set) var language: String = CaptionLanguages.initial()

    private weak var model: AureaModel?
    private var words: [CaptionWord] = []
    private var job: Task<Void, Never>?
    private var run = 0
    /// As opções da faixa como o motor as tem: desfazer e refazer releem o painel.
    private var seen = ""
    private let live = CaptionLive()

    private static func defaults() -> [String: Any] {
        var out: [String: Any] = [
            "mode": 0, "style": 2, "motion": 0, "maxWords": 4, "maxChars": 18, "maxLines": 2, "highlight": true, "uppercase": false,
            "breakOnPause": true, "removeFillers": true, "pauseSec": 0.6, "posY": 0.78, "sizeFrac": 0.065, "minDurationSec": 0.8,
            "gapFrames": 0, "breakOnSentence": false,
        ]
        out.merge(CaptionLook().dictionary) { _, new in new }
        return out
    }

    private var track: NativeCaptionTrack? {
        guard let source else { return nil }
        return model?.captionTracks.first { $0.source == source || $0.layer == source }
    }

    func number(_ key: String, _ fallback: Float) -> Float { (options[key] as? NSNumber)?.floatValue ?? fallback }
    func flag(_ key: String) -> Bool { (options[key] as? NSNumber)?.boolValue ?? false }

    private static func encode(_ value: [String: Any]) -> String {
        guard let data = try? JSONSerialization.data(withJSONObject: value) else { return "{}" }
        return String(data: data, encoding: .utf8) ?? "{}"
    }

    @discardableResult
    private func load(_ json: String) -> Bool {
        guard let data = json.data(using: .utf8), let value = (try? JSONSerialization.jsonObject(with: data)) as? [String: Any],
              !value.isEmpty else { return false }
        options.merge(value) { _, new in new }
        return true
    }

    func open(_ model: AureaModel, _ id: Int64?) {
        self.model = model
        // A própria faixa de legenda leva à camada de onde ela saiu.
        let target: Int64? = model.captionTracks.first { $0.layer == id }?.source ?? id
        if target == source && source != nil { refresh(); return }
        cancel()
        source = target
        words = []; error = nil; notice = nil; seen = ""
        if let draft = CaptionLook.draft { load(draft) }
        refresh()
        guard let media = target else { return }
        let path: String = model.engine.layerMediaPath(media)
        guard !path.isEmpty else { return }
        Task {
            let cached: [CaptionWord] = await Task.detached(priority: .userInitiated) { CaptionTranscriber.load(path) }.value
            if source == target && words.isEmpty { words = cached }
        }
    }

    /// O que o motor tem agora (depois de gerar, desfazer ou editar em outra tela).
    func refresh() {
        guard let model, let source else { count = 0; return }
        count = Int(model.engine.captionCount(source))
        guard !live.dragging, busy == nil, let track else { return }
        let json: String = model.engine.captionOptions(track.layer)
        guard !json.isEmpty, json != seen else { return }
        seen = json
        template = nil
        load(json)
    }

    func leave() {
        cancel()
        CaptionLook.draft = Self.encode(options)
    }

    func choose(_ code: String) {
        language = code
        CaptionLanguages.save(code)
    }

    // Aparência: com a faixa pronta, muda na hora.

    func begin() { model?.beginGesture("legendas"); live.begin() }
    func end() { live.end(); model?.endGesture() }

    func set(_ key: String, _ value: Any) {
        options[key] = value
        live.send { [weak self] in self?.push() }
    }

    private func push() {
        guard let model, let track else { return }
        guard model.engine.setCaptionOptions(track.layer, json: Self.encode(options)) else { return }
        seen = model.engine.captionOptions(track.layer)
        model.refreshModel(force: true)
    }

    /// Palavras por vez: com a faixa pronta o motor refaz os blocos.
    func setWords(_ n: Int) {
        guard n != Int(number("maxWords", 4)) else { return }
        options["maxWords"] = n
        live.send { [weak self] in self?.layout(n) }
    }

    private func layout(_ n: Int) {
        guard let model, let track else { return }
        guard captionEdit(model, layer: track.layer, op: "layout", ids: [], fields: ["words": n]) else {
            error = AureaText.t("caption_star_reflow_failed")
            return
        }
        error = nil
        model.captionSelection = []
        seen = model.engine.captionOptions(track.layer)
        model.refreshModel(force: true)
    }

    func apply(template id: String) {
        guard let model else { return }
        let json: String = model.engine.captionOptions(Self.encode(options), withTemplate: id)
        guard load(json) else { return }
        push()
        template = id
    }

    func removeAll() {
        guard let model, let source else { return }
        model.engine.removeCaptions(source)
        model.refreshModel(force: true)
        seen = ""
        refresh()
    }

    // Transcrição.

    func cancel() {
        self.run += 1
        if busy != nil { _ = model?.engine.captionProgress(true) }
        job?.cancel()
        job = nil
        busy = nil
    }

    private func current(_ run: Int, _ project: UUID) -> Bool { self.run == run && model?.projectGeneration == project && !Task.isCancelled }

    private func report(_ run: Int, _ text: String) { if self.run == run && busy != nil { busy = text } }

    /// Primeiro a nuvem, quando há conta; qualquer falha cai no Whisper do aparelho.
    func transcribe() {
        guard busy == nil, let model, let source else { return }
        guard !model.engine.layerMediaPath(source).isEmpty else { error = AureaText.t("ios_no_audio_media"); return }
        error = nil; notice = nil
        guard CloudCaptions.available else { transcribeHere(); return }
        self.run += 1
        let run: Int = self.run, project: UUID = model.projectGeneration
        let engine: AureaEngine = model.engine, language: String = self.language
        busy = AureaText.t("cap041_cloud_progress", 0)
        job = Task {
            let operation: UUID = model.beginProjectOperation()
            var found: [CaptionWord]?
            do {
                found = try await CloudCaptions.transcribe(engine: engine, layer: source, language: language) { [weak self] percent in
                    Task { @MainActor [weak self] in self?.report(run, AureaText.t("cap041_cloud_progress", percent)) }
                }
            } catch { NSLog("Aurea legendas: nuvem falhou: %@", error.localizedDescription) }
            model.endProjectOperation(operation)
            guard current(run, project) else { return }
            busy = nil
            if let found { finish(found); return }
            notice = AureaText.t("cap041_cloud_fallback")
            transcribeHere()
        }
    }

    private func transcribeHere() {
        guard busy == nil, let model, let source else { return }
        let asked: WhisperQuality = WhisperQuality.initial()
        let quality: WhisperQuality = asked.usable()
        if quality != asked { notice = AureaText.t("cap025_quality_fallback", quality.label) }
        self.run += 1
        let run: Int = self.run, project: UUID = model.projectGeneration
        let engine: AureaEngine = model.engine, language: String = self.language
        let name: String = quality.model
        busy = AureaText.t("ios_whisper_preparing")
        job = Task {
            do {
                let file: URL = try await CaptionTranscriber.prepareModel(quality) { [weak self] percent in
                    Task { @MainActor [weak self] in self?.report(run, AureaText.t("app_whisper_downloading", name, percent)) }
                }
                guard current(run, project) else { return }
                let operation: UUID = model.beginProjectOperation()
                defer { model.endProjectOperation(operation) }
                busy = AureaText.t("ios_transcribing_on_device")
                let ticker = Task { @MainActor [weak self] in
                    while !Task.isCancelled {
                        try? await Task.sleep(nanoseconds: 400_000_000)
                        if !Task.isCancelled { self?.report(run, AureaText.t("app_caption_whisper_progress", Int(engine.captionProgress(false)))) }
                    }
                }
                defer { ticker.cancel() }
                let found: [CaptionWord] = try await Task.detached(priority: .utility) { () -> [CaptionWord] in
                    try engine.transcribeLocal(source, model: file.path, language: language, translateEnglish: false).compactMap { CaptionWord($0) }
                }.value
                guard current(run, project) else { return }
                busy = nil
                finish(found)
            } catch {
                guard current(run, project) else { return }
                busy = nil
                self.error = error.localizedDescription
            }
        }
    }

    private func finish(_ found: [CaptionWord]) {
        guard !found.isEmpty else { error = AureaText.t("app_caption_no_speech"); return }
        keep(found)
        create()
    }

    private func keep(_ found: [CaptionWord]) {
        words = found
        guard let model, let source else { return }
        let path: String = model.engine.layerMediaPath(source)
        Task.detached(priority: .utility) { CaptionTranscriber.save(found, path: path) }
    }

    /// A faixa nasce (ou é refeita) com as palavras de agora.
    private func create() {
        guard busy == nil, let model, let source, !words.isEmpty else { return }
        self.run += 1
        let run: Int = self.run, project: UUID = model.projectGeneration, engine: AureaEngine = model.engine
        let native: [[String: Any]] = words.map { $0.native }
        let json: String = Self.encode(options)
        busy = AureaText.t("ios_creating_captions")
        error = nil
        model.captionSelection = []
        let operation: UUID = model.beginProjectOperation()
        job = Task {
            let failed: String = await Task.detached(priority: .userInitiated) { engine.createCaptions(source, words: native, optionsJSON: json) }.value
            model.endProjectOperation(operation)
            guard model.projectGeneration == project else { return }
            model.refreshModel(force: true)
            guard self.run == run else { return }
            busy = nil
            error = failed.isEmpty ? nil : AureaEngineText.sentence(failed)
            refresh()
        }
    }

    /// O texto do SRT já vem pronto: a faixa nasce na hora.
    func importSRT(_ url: URL) {
        guard busy == nil, let model, source != nil else { return }
        self.run += 1
        let run: Int = self.run, project: UUID = model.projectGeneration, engine: AureaEngine = model.engine
        error = nil; notice = nil
        job = Task {
            let found: [CaptionWord] = await Task.detached(priority: .userInitiated) { () -> [CaptionWord] in
                let size: Int = (try? url.resourceValues(forKeys: [.fileSizeKey]))?.fileSize ?? 0
                guard size <= 4 * 1024 * 1024, let data = try? Data(contentsOf: url), let text = String(data: data, encoding: .utf8) else { return [] }
                return engine.parseSRT(text).compactMap { CaptionWord($0) }
            }.value
            guard current(run, project) else { return }
            guard !found.isEmpty else { error = AureaText.t("ios_srt_unreadable"); return }
            keep(found)
            create()
        }
    }
}

@MainActor struct CutCaptionsPanel: View {
    @EnvironmentObject private var model: AureaModel
    @StateObject private var cap = CutCaptions()
    let board: CutBoard
    let done: () -> Void
    @State private var languages = false

    init(board: CutBoard, done: @escaping () -> Void) {
        self.board = board
        self.done = done
    }

    private static func speaks(_ clip: CutClip?) -> Bool { clip?.row?.hasSound == true }

    /// De onde vem a fala: o clipe escolhido, o da trilha principal ou o primeiro som.
    private func findSource() -> Int64? {
        if let chosen = board.find(model.primarySelection) {
            if Self.speaks(chosen) || model.captionTracks.contains(where: { $0.layer == chosen.id }) { return chosen.id }
        }
        if let here = board.mainAt(Int(model.status.playhead)), Self.speaks(here) { return here.id }
        if let first = board.main?.clips.first(where: { Self.speaks($0) }) { return first.id }
        for lane in board.lanes { if let clip = lane.clips.first(where: { Self.speaks($0) }) { return clip.id } }
        return nil
    }

    var body: some View {
        CutPanelFrame(title: AureaText.t("ac_tool_captions"), tag: "captions", onDone: done, leading: {
            if cap.count > 0 {
                CutHeadAction(label: AureaText.t("ac_remove"), tag: "cut.captions.remove", enabled: cap.busy == nil) { cap.removeAll() }
            }
        }, content: {
            CutPanelBody {
                if cap.source == nil { CutNote(AureaText.t("ac_captions_no_sound")) } else { controls }
            }
        })
        .overlay { if languages { languageDialog } }
        .onAppear { cap.open(model, findSource()) }
        .onChange(of: model.primarySelection) { _ in if cap.busy == nil { cap.open(model, findSource()) } }
        .onChange(of: model.status.modelRevision) { _ in if cap.source == nil { cap.open(model, findSource()) } else { cap.refresh() } }
        .onDisappear { cap.leave() }
    }

    @ViewBuilder private var controls: some View {
        speech
        if let error = cap.error { CutNote(error, danger: true) }
        if let notice = cap.notice { CutNote(notice) }
        styles
        sliders
        switches
    }

    @ViewBuilder private var speech: some View {
        if let busy = cap.busy {
            CutNote(busy)
            CutButton(label: AureaText.t("ac_cancel"), tag: "cut.captions.cancel", strong: false) { cap.cancel() }
        } else {
            CutActionRow(icon: .voice, label: AureaText.t("ac_language"), tag: "cut.captions.language", trailing: languageName(cap.language)) { languages = true }
            HStack(spacing: 8) {
                CutButton(label: AureaText.t(cap.count > 0 ? "ac_captions_again" : "ac_captions_make"), tag: "cut.captions.make", icon: .captions) {
                    model.pause()
                    cap.transcribe()
                }
                CutButton(label: "SRT", tag: "cut.captions.srt", strong: false, icon: .folder, action: pickSRT)
                    .frame(maxWidth: 110)
            }
            .padding(.vertical, 6)
        }
    }

    private func pickSRT() {
        let cap: CutCaptions = self.cap
        let types: [UTType] = [UTType(filenameExtension: "srt") ?? .plainText, .plainText, .data]
        DocumentImportPicker.present(types: types) { urls in
            Task { @MainActor in if let url = urls?.first { cap.importSRT(url) } }
        }
    }

    @ViewBuilder private var styles: some View {
        CutSection(AureaText.t("ac_captions_style"))
        CutStrip(spacing: 8) {
            ForEach(CaptionTemplates.list(model.engine)) { t in
                CutTile(label: t.label, on: cap.template == t.id, tag: "cut.captions.\(t.id)", action: { cap.apply(template: t.id) }) {
                    CaptionSampleView(preview: t.preview, text: "Aurea Cut", size: 15)
                }
                .frame(width: 96)
            }
        }
        .disabled(cap.busy != nil)
    }

    @ViewBuilder private var sliders: some View {
        let free: Bool = cap.busy == nil
        CutSlider(label: AureaText.t("ac_size"), value: cap.number("sizeFrac", 0.065) * 1000, range: 20...160, tag: "cut.captions.size", reset: 65,
                  enabled: free, onStart: { cap.begin() }, onEnd: { cap.end() }, onChange: { cap.set("sizeFrac", Double($0) / 1000) })
        CutSlider(label: AureaText.t("ac_position_y"), value: cap.number("posY", 0.78) * 100, range: 5...95, tag: "cut.captions.y", reset: 78,
                  enabled: free, format: cutPercent, onStart: { cap.begin() }, onEnd: { cap.end() },
                  onChange: { cap.set("posY", Double($0) / 100) })
        CutSlider(label: AureaText.t("ac_captions_words"), value: cap.number("maxWords", 4), range: 1...12, tag: "cut.captions.words", reset: 4,
                  enabled: free, onStart: { cap.begin() }, onEnd: { cap.end() }, onChange: { cap.setWords(Int($0.rounded())) })
    }

    @ViewBuilder private var switches: some View {
        let free: Bool = cap.busy == nil
        CutSwitchRow(label: AureaText.t("ac_captions_highlight"), on: cap.flag("highlight"), tag: "cut.captions.highlight", enabled: free) { cap.set("highlight", $0) }
        CutSwitchRow(label: AureaText.t("ac_captions_upper"), on: cap.flag("uppercase"), tag: "cut.captions.upper", enabled: free) { cap.set("uppercase", $0) }
    }

    private func languageName(_ code: String) -> String { code.isEmpty ? AureaText.t("ac_language_auto") : CaptionLanguages.endonym(code) }

    private var languageDialog: some View {
        CutDialog(title: AureaText.t("ac_language"), onDismiss: { languages = false }) {
            ScrollView {
                LazyVStack(spacing: 6) {
                    ForEach([""] + CaptionLanguages.codes, id: \.self) { code in languageRow(code) }
                }
            }
            .frame(height: 320)
        }
    }

    private func languageRow(_ code: String) -> some View {
        let on: Bool = cap.language == code
        return Button { cap.choose(code); languages = false } label: {
            Text(languageName(code)).font(.aurea(size: 14)).foregroundColor(on ? AureaColors.accent : AureaColors.text)
                .padding(.horizontal, 12)
                .frame(maxWidth: .infinity, minHeight: 44, alignment: .leading)
                .background(on ? AureaColors.accentDim : AureaColors.chip, in: RoundedRectangle(cornerRadius: 10))
                .contentShape(Rectangle())
        }
        .buttonStyle(AureaPressStyle())
        .accessibilityAddTraits(on ? .isSelected : [])
        .accessibilityIdentifier("cut.language.\(code.isEmpty ? "auto" : code)")
    }
}

// --- Formato, fundo e projeto -----------------------------------------------------------------------

/// O que os três painéis leem e escrevem na composição.
@MainActor private enum CutComposition {
    /// O H.264 pede lados pares.
    static func even(_ v: Double) -> Int { max(2, Int((v / 2).rounded()) * 2) }

    static func fits(_ model: AureaModel, _ w: Int, _ h: Int) -> Bool {
        let cap: [Int] = (model.composition[AureaCompositionSizeCap] as? [NSNumber] ?? []).map { $0.intValue }
        guard cap.count >= 2, cap[0] > 0 else { return true }
        return max(w, h) <= cap[0] && min(w, h) <= cap[1]
    }

    private static func change(_ model: AureaModel, _ run: (AureaEngine, UInt64) -> Void) {
        guard let id = (model.composition[AureaCompositionId] as? NSNumber)?.uint64Value else { return }
        model.mutate { core in run(core, id) }
        model.refreshModel(force: true)
    }

    static func resize(_ model: AureaModel, _ w: Int, _ h: Int) {
        guard w > 0, h > 0, fits(model, w, h) else { return }
        model.pause()
        change(model) { core, id in core.setComposition(id, width: UInt32(w), height: UInt32(h)) }
    }

    static func rate(_ model: AureaModel, _ fps: Double) {
        model.pause()
        change(model) { core, id in core.setComposition(id, fps: fps) }
    }

    static func paint(_ model: AureaModel, _ c: [Float]) {
        change(model) { core, id in core.setComposition(id, backgroundR: c[0], g: c[1], b: c[2], a: 1) }
    }
}

private let cutRatios: [(a: Int, b: Int)] = [(9, 16), (16, 9), (1, 1), (4, 5), (3, 4), (4, 3), (2, 1), (21, 9)]

@MainActor struct CutRatioPanel: View {
    @EnvironmentObject private var model: AureaModel
    let done: () -> Void

    init(done: @escaping () -> Void) { self.done = done }

    var body: some View {
        CutPanelFrame(title: AureaText.t("ac_tool_ratio"), tag: "ratio", onDone: done) {
            CutPanelBody {
                CutStrip { ForEach(cutRatios.indices, id: \.self) { i in tile(cutRatios[i].a, cutRatios[i].b) } }
                CutNote(AureaText.t("ac_ratio_hint"))
            }
        }
    }

    private func tile(_ a: Int, _ b: Int) -> some View {
        let now: Double = Double(model.compositionWidth) / Double(max(1, model.compositionHeight))
        let on: Bool = abs(now - Double(a) / Double(b)) < 0.01
        let k: CGFloat = 38 / CGFloat(max(a, b))
        return CutTile(label: "\(a):\(b)", on: on, tag: "cut.ratio.\(a).\(b)", action: { if !on { pick(a, b) } }) {
            RoundedRectangle(cornerRadius: 3).strokeBorder(on ? AureaColors.accent : AureaColors.text, lineWidth: 2)
                .frame(width: CGFloat(a) * k, height: CGFloat(b) * k)
        }
        .frame(width: 66)
    }

    /// O lado menor fica: a qualidade do projeto não muda com o formato.
    private func pick(_ a: Int, _ b: Int) {
        let short: Double = Double(min(model.compositionWidth, model.compositionHeight))
        let w: Double = a >= b ? short * Double(a) / Double(b) : short
        let h: Double = a >= b ? short : short * Double(b) / Double(a)
        CutComposition.resize(model, CutComposition.even(w), CutComposition.even(h))
    }
}

@MainActor struct CutBackgroundPanel: View {
    @EnvironmentObject private var model: AureaModel
    @EnvironmentObject private var state: CutState
    let board: CutBoard
    let done: () -> Void

    init(board: CutBoard, done: @escaping () -> Void) {
        self.board = board
        self.done = done
    }

    var body: some View {
        let color: [Float] = (model.composition["background"] as? [NSNumber] ?? []).map { $0.floatValue }
        // Fundo desfocado: o próprio clipe, ampliado e borrado, atrás do vídeo.
        let clip: CutClip? = board.mainAt(Int(model.status.playhead))
        let name: String = AureaText.t("ac_background_blur")
        CutPanelFrame(title: AureaText.t("ac_tool_background"), tag: "background", onDone: done) {
            CutPanelBody {
                CutColorRow(label: AureaText.t("ac_color"), color: color, tag: "cut.background.color") { CutComposition.paint(model, $0) }
                CutSection(name)
                CutButton(label: AureaText.t("ac_background_blur_make"), tag: "cut.background.blur", strong: false, enabled: clip != nil, icon: .blur) {
                    if let clip, model.cutBlurBackground(clip.id, name: name) { state.closeAll() }
                }
                CutNote(AureaText.t("ac_background_blur_hint"))
            }
        }
    }
}

private let cutRates: [Double] = [24, 25, 30, 50, 60]
private let cutSizes: [Int] = [480, 720, 1080, 1440, 2160]

@MainActor struct CutProjectPanel: View {
    @EnvironmentObject private var model: AureaModel
    @EnvironmentObject private var state: CutState
    let done: () -> Void
    @State private var title = ""

    init(done: @escaping () -> Void) { self.done = done }

    var body: some View {
        CutPanelFrame(title: AureaText.t("ac_project"), tag: "project", onDone: finish) {
            CutPanelBody {
                name
                picture
                timeline
                interface
            }
        }
        .onAppear { title = model.projectName }
    }

    private func finish() {
        let next: String = title.trimmingCharacters(in: .whitespacesAndNewlines)
        if !next.isEmpty && next != model.projectName { model.renameCurrentProject(to: next) }
        cutHideKeyboard()
        done()
    }

    @ViewBuilder private var name: some View {
        let label: String = AureaText.t("ac_project_name")
        CutSection(label)
        TextField("", text: $title)
            .font(.aurea(size: 15)).foregroundColor(AureaColors.text).tint(AureaColors.accent)
            .submitLabel(.done)
            .padding(12)
            .background(AureaColors.chip, in: RoundedRectangle(cornerRadius: 10))
            .onChange(of: title) { now in if now.count > 80 { title = String(now.prefix(80)) } }
            .accessibilityLabel(label)
            .accessibilityIdentifier("cut.project.title")
    }

    /// O tamanho com o lado menor em `s`, na proporção de agora.
    private func scaled(_ s: Int) -> (w: Int, h: Int) {
        let w: Double = Double(model.compositionWidth), h: Double = Double(model.compositionHeight)
        let k: Double = Double(s) / max(1, min(w, h))
        return (CutComposition.even(w * k), CutComposition.even(h * k))
    }

    private var sizes: [Int] {
        cutSizes.filter { (s: Int) -> Bool in
            let size = scaled(s)
            return CutComposition.fits(model, size.w, size.h)
        }
    }

    @ViewBuilder private var picture: some View {
        let short: Int = Int(min(model.compositionWidth, model.compositionHeight))
        let fit: [Int] = sizes
        let fps: Double = model.compositionFps
        CutSection(AureaText.t("ac_resolution"))
        CutChips(labels: fit.map { $0 == 2160 ? "4K" : "\($0)p" }, selected: fit.firstIndex(of: short) ?? -1, tag: "cut.project.size") { i in
            let size = scaled(fit[i])
            CutComposition.resize(model, size.w, size.h)
        }
        CutSection(AureaText.t("ac_frame_rate"))
        CutChips(labels: cutRates.map { "\(Int($0)) fps" }, selected: cutRates.firstIndex { abs($0 - fps) < 0.05 } ?? -1, tag: "cut.project.fps") { i in
            CutComposition.rate(model, cutRates[i])
        }
        CutActionRow(icon: .ratio, label: AureaText.t("ac_tool_ratio"), tag: "cut.project.ratio") { state.push(.ratio) }
    }

    @ViewBuilder private var timeline: some View {
        CutSection(AureaText.t("ac_timeline"))
        CutSwitchRow(label: AureaText.t("ac_snapping"), on: model.snapping, tag: "cut.project.snap", detail: AureaText.t("ac_snapping_hint")) { model.snapping = $0 }
        CutSwitchRow(label: AureaText.t("ac_follow"), on: model.cutFollow, tag: "cut.project.follow", detail: AureaText.t("ac_follow_hint")) { model.changeCutFollow($0) }
    }

    @ViewBuilder private var interface: some View {
        CutSection(AureaText.t("ac_interface"))
        CutChips(labels: ["ui_mode_composition", "ac_mode_name", "ui_mode_edit"].map { AureaText.t($0) }, selected: 1, tag: "cut.project.mode") { i in
            guard i != 1 else { return }
            state.closeAll()
            model.setUiMode(i == 0 ? AureaUiMode.composition : AureaUiMode.edit)
        }
    }
}
