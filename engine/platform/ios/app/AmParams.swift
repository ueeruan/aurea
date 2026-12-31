// =============================================================================
// PARÂMETROS NO JEITO DO ALIGHT MOTION (19/12/2026, pedido do dono: "refazer a UI do 3D
// environment, 3D e etc… tudo do jeito que é nos parâmetros do AM"). A mesma gramática do
// painel de Efeitos, para o 3D e as Legendas:
//
//   · tudo mora em CARTÕES "▾ Nome" que recolhem; o que liga e desliga tem o interruptor
//     no próprio cabeçalho;
//   · linha = rótulo (74) · régua · valor (56), 52 pt; escolha, cor e interruptor têm o
//     rótulo na mesma coluna;
//   · o ◆ é um só, o do trilho da esquerda: marca a linha escolhida (`Model3DKeyTarget`);
//   · as abas são a coluna de ícones da direita (`PanelFrame`).
//
// Ligado por `\.amParams` (só o fluxo novo). Referência: docs/rea/AM_fluxo_edicao_5.0.273.md
// §14. Par do Android: AmParams.kt.
// =============================================================================
import SwiftUI

private struct AmParamsKey: EnvironmentKey { static let defaultValue = false }
extension EnvironmentValues {
    /// O painel usa as peças do Alight Motion (cartões, linhas de 52, um ◆ só).
    var amParams: Bool {
        get { self[AmParamsKey.self] }
        set { self[AmParamsKey.self] = newValue }
    }
}

/// Medidas comuns (as de `FxParamMath`, dos Efeitos).
enum AmMetrics {
    static let inset: CGFloat = 11
    static var radius: CGFloat { AureaSkin.radius(5) }
    static let row: CGFloat = FxParamMath.ROW_LIST
}

extension View {
    /// Liga (ou não) o jeito do Alight Motion para tudo o que está dentro.
    func amParams(_ on: Bool) -> some View {
        environment(\.amParams, on)
            .transformEnvironment(\.toggleOffTrack) { if on { $0 = AureaColors.fxLowSurface } }
    }
    /// Recuo lateral do conteúdo: nenhum no fluxo novo (as linhas têm o próprio recuo).
    func kitSide(_ classic: CGFloat) -> some View { modifier(KitSide(classic: classic, am: 0)) }
    /// Recuo dos textos soltos dentro de um cartão (a coluna do rótulo); nenhum fora do fluxo novo.
    func kitInset() -> some View { modifier(KitSide(classic: 0, am: AmMetrics.inset)) }
}
private struct KitSide: ViewModifier {
    @Environment(\.amParams) private var am
    let classic: CGFloat
    let amSide: CGFloat
    init(classic: CGFloat, am: CGFloat) { self.classic = classic; self.amSide = am }
    func body(content: Content) -> some View { content.padding(.horizontal, am ? amSide : classic) }
}

/// Uma linha do fluxo novo foi tocada: ela passa a ser a escolhida. Sem keyframe próprio, o ◆
/// do trilho apaga (par do `focusAmRow`).
@MainActor
func focusAmRow(_ tag: String) {
    let keys = Model3DKeyTarget.shared
    keys.tag = tag
    keys.look = .none
    keys.toggle = nil
}

/// Uma linha ligada ao ◆ do trilho: mantém o estado em dia (`Model3DKeyTarget.sync`, par do
/// `AmKeySync`) e entrega se ela é a escolhida e o que o toque no rótulo faz.
struct AmRowHost<Content: View>: View {
    @ObservedObject private var keys = Model3DKeyTarget.shared
    private let row: String
    private let look: KeyframeLook
    private let toggle: (() -> Void)?
    private let content: (Bool, @escaping () -> Void) -> Content
    init(row: String, look: KeyframeLook = .none, toggle: (() -> Void)? = nil,
         @ViewBuilder content: @escaping (Bool, @escaping () -> Void) -> Content) {
        self.row = row; self.look = look; self.toggle = toggle; self.content = content
    }
    var body: some View {
        let _ = present()
        content(keys.tag == row, choose)
    }
    private func present() {
        guard let toggle else { return }
        let target = keys, tag = row, state = look
        DispatchQueue.main.async { target.sync(tag, look: state, toggle: toggle) }
    }
    private func choose() {
        if let toggle { keys.claim(row, look: look, toggle: toggle) } else { focusAmRow(row) }
    }
}

