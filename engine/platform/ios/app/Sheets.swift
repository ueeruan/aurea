// =============================================================================
//  Aurea / platform / ios / app / Sheets.swift
//
//  Os primitivos de folha e diálogo da UI aprovada (`ui/ds/Sheets.kt`).
//
//  O app antigo usava a folha modal do Material 3 (fundo `#151C24`, raio 18) e,
//  para confirmações e escolhas curtas, os diálogos Cupertino do SDK —
//  reproduzidos aqui com as medidas do SDK (largura 270, raio 14, ação 17 em
//  `#6FAED9`).
//
//  COMO SE USA NO iOS: `AureaModalSheet` é o CONTEÚDO de um `.sheet` (quem
//  apresenta é a tela); `AureaActionSheet`, `AureaAlert` e `AureaNamePrompt` já
//  trazem o véu e se apresentam sozinhos num `ZStack`, como o `Dialog` do
//  Android.
// =============================================================================
import SwiftUI

/// Geometry is the visible, keyboard-adjusted viewport. Short content keeps its
/// natural height; long content scrolls above the fixed actions.
enum AureaSheetLayout {
    static func bodyHeight(content: CGFloat, viewport: CGFloat, top: CGFloat,
                           bottom: CGFloat, handle: CGFloat = 0, footer: CGFloat = 0) -> CGFloat {
        min(max(0, content), max(0, viewport - max(0, top) - max(0, bottom) - handle - footer))
    }
    static func textInputHeight(content: CGFloat) -> CGFloat { min(180, max(96, content)) }
    static func scrollHeight(content: CGFloat?, maximum: CGFloat) -> CGFloat {
        let limit = max(0, maximum)
        return min(content ?? limit, limit)
    }
}

private struct AureaSheetContentHeight: PreferenceKey {
    static let defaultValue: CGFloat = 0
    static func reduce(value: inout CGFloat, nextValue: () -> CGFloat) { value = nextValue() }
}
private struct AureaSheetFooterHeight: PreferenceKey {
    static let defaultValue: CGFloat = 0
    static func reduce(value: inout CGFloat, nextValue: () -> CGFloat) { value = nextValue() }
}

private struct AureaSheetScroll<Content: View>: View {
    let maximumHeight: CGFloat
    @ViewBuilder let content: () -> Content
    @State private var contentHeight: CGFloat? = nil
    var body: some View {
        ScrollView(.vertical) {
            content().fixedSize(horizontal: false, vertical: true)
                .background(GeometryReader { geometry in
                    Color.clear.preference(key: AureaSheetContentHeight.self, value: geometry.size.height)
                })
        }
        .frame(height: AureaSheetLayout.scrollHeight(content: contentHeight, maximum: maximumHeight))
        .onPreferenceChange(AureaSheetContentHeight.self) {
            // A default preference during mounting must not hide a real body.
            guard $0.isFinite, $0 > 0 else { return }
            contentHeight = $0
        }
    }
}

// =============================================================================
// Folha modal (o corpo que o `.sheet` apresenta)
// =============================================================================

/// A FOLHA MODAL: puxador de 36 × 5 e o corpo sobre `#151C24`. Mesmo conteúdo,
/// mesma ordem de seções e mesmos rótulos da folha do Android — quem abre nos
/// dois aparelhos vê a mesma folha.
struct AureaModalSheet<Content: View>: View {
    private let content: Content

    init(@ViewBuilder content: () -> Content) {
        self.content = content()
    }

    var body: some View {
        VStack(spacing: 0) {
            Capsule()
                .fill(AureaColors.sheetGrab)
                .frame(width: AureaDims.sheetGrabW, height: AureaDims.sheetGrabMenu)
                .padding(.top, 10)
                .padding(.bottom, 6)
            content
        }
        .frame(maxWidth: .infinity)
        .background(AureaColors.surface)
    }
}

// =============================================================================
// Action sheet (Cupertino: margem 8, raio 14, "Cancelar" separado)
// =============================================================================

/// Uma ação da folha. `destructive` pinta em vermelho; `enabled` falso apaga sem
/// sumir (diz que a ação existe).
struct SheetAction {
    let label: String
    let destructive: Bool
    let enabled: Bool
    let onClick: () -> Void

    init(_ label: String, destructive: Bool = false, enabled: Bool = true,
         onClick: @escaping () -> Void) {
        self.label = label
        self.destructive = destructive
        self.enabled = enabled
        self.onClick = onClick
    }
}

/// Action sheet no estilo Cupertino. `items` é (rótulo, ação) na ORDEM do
/// Android — a mão aprende a posição, não o texto.
struct AureaActionSheet: View {
    private let title: String
    private let message: String?
    private let items: [SheetAction]
    private let onDismiss: () -> Void

    init(title: String, message: String? = nil, items: [(String, () -> Void)], onDismiss: @escaping () -> Void) {
        self.title = title
        self.message = message
        self.items = items.map { SheetAction($0.0, onClick: $0.1) }
        self.onDismiss = onDismiss
    }
    init(title: String, message: String? = nil, actions: [SheetAction], onDismiss: @escaping () -> Void) {
        self.title = title; self.message = message; self.items = actions; self.onDismiss = onDismiss
    }

    var body: some View {
        GeometryReader { geometry in
        let top = max(0, geometry.safeAreaInsets.top) + AureaDims.actionSheetMargin
        let bottom = max(0, geometry.safeAreaInsets.bottom) + AureaDims.actionSheetMargin
        let bodyHeight = min(560 - AureaDims.actionRowMinH - AureaDims.s2,
            AureaSheetLayout.bodyHeight(content: .greatestFiniteMagnitude, viewport: geometry.size.height,
                                       top: top, bottom: bottom, footer: AureaDims.actionRowMinH + AureaDims.s2))
        ZStack(alignment: .bottom) {
            AureaColors.menuScrim
                .ignoresSafeArea()
                .onTapGesture { onDismiss() }
            VStack(spacing: AureaDims.s2) {
                AureaSheetScroll(maximumHeight: bodyHeight) {
                VStack(spacing: 0) {
                    if !title.isEmpty {
                        Text(title)
                            .font(.aurea(size: 13, weight: .semibold))
                            .foregroundStyle(AureaColors.actionSheetText)
                            .multilineTextAlignment(.center)
                            .padding(.horizontal, AureaDims.dialogPadH)
                            .padding(.vertical, 13.5)
                        divider
                    }
                    if let message, !message.isEmpty {
                        Text(message).font(.aurea(size: 13)).foregroundStyle(AureaColors.actionSheetText)
                            .multilineTextAlignment(.center).padding(.horizontal, AureaDims.dialogPadH).padding(.vertical, 12)
                        divider
                    }
                    ForEach(Array(items.enumerated()), id: \.offset) { index, item in
                        if index > 0 { divider }
                        Text(item.label)
                            .font(.aurea(size: 17))
                            .foregroundStyle(!item.enabled ? AureaColors.disabled : item.destructive ? AureaColors.danger : AureaColors.accent)
                            .frame(maxWidth: .infinity)
                            .frame(minHeight: AureaDims.actionRowMinH)
                            .contentShape(Rectangle())
                            .aureaTappable(shrink: 1, enabled: item.enabled) {
                                onDismiss()
                                item.onClick()
                            }
                    }
                }
                }
                .background(AureaColors.actionSheetBg,
                            in: RoundedRectangle(cornerRadius: AureaDims.actionSheetRadius))
                Text(AureaText.t("common_cancel"))
                    .font(.aurea(size: 17, weight: .semibold))
                    .foregroundStyle(AureaColors.accent)
                    .frame(maxWidth: .infinity)
                    .frame(minHeight: AureaDims.actionRowMinH)
                    .background(AureaColors.actionCancelBg,
                                in: RoundedRectangle(cornerRadius: AureaDims.actionSheetRadius))
                    .contentShape(Rectangle())
                    .aureaTappable(shrink: 1, action: onDismiss)
            }
            .padding(.horizontal, AureaDims.actionSheetMargin)
            .padding(.bottom, bottom)
        }
        .padding(.top, top)
        }
    }

    private var divider: some View {
        Rectangle()
            .fill(AureaColors.actionDivider)
            .frame(height: AureaDims.dialogDivider)
    }
}

