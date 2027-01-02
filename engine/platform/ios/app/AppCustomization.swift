import SwiftUI
import PhotosUI
import UIKit
import CoreText
import ImageIO

// =============================================================================
// 1.1.5: Personalizar o app (Ajustes › Geral › Personalizar o app). Par do
// AppCustomization.kt + CustomizeAppScreen.kt do Android: mesmos ids, mesmas
// chaves (UserDefaults "aurea.customize.<chave>"), mesma conciliação do esquema.
//
// O usuário reordena e esconde os botões da barra de adicionar, da grade da
// camada escolhida e da barra de reprodução, escolhe o tamanho dos botões e se
// os nomes aparecem sob os ícones. Sem nada salvo, o layout é EXATAMENTE o de
// hoje. Id desconhecido (botão que saiu) é ignorado; id que falta (botão novo de
// uma versão futura) entra logo depois do vizinho que o precede na ordem padrão.
// =============================================================================

/// Tamanho dos botões das docas (barra de adicionar e grade da camada).
enum AppButtonSize: String, CaseIterable, Hashable {
    case compact, normal, large

    var scale: CGFloat {
        switch self {
        case .compact: return 0.85
        case .normal: return 1
        case .large: return 1.18
        }
    }

    var labelKey: String {
        switch self {
        case .compact: return "cust_size_compact"
        case .normal: return "cust_size_normal"
        case .large: return "cust_size_large"
        }
    }
}

/// Uma fileira de botões: a ordem (todos os ids conhecidos) e os escondidos.
struct AppButtonOrder: Equatable {
    var order: [String]
    var hidden: Set<String> = []

    /// Os ids à vista, na ordem do usuário.
    var visible: [String] { order.filter { !hidden.contains($0) } }

    func isDefault(_ defaults: [String]) -> Bool { order == defaults && hidden.isEmpty }

    /// Leva `id` para o lugar de `target` (setas e arrastar).
    func moving(_ id: String, to target: String) -> AppButtonOrder {
        guard let from = order.firstIndex(of: id), let to = order.firstIndex(of: target), from != to else { return self }
        var next = self
        let item = next.order.remove(at: from)
        next.order.insert(item, at: to)
        return next
    }

    /// Mostra ou esconde; os `locked` (o ▶) nunca escondem e o último à vista não sai.
    func setting(_ id: String, visible show: Bool, locked: Set<String> = []) -> AppButtonOrder {
        var next = self
        if show { next.hidden.remove(id); return next }
        if locked.contains(id) || !order.contains(id) { return self }
        if visible.count <= 1 && visible.contains(id) { return self }
        next.hidden.insert(id)
        return next
    }

    /// Ordena `items` (os que a camada tem) pela ordem do usuário e tira os escondidos.
    func arrange<T>(_ items: [T], id: (T) -> String) -> [T] {
        var rank: [String: Int] = [:]
        for (i, key) in order.enumerated() { rank[key] = i }
        return items.filter { !hidden.contains(id($0)) }
            .enumerated()
            .sorted { (rank[id($0.element)] ?? Int.max, $0.offset) < (rank[id($1.element)] ?? Int.max, $1.offset) }
            .map(\.element)
    }
}

struct AppCustomization: Equatable {
    var addBar = AppButtonOrder(order: AppCustomization.addBarDefault)
    var layerTools = AppButtonOrder(order: AppCustomization.layerToolsDefault)
    var transport = AppCustomization.transportStart
    var buttonSize: AppButtonSize = .normal
    var showLabels = true

    var layerToolsIsDefault: Bool { layerTools.isDefault(Self.layerToolsDefault) }
    var isDefault: Bool { self == AppCustomization() }

    /// Versão do esquema gravado. Subir só se o formato mudar (ids novos NÃO precisam).
    static let schemaVersion = 1
    static let prefix = "aurea.customize."
    static let keySchema = "schema"
    static let keyAddOrder = "addBar.order"
    static let keyAddHidden = "addBar.hidden"
    static let keyToolsOrder = "layerTools.order"
    static let keyToolsHidden = "layerTools.hidden"
    static let keyTransportOrder = "transport.order"
    static let keyTransportHidden = "transport.hidden"
    static let keySize = "buttonSize"
    static let keyLabels = "showLabels"
    static let keys = [keySchema, keyAddOrder, keyAddHidden, keyToolsOrder, keyToolsHidden,
                       keyTransportOrder, keyTransportHidden, keySize, keyLabels]

    /// A barra de adicionar de hoje (30/12/2026): `ShellAddCategories.order`, Câmera 3D, Nulo e Legendas.
    static let addBarDefault = ["Shape", "Media", "Audio", "Text", "Element", ShellAddCategories.mockups, "Model3D", ShellAddCategories.camera, ShellAddCategories.null, "Captions"]
    /// A grade da camada (`LayerSlot.rawValue`) numa ordem que contém a de todos os tipos de `LayerPanelSpec.of`.
    static let layerToolsDefault = ["colorFill", "live2d", "mockup", "ungroup", "borderShadow", "environment", "blendOpacity", "mask", "moveTransform", "motionSculpt",
                                    "edit", "presets", "cutTransition", "effects", "lyricEdits"]
    /// A barra de reprodução de hoje.
    /// 18/12: a qualidade do preview em tempo real fica depois do ↷ (par do Android).
    static let transportDefault = ["undo", "redo", "quality", "previous", "play", "next", "marker", "copyPaste", "viewModes"]
    /// UI v2 (19/12/2026, imagem do dono): os sete botões dela mais o marcador das batidas, que o
    /// dono pediu de volta. A qualidade começa escondida; ela mora nos Ajustes e volta em
    /// Ajustes › Personalizar o app. 31/12/2026 (pedido do dono, botões mais afastados): o painel de
    /// vista saiu da barra e fica no canto de cima da prévia (`StageFloatPills`). Par do AppCustomization.kt.
    static let transportAmHidden: Set<String> = ["quality", "viewModes"]
    static var transportStart: AppButtonOrder {
        var order = AppButtonOrder(order: transportDefault)
        if UiV2.shared.ligada { order.hidden = transportAmHidden }
        return order
    }
    /// O ▶ fica sempre à vista.
    static let transportLocked: Set<String> = ["play"]

