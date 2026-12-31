// =============================================================================
//  Aurea / platform / ios / app / CutStage.swift
//
//  AUREACUT · a prévia. Um dedo move, dois dedos aumentam e giram, e os quatro
//  cantos do elemento escolhido trazem as ações: apagar, editar, duplicar e
//  girar com escala. Tudo passa pelo motor num passo de desfazer.
//  Par do cut/CutStage.kt.
// =============================================================================
import SwiftUI
import UIKit

private enum CutGrip: Int, CaseIterable {
    /// O valor é o canto: 0 cima-esquerda, 1 cima-direita, 2 baixo-direita, 3 baixo-esquerda.
    case delete = 0, edit = 1, turn = 2, copy = 3
    var icon: CutIcon {
        switch self {
        case .delete: return .close
        case .edit: return .edit
        case .turn: return .rotate
        case .copy: return .copy
        }
    }
}

private let gripRadius: CGFloat = 13

private func - (a: CGPoint, b: CGPoint) -> CGPoint { CGPoint(x: a.x - b.x, y: a.y - b.y) }
private func + (a: CGPoint, b: CGPoint) -> CGPoint { CGPoint(x: a.x + b.x, y: a.y + b.y) }
private func * (a: CGPoint, k: CGFloat) -> CGPoint { CGPoint(x: a.x * k, y: a.y * k) }

/// Px da composição ↔ pontos da tela, com a prévia encaixada (o AUREACUT não amplia a vista).
private struct CutStageMap {
    let size: CGSize
    let comp: CGSize
    let fit: CGFloat
    let origin: CGPoint
    var valid: Bool { size.width > 1 && size.height > 1 && fit > 0 }

    init(size: CGSize, comp: CGSize) {
        self.size = size
        self.comp = comp
        let placed = StageZoomMath.fit(size: size, composition: comp, zoom: 1, pan: .zero)
        fit = placed.scale
        origin = placed.origin
    }
    func screen(_ x: CGFloat, _ y: CGFloat) -> CGPoint { CGPoint(x: origin.x + x * fit, y: origin.y + y * fit) }
    func composition(_ p: CGPoint) -> CGPoint { CGPoint(x: (p.x - origin.x) / fit, y: (p.y - origin.y) / fit) }
}

/// O elemento escolhido como a prévia precisa dele.
private struct CutBody {
    let id: Int64
    /// Quatro cantos na composição (x, y).
    let corners: [CGPoint]
    let position: CGPoint
    let scale: CGPoint
    let turn: Float
    let size: CGSize
    /// Pai → composição: a b c d tx ty.
    let affine: [CGFloat]

    init?(_ d: [String: Any], id: Int64) {
        let raw = StageGeom.floats(d["corners"])
        guard StageGeom.hasWorldCorners(d), raw.count == 8 else { return nil }
        let p = StageGeom.floats(d["position"])
        let s = StageGeom.floats(d["scale"])
        let r = StageGeom.floats(d["rotation"])
        guard p.count > 1, s.count > 1 else { return nil }
        self.id = id
        corners = [0, 1, 2, 3].map { (k: Int) -> CGPoint in CGPoint(x: CGFloat(raw[k * 2]), y: CGFloat(raw[k * 2 + 1])) }
        position = CGPoint(x: CGFloat(p[0]), y: CGFloat(p[1]))
        scale = CGPoint(x: CGFloat(s[0]), y: CGFloat(s[1]))
        turn = r.count > 2 ? r[2] : 0
        size = CGSize(width: CGFloat(max(1, StageGeom.width(d))), height: CGFloat(max(1, StageGeom.height(d))))
        let a = StageGeom.floats(d["parentAffine"]).map { CGFloat($0) }
        affine = a.count == 6 ? a : [1, 0, 0, 1, 0, 0]
    }

    func toComposition(_ p: CGPoint) -> CGPoint {
        let x: CGFloat = affine[0] * p.x + affine[2] * p.y + affine[4]
        let y: CGFloat = affine[1] * p.x + affine[3] * p.y + affine[5]
        return CGPoint(x: x, y: y)
    }
    func toParent(_ p: CGPoint) -> CGPoint {
        let det: CGFloat = affine[0] * affine[3] - affine[1] * affine[2]
        guard abs(det) > 1e-9 else { return p }
        let x: CGFloat = p.x - affine[4]
        let y: CGFloat = p.y - affine[5]
        let px: CGFloat = (affine[3] * x - affine[2] * y) / det
        let py: CGFloat = (affine[0] * y - affine[1] * x) / det
        return CGPoint(x: px, y: py)
    }

