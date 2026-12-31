// =============================================================================
//  Aurea / platform / ios / app / CutControls.swift
//
//  AUREACUT · peças próprias dos painéis. Alvos de 44 pt, uma ação por linha.
//  Par do cut/CutControls.kt (CutSearch: cut/CutLooks.kt).
// =============================================================================
import SwiftUI
import UIKit

/// A moldura de todo painel: título no meio, "tirar" à esquerda e ✓ à direita.
@MainActor struct CutPanelFrame<Leading: View, Content: View>: View {
    private let title: String
    private let tag: String
    private let onDone: () -> Void
    private let leading: Leading
    private let content: Content

    init(title: String, tag: String, onDone: @escaping () -> Void,
         @ViewBuilder leading: () -> Leading, @ViewBuilder content: () -> Content) {
        self.title = title
        self.tag = tag
        self.onDone = onDone
        self.leading = leading()
        self.content = content()
    }

    var body: some View {
        VStack(spacing: 0) {
            HStack(spacing: 0) {
                HStack(spacing: 0) { leading }.frame(width: 96, alignment: .leading)
                Text(title)
                    .font(.aurea(size: 14.5, weight: .semibold)).foregroundColor(AureaColors.text)
                    .lineLimit(1).truncationMode(.tail)
                    .frame(maxWidth: .infinity)
                CutIconButton(icon: .check, label: AureaText.t("ac_done"), tag: "cut.panel.done", tint: AureaColors.accent, action: onDone)
                    .frame(width: 96, alignment: .trailing)
            }
            .padding(.horizontal, 6)
            .frame(height: 46)
            VStack(spacing: 0) { content }
                .frame(maxWidth: .infinity, maxHeight: .infinity, alignment: .top)
        }
        .frame(maxWidth: .infinity, maxHeight: .infinity, alignment: .top)
        .background(AureaColors.editorPanel)
        .accessibilityElement(children: .contain)
        .accessibilityIdentifier("cut.panel.\(tag)")
    }
}

extension CutPanelFrame where Leading == EmptyView {
    init(title: String, tag: String, onDone: @escaping () -> Void, @ViewBuilder content: () -> Content) {
        self.init(title: title, tag: tag, onDone: onDone, leading: { EmptyView() }, content: content)
    }
}

/// O corpo que rola dos painéis de controles.
@MainActor struct CutPanelBody<Content: View>: View {
    private let content: Content
    init(@ViewBuilder content: () -> Content) { self.content = content() }
    var body: some View {
        ScrollView(.vertical, showsIndicators: false) {
            VStack(alignment: .leading, spacing: 0) { content }
                .frame(maxWidth: .infinity, alignment: .leading)
                .padding(.horizontal, 16)
                .padding(.bottom, 16)
        }
        .frame(maxWidth: .infinity, maxHeight: .infinity)
    }
}

@MainActor struct CutIconButton: View {
    let icon: CutIcon
    let label: String
    let tag: String
    var tint: Color = AureaColors.text
    var enabled: Bool = true
    var size: CGFloat = 44
    var glyph: CGFloat = 22
    let action: () -> Void
    var body: some View {
        Button(action: action) {
            CutGlyph(icon: icon, color: enabled ? tint : AureaColors.disabled, size: glyph)
                .frame(width: size, height: size)
                .contentShape(Rectangle())
        }
        .buttonStyle(AureaPressStyle())
        .disabled(!enabled)
        .accessibilityLabel(label)
        .accessibilityIdentifier(tag)
    }
}

/// "Tirar" / "Restaurar" no canto do painel.
@MainActor struct CutHeadAction: View {
    let label: String
    let tag: String
    var enabled: Bool = true
    let action: () -> Void
    var body: some View {
        Button(action: action) {
            Text(label)
                .font(.aurea(size: 13, weight: .medium)).foregroundColor(enabled ? AureaColors.muted : AureaColors.disabled)
                .lineLimit(1)
                .padding(.horizontal, 10)
                .frame(minHeight: 44)
                .contentShape(Rectangle())
        }
        .buttonStyle(AureaPressStyle())
        .disabled(!enabled)
        .accessibilityIdentifier(tag)
    }
}

/// A linha de valor do AUREACUT: nome em cima, barra cheia a partir de `origin`,
/// número que abre o teclado e, quando a propriedade anima, o losango. Dois toques
/// na barra voltam ao `reset`. Um arrasto = um passo de desfazer (`onStart`/`onEnd`).
@MainActor struct CutSlider: View {
    private let label: String
    private let value: Float
    private let range: ClosedRange<Float>
    private let tag: String
    private let origin: Float
    private let reset: Float?
    private let enabled: Bool
    private let typed: ClosedRange<Float>
    private let format: (Float) -> String
    private let key: Bool?
    private let onKey: (() -> Void)?
    private let onStart: () -> Void
    private let onEnd: () -> Void
    private let onChange: (Float) -> Void

