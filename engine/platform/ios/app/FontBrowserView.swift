// =============================================================================
//  Aurea / platform / ios / app / FontBrowserView.swift
//
//  Omega conteúdo (área 06, P0-2 / P0-3 / P1-12): o NAVEGADOR DE FONTES em tela
//  cheia e as preferências de fonte do aparelho (favoritas, recentes, uso,
//  filtros). O mini navegador do modo de texto (TextEditModeView.swift) usa as
//  mesmas regras daqui. Par do FontBrowser.kt (mesmos ids e chaves).
// =============================================================================
import SwiftUI
import UIKit
import CoreText

/// Uma face da lista do motor (`availableFonts`, FontEntry).
struct ContentFontItem: Hashable {
    var family: String
    var style: String
    var weight: UInt32
    var italic: Bool
    var path: String
    var imported: Bool
    /// FontCategory do motor: 0 sem serifa, 1 serifa, 2 display, 3 manuscrita, 4 mono.
    var category: Int
    /// Bits de escrita (FontScript do motor).
    var scripts: Int

    init(family: String, style: String = "", weight: UInt32 = 400, italic: Bool = false, path: String = "",
         imported: Bool = false, category: Int = 0, scripts: Int = FontScripts.latin) {
        self.family = family; self.style = style; self.weight = weight; self.italic = italic; self.path = path
        self.imported = imported; self.category = category; self.scripts = scripts
    }

    init(_ d: [String: Any]) {
        let path = d["path"] as? String ?? ""
        self.init(family: d["family"] as? String ?? "", style: d["style"] as? String ?? "",
                  weight: (d["weight"] as? NSNumber)?.uint32Value ?? 400, italic: (d["italic"] as? NSNumber)?.boolValue ?? false,
                  path: path,
                  imported: (d["imported"] as? NSNumber)?.boolValue ?? path.hasPrefix(AureaPaths.documents.path),
                  category: (d["category"] as? NSNumber)?.intValue ?? 0,
                  scripts: (d["scripts"] as? NSNumber)?.intValue ?? FontScripts.latin)
    }

    var name: String { "\(family) \(style)".trimmingCharacters(in: .whitespaces) }
    /// Chave da face nas preferências: "família|peso|itálico" (a mesma do Android).
    var key: String { "\(family)|\(weight)|\(italic ? 1 : 0)" }
}

/// As fontes que o motor conhece (relidas ao abrir o modo de texto e o navegador).
@MainActor final class FontLibrary: ObservableObject {
    static let shared = FontLibrary()
    @Published private(set) var items: [ContentFontItem] = []

    func reload(_ engine: AureaEngine) {
        items = engine.availableFonts().map { ContentFontItem($0) }.filter { !$0.family.isEmpty }
    }

    /// TTF/OTF/coleção/WOFF copiado para Documents/Media (pasta que o motor varre
    /// ao abrir), registrado no CoreText e no motor. Devolve a face importada.
    @discardableResult
    func importFont(_ url: URL, model: AureaModel) -> ContentFontItem? {
        guard ["ttf", "otf", "ttc", "otc", "woff"].contains(url.pathExtension.lowercased()) else {
            model.toast = AureaText.t("msg_use_uma_fonte_ttf_ou_otf"); return nil
        }
        let scoped = url.startAccessingSecurityScopedResource()
        defer { if scoped { url.stopAccessingSecurityScopedResource() } }
        AureaPaths.ensureDirectories()
        let destination = AureaPaths.mediaDestination(for: url.lastPathComponent)
        do { try AureaPaths.copyImport(url, to: destination) }
        catch { model.toast = AureaText.t("msg_nao_deu_para_ler_essa_fonte"); return nil }
        guard let font = model.engine.importFont(atPath: destination.path) else {
            try? FileManager.default.removeItem(at: destination)
            model.toast = AureaText.t("msg_nao_deu_para_ler_essa_fonte"); return nil
        }
        FontImportPicker.registerWithCoreText((font["path"] as? String).map { URL(fileURLWithPath: $0) } ?? destination)
        reload(model.engine)
        model.toast = AureaText.t("msg_fonte_importada", font["family"] as? String ?? "")
        return ContentFontItem(font)
    }
}

/// Bits de escrita do motor (FontEntry::scripts) e categorias (FontEntry::category).
enum FontScripts {
    static let latin = 1 << 0
    static let greek = 1 << 1
    static let cyrillic = 1 << 2
    static let hebrew = 1 << 3
    static let arabic = 1 << 4
    static let thai = 1 << 5
    static let korean = 1 << 6
    static let japanese = 1 << 7
    static let chinese = 1 << 8
    static let devanagari = 1 << 9
    /// A ordem do menu "Escrita" (bit, rótulo).
    static let menu: [(Int, String)] = [
        (latin, "om_fb_script_latin"), (greek, "om_fb_script_greek"), (cyrillic, "om_fb_script_cyrillic"),
        (hebrew, "om_fb_script_hebrew"), (arabic, "om_fb_script_arabic"), (thai, "om_fb_script_thai"),
        (korean, "om_fb_script_korean"), (japanese, "om_fb_script_japanese"), (chinese, "om_fb_script_chinese"),
        (devanagari, "om_fb_script_devanagari"),
    ]
    /// Categorias (FontCategory do motor).
    static let categories: [(Int, String)] = [
        (0, "om_fb_cat_sans"), (1, "om_fb_cat_serif"), (2, "om_fb_cat_display"), (3, "om_fb_cat_handwriting"), (4, "om_fb_cat_mono"),
    ]
    static let categoryTags = ["sans", "serif", "display", "handwriting", "mono"]
    static let filterFavorite = 1 << 5
    static let filterImported = 1 << 6

    /// Amostra própria do AUREA: latim, ou — se a face cobre UMA só escrita não
    /// latina — uma amostra curta dessa escrita (+ "Abcd" no navegador).
    static func sample(_ scripts: Int, long: Bool) -> String {
        var other = scripts & ~latin
        // Grego e cirílico vêm de brinde em fontes de outras escritas: não contam.
        let primary = japanese | korean | chinese | arabic | hebrew | thai | devanagari
        if other & primary != 0 { other &= ~(greek | cyrillic) }
        if other & (japanese | korean) != 0 { other &= ~chinese }
        let own: String?
        switch other {
        case greek: own = "Αβγ"
        case cyrillic: own = "Абв"
        case hebrew: own = "אבג"
        case arabic: own = "أبج"
        case thai: own = "กขค"
        case korean: own = "가나다"
        case japanese: own = "あいう"
        case chinese: own = "中文字"
        case devanagari: own = "कखग"
        default: own = nil
        }
        guard let own else { return long ? "Abcdefg" : "Abc" }
        return long ? "\(own) Abcd" : own
    }
}

/// Busca da referência: o início do nome ou o início de uma palavra dele
/// (posição em caracteres; −1 = não casa; busca vazia = 0).
func fontMatches(_ name: String, _ query: String) -> Int {
    let q = query.trimmingCharacters(in: .whitespaces).lowercased()
    if q.isEmpty { return 0 }
    let n = name.lowercased()
    if n.hasPrefix(q) { return 0 }
    guard let range = n.range(of: " " + q) else { return -1 }
    return n.distance(from: n.startIndex, to: range.lowerBound) + 1
}

