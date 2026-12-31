// ADICIONAR EFEITO SEM CAIXAS (31/12/2026): meia tela, com a prévia à vista. Tocar num
// efeito EXPERIMENTA na camada; "Usar" confirma, "Cancelar" tira. Trocar de efeito desfaz o
// anterior: fica sempre um único passo de desfazer. Par do Android: EffectMinBrowser.kt.
import SwiftUI

/// O efeito em experiência. Só desfaz o próprio passo: se algo mudou depois, ele fica.
@MainActor
final class EffectTrial: ObservableObject {
    @Published private(set) var ref: FxEffectRef?
    private var depth: UInt32 = 0
    private var added: Set<UInt32> = []

    private func undoSteps(_ model: AureaModel) -> UInt32 {
        model.commitPendingCommands()
        return model.engine.undoSteps
    }

    func revert(in model: AureaModel) {
        guard ref != nil else { return }
        ref = nil
        let ids = added
        added = []
        guard model.effects.contains(where: { ids.contains($0.effectId) }) else { return }
        if undoSteps(model) == depth {
            model.undo()
        } else {
            for id in ids where model.effects.contains(where: { $0.effectId == id }) { model.removeEffectWithUndo(id) }
        }
    }

    func start(_ entry: EffectCatalogItem, preset: Int, in model: AureaModel) {
        revert(in: model)
        let before = Set(model.effects.map(\.effectId))
        model.addEffectWithPreset(entry.typeId, preset: preset)
        added = Set(model.effects.map(\.effectId)).subtracting(before)
        depth = undoSteps(model)
        ref = added.isEmpty ? nil : FxEffectRef(entry.typeId, preset: preset)
    }

    /// Confirmado: o passo fica como está.
    func keep() { ref = nil; added = [] }
}

/// O que só faz sentido confirmado (IA ou retiming demorados): aplica direto, como antes.
func fxEffectTriesOut(_ typeId: UInt32) -> Bool {
    fxEffectToolOf(typeId) == nil && typeId != fxEffectTypeId("aurea.key.rotobrush")
}

struct EffectMinBrowser: View {
    @EnvironmentObject private var model: AureaModel
    @ObservedObject var trial: EffectTrial
    @ObservedObject var prefs: FxEffectPrefs
    let entries: [EffectCatalogItem]
    let recommended: [EffectCatalogItem]
    let recents: [EffectCatalogItem]
    let favorites: [EffectCatalogItem]
    let groups: [(group: FxEffectGroup, entries: [EffectCatalogItem])]
    let plugins: [EffectCatalogItem]
    let custom: [FxCustomCategory]
    @Binding var chips: [String]
    let startOnPlugins: Bool
    @Binding var selectTab: String?
    let scope: AnyView?
    let onTry: (EffectCatalogItem) -> Void
    let onDetail: ([EffectCatalogItem], Int) -> Void
    let onNewCategory: () -> Void
    let customPage: (FxCustomCategory) -> AnyView
    let onUse: () -> Void
    let onCancel: () -> Void

    @State private var tall = false
    @State private var tab: String?
    @State private var query = ""
    @State private var manage = false
    @State private var index: FxSearchIndex?
    @FocusState private var focused: Bool

    private static let forYou = "foryou", favoritesTab = "favorites", recentsTab = "recents", pluginsTab = "plugins", newTab = "new"

    private var searching: Bool { !chips.isEmpty || !query.trimmingCharacters(in: .whitespaces).isEmpty }
    private var entryIds: [UInt32] { entries.map(\.typeId) }

    var body: some View {
        GeometryReader { geometry in
            let size: CGSize = geometry.size
            let side: Bool = size.width > size.height && size.width >= 560
            let height: CGFloat = side ? size.height - 16 : size.height * (tall || searching || focused ? 0.9 : 0.54)
            ZStack(alignment: side ? .trailing : .bottom) {
                Color.clear.contentShape(Rectangle())
                    .onTapGesture { if trial.ref == nil { onCancel() } }
                    .accessibilityHidden(true)
                sheet(side: side)
                    .frame(width: side ? 400 : min(size.width, 620), height: height)
                    .background(face(side: side))
                    .padding(side ? 8 : 0)
            }
            .frame(width: size.width, height: size.height)
        }
        .onAppear { if startOnPlugins && tab == nil { tab = Self.pluginsTab; manage = true } }
        .onChange(of: selectTab) { next in
            guard let next else { return }
            tab = next
            selectTab = nil
        }
        .onChange(of: searching) { on in if on && index == nil { index = fxEffectSearchIndex(entries) } }
        .onChange(of: entryIds) { _ in if index != nil { index = fxEffectSearchIndex(entries) } }
        .accessibilityAction(.escape) { onCancel() }
    }

