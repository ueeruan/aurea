// =============================================================================
//  CRIAR PLUGIN DENTRO DO APP (1.2.5, pedido dos usuários aprovado pelo dono em
//  20/12/2026). Par do Android: effects/PluginDraft.kt + PluginCreatorScreen.kt.
//  Regras no motor: engine/include/aurea/plugins/PluginCreator.hpp.
//
//  O RASCUNHO é uma pasta comum de plugin (plugin.json + main.frag) em
//  Documents/PluginDrafts/<pasta>. A tela só monta o plugin.json; quem confere
//  é o motor (manifesto, glslang, GPU, quadro de teste) com a prévia ao vivo.
//  Só "shader" (GLSL de um passe) e "stack" (efeitos do app com valores fixos):
//  nada de script, interface ou permissão no rascunho.
//
//  Tela no jeito do painel do Alight Motion: prévia em cima, cartões no meio,
//  abas em coluna de ícones à direita. Instalar passa pela folha de
//  consentimento e o instalador de sempre; Exportar grava o .aureaplugin;
//  Publicar deixa o pacote escolhido na loja da Comunidade.
// =============================================================================
import SwiftUI
import UIKit

/// Ponte entre o criador e a loja da Comunidade (StorePublishView pega o pacote uma vez).
enum PluginCreatorHandoff {
    static var pendingPublish: URL?
    static func take() -> URL? { defer { pendingPublish = nil }; return pendingPublish }
}

// MARK: - Modelo (o mesmo do PluginDraft.kt)

enum DraftParamType: String, CaseIterable {
    case float, int, bool, choice = "enum", color, angle, point
    var numeric: Bool { self == .float || self == .int || self == .angle }
    var labelKey: String {
        switch self {
        case .float: return "pcr_type_float"
        case .int: return "pcr_type_int"
        case .bool: return "pcr_type_bool"
        case .choice: return "pcr_type_enum"
        case .color: return "pcr_type_color"
        case .angle: return "pcr_type_angle"
        case .point: return "pcr_type_point"
        }
    }
}

struct DraftParam: Equatable {
    var id: String
    var type: DraftParamType = .float
    var label: String = ""
    var min: Float = 0
    var max: Float = 1
    /// float/int/ângulo = o valor; bool = 0/1; escolha = índice.
    var def: Float = 0
    /// Cor sRGB 0..1 (como no seletor de cor e no plugin.json).
    var color: [Float] = [1, 1, 1, 1]
    var point: [Float] = [0.5, 0.5]
    var options: [String] = []
}

struct DraftStep: Equatable {
    var effect: String
    /// id do parâmetro do embutido → componentes (unidade do motor; cor linear).
    var values: [String: [Float]] = [:]
}

struct DraftIssue: Equatable {
    let field: String
    let code: String
    var index: Int = -1
}

struct PluginDraft: Equatable {
    static let kindShader = "shader"
    static let kindStack = "stack"
    static let shaderFile = "main.frag"
    static let maxParams = 64
    static let maxStack = 64
    static let reservedPrefix = ["gl_", "aurea", "isf_", "IMG_", "vv_"]
    static let reserved: Set<String> = ["uv", "main", "time", "source", "texture", "mix", "float", "int", "bool", "vec2", "vec3", "vec4",
                                        "sin", "cos", "if", "else", "for", "while", "return", "in", "out", "uniform", "const", "true", "false"]

    var folder: String
    var kind: String = PluginDraft.kindShader
    var id: String = ""
    var version: String = "1.0.0"
    var name: String = ""
    var author: String = ""
    var description: String = ""
    var category: String = ""
    var icon: String = "wand"
    var margin: Float = 0
    var params: [DraftParam] = []
    var shader: String = ""
    var stack: [DraftStep] = []

    var isShader: Bool { kind == PluginDraft.kindShader }

    private static func num(_ v: Float) -> Any {
        if v == v.rounded(), abs(v) < 1e9 { return Int(v) }
        return Double(String(v)) ?? Double(v)
    }

    static func colorHex(_ c: [Float]) -> String {
        func b(_ v: Float) -> Int { Int((Swift.max(0, Swift.min(1, v)) * 255 + 0.5)) }
        let a = b(c.count > 3 ? c[3] : 1)
        let rgb = String(format: "#%02X%02X%02X", b(c[0]), b(c[1]), b(c[2]))
        return a < 255 ? rgb + String(format: "%02X", a) : rgb
    }

    static func parseColor(_ v: Any?) -> [Float] {
        if let s = v as? String, s.hasPrefix("#"), s.count == 7 || s.count == 9, let n = UInt64(s.dropFirst(), radix: 16) {
            if s.count == 7 { return [Float((n >> 16) & 255) / 255, Float((n >> 8) & 255) / 255, Float(n & 255) / 255, 1] }
            return [Float((n >> 24) & 255) / 255, Float((n >> 16) & 255) / 255, Float((n >> 8) & 255) / 255, Float(n & 255) / 255]
        }
        if let a = v as? [NSNumber], a.count >= 3 { return (0..<4).map { $0 < a.count ? a[$0].floatValue : 1 } }
        return [1, 1, 1, 1]
    }

    /// Texto simples ou objeto idioma → texto: o do aparelho, a língua, "en", "pt-BR", "*", o primeiro.
    static func pickText(_ v: Any?, _ locale: String) -> String {
        if let s = v as? String { return s }
        guard let o = v as? [String: Any] else { return "" }
        let lang = locale.split(separator: "-").first.map(String.init) ?? locale
        for k in [locale, lang, lang == "zh" ? "zh-Hans" : "", "en", "pt-BR", "*"] where !k.isEmpty {
            if let s = o[k] as? String { return s }
        }
        return o.values.compactMap { $0 as? String }.first ?? ""
    }

    static func suggestId(_ name: String, seed: UInt64) -> String {
        let folded = name.lowercased().folding(options: [.diacriticInsensitive], locale: Locale(identifier: "en"))
        var slug = folded.replacingOccurrences(of: "[^a-z0-9]+", with: "-", options: .regularExpression)
            .trimmingCharacters(in: CharacterSet(charactersIn: "-"))
        slug = String(slug.prefix(24))
        if slug.isEmpty { slug = "efeito" }
        let suffix = String(String((seed & 0xFFFFFF) | 0x1000000, radix: 36).suffix(4))
        return "app.\(slug).\(suffix)"
    }

    static func srgbToLinear(_ c: Float) -> Float { c <= 0.04045 ? c / 12.92 : pow((c + 0.055) / 1.055, 2.4) }
    static func linearToSrgb(_ c: Float) -> Float { c <= 0.0031308 ? c * 12.92 : 1.055 * pow(c, 1 / 2.4) - 0.055 }