/// O CARTÃO: cabeçalho de 44 ("▾ Nome", com o interruptor quando há `onSwitch`) e as linhas
/// embaixo, no mesmo fundo. Tocar no nome recolhe. Desligado fica fechado; ligar abre.
struct AmCard<Content: View>: View {
    private let title: String
    private let id: String
    private let on: Bool?
    private let onSwitch: ((Bool) -> Void)?
    private let content: () -> Content
    @State private var open: Bool
    @Environment(\.accessibilityReduceMotion) private var reduceMotion
    @Environment(\.aureaMin) private var bare

    init(_ title: String, id: String = "", startOpen: Bool = true, on: Bool? = nil, onSwitch: ((Bool) -> Void)? = nil,
         @ViewBuilder content: @escaping () -> Content) {
        self.title = title; self.id = id; self.on = on; self.onSwitch = onSwitch; self.content = content
        _open = State(initialValue: startOpen)
    }
    private var shown: Bool { open && on != false }
    private var motion: Animation? { reduceMotion ? nil : .easeOut(duration: 0.16) }

    @Environment(\.minTabTitles) private var tabTitles
    var body: some View {
        if bare && on == nil && tabTitles.contains(title) {
            // O grupo que repete o nome da aba não ganha título: a aba já diz o que é.
            AnyView(VStack(alignment: .leading, spacing: 0, content: content)
                .frame(maxWidth: .infinity, alignment: .leading)
                .accessibilityElement(children: .contain)
                .accessibilityIdentifier(id))
        } else { AnyView(card) }
    }
    private var card: some View {
        VStack(alignment: .leading, spacing: 0) {
            HStack(spacing: 0) {
                Button(action: pressed) { header }
                    .buttonStyle(AureaPressStyle(shrink: 1))
                    .accessibilityLabel(AureaText.t(shown ? "fxui_a11y_section_collapse" : "fxui_a11y_section_expand", title))
                    .accessibilityAddTraits(.isHeader)
                    .accessibilityIdentifier(id.isEmpty ? "am.card" : id + ".header")
                if let on, let onSwitch {
                    AureaToggle(checked: on) { value in
                        if value { open = true }
                        onSwitch(value)
                    }
                    .accessibilityLabel(title)
                    .accessibilityIdentifier(id + ".switch")
                    .padding(.trailing, bare ? MinDims.side : 8)
                }
            }
            .frame(height: bare ? 44 : AmMetrics.row)
            if shown {
                // AnyView: cartões dentro de cartões não podem esticar o tipo (pilha do iPhone).
                AnyView(VStack(alignment: .leading, spacing: 0, content: content)
                    .frame(maxWidth: .infinity, alignment: .leading)
                    .padding(.bottom, 6))
            }
        }
        .background(bare ? Color.clear : AureaColors.fxListSurface)
        .clipShape(RoundedRectangle(cornerRadius: bare ? 0 : AmMetrics.radius))
        .padding(.top, bare ? 4 : FxParamMath.LIST_GAP)
        .accessibilityElement(children: .contain)
        .accessibilityIdentifier(id)
    }
    @ViewBuilder private var header: some View { if bare { minHeader } else { classicHeader } }
    /// Sem caixa: o nome do grupo e a setinha na mesma linha.
    private var minHeader: some View {
        HStack(spacing: 7) {
            Text(title).font(.aurea(size: 13.5, weight: .bold)).foregroundStyle(on == false ? AureaColors.muted : AureaColors.text)
                .lineLimit(1).truncationMode(.tail)
            CupertinoGlyph.text(CupertinoGlyph.ChevronRight, size: 11, color: AureaColors.muted)
                .rotationEffect(.degrees(shown ? 90 : 0))
                .mirrorsInRtl()
            Spacer(minLength: 6)
        }
        .padding(.leading, MinDims.side)
        .frame(maxWidth: .infinity, maxHeight: .infinity, alignment: .leading)
        .contentShape(Rectangle())
    }
    private var classicHeader: some View {
        HStack(spacing: 8) {
            CupertinoGlyph.text(CupertinoGlyph.ChevronRight, size: 16, color: AureaColors.text.opacity(on == false ? 0.35 : 0.9))
                .rotationEffect(.degrees(shown ? 90 : 0))
                .mirrorsInRtl()
            Text(title).font(.aurea(size: 14)).foregroundStyle(on == false ? AureaColors.fxTipText : AureaColors.text)
                .lineLimit(1).truncationMode(.tail)
            Spacer(minLength: 6)
        }
        .padding(.leading, 8)
        .frame(maxWidth: .infinity, maxHeight: .infinity, alignment: .leading)
        .contentShape(Rectangle())
    }
    /// Desligado: o toque no nome liga (não há o que abrir).
    private func pressed() {
        if on == false { open = true; onSwitch?(true) } else { withAnimation(motion) { open.toggle() } }
    }
}

