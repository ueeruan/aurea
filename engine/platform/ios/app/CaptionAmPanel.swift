// =============================================================================
// LEGENDAS NO JEITO DO ALIGHT MOTION (19/12/2026, pedido do dono: "refazer a UI do caption
// também e deixar com parâmetros e UI do AM"). Mesma moldura dos Efeitos e do 3D: ‹ no
// trilho, abas em ícones à direita, cartões que recolhem e réguas no lugar das fichas
// "fino · médio · grosso". Aqui moram as peças; as abas ficam em `CaptionsPanel`
// (MediaPanels.swift), que guarda o estado. Par do Android: CaptionAmPanel.kt.
// =============================================================================
import SwiftUI

/// No arrasto, o motor recebe no máximo um pedido a cada 60 ms e o último valor nunca se
/// perde; fora do arrasto, tudo vai na hora. O gesto inteiro é UM passo de desfazer.
final class CaptionLive: ObservableObject {
    private(set) var dragging = false
    private var last = Date.distantPast
    private var waiting: (() -> Void)?
    private var timer: DispatchWorkItem?

    func begin() { dragging = true; last = .distantPast }
    func end() { flush(); dragging = false }
    func send(_ work: @escaping () -> Void) {
        timer?.cancel(); timer = nil; waiting = nil
        guard dragging else { work(); return }
        let wait = 0.06 - Date().timeIntervalSince(last)
        guard wait > 0 else { last = Date(); work(); return }
        waiting = work
        let item = DispatchWorkItem { [weak self] in self?.flush() }
        timer = item
        DispatchQueue.main.asyncAfter(deadline: .now() + wait, execute: item)
    }
    private func flush() {
        timer?.cancel(); timer = nil
        guard let work = waiting else { return }
        waiting = nil; last = Date()
        work()
    }
}

/// Uma régua que muda as opções da legenda. `scale`: o que a pessoa lê = valor × escala (% na maioria).
@MainActor
struct CapRuler: View {
    @EnvironmentObject private var model: AureaModel
    let label: String
    let value: Float
    let range: ClosedRange<Float>
    let reset: Float
    let tag: String
    let gesture: String
    let live: CaptionLive
    var scale: Float = 100
    var unit = "%"
    var decimals = 0
    var step: Float = 0.5
    let onChange: (Float) -> Void
    var body: some View {
        T3DRow(label: label, value: value * scale, step: step, range: (range.lowerBound * scale)...(range.upperBound * scale),
               unit: unit, decimals: decimals, reset: reset * scale, rowTag: tag,
               onStart: { live.begin(); model.beginGesture(gesture) }, onValue: apply,
               onEnd: { live.end(); model.endGesture() }, onCommit: apply)
            .accessibilityIdentifier(tag)
    }
    private func apply(_ shown: Float) { onChange((shown / scale).clamped(to: range)) }
}

/// Número inteiro (palavras, linhas, letras, quadros): a régua segue o dedo e só grava o que mudou.
@MainActor
struct CapCount: View {
    @EnvironmentObject private var model: AureaModel
    let label: String
    let value: Int
    let range: ClosedRange<Int>
    let reset: Int
    let tag: String
    let gesture: String
    let live: CaptionLive
    let onChange: (Int) -> Void
    @State private var sent: Int?
    var body: some View {
        T3DRow(label: label, value: Float(value), step: 0.06, range: Float(range.lowerBound)...Float(range.upperBound),
               reset: Float(reset), rowTag: tag,
               onStart: { sent = value; live.begin(); model.beginGesture(gesture) }, onValue: drag,
               onEnd: { live.end(); model.endGesture(); sent = nil }, onCommit: { sent = nil; drag($0) })
            .accessibilityIdentifier(tag)
    }
    private func drag(_ shown: Float) {
        let n = Int(shown.rounded()).clamped(to: range)
        guard n != (sent ?? value) else { return }
        if sent != nil { sent = n }
        onChange(n)
    }
}

/// A página rolável de uma aba: 6 pt de margem (a dos cartões) e cada aba com a própria posição.
struct CapPage<Content: View>: View {
    private let id: String
    private let content: () -> Content
    init(_ id: String, @ViewBuilder content: @escaping () -> Content) { self.id = id; self.content = content }
    var body: some View {
        ScrollView(.vertical) {
            VStack(alignment: .leading, spacing: 0, content: content)
                .frame(maxWidth: .infinity, alignment: .leading)
                .padding(.horizontal, 6).padding(.bottom, 24)
        }
        .id(id)
    }
}

