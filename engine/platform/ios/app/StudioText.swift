import SwiftUI
import UIKit

// =============================================================================
//  TEXTO NO ESTÚDIO (1.1.5), par do StudioText.kt: Fonte, Estilo, Tipografia e
//  Animação. As animações são dados do motor (text/TextMotion.hpp); a miniatura
//  pergunta ao motor onde cada letra está, então mostra o mesmo movimento que
//  vai para o vídeo.
// =============================================================================

struct TextMotionParam {
    let label: Int
    let min: Float
    let max: Float
    let initial: Float
}

struct TextMotionInfo: Identifiable {
    let id: Int
    let category: Int
    let params: [TextMotionParam]
}

@MainActor enum TextMotions {
    /// Chaves das trilhas e campos do animador (TextMotion.hpp / textAnimatorFields).
    static let progress: UInt32 = 512
    static let param0: UInt32 = 513
    static let trackProperty = 33
    static let fieldMotion = 13
    static let fieldBasedOn = 18
    static let fieldRandom = 22
    static let fieldSeed = 23

    /// Na ordem do catálogo do motor (texto "tm_" + nome).
    static let names: [String] = [
        "fly_top_in", "fly_bottom_in", "fly_left_in", "fly_right_in", "bounce_in",
        "fly_top_out", "fly_bottom_out", "fly_left_out", "fly_right_out", "bounce_out",
        "fade_fall", "spin_in", "far_in", "letter_rain", "scatter_in", "jitter", "yoyo", "far_out", "spring_in",
        "type_plain", "type_bar", "type_underscore", "type_block", "type_pop", "type_random", "type_blanks", "cipher",
        "type_words", "type_hop", "fade_middle", "random_code", "fade_in", "random_in", "random_out",
        "erase_end", "erase_start", "fade_out", "erase_random",
        "flicker_sequence", "flicker_in", "flicker", "color_flow", "flicker_out",
        "grow", "grow_sequence", "grow_fade", "grow_random", "grow_spin", "shrink",
        "shrink_sequence", "shrink_fade", "shrink_random", "bulge", "fall_open",
        "squeeze", "squeeze_fade", "unfold", "unfold_fade",
        "free_motion", "free_spacing", "free_character", "free_all",
    ]
    static let categories: [String] = ["tm_cat_fly", "tm_cat_type", "tm_cat_flicker", "tm_cat_stretch", "tm_cat_spacing", "tm_cat_advanced"]
    /// MotionLabel do motor: nome e unidade.
    static let labels: [(key: String, unit: String)] = [
        ("", ""), ("tm_distance", "%"), ("tm_rotation", "°"), ("tm_scale", "%"), ("tm_together", "%"), ("tm_blur", "%"),
        ("tm_strength", "%"), ("tm_spacing", "%"), ("tm_position_x", "%"), ("tm_position_y", "%"), ("tm_opacity", "%"),
        ("tm_hue", "°"), ("tm_character", ""), ("tm_bounce", "%"),
    ]

    static let catalog: [TextMotionInfo] = {
        let row = 37
        let v: [Float] = AureaEngine.textMotionCatalog().map { $0.floatValue }
        let count: Int = Swift.min(v.count / row, names.count)
        var out: [TextMotionInfo] = []
        for m in 0..<count {
            let at: Int = m * row
            var params: [TextMotionParam] = []
            for p in 0..<8 {
                let q: Int = at + 5 + p * 4
                params.append(TextMotionParam(label: Int(v[q]), min: v[q + 1], max: v[q + 2], initial: v[q + 3]))
            }
            out.append(TextMotionInfo(id: m + 1, category: Int(v[at]), params: params))
        }
        return out
    }()

    static func name(_ motion: Int) -> String { AureaText.t("tm_" + names[motion - 1]) }

    /// A animação pronta que o animador usa (0 = um animador comum).
    static func of(_ model: AureaModel, _ index: Int) -> Int {
        guard let layer = model.primarySelection else { return 0 }
        let fields = model.engine.textAnimatorFields(layer, index: UInt32(index))
        guard fields.count > fieldMotion else { return 0 }
        let motion: Int = fields[fieldMotion].intValue
        return motion >= 1 && motion <= names.count ? motion : 0
    }

    static func title(_ model: AureaModel, _ index: Int) -> String {
        let motion = of(model, index)
        return motion > 0 ? name(motion) : AureaText.t("edt_animation_n", index + 1)
    }

    /// Ligado ou oculto, um por animador da camada.
    static func enabled(_ model: AureaModel) -> [Bool] {
        guard let layer = model.primarySelection else { return [] }
        let flat = model.engine.textAnimators(layer)
        return stride(from: 0, to: flat.count - flat.count % 40, by: 40).map { flat[$0].floatValue > 0.5 }
    }

    static func track(_ index: Int, _ param: UInt32) -> TimelineTrack {
        TimelineTrack(property: trackProperty, effect: UInt32(index), param: param)
    }

    /// A trilha que a curva e o losango do cartão controlam: a linha escolhida, ou o Progresso.
    static func focus(_ model: AureaModel, _ index: Int) -> TimelineTrack {
        if let own = model.timelineFocus, own.count == 1, own[0].property == trackProperty, Int(own[0].effect) == index { return own[0] }
        return track(index, progress)
    }

    static func failed(_ model: AureaModel) { model.toast = AureaText.t("app_text_anim_add_failed") }
}

