import SwiftUI
import UIKit
import simd

/// Girar do gizmo 3D — par do TrackballStage.kt. Três arcos brancos finos no
/// pivô, perpendiculares aos eixos LOCAIS X/Y/Z (só a metade da frente), com um
/// pontinho para pegar e a letra. Por dentro o giro é livre e, em ×1,25 do raio,
/// em volta da vista (o anel de fora só aparece enquanto é usado). Toda a conta
/// (orientação na vista, toque, arrasto e Euler sem salto em ±180°) é do motor
/// (core/Trackball.hpp); aqui só se desenha e se repassa o dedo.
@MainActor enum TrackballOverlay {
    /// Raio dos arcos na tela (o giro em volta da vista fica em ×1,25 = trackball::kViewRingScale).
    static let radius: CGFloat = 62
    static let viewRingScale: CGFloat = 1.25
    /// Parte agarrada agora (−1 = nenhuma), quanto girou (graus) e onde o pontinho estava no arco (radianos).
    static var activePart = -1
    static var degrees: Float = 0
    static var seat: Float = 0

    /// Ferramenta Girar numa camada 3D (sem parte de forma 3D escolhida).
    static func active(_ model: AureaModel) -> Bool {
        guard model.gizmoTool == 1, model.selection.count == 1, let id = model.primarySelection else { return false }
        if model.sceneEditor && model.sceneSelectOnly { return false }   // Selecionar: sem gizmo
        if Shape3DState.shared.part(model) >= 0 { return false }
        return !model.engine.gizmo(id, length: ShellStageGeometry.gizmoLength).isEmpty
    }

    /// 23 números do motor: origem (2), eixos na vista A (9), frame F (9), Rotação XYZ (3).
    static func data(_ model: AureaModel) -> [Float]? {
        guard active(model), let id = model.primarySelection else { return nil }
        let t = model.engine.trackball(id).map(\.floatValue)
        return t.count == 23 ? t : nil
    }

    private static let steps = 96

    /// Ponto do arco no ângulo [a] (raio 1, vista: x, y para baixo, z para dentro). [t] é o de `data`.
    private static func ringPoint(_ t: [Float], _ ring: Int, _ a: Float) -> SIMD3<Float> {
        let u = 2 + ((ring + 1) % 3) * 3, v = 2 + ((ring + 2) % 3) * 3
        let ca = cos(a), sa = sin(a)
        return SIMD3(ca * t[u] + sa * t[v], ca * t[u + 1] + sa * t[v + 1], ca * t[u + 2] + sa * t[v + 2])
    }

    /// Onde fica o pontinho de cada arco: na metade da frente, o ponto mais longe do
    /// centro e longe dos outros pontinhos; no empate (arco de frente para a câmera),
    /// o lado de cima à direita. Ângulos em radianos.
    static func seats(_ t: [Float]) -> [Float] {
        var seats: [Float] = [0, 0, 0]
        var placed: [SIMD2<Float>] = []
        for ring in 0..<3 {
            var best = -Float.greatestFiniteMagnitude
            var at = SIMD2<Float>(0, -1)
            for i in 0..<steps {
                let a = Float(i) * 2 * .pi / Float(steps)
                let p = ringPoint(t, ring, a)
                if p.z > 0.05 { continue }
                let q = SIMD2(p.x, p.y)
                var score: Float = simd_length(q) + 0.06 * (q.x - q.y)
                if p.z > -0.25 { score -= 1 }   // de perfil na ponta do arco: só se não houver outro lugar
                if placed.contains(where: { simd_distance($0, q) < 0.5 }) { score -= 100 }
                if score > best { best = score; at = q; seats[ring] = a }
            }
            placed.append(at)
        }
        return seats
    }

    /// A metade da frente do arco num traço só (sem emendas, para a transparência não somar).
    private static func frontArc(_ t: [Float], _ ring: Int, _ at: (Int, Float) -> CGPoint) -> Path {
        let step = 2 * Float.pi / Float(steps)
        func front(_ i: Int) -> Bool { ringPoint(t, ring, Float(i) * step).z <= 0 }
        var path = Path()
        // Começa onde a frente começa; arco todo de frente (plano da tela) fecha a volta.
        let start = (0..<steps).first { front($0) && !front(($0 + steps - 1) % steps) }
        if start == nil && !front(0) { return path }
        for i in 0...steps {
            let k = (start ?? 0) + i
            if start != nil && !front(k % steps) { break }
            let q = at(ring, Float(k) * step)
            if i == 0 { path.move(to: q) } else { path.addLine(to: q) }
        }
        return path
    }