/// "Do estilo": desliga o ajuste próprio desta parte.
struct CapFromStyle: View {
    let tag: String
    let action: () -> Void
    var body: some View {
        AmNavRow(glyph: CupertinoGlyph.ArrowCounterclockwise, label: AureaText.t("cap046_from_style"), tag: tag + ".fromStyle", chevron: false, action: action)
    }
}

/// Em que mexer: a faixa toda ou só as legendas escolhidas.
struct CapScope: View {
    let count: Int
    let onBlocks: Bool
    let tag: String
    let onPick: (Bool) -> Void
    var body: some View {
        AmChoiceRow(label: AureaText.t("cap053_apply_to"), options: [AureaText.t("cap053_scope_track"), AureaText.t("cap053_scope_selected", count)],
                    selected: onBlocks ? 1 : 0, tag: tag) { onPick($0 == 1) }
    }
}

/// O conteúdo da aba Estilo: a mesma tela para a faixa e para as legendas escolhidas. Com
/// `track` nulo não há tamanho, altura nem palavras por legenda (são da faixa).
@MainActor
struct CaptionStyleAm: View {
    /// O que só a faixa tem.
    struct Track {
        let size: Binding<Float>
        let posY: Binding<Float>
        let words: Int
        let onWords: (Int) -> Void
    }
    @EnvironmentObject private var model: AureaModel
    @Binding var look: CaptionLook
    @Binding var style: Int
    @Binding var motion: Int
    @Binding var highlight: Bool
    @Binding var uppercase: Bool
    let preview: CaptionPreview?
    let enabled: Bool
    let live: CaptionLive
    var track: Track? = nil
    let openFonts: () -> Void
    /// Manda ao motor; verdadeiro = a aparência deixou de ser a do modelo escolhido.
    let commit: (Bool) -> Void
    private static let base = CaptionLook()

    var body: some View {
        VStack(alignment: .leading, spacing: 0) {
            sample
            AnyView(textCard)
            AnyView(motionCard)
            AnyView(highlightCard)
            AnyView(strokeCard)
            AnyView(boxCard)
            AnyView(shadowCard)
            AnyView(positionCard)
        }
    }

    @ViewBuilder private var sample: some View {
        if let preview {
            CaptionSampleView(preview: preview, text: AureaText.t("cap046_sample"), size: 20)
                .frame(maxWidth: .infinity).padding(.vertical, 12)
                .background(Color(red: 0.23, green: 0.25, blue: 0.28), in: RoundedRectangle(cornerRadius: AmMetrics.radius))
                .padding(.top, FxParamMath.LIST_GAP)
                .accessibilityIdentifier("captions.sample")
        }
    }

    private var textCard: some View {
        let own = CaptionLook.font | CaptionLook.fill | CaptionLook.layout
        let family = look.has(CaptionLook.font) && !look.fontFamily.isEmpty ? look.fontFamily : AureaText.t("cap046_from_style")
        return AmCard(AureaText.t("panel_texto"), id: "captions.text") {
            AmNavRow(glyph: CupertinoGlyph.Textformat, label: AureaText.t("panel_fonte"), tag: "captions.font", value: family, enabled: enabled, action: openFonts)
            if let track {
                CapRuler(label: AureaText.t("panel_tamanho"), value: track.size.wrappedValue, range: 0.02...0.25, reset: 0.065,
                         tag: "captions.size", gesture: "tamanho da legenda", live: live, decimals: 1, step: 0.05) {
                    track.size.wrappedValue = $0; commit(false)
                }
            }
            // Sem cor própria, a amostra mostra a do modelo.
            color("captions.fill", look.has(CaptionLook.fill) ? look.fillColor : preview?.fill ?? look.fillColor) { c in
                change { $0.set(CaptionLook.fill, true); $0.fillColor = c }
            }
            AmToggleRow(label: AureaText.t("pn_caption_uppercase"), on: uppercase, id: "captions.uppercase", enabled: enabled) { uppercase = $0; commit(false) }
            AmChoiceRow(label: AureaText.t("cap053_align"),
                        options: ["cap053_align_left", "cap053_align_center", "cap053_align_right"].map { AureaText.t($0) },
                        selected: look.align.clamped(to: 0...2), tag: "captions.align", enabled: enabled) { i in
                change { $0.set(CaptionLook.layout, true); $0.align = i }
            }
            ruler("cap053_line_spacing", look.lineSpacing, 0.8...2, Self.base.lineSpacing, "captions.lineSpacing", "entrelinha da legenda") { v in
                change { $0.set(CaptionLook.layout, true); $0.lineSpacing = v }
            }
            if look.has(own) { CapFromStyle(tag: "captions.text") { change { $0.set(own, false) } } }
        }
    }

