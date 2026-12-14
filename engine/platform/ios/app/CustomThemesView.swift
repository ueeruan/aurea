// =============================================================================
//  Aurea / platform / ios / app / CustomThemesView.swift
//
//  F13 (1.2.0): Ajustes › Geral › Tema › Temas personalizados (par do
//  CustomThemesScreen.kt do Android: mesmos textos, ids de acessibilidade,
//  regras de contraste e formato .aureatheme). Criar, editar, renomear, apagar,
//  trocar, exportar e importar temas próprios; o editor mostra a prévia ao vivo,
//  confere o contraste e oferece "Ajustar contraste". Temas para todos.
//
//  Diferença do sistema (não do desenho): no iOS trocar o tema reconstrói a raiz
//  (`.id(model.themeIdentity)`), então aplicar um tema fecha estas telas e volta
//  à Home já pintada — como os temas prontos já faziam aqui.
// =============================================================================
import SwiftUI
import PhotosUI
import UniformTypeIdentifiers

/// Bolinha do tema: o fundo da base, a primária no meio e a secundária no canto.
struct CustomThemeSwatch: View {
    let theme: CustomTheme
    let size: CGFloat
    let selected: Bool

    var body: some View {
        ZStack {
            Circle().fill(AureaPalette.of(theme.base).background)
            Circle().fill(Color(hex: ThemeContrast.opaque(theme.primary))).frame(width: size * 0.41, height: size * 0.41)
            Circle().fill(Color(hex: ThemeContrast.opaque(theme.secondary))).frame(width: size * 0.23, height: size * 0.23)
                .frame(maxWidth: .infinity, maxHeight: .infinity, alignment: .bottomTrailing)
                .padding(size * 0.12)
            Circle().strokeBorder(selected ? AureaColors.lightAccentInk : AureaColors.lightDivider, lineWidth: selected ? 3 : 1)
        }
        .frame(width: size, height: size)
        .accessibilityHidden(true)
    }
}

/// Um pedido de edição: o tema e se é novo (o editor abre por `fullScreenCover(item:)`).
private struct ThemeEditRequest: Identifiable {
    let theme: CustomTheme
    let isNew: Bool
    var id: String { theme.id }
}

// MARK: - Peças da gaveta (as mesmas medidas dos Ajustes)

private func themeGroupHeader(_ key: String) -> some View {
    Text(AureaText.t(key)).font(.aurea(size: 11, weight: .semibold)).foregroundStyle(AureaColors.lightTextMuted)
        .padding(.horizontal, 15).accessibilityAddTraits(.isHeader)
        .frame(maxWidth: .infinity, alignment: .leading)
}
private func themeCard<Content: View>(@ViewBuilder _ content: () -> Content) -> some View {
    VStack(alignment: .leading, spacing: 0, content: content)
        .frame(maxWidth: .infinity, alignment: .leading)
        .background(AureaColors.lightSurfaceAlt, in: RoundedRectangle(cornerRadius: 14))
}
private var themeDivider: some View {
    Rectangle().fill(AureaColors.lightDivider).frame(height: 1).padding(.leading, 15)
}
private func themeNote(_ text: String) -> some View {
    Text(text).font(OmegaHomeType.drawerNote).foregroundStyle(AureaColors.lightTextMuted)
        .frame(maxWidth: .infinity, alignment: .leading).padding(.horizontal, 15).padding(.top, 4).padding(.bottom, 10)
}
private func themeHeader(_ key: String, tag: String, onBack: @escaping () -> Void) -> some View {
    HStack(spacing: 10) {
        Text(AureaText.t(key)).font(.aurea(size: 23, weight: .bold)).foregroundStyle(AureaColors.lightText)
            .frame(maxWidth: .infinity, alignment: .leading)
            .accessibilityAddTraits(.isHeader).accessibilityIdentifier(tag)
        Button(action: onBack) {
            CupertinoGlyph.text(CupertinoGlyph.ChevronBack, size: 16, color: AureaColors.lightText)
                .frame(width: 44, height: 44)
                .background(AureaColors.lightSurfaceAlt, in: RoundedRectangle(cornerRadius: 12))
        }
        .buttonStyle(.plain)
        .accessibilityLabel(AureaText.t("common_back"))
        .accessibilityIdentifier("\(tag).close")
    }
    .padding(.horizontal, 14).padding(.vertical, 8)
}
/// Aviso curto no pé da tela (o toast do app fica atrás da tela cheia).
private func themeNotice(_ text: String?) -> some View {
    VStack {
        Spacer()
        if let text {
            Text(text).font(.aurea(size: 13, weight: .semibold)).foregroundStyle(AureaColors.lightText)
                .multilineTextAlignment(.center)
                .padding(.horizontal, 16).padding(.vertical, 10)
                .background(AureaColors.lightDialog, in: Capsule())
                .padding(.bottom, 24).padding(.horizontal, 20)
                .accessibilityAddTraits(.updatesFrequently)
                .transition(.opacity)
        }
    }
    .allowsHitTesting(false)
}