/// Cartão só no fluxo novo; fora dele o conteúdo fica solto, com o título de sempre quando há `classicTitle`.
struct AmGroup<Content: View>: View {
    @Environment(\.amParams) private var am
    private let key: String
    private let id: String
    private let startOpen: Bool
    private let classicTitle: Bool
    private let content: () -> Content
    init(_ key: String, id: String = "", startOpen: Bool = true, classicTitle: Bool = false, @ViewBuilder content: @escaping () -> Content) {
        self.key = key; self.id = id; self.startOpen = startOpen; self.classicTitle = classicTitle; self.content = content
    }
    var body: some View {
        if am {
            AmCard(AureaText.t(key), id: id, startOpen: startOpen, content: content)
        } else {
            VStack(alignment: .leading, spacing: 0) {
                if classicTitle { Panel3DTitle(key) }
                content()
            }
        }
    }
}

/// O rótulo da coluna da esquerda das linhas sem régua (mesma largura do rótulo da régua).
struct AmLabel: View {
    let label: String
    var active = false
    var keyframe: KeyframeLook = .none
    var onTap: (() -> Void)? = nil
    var body: some View {
        FxParamLabel(label: label, height: FxParamMath.ROW_SMALL - 2, active: active, keyframe: keyframe, onTap: onTap)
            .padding(.horizontal, FxParamMath.LABEL_MARGIN)
    }
}

/// A RÉGUA: rótulo (74) · régua · valor (56), 52 pt. Quem chama cuida do passo de desfazer.
struct AmRuler: View {
    let label: String
    let value: Float
    let step: Float
    let range: ClosedRange<Float>
    let text: String
    var reset: Float? = nil
    var selected = false
    var enabled = true
    var look: KeyframeLook = .none
    var identifier = ""
    /// Nome falado quando o rótulo curto não basta.
    var spokenName: String? = nil
    var onSelect: () -> Void = {}
    let onBegin: () -> Void
    let onValue: (Float) -> Void
    let onEnd: () -> Void
    /// Abre o teclado (nil = o valor não abre nada).
    var onKeypad: (() -> Void)? = nil
    /// Volta ao padrão (toque duplo no rótulo e menu do rótulo).
    var onReset: (() -> Void)? = nil
    /// O ◆ da própria linha (só no desenho sem caixas).
    var onKey: (() -> Void)? = nil
    var keyTag: String? = nil
    @Environment(\.aureaMin) private var bare

    @ViewBuilder var body: some View { if bare { minBody } else { classicBody } }