    private var motionCard: some View {
        AmCard(AureaText.t("caption_star_motion"), id: "captions.motion") {
            if let track {
                CapCount(label: AureaText.t("pn_caption_words_per_caption"), value: track.words, range: 1...12, reset: 4,
                         tag: "captions.words", gesture: "palavras por legenda", live: live, onChange: track.onWords)
            }
            AmChoiceRow(label: AureaText.t("ui3d_tab_anim"), options: ["caption_star_cut", "pn_caption_style_highlight", "edt_tp_pop"].map { AureaText.t($0) },
                        selected: style == 5 ? 2 : highlight ? 1 : 0, tag: "captions.motion.kind", enabled: enabled) { i in
                style = [0, 2, 5][i]; motion = 0; highlight = i != 0; commit(true)
            }
        }
    }

    private var highlightCard: some View {
        AmCard(AureaText.t("pn_caption_style_highlight"), id: "captions.highlight", on: highlight, onSwitch: { highlight = $0; commit(false) }) {
            color("captions.highlight.color", look.highlightColor, alpha: false) { c in change { $0.highlightColor = c } }
        }
    }

    // As partes: o estado de agora vem da amostra do motor (modelo + o que foi mexido). Ao ligar
    // uma parte que vinha do modelo, a cor de partida é a que está na tela.
    private var strokeCard: some View {
        let width: Float = look.has(CaptionLook.stroke) ? look.strokeFrac : preview?.strokeFrac ?? 0
        let tint: [Float] = look.has(CaptionLook.stroke) || (preview?.strokeFrac ?? 0) <= 0.001 ? look.strokeColor : preview?.stroke ?? look.strokeColor
        return part("panel_contorno", "captions.stroke", CaptionLook.stroke, on: width > 0.001, onSwitch: { on in
            change { $0.strokeFrac = on ? Self.base.strokeFrac : 0; $0.strokeColor = tint; $0.set(CaptionLook.stroke, true) }
        }) {
            ruler("panel_espessura", width, 0...0.3, Self.base.strokeFrac, "captions.stroke.width", "contorno da legenda", step: 0.1) { v in
                change { $0.strokeFrac = v; $0.strokeColor = tint; $0.set(CaptionLook.stroke, true) }
            }
            color("captions.stroke.color", tint) { c in
                change { l in
                    if !l.has(CaptionLook.stroke) { l.strokeFrac = width }
                    l.strokeColor = c; l.set(CaptionLook.stroke, true)
                }
            }
        }
    }

    private var boxCard: some View {
        let on = look.has(CaptionLook.box) ? look.boxOn : preview?.box == true
        let tint: [Float] = look.has(CaptionLook.box) || preview?.box != true ? look.boxColor : preview?.boxColor ?? look.boxColor
        return part("panel_fundo", "captions.box", CaptionLook.box, on: on, onSwitch: { v in
            change { $0.boxOn = v; $0.boxColor = tint; $0.set(CaptionLook.box, true) }
        }) {
            color("captions.box.color", tint) { c in change { $0.boxOn = true; $0.boxColor = c; $0.set(CaptionLook.box, true) } }
            ruler("cap_am_margin", look.boxPadding, 0...1, Self.base.boxPadding, "captions.box.padding", "margem do fundo da legenda") { v in
                change { $0.boxPadding = v; $0.boxOn = true; $0.boxColor = tint; $0.set(CaptionLook.box, true) }
            }
            ruler("cap_am_corners", look.boxRadius, 0...1, Self.base.boxRadius, "captions.box.radius", "cantos do fundo da legenda") { v in
                change { $0.boxRadius = v; $0.boxOn = true; $0.boxColor = tint; $0.set(CaptionLook.box, true) }
            }
        }
    }

    private var shadowCard: some View {
        let on = look.has(CaptionLook.shadow) ? look.shadowOn : preview?.shadow == true
        let tint: [Float] = look.has(CaptionLook.shadow) || preview?.shadow != true ? look.shadowColor : preview?.shadowColor ?? look.shadowColor
        return part("panel_sombra", "captions.shadow", CaptionLook.shadow, on: on, onSwitch: { v in
            change { $0.shadowOn = v; $0.shadowColor = tint; $0.set(CaptionLook.shadow, true) }
        }) {
            color("captions.shadow.color", tint) { c in change { $0.shadowOn = true; $0.shadowColor = c; $0.set(CaptionLook.shadow, true) } }
            ruler("cap_am_blur", look.shadowBlur, 0...0.5, Self.base.shadowBlur, "captions.shadow.blur", "desfoque da sombra da legenda", step: 0.2) { v in
                change { $0.shadowBlur = v; $0.shadowOn = true; $0.shadowColor = tint; $0.set(CaptionLook.shadow, true) }
            }
        }
    }