// MARK: - Lista

/// 1.2.0: telas da gaveta de Ajustes que precisam dela aberta enquanto um seletor do
/// sistema roda (par do `HomeDrawerHold` do Android).
enum HomeDrawerHold {
    static var count = 0
}

struct CustomThemesView: View {
    @ObservedObject var model: AureaModel
    let onClose: () -> Void
    @ObservedObject private var store = CustomThemeStore.shared
    @State private var editing: ThemeEditRequest?
    @State private var renaming: CustomTheme?
    @State private var deleting: CustomTheme?
    @State private var menuFor: String?
    @State private var importing = false
    @State private var shareFile: SharedProjectFile?
    @State private var notice: String?

    var body: some View {
        content
            .onAppear { HomeDrawerHold.count += 1 }
            .onDisappear { HomeDrawerHold.count = max(0, HomeDrawerHold.count - 1) }
    }

    @ViewBuilder private var content: some View {
        VStack(spacing: 0) {
            themeHeader("theme_custom_title", tag: "settings.theme.custom.header", onBack: onClose)
            ScrollView {
                VStack(alignment: .leading, spacing: 16) {
                    themeNote(AureaText.t("theme_custom_intro"))
                    VStack(alignment: .leading, spacing: 6) {
                        themeGroupHeader("theme_custom_mine")
                        themeCard {
                            if store.themes.isEmpty { themeNote(AureaText.t("theme_custom_empty")) }
                            ForEach(Array(store.themes.enumerated()), id: \.element.id) { index, theme in
                                if index > 0 { themeDivider }
                                row(theme)
                            }
                        }
                    }
                    themeCard {
                        actionRow(CupertinoGlyph.Plus, "theme_custom_create", tag: "settings.theme.create") { create() }
                        themeDivider
                        actionRow(CupertinoGlyph.ArrowDownToLine, "theme_custom_import", tag: "settings.theme.import") { importing = true }
                    }
                }
                .padding(.horizontal, 12).padding(.vertical, 10)
            }
        }
        .background(AureaColors.homeDrawer.ignoresSafeArea())
        .overlay { themeNotice(notice).animation(.easeInOut(duration: 0.2), value: notice) }
        .overlay {
            if let theme = renaming {
                AureaNamePrompt(title: AureaText.t("common_rename"), initial: theme.name,
                                onConfirm: { store.rename(theme.id, to: $0) }, onDismiss: { renaming = nil })
            }
            if let theme = deleting {
                AureaAlert(title: AureaText.t("theme_custom_delete_title"), message: AureaText.t("theme_custom_delete_message"),
                           confirmLabel: AureaText.t("common_delete"), destructive: true,
                           onConfirm: {
                               deleting = nil
                               if let base = store.delete(theme.id) { model.setTheme(base) }
                           },
                           onDismiss: { deleting = nil })
            }
        }
        .fullScreenCover(item: $editing) { request in
            CustomThemeEditorView(model: model, initial: request.theme, isNew: request.isNew) { editing = nil }
                .environmentObject(model)
        }
        .sheet(isPresented: $importing) {
            ThemeDocumentPicker { url in
                importing = false
                if let url { importTheme(url) }
            }
        }
        .sheet(item: $shareFile) { file in ProjectFileShareSheet(url: file.url) }
        .accessibilityIdentifier("settings.theme.custom.screen")
    }

