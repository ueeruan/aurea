// =============================================================================
//  Aurea / platform / ios / app / CutText.swift
//
//  AUREACUT · texto: escrever, fonte, estilo e animação no mesmo painel
//  (par do cut/CutText.kt).
// =============================================================================
import SwiftUI
import UIKit
import CoreText

@MainActor struct CutTextPanel: View {
    @EnvironmentObject private var model: AureaModel
    @EnvironmentObject private var state: CutState
    /// A aba mora no `CutPanel`: a barra e o agente abrem direto nela.
    let tab: Int
    let done: () -> Void

    init(start: Int, done: @escaping () -> Void) {
        tab = start
        self.done = done
    }

    var body: some View {
        let names: [String] = ["ac_text_write", "ac_text_font", "ac_tool_style", "ac_tool_animation"].map { AureaText.t($0) }
        CutPanelFrame(title: AureaText.t("ac_tool_text"), tag: "text", onDone: { cutHideKeyboard(); done() }) {
            CutTabs(labels: names, selected: tab, tag: "cut.text.tab") { i in
                if i != 0 { cutHideKeyboard(); model.closeTextEdit() }
                state.open(.text(tab: i))
            }
            page.id(model.primarySelection ?? 0)
        }
    }

    @ViewBuilder private var page: some View {
        switch tab {
        case 0: CutTextField()
        case 1: CutFonts()
        case 2: CutTextStyle()
        default: CutTextMotion()
        }
    }
}