// MARK: - F11: pastas para fontes importadas

// F11 (1.2.0): organização do app (como as favoritas): o motor não sabe delas.
// Uma pasta é {id, nome}; cada face entra em no máximo uma pasta pela chave
// "família|peso|itálico" (`ContentFontItem.key`). Apagar uma pasta só tira o
// mapa: as fontes voltam para a lista geral e nenhum arquivo é apagado. Par do
// `FontFolders` do FontFolders.kt (mesmas regras e o MESMO JSON, guardado em
// UserDefaults "aurea.fonts.folders" aqui e em "aurea.fonts" → "folders" no Android):
//
//   {"v":1,"folders":[{"id":"f1","name":"Montserrat"}],"map":{"Montserrat|400|0":"f1"}}

/// Uma pasta de fontes importadas.
struct FontFolder: Hashable {
    let id: String
    var name: String
}

/// As pastas em ordem e o mapa chave-da-face → id da pasta.
struct FontFolderState: Equatable {
    var folders: [FontFolder] = []
    var map: [String: String] = [:]
}

/// Sugestão feita ao importar: guardar `keys` na pasta `name` (criada se não existir).
struct FontGroupOffer: Equatable {
    let name: String
    let keys: [String]
}

/// A grade do modo pastas: cada pasta com os índices das suas faces na lista
/// visível, e os índices das faces sem pasta (a lista geral).
struct FontFolderSections {
    struct Entry { let folder: FontFolder; let members: [Int] }
    let folders: [Entry]
    let loose: [Int]
}

/// As contas puras das pastas (gêmeas do FontFolders.kt; casos em check_content_editors.py).
enum FontFolders {
    static let version = 1
    /// Nome com no máximo 60 caracteres, sem espaços nas pontas.
    static let nameMax = 60
    /// Palavras de peso/itálico que algumas fontes põem no FIM do nome da família.
    private static let styleWords: Set<String> = [
        "thin", "hairline", "extralight", "ultralight", "light", "book", "regular", "normal", "medium",
        "semibold", "demibold", "bold", "extrabold", "ultrabold", "black", "heavy", "italic", "oblique",
        "extra", "semi", "demi", "ultra",
    ]

    static func cleanName(_ name: String) -> String {
        let collapsed = name.split(whereSeparator: { $0.isWhitespace }).joined(separator: " ")
        return String(collapsed.prefix(nameMax)).trimmingCharacters(in: .whitespaces)
    }

    static func decode(_ json: String?) -> FontFolderState {
        guard let json, let data = json.data(using: .utf8),
              let root = (try? JSONSerialization.jsonObject(with: data)) as? [String: Any] else { return FontFolderState() }
        var folders: [FontFolder] = []
        var ids = Set<String>()
        for entry in root["folders"] as? [Any] ?? [] {
            guard let f = entry as? [String: Any], let id = f["id"] as? String else { continue }
            let name = cleanName(f["name"] as? String ?? "")
            guard !id.isEmpty, !name.isEmpty, !ids.contains(id) else { continue }
            ids.insert(id)
            folders.append(FontFolder(id: id, name: name))
        }
        var map: [String: String] = [:]
        for (key, value) in root["map"] as? [String: Any] ?? [:] {
            if let id = value as? String, ids.contains(id) { map[key] = id }
        }
        return FontFolderState(folders: folders, map: map)
    }

    static func encode(_ s: FontFolderState) -> String {
        let root: [String: Any] = [
            "v": version,
            "folders": s.folders.map { ["id": $0.id, "name": $0.name] },
            "map": s.map,
        ]
        guard let data = try? JSONSerialization.data(withJSONObject: root, options: [.sortedKeys]),
              let text = String(data: data, encoding: .utf8) else { return "{}" }
        return text
    }

    static func folderOf(_ s: FontFolderState, _ key: String) -> FontFolder? {
        guard let id = s.map[key] else { return nil }
        return s.folders.first { $0.id == id }
    }

    static func findByName(_ s: FontFolderState, _ name: String) -> FontFolder? {
        let n = cleanName(name)
        return s.folders.first { $0.name.caseInsensitiveCompare(n) == .orderedSame }
    }

    /// Próximo id livre: "f1", "f2"… (o maior número + 1).
    private static func nextId(_ s: FontFolderState) -> String {
        let top = s.folders.map { Int($0.id.hasPrefix("f") ? String($0.id.dropFirst()) : $0.id) ?? 0 }.max() ?? 0
        return "f\(top + 1)"
    }

    /// Cria a pasta no fim da lista. Já existe uma com esse nome (sem diferenciar
    /// maiúsculas)? Devolve a dela. Nome vazio: nada muda (id nulo).
    static func create(_ s: FontFolderState, _ name: String) -> (FontFolderState, String?) {
        let n = cleanName(name)
        if n.isEmpty { return (s, nil) }
        if let found = findByName(s, n) { return (s, found.id) }
        let id = nextId(s)
        var out = s
        out.folders.append(FontFolder(id: id, name: n))
        return (out, id)
    }

    /// Renomeia. Se OUTRA pasta já tem o nome novo, as duas viram uma só: as
    /// fontes desta vão para aquela e esta some.
    static func rename(_ s: FontFolderState, _ id: String, _ name: String) -> FontFolderState {
        let n = cleanName(name)
        if n.isEmpty || !s.folders.contains(where: { $0.id == id }) { return s }
        if let other = s.folders.first(where: { $0.id != id && $0.name.caseInsensitiveCompare(n) == .orderedSame }) {
            return FontFolderState(folders: s.folders.filter { $0.id != id },
                                   map: s.map.mapValues { $0 == id ? other.id : $0 })
        }
        var out = s
        out.folders = s.folders.map { $0.id == id ? FontFolder(id: id, name: n) : $0 }
        return out
    }

    /// Apaga a pasta: as fontes dela voltam para a lista geral (nenhum arquivo sai).
    static func delete(_ s: FontFolderState, _ id: String) -> FontFolderState {
        FontFolderState(folders: s.folders.filter { $0.id != id }, map: s.map.filter { $0.value != id })
    }

    /// Move as faces para a pasta `id`; id nulo (ou desconhecido) = lista geral.
    static func move(_ s: FontFolderState, _ keys: [String], _ id: String?) -> FontFolderState {
        let target = id.flatMap { want in s.folders.contains(where: { $0.id == want }) ? want : nil }
        var out = s
        for key in keys { out.map[key] = target }
        return out
    }

    /// A face foi apagada do app: sai do mapa.
    static func forget(_ s: FontFolderState, _ key: String) -> FontFolderState {
        var out = s
        out.map[key] = nil
        return out
    }