// =============================================================================
// Omega fundação · F4: DIÁLOGOS CLAROS (`am_dialog` /
// `custom_alert_dialog_4_buttons` / `input_text_popup` da referência)
//
// Fundo `lightDialog`, raio 15, título 18 médio, mensagem 15, fio de 0,5 e os
// botões numa fileira de 46 (até 2) ou numa pilha de 44 (3 ou mais, o positivo
// em cima). Tudo pelos papéis claros: claro no Omega, escuro nos outros temas.
// Par de `AureaDialog`/`AureaAlert`/`AureaDialogField` do Sheets.kt.
//
//   AureaDialog(title: "Sobrescrever?", message: "…", actions: [
//       DialogAction("Novo", role: .positive) { … },
//       DialogAction("Sobrescrever", role: .neutral, destructive: true) { … },
//       DialogAction(AureaText.t("common_cancel"), role: .negative),
//   ], onDismiss: { request = nil })
// =============================================================================

/// O papel de um botão do diálogo: define a ordem e a cor.
enum DialogRole: CaseIterable { case positive, neutral, negative }

/// Um botão de `AureaDialog`. `dismiss` = o diálogo fecha antes de `onClick`
/// (o padrão). `destructive` pinta em `lightDanger`. `tag` = id de acessibilidade.
struct DialogAction {
    let label: String
    var role: DialogRole = .neutral
    var destructive: Bool = false
    var enabled: Bool = true
    var dismiss: Bool = true
    var tag: String? = nil
    var onClick: () -> Void = {}

    init(_ label: String, role: DialogRole = .neutral, destructive: Bool = false, enabled: Bool = true,
         dismiss: Bool = true, tag: String? = nil, onClick: @escaping () -> Void = {}) {
        self.label = label; self.role = role; self.destructive = destructive; self.enabled = enabled
        self.dismiss = dismiss; self.tag = tag; self.onClick = onClick
    }
}

/// Medidas do diálogo claro (as do `am_dialog`; `AureaDialogDefaults` do Kotlin).
enum AureaDialogMetrics {
    static let maxWidth: CGFloat = 320
    static let radius: CGFloat = 15
    static let rowHeight: CGFloat = 46
    static let stackHeight: CGFloat = 44
    static let hairline: CGFloat = 0.5
    static let fieldHeight: CGFloat = 40
    static let fieldRadius: CGFloat = 6
    /// Recuo da caixa até as bordas da tela.
    static let outerPadding: CGFloat = 24
}

/// O diálogo claro, com qualquer número de botões (já traz o véu e se apresenta
/// sozinho num `ZStack`, como o `Dialog` do Android).
///
/// - `title`: título (18 médio); nil = sem título.
/// - `message`: mensagem (15); rola junto com `content` quando não cabe.
/// - `actions`: até 2 = fileira de 46 (Negativo | Neutro | Positivo); 3 ou mais =
///   pilha de 44 (Positivo, Neutro, Negativo).
/// - `content`: conteúdo extra abaixo da mensagem (campo, opções). O texto sem
///   cor própria sai em `lightText`; use `AureaDialogField` para campos.
struct AureaDialog: View {
    private let title: String?
    private let message: String?
    private let actions: [DialogAction]
    private let onDismiss: () -> Void
    private let tag: String?
    private let content: AnyView?

    init(title: String?, message: String? = nil, actions: [DialogAction], onDismiss: @escaping () -> Void,
         tag: String? = nil, content: AnyView? = nil) {
        self.title = title; self.message = message; self.actions = actions
        self.onDismiss = onDismiss; self.tag = tag; self.content = content
    }

    private var ordered: [DialogAction] {
        DialogRole.allCases.flatMap { role in actions.filter { $0.role == role } }
    }
    private var footerHeight: CGFloat {
        actions.count <= 2 ? AureaDialogMetrics.rowHeight : CGFloat(actions.count) * AureaDialogMetrics.stackHeight
    }

    var body: some View {
        GeometryReader { geometry in
        let top = max(0, geometry.safeAreaInsets.top) + 12
        let bottom = max(0, geometry.safeAreaInsets.bottom) + 12
        let available = AureaSheetLayout.bodyHeight(content: .greatestFiniteMagnitude, viewport: geometry.size.height,
                                                   top: top, bottom: bottom,
                                                   footer: footerHeight + AureaDialogMetrics.hairline)
        ZStack {
            AureaColors.scrim
                .ignoresSafeArea()
                .onTapGesture { onDismiss() }
            VStack(spacing: 0) {
                AureaSheetScroll(maximumHeight: available) {
                VStack(alignment: .leading, spacing: 0) {
                    if let title {
                        Text(title)
                            .font(.aurea(size: 18, weight: .medium))
                            .foregroundStyle(AureaColors.lightText)
                            .padding(.horizontal, 15).padding(.top, 15)
                            .accessibilityAddTraits(.isHeader)
                    }
                    if let message {
                        Text(message)
                            .font(.aurea(size: 15))
                            .foregroundStyle(AureaColors.lightText)
                            .padding(.horizontal, 15).padding(.top, 10)
                    }
                    if let content { content.padding(.horizontal, 15).padding(.top, 10) }
                }
                .frame(maxWidth: .infinity, alignment: .leading)
                .padding(.top, 10)
                .padding(.bottom, 15)
                }
                Rectangle()
                    .fill(AureaColors.lightDivider)
                    .frame(height: AureaDialogMetrics.hairline)
                if actions.count <= 2 {
                    // Fileira: Negativo | Neutro | Positivo (ordem de leitura; espelha em RTL).
                    HStack(spacing: 0) {
                        ForEach(Array(ordered.reversed().enumerated()), id: \.offset) { index, action in
                            if index > 0 {
                                Rectangle().fill(AureaColors.lightDivider)
                                    .frame(width: AureaDialogMetrics.hairline, height: AureaDialogMetrics.rowHeight)
                            }
                            button(action).frame(height: AureaDialogMetrics.rowHeight)
                        }
                    }
                    .frame(minHeight: AureaDialogMetrics.rowHeight)
                } else {
                    // Pilha: Positivo em cima.
                    VStack(spacing: 0) {
                        ForEach(Array(ordered.enumerated()), id: \.offset) { index, action in
                            if index > 0 {
                                Rectangle().fill(AureaColors.lightDivider).frame(height: AureaDialogMetrics.hairline)
                            }
                            button(action).frame(height: AureaDialogMetrics.stackHeight)
                        }
                    }
                }
            }
            .frame(width: min(AureaDialogMetrics.maxWidth, max(0, geometry.size.width - 2 * AureaDialogMetrics.outerPadding)))
            .background(AureaColors.lightDialog,
                        in: RoundedRectangle(cornerRadius: AureaDialogMetrics.radius))
            // O texto do `content` sem cor própria sai na tinta do diálogo.
            .foregroundStyle(AureaColors.lightText)
            .accessibilityElement(children: .contain)
            .modifier(OptionalIdentifier(tag: tag))
        }
        .padding(.top, top).padding(.bottom, bottom)
        }
    }

    private func button(_ action: DialogAction) -> some View {
        let positive = action.role == .positive
        let color: Color = !action.enabled ? AureaColors.lightTextFaint
            : action.destructive ? AureaColors.lightDanger
            : positive ? AureaColors.lightAccentInk : AureaColors.lightText
        return Text(action.label)
            .font(.aurea(size: 16, weight: positive ? .medium : .regular))
            .foregroundStyle(color)
            .multilineTextAlignment(.center)
            .lineLimit(2)
            .padding(.horizontal, 8)
            .frame(maxWidth: .infinity, maxHeight: .infinity)
            .contentShape(Rectangle())
            .aureaTappable(shrink: 1, enabled: action.enabled) {
                if action.dismiss { onDismiss() }
                action.onClick()
            }
            .modifier(OptionalIdentifier(tag: action.tag))
    }
}

/// Diálogo de confirmação (claro; `AureaDialog` com Cancelar | Confirmar).
/// Mesma assinatura de sempre: quem já chamava continua igual.
///
/// `cancelLabel` nulo = o rótulo do catálogo, no idioma do app. Esconder o botão
/// de cancelar é `showCancel` = false, não um rótulo vazio: com sete idiomas, um
/// `nil` que significa duas coisas vira bug de tradução.
struct AureaAlert: View {
    private let title: String
    private let message: String?
    private let confirmLabel: String
    private let cancelLabel: String?
    private let showCancel: Bool
    private let destructive: Bool
    private let onConfirm: () -> Void
    private let onDismiss: () -> Void
    private let extra: AnyView?