    /// O fundo da folha: engole o toque e, no celular em pé, desce até a borda da tela.
    @ViewBuilder private func face(side: Bool) -> some View {
        if side {
            RoundedRectangle(cornerRadius: 26).fill(AureaSkin.panel).onTapGesture {}
        } else {
            FxTopRoundedShape(radius: 26).fill(AureaSkin.panel).ignoresSafeArea(.container, edges: .bottom).onTapGesture {}
        }
    }

    private func sheet(side: Bool) -> some View {
        VStack(spacing: 0) {
            if side { Color.clear.frame(height: 8) } else { grip }
            searchLine
            if searching {
                AnyView(hits)
            } else {
                AnyView(browse)
            }
            trialBar
        }
        .accessibilityElement(children: .contain)
        .accessibilityIdentifier("effects.home")
    }

    private var grip: some View {
        Capsule().fill(AureaColors.muted.opacity(0.45)).frame(width: 34, height: 3.5)
            .frame(maxWidth: .infinity).frame(height: 20).contentShape(Rectangle())
            .gesture(DragGesture(minimumDistance: 6).onEnded { drag in
                let moved: CGFloat = drag.translation.height
                if moved < -24 {
                    withAnimation(.easeOut(duration: 0.2)) { tall = true }
                } else if moved > 24 {
                    if tall { withAnimation(.easeOut(duration: 0.2)) { tall = false } } else if trial.ref == nil { onCancel() }
                }
            })
            .accessibilityHidden(true)
    }

    // --- A busca ------------------------------------------------------------

    private func clearSearch() {
        query = ""
        chips = []
        focused = false
    }

    private var searchLine: some View {
        let hint: String = AureaText.t("amin_search_effect")
        return HStack(spacing: 0) {
            CupertinoGlyph.text(CupertinoGlyph.Search, size: 17, color: AureaColors.muted).padding(.trailing, 10)
            if !chips.isEmpty { chipRow }
            TextField("", text: $query, prompt: Text(chips.isEmpty ? hint : "").foregroundColor(AureaColors.muted))
                .font(.aurea(size: 14.5)).foregroundStyle(AureaColors.text)
                .textInputAutocapitalization(.never).autocorrectionDisabled()
                .textFieldStyle(.plain).tint(AureaSkin.brand).focused($focused).submitLabel(.search)
                .onSubmit { focused = false }
                .accessibilityLabel(hint)
                .accessibilityIdentifier("effects.search.field")
            Button { if searching { clearSearch() } else { onCancel() } } label: {
                CupertinoGlyph.text(CupertinoGlyph.Xmark, size: 16, color: AureaColors.text)
                    .frame(width: 44, height: 44).contentShape(Rectangle())
            }
            .buttonStyle(AureaPressStyle())
            .accessibilityLabel(AureaText.t("common_close"))
            .accessibilityIdentifier("effects.close")
        }
        .padding(.leading, 20).padding(.trailing, 8).frame(height: 46)
    }

    private var chipRow: some View {
        ScrollView(.horizontal, showsIndicators: false) {
            HStack(spacing: 10) {
                ForEach(chips, id: \.self) { tag in
                    let label: String = AureaText.t(fxEffectTagLabelKey(tag))
                    Button { chips.removeAll { $0 == tag } } label: {
                        Text(label + "  ×").font(minFont(true, 13.5)).foregroundStyle(AureaSkin.brand).lineLimit(1).fixedSize()
                            .frame(minHeight: 44).contentShape(Rectangle())
                    }
                    .buttonStyle(AureaPressStyle(shrink: 0.96))
                    .accessibilityLabel(AureaText.t("om_fx_search_tag_remove", label))
                    .accessibilityIdentifier("effects.search.chip." + tag)
                }
            }
            .padding(.trailing, 10)
        }
        .frame(maxWidth: 170).fixedSize(horizontal: true, vertical: false)
    }

    private var hits: some View {
        let labels = fxTagLabels()
        let tags: [String] = fxMatchingTags(labels, query, exclude: chips)
        let found: [EffectCatalogItem] = index.map { fxSearchResults(entries, index: $0, query: query, chips: chips) } ?? []
        return VStack(spacing: 0) {
            if !tags.isEmpty {
                MinTabs(tabs: tags.map { tag in
                    MinTab(id: tag, label: "#" + AureaText.t(fxEffectTagLabelKey(tag)), tag: "effects.search.tag." + tag)
                }, selected: nil, size: 13, onTab: { chips.append($0) })
            }
            grid(found, empty: index == nil ? nil : "effect_empty_search")
        }
    }

