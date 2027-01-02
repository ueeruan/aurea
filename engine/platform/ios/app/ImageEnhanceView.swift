import SwiftUI
import UIKit

/// AureaEnchance Image 1.0 (par de `ImageEnhance.kt` no Android): a foto da camada
/// restaurada e ampliada pelo motor (`Engine::image_enhance_*`) em segundo plano. Abre já
/// trabalhando em 2x; a pessoa compara, regula a intensidade e aplica num único Desfazer.
struct ImageEnhancePresentation: ViewModifier {
    @ObservedObject var model: AureaModel

    func body(content: Content) -> some View {
        content.background(Color.clear.fullScreenCover(item: $model.imageEnhanceTarget) { target in
            ImageEnhanceScreen(model: model, layer: target.id)
        })
    }
}

@MainActor final class ImageEnhanceState: ObservableObject {
    enum Step { case working, ready, stopped, applying }
    /// Números do motor: estado (parado, trabalhando, pronto, falhou, cancelado) e `Errc::OutOfMemory`.
    nonisolated private static let running = 1, finished = 2, cancelled = 4, outOfMemory = 8
    nonisolated private static let previewSide: UInt32 = 2560

    @Published private(set) var step: Step = .stopped
    @Published private(set) var scale = 2
    @Published private(set) var progress: Double = 0
    @Published var amount: Float = 100
    @Published private(set) var before: UIImage?
    @Published private(set) var after: UIImage?
    /// "1200 × 800 → 2400 × 1600"; vazio até o motor saber.
    @Published private(set) var sizes = ""
    /// Chave do texto do erro.
    @Published private(set) var issue: String?
    private let engine: AureaEngine
    private let layer: Int64
    private var job: Task<Void, Never>?
    private var opened = false

    init(engine: AureaEngine, layer: Int64) {
        self.engine = engine
        self.layer = layer
    }

    func open() {
        guard !opened else { return }
        opened = true
        run(2)
    }

    func changeScale(_ value: Int) {
        guard step != .applying, value != scale || step == .stopped else { return }
        run(value)
    }

    func retry() { if step == .stopped { run(scale) } }

    func cancel() { if step == .working { engine.imageEnhanceCancel() } }

    func close() {
        job?.cancel()
        job = nil
        engine.imageEnhanceDiscard()
        before = nil
        after = nil
    }

    private func run(_ value: Int) {
        job?.cancel()
        scale = value
        step = .working
        progress = 0
        after = nil
        sizes = ""
        issue = nil
        let engine = self.engine
        let layer = self.layer
        job = Task { @MainActor [weak self] in
            // Um por vez no motor: o anterior termina o bloco em que está e sai.
            engine.imageEnhanceCancel()
            while Self.status(engine)[0] == Self.running {
                try? await Task.sleep(nanoseconds: 40_000_000)
                if Task.isCancelled { return }
            }
            let code = await Task.detached(priority: .userInitiated) { Int(engine.imageEnhanceStart(layer: layer, scale: UInt32(value))) }.value
            if Task.isCancelled { return }
            if code != 0 { self?.stop(code); return }
            while !Task.isCancelled {
                guard let self else { return }
                let s = Self.status(engine)
                self.progress = min(1, max(0, Double(s[2]) / 1000))
                if self.before == nil && s[5] > 0 { self.before = await Self.preview(engine, enhanced: false) }
                if s[0] == Self.running {
                    try? await Task.sleep(nanoseconds: 120_000_000)
                    continue
                }
                if s[0] == Self.cancelled { self.step = .stopped; return }
                if s[0] != Self.finished { self.stop(s[1]); return }
                // As duas do tamanho do resultado: deslizam uma sobre a outra sem salto.
                let a = await Self.preview(engine, enhanced: false)
                let b = await Self.preview(engine, enhanced: true)
                if Task.isCancelled { return }
                guard let a, let b else {
                    engine.imageEnhanceDiscard()
                    self.stop(Self.outOfMemory)
                    return
                }
                self.before = a
                self.after = b
                self.sizes = "\(s[5]) × \(s[6]) → \(s[7]) × \(s[8])"
                self.step = .ready
                return
            }
        }
    }