    private func row(_ theme: CustomTheme) -> some View {
        let on = theme.themeId == model.themeId
        return HStack(spacing: 12) {
            Button { model.setTheme(theme.themeId) } label: {
                HStack(spacing: 12) {
                    CustomThemeSwatch(theme: theme, size: 38, selected: on)
                    VStack(alignment: .leading, spacing: 1) {
                        Text(theme.name).font(OmegaHomeType.drawerLabel).foregroundStyle(AureaColors.lightText).lineLimit(1)
                        if on {
                            Text(AureaText.t("theme_custom_in_use")).font(OmegaHomeType.drawerNote).foregroundStyle(AureaColors.lightAccentInk)
                        }
                    }.frame(maxWidth: .infinity, alignment: .leading)
                }
                .frame(minHeight: 56).contentShape(Rectangle())
            }
            .buttonStyle(AureaPressStyle(shrink: 1))
            .accessibilityElement(children: .combine)
            .accessibilityAddTraits(on ? .isSelected : [])
            .accessibilityIdentifier("settings.theme.item.\(theme.id)")
            Button { menuFor = theme.id } label: {
                CupertinoGlyph.text(CupertinoGlyph.Ellipsis, size: 18, color: AureaColors.lightTextMuted)
                    .frame(width: 48, height: 48).contentShape(Rectangle())
            }
            .buttonStyle(.plain)
            .accessibilityLabel(AureaText.t("theme_custom_more", theme.name))
            .accessibilityIdentifier("settings.theme.item.\(theme.id).more")
            .aureaAnchoredMenu(isPresented: Binding(get: { menuFor == theme.id }, set: { if !$0 { menuFor = nil } }),
                               alignEnd: true, tag: "settings.theme.item.\(theme.id).menu") {
                [
                    .item(AureaText.t("theme_custom_edit"), glyph: CupertinoGlyph.Paintbrush, tag: "settings.theme.item.edit") {
                        menuFor = nil; editing = ThemeEditRequest(theme: theme, isNew: false)
                    },
                    .item(AureaText.t("common_rename"), glyph: CupertinoGlyph.Pencil, tag: "settings.theme.item.rename") {
                        menuFor = nil; renaming = theme
                    },
                    .item(AureaText.t("theme_custom_export"), glyph: CupertinoGlyph.SquareArrowUp, tag: "settings.theme.item.export") {
                        menuFor = nil; export(theme)
                    },
                    .item(AureaText.t("common_delete"), glyph: CupertinoGlyph.Trash, destructive: true, tag: "settings.theme.item.delete") {
                        menuFor = nil; deleting = theme
                    },
                ]
            }
        }
        .padding(.leading, 15)
    }

    private func actionRow(_ glyph: Character, _ key: String, tag: String, action: @escaping () -> Void) -> some View {
        Button(action: action) {
            HStack(spacing: 10) {
                CupertinoGlyph.text(glyph, size: 22, color: AureaColors.lightText).frame(width: 38, height: 38)
                Text(AureaText.t(key)).font(OmegaHomeType.drawerLabel).foregroundStyle(AureaColors.lightText)
                    .frame(maxWidth: .infinity, alignment: .leading)
            }.padding(.horizontal, 15).padding(.vertical, 3).frame(minHeight: 44).contentShape(Rectangle())
        }
        .buttonStyle(AureaPressStyle(shrink: 1))
        .accessibilityIdentifier(tag)
    }

    /// Tema novo: nasce com as cores do tema em uso (ou da base do tema próprio em uso).
    private func create() {
        let current = AureaTheme.palette.id
        let base = AureaPalette.all.first { $0.id == current } ?? store.find(current).map { AureaPalette.of($0.base) } ?? .amoled
        let theme = CustomTheme(id: CustomThemeCodec.newId(taken: store.takenIds), name: AureaText.t("theme_custom_default_name"),
                                base: base.id, primary: base.accent.aureaArgb, secondary: base.brand.aureaArgb)
        editing = ThemeEditRequest(theme: theme, isNew: true)
    }

    private func export(_ theme: CustomTheme) {
        Task {
            let url = await Task.detached(priority: .userInitiated) { CustomThemeStore.shared.exportFile(theme) }.value
            if let url { shareFile = SharedProjectFile(url: url) } else { show(AureaText.t("theme_custom_export_failed")) }
        }
    }