    /// O canto do elemento, sem deixar o botão sair da tela nem encostar no vizinho num elemento pequeno.
    func grip(_ grip: CutGrip, _ m: CutStageMap) -> CGPoint {
        let points: [CGPoint] = corners.map { m.screen($0.x, $0.y) }
        let sum: CGPoint = points.reduce(CGPoint.zero) { (p: CGPoint, q: CGPoint) -> CGPoint in p + q }
        let c: CGPoint = sum * 0.25
        let k = grip.rawValue
        var p = points[k]
        let far: CGFloat = hypot(p.x - c.x, p.y - c.y)
        let least: CGFloat = 30
        if far < least {
            if far < 1 {
                let side = CGPoint(x: k == 0 || k == 3 ? -least : least, y: k < 2 ? -least : least)
                p = c + side * 0.72
            } else {
                p = c + (p - c) * (least / far)
            }
        }
        // Um pouco para fora do canto, para não cobrir um texto pequeno.
        let out = p - c
        let away: CGFloat = hypot(out.x, out.y)
        if away > 1 { p = p + out * (9 / away) }
        let r: CGFloat = gripRadius + 3
        return CGPoint(x: min(max(p.x, r), max(m.size.width - r, r)), y: min(max(p.y, r), max(m.size.height - r, r)))
    }
}

/// Quem se mexe na prévia: imagem, texto, forma; som e efeito não têm corpo.
@MainActor private func cutBody(_ model: AureaModel, _ board: CutBoard) -> CutBody? {
    guard let id = model.primarySelection, let clip = board.find(id), !clip.adjustment, clip.row?.locked != true,
          clip.has(Int(model.status.playhead)), ![3, 7, 8, 9].contains(clip.kind) else { return nil }
    return CutBody(model.detail, id: id)
}

/// Com o painel de máscara aberto, os dedos mexem na máscara, não no clipe.
@MainActor private func cutMask(_ model: AureaModel, _ state: CutState) -> MaskItem? { state.panel == .mask ? model.masks.last : nil }

@MainActor private func cutGrips(_ id: Int64, _ board: CutBoard, _ mask: MaskItem?) -> [CutGrip] {
    guard let clip = board.find(id), !clip.main, mask == nil else { return [] }
    // O lápis só serve para texto.
    return clip.kind == 4 ? CutGrip.allCases : [.delete, .turn, .copy]
}

/// Tela ↔ espaço do clipe, pelos cantos que o motor deu.
private struct CutClipPlane {
    private let o: CGPoint
    private let u: CGPoint
    private let v: CGPoint
    private let det: CGFloat

    init(_ body: CutBody, _ m: CutStageMap) {
        let p: [CGPoint] = body.corners.map { m.screen($0.x, $0.y) }
        o = p[0]
        u = (p[1] - p[0]) * (1 / body.size.width)
        v = (p[3] - p[0]) * (1 / body.size.height)
        det = u.x * v.y - u.y * v.x
    }
    var valid: Bool { abs(det) > 1e-9 }
    func screen(_ x: CGFloat, _ y: CGFloat) -> CGPoint { o + u * x + v * y }
    func local(_ p: CGPoint) -> CGPoint {
        let q = p - o
        let x: CGFloat = (q.x * v.y - q.y * v.x) / det
        let y: CGFloat = (u.x * q.y - u.y * q.x) / det
        return CGPoint(x: x, y: y)
    }
}

