// =============================================================================
//  Aurea / platform / ios / app / CutTimeline.swift
//
//  AUREACUT · a linha do tempo. O cabeçote fica parado no meio e o vídeo anda
//  por baixo dele; a trilha principal não sai da tela e as outras faixas rolam.
//  Tocar escolhe, puxar a borda apara, segurar levanta o clipe.
//  Par do cut/CutTimeline.kt.
// =============================================================================
import SwiftUI
import UIKit

private enum CutDim {
    static let ruler: CGFloat = 24
    static let main: CGFloat = 54
    static let gap: CGFloat = 6
    static let handle: CGFloat = 15
    static let mainTop: CGFloat = ruler + gap / 2
    static let mainBottom: CGFloat = mainTop + main
    /// Onde começam as faixas que rolam (com a rolagem em zero).
    static let rest: CGFloat = ruler + main + gap * 2
}

private func laneHeight(_ kind: CutLaneKind) -> CGFloat {
    switch kind {
    case .main: return CutDim.main
    case .overlay: return 40
    case .audio: return 36
    default: return 30
    }
}

/// Uma fileira abaixo da principal: uma faixa, ou o convite para criar a primeira.
private struct CutRow {
    let lane: CutLane?
    let hint: CutLaneKind?
    let top: CGFloat
    let height: CGFloat
    func has(_ id: Int64) -> Bool { lane?.clips.contains { $0.id == id } ?? false }
    func covers(_ y: CGFloat) -> Bool { y >= top - CutDim.gap / 2 && y < top + height + CutDim.gap / 2 }

    static func of(_ board: CutBoard) -> [CutRow] {
        var rows: [CutRow] = []
        var y: CGFloat = 0
        func add(_ lane: CutLane?, _ hint: CutLaneKind?, _ h: CGFloat) {
            rows.append(CutRow(lane: lane, hint: hint, top: y, height: h))
            y += h + CutDim.gap
        }
        for lane in board.rest { add(lane, nil, laneHeight(lane.kind)) }
        if board.main != nil {
            if !board.has(.audio) { add(nil, .audio, 34) }
            if !board.has(.text) { add(nil, .text, 34) }
        }
        return rows
    }
}

private struct CutDrop {
    let start: Int
    var toMain = false
    var toOverlay = false
    var laneOf: Int64 = 0
    var row: CutRow?
    var snapped = -1
}

private enum CutHit {
    case clip(CutClip), edge(CutClip, left: Bool), seam(CutSeam), hint(CutLaneKind), mute, empty
}

/// A régua de um instante: quadro ↔ ponto da tela, o que está sob o dedo e onde o clipe levantado cai.
private struct CutMap {
    let size: CGSize
    let board: CutBoard
    let rows: [CutRow]
    /// O quadro que está debaixo do cabeçote.
    let view: Double
    let zoom: CGFloat
    let fps: Double
    let scrollY: CGFloat
    let primary: Int64?

    /// Pontos por quadro.
    var s: CGFloat { zoom / CGFloat(fps) }
    var origin: CGFloat { size.width / 2 - CGFloat(view) * s }
    func x(_ frame: Int) -> CGFloat { origin + CGFloat(frame) * s }
    func frame(at x: CGFloat) -> Double { view + Double((x - size.width / 2) / s) }

    var maxScroll: CGFloat {
        guard let last = rows.last else { return 0 }
        return max(0, last.top + last.height + 14 - (size.height - CutDim.rest))
    }
    var restTop: CGFloat { CutDim.rest - min(max(scrollY, 0), maxScroll) }

    func hit(_ p: CGPoint) -> CutHit {
        // As alças do clipe escolhido vêm primeiro: ficam por fora dele e valem mais que o vizinho.
        if let selected = board.find(primary), selected.row?.locked != true, let handle = edgeHit(selected, p) { return handle }
        if p.y >= CutDim.mainTop && p.y <= CutDim.mainBottom { return mainHit(p) }
        guard p.y > CutDim.mainBottom, let row = rows.first(where: { $0.covers(p.y - restTop) }) else { return .empty }
        if let hint = row.hint { return p.x > max(origin, 8) ? .hint(hint) : .empty }
        if let clip = row.lane?.clips.first(where: { p.x >= x($0.start) - 4 && p.x < x($0.end) + 4 }) { return .clip(clip) }
        return .empty
    }

    private func mainHit(_ p: CGPoint) -> CutHit {
        guard let main = board.main else { return .empty }
        if p.x >= origin - 60 && p.x <= origin - 8 { return .mute }
        if zoom > 14, let seam = board.seams.first(where: { abs(p.x - x($0.frame)) < 16 && !$0.touches(primary) }) { return .seam(seam) }
        if let clip = main.clips.first(where: { p.x >= x($0.start) && p.x < x($0.end) }) { return .clip(clip) }
        return .empty
    }

    private func edgeHit(_ clip: CutClip, _ p: CGPoint) -> CutHit? {
        var top = CutDim.mainTop
        var height = CutDim.main
        if !clip.main {
            guard p.y > CutDim.mainBottom, let row = rows.first(where: { $0.has(clip.id) }) else { return nil }
            top = restTop + row.top
            height = row.height
        }
        guard p.y >= top - 6 && p.y <= top + height + 6 else { return nil }
        let l: CGFloat = x(clip.start)
        let r: CGFloat = x(clip.end)
        let inner: CGFloat = min(10, (r - l) / 3)
        if p.x >= l - 26 && p.x <= l + inner { return .edge(clip, left: true) }
        if p.x >= r - inner && p.x <= r + 26 { return .edge(clip, left: false) }
        return nil
    }

