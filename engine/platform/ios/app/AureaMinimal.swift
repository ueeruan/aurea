// EFEITOS E 3D SEM CAIXAS (aprovado pelo dono em 31/12/2026). Uma regra só: nada de
// caixa dentro de caixa. O escolhido é texto claro com a BOLINHA da marca embaixo; o
// resto fica apagado. O ajuste é nome e valor em cima, a régua do Aurea embaixo e o ◆
// da própria linha na ponta. Vale só com `\.aureaMin` ligado (painéis de Efeitos e 3D);
// o modo Edição segue como era. Par do Android: AureaMinimal.kt.
import SwiftUI

private struct AureaMinKey: EnvironmentKey { static let defaultValue = false }
private struct MinTrailKey: EnvironmentKey { static let defaultValue = false }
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
    /// Ao lado do trilho (Efeitos): o ◆ dele vale para a linha tocada, e as linhas não repetem o seu.
    var minTrail: Bool {
        get { self[MinTrailKey.self] }
        set { self[MinTrailKey.self] = newValue }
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
    static let trail: CGFloat = 46
    static let trailGap: CGFloat = 8
    static let trailLine: CGFloat = 44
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
    var edge: CGFloat = 4
    let onTab: (String) -> Void

    var body: some View {
        ScrollViewReader { proxy in
            ScrollView(.horizontal, showsIndicators: false) {
                HStack(spacing: 0) {
                    ForEach(tabs) { tab in face(tab).id(tab.id) }
                }
                .padding(.horizontal, edge)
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
    var look: KeyframeLook = .none
    var lines = 1
    let onTap: (() -> Void)?
    let onLong: (() -> Void)?
    let onDouble: (() -> Void)?
    @Environment(\.minTrail) private var bar

    var body: some View {
        // Sem o ◆ ao lado, o ajuste que tem keyframe vem com o nome na cor da marca.
        let ink: Color = bar && look != .none ? AureaSkin.brand : minInk(selected)
        let row = HStack(spacing: 6) {
            Text(label).font(.aurea(size: 13.5, weight: selected ? .semibold : .medium)).foregroundStyle(ink)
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
    @Environment(\.minTrail) private var bar

    @ViewBuilder var body: some View {
        if bar && values == nil { oneLine } else { twoLines }
    }

    /// Ao lado do trilho: nome, régua e valor na mesma altura.
    private var oneLine: some View {
        HStack(spacing: 0) {
            MinName(label: label, selected: selected, enabled: enabled, expression: expression, look: look, lines: 2,
                    onTap: onLabel ?? {}, onLong: onLabelLong, onDouble: onLabelDouble)
                .frame(width: 92)
            ruler().frame(maxWidth: .infinity).frame(height: MinDims.ruler).padding(.leading, 6)
            valueText
        }
        .padding(.leading, MinDims.trailGap).padding(.trailing, 12)
        .frame(height: MinDims.trailLine)
        .opacity(enabled ? 1 : 0.45)
        .accessibilityElement(children: .contain)
        .modifier(OptionalIdentifier(tag: tag))
    }

    private var twoLines: some View {
        HStack(spacing: 0) {
            VStack(spacing: 0) {
                HStack(spacing: 0) {
                    MinName(label: label, selected: selected, enabled: enabled, expression: expression, look: look,
                            onTap: onLabel ?? {}, onLong: onLabelLong, onDouble: onLabelDouble)
                    if let values { values } else { valueText }
                }
                .frame(height: MinDims.head)
                ruler().frame(maxWidth: .infinity).frame(height: MinDims.ruler)
            }
            if bar {
                Spacer().frame(width: MinDims.side)
            } else if let onKey {
                MinKey(look: look, label: label, tag: keyTag, enabled: enabled, onTap: onKey)
            } else {
                Color.clear.frame(width: MinDims.key, height: MinDims.key)
            }
        }
        .padding(.leading, bar ? MinDims.trailGap : MinDims.side)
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
    @Environment(\.minTrail) private var bar

    var body: some View {
        HStack(spacing: 0) {
            MinName(label: label, selected: selected, enabled: enabled, expression: expression, look: look, lines: 2,
                    onTap: onLabel, onLong: onLabelLong, onDouble: nil)
                .frame(minHeight: bar ? MinDims.trailLine : MinDims.line)
            Spacer().frame(width: 10)
            control()
            if let onKey, !bar {
                MinKey(look: look, label: label, tag: keyTag, enabled: enabled, onTap: onKey)
            } else {
                Spacer().frame(width: keySlot && !bar ? MinDims.key : MinDims.side)
            }
        }
        .padding(.leading, bar ? MinDims.trailGap : MinDims.side)
        .frame(minHeight: bar ? MinDims.trailLine : MinDims.line)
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
                .overlay { if dim { CupertinoGlyph.text(CupertinoGlyph.EyeSlash, size: 22, color: AureaColors.text) } }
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

/// O que o trilho de Efeitos oferece além do ◆ e da curva: os menus de copiar e de mais, e o +.
struct MinTrail {
    var copy: (() -> [MenuEntry])? = nil
    var more: (() -> [MenuEntry])? = nil
    var onAdd: (() -> Void)? = nil
}

/// A miniatura em folha do trilho: dois cantos opostos bem redondos.
let minLeafShape = AureaLeaf(topLeft: 11, topRight: 4, bottomRight: 11, bottomLeft: 4)

private struct MinCurveGlyph: Shape {
    func path(in r: CGRect) -> Path {
        var p = Path()
        p.move(to: CGPoint(x: r.minX + 2, y: r.maxY - 3))
        p.addCurve(to: CGPoint(x: r.maxX - 1, y: r.minY + 2),
                   control1: CGPoint(x: r.minX + r.width * 0.6, y: r.maxY - 3), control2: CGPoint(x: r.minX + r.width * 0.4, y: r.minY + 2))
        return p
    }
}

/// O TRILHO de Efeitos (01/01/2027, escolhido pelo dono): ◆ · curva · copiar · ⋯ e, no pé, adicionar.
/// Sem fundo; o ◆ e a curva valem para o ajuste tocado. `curveOpen` põe a bolinha embaixo da curva.
/// O que não vale fica apagado, no mesmo lugar. Par do Android: `MinTrailRail` (AureaMinimal.kt).
struct MinTrailRail: View {
    let trail: MinTrail
    let look: KeyframeLook
    var onKey: (() -> Void)? = nil
    var onKeyLong: (() -> Void)? = nil
    var onCurve: (() -> Void)? = nil
    var curveOpen = false
    var onInvert: (() -> Void)? = nil
    @State private var copyOpen = false
    @State private var moreOpen = false

    var body: some View {
        VStack(spacing: 0) {
            key("panel.rail.keyframe", look == .keyHere ? "panel_tirar_keyframe_daqui" : "panel_marcar_keyframe_aqui", onKey, long: onKeyLong) { diamond }
            key("panel.rail.curve", "panel_curva", onCurve, dot: curveOpen) { curve }
            key("panel.rail.copy", "amin_copy_paste", ready(trail.copy) ? { copyOpen = true } : nil) {
                CupertinoGlyph.text(CupertinoGlyph.DocOnDoc, size: 21, color: AureaColors.text)
            }
            .aureaAnchoredMenu(isPresented: $copyOpen, tag: "panel.rail.copy.menu", entries: trail.copy ?? { [] })
            if onInvert != nil || curveOpen {
                key("curve.reverse", "om_curve_reverse", onInvert) {
                    CupertinoGlyph.text(CupertinoGlyph.ArrowRightArrowLeft, size: 19, color: AureaColors.text)
                }
            }
            key("panel.rail.more", "edit_more", ready(trail.more) ? { moreOpen = true } : nil) {
                CupertinoGlyph.text(CupertinoGlyph.Ellipsis, size: 22, color: AureaColors.text)
            }
            .aureaAnchoredMenu(isPresented: $moreOpen, tag: "panel.rail.more.menu", entries: trail.more ?? { [] })
            if let onAdd = trail.onAdd { add(onAdd) }
        }
        .frame(width: MinDims.trail)
        .frame(maxHeight: .infinity)
        .accessibilityElement(children: .contain)
        .accessibilityIdentifier("panel.trail")
    }

    private var diamond: some View {
        let ink: Color = look == .none ? AureaColors.text : AureaSkin.brand
        return MinDiamond().fill(look == .keyHere ? ink : Color.clear)
            .overlay(MinDiamond().stroke(ink, style: StrokeStyle(lineWidth: 1.8, lineJoin: .round)))
            .frame(width: 16, height: 17)
    }

    private var curve: some View {
        MinCurveGlyph().stroke(AureaColors.text, style: StrokeStyle(lineWidth: 1.8, lineCap: .round))
            .overlay(alignment: .bottomLeading) {
                Circle().fill(AureaSkin.brand).frame(width: 4.2, height: 4.2).padding(.bottom, 1)
            }
            .frame(width: 20, height: 20)
    }

    private func add(_ action: @escaping () -> Void) -> some View {
        Button(action: action) {
            CupertinoGlyph.text(CupertinoGlyph.Plus, size: 20, color: .white)
                .frame(width: 38, height: 38)
                .background(AureaSkin.brand, in: AureaSkin.playShape)
                .frame(width: MinDims.trail, height: 44)
                .contentShape(Rectangle())
        }
        .buttonStyle(AureaPressStyle())
        .padding(.bottom, 10)
        .accessibilityLabel(AureaText.t("panel_adicionar_efeito"))
        .accessibilityIdentifier("aurea.effects.add")
    }

    private func ready(_ entries: (() -> [MenuEntry])?) -> Bool {
        guard let entries else { return false }
        return entries().contains { entry in
            if case .row(let item) = entry { return item.enabled }
            return false
        }
    }

    @ViewBuilder
    private func key<Icon: View>(_ id: String, _ text: String, _ action: (() -> Void)?, long: (() -> Void)? = nil, dot: Bool = false,
                                 @ViewBuilder icon: () -> Icon) -> some View {
        let face = VStack(spacing: 4) {
            icon()
            if dot { MinDot(on: true) }
        }
        .frame(width: MinDims.trail)
        .frame(minHeight: 36, maxHeight: .infinity)
        .contentShape(Rectangle())
        .opacity(action == nil ? 0.28 : 1)
        if let action {
            face.onTapGesture(perform: action)
                .modifier(MinItemLong(action: long))
                .accessibilityElement(children: .ignore)
                .accessibilityLabel(AureaText.t(text))
                .accessibilityAddTraits(dot ? [.isButton, .isSelected] : .isButton)
                .accessibilityAction(.default, action)
                .modifier(MinDeleteAllAction(action: long))
                .accessibilityIdentifier(id)
        } else {
            face.accessibilityElement(children: .ignore)
                .accessibilityLabel(AureaText.t(text))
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

/// A MOLDURA sem caixas: as abas em palavras e o conteúdo solto; em Efeitos, o trilho à esquerda
/// (`rail.trail`). O ‹ e o ⋮ são os da barra de cima (`model.panelBarMore`).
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
            HStack(spacing: 0) {
                if let trail = rail.trail { trailRail(trail) }
                middle
            }
            .frame(maxWidth: .infinity, maxHeight: .infinity)
            if let trailing { trailing }
        }
        .onAppear { model.panelBarMore = rail.moreEntries }
        .onChange(of: rail.moreEntries != nil) { _ in model.panelBarMore = rail.moreEntries }
        .onDisappear { model.panelBarMore = nil }
        .accessibilityElement(children: .contain)
        .accessibilityIdentifier("panel.frame")
    }

    private var middle: some View {
        Group {
            if scrollContent {
                ScrollView(.vertical) { content().frame(maxWidth: .infinity, alignment: .topLeading).padding(.bottom, 10) }
            } else {
                content()
            }
        }
        .environment(\.minTrail, rail.trail != nil)
        .frame(maxWidth: .infinity, maxHeight: .infinity, alignment: .top)
        .accessibilityElement(children: .contain)
        .accessibilityIdentifier("panel.content")
    }

    private func trailRail(_ trail: MinTrail) -> some View {
        let long: (() -> Void)? = rail.keyframeLook == .keyHere && rail.onDeleteAllKeyframes != nil ? onDeleteAll : nil
        let open: (() -> Void)? = rail.onCurve.map { curve in { if rail.curveReady { curve() } else { onCurveWarning() } } }
        return MinTrailRail(trail: trail, look: rail.keyframeLook, onKey: rail.onKeyframe, onKeyLong: long, onCurve: open)
    }
}