    /// O plugin.json do rascunho (formato 1, o que o instalador e a loja leem).
    func manifest() -> [String: Any] {
        var o: [String: Any] = ["aureaPlugin": 1, "id": id, "version": version, "name": name.trimmingCharacters(in: .whitespaces),
                                "kind": kind, "icon": icon]
        if !author.trimmingCharacters(in: .whitespaces).isEmpty { o["author"] = author.trimmingCharacters(in: .whitespaces) }
        if !description.trimmingCharacters(in: .whitespacesAndNewlines).isEmpty { o["description"] = description.trimmingCharacters(in: .whitespacesAndNewlines) }
        if !category.trimmingCharacters(in: .whitespaces).isEmpty { o["category"] = category.trimmingCharacters(in: .whitespaces) }
        o["params"] = params.map { p -> [String: Any] in
            var j: [String: Any] = ["id": p.id, "type": p.type.rawValue]
            if !p.label.trimmingCharacters(in: .whitespaces).isEmpty { j["label"] = p.label.trimmingCharacters(in: .whitespaces) }
            switch p.type {
            case .float, .int, .angle:
                j["min"] = PluginDraft.num(p.min); j["max"] = PluginDraft.num(p.max)
                j["default"] = PluginDraft.num(Swift.max(Swift.min(p.min, p.max), Swift.min(Swift.max(p.min, p.max), p.def)))
            case .bool: j["default"] = p.def >= 0.5
            case .choice:
                j["options"] = p.options
                j["default"] = Swift.max(0, Swift.min(Swift.max(0, p.options.count - 1), Int(p.def)))
            case .color: j["default"] = PluginDraft.colorHex(p.color)
            case .point: j["default"] = [PluginDraft.num(p.point[0]), PluginDraft.num(p.point[1])]
            }
            return j
        }
        if isShader {
            o["passes"] = [["shader": PluginDraft.shaderFile]]
            if margin > 0 { o["margin"] = PluginDraft.num(Swift.min(4096, margin)) }
        } else {
            o["stack"] = stack.map { s -> [String: Any] in
                var set: [String: Any] = [:]
                for (k, v) in s.values { set[k] = v.count == 1 ? PluginDraft.num(v[0]) : v.map { PluginDraft.num($0) } }
                return ["effect": s.effect, "set": set]
            }
        }
        return o
    }

    static func fromManifest(_ m: [String: Any], shader: String, folder: String, locale: String) -> PluginDraft {
        func f(_ v: Any?, _ d: Float) -> Float { (v as? NSNumber)?.floatValue ?? d }
        let params: [DraftParam] = (m["params"] as? [[String: Any]] ?? []).map { p in
            let type = DraftParamType(rawValue: p["type"] as? String ?? "float") ?? .float
            let (lo, hi): (Float, Float) = type == .int ? (0, 100) : type == .angle ? (-360, 360) : (0, 1)
            let raw = p["default"]
            var def: Float = 0
            if let n = raw as? NSNumber { def = CFGetTypeID(n) == CFBooleanGetTypeID() ? (n.boolValue ? 1 : 0) : n.floatValue }
            let point: [Float] = type == .point ? ((raw as? [NSNumber]).map { $0.count >= 2 ? [$0[0].floatValue, $0[1].floatValue] : [0.5, 0.5] } ?? [0.5, 0.5]) : [0.5, 0.5]
            return DraftParam(id: p["id"] as? String ?? "", type: type, label: pickText(p["label"], locale),
                              min: f(p["min"], lo), max: f(p["max"], hi), def: def,
                              color: type == .color ? parseColor(raw) : [1, 1, 1, 1], point: point,
                              options: (p["options"] as? [Any] ?? []).map { pickText($0, locale) })
        }
        let steps: [DraftStep] = (m["stack"] as? [[String: Any]] ?? []).map { s in
            var values: [String: [Float]] = [:]
            for (k, v) in s["set"] as? [String: Any] ?? [:] {
                if let n = v as? NSNumber { values[k] = [n.floatValue] }
                else if let a = v as? [NSNumber] { values[k] = a.map { $0.floatValue } }
                // Expressões ficam de fora: a tela da pilha só tem valores fixos.
            }
            return DraftStep(effect: s["effect"] as? String ?? "", values: values)
        }
        let version = m["version"] as? String ?? "1.0.0"
        return PluginDraft(folder: folder, kind: (m["kind"] as? String) == kindStack ? kindStack : kindShader,
                           id: m["id"] as? String ?? "", version: version.isEmpty ? "1.0.0" : version,
                           name: pickText(m["name"], locale), author: pickText(m["author"], locale),
                           description: pickText(m["description"], locale), category: m["category"] as? String ?? "",
                           icon: (m["icon"] as? String).flatMap { $0.isEmpty ? nil : $0 } ?? "wand",
                           margin: f(m["margin"], 0), params: params, shader: shader, stack: steps)
    }

    /// O aviso imediato do campo; o resto (GLSL, palavras reservadas, pilha) o motor diz com arquivo e linha.
    func validate() -> [DraftIssue] {
        var out: [DraftIssue] = []
        let trimmed = name.trimmingCharacters(in: .whitespaces)
        if trimmed.isEmpty { out.append(DraftIssue(field: "name", code: "name_empty")) }
        if trimmed.unicodeScalars.count > 64 { out.append(DraftIssue(field: "name", code: "name_long")) }
        if id.range(of: "^[a-z0-9._-]{3,64}$", options: .regularExpression) == nil || id.hasPrefix(".") || id.hasSuffix(".") || id.contains("..") {
            out.append(DraftIssue(field: "id", code: "id_invalid"))
        }
        if version.range(of: "^\\d{1,5}\\.\\d{1,5}\\.\\d{1,5}$", options: .regularExpression) == nil {
            out.append(DraftIssue(field: "version", code: "version_invalid"))
        }
        if params.count > PluginDraft.maxParams { out.append(DraftIssue(field: "params", code: "params_many")) }
        var seen = Set<String>()
        for (i, p) in params.enumerated() {
            let badId = p.id.range(of: "^[A-Za-z_][A-Za-z0-9_]{0,31}$", options: .regularExpression) == nil
                || PluginDraft.reservedPrefix.contains(where: { p.id.hasPrefix($0) }) || p.id.contains("__") || PluginDraft.reserved.contains(p.id)
            if badId { out.append(DraftIssue(field: "param.id", code: "param_id_invalid", index: i)) }
            else if !seen.insert(p.id).inserted { out.append(DraftIssue(field: "param.id", code: "param_id_duplicate", index: i)) }
            if p.type.numeric {
                if !(p.min < p.max) { out.append(DraftIssue(field: "param.range", code: "param_range", index: i)) }
                else if p.def < p.min || p.def > p.max { out.append(DraftIssue(field: "param.default", code: "param_default", index: i)) }
            }
            if p.type == .choice && (p.options.isEmpty || p.options.count > 32 || p.options.contains(where: { $0.trimmingCharacters(in: .whitespaces).isEmpty })) {
                out.append(DraftIssue(field: "param.options", code: "param_options", index: i))
            }
        }
        if isShader {
            if shader.trimmingCharacters(in: .whitespacesAndNewlines).isEmpty { out.append(DraftIssue(field: "shader", code: "shader_empty")) }
            else if !shader.contains("aurea_main") { out.append(DraftIssue(field: "shader", code: "shader_main")) }
            if margin < 0 || margin > 4096 { out.append(DraftIssue(field: "margin", code: "margin_range")) }
        } else {
            if stack.isEmpty { out.append(DraftIssue(field: "stack", code: "stack_empty")) }
            if stack.count > PluginDraft.maxStack { out.append(DraftIssue(field: "stack", code: "stack_many")) }
        }
        return out
    }
}

/// Os rascunhos ficam em Documents/PluginDrafts/<pasta>/ (plugin.json + main.frag).
enum PluginDraftStore {
    static var root: URL { AureaPaths.documents.appendingPathComponent("PluginDrafts", isDirectory: true) }

    @discardableResult
    static func save(_ d: PluginDraft) -> URL {
        let dir = root.appendingPathComponent(d.folder, isDirectory: true)
        try? FileManager.default.createDirectory(at: dir, withIntermediateDirectories: true)
        if let data = try? JSONSerialization.data(withJSONObject: d.manifest(), options: [.prettyPrinted, .sortedKeys]) {
            try? data.write(to: dir.appendingPathComponent("plugin.json"), options: .atomic)
        }
        let shader = dir.appendingPathComponent(PluginDraft.shaderFile)
        if d.isShader { try? d.shader.write(to: shader, atomically: true, encoding: .utf8) } else { try? FileManager.default.removeItem(at: shader) }
        return dir
    }