/// Texto que é uma faixa de legendas: leva ao painel com todos os blocos.
struct CaptionPanelLink: View {
    @EnvironmentObject private var model: AureaModel
    var before: () -> Void = {}

    var body: some View {
        let layer: Int64 = model.primarySelection ?? 0
        if model.captionTracks.contains(where: { $0.layer == layer }) {
            PanelItemRow(glyph: CupertinoGlyph.CaptionsBubble, title: AureaText.t("panel_legendas"), tag: "text.captions.link", chevron: true) {
                before()
                model.openPanel(.captions)
            }
        }
    }
}

/// Editar texto na Edição. O texto 3D só tem a aba Animação.
struct StudioTextPanel: View {
    @EnvironmentObject private var model: AureaModel
    @ObservedObject private var requests = StudioRequests.shared
    @State private var gallery = false

    var body: some View {
        let layer: Int64 = model.primarySelection ?? 0
        let plain: Bool = model.engine.text3D(forLayer: layer) == nil && model.engine.text(forLayer: layer) != nil
        let tab: Int = plain ? Swift.min(Swift.max(requests.textTab, 0), 3) : 3
        ZStack {
            VStack(spacing: 0) {
                if plain { tabs(tab) }
                if plain && tab < 3 { CaptionPanelLink().padding(.horizontal, 10) }
                content(tab).frame(maxWidth: .infinity, maxHeight: .infinity)
            }
            if gallery && tab == 3 { StudioMotionGallery { gallery = false } }
        }
        .onChange(of: model.primarySelection) { _ in gallery = false }
        .accessibilityElement(children: .contain)
        .accessibilityIdentifier("studio.text")
    }

    private func tabs(_ tab: Int) -> some View {
        let keys: [String] = ["studio_text_font", "panel_estilo", "studio_text_type", "studio_text_animation"]
        return HStack(spacing: 0) {
            StudioTabs(labels: keys.map { AureaText.t($0) }, current: tab, tag: "studio.text.tab") { requests.textTab = $0 }
            Button { model.pause(); _ = model.openTextEdit() } label: {
                EditToolIcon(icon: .keyboard, color: AureaColors.text, size: 21).frame(width: 48, height: 40).contentShape(Rectangle())
            }
            .buttonStyle(AureaPressStyle(shrink: 0.9))
            .accessibilityLabel(AureaText.t("studio_text_keyboard"))
            .accessibilityIdentifier("studio.text.keyboard")
        }
        .background(AureaColors.editorBar)
    }

    @ViewBuilder private func content(_ tab: Int) -> some View {
        switch tab {
        case 0: StudioFonts()
        case 1: StudioTextStyle()
        case 2: StudioTypography()
        default: StudioTextMotions { gallery = true }
        }
    }
}

// --- Fonte, Estilo e Tipografia ------------------------------------------------

private struct StudioFonts: View {
    @EnvironmentObject private var model: AureaModel
    @ObservedObject private var library = FontLibrary.shared

    /// Uma face por família: a mais perto da regular.
    private var families: [ContentFontItem] {
        var best: [String: ContentFontItem] = [:]
        for font in library.items {
            if let now = best[font.family], score(now) <= score(font) { continue }
            best[font.family] = font
        }
        return best.values.sorted { a, b in
            if a.imported != b.imported { return a.imported }
            return a.family.localizedCaseInsensitiveCompare(b.family) == .orderedAscending
        }
    }
    private func score(_ f: ContentFontItem) -> Int { abs(Int(f.weight) - 400) + (f.italic ? 1000 : 0) }

    var body: some View {
        let info: [String: Any] = model.engine.text(forLayer: model.primarySelection ?? 0) ?? [:]
        let current: String = info["fontFamily"] as? String ?? ""
        let weight: UInt32 = (info["fontWeight"] as? NSNumber)?.uint32Value ?? 400
        let italic: Bool = (info["fontItalic"] as? NSNumber)?.boolValue ?? false
        let styles: [ContentFontItem] = library.items.filter { $0.family == current }
        let columns: [GridItem] = Array(repeating: GridItem(.flexible(), spacing: 8), count: 3)
        VStack(spacing: 0) {
            // Peso e itálico da família escolhida.
            if styles.count > 1 {
                ScrollView(.horizontal, showsIndicators: false) {
                    HStack(spacing: 6) {
                        ForEach(styles, id: \.key) { st in
                            NativePanelChip(st.style.isEmpty ? "\(st.weight)" : st.style, selected: st.weight == weight && st.italic == italic) { model.applyFontAnywhere(st) }
                        }
                    }
                    .padding(.horizontal, 10).padding(.vertical, 6)
                }
            }
            ScrollView {
                LazyVGrid(columns: columns, spacing: 8) {
                    tile(AureaText.t("panel_importar"), font: nil, on: false, tag: "import", icon: .plus, action: importFonts)
                    tile(AureaText.t("panel_padrao_aparelho"), font: nil, on: current.isEmpty, tag: "default") { model.applyFontAnywhere(nil) }
                    ForEach(families, id: \.family) { font in
                        tile(font.family, font: font, on: font.family == current, tag: font.family) { model.applyFontAnywhere(font) }
                    }
                }
                .padding(10)
            }
        }
        .onAppear { if library.items.isEmpty { library.reload(model.engine) } }
        .accessibilityElement(children: .contain)
        .accessibilityIdentifier("studio.text.fonts")
    }