    // --- As categorias --------------------------------------------------------

    private var tabs: [MinTab] {
        var out: [MinTab] = [MinTab(id: Self.forYou, label: AureaText.t("social_all"), tag: "effects.category.foryou")]
        if !favorites.isEmpty { out.append(MinTab(id: Self.favoritesTab, label: AureaText.t("amin_favorites"), tag: "effects.category.favorites")) }
        if !recents.isEmpty { out.append(MinTab(id: Self.recentsTab, label: AureaText.t("amin_recents"), tag: "effects.category.recents")) }
        for category in custom { out.append(MinTab(id: category.id, label: category.name, tag: "effects.category." + category.id)) }
        for item in groups where item.group != .plugins && !item.entries.isEmpty {
            out.append(MinTab(id: item.group.id, label: item.group.label, tag: "effects.category." + item.group.id))
        }
        out.append(MinTab(id: Self.pluginsTab, label: AureaText.t("fxui_group_plugins"), tag: "effects.plugins"))
        out.append(MinTab(id: Self.newTab, label: "+ " + AureaText.t("amin_new_category"), tag: "effects.category.new"))
        return out
    }

    private var browse: some View {
        let all: [MinTab] = tabs
        let now: String = all.first { $0.id == tab }?.id ?? Self.forYou
        return VStack(spacing: 0) {
            MinTabs(tabs: all, selected: now, onTab: { id in if id == Self.newTab { onNewCategory() } else { tab = id } })
            if let scope { scope }
            AnyView(page(now)).id(now).frame(maxWidth: .infinity, maxHeight: .infinity)
        }
    }

    @ViewBuilder private func page(_ now: String) -> some View {
        if let own = custom.first(where: { $0.id == now }) {
            customPage(own)
        } else if now == Self.pluginsTab {
            if manage || plugins.isEmpty { PluginManagerView() } else { grid(plugins, empty: nil, manageRow: true) }
        } else if now == Self.forYou {
            grid(recommended, empty: "effect_empty_category")
        } else if now == Self.favoritesTab {
            grid(favorites, empty: "effect_empty_category")
        } else if now == Self.recentsTab {
            grid(recents, empty: "effect_empty_category")
        } else {
            grid(groups.first { $0.group.id == now }?.entries ?? [], empty: "effect_empty_category")
        }
    }

    private func grid(_ list: [EffectCatalogItem], empty: String?, manageRow: Bool = false) -> some View {
        EffectMinGrid(entries: fxDistinctEffects(list), store: model.effectPreviews, chosen: trial.ref?.typeId, empty: empty,
                      onManage: manageRow ? { manage = true } : nil,
                      onTry: { focused = false; onTry($0) }, onDetail: { list, at in focused = false; onDetail(list, at) })
    }

    // --- Cancelar · favorito e detalhes · Usar --------------------------------

    private var trialBar: some View {
        HStack(spacing: 0) {
            Button(action: onCancel) {
                Text(AureaText.t("common_cancel")).font(minFont(false, 14.5)).foregroundStyle(AureaColors.muted).lineLimit(1)
                    .frame(minHeight: 44).contentShape(Rectangle())
            }
            .buttonStyle(AureaPressStyle(shrink: 0.96))
            .accessibilityIdentifier("effects.trial.cancel")
            Spacer(minLength: 8)
            if let ref = trial.ref {
                let favorite: Bool = prefs.isFavorite(ref)
                barIcon(favorite ? CupertinoGlyph.StarFill : CupertinoGlyph.Star, favorite ? "amin_unfavorite" : "amin_favorite",
                        "effects.trial.favorite") { prefs.toggleFavorite(ref) }
                barIcon(CupertinoGlyph.InfoCircle, "amin_details", "effects.trial.details") {
                    if let entry = entries.first(where: { $0.typeId == ref.typeId }) { onDetail([entry], 0) }
                }
                .padding(.trailing, 8)
            }
            Button(action: onUse) {
                Text(AureaText.t("amin_use")).font(.aurea(size: 14.5, weight: .bold)).foregroundStyle(AureaColors.onAction).lineLimit(1)
                    .padding(.horizontal, 24).frame(minWidth: 100).frame(height: 40)
                    .background(AureaSkin.brand, in: Capsule())
                    .contentShape(Rectangle())
            }
            .buttonStyle(AureaPressStyle(shrink: 0.96))
            .disabled(trial.ref == nil)
            .opacity(trial.ref == nil ? 0.35 : 1)
            .accessibilityIdentifier("effects.trial.use")
        }
        .padding(.horizontal, 20).frame(height: 58)
    }