    /// "Montserrat SemiBold" → "Montserrat"; "Inter Extra Light Italic" → "Inter".
    static func baseFamily(_ family: String) -> String {
        let trimmed = family.trimmingCharacters(in: .whitespaces)
        var tokens = trimmed.split(whereSeparator: { $0.isWhitespace || $0 == "_" || $0 == "-" }).map(String.init)
        while tokens.count > 1, let last = tokens.last, styleWords.contains(last.lowercased()) { tokens.removeLast() }
        let joined = tokens.joined(separator: " ")
        return joined.isEmpty ? trimmed : joined
    }

    /// Sugestões ao importar: as faces do lote (família, chave) são juntadas pela
    /// família de base. Vira sugestão o grupo com 2+ faces que ainda não estão em
    /// pasta — ou 1+ quando já existe uma pasta com esse nome.
    static func offers(_ s: FontFolderState, _ imported: [(String, String)]) -> [FontGroupOffer] {
        var order: [String] = []
        var groups: [String: (name: String, keys: [String])] = [:]
        for (family, key) in imported {
            let base = cleanName(baseFamily(family))
            if base.isEmpty { continue }
            let id = base.lowercased()
            if groups[id] == nil { groups[id] = (base, []); order.append(id) }
            if !groups[id]!.keys.contains(key) { groups[id]!.keys.append(key) }
        }
        return order.compactMap { id in
            guard let g = groups[id] else { return nil }
            let loose = g.keys.filter { s.map[$0] == nil }
            let minimum = findByName(s, g.name) != nil ? 1 : 2
            return loose.count >= minimum ? FontGroupOffer(name: g.name, keys: loose) : nil
        }
    }

    /// "Agrupar": a pasta com o nome da sugestão (criada ou a que já existe) recebe as faces.
    static func accept(_ s: FontFolderState, _ offer: FontGroupOffer) -> (FontFolderState, String?) {
        let (created, id) = create(s, offer.name)
        guard let id else { return (s, nil) }
        return (move(created, offer.keys, id), id)
    }

    /// Separa a lista visível (chaves na ordem da tela) em pastas e lista geral.
    /// Com busca, pastas sem nenhuma face encontrada somem.
    static func sections(_ keys: [String], _ s: FontFolderState, searching: Bool) -> FontFolderSections {
        let known = Set(s.folders.map(\.id))
        var byFolder: [String: [Int]] = [:]
        var loose: [Int] = []
        for (i, key) in keys.enumerated() {
            if let id = s.map[key], known.contains(id) { byFolder[id, default: []].append(i) } else { loose.append(i) }
        }
        let folders = s.folders.map { FontFolderSections.Entry(folder: $0, members: byFolder[$0.id] ?? []) }
            .filter { !searching || !$0.members.isEmpty }
        return FontFolderSections(folders: folders, loose: loose)
    }
}

/// Preferências de fonte do aparelho: favoritas, recentes (até 12), quantas
/// vezes cada uma foi usada ("Mais usadas"), ordenação, filtros e escrita.
@MainActor final class FontPrefs: ObservableObject {
    static let shared = FontPrefs()
    private let defaults = UserDefaults.standard

    @Published private(set) var favorites: Set<String>
    @Published private(set) var recents: [String]
    @Published private(set) var useCount: [String: Int]
    /// 0 mais usadas, 1 A–Z.
    @Published private(set) var sort: Int
    /// Bits 0..4 categorias, 5 favoritas, 6 importadas.
    @Published private(set) var filters: Int
    /// Bit da escrita escolhida (0 = todas).
    @Published private(set) var script: Int
    /// F11: pastas das fontes importadas (UserDefaults "aurea.fonts.folders", JSON de `FontFolders`).
    @Published private(set) var folders: FontFolderState
    /// F11: sugestões de agrupar feitas ao importar (a primeira é a que aparece).
    @Published private(set) var groupOffers: [FontGroupOffer] = []

    private init() {
        favorites = Set(defaults.stringArray(forKey: "aurea.fonts.favorites") ?? [])
        recents = defaults.stringArray(forKey: "aurea.fonts.recents") ?? []
        useCount = (defaults.dictionary(forKey: "aurea.fonts.useCount") as? [String: Int]) ?? [:]
        sort = min(1, max(0, defaults.integer(forKey: "aurea.fonts.sort")))
        filters = defaults.integer(forKey: "aurea.fonts.filters")
        script = defaults.integer(forKey: "aurea.fonts.script")
        folders = FontFolders.decode(defaults.string(forKey: "aurea.fonts.folders"))
    }

    func toggleFavorite(_ f: ContentFontItem) {
        if favorites.contains(f.key) { favorites.remove(f.key) } else { favorites.insert(f.key) }
        defaults.set(Array(favorites), forKey: "aurea.fonts.favorites")
    }

    /// A face foi aplicada: vai para o topo das recentes e conta um uso.
    func recordUse(_ f: ContentFontItem) {
        recents = Array(([f.key] + recents.filter { $0 != f.key }).prefix(12))
        useCount[f.key, default: 0] += 1
        defaults.set(recents, forKey: "aurea.fonts.recents")
        defaults.set(useCount, forKey: "aurea.fonts.useCount")
    }

    func setSort(_ v: Int) { sort = v; defaults.set(v, forKey: "aurea.fonts.sort") }
    func toggleFilter(_ bit: Int) { filters ^= bit; defaults.set(filters, forKey: "aurea.fonts.filters") }
    func setScript(_ bit: Int) { script = bit; defaults.set(bit, forKey: "aurea.fonts.script") }

    // MARK: F11: pastas das fontes importadas

    private func saveFolders(_ s: FontFolderState) {
        folders = s
        defaults.set(FontFolders.encode(s), forKey: "aurea.fonts.folders")
    }

    /// Cria (ou acha pelo nome) a pasta; devolve o id, nil para nome vazio.
    @discardableResult func createFolder(_ name: String) -> String? {
        let (s, id) = FontFolders.create(folders, name)
        saveFolders(s)
        return id
    }

    func renameFolder(_ id: String, _ name: String) { saveFolders(FontFolders.rename(folders, id, name)) }

    /// As fontes da pasta voltam para a lista geral; nenhum arquivo é apagado.
    func deleteFolder(_ id: String) { saveFolders(FontFolders.delete(folders, id)) }

    /// `id` nil = lista geral.
    func moveToFolder(_ keys: [String], _ id: String?) { saveFolders(FontFolders.move(folders, keys, id)) }

    /// A fonte importada foi apagada: sai do mapa das pastas.
    func forgetFont(_ key: String) { saveFolders(FontFolders.forget(folders, key)) }

    /// Depois de um lote importado: guarda as sugestões de agrupar por família.
    func offerGrouping(_ imported: [ContentFontItem]) {
        let pending = Set(groupOffers.flatMap(\.keys))
        let fresh = FontFolders.offers(folders, imported.filter { !pending.contains($0.key) }.map { ($0.family, $0.key) })
        if !fresh.isEmpty { groupOffers += fresh }
    }

    /// Resposta à primeira sugestão; "Agrupar" devolve o nome da pasta usada.
    @discardableResult func answerGroupOffer(_ accept: Bool) -> String? {
        guard let offer = groupOffers.first else { return nil }
        groupOffers.removeFirst()
        guard accept else { return nil }
        let (s, id) = FontFolders.accept(folders, offer)
        saveFolders(s)
        return s.folders.first { $0.id == id }?.name
    }