    private func importTheme(_ url: URL) {
        let fallback = AureaText.t("theme_custom_default_name")
        let taken = store.takenIds
        Task {
            // Ler, decodificar e regravar a imagem fora da linha principal; guardar na principal.
            let prepared = await Task.detached(priority: .userInitiated) {
                CustomThemeStore.shared.prepareImport(url, taken: taken, fallbackName: fallback)
            }.value
            guard let prepared else { show(AureaText.t("theme_custom_import_failed")); return }
            let saved = store.save(prepared.theme)
            var text = AureaText.t("theme_custom_imported", saved.name)
            if prepared.adjusted { text += " " + AureaText.t("theme_custom_fixed") }
            show(text)
        }
    }

    private func show(_ text: String) {
        notice = text
        DispatchQueue.main.asyncAfter(deadline: .now() + 3) { if notice == text { notice = nil } }
    }
}

// MARK: - Editor

/// O editor de um tema (novo ou existente). Nada muda no app até Salvar.
struct CustomThemeEditorView: View {
    @ObservedObject var model: AureaModel
    let initial: CustomTheme
    let isNew: Bool
    let onDone: () -> Void
    @ObservedObject private var store = CustomThemeStore.shared
    @State private var draft: CustomTheme
    /// Tema novo com as cores da base: trocar a base leva as cores junto até a pessoa mexer nelas.
    @State private var colorsTouched: Bool
    @State private var picker: ColorSheetRequest?
    @State private var photoItem: PhotosPickerItem?
    @State private var preview: UIImage?
    @State private var notice: String?
    @FocusState private var nameFocused: Bool

    init(model: AureaModel, initial: CustomTheme, isNew: Bool, onDone: @escaping () -> Void) {
        self.model = model
        self.initial = initial
        self.isNew = isNew
        self.onDone = onDone
        _draft = State(initialValue: initial)
        _colorsTouched = State(initialValue: !isNew)
    }

    private var checks: [ThemeContrast.Check] { ThemeContrast.evaluate(draft.contrastInput()) }

    var body: some View {
        VStack(spacing: 0) {
            themeHeader(isNew ? "theme_custom_new" : "theme_custom_edit", tag: "settings.theme.editor.header", onBack: cancel)
            ScrollView {
                VStack(alignment: .leading, spacing: 16) {
                    VStack(alignment: .leading, spacing: 6) {
                        themeGroupHeader("theme_custom_preview")
                        ThemePreviewCard(theme: draft, image: draft.image == nil ? nil : preview)
                    }
                    VStack(alignment: .leading, spacing: 6) {
                        themeGroupHeader("theme_custom_name")
                        AureaDialogField(text: $draft.name, placeholder: AureaText.t("theme_custom_default_name"),
                                         tag: "settings.theme.editor.name", focus: $nameFocused) { nameFocused = false }
                            .onChange(of: draft.name) { name in
                                if name.count > CustomThemeCodec.maxName { draft.name = String(name.prefix(CustomThemeCodec.maxName)) }
                            }
                    }
                    VStack(alignment: .leading, spacing: 6) {
                        themeGroupHeader("theme_custom_base")
                        themeCard { basePicker }
                    }
                    VStack(alignment: .leading, spacing: 6) {
                        themeGroupHeader("theme_custom_colors")
                        themeCard {
                            colorRow("theme_custom_primary", note: "theme_custom_primary_note", argb: draft.primary,
                                     tag: "settings.theme.editor.primary") { pick(primary: true) }
                            themeDivider
                            colorRow("theme_custom_secondary", note: "theme_custom_secondary_note", argb: draft.secondary,
                                     tag: "settings.theme.editor.secondary") { pick(primary: false) }
                        }
                    }
                    VStack(alignment: .leading, spacing: 6) {
                        themeGroupHeader("theme_custom_image")
                        themeCard { imageSection }
                    }
                    VStack(alignment: .leading, spacing: 6) {
                        themeGroupHeader("theme_custom_contrast")
                        themeCard { contrastSection }
                    }
                }
                .padding(.horizontal, 12).padding(.vertical, 10)
            }
            HStack(spacing: 10) {
                Button(action: cancel) {
                    Text(AureaText.t("common_cancel")).font(OmegaHomeType.drawerLabel).foregroundStyle(AureaColors.lightText)
                        .frame(maxWidth: .infinity, minHeight: 48)
                        .background(AureaColors.lightSurfaceAlt, in: RoundedRectangle(cornerRadius: 12))
                }
                .buttonStyle(AureaPressStyle())
                .accessibilityIdentifier("settings.theme.editor.cancel")
                Button(action: save) {
                    Text(AureaText.t("common_save")).font(OmegaHomeType.drawerLabel).foregroundStyle(AureaColors.lightOnInk)
                        .frame(maxWidth: .infinity, minHeight: 48)
                        .background(AureaColors.lightInk, in: RoundedRectangle(cornerRadius: 12))
                }
                .buttonStyle(AureaPressStyle())
                .accessibilityIdentifier("settings.theme.editor.save")
            }
            .padding(.horizontal, 12).padding(.vertical, 10)
        }
        .background(AureaColors.homeDrawer.ignoresSafeArea())
        .overlay { themeNotice(notice).animation(.easeInOut(duration: 0.2), value: notice) }
        .task(id: draft.image) { await loadPreview() }
        .onChange(of: photoItem) { item in
            guard let item else { return }
            photoItem = nil
            Task { await usePhoto(item) }
        }
        .sheet(item: $picker) { request in
            ColorPickerSheet(request: request) {
                guard picker?.id == request.id else { return }
                picker = nil; request.onDone()
            }
            .environmentObject(model)
            .presentationDetents([.height(560)])
            .presentationDragIndicator(.hidden).interactiveDismissDisabled()
        }
        .accessibilityIdentifier("settings.theme.editor")
    }