    func encode() -> [String: String] {
        [
            Self.keySchema: String(Self.schemaVersion),
            Self.keyAddOrder: addBar.order.joined(separator: ","),
            Self.keyAddHidden: addBar.hidden.sorted().joined(separator: ","),
            Self.keyToolsOrder: layerTools.order.joined(separator: ","),
            Self.keyToolsHidden: layerTools.hidden.sorted().joined(separator: ","),
            Self.keyTransportOrder: transport.order.joined(separator: ","),
            Self.keyTransportHidden: transport.hidden.sorted().joined(separator: ","),
            Self.keySize: buttonSize.rawValue,
            Self.keyLabels: showLabels ? "1" : "0",
        ]
    }

    static func decode(_ get: (String) -> String?) -> AppCustomization {
        guard get(keySchema) != nil else { return AppCustomization() }
        var c = AppCustomization()
        c.addBar = readOrder(get(keyAddOrder), get(keyAddHidden), addBarDefault, [])
        c.layerTools = readOrder(get(keyToolsOrder), get(keyToolsHidden), layerToolsDefault, [])
        c.transport = readOrder(get(keyTransportOrder), get(keyTransportHidden), transportDefault, transportLocked)
        c.buttonSize = AppButtonSize(rawValue: get(keySize) ?? "") ?? .normal
        c.showLabels = get(keyLabels) != "0"
        return c
    }

    private static func splitIds(_ raw: String?) -> [String] {
        (raw ?? "").split(separator: ",").map { $0.trimmingCharacters(in: .whitespaces) }.filter { !$0.isEmpty }
    }

    private static func readOrder(_ order: String?, _ hidden: String?, _ defaults: [String], _ locked: Set<String>) -> AppButtonOrder {
        let merged = mergeOrder(splitIds(order), defaults)
        let gone = Set(splitIds(hidden).filter { defaults.contains($0) && !locked.contains($0) })
        // Tudo escondido não deixa a barra vazia: volta a mostrar.
        return AppButtonOrder(order: merged, hidden: gone.count >= merged.count ? [] : gone)
    }

    /// A ordem salva conciliada com a desta versão (par do `mergeOrder` do Android).
    static func mergeOrder(_ saved: [String], _ defaults: [String]) -> [String] {
        var out: [String] = []
        for id in saved where defaults.contains(id) && !out.contains(id) { out.append(id) }
        for (i, id) in defaults.enumerated() where !out.contains(id) {
            var at = 0
            var j = i - 1
            while j >= 0 {
                if let k = out.firstIndex(of: defaults[j]) { at = k + 1; break }
                j -= 1
            }
            out.insert(id, at: at)
        }
        return out
    }

    /// A barra de reprodução em três grupos: o ▶ no meio com os ⇤/⇥ encostados nele.
    static func transportGroups(_ visible: [String]) -> (start: [String], center: [String], end: [String]) {
        guard let play = visible.firstIndex(of: "play") else { return (visible, [], []) }
        let hugs: Set<String> = ["previous", "next"]
        var from = play
        while from > 0 && hugs.contains(visible[from - 1]) { from -= 1 }
        var to = play
        while to < visible.count - 1 && hugs.contains(visible[to + 1]) { to += 1 }
        return (Array(visible[..<from]), Array(visible[from...to]), Array(visible[(to + 1)...]))
    }
}

/// O estado do aparelho, observável (as barras redesenham quando muda nos Ajustes).
final class AppCustomizationStore: ObservableObject {
    static let shared = AppCustomizationStore()
    @Published private(set) var value: AppCustomization

    private init() {
        let defaults = UserDefaults.standard
        value = AppCustomization.decode { defaults.string(forKey: AppCustomization.prefix + $0) }
    }

    func update(_ next: AppCustomization) {
        value = next
        let defaults = UserDefaults.standard
        if next.isDefault {
            for key in AppCustomization.keys { defaults.removeObject(forKey: AppCustomization.prefix + key) }
        } else {
            for (key, raw) in next.encode() { defaults.set(raw, forKey: AppCustomization.prefix + key) }
        }
    }
}

extension ShellAddCategories {
    /// O índice da categoria pelo nome (`addBar.<nome>`), ou nil.
    static func index(named name: String) -> Int? { order.first { self.name($0) == name } }
    /// A chave do nome do botão pelo id; nil = id desconhecido.
    static func label(named id: String) -> String? {
        switch id {
        case "Captions": return "panel_legendas"
        case camera: return "panel_camera_3d"
        case null: return "sh_add_null"
        case mockups: return "mock_title"
        default: return index(named: id).map { all[$0].0 }
        }
    }
}

// =============================================================================
// A tela (par do CustomizeAppScreen.kt)
// =============================================================================

private struct CustomItem: Identifiable {
    let id: String
    let label: String
    let icon: (Color) -> AnyView
}

struct CustomizeAppView: View {
    @ObservedObject var model: AureaModel
    let onClose: () -> Void
    let onTheme: () -> Void
    @ObservedObject private var store = AppCustomizationStore.shared
    @State private var favoriteEffects = 0

    private var custom: AppCustomization { store.value }