    private func stop(_ code: Int) {
        issue = code == Self.outOfMemory ? "image_enhance_error_memory" : "image_enhance_error"
        step = .stopped
    }

    func apply(valid: Bool, onDone: @escaping () -> Void) {
        guard step == .ready else { return }
        guard valid else { issue = "image_enhance_error_apply"; return }
        step = .applying
        issue = nil
        let engine = self.engine
        let mix = amount / 100
        Task { @MainActor in
            let code = await Task.detached(priority: .userInitiated) { engine.imageEnhanceApply(mix) }.value
            step = .ready
            if code == 0 { onDone() } else { issue = "image_enhance_error_apply" }
        }
    }

    /// Sempre 11 números (os mesmos do Android).
    nonisolated private static func status(_ engine: AureaEngine) -> [Int] {
        let v = engine.imageEnhanceStatus().map { $0.intValue }
        return v.count >= 11 ? v : [Int](repeating: 0, count: 11)
    }

    nonisolated private static func preview(_ engine: AureaEngine, enhanced: Bool) async -> UIImage? {
        await Task.detached(priority: .userInitiated) { () -> UIImage? in
            let result = engine.imageEnhancePreview(enhanced, maxSide: previewSide)
            let w = (result["width"] as? NSNumber)?.intValue ?? 0, h = (result["height"] as? NSNumber)?.intValue ?? 0
            guard let rgba = result["rgba"] as? Data, w > 0, h > 0, rgba.count >= w * h * 4,
                  let provider = CGDataProvider(data: rgba as CFData),
                  let image = CGImage(width: w, height: h, bitsPerComponent: 8, bitsPerPixel: 32, bytesPerRow: w * 4,
                                      space: CGColorSpace(name: CGColorSpace.sRGB) ?? CGColorSpaceCreateDeviceRGB(),
                                      bitmapInfo: CGBitmapInfo(rawValue: CGImageAlphaInfo.last.rawValue),
                                      provider: provider, decode: nil, shouldInterpolate: true, intent: .defaultIntent) else { return nil }
            return UIImage(cgImage: image)
        }.value
    }
}

private struct ImageEnhanceScreen: View {
    @ObservedObject var model: AureaModel
    let layer: Int64
    @StateObject private var state: ImageEnhanceState

    init(model: AureaModel, layer: Int64) {
        self.model = model
        self.layer = layer
        _state = StateObject(wrappedValue: ImageEnhanceState(engine: model.engine, layer: layer))
    }

    private var busy: Bool { state.step == .applying }

    var body: some View {
        VStack(spacing: 0) {
            bar
            ImageEnhanceComparison(state: state)
            VStack(spacing: 0) {
                progressRow
                AmChoiceRow(label: AureaText.t("image_enhance_scale"), options: ["2x", "4x"], selected: state.scale == 4 ? 1 : 0,
                            tag: "imageEnhance.scale", enabled: !busy) { state.changeScale($0 == 1 ? 4 : 2) }
                amountRow
            }
            .frame(maxWidth: 560)
            .padding(.vertical, 6)
        }
        .environment(\.aureaMin, true)
        .background(AureaColors.editorPanel.ignoresSafeArea())
        .foregroundStyle(AureaColors.text)
        .onAppear { state.open() }
        .onDisappear { state.close() }
        .accessibilityIdentifier("imageEnhance.screen")
    }