/// Leva (a0, b0) a (a1, b1) sem deformar; sem segundo dedo é só deslocar. [a b c d tx ty].
private func cutPinch(_ a0: CGPoint, _ b0: CGPoint?, _ a1: CGPoint, _ b1: CGPoint?) -> [CGFloat] {
    guard let b0, let b1 else { return [1, 0, 0, 1, a1.x - a0.x, a1.y - a0.y] }
    let p = b0 - a0
    let q = b1 - a1
    let n: CGFloat = max(p.x * p.x + p.y * p.y, 1e-3)
    let c: CGFloat = (p.x * q.x + p.y * q.y) / n
    let s: CGFloat = (p.x * q.y - p.y * q.x) / n
    let tx: CGFloat = a1.x - (c * a0.x - s * a0.y)
    let ty: CGFloat = a1.y - (s * a0.x + c * a0.y)
    return [c, s, -s, c, tx, ty]
}

@MainActor struct CutStage: View {
    @EnvironmentObject private var model: AureaModel
    @EnvironmentObject private var state: CutState
    let board: CutBoard
    let onEditText: () -> Void

    private var comp: CGSize { CGSize(width: CGFloat(model.compositionWidth), height: CGFloat(model.compositionHeight)) }

    var body: some View {
        GeometryReader { geometry in
            let map = CutStageMap(size: geometry.size, comp: comp)
            ZStack {
                CutSurface()
                CutStageMarks(clock: model.playheadClock, board: board, map: map).allowsHitTesting(false)
                CutStagePad(model: model, state: state, board: board, map: map, onEditText: onEditText)
                    .accessibilityElement()
                    .accessibilityLabel(AureaText.t("ac_preview"))
                    .accessibilityAction { model.playPause() }
                    .accessibilityIdentifier("cut.stage")
            }
        }
        .background(AureaColors.editorCanvas)
        .clipped()
        .keepLtr()
        .onAppear { StageViewZoom.shared.reset(engine: model.engine) }
    }
}

/// Só a superfície do motor: os gestos do AUREACUT ficam na camada de cima.
private struct CutSurface: UIViewRepresentable {
    @EnvironmentObject private var model: AureaModel

    func makeUIView(context: Context) -> MetalPreviewView {
        let view = MetalPreviewView()
        view.isUserInteractionEnabled = false
        apply(view)
        return view
    }
    func updateUIView(_ view: MetalPreviewView, context: Context) { apply(view) }
    static func dismantleUIView(_ view: MetalPreviewView, coordinator: ()) {
        view.isPaused = true
        view.engine = nil
    }
    @MainActor private func apply(_ view: MetalPreviewView) {
        view.device = model.device
        view.engine = model.engine
        view.isPaused = model.status.playing == 0
    }
}

/// A moldura, os quatro botões e as guias de centro.
@MainActor private struct CutStageMarks: View {
    @EnvironmentObject private var model: AureaModel
    @EnvironmentObject private var state: CutState
    @ObservedObject var clock: PlayheadClock
    let board: CutBoard
    let map: CutStageMap

    var body: some View {
        let playing = model.status.playing != 0
        let target: CutBody? = playing ? nil : cutBody(model, board)
        let mask: MaskItem? = cutMask(model, state)
        let grips: [CutGrip] = target.map { cutGrips($0.id, board, mask) } ?? []
        let maskBox: MaskBox? = mask.flatMap { MaskBox.of($0) }
        let guideX = state.guideX
        let guideY = state.guideY
        let m = map
        Canvas { context, _ in
            guard m.valid else { return }
            if let guideX { Self.line(context, m.screen(guideX, 0), m.screen(guideX, m.comp.height)) }
            if let guideY { Self.line(context, m.screen(0, guideY), m.screen(m.comp.width, guideY)) }
            guard let target else { return }
            var frame = Path()
            frame.addLines(target.corners.map { m.screen($0.x, $0.y) })
            frame.closeSubpath()
            context.stroke(frame, with: .color(Color.black.opacity(0.35)), style: StrokeStyle(lineWidth: 3.2, lineJoin: .round))
            context.stroke(frame, with: .color(Color.white), style: StrokeStyle(lineWidth: 1.6, lineJoin: .round))
            if let maskBox { Self.outline(context, maskBox, CutClipPlane(target, m)) }
            for grip in grips { Self.button(context, grip, target.grip(grip, m)) }
        }
        .accessibilityHidden(true)
    }

    private static func line(_ context: GraphicsContext, _ a: CGPoint, _ b: CGPoint) {
        var path = Path()
        path.move(to: a)
        path.addLine(to: b)
        context.stroke(path, with: .color(AureaColors.accent), lineWidth: 1.5)
    }

