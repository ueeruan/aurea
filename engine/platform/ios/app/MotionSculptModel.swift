import Foundation
import SwiftUI

// =============================================================================
// 1.1.1 MOTION SCULPT: a camada escolhida segue o dedo durante um trecho e o
// gesto vira poucos keys de posição com curva (Engine::motion_sculpt). Cada
// ajuste desfaz a aplicação anterior e aplica de novo: no fim fica um passo de
// desfazer por gravação. Gêmeo: EditorStore.SculptState (Android).
// =============================================================================
@MainActor final class SculptState: ObservableObject {
    /// choose = a camada já tem um Motion Sculpt guardado: editar o mesmo ou gravar um novo.
    enum Phase { case choose, setup, ready, recording, review }
    let layer: Int64
    let fps: Double
    let camera: Bool
    @Published var phase: Phase = .setup
    @Published var startFrame: Int64
    @Published var seconds: Double = 1.5
    /// Duração pelo gesto: grava enquanto o dedo arrasta (até 60 s) e a animação dura o mesmo.
    @Published var free = true
    /// Segundos gravados até agora (o painel mostra enquanto grava).
    @Published var elapsed: Double = 0
    @Published var smoothing: Double = 0.5
    @Published var intensity: Double = 1
    /// 0 como gravei, 1 constante, 2 suave (acelera e freia).
    @Published var speed: Int = 0
    @Published var detail: Double = 0.5
    @Published var follow = false
    @Published var orbitTravel: Double = 0.5
    @Published var progress: Double = 0
    /// Rastro do dedo (composição) enquanto grava.
    @Published var trail: [SIMD2<Float>] = []
    /// Deslocamento do dedo desde o toque (composição): o contorno da camada acompanha.
    @Published var drag = SIMD2<Float>(0, 0)
    /// O caminho e os keys aplicados (composição) para o desenho da revisão.
    @Published var path: [SIMD2<Float>] = []
    @Published var keys: [SIMD2<Float>] = []
    /// Trecho a regravar (segundos desde o começo).
    @Published var partFrom: Double = 0
    @Published var partTo: Double = 1.5
    var recStart: Int64 = 0
    var recFrames: Int64 = 0
    var reviewFrames: Int64 = 0
    var recBlend = false
    var samples: [Double] = []
    var orbitalSamples = false
    var applied = 0
    /// A gravação guardada na camada (Engine::motion_sculpt_take): [partes, 12 opções, amostras…].
    var savedTake: [Double]?
    /// Editando a gravação guardada: os ajustes valem para ela (sem gravar de novo).
    @Published var saved = false
    /// Ao reaplicar a gravação inteira, os trechos regravados por cima voltam.
    var keepParts = false
    /// Há uma gravação para ajustar (desta sessão ou a guardada na camada).
    var hasTake: Bool { applied > 0 || saved }
    var t0: TimeInterval = 0
    var origin = SIMD2<Float>(0, 0)
    var buffer: [Double] = []
    var last = SIMD2<Double>(0, 0)
    /// Reaplicar depois que a régua solta (o arrasto da régua abre um passo de desfazer).
    var adjustTask: Task<Void, Never>?
    static let maxSeconds = 60.0
    /// Engine::kMotionSculptOptions.
    static let optionCount = 13

    init(layer: Int64, startFrame: Int64, fps: Double, camera: Bool) {
        self.layer = layer
        self.startFrame = startFrame
        self.fps = fps > 0 ? fps : 30
        self.camera = camera
    }
    func frames(for s: Double) -> Int64 { max(1, Int64((s * fps).rounded())) }
    var endFrame: Int64 { startFrame + frames(for: seconds) }
    var previewEndFrame: Int64 { camera ? recStart + reviewFrames : endFrame }
}

extension AureaModel {
    /// Abre o Motion Sculpt na camada (o trecho começa no cabeçote). Falso = camada travada ou sem posição.
    @discardableResult
    func sculptOpen(_ layer: Int64) -> Bool {
        guard let d = queryDetail(layer) else { return false }
        let camera = (d["kind"] as? NSNumber)?.uint32Value == UInt32(TimelineLayerType.camera.kind)
        guard !camera || (sceneEditor && groupInnerSelection == nil) else { return false }
        let locked = (d["locked"] as? NSNumber)?.boolValue ?? false
        if locked || StageGeom.floats(d["position"]).count < 2 {
            toast = AureaText.t("sculpt_locked")
            return false
        }
        if status.playing != 0 { pause() }
        if camera && sceneCameraView { toggleSceneCameraView() }
        let s = SculptState(layer: layer, startFrame: status.playhead, fps: compositionFps, camera: camera)
        s.partTo = s.seconds
        // Já tem um Motion Sculpt: o painel pergunta se edita o mesmo ou grava um novo.
        let take = engine.motionSculptTake(layer).map(\.doubleValue)
        if take.count >= 1 + SculptState.optionCount + 6 {
            s.savedTake = take
            s.phase = .choose
        }
        sculpt = s
        return true
    }