    private func importFonts() {
        FontImportPicker.presentMultiple { urls in
            var imported: [ContentFontItem] = []
            for url in urls {
                let font = library.importFont(url, model: model)
                if let font { imported.append(font) }
                if urls.count == 1, let font { model.applyFontAnywhere(font) }
            }
            // F11: 2+ variantes da mesma família → "Agrupar em uma pasta?".
            FontPrefs.shared.offerGrouping(imported)
        }
    }

    private func tile(_ name: String, font: ContentFontItem?, on: Bool, tag: String, icon: EditIcon? = nil, action: @escaping () -> Void) -> some View {
        let face: Font = font.map { NativeFontPreview.font(path: $0.path, family: $0.family, size: 14) } ?? .aurea(size: 13)
        let shape = RoundedRectangle(cornerRadius: 10)
        return Button(action: action) {
            HStack(spacing: 5) {
                if let icon { EditToolIcon(icon: icon, color: AureaColors.text, size: 15) }
                Text(name).font(face).foregroundColor(on ? AureaColors.accent : AureaColors.text).lineLimit(1)
            }
            .padding(.horizontal, 6)
            .frame(maxWidth: .infinity).frame(height: 46)
            .background(AureaColors.chip, in: shape)
            .overlay(shape.strokeBorder(on ? AureaColors.accent : Color.clear, lineWidth: 1.5))
            .contentShape(Rectangle())
        }
        .buttonStyle(AureaPressStyle(shrink: 0.97))
        .accessibilityAddTraits(on ? [.isSelected] : [])
        .accessibilityIdentifier("studio.font.\(tag)")
    }
}

/// Amostras prontas e a roda de cores.
private struct StudioSwatches: View {
    @EnvironmentObject private var model: AureaModel
    let label: String
    let color: [Float]
    let tag: String
    let onColor: ([Float]) -> Void

    private static let colors: [UInt32] = [0xFFFFFF, 0x000000, 0x8E8E93, 0xFF3B30, 0xFF9500, 0xFFD60A, 0x34C759, 0x00C7BE, 0x0A84FF, 0x5E5CE6, 0xBF5AF2, 0xFF2D87]

    private static func rgb(_ hex: UInt32) -> [Float] {
        [Float((hex >> 16) & 255) / 255, Float((hex >> 8) & 255) / 255, Float(hex & 255) / 255]
    }

    var body: some View {
        VStack(alignment: .leading, spacing: 6) {
            Text(label).font(.aurea(size: 12)).foregroundColor(AureaColors.muted)
            ScrollView(.horizontal, showsIndicators: false) {
                HStack(spacing: 8) {
                    wheel
                    ForEach(Self.colors, id: \.self) { swatch($0) }
                }
                .padding(1)
            }
        }
        .padding(.top, 8)
    }

    private var wheel: some View {
        let hues: [Color] = [.red, .yellow, .green, .cyan, .blue, .pink, .red]
        return Button(action: openWheel) {
            Circle().fill(AngularGradient(colors: hues, center: .center))
                .overlay(Circle().strokeBorder(AureaColors.text, lineWidth: 2))
                .frame(width: 34, height: 34)
        }
        .buttonStyle(AureaPressStyle(shrink: 0.9))
        .accessibilityLabel(label + ": " + AureaText.t("studio_text_more_colors"))
        .accessibilityIdentifier(tag + ".more")
    }

    private func openWheel() {
        model.beginGesture(label)
        model.colorSheet = ColorSheetRequest(title: label, initial: color, onChange: { r, g, b, a in onColor([r, g, b, a]) }, onDone: { model.endGesture() })
    }

    private func swatch(_ hex: UInt32) -> some View {
        let c: [Float] = Self.rgb(hex)
        let gap: Float = abs(c[0] - color[0]) + abs(c[1] - color[1]) + abs(c[2] - color[2])
        let on: Bool = gap < 0.02
        let fill = Color(.sRGB, red: Double(c[0]), green: Double(c[1]), blue: Double(c[2]), opacity: 1)
        return Button { onColor(c + [color[3] < 0.02 ? 1 : color[3]]) } label: {
            Circle().fill(fill)
                .overlay(Circle().strokeBorder(on ? AureaColors.accent : AureaColors.muted, lineWidth: on ? 3 : 1))
                .frame(width: 34, height: 34)
        }
        .buttonStyle(AureaPressStyle(shrink: 0.9))
        .accessibilityLabel(label + " #" + String(format: "%06X", hex))
        .accessibilityAddTraits(on ? [.isSelected] : [])
    }
}

private struct StudioTextStyle: View {
    @EnvironmentObject private var model: AureaModel
    private var id: Int64 { model.primarySelection ?? 0 }
    private var locked: Bool { model.selectedLayer?.locked ?? false }

    private func components(_ info: [String: Any], _ key: String) -> [Float] {
        let v: [Float] = (info[key] as? [NSNumber] ?? []).map { $0.floatValue }
        return v.count >= 4 ? v : [1, 1, 1, 1]
    }