    /// Onde o clipe levantado cai se o dedo soltar agora.
    func drop(_ l: CutLift, snapping: Bool, playhead: Int) -> CutDrop {
        let moved: Double = Double((l.at.x - l.from.x) / s) + view - l.view0
        var start: Int = max(0, l.clip.start + Int(moved.rounded()))
        let finger = Int(frame(at: l.at.x).rounded())
        let overMain = l.at.y < CutDim.mainBottom + 4
        if l.clip.main {
            guard overMain, let main = board.main else { return CutDrop(start: start, toOverlay: true) }
            return CutDrop(start: CutModel.dropSeam(main, l.clip.id, finger), toMain: true)
        }
        let kind = CutModel.kindOf(l.clip)
        if overMain && kind == .overlay {
            let seam: Int = board.main.map { CutModel.dropSeam($0, l.clip.id, finger) } ?? 0
            return CutDrop(start: seam, toMain: true)
        }
        var snapped = -1
        if snapping {
            let edges: [Int] = board.edges(except: l.clip.id) + [playhead]
            if let near = CutModel.snapSpan(start, l.clip.length, edges, Double(9 / s)), near.start >= 0 {
                start = near.start
                snapped = near.edge
            }
        }
        let y: CGFloat = l.at.y - restTop
        let mine: [CutRow] = rows.filter { $0.lane?.kind == kind }
        let over: CutRow? = mine.first { $0.covers(y) }
        var laneOf: Int64 = 0
        if let over {
            laneOf = over.lane?.clips.first { $0.id != l.clip.id }?.id ?? 0
        } else if let last = mine.last, y >= last.top + last.height, (last.lane?.clips.count ?? 0) > 1 {
            laneOf = -1
        }
        return CutDrop(start: start, laneOf: laneOf, row: over ?? mine.last, snapped: snapped)
    }
}

@MainActor struct CutTimeline: View {
    @EnvironmentObject private var model: AureaModel
    @EnvironmentObject private var state: CutState
    let board: CutBoard
    let onAddMedia: () -> Void
    let onHint: (CutLaneKind) -> Void
    let onSeam: (CutSeam) -> Void
    let onTap: () -> Void

    private var fps: Double { model.compositionFps > 0 ? Double(model.compositionFps) : 30 }

    var body: some View {
        let rows: [CutRow] = CutRow.of(board)
        ZStack(alignment: .topTrailing) {
            CutTimelineCanvas(clock: model.playheadClock, track: state.track, board: board, rows: rows, fps: fps)
            CutTimelinePad(model: model, track: state.track, board: board, rows: rows, fps: fps, onHint: onHint, onSeam: onSeam, onTap: onTap)
                .accessibilityElement()
                .accessibilityLabel(AureaText.t("ac_timeline"))
                .accessibilityValue(CutModel.clock(Int(model.status.playhead), fps))
                .accessibilityActions {
                    ForEach(nearest, id: \.id) { clip in
                        Button(name(clip)) { model.select(layerId: clip.id, openOptions: false) }
                    }
                }
                .accessibilityIdentifier("cut.timeline")
            add
        }
        .background(AureaColors.editorCanvas)
        .clipped()
        .keepLtr()
    }

    /// Os clipes perto do cabeçote, para quem navega por voz.
    private var nearest: [CutClip] {
        let at = Int(model.status.playhead)
        let all: [CutClip] = board.lanes.flatMap { $0.clips }
        let sorted: [CutClip] = all.sorted { abs($0.start - at) < abs($1.start - at) }
        return Array(sorted.prefix(12))
    }
    private func name(_ clip: CutClip) -> String { "\(clip.row?.name ?? "") \(CutModel.clock(clip.start, fps))" }

    /// "+" fixo na direita: entra mídia na trilha principal.
    private var add: some View {
        Button(action: onAddMedia) {
            CutGlyph(icon: .plus, color: Color.black, size: 24)
                .frame(width: 42, height: 42)
                .background(Color.white, in: RoundedRectangle(cornerRadius: 10))
                .contentShape(Rectangle())
        }
        .buttonStyle(AureaPressStyle())
        .padding(.trailing, 10)
        .padding(.top, CutDim.mainTop + (CutDim.main - 42) / 2)
        .accessibilityLabel(AureaText.t("ac_add_media"))
        .accessibilityIdentifier("cut.timeline.add")
    }
}

// --- Dedos ---------------------------------------------------------------------

/// Um passo por quadro da tela enquanto `step` devolver true.
@MainActor private final class CutTicker: NSObject {
    private var link: CADisplayLink?
    private var last: CFTimeInterval = 0
    private var step: ((Double) -> Bool)?

    func run(_ step: @escaping (Double) -> Bool) {
        stop()
        self.step = step
        last = CACurrentMediaTime()
        let link = CADisplayLink(target: self, selector: #selector(tick(_:)))
        link.add(to: .main, forMode: .common)
        self.link = link
    }
    func stop() {
        link?.invalidate()
        link = nil
        step = nil
    }
    @objc private func tick(_ sender: CADisplayLink) {
        let now = CACurrentMediaTime()
        let dt = min(0.05, now - last)
        last = now
        guard let step else { return }
        // O passo pode ter começado outro: só para se ainda for o mesmo.
        if !step(dt) && link === sender { stop() }
    }
}

private struct CutTimelinePad: UIViewRepresentable {
    let model: AureaModel
    let track: CutTrackView
    let board: CutBoard
    let rows: [CutRow]
    let fps: Double
    let onHint: (CutLaneKind) -> Void
    let onSeam: (CutSeam) -> Void
    let onTap: () -> Void

    func makeCoordinator() -> Coordinator { Coordinator(self) }

    func makeUIView(context: Context) -> UIView {
        let view = UIView()
        view.backgroundColor = .clear
        view.isMultipleTouchEnabled = true
        let touches = StageTouchRecognizer(target: nil, action: nil)
        touches.onEvent = { [weak coordinator = context.coordinator, weak view] points, cancelled in
            guard let view else { return }
            coordinator?.event(points, cancelled: cancelled, size: view.bounds.size)
        }
        view.addGestureRecognizer(touches)
        return view
    }

    func updateUIView(_ view: UIView, context: Context) { context.coordinator.pad = self }

    static func dismantleUIView(_ view: UIView, coordinator: Coordinator) {
        // Publicar no meio do desmonte reentra o SwiftUI: o gesto fecha na próxima volta.
        DispatchQueue.main.async { coordinator.cancel() }
    }

    @MainActor final class Coordinator {
        private enum Mode { case idle, scrub, scroll, zoom, trim, lift }

