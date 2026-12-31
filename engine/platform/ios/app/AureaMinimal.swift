// EFEITOS E 3D SEM CAIXAS (aprovado pelo dono em 31/12/2026). Uma regra só: nada de
// caixa dentro de caixa. O escolhido é texto claro com a BOLINHA da marca embaixo; o
// resto fica apagado. O ajuste é nome e valor em cima, a régua do Aurea embaixo e o ◆
// da própria linha na ponta. Vale só com `\.aureaMin` ligado (painéis de Efeitos e 3D);
// o modo Edição segue como era. Par do Android: AureaMinimal.kt.
import SwiftUI

private struct AureaMinKey: EnvironmentKey { static let defaultValue = false }
private struct InMinStripKey: EnvironmentKey { static let defaultValue = false }
private struct MinTabTitlesKey: EnvironmentKey { static let defaultValue: Set<String> = [] }
extension EnvironmentValues {
    /// Títulos que a aba aberta já diz (painel 3D sem caixas): o grupo com um deles vem sem cabeçalho.
    var minTabTitles: Set<String> {
        get { self[MinTabTitlesKey.self] }
        set { self[MinTabTitlesKey.self] = newValue }
    }
    /// Ligado dentro dos painéis de Efeitos e 3D: as peças comuns desenham sem caixa.
    var aureaMin: Bool {
        get { self[AureaMinKey.self] }
        set { self[AureaMinKey.self] = newValue }
    }
    /// Dentro de uma `MinStrip` que já rola: as grades de materiais viram pedaços da mesma fileira.
    var inMinStrip: Bool {
        get { self[InMinStripKey.self] }
        set { self[InMinStripKey.self] = newValue }
    }
}

enum MinDims {
    static let side: CGFloat = 14
    static let head: CGFloat = 26
    static let ruler: CGFloat = 30
    static let line: CGFloat = 48
    static let key: CGFloat = 44
    static let tabs: CGFloat = 44
    static let thumb: CGFloat = 56
    static let dot: CGFloat = 5
}

/// Tinta do que está escolhido e do que não está.
func minInk(_ on: Bool) -> Color { on ? AureaColors.text : AureaColors.muted }
func minFont(_ on: Bool, _ size: CGFloat = 14) -> Font { .aurea(size: size, weight: on ? .bold : .medium) }

/// A bolinha da marca. Desligada guarda o lugar, para nada pular.
struct MinDot: View {
    let on: Bool
    var body: some View {
        Circle().fill(on ? AureaSkin.brand : Color.clear)
            .frame(width: MinDims.dot, height: MinDims.dot)
            .accessibilityHidden(true)
    }
}

struct MinTab: Identifiable {
    let id: String
    let label: String
    let tag: String
}

/// As abas: palavras que correm para o lado; a aberta fica clara, com a bolinha embaixo.
struct MinTabs: View {
    let tabs: [MinTab]
    let selected: String?
    var size: CGFloat = 14.5
    var height: CGFloat = MinDims.tabs
    let onTab: (String) -> Void

    var body: some View {
        ScrollViewReader { proxy in
            ScrollView(.horizontal, showsIndicators: false) {
                HStack(spacing: 0) {
                    ForEach(tabs) { tab in face(tab).id(tab.id) }
                }
                .padding(.horizontal, 4)
            }
            .frame(height: height)
            .onAppear { if let selected { proxy.scrollTo(selected) } }
            .onChange(of: selected) { id in
                guard let id else { return }
                withAnimation(.easeOut(duration: 0.2)) { proxy.scrollTo(id) }
            }
        }
        .accessibilityElement(children: .contain)
    }

    private func face(_ tab: MinTab) -> some View {
        let on: Bool = tab.id == selected
        return Button { onTab(tab.id) } label: {
            VStack(spacing: 3) {
                Text(tab.label).font(minFont(on, size)).foregroundStyle(minInk(on)).lineLimit(1).fixedSize()
                    .padding(.top, MinDims.dot + 3)
                MinDot(on: on)
            }
            .padding(.horizontal, 10)
            .frame(minWidth: 44).frame(height: height)
            .contentShape(Rectangle())
        }
        .buttonStyle(AureaPressStyle(shrink: 0.96))
        .accessibilityLabel(tab.label)
        .accessibilityAddTraits(on ? .isSelected : [])
        .accessibilityIdentifier(tab.tag)
    }
}