    init(title: String,
         message: String? = nil,
         confirmLabel: String = "OK",
         cancelLabel: String? = nil,
         showCancel: Bool = true,
         destructive: Bool = false,
         onConfirm: @escaping () -> Void,
         onDismiss: @escaping () -> Void,
         extra: AnyView? = nil) {
        self.title = title
        self.message = message
        self.confirmLabel = confirmLabel
        self.cancelLabel = cancelLabel
        self.showCancel = showCancel
        self.destructive = destructive
        self.onConfirm = onConfirm
        self.onDismiss = onDismiss
        self.extra = extra
    }

    var body: some View {
        var actions: [DialogAction] = []
        if showCancel {
            actions.append(DialogAction(cancelLabel ?? AureaText.t("common_cancel"), role: .negative, tag: "dialog.cancel"))
        }
        actions.append(DialogAction(confirmLabel, role: .positive, destructive: destructive, tag: "dialog.confirm",
                                    onClick: onConfirm))
        return AureaDialog(title: title, message: message, actions: actions, onDismiss: onDismiss, content: extra)
    }
}

/// O campo de texto do diálogo (`input_text_popup`/`am_dialog`): 40, fundo
/// `lightSurface`, raio 6, dica em `lightTextFaint` e ✕ que apaga o texto.
struct AureaDialogField: View {
    @Binding var text: String
    var placeholder: String? = nil
    var monospacedDigits: Bool = false
    var submitLabel: SubmitLabel = .done
    var tag: String? = nil
    /// Foco do campo (o `@FocusState` de quem abre o diálogo).
    var focus: FocusState<Bool>.Binding? = nil
    var onSubmit: () -> Void = {}

    var body: some View {
        HStack(spacing: 0) {
            ZStack(alignment: .leading) {
                if text.isEmpty, let placeholder {
                    Text(placeholder).font(.aurea(size: 15)).foregroundStyle(AureaColors.lightTextFaint).lineLimit(1)
                        .accessibilityHidden(true)
                }
                TextField("", text: $text)
                    .font(monospacedDigits ? .aurea(size: 15).monospacedDigit() : .aurea(size: 15))
                    .textFieldStyle(.plain)
                    .foregroundStyle(AureaColors.lightText)
                    .tint(AureaColors.lightAccentInk)
                    .submitLabel(submitLabel)
                    .onSubmit(onSubmit)
                    .accessibilityLabel(placeholder ?? "")
                    .modifier(DialogFieldFocus(focus: focus))
                    .modifier(OptionalIdentifier(tag: tag))
            }
            .padding(.leading, 10)
            if !text.isEmpty {
                Button { text = "" } label: {
                    CupertinoGlyph.text(CupertinoGlyph.XmarkCircleFill, size: 16, color: AureaColors.lightTextFaint)
                        .frame(width: 40, height: 40).contentShape(Rectangle())
                }
                .buttonStyle(.plain)
                .accessibilityLabel(AureaText.t("om_field_clear"))
            } else {
                Spacer().frame(width: 10)
            }
        }
        .frame(height: AureaDialogMetrics.fieldHeight)
        .background(AureaColors.lightSurface, in: RoundedRectangle(cornerRadius: AureaDialogMetrics.fieldRadius))
    }
}

private struct DialogFieldFocus: ViewModifier {
    let focus: FocusState<Bool>.Binding?
    func body(content: Content) -> some View {
        if let focus { content.focused(focus) } else { content }
    }
}

// =============================================================================
// Pedido de nome (diálogo claro com campo)
// =============================================================================

/// Pede um nome (renomear camada/projeto). Vazio não confirma.
struct AureaNamePrompt: View {
    private let title: String
    private let initial: String
    private let onConfirm: (String) -> Void
    private let onDismiss: () -> Void

    @State private var text: String = ""
    @FocusState private var focused: Bool

    init(title: String, initial: String = "", onConfirm: @escaping (String) -> Void,
         onDismiss: @escaping () -> Void) {
        self.title = title
        self.initial = initial
        self.onConfirm = onConfirm
        self.onDismiss = onDismiss
    }

    init(title: String, onConfirm: @escaping (String) -> Void,
         onDismiss: @escaping () -> Void) {
        self.init(title: title, initial: "", onConfirm: onConfirm, onDismiss: onDismiss)
    }

    private var trimmed: String { text.trimmingCharacters(in: .whitespacesAndNewlines) }

    var body: some View {
        AureaAlert(title: title, confirmLabel: "OK",
                   onConfirm: { if !trimmed.isEmpty { onConfirm(trimmed) } },
                   onDismiss: onDismiss,
                   extra: AnyView(field))
            .onAppear {
                if text.isEmpty { text = initial }
                focused = true
            }
    }

    /// Omega fundação (F4): o campo do diálogo claro, com ✕ de limpar.
    private var field: some View {
        AureaDialogField(text: $text, tag: "dialog.field", focus: $focused) {
            if !trimmed.isEmpty { onDismiss(); onConfirm(trimmed) }
        }
    }
}

// NumericKeypad.kt: same arithmetic, display, key order and clamp semantics.
struct KeypadRequest: Identifiable {
    let id = UUID()
    let title: String
    let value: Float
    let unit: String
    let min: Float
    let max: Float
    let decimals: Int
    /// O 100 % de "50%" quando a unidade não é "%" (nil = `max`). Num parâmetro
    /// de efeito, min...max é a faixa DIGITADA e isto é o fim da régua.
    var percentBase: Float? = nil
    let onValue: (Float) -> Void
    // Omega efeitos (P2-2): VÁRIOS CAMPOS no mesmo teclado (X/Y, X/Y/Z, α/β/γ),
    // uma aba por campo acima do visor; `focus` é o campo que abre selecionado.
    // Vazio = um campo só (o de sempre). Com campos, o OK chama `onConfirmFields`
    // com o valor novo de cada campo (nil = não mexido). Par do KeypadRequest.kt.
    var fields: [KeypadField] = []
    var focus: Int = 0
    var onConfirmFields: (([Float?]) -> Void)? = nil
}

/// Um campo do teclado de vários campos: rótulo (X, Y, α…), valor, padrão e faixa aceita.
struct KeypadField {
    let label: String
    let initial: Float
    let defaultValue: Float
    let min: Float
    let max: Float
}

enum KeypadExpression {
    static func isOperator(_ c: Character) -> Bool { "+−-×÷".contains(c) }
    static func evaluate(_ text: String, percentOf: Double) -> Double? {
        let input = Array(text.trimmingCharacters(in: .whitespacesAndNewlines))
        guard !input.isEmpty else { return nil }
        var numbers: [Double] = [], ops: [Character] = []
        var i = 0, expectNumber = true
        var sign = 1.0
        while i < input.count {
            let c = input[i]
            if expectNumber {
                if c == "−" || c == "-" { sign = -sign; i += 1; continue }
                if c == "+" { i += 1; continue }
                let start = i
                while i < input.count && (input[i].isNumber || ",.:".contains(input[i])) { i += 1 }
                guard i > start else { return nil }
                let segments = String(input[start..<i]).split(separator: ":", omittingEmptySubsequences: false)
                var value = 0.0
                for segment in segments {
                    let raw = String(segment)
                    let normalized = raw.contains(",") ? raw.replacingOccurrences(of: ".", with: "").replacingOccurrences(of: ",", with: ".") : raw
                    guard let part = Double(normalized), part.isFinite else { return nil }
                    value = value * 60 + part
                }
                if i < input.count && input[i] == "%" { value = value / 100 * percentOf; i += 1 }
                numbers.append(sign * value); sign = 1; expectNumber = false
            } else {
                guard isOperator(c) else { return nil }
                ops.append(c == "-" ? "−" : c); i += 1; expectNumber = true
            }
        }
        guard !expectNumber else { return nil }
        var reduced = [numbers[0]], additions: [Character] = []
        for index in ops.indices {
            let next = numbers[index + 1]
            switch ops[index] {
            case "×": reduced[reduced.count - 1] *= next
            case "÷": guard next != 0 else { return nil }; reduced[reduced.count - 1] /= next
            default: additions.append(ops[index]); reduced.append(next)
            }
        }
        var result = reduced[0]
        for index in additions.indices { result += (additions[index] == "+" ? 1 : -1) * reduced[index + 1] }
        return result.isFinite ? result : nil
    }
}