    static func load(_ dir: URL, locale: String) -> PluginDraft? {
        guard let data = try? Data(contentsOf: dir.appendingPathComponent("plugin.json")),
              let m = try? JSONSerialization.jsonObject(with: data) as? [String: Any] else { return nil }
        let shader = (try? String(contentsOf: dir.appendingPathComponent(PluginDraft.shaderFile), encoding: .utf8)) ?? ""
        return PluginDraft.fromManifest(m, shader: shader, folder: dir.lastPathComponent, locale: locale)
    }

    static func list(locale: String) -> [PluginDraft] {
        let fm = FileManager.default
        let dirs = (try? fm.contentsOfDirectory(at: root, includingPropertiesForKeys: [.contentModificationDateKey])) ?? []
        func date(_ u: URL) -> Date {
            (try? u.appendingPathComponent("plugin.json").resourceValues(forKeys: [.contentModificationDateKey]).contentModificationDate) ?? .distantPast
        }
        return dirs.filter { $0.hasDirectoryPath }.sorted { date($0) > date($1) }.compactMap { load($0, locale: locale) }
    }

    static func delete(_ folder: String) {
        guard !folder.isEmpty, !folder.contains("/"), !folder.contains("..") else { return }
        try? FileManager.default.removeItem(at: root.appendingPathComponent(folder, isDirectory: true))
    }
}

/// O que a tela sabe do motor: modelos, ícones e os embutidos que entram numa pilha.
struct CreatorInfo {
    struct Param { let index: Int; let id: String; let type: String }
    struct Fx { let key: String; let typeId: UInt32; let name: String; let category: String; let params: [Param] }
    let templates: [[String: Any]]
    let icons: [String]
    let stackable: [String: Fx]
    init(_ raw: String) {
        let o = (try? JSONSerialization.jsonObject(with: Data(raw.utf8))) as? [String: Any] ?? [:]
        templates = o["templates"] as? [[String: Any]] ?? []
        icons = o["icons"] as? [String] ?? []
        var map: [String: Fx] = [:]
        for fx in o["stackable"] as? [[String: Any]] ?? [] {
            let key = fx["key"] as? String ?? ""
            let params = (fx["params"] as? [[String: Any]] ?? []).map {
                Param(index: ($0["i"] as? NSNumber)?.intValue ?? 0, id: $0["id"] as? String ?? "", type: $0["t"] as? String ?? "")
            }
            map[key] = Fx(key: key, typeId: (fx["type"] as? NSNumber)?.uint32Value ?? 0, name: fx["name"] as? String ?? "",
                          category: fx["category"] as? String ?? "", params: params)
        }
        stackable = map
    }
}

/// O relatório do motor (PluginCreator::report_json).
struct DraftReport {
    struct Line: Hashable { let file: String; let line: Int; let text: String }
    let ok: Bool
    let message: String
    let errors: [Line]
    let ms: Float
    init(_ raw: String) {
        let o = (try? JSONSerialization.jsonObject(with: Data(raw.utf8))) as? [String: Any] ?? ["ok": false, "message": raw]
        ok = o["ok"] as? Bool ?? false
        message = o["message"] as? String ?? ""
        errors = (o["errors"] as? [[String: Any]] ?? []).map {
            Line(file: $0["file"] as? String ?? "", line: ($0["line"] as? NSNumber)?.intValue ?? 0, text: $0["text"] as? String ?? "")
        }
        ms = (o["ms"] as? NSNumber)?.floatValue ?? -1
    }
    var firstText: String { errors.first?.text ?? message }
}

private func issueText(_ code: String) -> String { AureaText.t("pcr_issue_" + code) }

// MARK: - Tela

/// A tela inteira (fullScreenCover a partir de Efeitos › Plugins).
struct PluginCreatorView: View {
    @EnvironmentObject private var model: AureaModel
    @Environment(\.dismiss) private var dismiss
    @State private var info: CreatorInfo?
    @State private var editing: PluginDraft?

    var body: some View {
        Group {
            if let editing {
                DraftEditorView(info: info, initial: editing) { self.editing = nil }
                    .id(editing.folder)
            } else {
                CreatorHomeView(info: info, onClose: { dismiss() }, onOpen: { editing = $0 })
            }
        }
        .amParams(true)
        .background(AureaColors.background.ignoresSafeArea())
        .foregroundStyle(AureaColors.text)
        .background(PluginOverlays())   // a folha de consentimento por cima desta tela
        .accessibilityIdentifier("pcr.screen")
        .task {
            let engine = model.engine
            let raw = await Task.detached { engine.pluginCreatorInfo }.value
            info = CreatorInfo(raw)
        }
    }
}

private struct CreatorTop: View {
    let title: String
    let backLabel: String
    let onBack: () -> Void
    var body: some View {
        HStack(spacing: 0) {
            Button(action: onBack) {
                CupertinoGlyph.text(CupertinoGlyph.ChevronLeft, size: 20, color: AureaColors.text).mirrorsInRtl()
                    .frame(width: 48, height: 48).contentShape(Rectangle())
            }.buttonStyle(AureaPressStyle()).accessibilityLabel(backLabel).accessibilityIdentifier("pcr.back")
            Text(title).font(.aurea(size: 17, weight: .semibold)).lineLimit(1).frame(maxWidth: .infinity, alignment: .leading)
                .accessibilityAddTraits(.isHeader)
        }
        .frame(height: 52).padding(.horizontal, 4)
    }
}

private struct CreatorHomeView: View {
    let info: CreatorInfo?
    let onClose: () -> Void
    let onOpen: (PluginDraft) -> Void
    @State private var drafts: [PluginDraft] = []
    private var tag: String { FxPluginTexts.appTag }

    var body: some View {
        VStack(spacing: 0) {
            CreatorTop(title: AureaText.t("pcr_create"), backLabel: AureaText.t("common_cancel"), onBack: onClose)
            ScrollView {
                VStack(alignment: .leading, spacing: 0) {
                    AmNote(text: AureaText.t("pcr_security"), color: AureaColors.fxTipText)
                    AmCard(AureaText.t("pcr_templates"), id: "pcr.templates") {
                        ForEach(Array((info?.templates ?? []).enumerated()), id: \.offset) { _, t in
                            let manifest = t["manifest"] as? [String: Any] ?? [:]
                            let kind = t["kind"] as? String ?? ""
                            AmNavRow(glyph: pv2Glyph(manifest["icon"] as? String ?? ""), label: PluginDraft.pickText(t["name"], tag),
                                     tag: "pcr.template.\(t["id"] as? String ?? "")",
                                     value: AureaText.t(kind == PluginDraft.kindStack ? "pcr_kind_stack" : "pcr_kind_shader")) {
                                let now = UInt64(Date().timeIntervalSince1970 * 1000)
                                var d = PluginDraft.fromManifest(manifest, shader: t["shader"] as? String ?? "", folder: "d\(now)", locale: tag)
                                d.id = PluginDraft.suggestId(d.name, seed: now)
                                PluginDraftStore.save(d)
                                onOpen(d)
                            }
                        }
                    }
                    AmCard(AureaText.t("pcr_drafts"), id: "pcr.drafts") {
                        if drafts.isEmpty { AmNote(text: AureaText.t("pcr_no_drafts"), color: AureaColors.fxTipText) }
                        ForEach(drafts, id: \.folder) { d in
                            AmNavRow(glyph: pv2Glyph(d.icon), label: d.name.isEmpty ? d.id : d.name, tag: "pcr.draft.\(d.folder)", value: d.version) { onOpen(d) }
                        }
                    }
                    Spacer(minLength: 24)
                }.padding(.horizontal, 10)
            }
        }
        .task {
            let locale = tag
            drafts = await Task.detached { PluginDraftStore.list(locale: locale) }.value
        }
    }
}