    // MARK: seções

    private var basePicker: some View {
        ScrollView(.horizontal, showsIndicators: false) {
            HStack(spacing: 12) {
                ForEach(AureaPalette.all) { palette in
                    let on = palette.id == draft.base
                    Button {
                        draft.base = palette.id
                        if !colorsTouched { draft.primary = palette.accent.aureaArgb; draft.secondary = palette.brand.aureaArgb }
                    } label: {
                        VStack(spacing: 4) {
                            ZStack {
                                Circle().fill(palette.background)
                                Circle().fill(palette.accent).frame(width: 16, height: 16)
                                Circle().strokeBorder(on ? AureaColors.lightAccentInk : AureaColors.lightDivider, lineWidth: on ? 3 : 1)
                            }.frame(width: 40, height: 40)
                            Text(AureaText.t("theme_" + palette.id)).font(.aurea(size: 10, weight: on ? .bold : .regular))
                                .foregroundStyle(on ? AureaColors.lightText : AureaColors.lightTextMuted).lineLimit(1)
                        }.frame(width: 56)
                    }
                    .buttonStyle(.plain)
                    .accessibilityLabel(AureaText.t("theme_" + palette.id))
                    .accessibilityAddTraits(on ? .isSelected : [])
                    .accessibilityIdentifier("settings.theme.editor.base.\(palette.id)")
                }
            }.padding(12)
        }
    }

    private func colorRow(_ key: String, note: String, argb: UInt32, tag: String, action: @escaping () -> Void) -> some View {
        let code = CustomThemeCodec.hex(argb)
        return Button(action: action) {
            HStack(spacing: 8) {
                VStack(alignment: .leading, spacing: 1) {
                    Text(AureaText.t(key)).font(OmegaHomeType.drawerLabel).foregroundStyle(AureaColors.lightText)
                    Text(AureaText.t(note)).font(OmegaHomeType.drawerNote).foregroundStyle(AureaColors.lightTextMuted)
                }.frame(maxWidth: .infinity, alignment: .leading)
                Text(code).font(OmegaHomeType.drawerNote).foregroundStyle(AureaColors.lightTextMuted)
                RoundedRectangle(cornerRadius: 6).fill(Color(hex: ThemeContrast.opaque(argb)))
                    .overlay(RoundedRectangle(cornerRadius: 6).stroke(AureaColors.lightDivider, lineWidth: 1))
                    .frame(width: 30, height: 30)
            }
            .padding(.horizontal, 15).padding(.vertical, 8).frame(minHeight: 44).contentShape(Rectangle())
        }
        .buttonStyle(AureaPressStyle(shrink: 1))
        .accessibilityElement(children: .ignore)
        .accessibilityLabel("\(AureaText.t(key)), \(code)")
        .accessibilityAddTraits(.isButton)
        .accessibilityIdentifier(tag)
    }