    var body: some View {
        VStack(spacing: 0) {
            header
            List {
                Section {
                    Text(AureaText.t("cust_intro")).font(OmegaHomeType.drawerNote).foregroundColor(AureaColors.lightTextMuted)
                        .listRowBackground(Color.clear)
                }
                Section {
                    VStack(alignment: .leading, spacing: 8) {
                        Text(AureaText.t("cust_size")).font(OmegaHomeType.drawerLabel).foregroundColor(AureaColors.lightText)
                        OmegaSegmented(values: AppButtonSize.allCases,
                                       selected: Binding(get: { custom.buttonSize }, set: { size in save { $0.buttonSize = size } }),
                                       label: { AureaText.t($0.labelKey) })
                    }.padding(.vertical, 6)
                    Toggle(isOn: Binding(get: { custom.showLabels }, set: { on in save { $0.showLabels = on } })) {
                        VStack(alignment: .leading, spacing: 1) {
                            Text(AureaText.t("cust_labels")).font(OmegaHomeType.drawerLabel).foregroundColor(AureaColors.lightText)
                            Text(AureaText.t("cust_labels_note")).font(OmegaHomeType.drawerNote).foregroundColor(AureaColors.lightTextMuted)
                        }
                    }
                    .tint(AureaColors.accent)
                    .accessibilityIdentifier("customize.labels")
                    Button(action: onTheme) {
                        HStack {
                            VStack(alignment: .leading, spacing: 1) {
                                Text(AureaText.t("settings_group_theme")).font(OmegaHomeType.drawerLabel).foregroundColor(AureaColors.lightText)
                                Text(AureaText.t("cust_theme_note")).font(OmegaHomeType.drawerNote).foregroundColor(AureaColors.lightTextMuted)
                            }.frame(maxWidth: .infinity, alignment: .leading)
                            CupertinoGlyph.text(CupertinoGlyph.ChevronRight, size: 14, color: AureaColors.lightTextMuted).mirrorsInRtl()
                        }.contentShape(Rectangle())
                    }
                    .buttonStyle(.borderless)
                    .accessibilityIdentifier("customize.theme")
                    resetButton("customize.look.reset") {
                        save { $0.buttonSize = .normal; $0.showLabels = true }
                    }
                } header: { sectionHeader("cust_group_look") }
                .listRowBackground(AureaColors.lightSurfaceAlt)

                // 1.2.5: fonte da interface e imagem atrás da linha do tempo e do gráfico.
                Section {
                    AppAppearanceSection(model: model)
                        .listRowInsets(EdgeInsets(top: 0, leading: 8, bottom: 0, trailing: 8))
                } header: { sectionHeader("look_group") }
                .listRowBackground(Color.clear)

                reorderSection("cust_group_add", note: nil, tag: "customize.addBar", items: addItems,
                               order: custom.addBar, locked: [],
                               change: { order in save { $0.addBar = order } },
                               reset: { save { $0.addBar = AppButtonOrder(order: AppCustomization.addBarDefault) } })
                reorderSection("cust_group_tools", note: "cust_tools_note", tag: "customize.layerTools", items: toolItems,
                               order: custom.layerTools, locked: [],
                               change: { order in save { $0.layerTools = order } },
                               reset: { save { $0.layerTools = AppButtonOrder(order: AppCustomization.layerToolsDefault) } })
                reorderSection("cust_group_transport", note: "cust_transport_note", tag: "customize.transport", items: transportItems,
                               order: custom.transport, locked: AppCustomization.transportLocked,
                               change: { order in save { $0.transport = order } },
                               reset: { save { $0.transport = AppCustomization.transportStart } })

                // Favoritos: os que o app já tem (efeitos e busca de comandos), sem sistema paralelo.
                Section {
                    Text(AureaText.t("cust_favorites_count", favoriteEffects)).font(OmegaHomeType.drawerLabel)
                        .foregroundColor(AureaColors.lightText)
                        .accessibilityIdentifier("customize.favorites")
                    Text(AureaText.t("cust_favorites_note")).font(OmegaHomeType.drawerNote).foregroundColor(AureaColors.lightTextMuted)
                } header: { sectionHeader("cust_group_favorites") }
                .listRowBackground(AureaColors.lightSurfaceAlt)

                Section {
                    resetButton("customize.resetAll", label: "cust_reset_all") { store.update(AppCustomization()) }
                }
                .listRowBackground(AureaColors.lightSurfaceAlt)
            }
            .listStyle(.insetGrouped)
            .scrollContentBackground(.hidden)
        }
        .background(AureaColors.homeDrawer.ignoresSafeArea())
        .onAppear { favoriteEffects = FxEffectPrefs().favorites.count }
        .accessibilityIdentifier("customize.screen")
    }

    private var header: some View {
        HStack(spacing: 10) {
            Text(AureaText.t("cust_title")).font(.aurea(size: 23, weight: .bold)).foregroundColor(AureaColors.lightText)
                .frame(maxWidth: .infinity, alignment: .leading)
                .accessibilityAddTraits(.isHeader).accessibilityIdentifier("customize.header")
            Button(action: onClose) {
                CupertinoGlyph.text(CupertinoGlyph.ChevronBack, size: 16, color: AureaColors.lightText)
                    .frame(width: 44, height: 44)
                    .background(AureaColors.lightSurfaceAlt, in: RoundedRectangle(cornerRadius: 12))
            }
            .buttonStyle(.plain)
            .accessibilityLabel(AureaText.t("common_back"))
            .accessibilityIdentifier("customize.header.close")
        }
        .padding(.horizontal, 14).padding(.vertical, 8)
    }

    private func sectionHeader(_ key: String) -> some View {
        Text(AureaText.t(key)).font(.aurea(size: 11, weight: .semibold)).foregroundColor(AureaColors.lightTextMuted)
            .accessibilityAddTraits(.isHeader)
    }

    private func save(_ edit: (inout AppCustomization) -> Void) {
        var next = store.value
        edit(&next)
        store.update(next)
    }

    private func resetButton(_ tag: String, label: String = "cust_reset_section", action: @escaping () -> Void) -> some View {
        Button {
            action()
            model.toast = AureaText.t("cust_reset_done")
        } label: {
            HStack(spacing: 8) {
                CupertinoGlyph.text(CupertinoGlyph.ArrowCounterclockwise, size: 15, color: AureaColors.lightAccentInk)
                Text(AureaText.t(label)).font(OmegaHomeType.drawerLabel).foregroundColor(AureaColors.lightAccentInk)
            }.frame(maxWidth: .infinity, minHeight: 32, alignment: .leading).contentShape(Rectangle())
        }
        .buttonStyle(.borderless)
        .accessibilityIdentifier(tag)
    }