    /// Editar o Motion Sculpt guardado: o mesmo gesto e os mesmos ajustes, direto no Ajustar.
    func sculptEdit() {
        guard let s = sculpt, s.phase == .choose, let take = s.savedTake else { return }
        let o = 1
        s.startFrame = Int64(take[o].rounded())
        s.recStart = s.startFrame
        s.recFrames = max(1, Int64(take[o + 1].rounded()))
        s.recBlend = false
        s.smoothing = min(1, max(0, take[o + 2]))
        s.intensity = min(1, max(0, take[o + 3]))
        s.speed = min(2, max(0, Int(take[o + 4].rounded())))
        s.detail = min(1, max(0, take[o + 5]))
        if s.camera {
            s.orbitTravel = min(1, max(0, take[o + 6]))
        } else {
            s.follow = take[o + 6] >= 0.5
        }
        s.free = take[o + 9] >= 0.5
        s.seconds = take[o + 11] >= 0.2 ? take[o + 11] : min(SculptState.maxSeconds, max(0.2, Double(s.recFrames) / s.fps))
        s.orbitalSamples = s.camera && take[o + 12] >= 0.5
        s.samples = Array(take[(1 + SculptState.optionCount)...])
        s.keepParts = take[0] >= 0.5
        s.saved = true
        // Só desenha o caminho guardado: nada muda até mexer num ajuste.
        _ = sculptRun(s, apply: false)
        s.partFrom = 0
        s.partTo = s.seconds
        seek(toFrame: s.startFrame)
        s.phase = .review
        sculptRevision &+= 1
    }

    /// Gravar um Motion Sculpt novo (começa no cabeçote, como sempre).
    func sculptNew() {
        guard let s = sculpt, s.phase == .choose else { return }
        s.savedTake = nil
        s.phase = .setup
        sculptRevision &+= 1
    }

    func sculptSetSeconds(_ seconds: Double) {
        guard let s = sculpt, s.phase != .ready, s.phase != .recording else { return }
        s.free = false
        s.seconds = min(60, max(0.2, seconds))
        s.partFrom = 0
        s.partTo = s.seconds
    }

    /// Duração pelo gesto (ligado) ou o valor da régua.
    func sculptSetFree(_ on: Bool) {
        guard let s = sculpt, s.phase != .ready, s.phase != .recording else { return }
        s.free = on
    }

    /// Pronto para gravar: `part` = só o trecho [partFrom, partTo] (emenda no que vem depois).
    func sculptArm(part: Bool) {
        guard let s = sculpt else { return }
        if status.playing != 0 { pause() }
        if part && s.hasTake {
            s.recStart = s.startFrame + Int64((s.partFrom * s.fps).rounded())
            s.recFrames = s.frames(for: s.partTo - s.partFrom)
            s.recBlend = true
        } else {
            s.recStart = s.startFrame
            // Pelo gesto: até 60 s; o motor corta onde o dedo saiu.
            s.recFrames = s.frames(for: s.free ? SculptState.maxSeconds : s.seconds)
            s.recBlend = false
            // Uma gravação inteira nova: os trechos de antes não voltam.
            s.keepParts = false
        }
        s.elapsed = 0
        s.trail = []
        s.progress = 0
        s.drag = .zero
        seek(toFrame: s.recStart)
        s.phase = .ready
        sculptRevision &+= 1
    }

    /// O dedo começou a arrastar no palco (`comp` na composição): o tempo corre de verdade.
    @discardableResult
    func sculptBegin(_ comp: SIMD2<Float>, timestamp: TimeInterval? = nil) -> Bool {
        guard let s = sculpt, s.phase == .ready, let point = sculptSample(s, comp) else { return false }
        s.buffer = []
        s.t0 = s.camera ? (timestamp ?? CACurrentMediaTime()) : CACurrentMediaTime()
        s.origin = comp
        s.phase = .recording
        recordSculptSample(s, point: point, comp: comp, elapsed: 0)
        play()
        return true
    }

    /// Uma amostra do dedo; acaba sozinho quando o trecho termina.
    func sculptMove(_ comp: SIMD2<Float>, timestamp: TimeInterval? = nil) {
        guard let s = sculpt, s.phase == .recording else { return }
        let t = sculptElapsed(s, timestamp: timestamp)
        if let point = sculptSample(s, comp) { recordSculptSample(s, point: point, comp: comp, elapsed: t) }
        if t >= Double(s.recFrames) / s.fps { sculptFinish(timestamp: timestamp) }
    }

