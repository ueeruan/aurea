// =============================================================================
// 01/2027 — MODELOS DO EDITOR: a biblioteca no "+", a prévia da grade e a ficha
// de campos. Os modelos, a montagem e as regras são do motor (assets/mockups/
// modelos.txt, EngineMockups.cpp). Par do Android: Mockups.kt, MockupsBrowser.kt
// e MockupPanel.kt.
// =============================================================================
import AVFoundation
import ImageIO
import SwiftUI

struct MockupCategory: Identifiable { let id: String; let name: String }
struct MockupModel: Identifiable { let id: String; let name: String; let category: String; let words: String; let music: Bool }
/// Uma camada com som da composição aberta.
struct MockupSound: Identifiable { let id: Int64; let name: String }
/// Um campo da ficha (`type`: text, media, number ou lines).
struct MockupField: Identifiable { let id: String; let type: String; let label: String; let value: String; let min: Float; let max: Float }
struct MockupSheet {
    let name: String
    let fields: [MockupField]
    let accent: [Float]
    let themed: Bool
    let light: Bool
    let seconds: Float
    let music: Bool
    let musicName: String
    /// O relógio e a barra podem contar o trecho usado no vídeo ou a música inteira.
    var musicTimed = false
    var musicWhole = false
}

@MainActor final class MockupState: ObservableObject {
    static let shared = MockupState()
    private static let favoritesKey = "aurea.mockups.favorites"
    @Published private(set) var categories: [MockupCategory] = []
    @Published private(set) var models: [MockupModel] = []
    @Published private(set) var favorites = Set((UserDefaults.standard.string(forKey: MockupState.favoritesKey) ?? "").split(separator: ",").map(String.init))
    /// Sobe a cada mudança (a ficha relê do motor).
    @Published private(set) var revision = 0
    private var loaded = ""
    private var known: [Int64: Bool] = [:]
    private var knownProject: UUID?

    private var language: String { AureaText.language.resolved.rawValue }

    private func ask(_ body: [String: Any], _ model: AureaModel) -> [String: Any]? {
        guard let data = try? JSONSerialization.data(withJSONObject: body), let text = String(data: data, encoding: .utf8) else { return nil }
        let answer = (try? JSONSerialization.jsonObject(with: Data(model.engine.mockup(text).utf8))) as? [String: Any]
        return (answer?["ok"] as? Bool) == true ? answer : nil
    }
    private static func number(_ v: Any?) -> Int64 { (v as? NSNumber)?.int64Value ?? 0 }
    private static func float(_ v: Any?, _ standard: Float) -> Float { (v as? NSNumber)?.floatValue ?? standard }
    private static func rows(_ v: Any?) -> [[String: Any]] { v as? [[String: Any]] ?? [] }

    private func failed(_ model: AureaModel) -> Bool { model.toast = AureaText.t("mock_failed"); return false }

    /// A lista, no idioma do app.
    func load(_ model: AureaModel) {
        let lang = language
        if !models.isEmpty && loaded == lang { return }
        guard let r = ask(["op": "list", "lang": lang], model) else { return }
        loaded = lang
        categories = Self.rows(r["categories"]).map { MockupCategory(id: $0["id"] as? String ?? "", name: $0["name"] as? String ?? "") }
        models = Self.rows(r["models"]).map {
            MockupModel(id: $0["id"] as? String ?? "", name: $0["name"] as? String ?? "", category: $0["category"] as? String ?? "",
                        words: $0["tags"] as? String ?? "", music: $0["music"] as? Bool ?? false)
        }
    }

    func toggleFavorite(_ id: String) {
        if favorites.contains(id) { favorites.remove(id) } else { favorites.insert(id) }
        UserDefaults.standard.set(favorites.sorted().joined(separator: ","), forKey: Self.favoritesKey)
    }