    // MARK: listas

    private var addItems: [CustomItem] {
        AppCustomization.addBarDefault.compactMap { id in
            guard let key = ShellAddCategories.label(named: id) else { return nil }
            return CustomItem(id: id, label: AureaText.t(key)) { c in AnyView(AddBarIdIcon(id: id, size: 20, color: c)) }
        }
    }

    private var toolItems: [CustomItem] {
        LayerSlot.allCases.map { slot in
            let key = slot == .edit ? "cust_tool_edit" : LayerPanelView.slotLabel(slot, nil)
            let glyph = LayerPanelView.slotGlyph(slot, nil)
            return CustomItem(id: slot.rawValue, label: AureaText.t(key)) { c in
                AnyView(CupertinoGlyph.text(glyph, size: 20, color: c))
            }
        }
    }

    private var transportItems: [CustomItem] {
        AppCustomization.transportDefault.map { id in
            let pair: (String, TransportIcon)
            switch id {
            case "undo": pair = ("editor_desfazer", .undo)
            case "redo": pair = ("editor_refazer", .redo)
            case "quality": pair = ("studio_quality", .speed)
            case "previous": pair = ("cust_tr_previous", .previous)
            case "play": pair = ("editor_reproduzir", .play)
            case "next": pair = ("cust_tr_next", .next)
            case "marker": pair = ("cust_tr_marker", .bookmark)
            case "copyPaste": pair = ("editor_copiar_colar", .copy)
            default: pair = ("om_tr_view_modes", .sidebar)
            }
            return CustomItem(id: id, label: AureaText.t(pair.0)) { c in AnyView(TransportGlyph(icon: pair.1, size: 18, color: c)) }
        }
    }

    /// Uma seção reordenável: segurar e arrastar a linha (onMove) ou as setas (que também
    /// servem ao VoiceOver), o interruptor de mostrar e "Restaurar padrão".
    private func reorderSection(_ header: String, note: String?, tag: String, items: [CustomItem], order: AppButtonOrder,
                                locked: Set<String>, change: @escaping (AppButtonOrder) -> Void,
                                reset: @escaping () -> Void) -> some View {
        let byId = Dictionary(uniqueKeysWithValues: items.map { ($0.id, $0) })
        let shown = order.order.compactMap { byId[$0] }
        return Section {
            ForEach(Array(shown.enumerated()), id: \.element.id) { index, item in
                row(item, index: index, shown: shown, order: order, locked: locked, tag: tag, change: change)
            }
            .onMove { from, to in
                var ids = shown.map(\.id)
                ids.move(fromOffsets: from, toOffset: to)
                // Os ids sem linha (nenhum hoje no iOS) ficam no fim, na ordem em que estavam.
                let rest = order.order.filter { byId[$0] == nil }
                change(AppButtonOrder(order: ids + rest, hidden: order.hidden))
            }
            if let note {
                Text(AureaText.t(note)).font(OmegaHomeType.drawerNote).foregroundColor(AureaColors.lightTextMuted)
            }
            resetButton("\(tag).reset", action: reset)
        } header: { sectionHeader(header) }
        .listRowBackground(AureaColors.lightSurfaceAlt)
    }

    private func row(_ item: CustomItem, index: Int, shown: [CustomItem], order: AppButtonOrder, locked: Set<String>,
                     tag: String, change: @escaping (AppButtonOrder) -> Void) -> some View {
        let visible = !order.hidden.contains(item.id)
        let ink = visible ? AureaColors.lightText : AureaColors.lightTextMuted
        let onlyOne = visible && order.visible.count <= 1
        return HStack(spacing: 8) {
            CupertinoGlyph.text(CupertinoGlyph.LineHorizontal3, size: 16, color: AureaColors.lightTextMuted)
                .accessibilityHidden(true)
            item.icon(ink).frame(width: 28, height: 28).accessibilityHidden(true)
            Text(item.label).font(OmegaHomeType.drawerLabel).foregroundColor(ink).lineLimit(1)
                .frame(maxWidth: .infinity, alignment: .leading)
            arrow(CupertinoGlyph.ChevronUp, label: AureaText.t("cust_move_up", item.label), enabled: index > 0,
                  tag: "\(tag).\(item.id).up") {
                change(order.moving(item.id, to: shown[index - 1].id))
            }
            arrow(CupertinoGlyph.ChevronDown, label: AureaText.t("cust_move_down", item.label), enabled: index < shown.count - 1,
                  tag: "\(tag).\(item.id).down") {
                change(order.moving(item.id, to: shown[index + 1].id))
            }
            if locked.contains(item.id) {
                Text(AureaText.t("cust_always_visible")).font(OmegaHomeType.drawerNote).foregroundColor(AureaColors.lightTextMuted)
                    .lineLimit(2).frame(width: 64)
            } else {
                Toggle("", isOn: Binding(get: { visible }, set: { on in change(order.setting(item.id, visible: on, locked: locked)) }))
                    .labelsHidden()
                    .tint(AureaColors.accent)
                    .disabled(onlyOne)
                    .accessibilityLabel(AureaText.t("cust_show_item", item.label))
                    .accessibilityIdentifier("\(tag).\(item.id).show")
            }
        }
        .frame(minHeight: 44)
        .accessibilityElement(children: .contain)
        .accessibilityIdentifier("\(tag).\(item.id)")
    }

    private func arrow(_ glyph: Character, label: String, enabled: Bool, tag: String, action: @escaping () -> Void) -> some View {
        Button(action: action) {
            CupertinoGlyph.text(glyph, size: 15, color: enabled ? AureaColors.lightText : AureaColors.lightDivider)
                .frame(width: 36, height: 44).contentShape(Rectangle())
        }
        .buttonStyle(.borderless)
        .disabled(!enabled)
        .accessibilityLabel(label)
        .accessibilityIdentifier(tag)
    }
}