        var pad: CutTimelinePad
        private var size = CGSize.zero
        private var down: CGPoint?
        private var last = CGPoint.zero
        private var target: CutHit = .empty
        private var mode: Mode = .idle
        private var pos: Double = 0
        private var span: CGFloat = 0
        private var trim: CutTrim?
        private var longPress: Task<Void, Never>?
        private var samples: [(t: TimeInterval, x: CGFloat)] = []
        private let ticker = CutTicker()
        private let haptic = UISelectionFeedbackGenerator()
        /// O motor está em modo de busca (dedo ou impulso): só um lado abre e fecha.
        private var seeking = false
        private var wasFlinging = false
        private static let slop: CGFloat = 8

        init(_ pad: CutTimelinePad) { self.pad = pad }

        private var model: AureaModel { pad.model }
        private var track: CutTrackView { pad.track }
        private var playhead: Int { Int(model.playheadClock.frame) }
        private var view: Double { track.hold ?? model.playheadClock.view }
        private var end: Double { Double(pad.board.end) }
        private var map: CutMap {
            CutMap(size: size, board: pad.board, rows: pad.rows, view: view, zoom: track.zoom, fps: pad.fps,
                   scrollY: track.scrollY, primary: model.primarySelection)
        }
        private func dropped(_ lift: CutLift) -> CutDrop { map.drop(lift, snapping: model.snapping, playhead: playhead) }

        // --- Busca ---
        private func openSeek() {
            guard !seeking else { return }
            seeking = true
            model.engine.run { $0.scrubBegin() }
            model.timelineScrub(Int64(pos.rounded()))
        }
        private func closeSeek() {
            guard seeking else { return }
            seeking = false
            model.engine.run { $0.scrubEnd() }
            model.optimisticPlayhead(model.playheadClock.frame)
        }
        private func seek(_ frame: Double) {
            pos = min(max(frame, 0), end)
            track.hold = pos
            model.timelineScrub(Int64(pos.rounded()))
        }

        // --- Toque ---
        func event(_ points: [StageTouchPoint], cancelled: Bool, size: CGSize) {
            self.size = size
            if cancelled { cancel(); return }
            let pressed: [StageTouchPoint] = points.filter(\.pressed)
            guard let first = pressed.first else {
                if down != nil { lifted() }
                return
            }
            guard size.width > 1 else { return }
            if down == nil { begin(first.position) }
            if pressed.count > 1 && mode != .trim && mode != .lift {
                pinch(first.position, pressed[1].position)
                return
            }
            if mode == .zoom { return }
            drag(first.position, time: first.timestamp)
        }

        private func begin(_ p: CGPoint) {
            ticker.stop()
            wasFlinging = seeking
            down = p
            last = p
            mode = .idle
            span = 0
            samples = []
            pos = view
            target = map.hit(p)
            trim = nil
            if case .edge(let clip, let left) = target {
                trim = CutTrim(model: model, track: track, clip: clip, left: left, edges: pad.board.edges(except: clip.id) + [playhead])
            }
            guard case .clip(let clip) = target, clip.row?.locked != true else { return }
            longPress = Task { @MainActor [weak self] in
                try? await Task.sleep(nanoseconds: 400_000_000)
                guard !Task.isCancelled else { return }
                self?.pickUp(clip)
            }
        }

        private func dropLongPress() {
            longPress?.cancel()
            longPress = nil
        }

        /// Segurou: o clipe sai do lugar e segue o dedo.
        private func pickUp(_ clip: CutClip) {
            longPress = nil
            guard mode == .idle, let down else { return }
            if model.status.playing != 0 { model.pause() }
            UIImpactFeedbackGenerator(style: .medium).impactOccurred()
            if model.primarySelection != clip.id { model.select(layerId: clip.id, openOptions: false) }
            closeSeek()
            let now = view
            track.hold = now
            track.lift = CutLift(clip: clip, view0: now, from: down, at: down)
            mode = .lift
            ticker.run { [weak self] dt in self?.edgeScroll(dt) ?? false }
        }

        /// Clipe levantado perto da borda: o vídeo rola sozinho.
        private func edgeScroll(_ dt: Double) -> Bool {
            guard mode == .lift, let lift = track.lift else { return false }
            let zone: CGFloat = 44
            let x = lift.at.x
            var push: CGFloat = 0
            if x < zone { push = (x - zone) / zone }
            if x > size.width - zone { push = (x - (size.width - zone)) / zone }
            if push != 0 {
                let step: Double = Double(push * 520 / map.s) * dt
                track.hold = min(max(view + step, 0), end + pad.fps * 4)
            }
            return true
        }

        private func pinch(_ a: CGPoint, _ b: CGPoint) {
            dropLongPress()
            let d: CGFloat = max(24, abs(a.x - b.x))
            if mode != .zoom {
                closeSeek()
                track.hold = nil
                mode = .zoom
            } else if span > 0 {
                track.zoom = min(max(track.zoom * d / span, 4), 720)
            }
            span = d
        }

        private func modeFor(_ total: CGPoint, _ from: CGPoint) -> Mode {
            if trim != nil { return .trim }
            let vertical = abs(total.y) > abs(total.x) * 1.2
            return vertical && from.y > CutDim.ruler + CutDim.main && map.maxScroll > 0 ? .scroll : .scrub
        }

        private func drag(_ p: CGPoint, time: TimeInterval) {
            guard let down else { return }
            let total = CGPoint(x: p.x - down.x, y: p.y - down.y)
            if mode == .idle {
                if abs(total.x) < Self.slop && abs(total.y) < Self.slop { return }
                dropLongPress()
                mode = modeFor(total, down)
                if model.status.playing != 0 { model.pause() }
                if mode == .scrub { openSeek() } else { closeSeek() }
                if mode == .trim { trim?.start(view) }
            }
            switch mode {
            case .scrub:
                samples.append((t: time, x: p.x))
                if samples.count > 12 { samples.removeFirst() }
                seek(pos - Double((p.x - last.x) / map.s))
            case .scroll:
                track.scrollY = min(max(track.scrollY - (p.y - last.y), 0), map.maxScroll)
            case .trim:
                let s = map.s
                if trim?.move(Double(total.x / s), reach: Double(9 / s)) == true { haptic.selectionChanged() }
            case .lift:
                guard var lift = track.lift else { break }
                let before = dropped(lift).snapped
                lift.at = p
                track.lift = lift
                let now = dropped(lift).snapped
                if now >= 0 && now != before { haptic.selectionChanged() }
            case .idle, .zoom: break
            }
            last = p
        }