    private var bar: some View {
        HStack(spacing: 0) {
            Button { model.imageEnhanceTarget = nil } label: {
                AureaSymbol(systemName: "xmark").frame(width: 48, height: 48).contentShape(Rectangle())
            }
            .buttonStyle(AureaPressStyle())
            .disabled(busy)
            .accessibilityLabel(AureaText.t("common_close"))
            .accessibilityIdentifier("imageEnhance.close")
            Text(AureaText.t("image_enhance_title")).font(.aurea(size: 16, weight: .semibold)).lineLimit(1)
                .frame(maxWidth: .infinity, alignment: .leading)
                .accessibilityAddTraits(.isHeader)
            if busy {
                ProgressView().tint(AureaColors.accent).padding(.trailing, 16)
            } else if state.step == .ready {
                word("image_enhance_apply", "imageEnhance.apply", AureaColors.accent) {
                    let valid = model.layers.contains { $0.id == layer && $0.kind == 2 && !$0.locked }
                    state.apply(valid: valid) {
                        model.imageEnhanceTarget = nil
                        model.imageEnhanceApplied()
                    }
                }
            }
        }
        .frame(height: 48)
    }

    /// Uma linha só: o andamento com Cancelar, o tamanho de saída, ou o motivo de ter parado.
    @ViewBuilder private var progressRow: some View {
        HStack(spacing: 10) {
            switch state.step {
            case .working:
                ProgressView(value: state.progress).tint(AureaColors.accent)
                    .accessibilityLabel(AureaText.t("image_enhance_working"))
                    .accessibilityIdentifier("imageEnhance.progress")
                Text("\(Int((state.progress * 100).rounded()))%").font(.aurea(size: 13, weight: .semibold).monospacedDigit())
                    .accessibilityHidden(true)
                word("common_cancel", "imageEnhance.cancel", AureaColors.text) { state.cancel() }
            case .stopped:
                note(AureaText.t(state.issue ?? "image_enhance_cancelled"), warning: state.issue != nil)
                word("image_enhance_start", "imageEnhance.start", AureaColors.accent) { state.retry() }
            case .ready, .applying:
                note(state.issue.map { AureaText.t($0) } ?? state.sizes, warning: state.issue != nil)
                    .padding(.trailing, 14)
                    .accessibilityIdentifier("imageEnhance.size")
            }
        }
        .padding(.leading, 14)
        .frame(minHeight: 44)
    }

    private func note(_ text: String, warning: Bool) -> some View {
        Text(text).font(.aurea(size: 13)).foregroundStyle(warning ? AureaColors.warning : AureaColors.muted)
            .fixedSize(horizontal: false, vertical: true)
            .frame(maxWidth: .infinity, alignment: .leading)
    }

    private func word(_ key: String, _ id: String, _ color: Color, action: @escaping () -> Void) -> some View {
        Button(action: action) {
            Text(AureaText.t(key)).font(.aurea(size: 15, weight: .semibold)).foregroundStyle(color).lineLimit(1)
                .padding(.horizontal, 16).frame(minHeight: 48).contentShape(Rectangle())
        }
        .buttonStyle(AureaPressStyle())
        .accessibilityIdentifier(id)
    }

    private var amountRow: some View {
        let label = AureaText.t("image_enhance_amount")
        let text = "\(Int(state.amount.rounded()))%"
        let ready = state.step == .ready
        return MinParam(label: label, value: text, enabled: ready) {
            MinRuler(label: label, value: state.amount, unitsPerPoint: 0.35, range: 0...100, decimals: 0, text: text,
                     enabled: ready, identifier: "imageEnhance.amount",
                     onBegin: {}, onValue: { state.amount = $0 }, onEnd: {})
        }
    }
}

/// Antes à esquerda do traço, depois à direita. Um dedo move o traço; com zoom, um dedo longe
/// dele move a foto. Dois dedos ampliam. Toque duplo alterna entre a foto inteira e 4 vezes.
private struct ImageEnhanceComparison: View {
    @ObservedObject var state: ImageEnhanceState
    @State private var split: CGFloat = 0.5
    @State private var zoom: CGFloat = 1
    @State private var pan: CGSize = .zero
    @State private var zoomStart: CGFloat?
    @State private var panStart: CGSize?
    /// O que este arrasto move: o traço (true) ou a foto (false).
    @State private var movesDivider: Bool?