private struct MinDiamond: Shape {
    func path(in r: CGRect) -> Path {
        let b = r.insetBy(dx: 0.75, dy: 0.75)
        var p = Path()
        p.move(to: CGPoint(x: b.midX, y: b.minY)); p.addLine(to: CGPoint(x: b.maxX, y: b.midY))
        p.addLine(to: CGPoint(x: b.midX, y: b.maxY)); p.addLine(to: CGPoint(x: b.minX, y: b.midY)); p.closeSubpath()
        return p
    }
}

/// O ◆ da linha: cheio = keyframe aqui; contorno na marca = animado; contorno apagado = nenhum.
struct MinKey: View {
    let look: KeyframeLook
    let label: String
    let tag: String
    var enabled = true
    let onTap: () -> Void

    var body: some View {
        let line: Color = look == .none ? AureaColors.muted.opacity(0.6) : AureaSkin.brand
        return Button(action: onTap) {
            MinDiamond().fill(look == .keyHere ? AureaSkin.brand : Color.clear)
                .overlay(MinDiamond().stroke(line, style: StrokeStyle(lineWidth: 1.5, lineJoin: .round)))
                .frame(width: 13, height: 13)
                .frame(width: MinDims.key, height: MinDims.key)
                .contentShape(Rectangle())
        }
        .buttonStyle(AureaPressStyle())
        .disabled(!enabled)
        .opacity(enabled ? 1 : 0.4)
        .accessibilityLabel(AureaText.t(look == .keyHere ? "panel_tirar_keyframe_daqui" : "panel_marcar_keyframe_aqui") + " · " + label)
        .accessibilityIdentifier(tag)
    }
}

/// O nome de uma linha, com o selo de expressão; toque escolhe, segurar abre o menu.
private struct MinName: View {
    let label: String
    let selected: Bool
    let enabled: Bool
    let expression: ExpressionLook
    var lines = 1
    let onTap: (() -> Void)?
    let onLong: (() -> Void)?
    let onDouble: (() -> Void)?

    var body: some View {
        let row = HStack(spacing: 6) {
            Text(label).font(.aurea(size: 13.5, weight: selected ? .semibold : .medium)).foregroundStyle(minInk(selected))
                .lineLimit(lines).truncationMode(.tail)
            if expression != .none { ExpressionBadge(look: expression) }
            Spacer(minLength: 0)
        }
        .frame(maxHeight: .infinity)
        .contentShape(Rectangle())
        if onTap == nil && onLong == nil {
            row
        } else {
            row
                .onTapGesture(count: onDouble == nil ? 1 : 2) { if enabled { if let onDouble { onDouble() } else { onTap?() } } }
                .modifier(MinSingleTap(on: onDouble != nil && enabled, action: { onTap?() }))
                .onLongPressGesture(minimumDuration: 0.5) { if enabled { onLong?() } }
                .accessibilityElement(children: .combine)
                .accessibilityLabel(label)
                .accessibilityAddTraits(selected ? [.isButton, .isSelected] : .isButton)
                .accessibilityAction { if enabled { onTap?() } }
        }
    }
}

/// O toque simples depois do duplo (só quando a linha tem os dois).
private struct MinSingleTap: ViewModifier {
    let on: Bool
    let action: () -> Void
    func body(content: Content) -> some View {
        if on { content.onTapGesture(perform: action) } else { content }
    }
}

/// O AJUSTE: nome à esquerda e valor à direita (texto puro), a régua embaixo e o ◆ na ponta.
/// Sem `onKey` o lugar do ◆ fica vazio, para as réguas terem a mesma largura. `values` troca o
/// valor único por um conteúdo próprio (os eixos de um ponto).
struct MinParam<Ruler: View>: View {
    let label: String
    var value = ""
    var tag: String? = nil
    var selected = false
    var enabled = true
    var look: KeyframeLook = .none
    var keyTag = "min.key"
    var expression: ExpressionLook = .none
    var aux: String? = nil
    var onKey: (() -> Void)? = nil
    var onLabel: (() -> Void)? = nil
    var onLabelLong: (() -> Void)? = nil
    var onLabelDouble: (() -> Void)? = nil
    var onValue: (() -> Void)? = nil
    var values: AnyView? = nil
    @ViewBuilder let ruler: () -> Ruler