        /// O último dedo saiu.
        private func lifted() {
            dropLongPress()
            let start = down ?? .zero
            down = nil
            let ended = mode
            mode = .idle
            switch ended {
            case .idle: tap(start)
            case .scrub: fling()
            case .trim: settle()
            case .lift: land()
            case .scroll, .zoom: break
            }
        }

        func cancel() {
            dropLongPress()
            ticker.stop()
            trim?.finish()
            trim = nil
            closeSeek()
            down = nil
            mode = .idle
            if track.lift != nil { track.lift = nil }
            if track.hold != nil { track.hold = nil }
        }

        /// Pontos por segundo nos últimos 100 ms do arrasto.
        private var velocity: Double {
            guard let to = samples.last, let from = samples.first(where: { to.t - $0.t < 0.1 }) else { return 0 }
            let dt: Double = to.t - from.t
            return dt > 0.004 ? Double(to.x - from.x) / dt : 0
        }

        private func fling() {
            var v: Double = -velocity
            guard abs(v) > 160 else { endFling(); return }
            ticker.run { [weak self] dt in
                guard let self else { return false }
                self.seek(self.pos + v * dt / Double(self.map.s))
                v *= exp(-5.67 * dt)
                if abs(v) > 12 && self.pos > 0 && self.pos < self.end { return true }
                self.endFling()
                return false
            }
        }
        private func endFling() {
            closeSeek()
            track.hold = nil
        }

        /// Aparou: a vista volta devagar para o cabeçote.
        private func settle() {
            trim?.finish()
            trim = nil
            let from = view
            let goal = Double(playhead)
            var t: Double = 0
            ticker.run { [weak self] dt in
                guard let self else { return false }
                t += dt / 0.18
                if t >= 1 { self.track.hold = nil; return false }
                let k: Double = 1 - pow(1 - t, 3)
                self.track.hold = from + (goal - from) * k
                return true
            }
        }

        private func land() {
            ticker.stop()
            guard let l = track.lift else { return }
            let d = dropped(l)
            let near = abs(l.at.x - l.from.x) < Self.slop && abs(l.at.y - l.from.y) < Self.slop
            let still = near && view == l.view0
            track.lift = nil
            if !still { place(l.clip, d) }
            track.hold = nil
        }

        private func place(_ clip: CutClip, _ d: CutDrop) {
            if clip.main {
                if d.toOverlay { model.cutToOverlay(clip.id, at: d.start) }
                else if d.start != clip.start { _ = model.reorderClip(clip.id, toFrame: Int64(d.start)) }
            } else if d.toMain {
                model.cutToMain(clip.id, at: d.start)
            } else {
                model.cutPlace(clip.id, start: d.start, laneOf: d.laneOf)
            }
        }

        private func tap(_ p: CGPoint) {
            if wasFlinging { closeSeek() }
            let frame = map.frame(at: p.x)
            let s = map.s
            if track.hold != nil { track.hold = nil }
            switch target {
            case .seam(let seam): pad.onSeam(seam)
            case .hint(let kind): pad.onHint(kind)
            case .mute: muteMain()
            case .clip(let clip): tapClip(clip, frame, s)
            case .empty:
                pad.onTap()
                model.clearSelection()
            case .edge: break
            }
        }

        private func muteMain() {
            let loud: [CutClip] = pad.board.main?.clips.filter { $0.row?.hasSound == true } ?? []
            guard !loud.isEmpty else { return }
            model.cutMute(loud.map { $0.id }, loud.contains { $0.row?.muted == false })
        }

        private func tapClip(_ clip: CutClip, _ frame: Double, _ s: CGFloat) {
            pad.onTap()
            guard model.primarySelection == clip.id else { model.select(layerId: clip.id, openOptions: false); return }
            let shift: Int = clip.start - Int(clip.row?.offsetFrames ?? 0)
            let keys: [Int] = (model.keyframes[clip.id] ?? []).map { Int($0.time) + shift }
            let near: Int? = keys.min { abs(Double($0) - frame) < abs(Double($1) - frame) }
            if let near, abs(Double(near) - frame) * Double(s) < 10 { model.seek(toFrame: Int64(near)) } else { model.clearSelection() }
        }
    }
}

/// Aparar com o dedo. O motor apara a cada passo (é ele que segura o limite da
/// mídia e empurra os vizinhos) e a prévia mostra o quadro da borda.
@MainActor private final class CutTrim {
    private let model: AureaModel
    private let track: CutTrackView
    private let clip: CutClip
    private let left: Bool
    private let edges: [Int]
    private var view0: Double = 0
    private var last = Int.min
    private var snapped = false
    private var open = false

    init(model: AureaModel, track: CutTrackView, clip: CutClip, left: Bool, edges: [Int]) {
        self.model = model
        self.track = track
        self.clip = clip
        self.left = left
        self.edges = edges
    }

    func start(_ view: Double) {
        view0 = view
        track.hold = view
        model.beginGesture("aparar")
        open = true
    }

    private var now: CutClip? { model.layers.first { $0.id == clip.id }.map { CutModel.of($0) } }

    /// `frames` desde o começo do arrasto. Devolve true quando acabou de encostar.
    func move(_ frames: Double, reach: Double) -> Bool {
        let edge = left ? clip.start : clip.end
        var goal = Int((Double(edge) + frames).rounded())
        let free = !(left && clip.main)
        let snap = free && model.snapping ? CutModel.snap(goal, edges, reach) : -1
        if snap >= 0 { goal = snap }
        goal = left ? min(goal, clip.end - 1) : max(goal, clip.start + 1)
        let hit = snap >= 0 && !snapped
        snapped = snap >= 0
        if goal == last { return hit }
        last = goal
        guard let row = now else { return false }
        if left && clip.main {
            // Na trilha principal o clipe fica no lugar e encolhe: quem anda é a vista.
            let applied = clip.length - row.length
            let step = goal - clip.start - applied
            if step != 0 { model.trimStart(clip.id, at: Int64(row.start + step)) }
            guard let after = now else { return false }
            track.hold = view0 - Double(clip.length - after.length)
            model.seek(toFrame: Int64(after.start))
        } else if left {
            model.trimStart(clip.id, at: Int64(max(goal, 0)))
            if let after = now { model.seek(toFrame: Int64(after.start)) }
        } else {
            model.trimEnd(clip.id, at: Int64(goal))
            if let after = now { model.seek(toFrame: Int64(after.end - 1)) }
        }
        return hit
    }