    private static func outline(_ context: GraphicsContext, _ box: MaskBox, _ plane: CutClipPlane) {
        let l = CGFloat(box.left), t = CGFloat(box.top)
        let r: CGFloat = l + CGFloat(box.width)
        let b: CGFloat = t + CGFloat(box.height)
        var path = Path()
        path.addLines([plane.screen(l, t), plane.screen(r, t), plane.screen(r, b), plane.screen(l, b)])
        path.closeSubpath()
        context.stroke(path, with: .color(AureaColors.accent), style: StrokeStyle(lineWidth: 1.6, lineJoin: .round))
    }

    private static func disc(_ at: CGPoint, _ r: CGFloat) -> Path {
        Path(ellipseIn: CGRect(x: at.x - r, y: at.y - r, width: r * 2, height: r * 2))
    }

    private static func button(_ context: GraphicsContext, _ grip: CutGrip, _ at: CGPoint) {
        let r = gripRadius
        context.fill(disc(at, r + 1.5), with: .color(Color.black.opacity(0.35)))
        context.fill(disc(at, r), with: .color(Color.white))
        let corner = CGPoint(x: at.x - r * 0.62, y: at.y - r * 0.62)
        drawCutIcon(context, grip.icon, at: corner, size: r * 1.24, color: grip == .delete ? AureaColors.danger : Color.black)
    }
}

/// Os dedos na prévia.
private struct CutStagePad: UIViewRepresentable {
    let model: AureaModel
    let state: CutState
    let board: CutBoard
    let map: CutStageMap
    let onEditText: () -> Void

    func makeCoordinator() -> Coordinator { Coordinator(self) }

    func makeUIView(context: Context) -> UIView {
        let view = UIView()
        view.backgroundColor = .clear
        view.isMultipleTouchEnabled = true
        let touches = StageTouchRecognizer(target: nil, action: nil)
        touches.onEvent = { [weak coordinator = context.coordinator] points, cancelled in
            coordinator?.event(points, cancelled: cancelled)
        }
        view.addGestureRecognizer(touches)
        return view
    }

    func updateUIView(_ view: UIView, context: Context) { context.coordinator.pad = self }

    static func dismantleUIView(_ view: UIView, coordinator: Coordinator) {
        // Publicar no meio do desmonte reentra o SwiftUI: o gesto fecha na próxima volta.
        DispatchQueue.main.async { coordinator.finish() }
    }

    @MainActor final class Coordinator {
        var pad: CutStagePad
        private var down: CGPoint?
        private var grip: CutGrip?
        private var target: CutBody?
        private var drag: CutStageDrag?
        private var pinch = false
        private var moved = false
        init(_ pad: CutStagePad) { self.pad = pad }

        private var model: AureaModel { pad.model }
        private static let slop: CGFloat = 8

        func finish() {
            drag?.finish()
            drag = nil
            down = nil
            if pad.state.guideX != nil { pad.state.guideX = nil }
            if pad.state.guideY != nil { pad.state.guideY = nil }
        }

        func event(_ points: [StageTouchPoint], cancelled: Bool) {
            if cancelled { finish(); return }
            let pressed: [CGPoint] = points.filter(\.pressed).map(\.position)
            guard let first = pressed.first else {
                let start = down
                let dragged = drag != nil
                finish()
                if let start, !dragged, !moved { tap(start) }
                return
            }
            guard pad.map.valid else { return }
            if down == nil { begin(first) }
            guard let down else { return }
            let second: CGPoint? = pressed.count > 1 ? pressed[1] : nil
            if !moved && second == nil && hypot(first.x - down.x, first.y - down.y) < Self.slop { return }
            moved = true
            move(first, second, down)
        }

        private func begin(_ p: CGPoint) {
            down = p
            moved = false
            pinch = false
            grip = nil
            target = cutBody(model, pad.board)
            guard let target else { return }
            grip = cutGrips(target.id, pad.board, cutMask(model, pad.state)).first { g in
                let at = target.grip(g, pad.map)
                return hypot(at.x - p.x, at.y - p.y) < 24
            }
        }