    private var minBody: some View {
        MinParam(label: label, value: text, tag: identifier.isEmpty ? nil : identifier + ".row", selected: selected, enabled: enabled, look: look,
                 keyTag: keyTag ?? (identifier.isEmpty ? "min.key" : identifier + ".key"), onKey: onKey, onLabel: onSelect, onLabelDouble: onReset, onValue: onKeypad) {
            FxRuler(value: value, step: minStep, min: range.lowerBound, max: range.upperBound,
                    snaps: FxParamRowMath.snapPoints(reset ?? 0), enabled: enabled,
                    identifier: identifier.isEmpty ? nil : identifier, accessibilityLabel: spokenName ?? label, accessibilityValue: text,
                    limits: range.lowerBound.isFinite && range.upperBound.isFinite,
                    onBegin: { onSelect(); onBegin() }, onValue: onValue, onEnd: onEnd)
        }
        .contextMenu {
            if let onReset { Button(AureaText.t("panel_voltar_padrao"), action: onReset) }
        }
    }
    /// Riscos redondos: no máximo ~120 na faixa inteira (`minRulerStep`).
    private var minStep: Float {
        minRulerStep(unitsPerPoint: step, lo: range.lowerBound, hi: range.upperBound,
                     decimals: step >= 1 ? 0 : step >= 0.1 ? 1 : 2)
    }

    private var classicBody: some View {
        HStack(spacing: 0) {
            FxParamLabel(label: label, active: selected, enabled: enabled, keyframe: look, onTap: onSelect, onDoubleTap: onReset)
                .padding(.horizontal, FxParamMath.LABEL_MARGIN)
                .contextMenu {
                    if let onReset { Button(AureaText.t("panel_voltar_padrao"), action: onReset) }
                }
            FxRuler(value: value, step: step, min: range.lowerBound, max: range.upperBound,
                    snaps: FxParamRowMath.snapPoints(reset ?? 0),
                    needle: selected ? AureaColors.accent : AureaColors.fxNeedle, enabled: enabled,
                    identifier: identifier.isEmpty ? nil : identifier, accessibilityLabel: spokenName ?? label, accessibilityValue: text,
                    onBegin: { onSelect(); onBegin() }, onValue: onValue, onEnd: onEnd)
                .frame(maxWidth: .infinity)
                .frame(height: FxParamMath.ROW_RULER)
            FxValueBox(text: text, enabled: enabled, onTap: onKeypad)
                .accessibilityLabel(spokenName ?? label)
                .accessibilityValue(text)
                .accessibilityIdentifier(identifier.isEmpty ? "" : identifier + ".value")
        }
        .frame(height: FxParamMath.ROW_RULER)
    }
}

/// Linha de interruptor: o nome ocupa a linha, a chave à direita.
struct AmToggleRow: View {
    let label: String
    let on: Bool
    var id = ""
    var enabled = true
    let onChange: (Bool) -> Void
    @Environment(\.aureaMin) private var bare
    var body: some View {
        if bare {
            MinLine(label: label, enabled: enabled, keySlot: false) {
                AureaToggle(checked: on, enabled: enabled, onCheckedChange: onChange)
            }
            .contentShape(Rectangle())
            .onTapGesture { if enabled { onChange(!on) } }
            .accessibilityElement(children: .ignore)
            .accessibilityLabel(label)
            .accessibilityValue(AureaText.t(on ? "common_on" : "common_off"))
            .accessibilityAddTraits(.isButton)
            .accessibilityAction { if enabled { onChange(!on) } }
            .accessibilityIdentifier(id)
        } else { classic }
    }
    private var classic: some View {
        HStack(spacing: 8) {
            Text(label).font(.aurea(size: PanelMetrics.label)).foregroundStyle(enabled ? AureaColors.fxLabelInk : AureaColors.fxDisabledText)
                .lineLimit(2).frame(maxWidth: .infinity, alignment: .leading)
            AureaToggle(checked: on, enabled: enabled, onCheckedChange: onChange).accessibilityHidden(true)
        }
        .padding(.leading, AmMetrics.inset).padding(.trailing, 8)
        .frame(minHeight: AmMetrics.row)
        .contentShape(Rectangle())
        .onTapGesture { if enabled { onChange(!on) } }
        .accessibilityElement(children: .ignore)
        .accessibilityLabel(label)
        .accessibilityValue(AureaText.t(on ? "common_on" : "common_off"))
        .accessibilityAddTraits(.isButton)
        .accessibilityAction { if enabled { onChange(!on) } }
        .accessibilityIdentifier(id)
    }
}

