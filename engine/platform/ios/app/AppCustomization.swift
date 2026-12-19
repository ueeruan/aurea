import SwiftUI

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

    /// A barra de adicionar de hoje: os nomes de `ShellAddCategories` e Legendas depois de Elemento.
    static let addBarDefault = ["Shape", "Media", "Audio", "Text", "Element", "Captions", "TextPresets", "Model3D", "Draw", "Vector"]
    /// A grade da camada (`LayerSlot.rawValue`) numa ordem que contém a de todos os tipos de `LayerPanelSpec.of`.
    static let layerToolsDefault = ["colorFill", "live2d", "ungroup", "borderShadow", "environment", "blendOpacity", "mask", "moveTransform", "motionSculpt",
                                    "edit", "presets", "cutTransition", "effects", "lyricEdits"]
    /// A barra de reprodução de hoje.
    /// 18/12: a qualidade do preview em tempo real fica depois do ↷ (par do Android).
    static let transportDefault = ["undo", "redo", "quality", "previous", "play", "next", "marker", "copyPaste", "viewModes"]
    /// UI v2 (19/12/2026, imagem do dono): os sete botões dela mais o marcador das batidas, que o
    /// dono pediu de volta. Só a qualidade começa escondida; ela mora nos Ajustes e volta em
    /// Ajustes › Personalizar o app. Par do AppCustomization.kt.
    static let transportAmHidden: Set<String> = ["quality"]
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
            if id == "Captions" {
                return CustomItem(id: id, label: AureaText.t("panel_legendas")) { c in
                    AnyView(CupertinoGlyph.text(CupertinoGlyph.CaptionsBubble, size: 20, color: c))
                }
            }
            guard let index = ShellAddCategories.index(named: id) else { return nil }
            return CustomItem(id: id, label: AureaText.t(ShellAddCategories.all[index].0)) { c in
                AnyView(AddBarIcon(category: index, size: 20, color: c))
            }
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