        private func move(_ first: CGPoint, _ second: CGPoint?, _ down: CGPoint) {
            if drag == nil {
                // Arrastar um elemento que ainda não estava escolhido escolhe antes.
                if target == nil && second == nil, let hit = hitAt(down) {
                    model.select(layerId: hit, openOptions: false)
                    target = cutBody(model, pad.board)
                }
                guard let target else { return }
                if model.status.playing != 0 { model.pause() }
                let started = CutStageDrag(model: model, state: pad.state, map: pad.map, base: target, turn: grip == .turn,
                                           mask: cutMask(model, pad.state)?.id)
                started.begin(first, second)
                drag = started
                pinch = second != nil
            } else if pinch != (second != nil) {
                drag?.begin(first, second)
                pinch = second != nil
            }
            drag?.move(first, second)
        }

        private func tap(_ p: CGPoint) {
            switch grip {
            case .delete: if let target { model.cutDelete(target.id, ripple: false) }
            case .edit: pad.onEditText()
            case .copy: if let target { model.cutDuplicate(target.id) }
            default:
                guard let hit = hitAt(p) else {
                    leaveForSelection(model, pad.state)
                    model.clearSelection()
                    return
                }
                if hit != model.primarySelection {
                    leaveForSelection(model, pad.state)
                    model.select(layerId: hit, openOptions: false)
                } else if pad.board.find(hit)?.kind == 4 {
                    pad.onEditText()
                }
            }
        }

        /// O elemento de cima no ponto (primeiro justo, depois com folga para o dedo).
        private func hitAt(_ p: CGPoint) -> Int64? {
            guard pad.map.valid else { return nil }
            var only: [Int64] = []
            for lane in pad.board.lanes where lane.kind != .audio && lane.kind != .effect { only += lane.clips.map(\.id) }
            guard !only.isEmpty else { return nil }
            let at = pad.map.composition(p)
            let fit = Float(pad.map.fit)
            let frame = Int32(clamping: model.status.playhead)
            let count = UInt32(only.count)
            var found: Int64 = 0
            let ok: Bool = only.withUnsafeBufferPointer { list in
                model.engine.hitTestLayers(x: Float(at.x), y: Float(at.y), slack: 6 / fit, fallbackSlack: 22 / fit,
                                           frame: frame, flags: 0, only: list.baseAddress, onlyCount: count, result: &found)
            }
            return ok && found != 0 ? found : nil
        }
    }
}

/// Trocar de clipe com um painel dele aberto fecha o painel.
@MainActor func leaveForSelection(_ model: AureaModel, _ state: CutState) {
    guard state.panel != nil else { return }
    leavePanel(model, state)
    state.closeAll()
}

/// Um arrasto na prévia: posição, escala e giro a partir do quadro em que o gesto começou.
@MainActor private final class CutStageDrag {
    private let model: AureaModel
    private let state: CutState
    private let map: CutStageMap
    private var base: CutBody
    private let turn: Bool
    /// A máscara que o gesto move e os pontos dela quando os dedos encostaram.
    private let mask: UInt32?
    private var path: [Float] = []
    private var a = CGPoint.zero
    private var b: CGPoint?
    private var center = CGPoint.zero
    private var open = false
    private var recorded = false
    private var caughtX = false, caughtY = false, caughtTurn = false
    private let tick = UISelectionFeedbackGenerator()

    init(model: AureaModel, state: CutState, map: CutStageMap, base: CutBody, turn: Bool, mask: UInt32?) {
        self.model = model
        self.state = state
        self.map = map
        self.base = base
        self.turn = turn
        self.mask = mask
    }

    func begin(_ first: CGPoint, _ second: CGPoint?) {
        if model.primarySelection == base.id, let fresh = CutBody(model.detail, id: base.id) { base = fresh }
        a = first
        b = second
        let c = base.toComposition(base.position)
        center = map.screen(c.x, c.y)
        path = maskItem?.points ?? []
        if !open { open = true; model.beginGesture(mask != nil ? "máscara" : "mover na prévia") }
    }

    private var maskItem: MaskItem? { mask.flatMap { id in model.masks.first { $0.id == id } } }