    /// O mini navegador (regra da referência): favoritas em A–Z; recentes sem as
    /// 3 primeiras favoritas — todas sem favoritas, senão max(6 − favoritas, 3);
    /// a fonte atual na frente se não estiver na lista. Cabeçalho 1 = relógio
    /// (1ª recente), 2 = estrela (1ª favorita).
    func miniList(_ all: [ContentFontItem], current: ContentFontItem?) -> [(ContentFontItem?, Int)] {
        var byKey: [String: ContentFontItem] = [:]
        for f in all where byKey[f.key] == nil { byKey[f.key] = f }
        let favs = favorites.compactMap { byKey[$0] }.sorted { $0.name.localizedCaseInsensitiveCompare($1.name) == .orderedAscending }
        let firstFavs = Set(favs.prefix(3).map(\.key))
        let rec = recents.compactMap { byKey[$0] }.filter { !firstFavs.contains($0.key) }
        let n = favs.isEmpty ? rec.count : max(6 - favs.count, 3)
        let recShown = Array(rec.prefix(n))
        let listed = Set((recShown + favs).map(\.key))
        var out: [(ContentFontItem?, Int)] = []
        if current == nil || !listed.contains(current!.key) { out.append((current, 0)) }
        for (i, f) in recShown.enumerated() { out.append((f, i == 0 ? 1 : 0)) }
        for (i, f) in favs.enumerated() { out.append((f, i == 0 ? 2 : 0)) }
        return out
    }
}

/// Prévia de cada face na PRÓPRIA fonte (registrada no CoreText uma vez por arquivo).
enum ContentFontPreview {
    private static var names: [String: String] = [:]
    private static var missing = Set<String>()

    /// nil = arquivo sem face legível (a prévia sai na fonte do app, em texto secundário).
    static func font(_ item: ContentFontItem?, size: CGFloat) -> Font? {
        guard let item else { return .aurea(size: size) }
        if item.path.isEmpty { return item.family.isEmpty ? .aurea(size: size) : .custom(item.family, size: size) }
        if missing.contains(item.path) { return nil }
        if let name = names[item.path] { return .custom(name, size: size) }
        let url = URL(fileURLWithPath: item.path)
        guard FileManager.default.fileExists(atPath: item.path) else { missing.insert(item.path); return nil }
        CTFontManagerRegisterFontsForURL(url as CFURL, .process, nil)
        let descriptors = CTFontManagerCreateFontDescriptorsFromURL(url as CFURL) as? [CTFontDescriptor] ?? []
        // A face pedida (peso/itálico) quando o arquivo traz várias.
        let wanted = descriptors.first { d in
            guard let style = CTFontDescriptorCopyAttribute(d, kCTFontStyleNameAttribute) as? String else { return false }
            return !item.style.isEmpty && style.caseInsensitiveCompare(item.style) == .orderedSame
        } ?? descriptors.first
        guard let name = wanted.flatMap({ CTFontDescriptorCopyAttribute($0, kCTFontNameAttribute) as? String }) else {
            missing.insert(item.path); return nil
        }
        names[item.path] = name
        return .custom(name, size: size)
    }
}

// MARK: - O navegador em tela cheia

/// Barra ‹ · ☰ · título · 🔍, grade de 2 colunas com uma célula de 100 pt por
/// face, ★ para favoritar, ícone das importadas (detalhes e "Apagar fonte") e a
/// gaveta de filtros. Tocar na célula aplica a face (`onPick`) e fecha.
///
/// F11: só com a categoria "Importadas" ligada (sem outra categoria nem
/// favoritas), a grade mostra as PASTAS (linhas que abrem e fecham, com
/// renomear/apagar) e depois a lista geral; o "+" da barra cria uma pasta.
/// Segurar uma fonte importada (em qualquer modo) começa a seleção múltipla,
/// com "Mover para pasta…".
struct FontBrowserView: View {
    @EnvironmentObject private var model: AureaModel
    @ObservedObject private var library = FontLibrary.shared
    @ObservedObject private var prefs = FontPrefs.shared
    let onPick: (ContentFontItem) -> Void
    let onDismiss: () -> Void

    @State private var query = ""
    @State private var searching = false
    @State private var drawer = false
    @State private var details: ContentFontItem?
    @State private var confirmDelete = false
    @FocusState private var searchFocused: Bool
    // F11: seleção (chaves das faces), pastas abertas e os diálogos das pastas.
    @State private var selected: Set<String> = []
    @State private var expanded: Set<String> = []
    @State private var folderPrompt: FolderPrompt?
    @State private var folderToDelete: FontFolder?
    @State private var moving = false
    @State private var folderMenu: String?

    /// F11: o que o pedido de nome faz: renomear `folderId` ou criar (nil);
    /// `moveSelected` = mover a seleção para a nova pasta.
    private struct FolderPrompt {
        let id = UUID()
        let folderId: String?
        let initial: String
        let moveSelected: Bool
    }

    /// F11: modo pastas = só "Importadas" (a lista visível tem só fontes importadas).
    private var folderMode: Bool {
        let f = prefs.filters
        return f & FontScripts.filterImported != 0 && f & FontScripts.filterFavorite == 0 && (0...4).allSatisfy { f & (1 << $0) == 0 }
    }

    private var searchingText: Bool { !query.trimmingCharacters(in: .whitespaces).isEmpty }

    private var visible: [ContentFontItem] {
        let filters = prefs.filters, script = prefs.script
        let cats = Set((0...4).filter { filters & (1 << $0) != 0 })
        let importedOn = filters & FontScripts.filterImported != 0
        let favOn = filters & FontScripts.filterFavorite != 0
        let noCategory = cats.isEmpty && !importedOn
        let list = library.items.filter { f in
            let fav = prefs.favorites.contains(f.key)
            let catOk = noCategory || cats.contains(f.category) || (importedOn && f.imported)
            let scriptOk = script == 0 || (f.scripts & script) != 0
            return ((favOn && fav) || (catOk && scriptOk && (!favOn || !noCategory || fav))) && fontMatches(f.name, query) >= 0
        }
        func alpha(_ a: ContentFontItem, _ b: ContentFontItem) -> Bool {
            let c = a.family.localizedCaseInsensitiveCompare(b.family)
            if c != .orderedSame { return c == .orderedAscending }
            if a.italic != b.italic { return !a.italic }
            return a.weight < b.weight
        }
        if prefs.sort == 0 {
            return list.sorted { a, b in
                let ua = prefs.useCount[a.key] ?? 0, ub = prefs.useCount[b.key] ?? 0
                return ua != ub ? ua > ub : alpha(a, b)
            }
        }
        return list.sorted(by: alpha)
    }