struct NumericKeypadSheet: View {
    let request: KeypadRequest
    /// UI v2 (teste): sem véu nem folha — ocupa a área do painel de baixo.
    var inline: Bool = false
    let onDismiss: () -> Void
    @State private var text = ""
    @State private var selectedAll = true
    // Omega efeitos (P2-2): o campo escolhido, o texto guardado de cada campo e
    // quais já foram mexidos (os outros voltam como nil no OK).
    @State private var field = 0
    @State private var texts: [String] = []
    @State private var edited: [Bool] = []
    private let rows = [["7", "8", "9", "⌫"], ["4", "5", "6", "÷"], ["1", "2", "3", "×"], [",", "0", "±", "−"], [":", "%", "=", "+"]]
    private var multi: Bool { request.fields.count >= 2 && request.onConfirmFields != nil }
    private var fieldMin: Float { multi && request.fields.indices.contains(field) ? request.fields[field].min : request.min }
    private var fieldMax: Float { multi && request.fields.indices.contains(field) ? request.fields[field].max : request.max }
    private var percentOf: Double {
        if request.unit == "%" { return 100 }
        let base: Float = request.percentBase ?? request.max
        return base.isFinite ? Double(base) : 100
    }
    private var result: Double? { KeypadExpression.evaluate(text, percentOf: percentOf) }
    private var value: Float? {
        guard let result else { return nil }
        return clamp(result, fieldMin, fieldMax)
    }
    private func clamp(_ result: Double, _ lo: Float, _ hi: Float) -> Float? {
        guard result.isFinite else { return nil }
        let clamped = Float(result).clamped(to: (lo.isNaN ? -.infinity : lo)...(hi.isNaN ? .infinity : hi))
        return clamped.isFinite ? clamped : nil
    }
    /// O valor de cada campo como o OK gravaria (nil = não mexido); `false` = algum campo mexido não fecha a conta.
    private var fieldValues: (values: [Float?], ok: Bool) {
        guard multi else { return ([], true) }
        var ok = true
        let values = request.fields.indices.map { i -> Float? in
            let t = i == field ? text : (texts.indices.contains(i) ? texts[i] : "")
            let touched = (edited.indices.contains(i) && edited[i]) || (i == field && !selectedAll)
            guard touched else { return nil }
            let f = request.fields[i]
            let v = KeypadExpression.evaluate(t, percentOf: percentOf).flatMap { clamp($0, f.min, f.max) }
            if v == nil { ok = false }
            return v
        }
        return (values, ok)
    }
    /// Trocar de aba guarda o texto do campo e seleciona o novo inteiro.
    private func switchTo(_ i: Int) {
        guard multi, i != field, texts.indices.contains(i), texts.indices.contains(field) else { return }
        texts[field] = text
        if !selectedAll { edited[field] = true }
        field = i
        text = texts[i]
        selectedAll = true
    }
    private func display(_ value: Float) -> String { numeroPtBr(value, casas: request.decimals).replacingOccurrences(of: "-", with: "−") }
    private var hint: String {
        guard let result, let value else { return text.isEmpty ? "" : AureaText.t("ds_conta_incompleta") }
        let formatted = comUnidade(numeroPtBr(value, casas: request.decimals), request.unit)
        if Double(value) != result { return AureaText.t("ios_keypad_result", formatted) }
        return !selectedAll && (text.dropFirst().contains(where: KeypadExpression.isOperator) || text.contains("%") || text.contains(":")) ? "= " + formatted : ""
    }
    var body: some View {
        if inline { inlineBody } else { sheetBody }
    }
    /// UI v2 (teste): o teclado na área do painel (~200 pt); a timeline e a prévia continuam à vista.
    /// Visor, ✕ e OK numa linha; as teclas em duas fileiras de 10 (1–0 e as contas). Par do NumericKeypad.kt.
    private let compactRows = [["1", "2", "3", "4", "5", "6", "7", "8", "9", "0"], [",", "±", ":", "%", "÷", "×", "−", "+", "=", "⌫"]]
    private var inlineBody: some View {
        let fieldState = fieldValues
        let ok = multi ? fieldState.ok && (value != nil || selectedAll) : value != nil
        return ScrollView(.vertical) {
            VStack(alignment: .leading, spacing: 6) {
                if multi {
                    HStack(spacing: 6) {
                        ForEach(Array(request.fields.enumerated()), id: \.offset) { i, f in
                            let on = i == field
                            Button { switchTo(i) } label: {
                                Text(f.label).font(.aurea(size: 12)).foregroundStyle(on ? AureaColors.accent : AureaColors.muted)
                                    .frame(maxWidth: .infinity).padding(.vertical, 6)
                                    .background(on ? AureaColors.accentDim : AureaColors.chip, in: RoundedRectangle(cornerRadius: 8))
                                    .contentShape(Rectangle())
                            }
                            .buttonStyle(.plain)
                            .accessibilityLabel(f.label + " " + (on ? text : (texts.indices.contains(i) ? texts[i] : "")))
                            .accessibilityAddTraits(on ? .isSelected : [])
                            .accessibilityIdentifier("keypad.field.\(i)")
                        }
                    }.keepLtr()
                }
                HStack(spacing: 6) {
                    HStack(spacing: 4) {
                        VStack(alignment: .leading, spacing: 0) {
                            Text(request.title).font(.aurea(size: 11)).foregroundStyle(AureaColors.muted).lineLimit(1)
                            if !hint.isEmpty { Text(hint).font(.aurea(size: 11)).foregroundStyle(AureaColors.muted).lineLimit(1) }
                        }
                        Spacer(minLength: 4)
                        Text(text).font(.aurea(size: 22, weight: .bold).monospacedDigit()).lineLimit(1).minimumScaleFactor(0.4)
                            .background(selectedAll ? AureaColors.accentDim : .clear, in: RoundedRectangle(cornerRadius: 4))
                        if !request.unit.isEmpty { Text(request.unit).font(.aurea(size: 14)).foregroundStyle(AureaColors.muted) }
                    }
                    .padding(.horizontal, 12).frame(maxWidth: .infinity).frame(height: 48)
                    .background(AureaColors.stage, in: RoundedRectangle(cornerRadius: 10))
                    Button(action: onDismiss) {
                        Text("✕").font(.aurea(size: 18)).frame(width: 48, height: 48)
                            .background(AureaColors.chip, in: RoundedRectangle(cornerRadius: 10))
                    }
                    .buttonStyle(.plain)
                    .accessibilityLabel(AureaText.t("ds_cancelar"))
                    .accessibilityIdentifier("numeric.keypad.cancel")
                    Button {
                        if multi { request.onConfirmFields?(fieldState.values); onDismiss() }
                        else if let value { request.onValue(value); onDismiss() }
                    } label: {
                        Text("OK").font(.aurea(size: 15, weight: .bold)).frame(width: 64, height: 48)
                            .foregroundStyle(ok ? AureaColors.onAccent : AureaColors.disabled)
                            .background(ok ? AureaColors.accent : AureaColors.chipHigh, in: RoundedRectangle(cornerRadius: 10))
                    }
                    .buttonStyle(.plain).disabled(!ok)
                    .accessibilityIdentifier("numeric.keypad.confirm")
                }.keepLtr()
                ForEach(compactRows.indices, id: \.self) { row in
                    HStack(spacing: 4) {
                        ForEach(compactRows[row], id: \.self) { key in
                            Button { press(key) } label: {
                                Group {
                                    if key == "⌫" { CupertinoGlyph.text(CupertinoGlyph.DeleteLeft, size: 18) }
                                    else { Text(key).font(.aurea(size: 18, weight: .semibold)) }
                                }.foregroundStyle("÷×−+=".contains(key) ? AureaColors.accent : AureaColors.text)
                                    .frame(maxWidth: .infinity).frame(height: 44)
                                    .background("÷×−+=".contains(key) ? AureaColors.accentDim : AureaColors.chip, in: RoundedRectangle(cornerRadius: 8))
                            }
                            .buttonStyle(.plain)
                            .accessibilityIdentifier("numeric.keypad.key.\(key)")
                            .simultaneousGesture(LongPressGesture().onEnded { _ in
                                if key == "⌫" { text = ""; selectedAll = false }
                            })
                        }
                    }.keepLtr()
                }
            }
            .padding(.horizontal, 12).padding(.top, 10).padding(.bottom, 8)
        }
        .frame(maxWidth: .infinity, maxHeight: .infinity)
        .background(AureaColors.editorPanel)
        .contentShape(Rectangle())
        .foregroundStyle(AureaColors.text)
        .accessibilityIdentifier("numeric.keypad.inline")
        .onAppear(perform: prepare)
    }
    private var sheetBody: some View {
        GeometryReader { geometry in
            let topInset = max(0, geometry.safeAreaInsets.top)
            let bottomInset = max(0, geometry.safeAreaInsets.bottom)
            let availableHeight = max(0, geometry.size.height - topInset - bottomInset)
            ZStack(alignment: .bottom) {
                AureaColors.sheetScrim.ignoresSafeArea().onTapGesture(perform: onDismiss)
                VStack(alignment: .leading, spacing: 0) {
                    ScrollView(.vertical) {
                        keypadContents.padding(.horizontal, 16).padding(.top, 14)
                    }.frame(maxWidth: .infinity, maxHeight: .infinity)
                        .accessibilityIdentifier("numeric.keypad.scroll")
                    keypadFooter.padding(.horizontal, 16).padding(.top, 4).padding(.bottom, 12)
                        .fixedSize(horizontal: false, vertical: true).layoutPriority(1)
                }
                .frame(maxWidth: .infinity).frame(height: min(456, availableHeight))
                .background(AureaColors.surface, in: RoundedRectangle(cornerRadius: 13.5))
                .foregroundStyle(AureaColors.text)
                .padding(.bottom, bottomInset)
            }.padding(.top, topInset)
        }.onAppear(perform: prepare)
    }
    private func prepare() {
            if multi {
                field = Swift.min(Swift.max(request.focus, 0), request.fields.count - 1)
                texts = request.fields.map { display($0.initial) }
                edited = Array(repeating: false, count: request.fields.count)
                text = texts[field]
            } else {
                text = display(request.value)
            }
    }
    /// Omega efeitos (P2-2): uma aba por campo (X/Y/Z, α/β/γ) com o valor dele; a ativa em destaque.
    private var fieldTabs: some View {
        HStack(spacing: 6) {
            ForEach(Array(request.fields.enumerated()), id: \.offset) { i, f in
                let on = i == field
                let shown = on ? text : (texts.indices.contains(i) ? texts[i] : "")
                Button { switchTo(i) } label: {
                    VStack(spacing: 0) {
                        Text(f.label).font(.aurea(size: 11)).foregroundStyle(on ? AureaColors.accent : AureaColors.muted)
                        Text(shown).font(.aurea(size: 14, weight: .semibold).monospacedDigit()).foregroundStyle(AureaColors.text)
                            .lineLimit(1).minimumScaleFactor(0.6)
                    }
                    .padding(.horizontal, 8).padding(.vertical, 6)
                    .frame(maxWidth: .infinity)
                    .background(on ? AureaColors.accentDim : AureaColors.chip, in: RoundedRectangle(cornerRadius: 8))
                    .contentShape(Rectangle())
                }
                .buttonStyle(.plain)
                .accessibilityLabel(f.label + " " + shown)
                .accessibilityAddTraits(on ? .isSelected : [])
                .accessibilityIdentifier("keypad.field.\(i)")
            }
        }
        .padding(.bottom, 8)
        .keepLtr()
    }
    private var keypadContents: some View {
        VStack(alignment: .leading, spacing: 0) {
            Text(request.title).font(.aurea(size: 15, weight: .bold)).padding(.bottom, 10)
            if multi { fieldTabs }
            HStack(spacing: 6) {
                Spacer(minLength: 0)
                Text(text).font(.aurea(size: 26, weight: .bold).monospacedDigit()).lineLimit(1).minimumScaleFactor(0.4)
                    .background(selectedAll ? AureaColors.accentDim : .clear, in: RoundedRectangle(cornerRadius: 4))
                if !request.unit.isEmpty { Text(request.unit).font(.aurea(size: 16)).foregroundStyle(AureaColors.muted) }
            }.padding(.horizontal, 14).padding(.vertical, 12).background(AureaColors.stage, in: RoundedRectangle(cornerRadius: 12))
            // Visor e teclas em LTR mesmo em árabe: a conta se lê da esquerda
            // para a direita e o teclado é o 7-8-9 de sempre (como o do sistema).
            .keepLtr()
            Text(hint).font(.aurea(size: 12)).foregroundStyle(AureaColors.muted).frame(maxWidth: .infinity, alignment: .trailing).frame(height: 22)
            ForEach(rows.indices, id: \.self) { row in
                HStack(spacing: 6) {
                    ForEach(rows[row], id: \.self) { key in
                        Button { press(key) } label: {
                            Group {
                                if key == "⌫" { CupertinoGlyph.text(CupertinoGlyph.DeleteLeft, size: 22) }
                                else { Text(key).font(.aurea(size: 21, weight: .semibold)) }
                            }.foregroundStyle("÷×−+=".contains(key) ? AureaColors.accent : AureaColors.text)
                                .frame(maxWidth: .infinity).frame(height: inline ? 40 : 48)
                                .background("÷×−+=".contains(key) ? AureaColors.accentDim : AureaColors.chip, in: RoundedRectangle(cornerRadius: 10))
                        }.buttonStyle(.plain).simultaneousGesture(LongPressGesture().onEnded { _ in
                            if key == "⌫" { text = ""; selectedAll = false }
                        })
                    }
                }.padding(.horizontal, 3).padding(.bottom, inline ? 4 : 6).keepLtr()
            }
        }
    }
    private var keypadFooter: some View {
        HStack(spacing: 10) {
            Button(AureaText.t("ds_cancelar"), action: onDismiss)
                .frame(maxWidth: .infinity, minHeight: 48)
                .background(AureaColors.chip, in: RoundedRectangle(cornerRadius: 8))
                .accessibilityIdentifier("numeric.keypad.cancel")
            // Vários campos: o OK vale se todo campo mexido fecha a conta e grava todos de uma vez.
            let fieldState = fieldValues
            let ok = multi ? fieldState.ok && (value != nil || selectedAll) : value != nil
            Button {
                if multi { request.onConfirmFields?(fieldState.values); onDismiss() }
                else if let value { request.onValue(value); onDismiss() }
            } label: {
                Text("OK").fontWeight(.bold).frame(maxWidth: .infinity, minHeight: 48)
                    .foregroundStyle(ok ? AureaColors.onAccent : AureaColors.disabled)
                    .background(ok ? AureaColors.accent : AureaColors.chipHigh, in: RoundedRectangle(cornerRadius: 8))
            }.disabled(!ok).accessibilityIdentifier("numeric.keypad.confirm")
        }.font(.aurea(size: 15)).buttonStyle(.plain)
    }
    private func press(_ key: String) {
        switch key {
        case "⌫": text = selectedAll ? "" : String(text.dropLast())
        case "±":
            var chars = Array(text), i = text.count
            while i > 0 && (chars[i - 1].isNumber || ",:%".contains(chars[i - 1])) { i -= 1 }
            if i > 0 && chars[i - 1] == "−" && (i == 1 || KeypadExpression.isOperator(chars[i - 2])) { chars.remove(at: i - 1) }
            else { chars.insert("−", at: i) }
            text = String(chars)
        case "=": if let result, abs(result) <= Double(Float.greatestFiniteMagnitude) { text = display(Float(result)) }
        case "%": if text.last?.isNumber == true { text += key }
        case "÷", "×", "−", "+":
            if text.isEmpty { if key == "−" { text = key } }
            else if let last = text.last, KeypadExpression.isOperator(last), !(key == "−" && (last == "×" || last == "÷")) { text = String(text.dropLast()) + key }
            else { text += key }
        case ",":
            let base = selectedAll ? "" : text
            let tail = String(base.reversed().prefix { $0.isNumber || ",:".contains($0) }.reversed())
            if !(tail.split(separator: ":", omittingEmptySubsequences: false).last?.contains(",") ?? false) {
                text = base + (tail.isEmpty || tail.last == ":" ? "0," : ",")
            }
        case ":": if !selectedAll && text.last?.isNumber == true { text += key }
        default: text = (selectedAll ? "" : text) + key
        }
        selectedAll = false
    }
}