    var body: some View {
        let layer = id
        let info: [String: Any] = model.engine.text(forLayer: layer) ?? [:]
        let size: Float = (info["size"] as? NSNumber)?.floatValue ?? 72
        let stroke: Float = (info["strokeWidth"] as? NSNumber)?.floatValue ?? 0
        ScrollView {
            VStack(alignment: .leading, spacing: 0) {
                StudioRulerRow(label: AureaText.t("studio_text_size"), value: size, step: 0.5, min: 1, max: 2000, unit: "", decimals: 0,
                               tag: "studio.text.size", enabled: !locked) { next in
                    model.engine.setText(layer, size: next)
                    model.refreshModel(force: true)
                }
                StudioSwatches(label: AureaText.t("studio_text_fill"), color: components(info, "color"), tag: "studio.text.fill") { c in
                    model.engine.setText(layer, colorR: c[0], g: c[1], b: c[2], a: c[3])
                    model.refreshModel(force: true)
                }
                StudioRulerRow(label: AureaText.t("studio_text_stroke"), value: stroke, step: 0.1, min: 0, max: 200, unit: "", decimals: 1,
                               tag: "studio.text.stroke", enabled: !locked, snaps: [0]) { next in
                    model.engine.setText(layer, strokeWidth: next)
                    model.refreshModel(force: true)
                }
                StudioSwatches(label: AureaText.t("studio_text_stroke_color"), color: components(info, "strokeColor"), tag: "studio.text.strokeColor") { c in
                    model.engine.setText(layer, strokeR: c[0], g: c[1], b: c[2], a: c[3])
                    model.refreshModel(force: true)
                }
            }
            .padding(.horizontal, 10).padding(.top, 6).padding(.bottom, 20)
        }
        .disabled(locked)
        .accessibilityElement(children: .contain)
        .accessibilityIdentifier("studio.text.style")
    }
}

private struct StudioTypography: View {
    @EnvironmentObject private var model: AureaModel
    private var id: Int64 { model.primarySelection ?? 0 }
    private var locked: Bool { model.selectedLayer?.locked ?? false }

    /// 18: entre linhas (×), 19: entre letras (‰ do corpo).
    private func write(_ slot: Int, _ value: Float) {
        var next: [NSNumber] = model.engine.textStyle(id)
        guard next.count > slot else { return }
        next[slot] = NSNumber(value: value)
        _ = model.engine.setTextStyle(id, values: next)
        model.refreshModel(force: true)
    }

    var body: some View {
        let layer = id
        let style: [Float] = model.engine.textStyle(layer).map { $0.floatValue }
        let alignment: Int = (model.engine.text(forLayer: layer)?["alignment"] as? NSNumber)?.intValue ?? 0
        ScrollView {
            VStack(alignment: .leading, spacing: 0) {
                if style.count > 19 {
                    StudioRulerRow(label: AureaText.t("studio_text_letters"), value: style[19], step: 1, min: -500, max: 2000, unit: "", decimals: 0,
                                   tag: "studio.text.letters", enabled: !locked, snaps: [0]) { write(19, $0) }
                    StudioRulerRow(label: AureaText.t("studio_text_lines"), value: style[18] * 100, step: 0.5, min: 10, max: 500, unit: "%", decimals: 0,
                                   tag: "studio.text.lines", enabled: !locked, snaps: [100]) { write(18, $0 / 100) }
                }
                PanelChoiceRow(label: AureaText.t("panel_alinhamento"), options: ["panel_esquerda", "panel_centro", "panel_direita"].map { AureaText.t($0) },
                               isOn: { $0 == alignment }) { pick in
                    model.engine.setText(layer, alignment: UInt32(pick))
                    model.refreshModel(force: true)
                }
                layoutButton.padding(.top, 10)
            }
            .padding(.horizontal, 10).padding(.vertical, 6)
        }
        .disabled(locked)
        .accessibilityElement(children: .contain)
        .accessibilityIdentifier("studio.text.type")
    }

    private var layoutButton: some View {
        Button { model.openPanel(.textLayout) } label: {
            HStack {
                Text(AureaText.t("fn_text_layout")).font(.aurea(size: 13)).foregroundColor(AureaColors.text)
                Spacer(minLength: 0)
                EditToolIcon(icon: .chevronEnd, color: AureaColors.muted, size: 16)
            }
            .padding(.horizontal, 12)
            .frame(height: 46)
            .background(AureaColors.chip, in: RoundedRectangle(cornerRadius: 10))
            .contentShape(Rectangle())
        }
        .buttonStyle(AureaPressStyle(shrink: 0.98))
        .accessibilityIdentifier("studio.text.layout")
    }
}

// --- Animação: o que está aplicado ----------------------------------------------

private struct StudioTextMotions: View {
    @EnvironmentObject private var model: AureaModel
    let onAdd: () -> Void

    var body: some View {
        let list: [Bool] = TextMotions.enabled(model)
        let canCopy: Bool = list.indices.contains { TextMotions.of(model, $0) > 0 }
        let canPaste: Bool = model.engine.hasTextMotionClipboard()
        ZStack(alignment: .bottom) {
            if list.isEmpty { empty } else {
                ScrollView {
                    VStack(spacing: 8) {
                        ForEach(list.indices, id: \.self) { index in StudioMotionCard(index: index, enabled: list[index]) }
                    }
                    .padding(.horizontal, 8).padding(.top, 8).padding(.bottom, 68)
                }
            }
            HStack(spacing: 0) {
                if canCopy || canPaste { pill(canCopy: canCopy, canPaste: canPaste) }
                Spacer(minLength: 0)
                Button(action: onAdd) {
                    EditToolIcon(icon: .plus, color: AureaColors.onAccent, size: 24)
                        .frame(width: 48, height: 48).background(AureaColors.accent, in: Circle()).contentShape(Circle())
                }
                .buttonStyle(AureaPressStyle(shrink: 0.92))
                .accessibilityLabel(AureaText.t("studio_text_motion_add"))
                .accessibilityIdentifier("studio.text.add")
            }
            .padding(12)
        }
        .accessibilityElement(children: .contain)
        .accessibilityIdentifier("studio.text.motions")
    }