private enum CreatorTab: String, CaseIterable {
    case plugin, params, code, stack, save
    var glyph: Character {
        switch self {
        case .plugin: return CupertinoGlyph.InfoCircle
        case .params: return CupertinoGlyph.SliderHorizontal3
        case .code: return CupertinoGlyph.DocText
        case .stack: return CupertinoGlyph.SquareStack3dUp
        case .save: return CupertinoGlyph.SquareArrowUp
        }
    }
    var labelKey: String { "pcr_tab_" + rawValue }
}

/// Liga o editor de código (UITextView) aos botões de desfazer e às linhas de erro.
final class CodeEditorController: ObservableObject {
    weak var textView: UITextView?
    @Published var canUndo = false
    @Published var canRedo = false
    func refresh() {
        canUndo = textView?.undoManager?.canUndo ?? false
        canRedo = textView?.undoManager?.canRedo ?? false
    }
    func undo() { textView?.undoManager?.undo(); refresh() }
    func redo() { textView?.undoManager?.redo(); refresh() }
    /// Leva o cursor ao começo da linha `line` (1..).
    func go(to line: Int) {
        guard let tv = textView else { return }
        let text = tv.text as NSString
        var at = 0
        for _ in 1..<max(1, line) {
            let r = text.range(of: "\n", options: [], range: NSRange(location: at, length: text.length - at))
            if r.location == NSNotFound { at = text.length; break }
            at = r.location + 1
        }
        tv.becomeFirstResponder()
        tv.selectedRange = NSRange(location: min(at, text.length), length: 0)
        tv.scrollRangeToVisible(tv.selectedRange)
    }
}

private struct DraftEditorView: View {
    @EnvironmentObject private var model: AureaModel
    let info: CreatorInfo?
    let onBack: () -> Void
    @State private var draft: PluginDraft
    @State private var revision = 0
    @State private var tab: CreatorTab = .plugin
    @State private var report: DraftReport?
    @State private var checking = false
    @State private var preview: UIImage?
    @State private var noticeText = ""
    @State private var showNotice = false
    @State private var deleting = false
    @State private var exporting: SharedProjectFile?
    @State private var colorRequest: ColorSheetRequest?
    @State private var keypad: KeypadRequest?
    @State private var adding = false
    @State private var removed = false
    @StateObject private var codeController = CodeEditorController()

    init(info: CreatorInfo?, initial: PluginDraft, onBack: @escaping () -> Void) {
        self.info = info; self.onBack = onBack
        _draft = State(initialValue: initial)
    }

    private var issues: [DraftIssue] { draft.validate() }
    private var folder: URL { PluginDraftStore.root.appendingPathComponent(draft.folder, isDirectory: true) }
    private var blockedText: String? {
        if let first = issues.first { return issueText(first.code) }
        if let report, !report.ok { return report.firstText }
        return nil
    }
    private func update(_ d: PluginDraft) { draft = d; revision += 1 }
    private func say(_ text: String) { noticeText = text; showNotice = true }
    private var fileName: String {
        let base = (draft.name.isEmpty ? draft.id : draft.name).replacingOccurrences(of: "[^A-Za-z0-9._ -]", with: "_", options: .regularExpression)
            .trimmingCharacters(in: .whitespaces)
        return (base.isEmpty ? "plugin" : base) + ".aureaplugin"
    }

    var body: some View {
        VStack(spacing: 0) {
            CreatorTop(title: draft.name.isEmpty ? AureaText.t("pcr_create") : draft.name, backLabel: AureaText.t("pcr_drafts")) {
                PluginDraftStore.save(draft); onBack()
            }
            previewBox
            HStack(spacing: 0) {
                ScrollView {
                    VStack(alignment: .leading, spacing: 0) { content }
                        .padding(.leading, 8).padding(.trailing, 4).padding(.bottom, 24)
                }
                tabColumn
            }
        }
        .task(id: revision) { await check() }
        // Sair por gesto ou fechar a tela não perde a última edição.
        .onDisappear { if !removed { PluginDraftStore.save(draft) } }
        // O título fica no último texto (mudar o alerta ainda na tela aborta o UIKit).
        .alert(noticeText, isPresented: $showNotice) {
            Button(AureaText.t("pcr_ok_button"), role: .cancel) {}
        }
        .alert(AureaText.t("pcr_delete_title"), isPresented: $deleting) {
            Button(AureaText.t("pcr_delete"), role: .destructive) { removed = true; PluginDraftStore.delete(draft.folder); onBack() }
            Button(AureaText.t("common_cancel"), role: .cancel) {}
        } message: { Text(AureaText.t("pcr_delete_body")) }
        .sheet(item: $colorRequest) { request in
            ColorPickerSheet(request: request) {
                guard colorRequest?.id == request.id else { return }
                colorRequest = nil; request.onDone()
            }.environmentObject(model)
                .presentationDetents([.height(560)]).presentationDragIndicator(.hidden).interactiveDismissDisabled()
        }
        .sheet(item: $keypad) { request in
            NumericKeypadSheet(request: request) {
                guard keypad?.id == request.id else { return }
                keypad = nil
            }.environmentObject(model)
                .presentationDetents([.height(456)]).presentationDragIndicator(.hidden).interactiveDismissDisabled()
        }
        .sheet(isPresented: $adding) {
            if let info { StackPickerView(info: info) { key in adding = false; var d = draft; d.stack.append(DraftStep(effect: key)); update(d) } }
        }
        .sheet(item: $exporting) { file in ProjectFileShareSheet(url: file.url) }
    }

    /// Conferência e prévia: meio segundo depois da última mudança.
    private func check() async {
        if revision > 0 { try? await Task.sleep(nanoseconds: 500_000_000) }
        if Task.isCancelled { return }
        let snapshot = draft
        PluginDraftStore.save(snapshot)
        if !snapshot.validate().isEmpty { report = nil; return }
        checking = true
        let engine = model.engine
        let path = folder.path
        let result = await Task.detached(priority: .userInitiated) { engine.previewPluginDraft(path, width: 480, height: 270) }.value
        if Task.isCancelled { checking = false; return }
        let r = DraftReport(result["report"] as? String ?? "")
        report = r
        if r.ok, let data = result["rgba"] as? Data, let w = (result["width"] as? NSNumber)?.intValue, let h = (result["height"] as? NSNumber)?.intValue {
            preview = UIImage.fromRGBA(data, width: w, height: h)
        }
        checking = false
    }

    /// Pacote numa pasta temporária (o motor confere antes de gravar).
    private func pack(_ target: URL) async -> DraftReport {
        PluginDraftStore.save(draft)
        try? FileManager.default.createDirectory(at: target.deletingLastPathComponent(), withIntermediateDirectories: true)
        try? FileManager.default.removeItem(at: target)
        let engine = model.engine
        let path = folder.path
        let raw = await Task.detached { engine.packPluginDraft(path, to: target.path) }.value
        return DraftReport(raw)
    }