    /// Desenha os arcos do Girar. Falso = não há (a ferramenta usa o desenho antigo).
    static func draw(_ context: inout GraphicsContext, model: AureaModel, screen: (Float, Float) -> CGPoint) -> Bool {
        guard let t = data(model) else { return false }
        let c = screen(t[0], t[1]), r = radius, active = activePart
        let tag = active >= 0 ? "\(Int(degrees.rounded()))°" : ""
        func at(_ ring: Int, _ a: Float) -> CGPoint {
            let p = ringPoint(t, ring, a)
            return CGPoint(x: c.x + r * CGFloat(p.x), y: c.y + r * CGFloat(p.y))
        }
        if active == 3 {
            let rv = r * viewRingScale
            GizmoOverlay.stroke(&context, Path(ellipseIn: CGRect(x: c.x - rv, y: c.y - rv, width: rv * 2, height: rv * 2)), 1, GizmoOverlay.thick)
            GizmoOverlay.word(&context, tag, GizmoOverlay.tagPoint(CGPoint(x: c.x, y: c.y - rv)))
            GizmoOverlay.center(&context, c)
            return true
        }
        let free = seats(t)
        for ring in 0..<3 {
            let on = active == ring
            if (0...2).contains(active) && !on { continue }   // em uso: só o arco agarrado
            let seatNow = on ? seat : free[ring]
            if on {
                // O pontinho anda com o objeto; a fatia vai de onde ele saiu até onde está.
                let sweep = min(2 * .pi, max(-2 * .pi, degrees * .pi / 180))
                var wedge = Path()
                wedge.move(to: c)
                for i in 0...48 { wedge.addLine(to: at(ring, seatNow - sweep * (1 - Float(i) / 48))) }
                wedge.closeSubpath()
                context.fill(wedge, with: .color(AureaSkin.brand.opacity(0.22)))
            }
            GizmoOverlay.stroke(&context, frontArc(t, ring, at), on ? 1 : 0.85, on ? GizmoOverlay.thick : 1.5)
            if active == 4 { continue }   // giro livre: só os arcos
            let dot = at(ring, seatNow)
            GizmoOverlay.dot(&context, dot, on ? 5 : 3.8)
            if on { GizmoOverlay.word(&context, tag, GizmoOverlay.tagPoint(dot)) }
            else {
                let qx = dot.x - c.x, qy = dot.y - c.y, l = hypot(qx, qy)
                let out = l > 1 ? CGPoint(x: qx / l, y: qy / l) : CGPoint(x: 0, y: -1)
                GizmoOverlay.letter(&context, ring, CGPoint(x: dot.x + out.x * 14, y: dot.y + out.y * 14))
            }
        }
        GizmoOverlay.center(&context, c)
        return true
    }

    /// Graus girados desde o toque ([out]: Euler (3) + quaternion acumulado na vista (x, y, z, w)).
    static func turned(_ axis: SIMD3<Float>, part: Int, out: [Float]) -> Float {
        let q = SIMD3(out[3], out[4], out[5])
        let s = part < 3 ? simd_dot(q, axis) : part == 3 ? q.z : simd_length(q)
        let d = 2 * atan2(s, out[6]) * 180 / Float.pi
        return part == 4 && d > 180 ? 360 - d : d
    }
}

/// Desenho do gizmo 3D, minimalista — par do GizmoStage.kt (2.0.0, escolhido pelo
/// dono). Só a aparência: as pontas continuam em ShellStageGeometry.gizmoTips e o
/// toque em PreviewMetalView.startGizmo (24 pt na ponta, 20 pt no centro). Traço
/// branco fino com sombra suave, sem caixa, sem contorno e sem cor por eixo; a
/// ponta diz a ferramenta (seta aberta = mover, quadradinho = escala) e a letra
/// fica logo além dela. No arrasto só o eixo em uso aparece, com uma guia comprida
/// e o valor em cima da ponta. O azul do Aurea mora no centro.
@MainActor enum GizmoOverlay {
    /// Eixo agarrado agora (−1 = nenhum, 3 = o centro na escala) e o valor mostrado na ponta dele.
    static var activeAxis = -1
    static var value = ""
    /// Traço parado e em uso.
    static let thin: CGFloat = 1.6
    static let thick: CGFloat = 2.2
    /// Sombra suave em três véus (quanto passa do traço, opacidade): lê sobre vídeo claro sem virar contorno.
    private static let soft: [(CGFloat, Double)] = [(6, 0.07), (3.5, 0.11), (1.6, 0.16)]