    private var title: String {
        let filters = prefs.filters
        let cats = FontScripts.categories.filter { filters & (1 << $0.0) != 0 }
        let favOn = filters & FontScripts.filterFavorite != 0
        let importedOn = filters & FontScripts.filterImported != 0
        let count = cats.count + (favOn ? 1 : 0) + (importedOn ? 1 : 0)
        let scriptLabel = FontScripts.menu.first { $0.0 == prefs.script }?.1
        if count == 0 && scriptLabel == nil { return AureaText.t("om_fb_title_all") }
        if count == 0, let scriptLabel { return AureaText.t("om_fb_title_of", AureaText.t(scriptLabel)) }
        if count == 1 && scriptLabel == nil {
            return AureaText.t("om_fb_title_of", AureaText.t(cats.first?.1 ?? (favOn ? "om_fb_cat_favorite" : "om_fb_cat_imported")))
        }
        return AureaText.t("om_fb_title_filtered")
    }

    var body: some View {
        ZStack(alignment: .topLeading) {
            AureaColors.contentBrowser.ignoresSafeArea()
            VStack(spacing: 0) {
                if selected.isEmpty { bar } else { selectionBar }
                let rows = visible
                let sections = folderMode ? FontFolders.sections(rows.map(\.key), prefs.folders, searching: searchingText) : nil
                if rows.isEmpty && (sections?.folders.isEmpty ?? true) {
                    Text(AureaText.t("om_fb_empty")).font(.aurea(size: 13)).foregroundStyle(AureaColors.muted)
                        .frame(maxWidth: .infinity, maxHeight: .infinity)
                } else {
                    ScrollView {
                        if sections != nil && selected.isEmpty && !rows.isEmpty {
                            Text(AureaText.t("fonts_select_hint")).font(.aurea(size: 12)).foregroundStyle(AureaColors.muted)
                                .frame(maxWidth: .infinity, alignment: .leading)
                                .padding(.horizontal, 10).padding(.top, 8)
                                .accessibilityIdentifier("fonts.folder.hint")
                        }
                        LazyVGrid(columns: [GridItem(.flexible(), spacing: 6), GridItem(.flexible(), spacing: 6)], spacing: 6) {
                            if let sections {
                                folderGrid(sections, rows)
                            } else {
                                ForEach(rows, id: \.self) { f in cell(f) }
                            }
                        }
                        .padding(8)
                    }
                    .accessibilityIdentifier("font.browser.grid")
                }
            }
            if drawer {
                HStack(spacing: 0) {
                    filterDrawer
                    AureaColors.fxScrim.contentShape(Rectangle()).onTapGesture { drawer = false }
                        .accessibilityLabel(AureaText.t("common_close"))
                }
                .ignoresSafeArea(edges: .bottom)
            }
            if let f = details {
                if confirmDelete {
                    AureaAlert(title: AureaText.t("om_fb_delete_confirm"), confirmLabel: AureaText.t("om_fb_delete_font"), destructive: true,
                               onConfirm: { if model.removeImportedFont(f) { model.toast = AureaText.t("om_fb_deleted") } },
                               onDismiss: { details = nil; confirmDelete = false })
                } else {
                    AureaDialog(title: f.name, message: importedOn(f).map { AureaText.t("om_fb_imported_on", $0) }, actions: [
                        DialogAction(AureaText.t("common_close"), role: .negative),
                        DialogAction(AureaText.t("om_fb_delete_font"), role: .neutral, destructive: true, dismiss: false,
                                     tag: "font.item.\(f.key).delete") { confirmDelete = true },
                    ], onDismiss: { details = nil }, tag: "font.details")
                }
            }
            // F11: nova pasta / renomear (o nome vazio não confirma), apagar pasta e mover.
            if let prompt = folderPrompt {
                AureaNamePrompt(title: AureaText.t(prompt.folderId == nil ? "fonts_folder_new" : "fonts_folder_rename"),
                                initial: prompt.initial,
                                onConfirm: { name in confirmFolderName(prompt, name) },
                                onDismiss: { folderPrompt = nil })
                    .id(prompt.id)
            }
            if let folder = folderToDelete {
                AureaAlert(title: AureaText.t("fonts_folder_delete_q", folder.name), message: AureaText.t("fonts_folder_delete_msg"),
                           confirmLabel: AureaText.t("fonts_folder_delete"), destructive: true,
                           onConfirm: { prefs.deleteFolder(folder.id); expanded.remove(folder.id) },
                           onDismiss: { folderToDelete = nil })
            }
            if moving { moveDialog }
            // A capa do navegador fica por cima da raiz: a sugestão de agrupar aparece aqui também.
            FontGroupOfferHost()
        }
        .foregroundStyle(AureaColors.text)
        .accessibilityElement(children: .contain)
        .accessibilityIdentifier("font.browser")
        .onAppear { library.reload(model.engine) }
    }

    private var bar: some View {
        HStack(spacing: 0) {
            barIcon(AureaText.t("common_close"), "font.browser.close", action: onDismiss) {
                CupertinoGlyph.text(CupertinoGlyph.ChevronLeft, size: 22).mirrorsInRtl()
            }
            if !searching {
                barIcon(AureaText.t("om_fb_menu_cd"), "font.browser.menu", action: { drawer = true }) {
                    CupertinoGlyph.text(CupertinoGlyph.LineHorizontal3, size: 22)
                }
            }
            ZStack {
                if searching {
                    TextField(AureaText.t("panel_buscar_fonte"), text: $query)
                        .font(.aurea(size: 14)).foregroundStyle(AureaColors.accent).tint(AureaColors.accent)
                        .textInputAutocapitalization(.never).autocorrectionDisabled()
                        .submitLabel(.done)
                        .focused($searchFocused)
                        .accessibilityIdentifier("font.browser.search.field")
                        .onAppear { searchFocused = true }
                } else {
                    Text(title).font(.aurea(size: 14, weight: .semibold)).lineLimit(1)
                        .accessibilityAddTraits(.isHeader)
                }
            }
            .frame(maxWidth: .infinity)
            // F11: "+" da nova pasta (só no modo pastas, fora da busca).
            if !searching && folderMode {
                barIcon(AureaText.t("fonts_folder_new"), "fonts.folder.new", action: {
                    folderPrompt = FolderPrompt(folderId: nil, initial: "", moveSelected: false)
                }) {
                    CupertinoGlyph.text(CupertinoGlyph.Plus, size: 20)
                }
            }
            if searching {
                barIcon(AureaText.t("common_cancel"), "font.browser.search.cancel", action: { searching = false; query = "" }) {
                    CupertinoGlyph.text(CupertinoGlyph.Xmark, size: 20)
                }
            } else {
                barIcon(AureaText.t("om_fb_search_cd"), "font.browser.search", action: { searching = true }) {
                    CupertinoGlyph.text(CupertinoGlyph.Search, size: 20)
                }
            }
        }
        .frame(height: 44)
        .overlay(alignment: .bottom) { AureaColors.contentBrowserLine.frame(height: 0.5) }
    }