    private var previewBox: some View {
        let status: String
        if checking { status = AureaText.t("pcr_checking") }
        else if let first = issues.first { status = issueText(first.code) }
        else if let report {
            if report.ok {
                let ok = report.ms > 0 ? AureaText.t("pcr_ok", String(format: "%.1f", report.ms)) : AureaText.t("pcr_ok_plain")
                status = preview == nil ? ok + " · " + AureaText.t("pcr_preview_none") : ok
            } else if let e = report.errors.first {
                status = e.line > 0 ? AureaText.t("pcr_a11y_error", e.line, e.text) : e.text
            } else { status = report.message }
        } else { status = "" }
        let bad = !checking && (!issues.isEmpty || report?.ok == false)
        return VStack(alignment: .leading, spacing: 4) {
            ZStack {
                Color(red: 0.043, green: 0.055, blue: 0.07)
                if let preview { Image(uiImage: preview).resizable().scaledToFit() }
                else { CupertinoGlyph.text(CupertinoGlyph.WandStars, size: 28, color: AureaColors.fxListIcon) }
            }
            .aspectRatio(16 / 9, contentMode: .fit).frame(maxHeight: 210).frame(maxWidth: .infinity)
            .clipShape(RoundedRectangle(cornerRadius: 8))
            .accessibilityElement(children: .ignore).accessibilityLabel(AureaText.t("pcr_preview")).accessibilityValue(status)
            .accessibilityIdentifier("pcr.preview")
            Text(status).font(.aurea(size: 12)).lineLimit(2)
                .foregroundStyle(bad ? AureaColors.warning : report?.ok == true ? AureaColors.success : AureaColors.fxTipText)
                .accessibilityIdentifier("pcr.status")
        }
        .padding(.horizontal, 10).padding(.bottom, 4)
    }

    private var tabColumn: some View {
        let tabs: [CreatorTab] = draft.isShader ? [.plugin, .params, .code, .save] : [.plugin, .stack, .save]
        return VStack(spacing: 4) {
            ForEach(tabs, id: \.self) { t in
                let on = t == tab
                Button { tab = t } label: {
                    VStack(spacing: 3) {
                        CupertinoGlyph.text(t.glyph, size: 19, color: on ? AureaColors.accent : AureaColors.fxListIcon)
                        Text(AureaText.t(t.labelKey)).font(.aurea(size: 9.5)).lineLimit(1)
                            .foregroundStyle(on ? AureaColors.accent : AureaColors.fxTipText)
                    }
                    .frame(width: 52, height: 54)
                    .background(on ? AureaColors.fxLowSurface : Color.clear, in: RoundedRectangle(cornerRadius: 6))
                    .contentShape(Rectangle())
                }
                .buttonStyle(AureaPressStyle(shrink: 1))
                .accessibilityLabel(AureaText.t(t.labelKey))
                .accessibilityAddTraits(on ? [.isSelected, .isButton] : [.isButton])
                .accessibilityIdentifier("pcr.tab.\(t.rawValue)")
            }
            Spacer(minLength: 0)
        }
        .padding(.top, 6).frame(width: 56).frame(maxHeight: .infinity).background(AureaColors.fxListSurface)
    }

    @ViewBuilder private var content: some View {
        switch tab {
        case .plugin: pluginTab
        case .params: paramsTab
        case .code: codeTab
        case .stack: stackTab
        case .save: saveTab
        }
    }

    // MARK: Linhas comuns

    private func textRow(_ label: String, _ value: String, tag: String, mono: Bool = false, multiline: Bool = false,
                         _ change: @escaping (String) -> Void) -> some View {
        HStack(spacing: 0) {
            AmLabel(label: label)
            TextField("", text: Binding(get: { value }, set: change), axis: multiline ? .vertical : .horizontal)
                .lineLimit(multiline ? 3...6 : 1...1)
                .font(mono ? .system(size: 14, design: .monospaced) : .aurea(size: 14))
                .textInputAutocapitalization(mono ? .never : .sentences)
                .autocorrectionDisabled(mono)
                .padding(.horizontal, 10).padding(.vertical, 9)
                .background(AureaColors.fxLowSurface, in: RoundedRectangle(cornerRadius: AmMetrics.radius))
                .accessibilityLabel(label)
                .accessibilityIdentifier(tag)
        }
        .padding(.trailing, 8).padding(.vertical, 3)
        .frame(minHeight: AmMetrics.row)
    }

    private static func niceStep(_ range: Float) -> Float {
        let x = Double(max(abs(range) / 200, 1e-4))
        let e = floor(log10(x))
        let base = pow(10, e)
        let m = x / base
        return Float((m < 1.5 ? 1 : m < 3.5 ? 2 : m < 7.5 ? 5 : 10) * base)
    }

    private static func fmt(_ v: Float, _ step: Float) -> String {
        let decimals = step >= 1 ? 0 : step >= 0.1 ? 1 : step >= 0.01 ? 2 : 3
        return String(format: "%.\(decimals)f", v)
    }

    /// Linha de número do AM: rótulo · régua · caixa de valor (tocar abre o teclado).
    private func numberRow(_ label: String, _ value: Float, _ lo: Float, _ hi: Float, tag: String, _ change: @escaping (Float) -> Void) -> some View {
        let step = Self.niceStep(hi - lo)
        let decimals = step >= 1 ? 0 : step >= 0.1 ? 1 : step >= 0.01 ? 2 : 3
        return AmRuler(label: label, value: value, step: step, range: min(lo, hi)...max(lo, hi), text: Self.fmt(value, step),
                       identifier: tag, onBegin: {}, onValue: change, onEnd: {},
                       onKeypad: { keypad = KeypadRequest(title: label, value: value, unit: "", min: -1e6, max: 1e6, decimals: decimals) { change($0) } })
    }

    private func issueLines(_ filter: (DraftIssue) -> Bool) -> some View {
        ForEach(Array(issues.filter(filter).enumerated()), id: \.offset) { _, issue in
            AmNote(text: issueText(issue.code), color: AureaColors.warning)
        }
    }

    // MARK: Abas

    private var pluginTab: some View {
        VStack(alignment: .leading, spacing: 0) {
            AmCard(AureaText.t("pcr_tab_plugin"), id: "pcr.card.plugin") {
                textRow(AureaText.t("pcr_name"), draft.name, tag: "pcr.name") { v in var d = draft; d.name = String(v.prefix(64)); update(d) }
                textRow(AureaText.t("pcr_id"), draft.id, tag: "pcr.id", mono: true) { v in
                    var d = draft
                    d.id = String(v.lowercased().filter { $0.isASCII && ($0.isLetter || $0.isNumber || "._-".contains($0)) }.prefix(64))
                    update(d)
                }
                textRow(AureaText.t("pcr_version"), draft.version, tag: "pcr.version", mono: true) { v in
                    var d = draft; d.version = String(v.filter { $0.isNumber || $0 == "." }.prefix(17)); update(d)
                }
                textRow(AureaText.t("pcr_author"), draft.author, tag: "pcr.author") { v in var d = draft; d.author = String(v.prefix(128)); update(d) }
                textRow(AureaText.t("pcr_category"), draft.category, tag: "pcr.category") { v in var d = draft; d.category = String(v.prefix(32)); update(d) }
                textRow(AureaText.t("pcr_description"), draft.description, tag: "pcr.description", multiline: true) { v in
                    var d = draft; d.description = String(v.prefix(512)); update(d)
                }
                if draft.isShader {
                    numberRow(AureaText.t("pcr_margin"), draft.margin, 0, 512, tag: "pcr.margin") { v in var d = draft; d.margin = min(4096, max(0, v.rounded())); update(d) }
                }
                HStack(spacing: 0) {
                    AmLabel(label: AureaText.t("pcr_kind"))
                    Text(AureaText.t(draft.isShader ? "pcr_kind_shader" : "pcr_kind_stack")).font(.aurea(size: 13)).foregroundStyle(AureaColors.fxTipText)
                        .padding(.horizontal, 8)
                }.frame(minHeight: AmMetrics.row)
                issueLines { $0.index < 0 && ["name", "id", "version", "margin"].contains($0.field) }
            }
            AmCard(AureaText.t("pcr_icon"), id: "pcr.card.icon") {
                LazyVGrid(columns: [GridItem(.adaptive(minimum: 44), spacing: 4)], spacing: 4) {
                    ForEach(info?.icons ?? ["wand"], id: \.self) { name in
                        let on = draft.icon == name
                        Button { var d = draft; d.icon = name; update(d) } label: {
                            CupertinoGlyph.text(pv2Glyph(name), size: 20, color: on ? AureaColors.accent : AureaColors.text)
                                .frame(width: 44, height: 44)
                                .background(on ? AureaColors.fxLowSurface : Color.clear, in: RoundedRectangle(cornerRadius: 6))
                                .contentShape(Rectangle())
                        }
                        .buttonStyle(AureaPressStyle(shrink: 1))
                        .accessibilityLabel(name).accessibilityAddTraits(on ? [.isSelected, .isButton] : [.isButton])
                        .accessibilityIdentifier("pcr.icon.\(name)")
                    }
                }.padding(.horizontal, 8).padding(.vertical, 4)
            }
        }
    }