    @ViewBuilder private var imageSection: some View {
        PhotosPicker(selection: $photoItem, matching: .images) {
            HStack(spacing: 0) {
                Text(AureaText.t(draft.image == nil ? "theme_custom_image_pick" : "theme_custom_image_change"))
                    .font(OmegaHomeType.drawerLabel).foregroundStyle(AureaColors.lightText)
                    .frame(maxWidth: .infinity, alignment: .leading)
                CupertinoGlyph.text(CupertinoGlyph.ChevronRight, size: 14, color: AureaColors.lightTextMuted).mirrorsInRtl()
            }
            .padding(.horizontal, 15).padding(.vertical, 6).frame(minHeight: 44).contentShape(Rectangle())
        }
        .buttonStyle(AureaPressStyle(shrink: 1))
        .accessibilityIdentifier("settings.theme.editor.image")
        if draft.image != nil {
            themeDivider
            Button {
                dropPending(draft.image)
                draft.image = nil; draft.imageTone = nil
            } label: {
                Text(AureaText.t("theme_custom_image_remove")).font(OmegaHomeType.drawerLabel).foregroundStyle(AureaColors.lightDanger)
                    .frame(maxWidth: .infinity, minHeight: 44, alignment: .leading).padding(.horizontal, 15).contentShape(Rectangle())
            }
            .buttonStyle(AureaPressStyle(shrink: 1))
            .accessibilityIdentifier("settings.theme.editor.image.remove")
            themeDivider
            sliderRow("theme_custom_blur", value: draft.blur, max: CustomThemeCodec.maxBlur, text: "\(draft.blur)",
                      tag: "settings.theme.editor.blur") { draft.blur = $0 }
            themeDivider
            sliderRow("theme_custom_dim", value: draft.dim, max: ThemeContrast.maxDim, text: "\(draft.dim)%",
                      tag: "settings.theme.editor.dim") { draft.dim = $0 }
        }
        themeNote(AureaText.t("theme_custom_image_note"))
    }

    private func sliderRow(_ key: String, value: Int, max: Int, text: String, tag: String, set: @escaping (Int) -> Void) -> some View {
        VStack(alignment: .leading, spacing: 4) {
            HStack {
                Text(AureaText.t(key)).font(OmegaHomeType.drawerLabel).foregroundStyle(AureaColors.lightText)
                    .frame(maxWidth: .infinity, alignment: .leading)
                Text(text).font(OmegaHomeType.drawerNote).foregroundStyle(AureaColors.lightTextMuted)
            }
            AureaSlider(value: Float(value), min: 0, max: Float(max), step: 1, identifier: tag,
                        accessibilityLabel: AureaText.t(key), accessibilityValue: text,
                        onBegin: {}, onValue: { set(Swift.min(Swift.max(Int($0.rounded()), 0), max)) }, onEnd: {})
        }
        .padding(.horizontal, 15).padding(.vertical, 8)
    }

    @ViewBuilder private var contrastSection: some View {
        let failing = checks.filter { !$0.ok }
        VStack(alignment: .leading, spacing: 6) {
            if failing.isEmpty {
                HStack(spacing: 8) {
                    CupertinoGlyph.text(CupertinoGlyph.CheckmarkCircleFill, size: 16, color: AureaColors.success)
                    Text(AureaText.t("theme_custom_contrast_ok")).font(OmegaHomeType.drawerLabel).foregroundStyle(AureaColors.lightText)
                }
            } else {
                HStack(alignment: .top, spacing: 8) {
                    CupertinoGlyph.text(CupertinoGlyph.ExclamationmarkTriangle, size: 16, color: AureaColors.warning)
                    Text(AureaText.t("theme_custom_contrast_warn")).font(OmegaHomeType.drawerLabel).foregroundStyle(AureaColors.lightText)
                }
                ForEach(failing, id: \.id) { check in
                    let ratio = String(format: "%.1f", locale: model.language.uiLocale, ThemeContrast.display(check.ratio))
                    let target = String(format: "%.1f", locale: model.language.uiLocale, check.target)
                    VStack(alignment: .leading, spacing: 1) {
                        Text(AureaText.t(Self.checkKey(check.id))).font(OmegaHomeType.drawerLabel).foregroundStyle(AureaColors.lightText)
                        Text(AureaText.t("theme_custom_ratio", ratio, target)).font(OmegaHomeType.drawerNote).foregroundStyle(AureaColors.lightTextMuted)
                    }
                    .padding(.leading, 24)
                    .accessibilityElement(children: .combine)
                }
            }
        }
        .padding(.horizontal, 15).padding(.vertical, 10)
        .frame(maxWidth: .infinity, alignment: .leading)
        .accessibilityIdentifier("settings.theme.editor.contrast")
        if !failing.isEmpty {
            themeDivider
            Button { draft = draft.legible() } label: {
                HStack(spacing: 8) {
                    CupertinoGlyph.text(CupertinoGlyph.Paintbrush, size: 15, color: AureaColors.lightAccentInk)
                    Text(AureaText.t("theme_custom_fix")).font(OmegaHomeType.drawerLabel).foregroundStyle(AureaColors.lightAccentInk)
                }
                .frame(maxWidth: .infinity, minHeight: 44, alignment: .leading).padding(.horizontal, 15).contentShape(Rectangle())
            }
            .buttonStyle(AureaPressStyle(shrink: 1))
            .accessibilityIdentifier("settings.theme.editor.fix")
        }
    }