    var body: some View {
        HStack(spacing: 0) {
            VStack(spacing: 0) {
                HStack(spacing: 0) {
                    MinName(label: label, selected: selected, enabled: enabled, expression: expression,
                            onTap: onLabel ?? {}, onLong: onLabelLong, onDouble: onLabelDouble)
                    if let values { values } else { valueText }
                }
                .frame(height: MinDims.head)
                ruler().frame(maxWidth: .infinity).frame(height: MinDims.ruler)
            }
            if let onKey {
                MinKey(look: look, label: label, tag: keyTag, enabled: enabled, onTap: onKey)
            } else {
                Color.clear.frame(width: MinDims.key, height: MinDims.key)
            }
        }
        .padding(.leading, MinDims.side)
        .frame(height: MinDims.head + MinDims.ruler)
        .opacity(enabled ? 1 : 0.45)
        .accessibilityElement(children: .contain)
        .modifier(OptionalIdentifier(tag: tag))
    }

    @ViewBuilder private var valueText: some View {
        let full: String = (aux ?? "").isEmpty ? value : (aux ?? "") + " " + value
        let text = Text(full).font(.aurea(size: 13.5, weight: .semibold).monospacedDigit()).foregroundStyle(AureaColors.text)
            .lineLimit(1).fixedSize()
            .padding(.leading, 10)
            .frame(minWidth: 56, alignment: .trailing).frame(maxHeight: .infinity)
            .contentShape(Rectangle())
            .keepLtr()
        if let onValue {
            Button(action: onValue) { text }.buttonStyle(AureaPressStyle(shrink: 0.96)).disabled(!enabled)
                .accessibilityLabel(label).accessibilityValue(full)
        } else {
            text.accessibilityHidden(true)
        }
    }
}

/// Um eixo de um ponto: a letra e o valor em texto. Toque escolhe (de novo: teclado); segurar abre o teclado.
struct MinAxis: View {
    let name: String
    let text: String
    let on: Bool
    let label: String
    let spoken: String
    var enabled = true
    let tag: String
    let onTap: () -> Void
    let onLong: () -> Void
    var body: some View {
        HStack(spacing: 4) {
            Text(name).font(.aurea(size: 12, weight: .bold)).foregroundStyle(on ? AureaSkin.brand : AureaColors.muted)
            Text(text).font(.aurea(size: 13.5, weight: on ? .semibold : .medium).monospacedDigit()).foregroundStyle(minInk(on)).lineLimit(1).fixedSize()
        }
        .padding(.leading, 9).frame(maxHeight: .infinity).contentShape(Rectangle())
        .onTapGesture { if enabled { onTap() } }
        .onLongPressGesture(minimumDuration: 0.5) { if enabled { onLong() } }
        .accessibilityElement(children: .ignore)
        .accessibilityLabel(label).accessibilityValue(spoken)
        .accessibilityAddTraits(on ? [.isButton, .isSelected] : .isButton)
        .accessibilityAction { if enabled { onTap() } }
        .accessibilityIdentifier(tag)
    }
}

/// Linha de um valor só (interruptor, cor, escolha): nome à esquerda, controle à direita e o ◆ na ponta.
/// `keySlot` falso: a linha é mais larga e o controle encosta na ponta (telas sem keyframe).
struct MinLine<Control: View>: View {
    let label: String
    var tag: String? = nil
    var selected = false
    var enabled = true
    var look: KeyframeLook = .none
    var keyTag = "min.key"
    var expression: ExpressionLook = .none
    var keySlot = true
    var onKey: (() -> Void)? = nil
    var onLabel: (() -> Void)? = nil
    var onLabelLong: (() -> Void)? = nil
    @ViewBuilder let control: () -> Control