    func finish() {
        guard open else { return }
        open = false
        model.endGesture()
    }
}

// --- Desenho ---------------------------------------------------------------------

/// Miniaturas, ondas e transições guardadas entre um desenho e outro.
@MainActor private final class CutCaches: ObservableObject {
    let thumbs = TimelineThumbStrip()
    let waves = EditWaveCache()
    let keys = StudioKeyCache()
    private var seams: [CutSeam] = []
    private var revision: UInt64?
    private var lit: Set<Int64> = []

    /// Os clipes que entram com transição: uma pergunta ao motor por mudança do projeto.
    func transitions(_ model: AureaModel, _ next: [CutSeam]) -> Set<Int64> {
        let now = UInt64(model.status.modelRevision)
        if revision == now && seams == next { return lit }
        revision = now
        seams = next
        lit = Set(next.map { $0.incoming }.filter { model.engine.cutTransition(into: $0) != 0 })
        return lit
    }
}

private func laneColor(_ kind: CutLaneKind) -> Color {
    switch kind {
    case .text: return TimelineLayerType.text.color
    case .sticker: return TimelineLayerType.shape.color
    case .effect: return TimelineLayerType.adjustment.color
    case .audio: return TimelineLayerType.audio.color
    default: return TimelineLayerType.video.color
    }
}

private func laneIcon(_ clip: CutClip, _ kind: CutLaneKind) -> CutIcon {
    switch kind {
    case .text: return .text
    case .effect: return .effects
    case .audio: return .music
    case .sticker: return clip.kind == 5 ? .sticker : .diamond3D
    default: return .folder
    }
}

/// Um clipe pronto para desenhar: onda e miniaturas saem dos caches antes do Canvas.
private struct CutPaint {
    struct Tile {
        let image: UIImage
        let x: CGFloat
    }
    let clip: CutClip
    let lane: CutLaneKind
    let rect: CGRect
    let selected: Bool
    let alpha: Double
    /// O clipe levantado sobre a trilha principal tem largura própria e moldura.
    let floating: Bool
    let picture: Bool
    /// Quadro zero da composição na tela, para a onda e os keyframes.
    let origin: CGFloat
    let keys: [KeyframeItem]
    var tiles: [Tile] = []
    var wave: EditWaveCache.Wave?
    var fpb: Double = 1
    var buckets: ClosedRange<Int64>?
}

@MainActor private struct CutTimelineCanvas: View {
    @EnvironmentObject private var model: AureaModel
    @StateObject private var caches = CutCaches()
    @ObservedObject var clock: PlayheadClock
    @ObservedObject var track: CutTrackView
    let board: CutBoard
    let rows: [CutRow]
    let fps: Double

    var body: some View {
        GeometryReader { geometry in
            let map = CutMap(size: geometry.size, board: board, rows: rows, view: track.hold ?? clock.view, zoom: track.zoom, fps: fps,
                             scrollY: track.scrollY, primary: model.primarySelection)
            let scene: CutScene = prepare(map)
            Canvas { context, _ in scene.draw(context) }
        }
        .accessibilityHidden(true)
    }

    private func prepare(_ map: CutMap) -> CutScene {
        caches.thumbs.beginFrame(12)
        let playhead = Int(clock.frame)
        let lift = track.lift
        let held: Int64? = lift?.clip.id
        var scene = CutScene(map: map, playhead: playhead, markers: model.markerFrames.map { Int($0) }, lifted: lift != nil,
                             muted: mainMuted, transitions: caches.transitions(model, board.seams))
        if let lift {
            let drop = map.drop(lift, snapping: model.snapping, playhead: playhead)
            scene.drop = drop
            scene.ghost = floating(lift, drop, map)
        }
        for row in rows {
            let top: CGFloat = map.restTop + row.top
            guard let lane = row.lane, top <= map.size.height, top + row.height >= 0 else { continue }
            for clip in lane.clips where clip.id != held {
                if let made = paint(clip, lane.kind, top: top, height: row.height, origin: map.origin, map: map) { scene.rest.append(made) }
            }
        }
        for clip in board.main?.clips ?? [] {
            let ghosted = clip.id == held
            if ghosted && scene.drop?.toMain != true { continue }
            if let made = paint(clip, .main, top: CutDim.mainTop, height: CutDim.main, origin: map.origin, map: map, alpha: ghosted ? 0.35 : 1) {
                scene.main.append(made)
            }
        }
        if caches.thumbs.starved {
            let track = self.track
            DispatchQueue.main.async { track.pulse &+= 1 }
        }
        return scene
    }

    private var mainMuted: Bool {
        let loud: [CutClip] = board.main?.clips.filter { $0.row?.hasSound == true } ?? []
        return !loud.isEmpty && loud.allSatisfy { $0.row?.muted == true }
    }

    /// O clipe levantado, onde ele cai.
    private func floating(_ lift: CutLift, _ drop: CutDrop, _ map: CutMap) -> CutPaint? {
        let clip = lift.clip
        if drop.toMain {
            let h: CGFloat = laneHeight(.overlay)
            let w: CGFloat = min(CGFloat(clip.length) * map.s, 120)
            let origin: CGFloat = lift.at.x - w / 2 - CGFloat(clip.start) * map.s
            return paint(clip, .overlay, top: lift.at.y - h / 2, height: h, origin: origin, map: map, alpha: 0.82, forced: w)
        }
        let kind: CutLaneKind = clip.main ? .overlay : CutModel.kindOf(clip)
        let h: CGFloat = laneHeight(kind)
        var top: CGFloat = max(lift.at.y - h / 2, CutDim.mainBottom + CutDim.gap)
        if let row = drop.row, drop.laneOf >= 0 { top = map.restTop + row.top }
        let shift: CGFloat = CGFloat(drop.start - clip.start) * map.s
        return paint(clip, kind, top: top, height: h, origin: map.origin + shift, map: map, alpha: 0.85)
    }