    private static func checkKey(_ id: String) -> String {
        switch id {
        case ThemeContrast.primaryText: return "theme_custom_check_primary_text"
        case ThemeContrast.primaryImage: return "theme_custom_check_primary_image"
        case ThemeContrast.onPrimary: return "theme_custom_check_on_primary"
        case ThemeContrast.onSecondary: return "theme_custom_check_on_secondary"
        default: return "theme_custom_check_image_text"
        }
    }

    // MARK: ações

    private func pick(primary: Bool) {
        let argb = primary ? draft.primary : draft.secondary
        let rgba: [Float] = [Float(argb >> 16 & 0xFF) / 255, Float(argb >> 8 & 0xFF) / 255, Float(argb & 0xFF) / 255, 1]
        picker = ColorSheetRequest(title: AureaText.t(primary ? "theme_custom_primary" : "theme_custom_secondary"),
                                   initial: rgba, withAlpha: false,
                                   onChange: { r, g, b, _ in
                                       func byte(_ v: Float) -> UInt32 { UInt32(Swift.min(Swift.max((v * 255).rounded(), 0), 255)) }
                                       let value = 0xFF00_0000 | byte(r) << 16 | byte(g) << 8 | byte(b)
                                       colorsTouched = true
                                       if primary { draft.primary = value } else { draft.secondary = value }
                                   },
                                   onDone: {})
    }

    /// Imagem escolhida nesta edição (ainda não salva): some ao cancelar ou trocar de novo.
    private func dropPending(_ name: String?) {
        if let name, name != initial.image { store.deleteImage(name) }
    }

    private func cancel() {
        dropPending(draft.image)
        onDone()
    }

    private func save() {
        // A regra do dono: nada ilegível é guardado — ajusta antes e avisa.
        var named = draft
        named.name = CustomThemeCodec.cleanName(draft.name, fallback: AureaText.t("theme_custom_default_name"))
        let safe = named.legible()
        let saved = store.save(safe)
        if let old = initial.image, old != saved.image { store.deleteImage(old) }
        model.toast = AureaText.t(safe != named ? "theme_custom_fixed" : "theme_custom_saved")
        onDone()
        // Aplica (reconstrói a raiz com a paleta nova; as telas de ajuste fecham).
        model.setTheme(saved.themeId, force: true)
    }

    private func usePhoto(_ item: PhotosPickerItem) async {
        let id = draft.id
        let saved = await Task.detached(priority: .userInitiated) { () async -> (name: String, tone: UInt32)? in
            guard let data = try? await item.loadTransferable(type: Data.self), let image = UIImage(data: data) else { return nil }
            return CustomThemeStore.shared.saveImage(image, id: id)
        }.value
        await MainActor.run {
            guard let saved else { show(AureaText.t("theme_custom_image_failed")); return }
            dropPending(draft.image)
            draft.image = saved.name; draft.imageTone = saved.tone
        }
    }

    private func loadPreview() async {
        guard let name = draft.image else { preview = nil; return }
        let url = store.imageURL(name)
        let image = await Task.detached(priority: .userInitiated) { UIImage(contentsOfFile: url.path) }.value
        if draft.image == name { preview = image }
    }

    private func show(_ text: String) {
        notice = text
        DispatchQueue.main.asyncAfter(deadline: .now() + 3) { if notice == text { notice = nil } }
    }
}

// MARK: - Prévia