    var body: some View {
        HStack(spacing: 0) {
            MinName(label: label, selected: selected, enabled: enabled, expression: expression, lines: 2,
                    onTap: onLabel, onLong: onLabelLong, onDouble: nil)
                .frame(minHeight: MinDims.line)
            Spacer().frame(width: 10)
            control()
            if let onKey {
                MinKey(look: look, label: label, tag: keyTag, enabled: enabled, onTap: onKey)
            } else {
                Spacer().frame(width: keySlot ? MinDims.key : MinDims.side)
            }
        }
        .padding(.leading, MinDims.side)
        .frame(minHeight: MinDims.line)
        .fixedSize(horizontal: false, vertical: true)
        .opacity(enabled ? 1 : 0.45)
        .accessibilityElement(children: .contain)
        .modifier(OptionalIdentifier(tag: tag))
    }
}

/// Um item de fileira: a figura solta, o nome e a bolinha. `dim` = desligado; `width` nulo = pelo nome.
struct MinItem<Figure: View>: View {
    let label: String
    let on: Bool
    var tag: String? = nil
    var width: CGFloat? = MinDims.thumb + 8
    var figure: CGFloat = MinDims.thumb
    var dim = false
    var enabled = true
    var lines = 1
    var dot = true
    var onLong: (() -> Void)? = nil
    let onTap: (() -> Void)?
    @ViewBuilder let content: () -> Figure

    var body: some View {
        let face = VStack(spacing: 0) {
            content().frame(width: figure, height: figure).opacity(dim ? 0.3 : 1)
            Text(label).font(minFont(on, 11.5)).foregroundStyle(minInk(on))
                .lineLimit(lines).truncationMode(.tail).multilineTextAlignment(.center)
                .padding(.top, 5)
            if dot { MinDot(on: on).padding(.top, 4) }
        }
        .modifier(MinItemWidth(width: width, figure: figure))
        .contentShape(Rectangle())
        Group {
            if let onTap {
                face.onTapGesture { if enabled { onTap() } }
                    .modifier(MinItemLong(action: enabled ? onLong : nil))
                    .accessibilityElement(children: .ignore)
                    .accessibilityAddTraits(on ? [.isButton, .isSelected] : .isButton)
                    .accessibilityAction { if enabled { onTap() } }
            } else {
                face.accessibilityElement(children: .ignore)
                    .accessibilityAddTraits(on ? .isSelected : [])
            }
        }
        .accessibilityLabel(label)
        .modifier(OptionalIdentifier(tag: tag))
    }
}

private struct MinItemWidth: ViewModifier {
    let width: CGFloat?
    let figure: CGFloat
    func body(content: Content) -> some View {
        if let width { content.frame(width: width) } else { content.frame(minWidth: figure + 8, maxWidth: 118).fixedSize(horizontal: true, vertical: false) }
    }
}

private struct MinItemLong: ViewModifier {
    let action: (() -> Void)?
    func body(content: Content) -> some View {
        if let action { content.onLongPressGesture(minimumDuration: 0.4, perform: action) } else { content }
    }
}

/// A BARRA DE KEYFRAMES do ajuste escolhido, sempre à vista no pé do painel: anterior · ◆ · próximo ·
/// curva · expressão. O que não vale para o ajuste fica apagado, no mesmo lugar.
struct MinKeyBar: View {
    let look: KeyframeLook
    var onPrevious: (() -> Void)? = nil
    var onKey: (() -> Void)? = nil
    var onKeyLong: (() -> Void)? = nil
    var onNext: (() -> Void)? = nil
    var curveOn = false
    var onCurve: (() -> Void)? = nil
    var expression: ExpressionLook = .none
    var onExpression: (() -> Void)? = nil