struct ActionSheetRequest: Identifiable {
    let id = UUID()
    let title: String
    let message: String?
    let actions: [SheetAction]
    init(title: String, message: String? = nil, items: [(String, () -> Void)]) {
        self.title = title; self.message = message; self.actions = items.map { SheetAction($0.0, onClick: $0.1) }
    }
    init(title: String, message: String? = nil, actions: [SheetAction]) { self.title = title; self.message = message; self.actions = actions }
}

struct NamePromptRequest: Identifiable {
    let id = UUID()
    let title: String
    let initial: String
    let onConfirm: (String) -> Void
    init(title: String, initial: String = "", onConfirm: @escaping (String) -> Void) {
        self.title = title; self.initial = initial; self.onConfirm = onConfirm
    }
}

// Original ui/ds/ColorPicker.kt. Requests and callbacks use display sRGB.
struct ColorSheetRequest: Identifiable {
    let id = UUID()
    let title: String
    let initial: [Float]
    let withAlpha: Bool
    let onChange: (Float, Float, Float, Float) -> Void
    let onDone: () -> Void
    /// Omega aparência (P0-5): retângulo GLOBAL da amostra tocada. Com ele a cor
    /// abre no balão ancorado (seletor embutido); sem ele, no seletor em tela cheia.
    let anchor: CGRect?
    /// 0.4.5: cor de um EFEITO — o conta-gotas amostra com esse efeito (`sampleEffect`) da
    /// camada `sampleLayer` desligado só na captura (o verde antes do Chroma Key). 0 / −1 = a prévia.
    let sampleLayer: Int64
    let sampleEffect: Int32
    init(title: String, initial: [Float], withAlpha: Bool = true, anchor: CGRect? = nil,
         sampleLayer: Int64 = 0, sampleEffect: Int32 = -1,
         onChange: @escaping (Float, Float, Float, Float) -> Void, onDone: @escaping () -> Void) {
        self.title = title; self.initial = initial; self.withAlpha = withAlpha; self.anchor = anchor
        self.sampleLayer = sampleLayer; self.sampleEffect = sampleEffect
        self.onChange = onChange; self.onDone = onDone
    }
}