/// A prévia ao vivo: o fundo (a imagem desfocada e escurecida, ou o fundo da base),
/// um título, um link na primária, um cartão com o botão na secundária e o "+" na
/// primária — com as tintas que o tema vai usar. Par do `ThemePreview` do Android.
private struct ThemePreviewCard: View {
    let theme: CustomTheme
    let image: UIImage?

    var body: some View {
        let palette = theme.palette()
        let light = palette.light
        ZStack {
            palette.background
            if let image {
                GeometryReader { g in
                    Image(uiImage: image).resizable().scaledToFill()
                        .frame(width: g.size.width, height: g.size.height).clipped()
                        .blur(radius: CGFloat(theme.blur), opaque: true)
                }
                palette.background.opacity(Double(theme.dim) / 100)
            }
            VStack(alignment: .leading, spacing: 10) {
                HStack {
                    Text(AureaText.t("theme_custom_preview_title")).font(.aurea(size: 17, weight: .bold)).foregroundStyle(light.text)
                        .frame(maxWidth: .infinity, alignment: .leading)
                    Text(AureaText.t("theme_custom_preview_link")).font(.aurea(size: 13, weight: .semibold)).foregroundStyle(palette.accent)
                }
                HStack(spacing: 10) {
                    CupertinoGlyph.text(CupertinoGlyph.Photo, size: 16, color: palette.accent)
                        .frame(width: 34, height: 34).background(palette.chip, in: RoundedRectangle(cornerRadius: 8))
                    Text(AureaText.t("theme_custom_preview_chip")).font(.aurea(size: 11, weight: .semibold)).foregroundStyle(palette.accent)
                        .lineLimit(1).padding(.horizontal, 8).padding(.vertical, 4)
                        .frame(maxWidth: .infinity, alignment: .leading)
                        .background(palette.accentDim, in: RoundedRectangle(cornerRadius: 6))
                    Text(AureaText.t("theme_custom_preview_button")).font(.aurea(size: 12, weight: .semibold)).foregroundStyle(light.onInk)
                        .lineLimit(1).padding(.horizontal, 12).padding(.vertical, 7)
                        .background(light.ink, in: RoundedRectangle(cornerRadius: 8))
                }
                .padding(10)
                .background(light.surface, in: RoundedRectangle(cornerRadius: 12))
                Spacer(minLength: 0)
                CupertinoGlyph.text(CupertinoGlyph.Plus, size: 24, color: palette.onAccent)
                    .frame(width: 40, height: 40).background(palette.accent, in: RoundedRectangle(cornerRadius: 12))
                    .frame(maxWidth: .infinity)
            }
            .padding(14)
            .accessibilityHidden(true)
        }
        .frame(height: 184)
        .clipShape(RoundedRectangle(cornerRadius: 14))
        .overlay(RoundedRectangle(cornerRadius: 14).stroke(AureaColors.lightDivider, lineWidth: 1))
        .accessibilityElement(children: .ignore)
        .accessibilityLabel(AureaText.t("theme_custom_preview"))
        .accessibilityIdentifier("settings.theme.editor.preview")
    }
}

// MARK: - Abrir .aureatheme

/// O seletor de documentos do sistema para importar um tema (cópia local).
struct ThemeDocumentPicker: UIViewControllerRepresentable {
    let onPick: (URL?) -> Void

    func makeCoordinator() -> Coordinator { Coordinator(onPick: onPick) }
    func makeUIViewController(context: Context) -> UIDocumentPickerViewController {
        var types: [UTType] = [.json, .data]
        if let theme = UTType(filenameExtension: CustomThemeCodec.fileExtension) { types.insert(theme, at: 0) }
        let picker = UIDocumentPickerViewController(forOpeningContentTypes: types, asCopy: true)
        picker.allowsMultipleSelection = false
        picker.delegate = context.coordinator
        return picker
    }
    func updateUIViewController(_ controller: UIDocumentPickerViewController, context: Context) {}

    final class Coordinator: NSObject, UIDocumentPickerDelegate {
        let onPick: (URL?) -> Void
        init(onPick: @escaping (URL?) -> Void) { self.onPick = onPick }
        func documentPicker(_ controller: UIDocumentPickerViewController, didPickDocumentsAt urls: [URL]) { onPick(urls.first) }
        func documentPickerWasCancelled(_ controller: UIDocumentPickerViewController) { onPick(nil) }
    }
}