// =============================================================================
// 1.2.5 (pedido dos usuários, aprovado pelo dono em 20/12/2026): Personalizar o app ›
// Fonte e fundo. Par do AppAppearance.kt + AppAppearanceSection.kt do Android: mesmas
// chaves (UserDefaults "aurea.appearance.<chave>"), mesmas fontes oferecidas e as mesmas
// regras de medida e de cópia da imagem.
//
//  · FONTE DA INTERFACE: a padrão (Roboto), uma das fontes que o app traz ou uma fonte
//    importada no editor de texto, só com medidas parecidas com as da padrão
//    (`AppFontRules`). No iOS os estilos do app são montados uma vez (`static let` de
//    `AureaTextSpec`, `OmegaHomeType`…): a fonte escolhida passa a valer na próxima
//    abertura do app (`AppUiFont.applied`, lido em `Font.aurea`), nunca pela metade.
//  · IMAGEM DE FUNDO: cópia reduzida (≤ 1280 px, JPEG) em Application Support/aparencia,
//    nunca o original, ATRÁS da linha do tempo e do gráfico, com a opacidade escolhida.
//    Só desenho: gestos, medidas e faixas não mudam. Vale na hora.
// =============================================================================

/// A fonte da interface desta abertura do app (nome PostScript para `Font.custom`); nil = Roboto-Regular.
enum AppUiFont {
    static var applied: String? = nil
}

struct AppUiFontChoice: Equatable {
    enum Kind: String { case system, bundled, imported }
    var kind: Kind = .system
    /// Id da embutida ou família da importada.
    var id = ""
    /// Arquivos da importada (a face principal primeiro).
    var paths: [String] = []
    var isDefault: Bool { kind == .system }
    func same(_ other: AppUiFontChoice) -> Bool { kind == other.kind && (kind == .system || id == other.id) }
}

/// Uma fonte que o app traz (Fonts/), oferecida para a interface.
struct AppBundledUiFont {
    let id: String
    let name: String
    let file: String
}

enum AppBackdropSurface { case timeline, graph }

struct AppBackdropSettings: Equatable {
    var file: String? = nil
    var timeline = true
    var graph = true
    var opacity: Float = AppBackdropRules.defaultOpacity
    var hasImage: Bool { !(file ?? "").isEmpty }
    func shows(_ surface: AppBackdropSurface) -> Bool { hasImage && (surface == .timeline ? timeline : graph) }
}

/// Medidas aceitas, relativas à fonte padrão (par do `AppFontRules` do Android).
enum AppFontRules {
    static let sample = "The quick brown fox jumps over 0123456789 Ajustes"
    static let minWidth: CGFloat = 0.82
    static let maxWidth: CGFloat = 1.18
    static let minHeight: CGFloat = 0.95
    static let maxHeight: CGFloat = 1.45
    static func fits(width: CGFloat, height: CGFloat) -> Bool {
        width.isFinite && height.isFinite && (minWidth...maxWidth).contains(width) && (minHeight...maxHeight).contains(height)
    }
}