enum AureaColorSpace {
    static func engineToDisplay(_ values: [Float]) -> [Float] {
        (0..<4).map { index in
            let value = (index < values.count ? values[index] : index == 3 ? 1 : 0).clamped(to: 0...1)
            if index == 3 { return value }
            return value <= 0.0031308 ? value * 12.92 : 1.055 * pow(value, 1 / 2.4) - 0.055
        }
    }
    static func displayToEngine(_ r: Float, _ g: Float, _ b: Float, _ a: Float) -> [Float] {
        [r, g, b].map { value in
            let x = value.clamped(to: 0...1)
            return x <= 0.04045 ? x / 12.92 : pow((x + 0.055) / 1.055, 2.4)
        } + [a.clamped(to: 0...1)]
    }
    static func color(_ rgba: [Float]) -> Color {
        let v = (0..<4).map { index in (index < rgba.count ? rgba[index] : index == 3 ? Float(1) : 0).clamped(to: 0...1) }
        return Color(.sRGB, red: Double(v[0]), green: Double(v[1]), blue: Double(v[2]), opacity: Double(v[3]))
    }
    static func hsv(_ rgba: [Float]) -> (h: Float, s: Float, v: Float, a: Float) {
        let v = (0..<4).map { index in (index < rgba.count ? rgba[index] : index == 3 ? Float(1) : 0).clamped(to: 0...1) }
        // Android colorToHSV receives an ARGB8 color.
        let r = (v[0] * 255).rounded() / 255, g = (v[1] * 255).rounded() / 255, b = (v[2] * 255).rounded() / 255
        let hi = max(r, max(g, b)), lo = min(r, min(g, b)), d = hi - lo
        var h: Float = 0
        if d > 0 {
            if hi == r { h = ((g - b) / d).truncatingRemainder(dividingBy: 6) }
            else if hi == g { h = (b - r) / d + 2 }
            else { h = (r - g) / d + 4 }
            h *= 60; if h < 0 { h += 360 }
        }
        return (h, hi == 0 ? 0 : d / hi, hi, v[3])
    }
    static func rgba(h: Float, s: Float, v: Float, a: Float) -> [Float] {
        let hue = (h.truncatingRemainder(dividingBy: 360) + 360).truncatingRemainder(dividingBy: 360) / 60
        let c = v * s, x = c * (1 - abs(hue.truncatingRemainder(dividingBy: 2) - 1)), m = v - c
        let raw: [Float]
        switch Int(hue) {
        case 0: raw = [c, x, 0]
        case 1: raw = [x, c, 0]
        case 2: raw = [0, c, x]
        case 3: raw = [0, x, c]
        case 4: raw = [x, 0, c]
        default: raw = [c, 0, x]
        }
        return raw.map { (($0 + m).clamped(to: 0...1) * 255).rounded() / 255 } + [a.clamped(to: 0...1)]
    }
}

struct AureaColorSwatch: View {
    let color: Color
    var body: some View {
        Canvas { context, size in
            context.fill(Path(CGRect(origin: .zero, size: size)), with: .color(Color(hex: 0x3A4150)))
            var y: CGFloat = 0, row = 0
            while y < size.height {
                var x: CGFloat = row % 2 == 0 ? 6 : 0
                while x < size.width {
                    context.fill(Path(CGRect(x: x, y: y, width: 6, height: 6)), with: .color(Color(hex: 0x2A303B)))
                    x += 12
                }
                y += 6; row += 1
            }
            context.fill(Path(CGRect(origin: .zero, size: size)), with: .color(color))
        }
    }
}

/// The adjustment sheet is fixed while controls drag. Only the veil or Done
/// dismisses it, matching AureaAdjustSheet (not the native iOS sheet gesture).
struct AureaBottomOverlay<Content: View>: View {
    let modal: Bool
    let onDismiss: () -> Void
    private let fixedFooter: AnyView?
    private let accessibilityID: String
    private let content: () -> Content
    @State private var shown = false
    @State private var closing = false
    @State private var footerHeight: CGFloat = 0
    init(modal: Bool = false, onDismiss: @escaping () -> Void, fixedFooter: AnyView? = nil,
         accessibilityID: String = "",
         @ViewBuilder content: @escaping () -> Content) {
        self.modal = modal; self.onDismiss = onDismiss; self.fixedFooter = fixedFooter; self.content = content
        self.accessibilityID = accessibilityID
        // Reserve all current action rows before their first measured layout.
        _footerHeight = State(initialValue: fixedFooter == nil ? 0 : 80)
    }
    var body: some View {
        GeometryReader { geometry in
            // The proposed viewport already excludes the keyboard and unsafe
            // container edges. Subtracting its reported keyboard inset again
            // collapsed the scrolling body and lifted the footer twice.
            let top: CGFloat = 8
            let bottom: CGFloat = 0
            let handle: CGFloat = modal ? 21 : 0
            let bodyHeight = AureaSheetLayout.bodyHeight(content: .greatestFiniteMagnitude,
                viewport: geometry.size.height, top: top, bottom: bottom, handle: handle, footer: footerHeight)
            ZStack(alignment: .bottom) {
                (modal ? Color.black.opacity(0.54) : AureaColors.sheetScrim)
                    .opacity(shown ? 1 : 0).ignoresSafeArea().onTapGesture { dismiss() }
                VStack(spacing: 0) {
                    if modal {
                        Capsule().fill(Color.white.opacity(0.18)).frame(width: 36, height: 5).padding(.top, 10).padding(.bottom, 6)
                            .contentShape(Rectangle()).gesture(DragGesture().onEnded { if $0.translation.height > 60 { dismiss() } })
                    }
                    AureaSheetScroll(maximumHeight: bodyHeight, content: content)
                    if let fixedFooter {
                        fixedFooter.fixedSize(horizontal: false, vertical: true)
                            .background(GeometryReader { footer in
                                Color.clear.preference(key: AureaSheetFooterHeight.self, value: footer.size.height)
                            })
                            .layoutPriority(1)
                    }
                }
                .frame(maxWidth: .infinity)
                .accessibilityElement(children: .contain)
                .accessibilityIdentifier(accessibilityID)
                .background(AureaColors.surface, in: AureaSheetTopShape(radius: modal ? 18 : 13.5))
                .contentShape(Rectangle()).onTapGesture {}
                .offset(y: shown ? 0 : geometry.size.height)
                .padding(.bottom, bottom)
            }.padding(.top, top)
                .onPreferenceChange(AureaSheetFooterHeight.self) { footerHeight = max(0, $0) }
                .onAppear { withAnimation(.easeOut(duration: 0.22)) { shown = true } }
        }
    }
    private func dismiss() {
        guard !closing else { return }; closing = true
        withAnimation(.easeIn(duration: 0.15)) { shown = false }
        DispatchQueue.main.asyncAfter(deadline: .now() + 0.15, execute: onDismiss)
    }
}
private struct AureaSheetTopShape: Shape {
    let radius: CGFloat
    func path(in rect: CGRect) -> Path {
        var p = Path()
        p.move(to: CGPoint(x: rect.minX, y: rect.maxY)); p.addLine(to: CGPoint(x: rect.minX, y: rect.minY + radius))
        p.addQuadCurve(to: CGPoint(x: rect.minX + radius, y: rect.minY), control: CGPoint(x: rect.minX, y: rect.minY))
        p.addLine(to: CGPoint(x: rect.maxX - radius, y: rect.minY))
        p.addQuadCurve(to: CGPoint(x: rect.maxX, y: rect.minY + radius), control: CGPoint(x: rect.maxX, y: rect.minY))
        p.addLine(to: CGPoint(x: rect.maxX, y: rect.maxY)); p.closeSubpath(); return p
    }
}