/// Linha de cor: rótulo · "R G B" · amostra. Com `onKey` a cor também vai ao ◆ do trilho.
struct AmColorRow: View {
    let label: String
    let rgba: [Float]
    let tag: String
    var look: KeyframeLook = .none
    var onKey: (() -> Void)? = nil
    let onTap: () -> Void
    init(label: String, rgba: [Float], tag: String, look: KeyframeLook = .none, onKey: (() -> Void)? = nil, onTap: @escaping () -> Void) {
        self.label = label; self.rgba = rgba; self.tag = tag; self.look = look; self.onKey = onKey; self.onTap = onTap
    }
    private func channel(_ i: Int) -> Float { rgba.indices.contains(i) ? rgba[i] : i == 3 ? 1 : 0 }
    @Environment(\.aureaMin) private var bare
    private var code: String { (0..<3).map { "\(Int((max(0, min(1, channel($0))) * 255).rounded()))" }.joined(separator: " ") }
    var body: some View {
        AmRowHost(row: tag, look: look, toggle: onKey) { lit, focus in
            if bare { minLine(lit, focus) } else { line(lit, focus) }
        }
    }
    private func minLine(_ lit: Bool, _ focus: @escaping () -> Void) -> some View {
        MinLine(label: label, selected: lit, look: look, keyTag: tag + ".key", onKey: onKey.map { key in { focus(); key() } }, onLabel: focus) {
            Button { focus(); onTap() } label: {
                Circle().fill(AureaColorSpace.color([channel(0), channel(1), channel(2), channel(3)]))
                    .frame(width: 26, height: 26)
                    .overlay(Circle().stroke(Color.white.opacity(0.22), lineWidth: 1))
                    .frame(width: 44, height: 44).contentShape(Rectangle())
            }
            .buttonStyle(AureaPressStyle())
            .accessibilityLabel(label).accessibilityValue(code).accessibilityIdentifier(tag)
        }
    }
    private func line(_ lit: Bool, _ focus: @escaping () -> Void) -> some View {
        HStack(spacing: 0) {
            AmLabel(label: label, active: lit, keyframe: look, onTap: focus)
            Text(code).font(.aurea(size: 12).monospacedDigit()).foregroundStyle(AureaColors.fxColorText).lineLimit(1)
                .keepLtr()
                .padding(.horizontal, 8).frame(maxWidth: .infinity, alignment: .leading)
                .accessibilityHidden(true)
            Button { focus(); onTap() } label: {
                Circle().fill(AureaColorSpace.color([channel(0), channel(1), channel(2), channel(3)]))
                    .frame(width: 26, height: 26)
                    .overlay(Circle().stroke(Color.white.opacity(0.22), lineWidth: 1))
                    .frame(width: 48, height: AmMetrics.row).contentShape(Rectangle())
            }
            .buttonStyle(AureaPressStyle(shrink: 1))
            .accessibilityLabel(label).accessibilityValue(code).accessibilityIdentifier(tag)
        }
        .frame(minHeight: AmMetrics.row)
    }
}