enum AppBackdropRules {
    static let maxSide: CGFloat = 1280
    static let maxBytes = 900_000
    static let minOpacity: Float = 0.05
    static let maxOpacity: Float = 0.8
    static let defaultOpacity: Float = 0.3
    static func clamp(_ value: Float) -> Float { value.isFinite ? min(max(value, minOpacity), maxOpacity) : defaultOpacity }
    /// Só "fundo-<n>.jpg": o nome gravado nunca aponta para fora da pasta.
    static func validName(_ name: String) -> Bool { name.range(of: #"^fundo-[0-9]{1,20}\.jpg$"#, options: .regularExpression) != nil }
}

/// O estado do aparelho, observável (a linha do tempo e o gráfico redesenham quando muda).
final class AppAppearanceStore: ObservableObject {
    static let shared = AppAppearanceStore()
    static let prefix = "aurea.appearance."
    static let bundled = [
        AppBundledUiFont(id: "montserrat", name: "Montserrat", file: "Montserrat-SemiBold"),
        AppBundledUiFont(id: "nunito", name: "Nunito", file: "Nunito-SemiBold"),
        AppBundledUiFont(id: "barlow", name: "Barlow Semi Condensed", file: "BarlowSemiCondensed-Regular"),
    ]
    private static let keys = ["schema", "uiFont.kind", "uiFont.id", "uiFont.paths", "backdrop.file",
                               "backdrop.timeline", "backdrop.graph", "backdrop.opacity"]

    @Published private(set) var font: AppUiFontChoice
    @Published private(set) var backdrop: AppBackdropSettings
    @Published private(set) var image: UIImage? = nil
    private var fitCache: [String: Bool] = [:]
    private var names: [String: String] = [:]

    /// Lê a escolha e fixa a fonte desta abertura. Chamado no `AureaApp.init`, antes da 1ª tela.
    static func bootstrap() { _ = shared }

    private init() {
        let d = UserDefaults.standard
        func get(_ key: String) -> String? { d.string(forKey: Self.prefix + key) }
        var font = AppUiFontChoice()
        var backdrop = AppBackdropSettings()
        if get("schema") != nil {
            let kind = AppUiFontChoice.Kind(rawValue: get("uiFont.kind") ?? "") ?? .system
            let id = get("uiFont.id") ?? ""
            let paths = (get("uiFont.paths") ?? "").split(separator: "\n").map { Self.absolute(String($0)) }.filter { !$0.isEmpty }
            if kind == .bundled, Self.bundled.contains(where: { $0.id == id }) { font = AppUiFontChoice(kind: .bundled, id: id) }
            else if kind == .imported, !id.isEmpty, !paths.isEmpty { font = AppUiFontChoice(kind: .imported, id: id, paths: paths) }
            backdrop.file = get("backdrop.file").flatMap { AppBackdropRules.validName($0) ? $0 : nil }
            backdrop.timeline = get("backdrop.timeline") != "0"
            backdrop.graph = get("backdrop.graph") != "0"
            backdrop.opacity = AppBackdropRules.clamp(Float(get("backdrop.opacity") ?? "") ?? AppBackdropRules.defaultOpacity)
        }
        self.font = font
        self.backdrop = backdrop
        // A fonte desta abertura: a gravada, se ainda abre e cabe; senão a padrão (e grava a padrão).
        if !font.isDefault {
            if let name = postScriptName(font), fits(name) { AppUiFont.applied = name }
            else { self.font = AppUiFontChoice(); save() }
        }
        loadImage()
    }

    // MARK: gravação

    private static var documentsPath: String { AureaPaths.documents.path }
    /// Caminho dentro de Documents vira relativo ("docs:…"): o contêiner do app muda de caminho nas atualizações.
    private static func portable(_ path: String) -> String {
        let docs = documentsPath
        return path.hasPrefix(docs + "/") ? "docs:" + String(path.dropFirst(docs.count + 1)) : path
    }
    private static func absolute(_ path: String) -> String {
        path.hasPrefix("docs:") ? documentsPath + "/" + String(path.dropFirst(5)) : path
    }

    private var isDefault: Bool { font.isDefault && backdrop == AppBackdropSettings() }

    private func save() {
        let d = UserDefaults.standard
        for key in Self.keys { d.removeObject(forKey: Self.prefix + key) }
        guard !isDefault else { return }
        var out: [String: String] = [
            "schema": "1",
            "uiFont.kind": font.kind.rawValue,
            "backdrop.timeline": backdrop.timeline ? "1" : "0",
            "backdrop.graph": backdrop.graph ? "1" : "0",
            "backdrop.opacity": String(AppBackdropRules.clamp(backdrop.opacity)),
        ]
        if !font.isDefault {
            out["uiFont.id"] = font.id
            out["uiFont.paths"] = font.paths.map(Self.portable).joined(separator: "\n")
        }
        if let file = backdrop.file { out["backdrop.file"] = file }
        for (key, value) in out { d.set(value, forKey: Self.prefix + key) }
    }

    // MARK: fonte

    /// Registra os arquivos da escolha no CoreText (só neste processo) e devolve o nome da face principal.
    func postScriptName(_ choice: AppUiFontChoice) -> String? {
        let cacheKey = "\(choice.kind.rawValue):\(choice.id)"
        if let name = names[cacheKey] { return name }
        var urls: [URL] = []
        switch choice.kind {
        case .system: return nil
        case .bundled:
            guard let item = Self.bundled.first(where: { $0.id == choice.id }),
                  let url = Bundle.main.url(forResource: item.file, withExtension: "ttf", subdirectory: "Fonts")
                    ?? Bundle.main.url(forResource: item.file, withExtension: "ttf") else { return nil }
            urls = [url]
        case .imported:
            urls = choice.paths.filter { FileManager.default.fileExists(atPath: $0) }.map { URL(fileURLWithPath: $0) }
        }
        guard let main = urls.first else { return nil }
        for url in urls { CTFontManagerRegisterFontsForURL(url as CFURL, .process, nil) }
        let descriptors = CTFontManagerCreateFontDescriptorsFromURL(main as CFURL) as? [CTFontDescriptor] ?? []
        guard let name = descriptors.first.flatMap({ CTFontDescriptorCopyAttribute($0, kCTFontNameAttribute) as? String }),
              UIFont(name: name, size: 12) != nil else { return nil }
        names[cacheKey] = name
        return name
    }

    /// A face cabe na interface? (largura de uma frase e altura de linha perto das da Roboto).
    func fits(_ name: String) -> Bool {
        if let cached = fitCache[name] { return cached }
        guard let probe = UIFont(name: name, size: 100) else { return false }
        let base = UIFont(name: "Roboto-Regular", size: 100) ?? UIFont.systemFont(ofSize: 100)
        let sample = AppFontRules.sample as NSString
        let baseWidth = sample.size(withAttributes: [.font: base]).width
        guard baseWidth > 0 else { return false }
        let ok = AppFontRules.fits(width: sample.size(withAttributes: [.font: probe]).width / baseWidth,
                                   height: (probe.ascender - probe.descender) / 100)
        fitCache[name] = ok
        return ok
    }

    /// Serve para a interface? (abre e cabe).
    func choiceFits(_ choice: AppUiFontChoice) -> Bool {
        if choice.isDefault { return true }
        guard let name = postScriptName(choice) else { return false }
        return fits(name)
    }

    /// Grava a escolha; falso quando a fonte não abre ou não cabe (nada muda).
    @discardableResult
    func setFont(_ choice: AppUiFontChoice) -> Bool {
        guard !choice.same(font) else { return true }
        guard choiceFits(choice) else { return false }
        font = choice
        save()
        return true
    }

    /// A escolha gravada ainda não é a desta abertura.
    var fontWaitsForRestart: Bool {
        (font.isDefault ? nil : postScriptName(font)) != AppUiFont.applied
    }

    /// A fonte da prévia (a escolhida, mesmo antes de valer no app).
    func previewFont(size: CGFloat) -> Font {
        if let name = font.isDefault ? "Roboto-Regular" : postScriptName(font) { return .custom(name, fixedSize: size) }
        return .aurea(size: size)
    }

    /// As importadas por família, a face principal (regular, sem itálico) primeiro.
    static func importedFamilies(_ items: [ContentFontItem]) -> [AppUiFontChoice] {
        let faces = items.filter { $0.imported && !$0.family.trimmingCharacters(in: .whitespaces).isEmpty && !$0.path.isEmpty }
        let grouped = Dictionary(grouping: faces) { $0.family.trimmingCharacters(in: .whitespaces) }
        return grouped.keys.sorted { $0.localizedCaseInsensitiveCompare($1) == .orderedAscending }.map { family in
            let ordered = grouped[family]!.sorted {
                ($0.italic ? 1 : 0, abs(Int($0.weight) - 400), $0.weight) < ($1.italic ? 1 : 0, abs(Int($1.weight) - 400), $1.weight)
            }
            var paths: [String] = []
            for item in ordered where !paths.contains(item.path) { paths.append(item.path) }
            return AppUiFontChoice(kind: .imported, id: family, paths: paths)
        }
    }

    // MARK: imagem de fundo

    private static var folder: URL {
        FileManager.default.urls(for: .applicationSupportDirectory, in: .userDomainMask)[0].appendingPathComponent("aparencia", isDirectory: true)
    }

    private func loadImage() {
        guard let file = backdrop.file else { image = nil; return }
        let url = Self.folder.appendingPathComponent(file)
        if let loaded = UIImage(contentsOfFile: url.path) { image = loaded; return }
        // A cópia sumiu: tira a imagem em vez de deixar um fundo vazio.
        image = nil
        backdrop.file = nil
        save()
    }

    /// Guarda a cópia reduzida (≤ 1280 px, JPEG até 900 KB) e passa a usá-la. A anterior sai.
    @discardableResult
    func setImage(_ source: UIImage) -> Bool {
        let side = max(source.size.width, source.size.height)
        guard side > 0 else { return false }
        let k = min(1, AppBackdropRules.maxSide / side)
        let size = CGSize(width: max(1, (source.size.width * k).rounded()), height: max(1, (source.size.height * k).rounded()))
        let format = UIGraphicsImageRendererFormat.default()
        format.scale = 1; format.opaque = true
        // `draw` respeita a orientação da foto.
        let scaled = UIGraphicsImageRenderer(size: size, format: format).image { _ in source.draw(in: CGRect(origin: .zero, size: size)) }
        var data: Data? = nil
        for quality in [0.82, 0.68, 0.55] as [CGFloat] {
            data = scaled.jpegData(compressionQuality: quality)
            if let bytes = data, bytes.count <= AppBackdropRules.maxBytes { break }
        }
        guard let data else { return false }
        let name = "fundo-\(Int64(Date().timeIntervalSince1970 * 1000)).jpg"
        do {
            try FileManager.default.createDirectory(at: Self.folder, withIntermediateDirectories: true)
            try data.write(to: Self.folder.appendingPathComponent(name), options: .atomic)
        } catch { return false }
        removeCopies(except: name)
        backdrop.file = name
        image = scaled
        save()
        return true
    }

    func clearImage() {
        backdrop.file = nil
        image = nil
        removeCopies(except: nil)
        save()
    }

    private func removeCopies(except keep: String?) {
        let files = (try? FileManager.default.contentsOfDirectory(atPath: Self.folder.path)) ?? []
        for file in files where file != keep { try? FileManager.default.removeItem(at: Self.folder.appendingPathComponent(file)) }
    }

    /// Opacidade e onde aparece (a imagem não muda). `persist: false` durante o arrasto da régua.
    func setBackdrop(_ next: AppBackdropSettings, persist: Bool = true) {
        var value = next
        value.file = backdrop.file
        value.opacity = AppBackdropRules.clamp(next.opacity)
        backdrop = value
        if persist { save() }
    }
}

/// A imagem de fundo dos Ajustes ATRÁS do conteúdo (linha do tempo, gráfico): só desenho, sem toque,
/// fora do leitor de tela e sem mudar medidas (use em `.background`).
struct AppBackdropLayer: View {
    let surface: AppBackdropSurface
    @ObservedObject private var store = AppAppearanceStore.shared
    var body: some View {
        GeometryReader { geo in
            if store.backdrop.shows(surface), let image = store.image {
                Image(uiImage: image)
                    .resizable()
                    .scaledToFill()
                    .frame(width: geo.size.width, height: geo.size.height)
                    .clipped()
                    .opacity(Double(store.backdrop.opacity))
            }
        }
        .allowsHitTesting(false)
        .accessibilityHidden(true)
    }
}

/// Personalizar o app › Fonte e fundo, no padrão de parâmetros do editor (cartões, escolha, régua
/// e interruptores). Par do `AppAppearanceSection` do Android.
struct AppAppearanceSection: View {
    @ObservedObject var model: AureaModel
    @ObservedObject private var store = AppAppearanceStore.shared
    @ObservedObject private var library = FontLibrary.shared
    @State private var usable: [AppUiFontChoice] = []
    @State private var skipped = 0
    @State private var photoItem: PhotosPickerItem?
    @State private var busy = false

    private var choices: [(AppUiFontChoice, String)] {
        var out: [(AppUiFontChoice, String)] = [(AppUiFontChoice(), AureaText.t("look_font_default"))]
        for item in AppAppearanceStore.bundled { out.append((AppUiFontChoice(kind: .bundled, id: item.id), item.name)) }
        for item in usable { out.append((item, AureaText.t("look_font_imported", item.id))) }
        if !out.contains(where: { $0.0.same(store.font) }) { out.append((store.font, AureaText.t("look_font_imported", store.font.id))) }
        return out
    }

    var body: some View {
        let list = choices
        let selected = list.firstIndex { $0.0.same(store.font) } ?? 0
        VStack(alignment: .leading, spacing: 0) {
            AmCard(AureaText.t("look_font_title"), id: "customize.font") {
                AmChoiceRow(label: AureaText.t("look_font"), options: list.map(\.1), selected: selected, tag: "customize.font.pick") { i in
                    guard list.indices.contains(i) else { return }
                    if !store.setFont(list[i].0) { model.toast = AureaText.t("look_font_rejected") }
                }
                Text(AureaText.t("look_font_preview")).font(store.previewFont(size: 17)).foregroundStyle(AureaColors.text)
                    .lineLimit(1).truncationMode(.tail)
                    .padding(.horizontal, AmMetrics.inset).padding(.vertical, 8)
                    .frame(maxWidth: .infinity, alignment: .leading)
                    .accessibilityIdentifier("customize.font.preview")
                if store.fontWaitsForRestart { AmNote(text: AureaText.t("look_font_next_launch_ios"), color: AureaColors.accent) }
                AmNote(text: AureaText.t("look_font_note"))
                if skipped > 0 { AmNote(text: AureaText.t("look_font_skipped", skipped)) }
                AmNavRow(glyph: CupertinoGlyph.ArrowCounterclockwise, label: AureaText.t("cust_reset_section"), tag: "customize.font.reset",
                         enabled: !store.font.isDefault, chevron: false) {
                    store.setFont(AppUiFontChoice())
                    model.toast = AureaText.t("cust_reset_done")
                }
            }
            AmCard(AureaText.t("look_bg_title"), id: "customize.backdrop") {
                let b = store.backdrop
                if b.hasImage, let image = store.image {
                    ZStack {
                        AureaColors.editorCanvas
                        Image(uiImage: image).resizable().scaledToFill().opacity(Double(b.opacity))
                    }
                    .frame(height: 72).frame(maxWidth: .infinity).clipped()
                    .clipShape(RoundedRectangle(cornerRadius: AmMetrics.radius))
                    .padding(.horizontal, AmMetrics.inset).padding(.vertical, 6)
                    .accessibilityElement()
                    .accessibilityLabel(AureaText.t("look_bg_preview"))
                    .accessibilityIdentifier("customize.backdrop.preview")
                }
                PhotosPicker(selection: $photoItem, matching: .images) {
                    HStack(spacing: 0) {
                        CupertinoGlyph.text(CupertinoGlyph.Photo, size: 17, color: AureaColors.accent).padding(.trailing, 10)
                        Text(AureaText.t(b.hasImage ? "shape3d_image_change" : "shape3d_image_pick")).font(.aurea(size: 14))
                            .foregroundStyle(busy ? AureaColors.fxDisabledText : AureaColors.text)
                            .frame(maxWidth: .infinity, alignment: .leading).padding(.vertical, 6)
                        CupertinoGlyph.text(CupertinoGlyph.ChevronRight, size: 12, color: AureaColors.fxListIcon).mirrorsInRtl()
                    }
                    .padding(.horizontal, 10)
                    .frame(minHeight: AmMetrics.row)
                    .background(AureaColors.fxLowSurface, in: RoundedRectangle(cornerRadius: AmMetrics.radius))
                    .contentShape(Rectangle())
                }
                .buttonStyle(AureaPressStyle(shrink: 1))
                .disabled(busy)
                .padding(.horizontal, 6).padding(.vertical, 3)
                .accessibilityLabel(AureaText.t(b.hasImage ? "shape3d_image_change" : "shape3d_image_pick"))
                .accessibilityIdentifier("customize.backdrop.pick")
                if b.hasImage {
                    AmRuler(label: AureaText.t("look_bg_opacity"), value: b.opacity * 100, step: 0.4,
                            range: (AppBackdropRules.minOpacity * 100)...(AppBackdropRules.maxOpacity * 100),
                            text: "\(Int((b.opacity * 100).rounded()))%", reset: AppBackdropRules.defaultOpacity * 100,
                            identifier: "customize.backdrop.opacity",
                            onBegin: {},
                            onValue: { v in var next = store.backdrop; next.opacity = v / 100; store.setBackdrop(next, persist: false) },
                            onEnd: { store.setBackdrop(store.backdrop) },
                            onReset: { var next = store.backdrop; next.opacity = AppBackdropRules.defaultOpacity; store.setBackdrop(next) })
                    AmToggleRow(label: AureaText.t("look_bg_timeline"), on: b.timeline, id: "customize.backdrop.timeline") { on in
                        var next = store.backdrop; next.timeline = on; store.setBackdrop(next)
                    }
                    AmToggleRow(label: AureaText.t("look_bg_graph"), on: b.graph, id: "customize.backdrop.graph") { on in
                        var next = store.backdrop; next.graph = on; store.setBackdrop(next)
                    }
                    AmNavRow(glyph: CupertinoGlyph.Trash, label: AureaText.t("look_bg_remove"), tag: "customize.backdrop.clear",
                             danger: true, chevron: false) { store.clearImage() }
                }
                AmNote(text: AureaText.t("look_bg_note"))
            }
        }
        .amParams(true)
        .padding(.bottom, 6)
        .accessibilityIdentifier("customize.look")
        .onAppear {
            if library.items.isEmpty { library.reload(model.engine) }
            measure()
        }
        .onChange(of: library.items) { _ in measure() }
        .onChange(of: photoItem) { item in
            guard let item else { return }
            busy = true
            Task {
                let data = try? await item.loadTransferable(type: Data.self)
                // Já no tamanho do fundo e fora da main: uma foto de 48 MP inteira travava a
                // tela e somava uns 190 MB.
                let side = AppBackdropRules.maxSide
                let image: UIImage? = await Task.detached(priority: .userInitiated) {
                    guard let data, let source = CGImageSourceCreateWithData(data as CFData, [kCGImageSourceShouldCache: false] as CFDictionary),
                          let scaled = CGImageSourceCreateThumbnailAtIndex(source, 0, [
                            kCGImageSourceCreateThumbnailFromImageAlways: true,
                            kCGImageSourceCreateThumbnailWithTransform: true,
                            kCGImageSourceThumbnailMaxPixelSize: side,
                          ] as CFDictionary) else { return nil }
                    return UIImage(cgImage: scaled)
                }.value
                await MainActor.run {
                    if let image, store.setImage(image) {} else { model.toast = AureaText.t("look_bg_failed") }
                    busy = false
                    photoItem = nil
                }
            }
        }
    }

    /// As importadas que cabem (abrir e medir cada família é rápido, mas não de graça: só ao abrir a tela).
    private func measure() {
        let families = AppAppearanceStore.importedFamilies(library.items)
        let ok = families.filter { store.choiceFits($0) }
        usable = ok
        skipped = families.count - ok.count
    }
}