    /// Sempre dos pontos do começo do gesto: o arredondamento não se acumula.
    private func moveMask(_ first: CGPoint, _ second: CGPoint?) {
        let plane = CutClipPlane(base, map)
        guard plane.valid, let item = maskItem, path.count >= 6 else { return }
        let b0: CGPoint? = b.map { plane.local($0) }
        let b1: CGPoint? = second.map { plane.local($0) }
        let m: [Float] = cutPinch(plane.local(a), b0, plane.local(first), b1).map { Float($0) }
        guard m.allSatisfy(\.isFinite) else { return }
        var next = path
        // Seis floats por ponto: posição e as duas tangentes, que só giram e escalam.
        for i in stride(from: 0, to: next.count - 5, by: 6) {
            for part in stride(from: 0, to: 6, by: 2) {
                let x: Float = path[i + part]
                let y: Float = path[i + part + 1]
                let tx: Float = part == 0 ? m[4] : 0
                let ty: Float = part == 0 ? m[5] : 0
                next[i + part] = m[0] * x + m[2] * y + tx
                next[i + part + 1] = m[1] * x + m[3] * y + ty
            }
        }
        // Só o primeiro passo do gesto grava o desfazer.
        let points: [NSNumber] = next.map { NSNumber(value: $0) }
        if model.engine.setMaskPath(base.id, mask: item.id, points: points, closed: item.closed, undo: !recorded) { recorded = true }
        model.refreshMasks()
    }

    func move(_ first: CGPoint, _ second: CGPoint?) {
        if mask != nil { moveMask(first, second); return }
        if turn && second == nil {
            spin(a - center, first - center)
        } else if let second, let from = b {
            spin(from - a, second - first)
            let to: CGPoint = (first + second) * 0.5
            let was: CGPoint = (a + from) * 0.5
            place(to - was)
        } else {
            place(first - a)
        }
    }

    private func spin(_ old: CGPoint, _ new: CGPoint) {
        let r0: CGFloat = max(8, hypot(old.x, old.y))
        let k: CGFloat = min(max(hypot(new.x, new.y) / r0, 0.02), 50)
        let turned: CGFloat = atan2(new.y, new.x) - atan2(old.y, old.x)
        var angle = Float(turned * 180 / .pi)
        if angle > 180 { angle -= 360 }
        if angle < -180 { angle += 360 }
        var z: Float = base.turn + angle
        let straight: Float = (z / 90).rounded() * 90
        let near = abs(z - straight) < 3
        if near {
            if !caughtTurn { tick.selectionChanged() }
            z = straight
        }
        caughtTurn = near
        model.setTransform2(3, Float(base.scale.x * k), 4, Float(base.scale.y * k), layer: base.id)
        model.setTransform(8, value: z, layer: base.id)
    }

    private func place(_ delta: CGPoint) {
        let origin = base.toComposition(base.position)
        var x: CGFloat = origin.x + delta.x / map.fit
        var y: CGFloat = origin.y + delta.y / map.fit
        // Encosta no centro do vídeo pelo meio do elemento, não pela âncora.
        let sum: CGPoint = base.corners.reduce(CGPoint.zero) { (p: CGPoint, q: CGPoint) -> CGPoint in p + q }
        let mid: CGPoint = sum * 0.25 - origin
        let reach: CGFloat = 7 / map.fit
        let gx: CGFloat = map.comp.width / 2
        let gy: CGFloat = map.comp.height / 2
        let onX = model.snapping && abs(x + mid.x - gx) < reach
        let onY = model.snapping && abs(y + mid.y - gy) < reach
        if onX { x = gx - mid.x }
        if onY { y = gy - mid.y }
        if (onX && !caughtX) || (onY && !caughtY) { tick.selectionChanged() }
        caughtX = onX
        caughtY = onY
        let guideX: CGFloat? = onX ? gx : nil
        let guideY: CGFloat? = onY ? gy : nil
        if state.guideX != guideX { state.guideX = guideX }
        if state.guideY != guideY { state.guideY = guideY }
        let p = base.toParent(CGPoint(x: x, y: y))
        model.setTransform2(0, Float(p.x), 1, Float(p.y), layer: base.id)
    }

    func finish() {
        guard open else { return }
        open = false
        model.endGesture()
        if mask != nil { model.refreshMasks() }
    }
}