struct ColorPickerSheet: View {
    let request: ColorSheetRequest
    let onDismiss: () -> Void
    @EnvironmentObject private var model: AureaModel
    // Conta-gotas (app antigo): o quadro do cabeçote renderizado; e a paleta salva do aparelho.
    @State private var picking = false
    @State private var shot: PreviewShot?
    @State private var palette: [UInt32] = SavedPalette.load()
    @State private var hue: Float = 0
    @State private var saturation: Float = 0
    @State private var brightness: Float = 0
    @State private var alpha: Float = 1
    private let quick: [UInt32] = [0xFFFFFF, 0x000000, 0x6FAED9, 0xA9D3EC, 0x35C4E7, 0x2BE3A0, 0xFFB020, 0xFF6B6B, 0xFF4FA3, 0xAAB6C3, 0x1B2530, 0xF7F9FB]
    private var rgba: [Float] { AureaColorSpace.rgba(h: hue, s: saturation, v: brightness, a: alpha) }
    private var current: Color { AureaColorSpace.color(rgba) }
    var body: some View {
        AureaBottomOverlay(onDismiss: onDismiss, fixedFooter: AnyView(
            Button(AureaText.t("ds_pronto"), action: onDismiss)
                .font(.aurea(size: 15, weight: .semibold)).foregroundStyle(AureaColors.accent)
                .frame(maxWidth: .infinity, minHeight: 44)
                .padding(.horizontal, 18).padding(.top, 4).padding(.bottom, 12)
                .buttonStyle(AureaPressStyle()).accessibilityIdentifier("color.picker.done")
        )) {
            VStack(alignment: .leading, spacing: 0) {
                HStack(spacing: 12) {
                    Text(AureaText.t("ds_cor")).font(.aurea(size: 17, weight: .bold))
                    HStack(spacing: 0) {
                        AureaColorSwatch(color: AureaColorSpace.color(request.initial)).contentShape(Rectangle()).onTapGesture { setColor(request.initial) }
                        AureaColorSwatch(color: current)
                    }.frame(width: 76, height: 28).clipShape(RoundedRectangle(cornerRadius: 8))
                    Spacer(minLength: 0)
                }.padding(.bottom, 10)
                Group {
                    if picking, let shot { PreviewEyedropper(shot: shot) { rgb in setColor(rgb + [alpha]) } }
                    else { board }
                }.padding(.bottom, 14)
                hueStrip
                if request.withAlpha {
                    HStack(spacing: 8) {
                        ColorValueStrip(value: alpha, onValue: { alpha = $0; push() }) {
                            let opaque = AureaColorSpace.color([rgba[0], rgba[1], rgba[2], 1])
                            AureaColorSwatch(color: .clear)
                                .overlay(LinearGradient(colors: [opaque.opacity(0), opaque], startPoint: .leading, endPoint: .trailing))
                        }
                        Text("\(Int((alpha * 100).rounded()))%").font(.aurea(size: 13, weight: .semibold)).foregroundStyle(AureaColors.accent)
                            .frame(width: 52, height: 30).background(AureaColors.chip, in: RoundedRectangle(cornerRadius: 8))
                    }.padding(.top, 10)
                }
                HStack(spacing: 4) {
                    Text("#").font(.aurea(size: 14)).foregroundStyle(AureaColors.muted)
                    Text(String(format: "%02X%02X%02X", Int((rgba[0] * 255).rounded()), Int((rgba[1] * 255).rounded()), Int((rgba[2] * 255).rounded())))
                        .font(.aurea(size: 14).monospacedDigit()).padding(.horizontal, 8).padding(.vertical, 6)
                        .frame(width: 96).background(AureaColors.chip, in: RoundedRectangle(cornerRadius: 8))
                    Text("H \(Int(hue.rounded()))°  S \(Int((saturation * 100).rounded()))%  V \(Int((brightness * 100).rounded()))%")
                        .font(.aurea(size: 12)).foregroundStyle(AureaColors.muted).padding(.leading, 4)
                }.padding(.top, 12)
                Button { togglePicking() } label: {
                    HStack(spacing: 6) {
                        CupertinoGlyph.text(CupertinoGlyph.Eyedropper, size: 15, color: picking ? AureaColors.accent : AureaColors.text)
                        Text(AureaText.t(picking ? "ds_arraste_para_pegar" : "ds_pegar_da_previa")).font(.aurea(size: 12, weight: .semibold))
                            .foregroundStyle(picking ? AureaColors.accent : AureaColors.text)
                    }.padding(.horizontal, 12).padding(.vertical, 6)
                        .background(picking ? AureaColors.accent.opacity(0.18) : AureaColors.chip, in: Capsule())
                }.buttonStyle(.plain).padding(.top, 10)
                // Paleta salva (por aparelho): + guarda a cor atual, toque reusa, segurar apaga.
                Text(AureaText.t("ds_paleta_salva")).font(.aurea(size: 12)).foregroundStyle(AureaColors.muted).padding(.top, 12).padding(.bottom, 8)
                AureaFlowLayout(hGap: 10, vGap: 10) {
                    Button { palette = SavedPalette.add(palette, SavedPalette.pack(rgba)) } label: {
                        CupertinoGlyph.text(CupertinoGlyph.Plus, size: 14, color: AureaColors.text)
                            .frame(width: 30, height: 30).background(AureaColors.chip, in: Circle())
                            .overlay(Circle().stroke(AureaColors.border, lineWidth: 1))
                    }.buttonStyle(.plain).accessibilityLabel(AureaText.t("ds_salvar_cor"))
                    ForEach(palette, id: \.self) { packed in
                        let c = SavedPalette.unpack(packed)
                        AureaColorSwatch(color: AureaColorSpace.color(c)).frame(width: 30, height: 30).clipShape(Circle())
                            .overlay(Circle().stroke(AureaColors.border, lineWidth: 1))
                            .contentShape(Circle())
                            .onTapGesture { setColor(c) }
                            .onLongPressGesture { palette = SavedPalette.remove(palette, packed) }
                    }
                }
                Text(AureaText.t("ds_rapidas")).font(.aurea(size: 12)).foregroundStyle(AureaColors.muted).padding(.top, 12).padding(.bottom, 8)
                AureaFlowLayout(hGap: 10, vGap: 10) {
                    ForEach(quick, id: \.self) { rgb in
                        Circle().fill(Color(hex: rgb)).overlay(Circle().stroke(AureaColors.border, lineWidth: 1)).frame(width: 30, height: 30)
                            .contentShape(Circle()).onTapGesture { setColor([Float((rgb >> 16) & 255) / 255, Float((rgb >> 8) & 255) / 255, Float(rgb & 255) / 255, alpha]) }
                    }
                }
            }.padding(.init(top: 12, leading: 18, bottom: 16, trailing: 18)).foregroundStyle(AureaColors.text)
        }.onAppear { load(request.initial) }
        .onChange(of: model.projectGeneration) { _ in picking = false; shot = nil }
        .onChange(of: model.panel) { _ in picking = false; shot = nil }
        .task(id: picking) {
            guard picking else { shot = nil; return }
            let project = model.projectGeneration
            let panel = model.panel
            let frame = await model.capturePreviewFrame(720)
            guard !Task.isCancelled, picking, model.projectGeneration == project, model.panel == panel else { return }
            guard let frame,
                  let image = UIImage.fromRGBA(frame.data, width: Int(frame.width), height: Int(frame.height)) else {
                picking = false
                return
            }
            shot = PreviewShot(image: image, rgba: frame.data, width: Int(frame.width), height: Int(frame.height))
        }
    }
    private var board: some View {
        GeometryReader { geometry in
            let hueColor = AureaColorSpace.color(AureaColorSpace.rgba(h: hue, s: 1, v: 1, a: 1))
            ZStack(alignment: .topLeading) {
                LinearGradient(colors: [.white, hueColor], startPoint: .leading, endPoint: .trailing)
                LinearGradient(colors: [.clear, .black], startPoint: .top, endPoint: .bottom)
                Circle().stroke(.white, lineWidth: 2.5).frame(width: 18, height: 18)
                    .position(x: CGFloat(saturation) * geometry.size.width, y: CGFloat(1 - brightness) * geometry.size.height)
            }.clipShape(RoundedRectangle(cornerRadius: 10)).contentShape(Rectangle())
                .gesture(DragGesture(minimumDistance: 0).onChanged { value in
                    saturation = Float(value.location.x / max(1, geometry.size.width)).clamped(to: 0...1)
                    brightness = 1 - Float(value.location.y / max(1, geometry.size.height)).clamped(to: 0...1)
                    push()
                })
        }.frame(height: 170)
        // Quadro S×V: o gradiente (.leading → .trailing) e o ponto/gesto (x absoluto)
        // precisam do mesmo eixo; em LTR fixo os dois concordam em qualquer idioma.
        .keepLtr()
    }
    private var hueStrip: some View {
        ColorValueStrip(value: hue / 360, onValue: { hue = $0 * 360; push() }) {
            LinearGradient(colors: (0...6).map { AureaColorSpace.color(AureaColorSpace.rgba(h: Float($0) * 60, s: 1, v: 1, a: 1)) }, startPoint: .leading, endPoint: .trailing)
        }
    }
    private func togglePicking() {
        shot = nil
        picking.toggle()
    }
    private func load(_ rgba: [Float]) { let hsv = AureaColorSpace.hsv(rgba); hue = hsv.h; saturation = hsv.s; brightness = hsv.v; alpha = hsv.a }
    private func setColor(_ rgba: [Float]) { load(rgba); push() }
    private func push() { let c = rgba; request.onChange(c[0], c[1], c[2], c[3]) }
}
/// Paleta salva POR APARELHO (UserDefaults): RGBA 8 bits sRGB empacotado,
/// a mais nova primeiro, sem repetir, até 24 (SavedPalette do Android).
enum SavedPalette {
    private static let key = "aurea.palette"
    static func load() -> [UInt32] { ((UserDefaults.standard.array(forKey: key) as? [NSNumber]) ?? []).map(\.uint32Value).prefix(24).map { $0 } }
    private static func save(_ colors: [UInt32]) -> [UInt32] { UserDefaults.standard.set(colors.map { NSNumber(value: $0) }, forKey: key); return colors }
    static func add(_ current: [UInt32], _ packed: UInt32) -> [UInt32] { save(Array(([packed] + current.filter { $0 != packed }).prefix(24))) }
    static func remove(_ current: [UInt32], _ packed: UInt32) -> [UInt32] { save(current.filter { $0 != packed }) }
    static func pack(_ c: [Float]) -> UInt32 {
        func b(_ i: Int) -> UInt32 { UInt32((min(max(c.count > i ? c[i] : 1, 0), 1) * 255).rounded()) }
        return (b(0) << 24) | (b(1) << 16) | (b(2) << 8) | b(3)
    }
    static func unpack(_ v: UInt32) -> [Float] { [Float((v >> 24) & 255) / 255, Float((v >> 16) & 255) / 255, Float((v >> 8) & 255) / 255, Float(v & 255) / 255] }
}