    @State private var live: Float?
    @State private var base: Float = 0
    @State private var typing = false
    @State private var lastTap: TimeInterval = 0

    /// `origin` nulo = começo da faixa.
    init(label: String, value: Float, range: ClosedRange<Float>, tag: String, origin: Float? = nil, reset: Float? = nil,
         enabled: Bool = true, typed: ClosedRange<Float>? = nil, format: @escaping (Float) -> String = { String(Int($0.rounded())) },
         key: Bool? = nil, onKey: (() -> Void)? = nil, onStart: @escaping () -> Void = {}, onEnd: @escaping () -> Void = {},
         onChange: @escaping (Float) -> Void) {
        self.label = label
        self.value = value
        self.range = range
        self.tag = tag
        self.origin = origin ?? range.lowerBound
        self.reset = reset
        self.enabled = enabled
        self.typed = typed ?? range
        self.format = format
        self.key = key
        self.onKey = onKey
        self.onStart = onStart
        self.onEnd = onEnd
        self.onChange = onChange
    }

    private let pad: CGFloat = 10
    private var shown: Float { live ?? value }
    private var rest: Float { reset ?? origin }
    private var span: Float {
        let s = range.upperBound - range.lowerBound
        return s > 0 && s.isFinite ? s : 1
    }
    private func clamp(_ v: Float) -> Float { min(max(v, range.lowerBound), range.upperBound) }
    private func commit(_ v: Float) { onStart(); onChange(v); onEnd() }

    var body: some View {
        VStack(spacing: 0) {
            header
            bar
        }
        .padding(.vertical, 4)
        .background {
            if typing {
                CutNumberDialog(title: label, initial: format(value).filter { $0.isNumber || "-.,".contains($0) },
                                onDismiss: { typing = false }) { number in
                    typing = false
                    commit(min(max(number, typed.lowerBound), typed.upperBound))
                }
            }
        }
    }

    private var header: some View {
        HStack(spacing: 0) {
            Text(label)
                .font(.aurea(size: 12.5)).foregroundColor(enabled ? AureaColors.muted : AureaColors.disabled)
                .lineLimit(1).truncationMode(.tail)
                .frame(maxWidth: .infinity, alignment: .leading)
            if let onKey {
                let on = key == true
                CutIconButton(icon: on ? .keyFull : .key, label: AureaText.t(on ? "ac_key_remove" : "ac_key_add"), tag: "\(tag).key",
                              tint: on ? AureaColors.keyframe : AureaColors.subtle, enabled: enabled, size: 34, glyph: 16, action: onKey)
            }
            Button { typing = true } label: {
                Text(format(shown))
                    .font(.aurea(size: 12.5, weight: .semibold)).monospacedDigit()
                    .foregroundColor(enabled ? AureaColors.text : AureaColors.disabled)
                    .lineLimit(1)
                    .padding(.horizontal, 9).padding(.vertical, 4)
                    .background(AureaColors.chip, in: RoundedRectangle(cornerRadius: 7))
                    .contentShape(Rectangle())
            }
            .buttonStyle(AureaPressStyle())
            .disabled(!enabled)
            .accessibilityIdentifier("\(tag).value")
        }
        .frame(minHeight: 26)
    }

    private var bar: some View {
        GeometryReader { geometry in
            let width: CGFloat = geometry.size.width
            track(width)
                .overlay {
                    CutSlidePad(enabled: enabled, onTap: { x in tapped(x, width) }, onStart: began,
                                onMove: { dx in dragged(dx, width) }, onEnd: ended)
                }
        }
        .frame(height: 34)
        .keepLtr()
        .accessibilityElement()
        .accessibilityLabel(label)
        .accessibilityValue(format(shown))
        .accessibilityAdjustableAction { direction in
            guard enabled else { return }
            let step: Float = direction == .increment ? span / 20 : -span / 20
            commit(clamp(value + step))
        }
        .accessibilityIdentifier(tag)
    }

    private func track(_ width: CGFloat) -> some View {
        let w: CGFloat = max(1, width - pad * 2)
        func at(_ v: Float) -> CGFloat {
            let k: Float = min(max((v - range.lowerBound) / span, 0), 1)
            return pad + CGFloat(k) * w
        }
        let a: CGFloat = at(origin)
        let b: CGFloat = at(shown)
        let r: CGFloat = at(rest)
        let marked = rest > range.lowerBound && rest < range.upperBound
        let knob: CGFloat = live != nil ? 10 : 8
        let on = enabled
        return Canvas { context, size in
            let y: CGFloat = size.height / 2
            let back = CGRect(x: 10, y: y - 2, width: w, height: 4)
            context.fill(Path(roundedRect: back, cornerRadius: 2), with: .color(AureaColors.chipHigh))
            let fill = CGRect(x: min(a, b), y: y - 2, width: abs(b - a), height: 4)
            context.fill(Path(roundedRect: fill, cornerRadius: 2), with: .color(on ? AureaColors.accent : AureaColors.disabled))
            if marked { context.fill(Path(ellipseIn: CGRect(x: r - 2, y: y + 7, width: 4, height: 4)), with: .color(AureaColors.subtle)) }
            let dot = CGRect(x: b - knob, y: y - knob, width: knob * 2, height: knob * 2)
            context.fill(Path(ellipseIn: dot), with: .color(on ? Color.white : AureaColors.disabled))
        }
    }

