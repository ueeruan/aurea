import UIKit
import UIKit.UIGestureRecognizerSubclass

// =============================================================================
// 1.1.1 (pedido do dono, 29/11/2026): MOSTRAR TOQUES. Uma bolinha aparece onde
// o dedo encosta (cada dedo a sua), acompanha o arrasto e some suave ao soltar
// — para gravar a tela e fazer tutoriais. Liga e desliga em Ajustes › Geral
// (HomeView, `settings.showTouches`); vem desligado. Um reconhecedor que só
// OBSERVA (não cancela, não atrasa, nunca reconhece) fica em cada janela e as
// bolinhas são desenhadas numa vista por cima, sem toque. Gêmeo Android:
// ui/TouchIndicator.kt (MainActivity.dispatchTouchEvent).
// =============================================================================
@MainActor final class TouchIndicator: NSObject, UIGestureRecognizerDelegate {
    static let shared = TouchIndicator()
    static let key = "settings.showTouches"

    private var started = false
    private var observers: [ObjectIdentifier: TouchObserver] = [:]

    var enabled: Bool { UserDefaults.standard.bool(forKey: Self.key) }

    func setEnabled(_ on: Bool) {
        UserDefaults.standard.set(on, forKey: Self.key)
        refresh()
    }

    /// Chamado quando o app abre: liga nas janelas que existem e nas que aparecerem depois.
    func start() {
        if !started {
            started = true
            NotificationCenter.default.addObserver(forName: UIWindow.didBecomeVisibleNotification, object: nil,
                                                   queue: .main) { _ in Task { @MainActor in TouchIndicator.shared.refresh() } }
        }
        refresh()
    }

    func refresh() {
        let windows = UIApplication.shared.connectedScenes.compactMap { $0 as? UIWindowScene }.flatMap(\.windows)
        let live = Set(windows.map(ObjectIdentifier.init))
        for (id, observer) in observers where !live.contains(id) || !enabled {
            observer.detach()
            observers[id] = nil
        }
        guard enabled else { return }
        for window in windows where observers[ObjectIdentifier(window)] == nil {
            let observer = TouchObserver(window: window)
            observer.delegate = self
            observers[ObjectIdentifier(window)] = observer
        }
    }

    // Nunca disputa com os gestos do app.
    func gestureRecognizer(_ g: UIGestureRecognizer,
                            shouldRecognizeSimultaneouslyWith other: UIGestureRecognizer) -> Bool { true }
    func gestureRecognizer(_ g: UIGestureRecognizer, shouldBeRequiredToFailBy other: UIGestureRecognizer) -> Bool { false }
    func gestureRecognizer(_ g: UIGestureRecognizer, shouldRequireFailureOf other: UIGestureRecognizer) -> Bool { false }
}

/// Observa os toques de uma janela e desenha as bolinhas por cima dela.
private final class TouchObserver: UIGestureRecognizer {
    private weak var window: UIWindow?
    private let overlay = UIView()
    private var dots: [ObjectIdentifier: CALayer] = [:]
    private static let radius: CGFloat = 22

    init(window: UIWindow) {
        self.window = window
        super.init(target: nil, action: nil)
        cancelsTouchesInView = false
        delaysTouchesBegan = false
        delaysTouchesEnded = false
        overlay.isUserInteractionEnabled = false
        overlay.backgroundColor = .clear
        overlay.frame = window.bounds
        overlay.autoresizingMask = [.flexibleWidth, .flexibleHeight]
        overlay.accessibilityElementsHidden = true
        window.addSubview(overlay)
        window.addGestureRecognizer(self)
    }

    func detach() {
        window?.removeGestureRecognizer(self)
        overlay.removeFromSuperview()
        dots.removeAll()
    }

    override func touchesBegan(_ touches: Set<UITouch>, with event: UIEvent) {
        guard let window else { return }
        window.bringSubviewToFront(overlay)
        for touch in touches {
            let dot = CALayer()
            let r = Self.radius
            dot.bounds = CGRect(x: 0, y: 0, width: r * 2, height: r * 2)
            dot.cornerRadius = r
            dot.backgroundColor = UIColor.white.withAlphaComponent(0.30).cgColor
            dot.borderColor = UIColor.white.withAlphaComponent(0.90).cgColor
            dot.borderWidth = 2
            dot.shadowColor = UIColor.black.cgColor
            dot.shadowOpacity = 0.35
            dot.shadowRadius = 1.5
            dot.shadowOffset = .zero
            CATransaction.begin(); CATransaction.setDisableActions(true)
            dot.position = touch.location(in: overlay)
            overlay.layer.addSublayer(dot)
            CATransaction.commit()
            dots[ObjectIdentifier(touch)] = dot
        }
    }

    override func touchesMoved(_ touches: Set<UITouch>, with event: UIEvent) {
        CATransaction.begin(); CATransaction.setDisableActions(true)
        for touch in touches { dots[ObjectIdentifier(touch)]?.position = touch.location(in: overlay) }
        CATransaction.commit()
    }

    override func touchesEnded(_ touches: Set<UITouch>, with event: UIEvent) { lift(touches) }
    override func touchesCancelled(_ touches: Set<UITouch>, with event: UIEvent) { lift(touches) }

    private func lift(_ touches: Set<UITouch>) {
        for touch in touches {
            guard let dot = dots.removeValue(forKey: ObjectIdentifier(touch)) else { continue }
            CATransaction.begin()
            CATransaction.setAnimationDuration(0.28)
            CATransaction.setCompletionBlock { dot.removeFromSuperlayer() }
            dot.opacity = 0
            dot.transform = CATransform3DMakeScale(1.35, 1.35, 1)
            CATransaction.commit()
        }
        // Sem dedo na tela: volta ao começo (nunca reconhece, nunca bloqueia ninguém).
        if dots.isEmpty { state = .failed }
    }

    override func reset() {
        super.reset()
        for dot in dots.values { dot.removeFromSuperlayer() }
        dots.removeAll()
    }
}