    /// Dica do VoiceOver da ferramenta [tool] escolhida (o gizmo é desenho, não
    /// tem elemento próprio): os arcos no Girar, as setas no Mover/Escala.
    static func hint(_ model: AureaModel, tool: Int) -> String {
        guard model.gizmoTool == tool, let id = model.primarySelection,
              !model.engine.gizmo(id, length: ShellStageGeometry.gizmoLength).isEmpty else { return "" }
        return AureaText.t(TrackballOverlay.active(model) ? "gizmo_trackball_hint" : "gizmo_axes_hint")
    }

    /// [tips]: origem + pontas X, Y, Z na tela. [tool]: 0 mover, 1 girar, 2 escala.
    static func draw(_ context: inout GraphicsContext, tips: [CGPoint], tool: Int) {
        guard tips.count == 4 else { return }
        let o = tips[0], active = activeAxis
        for k in [2, 1, 0] {
            let on = active == k
            if (0...2).contains(active) && !on { continue }   // em uso: só o eixo agarrado
            let tip = tips[k + 1]
            let len = hypot(tip.x - o.x, tip.y - o.y)
            guard len >= 1 else { continue }
            let d = CGPoint(x: (tip.x - o.x) / len, y: (tip.y - o.y) / len)
            func along(_ p: CGPoint, _ s: CGFloat) -> CGPoint { CGPoint(x: p.x + d.x * s, y: p.y + d.y * s) }
            let w = on ? thick : thin
            if on {
                var guide = Path(); guide.move(to: along(o, -420)); guide.addLine(to: along(o, 420))
                context.stroke(guide, with: .color(.white.opacity(0.35)), lineWidth: 1)
            }
            var shaft = Path(); shaft.move(to: along(o, 9)); shaft.addLine(to: tip)
            stroke(&context, shaft, 1, w)
            if tool == 2 { square(&context, tip, on ? 5 : 3.8) }
            else {
                let back = along(tip, -8)
                var head = Path()
                head.move(to: CGPoint(x: back.x - d.y * 6, y: back.y + d.x * 6))
                head.addLine(to: tip)
                head.addLine(to: CGPoint(x: back.x + d.y * 6, y: back.y - d.x * 6))
                stroke(&context, head, 1, w)
            }
            if on { word(&context, value, tagPoint(tip)) } else { letter(&context, k, along(tip, 15)) }
        }
        center(&context, o, grabbed: active == 3)
        if active == 3 { word(&context, value, tagPoint(o)) }
    }

    /// O valor fica 24 pt acima da ponta; perto do alto do palco, embaixo dela.
    static func tagPoint(_ tip: CGPoint) -> CGPoint {
        CGPoint(x: max(28, tip.x), y: tip.y - 24 < 10 ? tip.y + 24 : tip.y - 24)
    }

    static func stroke(_ context: inout GraphicsContext, _ path: Path, _ alpha: Double, _ w: CGFloat) {
        for (e, k) in soft {
            context.stroke(path, with: .color(.black.opacity(k * alpha)), style: StrokeStyle(lineWidth: w + e, lineCap: .round, lineJoin: .round))
        }
        context.stroke(path, with: .color(.white.opacity(alpha)), style: StrokeStyle(lineWidth: w, lineCap: .round, lineJoin: .round))
    }

    static func dot(_ context: inout GraphicsContext, _ c: CGPoint, _ r: CGFloat, _ color: Color = .white) {
        for (e, k) in soft { context.fill(disc(c, r + e / 2), with: .color(.black.opacity(k))) }
        context.fill(disc(c, r), with: .color(color))
    }

    /// O centro: o ponto azul do Aurea dentro do branco.
    static func center(_ context: inout GraphicsContext, _ c: CGPoint, grabbed: Bool = false) {
        dot(&context, c, grabbed ? 6 : 4.6)
        context.fill(disc(c, grabbed ? 4.4 : 3.2), with: .color(AureaSkin.brand))
    }

    static func letter(_ context: inout GraphicsContext, _ axis: Int, _ c: CGPoint) {
        text(&context, ["X", "Y", "Z"][axis], c, size: 11, weight: .semibold, alpha: 0.75)
    }