    private func setParam(_ i: Int, _ p: DraftParam) { var d = draft; d.params[i] = p; update(d) }

    private var paramsTab: some View {
        VStack(alignment: .leading, spacing: 0) {
            ForEach(Array(draft.params.enumerated()), id: \.offset) { i, p in
                AmCard("\(p.label.isEmpty ? p.id : p.label) · \(AureaText.t(p.type.labelKey))", id: "pcr.param.\(i)") {
                    paramRows(i, p)
                }
            }
            AmNavRow(glyph: CupertinoGlyph.Plus, label: AureaText.t("pcr_param_add"), tag: "pcr.param.add",
                     enabled: draft.params.count < PluginDraft.maxParams, chevron: false) {
                let base = AureaText.t("pcr_new_param")
                var n = draft.params.count + 1
                while draft.params.contains(where: { $0.id == "\(base)\(n)" }) { n += 1 }
                var d = draft
                d.params.append(DraftParam(id: "\(base)\(n)", label: "\(base.prefix(1).uppercased())\(base.dropFirst()) \(n)", def: 0.5))
                update(d)
            }
            issueLines { $0.field == "params" }
        }
    }

    @ViewBuilder private func paramRows(_ i: Int, _ p: DraftParam) -> some View {
        textRow(AureaText.t("pcr_param_id"), p.id, tag: "pcr.param.\(i).id", mono: true) { v in
            var q = p; q.id = String(v.filter { $0.isLetter || $0.isNumber || $0 == "_" }.prefix(32)); setParam(i, q)
        }
        textRow(AureaText.t("pcr_param_label"), p.label, tag: "pcr.param.\(i).label") { v in var q = p; q.label = String(v.prefix(48)); setParam(i, q) }
        AmChoiceRow(label: AureaText.t("pcr_param_type"), options: DraftParamType.allCases.map { AureaText.t($0.labelKey) },
                    selected: DraftParamType.allCases.firstIndex(of: p.type) ?? 0, tag: "pcr.param.\(i).type") { k in
            let t = DraftParamType.allCases[k]
            var q = p
            q.type = t
            if t.numeric {
                switch t {
                case .int: q.min = 0; q.max = 100; q.def = 10
                case .angle: q.min = -360; q.max = 360; q.def = 0
                default: q.min = 0; q.max = 1; q.def = 0.5
                }
            } else { q.def = 0 }
            if t == .choice && q.options.isEmpty { q.options = ["A", "B"] }
            setParam(i, q)
        }
        switch p.type {
        case .float, .int, .angle:
            let span = max(1, abs(p.max - p.min)) * 4
            let round: (Float) -> Float = { p.type == .float ? $0 : $0.rounded() }
            numberRow(AureaText.t("pcr_min"), p.min, p.min - span, p.min + span, tag: "pcr.param.\(i).min") { v in var q = p; q.min = round(v); setParam(i, q) }
            numberRow(AureaText.t("pcr_max"), p.max, p.max - span, p.max + span, tag: "pcr.param.\(i).max") { v in var q = p; q.max = round(v); setParam(i, q) }
            if p.min < p.max {
                numberRow(AureaText.t("pcr_default"), min(max(p.def, p.min), p.max), p.min, p.max, tag: "pcr.param.\(i).default") { v in
                    var q = p; q.def = round(v); setParam(i, q)
                }
            }
        case .bool:
            AmToggleRow(label: AureaText.t("pcr_default"), on: p.def >= 0.5, id: "pcr.param.\(i).default") { on in var q = p; q.def = on ? 1 : 0; setParam(i, q) }
        case .choice:
            textRow(AureaText.t("pcr_options"), p.options.joined(separator: ", "), tag: "pcr.param.\(i).options") { v in
                var q = p
                let parts = v.components(separatedBy: ",").map { $0.trimmingCharacters(in: .whitespaces) }
                q.options = Array(parts.enumerated().filter { !$0.element.isEmpty || $0.offset == parts.count - 1 }.map { $0.element }.prefix(32))
                setParam(i, q)
            }
            if p.options.contains(where: { !$0.isEmpty }) {
                AmChoiceRow(label: AureaText.t("pcr_default"), options: p.options.map { $0.isEmpty ? "—" : $0 },
                            selected: max(0, min(p.options.count - 1, Int(p.def))), tag: "pcr.param.\(i).default") { k in
                    var q = p; q.def = Float(k); setParam(i, q)
                }
            }
        case .color:
            AmColorRow(label: AureaText.t("pcr_default"), rgba: p.color, tag: "pcr.param.\(i).default") {
                colorRequest = ColorSheetRequest(title: p.label.isEmpty ? p.id : p.label, initial: p.color, withAlpha: true, onChange: { r, g, b, a in
                    guard i < draft.params.count else { return }
                    var q = draft.params[i]; q.color = [r, g, b, a]; setParam(i, q)
                }, onDone: {})
            }
        case .point:
            numberRow(AureaText.t("pcr_default") + " X", p.point[0], -1, 2, tag: "pcr.param.\(i).x") { v in var q = p; q.point = [v, p.point[1]]; setParam(i, q) }
            numberRow(AureaText.t("pcr_default") + " Y", p.point[1], -1, 2, tag: "pcr.param.\(i).y") { v in var q = p; q.point = [p.point[0], v]; setParam(i, q) }
        }
        issueLines { $0.index == i }
        if i > 0 {
            AmNavRow(glyph: CupertinoGlyph.ArrowUp, label: AureaText.t("pcr_move_up"), tag: "pcr.param.\(i).up", chevron: false) {
                var d = draft; d.params.swapAt(i, i - 1); update(d)
            }
        }
        AmNavRow(glyph: CupertinoGlyph.Trash, label: AureaText.t("pcr_param_remove"), tag: "pcr.param.\(i).remove", danger: true, chevron: false) {
            var d = draft; d.params.remove(at: i); update(d)
        }
    }