    /// As camadas com som, a do cabeçote primeiro.
    func sounds(_ model: AureaModel) -> [MockupSound] {
        Self.rows(ask(["op": "candidates"], model)?["layers"]).map { MockupSound(id: Self.number($0["layer"]), name: $0["name"] as? String ?? "") }
    }

    /// Põe o modelo no cabeçote: um desfazer só (`mark` junta a música que acabou de ser importada).
    func add(_ item: MockupModel, music: Int64, mark: Int64 = -1, model: AureaModel) -> Bool {
        if model.status.playing != 0 { model.pause() }
        var body: [String: Any] = ["op": "insert", "id": item.id, "lang": language]
        if music > 0 { body["music"] = music }
        if mark >= 0 { body["mark"] = mark }
        guard let r = ask(body, model) else { return failed(model) }
        model.refreshModel(force: true)
        model.select(layerId: Self.number(r["layer"]), openOptions: false)
        revision += 1
        return true
    }

    /// A marca do desfazer e a duração: o começo de um gesto, de uma digitação ou de uma importação.
    func begin(_ model: AureaModel) -> (mark: Int64, frames: Int64)? {
        ask(["op": "begin"], model).map { (Self.number($0["mark"]), Self.number($0["frames"])) }
    }

    func isModel(_ layer: Int64, _ model: AureaModel) -> Bool {
        if knownProject != model.projectGeneration { known.removeAll(); knownProject = model.projectGeneration }
        if let hit = known[layer] { return hit }
        let found = sheet(layer, model) != nil
        known[layer] = found
        return found
    }

    func sheet(_ layer: Int64, _ model: AureaModel) -> MockupSheet? {
        guard let r = ask(["op": "fields", "layer": layer, "lang": language], model) else { return nil }
        return MockupSheet(
            name: r["name"] as? String ?? "",
            fields: Self.rows(r["fields"]).map {
                MockupField(id: $0["id"] as? String ?? "", type: $0["type"] as? String ?? "text", label: $0["label"] as? String ?? "",
                            value: $0["value"] as? String ?? "", min: Self.float($0["min"], 0), max: Self.float($0["max"], 1))
            },
            accent: Self.rgba(r["accent"] as? String ?? ""), themed: r["themed"] as? Bool ?? false, light: r["light"] as? Bool ?? false,
            seconds: Self.float(r["seconds"], 1), music: r["music"] as? Bool ?? false, musicName: r["musicName"] as? String ?? "",
            musicTimed: r["musicTimed"] as? Bool ?? false, musicWhole: r["musicWhole"] as? Bool ?? false)
    }

    static func rgba(_ hex: String) -> [Float] {
        guard hex.count == 7, let v = UInt32(hex.dropFirst(), radix: 16) else { return [1, 1, 1, 1] }
        return [Float(v >> 16 & 255) / 255, Float(v >> 8 & 255) / 255, Float(v & 255) / 255, 1]
    }
    static func hex(_ r: Float, _ g: Float, _ b: Float) -> String {
        let c = [r, g, b].map { Int((max(0, min(1, $0)) * 255).rounded()) }
        return String(format: "#%02X%02X%02X", c[0], c[1], c[2])
    }

    /// Desfazer e refazer mudam a ficha por fora (e podem tirar o modelo).
    func reread() { known.removeAll(); revision += 1 }

    @discardableResult private func changed(_ r: [String: Any]?, _ model: AureaModel) -> Bool {
        guard r != nil else { return failed(model) }
        model.refreshModel(force: true)
        revision += 1
        return true
    }
    private func marked(_ body: [String: Any], _ mark: Int64) -> [String: Any] {
        var b = body
        if mark >= 0 { b["mark"] = mark }
        return b
    }