    var body: some View {
        HStack(spacing: 0) {
            Spacer(minLength: 0)
            cell("panel.keys.previous", "panel_keyframe_anterior", onPrevious) { MinStepKey(next: false) }
            Spacer(minLength: 0)
            cell("panel.rail.keyframe", look == .keyHere ? "panel_tirar_keyframe_daqui" : "panel_marcar_keyframe_aqui", onKey, long: onKeyLong) {
                KeyframeDiamondIcon(look: look, enabled: true)
            }
            Spacer(minLength: 0)
            cell("panel.keys.next", "panel_proximo_keyframe", onNext) { MinStepKey(next: true) }
            Spacer(minLength: 0)
            cell("panel.rail.curve", "panel_curva", onCurve) { CurveRailIcon(enabled: true, animated: curveOn) }
            Spacer(minLength: 0)
            cell("panel.rail.expression", "panel_expressao_3c65", onExpression) {
                Text("=").font(.aurea(size: 22, weight: .medium))
                    .foregroundStyle(expression == .none ? AureaColors.text : AureaColors.accent)
            }
            Spacer(minLength: 0)
        }
        .frame(height: MinDims.key)
        .accessibilityElement(children: .contain)
        .accessibilityIdentifier("panel.keys")
    }

    @ViewBuilder
    private func cell<Icon: View>(_ id: String, _ key: String, _ action: (() -> Void)?, long: (() -> Void)? = nil,
                                  @ViewBuilder icon: () -> Icon) -> some View {
        let face = icon().frame(width: 52, height: MinDims.key).contentShape(Rectangle())
            .opacity(action == nil ? 0.28 : 1)
        if let action {
            face.onTapGesture(perform: action)
                .modifier(MinItemLong(action: long))
                .accessibilityElement(children: .ignore)
                .accessibilityLabel(AureaText.t(key))
                .accessibilityAddTraits(.isButton)
                .accessibilityAction(.default, action)
                .modifier(MinDeleteAllAction(action: long))
                .accessibilityIdentifier(id)
        } else {
            face.accessibilityElement(children: .ignore)
                .accessibilityLabel(AureaText.t(key))
                .accessibilityAddTraits(.isButton)
                .disabled(true)
                .accessibilityIdentifier(id)
        }
    }
}

private struct MinDeleteAllAction: ViewModifier {
    let action: (() -> Void)?
    func body(content: Content) -> some View {
        if let action { content.accessibilityAction(named: AureaText.t("om_panel_delete_all_keyframes_q"), action) } else { content }
    }
}

/// ‹◆ e ◆›: ir ao keyframe do lado.
private struct MinStepKey: View {
    let next: Bool
    var body: some View {
        Canvas { context, size in
            let w: CGFloat = 1.7, r: CGFloat = 4.5
            let cy: CGFloat = size.height / 2, cx: CGFloat = r + w
            var diamond = Path()
            diamond.move(to: CGPoint(x: cx, y: cy - r)); diamond.addLine(to: CGPoint(x: cx + r, y: cy))
            diamond.addLine(to: CGPoint(x: cx, y: cy + r)); diamond.addLine(to: CGPoint(x: cx - r, y: cy)); diamond.closeSubpath()
            context.fill(diamond, with: .color(AureaColors.text))
            let x: CGFloat = size.width - 6, a: CGFloat = 4
            var arrow = Path()
            arrow.move(to: CGPoint(x: x, y: cy - a)); arrow.addLine(to: CGPoint(x: x + a, y: cy)); arrow.addLine(to: CGPoint(x: x, y: cy + a))
            context.stroke(arrow, with: .color(AureaColors.text), style: StrokeStyle(lineWidth: w, lineCap: .round, lineJoin: .round))
        }
        .frame(width: 24, height: 14)
        .scaleEffect(x: next ? 1 : -1, y: 1)
        .keepLtr()
    }
}

/// Quanto vale um risco: a faixa inteira em ~120 riscos ou o passo da linha, o que for mais fino.
func minRulerStep(unitsPerPoint: Float, lo: Float, hi: Float, decimals: Int) -> Float {
    let least: Float = powf(10, -Float(decimals))
    let raw: Float = abs(unitsPerPoint) * 5.5
    let power: Float = powf(10, floorf(log10f(Swift.max(raw, 1e-6))))
    let picks: [Float] = [5 * power, 2 * power, power]
    let nice: Float = Swift.max(picks.first { $0 <= raw * 1.0001 } ?? power, least)
    guard lo.isFinite, hi.isFinite, hi > lo else { return nice }
    return Swift.max(Swift.min(nice, FxParamMath.sliderRulerStep(min: lo, max: hi, step: least)), least)
}