    static func word(_ context: inout GraphicsContext, _ value: String, _ c: CGPoint) {
        text(&context, value, c, size: 13, weight: .bold, alpha: 1)
    }

    /// Texto solto com a mesma sombra suave dos traços.
    private static func text(_ context: inout GraphicsContext, _ value: String, _ c: CGPoint, size: CGFloat, weight: Font.Weight, alpha: Double) {
        guard !value.isEmpty else { return }
        context.drawLayer { layer in
            layer.addFilter(.shadow(color: .black.opacity(0.55), radius: 2.5))
            layer.draw(Text(verbatim: value).font(.system(size: size, weight: weight)).foregroundColor(.white.opacity(alpha)), at: c)
        }
    }

    private static func disc(_ c: CGPoint, _ r: CGFloat) -> Path {
        Path(ellipseIn: CGRect(x: c.x - r, y: c.y - r, width: r * 2, height: r * 2))
    }

    private static func square(_ context: inout GraphicsContext, _ c: CGPoint, _ h: CGFloat) {
        func box(_ r: CGFloat, _ corner: CGFloat) -> Path {
            Path(roundedRect: CGRect(x: c.x - r, y: c.y - r, width: 2 * r, height: 2 * r), cornerRadius: corner)
        }
        for (e, k) in soft { context.fill(box(h + e / 2, 1.6 + e / 2), with: .color(.black.opacity(k))) }
        context.fill(box(h, 1.6), with: .color(.white))
    }
}

/// Um arrasto no trackball (Stage.kt trackballGesture): a parte tocada vale o
/// gesto inteiro; o motor devolve a Rotação XYZ a cada passo (absoluta desde o
/// toque) e ela entra pelo caminho do gizmo (chave automática + um desfazer).
@MainActor final class TrackballSession {
    private let id: Int64
    private let center: CGPoint
    private let grab: CGPoint
    private var prev: CGPoint
    private var moved = false
    private var args: [Float]
    private let label: String
    private let part: Int
    /// Eixo do arco na vista (giro em volta dele não o muda).
    private let axis: SIMD3<Float>

    /// Nil = o dedo não pegou o trackball (arcos ~14 pt primeiro, depois o anel de fora, depois o miolo).
    init?(model: AureaModel, point: CGPoint, screen: (Float, Float) -> CGPoint) {
        guard let t = TrackballOverlay.data(model), let id = model.primarySelection else { return nil }
        let c = screen(t[0], t[1])
        let gx = Float(point.x - c.x), gy = Float(point.y - c.y)
        let part = Int(model.engine.trackballHit(t[2..<11].map { NSNumber(value: $0) }, x: gx, y: gy,
                                                 radius: Float(TrackballOverlay.radius), tolerance: 14))
        guard part >= 0 else { return nil }
        var a = [Float](repeating: 0, count: 27)
        for i in 0..<9 { a[i] = t[11 + i] }                         // F
        for i in 0..<3 { a[9 + i] = t[20 + i]; a[12 + i] = t[20 + i] } // início = anterior
        a[18] = 1                                                    // Q acumulado = identidade
        a[19] = Float(part)
        a[20] = gx; a[21] = gy
        a[26] = Float(TrackballOverlay.radius)
        self.id = id
        center = c
        grab = point
        prev = point
        args = a
        label = part < 3 ? "girar no eixo \(["X", "Y", "Z"][part])" : part == 3 ? "girar na vista" : "girar livre"
        self.part = part
        axis = part < 3 ? SIMD3(t[2 + part * 3], t[3 + part * 3], t[4 + part * 3]) : SIMD3(0, 0, 1)
        TrackballOverlay.degrees = 0
        TrackballOverlay.seat = part < 3 ? TrackballOverlay.seats(t)[part] : 0
        TrackballOverlay.activePart = part
    }

    /// Um passo do dedo; `begin` abre o passo de desfazer na 1ª mudança.
    func step(_ point: CGPoint, model: AureaModel, begin: (String) -> Void) {
        if !moved {
            // Folga de alça (4 pt): um toque parado nunca vira edição.
            guard hypot(point.x - grab.x, point.y - grab.y) >= 4 else { return }
            moved = true
        }
        guard point != prev else { return }
        args[22] = Float(prev.x - center.x); args[23] = Float(prev.y - center.y)
        args[24] = Float(point.x - center.x); args[25] = Float(point.y - center.y)
        prev = point
        let out = model.engine.trackballDrag(args.map { NSNumber(value: $0) }).map(\.floatValue)
        guard out.count == 7 else { return }
        begin(label)
        for i in 0..<3 { args[12 + i] = out[i] }   // continuidade: o próximo passo parte daqui
        for i in 0..<4 { args[15 + i] = out[3 + i] }
        TrackballOverlay.degrees = TrackballOverlay.turned(axis, part: part, out: out)
        model.gizmoSetComponents(id, base: 6, values: Array(out[0..<3]))
    }