    func set(_ layer: Int64, _ field: String, _ value: String, mark: Int64 = -1, model: AureaModel) {
        changed(ask(marked(["op": "set", "layer": layer, "field": field, "value": value], mark), model), model)
    }
    func duration(_ layer: Int64, _ seconds: Float, mark: Int64 = -1, model: AureaModel) {
        changed(ask(marked(["op": "duration", "layer": layer, "seconds": Double(seconds)], mark), model), model)
    }
    /// Liga outra música (0 = nenhuma); `mark` junta a importação no mesmo desfazer.
    func music(_ layer: Int64, _ sound: Int64, mark: Int64 = -1, model: AureaModel) {
        changed(ask(marked(["op": "music", "layer": layer, "music": sound], mark), model), model)
        model.select(layerId: layer, openOptions: false)
    }
    func importMusic(_ layer: Int64, model: AureaModel) {
        pickMusic(model) { self.music(layer, $0, mark: $1, model: model) }
    }
    /// Escolhe um arquivo de som e entrega a camada nova e a marca de antes dela.
    func pickMusic(_ model: AureaModel, _ done: @escaping (Int64, Int64) -> Void) {
        DocumentImportPicker.present(types: [.audio, .movie]) { urls in
            guard let url = urls?.first, let start = self.begin(model) else { return }
            model.importForMockup(url, kind: .audio) { done($0, start.mark) }
        }
    }
    func importMedia(_ layer: Int64, _ field: String, url: URL, video: Bool, model: AureaModel) {
        guard let start = begin(model) else { return }
        model.importForMockup(url, kind: video ? .video : .image) { from in
            let ok = self.changed(self.ask(["op": "media", "layer": layer, "field": field, "from": from, "mark": start.mark, "frames": start.frames], model), model)
            model.select(layerId: ok ? layer : from, openOptions: false)
        }
    }
    func clearMedia(_ layer: Int64, _ field: String, model: AureaModel) {
        changed(ask(["op": "media_clear", "layer": layer, "field": field], model), model)
    }

    /// Sem acento e em minúsculas: "cronometro" acha "Cronômetro".
    static func searchKey(_ text: String) -> String { text.folding(options: [.diacriticInsensitive, .caseInsensitive], locale: nil) }
}

// MARK: - A prévia (quadros que o próprio motor desenhou)

enum MockupPreviewArchive {
    static let frameW = 288, frameH = 360, columns = 5
    struct Segment { let offset: UInt64; let length: Int; let frames: Int; let fps: Int }
    private static let pack = Bundle.main.url(forResource: "mockup_previews", withExtension: "webppack")
    static let index: [String: Segment] = {
        guard let url = Bundle.main.url(forResource: "mockup_preview_index", withExtension: "json"), let data = try? Data(contentsOf: url),
              let raw = try? JSONDecoder().decode([String: [UInt64]].self, from: data) else { return [:] }
        var out: [String: Segment] = [:]
        for (key, f) in raw {
            guard f.count == 4, let length = Int(exactly: f[1]), (1...1_048_576).contains(length), let frames = Int(exactly: f[2]), (1...60).contains(frames),
                  let fps = Int(exactly: f[3]), (1...30).contains(fps) else { continue }
            out[key] = Segment(offset: f[0], length: length, frames: frames, fps: fps)
        }
        return out
    }()
    private static let cache: NSCache<NSString, CGImage> = {
        let cache = NSCache<NSString, CGImage>()
        cache.totalCostLimit = 32 * 1024 * 1024
        return cache
    }()
    static func atlas(_ id: String) -> CGImage? {
        let key = id as NSString
        if let hit = cache.object(forKey: key) { return hit }
        guard let s = index[id], let pack, let file = try? FileHandle(forReadingFrom: pack) else { return nil }
        defer { try? file.close() }
        guard let size = try? file.seekToEnd(), s.offset <= size, UInt64(s.length) <= size - s.offset, (try? file.seek(toOffset: s.offset)) != nil,
              let data = try? file.read(upToCount: s.length), data.count == s.length, let source = CGImageSourceCreateWithData(data as CFData, nil),
              let image = CGImageSourceCreateImageAtIndex(source, 0, [kCGImageSourceShouldCacheImmediately: true] as CFDictionary),
              image.width == frameW * columns, image.height == (s.frames + columns - 1) / columns * frameH else { return nil }
        cache.setObject(image, forKey: key, cost: image.bytesPerRow * image.height)
        return image
    }
}