    private func tapped(_ x: CGFloat, _ width: CGFloat) {
        let now = ProcessInfo.processInfo.systemUptime
        let double = now - lastTap < 0.3
        lastTap = now
        if double, let reset { commit(reset); return }
        let k = Float((x - pad) / max(1, width - pad * 2))
        commit(clamp(range.lowerBound + k * span))
    }

    private func began() { base = value; live = value; onStart() }

    /// O arrasto é relativo: encostar o dedo não pula o valor.
    private func dragged(_ dx: CGFloat, _ width: CGFloat) {
        guard live != nil else { return }
        var next = clamp(base + Float(dx / max(1, width - pad * 2)) * span)
        if abs(next - rest) < span * 0.012 {
            if live != rest { UISelectionFeedbackGenerator().selectionChanged() }
            next = rest
        }
        if next != live { live = next; onChange(next) }
    }

    private func ended() {
        live = nil
        onEnd()
    }
}

/// O dedo na barra: só o arrasto deitado é dela; em pé, a lista rola.
private struct CutSlidePad: UIViewRepresentable {
    let enabled: Bool
    let onTap: (CGFloat) -> Void
    let onStart: () -> Void
    let onMove: (CGFloat) -> Void
    let onEnd: () -> Void

    func makeCoordinator() -> Coordinator { Coordinator(self) }