/// A régua do Aurea das linhas do 3D e das propriedades.
struct MinRuler: View {
    let label: String
    let value: Float
    let unitsPerPoint: Float
    let range: ClosedRange<Float>
    let decimals: Int
    let text: String
    var enabled = true
    var snaps: [Float] = [0]
    var identifier: String? = nil
    let onBegin: () -> Void
    let onValue: (Float) -> Void
    let onEnd: () -> Void

    var body: some View {
        let lo: Float = range.lowerBound, hi: Float = range.upperBound
        let finite: Bool = lo.isFinite && hi.isFinite && hi > lo
        let shown: Float = value.isNaN ? 0 : Swift.min(hi, Swift.max(lo, value))
        let stops: [Float] = snaps.filter { $0.isFinite && $0 >= lo && $0 <= hi }
        return FxRuler(value: shown, step: minRulerStep(unitsPerPoint: unitsPerPoint, lo: lo, hi: hi, decimals: decimals),
                       min: lo, max: hi, snaps: stops, enabled: enabled, identifier: identifier,
                       accessibilityLabel: label, accessibilityValue: text, limits: finite,
                       onBegin: onBegin, onValue: { onValue(Swift.min(hi, Swift.max(lo, $0))) }, onEnd: onEnd)
    }
}

/// Uma opção em palavra: a escolhida fica clara, com a bolinha embaixo.
struct MinWord: View {
    let label: String
    let on: Bool
    var enabled = true
    var tag: String? = nil
    var spoken: String? = nil
    let action: () -> Void
    var body: some View {
        Button(action: action) {
            VStack(spacing: 3) {
                Text(label).font(minFont(on, 13)).foregroundStyle(minInk(on)).lineLimit(1)
                    .padding(.top, MinDims.dot + 3)
                MinDot(on: on)
            }
            .padding(.horizontal, 7)
            .frame(minWidth: 36, minHeight: 44)
            .contentShape(Rectangle())
        }
        .buttonStyle(AureaPressStyle(shrink: 0.96))
        .disabled(!enabled)
        .accessibilityLabel(spoken ?? label)
        .accessibilityAddTraits(on ? .isSelected : [])
        .modifier(OptionalIdentifier(tag: tag))
    }
}

/// Escolha de UMA opção: poucas e curtas viram palavras; muitas, o valor de agora com ⌄ e a lista.
struct MinChoice: View {
    let options: [String]
    let selected: Int
    var enabled = true
    let tag: String
    var label = ""
    let onPick: (Int) -> Void
    private var short: Bool {
        let letters: Int = options.reduce(0) { $0 + $1.count }
        return options.count <= 4 && letters + 2 * options.count <= 26
    }
    var body: some View {
        if short {
            FxSegmented(options: options, selected: selected, enabled: enabled, identifier: tag, label: label, onSelect: onPick)
        } else {
            FxDropdownBox(text: options.indices.contains(selected) ? options[selected] : "—", options: options, selected: selected,
                          enabled: enabled, tag: tag, label: label, onPick: onPick)
        }
    }
}

/// Uma linha que abre o que é dela logo abaixo: nome, o valor de agora e a seta.
struct MinFold<Content: View>: View {
    let label: String
    var value: String? = nil
    let tag: String
    let open: Bool
    let onOpen: (Bool) -> Void
    @ViewBuilder let content: () -> Content