/// Escolha de UMA opção: poucas e curtas viram botões; muitas, uma caixa que abre a lista.
struct AmChoiceRow: View {
    let label: String
    let options: [String]
    let selected: Int
    let tag: String
    var enabled = true
    let onPick: (Int) -> Void
    /// ~210 pt de caixa: até 24 letras somadas em no máximo quatro botões.
    private var short: Bool {
        let count = options.count
        return count <= 4 && options.reduce(0, { $0 + $1.count }) <= 24 && options.allSatisfy { $0.count * count <= 30 }
    }
    private var current: String { options.indices.contains(selected) ? options[selected] : "—" }
    @Environment(\.aureaMin) private var bare
    var body: some View {
        if bare {
            MinLine(label: label, enabled: enabled, keySlot: false) {
                MinChoice(options: options, selected: selected, enabled: enabled, tag: tag, label: label, onPick: onPick)
            }
        } else { classic }
    }
    private var classic: some View {
        HStack(spacing: 0) {
            AmLabel(label: label)
            if short {
                FxSegmented(options: options, selected: selected, enabled: enabled, identifier: tag, label: label, onSelect: onPick)
            } else {
                FxDropdownBox(text: current, options: options, selected: selected, enabled: enabled, tag: tag, label: label, onPick: onPick)
            }
        }
        .padding(.trailing, 6)
        .frame(minHeight: AmMetrics.row)
    }
}

/// Linha que abre outra tela ou faz uma ação: ícone, nome, o valor atual e ›.
struct AmNavRow: View {
    var glyph: Character? = nil
    let label: String
    let tag: String
    var value: String? = nil
    var enabled = true
    var danger = false
    var chevron = true
    let action: () -> Void
    @Environment(\.aureaMin) private var bare
    var body: some View {
        if bare { minBody } else { classic }
    }
    private var minBody: some View {
        let ink: Color = danger ? AureaColors.danger : AureaColors.text
        return Button(action: action) {
            HStack(spacing: 8) {
                Text(label).font(.aurea(size: 13.5, weight: .semibold)).foregroundStyle(ink).lineLimit(2).multilineTextAlignment(.leading)
                Spacer(minLength: 0)
                if let value { Text(value).font(minFont(false, 13)).foregroundStyle(AureaColors.muted).lineLimit(1).truncationMode(.tail) }
                if chevron { CupertinoGlyph.text(CupertinoGlyph.ChevronRight, size: 12, color: AureaColors.muted).mirrorsInRtl() }
            }
            .padding(.horizontal, MinDims.side)
            .frame(minHeight: MinDims.line)
            .contentShape(Rectangle())
        }
        .buttonStyle(AureaPressStyle(shrink: 1))
        .disabled(!enabled)
        .opacity(enabled ? 1 : 0.45)
        .accessibilityElement(children: .ignore)
        .accessibilityLabel(label)
        .accessibilityValue(value ?? "")
        .accessibilityAddTraits(.isButton)
        .accessibilityIdentifier(tag)
    }
    @ViewBuilder private var classic: some View {
        let ink: Color = !enabled ? AureaColors.fxDisabledText : danger ? AureaColors.danger : AureaColors.text
        Button(action: action) {
            HStack(spacing: 0) {
                if let glyph {
                    CupertinoGlyph.text(glyph, size: 17, color: enabled && !danger ? AureaColors.accent : ink).padding(.trailing, 10)
                }
                Text(label).font(.aurea(size: 14)).foregroundStyle(ink).lineLimit(2).multilineTextAlignment(.leading)
                    .frame(maxWidth: .infinity, alignment: .leading).padding(.vertical, 6)
                if let value {
                    Text(value).font(.aurea(size: 13)).foregroundStyle(AureaColors.fxTipText).lineLimit(1).truncationMode(.tail)
                        .padding(.leading, 8)
                }
                if chevron { CupertinoGlyph.text(CupertinoGlyph.ChevronRight, size: 12, color: AureaColors.fxListIcon).mirrorsInRtl().padding(.leading, 8) }
            }
            .padding(.horizontal, 10)
            .frame(minHeight: AmMetrics.row)
            .background(AureaColors.fxLowSurface, in: RoundedRectangle(cornerRadius: AmMetrics.radius))
            .contentShape(Rectangle())
        }
        .buttonStyle(AureaPressStyle(shrink: 1))
        .disabled(!enabled)
        .padding(.horizontal, 6).padding(.vertical, 3)
        .accessibilityElement(children: .ignore)
        .accessibilityLabel(label)
        .accessibilityValue(value ?? "")
        .accessibilityAddTraits(.isButton)
        .accessibilityIdentifier(tag)
    }
}