    /// F11: a barra da seleção múltipla: ✕ · "Selecionadas: N" · "Mover para pasta…".
    private var selectionBar: some View {
        HStack(spacing: 0) {
            barIcon(AureaText.t("common_cancel"), "fonts.select.cancel", action: { selected = [] }) {
                CupertinoGlyph.text(CupertinoGlyph.Xmark, size: 20)
            }
            Text(AureaText.t("fonts_selected_count", selected.count)).font(.aurea(size: 14, weight: .semibold)).lineLimit(1)
                .frame(maxWidth: .infinity, alignment: .leading)
                .accessibilityAddTraits(.isHeader)
            Button { moving = true } label: {
                Text(AureaText.t("fonts_move_to_folder")).font(.aurea(size: 14, weight: .semibold)).foregroundStyle(AureaColors.accent)
                    .lineLimit(1).padding(.horizontal, 12).frame(height: 44).contentShape(Rectangle())
            }
            .buttonStyle(AureaPressStyle(shrink: 1))
            .accessibilityIdentifier("fonts.select.move")
        }
        .frame(height: 44)
        .overlay(alignment: .bottom) { AureaColors.contentBrowserLine.frame(height: 0.5) }
        .accessibilityElement(children: .contain)
        .accessibilityIdentifier("fonts.select.bar")
    }

    /// F11: as pastas (cabeçalhos que abrem e fecham) e a lista geral.
    @ViewBuilder
    private func folderGrid(_ sections: FontFolderSections, _ rows: [ContentFontItem]) -> some View {
        let searchingNow = searchingText
        ForEach(sections.folders, id: \.folder.id) { entry in
            let open = expanded.contains(entry.folder.id) || searchingNow
            Section {
                if open { ForEach(entry.members, id: \.self) { i in cell(rows[i]) } }
            } header: {
                VStack(alignment: .leading, spacing: 4) {
                    folderRow(entry.folder, count: entry.members.count, open: open)
                    if open && entry.members.isEmpty {
                        Text(AureaText.t("fonts_folder_empty")).font(.aurea(size: 12)).foregroundStyle(AureaColors.muted)
                            .padding(.leading, 12).padding(.vertical, 2)
                            .accessibilityIdentifier("fonts.folder.empty")
                    }
                }
            }
        }
        if !sections.loose.isEmpty {
            Section {
                ForEach(sections.loose, id: \.self) { i in cell(rows[i]) }
            } header: {
                if !sections.folders.isEmpty {
                    Text(AureaText.t("fonts_general_list")).font(.aurea(size: 12, weight: .semibold)).foregroundStyle(AureaColors.muted)
                        .frame(maxWidth: .infinity, alignment: .leading).padding(.leading, 2).padding(.top, 6)
                        .accessibilityAddTraits(.isHeader)
                        .accessibilityIdentifier("fonts.folder.general")
                }
            }
        }
    }

    /// F11: a linha de uma pasta: ícone, nome, quantas fontes, seta e o menu ⋯ (renomear, apagar).
    private func folderRow(_ folder: FontFolder, count: Int, open: Bool) -> some View {
        let menuOpen = Binding(get: { folderMenu == folder.id }, set: { if !$0 { folderMenu = nil } })
        return HStack(spacing: 0) {
            Button {
                if expanded.contains(folder.id) { expanded.remove(folder.id) } else { expanded.insert(folder.id) }
            } label: {
                HStack(spacing: 0) {
                    CupertinoGlyph.text(open ? CupertinoGlyph.FolderFill : CupertinoGlyph.Folder, size: 18)
                    Text(folder.name).font(.aurea(size: 14, weight: .semibold)).lineLimit(1).padding(.leading, 10)
                    Text("\(count)").font(.aurea(size: 12)).foregroundStyle(AureaColors.muted).padding(.leading, 8)
                    Spacer(minLength: 8)
                    CupertinoGlyph.text(open ? CupertinoGlyph.ChevronDown : CupertinoGlyph.ChevronRight, size: 14, color: AureaColors.muted)
                        .mirrorsInRtl(!open)
                }
                .padding(.leading, 12).frame(height: 48).contentShape(Rectangle())
            }
            .buttonStyle(AureaPressStyle(shrink: 1))
            .accessibilityLabel(AureaText.t("fonts_folder_cd", folder.name))
            .accessibilityValue(AureaText.t(open ? "fonts_folder_open" : "fonts_folder_closed"))
            .accessibilityIdentifier("fonts.folder.\(folder.id)")
            Button { folderMenu = folder.id } label: {
                CupertinoGlyph.text(CupertinoGlyph.Ellipsis, size: 18).frame(width: 44, height: 48).contentShape(Rectangle())
            }
            .buttonStyle(AureaPressStyle(shrink: 1))
            .accessibilityLabel(AureaText.t("fonts_folder_options_cd", folder.name))
            .accessibilityIdentifier("fonts.folder.\(folder.id).menu")
            .aureaAnchoredMenu(isPresented: menuOpen, alignEnd: true, tag: "fonts.folder.menu") {
                [MenuEntry.item(AureaText.t("common_rename"), tag: "fonts.folder.rename") {
                    folderPrompt = FolderPrompt(folderId: folder.id, initial: folder.name, moveSelected: false)
                 },
                 MenuEntry.item(AureaText.t("fonts_folder_delete"), destructive: true, tag: "fonts.folder.delete") { folderToDelete = folder }]
            }
        }
        .background(AureaColors.contentStrongLine, in: RoundedRectangle(cornerRadius: 6))
    }

    /// F11: "Mover para qual pasta?": a lista geral (se alguma escolhida está numa
    /// pasta), as pastas e "Nova pasta" (cria e move).
    private var moveDialog: some View {
        let inFolder = selected.contains { prefs.folders.map[$0] != nil }
        return AureaDialog(title: AureaText.t("fonts_move_title"), actions: [
            DialogAction(AureaText.t("common_cancel"), role: .negative, tag: "fonts.move.cancel"),
            DialogAction(AureaText.t("fonts_folder_new"), role: .neutral, dismiss: false, tag: "fonts.move.new") {
                moving = false
                folderPrompt = FolderPrompt(folderId: nil, initial: "", moveSelected: true)
            },
        ], onDismiss: { moving = false }, tag: "fonts.move.dialog", content: AnyView(VStack(alignment: .leading, spacing: 0) {
            if inFolder {
                moveRow(AureaText.t("fonts_general_list"), CupertinoGlyph.ArrowUturnLeft, "fonts.move.general") { moving = false; moveSelection(nil) }
            }
            ForEach(prefs.folders.folders, id: \.id) { folder in
                moveRow(folder.name, CupertinoGlyph.Folder, "fonts.move.folder.\(folder.id)") { moving = false; moveSelection(folder.id) }
            }
        }))
    }

    private func moveRow(_ label: String, _ glyph: Character, _ tag: String, action: @escaping () -> Void) -> some View {
        Button(action: action) {
            HStack(spacing: 10) {
                CupertinoGlyph.text(glyph, size: 18, color: AureaColors.lightAccentInk)
                Text(label).font(.aurea(size: 15)).foregroundStyle(AureaColors.lightText).lineLimit(1)
                Spacer(minLength: 0)
            }
            .frame(height: 44).contentShape(Rectangle())
        }
        .buttonStyle(AureaPressStyle(shrink: 1))
        .accessibilityLabel(label)
        .accessibilityIdentifier(tag)
    }