    private func paint(_ clip: CutClip, _ lane: CutLaneKind, top: CGFloat, height h: CGFloat, origin: CGFloat, map: CutMap,
                       alpha: Double = 1, forced: CGFloat = 0) -> CutPaint? {
        let gap: CGFloat = lane == .main ? 0.75 : 0
        let left: CGFloat = origin + CGFloat(clip.start) * map.s + gap
        let full: CGFloat = forced > 0 ? forced : CGFloat(clip.length) * map.s
        let w: CGFloat = full - gap * 2
        guard w > 0, left + w >= 0, left <= map.size.width else { return nil }
        let from: CGFloat = max(left, 0)
        let to: CGFloat = min(left + w, map.size.width)
        let framed = lane == .main || lane == .overlay
        let picture = framed && (clip.kind == 1 || clip.kind == 2) && clip.row != nil
        var made = CutPaint(clip: clip, lane: lane, rect: CGRect(x: left, y: top, width: w, height: h),
                            selected: model.selection.contains(clip.id), alpha: clip.row?.visible == false ? alpha * 0.4 : alpha,
                            floating: forced > 0, picture: picture, origin: origin, keys: caches.keys.get(clip.id, model.keyframes[clip.id]))
        if picture { made.tiles = tiles(clip, left: left, from: from, to: to, side: h, s: map.s) }
        if lane == .audio { listen(&made, from: from, to: to, s: map.s) }
        return made
    }

    /// A onda do pedaço que está na tela.
    private func listen(_ paint: inout CutPaint, from: CGFloat, to: CGFloat, s: CGFloat) {
        guard let row = paint.clip.row, to - from >= 1 else { return }
        let fpb: Double = WaveGrid.framesPerBucket(targetPx: 1.5, pxPerFrame: s)
        let a: Double = max(Double((from - paint.origin) / s), Double(paint.clip.start))
        let b: Double = min(Double((to - paint.origin) / s), Double(paint.clip.end))
        let first: Int64 = WaveGrid.bucketAt(a, fpb)
        let last: Int64 = WaveGrid.bucketAt(b - 1e-6, fpb)
        guard last >= first else { return }
        paint.fpb = fpb
        paint.buckets = first...last
        paint.wave = caches.waves.get(model, clip: row, fpb: fpb, generation: model.status.thumbnailGeneration, first: first, last: last)
    }

    private func tiles(_ clip: CutClip, left: CGFloat, from: CGFloat, to: CGFloat, side: CGFloat, s: CGFloat) -> [CutPaint.Tile] {
        guard let row = clip.row else { return [] }
        let generation: UInt32 = model.status.thumbnailGeneration
        let heightPx = min(max(Int((side * UIScreen.main.scale).rounded()), 16), 192)
        // A chave é o quadro do conteúdo: na trilha principal o clipe anda e a miniatura continua valendo.
        let zero: Int = clip.start - Int(row.offsetFrames)
        let lastFrame: Int = max(clip.start, clip.end - 1)
        var out: [CutPaint.Tile] = []
        var k = max(0, Int(((from - left) / side).rounded(.down)))
        while left + CGFloat(k) * side < to {
            let x: CGFloat = CGFloat(k) * side
            let frame = min(max(clip.start + Int((x / s).rounded()), clip.start), lastFrame)
            if let image = caches.thumbs.get(model, layer: clip.id, bucket: Int32(clamping: frame - zero), timelineFrame: Int32(clamping: frame),
                                             heightPx: heightPx, generation: generation) {
                out.append(CutPaint.Tile(image: image, x: left + x))
            }
            k += 1
        }
        return out
    }
}

/// O desenho de um quadro da linha do tempo, já sem perguntas ao motor.
@MainActor private struct CutScene {
    let map: CutMap
    let playhead: Int
    let markers: [Int]
    let lifted: Bool
    let muted: Bool
    let transitions: Set<Int64>
    var rest: [CutPaint] = []
    var main: [CutPaint] = []
    var ghost: CutPaint?
    var drop: CutDrop?

    var width: CGFloat { map.size.width }
    var height: CGFloat { map.size.height }

    func draw(_ context: GraphicsContext) {
        drawRuler(context)
        // Faixas de baixo: rolam e somem atrás da principal.
        let cut: CGFloat = CutDim.mainBottom + CutDim.gap / 2
        var below = context
        below.clip(to: Path(CGRect(x: 0, y: cut, width: width, height: max(0, height - cut))))
        for row in map.rows { if let hint = row.hint { drawHint(below, row, hint) } }
        for paint in rest { drawClip(below, paint) }
        for paint in main { drawClip(context, paint) }
        drawMute(context)
        if map.zoom > 14 && !lifted { for seam in map.board.seams where !seam.touches(map.primary) { drawSeam(context, seam) } }
        // A moldura e as alças do escolhido ficam por cima de tudo.
        if !lifted, let clip = map.board.find(map.primary) {
            if clip.main { drawSelection(context, clip, top: CutDim.mainTop, h: CutDim.main) }
            else if let row = map.rows.first(where: { $0.has(clip.id) }) { drawSelection(below, clip, top: map.restTop + row.top, h: row.height) }
        }
        drawLift(context)
        drawPlayhead(context)
    }