/// Escolher (ou trocar) e tirar a imagem: linhas no fluxo novo, botões fora dele (par do `ImagePickRow`).
struct ImagePickRows: View {
    let has: Bool
    let tag: String
    let onPick: () -> Void
    let onClear: () -> Void
    @Environment(\.amParams) private var am
    private var pickKey: String { has ? "shape3d_image_change" : "shape3d_image_pick" }
    var body: some View {
        if am {
            VStack(spacing: 0) {
                AmNavRow(glyph: CupertinoGlyph.Photo, label: AureaText.t(pickKey), tag: tag + ".pick", action: onPick)
                if has { AmNavRow(glyph: CupertinoGlyph.Trash, label: AureaText.t("shape3d_image_clear"), tag: tag + ".clear", chevron: false, action: onClear) }
            }
        } else {
            HStack(spacing: 8) {
                Panel3DActionTile(glyph: CupertinoGlyph.Photo, key: pickKey, id: tag + ".pick", action: onPick)
                if has { Panel3DActionTile(glyph: CupertinoGlyph.Trash, key: "shape3d_image_clear", id: tag + ".clear", action: onClear) }
            }.padding(.vertical, 8)
        }
    }
}

/// Botão numa fileira (ícone em cima, nome embaixo): 54 de altura, divide a largura.
struct AmTile: View {
    let glyph: Character
    let label: String
    let tag: String
    var locked = false
    let action: () -> Void
    @Environment(\.aureaMin) private var bare
    var body: some View {
        Button { if !locked { action() } } label: {
            VStack(spacing: 4) {
                CupertinoGlyph.text(glyph, size: bare ? 21 : 18, color: locked ? AureaColors.fxDisabledText : bare ? AureaColors.text : AureaColors.accent)
                Text(label).font(.aurea(size: 11.5)).foregroundStyle(locked ? AureaColors.fxDisabledText : AureaColors.text)
                    .lineLimit(2).multilineTextAlignment(.center).minimumScaleFactor(0.85)
            }
            .padding(.horizontal, 4).padding(.vertical, 7)
            .frame(maxWidth: .infinity, minHeight: 54)
            .background(bare ? Color.clear : AureaColors.fxLowSurface, in: RoundedRectangle(cornerRadius: AmMetrics.radius))
            .contentShape(Rectangle())
        }
        .buttonStyle(AureaPressStyle(shrink: 1))
        .accessibilityElement(children: .ignore)
        .accessibilityLabel(label)
        .accessibilityAddTraits(.isButton)
        .accessibilityIdentifier(tag)
    }
}

/// Liga e desliga soltos, um ao lado do outro (membros do IK, ossos): ficha baixa do AM.
struct AmChip: View {
    let label: String
    let on: Bool
    let action: () -> Void
    @Environment(\.aureaMin) private var bare
    var body: some View {
        if bare { MinWord(label: label, on: on, action: action) } else { classic }
    }
    private var classic: some View {
        Button(action: action) {
            Text(label).font(.aurea(size: PanelMetrics.label)).foregroundStyle(on ? AureaColors.accent : AureaColors.text).lineLimit(1)
                .padding(.horizontal, 12).frame(height: 34)
                .background(on ? AureaColors.fxSegmentPick : AureaColors.fxLowSurface, in: RoundedRectangle(cornerRadius: AmMetrics.radius))
                .frame(minHeight: AmMetrics.row).contentShape(Rectangle())
        }
        .buttonStyle(AureaPressStyle(shrink: 1))
        .accessibilityAddTraits(on ? [.isSelected] : [])
    }
}

/// Texto solto de um cartão (dica, aviso, erro).
struct AmNote: View {
    let text: String
    var color: Color = AureaColors.muted
    var body: some View {
        Text(text).font(.aurea(size: 12)).lineSpacing(2).foregroundStyle(color)
            .fixedSize(horizontal: false, vertical: true)
            .padding(.horizontal, AmMetrics.inset).padding(.vertical, 6)
            .frame(maxWidth: .infinity, alignment: .leading)
    }
}