    private func barIcon(_ glyph: Character, _ key: String, _ tag: String, _ action: @escaping () -> Void) -> some View {
        Button(action: action) {
            CupertinoGlyph.text(glyph, size: 20, color: AureaColors.text).frame(width: 44, height: 44).contentShape(Rectangle())
        }
        .buttonStyle(AureaPressStyle())
        .accessibilityLabel(AureaText.t(key))
        .accessibilityIdentifier(tag)
    }
}

/// A grade: miniatura, nome e a bolinha no que está em experiência. Toque experimenta; segurar abre os detalhes.
private struct EffectMinGrid: View {
    @Environment(\.fxNullEffectScope) private var nullScope
    let entries: [EffectCatalogItem]
    let store: EffectPreviewStore
    let chosen: UInt32?
    let empty: String?
    let onManage: (() -> Void)?
    let onTry: (EffectCatalogItem) -> Void
    let onDetail: ([EffectCatalogItem], Int) -> Void
    @State private var scrolling = false

    var body: some View {
        ScrollView(.vertical) {
            VStack(spacing: 0) {
                if let onManage {
                    Button(action: onManage) {
                        Text(AureaText.t("amin_manage_plugins")).font(minFont(true, 13)).foregroundStyle(AureaSkin.brand)
                            .frame(maxWidth: .infinity, minHeight: 44, alignment: .leading).contentShape(Rectangle())
                    }
                    .buttonStyle(AureaPressStyle(shrink: 0.98))
                    .accessibilityIdentifier("effects.plugins.manage")
                }
                if entries.isEmpty, let empty {
                    Text(AureaText.t(empty)).font(minFont(false, 13.5)).foregroundStyle(AureaColors.muted)
                        .multilineTextAlignment(.center).frame(maxWidth: .infinity).padding(.vertical, 28)
                }
                LazyVGrid(columns: [GridItem(.adaptive(minimum: 100), spacing: 10)], spacing: 8) {
                    ForEach(Array(entries.enumerated()), id: \.element.typeId) { at, entry in
                        cell(entry, at: at)
                    }
                }
            }
            .padding(.horizontal, 20).padding(.top, 4).padding(.bottom, 10)
        }
        .scrollDismissesKeyboard(.immediately)
        .observeFxScrolling($scrolling)
        .environment(\.fxThumbnailWork, !scrolling)
        .accessibilityElement(children: .contain)
        .accessibilityIdentifier("effects.grid")
    }

    private func cell(_ entry: EffectCatalogItem, at: Int) -> some View {
        let name: String = fxPickerEntryName(entry)
        let on: Bool = entry.typeId == chosen
        let allowed: Bool = nullScope?.contains(entry.typeId) != false
        return VStack(spacing: 0) {
            Color.clear.aspectRatio(1.57, contentMode: .fit)
                .overlay { FxAfterThumb(entry: entry, store: store, generate: allowed) }
                .clipShape(RoundedRectangle(cornerRadius: 12))
                .overlay(alignment: .topTrailing) { FxEffectBadge(entry: entry).padding(4) }
            Text(name).font(minFont(on, 12)).foregroundStyle(minInk(on)).lineLimit(1).truncationMode(.tail).padding(.top, 5)
            MinDot(on: on).padding(.top, 3)
        }
        .opacity(allowed ? 1 : 0.35)
        .contentShape(Rectangle())
        .onTapGesture { if allowed { onTry(entry) } }
        .onLongPressGesture(minimumDuration: 0.4) { onDetail(entries, at) }
        .accessibilityElement(children: .ignore)
        .accessibilityLabel(name)
        .accessibilityHint(allowed ? "" : AureaText.t("fx_browser_null_unavailable"))
        .accessibilityAddTraits(on ? [.isButton, .isSelected] : .isButton)
        .accessibilityAction { if allowed { onTry(entry) } }
        .accessibilityAction(named: AureaText.t("amin_details")) { onDetail(entries, at) }
        .accessibilityIdentifier("effects.card." + fxEffectCardId(entry.typeId))
    }
}