    func end() { TrackballOverlay.activePart = -1 }
}

// =============================================================================
// Omega aparência (área 05, P1-2 e P1-3): o que o painel Transformar desenha no
// palco — as GUIAS do ímã do trackpad (`model.snapGuideX/Y`, px da composição,
// só durante o arrasto) e a TRAJETÓRIA da posição com a aba Mover aberta
// (`model.showMotionPath`). Chamado pelo `StageInteractionOverlay`
// (PreviewMetalView.swift). Par do desenho do palco no Android (Stage.kt).
// =============================================================================
@MainActor enum OmegaTransformStage {
    /// Trajetória em cache (espaço do PAI): só muda quando o modelo muda.
    private static var pathKey = ""
    private static var pathPoints: [SIMD2<Float>] = []
    private static var keyPoints: [SIMD2<Float>] = []

    static func draw(_ context: inout GraphicsContext, model: AureaModel, width: Float, height: Float,
                     screen: (Float, Float) -> CGPoint) {
        drawMotionPath(&context, model: model, screen: screen)
        // Guias do ímã: linhas finas no destaque, de borda a borda da composição.
        if let x = model.snapGuideX, x.isFinite {
            var line = Path(); line.move(to: screen(x, 0)); line.addLine(to: screen(x, height))
            context.stroke(line, with: .color(StageInk.outlineUnder), lineWidth: 2.5)
            context.stroke(line, with: .color(AureaColors.accent), lineWidth: 1)
        }
        if let y = model.snapGuideY, y.isFinite {
            var line = Path(); line.move(to: screen(0, y)); line.addLine(to: screen(width, y))
            context.stroke(line, with: .color(StageInk.outlineUnder), lineWidth: 2.5)
            context.stroke(line, with: .color(AureaColors.accent), lineWidth: 1)
        }
    }

    /// 0.4.6: a trajetória como o motor a AVALIA (`positionPath`, com a bézier
    /// espacial) e as alças de cada canto (par do TransformStage.kt). Pontos no
    /// espaço do pai; o desenho leva para a composição pelo `parentAffine`.
    private static func drawMotionPath(_ context: inout GraphicsContext, model: AureaModel,
                                       screen: (Float, Float) -> CGPoint) {
        guard pathActive(model), let id = model.primarySelection else { return }
        refresh(model: model, layer: id)
        guard pathPoints.count >= 2 else { return }
        let affine = StageGeom.floats(model.detail["parentAffine"])
        func place(_ p: SIMD2<Float>) -> CGPoint {
            let c = StageGeom.applyAffine(affine, p.x, p.y)
            return screen(c.0, c.1)
        }
        var path = Path()
        path.move(to: place(pathPoints[0]))
        for p in pathPoints.dropFirst() { path.addLine(to: place(p)) }
        context.stroke(path, with: .color(StageInk.outlineUnder), style: StrokeStyle(lineWidth: 3, lineCap: .round, lineJoin: .round))
        context.stroke(path, with: .color(AureaColors.text.opacity(0.6)), style: StrokeStyle(lineWidth: 1.5, lineCap: .round, lineJoin: .round))
        for key in pathKeys {
            let v = place(key.position)
            for handle in [key.inHandle, key.outHandle] where simd_length(handle) > 0.01 {
                let h = place(key.position + handle)
                var line = Path(); line.move(to: v); line.addLine(to: h)
                context.stroke(line, with: .color(AureaColors.accent), lineWidth: 1)
                context.fill(Path(ellipseIn: CGRect(x: h.x - 3, y: h.y - 3, width: 6, height: 6)), with: .color(AureaColors.accent))
            }
            let box = CGRect(x: v.x - 3.5, y: v.y - 3.5, width: 7, height: 7)
            context.fill(Path(box.insetBy(dx: -1, dy: -1)), with: .color(StageInk.outlineUnder))
            context.fill(Path(box), with: .color(AureaColors.text.opacity(0.85)))
        }
    }