    private func sculptElapsed(_ s: SculptState, timestamp: TimeInterval?) -> TimeInterval {
        if !s.camera { return CACurrentMediaTime() - s.t0 }
        guard let timestamp else { return s.elapsed }
        return max(s.elapsed, timestamp - s.t0)
    }

    private func sculptSample(_ s: SculptState, _ comp: SIMD2<Float>) -> SIMD2<Double>? {
        if s.camera {
            let angles = engine.cameraSculptSample(s.layer, first: s.recStart, x: comp.x, y: comp.y)
            guard angles.count == 2 else { return nil }
            return SIMD2(angles[0].doubleValue, angles[1].doubleValue)
        }
        guard let d = queryDetail(s.layer) else { return nil }
        let point = Self.sculptToParent(StageGeom.floats(d["parentAffine"]), comp)
        return SIMD2(Double(point.x), Double(point.y))
    }

    private func recordSculptSample(_ s: SculptState, point: SIMD2<Double>, comp: SIMD2<Float>, elapsed t: Double) {
        s.last = point
        s.buffer.append(t); s.buffer.append(s.last.x); s.buffer.append(s.last.y)
        if !s.camera {
            s.trail.append(comp)
            s.drag = comp - s.origin
        }
        let duration = Double(s.recFrames) / s.fps
        s.elapsed = t
        s.progress = min(1, max(0, t / duration))
        sculptRevision &+= 1
    }

    /// Câmera e trajetória orbital projetadas na vista atual. A prévia ao vivo tem até 512 pontos.
    func cameraSculptGeometry(_ s: SculptState) -> [Float] {
        guard s.camera, sceneEditor, !sceneCameraView else { return [] }
        let recording = s.phase == .recording
        let armed = recording || s.phase == .ready
        let keyed = s.phase == .review && s.hasTake
        var samples: [NSNumber] = []
        let count = s.buffer.count / 3
        if recording && count > 0 {
            let points = min(count, 512)
            samples.reserveCapacity(points * 3)
            for i in 0..<points {
                let at = (i * (count - 1) / max(1, points - 1)) * 3
                for field in 0..<3 { samples.append(NSNumber(value: s.buffer[at + field])) }
            }
        }
        return engine.cameraSculptOverlay(s.layer, first: armed || keyed ? s.recStart : s.startFrame,
            frames: keyed ? s.reviewFrames : s.recFrames, samples: samples,
            orbitRange: Float(s.orbitTravel), intensity: Float(s.intensity), showKeyedPath: keyed).map(\.floatValue)
    }

    /// Soltou (ou o tempo acabou): o gesto vira keys e a revisão abre.
    func sculptFinish(timestamp: TimeInterval? = nil) {
        guard let s = sculpt, s.phase == .recording else { return }
        if status.playing != 0 { pause() }
        // Parado até soltar: a última posição vale até o instante em que o dedo saiu.
        let duration = Double(s.recFrames) / s.fps
        let elapsed = sculptElapsed(s, timestamp: timestamp)
        let end = s.camera ? min(elapsed, duration) : elapsed
        if s.buffer.count >= 3, end > s.buffer[s.buffer.count - 3] + (s.camera ? 1e-6 : 0.02) {
            s.buffer.append(min(end, duration)); s.buffer.append(s.last.x); s.buffer.append(s.last.y)
        }
        let previous = s.samples, orbital = s.orbitalSamples
        s.samples = s.buffer
        s.orbitalSamples = s.camera
        s.buffer = []
        s.drag = .zero
        if s.samples.count < 6 || !sculptApply(s, replaceLast: !s.recBlend && s.applied > 0) {
            s.samples = previous
            s.orbitalSamples = orbital
            toast = AureaText.t("sculpt_nothing")
            s.phase = s.hasTake ? .review : .setup
            sculptRevision &+= 1
            return
        }
        seek(toFrame: s.recStart)
        s.phase = .review
        sculptRevision &+= 1
    }

    /// A régua mudou: reaplica quando o arrasto dela termina (nunca dentro do passo de desfazer dela).
    func sculptAdjustSoon() {
        guard let s = sculpt else { return }
        s.adjustTask?.cancel()
        s.adjustTask = Task { @MainActor [weak self, weak s] in
            try? await Task.sleep(nanoseconds: 250_000_000)
            while let self, self.gestureOpen, !Task.isCancelled { try? await Task.sleep(nanoseconds: 100_000_000) }
            guard let self, let s, self.sculpt === s, !Task.isCancelled else { return }
            self.sculptAdjust()
        }
    }

    /// Um ajuste da revisão (suavizar, intensidade, velocidade, pontos, seguir): aplica de novo a última gravação.
    func sculptAdjust() {
        guard let s = sculpt, s.phase == .review, s.samples.count >= 6 else { return }
        s.adjustTask?.cancel()
        s.adjustTask = nil
        _ = sculptApply(s, replaceLast: true)
        sculptRevision &+= 1
    }