    private var codeTab: some View {
        let errors = report.map { $0.ok ? [] : $0.errors } ?? []
        let errorLines = Set(errors.filter { $0.file == PluginDraft.shaderFile && $0.line > 0 }.map { $0.line })
        return VStack(alignment: .leading, spacing: 0) {
            HStack(spacing: 0) {
                AmNavRow(glyph: CupertinoGlyph.ArrowUturnLeft, label: AureaText.t("pcr_undo"), tag: "pcr.code.undo",
                         enabled: codeController.canUndo, chevron: false) { codeController.undo() }
                AmNavRow(glyph: CupertinoGlyph.ArrowUturnRight, label: AureaText.t("pcr_redo"), tag: "pcr.code.redo",
                         enabled: codeController.canRedo, chevron: false) { codeController.redo() }
            }
            AmNote(text: AureaText.t("pcr_code_hint"), color: AureaColors.fxTipText)
            CodeTextEditor(text: draft.shader, errorLines: errorLines, controller: codeController) { text in
                guard text != draft.shader else { return }
                var d = draft; d.shader = text; update(d)
            }
            .frame(height: 340)
            .clipShape(RoundedRectangle(cornerRadius: 6))
            .accessibilityLabel(AureaText.t("pcr_a11y_code"))
            .accessibilityIdentifier("pcr.code")
            if !errors.isEmpty {
                Text(AureaText.t("pcr_errors")).font(.aurea(size: 13, weight: .semibold)).foregroundStyle(AureaColors.warning)
                    .padding(.horizontal, 8).padding(.vertical, 6).accessibilityAddTraits(.isHeader)
                ForEach(errors, id: \.self) { e in
                    Button { if e.line > 0 { codeController.go(to: e.line) } } label: {
                        Text((e.file.isEmpty ? "" : e.file + " · ") + (e.line > 0 ? AureaText.t("pcr_a11y_error", e.line, e.text) : e.text))
                            .font(.system(size: 12.5, design: .monospaced)).foregroundStyle(AureaColors.text)
                            .frame(maxWidth: .infinity, alignment: .leading).padding(.horizontal, 8).padding(.vertical, 6)
                    }
                    .buttonStyle(AureaPressStyle(shrink: 1))
                    .accessibilityIdentifier("pcr.code.error.\(e.line)")
                }
            }
        }
    }

    private var stackTab: some View {
        VStack(alignment: .leading, spacing: 0) {
            AmNote(text: AureaText.t("pcr_stack_hint"), color: AureaColors.fxTipText)
            ForEach(Array(draft.stack.enumerated()), id: \.offset) { i, step in
                let fx = info?.stackable[step.effect]
                AmCard(fx.map { fxEffectDisplayName($0.typeId, $0.name) } ?? step.effect, id: "pcr.step.\(i)") {
                    if let fx { stackRows(i, step, fx) }
                    if i > 0 {
                        AmNavRow(glyph: CupertinoGlyph.ArrowUp, label: AureaText.t("pcr_move_up"), tag: "pcr.step.\(i).up", chevron: false) {
                            var d = draft; d.stack.swapAt(i, i - 1); update(d)
                        }
                    }
                    AmNavRow(glyph: CupertinoGlyph.Trash, label: AureaText.t("pcr_stack_remove"), tag: "pcr.step.\(i).remove", danger: true, chevron: false) {
                        var d = draft; d.stack.remove(at: i); update(d)
                    }
                }
            }
            AmNavRow(glyph: CupertinoGlyph.Plus, label: AureaText.t("pcr_stack_add"), tag: "pcr.step.add",
                     enabled: draft.stack.count < PluginDraft.maxStack, chevron: false) { adding = true }
            issueLines { $0.field == "stack" }
        }
    }

    private func setStep(_ i: Int, _ id: String, _ values: [Float]) {
        guard i < draft.stack.count else { return }
        var d = draft; d.stack[i].values[id] = values; update(d)
    }

    @ViewBuilder private func stackRows(_ i: Int, _ step: DraftStep, _ fx: CreatorInfo.Fx) -> some View {
        let specs = model.engine.effectSpecs(fx.typeId).map { fxLocalizedSpec(fx.typeId, $0) }
        ForEach(fx.params, id: \.id) { sp in
            if let spec = specs.first(where: { ($0["index"] as? NSNumber)?.intValue == sp.index }),
               ((spec["flags"] as? NSNumber)?.uint32Value ?? 0) & 16 == 0 {
                stackRow(i, step, sp, spec)
            }
        }
    }

    @ViewBuilder private func stackRow(_ i: Int, _ step: DraftStep, _ sp: CreatorInfo.Param, _ spec: [String: Any]) -> some View {
        let label = spec["label"] as? String ?? sp.id
        let def = (spec["defaultValue"] as? [NSNumber])?.map { $0.floatValue } ?? [0, 0, 0, 1]
        let current = step.values[sp.id] ?? def
        let lo = (spec["min"] as? NSNumber)?.floatValue ?? 0
        let hi = (spec["max"] as? NSNumber)?.floatValue ?? 1
        let tag = "pcr.step.\(i).\(sp.id)"
        switch sp.type {
        case "float", "int", "angle":
            numberRow(label, min(max(current.first ?? 0, min(lo, hi)), max(lo, hi)), lo, hi, tag: tag) { v in
                setStep(i, sp.id, [sp.type == "float" ? v : v.rounded()])
            }
        case "bool":
            AmToggleRow(label: label, on: (current.first ?? 0) >= 0.5, id: tag) { on in setStep(i, sp.id, [on ? 1 : 0]) }
        case "enum":
            let options = spec["enumLabels"] as? [String] ?? []
            if !options.isEmpty {
                AmChoiceRow(label: label, options: options, selected: max(0, min(options.count - 1, Int(current.first ?? 0))), tag: tag) { k in
                    setStep(i, sp.id, [Float(k)])
                }
            }
        case "color":
            // A amostra e o seletor mostram sRGB; a pilha guarda a cor linear, como os embutidos.
            let shown = (0..<4).map { k -> Float in k < 3 ? PluginDraft.linearToSrgb(k < current.count ? current[k] : 1) : (current.count > 3 ? current[3] : 1) }
            AmColorRow(label: label, rgba: shown, tag: tag) {
                colorRequest = ColorSheetRequest(title: label, initial: shown, withAlpha: true, onChange: { r, g, b, a in
                    setStep(i, sp.id, [PluginDraft.srgbToLinear(r), PluginDraft.srgbToLinear(g), PluginDraft.srgbToLinear(b), a])
                }, onDone: {})
            }
        case "point":
            numberRow(label + " X", current.first ?? 0, lo, hi, tag: tag + ".x") { v in setStep(i, sp.id, [v, current.count > 1 ? current[1] : 0]) }
            numberRow(label + " Y", current.count > 1 ? current[1] : 0, lo, hi, tag: tag + ".y") { v in setStep(i, sp.id, [current.first ?? 0, v]) }
        default:
            EmptyView()
        }
    }

    private var saveTab: some View {
        AmCard(AureaText.t("pcr_tab_save"), id: "pcr.card.save") {
            AmNavRow(glyph: CupertinoGlyph.ArrowDownToLine, label: AureaText.t("pcr_install"), tag: "pcr.install") {
                if let why = blockedText { say(AureaText.t("pcr_fix_first", why)); return }
                Task { @MainActor in
                    let target = AureaPaths.caches.appendingPathComponent("plugin-creator/\(draft.id).aureaplugin")
                    let r = await pack(target)
                    if r.ok { PluginRuntime.shared.beginInstall(target) } else { say(AureaText.t("pcr_fix_first", r.firstText)) }
                }
            }
            AmNavRow(glyph: CupertinoGlyph.SquareArrowUp, label: AureaText.t("pcr_export"), tag: "pcr.export") {
                Task { @MainActor in
                    let target = AureaPaths.caches.appendingPathComponent("plugin-export/\(fileName)")
                    let r = await pack(target)
                    if r.ok { exporting = SharedProjectFile(url: target) } else { say(AureaText.t("pcr_fix_first", r.firstText)) }
                }
            }
            AmNavRow(glyph: CupertinoGlyph.Person3, label: AureaText.t("pcr_publish"), tag: "pcr.publish") {
                Task { @MainActor in
                    let target = AureaPaths.caches.appendingPathComponent("plugin-publish/\(fileName)")
                    let r = await pack(target)
                    if r.ok { PluginCreatorHandoff.pendingPublish = target; say(AureaText.t("pcr_publish_ready")) }
                    else { say(AureaText.t("pcr_fix_first", r.firstText)) }
                }
            }
            AmNavRow(glyph: CupertinoGlyph.Trash, label: AureaText.t("pcr_delete"), tag: "pcr.delete", danger: true, chevron: false) { deleting = true }
            AmNote(text: AureaText.t("pcr_security"), color: AureaColors.fxTipText)
        }
    }
}