    private var empty: some View {
        Button(action: onAdd) {
            VStack(spacing: 10) {
                EditToolIcon(icon: .textMotion, color: AureaColors.muted, size: 46)
                Text(AureaText.t("studio_text_motion_empty")).font(.aurea(size: 13)).foregroundColor(AureaColors.muted).multilineTextAlignment(.center)
            }
            .padding(16)
            .frame(maxWidth: .infinity, maxHeight: .infinity)
            .contentShape(Rectangle())
        }
        .buttonStyle(.plain)
    }

    private func pill(canCopy: Bool, canPaste: Bool) -> some View {
        HStack(spacing: 0) {
            pillButton(.duplicate, "studio_text_motion_copy", canCopy, "studio.text.copy") {
                guard let layer = model.primarySelection, model.engine.storeTextMotions(layer, index: -1) > 0 else { return }
                model.toast = AureaText.t("studio_text_motion_copied")
            }
            pillButton(.paste, "studio_text_motion_paste", canPaste, "studio.text.paste") {
                guard let layer = model.primarySelection else { return }
                if model.engine.pasteTextMotions(layer) <= 0 { TextMotions.failed(model) }
                model.refreshModel(force: true)
            }
        }
        .background(AureaColors.chip, in: Capsule())
    }

    private func pillButton(_ icon: EditIcon, _ key: String, _ enabled: Bool, _ tag: String, _ action: @escaping () -> Void) -> some View {
        Button(action: action) {
            EditToolIcon(icon: icon, color: enabled ? AureaColors.text : AureaColors.disabled, size: 20)
                .frame(width: 50, height: 44).contentShape(Rectangle())
        }
        .buttonStyle(AureaPressStyle(shrink: 0.9))
        .disabled(!enabled)
        .accessibilityLabel(AureaText.t(key))
        .accessibilityIdentifier(tag)
    }
}

private struct StudioMotionCard: View {
    @EnvironmentObject private var model: AureaModel
    @ObservedObject private var requests = StudioRequests.shared
    let index: Int
    let enabled: Bool
    @State private var menu = false

    private var layer: Int64 { model.primarySelection ?? 0 }

    var body: some View {
        let motion: Int = TextMotions.of(model, index)
        let open: Bool = motion > 0 && requests.textMotion == index
        VStack(spacing: 0) {
            HStack(spacing: 0) {
                header(motion, open: open)
                if open { trackButtons }
                moreButton(motion)
            }
            .padding(.leading, 6)
            .frame(height: 50)
            if open { TextMotionControls(index: index).padding(.horizontal, 10).padding(.bottom, 8) }
        }
        .background(AureaColors.surfaceHigh, in: RoundedRectangle(cornerRadius: 12))
        .onAppear { if open { model.timelineFocus = [TextMotions.track(index, TextMotions.progress)] } }
        .onChange(of: open) { now in
            if now { model.timelineFocus = [TextMotions.track(index, TextMotions.progress)] } else { dropFocus() }
        }
        .onDisappear(perform: dropFocus)
        .accessibilityElement(children: .contain)
        .accessibilityIdentifier("studio.motion.\(index)")
    }

    private func dropFocus() {
        guard let own = model.timelineFocus, own.count == 1, own[0].property == TextMotions.trackProperty, Int(own[0].effect) == index else { return }
        model.timelineFocus = nil
    }

    private func header(_ motion: Int, open: Bool) -> some View {
        Button {
            if motion == 0 { AnimationPanelRequest.tab = .text; model.openPanel(.animation) }
            else { requests.textMotion = open ? -1 : index }
        } label: {
            HStack(spacing: 8) {
                EditToolIcon(icon: open ? .chevronDown : .chevronEnd, color: AureaColors.muted, size: 16)
                if motion > 0 {
                    StudioMotionThumb(motion: motion, live: false)
                        .frame(width: 54, height: 30)
                        .background(AureaColors.chip)
                        .clipShape(RoundedRectangle(cornerRadius: 6))
                } else {
                    EditToolIcon(icon: .textMotion, color: AureaColors.text, size: 20)
                }
                Text(TextMotions.title(model, index)).font(.aurea(size: 13, weight: .semibold))
                    .foregroundColor(enabled ? AureaColors.text : AureaColors.disabled).lineLimit(1)
                Spacer(minLength: 0)
            }
            .frame(maxHeight: .infinity)
            .contentShape(Rectangle())
        }
        .buttonStyle(.plain)
        .accessibilityAddTraits(open ? [.isSelected] : [])
        .accessibilityIdentifier("studio.motion.\(index).open")
    }