    var body: some View {
        GeometryReader { geo in
            let size = geo.size
            ZStack {
                Color.black
                if let before = state.before {
                    picture(before)
                    if let after = state.after {
                        picture(after)
                            .opacity(Double(state.amount / 100))
                            .mask(alignment: .trailing) { Rectangle().frame(width: max(0, size.width * (1 - split))) }
                        Rectangle().fill(Color.white).frame(width: 2).position(x: size.width * split, y: size.height / 2)
                        sides
                    }
                } else if state.step == .working {
                    ProgressView().tint(AureaColors.accent)
                }
            }
            .frame(width: size.width, height: size.height)
            .clipped()
            .contentShape(Rectangle())
            .onTapGesture(count: 2, coordinateSpace: .local) { at in toggleZoom(at, size) }
            .gesture(drag(size))
            .simultaneousGesture(pinch(size))
        }
        // Antes e depois têm lado fixo: a tela não espelha em árabe.
        .environment(\.layoutDirection, .leftToRight)
        .accessibilityElement(children: .ignore)
        .accessibilityLabel(AureaText.t("image_enhance_compare"))
        .accessibilityValue(state.after == nil ? "" : "\(Int((split * 100).rounded()))%")
        .accessibilityAdjustableAction { direction in
            guard state.after != nil else { return }
            split = min(1, max(0, split + (direction == .increment ? 0.1 : -0.1)))
        }
        .accessibilityIdentifier("imageEnhance.compare")
    }

    private func picture(_ image: UIImage) -> some View {
        Image(uiImage: image).resizable().interpolation(.medium).scaledToFit()
            .frame(maxWidth: .infinity, maxHeight: .infinity)
            .scaleEffect(zoom).offset(pan)
    }

    private var sides: some View {
        VStack {
            HStack {
                side("fx_browser_before")
                Spacer()
                side("fx_browser_after")
            }
            Spacer()
        }
        .padding(10)
    }

    private func side(_ key: String) -> some View {
        Text(AureaText.t(key)).font(.aurea(size: 12, weight: .semibold)).foregroundStyle(.white)
            .padding(.horizontal, 6).padding(.vertical, 2).background(Color.black.opacity(0.5))
    }

    private func hold(_ next: CGSize, _ z: CGFloat, _ size: CGSize) -> CGSize {
        let x = size.width * (z - 1) / 2, y = size.height * (z - 1) / 2
        return CGSize(width: min(x, max(-x, next.width)), height: min(y, max(-y, next.height)))
    }

    private func drag(_ size: CGSize) -> some Gesture {
        DragGesture(minimumDistance: 2)
            .onChanged { value in
                guard zoomStart == nil else { return }
                if movesDivider == nil {
                    movesDivider = state.after != nil && (zoom <= 1.01 || abs(value.startLocation.x - split * size.width) < 28)
                    panStart = pan
                }
                if movesDivider == true {
                    split = min(1, max(0, value.location.x / max(1, size.width)))
                } else if zoom > 1, let start = panStart {
                    pan = hold(CGSize(width: start.width + value.translation.width, height: start.height + value.translation.height), zoom, size)
                }
            }
            .onEnded { _ in movesDivider = nil; panStart = nil }
    }

    private func pinch(_ size: CGSize) -> some Gesture {
        MagnificationGesture()
            .onChanged { value in
                let start = zoomStart ?? zoom
                if zoomStart == nil { zoomStart = zoom }
                let next = min(12, max(1, start * value))
                pan = hold(CGSize(width: pan.width * next / max(zoom, 0.01), height: pan.height * next / max(zoom, 0.01)), next, size)
                zoom = next
            }
            .onEnded { _ in zoomStart = nil }
    }

    private func toggleZoom(_ at: CGPoint, _ size: CGSize) {
        if zoom > 1.01 {
            zoom = 1
            pan = .zero
        } else {
            zoom = 4
            pan = hold(CGSize(width: (size.width / 2 - at.x) * 3, height: (size.height / 2 - at.y) * 3), 4, size)
        }
    }
}