/// Escolher um efeito do app para a pilha: busca e lista (só os que o motor aceita numa pilha).
private struct StackPickerView: View {
    let info: CreatorInfo
    let onPick: (String) -> Void
    @State private var query = ""
    var body: some View {
        let q = query.trimmingCharacters(in: .whitespaces).lowercased()
        let rows = info.stackable.values
            .map { ($0, fxEffectDisplayName($0.typeId, $0.name)) }
            .filter { q.isEmpty || $0.1.lowercased().contains(q) || $0.0.name.lowercased().contains(q) || $0.0.key.contains(q) }
            .sorted { $0.1.lowercased() < $1.1.lowercased() }
        VStack(spacing: 6) {
            TextField(AureaText.t("pcr_stack_search"), text: $query)
                .textInputAutocapitalization(.never).autocorrectionDisabled()
                .padding(12).background(AureaColors.fxLowSurface, in: RoundedRectangle(cornerRadius: 8))
                .accessibilityIdentifier("pcr.picker.search")
            List(rows, id: \.0.key) { fx, name in
                Button { onPick(fx.key) } label: {
                    HStack {
                        Text(name).font(.aurea(size: 15)).lineLimit(1).frame(maxWidth: .infinity, alignment: .leading)
                    }.frame(minHeight: 44).contentShape(Rectangle())
                }
                .buttonStyle(.plain)
                .accessibilityIdentifier("pcr.picker.\(fx.key)")
            }
            .listStyle(.plain)
            .accessibilityIdentifier("pcr.picker")
        }
        .padding(.horizontal, 14).padding(.top, 14)
        .foregroundStyle(AureaColors.text)
        .background(AureaColors.surface.ignoresSafeArea())
        .presentationDetents([.medium, .large])
    }
}

// MARK: - Editor de código (UITextView): monoespaçado, números de linha, linha do erro marcada

private struct CodeTextEditor: UIViewRepresentable {
    let text: String
    let errorLines: Set<Int>
    let controller: CodeEditorController
    let onChange: (String) -> Void

    func makeCoordinator() -> Coordinator { Coordinator(self) }

    func makeUIView(context: Context) -> CodeTextView {
        // TextKit 1: as linhas do gutter vêm do layoutManager (init herdado do UITextView, iOS 16).
        let tv = CodeTextView(usingTextLayoutManager: false)
        tv.font = UIFont.monospacedSystemFont(ofSize: 13, weight: .regular)
        tv.textColor = UIColor(red: 0.97, green: 0.98, blue: 0.98, alpha: 1)
        tv.backgroundColor = UIColor(red: 0.043, green: 0.055, blue: 0.07, alpha: 1)
        tv.tintColor = UIColor(AureaColors.accent)
        tv.autocapitalizationType = .none
        tv.autocorrectionType = .no
        tv.spellCheckingType = .no
        tv.smartQuotesType = .no
        tv.smartDashesType = .no
        tv.smartInsertDeleteType = .no
        tv.keyboardType = .asciiCapable
        tv.semanticContentAttribute = .forceLeftToRight
        tv.textAlignment = .left
        tv.text = text
        tv.delegate = context.coordinator
        tv.errorLines = errorLines
        controller.textView = tv
        DispatchQueue.main.async { controller.refresh() }
        return tv
    }

    func updateUIView(_ tv: CodeTextView, context: Context) {
        context.coordinator.parent = self
        // Só troca o texto quando veio de fora (senão o desfazer do UITextView se perde).
        if tv.text != text && !tv.isFirstResponder { tv.text = text }
        if tv.errorLines != errorLines { tv.errorLines = errorLines }
        controller.textView = tv
    }

    final class Coordinator: NSObject, UITextViewDelegate {
        var parent: CodeTextEditor
        init(_ parent: CodeTextEditor) { self.parent = parent }
        func textViewDidChange(_ textView: UITextView) {
            parent.onChange(textView.text)
            (textView as? CodeTextView)?.gutter.setNeedsDisplay()
            parent.controller.refresh()
        }
    }
}

final class CodeTextView: UITextView {
    static let gutterWidth: CGFloat = 40
    let gutter = CodeGutterView()
    var errorLines: Set<Int> = [] { didSet { gutter.setNeedsDisplay() } }

    override init(frame: CGRect, textContainer: NSTextContainer?) {
        super.init(frame: frame, textContainer: textContainer)
        setUp()
    }
    required init?(coder: NSCoder) { super.init(coder: coder); setUp() }

    private func setUp() {
        textContainerInset = UIEdgeInsets(top: 8, left: CodeTextView.gutterWidth + 6, bottom: 8, right: 8)
        gutter.textView = self
        gutter.isOpaque = false
        gutter.isUserInteractionEnabled = false
        addSubview(gutter)
    }

    override func layoutSubviews() {
        super.layoutSubviews()
        gutter.frame = CGRect(x: contentOffset.x, y: contentOffset.y, width: CodeTextView.gutterWidth, height: bounds.height)
        gutter.setNeedsDisplay()
    }
}

/// Os números de linha (só no começo de cada linha lógica; a linha quebrada não ganha número).
final class CodeGutterView: UIView {
    weak var textView: CodeTextView?
    override func draw(_ rect: CGRect) {
        guard let tv = textView else { return }
        let lm = tv.layoutManager
        let text = tv.text as NSString
        let font = UIFont.monospacedDigitSystemFont(ofSize: 12, weight: .regular)
        let normal = UIColor(white: 0.55, alpha: 1)
        let bad = UIColor(red: 1, green: 0.42, blue: 0.42, alpha: 1)
        let para = NSMutableParagraphStyle()
        para.alignment = .right
        var line = 1
        var location = 0
        let top = tv.textContainerInset.top - tv.contentOffset.y
        while location <= text.length {
            let glyph = text.length == 0 ? 0 : lm.glyphIndexForCharacter(at: min(location, max(0, text.length - 1)))
            var frag = text.length == 0 ? CGRect(x: 0, y: 0, width: 10, height: font.lineHeight + 2) : lm.lineFragmentRect(forGlyphAt: glyph, effectiveRange: nil)
            if location >= text.length && text.length > 0 { frag = lm.extraLineFragmentRect.isEmpty ? frag.offsetBy(dx: 0, dy: frag.height) : lm.extraLineFragmentRect }
            let y = frag.minY + top
            if y > bounds.height { break }
            if y + frag.height >= 0 {
                let isBad = tv.errorLines.contains(line)
                if isBad {
                    bad.withAlphaComponent(0.22).setFill()
                    UIRectFill(CGRect(x: 0, y: y, width: bounds.width, height: frag.height))
                }
                ("\(line)" as NSString).draw(in: CGRect(x: 0, y: y + (frag.height - font.lineHeight) / 2, width: bounds.width - 6, height: font.lineHeight),
                                            withAttributes: [.font: font, .foregroundColor: isBad ? bad : normal, .paragraphStyle: para])
            }
            let next = text.range(of: "\n", options: [], range: NSRange(location: min(location, text.length), length: text.length - min(location, text.length)))
            if next.location == NSNotFound { break }
            location = next.location + 1
            line += 1
        }
    }
}