    /// Move a seleção para a pasta (nil = lista geral), avisa e sai da seleção.
    private func moveSelection(_ id: String?) {
        prefs.moveToFolder(Array(selected), id)
        let name = id.flatMap { want in prefs.folders.folders.first { $0.id == want }?.name }
        model.toast = name.map { AureaText.t("fonts_moved", $0) } ?? AureaText.t("fonts_moved_general")
        if let id { expanded.insert(id) }
        selected = []
    }

    private func confirmFolderName(_ prompt: FolderPrompt, _ name: String) {
        if let id = prompt.folderId { prefs.renameFolder(id, name); return }
        guard let id = prefs.createFolder(name) else { return }
        expanded.insert(id)
        if prompt.moveSelected { moveSelection(id) }
    }

    private func barIcon<Icon: View>(_ label: String, _ tag: String, action: @escaping () -> Void, @ViewBuilder icon: () -> Icon) -> some View {
        Button(action: action) { icon().frame(width: 44, height: 44).contentShape(Rectangle()) }
            .buttonStyle(AureaPressStyle(shrink: 1))
            .accessibilityLabel(label)
            .accessibilityIdentifier(tag)
    }

    private func cell(_ f: ContentFontItem) -> some View {
        let tag = "font.item.\(f.key)"
        let preview = ContentFontPreview.font(f, size: 20)
        let favorite = prefs.favorites.contains(f.key)
        // F11: seleção múltipla (só as importadas entram; segurar começa).
        let selecting = !selected.isEmpty
        let selectable = selecting && f.imported
        let isSelected = selected.contains(f.key)
        return ZStack(alignment: .topLeading) {
            ChromeTapHold(onLongPress: (f.imported && !selecting) ? { _ = selected.insert(f.key) } : nil, action: {
                if selected.isEmpty { onPick(f) }
                else if f.imported { if selected.contains(f.key) { selected.remove(f.key) } else { selected.insert(f.key) } }
            }) {
                VStack(alignment: .leading, spacing: 0) {
                    Text(FontScripts.sample(f.scripts, long: true))
                        .font(preview ?? .aurea(size: 20))
                        .foregroundStyle(preview != nil ? AureaColors.text : AureaColors.muted)
                        .lineLimit(1)
                        .frame(maxWidth: .infinity, minHeight: 46, alignment: .leading)
                    highlighted(f.name)
                        .font(.aurea(size: 12))
                        .lineLimit(1).truncationMode(.tail)
                        .padding(.trailing, 30)
                }
                .padding(.horizontal, 10)
                .frame(maxWidth: .infinity, minHeight: 100, maxHeight: 100, alignment: .leading)
                .contentShape(Rectangle())
            }
            .accessibilityLabel(f.name)
            .accessibilityAddTraits(selectable && isSelected ? .isSelected : [])
            .modifier(FontSelectAction(enabled: f.imported && !selecting) { _ = selected.insert(f.key) })
            .accessibilityIdentifier(tag)
            if f.imported {
                Button { confirmDelete = false; details = f } label: {
                    CupertinoGlyph.text(CupertinoGlyph.ArrowDownCircleFill, size: 18, color: AureaColors.text.opacity(0.38))
                        .frame(width: 36, height: 36).contentShape(Rectangle())
                }
                .buttonStyle(AureaPressStyle(shrink: 1))
                .accessibilityLabel(f.name)
                .accessibilityIdentifier(tag + ".imported")
            }
            Button { prefs.toggleFavorite(f) } label: {
                CupertinoGlyph.text(favorite ? CupertinoGlyph.StarFill : CupertinoGlyph.Star, size: 18, color: favorite ? AureaColors.accent : AureaColors.text)
                    .frame(width: 44, height: 44).contentShape(Rectangle())
            }
            .buttonStyle(AureaPressStyle(shrink: 1))
            .accessibilityLabel(AureaText.t(favorite ? "om_fb_fav_remove_cd" : "om_fb_fav_add_cd"))
            .accessibilityAddTraits(favorite ? .isSelected : [])
            .accessibilityIdentifier(tag + ".fav")
            .frame(maxWidth: .infinity, maxHeight: .infinity, alignment: .bottomTrailing)
            // F11: o círculo da seleção (✓ quando escolhida).
            if selectable {
                CupertinoGlyph.text(isSelected ? CupertinoGlyph.CheckmarkCircleFill : CupertinoGlyph.Circle, size: 20,
                                    color: isSelected ? AureaColors.accent : AureaColors.muted)
                    .frame(width: 36, height: 36)
                    .frame(maxWidth: .infinity, maxHeight: .infinity, alignment: .topTrailing)
                    .allowsHitTesting(false)
                    .accessibilityHidden(true)
            }
        }
        .frame(height: 100)
        .clipShape(RoundedRectangle(cornerRadius: 6))
        .overlay(RoundedRectangle(cornerRadius: 6).stroke(isSelected ? AureaColors.accent : AureaColors.contentBrowserLine, lineWidth: isSelected ? 2 : 1))
        .opacity(selecting && !f.imported ? 0.4 : 1)
    }

    /// Nome com o trecho buscado em destaque e o resto em texto secundário.
    private func highlighted(_ name: String) -> Text {
        let at = fontMatches(name, query)
        let q = query.trimmingCharacters(in: .whitespaces)
        guard !q.isEmpty, at >= 0 else { return Text(name).foregroundColor(AureaColors.text) }
        let chars = Array(name)
        let end = min(chars.count, at + q.count)
        let start = min(at, end)
        return Text(String(chars[0..<start])).foregroundColor(AureaColors.muted)
            + Text(String(chars[start..<end])).foregroundColor(AureaColors.accent)
            + Text(String(chars[end...])).foregroundColor(AureaColors.muted)
    }

    private func importedOn(_ f: ContentFontItem) -> String? {
        guard let date = (try? FileManager.default.attributesOfItem(atPath: f.path))?[.modificationDate] as? Date else { return nil }
        let format = DateFormatter()
        format.dateStyle = .medium
        format.timeStyle = .none
        return format.string(from: date)
    }

    // MARK: Gaveta de filtros

    @State private var sortOpen = false
    @State private var scriptOpen = false