@MainActor func cutHideKeyboard() {
    UIApplication.shared.sendAction(#selector(UIResponder.resignFirstResponder), to: nil, from: nil, for: nil)
}

// --- Escrever ------------------------------------------------------------------------------

@MainActor private struct CutTextField: View {
    @EnvironmentObject private var model: AureaModel
    @State private var text = ""
    @State private var ready = false

    init() {}

    private func content() -> String {
        guard let id = model.primarySelection else { return "" }
        return model.engine.text(forLayer: id)?["content"] as? String ?? ""
    }

    var body: some View {
        let hint: String = AureaText.t("ac_text_hint")
        ZStack(alignment: .topLeading) {
            if text.isEmpty {
                Text(hint).font(.aurea(size: 15)).foregroundColor(AureaColors.subtle).allowsHitTesting(false).accessibilityHidden(true)
            }
            if ready { CutTextInput(text: text, label: hint, onChange: typed) }
        }
        .frame(maxWidth: .infinity, minHeight: 24, maxHeight: 52, alignment: .topLeading)
        .padding(12)
        .background(AureaColors.chip, in: RoundedRectangle(cornerRadius: 12))
        .padding(.horizontal, 14).padding(.vertical, 8)
        .onAppear {
            text = content()
            _ = model.openTextEdit(selectAll: true)
            ready = true
        }
        // O desfazer troca o conteúdo por fora.
        .onChange(of: model.status.modelRevision) { _ in
            let now: String = content()
            if now != text { text = now }
        }
    }

    private func typed(_ next: String) {
        text = next
        model.typeText(next)
    }
}

/// O campo abre com o teclado e tudo selecionado (o TextField do iOS 16 não seleciona).
private struct CutTextInput: UIViewRepresentable {
    let text: String
    let label: String
    let onChange: (String) -> Void

    func makeCoordinator() -> Coordinator { Coordinator(onChange) }

    func makeUIView(context: Context) -> CutFocusedTextView {
        let view = CutFocusedTextView()
        view.delegate = context.coordinator
        view.text = text
        view.font = .systemFont(ofSize: 15)
        view.textColor = UIColor(AureaColors.text)
        view.tintColor = UIColor(AureaColors.accent)
        view.backgroundColor = .clear
        view.keyboardAppearance = .dark
        view.textContainerInset = .zero
        view.textContainer.lineFragmentPadding = 0
        view.accessibilityLabel = label
        view.accessibilityIdentifier = "cut.text.field"
        return view
    }

    func updateUIView(_ view: CutFocusedTextView, context: Context) {
        context.coordinator.onChange = onChange
        if view.text != text && view.markedTextRange == nil { view.text = text }
    }

    final class Coordinator: NSObject, UITextViewDelegate {
        var onChange: (String) -> Void
        init(_ onChange: @escaping (String) -> Void) { self.onChange = onChange }
        func textViewDidChange(_ textView: UITextView) { onChange(textView.text ?? "") }
    }
}

private final class CutFocusedTextView: UITextView {
    private var tookFocus = false
    override func didMoveToWindow() {
        super.didMoveToWindow()
        guard window != nil, !tookFocus else { return }
        DispatchQueue.main.async { [weak self] in
            guard let self, self.window != nil, !self.tookFocus, self.becomeFirstResponder() else { return }
            self.tookFocus = true
            self.selectedRange = NSRange(location: 0, length: ((self.text ?? "") as NSString).length)
        }
    }
}

// --- Fonte ---------------------------------------------------------------------------------

@MainActor private struct CutFonts: View {
    @EnvironmentObject private var model: AureaModel
    @ObservedObject private var library = FontLibrary.shared
    @State private var query = ""
    /// Uma face por família, a mais próxima do regular; as importadas primeiro.
    @State private var families: [ContentFontItem] = []

    init() {}

    private struct Current { let family: String; let weight: UInt32; let italic: Bool }
    private var current: Current {
        let id: Int64 = model.primarySelection ?? 0
        let info: [String: Any] = model.engine.text(forLayer: id) ?? [:]
        return Current(family: info["fontFamily"] as? String ?? "", weight: (info["fontWeight"] as? NSNumber)?.uint32Value ?? 400,
                       italic: (info["fontItalic"] as? NSNumber)?.boolValue ?? false)
    }

    var body: some View {
        let now: Current = current
        VStack(spacing: 0) {
            CutSearch(text: $query, hint: AureaText.t("ac_search_fonts"), tag: "cut.font.search")
            faces(now)
            ScrollView { grid(now).padding(12) }
                .accessibilityIdentifier("cut.font.grid")
        }
        .onAppear {
            if library.items.isEmpty { library.reload(model.engine) }
            arrange()
        }
        .onChange(of: library.items) { _ in arrange() }
        .onChange(of: query) { _ in arrange() }
    }

    private func grid(_ now: Current) -> some View {
        LazyVGrid(columns: [GridItem(.adaptive(minimum: 150), spacing: 8)], spacing: 8) {
            CutButton(label: AureaText.t("ac_import_font"), tag: "cut.font.import", strong: false, icon: .plus, action: importFonts)
            CutFontCell(name: AureaText.t("ac_font_default"), font: .aurea(size: 15), on: now.family.isEmpty, tag: "cut.font.default") {
                model.applyFontAnywhere(nil)
            }
            ForEach(families, id: \.self) { item in
                CutFontCell(name: item.family, font: NativeFontPreview.font(path: item.path, family: item.family, size: 15),
                            on: item.family == now.family, tag: "cut.font.\(item.family)") { model.applyFontAnywhere(item) }
            }
        }
    }

    @ViewBuilder private func faces(_ now: Current) -> some View {
        let list: [ContentFontItem] = facesOf(now.family)
        if list.count > 1 {
            CutChips(labels: list.map { $0.style.isEmpty ? String($0.weight) : $0.style },
                     selected: list.firstIndex { $0.weight == now.weight && $0.italic == now.italic } ?? -1, tag: "cut.font.face") { i in
                model.applyFontAnywhere(list[i])
            }
            .padding(.horizontal, 14)
        }
    }

    private func facesOf(_ family: String) -> [ContentFontItem] {
        guard !family.isEmpty else { return [] }
        return library.items.filter { $0.family == family }.sorted { a, b in
            if a.italic != b.italic { return !a.italic }
            return a.weight < b.weight
        }
    }

    private static func distance(_ font: ContentFontItem) -> Int { abs(Int(font.weight) - 400) + (font.italic ? 1000 : 0) }

    private func arrange() {
        let wanted: String = fxNormalizeSearch(query.trimmingCharacters(in: .whitespaces))
        var best: [String: ContentFontItem] = [:]
        for item in library.items {
            if let kept = best[item.family], Self.distance(kept) <= Self.distance(item) { continue }
            best[item.family] = item
        }
        let found: [ContentFontItem] = best.values.filter { wanted.isEmpty || fxNormalizeSearch($0.family).contains(wanted) }
        families = found.sorted { a, b in
            if a.imported != b.imported { return a.imported }
            return a.family.lowercased() < b.family.lowercased()
        }
    }

    private func importFonts() {
        let model: AureaModel = self.model
        FontImportPicker.presentMultiple { urls in
            Task { @MainActor in
                var last: ContentFontItem?
                for url in urls { if let font = FontLibrary.shared.importFont(url, model: model) { last = font } }
                if let last { model.applyFontAnywhere(last) }
            }
        }
    }
}

private struct CutFontCell: View {
    let name: String
    let font: Font
    let on: Bool
    let tag: String
    let action: () -> Void

    var body: some View {
        Button(action: action) {
            Text(name).font(font).foregroundColor(on ? AureaColors.accent : AureaColors.text).lineLimit(1).truncationMode(.tail)
                .padding(.horizontal, 12)
                .frame(maxWidth: .infinity, minHeight: 44, alignment: .leading)
                .background(on ? AureaColors.accentDim : AureaColors.chip, in: RoundedRectangle(cornerRadius: 10))
                .contentShape(Rectangle())
        }
        .buttonStyle(AureaPressStyle())
        .accessibilityLabel(name)
        .accessibilityAddTraits(on ? .isSelected : [])
        .accessibilityIdentifier(tag)
    }
}

// --- Estilo --------------------------------------------------------------------------------

/// Preenchimento, contorno, fundo e sombra de cada estilo pronto (0xRRGGBB; nil = sem).
private struct CutTextLook {
    let name: String
    let fill: UInt32
    var stroke: UInt32? = nil
    var box: UInt32? = nil
    var shadow: UInt32? = nil
}

private let cutTextLooks: [CutTextLook] = [
    CutTextLook(name: "ac_look_plain", fill: 0xFFFFFF),
    CutTextLook(name: "ac_look_outline", fill: 0xFFFFFF, stroke: 0x000000),
    CutTextLook(name: "ac_look_dark", fill: 0x111111, stroke: 0xFFFFFF),
    CutTextLook(name: "ac_look_label", fill: 0xFFFFFF, box: 0x000000),
    CutTextLook(name: "ac_look_paper", fill: 0x111111, box: 0xFFFFFF),
    CutTextLook(name: "ac_look_yellow", fill: 0xFFD60A, stroke: 0x000000),
    CutTextLook(name: "ac_look_red", fill: 0xFFFFFF, box: 0xE5252A),
    CutTextLook(name: "ac_look_neon", fill: 0x7CFFF2, shadow: 0x00C2FF),
    CutTextLook(name: "ac_look_pink", fill: 0xFFFFFF, stroke: 0xFF3D7F, shadow: 0xFF3D7F),
    CutTextLook(name: "ac_look_shadow", fill: 0xFFFFFF, shadow: 0x000000),
]

private func cutRGB(_ hex: UInt32) -> [Float] {
    [Float((hex >> 16) & 255) / 255, Float((hex >> 8) & 255) / 255, Float(hex & 255) / 255]
}

/// "Aa" já com o contorno, o fundo e a sombra do estilo.
private struct CutLookPicture: View {
    let look: CutTextLook

    /// O contorno das letras num corpo de 100 pt, centrado na origem.
    private static let letters: Path = {
        let font: UIFont = .systemFont(ofSize: 100, weight: .bold)
        let text = NSAttributedString(string: "Aa", attributes: [.font: font])
        let line: CTLine = CTLineCreateWithAttributedString(text)
        let out = CGMutablePath()
        for run in (CTLineGetGlyphRuns(line) as? [CTRun]) ?? [] {
            let count: Int = CTRunGetGlyphCount(run)
            var glyphs = [CGGlyph](repeating: 0, count: count)
            var places = [CGPoint](repeating: .zero, count: count)
            CTRunGetGlyphs(run, CFRange(location: 0, length: 0), &glyphs)
            CTRunGetPositions(run, CFRange(location: 0, length: 0), &places)
            for i in 0..<count {
                // O CoreText desenha com o y para cima.
                let turn = CGAffineTransform(a: 1, b: 0, c: 0, d: -1, tx: places[i].x, ty: 0)
                if let glyph = CTFontCreatePathForGlyph(font as CTFont, glyphs[i], nil) { out.addPath(glyph, transform: turn) }
            }
        }
        let box: CGRect = out.boundingBoxOfPath
        return Path(out).offsetBy(dx: -box.midX, dy: -box.midY)
    }()

    private static func ink(_ hex: UInt32) -> Color {
        let c: [Float] = cutRGB(hex)
        return cutColor([c[0], c[1], c[2], 1])
    }

    var body: some View {
        Canvas { context, size in draw(context, size) }.accessibilityHidden(true)
    }

    private func draw(_ context: GraphicsContext, _ size: CGSize) {
        let em: CGFloat = size.height * 0.46
        let place = CGAffineTransform(translationX: size.width / 2, y: size.height / 2).scaledBy(x: em / 100, y: em / 100)
        let letters: Path = Self.letters.applying(place)
        if let box = look.box {
            let rect = CGRect(x: size.width / 2 - em * 0.95, y: size.height / 2 - em * 0.75, width: em * 1.9, height: em * 1.5)
            context.fill(Path(roundedRect: rect, cornerRadius: em * 0.2), with: .color(Self.ink(box)))
        }
        var under: GraphicsContext = context
        if let shadow = look.shadow {
            under.addFilter(.shadow(color: Self.ink(shadow), radius: em * 0.25, x: 0, y: shadow == 0 ? em * 0.08 : 0))
        }
        if let stroke = look.stroke {
            under.stroke(letters, with: .color(Self.ink(stroke)), style: StrokeStyle(lineWidth: em * 0.18, lineJoin: .round))
            context.fill(letters, with: .color(Self.ink(look.fill)))
        } else {
            under.fill(letters, with: .color(Self.ink(look.fill)))
        }
    }
}

@MainActor private struct CutTextStyle: View {
    @EnvironmentObject private var model: AureaModel

    init() {}

    private struct Info {
        let size: Float
        let color: [Float]
        let stroke: [Float]
        let strokeWidth: Float
        let alignment: Int
        /// Campos do `textStyle` do motor: 3 fundo, 4–7 cor, 8 margem, 9 cantos, 10 sombra,
        /// 11–14 cor, 15/16 posição, 17 desfoque, 18 entre linhas (×), 19 entre letras (‰ do corpo).
        let style: [Float]
    }

    private var layer: Int64 { model.primarySelection ?? 0 }

    private var info: Info? {
        guard let row = model.engine.text(forLayer: layer) else { return nil }
        func rgba(_ key: String, _ fallback: [Float]) -> [Float] {
            let raw: [NSNumber] = row[key] as? [NSNumber] ?? []
            return raw.count >= 4 ? raw.map { $0.floatValue } : fallback
        }
        return Info(size: (row["size"] as? NSNumber)?.floatValue ?? 72, color: rgba("color", [1, 1, 1, 1]), stroke: rgba("strokeColor", [0, 0, 0, 1]),
                    strokeWidth: (row["strokeWidth"] as? NSNumber)?.floatValue ?? 0, alignment: (row["alignment"] as? NSNumber)?.intValue ?? 0,
                    style: model.engine.textStyle(layer).map { $0.floatValue })
    }

    var body: some View {
        if let info {
            CutPanelBody {
                main(info)
                outline(info)
                if info.style.count > 19 {
                    box(info)
                    shadow(info)
                    spacing(info)
                }
            }
        } else {
            CutEmpty(AureaText.t("ac_text_none"))
        }
    }

    private func write(_ run: (AureaEngine) -> Void) {
        run(model.engine)
        model.refreshModel(force: true)
    }

    private func setStyle(_ values: [Int: Float]) {
        var next: [NSNumber] = model.engine.textStyle(layer)
        guard next.count > 19 else { return }
        for (i, v) in values { next[i] = NSNumber(value: v) }
        _ = model.engine.setTextStyle(layer, values: next)
        model.refreshModel(force: true)
    }

    @ViewBuilder private func main(_ info: Info) -> some View {
        let id: Int64 = layer
        let big: Float = max(9, Float(model.compositionHeight) * 0.35)
        CutStrip(spacing: 8) {
            ForEach(cutTextLooks.indices, id: \.self) { i in
                CutTile(label: AureaText.t(cutTextLooks[i].name), on: false, tag: "cut.text.look.\(i)", action: { apply(cutTextLooks[i], info.size) }) {
                    CutLookPicture(look: cutTextLooks[i])
                }
                .frame(width: 66)
            }
        }
        CutSlider(label: AureaText.t("ac_size"), value: info.size, range: 8...big, tag: "cut.text.size", typed: 1...2000,
                  onStart: { model.beginGesture("tamanho") }, onEnd: { model.endGesture() },
                  onChange: { v in write { $0.setText(id, size: v) } })
        CutColorRow(label: AureaText.t("ac_color"), color: info.color, tag: "cut.text.color") { c in
            write { $0.setText(id, colorR: c[0], g: c[1], b: c[2], a: c[3]) }
        }
        CutChips(labels: ["ac_align_left", "ac_align_center", "ac_align_right"].map { AureaText.t($0) }, selected: info.alignment, tag: "cut.text.align") { i in
            write { $0.setText(id, alignment: UInt32(i)) }
        }
    }

    @ViewBuilder private func outline(_ info: Info) -> some View {
        let id: Int64 = layer
        let shown: [Float] = [info.stroke[0], info.stroke[1], info.stroke[2], info.strokeWidth > 0 ? info.stroke[3] : 0]
        CutSection(AureaText.t("ac_outline"))
        CutColorRow(label: AureaText.t("ac_color"), color: shown, tag: "cut.text.stroke", allowNone: true) { paint($0, info) }
        if info.strokeWidth > 0 {
            CutSlider(label: AureaText.t("ac_thickness"), value: info.strokeWidth, range: 0...max(4, info.size * 0.4), tag: "cut.text.strokeWidth",
                      format: { String(format: "%.1f", $0) }, onStart: { model.beginGesture("contorno") }, onEnd: { model.endGesture() },
                      onChange: { v in write { $0.setText(id, strokeWidth: v) } })
        }
    }

    private func paint(_ c: [Float], _ info: Info) {
        let id: Int64 = layer
        model.beginGesture("contorno")
        if c[3] <= 0 {
            model.engine.setText(id, strokeWidth: 0)
        } else {
            model.engine.setText(id, strokeR: c[0], g: c[1], b: c[2], a: 1)
            if info.strokeWidth <= 0 { model.engine.setText(id, strokeWidth: info.size * 0.08) }
        }
        model.refreshModel(force: true)
        model.endGesture()
    }

    private func slide(_ label: String, _ i: Int, _ info: Info, _ range: ClosedRange<Float>, origin: Float? = nil) -> some View {
        let format: (Float) -> String = { v in i == 18 ? String(format: "%.2f", v) : String(Int(v.rounded())) }
        return CutSlider(label: AureaText.t(label), value: info.style[i], range: range, tag: "cut.text.style.\(i)", origin: origin, format: format,
                         onStart: { model.beginGesture("estilo") }, onEnd: { model.endGesture() }, onChange: { setStyle([i: $0]) })
    }

    @ViewBuilder private func box(_ info: Info) -> some View {
        let s: [Float] = info.style
        let most: Float = max(10, info.size)
        CutSwitchRow(label: AureaText.t("ac_text_box"), on: s[3] > 0.5, tag: "cut.text.box") { setStyle([3: $0 ? 1 : 0]) }
        if s[3] > 0.5 {
            CutColorRow(label: AureaText.t("ac_color"), color: Array(s[4..<8]), tag: "cut.text.boxColor") { c in
                setStyle([4: c[0], 5: c[1], 6: c[2], 7: 1])
            }
            slide("ac_margin", 8, info, 0...most)
            slide("ac_radius", 9, info, 0...most)
        }
    }

    @ViewBuilder private func shadow(_ info: Info) -> some View {
        let s: [Float] = info.style
        let size: Float = max(1, info.size)
        CutSwitchRow(label: AureaText.t("ac_shadow"), on: s[10] > 0.5, tag: "cut.text.shadow") { turnShadow($0, s, size) }
        if s[10] > 0.5 {
            CutColorRow(label: AureaText.t("ac_color"), color: Array(s[11..<15]), tag: "cut.text.shadowColor") { c in
                setStyle([11: c[0], 12: c[1], 13: c[2]])
            }
            slide("ac_position_x", 15, info, -size...size, origin: 0)
            slide("ac_position_y", 16, info, -size...size, origin: 0)
            slide("ac_blur", 17, info, 0...max(10, size))
        }
    }

    /// A sombra liga já visível, mesmo num texto que nunca teve uma.
    private func turnShadow(_ on: Bool, _ s: [Float], _ size: Float) {
        var next: [Int: Float] = [10: on ? 1 : 0]
        let flat: Bool = s[15] == 0 && s[16] == 0 && s[17] == 0
        if on && (s[14] <= 0.01 || flat) {
            next[14] = 0.8
            next[16] = size * 0.06
            next[17] = size * 0.15
        }
        setStyle(next)
    }

    @ViewBuilder private func spacing(_ info: Info) -> some View {
        CutSection(AureaText.t("ac_spacing"))
        slide("ac_line_spacing", 18, info, 0.5...3, origin: 1)
        slide("ac_letter_spacing", 19, info, -300...1000, origin: 0)
    }

    private func apply(_ look: CutTextLook, _ size: Float) {
        let id: Int64 = layer
        model.beginGesture("estilo do texto")
        let fill: [Float] = cutRGB(look.fill)
        model.engine.setText(id, colorR: fill[0], g: fill[1], b: fill[2], a: 1)
        if let hex = look.stroke {
            let c: [Float] = cutRGB(hex)
            model.engine.setText(id, strokeR: c[0], g: c[1], b: c[2], a: 1)
            model.engine.setText(id, strokeWidth: size * 0.09)
        } else {
            model.engine.setText(id, strokeWidth: 0)
        }
        var v: [Int: Float] = [3: look.box == nil ? 0 : 1, 10: look.shadow == nil ? 0 : 1]
        if let hex = look.box {
            let c: [Float] = cutRGB(hex)
            for k in 0..<3 { v[4 + k] = c[k] }
            v[7] = 1
            v[8] = size * 0.28
            v[9] = size * 0.18
        }
        if let hex = look.shadow {
            let c: [Float] = cutRGB(hex)
            for k in 0..<3 { v[11 + k] = c[k] }
            v[14] = 0.9
            v[15] = 0
            v[16] = hex == 0 ? size * 0.06 : 0
            v[17] = size * 0.22
        }
        setStyle(v)
        model.endGesture()
    }
}

// --- Animação ------------------------------------------------------------------------------

@MainActor private struct CutTextMotion: View {
    @EnvironmentObject private var model: AureaModel
    @State private var group = 0

    init() {}

    /// Animação pronta → posição do animador dela na camada.
    private var applied: [Int: Int] {
        var out: [Int: Int] = [:]
        for index in TextMotions.enabled(model).indices {
            let motion: Int = TextMotions.of(model, index)
            if motion > 0 { out[motion] = index }
        }
        return out
    }

    var body: some View {
        let now: [Int: Int] = applied
        let titles: [String] = ["ac_all", "tm_cat_fly", "tm_cat_type", "tm_cat_flicker", "tm_cat_stretch", "tm_cat_spacing"].map { AureaText.t($0) }
        VStack(spacing: 0) {
            CutTabs(labels: titles, selected: group, tag: "cut.motion.group") { group = $0 }
            ScrollView { grid(now).padding(12) }
                .accessibilityIdentifier("cut.motion.grid")
        }
    }

    private func grid(_ now: [Int: Int]) -> some View {
        // As "livres" (categoria 5) precisam de ajuste fino e ficam com a Composição.
        let shown: [Int] = TextMotions.catalog.filter { $0.category < 5 && (group == 0 || $0.category == group - 1) }.map { $0.id }
        return LazyVGrid(columns: [GridItem(.adaptive(minimum: 84), spacing: 8)], spacing: 4) {
            CutTile(label: AureaText.t("ac_none"), on: now.isEmpty, tag: "cut.motion.none", action: { removeAll(now) }) {
                CutGlyph(icon: .close, color: AureaColors.muted, size: 22)
            }
            ForEach(shown, id: \.self) { id in
                CutTile(label: TextMotions.name(id), on: now[id] != nil, tag: "cut.motion.\(id)", action: { toggle(id, now) }) {
                    CutMotionLetters(motion: id).padding(.horizontal, 6)
                }
            }
        }
    }

    private func removeAll(_ now: [Int: Int]) {
        guard let layer = model.primarySelection, !now.isEmpty else { return }
        let mark: Int64 = model.cutMark()
        for index in now.values.sorted(by: >) { model.engine.removeTextAnimator(layer, index: UInt32(index)) }
        model.cutMerge(mark)
        model.refreshModel(force: true)
    }

    private func toggle(_ motion: Int, _ now: [Int: Int]) {
        guard let layer = model.primarySelection else { return }
        if let index = now[motion] {
            model.engine.removeTextAnimator(layer, index: UInt32(index))
            model.refreshModel(force: true)
            return
        }
        guard model.engine.applyTextMotion(layer, motion: UInt32(motion), replace: now.values.min() ?? -1) >= 0 else {
            TextMotions.failed(model)
            return
        }
        model.refreshModel(force: true)
        model.seek(toFrame: Int64(CutDetail.start(model)))
        model.play()
    }
}

/// As letras onde o motor as põe em cada instante da animação.
private struct CutMotionLetters: View {
    @Environment(\.accessibilityReduceMotion) private var reduceMotion
    let motion: Int

    init(motion: Int) { self.motion = motion }

    var body: some View {
        if reduceMotion {
            letters(0.55)
        } else {
            SwiftUI.TimelineView(.animation(minimumInterval: 1.0 / 30.0)) { context in
                letters(Self.progress(context.date))
            }
        }
    }

    private static func progress(_ date: Date) -> Float {
        let cycle: Double = date.timeIntervalSinceReferenceDate.truncatingRemainder(dividingBy: 2)
        return Float(min(cycle / 1.5, 1))
    }

    private func letters(_ progress: Float) -> some View {
        let sample: [Float] = AureaEngine.textMotionSample(UInt32(motion), progress: progress).map { $0.floatValue }
        return Canvas { context, size in
            guard sample.count >= 72 else { return }
            for i in 0..<6 { Self.draw(context, size, Array(sample[(i * 12)..<(i * 12 + 12)]), i) }
        }
        .accessibilityHidden(true)
    }

    /// v: x, y (em), escala x/y, giro, alfa, desfoque, cor (3), mistura da cor, caractere.
    private static func draw(_ context: GraphicsContext, _ size: CGSize, _ v: [Float], _ i: Int) {
        let alpha: Double = Double(min(v[5], 1))
        let sx: CGFloat = CGFloat(v[2]), sy: CGFloat = CGFloat(v[3])
        guard alpha > 0.01, abs(sx) > 0.01, abs(sy) > 0.01, v[11] >= 0, v[11] < 1_114_112,
              let scalar = Unicode.Scalar(UInt32(v[11])) else { return }
        let em: CGFloat = size.width / 4.6
        let x: CGFloat = size.width / 2 + (CGFloat(i) - 2.5) * em * 0.72 + CGFloat(v[0]) * em
        let y: CGFloat = size.height / 2 + CGFloat(v[1]) * em
        var c: GraphicsContext = context
        c.translateBy(x: x, y: y)
        c.rotate(by: .degrees(Double(v[4])))
        c.scaleBy(x: sx, y: sy)
        let letter: Text = Text(String(Character(scalar))).font(.system(size: em, weight: .bold))
        let mix: Double = Double(min(max(v[10], 0), 1))
        if mix < 1 {
            c.opacity = alpha * (1 - mix)
            c.draw(letter.foregroundColor(AureaColors.text), at: .zero, anchor: .center)
        }
        if mix > 0 {
            c.opacity = alpha * mix
            c.draw(letter.foregroundColor(cutColor([v[7], v[8], v[9], 1])), at: .zero, anchor: .center)
        }
    }
}