    /// Restaurar, curva e losango da linha escolhida.
    private var trackButtons: some View {
        let focus: TimelineTrack = TextMotions.focus(model, index)
        let all: [KeyframeItem] = model.keysForLayer(layer) ?? []
        let keys: [KeyframeItem] = all.filter { Int($0.property) == focus.property && $0.effectIndex == focus.effect && $0.paramIndex == focus.param }
            .sorted { $0.time < $1.time }
        let local = model.localPlayhead
        let here: Bool = keys.contains { $0.time == local }
        let look: KeyframeLook = here ? .keyHere : keys.isEmpty ? .none : .animated
        let live: Bool = model.status.playing == 0
        return HStack(spacing: 0) {
            small(.reset, "studio_reset", "studio.motion.reset", enabled: true) {
                _ = model.engine.resetTextMotion(layer, index: UInt32(index))
                model.refreshModel(force: true)
            }
            small(.curve, "panel_curva", "studio.motion.curve", enabled: keys.count >= 2) {
                guard keys.count >= 2 else { return }
                let key: KeyframeItem = keys.dropLast().last { $0.time <= local } ?? keys[0]
                model.openCurve(property: key.property, effect: key.effectIndex, param: key.paramIndex, time: key.time)
            }
            Button {
                UIImpactFeedbackGenerator(style: .light).impactOccurred()
                model.engine.toggleTextAnimKey(layer, index: UInt32(index), param: focus.param)
                model.refreshModel(force: true)
            } label: {
                KeyframeDiamondIcon(look: look, enabled: live).frame(width: 38, height: 44).contentShape(Rectangle())
            }
            .buttonStyle(AureaPressStyle(shrink: 0.9))
            .accessibilityLabel(AureaText.t(here ? "panel_tirar_keyframe_daqui" : "panel_marcar_keyframe_aqui"))
            .accessibilityIdentifier("studio.motion.key")
        }
        .opacity(live ? 1 : 0.35)
        .disabled(!live)
    }

    private func small(_ icon: EditIcon, _ key: String, _ tag: String, enabled: Bool, _ action: @escaping () -> Void) -> some View {
        Button(action: action) {
            EditToolIcon(icon: icon, color: enabled ? AureaColors.text : AureaColors.disabled, size: 18).frame(width: 38, height: 44).contentShape(Rectangle())
        }
        .buttonStyle(AureaPressStyle(shrink: 0.9))
        .disabled(!enabled)
        .accessibilityLabel(AureaText.t(key))
        .accessibilityIdentifier(tag)
    }

    private func moreButton(_ motion: Int) -> some View {
        Button { menu = true } label: {
            EditToolIcon(icon: .more, color: AureaColors.text, size: 19).frame(width: 40, height: 44).contentShape(Rectangle())
        }
        .buttonStyle(AureaPressStyle(shrink: 0.9))
        .accessibilityLabel(AureaText.t("studio_text_motion_adjust", TextMotions.title(model, index)))
        .accessibilityIdentifier("studio.motion.\(index).more")
        .aureaAnchoredMenu(isPresented: $menu, width: 180) { entries(motion) }
    }

    private func entries(_ motion: Int) -> [MenuEntry] {
        var out: [MenuEntry] = []
        out.append(.item(AureaText.t("common_duplicate"), tag: "studio.motion.duplicate") {
            if model.engine.duplicateTextAnimator(layer, index: UInt32(index)) < 0 { TextMotions.failed(model) } else { requests.textMotion = index + 1 }
            model.refreshModel(force: true)
        })
        if motion > 0 {
            out.append(.item(AureaText.t("common_copy"), tag: "studio.motion.copy") {
                if model.engine.storeTextMotions(layer, index: index) > 0 { model.toast = AureaText.t("studio_text_motion_copied") }
            })
        }
        out.append(.item(AureaText.t(enabled ? "conta_ocultar" : "studio_text_motion_show"), tag: "studio.motion.hide") { setEnabled(!enabled) })
        out.append(.item(AureaText.t("common_delete"), tag: "studio.motion.delete") {
            model.timelineFocus = nil
            requests.textMotion = -1
            model.engine.removeTextAnimator(layer, index: UInt32(index))
            model.refreshModel(force: true)
        })
        return out
    }

    private func setEnabled(_ on: Bool) {
        let flat: [NSNumber] = model.engine.textAnimators(layer)
        let at: Int = index * 40
        guard flat.count >= at + 40 else { return }
        var next: [NSNumber] = Array(flat[at..<(at + 40)])
        next[0] = NSNumber(value: Float(on ? 1 : 0))
        _ = model.engine.setTextAnimator(layer, index: UInt32(index), values: next)
        model.refreshModel(force: true)
    }
}

/// Progresso, Baseado em, Aleatório e os ajustes próprios. Também no Animador da Composição.
struct TextMotionControls: View {
    @EnvironmentObject private var model: AureaModel
    let index: Int

    private var layer: Int64 { model.primarySelection ?? 0 }
    /// Na ordem em que se escolhe; o motor guarda 0 letra, 1 palavra, 2 linha, 3 letra sem espaços.
    private static let basedOn: [Int] = [0, 3, 1, 2]

    var body: some View {
        let motion: Int = TextMotions.of(model, index)
        let fields: [Float] = model.engine.textAnimatorFields(layer, index: UInt32(index)).map { $0.floatValue }
        if motion > 0, motion <= TextMotions.catalog.count, fields.count > TextMotions.fieldSeed {
            let live: Bool = model.status.playing == 0
            VStack(alignment: .leading, spacing: 0) {
                line(AureaText.t("fx_progresso"), TextMotions.progress, 0, 100, nil, "%")
                choices(fields)
                params(TextMotions.catalog[motion - 1])
            }
            .opacity(live ? 1 : 0.45)
        }
    }