    @ViewBuilder private var positionCard: some View {
        if let track {
            AmCard(AureaText.t("cap_am_position"), id: "captions.position") {
                ruler("cap_am_height", track.posY.wrappedValue, 0.1...0.9, 0.78, "captions.posY", "altura da legenda", step: 0.2) {
                    track.posY.wrappedValue = $0; commit(false)
                }
            }
        }
    }

    // MARK: peças

    private func change(_ edit: (inout CaptionLook) -> Void) {
        var next = look
        edit(&next)
        look = next
        commit(true)
    }

    private func ruler(_ key: String, _ value: Float, _ range: ClosedRange<Float>, _ reset: Float, _ tag: String, _ gesture: String,
                       step: Float = 0.5, _ set: @escaping (Float) -> Void) -> some View {
        CapRuler(label: AureaText.t(key), value: value, range: range, reset: reset, tag: tag, gesture: gesture, live: live, step: step, onChange: set)
    }

    /// Cor da legenda: abre o seletor do app; a sessão inteira vira um passo de desfazer.
    private func color(_ tag: String, _ rgba: [Float], alpha: Bool = true, _ set: @escaping ([Float]) -> Void) -> some View {
        let key = AureaText.t("panel_cor")
        return AmColorRow(label: key, rgba: rgba, tag: tag) {
            guard enabled else { return }
            live.begin(); model.beginGesture(tag)
            model.colorSheet = ColorSheetRequest(title: key, initial: rgba, withAlpha: alpha, onChange: { r, g, b, a in
                set([r, g, b, alpha ? a : 1])
            }, onDone: { live.end(); model.endGesture() })
        }
    }

    /// Cartão de uma parte da aparência que pode ficar "do estilo": o interruptor diz se ela
    /// aparece; o ↺ no fim devolve ao modelo (só quando foi mexida).
    private func part<Content: View>(_ key: String, _ tag: String, _ bit: Int, on: Bool, onSwitch: @escaping (Bool) -> Void,
                                     @ViewBuilder content: @escaping () -> Content) -> some View {
        AmCard(AureaText.t(key), id: tag, startOpen: false, on: on, onSwitch: onSwitch) {
            content()
            if look.has(bit) { CapFromStyle(tag: tag) { change { $0.set(bit, false) } } }
        }
    }
}

/// Os modelos todos à vista, em três colunas (no lugar da fileira que rolava de lado).
@MainActor
struct CaptionTemplateGrid: View {
    @EnvironmentObject private var model: AureaModel
    let selected: String?
    let enabled: Bool
    let onPick: (String) -> Void
    private let columns = Array(repeating: GridItem(.flexible(), spacing: 6), count: 3)
    var body: some View {
        LazyVGrid(columns: columns, spacing: 6) {
            ForEach(CaptionTemplates.list(model.engine), id: \.id) { item in card(item) }
        }
        .padding(.horizontal, 6).padding(.vertical, 3)
    }
    private func card(_ item: CaptionTemplateItem) -> some View {
        let on = selected == item.id
        let shape = RoundedRectangle(cornerRadius: 6)
        return Button { onPick(item.id) } label: {
            VStack(spacing: 4) {
                CaptionSampleView(preview: item.preview, text: "Aa", size: 22)
                    .frame(maxWidth: .infinity).frame(height: 50)
                    .background(Color(red: 0.23, green: 0.25, blue: 0.28))
                    .clipShape(shape)
                    .overlay(shape.strokeBorder(on ? AureaColors.accent : Color.clear, lineWidth: 1.5))
                Text(item.label).font(.aurea(size: 11)).lineLimit(1).foregroundStyle(on ? AureaColors.accent : AureaColors.text)
            }
            .padding(.bottom, 4).contentShape(Rectangle())
        }
        .buttonStyle(AureaPressStyle()).disabled(!enabled)
        .accessibilityLabel(item.label)
        .accessibilityAddTraits(on ? .isSelected : [])
        .accessibilityIdentifier("captions.template." + item.id)
    }
}