    // --- Peças ---
    private func line(_ context: GraphicsContext, _ a: CGPoint, _ b: CGPoint, _ color: Color, _ w: CGFloat) {
        var path = Path()
        path.move(to: a)
        path.addLine(to: b)
        context.stroke(path, with: .color(color), style: StrokeStyle(lineWidth: w, lineCap: .round))
    }
    private func box(_ context: GraphicsContext, _ rect: CGRect, _ radius: CGFloat, _ color: Color) {
        context.fill(Path(roundedRect: rect, cornerRadius: radius), with: .color(color))
    }
    private func dot(_ context: GraphicsContext, _ x: CGFloat, _ y: CGFloat, _ r: CGFloat, _ color: Color) {
        context.fill(Path(ellipseIn: CGRect(x: x - r, y: y - r, width: r * 2, height: r * 2)), with: .color(color))
    }
    private func words(_ context: GraphicsContext, _ text: String, _ size: CGFloat, _ weight: Font.Weight,
                       _ color: Color) -> (text: GraphicsContext.ResolvedText, size: CGSize) {
        let styled: Text = Text(text).font(.aurea(size: size, weight: weight)).foregroundColor(color)
        let resolved = context.resolve(styled)
        return (text: resolved, size: resolved.measure(in: CGSize(width: 10_000, height: 100)))
    }

    private func drawRuler(_ context: GraphicsContext) {
        let s = map.s
        let step = max(1, CutModel.rulerStep(Double(s), map.fps, 62))
        let gap: CGFloat = CGFloat(step) * s
        var frame: Int = max(0, Int((-map.origin / gap).rounded(.down)) * step)
        while true {
            let x = map.x(frame)
            if x > width || frame > map.board.end + step * 40 { break }
            let label = words(context, CutModel.rulerLabel(frame, step, map.fps), 10, .regular, AureaColors.subtle)
            context.draw(label.text, at: CGPoint(x: x, y: 5), anchor: .top)
            dot(context, x + gap / 2, 12, 1.2, AureaColors.tickWeak)
            frame += step
        }
        for marker in markers {
            let x = map.x(marker)
            if x >= 0 && x <= width { dot(context, x, CutDim.ruler - 3, 2.6, AureaColors.keyframe) }
        }
    }

    private func drawHint(_ context: GraphicsContext, _ row: CutRow, _ hint: CutLaneKind) {
        let top: CGFloat = map.restTop + row.top
        guard top <= height, top + row.height >= 0 else { return }
        let left: CGFloat = max(map.origin, 10)
        let middle: CGFloat = top + row.height / 2
        box(context, CGRect(x: left, y: top, width: max(width - left + 12, 0), height: row.height), 8, AureaColors.editorRowPill)
        drawCutIcon(context, .plus, at: CGPoint(x: left + 9, y: middle - 8), size: 16, color: AureaColors.muted)
        let label = words(context, AureaText.t(hint == .audio ? "ac_add_audio" : "ac_add_text"), 12.5, .regular, AureaColors.muted)
        context.draw(label.text, at: CGPoint(x: left + 31, y: middle), anchor: .leading)
    }

    private func drawMute(_ context: GraphicsContext) {
        guard map.board.main != nil, map.origin > 0 else { return }
        let side: CGFloat = 40
        let middle: CGFloat = CutDim.mainTop + CutDim.main / 2
        box(context, CGRect(x: map.origin - side - 12, y: middle - side / 2, width: side, height: side), 9, AureaColors.editorRowPill)
        drawCutIcon(context, muted ? .muted : .volume, at: CGPoint(x: map.origin - side / 2 - 22, y: middle - 10), size: 20,
                    color: muted ? AureaColors.accent : AureaColors.muted)
    }

    private func drawSeam(_ context: GraphicsContext, _ seam: CutSeam) {
        let x = map.x(seam.frame)
        guard x >= -20, x <= width + 20 else { return }
        let on = transitions.contains(seam.incoming)
        let half: CGFloat = 9.5
        let middle: CGFloat = CutDim.mainTop + CutDim.main / 2
        box(context, CGRect(x: x - half, y: middle - half, width: half * 2, height: half * 2), 5, on ? AureaColors.accent : Color.white)
        drawCutIcon(context, .transition, at: CGPoint(x: x - 6.5, y: middle - 6.5), size: 13, color: on ? AureaColors.onAccent : Color.black)
    }

    private func drawLift(_ context: GraphicsContext) {
        guard let drop else { return }
        if drop.toMain {
            let x = map.x(drop.start)
            line(context, CGPoint(x: x, y: CutDim.mainTop - 3), CGPoint(x: x, y: CutDim.mainBottom + 3), AureaColors.accent, 3.5)
        }
        if let ghost { drawClip(context, ghost) }
        if !drop.toMain && drop.snapped >= 0 {
            let x = map.x(drop.snapped)
            line(context, CGPoint(x: x, y: CutDim.ruler), CGPoint(x: x, y: height), AureaColors.accent, 1.5)
        }
    }

    private func drawPlayhead(_ context: GraphicsContext) {
        let x: CGFloat = width / 2
        line(context, CGPoint(x: x, y: 3), CGPoint(x: x, y: height), Color.black.opacity(0.45), 4)
        line(context, CGPoint(x: x, y: 3), CGPoint(x: x, y: height), Color.white, 2)
    }

    // --- Clipe ---
    private func drawClip(_ context: GraphicsContext, _ paint: CutPaint) {
        let rect = paint.rect
        let shape = Path(roundedRect: rect, cornerRadius: min(7, rect.width / 2))
        // Miniatura ainda carregando fica cinza: a cor da faixa piscaria no meio da tira.
        let base: Color = paint.picture ? AureaColors.chip : laneColor(paint.lane)
        context.fill(shape, with: .color(base.opacity(paint.alpha)))
        var inside = context
        inside.clip(to: shape)
        if paint.picture {
            var images = inside
            images.opacity = paint.alpha
            for tile in paint.tiles { drawTile(images, tile, rect) }
            if paint.clip.row?.muted == true && paint.clip.row?.hasSound == true && rect.width > 30 {
                drawCutIcon(inside, .muted, at: CGPoint(x: max(rect.minX, 0) + 5, y: rect.maxY - 17), size: 13, color: Color.white.opacity(paint.alpha))
            }
        } else {
            drawWave(inside, paint)
            drawName(inside, paint)
        }
        drawKeys(inside, paint)
        if paint.selected && paint.floating { context.stroke(shape, with: .color(Color.white), lineWidth: 2) }
    }