    private var filterDrawer: some View {
        let hasImported = library.items.contains { $0.imported }
        let scripts = library.items.reduce(0) { $0 | $1.scripts }
        return ScrollView {
            VStack(alignment: .leading, spacing: 0) {
                Text(AureaText.t("om_fb_menu_cd")).font(.aurea(size: 14, weight: .semibold))
                    .padding(.horizontal, 16).frame(maxWidth: .infinity, minHeight: 42, alignment: .leading)
                    .background(AureaColors.contentDrawerHeader)
                Color.clear.frame(height: 12)
                ForEach(0..<FontScripts.categories.count, id: \.self) { i in
                    let bit = FontScripts.categories[i].0
                    filterBox(AureaText.t(FontScripts.categories[i].1), "font.filter.\(FontScripts.categoryTags[i])", prefs.filters & (1 << bit) != 0) {
                        prefs.toggleFilter(1 << bit)
                    }
                }
                filterBox(AureaText.t("om_fb_cat_favorite"), "font.filter.favorite", prefs.filters & FontScripts.filterFavorite != 0) {
                    prefs.toggleFilter(FontScripts.filterFavorite)
                }
                if hasImported {
                    filterBox(AureaText.t("om_fb_cat_imported"), "font.filter.imported", prefs.filters & FontScripts.filterImported != 0) {
                        prefs.toggleFilter(FontScripts.filterImported)
                    }
                }
                divider
                Text(AureaText.t("om_fb_sort")).font(.aurea(size: 12)).foregroundStyle(AureaColors.muted).padding(.leading, 16).padding(.top, 6)
                menuBox(AureaText.t(prefs.sort == 0 ? "om_fb_sort_used" : "om_fb_sort_alpha"), "font.sort") { sortOpen = true }
                    .aureaAnchoredMenu(isPresented: $sortOpen, matchAnchorWidth: true, tag: "font.sort.menu") {
                        [MenuEntry.item(AureaText.t("om_fb_sort_used"), selected: prefs.sort == 0) { prefs.setSort(0) },
                         MenuEntry.item(AureaText.t("om_fb_sort_alpha"), selected: prefs.sort == 1) { prefs.setSort(1) }]
                    }
                    .padding(.horizontal, 16).padding(.vertical, 6)
                Text(AureaText.t("om_fb_script")).font(.aurea(size: 12)).foregroundStyle(AureaColors.muted).padding(.leading, 16).padding(.top, 6)
                menuBox(AureaText.t(FontScripts.menu.first { $0.0 == prefs.script }?.1 ?? "om_fb_script_all"), "font.script") { scriptOpen = true }
                    .aureaAnchoredMenu(isPresented: $scriptOpen, matchAnchorWidth: true, tag: "font.script.menu") {
                        [MenuEntry.item(AureaText.t("om_fb_script_all"), selected: prefs.script == 0) { prefs.setScript(0) }]
                            + FontScripts.menu.filter { scripts & $0.0 != 0 }.map { entry in
                                MenuEntry.item(AureaText.t(entry.1), selected: prefs.script == entry.0) { prefs.setScript(entry.0) }
                            }
                    }
                    .padding(.horizontal, 16).padding(.vertical, 6)
                divider
                Button {
                    drawer = false
                    let model = self.model
                    FontImportPicker.presentMultiple { urls in
                        let imported = urls.compactMap { FontLibrary.shared.importFont($0, model: model) }
                        // F11: 2+ variantes da mesma família → "Agrupar em uma pasta?".
                        FontPrefs.shared.offerGrouping(imported)
                    }
                } label: {
                    HStack(spacing: 10) {
                        CupertinoGlyph.text(CupertinoGlyph.ArrowDownCircleFill, size: 18)
                        Text(AureaText.t("om_fb_import")).font(.aurea(size: 14))
                        Spacer(minLength: 0)
                    }
                    .padding(.horizontal, 16).frame(height: 48).contentShape(Rectangle())
                }
                .buttonStyle(AureaPressStyle(shrink: 1))
                .accessibilityIdentifier("font.import")
            }
        }
        .frame(width: 280)
        .background(AureaColors.contentDrawer.ignoresSafeArea(edges: .bottom))
    }

    private var divider: some View { AureaColors.contentBrowserLine.frame(height: 1).padding(10) }

    private func filterBox(_ label: String, _ tag: String, _ on: Bool, action: @escaping () -> Void) -> some View {
        Button(action: action) {
            HStack(spacing: 12) {
                ZStack {
                    RoundedRectangle(cornerRadius: 4).fill(on ? AureaColors.accent : AureaColors.contentDrawer)
                    RoundedRectangle(cornerRadius: 4).stroke(on ? AureaColors.accent : AureaColors.muted, lineWidth: 1.5)
                    if on { CupertinoGlyph.text(CupertinoGlyph.CheckmarkAlt, size: 14, color: AureaColors.onAccent) }
                }
                .frame(width: 20, height: 20)
                Text(label).font(.aurea(size: 14))
                Spacer(minLength: 0)
            }
            .padding(.horizontal, 16).frame(height: 44).contentShape(Rectangle())
        }
        .buttonStyle(AureaPressStyle(shrink: 1))
        .accessibilityAddTraits(on ? .isSelected : [])
        .accessibilityIdentifier(tag)
    }

    private func menuBox(_ value: String, _ tag: String, action: @escaping () -> Void) -> some View {
        Button(action: action) {
            HStack(spacing: 6) {
                Text(value).font(.aurea(size: 14)).lineLimit(1).frame(maxWidth: .infinity, alignment: .leading)
                CupertinoGlyph.text(CupertinoGlyph.ChevronDown, size: 14, color: AureaColors.muted)
            }
            .padding(.horizontal, 12).frame(height: 44)
            .background(AureaColors.contentStrongLine, in: RoundedRectangle(cornerRadius: 6))
            .contentShape(Rectangle())
        }
        .buttonStyle(AureaPressStyle(shrink: 1))
        .accessibilityIdentifier(tag)
    }
}

/// F11: o toque longo (começar a seleção) também como ação do leitor de tela.
private struct FontSelectAction: ViewModifier {
    let enabled: Bool
    let action: () -> Void
    @ViewBuilder func body(content: Content) -> some View {
        if enabled {
            content.accessibilityAction(named: Text(AureaText.t("fonts_select")), action)
        } else {
            content
        }
    }
}

/// F11: "Agrupar em uma pasta?" depois de importar 2+ variantes da mesma família
/// (`FontPrefs.groupOffers`). Na raiz (ContentView) e dentro do navegador de fontes
/// (uma capa por cima da raiz): vale para todo lugar que importa fontes.
struct FontGroupOfferHost: View {
    @EnvironmentObject private var model: AureaModel
    @ObservedObject private var prefs = FontPrefs.shared

    var body: some View {
        if let offer = prefs.groupOffers.first {
            AureaDialog(title: AureaText.t("fonts_group_title"), message: AureaText.t("fonts_group_msg", offer.name), actions: [
                DialogAction(AureaText.t("fonts_group_no"), role: .negative, dismiss: false, tag: "fonts.group.no") {
                    prefs.answerGroupOffer(false)
                },
                DialogAction(AureaText.t("fonts_group_yes"), role: .positive, dismiss: false, tag: "fonts.group.yes") {
                    if let name = prefs.answerGroupOffer(true) { model.toast = AureaText.t("fonts_moved", name) }
                },
            ], onDismiss: { prefs.answerGroupOffer(false) }, tag: "fonts.group.dialog")
        }
    }
}

/// Pedido de abrir o navegador de fontes fora do modo de texto (o Dock da UI Edição
/// e a linha "Fonte" das Opções de texto).
@MainActor final class FontBrowserRequest: ObservableObject {
    static let shared = FontBrowserRequest()
    @Published var open = false
}