/// Os quadros do modelo em laço; parado (ou com "reduzir movimento") fica um quadro só.
struct MockupPreview: View {
    let id: String
    let playing: Bool
    @State private var atlas: CGImage?
    @State private var began = Date()
    @Environment(\.accessibilityReduceMotion) private var still

    var body: some View {
        Group {
            if let atlas, let s = MockupPreviewArchive.index[id] {
                if playing && !still {
                    SwiftUI.TimelineView(.animation(minimumInterval: 1.0 / Double(s.fps))) { clock in
                        face(atlas, Int(max(0, clock.date.timeIntervalSince(began)) * Double(s.fps)) % s.frames)
                    }
                } else { face(atlas, min(s.frames - 1, s.frames * 3 / 5)) }
            } else { Color.clear }
        }
        .accessibilityHidden(true)
        .task(id: id) {
            began = Date()
            let key = id
            atlas = await Task.detached(priority: .userInitiated) { MockupPreviewArchive.atlas(key) }.value
        }
    }
    private func face(_ atlas: CGImage, _ frame: Int) -> some View {
        let w = MockupPreviewArchive.frameW, h = MockupPreviewArchive.frameH, n = MockupPreviewArchive.columns
        return Canvas { context, size in
            guard let crop = atlas.cropping(to: CGRect(x: frame % n * w, y: frame / n * h, width: w, height: h)) else { return }
            let scale = max(size.width / CGFloat(w), size.height / CGFloat(h))
            let dst = CGSize(width: CGFloat(w) * scale, height: CGFloat(h) * scale)
            context.draw(Image(decorative: crop, scale: 1), in: CGRect(x: (size.width - dst.width) / 2, y: (size.height - dst.height) / 2, width: dst.width, height: dst.height))
        }
    }
}

// MARK: - A biblioteca

/// "Modelos" no adicionar: busca, categorias e a grade. Tocar abre a prévia; Adicionar põe no
/// cabeçote e a ficha abre em seguida.
struct MockupsBrowserView: View {
    private static let all = "", favorites = "♥"
    @EnvironmentObject private var model: AureaModel
    @ObservedObject private var state = MockupState.shared
    @State private var category = MockupsBrowserView.all
    @State private var query = ""
    @State private var open: MockupModel?
    @FocusState private var typing: Bool

    private var shown: [MockupModel] {
        let words = MockupState.searchKey(query).split(separator: " ")
        return state.models.filter { m in
            if category == Self.favorites && !state.favorites.contains(m.id) { return false }
            if words.isEmpty { return category == Self.all || category == Self.favorites || m.category == category }
            let key = MockupState.searchKey(m.name + " " + m.words)
            return words.allSatisfy { key.contains($0) }
        }
    }
    private var tabs: [MinTab] {
        var list = [MinTab(id: Self.all, label: AureaText.t("mock_all"), tag: "mockups.cat.all")]
        if !state.favorites.isEmpty || category == Self.favorites { list.append(MinTab(id: Self.favorites, label: AureaText.t("mock_favorites"), tag: "mockups.cat.favorites")) }
        return list + state.categories.map { MinTab(id: $0.id, label: $0.name, tag: "mockups.cat.\($0.id)") }
    }

    var body: some View {
        VStack(spacing: 0) {
            if let item = open {
                BrowserTopBar(title: item.name, glyph: CupertinoGlyph.ChevronLeft, description: AureaText.t("shape3d_back"), tag: "mockups.back",
                              action: { open = nil }) { favorite(item) }
                MockupDetail(item: item) { close(); model.openPanel(.mockup) }
            } else {
                BrowserTopBar(title: AureaText.t("mock_title"), glyph: CupertinoGlyph.Xmark, description: AureaText.t("editor_fechar"), tag: "mockups.close", action: close)
                search
                MinTabs(tabs: tabs, selected: category, edge: 6) { category = $0; query = "" }
                grid
            }
        }
        .background(AureaColors.addPanel.ignoresSafeArea())
        .preferredColorScheme(.dark)
        .onAppear { state.load(model) }
        .accessibilityElement(children: .contain)
        .accessibilityIdentifier("mockups.browser")
    }
    private func close() { model.mockupsBrowser = false; model.showAddLayer = false }