    /// Um quadro da tira: quadrado, cortado do meio da miniatura.
    private func drawTile(_ context: GraphicsContext, _ tile: CutPaint.Tile, _ rect: CGRect) {
        let side = rect.height
        let size = tile.image.size
        guard size.width > 0, size.height > 0 else { return }
        let k: CGFloat = max((side + 1) / size.width, side / size.height)
        let w: CGFloat = size.width * k
        let h: CGFloat = size.height * k
        var cell = context
        cell.clip(to: Path(CGRect(x: tile.x, y: rect.minY, width: side + 1, height: side)))
        cell.draw(Image(uiImage: tile.image), in: CGRect(x: tile.x + (side - w) / 2, y: rect.minY + (side - h) / 2, width: w, height: h))
    }

    /// A onda ocupa os 80% de baixo; o nome fica em cima.
    private func drawWave(_ context: GraphicsContext, _ paint: CutPaint) {
        guard let wave = paint.wave, let buckets = paint.buckets else { return }
        let room: CGFloat = paint.rect.height * 0.8
        let middle: CGFloat = paint.rect.maxY - room / 2
        let step: CGFloat = CGFloat(paint.fpb) * map.s
        var path = Path()
        for b in buckets {
            let v = CGFloat(wave.at(b)) / 255
            if v <= 0 { continue }
            let x: CGFloat = paint.origin + (CGFloat(b) + 0.5) * step
            let half: CGFloat = v * room / 2 * 0.92
            path.move(to: CGPoint(x: x, y: middle - half))
            path.addLine(to: CGPoint(x: x, y: middle + half))
        }
        let strength: Double = paint.clip.row?.muted == true ? 0.18 : 0.42
        context.stroke(path, with: .color(Color.white.opacity(strength * paint.alpha)), lineWidth: max(1, step * 0.72))
    }

    /// Ícone e nome, sempre à vista enquanto o clipe estiver na tela.
    private func drawName(_ context: GraphicsContext, _ paint: CutPaint) {
        let rect = paint.rect
        let at: CGFloat = max(rect.minX, 0) + 7
        let to: CGFloat = min(rect.maxX, width)
        guard to - at > 22 else { return }
        let side: CGFloat = min(15, rect.height * 0.5)
        let y: CGFloat = paint.lane == .audio ? rect.minY + 4 : rect.minY + (rect.height - side) / 2
        drawCutIcon(context, laneIcon(paint.clip, paint.lane), at: CGPoint(x: at, y: y), size: side, color: Color.white.opacity(0.9 * paint.alpha))
        let room: CGFloat = to - at - side - 10
        guard room > 10 else { return }
        let name = words(context, paint.clip.row?.name ?? "", 11.5, .medium, Color.white.opacity(0.95 * paint.alpha))
        context.draw(name.text, in: CGRect(x: at + side + 5, y: y + (side - name.size.height) / 2, width: room, height: name.size.height))
    }

    /// Keyframes: um losango por instante.
    private func drawKeys(_ context: GraphicsContext, _ paint: CutPaint) {
        let shift: Int = paint.clip.start - Int(paint.clip.row?.offsetFrames ?? 0)
        let r: CGFloat = paint.selected ? 5.5 : 3.8
        let y = paint.rect.midY
        let from: CGFloat = max(paint.rect.minX - 6, 0)
        let to: CGFloat = min(paint.rect.maxX + 6, width)
        var lastX: CGFloat = -1000
        for key in paint.keys {
            let frame: Int = Int(key.time) + shift
            let x: CGFloat = paint.origin + CGFloat(frame) * map.s
            if x < from || x > to || x - lastX < 2 { continue }
            lastX = x
            var diamond = Path()
            diamond.addLines([CGPoint(x: x, y: y - r), CGPoint(x: x + r, y: y), CGPoint(x: x, y: y + r), CGPoint(x: x - r, y: y)])
            diamond.closeSubpath()
            context.fill(diamond, with: .color(frame == playhead ? AureaColors.accent : Color.white))
            context.stroke(diamond, with: .color(Color.black.opacity(0.55)), lineWidth: 1)
        }
    }

    private func drawSelection(_ context: GraphicsContext, _ clip: CutClip, top: CGFloat, h: CGFloat) {
        let left: CGFloat = map.x(clip.start)
        let right: CGFloat = map.x(clip.end)
        guard right >= -30, left <= width + 30 else { return }
        let w: CGFloat = max(0, right - left)
        context.fill(Path(CGRect(x: left, y: top, width: w, height: 2)), with: .color(Color.white))
        context.fill(Path(CGRect(x: left, y: top + h - 2, width: w, height: 2)), with: .color(Color.white))
        if clip.row?.locked == true {
            context.stroke(Path(roundedRect: CGRect(x: left, y: top, width: w, height: h), cornerRadius: 7), with: .color(Color.white), lineWidth: 2)
        } else {
            drawHandle(context, CGRect(x: left - CutDim.handle, y: top, width: CutDim.handle + 0.5, height: h), [.topLeft, .bottomLeft])
            drawHandle(context, CGRect(x: right - 0.5, y: top, width: CutDim.handle + 0.5, height: h), [.topRight, .bottomRight])
        }
        guard clip.main, w > 54 else { return }
        let label = words(context, CutModel.seconds(clip.length, map.fps), 10, .semibold, Color.white)
        let x: CGFloat = max(left, 0) + 5
        box(context, CGRect(x: x, y: top + 5, width: label.size.width + 8, height: label.size.height + 2), 4, Color.black.opacity(0.55))
        context.draw(label.text, at: CGPoint(x: x + 4, y: top + 6), anchor: .topLeading)
    }

    private func drawHandle(_ context: GraphicsContext, _ rect: CGRect, _ corners: UIRectCorner) {
        let shape = UIBezierPath(roundedRect: rect, byRoundingCorners: corners, cornerRadii: CGSize(width: 5, height: 5))
        context.fill(Path(shape.cgPath), with: .color(Color.white))
        let bar: CGFloat = min(14, rect.height * 0.45)
        line(context, CGPoint(x: rect.midX, y: rect.midY - bar / 2), CGPoint(x: rect.midX, y: rect.midY + bar / 2), Color.black.opacity(0.75), 2.2)
    }
}