    @ViewBuilder private func choices(_ fields: [Float]) -> some View {
        let based: Int = Int(fields[TextMotions.fieldBasedOn])
        let random: Bool = fields[TextMotions.fieldRandom] > 0.5
        PanelChoiceRow(label: AureaText.t("fxl_based_on"), options: ["panel_letra", "ui_char_no_spaces", "panel_palavra", "panel_linha"].map { AureaText.t($0) },
                       isOn: { Self.basedOn[$0] == based }) { set(TextMotions.fieldBasedOn, Float(Self.basedOn[$0])) }
        NativePanelToggle(AureaText.t("studio_text_random"), checked: random, fontSize: 13, weight: .regular) { set(TextMotions.fieldRandom, $0 ? 1 : 0) }
            .environment(\.toggleOffTrack, AureaColors.fxLowSurface)
            .accessibilityIdentifier("studio.motion.random")
        if random {
            NativePanelChip(AureaText.t("studio_text_shuffle")) { set(TextMotions.fieldSeed, Float(Int.random(in: 1...999_999))) }
                .accessibilityIdentifier("studio.motion.shuffle")
        }
    }

    private func params(_ info: TextMotionInfo) -> some View {
        let used: [Int] = info.params.indices.filter { info.params[$0].label > 0 && info.params[$0].label < TextMotions.labels.count }
        return ForEach(used, id: \.self) { i in
            let p: TextMotionParam = info.params[i]
            line(AureaText.t(TextMotions.labels[p.label].key), TextMotions.param0 + UInt32(i), p.min, p.max, p.initial, TextMotions.labels[p.label].unit)
        }
    }

    private func line(_ label: String, _ key: UInt32, _ low: Float, _ high: Float, _ initial: Float?, _ unit: String) -> some View {
        let span: Float = high - low
        let step: Float = span <= 20 ? 0.05 : span <= 400 ? 0.5 : 1
        let value: Float = model.engine.textAnimValues(layer, index: UInt32(index), keys: [NSNumber(value: key)]).first?.floatValue ?? 0
        let track: TimelineTrack = TextMotions.track(index, key)
        var snaps: [Float] = []
        if let initial { snaps = [0, initial] }
        return StudioRulerRow(label: label, value: value, step: step, min: low, max: high, unit: unit, decimals: span <= 400 ? 1 : 0,
                              tag: "studio.motion.param.\(key)", active: TextMotions.focus(model, index) == track,
                              enabled: !(model.selectedLayer?.locked ?? false), snaps: snaps,
                              onSelect: { model.timelineFocus = [track] }) { next in
            model.engine.setTextAnimParam(layer, index: UInt32(index), param: key, value: next)
            model.refreshModel(force: true)
        }
    }

    private func set(_ field: Int, _ value: Float) {
        _ = model.engine.setTextAnimatorField(layer, index: UInt32(index), field: UInt32(field), value: value)
        model.refreshModel(force: true)
    }
}

// --- Galeria -------------------------------------------------------------------

/// As letras "ABC123" onde o motor as põe; viva, 1,5 s com uma pausa no fim.
private struct StudioMotionThumb: View {
    @Environment(\.accessibilityReduceMotion) private var reduceMotion
    let motion: Int
    let live: Bool

    var body: some View {
        if live && !reduceMotion {
            SwiftUI.TimelineView(.animation(minimumInterval: 1.0 / 30.0)) { context in
                let cycle: Double = context.date.timeIntervalSinceReferenceDate.truncatingRemainder(dividingBy: 2)
                letters(Float(Swift.min(cycle / 1.5, 1)))
            }
        } else {
            letters(0.55)
        }
    }

    private func letters(_ progress: Float) -> some View {
        let sample: [Float] = AureaEngine.textMotionSample(UInt32(motion), progress: progress).map { $0.floatValue }
        return Canvas { context, size in
            guard sample.count >= 72 else { return }
            for i in 0..<6 { Self.draw(context, size, sample, i) }
        }
        .accessibilityHidden(true)
    }

    private static func draw(_ context: GraphicsContext, _ size: CGSize, _ v: [Float], _ i: Int) {
        let at: Int = i * 12
        let alpha: Double = Double(v[at + 5])
        let sx: CGFloat = CGFloat(v[at + 2]), sy: CGFloat = CGFloat(v[at + 3])
        guard alpha > 0.01, abs(sx) > 0.01, abs(sy) > 0.01, let scalar = Unicode.Scalar(UInt32(Swift.max(0, v[at + 11]))) else { return }
        let em: CGFloat = size.width / 5.2
        let x: CGFloat = size.width / 2 + (CGFloat(i) - 2.5) * em * 0.72 + CGFloat(v[at]) * em
        let y: CGFloat = size.height / 2 + CGFloat(v[at + 1]) * em
        var c = context
        c.translateBy(x: x, y: y)
        c.rotate(by: .degrees(Double(v[at + 4])))
        c.scaleBy(x: sx, y: sy)
        let blur: CGFloat = CGFloat(v[at + 6]) * em
        if blur > 0.5 { c.addFilter(.blur(radius: blur)) }
        let letter: Text = Text(String(Character(scalar))).font(.system(size: em, weight: .bold))
        let mix: Double = Double(Swift.min(Swift.max(v[at + 10], 0), 1))
        if mix < 1 {
            c.opacity = Swift.min(alpha, 1) * (1 - mix)
            c.draw(letter.foregroundColor(AureaColors.text), at: .zero, anchor: .center)
        }
        if mix > 0 {
            let tint = Color(.sRGB, red: Double(v[at + 7]), green: Double(v[at + 8]), blue: Double(v[at + 9]), opacity: 1)
            c.opacity = Swift.min(alpha, 1) * mix
            c.draw(letter.foregroundColor(tint), at: .zero, anchor: .center)
        }
    }
}