    private func favorite(_ item: MockupModel) -> some View {
        let on = state.favorites.contains(item.id)
        return Button { state.toggleFavorite(item.id) } label: {
            CupertinoGlyph.text(on ? CupertinoGlyph.HeartFill : CupertinoGlyph.Heart, size: 20, color: on ? AureaColors.accent : AureaColors.text)
                .frame(width: 44, height: 42).contentShape(Rectangle())
        }
        .buttonStyle(AureaPressStyle())
        .accessibilityLabel(AureaText.t(on ? "mock_unfavorite" : "mock_favorite"))
        .accessibilityAddTraits(on ? [.isSelected] : [])
        .accessibilityIdentifier("mockups.favorite")
    }

    private var search: some View {
        HStack(spacing: 9) {
            CupertinoGlyph.text(CupertinoGlyph.Search, size: 17, color: AureaColors.muted)
            ZStack(alignment: .leading) {
                if query.isEmpty { Text(AureaText.t("mock_search")).font(.aurea(size: 15)).foregroundStyle(AureaColors.muted).accessibilityHidden(true) }
                TextField("", text: $query).font(.aurea(size: 15)).foregroundStyle(AureaColors.text).tint(AureaColors.accent)
                    .focused($typing).submitLabel(.search).autocorrectionDisabled().onSubmit { typing = false }
                    .accessibilityLabel(AureaText.t("mock_search")).accessibilityIdentifier("mockups.search")
            }
            if !query.isEmpty {
                Button { query = "" } label: { CupertinoGlyph.text(CupertinoGlyph.Xmark, size: 14, color: AureaColors.muted).frame(width: 44, height: 44).contentShape(Rectangle()) }
                    .buttonStyle(AureaPressStyle()).accessibilityLabel(AureaText.t("mock_clear"))
            }
        }
        .padding(.leading, 12)
        .frame(minHeight: 44)
        .background(AureaColors.addPanelDeep, in: RoundedRectangle(cornerRadius: 12))
        .padding(.horizontal, 12).padding(.top, 8)
        .onChange(of: query) { value in if !value.isEmpty && category != Self.favorites { category = Self.all } }
    }

    private var grid: some View {
        ScrollView {
            let list = shown
            if list.isEmpty {
                Text(AureaText.t(category == Self.favorites && query.isEmpty ? "mock_no_favorites" : "mock_empty"))
                    .font(.aurea(size: 14)).foregroundStyle(AureaColors.muted).multilineTextAlignment(.center)
                    .padding(.top, 48).padding(.horizontal, 24).frame(maxWidth: .infinity)
            }
            LazyVGrid(columns: [GridItem(.adaptive(minimum: 106), spacing: 10)], spacing: 12) {
                ForEach(list) { item in MockupCard(item: item, loved: state.favorites.contains(item.id)) { typing = false; open = item } }
            }
            .padding(.horizontal, 12).padding(.top, 6).padding(.bottom, 20)
        }
        .id(category)
        .accessibilityIdentifier("mockups.grid")
    }
}