    private func sculptApply(_ s: SculptState, replaceLast: Bool) -> Bool {
        if s.camera {
            // O motor precisa de ao menos um quadro entre o primeiro e o último toque.
            // Um take curto demais não deve desfazer a trajetória anterior.
            guard s.samples.count >= 6, s.recFrames >= 1 else { return false }
            let elapsed = s.samples[s.samples.count - 3] - max(0, s.samples[0])
            guard elapsed.isFinite, elapsed * s.fps + 1e-6 >= 1 else { return false }
        }
        if replaceLast && s.applied > 0 {
            undo()
            s.applied -= 1
        }
        return sculptRun(s, apply: true)
    }

    /// Monta a gravação no motor (`apply` = grava os keys; sem ele só o desenho da revisão).
    private func sculptRun(_ s: SculptState, apply: Bool) -> Bool {
        // A opção de seguir o traço em 2D guarda a amplitude da órbita para câmeras.
        let followOrTravel = s.camera ? s.orbitTravel : (s.follow ? 1.0 : 0.0)
        let options: [Double] = [Double(s.recStart), Double(s.recFrames), s.smoothing, s.intensity, Double(s.speed),
                                 s.detail, followOrTravel, apply ? 1 : 0, s.recBlend ? 1 : 0, s.free ? 1 : 0,
                                 s.keepParts && !s.recBlend ? 1 : 0, s.seconds, s.orbitalSamples ? 1 : 0]
        let out = engine.motionSculpt(s.layer, samples: s.samples.map { NSNumber(value: $0) },
                                      options: options.map { NSNumber(value: $0) }).map(\.floatValue)
        guard out.count > 2 else { return false }
        if apply {
            s.applied += 1
            refreshModel(force: true)
            refreshSelectedLayer()
        }
        // O caminho do trecho gravado e os keys, na composição, para o desenho da revisão.
        let affine: [Float] = s.camera ? [] : StageGeom.floats(queryDetail(s.layer)?["parentAffine"])
        let m = Int(out[0]), k = Int(out[1])
        guard out.count >= 2 + m * 2 + k * 3 else { return true }
        func comp(_ x: Float, _ y: Float) -> SIMD2<Float> {
            guard affine.count == 6 else { return SIMD2(x, y) }
            let c = StageGeom.applyAffine(affine, x, y)
            return SIMD2(c.0, c.1)
        }
        s.path = (0..<m).map { comp(out[2 + $0 * 2], out[3 + $0 * 2]) }
        let base = 2 + m * 2
        s.keys = (0..<k).map { comp(out[base + $0 * 3 + 1], out[base + $0 * 3 + 2]) }
        s.reviewFrames = k > 0 ? Int64(out[base + (k - 1) * 3].rounded()) : s.recFrames
        // Pelo gesto: a duração passa a ser a gravada (o trecho para regravar vale dentro dela).
        if k > 0, !s.recBlend, s.free {
            s.seconds = max(0.2, Double(out[base + (k - 1) * 3]) / s.fps)
            s.partFrom = max(0, min(s.partFrom, s.seconds - 0.2))
            s.partTo = s.seconds
        }
        return true
    }

    /// Toca o trecho de novo (o painel para no fim).
    func sculptPlay() {
        guard let s = sculpt else { return }
        seek(toFrame: s.camera ? s.recStart : s.startFrame)
        play()
    }

    /// Pronto: os keys ficam e a face Mover abre com o caminho editável.
    func sculptDone(applyPendingAdjustment: Bool = false) {
        guard let s = sculpt else { return }
        if status.playing != 0 { pause() }
        if applyPendingAdjustment, s.adjustTask != nil, !gestureOpen { sculptAdjust() }
        s.adjustTask?.cancel()
        sculpt = nil
        sculptRevision &+= 1
        if s.applied > 0 || s.saved {
            showMotionPath = true
            toast = AureaText.t("sculpt_done", s.keys.count)
        }
    }

    /// Descartar: desfaz tudo o que esta sessão aplicou.
    func sculptCancel() {
        guard let s = sculpt else { return }
        if status.playing != 0 { pause() }
        s.adjustTask?.cancel()
        sculpt = nil
        sculptRevision &+= 1
        for _ in 0..<s.applied { undo() }
    }

    /// Composição → espaço do pai (o que a posição usa), pelo `parentAffine` do detalhe.
    static func sculptToParent(_ a: [Float], _ p: SIMD2<Float>) -> SIMD2<Float> {
        guard a.count == 6 else { return p }
        let det = a[0] * a[3] - a[1] * a[2]
        guard abs(det) > 0.000001 else { return p }
        let x = p.x - a[4], y = p.y - a[5]
        return SIMD2((a[3] * x - a[2] * y) / det, (-a[1] * x + a[0] * y) / det)
    }
}