private struct StudioMotionGallery: View {
    @EnvironmentObject private var model: AureaModel
    let onClose: () -> Void
    @State private var category = 0
    /// O que esta visita aplicou. O desfazer da barra pode tirar no meio: sempre conferido na camada.
    @State private var before = -1
    @State private var applied = 0

    private var current: Int {
        guard applied > 0, before >= 0, TextMotions.enabled(model).count == before + 1 else { return 0 }
        return TextMotions.of(model, before) == applied ? applied : 0
    }

    var body: some View {
        let shown: Int = current
        let columns: [GridItem] = [GridItem(.adaptive(minimum: 66), spacing: 8)]
        VStack(spacing: 0) {
            HStack(spacing: 0) {
                barButton(.close, AureaColors.text, "common_cancel", "studio.gallery.cancel", cancel)
                ScrollView(.horizontal, showsIndicators: false) {
                    HStack(spacing: 0) { ForEach(TextMotions.categories.indices, id: \.self) { tab($0) } }
                }
                barButton(.check, AureaColors.accent, "editor_concluir", "studio.gallery.done", done)
            }
            .frame(height: 44)
            ScrollView {
                LazyVGrid(columns: columns, spacing: 8) {
                    ForEach(TextMotions.catalog.filter { $0.category == category }) { info in tile(info.id, on: shown == info.id) }
                }
                .padding(8)
            }
            .id(category)
        }
        .frame(maxWidth: .infinity, maxHeight: .infinity)
        .background(AureaColors.editorBar)
        .onAppear { if before < 0 { before = TextMotions.enabled(model).count } }
        .accessibilityElement(children: .contain)
        .accessibilityIdentifier("studio.gallery")
    }

    private func cancel() {
        if current > 0 { model.undo() }
        onClose()
    }

    private func done() {
        if current > 0 { StudioRequests.shared.textMotion = before }
        onClose()
    }

    private func pick(_ motion: Int) {
        let now: Int = current
        if now == motion { done(); return }
        guard let layer = model.primarySelection else { return }
        model.pause()
        if model.engine.applyTextMotion(layer, motion: UInt32(motion), replace: now > 0 ? before : -1) >= 0 { applied = motion } else { TextMotions.failed(model) }
        model.refreshModel(force: true)
    }

    private func barButton(_ icon: EditIcon, _ color: Color, _ key: String, _ tag: String, _ action: @escaping () -> Void) -> some View {
        Button(action: action) { EditToolIcon(icon: icon, color: color, size: 20).frame(width: 46, height: 44).contentShape(Rectangle()) }
            .buttonStyle(AureaPressStyle(shrink: 0.9))
            .accessibilityLabel(AureaText.t(key))
            .accessibilityIdentifier(tag)
    }

    private func tab(_ i: Int) -> some View {
        let on: Bool = i == category
        return Button { category = i } label: {
            Text(AureaText.t(TextMotions.categories[i]))
                .font(.aurea(size: 13, weight: on ? .bold : .medium))
                .foregroundColor(on ? AureaColors.accent : AureaColors.text)
                .lineLimit(1)
                .padding(.horizontal, 12)
                .frame(height: 44)
                .overlay(alignment: .bottom) { if on { Rectangle().fill(AureaColors.accent).frame(width: 22, height: 2) } }
                .contentShape(Rectangle())
        }
        .buttonStyle(.plain)
        .accessibilityAddTraits(on ? [.isSelected] : [])
        .accessibilityIdentifier("studio.gallery.tab.\(i)")
    }

    private func tile(_ motion: Int, on: Bool) -> some View {
        let name: String = TextMotions.name(motion)
        let shape = RoundedRectangle(cornerRadius: 10)
        return Button { pick(motion) } label: {
            VStack(spacing: 4) {
                ZStack {
                    shape.fill(on ? AureaColors.accentDim : AureaColors.chip)
                    if on { EditToolIcon(icon: .adjust, color: AureaColors.accent, size: 22) } else { StudioMotionThumb(motion: motion, live: true) }
                }
                .aspectRatio(1.18, contentMode: .fit)
                .clipShape(shape)
                .overlay(shape.strokeBorder(on ? AureaColors.accent : Color.clear, lineWidth: 1.5))
                Text(name).font(.aurea(size: 10.5)).foregroundColor(on ? AureaColors.accent : AureaColors.text)
                    .lineLimit(2).multilineTextAlignment(.center).frame(height: 28, alignment: .top)
            }
            .contentShape(Rectangle())
        }
        .buttonStyle(AureaPressStyle(shrink: 0.95))
        .accessibilityElement(children: .ignore)
        .accessibilityLabel(on ? AureaText.t("studio_text_motion_adjust", name) : name)
        .accessibilityAddTraits(on ? [.isButton, .isSelected] : [.isButton])
        .accessibilityIdentifier("studio.gallery.\(motion)")
    }
}