    struct PathKey { var time: Int32; var position: SIMD2<Float>; var inHandle: SIMD2<Float>; var outHandle: SIMD2<Float> }
    private static var pathKeys: [PathKey] = []

    static func pathActive(_ model: AureaModel) -> Bool {
        guard model.showMotionPath, model.panel == .transform, model.selection.count == 1,
              let id = model.primarySelection, let row = model.selectedLayer, row.id == id,
              !row.threeD, ![UInt32(8), 9, 10].contains(row.kind) else { return false }
        return true
    }

    /// Amostras (espaço do pai) e os cantos com as alças, refeitos quando o modelo muda.
    private static func refresh(model: AureaModel, layer: Int64) {
        let key = "\(layer):\(model.status.modelRevision)"
        if key == pathKey { return }
        pathKey = key
        let raw = model.engine.positionPath(layer).map(\.floatValue)
        pathPoints = []; pathKeys = []; keyPoints = []
        guard raw.count >= 2 else { return }
        let n = Int(raw[0]), k = Int(raw[1])
        guard n >= 2, raw.count >= 2 + n * 2 + k * 7 else { return }
        pathPoints = (0..<n).map { SIMD2(raw[2 + $0 * 2], raw[3 + $0 * 2]) }
        let base = 2 + n * 2
        pathKeys = (0..<k).map { i in
            let o = base + i * 7
            return PathKey(time: Int32(raw[o]), position: SIMD2(raw[o + 1], raw[o + 2]),
                           inHandle: SIMD2(raw[o + 3], raw[o + 4]), outHandle: SIMD2(raw[o + 5], raw[o + 6]))
        }
        keyPoints = pathKeys.map(\.position)
    }

    /// O que o dedo pegou (ponto da composição): canto (0), ponta da entrada (1) ou da saída (2).
    static func pathHit(_ model: AureaModel, _ comp: SIMD2<Float>, reach: Float) -> (Int, Int)? {
        guard pathActive(model), let id = model.primarySelection else { return nil }
        refresh(model: model, layer: id)
        let affine = StageGeom.floats(model.detail["parentAffine"])
        var best: (Int, Int)? = nil, bestD = reach
        for (i, key) in pathKeys.enumerated() {
            for part in 0...2 {
                let off = part == 0 ? SIMD2<Float>(0, 0) : part == 1 ? key.inHandle : key.outHandle
                if part > 0 && simd_length(off) < 0.01 { continue }
                let c = StageGeom.applyAffine(affine, key.position.x + off.x, key.position.y + off.y)
                let d = hypot(c.0 - comp.x, c.1 - comp.y)
                if d < bestD || (part > 0 && d < bestD + reach * 0.3) { bestD = d; best = (i, part) }
            }
        }
        return best
    }

    /// Arrasto: o canto arranca as duas alças simétricas; a ponta de uma alça a
    /// ajusta e a outra acompanha espelhada (como no After Effects).
    static func pathDrag(_ model: AureaModel, hit: (Int, Int), comp: SIMD2<Float>, first: Bool) {
        guard let id = model.primarySelection, hit.0 < pathKeys.count else { return }
        let key = pathKeys[hit.0]
        let affine = StageGeom.floats(model.detail["parentAffine"])
        let local = toParent(affine, comp)
        let d = local - key.position
        if first { model.beginGesture("curvar caminho") }
        if hit.1 == 1 { model.setPositionTangents(id, time: key.time, inHandle: d, outHandle: -d) }
        else { model.setPositionTangents(id, time: key.time, inHandle: -d, outHandle: d) }
    }

    /// Toque parado no canto: volta a canto reto.
    static func pathReset(_ model: AureaModel, hit: (Int, Int)) {
        guard let id = model.primarySelection, hit.0 < pathKeys.count else { return }
        model.beginGesture("canto reto")
        model.setPositionTangents(id, time: pathKeys[hit.0].time, inHandle: .zero, outHandle: .zero)
        model.endGesture()
    }

    private static func toParent(_ affine: [Float], _ p: SIMD2<Float>) -> SIMD2<Float> {
        guard affine.count == 6 else { return p }
        let det = affine[0] * affine[3] - affine[1] * affine[2]
        guard abs(det) > 0.000001 else { return p }
        let x = p.x - affine[4], y = p.y - affine[5]
        return SIMD2((affine[3] * x - affine[2] * y) / det, (-affine[1] * x + affine[0] * y) / det)
    }
}