private struct MockupCard: View {
    let item: MockupModel
    let loved: Bool
    let action: () -> Void
    @State private var visible = false
    var body: some View {
        Button(action: action) {
            VStack(alignment: .leading, spacing: 5) {
                Color.clear.aspectRatio(CGFloat(MockupPreviewArchive.frameW) / CGFloat(MockupPreviewArchive.frameH), contentMode: .fit)
                    .overlay { MockupPreview(id: item.id, playing: visible) }
                    .background(AureaColors.addPanelDeep)
                    .clipShape(RoundedRectangle(cornerRadius: 12))
                    .overlay(alignment: .topTrailing) { if loved { CupertinoGlyph.text(CupertinoGlyph.HeartFill, size: 13, color: AureaColors.accent).padding(7) } }
                Text(item.name).font(.aurea(size: 12, weight: .medium)).foregroundStyle(AureaColors.text).lineLimit(1).padding(.horizontal, 2)
            }
            .contentShape(Rectangle())
        }
        .buttonStyle(AureaPressStyle(shrink: 0.97))
        .onAppear { visible = true }.onDisappear { visible = false }
        .accessibilityLabel(item.name)
        .accessibilityIdentifier("mockups.item.\(item.id)")
    }
}

/// A prévia grande, a música (só nos modelos que tocam) e Adicionar.
private struct MockupDetail: View {
    @EnvironmentObject private var model: AureaModel
    let item: MockupModel
    let onAdded: () -> Void
    @State private var sounds: [MockupSound] = []
    @State private var sound: Int64 = 0
    var body: some View {
        VStack(spacing: 0) {
            ScrollView {
                VStack(spacing: 0) {
                    Color.clear.aspectRatio(CGFloat(MockupPreviewArchive.frameW) / CGFloat(MockupPreviewArchive.frameH), contentMode: .fit)
                        .overlay { MockupPreview(id: item.id, playing: true) }
                        .clipShape(RoundedRectangle(cornerRadius: 18))
                        .frame(maxWidth: 300).padding(.top, 14)
                    if item.music {
                        Text(AureaText.t("mock_which_music")).font(.aurea(size: 13, weight: .semibold)).foregroundStyle(AureaColors.muted)
                            .frame(maxWidth: .infinity, alignment: .leading).padding(.top, 18).padding(.bottom, 2).accessibilityAddTraits(.isHeader)
                        ForEach(sounds) { s in line(s.name, on: s.id == sound, tag: "mockups.sound.\(s.id)") { sound = sound == s.id ? 0 : s.id } }
                        line(AureaText.t("mock_import_music"), on: false, plus: true, tag: "mockups.sound.import") {
                            // A música entra junto com o modelo: um desfazer tira os dois.
                            MockupState.shared.pickMusic(model) { id, mark in if MockupState.shared.add(item, music: id, mark: mark, model: model) { onAdded() } }
                        }
                    }
                }
                .padding(.horizontal, 20)
            }
            Button { if MockupState.shared.add(item, music: sound, model: model) { onAdded() } } label: {
                Text(AureaText.t("mock_add")).font(.aurea(size: 16, weight: .semibold)).foregroundStyle(AureaColors.onAccent)
                    .frame(maxWidth: .infinity, minHeight: 50)
                    .background(AureaColors.accent, in: RoundedRectangle(cornerRadius: 14)).contentShape(Rectangle())
            }
            .buttonStyle(AureaPressStyle())
            .padding(.horizontal, 20).padding(.vertical, 12)
            .accessibilityIdentifier("mockups.add")
        }
        .onAppear {
            guard item.music else { return }
            sounds = MockupState.shared.sounds(model)
            sound = sounds.first?.id ?? 0
        }
        .accessibilityElement(children: .contain)
        .accessibilityIdentifier("mockups.detail")
    }
    private func line(_ text: String, on: Bool, plus: Bool = false, tag: String, action: @escaping () -> Void) -> some View {
        Button(action: action) {
            HStack(spacing: 12) {
                CupertinoGlyph.text(plus ? CupertinoGlyph.Plus : CupertinoGlyph.MusicNote, size: 17, color: on || plus ? AureaColors.accent : AureaColors.muted)
                Text(text).font(.aurea(size: 15)).foregroundStyle(AureaColors.text).lineLimit(1).frame(maxWidth: .infinity, alignment: .leading)
                if on { CupertinoGlyph.text(CupertinoGlyph.CheckmarkAlt, size: 16, color: AureaColors.accent) }
            }
            .frame(minHeight: 46).contentShape(Rectangle())
        }
        .buttonStyle(AureaPressStyle(shrink: 1))
        .accessibilityElement(children: .ignore).accessibilityLabel(text)
        .accessibilityAddTraits(on ? [.isButton, .isSelected] : [.isButton])
        .accessibilityIdentifier(tag)
    }
}