/// O quadro do cabeçote para o conta-gotas (RGBA8 sRGB, alfa reto).
struct PreviewShot {
    let image: UIImage
    let rgba: Data
    let width: Int
    let height: Int
    func color(_ x: Int, _ y: Int) -> [Float] {
        let i = (min(max(y, 0), height - 1) * width + min(max(x, 0), width - 1)) * 4
        guard i + 3 < rgba.count else { return [0, 0, 0] }
        let s = rgba.startIndex + i
        return [Float(rgba[s]) / 255, Float(rgba[s + 1]) / 255, Float(rgba[s + 2]) / 255]
    }
}

/// O CONTA-GOTAS: a prévia numa caixa de 200 pt; arrastar mostra a lupa
/// (pixels ampliados, mira e anel da cor) e manda a cor ao vivo.
private struct PreviewEyedropper: View {
    let shot: PreviewShot
    let onColor: ([Float]) -> Void
    @State private var touch: (Int, Int)?
    @State private var picked: [Float] = [0, 0, 0]
    var body: some View {
        GeometryReader { geo in
            let k = min(geo.size.width / CGFloat(shot.width), geo.size.height / CGFloat(shot.height))
            let ox = (geo.size.width - CGFloat(shot.width) * k) / 2, oy = (geo.size.height - CGFloat(shot.height) * k) / 2
            Canvas { context, size in
                let image = context.resolve(Image(uiImage: shot.image).interpolation(.none))
                context.draw(image, in: CGRect(x: ox, y: oy, width: CGFloat(shot.width) * k, height: CGFloat(shot.height) * k))
                guard let at = touch else { return }
                let px = at.0, py = at.1
                // Lupa acima do dedo: ~11 pixels ampliados, mira no centro, anel da cor.
                let r: CGFloat = 34, zoom = 2 * r / 11
                let tx = ox + (CGFloat(px) + 0.5) * k, ty = oy + (CGFloat(py) + 0.5) * k
                let c = CGPoint(x: min(max(tx, r), size.width - r), y: max(ty - r - 18, r))
                var lens = context
                lens.clip(to: Path(ellipseIn: CGRect(x: c.x - r, y: c.y - r, width: 2 * r, height: 2 * r)))
                lens.fill(Path(CGRect(x: c.x - r, y: c.y - r, width: 2 * r, height: 2 * r)), with: .color(.black))
                lens.draw(image, in: CGRect(x: c.x - (CGFloat(px) + 0.5) * zoom, y: c.y - (CGFloat(py) + 0.5) * zoom,
                                            width: CGFloat(shot.width) * zoom, height: CGFloat(shot.height) * zoom))
                lens.stroke(Path(CGRect(x: c.x - zoom / 2, y: c.y - zoom / 2, width: zoom, height: zoom)), with: .color(.white), lineWidth: 1.5)
                context.stroke(Path(ellipseIn: CGRect(x: c.x - r + 2.5, y: c.y - r + 2.5, width: 2 * r - 5, height: 2 * r - 5)),
                               with: .color(AureaColorSpace.color(picked + [1])), lineWidth: 5)
                context.stroke(Path(ellipseIn: CGRect(x: c.x - r - 2.5, y: c.y - r - 2.5, width: 2 * r + 5, height: 2 * r + 5)), with: .color(.white), lineWidth: 1.5)
            }
            .contentShape(Rectangle())
            .gesture(DragGesture(minimumDistance: 0).onChanged { e in
                let px = Int((e.location.x - ox) / k), py = Int((e.location.y - oy) / k)
                let cx = min(max(px, 0), shot.width - 1), cy = min(max(py, 0), shot.height - 1)
                touch = (cx, cy)
                picked = shot.color(cx, cy)
                onColor(picked)
            }.onEnded { _ in touch = nil })
        }
        .frame(height: 200).background(Color.black).clipShape(RoundedRectangle(cornerRadius: 10))
        .accessibilityLabel(AureaText.t("ds_arraste_para_pegar"))
    }
}

private struct ColorValueStrip<Background: View>: View {
    let value: Float
    let onValue: (Float) -> Void
    @ViewBuilder let background: () -> Background
    var body: some View {
        GeometryReader { geometry in
            ZStack {
                background().frame(height: 26).clipShape(RoundedRectangle(cornerRadius: 6))
                RoundedRectangle(cornerRadius: 7).stroke(.white, lineWidth: 2.5).frame(width: 14, height: 30)
                    .position(x: min(max(7, CGFloat(value) * geometry.size.width), max(7, geometry.size.width - 7)), y: 15)
            }.contentShape(Rectangle()).gesture(DragGesture(minimumDistance: 0).onChanged { onValue(Float($0.location.x / max(1, geometry.size.width)).clamped(to: 0...1)) })
        }.frame(height: 30)
        // Matiz/opacidade: gradiente e alça no mesmo eixo do x absoluto do gesto.
        .keepLtr()
    }
}