    func makeUIView(context: Context) -> UIView {
        let view = UIView()
        view.backgroundColor = .clear
        let pan = UIPanGestureRecognizer(target: context.coordinator, action: #selector(Coordinator.pan(_:)))
        pan.maximumNumberOfTouches = 1
        pan.delegate = context.coordinator
        view.addGestureRecognizer(pan)
        view.addGestureRecognizer(UITapGestureRecognizer(target: context.coordinator, action: #selector(Coordinator.tap(_:))))
        return view
    }

    func updateUIView(_ view: UIView, context: Context) {
        context.coordinator.pad = self
        view.isUserInteractionEnabled = enabled
    }

    static func dismantleUIView(_ view: UIView, coordinator: Coordinator) {
        // O painel saiu no meio do arrasto: o passo de desfazer fecha.
        guard coordinator.open else { return }
        coordinator.open = false
        let end = coordinator.pad.onEnd
        DispatchQueue.main.async { end() }
    }

    @MainActor final class Coordinator: NSObject, UIGestureRecognizerDelegate {
        var pad: CutSlidePad
        var open = false
        init(_ pad: CutSlidePad) { self.pad = pad }

        func gestureRecognizerShouldBegin(_ gestureRecognizer: UIGestureRecognizer) -> Bool {
            guard let pan = gestureRecognizer as? UIPanGestureRecognizer else { return true }
            let v = pan.velocity(in: pan.view)
            return abs(v.x) >= abs(v.y)
        }

        @objc func pan(_ sender: UIPanGestureRecognizer) {
            switch sender.state {
            case .began:
                open = true
                pad.onStart()
                pad.onMove(sender.translation(in: sender.view).x)
            case .changed:
                pad.onMove(sender.translation(in: sender.view).x)
            case .ended, .cancelled, .failed:
                if open { open = false; pad.onEnd() }
            default: break
            }
        }

        @objc func tap(_ sender: UITapGestureRecognizer) { pad.onTap(sender.location(in: sender.view).x) }
    }
}

@MainActor private struct CutNumberDialog: View {
    let title: String
    let onDismiss: () -> Void
    let onValue: (Float) -> Void
    @State private var text: String
    @FocusState private var focused: Bool

    init(title: String, initial: String, onDismiss: @escaping () -> Void, onValue: @escaping (Float) -> Void) {
        self.title = title
        self.onDismiss = onDismiss
        self.onValue = onValue
        _text = State(initialValue: initial)
    }

    private func done() {
        if let number = Float(text.replacingOccurrences(of: ",", with: ".")), number.isFinite { onValue(number) } else { onDismiss() }
    }

    var body: some View {
        CutDialog(title: title, onDismiss: onDismiss, onConfirm: done) {
            TextField("", text: $text)
                .font(.aurea(size: 22, weight: .semibold)).foregroundColor(AureaColors.text)
                .multilineTextAlignment(.center)
                .tint(AureaColors.accent)
                .keyboardType(.numbersAndPunctuation).submitLabel(.done)
                .onSubmit(done)
                .focused($focused)
                .padding(.vertical, 14)
                .background(AureaColors.chip, in: RoundedRectangle(cornerRadius: 12))
                .onChange(of: text) { next in
                    let clean = String(next.filter { $0.isNumber || "-.,".contains($0) }.prefix(9))
                    if clean != next { text = clean }
                }
                .onAppear { DispatchQueue.main.asyncAfter(deadline: .now() + 0.1) { focused = true } }
                .accessibilityIdentifier("cut.number")
        }
    }
}

/// Caixa por cima da tela inteira. Ponha dentro de um `if`: sair da árvore fecha.
@MainActor struct CutDialog<Content: View>: View {
    private let title: String
    private let onDismiss: () -> Void
    private let onConfirm: (() -> Void)?
    private let confirm: String?
    private let content: Content

    init(title: String, onDismiss: @escaping () -> Void, onConfirm: (() -> Void)? = nil, confirm: String? = nil,
         @ViewBuilder content: () -> Content) {
        self.title = title
        self.onDismiss = onDismiss
        self.onConfirm = onConfirm
        self.confirm = confirm
        self.content = content()
    }

    var body: some View {
        Color.clear
            .frame(width: 1, height: 1)
            .fullScreenCover(isPresented: .constant(true)) {
                ZStack {
                    Color.black.opacity(0.55).ignoresSafeArea()
                        .onTapGesture(perform: onDismiss)
                        .accessibilityHidden(true)
                    box
                }
                .background(CutClearCover())
            }
            .transaction { $0.disablesAnimations = true }
    }

    private var box: some View {
        VStack(alignment: .leading, spacing: 14) {
            Text(title).font(.aurea(size: 16, weight: .semibold)).foregroundColor(AureaColors.text)
            content
            HStack(spacing: 10) {
                CutButton(label: AureaText.t("ac_cancel"), tag: "cut.dialog.cancel", strong: false, action: onDismiss)
                if let onConfirm {
                    CutButton(label: confirm ?? AureaText.t("ac_done"), tag: "cut.dialog.ok", action: onConfirm)
                }
            }
        }
        .padding(18)
        .frame(maxWidth: 380)
        .background(AureaColors.editorPanelHigh, in: RoundedRectangle(cornerRadius: 22))
        .padding(.horizontal, 24)
        .accessibilityElement(children: .contain)
        .accessibilityAddTraits(.isModal)
        .accessibilityAction(.escape, onDismiss)
    }
}

/// O `presentationBackground` só existe no iOS 16.4: aqui o fundo da cobertura fica transparente à mão.
private struct CutClearCover: UIViewRepresentable {
    final class Probe: UIView {
        override func didMoveToWindow() {
            super.didMoveToWindow()
            guard window != nil else { return }
            var view: UIView? = superview
            while let current = view, !(current is UIWindow) {
                current.backgroundColor = .clear
                // A view do controlador da cobertura é a última que interessa.
                if current.next is UIViewController { break }
                view = current.superview
            }
        }
    }
    func makeUIView(context: Context) -> UIView {
        let view = Probe()
        view.isUserInteractionEnabled = false
        return view
    }
    func updateUIView(_ view: UIView, context: Context) {}
}

/// Ocupa a largura que receber.
@MainActor struct CutButton: View {
    let label: String
    let tag: String
    var strong: Bool = true
    var enabled: Bool = true
    var icon: CutIcon? = nil
    let action: () -> Void
    private var ink: Color {
        if !enabled { return AureaColors.disabled }
        return strong ? AureaColors.onAccent : AureaColors.text
    }
    var body: some View {
        Button(action: action) {
            HStack(spacing: 8) {
                if let icon { CutGlyph(icon: icon, color: ink, size: 18) }
                Text(label)
                    .font(.aurea(size: 14, weight: .semibold)).foregroundColor(ink)
                    .lineLimit(2).multilineTextAlignment(.center)
            }
            .padding(.horizontal, 14).padding(.vertical, 10)
            .frame(maxWidth: .infinity, minHeight: 44)
            .background(strong && enabled ? AureaColors.accent : AureaColors.chip, in: RoundedRectangle(cornerRadius: 12))
            .contentShape(Rectangle())
        }
        .buttonStyle(AureaPressStyle())
        .disabled(!enabled)
        .accessibilityIdentifier(tag)
    }
}

/// Abas do painel: texto com um traço embaixo da ativa.
@MainActor struct CutTabs: View {
    let labels: [String]
    let selected: Int
    let tag: String
    let onSelect: (Int) -> Void
    var body: some View {
        ScrollView(.horizontal, showsIndicators: false) {
            HStack(spacing: 0) {
                ForEach(labels.indices, id: \.self) { i in tab(i) }
            }
            .padding(.horizontal, 8)
        }
        .fixedSize(horizontal: false, vertical: true)
        .frame(maxWidth: .infinity, alignment: .leading)
    }
    private func tab(_ i: Int) -> some View {
        let on = i == selected
        return Button { onSelect(i) } label: {
            VStack(spacing: 5) {
                Text(labels[i])
                    .font(.aurea(size: 13.5, weight: on ? .semibold : .regular))
                    .foregroundColor(on ? AureaColors.text : AureaColors.muted).lineLimit(1)
                Capsule().fill(on ? AureaColors.accent : Color.clear).frame(width: 18, height: 2)
            }
            .padding(.horizontal, 12)
            .frame(minHeight: 40)
            .contentShape(Rectangle())
        }
        .buttonStyle(AureaPressStyle())
        .accessibilityAddTraits(on ? .isSelected : [])
        .accessibilityIdentifier("\(tag).\(i)")
    }
}

/// Escolha curta: uma pílula por opção, em faixa que rola.
@MainActor struct CutChips: View {
    let labels: [String]
    let selected: Int
    let tag: String
    let onSelect: (Int) -> Void
    var body: some View {
        ScrollView(.horizontal, showsIndicators: false) {
            HStack(spacing: 8) {
                ForEach(labels.indices, id: \.self) { i in chip(i) }
            }
            .padding(.vertical, 6)
        }
        .fixedSize(horizontal: false, vertical: true)
        .frame(maxWidth: .infinity, alignment: .leading)
    }
    private func chip(_ i: Int) -> some View {
        let on = i == selected
        let shape = RoundedRectangle(cornerRadius: 10)
        return Button { onSelect(i) } label: {
            Text(labels[i])
                .font(.aurea(size: 13, weight: on ? .semibold : .regular))
                .foregroundColor(on ? AureaColors.accent : AureaColors.text).lineLimit(1)
                .padding(.horizontal, 13).padding(.vertical, 8)
                .frame(minHeight: 36)
                .background(on ? AureaColors.accentDim : AureaColors.chip, in: shape)
                .overlay { shape.strokeBorder(on ? AureaColors.accent : Color.clear, lineWidth: 1) }
                .contentShape(Rectangle())
        }
        .buttonStyle(AureaPressStyle())
        .accessibilityAddTraits(on ? .isSelected : [])
        .accessibilityIdentifier("\(tag).\(i)")
    }
}

@MainActor struct CutSwitchRow: View {
    let label: String
    let on: Bool
    let tag: String
    var detail: String? = nil
    var enabled: Bool = true
    let onChange: (Bool) -> Void
    var body: some View {
        Button { onChange(!on) } label: {
            HStack(spacing: 12) {
                VStack(alignment: .leading, spacing: 0) {
                    Text(label).font(.aurea(size: 14)).foregroundColor(enabled ? AureaColors.text : AureaColors.disabled)
                    if let detail { Text(detail).font(.aurea(size: 12)).foregroundColor(AureaColors.muted) }
                }
                .multilineTextAlignment(.leading)
                .frame(maxWidth: .infinity, alignment: .leading)
                knob
            }
            .padding(.vertical, 6)
            .frame(minHeight: 48)
            .contentShape(Rectangle())
        }
        .buttonStyle(AureaPressStyle(shrink: 1))
        .disabled(!enabled)
        .accessibilityAddTraits(on ? .isSelected : [])
        .accessibilityIdentifier(tag)
    }
    private var knob: some View {
        let lit = on && enabled
        return Capsule().fill(lit ? AureaColors.accent : AureaColors.chipHigh)
            .frame(width: 44, height: 26)
            .overlay(alignment: .leading) {
                Circle().fill(lit ? AureaColors.onAccent : Color.white)
                    .frame(width: 20, height: 20)
                    .padding(.leading, on ? 21 : 3)
            }
            .animation(.easeOut(duration: 0.18), value: on)
    }
}

/// Uma linha que faz alguma coisa.
@MainActor struct CutActionRow: View {
    let icon: CutIcon
    let label: String
    let tag: String
    var enabled: Bool = true
    var trailing: String? = nil
    let action: () -> Void
    var body: some View {
        Button(action: action) {
            HStack(spacing: 12) {
                CutGlyph(icon: icon, color: enabled ? AureaColors.text : AureaColors.disabled, size: 20)
                Text(label).font(.aurea(size: 14)).foregroundColor(enabled ? AureaColors.text : AureaColors.disabled)
                    .multilineTextAlignment(.leading)
                    .frame(maxWidth: .infinity, alignment: .leading)
                if let trailing { Text(trailing).font(.aurea(size: 13)).foregroundColor(AureaColors.muted).lineLimit(1) }
            }
            .padding(.vertical, 6)
            .frame(minHeight: 48)
            .contentShape(Rectangle())
        }
        .buttonStyle(AureaPressStyle(shrink: 1))
        .disabled(!enabled)
        .accessibilityIdentifier(tag)
    }
}

@MainActor struct CutNote: View {
    private let text: String
    private let danger: Bool
    init(_ text: String, danger: Bool = false) { self.text = text; self.danger = danger }
    var body: some View {
        Text(text).font(.aurea(size: 12.5)).foregroundColor(danger ? AureaColors.danger : AureaColors.muted)
            .lineSpacing(2)
            .fixedSize(horizontal: false, vertical: true)
            .frame(maxWidth: .infinity, alignment: .leading)
            .padding(.vertical, 8)
    }
}

@MainActor struct CutSection: View {
    private let text: String
    init(_ text: String) { self.text = text }
    var body: some View {
        Text(text).font(.aurea(size: 12.5, weight: .semibold)).foregroundColor(AureaColors.subtle)
            .padding(.top, 14).padding(.bottom, 4)
            .accessibilityAddTraits(.isHeader)
    }
}

/// O quadro vazio de uma lista.
@MainActor struct CutEmpty: View {
    private let text: String
    init(_ text: String) { self.text = text }
    var body: some View {
        Text(text).font(.aurea(size: 13.5)).foregroundColor(AureaColors.muted)
            .lineSpacing(3).multilineTextAlignment(.center)
            .fixedSize(horizontal: false, vertical: true)
            .frame(maxWidth: .infinity)
            .padding(24)
    }
}

// --- Cor ---------------------------------------------------------------------

private let cutSwatches: [UInt32] = [
    0xFFFFFFFF, 0xFF000000, 0xFF8E8E93, 0xFFFF3B30, 0xFFFF9500, 0xFFFFCC00, 0xFF34C759, 0xFF00C7BE,
    0xFF32ADE6, 0xFF007AFF, 0xFF5856D6, 0xFFAF52DE, 0xFFFF2D55, 0xFFA2845E, 0xFFFFD6E0, 0xFFCDE7FF,
]
private let cutRainbow: [Color] = (0...6).map { (i: Int) -> Color in Color(hue: Double(i) / 6, saturation: 1, brightness: 1) }

private func cutRGBA(_ argb: UInt32) -> [Float] {
    let r = Float((argb >> 16) & 0xFF) / 255
    let g = Float((argb >> 8) & 0xFF) / 255
    let b = Float(argb & 0xFF) / 255
    return [r, g, b, 1]
}

/// Valores sRGB 0..1 (RGB ou RGBA).
func cutColor(_ v: [Float]) -> Color {
    func c(_ i: Int, _ missing: Double) -> Double { v.count > i ? Double(min(max(v[i], 0), 1)) : missing }
    return Color(.sRGB, red: c(0, 0), green: c(1, 0), blue: c(2, 0), opacity: c(3, 1))
}

/// Cor: amostras prontas e o "+", que abre o seletor completo.
@MainActor struct CutColorRow: View {
    let label: String
    let color: [Float]
    let tag: String
    var allowNone: Bool = false
    let onChange: ([Float]) -> Void
    @State private var picking = false

    init(label: String, color: [Float], tag: String, allowNone: Bool = false, onChange: @escaping ([Float]) -> Void) {
        self.label = label
        self.color = color
        self.tag = tag
        self.allowNone = allowNone
        self.onChange = onChange
    }

    private var rgb: [Float] { (0..<3).map { (i: Int) -> Float in color.count > i ? color[i] : 0 } }
    private var alpha: Float { color.count > 3 ? color[3] : 1 }

    var body: some View {
        let base = rgb
        VStack(alignment: .leading, spacing: 6) {
            Text(label).font(.aurea(size: 12.5)).foregroundColor(AureaColors.muted)
            ScrollView(.horizontal, showsIndicators: false) {
                HStack(spacing: 9) {
                    if allowNone {
                        CutSwatch(color: nil, on: alpha <= 0, label: AureaText.t("ac_none"), tag: "\(tag).none") { onChange(base + [0]) }
                    }
                    custom(base)
                    ForEach(cutSwatches, id: \.self) { argb in swatch(argb, base) }
                }
            }
        }
        .padding(.vertical, 4)
        .background {
            if picking { CutColorDialog(title: label, color: base, onDismiss: { picking = false }, onChange: onChange) }
        }
    }

    private func swatch(_ argb: UInt32, _ base: [Float]) -> some View {
        let rgba = cutRGBA(argb)
        let same = (0..<3).allSatisfy { (i: Int) -> Bool in abs(rgba[i] - base[i]) < 0.004 }
        let name = String(format: "#%06X", argb & 0xFFFFFF)
        let id = "\(tag).\(String(argb, radix: 16))"
        return CutSwatch(color: cutColor(rgba), on: alpha > 0 && same, label: name, tag: id) { onChange(rgba) }
    }

    private func custom(_ base: [Float]) -> some View {
        let luma: Float = base[0] * 0.3 + base[1] * 0.59 + base[2] * 0.11
        return Button { picking = true } label: {
            Circle().fill(AngularGradient(colors: cutRainbow, center: .center))
                .frame(width: 34, height: 34)
                .overlay { Circle().fill(cutColor(color)).frame(width: 20, height: 20) }
                .overlay { CutGlyph(icon: .plus, color: luma > 0.6 ? Color.black : Color.white, size: 13) }
        }
        .buttonStyle(AureaPressStyle())
        .accessibilityLabel(AureaText.t("ac_color_custom"))
        .accessibilityIdentifier("\(tag).custom")
    }
}

@MainActor private struct CutSwatch: View {
    let color: Color?
    let on: Bool
    let label: String
    let tag: String
    let action: () -> Void
    var body: some View {
        Button(action: action) {
            Circle().fill(color ?? AureaColors.chip)
                .overlay { Circle().strokeBorder(AureaColors.hairline, lineWidth: 1) }
                .overlay { if color == nil { CutGlyph(icon: .close, color: AureaColors.muted, size: 14) } }
                .padding(4)
                .overlay { Circle().strokeBorder(on ? AureaColors.accent : Color.clear, lineWidth: 2) }
                .frame(width: 34, height: 34)
                .contentShape(Circle())
        }
        .buttonStyle(AureaPressStyle())
        .accessibilityLabel(label)
        .accessibilityAddTraits(on ? .isSelected : [])
        .accessibilityIdentifier(tag)
    }
}

@MainActor private struct CutColorDialog: View {
    let title: String
    let onDismiss: () -> Void
    let onChange: ([Float]) -> Void
    @State private var h: CGFloat
    @State private var s: CGFloat
    @State private var v: CGFloat
    @State private var hex: String

    init(title: String, color: [Float], onDismiss: @escaping () -> Void, onChange: @escaping ([Float]) -> Void) {
        self.title = title
        self.onDismiss = onDismiss
        self.onChange = onChange
        let start = Self.hsv(color)
        _h = State(initialValue: start.0)
        _s = State(initialValue: start.1)
        _v = State(initialValue: start.2)
        _hex = State(initialValue: Self.hexOf(color))
    }

    private static func hsv(_ c: [Float]) -> (CGFloat, CGFloat, CGFloat) {
        var h: CGFloat = 0, s: CGFloat = 0, v: CGFloat = 0, a: CGFloat = 0
        UIColor(red: CGFloat(c[0]), green: CGFloat(c[1]), blue: CGFloat(c[2]), alpha: 1).getHue(&h, saturation: &s, brightness: &v, alpha: &a)
        return (h, min(max(s, 0), 1), min(max(v, 0), 1))
    }

    private static func hexOf(_ c: [Float]) -> String {
        let n: [Int] = c.prefix(3).map { (x: Float) -> Int in Int((min(max(x, 0), 1) * 255).rounded()) }
        return String(format: "%02X%02X%02X", n[0], n[1], n[2])
    }

    private static func rgba(_ h: CGFloat, _ s: CGFloat, _ v: CGFloat) -> [Float] {
        var r: CGFloat = 0, g: CGFloat = 0, b: CGFloat = 0, a: CGFloat = 0
        UIColor(hue: h, saturation: s, brightness: v, alpha: 1).getRed(&r, green: &g, blue: &b, alpha: &a)
        return [Float(r), Float(g), Float(b), 1]
    }

    private var now: [Float] { Self.rgba(h, s, v) }

    var body: some View {
        CutDialog(title: title, onDismiss: onDismiss, onConfirm: { onChange(now); onDismiss() }) {
            field
            hueBar
            HStack(spacing: 10) {
                RoundedRectangle(cornerRadius: 10).fill(cutColor(now)).frame(width: 44, height: 44)
                Text("#").font(.aurea(size: 16)).foregroundColor(AureaColors.muted)
                TextField("", text: $hex)
                    .font(.aurea(size: 17, weight: .semibold)).foregroundColor(AureaColors.text)
                    .tint(AureaColors.accent)
                    .textInputAutocapitalization(.characters).autocorrectionDisabled()
                    .keyboardType(.asciiCapable).submitLabel(.done)
                    .padding(12)
                    .background(AureaColors.chip, in: RoundedRectangle(cornerRadius: 10))
                    .onChange(of: hex) { next in typed(next) }
                    .accessibilityIdentifier("cut.color.hex")
            }
        }
    }

    private func typed(_ next: String) {
        let clean = String(next.uppercased().filter { "0123456789ABCDEF".contains($0) }.prefix(6))
        if clean != next { hex = clean; return }
        guard clean.count == 6, clean != Self.hexOf(now), let n = UInt32(clean, radix: 16) else { return }
        let c = Self.hsv(cutRGBA(n))
        h = c.0; s = c.1; v = c.2
    }

    private var field: some View {
        GeometryReader { geometry in
            let size = geometry.size
            ZStack {
                LinearGradient(colors: [Color.white, Color(hue: Double(h), saturation: 1, brightness: 1)], startPoint: .leading, endPoint: .trailing)
                LinearGradient(colors: [Color.black.opacity(0), Color.black], startPoint: .top, endPoint: .bottom)
                Circle().stroke(Color.white, lineWidth: 2.5).frame(width: 18, height: 18)
                    .position(x: s * size.width, y: (1 - v) * size.height)
            }
            .contentShape(Rectangle())
            .gesture(DragGesture(minimumDistance: 0).onChanged { g in
                let x: CGFloat = min(max(g.location.x / max(1, size.width), 0), 1)
                let y: CGFloat = 1 - min(max(g.location.y / max(1, size.height), 0), 1)
                s = x; v = y
                hex = Self.hexOf(Self.rgba(h, x, y))
            })
        }
        .frame(height: 170)
        .clipShape(RoundedRectangle(cornerRadius: 12))
        .keepLtr()
        .accessibilityHidden(true)
    }

    private var hueBar: some View {
        GeometryReader { geometry in
            let width: CGFloat = geometry.size.width
            ZStack {
                LinearGradient(colors: cutRainbow, startPoint: .leading, endPoint: .trailing)
                Circle().stroke(Color.white, lineWidth: 3).frame(width: 22, height: 22)
                    .position(x: min(max(h * width, 12), max(12, width - 12)), y: 14)
            }
            .contentShape(Rectangle())
            .gesture(DragGesture(minimumDistance: 0).onChanged { g in
                let x: CGFloat = min(max(g.location.x / max(1, width), 0), 1)
                h = x
                hex = Self.hexOf(Self.rgba(x, s, v))
            })
        }
        .frame(height: 28)
        .clipShape(Capsule())
        .keepLtr()
        .accessibilityHidden(true)
    }
}

/// Um cartão de catálogo: miniatura e o nome embaixo.
@MainActor struct CutTile<Picture: View>: View {
    private let label: String
    private let on: Bool
    private let tag: String
    private let badge: String?
    private let action: () -> Void
    private let picture: Picture

    init(label: String, on: Bool, tag: String, badge: String? = nil, action: @escaping () -> Void, @ViewBuilder picture: () -> Picture) {
        self.label = label
        self.on = on
        self.tag = tag
        self.badge = badge
        self.action = action
        self.picture = picture()
    }

    var body: some View {
        Button(action: action) {
            VStack(spacing: 4) {
                card
                Text(label).font(.aurea(size: 11)).foregroundColor(on ? AureaColors.accent : AureaColors.muted)
                    .lineLimit(2).truncationMode(.tail).multilineTextAlignment(.center)
                    .frame(maxWidth: .infinity)
                    .padding(.bottom, 6)
            }
            .contentShape(Rectangle())
        }
        .buttonStyle(AureaPressStyle())
        .accessibilityLabel(label)
        .accessibilityAddTraits(on ? .isSelected : [])
        .accessibilityIdentifier(tag)
    }

    private var card: some View {
        let shape = RoundedRectangle(cornerRadius: 10)
        return ZStack { picture }
            .frame(maxWidth: .infinity).frame(height: 66)
            .background(AureaColors.chip)
            .clipShape(shape)
            .overlay { shape.strokeBorder(on ? AureaColors.accent : Color.clear, lineWidth: 2) }
            .overlay(alignment: .topTrailing) {
                if let badge {
                    Text(badge).font(.aurea(size: 9, weight: .semibold)).foregroundColor(AureaColors.onAccent)
                        .padding(.horizontal, 5).padding(.vertical, 2)
                        .background(AureaColors.accent, in: Capsule())
                        .padding(4)
                }
            }
    }
}

@MainActor struct CutSearch: View {
    @Binding var text: String
    let hint: String
    let tag: String
    var body: some View {
        HStack(spacing: 0) {
            CutGlyph(icon: .search, color: AureaColors.muted, size: 17)
            ZStack(alignment: .leading) {
                if text.isEmpty {
                    Text(hint).font(.aurea(size: 13.5)).foregroundColor(AureaColors.subtle).lineLimit(1).accessibilityHidden(true)
                }
                TextField("", text: $text)
                    .font(.aurea(size: 14)).foregroundColor(AureaColors.text)
                    .tint(AureaColors.accent)
                    .autocorrectionDisabled().submitLabel(.search)
                    .accessibilityLabel(hint)
                    .accessibilityIdentifier(tag)
            }
            .padding(.horizontal, 8)
            if !text.isEmpty {
                CutIconButton(icon: .close, label: AureaText.t("ac_clear"), tag: "\(tag).clear", size: 36, glyph: 15) { text = "" }
            }
        }
        .padding(.horizontal, 10)
        .frame(minHeight: 40)
        .background(AureaColors.chip, in: RoundedRectangle(cornerRadius: 10))
        .padding(.horizontal, 14).padding(.vertical, 4)
    }
}