    var body: some View {
        VStack(spacing: 0) {
            Button { withAnimation(.easeOut(duration: 0.18)) { onOpen(!open) } } label: {
                HStack(spacing: 8) {
                    Text(label).font(.aurea(size: 13.5, weight: open ? .bold : .semibold)).foregroundStyle(AureaColors.text).lineLimit(1)
                    Spacer(minLength: 0)
                    if let value {
                        Text(value).font(minFont(false, 13)).foregroundStyle(AureaColors.muted).lineLimit(1).truncationMode(.tail)
                    }
                    CupertinoGlyph.text(CupertinoGlyph.ChevronRight, size: 12, color: AureaColors.muted)
                        .mirrorsInRtl().rotationEffect(.degrees(open ? 90 : 0))
                }
                .padding(.horizontal, MinDims.side)
                .frame(minHeight: MinDims.line)
                .contentShape(Rectangle())
            }
            .buttonStyle(AureaPressStyle(shrink: 1))
            .accessibilityLabel(AureaText.t(open ? "fxui_a11y_section_collapse" : "fxui_a11y_section_expand", label))
            .accessibilityValue(value ?? "")
            .accessibilityIdentifier(tag)
            if open { VStack(spacing: 0) { content() }.padding(.bottom, 6) }
        }
    }
}

/// Fileira que corre para o lado (materiais, ambientes, formas).
struct MinStrip<Content: View>: View {
    var gap: CGFloat = 8
    var tag: String? = nil
    @ViewBuilder let content: () -> Content
    var body: some View {
        ScrollView(.horizontal, showsIndicators: false) {
            HStack(alignment: .top, spacing: gap) { content() }
                .padding(.horizontal, 10).padding(.vertical, 4)
        }
        .environment(\.inMinStrip, true)
        .modifier(OptionalIdentifier(tag: tag))
    }
}

/// O título próprio da barra da seção (nome do efeito ou do objeto 3D) enquanto o painel está aberto.
struct PublishBarTitle: ViewModifier {
    let title: String?
    @EnvironmentObject private var model: AureaModel
    func body(content: Content) -> some View {
        content
            .onAppear { model.panelBarTitle = title }
            .onChange(of: title) { model.panelBarTitle = $0 }
            .onDisappear { if model.panelBarTitle == title { model.panelBarTitle = nil } }
    }
}

/// A MOLDURA sem caixas: as abas em palavras, o conteúdo solto e a barra de keyframes no pé. Sem
/// trilho: o ‹ e o ⋮ são os da barra de cima (`model.panelBarMore`).
struct MinPanelFrame<Content: View>: View {
    let rail: PanelRail
    let tabs: [PanelTab]
    let selectedTab: String?
    let onTab: (String) -> Void
    let scrollContent: Bool
    let trailing: AnyView?
    let onDeleteAll: () -> Void
    let onCurveWarning: () -> Void
    @ViewBuilder let content: () -> Content
    @EnvironmentObject private var model: AureaModel

    var body: some View {
        VStack(spacing: 0) {
            if tabs.count >= 2 {
                MinTabs(tabs: tabs.map { MinTab(id: $0.id, label: $0.label, tag: $0.tag ?? "panel.tab." + $0.id) },
                        selected: selectedTab, onTab: onTab)
            }
            Group {
                if scrollContent {
                    ScrollView(.vertical) { content().frame(maxWidth: .infinity, alignment: .topLeading).padding(.bottom, 10) }
                } else {
                    content()
                }
            }
            .frame(maxWidth: .infinity, maxHeight: .infinity, alignment: .top)
            .accessibilityElement(children: .contain)
            .accessibilityIdentifier("panel.content")
            if let trailing { trailing }
            if rail.keyBar {
                MinKeyBar(look: rail.keyframeLook, onPrevious: rail.onPreviousKey, onKey: rail.onKeyframe,
                          onKeyLong: rail.keyframeLook == .keyHere && rail.onDeleteAllKeyframes != nil ? onDeleteAll : nil,
                          onNext: rail.onNextKey, curveOn: rail.keyframeLook != .none,
                          onCurve: rail.onCurve.map { open in { if rail.curveReady { open() } else { onCurveWarning() } } },
                          expression: rail.expression, onExpression: rail.onExpression)
            }
        }
        .onAppear { model.panelBarMore = rail.moreEntries }
        .onChange(of: rail.moreEntries != nil) { _ in model.panelBarMore = rail.moreEntries }
        .onDisappear { model.panelBarMore = nil }
        .accessibilityElement(children: .contain)
        .accessibilityIdentifier("panel.frame")
    }
}