// MARK: - A ficha

/// O que se troca sem abrir o grupo: música, textos, imagens, cor, fundo e duração. Escrever e
/// arrastar são um desfazer só.
struct MockupPanelView: View {
    @EnvironmentObject private var model: AureaModel
    @ObservedObject private var state = MockupState.shared

    var body: some View {
        let _ = (state.revision, model.layers.count)
        let layer = model.primarySelection
        let sheet = layer.flatMap { state.sheet($0, model) }
        PanelFrame(rail: PanelRail(onBack: { model.panel = .none }, supportsAnimation: false)) {
            VStack(alignment: .leading, spacing: 0) {
                if let layer, let sheet { MockupFields(layer: layer, sheet: sheet) }
                else { Text(AureaText.t("mock_not_model")).font(.aurea(size: 13)).foregroundStyle(AureaColors.muted).padding(AmMetrics.inset) }
            }
            .amParams(true)
        }
        .accessibilityIdentifier("mockup.panel")
    }
}

private struct MockupFields: View {
    @EnvironmentObject private var model: AureaModel
    let layer: Int64
    let sheet: MockupSheet
    @State private var mark: Int64 = -1
    private var state: MockupState { MockupState.shared }

    var body: some View {
        VStack(alignment: .leading, spacing: 0) {
            if sheet.music { music }
            if sheet.musicTimed {
                AmChoiceRow(label: AureaText.t("mock_span"), options: [AureaText.t("mock_span_part"), AureaText.t("mock_span_full")], selected: sheet.musicWhole ? 1 : 0,
                            tag: "mockup.span") { state.set(layer, "span", $0 == 1 ? "full" : "part", model: model) }
            }
            ForEach(sheet.fields) { f in
                switch f.type {
                case "media": MockupMediaRow(layer: layer, field: f)
                case "number": number(f)
                default: MockupTextRow(layer: layer, field: f)
                }
            }
            AmColorRow(label: AureaText.t("mock_color"), rgba: sheet.accent, tag: "mockup.accent", onTap: color)
            if sheet.themed {
                AmChoiceRow(label: AureaText.t("mock_theme"), options: [AureaText.t("mock_dark"), AureaText.t("mock_light")], selected: sheet.light ? 1 : 0,
                            tag: "mockup.theme") { state.set(layer, "theme", $0 == 1 ? "light" : "dark", model: model) }
            }
            ruler("duration", AureaText.t("mock_duration"), sheet.seconds, step: 0.05, range: 0.5...3600, decimals: 1, unit: "s") { v, m in
                state.duration(layer, v, mark: m, model: model)
            }
        }
    }

    private func color() {
        let start = state.begin(model)?.mark ?? -1   // o passeio pelo seletor é um passo só
        let target = layer, owner = model
        model.colorSheet = ColorSheetRequest(title: AureaText.t("mock_color"), initial: sheet.accent, withAlpha: false, onChange: { r, g, b, _ in
            MockupState.shared.set(target, "accent", MockupState.hex(r, g, b), mark: start, model: owner)
        }, onDone: {})
    }

    private func number(_ f: MockupField) -> some View {
        let whole = f.max - f.min >= 20
        return ruler(f.id, f.label, Float(f.value) ?? f.min, step: whole ? 1 : 0.05, range: f.min...max(f.min + 0.001, f.max), decimals: whole ? 0 : 1, unit: "") { v, m in
            state.set(layer, f.id, String(v), mark: m, model: model)
        }
    }

    private func ruler(_ id: String, _ label: String, _ value: Float, step: Float, range: ClosedRange<Float>, decimals: Int, unit: String,
                       write: @escaping (Float, Int64) -> Void) -> some View {
        AmRuler(label: label, value: value, step: step, range: range, text: comUnidade(numeroPtBr(value, casas: decimals), unit), identifier: "mockup.field.\(id)",
                onBegin: { mark = state.begin(model)?.mark ?? -1 }, onValue: { write($0, mark) }, onEnd: { mark = -1 },
                onKeypad: {
                    model.numericKeypad = KeypadRequest(title: label, value: value, unit: unit, min: range.lowerBound, max: range.upperBound, decimals: decimals) { write($0, -1) }
                })
    }

    private var music: some View {
        let sounds = state.sounds(model), none = AureaText.t("mock_no_music")
        let options = [sheet.musicName.isEmpty ? none : sheet.musicName] + sounds.map(\.name) + [AureaText.t("mock_import_music")] + (sheet.musicName.isEmpty ? [] : [none])
        return AmChoiceRow(label: AureaText.t("mock_music"), options: options, selected: 0, tag: "mockup.music") { i in
            if i == 0 { return }
            if i <= sounds.count { state.music(layer, sounds[i - 1].id, model: model) }
            else if i == sounds.count + 1 { state.importMusic(layer, model: model) }
            else { state.music(layer, 0, model: model) }
        }
    }
}

private struct MockupTextRow: View {
    @EnvironmentObject private var model: AureaModel
    let layer: Int64
    let field: MockupField
    @State private var text = ""
    @State private var mark: Int64 = -1
    @FocusState private var focused: Bool
    var body: some View {
        HStack(spacing: 0) {
            AmLabel(label: field.label, active: focused)
            TextField("", text: $text, axis: .vertical).font(.aurea(size: 14)).foregroundStyle(AureaColors.text).tint(AureaColors.accent)
                .lineLimit(1...(field.type == "lines" ? 6 : 3)).focused($focused)
                .padding(.horizontal, 11).padding(.vertical, 10).frame(minHeight: 40)
                .background(AureaSkin.on ? AureaColors.chip : AureaColors.fxLowSurface, in: RoundedRectangle(cornerRadius: AureaSkin.radius(5)))
                .padding(.trailing, 10)
                .accessibilityLabel(field.label).accessibilityIdentifier("mockup.field.\(field.id)")
        }
        .padding(.vertical, 3)
        .onAppear { text = field.value }
        .onChange(of: field.value) { value in if !focused { text = value } }   // desfazer muda por fora
        .onChange(of: focused) { on in mark = on ? MockupState.shared.begin(model)?.mark ?? -1 : -1 }   // uma digitação = um desfazer
        .onChange(of: text) { value in if focused && value != field.value { MockupState.shared.set(layer, field.id, String(value.prefix(4000)), mark: mark, model: model) } }
    }
}

private struct MockupMediaRow: View {
    @EnvironmentObject private var model: AureaModel
    let layer: Int64
    let field: MockupField
    @State private var picking = false
    var body: some View {
        Group {
            if field.value.isEmpty {
                AmNavRow(glyph: CupertinoGlyph.Photo, label: field.label, tag: "mockup.media.\(field.id)", value: AureaText.t("mock_choose")) { picking = true }
            } else {
                AmChoiceRow(label: field.label, options: [field.value, AureaText.t("mock_replace"), AureaText.t("mock_remove")], selected: 0, tag: "mockup.media.\(field.id)") { i in
                    if i == 1 { picking = true } else if i == 2 { MockupState.shared.clearMedia(layer, field.id, model: model) }
                }
            }
        }
        .sheet(isPresented: $picking) {
            ShellMediaPicker(selectionLimit: 1, filter: .any(of: [.images, .videos])) { items in
                picking = false
                if let (url, video) = items.first { MockupState.shared.importMedia(layer, field.id, url: url, video: video, model: model) }
            }.ignoresSafeArea()
        }
    }
}
