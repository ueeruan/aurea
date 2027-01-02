import SwiftUI

func preferredCurveTrack(_ tracks: [[KeyframeItem]]) -> [KeyframeItem] {
    tracks.first(where: { track in track.count >= 2 && track.contains { $0.value != track[0].value } })
        ?? tracks.first(where: { $0.count >= 2 })
        ?? tracks.first(where: { !$0.isEmpty }) ?? []
}
import UIKit

private var curveGreen: Color { AureaColors.accent }
private var curvePanelFill: Color { AureaColors.editorPanel }
private var curveRailFill: Color { AureaColors.editorPanelHigh }

// CurvePanel.kt: easing descriptions for drawing and editing the core's keys.
// These samples draw the control; project evaluation remains in the C++ core.
struct CurveEase: Equatable {
    var interpolation: UInt32
    var x1: Float
    var y1: Float
    var x2: Float
    var y2: Float
    /// Força da bézier 1..3 (`Keyframe::easePower`): a mesma curva repetida sobre o resultado.
    var power: Int = 1
    static let linear = CurveEase(interpolation: 1, x1: 0, y1: 0, x2: 1, y2: 1)
    var isBezier: Bool { interpolation == 2 || interpolation == 6 }
    var hasHandles: Bool { isBezier || interpolation == 1 || interpolation == 3 || interpolation == 4 || interpolation == 5 }
    var handles: [Float] {
        switch interpolation {
        // A reta mostra a bézier equivalente: nas pontas as alças ficavam em cima das marcas.
        case 1: return [1 / 3, 1 / 3, 2 / 3, 2 / 3]
        case 3: return [1 / 3, 0, 2 / 3, 1 / 3]
        case 4: return [1 / 3, 2 / 3, 2 / 3, 1]
        // O suave nos dois lados do motor são duas parábolas: a bézier mais
        // próxima delas (CurvePanel.kt). A (0,5;0)(0,5;1) era outra curva.
        case 5: return [0.484, 0.042, 0.516, 0.958]
        default: return [x1, y1, x2, y2]
        }
    }
    /// Curvas com parâmetros (`kEaseParamMarker`, core/Math.hpp): com y2 = −10 o
    /// Quique, o Elástico e o Overshoot (10) leem x1 (A), y1 (B) e x2 (sentido:
    /// < 0,5 = invertida). Sem o marcador, os padrões de sempre.
    static let paramMarker: Float = -10
    static let overshootDefaultAmount: Float = 1.70158 / 5
    static let elasticDefaultCycles = 3
    static let elasticDefaultDamping: Float = 0.25
    private var marked: Bool { y2 == CurveEase.paramMarker }
    var isParametric: Bool { interpolation == 7 || interpolation == 8 || interpolation == 10 || isCycle || isBounceLoop }
    /// 1.1.5: Quique em loop (17) / Quique decrescente (18) — saltos de mesma
    /// duração no trecho inteiro (`bounce_loop_ease`, core/Math.hpp; CurveMath.kt).
    var isBounceLoop: Bool { interpolation == 17 || interpolation == 18 }
    var bounceLoopCount: Int { isBounceLoop && marked ? curveBounceLoopCount(x1) : curveBounceLoopDefault }
    var bounceLoopHeight: Float { isBounceLoop && marked ? min(1, max(0, y1)) : 1 }
    var bounceLoopDecay: Float { interpolation != 18 ? 0 : marked ? min(1, max(0, x2)) : curveBounceDecayDefault }
    /// O mesmo tipo (loop ou decrescente) com os parâmetros gravados (o decaimento só no decrescente).
    var bounceLoopHops: Float { isBounceLoop && marked ? 1 + curveEaseCount(x1 * 15, 0, 15) : Float(curveBounceLoopDefault) }
    func bounceLoop(count: Float? = nil, height: Float? = nil, decay: Float? = nil) -> CurveEase {
        let decaying = interpolation == 18
        return CurveEase(interpolation: decaying ? 18 : 17, x1: (min(Float(curveBounceLoopMax), max(1, count ?? bounceLoopHops)) - 1) / 15,
                         y1: min(1, max(0, height ?? bounceLoopHeight)),
                         x2: decaying ? min(1, max(0, decay ?? bounceLoopDecay)) : 0, y2: Self.paramMarker)
    }
    /// 0.4.6: Degraus (9), Repetir (11), Vai e volta (12), Onda (13), Aleatório (14)
    /// — `ease_cycle_curve` (core/Math.hpp; CurvePanel.kt `cycleCurve`).
    var isCycle: Bool { interpolation == 9 || (11...15).contains(interpolation) }
    /// 1.1.5: Cíclica com as quatro alças (y1 = pico > 0); sem elas, a senoide de sempre.
    var cyclicShaped: Bool { interpolation == 15 && marked && y1 > 0 }
    var cyclicPeriod: Float {
        let c: Float = cyclicShaped ? min(1, max(0, x1)) * 8 : Float(cyclicCount)
        return 1 / (c + 0.5)
    }
    var cyclicPeak: Float { cyclicShaped ? min(curveCyclicPeakMax, max(curveCyclicPeakMin, y1)) : 0.5 }
    var cyclicDecay: Float { cyclicShaped ? Float(curveCyclicUnpack(x2) / 1001) / 1000 : 0 }
    var cyclicSharp: Float { cyclicShaped ? Float(curveCyclicUnpack(x2) % 1001) / 1000 : 0 }
    func cyclicShape(period: Float? = nil, peak: Float? = nil, decay: Float? = nil, sharp: Float? = nil) -> CurveEase {
        let length: Float = min(2, max(curveCyclicPeriodMin, period ?? cyclicPeriod))
        let a: Float = (1 / length - 0.5) / 8
        let top: Float = min(curveCyclicPeakMax, max(curveCyclicPeakMin, peak ?? cyclicPeak))
        return CurveEase(interpolation: 15, x1: min(1, max(0, a)), y1: top,
                         x2: curveCyclicPack(decay ?? cyclicDecay, sharp ?? cyclicSharp), y2: Self.paramMarker)
    }
    /// Quantos ciclos inteiros antes do último pico, quando a curva pousa exata no fim; −1 = não pousa.
    var cyclicLanding: Int {
        let n: Float = 1 / cyclicPeriod - cyclicPeak
        let whole = curveRoundHalfUp(n)
        return (1...8).contains(whole) && abs(n - Float(whole)) < 0.004 ? whole : -1
    }
    /// Pico novo; a curva que pousa no fim continua pousando.
    func cyclicWithPeak(_ peak: Float) -> CurveEase {
        let n = cyclicLanding
        if n < 0 { return cyclicShape(peak: peak) }
        // Com 8 ciclos só cabe pico até o meio (a duração mínima é 1/8,5).
        let p: Float = min(n == 8 ? 0.5 : curveCyclicPeakMax, max(curveCyclicPeakMin, peak))
        return cyclicShape(period: 1 / (Float(n) + p), peak: p)
    }
    var cyclicCount: Int {
        if cyclicShaped {
            let n: Float = min(1, max(0, x1)) * 8 + 0.5 - cyclicPeak
            return min(7, max(1, curveRoundHalfUp(n)))
        }
        return interpolation == 15 && marked ? min(8, max(0, curveRoundHalfUp(x1 * 8))) : 3
    }
    /// Com as alças mexidas, a quantidade muda só a duração do ciclo e a curva pousa no fim.
    func cyclic(_ count: Int? = nil) -> CurveEase {
        if cyclicShaped { return cyclicShape(period: 1 / (Float(min(7, max(1, count ?? cyclicCount))) + cyclicPeak)) }
        return CurveEase(interpolation: 15, x1: Float(min(8, max(0, count ?? cyclicCount))) / 8, y1: 0, x2: 0, y2: Self.paramMarker)
    }
    var stepsCount: Int { interpolation == 9 && marked ? 2 + min(30, max(0, curveRoundHalfUp(x1 * 30))) : 4 }
    func steps(_ count: Int) -> CurveEase {
        CurveEase(interpolation: 9, x1: Float(min(32, max(2, count)) - 2) / 30, y1: 0, x2: 0, y2: CurveEase.paramMarker)
    }
    var repeatCount: Int { interpolation == 11 && marked ? 1 + min(15, max(0, curveRoundHalfUp(x1 * 15))) : 3 }
    var repeatEaseIn: Float { interpolation == 11 && marked ? min(1, max(0, y1)) : 0 }
    var repeatEaseOut: Float { interpolation == 11 && marked ? min(1, max(0, x2)) : 0 }
    /// Retorno suave entre os ciclos (0 = o dente de serra de sempre), guardado na fração de x1
    /// (`repeat_return_of`, core/Math.hpp; CurvePanel.kt `repeatReturn`).
    var repeatReturn: Float { interpolation == 11 && marked && repeatCount > 1 ? curveRepeatReturnOf(x1) : 0 }
    func repeating(_ count: Int, easeIn: Float? = nil, easeOut: Float? = nil, ret: Float? = nil) -> CurveEase {
        CurveEase(interpolation: 11, x1: curveRepeatPack(count, ret ?? repeatReturn),
                  y1: min(1, max(0, easeIn ?? repeatEaseIn)), x2: min(1, max(0, easeOut ?? repeatEaseOut)),
                  y2: Self.paramMarker)
    }
    var pingPongTurns: Int { interpolation == 12 && marked ? 2 * min(8, max(0, curveRoundHalfUp(x1 * 8))) + 1 : 3 }
    func pingPong(_ turns: Int) -> CurveEase {
        CurveEase(interpolation: 12, x1: Float((min(17, max(1, turns)) - 1) / 2) / 8, y1: 0, x2: 0, y2: CurveEase.paramMarker)
    }
    var waveCycles: Int { interpolation == 13 && marked ? 1 + min(15, max(0, curveRoundHalfUp(x1 * 15))) : 3 }
    var waveAmplitude: Float { interpolation == 13 && marked ? min(1, max(0, y1)) : 0.3 }
    /// Ciclos com fração (o gráfico desliza; o slider anda de um em um).
    var waveTurns: Float { interpolation == 13 && marked ? 1 + curveEaseCount(x1 * 15, 0, 15) : 3 }
    func wave(cycles: Float? = nil, amplitude: Float? = nil) -> CurveEase {
        CurveEase(interpolation: 13, x1: (min(16, max(1, cycles ?? waveTurns)) - 1) / 15,
                  y1: min(1, max(0, amplitude ?? waveAmplitude)), x2: 0, y2: CurveEase.paramMarker)
    }
    var randomSteps: Int { interpolation == 14 && marked ? 2 + min(30, max(0, curveRoundHalfUp(x1 * 30))) : 8 }
    var randomSmooth: Float { interpolation == 14 && marked ? min(1, max(0, y1)) : 0 }
    var randomSeed: Float { interpolation == 14 && marked ? min(1, max(0, x2)) : 0 }
    func random(steps: Int? = nil, smooth: Float? = nil, seed: Float? = nil) -> CurveEase {
        CurveEase(interpolation: 14, x1: Float(min(32, max(2, steps ?? randomSteps)) - 2) / 30,
                  y1: min(1, max(0, smooth ?? randomSmooth)), x2: min(1, max(0, seed ?? randomSeed)), y2: CurveEase.paramMarker)
    }
    var supportsInversion: Bool { (1...7).contains(interpolation) || interpolation == 10 || (interpolation == 8 && marked) }
    var overshootAmount: Float { interpolation == 10 && marked ? min(1, max(0, x1)) : CurveEase.overshootDefaultAmount }
    func overshoot(amount: Float? = nil) -> CurveEase {
        CurveEase(interpolation: 10, x1: min(1, max(0, amount ?? overshootAmount)), y1: 0,
                  x2: interpolation == 10 && marked ? x2 : 1, y2: CurveEase.paramMarker)
    }
    var elasticCycles: Int { interpolation == 8 && marked ? min(8, max(1, Int((x1 * 8).rounded()))) : CurveEase.elasticDefaultCycles }
    var elasticDamping: Float { interpolation == 8 && marked ? min(1, max(0, y1)) : CurveEase.elasticDefaultDamping }
    var elasticTurns: Float { interpolation == 8 && marked ? curveEaseCount(x1 * 8, 1, 8) : Float(CurveEase.elasticDefaultCycles) }
    func elastic(cycles: Float? = nil, damping: Float? = nil) -> CurveEase {
        CurveEase(interpolation: 8, x1: min(8, max(1, cycles ?? elasticTurns)) / 8, y1: min(1, max(0, damping ?? elasticDamping)),
                  x2: interpolation == 8 && marked ? x2 : 1, y2: CurveEase.paramMarker)
    }
    var bounceCount: Int { y2 == -10 ? min(8,max(1,Int((x1*8).rounded()))) : 3 }
    var bounceStrength: Float { y2 == -10 ? min(0.9,max(0.1,y1)) : 0.5 }
    var bounceHops: Float { y2 == -10 ? curveEaseCount(x1 * 8, 1, 8) : 3 }
    func bounce(count: Float? = nil, strength: Float? = nil) -> CurveEase {
        CurveEase(interpolation: 7, x1: (count ?? bounceHops)/8, y1: strength ?? bounceStrength, x2: y2 == -10 ? x2 : 1, y2: -10)
    }
    private func ballistic(_ t: Float) -> Float {
        if t <= 0 { return 0 }; if t >= 1 { return 1 }
        let reverse = x2 < 0.5, time = x2 < 0.5 ? 1-t : t, r = bounceStrength
        var power = r, total: Float = 1
        let hops = Int(ceil(bounceHops))
        let last: Float = bounceHops - Float(hops - 1)   // com fração, o último salto nasce aos poucos
        for i in 0..<hops { total += 2*(i == hops-1 ? power*last : power); power *= r }
        let landing = 1/total
        var result = (time/landing)*(time/landing)
        if time >= landing {
            var start = landing; power = r
            for i in 0..<hops {
                if i == hops-1 { power *= last }
                let span = 2*landing*power
                if time <= start+span || i == hops-1 {
                    let u = min(1,max(0,(time-start)/span))
                    result = 1-4*power*power*u*(1-u); break
                }
                start += span; power *= r
            }
        }
        return reverse ? 1-result : result
    }
    func transform(_ t: Float) -> Float {
        switch interpolation {
        case 0: return t < 1 ? 0 : 1
        case 1: return t
        case 3: return t * t
        case 4: return 1 - (1 - t) * (1 - t)
        case 5: return t < 0.5 ? 2 * t * t : 1 - 2 * (1 - t) * (1 - t)
        case 7:
            if y2 == -10 { return ballistic(t) }
            let u = min(1, max(0,t))
            if u < 0.5 { return 4*u*u }
            let segment: (Float,Float,Float) = u < 0.75 ? (0.5,0.25,0.25) : u < 0.9 ? (0.75,0.15,0.0625) : (0.9,0.1,0.015625)
            let p = (u-segment.0)/segment.1
            return 1-4*segment.2*p*(1-p)
        case 8:
            if marked { return curveElastic(t, cycles: x1, damping: y1, reverse: x2 < 0.5) }
            if t <= 0 { return 0 }; if t >= 1 { return 1 }
            return Float((1-exp(-6*Double(t))*cos(6*Double.pi*Double(t)))/(1-exp(-6)))
        case 9: return marked ? curveCycle(9, t, x1, y1, x2) : floor(min(1,max(0,t))*4)/4
        case 11: let e = repeating(repeatCount); return curveCycle(11, t, e.x1, e.y1, e.x2)
        case 12: let e = pingPong(pingPongTurns); return curveCycle(12, t, e.x1, e.y1, e.x2)
        case 13: let e = wave(); return curveCycle(13, t, e.x1, e.y1, e.x2)
        case 14: let e = random(); return curveCycle(14, t, e.x1, e.y1, e.x2)
        case 15: let e = cyclicShaped ? self : cyclic(); return curveCycle(15, t, e.x1, e.y1, e.x2)
        case 10: return marked ? curveOvershoot(t, amount: x1, reverse: x2 < 0.5) : curveOvershoot(t, amount: CurveEase.overshootDefaultAmount, reverse: false)
        case 17, 18: return curveBounceLoop(t, (bounceLoopHops - 1) / 15, height: bounceLoopHeight, decay: bounceLoopDecay)
        default:
            // `keyframe_ease` (Curve.hpp): a força repete a MESMA bézier sobre o resultado.
            var u = bezierOnce(t)
            for _ in 1..<min(3, max(1, power)) { u = bezierOnce(u) }
            return u
        }
    }
    private func bezierOnce(_ t: Float) -> Float {
            if t <= 0 { return 0 }
            if t >= 1 { return 1 }
            func bezier(_ p: Float, _ q: Float, _ m: Double) -> Double {
                3 * Double(p) * (1 - m) * (1 - m) * m + 3 * Double(q) * (1 - m) * m * m + m * m * m
            }
            var low = 0.0, high = 1.0, parameter = Double(t)
            for _ in 0..<28 {
                let error = bezier(x1, x2, parameter) - Double(t)
                if error == 0 { return Float(bezier(y1, y2, parameter)) }
                if error < 0 { low = parameter } else { high = parameter }
                let m = 1 - parameter
                let slope = 3 * m * m * Double(x1) + 6 * m * parameter * (Double(x2) - Double(x1)) + 3 * parameter * parameter * (1 - Double(x2))
                var next = (low + high) * 0.5
                if abs(slope) > 1e-12 {
                    let candidate = parameter - error / slope
                    if candidate > low && candidate < high { next = candidate }
                }
                if abs(next - parameter) < 1e-9 { return Float(bezier(y1, y2, next)) }
                parameter = next
            }
            return Float(bezier(y1, y2, parameter))
    }
    func same(_ other: CurveEase) -> Bool {
        if interpolation == 15 && other.interpolation == 15 {
            return abs(cyclicPeriod - other.cyclicPeriod) < 0.002 && abs(cyclicPeak - other.cyclicPeak) < 0.01
                && abs(cyclicDecay - other.cyclicDecay) < 0.01 && abs(cyclicSharp - other.cyclicSharp) < 0.01
        }
        return interpolation == other.interpolation && ((!isBezier && !isParametric) || (power == other.power &&
            abs(x1 - other.x1) < 0.01 && abs(y1 - other.y1) < 0.01 && abs(x2 - other.x2) < 0.01 && abs(y2 - other.y2) < 0.01))
    }
    var inverted: CurveEase? {
        switch interpolation {
        case 7: var result = bounce(); result.x2 = y2 == -10 && x2 < 0.5 ? 1 : 0; return result
        case 10: var result = overshoot(); result.x2 = marked && x2 < 0.5 ? 1 : 0; return result
        case 8:
            guard marked else { return nil }
            var result = self; result.x2 = x2 < 0.5 ? 1 : 0; return result
        case 3: var result = self; result.interpolation = 4; return result
        case 4: var result = self; result.interpolation = 3; return result
        case 2, 6:
            let result = CurveEase(interpolation: 2, x1: 1 - x2, y1: 1 - y2, x2: 1 - x1, y2: 1 - y1, power: power)
            if abs(result.x1 - x1) < 0.01 && abs(result.y1 - y1) < 0.01 && abs(result.x2 - x2) < 0.01 && abs(result.y2 - y2) < 0.01 { return nil }
            return result
        default: return nil
        }
    }
    var name: String {
        if let preset = CurvePresetItem.builtins.first(where: { same($0.ease) }) { return preset.name }
        let key: String
        switch interpolation {
        case 0: key = "pn_ease_hold"
        case 3: key = "pn_ease_in"
        case 4: key = "pn_ease_out"
        case 5: key = "pn_ease_in_out"
        case 7: key = "pn_textpreset_bounce"
        case 8: key = "pn_textpreset_elastic"
        case 9: key = "pn_curve_steps4"
        case 10: key = "curve_type_overshoot"
        case 11: key = "curve_type_repeat"
        case 12: key = "curve_type_pingpong"
        case 13: key = "curve_type_wave"
        case 14: key = "curve_type_random"
        case 15: key = "curve_type_cyclic"
        case 16: key = "curve_free_category"
        case 17: key = "curve_type_bounce_loop"
        case 18: key = "curve_type_bounce_decay"
        default: key = "pn_ease_bezier_custom"
        }
        return AureaText.t(key)
    }
}

private struct CurvePresetItem: Identifiable {
    let id: String
    let name: String
    let ease: CurveEase
    var stored = false
    static var builtins: [CurvePresetItem] {
        [CurvePresetItem(id: "linear", name: AureaText.t("panel_linear"), ease: .linear),
         CurvePresetItem(id: "in", name: AureaText.t("pn_ease_in"), ease: CurveEase(interpolation: 2, x1: 0.42, y1: 0, x2: 1, y2: 1)),
         CurvePresetItem(id: "out", name: AureaText.t("pn_ease_out"), ease: CurveEase(interpolation: 2, x1: 0, y1: 0, x2: 0.58, y2: 1)),
         CurvePresetItem(id: "inout", name: AureaText.t("pn_ease_in_out"), ease: CurveEase(interpolation: 2, x1: 0.42, y1: 0, x2: 0.58, y2: 1)),
         CurvePresetItem(id: "hold", name: AureaText.t("pn_ease_hold"), ease: CurveEase(interpolation: 0, x1: 0, y1: 0, x2: 1, y2: 1))]
    }
    static func read(_ object: [String: Any], id: String) -> CurvePresetItem? {
        guard object["kind"] as? String == "curve", let curve = object["curve"] as? [String: NSNumber],
              let interpolation = curve["interp"]?.uint32Value, interpolation <= 10 else { return nil }
        let h: [Float] = [curve["x1"]?.floatValue ?? 0.33, curve["y1"]?.floatValue ?? 0,
                 curve["x2"]?.floatValue ?? 0.67, curve["y2"]?.floatValue ?? 1]
        guard h.allSatisfy({ $0.isFinite }) else { return nil }
        return CurvePresetItem(id: id, name: object["name"] as? String ?? AureaText.t("panel_curva"),
            ease: CurveEase(interpolation: interpolation, x1: h[0], y1: h[1], x2: h[2], y2: h[3]), stored: true)
    }
}

/// Presets prontos do menu "Presets" (CurvePanel.kt `StandardCurves`): menu
/// compacto, não blocos. O Bounce segue no botão próprio.
let curveStandardPresets: [(key: String, ease: CurveEase)] = [
    ("pn_curve_std_smooth", CurveEase(interpolation: 2, x1: 0.33, y1: 0, x2: 0.66, y2: 1)),
    ("pn_curve_std_in", CurveEase(interpolation: 2, x1: 0.42, y1: 0, x2: 1, y2: 1)),
    ("pn_curve_std_out", CurveEase(interpolation: 2, x1: 0, y1: 0, x2: 0.58, y2: 1)),
    ("pn_curve_std_overshoot", CurveEase(interpolation: 2, x1: 0.34, y1: 1.56, x2: 0.64, y2: 1)),
    ("pn_curve_std_anticipate", CurveEase(interpolation: 2, x1: 0.36, y1: 0, x2: 0.66, y2: -0.56)),
]

/// [interp, x1, y1, x2, y2, força] do preset salvo (CurvePanel.kt `curvePresetValues`).
func curvePresetValues(_ ease: CurveEase) -> [Float] {
    let h = ease.handles
    return [Float(ease.interpolation), h[0], h[1], h[2], h[3], Float(ease.isBezier ? ease.power : 1)]
}

/// O inverso (PresetsPanel.kt `curvePresetEase`); preset antigo sem força = ×1.
func curvePresetEase(_ values: [Float]) -> CurveEase? {
    guard values.count >= 5, values.allSatisfy({ $0.isFinite }), values[0] >= 0, values[0] <= 10 else { return nil }
    let power = values.count >= 6 ? min(3, max(1, Int(values[5]))) : 1
    return CurveEase(interpolation: UInt32(values[0]), x1: values[1], y1: values[2], x2: values[3], y2: values[4], power: power)
}

/// Curva só existe entre 2 marcas (GraphCurve.kt `curveEditable`).
func curveEditable(_ track: [KeyframeItem]) -> Bool { track.count >= 2 }

/// "Aplicar a todos os keyframes desta propriedade" (GraphCurve.kt
/// `propertySegmentStarts`): o início de cada trecho de cada trilha do grupo
/// (X/Y/Z, componentes do parâmetro); [] = menos de 2 marcas.
func curvePropertySegmentStarts(_ keys: [KeyframeItem], _ track: [KeyframeItem]) -> [KeyframeItem] {
    guard curveEditable(track) else { return [] }
    var seen = Set<String>()
    return graphGroup(keys, track).flatMap { lane in lane.sorted { $0.time < $1.time }.dropLast() }
        .filter { seen.insert($0.id).inserted }
}

@MainActor
private enum CurveClipboard {
    static var ease: CurveEase?
    /// Os pontos quando a curva copiada é LIVRE (o `ease` sozinho é só a aproximação).
    static var free: [Float]?
}

func curveSameTrack(_ a: KeyframeItem, _ b: KeyframeItem) -> Bool {
    a.property == b.property && (a.property < 31 ||
        (a.effectIndex == b.effectIndex && a.paramIndex == b.paramIndex))
}

/// A alça que o toque pega (CurveMath.kt `grabHandle`): a mais perto das duas,
/// sempre uma. As alças ficam EXATAMENTE onde os valores estão — nada as afasta
/// (o afastamento antigo de 30 pt fazia as bolinhas "se repelirem" no arrasto).
/// Uma sobre a outra (empate), decide o lado do toque na direção primeira marca
/// → segunda: para o lado da segunda, a de chegada; senão, a de saída.
func curveGrabHandle(_ location: CGPoint, _ shown: (CGPoint, CGPoint), start: CGPoint? = nil, end: CGPoint? = nil) -> Int {
    let d1 = hypot(location.x - shown.0.x, location.y - shown.0.y)
    let d2 = hypot(location.x - shown.1.x, location.y - shown.1.y)
    if let start, let end, abs(d1 - d2) < curveHandleTie {
        let cx = (shown.0.x + shown.1.x) / 2, cy = (shown.0.y + shown.1.y) / 2
        let side = (location.x - cx) * (end.x - start.x) + (location.y - cy) * (end.y - start.y)
        return side > 0 ? 1 : 0
    }
    return d1 <= d2 ? 0 : 1
}

/// Diferença (pt) abaixo da qual as duas alças empatam no toque (uma sobre a outra).
let curveHandleTie: CGFloat = 1

/// Faixa vertical das alças (CurveMath.kt): além de 0..1 dá antecipação e overshoot.
let curveEaseYMin: Float = -2
let curveEaseYMax: Float = 3

/// Faixa vertical do gráfico (CurveMath.kt `easeRange`): curva e alças, contendo 0..1, com 8 % de folga.
/// `samples` = a curva amostrada pelo motor (o que se desenha); sem ela, 257 pontos
/// da mesma conta — 41 perdiam os picos do elástico e a curva saía do gráfico.
func curveEaseRange(_ ease: CurveEase, samples: [Float]? = nil) -> (Float, Float) {
    var lo: Float = 0, hi: Float = 1
    let values: [Float]
    if let samples, samples.count >= 2 { values = samples }
    else { values = (0..<curveSampleCount).map { ease.transform(Float($0) / Float(curveSampleCount - 1)) } }
    for v in values where v.isFinite { lo = min(lo, v); hi = max(hi, v) }
    if ease.hasHandles {
        let h = ease.handles
        lo = min(lo, min(h[1], h[3])); hi = max(hi, max(h[1], h[3]))
    }
    let pad = (hi - lo) * 0.08
    return (lo - pad, hi + pad)
}

/// Encosta em 0 ou 1 quando está a menos de `tolerance` (CurveMath.kt `snapUnit`).
func curveSnapUnit(_ v: Float, _ tolerance: Float) -> Float {
    if abs(v) < tolerance { return 0 }
    if abs(v - 1) < tolerance { return 1 }
    return v
}

/// A posição da alça para o dedo (CurveMath.kt `handleAt`): x 0..1, y −2..3, encaixe em 0 e 1.
func curveHandleAt(_ point: CGPoint, inset: CGFloat, size: CGSize, low: Float, high: Float, snap: CGFloat) -> (Float, Float) {
    let w = max(1, size.width - 2 * inset), h = max(1, size.height)
    let span = high - low > 0.001 ? high - low : 0.001
    let x = curveSnapUnit(Float((point.x - inset) / w).clamped(to: 0...1), Float(snap / w))
    let y = curveSnapUnit((low + Float((h - point.y) / h) * span).clamped(to: curveEaseYMin...curveEaseYMax), Float(snap / h) * span)
    return (x, y)
}

/// O texto do trecho (CurveMath.kt `cubicBezierLabel`).
func cubicBezierLabel(_ ease: CurveEase) -> String {
    let h = ease.handles
    let label = "cubic-bezier(" + h.map { String(format: "%.2f", locale: Locale(identifier: "en_US_POSIX"), $0) }.joined(separator: ", ") + ")"
    return ease.isBezier && ease.power > 1 ? label + " ×\(ease.power)" : label
}

/// Próxima força ao tocar no texto (CurveMath.kt `nextPower`): ×1 → ×2 → ×3 → ×1.
func curveNextPower(_ ease: CurveEase) -> CurveEase {
    let h = ease.handles
    return CurveEase(interpolation: 2, x1: h[0], y1: h[1], x2: h[2], y2: h[3], power: ease.isBezier ? ease.power % 3 + 1 : 2)
}

/// `overshoot_ease` (core/Math.hpp; CurvePanel.kt `overshootCurve`), mesma conta em Float.
func curveOvershoot(_ t: Float, amount: Float, reverse: Bool) -> Float {
    if t <= 0 { return 0 }; if t >= 1 { return 1 }
    let s = min(1, max(0, amount)) * 5
    let u = (reverse ? 1 - t : t) - 1
    let v = 1 + (s + 1) * u * u * u + s * u * u
    return reverse ? 1 - v : v
}

/// 0.4.6: a alça das curvas com parâmetros (par do CurvePanel.kt): horizontal = A
/// (quantidade/oscilações/degraus/ciclos), vertical = B (força, amortecimento,
/// amplitude, suavizar). `paramB` nulo = a curva só tem A.
extension CurveEase {
    var paramA: Float {
        switch interpolation {
        case 7: return (bounceHops - 1) / 7
        case 8: return (elasticTurns - 1) / 7
        case 10: return overshootAmount
        case 9: return Float(stepsCount - 2) / 30
        case 11: return Float(repeatCount - 1) / 15
        case 12: return Float((pingPongTurns - 1) / 2) / 8
        case 15: return Float(cyclicCount) / 8
        case 13: return (waveTurns - 1) / 15
        case 14: return Float(randomSteps - 2) / 30
        case 17, 18: return (bounceLoopHops - 1) / 15
        default: return 0
        }
    }
    var paramB: Float? {
        switch interpolation {
        case 7: return (bounceStrength - 0.1) / 0.8
        case 8: return elasticDamping
        case 13: return waveAmplitude
        case 14: return randomSmooth
        case 17, 18: return bounceLoopHeight
        default: return nil
        }
    }
    func withParams(_ a: Float, _ b: Float?) -> CurveEase {
        let x = min(1, max(0, a)), y = min(1, max(0, b ?? 0))
        switch interpolation {
        case 7: return bounce(count: 1 + x * 7, strength: 0.1 + y * 0.8)
        case 8: return elastic(cycles: 1 + x * 7, damping: y)
        case 10: return overshoot(amount: x)
        case 9: return steps(2 + Int((x * 30).rounded()))
        case 11: return repeating(1 + Int((x * 15).rounded()))
        case 12: return pingPong(2 * Int((x * 8).rounded()) + 1)
        case 15: return cyclic(curveRoundHalfUp(x * 8))
        case 13: return wave(cycles: 1 + x * 15, amplitude: y)
        case 14: return random(steps: 2 + Int((x * 30).rounded()), smooth: y)
        case 17, 18: return bounceLoop(count: 1 + x * 15, height: y)
        default: return self
        }
    }
}
/// Onde mora a alça de parâmetros no gráfico: 15 %..85 % da largura/altura.
let curveParamMin: Float = 0.15
let curveParamSpan: Float = 0.7

// 1.1.5: a CÍCLICA com quatro alças (`cyclic_shape_ease`, core/Math.hpp; par do CurveMath.kt).
let curveCyclicPackScale: Float = 1002001
let curveCyclicPeakMin: Float = 0.02
let curveCyclicPeakMax: Float = 0.98
let curveCyclicPeriodMin: Float = 1 / 8.5
/// Altura da fileira da alça da ponta, acima da curva.
let curveCyclicSharpY: Float = 1.24
/// Pico (horizontal), duração do ciclo (horizontal), decaimento (vertical) e ponta (horizontal).
enum CyclicKnob: Int, CaseIterable { case peak, length, decay, sharp }

/// Decaimento e ponta (passos de 0,001) num campo só do keyframe.
func curveCyclicPack(_ decay: Float, _ sharp: Float) -> Float {
    let d = curveRoundHalfUp(min(1, max(0, decay)) * 1000), s = curveRoundHalfUp(min(1, max(0, sharp)) * 1000)
    return Float(d * 1001 + s) / curveCyclicPackScale
}
func curveCyclicUnpack(_ packed: Float) -> Int {
    min(1_002_000, max(0, Int((min(1, max(0, packed)) * curveCyclicPackScale).rounded())))
}
func curveCyclicShape(_ t: Float, _ a: Float, _ peak: Float, _ packed: Float) -> Float {
    let top: Float = min(curveCyclicPeakMax, max(curveCyclicPeakMin, peak))
    let bits = curveCyclicUnpack(packed)
    let p: Float = t * (min(1, max(0, a)) * 8 + 0.5)
    let f: Float = p - floor(p)
    let u: Float = f < top ? f / top : 1 - (f - top) / (1 - top)
    let wave: Float = 0.5 - 0.5 * cos(Float.pi * u)
    let base: Float = Float(bits / 1001) / 1000 * t
    let sharp: Float = Float(bits % 1001) / 1000
    return base + (1 - base) * (wave + (u - wave) * sharp)
}
/// Onde cada alça mora no gráfico (x, y).
func curveCyclicKnob(_ e: CurveEase, _ knob: CyclicKnob) -> (Float, Float) {
    switch knob {
    case .peak: return (min(1, e.cyclicPeak * e.cyclicPeriod), 1)
    case .length: return (min(1, e.cyclicPeriod), 0)
    case .decay: return (1, e.cyclicDecay)
    case .sharp: return (curveParamMin + e.cyclicSharp * curveParamSpan, curveCyclicSharpY)
    }
}
/// A alça no dedo: a mais perto; entre as que quase empatam, a direção do arrasto
/// decide (na vertical, o decaimento; na horizontal, as outras).
func curvePickCyclicKnob(_ distance: [CGFloat], vertical: Bool?, tie: CGFloat = 16) -> CyclicKnob {
    let best: CGFloat = distance.min() ?? 0
    let near = CyclicKnob.allCases.filter { distance[$0.rawValue] <= best + tie }
    var fits = near
    if let vertical { fits = near.filter { ($0 == .decay) == vertical } }
    if fits.isEmpty { fits = near }
    return fits.min { distance[$0.rawValue] < distance[$1.rawValue] } ?? .length
}
/// Arrasto RELATIVO de uma alça, em unidades do gráfico desde o começo. A duração do
/// ciclo desliza livre e só encosta de leve onde a curva pousa exata no fim.
func curveDragCyclic(_ e: CurveEase, _ knob: CyclicKnob, dx: Float, dy: Float, snap: Float) -> CurveEase {
    switch knob {
    case .peak:
        let x: Float = e.cyclicPeak * e.cyclicPeriod + dx
        let n = e.cyclicLanding
        return e.cyclicWithPeak(n < 0 ? x / e.cyclicPeriod : Float(n) * x / max(0.001, 1 - x))
    case .length:
        let start: Float = e.cyclicPeriod
        let wanted: Float = start > 1 ? start * (1 + dx) : start + dx
        var period: Float = min(max(1, start), max(curveCyclicPeriodMin, wanted))
        let n = curveRoundHalfUp(1 / period - e.cyclicPeak)
        if (1...7).contains(n) {
            let land: Float = 1 / (Float(n) + e.cyclicPeak)
            let gap: Float = land - 1 / (Float(n + 1) + e.cyclicPeak)
            if abs(period - land) < min(snap, gap * 0.15) { period = land }
        }
        return e.cyclicShape(period: period)
    case .decay: return e.cyclicShape(decay: e.cyclicDecay + dy)
    case .sharp: return e.cyclicShape(sharp: e.cyclicSharp + dx / curveParamSpan)
    }
}

/// O `std::round` do motor (meio para longe do zero) nos valores ≥ 0.
func curveRoundHalfUp(_ x: Float) -> Int { Int(floor(x + 0.5)) }

// 1.1.5: Quique em loop / Quique decrescente (`bounce_loop_ease`, core/Math.hpp;
// par do CurveMath.kt). Todos os saltos têm a MESMA duração e ocupam o trecho
// inteiro: a queda (meio arco, 0 → 1) e N arcos balísticos que tocam 1.
// A = saltos (1 + round(A·15)), B = altura, C = decaimento (1 − 0,9·C por salto).
let curveBounceLoopMax = 16
let curveBounceLoopDefault = 6
let curveBounceDecayDefault: Float = 0.35
func curveBounceLoopCount(_ a: Float) -> Int { 1 + min(15, max(0, curveRoundHalfUp(min(1, max(0, a)) * 15))) }
func curveBounceLoopPack(_ count: Int) -> Float { Float(min(curveBounceLoopMax, max(1, count)) - 1) / 15 }
/// `ease_count` (core/Math.hpp): quantidade contínua; perto de um inteiro vale o inteiro.
func curveEaseCount(_ v: Float, _ lo: Float, _ hi: Float) -> Float {
    if !(v > lo) { return lo }
    if v >= hi { return hi }
    let r = floor(v + 0.5)
    return abs(v - r) < 0.002 ? r : v
}
func curveBounceLoop(_ t: Float, _ a: Float, height: Float, decay: Float) -> Float {
    if !(t > 0) { return 0 }
    if t >= 1 { return 1 }
    let n: Float = 1 + curveEaseCount(a * 15, 0, 15)
    let arcs = Int(ceil(n))
    let h0 = min(1, max(0, height))
    let ratio = 1 - 0.9 * min(1, max(0, decay))
    let p = t * (n + 0.5)
    if p < 0.5 { return 4 * p * p }
    let q = p - 0.5
    let k = min(Int(q), arcs - 1)
    // Com fração, o último arco é mais curto e sobe com o quadrado da duração.
    let span: Float = k == arcs - 1 ? n - Float(arcs - 1) : 1
    let u: Float = min(1, max(0, (q - Float(k)) / span))
    let h: Float = h0 * span * span * powf(ratio, Float(k))
    return 1 - 4 * h * u * (1 - u)
}
let curveDefaultBounceLoop = CurveEase(interpolation: 17, x1: curveBounceLoopPack(curveBounceLoopDefault), y1: 1, x2: 0, y2: CurveEase.paramMarker)
let curveDefaultBounceDecay = CurveEase(interpolation: 18, x1: curveBounceLoopPack(curveBounceLoopDefault), y1: 1,
                                        x2: curveBounceDecayDefault, y2: CurveEase.paramMarker)

/// 1.1.5 (dono: "a gente move e ele só pula"): a 1ª puxada numa curva com
/// parâmetros a converte em pontos livres com a MESMA forma e pega o ponto do
/// meio mais perto do dedo, a até `hit` pt; −1 = nenhum (o painel põe um ponto
/// em cima da curva ali). Par do `nearestInnerFreePoint` do CurveMath.kt.
func curveNearestInnerFreePoint(_ p: [Float], location: CGPoint, hit: CGFloat, plot: (Float, Float) -> CGPoint) -> Int {
    let n = p.count / 6
    var best = hit
    var at = -1
    if n > 2 {
        for i in 1..<(n - 1) {
            let q = plot(p[i * 6], p[i * 6 + 1])
            let d = hypot(q.x - location.x, q.y - location.y)
            if d < best { best = d; at = i }
        }
    }
    return at
}

/// O ponto do meio mais perto em x (−1 = só as pontas).
func curveNearestInnerFreePointByX(_ p: [Float], _ x: Float) -> Int {
    let n = p.count / 6
    var best = Float.greatestFiniteMagnitude
    var at = -1
    if n > 2 {
        for i in 1..<(n - 1) where abs(p[i * 6] - x) < best { best = abs(p[i * 6] - x); at = i }
    }
    return at
}

/// `ease_hash01` (core/Math.hpp): a mesma conta em u32.
func curveHash01(_ i: UInt32, _ seed: UInt32) -> Float {
    var h = (i &* 0x9E3779B1) ^ (seed &+ 0x7F4A7C15)
    h ^= h >> 16; h = h &* 0x85EBCA6B; h ^= h >> 13; h = h &* 0xC2B2AE35; h ^= h >> 16
    return Float(h >> 8) * (1 / 16777216)
}

// --- Retorno suave do Repetir (`repeat_return_of`, core/Math.hpp; CurveMath.kt) ---
// A = (vezes − 1 − 0,4·retorno) / 15: round(A·15) dá as mesmas vezes em qualquer
// leitor; retorno 0 = o dente de serra de sempre (projetos antigos iguais).
let curveRepeatReturnPack: Float = 0.4
/// Fração do ciclo que a volta ocupa com o retorno em 1 (metade).
let curveRepeatReturnMaxShare: Float = 0.5

/// O retorno suave (0..1) guardado em `a`; resto < 0,002 (ruído) ou > 0,4 (fora da grade) vale 0.
func curveRepeatReturnOf(_ a: Float) -> Float {
    let v = min(1, max(0, a)) * 15
    let gap = Float(curveRoundHalfUp(v)) - v
    if gap < 0.002 || gap > curveRepeatReturnPack + 0.002 { return 0 }
    return min(1, max(0, gap / curveRepeatReturnPack))
}

/// O A do Repetir com `count` vezes (1..16) e retorno 0..1 (`repeat_pack_count`).
func curveRepeatPack(_ count: Int, _ ret: Float) -> Float {
    let n = min(16, max(1, count))
    let r: Float = n > 1 ? min(1, max(0, ret)) : 0
    return (Float(n - 1) - curveRepeatReturnPack * r) / 15
}

/// Uma subida do Repetir (`repeat_rise`): Hermite com as velocidades de ponta 1−entrada e 1−saída.
func curveRepeatRise(_ u: Float, _ easeIn: Float, _ easeOut: Float) -> Float {
    let remaining = 1 - u
    return u + u * remaining * (easeOut * u - easeIn * remaining)
}

/// `ease_cycle_curve` (core/Math.hpp; CurvePanel.kt `cycleCurve`).
func curveCycle(_ kind: Int, _ t: Float, _ a: Float, _ b: Float, _ c: Float) -> Float {
    if t <= 0 { return 0 }; if t >= 1 { return 1 }
    switch kind {
    case 9:
        let n = Float(2 + min(30, max(0, curveRoundHalfUp(a * 30))))
        return floor(t * n) / n
    case 11:
        let n = Float(1 + min(15, max(0, curveRoundHalfUp(min(1, max(0, a)) * 15))))
        let easeIn = min(1, max(0, b)), easeOut = min(1, max(0, c))
        let ret: Float = n > 1 ? curveRepeatReturnOf(a) : 0
        if ret <= 0 {
            // O dente de serra de sempre (projetos gravados antes do retorno).
            let p = t * n
            return curveRepeatRise(p - floor(p), easeIn, easeOut)
        }
        // Retorno suave: cada ciclo = subida (1−ρ) + volta (ρ); o último só sobe.
        let rho = curveRepeatReturnMaxShare * ret, rise = 1 - rho
        let p = t * (n - rho), k = floor(p)
        if k >= n - 1 { return curveRepeatRise(min(1, max(0, (p - (n - 1)) / rise)), easeIn, easeOut) }
        let f = p - k
        if f < rise { return curveRepeatRise(f / rise, easeIn, easeOut) }
        // A volta de 1 a 0: Hermite com as velocidades da subida nas pontas (sem degrau).
        let s = min(1, max(0, (f - rise) / rho))
        let m0 = (1 - easeOut) * rho / rise, m1 = (1 - easeIn) * rho / rise
        let s2 = s * s, s3 = s2 * s
        return (2 * s3 - 3 * s2 + 1) + (s3 - 2 * s2 + s) * m0 + (s3 - s2) * m1
    case 12:
        let h = 2 * min(8, max(0, curveRoundHalfUp(a * 8))) + 1
        let p = t * Float(h); let k = Int(floor(p)); let f = p - Float(k)
        return k % 2 == 0 ? f : 1 - f
    case 13:
        let n: Float = 1 + curveEaseCount(a * 15, 0, 15)
        let turn: Float = 2 * Float.pi * n
        let rest: Float = n == floor(n) ? 0 : t * sin(turn)
        return t + 0.5 * min(1, max(0, b)) * (sin(turn * t) - rest)
    case 15:
        if b > 0 { return curveCyclicShape(t, a, b, c) }
        let cycles = min(8, max(0, curveRoundHalfUp(a * 8)))
        return 0.5 - 0.5 * cos(Float.pi * Float(2 * cycles + 1) * t)
    case 14:
        let n = 2 + min(30, max(0, curveRoundHalfUp(a * 30)))
        let seed = UInt32(min(1, max(0, c)) * 65535)
        let p = t * Float(n); let k = min(Int(floor(p)), n - 1)
        func level(_ i: Int) -> Float { i <= 0 ? 0 : i >= n ? 1 : curveHash01(UInt32(i), seed) }
        let l0 = level(k), l1 = level(k + 1), f = p - Float(k)
        let smooth = min(1, max(0, b))
        if smooth <= 0 { return l0 }
        let g = min(1, max(0, (f - (1 - smooth)) / smooth))
        return l0 + (l1 - l0) * (g * g * (3 - 2 * g))
    default: return t
    }
}

/// `elastic_ease` (core/Math.hpp; CurvePanel.kt `elasticCurve`): ciclos 1..8 com fração, k = 2 + 16·B.
func curveElastic(_ t: Float, cycles: Float, damping: Float, reverse: Bool) -> Float {
    if t <= 0 { return 0 }; if t >= 1 { return 1 }
    let n: Float = curveEaseCount(cycles * 8, 1, 8)
    let end: Float = n == floor(n) ? 1 : cos(2 * Float.pi * n)
    let k: Float = 2 + 16 * min(1, max(0, damping))
    let time: Float = reverse ? 1 - t : t
    let wave: Float = exp(-k * time) * cos(2 * Float.pi * n * time)
    let v: Float = (1 - wave) / (1 - exp(-k) * end)
    return reverse ? 1 - v : v
}

/// Pontos da curva do trecho no gráfico (t = i/256): o motor amostra este tanto.
let curveSampleCount = 257

/// O valor da curva amostrada em `t` (CurveMath.kt `easeSampleAt`): a reta entre
/// os vizinhos — o ponto do cabeçote fica EM CIMA do traço desenhado.
func curveSampleAt(_ samples: [Float], _ t: Float) -> Float {
    guard let first = samples.first else { return t }
    if samples.count == 1 || t <= 0 { return first }
    if t >= 1 { return samples[samples.count - 1] }
    let x = t * Float(samples.count - 1)
    let i = min(samples.count - 2, max(0, Int(x)))
    let f = x - Float(i)
    return samples[i] + (samples[i + 1] - samples[i]) * f
}

/// Os tipos rápidos ao lado do gráfico (CurveMath.kt `CurveQuickType`).
enum CurveQuickType: CaseIterable {
    case linear, ease, overshoot, elastic, bounce
    var nameKey: String {
        switch self {
        case .linear: return "panel_linear"
        case .ease: return "curve_type_ease"
        case .overshoot: return "curve_type_overshoot"
        case .elastic: return "pn_textpreset_elastic"
        case .bounce: return "pn_textpreset_bounce"
        }
    }
    /// O Quique mantém o identificador antigo do botão (testes de UI).
    var identifier: String {
        switch self {
        case .linear: return "curve.type.linear"
        case .ease: return "curve.type.ease"
        case .overshoot: return "curve.type.overshoot"
        case .elastic: return "curve.type.elastic"
        case .bounce: return "curve.preset.bounce"
        }
    }
}

/// Quique padrão (3 saltos, força 0,5) com os parâmetros gravados.
let curveDefaultBounce = CurveEase(interpolation: 7, x1: 0.375, y1: 0.5, x2: 1, y2: CurveEase.paramMarker)

/// O tipo rápido da curva do trecho (CurveMath.kt `quickTypeOf`); nil = Manter/Degraus.
func curveQuickTypeOf(_ e: CurveEase) -> CurveQuickType? {
    switch e.interpolation {
    case 1: return .linear
    case 2, 3, 4, 5, 6: return .ease
    case 10: return .overshoot
    case 8: return .elastic
    case 7: return .bounce
    default: return nil
    }
}

/// O easing que o botão aplica (CurveMath.kt `quickTypeEase`): o padrão do tipo;
/// tocar no tipo já escolhido mantém os parâmetros.
func curveQuickTypeEase(_ type: CurveQuickType, current: CurveEase) -> CurveEase {
    let same = curveQuickTypeOf(current) == type
    switch type {
    case .linear: return .linear
    case .ease: return same ? current : CurveEase(interpolation: 2, x1: 0.42, y1: 0, x2: 0.58, y2: 1)
    case .overshoot: return same ? current.overshoot() : CurveEase(interpolation: 10, x1: 0, y1: 0, x2: 1, y2: 1).overshoot()
    case .elastic: return same ? current.elastic() : CurveEase(interpolation: 8, x1: 0, y1: 0, x2: 1, y2: 1).elastic()
    case .bounce: return same ? current : curveDefaultBounce
    }
}

// =============================================================================
// Omega painel (área 04, P1-11): o editor de curva no layout da referência
// (par do CurvePanel.kt / CurveMath.kt): grupos Curvas · Saltos e oscilações ·
// Degraus com 4 vagas cada, a alça arrastada de forma RELATIVA e o "Passar do
// ponto" do ⋯.
// =============================================================================

/// Os grupos da coluna da direita (ids `curve.category.<rawValue>`; iguais no Android).
enum CurveCategory: String, CaseIterable {
    case curves, bounces, loops, steps, free
    var nameKey: String {
        switch self {
        case .curves: return "om_curve_cat_curves"
        case .bounces: return "om_curve_cat_bounces"
        case .loops: return "om_curve_cat_loops"
        case .steps: return "om_curve_cat_steps"
        case .free: return "curve_free_category"
        }
    }
}

/// Uma vaga da coluna de presets: o nome e o easing que ela aplica.
struct CurveSlot { let nameKey: String; let ease: CurveEase }

/// 1.2.0 (F10): bézier das alças digitadas (x preso em 0..1, como no arrasto; y em −1..2).
func curveExactBezier(_ v: [Float]) -> CurveEase {
    guard v.count == 4 else { return .linear }
    return CurveEase(interpolation: 2, x1: min(1, max(0, v[0])), y1: min(2, max(-1, v[1])),
                     x2: min(1, max(0, v[2])), y2: min(2, max(-1, v[3])))
}

/// 1.2.0 (F10): uma folha de números (par do `NumberFieldsDialog` do Android).
private struct CurveNumbersSheet: View {
    @Environment(\.dismiss) private var dismiss
    let title: String
    let labels: [String]
    let initial: [Float]
    let tagPrefix: String
    let onApply: ([Float]) -> Void
    @State private var values: [Float] = []

    var body: some View {
        VStack(alignment: .leading, spacing: 12) {
            Text(title).font(.aurea(size: 17)).foregroundStyle(AureaColors.text)
            if values.count == labels.count {
                ForEach(labels.indices, id: \.self) { i in
                    HStack {
                        Text(labels[i]).font(.aurea(size: 13)).foregroundStyle(AureaColors.muted)
                        Spacer()
                        AureaNumberField(value: values[i], format: "%.3f") { values[i] = $0 }
                            .accessibilityLabel(labels[i]).accessibilityIdentifier("\(tagPrefix).\(i)")
                    }
                }
            }
            HStack {
                Button(AureaText.t("common_cancel")) { dismiss() }
                Spacer()
                Button("OK") { onApply(values); dismiss() }
            }
        }
        .padding(20)
        .frame(maxWidth: .infinity, maxHeight: .infinity, alignment: .top)
        .background(AureaColors.curveGraphBackground)
        .onAppear { if values.isEmpty { values = initial } }
    }
}

/// 1.2.0 (F10): quique ou elástico com saltos/ciclos e força/amortecimento digitados.
private struct CurveSpringSheet: View {
    @Environment(\.dismiss) private var dismiss
    let ease: CurveEase
    let onApply: (CurveEase) -> Void
    @State private var elastic = false
    @State private var count: Float = 3
    @State private var amount: Float = 50
    @State private var loaded = false

    private var bounceRef: CurveEase { ease.interpolation == 7 ? ease : CurveEase(interpolation: 7, x1: 3.0 / 8, y1: 0.5, x2: 1, y2: -10) }
    private var elasticRef: CurveEase { ease.interpolation == 8 ? ease : CurveEase(interpolation: 8, x1: 3.0 / 8, y1: 0.5, x2: 1, y2: CurveEase.paramMarker) }

    var body: some View {
        VStack(alignment: .leading, spacing: 12) {
            Text(AureaText.t("f10_spring")).font(.aurea(size: 17)).foregroundStyle(AureaColors.text)
            HStack(spacing: 8) {
                HomeFilterChip(label: AureaText.t("f10_spring_bounce"), selected: !elastic, tag: "curve.spring.bounce") { switchTo(false) }
                HomeFilterChip(label: AureaText.t("f10_spring_elastic"), selected: elastic, tag: "curve.spring.elastic") { switchTo(true) }
            }
            HStack {
                Text(AureaText.t("f10_spring_count")).font(.aurea(size: 13)).foregroundStyle(AureaColors.muted)
                Spacer()
                AureaNumberField(value: count, format: "%.2f") { count = $0 }.accessibilityIdentifier("curve.spring.0")
            }
            HStack {
                Text(AureaText.t(elastic ? "f10_spring_damping" : "f10_spring_bounce_strength")).font(.aurea(size: 13)).foregroundStyle(AureaColors.muted)
                Spacer()
                AureaNumberField(value: amount, format: "%.0f") { amount = $0 }.accessibilityIdentifier("curve.spring.1")
            }
            HStack {
                Button(AureaText.t("common_cancel")) { dismiss() }
                Spacer()
                Button("OK") {
                    let n = min(8, max(1, count))
                    onApply(elastic ? elasticRef.elastic(cycles: n, damping: min(1, max(0, amount / 100)))
                                    : bounceRef.bounce(count: n, strength: min(0.9, max(0.1, amount / 100))))
                    dismiss()
                }
            }
        }
        .padding(20)
        .frame(maxWidth: .infinity, maxHeight: .infinity, alignment: .top)
        .background(AureaColors.curveGraphBackground)
        .onAppear {
            guard !loaded else { return }
            loaded = true
            switchTo(ease.interpolation == 8)
        }
    }

    private func switchTo(_ e: Bool) {
        elastic = e
        count = e ? elasticRef.elasticTurns : bounceRef.bounceHops
        amount = (e ? elasticRef.elasticDamping : bounceRef.bounceStrength) * 100
    }
}

/// 1.2.0 (F10): ímã do gráfico de valor (par do `snapGraphValue` do Android): o valor
/// encosta no dos keys vizinhos ou numa marca redonda quando passa a menos de `tolerance`.
func snapGraphValue(_ raw: Double, neighbors: [Double], gridStep: Double, tolerance: Double) -> Double {
    guard raw.isFinite, tolerance.isFinite, tolerance > 0 else { return raw }
    if let near = neighbors.filter({ $0.isFinite }).min(by: { abs($0 - raw) < abs($1 - raw) }), abs(near - raw) <= tolerance { return near }
    if gridStep.isFinite, gridStep > 0 {
        let grid = (raw / gridStep).rounded() * gridStep
        if abs(grid - raw) <= tolerance { return grid }
    }
    return raw
}

/// Passo "redondo" da grade (1, 2, 5 × 10ⁿ) para uma faixa de valores: ~8 marcas.
func graphGridStep(_ range: Double) -> Double {
    guard range.isFinite, range > 0 else { return 0 }
    let raw = range / 8
    let p = pow(10, floor(log10(raw)))
    let m = raw / p
    return p * (m < 1.5 ? 1 : m < 3.5 ? 2 : m < 7.5 ? 5 : 10)
}

/// Velocidade (unidades por segundo) e influência (%) do trecho, como no After Effects. A conta é do motor.
private struct CurveTemporalSheet: View {
    @EnvironmentObject private var model: AureaModel
    @Environment(\.dismiss) private var dismiss
    let ease: CurveEase
    let seconds: Float
    let delta: Float
    let onApply: ([Float]) -> Void
    @State private var values: [Float] = []
    private let keys = ["om_curve_speed_out", "om_curve_influence_out", "om_curve_speed_in", "om_curve_influence_in"]

    var body: some View {
        VStack(alignment: .leading, spacing: 12) {
            Text(AureaText.t("om_curve_temporal")).font(.aurea(size: 17)).foregroundStyle(AureaColors.text)
            if values.count == 4 {
                ForEach(keys.indices, id: \.self) { i in
                    HStack {
                        Text(AureaText.t(keys[i])).font(.aurea(size: 13)).foregroundStyle(AureaColors.muted)
                        Spacer()
                        AureaNumberField(value: values[i], format: "%.2f") { values[i] = $0 }
                            .accessibilityLabel(AureaText.t(keys[i]))
                    }
                }
            }
            HStack {
                Button(AureaText.t("common_cancel")) { dismiss() }
                Spacer()
                Button("OK") {
                    let handles = model.engine.temporalEase(true, values: values.map { NSNumber(value: $0) }, seconds: seconds, delta: delta).map(\.floatValue)
                    if handles.count == 4 { onApply(handles) }
                    dismiss()
                }
            }
        }
        .padding(20)
        .frame(maxWidth: .infinity, maxHeight: .infinity, alignment: .top)
        .background(AureaColors.curveGraphBackground)
        .onAppear {
            values = model.engine.temporalEase(false, values: ease.handles.map { NSNumber(value: $0) }, seconds: seconds, delta: delta).map(\.floatValue)
        }
    }
}

/// As 4 vagas de cada grupo; "Oscilar" e "Degraus elásticos" esperam o P2-14 (nil).
func curveSlots(_ c: CurveCategory) -> [CurveSlot?] {
    switch c {
    case .curves:
        return [CurveSlot(nameKey: "panel_linear", ease: .linear),
                CurveSlot(nameKey: "pn_ease_in", ease: CurveEase(interpolation: 2, x1: 0.42, y1: 0, x2: 1, y2: 1)),
                CurveSlot(nameKey: "pn_ease_out", ease: CurveEase(interpolation: 2, x1: 0, y1: 0, x2: 0.58, y2: 1)),
                CurveSlot(nameKey: "pn_ease_in_out", ease: CurveEase(interpolation: 2, x1: 0.42, y1: 0, x2: 0.58, y2: 1))]
    case .bounces:
        return [CurveSlot(nameKey: "pn_textpreset_bounce", ease: curveDefaultBounce),
                CurveSlot(nameKey: "pn_textpreset_elastic", ease: CurveEase(interpolation: 8, x1: 0, y1: 0, x2: 1, y2: 1).elastic()),
                CurveSlot(nameKey: "curve_type_overshoot", ease: CurveEase(interpolation: 10, x1: 0, y1: 0, x2: 1, y2: 1).overshoot()),
                // 0.4.6: "Oscilar" = a Onda.
                CurveSlot(nameKey: "curve_type_wave", ease: CurveEase(interpolation: 13, x1: 0, y1: 0, x2: 0, y2: 0).wave()),
                CurveSlot(nameKey: "curve_type_cyclic", ease: CurveEase(interpolation: 15, x1: 0, y1: 0, x2: 0, y2: 0).cyclic())]
    case .loops:
        // 1.1.5: quiques que duram o trecho inteiro (um par de keyframes, N saltos).
        return [CurveSlot(nameKey: "curve_type_bounce_loop", ease: curveDefaultBounceLoop),
                CurveSlot(nameKey: "curve_type_bounce_decay", ease: curveDefaultBounceDecay),
                nil, nil]
    case .steps:
        return [CurveSlot(nameKey: "pn_curve_steps4", ease: CurveEase(interpolation: 9, x1: 0, y1: 0, x2: 1, y2: 1)),
                CurveSlot(nameKey: "pn_ease_hold", ease: CurveEase(interpolation: 0, x1: 0, y1: 0, x2: 1, y2: 1)),
                // 0.4.6: repetição e aleatório.
                CurveSlot(nameKey: "curve_type_repeat", ease: CurveEase(interpolation: 11, x1: 0, y1: 0, x2: 0, y2: 0).repeating(3)),
                CurveSlot(nameKey: "curve_type_pingpong", ease: CurveEase(interpolation: 12, x1: 0, y1: 0, x2: 0, y2: 0).pingPong(3)),
                CurveSlot(nameKey: "curve_type_random", ease: CurveEase(interpolation: 14, x1: 0, y1: 0, x2: 0, y2: 0).random())]
    case .free:
        // Curva LIVRE: cada vaga é o ponto de partida; o motor a converte em pontos editáveis.
        return [CurveSlot(nameKey: "panel_linear", ease: .linear),
                CurveSlot(nameKey: "pn_ease_in_out", ease: CurveEase(interpolation: 2, x1: 0.42, y1: 0, x2: 0.58, y2: 1)),
                CurveSlot(nameKey: "pn_textpreset_elastic", ease: CurveEase(interpolation: 8, x1: 0, y1: 0, x2: 1, y2: 1).elastic()),
                CurveSlot(nameKey: "pn_textpreset_bounce", ease: curveDefaultBounce)]
    }
}

/// O grupo que contém a curva do trecho (o grupo ativo).
func curveCategoryOf(_ e: CurveEase) -> CurveCategory {
    switch e.interpolation {
    case 7, 8, 10, 13, 15: return .bounces
    case 17, 18: return .loops
    case 9, 0, 11, 12, 14: return .steps
    case 16: return .free
    default: return .curves
    }
}

/// A vaga acesa: só em curvas que não são bézier (como na referência).
func curveSlotActive(_ current: CurveEase, _ slot: CurveEase) -> Bool {
    !current.isBezier && current.interpolation != 16 && slot.interpolation == current.interpolation
}

/// Tocar no grupo aplica a 1ª vaga dele; o grupo já ativo não muda a curva.
func curveCategoryEase(_ c: CurveCategory, current: CurveEase) -> CurveEase? {
    // A Livre não troca por uma vaga: o painel converte a curva atual em pontos.
    guard curveCategoryOf(current) != c, c != .free else { return nil }
    return curveSlots(c).first.flatMap { $0?.ease }
}

/// A alça arrastada de forma RELATIVA (CurveMath.kt `dragHandle`).
func curveDragHandle(x0: Float, y0: Float, dx: CGFloat, dy: CGFloat, width: CGFloat, height: CGFloat,
                     low: Float, high: Float, snap: CGFloat, overshoot: Bool) -> (Float, Float) {
    let w = max(1, width), h = max(1, height)
    let span = high - low > 0.001 ? high - low : 0.001
    let x = curveSnapUnit((x0 + Float(dx / w)).clamped(to: 0...1), Float(snap / w))
    let raw = y0 - Float(dy / h) * span
    let y = curveSnapUnit(overshoot ? raw.clamped(to: curveEaseYMin...curveEaseYMax) : raw.clamped(to: 0...1), Float(snap / h) * span)
    return (x, y)
}

/// "Passar do ponto" do ⋯ (vale na sessão; par do `CurveSettings` do Android).
enum CurveSettings { static var overshoot = true }

/// Margem do gráfico da curva (a da referência).
private let curveInset: CGFloat = 15
/// Encaixe da alça nas linhas 0 e 1 (x e y).
private let curveHandleSnap: CGFloat = 10

/// O GRÁFICO DA CURVA (`EasingCurveView`): margem 15. 1.0.8 visual minimalista:
/// grade discreta 4 × 4 (branco 6 %), curva de 2,5 com o degradê do slider
/// (destaque 70 % → 100 %), pontas = ponto de 6, linhas das alças de 1,5 em
/// destaque a 60 %, alças = círculo branco de 14 com sombra macia e halo de 26
/// (destaque 18 %) no dedo; cabeçote tracejado fino a 35 %. Pega a alça mais
/// perto; o arrasto é relativo.
///
/// 1.1.5 (dono: "a gente move e ele só pula... tenho que mover e deixar do jeito
/// que eu quero"; par do `CurveGraph` do CurvePanel.kt): nas curvas sem alças
/// (Quique, Quique em loop, Elástico, Repetir...) arrastar NÃO mexe mais em
/// parâmetros em degraus. A 1ª puxada converte a curva em pontos livres com a
/// MESMA forma (`free_ease_from_curve`), pega o ponto mais perto do dedo (ou põe
/// um em cima da curva ali) e ele segue o dedo sem encaixe; ao soltar fica onde
/// a pessoa deixou (o trecho vira Livre).
struct NativeCurveGraph: View {
    let ease: CurveEase
    /// A curva amostrada pelo MOTOR (`sample_keyframe_ease`); nil = a mesma conta em Swift.
    let samples: [Float]?
    let progress: Float?
    let overshoot: Bool
    let onBegin: () -> Void
    let onChange: (CurveEase) -> Void
    let onEnd: () -> Void
    /// A curva do motor em pontos livres (`free_ease_from_curve`); nil = sem arrasto livre.
    var toFree: (CurveEase) -> [Float]? = { _ in nil }
    /// Um ponto EM CIMA da curva livre no instante x (`free_ease_insert`).
    var insert: ([Float], Float) -> [Float]? = { _, _ in nil }
    /// A curva livre amostrada pelo motor (o que se desenha durante o arrasto).
    var sampler: ([Float]) -> [Float]? = { _ in nil }
    var onFreeBegin: () -> Void = {}
    var onFreeChange: ([Float]) -> Void = { _ in }
    var onFreeEnd: () -> Void = {}
    /// O que o VoiceOver diz do gráfico nas curvas sem alças.
    var description: String = ""
    @State private var drag: HandleDrag?
    /// 1.1.5: o arrasto livre de uma curva com parâmetros (a curva convertida e o ponto no dedo).
    @State private var freeDrag: FreeGrab?
    /// 1.1.5 (dono: "era pra ser do jeito como estava"): a alça de parâmetros de
    /// volta — arrastar no gráfico ajusta quantidade/força como antes.
    @State private var paramDrag: (a0: Float, b0: Float?, ease0: CurveEase, began: Bool, a: Float, b: Float?)?
    /// As quatro alças da Cíclica.
    @State private var cyclicDrag: CyclicDrag?
    private struct CyclicDrag {
        var ease: CurveEase
        var sent: CurveEase
        var distance: [CGFloat]
        var knob: CyclicKnob
        var from = CGSize.zero
        var began = false
    }
    @GestureState private var touching = false
    private struct HandleDrag {
        var first: Bool
        var low: Float
        var high: Float
        var x0: Float
        var y0: Float
        var ease: CurveEase
        var began = false
    }
    private struct FreeGrab {
        var low: Float
        var high: Float
        var ease0: CurveEase
        var moved = false
        var points: [Float]?
        var index = -1
        var draft: [Float]?
        var draftSamples: [Float]?
    }
    private var low: Float { drag?.low ?? freeDrag?.low ?? curveEaseRange(ease, samples: samples).0 }
    private var high: Float {
        if let held = drag?.high ?? freeDrag?.high { return held }
        // Na Cíclica a alça da ponta (suave ou reta) mora acima da curva.
        return curveEaseRange(ease, samples: samples).1 + (ease.interpolation == 15 ? 0.25 : 0)
    }
    var body: some View {
        GeometryReader { geometry in
            ZStack {
                Canvas { context, size in draw(context, size) }
                Canvas { context, size in
                    if let progress {
                        let x = curveInset + CGFloat(progress) * max(1, size.width - 2 * curveInset)
                        var line = Path(); line.move(to: CGPoint(x: x, y: 0)); line.addLine(to: CGPoint(x: x, y: size.height))
                        context.stroke(line, with: .color(.white.opacity(0.35)), style: StrokeStyle(lineWidth: 1, dash: [3, 3]))
                    }
                }
            }.contentShape(Rectangle())
            .accessibilityElement()
            .accessibilityLabel(ease.hasHandles ? cubicBezierLabel(ease) : description)
            .accessibilityIdentifier("curve.easingGraph")
            .gesture(DragGesture(minimumDistance: 0)
                .updating($touching) { _, active, _ in active = true }
                .onChanged { value in move(value, size: geometry.size) }
                .onEnded { _ in finish() })
        }
        .onChange(of: touching) { active in if !active { finish() } }
        .onDisappear { finish() }
        // Gráfico de curva: o tempo (0 → 1) corre para a direita em qualquer idioma.
        .keepLtr()
    }
    private func plot(_ x: Float, _ y: Float, _ size: CGSize, _ lo: Float, _ hi: Float) -> CGPoint {
        let w = max(1, size.width - 2 * curveInset), h = max(1, size.height - 2 * curveInset)
        let span = hi - lo > 0.001 ? hi - lo : 0.001
        return CGPoint(x: curveInset + CGFloat(x) * w, y: curveInset + (1 - CGFloat((y - lo) / span)) * h)
    }
    private func draw(_ context: GraphicsContext, _ size: CGSize) {
        func point(_ x: Float, _ y: Float) -> CGPoint { plot(x, y, size, low, high) }
        func line(_ a: CGPoint, _ b: CGPoint, _ color: Color, _ width: CGFloat, _ dash: [CGFloat] = []) {
            var path = Path(); path.move(to: a); path.addLine(to: b)
            context.stroke(path, with: .color(color), style: StrokeStyle(lineWidth: width, lineCap: dash.isEmpty ? .round : .butt, dash: dash))
        }
        let w = max(1, size.width - 2 * curveInset), h = max(1, size.height - 2 * curveInset)
        let top = point(0, 1).y, bottom = point(0, 0).y
        // Grade discreta 4 × 4 a 6 %, sem borda pesada.
        for index in 0...4 {
            let x = curveInset + w * CGFloat(index) / 4, y = curveInset + h * CGFloat(index) / 4
            line(CGPoint(x: x, y: curveInset), CGPoint(x: x, y: curveInset + h), AureaColors.curveGridLine, 1, [CGFloat]())
            line(CGPoint(x: curveInset, y: y), CGPoint(x: curveInset + w, y: y), AureaColors.curveGridLine, 1, [CGFloat]())
        }
        // 0 e 1: só um tracejado fino a 12 % (com passar do ponto).
        for y in [top, bottom] { line(CGPoint(x: curveInset, y: y), CGPoint(x: curveInset + w, y: y), .white.opacity(0.12), 1, [2, 3]) }
        var curve = Path()
        let free = freeDrag?.draft
        if let free {
            // A curva livre no dedo: a amostra do motor (sem ela, as bézier dos trechos).
            if let values = freeDrag?.draftSamples, values.count >= 2 {
                for (index, v) in values.enumerated() {
                    let q = point(Float(index) / Float(values.count - 1), v)
                    if index == 0 { curve.move(to: q) } else { curve.addLine(to: q) }
                }
            } else if free.count >= 12 {
                curve.move(to: point(free[0], free[1]))
                for i in 0..<(free.count / 6 - 1) {
                    let a = i * 6, b = (i + 1) * 6
                    curve.addCurve(to: point(free[b], free[b + 1]), control1: point(free[a] + free[a + 4], free[a + 1] + free[a + 5]),
                                   control2: point(free[b] + free[b + 2], free[b + 1] + free[b + 3]))
                }
            }
        } else if ease.isBezier && ease.power == 1 {
            let handles = ease.handles
            curve.move(to: point(0, 0))
            curve.addCurve(to: point(1, 1), control1: point(handles[0], handles[1]),
                           control2: point(handles[2], handles[3]))
        } else if ease.interpolation == 11 && ease.repeatReturn <= 0 {
            // Com o retorno suave a curva é contínua: cai no traço amostrado abaixo.
            let cycles = ease.repeatCount
            let span = 1 / Float(cycles)
            for cycle in 0..<cycles {
                let x = Float(cycle) * span
                let next = Float(cycle + 1) / Float(cycles)
                curve.move(to: point(x, 0))
                curve.addCurve(to: point(next, 1),
                               control1: point(x + span / 3, (1 - ease.repeatEaseIn) / 3),
                               control2: point(x + span * 2 / 3, 1 - (1 - ease.repeatEaseOut) / 3))
                if cycle + 1 < cycles { line(point(next, 1), point(next, 0), curveGreen.opacity(0.45), 1, [2, 3]) }
            }
        } else {
            for index in 0...256 {
                let t = Float(index) / 256
                let p = point(t, samples.flatMap { index < $0.count ? $0[index] : nil } ?? ease.transform(t))
                if index == 0 { curve.move(to: p) } else { curve.addLine(to: p) }
            }
        }
        let start = point(0, 0), end = point(1, 1)
        if free == nil && ease.hasHandles {
            // A linha da marca até a alça: fina, em destaque a 60 %.
            let hh = ease.handles
            line(start, point(hh[0], hh[1]), curveGreen.opacity(0.6), 1.5)
            line(end, point(hh[2], hh[3]), curveGreen.opacity(0.6), 1.5)
        }
        // A curva com o degradê do slider (70 % → 100 %).
        context.stroke(curve, with: .linearGradient(Gradient(colors: [curveGreen.opacity(0.7), curveGreen]), startPoint: start, endPoint: end),
                       style: StrokeStyle(lineWidth: 2.5, lineCap: .round, lineJoin: .round))
        for p in [start, end] { context.fill(Path(ellipseIn: CGRect(x: p.x - 3, y: p.y - 3, width: 6, height: 6)), with: .color(curveGreen)) }
        // A alça: círculo branco de 14 com sombra macia e, no dedo, halo de 26 (o polegar do slider).
        func knob(_ c: CGPoint, held: Bool) {
            if held {
                context.fill(Path(ellipseIn: CGRect(x: c.x - 13, y: c.y - 13, width: 26, height: 26)), with: .color(AureaColors.fxThumbHalo))
            }
            var shadowed = context
            shadowed.addFilter(.shadow(color: AureaColors.fxThumbShadow, radius: 2, x: 0, y: 1))
            shadowed.fill(Path(ellipseIn: CGRect(x: c.x - 7, y: c.y - 7, width: 14, height: 14)), with: .color(.white))
        }
        if free == nil && ease.interpolation == 15 {
            let at: [CGPoint] = CyclicKnob.allCases.map { let k = curveCyclicKnob(ease, $0); return point(k.0, k.1) }
            line(start, at[CyclicKnob.decay.rawValue], curveGreen.opacity(0.6), 1.5)
            line(at[CyclicKnob.peak.rawValue], at[CyclicKnob.sharp.rawValue], curveGreen.opacity(0.6), 1.5)
            for k in CyclicKnob.allCases {
                let c = at[k.rawValue]
                knob(c, held: cyclicDrag?.knob == k)
                let dx: CGFloat = k == .decay ? 0 : 3.5, dy: CGFloat = k == .decay ? 3.5 : 0
                line(CGPoint(x: c.x - dx, y: c.y - dy), CGPoint(x: c.x + dx, y: c.y + dy), curveGreen, 1.5)
            }
        } else if free == nil && !ease.hasHandles && ease.isParametric {
            let a: Float = paramDrag?.a ?? ease.paramA
            let b: Float = (paramDrag != nil ? paramDrag?.b : ease.paramB) ?? 0.5
            let c = CGPoint(x: curveInset + CGFloat(curveParamMin + a * curveParamSpan) * w,
                            y: curveInset + (1 - CGFloat(curveParamMin + b * curveParamSpan)) * h)
            knob(c, held: paramDrag != nil)
            line(CGPoint(x: c.x - 3.5, y: c.y), CGPoint(x: c.x + 3.5, y: c.y), curveGreen, 1.5)
            if ease.paramB != nil { line(CGPoint(x: c.x, y: c.y - 3.5), CGPoint(x: c.x, y: c.y + 3.5), curveGreen, 1.5) }
        }
        if let free, let i = freeDrag?.index, i > 0, i < free.count / 6 - 1 {
            // O ponto no dedo (os outros pontos aparecem ao soltar, no gráfico livre).
            knob(point(free[i * 6], free[i * 6 + 1]), held: true)
        } else if free == nil && ease.hasHandles {
            let hh = ease.handles
            for (index, p) in [point(hh[0], hh[1]), point(hh[2], hh[3])].enumerated() {
                knob(p, held: drag.map { ($0.first ? 0 : 1) == index } ?? false)
            }
        }
    }
    private func move(_ value: DragGesture.Value, size: CGSize) {
        guard size.width > 0, size.height > 0 else { return }
        if cyclicDrag != nil || (ease.interpolation == 15 && paramDrag == nil && freeDrag == nil && drag == nil) {
            if cyclicDrag == nil {
                let distance: [CGFloat] = CyclicKnob.allCases.map { k in
                    let at = curveCyclicKnob(ease, k)
                    let p = plot(at.0, at.1, size, low, high)
                    return hypot(value.startLocation.x - p.x, value.startLocation.y - p.y)
                }
                cyclicDrag = CyclicDrag(ease: ease, sent: ease, distance: distance, knob: curvePickCyclicKnob(distance, vertical: nil))
            }
            guard var c = cyclicDrag else { return }
            let t = value.translation
            if !c.began {
                guard hypot(t.width, t.height) >= 6 else { return }
                c.began = true
                c.from = t   // sem o salto da folga do toque
                c.knob = curvePickCyclicKnob(c.distance, vertical: abs(t.height) > abs(t.width))
                onBegin()
            }
            let w = Float(max(1, size.width - 2 * curveInset)), h = Float(max(1, size.height - 2 * curveInset))
            let dx: Float = Float(t.width - c.from.width) / w
            let dy: Float = -Float(t.height - c.from.height) / h * (high - low)
            let next = curveDragCyclic(c.ease, c.knob, dx: dx, dy: dy, snap: 4 / w)
            let changed = next != c.sent
            c.sent = next
            cyclicDrag = c
            if changed { onChange(next) }
            return
        }
        // Curva com parâmetros (Quique, Elástico, loops...): a alça ajusta os
        // parâmetros como antes (horizontal A, vertical B).
        if paramDrag != nil || (freeDrag == nil && !ease.hasHandles && ease.isParametric) {
            if paramDrag == nil { paramDrag = (ease.paramA, ease.paramB, ease, false, ease.paramA, ease.paramB) }
            guard var p = paramDrag else { return }
            if !p.began {
                guard hypot(value.translation.width, value.translation.height) >= 3 else { return }
                p.began = true; onBegin()
            }
            let w = Float(max(1, size.width - 2 * curveInset)), h = Float(max(1, size.height - 2 * curveInset))
            // A alça anda com o dedo, mesmo nas curvas de quantidade inteira.
            let dx: Float = Float(value.translation.width) / (w * curveParamSpan)
            let dy: Float = Float(value.translation.height) / (h * curveParamSpan)
            p.a = min(1, max(0, p.a0 + dx))
            p.b = p.b0.map { min(1, max(0, $0 - dy)) }
            paramDrag = p
            let next = p.ease0.withParams(p.a, p.b)
            if next.interpolation != ease.interpolation || next.x1 != ease.x1 || next.y1 != ease.y1 || next.y2 != ease.y2 { onChange(next) }
            return
        }
        // Curva sem alças: o arrasto vira curva LIVRE (o gesto continua aqui mesmo
        // depois que o trecho já virou Livre, até soltar).
        if freeDrag != nil || (!ease.hasHandles && ease.interpolation != 16) {
            if freeDrag == nil { freeDrag = FreeGrab(low: low, high: high, ease0: ease) }
            guard var grab = freeDrag else { return }
            if !grab.moved {
                guard hypot(value.translation.width, value.translation.height) >= 3 else { return }
                grab.moved = true
            }
            let w = max(1, size.width - 2 * curveInset), h = max(1, size.height - 2 * curveInset)
            if grab.points == nil {
                guard let base = toFree(grab.ease0), base.count >= 12 else { freeDrag = grab; return }
                let lo = grab.low, hi = grab.high
                var points = base
                var at = curveNearestInnerFreePoint(base, location: value.startLocation, hit: curveFreeHit) { plot($0, $1, size, lo, hi) }
                let x = Float(min(1, max(0, (value.startLocation.x - curveInset) / w)))
                if at < 0, let next = insert(base, x) {
                    // Longe dos pontos: um ponto EM CIMA da curva no instante do toque.
                    points = next
                    at = curveNearestInnerFreePointByX(next, x)
                }
                if at < 0 { at = curveNearestInnerFreePointByX(points, x) }
                guard at > 0 else { freeDrag = grab; return }
                grab.points = points
                grab.index = at
                onFreeBegin()
            }
            guard let p0 = grab.points else { freeDrag = grab; return }
            // O ponto anda EXATAMENTE o que o dedo andou (sem encaixe): fica onde a pessoa soltar.
            let span = grab.high - grab.low > 0.001 ? grab.high - grab.low : 0.001
            let i = grab.index
            guard let next = freeEaseMovePoint(p0, index: i, x: p0[i * 6] + Float(value.translation.width / w),
                                               y: p0[i * 6 + 1] - Float(value.translation.height / h) * span) else { freeDrag = grab; return }
            grab.draft = next
            grab.draftSamples = sampler(next)
            freeDrag = grab
            onFreeChange(next)
            return
        }
        if drag == nil {
            guard ease.hasHandles else { return }
            let h = ease.handles
            let a = plot(h[0], h[1], size, low, high), b = plot(h[2], h[3], size, low, high)
            let which = curveGrabHandle(value.startLocation, (a, b), start: plot(0, 0, size, low, high), end: plot(1, 1, size, low, high))
            drag = HandleDrag(first: which == 0, low: low, high: high, x0: which == 0 ? h[0] : h[2], y0: which == 0 ? h[1] : h[3],
                ease: CurveEase(interpolation: 2, x1: h[0], y1: h[1], x2: h[2], y2: h[3], power: ease.isBezier ? ease.power : 1))
        }
        guard var current = drag else { return }
        // Um toque sem arrasto não mexe em nada.
        if !current.began { guard hypot(value.translation.width, value.translation.height) >= 3 else { return } }
        let (x, y) = curveDragHandle(x0: current.x0, y0: current.y0, dx: value.translation.width, dy: value.translation.height,
                                     width: max(1, size.width - 2 * curveInset), height: max(1, size.height - 2 * curveInset),
                                     low: current.low, high: current.high, snap: curveHandleSnap, overshoot: overshoot)
        guard x.isFinite, y.isFinite else { return }
        if !current.began { current.began = true; onBegin() }
        if current.first { current.ease.x1 = x; current.ease.y1 = y } else { current.ease.x2 = x; current.ease.y2 = y }
        drag = current; onChange(current.ease)
    }
    private func finish() {
        if let c = cyclicDrag {
            cyclicDrag = nil
            if c.began { onEnd() }
            return
        }
        if let p = paramDrag {
            paramDrag = nil
            if p.began { onEnd() }
            else if p.ease0.interpolation == 14 {
                // Toque sem arrastar no Aleatório: sorteia outro desenho.
                onBegin()
                onChange(p.ease0.random(seed: Float((Int(p.ease0.randomSeed * 65535) + 7919) % 65536) / 65535))
                onEnd()
            }
            return
        }
        if let grab = freeDrag {
            freeDrag = nil
            if grab.points != nil { onFreeEnd() }
            else if !grab.moved && grab.ease0.interpolation == 14 {
                // Toque sem arrastar no Aleatório: sorteia outro desenho.
                onBegin()
                onChange(grab.ease0.random(seed: Float((Int(grab.ease0.randomSeed * 65535) + 7919) % 65536) / 65535))
                onEnd()
            }
            return
        }
        let began = drag?.began == true; drag = nil
        if began { onEnd() }
    }
}

// =============================================================================
// Curva LIVRE (`Interpolation::FreeCurve`, animation/FreeEase.hpp; par do
// CurveMath.kt): pontos [x, y, inX, inY, outX, outY] (alças relativas ao ponto).
// As pontas ficam em (0,0) e (1,1); as do meio vão a qualquer y em −4..5. A
// conta e a amostragem são do motor; aqui só as regras do arrasto (as mesmas do
// `free_ease_sanitize`).
// =============================================================================
let curveFreeYMin: Float = -4
let curveFreeYMax: Float = 5
let curveFreeMinGap: Float = 0.001
private let curveFreeHandleY: Float = (curveFreeYMax - curveFreeYMin) * 2
/// Alvo do dedo no gráfico livre: ponto i, ou alça = curveFreeHandleTag + 2·i + lado (0 chegada, 1 saída).
private let curveFreeHandleTag = 1000
/// Raio do toque nos pontos e alças (o `HANDLE_HIT` do Android).
private let curveFreeHit: CGFloat = 28

/// As alças cabem no trecho vizinho (x) e na faixa (y), como o motor as guarda.
func freeEaseClampHandles(_ p: [Float]) -> [Float] {
    let n = p.count / 6
    guard n >= 2 else { return p }
    var q = p
    q[2] = 0; q[3] = 0
    q[(n - 1) * 6 + 4] = 0; q[(n - 1) * 6 + 5] = 0
    for i in 0..<(n - 1) {
        let dx = max(0, q[(i + 1) * 6] - q[i * 6])
        q[i * 6 + 4] = min(dx, max(0, q[i * 6 + 4]))
        q[i * 6 + 5] = min(curveFreeHandleY, max(-curveFreeHandleY, q[i * 6 + 5]))
        q[(i + 1) * 6 + 2] = min(0, max(-dx, q[(i + 1) * 6 + 2]))
        q[(i + 1) * 6 + 3] = min(curveFreeHandleY, max(-curveFreeHandleY, q[(i + 1) * 6 + 3]))
    }
    return q
}

/// Arrasta o ponto `index` (só os do meio): x entre os vizinhos, y em −4..5; as alças vão junto. nil = não anda.
func freeEaseMovePoint(_ p: [Float], index: Int, x: Float, y: Float) -> [Float]? {
    let n = p.count / 6
    guard index > 0, index < n - 1 else { return nil }
    let lo = p[(index - 1) * 6] + curveFreeMinGap, hi = p[(index + 1) * 6] - curveFreeMinGap
    guard hi > lo else { return nil }
    var q = p
    q[index * 6] = min(hi, max(lo, x))
    q[index * 6 + 1] = min(curveFreeYMax, max(curveFreeYMin, y))
    return freeEaseClampHandles(q)
}

/// Arrasta a alça `side` (0 chegada, 1 saída) do ponto `index` para (hx, hy) relativo ao ponto.
/// Num ponto do meio a alça oposta segue alinhada (o comprimento dela): a curva continua lisa.
func freeEaseMoveHandle(_ p: [Float], index: Int, side: Int, hx: Float, hy: Float, smooth: Bool = true) -> [Float]? {
    let n = p.count / 6
    guard index >= 0, index < n, !(side == 0 && index == 0), !(side == 1 && index == n - 1) else { return nil }
    var q = p
    let o = index * 6
    let ix = side == 0 ? o + 2 : o + 4, iy = ix + 1
    q[ix] = side == 0 ? min(0, hx) : max(0, hx)
    q[iy] = hy
    if smooth && index > 0 && index < n - 1 {
        let jx = side == 0 ? o + 4 : o + 2, jy = jx + 1
        let len = (q[jx] * q[jx] + q[jy] * q[jy]).squareRoot(), dir = (q[ix] * q[ix] + q[iy] * q[iy]).squareRoot()
        if len > 1e-5 && dir > 1e-5 { q[jx] = -q[ix] / dir * len; q[jy] = -q[iy] / dir * len }
    }
    return freeEaseClampHandles(q)
}

/// Faixa vertical do gráfico livre: curva amostrada, pontos e alças, com 0..1 e 8 % de folga.
func freeEaseRange(_ points: [Float], samples: [Float]?) -> (Float, Float) {
    var lo: Float = 0, hi: Float = 1
    for v in samples ?? [] where v.isFinite { lo = min(lo, v); hi = max(hi, v) }
    for i in 0..<(points.count / 6) {
        let y = points[i * 6 + 1]
        for v in [y, y + points[i * 6 + 3], y + points[i * 6 + 5]] where v.isFinite { lo = min(lo, v); hi = max(hi, v) }
    }
    let pad = (hi - lo) * 0.08
    return (lo - pad, hi + pad)
}

/// O GRÁFICO DA CURVA LIVRE (par do `FreeCurveGraph` do CurvePanel.kt): os pontos
/// e, no ponto escolhido, as duas alças. Arrastar um ponto do meio o move (x entre
/// os vizinhos, y em −4..5, acima de 1 e abaixo de 0); arrastar uma alça a
/// gira/estica (a oposta segue alinhada). Toque duplo ou toque longo num ponto do
/// meio o tira; fora dos pontos, põe um ponto EM CIMA da curva naquele instante.
/// A curva desenhada é a que o motor amostra; arrastar = um desfazer.
private struct NativeFreeCurveGraph: View {
    let points: [Float]
    let samples: [Float]?
    let progress: Float?
    let description: String
    let sampler: ([Float]) -> [Float]?
    let onBegin: () -> Void
    let onChange: ([Float]) -> Void
    let onEnd: () -> Void
    let onSet: ([Float]) -> Void
    let insert: ([Float], Float) -> [Float]?
    let remove: ([Float], Int) -> [Float]?
    @State private var selected = -1
    @State private var drag: FreeDrag?
    @State private var lastTap: (time: Date, location: CGPoint)?
    @GestureState private var touching = false
    private struct FreeDrag {
        var target: Int
        var points0: [Float]
        var low: Float
        var high: Float
        var start: Date
        var startLocation: CGPoint
        var moved = false
        var began = false
        var draft: [Float]?
        var draftSamples: [Float]?
    }
    private var shown: [Float] { drag?.draft ?? points }
    private var drawn: [Float]? { drag?.draft != nil ? drag?.draftSamples : samples }
    private var range: (Float, Float) {
        if let drag { return (drag.low, drag.high) }
        return freeEaseRange(points, samples: samples)
    }
    var body: some View {
        GeometryReader { geometry in
            ZStack {
                Canvas { context, size in draw(context, size) }
                Canvas { context, size in
                    if let progress {
                        let x = curveInset + CGFloat(progress) * max(1, size.width - 2 * curveInset)
                        var line = Path(); line.move(to: CGPoint(x: x, y: 0)); line.addLine(to: CGPoint(x: x, y: size.height))
                        context.stroke(line, with: .color(.white.opacity(0.35)), style: StrokeStyle(lineWidth: 1, dash: [3, 3]))
                    }
                }
            }.contentShape(Rectangle())
            .accessibilityElement()
            .accessibilityLabel(description)
            .accessibilityIdentifier("curve.freeGraph")
            .gesture(DragGesture(minimumDistance: 0)
                .updating($touching) { _, active, _ in active = true }
                .onChanged { value in move(value, size: geometry.size) }
                .onEnded { value in finish(value, size: geometry.size) })
        }
        // Gesto cancelado: fecha depois do onEnded (se ele vier), para o toque duplo valer.
        .onChange(of: touching) { active in if !active { DispatchQueue.main.async { finish(nil, size: .zero) } } }
        .onDisappear { finish(nil, size: .zero) }
        .keepLtr()
    }
    private func plot(_ x: Float, _ y: Float, _ size: CGSize, _ lo: Float, _ hi: Float) -> CGPoint {
        let w = max(1, size.width - 2 * curveInset), h = max(1, size.height - 2 * curveInset)
        let span = hi - lo > 0.001 ? hi - lo : 0.001
        return CGPoint(x: curveInset + CGFloat(x) * w, y: curveInset + (1 - CGFloat((y - lo) / span)) * h)
    }
    private func draw(_ context: GraphicsContext, _ size: CGSize) {
        let (lo, hi) = range
        func point(_ x: Float, _ y: Float) -> CGPoint { plot(x, y, size, lo, hi) }
        func line(_ a: CGPoint, _ b: CGPoint, _ color: Color, _ width: CGFloat, _ dash: [CGFloat] = []) {
            var path = Path(); path.move(to: a); path.addLine(to: b)
            context.stroke(path, with: .color(color), style: StrokeStyle(lineWidth: width, lineCap: dash.isEmpty ? .round : .butt, dash: dash))
        }
        let w = max(1, size.width - 2 * curveInset), h = max(1, size.height - 2 * curveInset)
        for index in 0...4 {
            let x = curveInset + w * CGFloat(index) / 4, y = curveInset + h * CGFloat(index) / 4
            line(CGPoint(x: x, y: curveInset), CGPoint(x: x, y: curveInset + h), AureaColors.curveGridLine, 1, [CGFloat]())
            line(CGPoint(x: curveInset, y: y), CGPoint(x: curveInset + w, y: y), AureaColors.curveGridLine, 1, [CGFloat]())
        }
        for y in [point(0, 1).y, point(0, 0).y] { line(CGPoint(x: curveInset, y: y), CGPoint(x: curveInset + w, y: y), .white.opacity(0.12), 1, [2, 3]) }
        let p = shown
        let n = p.count / 6
        var curve = Path()
        if let values = drawn, values.count >= 2 {
            for (index, v) in values.enumerated() {
                let q = point(Float(index) / Float(values.count - 1), v)
                if index == 0 { curve.move(to: q) } else { curve.addLine(to: q) }
            }
        } else if n >= 2 {
            // Sem o motor: as bézier dos trechos direto.
            curve.move(to: point(p[0], p[1]))
            for i in 0..<(n - 1) {
                let a = i * 6, b = (i + 1) * 6
                curve.addCurve(to: point(p[b], p[b + 1]), control1: point(p[a] + p[a + 4], p[a + 1] + p[a + 5]),
                               control2: point(p[b] + p[b + 2], p[b + 1] + p[b + 3]))
            }
        }
        let start = point(0, 0), end = point(1, 1)
        context.stroke(curve, with: .linearGradient(Gradient(colors: [curveGreen.opacity(0.7), curveGreen]), startPoint: start, endPoint: end),
                       style: StrokeStyle(lineWidth: 2.5, lineCap: .round, lineJoin: .round))
        func dot(_ c: CGPoint, _ r: CGFloat, _ color: Color) {
            context.fill(Path(ellipseIn: CGRect(x: c.x - r, y: c.y - r, width: 2 * r, height: 2 * r)), with: .color(color))
        }
        let s = selected
        let held = drag?.target ?? -1
        if s >= 0 && s < n {
            let o = s * 6
            let c = point(p[o], p[o + 1])
            for side in 0...1 {
                if (side == 0 && s == 0) || (side == 1 && s == n - 1) { continue }
                let hp = point(p[o] + p[o + 2 + side * 2], p[o + 1] + p[o + 3 + side * 2])
                line(c, hp, curveGreen.opacity(0.6), 1.5)
                if held == curveFreeHandleTag + 2 * s + side { dot(hp, 13, AureaColors.fxThumbHalo) }
                dot(hp, 5, .white); dot(hp, 3, curveGreen)
            }
        }
        for i in 0..<n {
            let c = point(p[i * 6], p[i * 6 + 1])
            if i == s && i > 0 && i < n - 1 {
                if held == i { dot(c, 13, AureaColors.fxThumbHalo) }
                var shadowed = context
                shadowed.addFilter(.shadow(color: AureaColors.fxThumbShadow, radius: 2, x: 0, y: 1))
                shadowed.fill(Path(ellipseIn: CGRect(x: c.x - 7, y: c.y - 7, width: 14, height: 14)), with: .color(.white))
            } else if i == 0 || i == n - 1 {
                dot(c, i == s ? 5 : 3, curveGreen)
            } else {
                dot(c, 6, .white); dot(c, 4, curveGreen)
            }
        }
    }
    private func move(_ value: DragGesture.Value, size: CGSize) {
        guard size.width > 0, size.height > 0 else { return }
        let n = points.count / 6
        guard n >= 2 else { return }
        if drag == nil {
            let (lo, hi) = range
            // O alvo mais perto: os pontos primeiro (empate fica com o ponto), depois as alças do escolhido.
            var target = -1
            var best = curveFreeHit
            for i in 0..<n {
                let q = plot(points[i * 6], points[i * 6 + 1], size, lo, hi)
                let d = hypot(q.x - value.startLocation.x, q.y - value.startLocation.y)
                if d < best { best = d; target = i }
            }
            if selected >= 0 && selected < n {
                for side in 0...1 {
                    if (side == 0 && selected == 0) || (side == 1 && selected == n - 1) { continue }
                    let o = selected * 6
                    let q = plot(points[o] + points[o + 2 + side * 2], points[o + 1] + points[o + 3 + side * 2], size, lo, hi)
                    let d = hypot(q.x - value.startLocation.x, q.y - value.startLocation.y)
                    if d < best { best = d; target = curveFreeHandleTag + 2 * selected + side }
                }
            }
            if target >= 0 && target < n { selected = target }
            drag = FreeDrag(target: target, points0: points, low: lo, high: hi, start: value.time, startLocation: value.startLocation)
        }
        guard var current = drag else { return }
        if !current.moved {
            guard hypot(value.translation.width, value.translation.height) >= 3 else { return }
            current.moved = true
        }
        guard current.target >= 0 else { drag = current; return }
        let w = Float(max(1, size.width - 2 * curveInset)), h = Float(max(1, size.height - 2 * curveInset))
        let span = current.high - current.low > 0.001 ? current.high - current.low : 0.001
        let dx = Float(value.translation.width) / w, dy = -Float(value.translation.height) / h * span
        let p0 = current.points0
        let next: [Float]?
        if current.target >= curveFreeHandleTag {
            let i = (current.target - curveFreeHandleTag) / 2, side = (current.target - curveFreeHandleTag) % 2
            next = freeEaseMoveHandle(p0, index: i, side: side, hx: p0[i * 6 + 2 + side * 2] + dx, hy: p0[i * 6 + 3 + side * 2] + dy)
        } else {
            let i = current.target
            next = freeEaseMovePoint(p0, index: i, x: p0[i * 6] + dx, y: p0[i * 6 + 1] + dy)
        }
        guard let next else { drag = current; return }
        if !current.began { current.began = true; onBegin() }
        current.draft = next
        current.draftSamples = sampler(next)
        drag = current
        onChange(next)
    }
    private func finish(_ value: DragGesture.Value?, size: CGSize) {
        guard let current = drag else { return }
        drag = nil
        if current.began { onEnd() }
        guard !current.moved, let value else { return }
        // Toque sem arrasto: duplo (ou longo) põe/tira ponto; simples só escolhe.
        let n = current.points0.count / 6
        let long = value.time.timeIntervalSince(current.start) >= 0.5
        let double = lastTap.map { current.start.timeIntervalSince($0.time) <= 0.35
            && hypot($0.location.x - current.startLocation.x, $0.location.y - current.startLocation.y) <= curveFreeHit } ?? false
        if !long && !double {
            lastTap = (current.start, current.startLocation)
            if current.target < 0 { selected = -1 }
            return
        }
        lastTap = nil
        let p0 = current.points0
        if current.target >= 1 && current.target < n - 1 {
            if let next = remove(p0, current.target) { selected = -1; onSet(next) }
        } else if current.target < curveFreeHandleTag {
            let x = Float((current.startLocation.x - curveInset) / max(1, size.width - 2 * curveInset))
            if let next = insert(p0, x) {
                var at = -1
                for i in 1..<max(1, next.count / 6 - 1) where abs(next[i * 6] - x) < 0.001 { at = i }
                selected = at
                onSet(next)
            }
        }
    }
}

/// Miniatura de uma curva (vagas e grupos): a curva amostrada pelo motor (1.0.8: 28,
/// traço 1,5; acesa em destaque, senão texto a 75 %).
private struct CurveTypeThumbnail: View {
    let points: [Float]
    let active: Bool
    var tint: Color? = nil
    var body: some View {
        Canvas { context, size in
            guard points.count >= 2 else { return }
            let range = curveEaseRange(CurveEase(interpolation: 0, x1: 0, y1: 0, x2: 1, y2: 1), samples: points)
            let pad: CGFloat = 3, w = size.width - 2 * pad, h = size.height - 2 * pad
            var path = Path()
            for (index, v) in points.enumerated() {
                let p = CGPoint(x: pad + w * CGFloat(index) / CGFloat(points.count - 1),
                                y: pad + h - CGFloat((v - range.0) / (range.1 - range.0)) * h)
                if index == 0 { path.move(to: p) } else { path.addLine(to: p) }
            }
            let ink: Color = tint ?? (active ? curveGreen : AureaColors.railIconInk)
            context.stroke(path, with: .color(ink), style: StrokeStyle(lineWidth: 1.5, lineCap: .round))
        }
        .frame(width: PanelMetrics.curveThumb, height: PanelMetrics.curveThumb)
    }
}

/// A pílula da vaga/grupo aceso (1.0.8 visual minimalista): destaque a 22 % e
/// contorno fino; o resto transparente. Par do `Modifier.curvePick` do CurvePanel.kt.
private struct CurvePick: ViewModifier {
    let active: Bool
    func body(content: Content) -> some View {
        content
            .background(active ? AureaColors.fxSegmentPick : Color.clear, in: RoundedRectangle(cornerRadius: 8))
            .overlay { if active { RoundedRectangle(cornerRadius: 8).strokeBorder(AureaColors.fxPickLine, lineWidth: 1) } }
    }
}

/// 1.1.5: a Edição desenha o gráfico por cima da prévia (`preview`), pula a barra de
/// reprodução e a faixa da camada (`gap`) e põe as ferramentas embaixo.
struct StudioCurveFrame {
    let preview: CGFloat
    let gap: CGFloat
}

private struct CurvePanelBackground: ViewModifier {
    let filled: Bool
    func body(content: Content) -> some View {
        if filled { content.contentShape(Rectangle()).background(AureaColors.panelFrameBackground, ignoresSafeAreaEdges: []) }
        else { content }
    }
}

@MainActor
struct NativeCurvePanel: View {
    @EnvironmentObject private var model: AureaModel
    @Environment(\.dismiss) private var dismissExpanded
    var expanded = false
    var showsPlayback = false
    var studio: StudioCurveFrame? = nil
    @State private var fullscreen = false
    @State private var ease = CurveEase.linear
    /// A curva do trecho amostrada pelo motor (o que o gráfico desenha).
    @State private var samples: [Float]?
    /// As miniaturas das vagas e dos grupos, amostradas pelo motor uma vez.
    @State private var thumbnails: [String: [Float]] = [:]
    /// As curvas que a pessoa salvou (Presets › Curva).
    @State private var saved: [(name: String, ease: CurveEase)] = []
    @State private var menuOpen = false
    @State private var overshoot = CurveSettings.overshoot
    @State private var temporalOpen = false
    // 1.2.0 (F10): alças exatas e quique/elástico com números (par do CurvePanel.kt).
    @State private var exactOpen = false
    @State private var springOpen = false
    @State private var repeatEasingOpen = false
    @State private var repeatDraft: CurveEase?
    /// 1.1.5: os parâmetros (saltos, altura...) numa folha própria — arrastar no
    /// gráfico agora move a curva livremente em vez de pular (par do CurvePanel.kt).
    @State private var paramsOpen = false
    /// A 1ª puxada numa curva com parâmetros vira curva LIVRE no meio do gesto: o
    /// gráfico de parâmetros continua na tela até soltar (trocar de gráfico no
    /// meio cancelaria o arrasto e a curva "pularia").
    @State private var freeDragHold = false
    /// Curva LIVRE do trecho: os pontos do motor (nil = o trecho não é livre).
    @State private var freePoints: [Float]?
    private var graphMode: Int { model.curveGraphMode }
    private struct Segment {
        let start: KeyframeItem
        let end: KeyframeItem
        let index: Int
        var id: String { start.id }
    }
    private var layer: Int64 { model.primarySelection ?? 0 }
    private var track: [KeyframeItem] {
        (model.keysForLayer(layer) ?? []).filter {
            // Relatório #31: inclui a chave escondida pelo corte do clipe (o motor decide o trecho).
            $0.property == model.curveProperty && (model.curveProperty < 31 ||
                ($0.effectIndex == model.curveEffect && $0.paramIndex == model.curveParam))
        }.sorted { $0.time < $1.time }
    }
    private func compositionFrame(_ local: Int32) -> Int64? {
        guard let row = model.selectedLayer, row.id == layer else { return nil }
        return Int64(local) + Int64(row.startFrame) - Int64(row.offsetFrames)
    }
    private func navigation(at frame: Int64) -> [String: NSNumber]? {
        model.engine.keyframeNavigation(layer, property: model.curveProperty, effect: model.curveEffect,
                                       param: model.curveParam, compositionFrame: frame)
    }
    private func navigation(local: Int32) -> [String: NSNumber]? {
        guard let frame = compositionFrame(local) else { return nil }
        return navigation(at: frame)
    }
    private var segment: Segment? {
        let keys = track
        guard keys.count >= 2, let selected = model.curveSelectedTime,
              let query = navigation(local: selected), (query["flags"]?.uint32Value ?? 0) & 8 != 0,
              let start = query["segmentStart"]?.int64Value, let end = query["segmentEnd"]?.int64Value,
              let index = keys.firstIndex(where: { Int64($0.time) == start }),
              let arrival = keys.first(where: { Int64($0.time) == end }) else { return nil }
        return Segment(start: keys[index], end: arrival, index: index)
    }
    private func progress(_ segment: Segment) -> Float? {
        let frame = model.localPlayhead
        guard frame >= segment.start.time, frame < segment.end.time, segment.end.time > segment.start.time else { return nil }
        return Float(Int64(frame) - Int64(segment.start.time)) / Float(Int64(segment.end.time) - Int64(segment.start.time))
    }
    /// Velocidade: só o grupo Curvas responde (as outras curvas não se dividem).
    private var onlyBezier: Bool { model.curveProperty == 39 }

    var body: some View {
        Group {
            if let segment {
                Group {
                if let studio { studioLayout(segment, studio) } else if onTrail { trailLayout(segment) } else {
                HStack(spacing: 0) {
                    leftColumn(segment)
                    divider
                    VStack(spacing: 0) {
                        // Os parâmetros (Quique, Elástico, Passar do ponto) numa faixa no TOPO do gráfico.
                        graphArea(segment)
                        // Bugs 0.3.4 (bug 10): no gráfico de Valor/Velocidade a faixa ◀ ▶
                        // ficava POR CIMA da base do gráfico e tomava o toque dos pontos de
                        // valor baixo. Aqui ela fica ABAIXO dele (par do CurvePanel.kt).
                        // 0.4.0: também na Curva. Por cima, a faixa tomava o toque da alça
                        // de baixo (y perto de 0): "o slider de baixo às vezes não mexe".
                        segmentNavigation(segment)
                    }
                    .frame(maxWidth: .infinity, maxHeight: .infinity)
                    .background(AureaColors.curveGraphBackground)
                    if graphMode == 0 {
                        divider
                        presetColumn(segment)
                        groupColumn(segment)
                    }
                }
                }
                }
                .sheet(isPresented: $temporalOpen) {
                    CurveTemporalSheet(ease: ease,
                        seconds: Float(segment.end.time - segment.start.time) / Float(model.compositionFps > 0 ? model.compositionFps : 30),
                        delta: segment.end.value - segment.start.value) { handles in
                        set(CurveEase(interpolation: 2, x1: handles[0], y1: handles[1], x2: handles[2], y2: handles[3]), to: segment.start, label: "velocidade e influência")
                    }
                }
                .sheet(isPresented: $exactOpen) {
                    CurveNumbersSheet(title: AureaText.t("f10_exact_handles"), labels: ["x1", "y1", "x2", "y2"],
                                      initial: ease.handles, tagPrefix: "curve.exact") { v in
                        set(curveExactBezier(v), to: segment.start, label: "alças exatas")
                    }
                }
                .sheet(isPresented: $springOpen) {
                    CurveSpringSheet(ease: ease) { e in set(e, to: segment.start, label: "quique exato") }
                }
                .sheet(isPresented: $repeatEasingOpen, onDismiss: { repeatDraft = nil }) { repeatEasingSheet(segment) }
                .sheet(isPresented: $paramsOpen) { paramsSheet(segment) }
            } else {
                VStack(spacing: 12) {
                    Text(AureaText.t(model.curveSelectedTime == nil ? "panel_toque_num_keyframe_timeline_npara_editar" : "panel_crie_pelo_menos_2_keyframes_npara"))
                        .font(.aurea(size: 13)).foregroundStyle(AureaColors.muted).multilineTextAlignment(.center)
                    Button(action: back) {
                        Text(AureaText.t("panel_voltar")).font(.aurea(size: 15)).foregroundStyle(AureaColors.accent)
                            .padding(.horizontal, 16).padding(.vertical, 8)
                    }.buttonStyle(AureaPressStyle(shrink: 1))
                }.frame(maxWidth: .infinity, maxHeight: .infinity)
                .padding(.top, studioTop)
                .onAppear {
                    // Correção #5 (0.4.4): antes de voltar, procura um trecho que exista
                    // (par do `recoverCurveSegment` do Android); só sem nenhum avisa e volta.
                    if model.curveSelectedTime != nil && !recoverSegment() && !curveEditable(track) {
                        model.toast = AureaText.t("pn_curve_need_two_keys"); back()
                    }
                }
            }
        }.clipped()
        // Na Edição o vão da barra de reprodução fica livre para o toque.
        .modifier(CurvePanelBackground(filled: studio == nil && !onTrail))
        .accessibilityElement(children: .contain).accessibilityIdentifier("curve.panel")
        .safeAreaInset(edge: .bottom, spacing: 0) {
            if expanded || showsPlayback { playbackControl }
        }
        .overlay {
            if expanded {
                ZStack {
                    if let request = model.namePrompt {
                        AureaNamePrompt(title: request.title, initial: request.initial, onConfirm: request.onConfirm,
                            onDismiss: { model.namePrompt = nil }).id(request.id)
                    }
                }
            }
        }
        .fullScreenCover(isPresented: $fullscreen) { NativeCurvePanel(expanded: true).environmentObject(model).interactiveDismissDisabled() }
        .onAppear { load(); loadSaved(); loadThumbnails() }
        .onChange(of: ease) { value in samples = freePoints.flatMap { freeSamples($0) } ?? engineSamples(value) }
        .onChange(of: freePoints) { points in samples = points.flatMap { freeSamples($0) } ?? engineSamples(ease) }
        // Otimização geral: relê pela `curveRevision` (no gesto, só com conteúdo ou keyframe novo).
        .onChange(of: model.curveRevision) { _ in load() }
        .onChange(of: segment?.id) { _ in load() }
        .onChange(of: layer) { _ in load() }
        .onChange(of: model.primarySelection) { _ in followLayer() }
        .onChange(of: model.status.playhead) { _ in if model.status.playing == 0 { followPlayhead() } }
        .onChange(of: model.status.playing) { playing in if playing == 0 { followPlayhead() } }
    }

    private func graphArea(_ segment: Segment) -> some View {
        ZStack(alignment: .bottom) {
            if graphMode == 0, let points = freePoints, !freeDragHold {
              VStack(spacing: 0) {
                NativeFreeCycleRail(points: points,
                    cycles: { pts in Int(model.engine.freeEaseCycles(pts.map { NSNumber(value: $0) })) },
                    withCycles: { pts, target in
                        let next = model.engine.freeEaseWithCycles(pts.map { NSNumber(value: $0) }, cycles: target).map(\.floatValue)
                        return next.count >= 12 ? next : nil
                    },
                    onBegin: { model.beginGesture("ciclos da curva") },
                    onChange: { applyFree($0, to: segment.start); model.refreshModel(force: true) },
                    onEnd: { model.endGesture() })
                NativeFreeCurveGraph(points: points, samples: samples, progress: progress(segment),
                    description: AureaText.t("curve_free_hint"),
                    sampler: { freeSamples($0) },
                    onBegin: { model.beginGesture("curva livre") },
                    onChange: { applyFree($0, to: segment.start); model.refreshModel(force: true) },
                    onEnd: { model.endGesture() },
                    onSet: { setFree($0, to: segment.start) },
                    insert: { pts, x in
                        let next = model.engine.freeEaseInsert(pts.map { NSNumber(value: $0) }, x: x).map(\.floatValue)
                        return next.count >= 12 ? next : nil
                    },
                    remove: { pts, index in
                        let next = model.engine.freeEaseRemove(pts.map { NSNumber(value: $0) }, index: UInt32(max(0, index))).map(\.floatValue)
                        return next.count >= 12 ? next : nil
                    })
                    .id("\(layer):\(segment.id):free")
              }
            } else if graphMode == 0 {
                NativeCurveGraph(ease: ease, samples: samples, progress: progress(segment), overshoot: overshoot,
                    onBegin: { model.beginGesture("curva") },
                    onChange: { apply($0, to: segment.start); model.refreshModel(force: true) },
                    onEnd: { model.endGesture() },
                    toFree: { freeFromCurve($0) },
                    insert: { pts, x in
                        let next = model.engine.freeEaseInsert(pts.map { NSNumber(value: $0) }, x: x).map(\.floatValue)
                        return next.count >= 12 ? next : nil
                    },
                    sampler: { freeSamples($0) },
                    onFreeBegin: { freeDragHold = true; model.beginGesture("curva livre") },
                    onFreeChange: { applyFree($0, to: segment.start); model.refreshModel(force: true) },
                    onFreeEnd: { model.endGesture(); freeDragHold = false },
                    description: AureaText.t("curve_drag_free_hint"))
                    .id("\(layer):\(segment.id)")
            } else {
                NativeTrackGraph(layer: layer, keys: track, speed: graphMode == 2)
            }
        }
        // 1.2.5: imagem de fundo dos Ajustes atrás do gráfico (só desenho).
        .background(AppBackdropLayer(surface: .graph))
    }

    // MARK: Trilho (o mesmo em todos os painéis, com as curvas prontas embaixo; o "+" só vindo de Efeitos)

    private var onTrail: Bool { !expanded && studio == nil && AureaSkin.on }

    private func trailLayout(_ segment: Segment) -> some View {
        let here: Bool = track.contains { $0.time == model.localPlayhead }
        let invert: (() -> Void)? = ease.supportsInversion ? { invertCurve(segment) } : nil
        let trail = MinTrail(copy: { trailEntries(segment, copy: true) }, more: { trailEntries(segment, copy: false) },
                             onAdd: model.curveReturnPanel == .effects ? { model.pendingEffectAdd = true; back() } : nil)
        return HStack(spacing: 0) {
            MinTrailRail(trail: trail, look: here ? .keyHere : .animated, onKey: { toggleKey(segment) },
                         onCurve: { back() }, curveOpen: true, onInvert: invert)
            VStack(spacing: 0) {
                trailHead(segment)
                graphArea(segment).frame(maxWidth: .infinity, maxHeight: .infinity).keepLtr()
                if graphMode == 0 {
                    trailCategories(segment)
                    trailOptions(segment)
                }
            }
            .frame(maxWidth: .infinity, maxHeight: .infinity)
        }
        .onAppear { if segment.start.property == 31 { model.loadParams(layerId: layer, effectId: segment.start.effectIndex) } }
    }

    private static let copyTags: Set<String> = ["curve.copy", "curve.paste", "curve.pasteAll"]

    private func trailEntries(_ segment: Segment, copy: Bool) -> [MenuEntry] {
        menuEntries(segment).filter { entry in
            guard case .row(let item) = entry, let tag = item.tag else { return !copy }
            return Self.copyTags.contains(tag) == copy
        }
    }

    /// O nome da propriedade animada; nulo = o título comum. Par do Android: `curveTransformName`.
    private static func trailTransformName(_ property: Int) -> String? {
        switch property {
        case 0...2: return "tl_position"
        case 3...5: return "tl_scale"
        case 6...8: return "tl_rotation"
        case 9...11: return "tl_anchor"
        case 12: return "tl_opacity"
        case 13, 14: return "tl_skew"
        default: return nil
        }
    }

    /// O ajuste desta curva e de quanto a quanto ele vai no trecho.
    private func trailHead(_ segment: Segment) -> some View {
        let shown = trailParam(segment)
        return HStack(spacing: 0) {
            Text(shown?.name ?? AureaText.t(Self.trailTransformName(Int(segment.start.property)) ?? "panel_easing_curve")).font(.aurea(size: 14, weight: .bold)).foregroundStyle(AureaColors.text)
                .lineLimit(1).truncationMode(.tail)
                .accessibilityIdentifier("curve.trail.name")
            Spacer(minLength: 0)
            trailJump(segment, range: shown?.range).fixedSize().keepLtr()
        }
        .padding(.leading, 8)
        .frame(height: 40)
    }

    /// Trecho anterior, de quanto a quanto vai (ou os parâmetros da curva pronta) e próximo trecho.
    private func trailJump(_ segment: Segment, range: String?) -> some View {
        let before = (navigation(local: segment.start.time)?["flags"]?.uint32Value ?? 0) & 2 != 0
        let after = (navigation(local: segment.end.time)?["flags"]?.uint32Value ?? 0) & 4 != 0
        let repeating: Bool = graphMode == 0 && freePoints == nil && ease.interpolation == 11
        let tuning: Bool = graphMode == 0 && freePoints == nil && !repeating && ease.isParametric
        let label: String = graphMode == 0 ? (freePoints != nil ? AureaText.t("curve_free_hint") : ease.hasHandles ? cubicBezierLabel(ease) : ease.name)
            : AureaText.t(graphMode == 1 ? "particular_curve_value" : "panel_velocidade")
        let text: String = repeating ? "\(AureaText.t("curve_repeat_easing")) · \(ease.repeatCount)×"
            : tuning ? AureaText.t("curve_params_button", ease.name) : range ?? label
        return HStack(spacing: 0) {
            Button { jump(-1) } label: {
                CupertinoGlyph.text(CupertinoGlyph.ChevronLeft, size: 14, color: before ? AureaColors.text : AureaColors.disabled)
                    .frame(width: 40, height: 40).contentShape(Rectangle())
            }.buttonStyle(AureaPressStyle(shrink: 1)).disabled(!before)
                .accessibilityLabel(AureaText.t("om_curve_prev")).accessibilityIdentifier("curve.prev")
            Button {
                if repeating { repeatDraft = ease; repeatEasingOpen = true }
                else if tuning { paramsOpen = true }
                else if graphMode == 0 && ease.hasHandles { set(curveNextPower(ease), to: segment.start, label: "força da curva") }
            } label: {
                Text(text).font(.aurea(size: 13, weight: .medium).monospacedDigit())
                    .foregroundStyle(repeating || tuning ? AureaColors.accent : AureaColors.muted)
                    .lineLimit(1).truncationMode(.tail).frame(maxWidth: 170).frame(height: 40).contentShape(Rectangle())
            }
            .buttonStyle(.plain)
            .accessibilityLabel(tuning ? AureaText.t("curve_params_title") : label)
            .accessibilityIdentifier(repeating ? "curve.repeat.easing" : tuning ? "curve.params" : "curve.power")
            Button { jump(1) } label: {
                CupertinoGlyph.text(CupertinoGlyph.ChevronRight, size: 14, color: after ? AureaColors.text : AureaColors.disabled)
                    .frame(width: 40, height: 40).contentShape(Rectangle())
            }.buttonStyle(AureaPressStyle(shrink: 1)).disabled(!after)
                .accessibilityLabel(AureaText.t("om_curve_next")).accessibilityIdentifier("curve.next")
        }
    }

    private func trailParam(_ segment: Segment) -> (name: String, range: String?)? {
        let key = segment.start
        guard key.property == 31, model.selectedEffectId == key.effectIndex,
              let param = model.effectParams.first(where: { $0.index == key.paramIndex / 4 }),
              let type = model.effects.first(where: { $0.effectId == key.effectIndex })?.typeId else { return nil }
        let slot = FxParamSlot(index: Int(param.index), type: Int(param.type), min: param.minValue, max: param.maxValue,
                               label: param.label, unit: param.unit, enumLabels: param.enumLabels)
        let d: FxParamDisplay = fxParamDisplay(type, slot, step: param.step, rowFlags: param.rowFlags)
        guard ![fxParamBool, fxParamColor, fxParamEnum].contains(Int(param.type)) else { return (d.label, nil) }
        let ends: [String] = [segment.start.value, segment.end.value].map { comUnidade(numeroPtBr(d.toDisplay($0), casas: d.decimals), d.suffix) }
        return (d.label, ends.joined(separator: " – "))
    }

    private func trailCategories(_ segment: Segment) -> some View {
        let groups: [CurveCategory] = CurveCategory.allCases.filter { !onlyBezier || $0 == .curves }
        return MinTabs(tabs: groups.map { MinTab(id: $0.rawValue, label: AureaText.t($0.nameKey), tag: "curve.category." + $0.rawValue) },
                       selected: curveCategoryOf(ease).rawValue, size: 13, height: 36, edge: 0) { id in
            if let c = CurveCategory(rawValue: id) { pickCategory(c, segment) }
        }
    }

    /// As mesmas curvas de sempre, deitadas: cada uma com desenho e nome (as salvas entram em Curvas).
    private func trailOptions(_ segment: Segment) -> some View {
        let category = curveCategoryOf(ease)
        let count: Int = curveSlots(category).compactMap { $0 }.count
        let all = studioCurves(category)
        let slots = all.prefix(count)
        let extra = all.dropFirst(count).filter { item in !slots.contains { $0.ease.same(item.ease) } }
        let options = Array(slots) + Array(extra)
        return ScrollView(.horizontal, showsIndicators: false) {
            LazyHStack(spacing: 0) {
                ForEach(options.indices, id: \.self) { index in
                    trailOption(segment, category, index, name: options[index].name, option: options[index].ease)
                }
            }
        }
        .frame(height: 56)
        .padding(.bottom, 6)
    }

    private func trailOption(_ segment: Segment, _ category: CurveCategory, _ index: Int, name: String, option: CurveEase) -> some View {
        let active: Bool = curveSlotActive(ease, option)
        let points: [Float] = thumbnails[thumbnailKey(option)] ?? engineSamples(option, count: 49) ?? []
        return Button {
            if category == .free { setFree(freeFromCurve(option), to: segment.start) }
            else if !(option.same(ease) && option.interpolation == ease.interpolation) { set(option, to: segment.start, label: "preset de curva") }
        } label: {
            VStack(spacing: 2) {
                CurveTypeThumbnail(points: points, active: active, tint: active ? AureaColors.text : AureaColors.muted)
                Text(name).font(minFont(active, 11)).foregroundStyle(minInk(active)).lineLimit(1)
                MinDot(on: active)
            }
            .fixedSize(horizontal: true, vertical: false)
            .padding(.horizontal, 8)
            .frame(minWidth: 66).frame(height: 56)
            .contentShape(Rectangle())
        }
        .buttonStyle(AureaPressStyle(shrink: 0.96))
        .disabled(onlyBezier && category != .curves)
        .accessibilityLabel(name)
        .accessibilityAddTraits(active ? .isSelected : [])
        .accessibilityIdentifier("curve.slot.\(index)")
    }

    // MARK: Edição (gráfico sobre a prévia, ferramentas embaixo)

    private var studioTop: CGFloat { studio.map { $0.preview + $0.gap } ?? 0 }

    private func studioLayout(_ segment: Segment, _ frame: StudioCurveFrame) -> some View {
        VStack(spacing: 0) {
            graphArea(segment)
                .frame(maxWidth: .infinity).frame(height: frame.preview)
                .background(Color.black.opacity(0.55))
                .contentShape(Rectangle())
                .keepLtr()
            Color.clear.frame(height: frame.gap).allowsHitTesting(false)
            ScrollView {
                VStack(spacing: 0) {
                    studioTools(segment)
                    segmentNavigation(segment)
                    if graphMode == 0 {
                        studioCategories(segment)
                        studioOptions(segment)
                    }
                }
            }
            .frame(maxWidth: .infinity, maxHeight: .infinity)
            .background(AureaColors.panelFrameBackground)
        }
    }

    private func studioTools(_ segment: Segment) -> some View {
        let local = model.localPlayhead
        let keyHere: Bool = track.contains { $0.time == local }
        let invertible: Bool = ease.supportsInversion
        let canPaste: Bool = CurveClipboard.ease != nil
        return HStack(spacing: 0) {
            studioButton("curve.keyframe", AureaText.t(keyHere ? "panel_tirar_keyframe_daqui" : "panel_marcar_keyframe_aqui"), action: { toggleKey(segment) }) {
                KeyframeDiamondIcon(look: keyHere ? .keyHere : .animated, enabled: true)
            }
            studioButton("curve.copy", AureaText.t("panel_copiar_curva"), action: copyCurve) { studioGlyph(CupertinoGlyph.DocOnDoc) }
            studioButton("curve.paste", AureaText.t("panel_colar_curva"), enabled: canPaste, action: { pasteCurve(segment) }) {
                studioGlyph(CupertinoGlyph.DocOnClipboard)
            }
            studioButton("curve.reverse", AureaText.t("om_curve_reverse"), enabled: invertible, action: { invertCurve(segment) }) {
                studioGlyph(CupertinoGlyph.ArrowRightArrowLeft)
            }
            studioButton("curve.menu", AureaText.t("editor_mais"), action: { menuOpen = true }) { studioGlyph(CupertinoGlyph.Ellipsis) }
                .aureaAnchoredMenu(isPresented: $menuOpen, tag: "curve.menu.list") { menuEntries(segment) }
        }
        .frame(height: 44)
    }

    private func studioGlyph(_ glyph: Character) -> some View {
        CupertinoGlyph.text(glyph, size: 20, color: AureaColors.railIconInk)
    }

    private func studioButton<Icon: View>(_ id: String, _ label: String, enabled: Bool = true, action: @escaping () -> Void,
                                          @ViewBuilder icon: () -> Icon) -> some View {
        cell(id, label: label, enabled: enabled, action: action, icon: icon).opacity(enabled ? 1 : 0.25)
    }

    private func copyCurve() {
        CurveClipboard.ease = ease
        CurveClipboard.free = freePoints
        model.toast = AureaText.t("curve_copied")
    }

    private func pasteCurve(_ segment: Segment) {
        if let free = CurveClipboard.free { setFree(free, to: segment.start) }
        else if let copied = CurveClipboard.ease { set(copied, to: segment.start, label: "colar curva") }
    }

    private func invertCurve(_ segment: Segment) {
        if let inverted = ease.inverted { set(inverted, to: segment.start, label: "inverter curva") }
        else { model.toast = AureaText.t("pn_curve_symmetric") }
    }

    private func pickCategory(_ c: CurveCategory, _ segment: Segment) {
        if c == .free { if ease.interpolation != 16 { setFree(freeFromCurve(ease), to: segment.start) } }
        else if let next = curveCategoryEase(c, current: ease) { set(next, to: segment.start, label: "tipo de curva") }
    }

    private func studioCategories(_ segment: Segment) -> some View {
        let category = curveCategoryOf(ease)
        return ScrollView(.horizontal, showsIndicators: false) {
            HStack(spacing: 4) {
                ForEach(CurveCategory.allCases, id: \.self) { c in
                    let active: Bool = c == category
                    let off: Bool = onlyBezier && c != .curves
                    Button { pickCategory(c, segment) } label: {
                        Text(AureaText.t(c.nameKey)).font(.aurea(size: 13, weight: .semibold)).lineLimit(1)
                            .foregroundColor(active ? AureaColors.accent : AureaColors.muted)
                            .padding(.horizontal, 10).frame(height: 40).contentShape(Rectangle())
                    }
                    .buttonStyle(AureaPressStyle(shrink: 0.96))
                    .disabled(off)
                    .opacity(off ? 0.25 : 1)
                    .accessibilityAddTraits(active ? .isSelected : [])
                    .accessibilityIdentifier("curve.category.\(c.rawValue)")
                }
            }
            .padding(.horizontal, 8)
        }
        .frame(height: 40)
    }

    /// As vagas do grupo; em Curvas entram também as prontas e as salvas.
    private func studioCurves(_ category: CurveCategory) -> [(name: String, ease: CurveEase)] {
        var out: [(name: String, ease: CurveEase)] = []
        for slot in curveSlots(category) { if let slot { out.append((AureaText.t(slot.nameKey), slot.ease)) } }
        if category == .curves {
            for item in curveStandardPresets { out.append((AureaText.t(item.key), item.ease)) }
            for item in saved { out.append((item.name, item.ease)) }
        }
        return out
    }

    private func studioOptions(_ segment: Segment) -> some View {
        let category = curveCategoryOf(ease)
        let options = studioCurves(category)
        return ScrollView(.horizontal, showsIndicators: false) {
            LazyHStack(spacing: 6) {
                ForEach(options.indices, id: \.self) { index in
                    studioOption(segment, category, index, name: options[index].name, option: options[index].ease)
                }
            }
            .padding(.horizontal, 8).padding(.vertical, 4)
        }
        .frame(height: 72)
    }

    private func studioOption(_ segment: Segment, _ category: CurveCategory, _ index: Int, name: String, option: CurveEase) -> some View {
        let active: Bool = curveSlotActive(ease, option)
        let enabled: Bool = !onlyBezier || category == .curves
        let points: [Float] = thumbnails[thumbnailKey(option)] ?? engineSamples(option, count: 49) ?? []
        return Button {
            if category == .free { setFree(freeFromCurve(option), to: segment.start) }
            else if !(option.same(ease) && option.interpolation == ease.interpolation) { set(option, to: segment.start, label: "preset de curva") }
        } label: {
            VStack(spacing: 2) {
                CurveTypeThumbnail(points: points, active: active)
                Text(name).font(.aurea(size: 11)).foregroundColor(AureaColors.text).lineLimit(1)
            }
            .padding(.vertical, 6).padding(.horizontal, 4)
            .frame(width: 72)
            .modifier(CurvePick(active: active))
            .contentShape(Rectangle())
        }
        .buttonStyle(AureaPressStyle(shrink: 0.96))
        .disabled(!enabled)
        .accessibilityLabel(name)
        .accessibilityAddTraits(active ? .isSelected : [])
        .accessibilityIdentifier("curve.slot.\(index)")
    }

    private var playbackControl: some View {
        let playing = model.status.playing != 0
        return Button { model.playPause() } label: {
            TransportGlyph(icon: playing ? .pause : .play, size: 18, color: AureaColors.accent)
                .frame(width: 48, height: 48).contentShape(Rectangle())
        }
        .buttonStyle(.plain)
        .modifier(PlaybackShortcut(enabled: true))
        .accessibilityLabel(AureaText.t(playing ? "editor_pausar" : "editor_reproduzir"))
        .accessibilityIdentifier(expanded ? "curve.expanded.play" : "curve.scene.play")
        .frame(maxWidth: .infinity)
        .background(AureaColors.editorPanelHigh)
    }

    private var divider: some View { AureaColors.panelFrameDivider.frame(width: PanelFrameMetrics.divider).frame(maxHeight: .infinity) }

    private func followLayer() {
        guard model.primarySelection != nil else { return }
        let current = track
        if current.count >= 2 {
            if let time = model.curveSelectedTime, current.contains(where: { $0.time == time }) { return }
            let query = navigation(at: model.status.playhead)
            if let query, (query["flags"]?.uint32Value ?? 0) & 8 != 0, let start = query["segmentStart"]?.int64Value {
                model.curveSelectedTime = Int32(clamping: start)
            } else { model.curveSelectedTime = current.first?.time }
            return
        }
        let like = KeyframeItem(property: model.curveProperty, paramIndex: model.curveParam, effectIndex: model.curveEffect,
                                time: 0, value: 0, interpolation: 1)
        let next = graphTrackFor(model.keysForLayer(layer) ?? [], like: like)   // #31: com as chaves além do corte
        guard let head = next.first else { model.curveSelectedTime = nil; return }
        model.curveProperty = head.property; model.curveEffect = head.effectIndex; model.curveParam = head.paramIndex
        let query = navigation(at: model.status.playhead)
        if let query, (query["flags"]?.uint32Value ?? 0) & 8 != 0, let start = query["segmentStart"]?.int64Value {
            model.curveSelectedTime = Int32(clamping: start)
        } else { model.curveSelectedTime = head.time }
    }
    /// Correção #5 (0.4.4): a marca escolhida não abre trecho no motor. Escolhe o início
    /// de um trecho que exista — na mesma trilha (o do cabeçote, senão o 1º), senão noutra
    /// trilha animada da camada (a mesma busca do `followLayer`). Falso = nada mudou.
    private func recoverSegment() -> Bool {
        let keys = track
        if keys.count >= 2 {
            let frames: [Int64] = [model.status.playhead] + keys.compactMap { compositionFrame($0.time) }
            for frame in frames {
                guard let query = navigation(at: frame), (query["flags"]?.uint32Value ?? 0) & 8 != 0,
                      let start = query["segmentStart"]?.int64Value, let end = query["segmentEnd"]?.int64Value,
                      keys.contains(where: { Int64($0.time) == start }),
                      keys.contains(where: { Int64($0.time) == end }) else { continue }
                let time = Int32(clamping: start)
                guard time != model.curveSelectedTime else { return false }
                model.curveSelectedTime = time
                return true
            }
            return false
        }
        let like = KeyframeItem(property: model.curveProperty, paramIndex: model.curveParam, effectIndex: model.curveEffect,
                                time: 0, value: 0, interpolation: 1)
        let next = graphTrackFor(model.keysForLayer(layer) ?? [], like: like)   // #31: com as chaves além do corte
        guard next.count >= 2, let head = next.first else { return false }
        model.curveProperty = head.property; model.curveEffect = head.effectIndex; model.curveParam = head.paramIndex
        model.curveSelectedTime = head.time
        return true
    }
    private func followPlayhead() {
        guard !model.timelineKeyDragActive else { return }
        guard let query = navigation(at: model.status.playhead), (query["flags"]?.uint32Value ?? 0) & 8 != 0,
              let start = query["segmentStart"]?.int64Value else { return }
        let selected = Int32(clamping: start)
        if model.curveSelectedTime != selected { model.curveSelectedTime = selected }
    }
    private func back() { if expanded { dismissExpanded() } else { model.openPanel(model.curveReturnPanel == .curve ? .none : model.curveReturnPanel) } }
    private func load() {
        guard let key = segment?.start else { return }
        let h = model.engine.trackEasing(layer, property: key.property, effect: key.effectIndex, param: key.paramIndex, time: key.time).map(\.floatValue)
        ease = CurveEase(interpolation: key.interpolation, x1: h.count >= 4 ? h[0] : 0.33,
            y1: h.count >= 4 ? h[1] : 0, x2: h.count >= 4 ? h[2] : 0.67, y2: h.count >= 4 ? h[3] : 1,
            power: h.count >= 5 ? min(3, max(1, Int(h[4]))) : 1)
        // Curva LIVRE: os pontos do motor, relidos a cada revisão (desfazer, reabrir).
        if key.interpolation == 16 {
            let points = model.engine.trackFreeEase(layer, property: key.property, effect: key.effectIndex, param: key.paramIndex, time: key.time).map(\.floatValue)
            freePoints = points.count >= 12 ? points : nil
        } else {
            freePoints = nil
        }
        samples = freePoints.flatMap { freeSamples($0) } ?? engineSamples(ease)
    }
    /// A curva LIVRE amostrada pelo MOTOR (`free_ease_eval`): o que o gráfico livre desenha.
    private func freeSamples(_ points: [Float], count: Int = curveSampleCount) -> [Float]? {
        let values = model.engine.sampleFreeEase(points.map { NSNumber(value: $0) }, count: UInt32(count)).map(\.floatValue)
        return values.count == count ? values : nil
    }
    /// Qualquer curva do motor em pontos livres editáveis (`free_ease_from_curve`): o elástico vira pontos.
    private func freeFromCurve(_ e: CurveEase) -> [Float]? {
        let values = model.engine.freeEaseFromCurve(e.interpolation, handles: [e.x1, e.y1, e.x2, e.y2, Float(e.power)].map { NSNumber(value: $0) }).map(\.floatValue)
        return values.count >= 12 ? values : nil
    }
    /// Grava a curva LIVRE no trecho (eixos ligados, como `apply`); junta-se ao gesto aberto.
    private func applyFree(_ points: [Float], to key: KeyframeItem) {
        _ = model.engine.setTrackFreeEase(layer, property: key.property, effect: key.effectIndex, param: key.paramIndex,
                                          time: key.time, points: points.map { NSNumber(value: $0) }, linkAxes: true)
        freePoints = points
        if ease.interpolation != 16 { ease = CurveEase(interpolation: 16, x1: 0.33, y1: 0, x2: 0.67, y2: 1) }
    }
    private func setFree(_ points: [Float]?, to key: KeyframeItem) {
        guard let points, points.count >= 12 else { return }
        model.beginGesture("curva livre"); applyFree(points, to: key); model.endGesture()
    }
    /// A curva LIVRE em todos os trechos da propriedade: um desfazer.
    private func applyFreeToProperty(_ points: [Float]) {
        let starts = curvePropertySegmentStarts(model.keysForLayer(layer) ?? [], track)
        guard !starts.isEmpty else { model.toast = AureaText.t("pn_curve_need_two_keys"); return }
        model.beginGesture("curva livre na propriedade")
        for key in starts { applyFree(points, to: key) }
        model.endGesture()
    }
    /// A curva amostrada pelo MOTOR (`sample_keyframe_ease`): a mesma conta que anima o projeto.
    private func engineSamples(_ e: CurveEase, count: Int = curveSampleCount) -> [Float]? {
        let handles = [e.x1, e.y1, e.x2, e.y2, Float(e.power)].map { NSNumber(value: $0) }
        let values = model.engine.sampleEase(e.interpolation, handles: handles, count: UInt32(count)).map(\.floatValue)
        return values.count == count ? values : nil
    }
    private func thumbnailKey(_ e: CurveEase) -> String { "\(e.interpolation):\(e.x1):\(e.y1):\(e.x2):\(e.y2)" }
    private func loadThumbnails() {
        guard thumbnails.isEmpty else { return }
        var out: [String: [Float]] = [:]
        for category in CurveCategory.allCases {
            for slot in curveSlots(category) {
                guard let e = slot?.ease else { continue }
                out[thumbnailKey(e)] = engineSamples(e, count: 49) ?? (0..<49).map { e.transform(Float($0) / 48) }
            }
        }
        thumbnails = out
    }
    private func apply(_ value: CurveEase, to key: KeyframeItem) {
        // A curva é da PROPRIEDADE (par do `applyEase` do Android): o sexto número
        // pede ao motor a mesma curva em todos os eixos dela com keyframe no mesmo instante.
        model.engine.editTrackKey(layer, property: key.property, effect: key.effectIndex, param: key.paramIndex,
            time: key.time, action: 3, value: key.value, targetTime: key.time,
            interpolation: value.interpolation,
            handles: [value.x1, value.y1, value.x2, value.y2, Float(value.power), 1].map { NSNumber(value: $0) })
        ease = value
        // Outra curva no lugar da livre: o motor apaga os pontos; o gráfico volta ao normal.
        if value.interpolation != 16 { freePoints = nil }
    }
    private func set(_ value: CurveEase, to key: KeyframeItem, label: String = "curva") {
        model.beginGesture(label); apply(value, to: key); model.endGesture()
    }

    // MARK: Coluna esquerda (‹ · ◆± · ⇄ · ⋯)

    private func leftColumn(_ segment: Segment) -> some View {
        let local = model.localPlayhead
        let keyHere = track.contains { $0.time == local }
        let invertible = ease.supportsInversion
        return VStack(spacing: 0) {
            cell("curve.back", label: AureaText.t("panel_voltar"), action: back) {
                CupertinoGlyph.text(CupertinoGlyph.ChevronLeft, size: PanelMetrics.railIcon, color: AureaColors.railIconInk).mirrorsInRtl()
            }
            cell("curve.keyframe", label: AureaText.t(keyHere ? "panel_tirar_keyframe_daqui" : "panel_marcar_keyframe_aqui"), action: { toggleKey(segment) }) {
                KeyframeDiamondIcon(look: keyHere ? .keyHere : .animated, enabled: true)
                    .scaleEffect(PanelMetrics.railIcon / AureaDims.diamondIcon)
            }
            cell("curve.reverse", label: AureaText.t("om_curve_reverse"), enabled: invertible, action: {
                if let inverted = ease.inverted { set(inverted, to: segment.start, label: "inverter curva") }
                else { model.toast = AureaText.t("pn_curve_symmetric") }
            }) {
                CupertinoGlyph.text(CupertinoGlyph.ArrowRightArrowLeft, size: PanelMetrics.railIcon,
                                    color: invertible && Self.isInverted(ease) ? AureaColors.accent : AureaColors.railIconInk)
            }
            .opacity(invertible ? 1 : 0.5)
            cell("curve.menu", label: AureaText.t("editor_mais"), action: { menuOpen = true }) {
                CupertinoGlyph.text(CupertinoGlyph.Ellipsis, size: PanelMetrics.railIcon, color: AureaColors.railIconInk)
            }
            .aureaAnchoredMenu(isPresented: $menuOpen, tag: "curve.menu.list") { menuEntries(segment) }
        }
        .frame(width: PanelFrameMetrics.railWidth)
        .frame(maxHeight: .infinity)
    }

    private func cell<Icon: View>(_ id: String, label: String, enabled: Bool = true, action: @escaping () -> Void,
                                  @ViewBuilder icon: () -> Icon) -> some View {
        Button(action: action) {
            icon().frame(maxWidth: .infinity, maxHeight: .infinity).contentShape(Rectangle())
        }
        .buttonStyle(AureaPressStyle(shrink: 1))
        .disabled(!enabled)
        .accessibilityLabel(label)
        .accessibilityIdentifier(id)
    }

    /// A curva já está do lado "invertido" (o ⇄ fica aceso).
    private static func isInverted(_ e: CurveEase) -> Bool {
        switch e.interpolation {
        case 7, 8, 10: return e.y2 == CurveEase.paramMarker && e.x2 < 0.5
        case 4: return true
        case 2, 6: return e.y1 > e.x1 && e.y2 > e.x2
        default: return false
        }
    }

    /// ◆±: marca ou tira a chave da trilha do trecho no cabeçote (o valor que a curva dá ali).
    private func toggleKey(_ segment: Segment) {
        let local = model.localPlayhead
        let key = segment.start
        if track.contains(where: { $0.time == local }) {
            model.engine.editTrackKey(layer, property: key.property, effect: key.effectIndex, param: key.paramIndex, time: local,
                                      action: 1, value: 0, targetTime: local, interpolation: 0, handles: [])
        } else {
            let value: Float
            if let p = progress(segment) {
                let curve = ease.interpolation == 11 ? ease.transform(p) : samples.map { curveSampleAt($0, p) } ?? ease.transform(p)
                value = segment.start.value + (segment.end.value - segment.start.value) * curve
            } else { value = local >= segment.end.time ? segment.end.value : segment.start.value }
            model.engine.editTrackKey(layer, property: key.property, effect: key.effectIndex, param: key.paramIndex, time: local,
                                      action: 4, value: value, targetTime: local, interpolation: 0, handles: [])
        }
        model.refreshModel(force: true)
    }

    private func menuEntries(_ segment: Segment) -> [MenuEntry] {
        let value = ease
        let copied = CurveClipboard.ease
        let copiedFree = CurveClipboard.free
        let free = freePoints
        var entries: [MenuEntry] = [
            .item(AureaText.t("panel_copiar_curva"), glyph: CupertinoGlyph.DocOnDoc, tag: "curve.copy") {
                CurveClipboard.ease = value; CurveClipboard.free = free; model.toast = AureaText.t("curve_copied")
            },
            .item(AureaText.t("panel_colar_curva"), glyph: CupertinoGlyph.DocOnClipboard, enabled: copied != nil, tag: "curve.paste") {
                if let copiedFree { setFree(copiedFree, to: segment.start) }
                else if let copied { set(copied, to: segment.start, label: "colar curva") }
            },
            .item(AureaText.t("om_curve_paste_all"), enabled: copied != nil, tag: "curve.pasteAll") {
                if let copiedFree { applyFreeToProperty(copiedFree) }
                else if let copied { applyToProperty(copied) }
            },
            .item(AureaText.t(overshoot ? "om_curve_overshoot_off" : "om_curve_overshoot_on"), tag: "curve.overshoot") {
                overshoot.toggle(); CurveSettings.overshoot = overshoot
            },
            .divider,
            // Mais do AUREA.
            .item(AureaText.t("panel_curva"), checked: graphMode == 0, tag: "curve.mode.0") { model.curveGraphMode = 0 },
            .item(AureaText.t("particular_curve_value"), checked: graphMode == 1, tag: "curve.mode.1") { model.curveGraphMode = 1 },
            .item(AureaText.t("panel_velocidade"), checked: graphMode == 2, tag: "curve.mode.2") { model.curveGraphMode = 2 },
            .item(AureaText.t("panel_curve_apply_property"), tag: "curve.applyAll") {
                if let free { applyFreeToProperty(free) } else { applyToProperty(value) }
            },
            .item(AureaText.t("panel_presets"),
                  submenu: curveStandardPresets.map { item in .item(AureaText.t(item.key)) { set(item.ease, to: segment.start, label: "preset de curva") } },
                  tag: "curve.presets"),
        ]
        if !saved.isEmpty {
            entries.append(.item(AureaText.t("om_curve_saved"), submenu: saved.map { item in
                .item(item.name, checked: value.same(item.ease)) { set(item.ease, to: segment.start, label: "preset de curva") }
            }, tag: "curve.saved"))
        }
        // O preset de curva guarda 6 números: a curva livre (pontos) não cabe nele.
        entries.append(.item(AureaText.t("panel_salvar_curva_como_preset"), enabled: value.interpolation != 16, tag: "curve.save") {
            model.namePrompt = NamePromptRequest(title: AureaText.t("panel_salvar_curva_como_preset"), initial: value.name) { savePreset(name: $0, ease: value) }
        })
        if value.hasHandles {
            entries.append(.item(AureaText.t("om_curve_temporal"), enabled: segment.end.value != segment.start.value, tag: "curve.temporal") { temporalOpen = true })
            // 1.2.0 (F10): digitar as alças (x1 y1 x2 y2).
            entries.append(.item(AureaText.t("f10_exact_handles"), tag: "curve.exact") { exactOpen = true })
        }
        entries.append(.item(AureaText.t("f10_spring"), tag: "curve.spring") { springOpen = true })
        entries.append(.item(AureaText.t(expanded ? "editor_sair_tela_cheia" : "panel_expandir"), tag: "curve.fullscreen") {
            if expanded { dismissExpanded() } else { fullscreen = true }
        })
        return entries
    }

    /// Todos os trechos da propriedade (e dos eixos do grupo): um desfazer.
    private func applyToProperty(_ value: CurveEase) {
        let starts = curvePropertySegmentStarts(model.keysForLayer(layer) ?? [], track)
        guard !starts.isEmpty else { model.toast = AureaText.t("pn_curve_need_two_keys"); return }
        model.beginGesture("curva na propriedade")
        for key in starts { apply(value, to: key) }
        model.endGesture()
    }

    // MARK: ◀ rótulo ▶ na base do gráfico

    private func segmentNavigation(_ segment: Segment) -> some View {
        let before = (navigation(local: segment.start.time)?["flags"]?.uint32Value ?? 0) & 2 != 0
        let after = (navigation(local: segment.end.time)?["flags"]?.uint32Value ?? 0) & 4 != 0
        let label = graphMode == 0 ? (freePoints != nil ? AureaText.t("curve_free_hint")
            : ease.hasHandles ? cubicBezierLabel(ease) : ease.name.uppercased())
            : AureaText.t(graphMode == 1 ? "particular_curve_value" : "panel_velocidade").uppercased()
        // 1.0.8 visual minimalista: setas finas de 14 a 60 % e rótulo 12 a 60 %, sem caixa.
        return HStack(spacing: 0) {
            Button { jump(-1) } label: {
                CupertinoGlyph.text(CupertinoGlyph.ChevronLeft, size: 14, color: before ? AureaColors.text.opacity(0.6) : AureaColors.disabled)
                    .frame(width: 44, height: PanelMetrics.touch).contentShape(Rectangle())
            }.buttonStyle(AureaPressStyle(shrink: 1)).disabled(!before)
                .accessibilityLabel(AureaText.t("om_curve_prev")).accessibilityIdentifier("curve.prev")
            // A curva do trecho; tocar troca a força (×1 → ×2 → ×3) — extra do AUREA.
            if graphMode == 0 && freePoints == nil && ease.interpolation == 11 {
                Button { repeatDraft = ease; repeatEasingOpen = true } label: {
                    Text("\(AureaText.t("curve_repeat_easing")) · \(ease.repeatCount)×")
                        .font(.aurea(size: PanelMetrics.note, weight: .semibold)).foregroundStyle(AureaColors.accent)
                        .lineLimit(1).frame(maxWidth: .infinity, minHeight: PanelMetrics.touch).contentShape(Rectangle())
                }
                .buttonStyle(.plain)
                .accessibilityIdentifier("curve.repeat.easing")
            } else if graphMode == 0 && freePoints == nil && ease.isParametric {
                // 1.1.5: os parâmetros (saltos, altura, decaimento...) numa folha.
                Button { paramsOpen = true } label: {
                    Text(AureaText.t("curve_params_button", ease.name))
                        .font(.aurea(size: PanelMetrics.note, weight: .semibold)).foregroundColor(AureaColors.accent)
                        .lineLimit(1).frame(maxWidth: .infinity, minHeight: PanelMetrics.touch).contentShape(Rectangle())
                }
                .buttonStyle(.plain)
                .accessibilityLabel(AureaText.t("curve_params_title"))
                .accessibilityValue(ease.name)
                .accessibilityIdentifier("curve.params")
            } else {
                Text(label)
                    .font(.aurea(size: PanelMetrics.note, weight: .medium)).foregroundStyle(.white.opacity(0.6))
                    .lineLimit(1).truncationMode(.tail).multilineTextAlignment(.center)
                    .frame(maxWidth: .infinity, minHeight: PanelMetrics.touch).contentShape(Rectangle())
                    .onTapGesture { if graphMode == 0 && ease.hasHandles { set(curveNextPower(ease), to: segment.start, label: "força da curva") } }
                    .accessibilityIdentifier("curve.power")
            }
            Button { jump(1) } label: {
                CupertinoGlyph.text(CupertinoGlyph.ChevronRight, size: 14, color: after ? AureaColors.text.opacity(0.6) : AureaColors.disabled)
                    .frame(width: 44, height: PanelMetrics.touch).contentShape(Rectangle())
            }.buttonStyle(AureaPressStyle(shrink: 1)).disabled(!after)
                .accessibilityLabel(AureaText.t("om_curve_next")).accessibilityIdentifier("curve.next")
        }
        .frame(maxWidth: .infinity).frame(height: PanelMetrics.touch)  // 0.3.4 painéis: antes 40
        // Trecho anterior/seguinte andam no tempo: LTR como o gráfico.
        .keepLtr()
    }

    private func repeatEasingSheet(_ segment: Segment) -> some View {
        let draft = repeatDraft ?? ease
        return ScrollView {
            VStack(alignment: .leading, spacing: 10) {
                Text(AureaText.t("curve_repeat_easing")).font(.aurea(size: 18, weight: .semibold))
                    .accessibilityAddTraits(.isHeader)
                // Com o retorno suave, a curva do motor (contínua, o S entre os ciclos).
                NativeCurveGraph(ease: draft, samples: draft.repeatReturn > 0 ? engineSamples(draft) : nil, progress: nil, overshoot: false,
                                 onBegin: {}, onChange: { _ in }, onEnd: {})
                    .frame(height: 100)
                    .background(AureaColors.curveGraphBackground, in: RoundedRectangle(cornerRadius: 10))
                    .allowsHitTesting(false).accessibilityHidden(true)
                // 1.1.5: as vezes moram aqui (o arrasto no gráfico agora deixa a curva livre).
                HStack(spacing: 12) {
                    Text(AureaText.t("curve_param_repeats", draft.repeatCount)).font(.aurea(size: 14)).lineLimit(1)
                    Slider(value: Binding(get: { Float(draft.repeatCount) }, set: { raw in
                            let n = min(16, max(1, curveRoundHalfUp(raw)))
                            if n != draft.repeatCount { repeatDraft = draft.repeating(n) }
                        }), in: 1...16, step: 1)
                        .tint(curveGreen)
                        .accessibilityLabel(AureaText.t("curve_param_repeats", draft.repeatCount))
                        .accessibilityIdentifier("curve.repeat.count")
                }.frame(minHeight: 44)
                repeatSlider("curve_repeat_ease_in", id: "curve.repeat.easeIn", value: draft.repeatEaseIn) {
                    repeatDraft = draft.repeating(draft.repeatCount, easeIn: $0)
                }
                repeatSlider("curve_repeat_ease_out", id: "curve.repeat.easeOut", value: draft.repeatEaseOut) {
                    repeatDraft = draft.repeating(draft.repeatCount, easeOut: $0)
                }
                // Retorno suave: a volta entre os ciclos vira um S (sem a queda vertical). Com 1 vez não há volta.
                if draft.repeatCount > 1 {
                    repeatSlider("curve_repeat_return", id: "curve.repeat.return", value: draft.repeatReturn) {
                        repeatDraft = draft.repeating(draft.repeatCount, ret: $0)
                    }
                }
                HStack(spacing: 16) {
                    Spacer()
                    Button(AureaText.t("common_cancel")) { repeatEasingOpen = false }.frame(minHeight: 44)
                    Button(AureaText.t("common_apply")) {
                        if draft != ease { set(draft, to: segment.start) }
                        repeatEasingOpen = false
                    }.frame(minHeight: 44).accessibilityIdentifier("curve.repeat.apply")
                }
            }
            .foregroundStyle(AureaColors.text)
            .padding(.horizontal, 16).padding(.vertical, 8)
        }
        .background(AureaColors.editorPanel.ignoresSafeArea())
        .presentationDetents([.height(370), .large])
    }

    private func repeatSlider(_ key: String, id: String, value: Float, _ update: @escaping (Float) -> Void) -> some View {
        HStack(spacing: 12) {
            Text(AureaText.t(key)).font(.aurea(size: 14))
            Slider(value: Binding(get: { value }, set: update), in: 0...1, step: 0.01)
                .tint(curveGreen)
                .accessibilityLabel(AureaText.t(key)).accessibilityIdentifier(id)
            Text("\(Int((value * 100).rounded()))%").font(.aurea(size: 13)).monospacedDigit()
                .accessibilityHidden(true)
        }.frame(minHeight: 44)
    }

    // MARK: Colunas de presets e de grupos

    private func presetColumn(_ segment: Segment) -> some View {
        let category = curveCategoryOf(ease)
        let enabled = !onlyBezier || category == .curves
        return VStack(spacing: 0) {
            ForEach(Array(curveSlots(category).enumerated()), id: \.offset) { index, slot in
                if let slot {
                    let active = curveSlotActive(ease, slot.ease)
                    Button {
                        // Na Livre a vaga é o ponto de partida: a curva dela vira pontos editáveis.
                        if category == .free { setFree(freeFromCurve(slot.ease), to: segment.start) }
                        else if !(slot.ease.same(ease) && slot.ease.interpolation == ease.interpolation) { set(slot.ease, to: segment.start, label: "preset de curva") }
                    } label: {
                        CurveTypeThumbnail(points: thumbnails[thumbnailKey(slot.ease)] ?? [], active: active)
                            .frame(maxWidth: .infinity, maxHeight: .infinity)
                            .modifier(CurvePick(active: active))
                            .padding(.horizontal, 6).padding(.vertical, 4)
                            .contentShape(Rectangle())
                    }
                    .buttonStyle(AureaPressStyle(shrink: 1))
                    .disabled(!enabled)
                    .opacity(enabled ? 1 : 0.25)
                    .accessibilityLabel(AureaText.t(slot.nameKey))
                    .accessibilityAddTraits(active ? .isSelected : [])
                    .accessibilityIdentifier("curve.slot.\(index)")
                } else {
                    Color.clear.frame(maxWidth: .infinity, maxHeight: .infinity)
                }
            }
        }
        .frame(width: PanelMetrics.curveColumn).frame(maxHeight: .infinity)
    }

    private func groupColumn(_ segment: Segment) -> some View {
        let category = curveCategoryOf(ease)
        return VStack(spacing: 0) {
            ForEach(CurveCategory.allCases, id: \.self) { c in
                let active = c == category
                let off = onlyBezier && c != .curves
                // A Livre mostra o suave (o ícone de "curva editável").
                let first = (c == .free ? curveSlots(c)[1]?.ease : curveSlots(c).first.flatMap { $0?.ease }) ?? .linear
                Button {
                    // Livre: a curva ATUAL (qualquer preset, o elástico inclusive) vira pontos.
                    if c == .free { if ease.interpolation != 16 { setFree(freeFromCurve(ease), to: segment.start) } }
                    else if let next = curveCategoryEase(c, current: ease) { set(next, to: segment.start, label: "tipo de curva") }
                } label: {
                    CurveTypeThumbnail(points: thumbnails[thumbnailKey(first)] ?? [], active: active)
                        .frame(maxWidth: .infinity, maxHeight: .infinity)
                        .modifier(CurvePick(active: active))
                        .padding(.horizontal, 6).padding(.vertical, 4)
                        .contentShape(Rectangle())
                }
                .buttonStyle(AureaPressStyle(shrink: 1))
                .disabled(off)
                .opacity(off ? 0.25 : 1)
                .accessibilityLabel(AureaText.t(c.nameKey))
                .accessibilityAddTraits(active ? .isSelected : [])
                .accessibilityIdentifier("curve.category.\(c.rawValue)")
            }
        }
        .frame(width: PanelMetrics.curveColumn).frame(maxHeight: .infinity)
    }

    /// 1.1.5: OS PARÂMETROS da curva (par do `CurveParamsSheet` do CurvePanel.kt).
    /// Antes eles mudavam arrastando no gráfico, em degraus ("a gente move e ele
    /// só pula"); agora o arrasto é livre e os números moram aqui. Cada controle
    /// aplica ao vivo (o motor desenha a prévia) e é um desfazer por arrasto.
    private func paramsSheet(_ segment: Segment) -> some View {
        ScrollView {
            VStack(alignment: .leading, spacing: 10) {
                Text(AureaText.t("curve_params_title")).font(.aurea(size: 18, weight: .semibold))
                    .accessibilityAddTraits(.isHeader)
                Text(ease.name).font(.aurea(size: 13)).foregroundColor(AureaColors.muted)
                NativeCurveGraph(ease: ease, samples: samples, progress: nil, overshoot: false,
                                 onBegin: {}, onChange: { _ in }, onEnd: {})
                    .frame(height: 100)
                    .background(AureaColors.curveGraphBackground, in: RoundedRectangle(cornerRadius: 10))
                    .allowsHitTesting(false).accessibilityHidden(true)
                switch ease.interpolation {
                case 17, 18: bounceLoopControls(segment)
                case 7: bounceControls(segment)
                case 8: elasticControls(segment)
                case 10: overshootControls(segment)
                case 15:
                    cycleControls(segment)
                    cyclicSlider("curve_param_peak", ease.cyclicPeak, "curve.cyclic.peak") { apply(ease.cyclicWithPeak($0), to: segment.start) }
                    cyclicSlider("curve_param_decay", ease.cyclicDecay, "curve.cyclic.decay") { apply(ease.cyclicShape(decay: $0), to: segment.start) }
                    cyclicSlider("curve_param_sharpness", ease.cyclicSharp, "curve.cyclic.sharp") { apply(ease.cyclicShape(sharp: $0), to: segment.start) }
                default: cycleControls(segment)
                }
                HStack {
                    Spacer()
                    Button(AureaText.t("common_close")) { paramsOpen = false }
                        .frame(minHeight: 44).accessibilityIdentifier("curve.params.close")
                }
            }
            .foregroundColor(AureaColors.text)
            .padding(.horizontal, 16).padding(.vertical, 8)
        }
        .background(AureaColors.editorPanel.ignoresSafeArea())
        .presentationDetents([.height(330), .large])
        .accessibilityIdentifier("curve.params.sheet")
    }
    /// 1.1.5: Quique em loop / decrescente — saltos (1..16), altura e decaimento (um desfazer por arrasto).
    private func bounceLoopControls(_ segment: Segment) -> some View {
        VStack(alignment: .leading, spacing: 4) {
            cycleCount("curve_param_bounces", ease.bounceLoopCount, 1...curveBounceLoopMax, "curve.bounceLoop.count", "bounce loop") {
                apply(ease.bounceLoop(count: Float($0)), to: segment.start)
            }
            percentSlider("curve_param_height", value: ease.bounceLoopHeight, id: "curve.bounceLoop.height", gesture: "bounce loop") {
                apply(ease.bounceLoop(height: $0), to: segment.start)
            }
            if ease.interpolation == 18 {
                percentSlider("curve_param_decay", value: ease.bounceLoopDecay, id: "curve.bounceLoop.decay", gesture: "bounce loop") {
                    apply(ease.bounceLoop(decay: $0), to: segment.start)
                }
            }
        }.font(.aurea(size: PanelMetrics.label)).tint(curveGreen).padding(.horizontal, 6)
    }
    /// Uma fração da curva (0..1) com o rótulo e o valor em %.
    private func percentSlider(_ key: String, value: Float, id: String, gesture: String, _ set: @escaping (Float) -> Void) -> some View {
        HStack(spacing: 8) {
            Text(AureaText.t(key)).font(.aurea(size: PanelMetrics.note)).lineLimit(1)
            Slider(value: Binding(get: { value }, set: { set(min(1, max(0, $0))) }), in: 0...1,
                   onEditingChanged: { if $0 { model.beginGesture(gesture) } else { model.endGesture() } })
                .accessibilityLabel(AureaText.t(key)).accessibilityIdentifier(id)
            Text("\(Int((value * 100).rounded()))%").font(.aurea(size: 13)).monospacedDigit().accessibilityHidden(true)
        }.frame(minHeight: 44)
    }
    /// Quique: saltos (×1..×8) e força (um desfazer por arrasto).
    private func bounceControls(_ segment: Segment) -> some View {
        HStack(spacing: 8) {
            Button("×\(ease.bounceCount)") {
                set(ease.bounce(count: Float(ease.bounceCount % 8 + 1)), to: segment.start)
            }.accessibilityLabel(AureaText.t("curve_param_bounces", ease.bounceCount)).accessibilityIdentifier("curve.bounce.count")
            Text(AureaText.t("curve_param_strength")).font(.aurea(size: PanelMetrics.note)).lineLimit(1)
            Slider(value: Binding(get: { ease.bounceStrength }, set: { apply(ease.bounce(strength: $0), to: segment.start) }),
                in: 0.1...0.9, onEditingChanged: { if $0 { model.beginGesture("bounce") } else { model.endGesture() } })
                .accessibilityLabel(AureaText.t("curve_param_strength")).accessibilityIdentifier("curve.bounce.strength")
        }.font(.aurea(size: PanelMetrics.label)).tint(curveGreen).padding(.horizontal, 6).frame(height: 48)
    }
    /// Overshoot: quanto passa do valor final (um desfazer por arrasto).
    private func overshootControls(_ segment: Segment) -> some View {
        HStack(spacing: 8) {
            Text(AureaText.t("curve_param_amount")).font(.aurea(size: PanelMetrics.note)).lineLimit(1)
            Slider(value: Binding(get: { ease.overshootAmount }, set: { apply(ease.overshoot(amount: $0), to: segment.start) }),
                in: 0...1, onEditingChanged: { if $0 { model.beginGesture("overshoot") } else { model.endGesture() } })
                .accessibilityLabel(AureaText.t("curve_param_amount")).accessibilityIdentifier("curve.overshoot.amount")
        }.font(.aurea(size: PanelMetrics.label)).tint(curveGreen).padding(.horizontal, 6).frame(height: 48)
    }
    /// Elástico: oscilações (1..8) e amortecimento (um desfazer por arrasto).
    private func elasticControls(_ segment: Segment) -> some View {
        HStack(spacing: 6) {
            Slider(value: Binding(get: { Float(ease.elasticCycles) }, set: { value in
                    let cycles = min(8, max(1, Int(value.rounded())))
                    if cycles != ease.elasticCycles { apply(ease.elastic(cycles: Float(cycles)), to: segment.start) }
                }), in: 1...8, step: 1, onEditingChanged: { if $0 { model.beginGesture("elastic") } else { model.endGesture() } })
                .accessibilityLabel(AureaText.t("curve_param_oscillations"))
                .accessibilityValue(AureaText.t("curve_param_oscillations_value", ease.elasticCycles))
                .accessibilityIdentifier("curve.elastic.cycles")
            Slider(value: Binding(get: { ease.elasticDamping }, set: { apply(ease.elastic(damping: $0), to: segment.start) }),
                in: 0...1, onEditingChanged: { if $0 { model.beginGesture("elastic") } else { model.endGesture() } })
                .accessibilityLabel(AureaText.t("curve_param_damping")).accessibilityIdentifier("curve.elastic.damping")
        }.font(.aurea(size: PanelMetrics.label)).tint(curveGreen).padding(.horizontal, 6).frame(height: 48)
    }
    /// 0.4.6: Degraus, Repetir, Vai e volta, Onda e Aleatório (um desfazer por arrasto).
    @ViewBuilder private func cycleControls(_ segment: Segment) -> some View {
        HStack(spacing: 6) {
            switch ease.interpolation {
            case 9:
                cycleCount("curve_param_steps", ease.stepsCount, 2...32, "curve.steps.count", "steps") { apply(ease.steps($0), to: segment.start) }
            case 11:
                cycleCount("curve_param_repeats", ease.repeatCount, 1...16, "curve.repeat.count", "repeat") { apply(ease.repeating($0), to: segment.start) }
            case 12:
                cycleCount("curve_param_turns", ease.pingPongTurns, 1...17, "curve.pingpong.turns", "pingpong", by: 2) { apply(ease.pingPong($0), to: segment.start) }
            case 15:
                cycleCount("curve_param_cycles", ease.cyclicCount, ease.cyclicShaped ? 1...7 : 0...8, "curve.cyclic.count", "cyclic") { apply(ease.cyclic($0), to: segment.start) }
            case 13:
                cycleCount("curve_param_cycles", ease.waveCycles, 1...16, "curve.wave.cycles", "wave") { apply(ease.wave(cycles: Float($0)), to: segment.start) }
                Slider(value: Binding(get: { ease.waveAmplitude }, set: { apply(ease.wave(amplitude: $0), to: segment.start) }),
                    in: 0...1, onEditingChanged: { if $0 { model.beginGesture("wave") } else { model.endGesture() } })
                    .accessibilityLabel(AureaText.t("curve_param_amplitude")).accessibilityIdentifier("curve.wave.amplitude")
            default:
                cycleCount("curve_param_steps", ease.randomSteps, 2...32, "curve.random.steps", "random") { apply(ease.random(steps: $0), to: segment.start) }
                Slider(value: Binding(get: { ease.randomSmooth }, set: { apply(ease.random(smooth: $0), to: segment.start) }),
                    in: 0...1, onEditingChanged: { if $0 { model.beginGesture("random") } else { model.endGesture() } })
                    .accessibilityLabel(AureaText.t("curve_param_smooth")).accessibilityIdentifier("curve.random.smooth")
                Button(AureaText.t("curve_param_seed")) {
                    apply(ease.random(seed: Float((Int(ease.randomSeed * 65535) + 7919) % 65536) / 65535), to: segment.start)
                }.font(.aurea(size: PanelMetrics.note)).accessibilityIdentifier("curve.random.seed")
            }
        }.font(.aurea(size: PanelMetrics.label)).tint(curveGreen).padding(.horizontal, 6).frame(height: 48)
    }
    private func cyclicSlider(_ key: String, _ value: Float, _ id: String, _ set: @escaping (Float) -> Void) -> some View {
        HStack(spacing: 8) {
            Text(AureaText.t(key)).lineLimit(1)
            Slider(value: Binding(get: { value }, set: { set($0) }), in: 0...1,
                   onEditingChanged: { if $0 { model.beginGesture("cyclic") } else { model.endGesture() } })
                .accessibilityLabel(AureaText.t(key)).accessibilityIdentifier(id)
        }.font(.aurea(size: PanelMetrics.label)).tint(curveGreen).padding(.horizontal, 6).frame(height: 48)
    }
    /// Um inteiro da curva: rótulo com o valor e slider em passos (`by` 2 = só ímpares).
    private func cycleCount(_ key: String, _ value: Int, _ range: ClosedRange<Int>, _ id: String, _ gesture: String,
                            by: Int = 1, _ set: @escaping (Int) -> Void) -> some View {
        HStack(spacing: 4) {
            Text(AureaText.t(key, value)).font(.aurea(size: PanelMetrics.note)).lineLimit(1)
            Slider(value: Binding(get: { Float(value) }, set: { raw in
                    let lo = range.lowerBound
                    let n = lo + Int(((raw - Float(lo)) / Float(by)).rounded()) * by
                    let clamped = min(range.upperBound, max(lo, n))
                    if clamped != value { set(clamped) }
                }), in: Float(range.lowerBound)...Float(range.upperBound), step: Float(by),
                onEditingChanged: { if $0 { model.beginGesture(gesture) } else { model.endGesture() } })
                .accessibilityLabel(AureaText.t(key, value)).accessibilityIdentifier(id)
        }
    }
    private func jump(_ direction: Int) {
        guard let segment, let edge = compositionFrame(direction < 0 ? segment.start.time : segment.end.time),
              let neighbors = navigation(at: edge) else { return }
        let flag: UInt32 = direction < 0 ? 2 : 4
        guard (neighbors["flags"]?.uint32Value ?? 0) & flag != 0 else { return }
        let frame = direction < 0 ? neighbors["previousFrame"]?.int64Value : edge
        guard let frame, let next = navigation(at: frame), (next["flags"]?.uint32Value ?? 0) & 8 != 0,
              let start = next["segmentStart"]?.int64Value else { return }
        model.curveSelectedTime = Int32(clamping: start)
        if model.status.playing != 0 { model.playPause() }
        model.seek(toFrame: frame)
        load()
    }
    /// Lê as curvas salvas (arquivos de Presets › Curva, validados pelo motor).
    private func loadSaved() {
        let directory = PanelPresetKind.curve.directory
        let files = ((try? FileManager.default.contentsOfDirectory(at: directory, includingPropertiesForKeys: nil)) ?? [])
            .filter { $0.pathExtension == "json" }
            .sorted { $0.lastPathComponent.lowercased() < $1.lastPathComponent.lowercased() }
        saved = files.compactMap { url in
            guard let source = try? String(contentsOf: url, encoding: .utf8),
                  let value = curvePresetEase(model.engine.parseCurvePreset(source).map(\.floatValue)) else { return nil }
            return (url.deletingPathExtension().lastPathComponent, value)
        }
    }
    private func savePreset(name: String, ease: CurveEase) {
        let title = name.trimmingCharacters(in: .whitespacesAndNewlines)
        guard !title.isEmpty else { return }
        defer { loadSaved() }
        let h = ease.handles
        // O JSON do motor leva a força da bézier; sem ele, o formato antigo (×1).
        let engineJSON = model.engine.makeCurvePreset(title, interpolation: ease.interpolation,
            handles: curvePresetValues(ease).dropFirst().map { NSNumber(value: $0) })
        let object: [String: Any] = ["aurea_preset": 1, "kind": "curve", "name": title,
            "curve": ["interp": NSNumber(value: ease.interpolation), "x1": NSNumber(value: h[0]), "y1": NSNumber(value: h[1]),
                      "x2": NSNumber(value: h[2]), "y2": NSNumber(value: h[3])]]
        do {
            let directory = AureaPaths.documents.appendingPathComponent("presets/curva", isDirectory: true)
            try FileManager.default.createDirectory(at: directory, withIntermediateDirectories: true)
            let safe = title.components(separatedBy: CharacterSet(charactersIn: "/\\:")).joined(separator: "-")
            var url = directory.appendingPathComponent(safe + ".json"), counter = 2
            while FileManager.default.fileExists(atPath: url.path) { url = directory.appendingPathComponent("\(safe) \(counter).json"); counter += 1 }
            // Sem dado nao se grava ARQUIVO VAZIO: um preset ilegivel e pior
            // que nenhum, porque aparece na lista e nao abre. Ver AureaJSON.h.
            let data: Data
            if !engineJSON.isEmpty, let bytes = engineJSON.data(using: .utf8) { data = bytes }
            else {
                guard let fallback = AureaJSONData(object, false) else { throw CocoaError(.fileWriteInvalidFileName) }
                data = fallback
            }
            try data.write(to: url, options: .atomic)
        } catch { model.toast = error.localizedDescription }
    }
}

/// 1.1.5: a QUANTIDADE de ciclos na curva editável (par do `FreeCycleRail` do CurvePanel.kt).
/// Fica numa faixa própria acima do gráfico, para nunca disputar o toque com os pontos.
/// Arrastar parte da curva do começo do gesto: o que a pessoa mexeu nos outros ciclos
/// continua. Um arrasto = um desfazer.
private struct NativeFreeCycleRail: View {
    static let most: Float = 16
    let points: [Float]
    let cycles: ([Float]) -> Int
    let withCycles: ([Float], Float) -> [Float]?
    let onBegin: () -> Void
    let onChange: ([Float]) -> Void
    let onEnd: () -> Void
    @State private var drag: RailDrag?
    @GestureState private var touching = false
    private struct RailDrag {
        var source: [Float]
        var start: Float
        var target: Float
        var from: CGFloat = 0
        var began = false
    }
    var body: some View {
        let count = cycles(points)
        let label = AureaText.t("curve_param_cycles", count)
        return HStack(spacing: 0) {
            Text(label).font(.aurea(size: 12, weight: .medium)).foregroundColor(AureaColors.muted).lineLimit(1)
            GeometryReader { geometry in
                Canvas { context, size in draw(context, size, count) }
                    .contentShape(Rectangle())
                    .gesture(DragGesture(minimumDistance: 0)
                        .updating($touching) { _, active, _ in active = true }
                        .onChanged { value in move(value.translation.width, width: geometry.size.width, count: count) }
                        .onEnded { _ in finish() })
            }
        }
        .padding(.leading, 12).padding(.trailing, 4).frame(height: 32)
        .onChange(of: touching) { active in if !active { finish() } }
        .onDisappear { finish() }
        .accessibilityElement(children: .ignore)
        .accessibilityLabel(label)
        .accessibilityIdentifier("curve.free.cycles")
        .accessibilityAdjustableAction { direction in
            let next: Int = direction == .increment ? count + 1 : count - 1
            guard next >= 0, next <= Int(Self.most), let curve = withCycles(points, Float(next)) else { return }
            onBegin(); onChange(curve); onEnd()
        }
    }
    private func draw(_ context: GraphicsContext, _ size: CGSize, _ count: Int) {
        let y: CGFloat = size.height / 2
        let span: CGFloat = max(1, size.width - 2 * curveInset)
        let shown: Float = min(Self.most, max(0, drag?.target ?? Float(count)))
        let x: CGFloat = curveInset + CGFloat(shown / Self.most) * span
        func line(_ a: CGFloat, _ b: CGFloat, _ color: Color, _ width: CGFloat) {
            var path = Path(); path.move(to: CGPoint(x: a, y: y)); path.addLine(to: CGPoint(x: b, y: y))
            context.stroke(path, with: .color(color), style: StrokeStyle(lineWidth: width, lineCap: .round))
        }
        line(curveInset, size.width - curveInset, AureaColors.muted.opacity(0.35), 2)
        line(curveInset, x, curveGreen, 2)
        if drag != nil { context.fill(Path(ellipseIn: CGRect(x: x - 13, y: y - 13, width: 26, height: 26)), with: .color(AureaColors.fxThumbHalo)) }
        context.fill(Path(ellipseIn: CGRect(x: x - 7, y: y - 7, width: 14, height: 14)), with: .color(.white))
        line(x - 3.5, x + 3.5, curveGreen, 1.5)
    }
    private func move(_ dx: CGFloat, width: CGFloat, count: Int) {
        if drag == nil { drag = RailDrag(source: points, start: Float(count), target: Float(count)) }
        guard var d = drag else { return }
        if !d.began {
            guard abs(dx) >= 6 else { return }
            d.began = true
            d.from = dx
            onBegin()
        }
        let span: CGFloat = max(1, width - 2 * curveInset)
        let delta = Float((dx - d.from) / span) * Self.most
        d.target = min(Self.most, max(0, d.start + delta))
        drag = d
        if d.target == d.start { onChange(d.source) }
        else if let next = withCycles(d.source, d.target) { onChange(next) }
    }
    private func finish() {
        guard let d = drag else { return }
        drag = nil
        if d.began { onEnd() }
    }
}

/// Entry point for older curve panels; the actual editor is the shared sheet.
struct ExpressionEditor: View {
    @EnvironmentObject private var model: AureaModel
    var body: some View {
        Button {
            guard let layer = model.primarySelection else { return }
            model.expressionSheet = ExpressionRequest(layer: layer, label: AureaText.t("panel_expressao"),
                tracks: [ExpressionTrack(property: model.curveProperty, effect: model.curveEffect, param: model.curveParam)])
        } label: {
            HStack(spacing: 8) {
                Text("=").font(.aurea(size: 22, weight: .bold))
                Text(AureaText.t("panel_expressao")).font(.aurea(size: 14, weight: .semibold))
                Spacer()
            }.foregroundStyle(AureaColors.accent).frame(height: 44)
        }.buttonStyle(AureaPressStyle(shrink: 1)).padding(.horizontal, 14)
    }
}

/// Source time at the playhead. The Effects sidebar edits its track.
struct TimeRemapEffectEditor: View {
    @EnvironmentObject private var model: AureaModel
    let enabled: Bool
    @State private var dragLocal: Int32?
    private var id: Int64 { model.primarySelection ?? 0 }
    private var fps: Float { Float(model.compositionFps > 0 ? model.compositionFps : 30) }
    private var flags: UInt32 { (model.detail["timeFlags"] as? NSNumber)?.uint32Value ?? 0 }
    private var unlocked: Bool { model.selectedLayer?.locked == false }

    var body: some View {
        let layer = id
        let data = model.engine.timeRemap(layer).map(\.floatValue)
        VStack(alignment: .leading, spacing: 4) {
            if enabled && flags & 4 != 0 && data.count >= 5 {
                let source = model.engine.timeRemapCurrentSource(layer)
                let value = source.isFinite ? Float(source) : 0
                let last = max(1, data[3] > 0 ? data[3] : data[2] - data[1] - 1)
                let local = model.localPlayhead
                let inside = Float(local) >= data[1] && Float(local) <= data[2]
                let editable = inside && unlocked
                let title = AureaText.t("remap_linha_tempo")
                let label = timecode(Int(value.rounded()))
                HStack(spacing: 0) {
                    FxParamLabel(label: title, height: 45, active: editable, enabled: editable)
                        .padding(FxParamMath.LABEL_MARGIN)
                    FxRuler(value: value, step: 1, min: 0, max: last, enabled: editable,
                            identifier: "effects.remap.ruler", accessibilityLabel: AureaText.t("om_fx_ruler", title),
                            accessibilityValue: label, limits: true, onBegin: {
                        dragLocal = local
                        model.beginGesture(title)
                    }, onValue: { next in
                        write(next, on: layer, at: dragLocal ?? local)
                    }, onEnd: { finishDrag() })
                    .frame(height: FxParamMath.ROW_RULER - 12)
                    FxValueBox(text: label, height: 45, width: 85, enabled: editable, onTap: {
                        openKeypad(title: title, value: value, last: last, local: local)
                    })
                    .padding(FxParamMath.LABEL_MARGIN)
                    .accessibilityIdentifier("effects.remap.timecode")
                }
                .frame(height: FxParamMath.ROW_RULER)
                if !inside && unlocked { PanelNotice(AureaText.t("remap_fora_clipe")) }
                if unlocked && data[2] - data[1] >= 2 {
                    PanelItemRow(glyph: CupertinoGlyph.ArrowLeftRight, title: AureaText.t("remap_ao_contrario"), tag: "effects.remap.reverse") {
                        guard model.engine.reverseTimeRemap(forLayer: id) else { return }
                        model.unaliasThumbs(id)
                        model.refreshModel(force: true)
                    }
                }
                if unlocked {
                    // À vista: é o que decide se a câmera lenta fica lisa ou repete quadros.
                    if model.selectedLayer?.kind == 1 {
                        PanelChoiceRow(label: AureaText.t("remap_interpolacao"),
                                       options: ["remap_interp_off", "remap_interp_blend", "remap_interp_flow"].map { AureaText.t($0) },
                                       isOn: { $0 == (flags & 16 != 0 ? 2 : flags & 8 != 0 ? 1 : 0) }) { mode in
                            model.mutate { $0.setFrameBlendForLayer(id, mode: UInt32(mode)) }
                            model.refreshModel(force: true)
                        }
                    }
                    PanelSection(title: AureaText.t("om_lp_speed_tab_options"), glyph: CupertinoGlyph.SliderHorizontal3,
                                 tag: "effects.remap.options", startOpen: false, flat: true) {
                        NativePanelToggle(AureaText.t("remap_manter_tom"), checked: flags & 128 != 0, fontSize: 13, weight: .regular) { value in
                            model.mutate { $0.setKeepPitch(forLayer: id, on: value) }
                            model.refreshModel(force: true)
                        }
                    }
                }
            } else {
                PanelNotice(AureaText.t("remap_ligue_efeito"))
            }
        }
        .frame(maxWidth: .infinity, alignment: .leading)
        .accessibilityIdentifier("effects.remap.controls")
        .onDisappear { finishDrag() }
    }

    private func timecode(_ frames: Int) -> String {
        let parts = Timecode.split(Int32(clamping: max(0, frames)), fps)
        return String(format: fps > 100 ? "%d:%02d:%02d:%03d" : "%d:%02d:%02d:%02d", parts.hours, parts.minutes, parts.seconds, parts.frames)
    }

    private func finishDrag() {
        guard dragLocal != nil else { return }
        dragLocal = nil
        model.endGesture()
    }

    private func write(_ value: Float, on layer: Int64, at local: Int32) {
        guard model.primarySelection == layer,
              model.engine.setTimeRemapValue(layer, time: Int64(local), value: value.rounded()) else { return }
        model.refreshModel(force: true)
    }

    private func openKeypad(title: String, value: Float, last: Float, local: Int32) {
        let project = model.projectGeneration, layer = id
        let composition = (model.composition[AureaCompositionId] as? NSNumber)?.uint64Value
        model.numericKeypad = KeypadRequest(title: title, value: value / fps, unit: "s", min: 0, max: last / fps, decimals: 3) { seconds in
            guard model.projectGeneration == project, model.primarySelection == layer,
                  (model.composition[AureaCompositionId] as? NSNumber)?.uint64Value == composition else { return }
            model.beginGesture(title)
            write(seconds * fps, on: layer, at: local)
            model.endGesture()
        }
    }
}

// TimeRemapGraph.kt: source frame vertically, layer-local time horizontally.
struct TimeRemapEditor: View {
    @EnvironmentObject private var model: AureaModel
    var expanded = false
    var expandedHeight: CGFloat = 240
    @State private var fullscreen = false
    @State private var viewport: TrackGraphViewport?
    @State private var panInitial: TrackGraphViewport?
    @State private var grabOffset = CGPoint.zero
    @State private var values: [Float] = []
    @State private var selected = -1
    @State private var editingPoint: Int?
    private var id: Int64 { model.primarySelection ?? 0 }
    private var points: [[Float]] {
        guard values.count >= 5 else { return [] }
        let count = min(max(0, Int(values[0])), (values.count - 5) / 7)
        return (0..<count).map { index in Array(values[(5 + index * 7)..<(12 + index * 7)]) }
    }
    private var fitLow: Float { values.count >= 5 ? values[1] : 0 }
    private var low: Float { viewport.map { Float($0.from) } ?? fitLow }
    private var fitHigh: Float { values.count >= 5 ? max(values[2], fitLow + 1) : 1 }
    private var high: Float { viewport.map { Float($0.to) } ?? fitHigh }
    private var fitSourceMax: Float {
        if values.count >= 5 && values[3] > 0 { return values[3] }
        return max(1, (points.map { $0[1] }.max() ?? 0) * 1.2)
    }
    private var sourceLow: Float { viewport.map { Float($0.low) } ?? 0 }
    private var sourceMax: Float { viewport.map { Float($0.high) } ?? fitSourceMax }
    private var view: TrackGraphViewport { viewport ?? TrackGraphViewport(from: Double(fitLow), to: Double(fitHigh), low: 0, high: Double(fitSourceMax)) }
    private var speedLabel: String {
        let speed = values.count >= 5 ? values[4] : 0
        if abs(speed) < 0.005 { return AureaText.t("panel_congelado_cabecote") }
        let number = String(format: "%.2f", abs(speed))
        return AureaText.t(speed < 0 ? "ios_speed_at_playhead_reversed" : "ios_speed_at_playhead", number)
    }
    private func load() {
        values = model.engine.timeRemap(id).map(\.floatValue)
        if !points.indices.contains(selected) { selected = -1 }
    }
    private func refresh() { model.refreshModel(force: true); load() }
    private func finish() {
        guard editingPoint != nil else { return }
        editingPoint = nil
        model.engine.endUndoGroup()
    }
    var body: some View {
        VStack(alignment: .leading, spacing: 0) {
            if !points.isEmpty {
                HStack {
                    Button("−") { viewport = view.transformed(zoom: 1/1.5) }.frame(width: 44, height: 44)
                    Button("+") { viewport = view.transformed(zoom: 1.5) }.frame(width: 44, height: 44)
                    Button(AureaText.t("panel_ajustar")) { viewport = nil }.frame(minWidth: 44, minHeight: 44)
                    Spacer()
                    if !expanded { Button(AureaText.t("panel_expandir")) { fullscreen = true }.frame(minHeight: 44) }
                }
                GeometryReader { geometry in
                    ZStack {
                        Canvas { context, size in draw(context, size: size) }
                        TimeRemapTouchSurface(
                            hit: { hit($0, size: geometry.size) },
                            onTap: { location in tap(location, size: geometry.size) },
                            onLongPress: { location in remove(location, size: geometry.size) },
                            onBegin: { index, location in
                                finish(); selected = index; editingPoint = index
                                let key = position(points[index], size: geometry.size)
                                grabOffset = CGPoint(x: key.x-location.x, y: key.y-location.y)
                                model.engine.beginUndoGroup()
                            },
                            onMove: { index, location in move(index, location: location, size: geometry.size) },
                            onEnd: finish,
                            onPan: { translation, ended in
                                if panInitial == nil { panInitial = view }
                                if let initial = panInitial {
                                    viewport = initial.transformed(zoom: 1, dx: Double(translation.x / max(1, geometry.size.width - 48)), dy: Double(translation.y / max(1, geometry.size.height - 48)))
                                }
                                if ended { panInitial = nil }
                            })
                    }
                }.frame(height: expanded ? expandedHeight : 240).background(AureaColors.chip, in: RoundedRectangle(cornerRadius: 10))
                    .clipShape(RoundedRectangle(cornerRadius: 10))
                    // Curva do remapeamento: o tempo corre para a direita em qualquer idioma.
                    .keepLtr()
                Text(speedLabel).font(.aurea(size: 12)).foregroundStyle(AureaColors.muted)
                    .frame(maxWidth: .infinity, alignment: .leading).padding(.top, 6)
                if points.indices.contains(selected) {
                    HStack(spacing: 6) {
                        Text(AureaText.t("i18n_point_n", selected + 1)).font(.aurea(size: 12)).foregroundStyle(AureaColors.muted)
                        interpolationChip(1, "panel_linear")
                        interpolationChip(5, "panel_suave")
                        interpolationChip(0, "panel_congelar")
                    }.padding(.top, 6)
                }
                Text(AureaText.t("panel_toque_curva_criar_ponto_arraste_mudar"))
                    .font(.aurea(size: 11)).foregroundStyle(AureaColors.muted)
                    .fixedSize(horizontal: false, vertical: true).padding(.top, 4)
            }
        }.frame(maxWidth: .infinity, alignment: .leading)
            .onAppear(perform: load)
            .onChange(of: model.status.modelRevision) { _ in load() }
            .onChange(of: model.status.playhead) { _ in load() }
            .onChange(of: id) { _ in finish(); selected = -1; load() }
            .onDisappear(perform: finish)
            .fullScreenCover(isPresented: $fullscreen) {
                GeometryReader { bounds in
                    VStack {
                        Button(AureaText.t("editor_sair_tela_cheia")) { fullscreen = false }.frame(minHeight: 44)
                        TimeRemapEditor(expanded: true, expandedHeight: max(96, bounds.size.height - 220)).environmentObject(model)
                        Spacer(minLength: 0)
                    }.padding(16).background(AureaColors.background)
                }.interactiveDismissDisabled()
            }
    }
    private func interpolationChip(_ interpolation: Int32, _ label: String) -> some View {
        let active = points.indices.contains(selected) && Int32(points[selected][2]) == interpolation
        return Button {
            guard points.indices.contains(selected) else { return }
            let point = points[selected]
            _ = model.engine.editTimeRemap(id, index: Int32(selected), time: Int64(point[0]), value: point[1], interpolation: interpolation)
            refresh()
        } label: {
            Text(AureaText.t(label)).font(.aurea(size: 12)).foregroundStyle(active ? AureaColors.accent : AureaColors.text)
                .padding(.horizontal, 10).padding(.vertical, 6)
                .background(active ? AureaColors.accentDim : AureaColors.chip, in: RoundedRectangle(cornerRadius: 8))
        }.buttonStyle(AureaPressStyle())
    }
    private func position(_ point: [Float], size: CGSize) -> CGPoint {
        CGPoint(x: 24 + CGFloat((point[0] - low) / (high - low)) * max(1, size.width - 48),
                y: size.height - 24 - CGFloat((point[1] - sourceLow) / max(0.0001, sourceMax-sourceLow)) * max(1, size.height - 48))
    }
    private func frame(at x: CGFloat, size: CGSize) -> Int64 {
        let value = low + Float((x - 24) / max(1, size.width - 48)) * (high - low)
        return Int64(floor(Double(value) + 0.5))
    }
    private func hit(_ location: CGPoint, size: CGSize) -> Int? {
        var nearest: Int?, distance: CGFloat = 28
        for (index, point) in points.enumerated() {
            let p = position(point, size: size), d = hypot(p.x - location.x, p.y - location.y)
            if d < distance { nearest = index; distance = d }
        }
        return nearest
    }
    private func tap(_ location: CGPoint, size: CGSize) {
        if let index = hit(location, size: size) { selected = index; return }
        // index=-1 samples the existing C++ curve: inserting alone changes no motion.
        selected = Int(model.engine.editTimeRemap(id, index: -1, time: frame(at: location.x, size: size), value: 0, interpolation: -1))
        refresh()
    }
    private func remove(_ location: CGPoint, size: CGSize) {
        guard points.count > 2, let index = hit(location, size: size) else { return }
        model.engine.removeTimeRemap(id, index: UInt32(index))
        selected = -1; refresh()
    }
    private func move(_ index: Int, location: CGPoint, size: CGSize) {
        guard let index = editingPoint, points.indices.contains(index) else { return }
        let location = CGPoint(x: location.x+grabOffset.x, y: location.y+grabOffset.y)
        let value = max(0, sourceLow + Float((size.height - 24 - location.y) / max(1, size.height - 48)) * (sourceMax-sourceLow))
        let moved = model.engine.editTimeRemap(id, index: Int32(index), time: frame(at: location.x, size: size), value: value, interpolation: -1)
        if moved >= 0 { selected = Int(moved); editingPoint = Int(moved) }
        refresh()
    }
    private func draw(_ context: GraphicsContext, size: CGSize) {
        let pad: CGFloat = 24, width = max(1, size.width - 48), height = max(1, size.height - 48)
        func line(_ start: CGPoint, _ end: CGPoint, _ color: Color, _ stroke: CGFloat) {
            var path = Path(); path.move(to: start); path.addLine(to: end)
            context.stroke(path, with: .color(color), lineWidth: stroke)
        }
        for index in 1...3 {
            let x = pad + width * CGFloat(index) / 4, y = pad + height * CGFloat(index) / 4
            line(CGPoint(x: x, y: pad), CGPoint(x: x, y: size.height - pad), .white.opacity(0.06), 1)
            line(CGPoint(x: pad, y: y), CGPoint(x: size.width - pad, y: y), .white.opacity(0.06), 1)
        }
        let keys = points
        if let first = keys.first {
            var path = Path(); path.move(to: position(first, size: size))
            for index in 0..<max(0, keys.count - 1) {
                let a = keys[index], b = keys[index + 1]
                let ease = CurveEase(interpolation: UInt32(a[2]), x1: a[3], y1: a[4], x2: a[5], y2: a[6])
                for sample in 1...32 {
                    let u = Float(sample) / 32
                    path.addLine(to: position([a[0] + (b[0] - a[0]) * u, a[1] + (b[1] - a[1]) * ease.transform(u)], size: size))
                }
            }
            context.stroke(path, with: .color(AureaColors.accent), lineWidth: 2.5)
        }
        let playhead = Float(model.localPlayhead)
        if playhead >= low && playhead <= high {
            let x = position([playhead, 0], size: size).x
            line(CGPoint(x: x, y: pad * 0.5), CGPoint(x: x, y: size.height - pad * 0.5), Color(red: 1, green: 90 / 255, blue: 90 / 255), 1.5)
        }
        for (index, point) in keys.enumerated() {
            let center = position(point, size: size)
            context.fill(Path(ellipseIn: CGRect(x: center.x - 8, y: center.y - 8, width: 16, height: 16)), with: .color(.black.opacity(0.5)))
            context.fill(Path(ellipseIn: CGRect(x: center.x - 6, y: center.y - 6, width: 12, height: 12)), with: .color(index == selected ? .white : AureaColors.accent))
        }
    }
}

/// The graph owns drags inside its bounds: keys take priority, empty space pans. Scroll outside the graph remains available.
private struct TimeRemapTouchSurface: UIViewRepresentable {
    var hit: (CGPoint) -> Int?
    var onTap: (CGPoint) -> Void
    var onLongPress: (CGPoint) -> Void
    var onBegin: (Int, CGPoint) -> Void
    var onMove: (Int, CGPoint) -> Void
    var onEnd: () -> Void
    var onPan: (CGPoint, Bool) -> Void
    func makeCoordinator() -> Coordinator { Coordinator(self) }
    func makeUIView(context: Context) -> UIView {
        let view = UIView(); view.backgroundColor = .clear
        let pan = UIPanGestureRecognizer(target: context.coordinator, action: #selector(Coordinator.pan(_:)))
        pan.maximumNumberOfTouches = 1; pan.delegate = context.coordinator
        let hold = UILongPressGestureRecognizer(target: context.coordinator, action: #selector(Coordinator.hold(_:)))
        hold.minimumPressDuration = 0.5
        let tap = UITapGestureRecognizer(target: context.coordinator, action: #selector(Coordinator.tap(_:)))
        tap.require(toFail: hold); tap.require(toFail: pan)
        view.addGestureRecognizer(pan); view.addGestureRecognizer(hold); view.addGestureRecognizer(tap)
        return view
    }
    func updateUIView(_ uiView: UIView, context: Context) { context.coordinator.owner = self }
    /// 1.0.6: o `onEnd` publica no modelo; de dentro do dismantle isso reentra o grafo
    /// do SwiftUI que está desmontando (abort). Vai para a próxima volta do runloop.
    static func dismantleUIView(_ uiView: UIView, coordinator: Coordinator) {
        DispatchQueue.main.async { coordinator.finish() }
    }
    final class Coordinator: NSObject, UIGestureRecognizerDelegate {
        var owner: TimeRemapTouchSurface
        private var index: Int?
        init(_ owner: TimeRemapTouchSurface) { self.owner = owner }
        func finish() {
            guard index != nil else { return }
            index = nil; owner.onEnd()
        }
        func gestureRecognizerShouldBegin(_ gestureRecognizer: UIGestureRecognizer) -> Bool {
            return true
        }
        @objc func tap(_ recognizer: UITapGestureRecognizer) {
            guard recognizer.state == .ended, let view = recognizer.view else { return }
            owner.onTap(recognizer.location(in: view))
        }
        @objc func hold(_ recognizer: UILongPressGestureRecognizer) {
            guard recognizer.state == .began, let view = recognizer.view else { return }
            owner.onLongPress(recognizer.location(in: view))
        }
        private func panTranslation(_ recognizer: UIPanGestureRecognizer, _ view: UIView) -> CGPoint { recognizer.translation(in: view) }
        @objc func pan(_ recognizer: UIPanGestureRecognizer) {
            guard let view = recognizer.view else { finish(); return }
            let location = recognizer.location(in: view)
            switch recognizer.state {
            case .began:
                let translation = recognizer.translation(in: view)
                index = owner.hit(CGPoint(x: location.x - translation.x, y: location.y - translation.y))
                if let index { owner.onBegin(index, CGPoint(x: location.x-translation.x, y: location.y-translation.y)) }
            case .changed:
                if let index { owner.onMove(index, location) } else { owner.onPan(panTranslation(recognizer, view), false) }
            case .ended, .cancelled, .failed:
                if index == nil { owner.onPan(panTranslation(recognizer, view), true) }; finish()
            default: break
            }
        }
    }
}

// ExpressionSheet.kt: shared expression target, including vector properties.
struct ExpressionTrack: Equatable {
    let property: UInt32
    let effect: UInt32
    let param: UInt32
    init(property: UInt32, effect: UInt32 = .max, param: UInt32 = 0) {
        self.property = property; self.effect = effect; self.param = param
    }
}
/// v70: os bounces do After Effects inteiros (ExpressionSheet.kt `BounceInertia`/`BounceDrop`).
enum ExpressionCode {
    static let bounceInertia = """
    amp = .06;
    freq = 2.5;
    decay = 5.0;
    n = 0;
    if (numKeys > 0) {
      n = nearestKey(time).index;
      if (key(n).time > time) n--;
    }
    t = n == 0 ? 0 : time - key(n).time;
    if (n > 0 && t < 1) {
      v = velocityAtTime(key(n).time - thisComp.frameDuration / 10);
      value + v * amp * Math.sin(freq * t * 2 * Math.PI) / Math.exp(decay * t);
    } else {
      value;
    }
    """
    static let bounceDrop = """
    e = .7;
    g = 5000;
    nMax = 9;
    n = 0;
    if (numKeys > 0) {
      n = nearestKey(time).index;
      if (key(n).time > time) n--;
    }
    if (n > 0) {
      t = time - key(n).time;
      v = -velocityAtTime(key(n).time - .001) * e;
      vl = length(v);
      vu = vl > 0 ? v / vl : v * 0;
      tCur = 0;
      segDur = 2 * vl / g;
      tNext = segDur;
      nb = 1;
      while (tNext < t && nb <= nMax) {
        vl *= e;
        segDur *= e;
        tCur = tNext;
        tNext += segDur;
        nb++;
      }
      if (nb <= nMax) {
        delta = t - tCur;
        value + vu * delta * (vl - g * delta / 2);
      } else {
        value;
      }
    } else {
      value;
    }
    """
}
struct ExpressionRequest: Identifiable {
    let id = UUID()
    let layer: Int64
    let label: String
    let tracks: [ExpressionTrack]
    let scale: Float
    let unit: String
    init(layer: Int64, label: String, tracks: [ExpressionTrack], scale: Float = 1, unit: String = "") {
        self.layer = layer; self.label = label; self.tracks = tracks; self.scale = scale; self.unit = unit
    }
    var packedTracks: [NSNumber] { tracks.flatMap { [NSNumber(value: $0.property), NSNumber(value: $0.effect), NSNumber(value: $0.param)] } }
}
private struct ExpressionDiagnostic {
    var ok = true
    var message = ""
    var line = 0
    var column = 0
    init() {}
    init(_ info: [String: Any]) {
        ok = (info["ok"] as? NSNumber)?.boolValue ?? true
        message = info["message"] as? String ?? ""
        line = (info["line"] as? NSNumber)?.intValue ?? 0
        column = (info["column"] as? NSNumber)?.intValue ?? 0
    }
}

@MainActor
struct ExpressionSheet: View {
    @EnvironmentObject private var model: AureaModel
    let request: ExpressionRequest
    let onDismiss: () -> Void
    @State private var source = ""
    @State private var selection = NSRange(location: 0, length: 0)
    @State private var info: [String: Any] = [:]
    @State private var syntax = ExpressionDiagnostic()
    @State private var values: [Float] = []
    @State private var refused = false
    @State private var loaded = false
    @State private var codeScroll: CGFloat = 0
    private let snippets = ["wiggle(2, 30)", "shake(30, 8)", "shake(80, 14, 0.6, 0.6, inPoint)", "ease(timeSinceMarker(), 0, 0.3, 120, 100)", "posterizeTime(12); wiggle(2, 30)", "loopOut(\"cycle\")", "time * 90", "value", "loopOut(\"pingpong\")", "linear(time, 0, 1, 0, 100)", "effect(\"Slider Control\")(\"Slider\")", "thisComp.layer(1).transform.position", "random(0, 100)",
        // AE animation: espaço da camada, mira, caixa do conteúdo e outra composição (ExpressionSheet.kt).
        "thisComp.layer(1).toComp([0, 0])", "fromComp(thisComp.layer(1).toComp([0, 0]))",
        "thisComp.layer(1).toWorld(thisComp.layer(1).anchorPoint)", "lookAt(position, thisComp.layer(1).position)",
        "var r = thisLayer.sourceRectAtTime(); [r.left + r.width / 2, r.top + r.height / 2]",
        "comp(\"Comp 1\").layer(1).transform.position"]
    /// v70: atalhos do texto-fonte (o resultado vira o texto) — ExpressionSheet.kt `TextSnippets`.
    private let textSnippets = ["value.substr(0, Math.floor(time * 12))", "Math.round(linear(time, 0, 2, 0, 1000))", "timeToTimecode()",
        "value.toUpperCase()", "\"Pontos: \" + Math.floor(time * 10)", "time.toFixed(1) + \"s\"", "thisComp.layer(1).name",
        "value + \" \" + Math.floor(time)"]
    /// v70: no texto-fonte o resultado é texto.
    private var textSource: Bool { request.tracks.first?.property == 50 }
    /// Atalho: o rótulo (nil = o próprio código) e o código. Os bounces trocam o texto todo.
    private var shortcuts: [(String?, String)] {
        textSource ? textSnippets.map { (nil, $0) }
            : [(AureaText.t("expr_snip_bounce"), ExpressionCode.bounceInertia), (AureaText.t("expr_snip_bounce_drop"), ExpressionCode.bounceDrop)]
                + snippets.map { (nil, $0) }
    }
    private var applied: Bool { (info["exists"] as? NSNumber)?.boolValue == true }
    private var enabled: Bool { (info["enabled"] as? NSNumber)?.boolValue == true }
    private var dirty: Bool { source != (info["source"] as? String ?? "") }
    private var shownError: ExpressionDiagnostic? {
        if !syntax.ok { return syntax }
        if !dirty && applied, let error = info["error"] as? String, !error.isEmpty {
            var diagnostic = ExpressionDiagnostic(); diagnostic.ok = false; diagnostic.message = error
            diagnostic.line = (info["line"] as? NSNumber)?.intValue ?? 0
            diagnostic.column = (info["column"] as? NSNumber)?.intValue ?? 0
            return diagnostic
        }
        return nil
    }
    private var status: (String, Color) {
        if refused { return (AureaText.t("panel_motor_recusou_esta_propriedade"), AureaColors.danger) }
        if let error = shownError {
            let message = error.line > 0 ? AureaText.t("pn_expr_error_at", error.line, error.column, error.message) : error.message
            return (message + (!dirty && applied && syntax.ok ? AureaText.t("panel_usando_valor_keyframes") : ""), AureaColors.danger)
        }
        if dirty { return (AureaText.t(source.trimmingCharacters(in: .whitespacesAndNewlines).isEmpty ? "panel_aplicar_sem_texto_remove_expressao" : "panel_sintaxe_ok_toque_aplicar"), AureaColors.muted) }
        if applied && !enabled { return (AureaText.t("panel_desligada_propriedade_usa_keyframes"), AureaColors.muted) }
        if applied && textSource { return (AureaText.t("panel_resultado_agora") + "\u{201C}" + (info["text"] as? String ?? "") + "\u{201D}", AureaColors.keyframe) }
        if applied { return (AureaText.t("panel_resultado_agora") + values.map { numeroPtBr($0, casas: 2) + request.unit }.joined(separator: " · "), AureaColors.keyframe) }
        return (AureaText.t("panel_escreva_expressao_ou_toque_num_atalho"), AureaColors.muted)
    }
    var body: some View {
        VStack(spacing: 0) {
            HStack(spacing: 8) {
                sheetButton(AureaText.t("panel_fechar"), color: AureaColors.text, action: onDismiss)
                    .accessibilityIdentifier("expression.close").keyboardShortcut(.cancelAction)
                sheetButton(AureaText.t("panel_aplicar"), color: AureaColors.accent, enabled: dirty) { apply(source) }
                    .accessibilityIdentifier("expression.apply")
            }.padding(.horizontal, 16).padding(.vertical, 8)
            ScrollView {
                VStack(alignment: .leading, spacing: 0) {
                    HStack(spacing: 8) {
                        VStack(alignment: .leading, spacing: 0) {
                            Text(AureaText.t("panel_expressao")).font(.aurea(size: 17, weight: .bold))
                            Text(request.label).font(.aurea(size: 13)).foregroundStyle(AureaColors.muted)
                        }.frame(maxWidth: .infinity, alignment: .leading)
                        if applied {
                            Text(AureaText.t(enabled ? "panel_ligada" : "panel_desligada")).font(.aurea(size: 13)).foregroundStyle(AureaColors.muted)
                            AureaToggle(checked: enabled) { on in
                                _ = model.engine.enableExpressions(request.layer, tracks: request.packedTracks, enabled: on)
                                model.refreshModel(force: true); reread()
                            }
                        }
                    }.padding(.bottom, 12)
                    codeEditor
                    Text(status.0).font(.aurea(size: 12)).foregroundStyle(status.1).fixedSize(horizontal: false, vertical: true).padding(.top, 8)
                    ScrollView(.horizontal, showsIndicators: false) {
                        HStack(spacing: 6) {
                            ForEach(Array(shortcuts.enumerated()), id: \.offset) { _, item in
                                Button {
                                    if item.0 != nil {
                                        source = item.1; selection = NSRange(location: (item.1 as NSString).length, length: 0)
                                    } else { insert(item.1) }
                                } label: {
                                    Group {
                                        if let name = item.0 { Text(name).font(.aurea(size: 12, weight: .semibold)) }
                                        else { Text(item.1).font(.aurea(size: 12, design: .monospaced)) }
                                    }.foregroundStyle(AureaColors.keyframe)
                                        .padding(.horizontal, 10).padding(.vertical, 7).background(AureaColors.chip, in: RoundedRectangle(cornerRadius: 8))
                                }.buttonStyle(AureaPressStyle())
                            }
                        }
                    }.padding(.top, 10)
                    if applied {
                        sheetButton(AureaText.t("panel_remover"), color: AureaColors.danger) {
                            apply("")
                            if !refused { source = ""; selection = NSRange(location: 0, length: 0) }
                        }
                        .padding(.top, 12).accessibilityIdentifier("expression.remove")
                    }
                    Spacer().frame(height: 10)
                }.padding(.horizontal, 16).foregroundStyle(AureaColors.text)
            }.scrollDismissesKeyboard(.interactively)
        }
        .background(AureaColors.surface.ignoresSafeArea())
        .accessibilityElement(children: .contain)
        .accessibilityIdentifier("expression.sheet")
        .accessibilityAction(.escape, onDismiss)
        .onAppear {
            reread(); source = info["source"] as? String ?? ""; selection = NSRange(location: (source as NSString).length, length: 0); loaded = true
        }
        .onChange(of: model.status.playhead) { _ in reread() }
        .onChange(of: model.status.modelRevision) { _ in reread() }
        .task(id: source) {
            guard loaded else { return }
            do { try await Task.sleep(nanoseconds: 250_000_000) } catch { return }
            guard !Task.isCancelled else { return }
            syntax = source.trimmingCharacters(in: .whitespacesAndNewlines).isEmpty ? ExpressionDiagnostic() : ExpressionDiagnostic(model.engine.checkExpressionSyntax(source))
        }
    }
    private var codeEditor: some View {
        let lineCount = source.filter { $0 == "\n" }.count + 1
        let height = min(220, max(120, CGFloat(lineCount) * 20 + 20))
        return HStack(spacing: 0) {
            Canvas { context, size in
                for line in 1...lineCount {
                    let y = CGFloat(line - 1) * 20 + 10 - codeScroll
                    guard y >= -20 && y <= size.height else { continue }
                    let error = shownError?.line == line
                    context.draw(Text(String(line)).font(.aurea(size: 14, weight: error ? .bold : .regular, design: .monospaced)).foregroundColor(error ? AureaColors.danger : AureaColors.muted.opacity(0.6)), at: CGPoint(x: 28, y: y), anchor: .topTrailing)
                }
            }.frame(width: 34)
            ExpressionTextInput(text: $source, selection: $selection, scroll: $codeScroll).padding(.trailing, 10)
        }.frame(height: height).background(Color(hex: 0x0B1016), in: RoundedRectangle(cornerRadius: 10)).clipped()
        .keepLtr()   // código: números de linha à esquerda do texto, em qualquer idioma
    }
    private func sheetButton(_ label: String, color: Color, enabled: Bool = true, action: @escaping () -> Void) -> some View {
        Button(action: action) {
            Text(label).font(.aurea(size: 15, weight: .semibold)).foregroundStyle(enabled ? color : AureaColors.disabled)
                .frame(maxWidth: .infinity).frame(height: 44).background(AureaColors.chip, in: RoundedRectangle(cornerRadius: 12))
        }.buttonStyle(AureaPressStyle()).disabled(!enabled)
    }
    private func reread() {
        guard let first = request.tracks.first else { info = [:]; values = []; return }
        info = model.engine.expression(request.layer, property: first.property, effect: first.effect, param: first.param)
        values = request.tracks.map { track in
            let value = model.engine.expression(request.layer, property: track.property, effect: track.effect, param: track.param)
            return ((value["value"] as? NSNumber)?.floatValue ?? 0) * request.scale
        }
    }
    private func apply(_ text: String) {
        let result = model.engine.setExpressions(request.layer, tracks: request.packedTracks, source: text)
        refused = (result["accepted"] as? NSNumber)?.boolValue != true
        if !refused { syntax = ExpressionDiagnostic(result) }
        model.refreshModel(force: true); reread()
    }
    private func insert(_ snippet: String) {
        let text = source as NSString
        let start = min(selection.location, text.length), count = min(selection.length, text.length - min(selection.location, text.length))
        source = text.replacingCharacters(in: NSRange(location: start, length: count), with: snippet)
        selection = NSRange(location: start + (snippet as NSString).length, length: 0)
    }
}

@MainActor
private struct ExpressionTextInput: UIViewRepresentable {
    @Binding var text: String
    @Binding var selection: NSRange
    @Binding var scroll: CGFloat
    func makeCoordinator() -> Coordinator { Coordinator(self) }
    func makeUIView(context: Context) -> UITextView {
        let view = UITextView(); view.delegate = context.coordinator
        view.backgroundColor = .clear; view.textColor = UIColor(AureaColors.text); view.tintColor = UIColor(AureaColors.accent)
        view.font = UIFont.monospacedSystemFont(ofSize: 14, weight: .regular)
        view.textContainerInset = UIEdgeInsets(top: 10, left: 0, bottom: 10, right: 0); view.textContainer.lineFragmentPadding = 0
        view.autocorrectionType = .no; view.autocapitalizationType = .none; view.spellCheckingType = .no; view.keyboardType = .asciiCapable
        view.smartQuotesType = .no; view.smartDashesType = .no; view.isScrollEnabled = true
        let paragraph = NSMutableParagraphStyle(); paragraph.minimumLineHeight = 20; paragraph.maximumLineHeight = 20
        // Expressão é código: sempre LTR, alinhada à esquerda, mesmo com o app em árabe.
        paragraph.baseWritingDirection = .leftToRight; paragraph.alignment = .left
        view.semanticContentAttribute = .forceLeftToRight; view.textAlignment = .left
        view.typingAttributes = [.font: UIFont.monospacedSystemFont(ofSize: 14, weight: .regular), .foregroundColor: UIColor(AureaColors.text), .paragraphStyle: paragraph]
        return view
    }
    func updateUIView(_ view: UITextView, context: Context) {
        context.coordinator.parent = self
        if view.text != text {
            let paragraph = NSMutableParagraphStyle(); paragraph.minimumLineHeight = 20; paragraph.maximumLineHeight = 20
            view.attributedText = NSAttributedString(string: text, attributes: [.font: UIFont.monospacedSystemFont(ofSize: 14, weight: .regular), .foregroundColor: UIColor(AureaColors.text), .paragraphStyle: paragraph])
        }
        let length = (text as NSString).length
        let range = NSRange(location: min(selection.location, length), length: min(selection.length, length - min(selection.location, length)))
        if view.selectedRange != range { view.selectedRange = range }
    }
    final class Coordinator: NSObject, UITextViewDelegate {
        var parent: ExpressionTextInput
        init(_ parent: ExpressionTextInput) { self.parent = parent }
        func textViewDidChange(_ textView: UITextView) { parent.text = textView.text; parent.selection = textView.selectedRange }
        func textViewDidChangeSelection(_ textView: UITextView) { if parent.selection != textView.selectedRange { parent.selection = textView.selectedRange } }
        func scrollViewDidScroll(_ scrollView: UIScrollView) { parent.scroll = scrollView.contentOffset.y }
    }
}

// Value/speed graph uses the core track evaluator, not the easing thumbnail.
// Par do GraphCurve.kt: o gráfico de valor/velocidade desenha a MESMA conta do
// motor (`Track::sample_keys` + `apply_easing`), não os 160 valores de
// `trackCurve` — numa trilha longa eles pulavam frames (o "manter" virava
// rampa) e a velocidade saía de diferenças entre frames, longe das alças.
// Nos frames inteiros (os únicos que o motor pede) o traço passa pelo valor
// renderizado; os frames da janela entram como vértices.
struct CurveKey { let time: Int32; let value: Float; let ease: CurveEase }

func graphCurveKeys(_ track: [KeyframeItem], ease: (KeyframeItem) -> CurveEase) -> [CurveKey] {
    track.sorted { $0.time < $1.time }.map { CurveKey(time: $0.time, value: $0.value, ease: ease($0)) }
}

private func curveBefore(_ keys: [CurveKey], _ frame: Double) -> Int {
    var lo = 0, hi = keys.count - 1, best = -1
    while lo <= hi {
        let mid = (lo + hi) / 2
        if Double(keys[mid].time) <= frame { best = mid; lo = mid + 1 } else { hi = mid - 1 }
    }
    return best
}

private func curveSegmentValue(_ a: CurveKey, _ b: CurveKey, _ frame: Double) -> Float {
    if a.ease.interpolation == 0 { return a.value }
    let span = Int64(b.time) - Int64(a.time)
    if span <= 0 { return b.value }
    let t01 = Float((frame - Double(a.time)) / Double(span))
    return a.value + (b.value - a.value) * a.ease.transform(t01)
}

private func curveSegmentVelocity(_ a: CurveKey, _ b: CurveKey, _ frame: Double, fps: Float) -> Float {
    let span = Double(Int64(b.time) - Int64(a.time))
    if span <= 0 || a.ease.interpolation == 0 || a.ease.interpolation == 9 { return 0 }
    let t = Float(min(1, max(0, (frame - Double(a.time)) / span)))
    let h: Float = 1e-3
    let lo = max(0, t - h), hi = min(1, t + h)
    let slope = (a.ease.transform(hi) - a.ease.transform(lo)) / (hi - lo)
    return Float(Double((b.value - a.value) * slope * fps) / span)
}

/// `Track::sample_keys` num instante qualquer (nos inteiros, o valor do motor).
func sampleCurve(_ keys: [CurveKey], _ frame: Double) -> Float {
    guard let first = keys.first else { return 0 }
    if keys.count == 1 { return first.value }
    let i = curveBefore(keys, frame)
    if i < 0 { return first.value }
    if i >= keys.count - 1 { return keys[keys.count - 1].value }
    return curveSegmentValue(keys[i], keys[i + 1], frame)
}

/// Velocidade (unidades/s): a derivada da mesma conta; fora da animação, zero.
func sampleCurveVelocity(_ keys: [CurveKey], _ frame: Double, fps: Float) -> Float {
    guard keys.count >= 2 else { return 0 }
    let i = curveBefore(keys, frame)
    if i < 0 || i >= keys.count - 1 { return 0 }
    return curveSegmentVelocity(keys[i], keys[i + 1], frame, fps: fps)
}

/// O traço em from...to (frames): subdividido pela tela e SEMPRE com os frames
/// inteiros como vértices; manter/degraus viram degraus retos (dois vértices no
/// mesmo x). Par exato do `graphCurve` do Android.
func graphCurve(_ keys: [CurveKey], from: Double, to: Double, pointsPerFrame: Double, speed: Bool, fps: Float) -> [CGPoint] {
    guard !keys.isEmpty, from.isFinite, to.isFinite, to > from else { return [] }
    var out: [CGPoint] = []
    func add(_ frame: Double, _ value: Float) { if value.isFinite { out.append(CGPoint(x: frame, y: Double(value))) } }
    let density: Double = pointsPerFrame.isFinite && pointsPerFrame > 0 ? pointsPerFrame : 1
    // A borda da janela: a velocidade DALI (com zoom ela cai no meio de um
    // trecho; o zero riscava uma vertical nas laterais). Par do GraphCurve.kt.
    add(from, speed ? sampleCurveVelocity(keys, from, fps: fps) : sampleCurve(keys, from))
    for i in 0..<(keys.count - 1) {
        let a = keys[i], b = keys[i + 1]
        let t0 = Double(a.time), t1 = Double(b.time)
        if t1 <= from || t0 >= to || t1 <= t0 { continue }
        let lo = max(t0, from), hi = min(t1, to)
        if speed && i == 0 && t0 > from { add(t0, 0) }
        switch a.ease.interpolation {
        case 0:
            add(lo, speed ? 0 : a.value); add(hi, speed ? 0 : a.value)
        case 9:
            for k in 0..<4 {
                let s = t0 + (t1 - t0) * Double(k) / 4, e = t0 + (t1 - t0) * Double(k + 1) / 4
                if e <= lo || s >= hi { continue }
                let v: Float = speed ? 0 : a.value + (b.value - a.value) * Float(k) / 4
                add(max(s, lo), v); add(min(e, hi), v)
            }
        default:
            let n = min(2048, max(8, Int(ceil((hi - lo) * density))))
            var frames: [Double] = (0...n).map { lo + (hi - lo) * Double($0) / Double(n) }
            let first = Int64(ceil(lo)), last = Int64(floor(hi))
            if last >= first && last - first <= 4096 { frames += (first...last).map { Double($0) } }
            frames.sort()
            var previous = Double.nan
            for f in frames where f != previous {
                previous = f
                add(f, speed ? curveSegmentVelocity(a, b, f, fps: fps) : curveSegmentValue(a, b, f))
            }
        }
        if !speed && t1 <= to { add(t1, b.value) }
        if speed && i + 1 == keys.count - 1 && t1 < to { add(t1, 0) }
    }
    add(to, speed ? sampleCurveVelocity(keys, to, fps: fps) : sampleCurve(keys, to))
    return out
}

/// Velocidade ESPACIAL (o módulo do vetor de velocidade de X/Y/Z, como o
/// gráfico de velocidade da Posição no AE). Par do `spatialSpeedCurve` do Android.
func spatialSpeedCurve(_ axes: [[CurveKey]], from: Double, to: Double, pointsPerFrame: Double, fps: Float) -> [CGPoint] {
    guard !axes.isEmpty, from.isFinite, to.isFinite, to > from else { return [] }
    let density: Double = pointsPerFrame.isFinite && pointsPerFrame > 0 ? pointsPerFrame : 1
    let n = min(4096, max(16, Int(ceil((to - from) * density))))
    var frames: [Double] = (0...n).map { from + (to - from) * Double($0) / Double(n) }
    for axis in axes { for k in axis { let t = Double(k.time); if t > from && t < to { frames += [t - 1e-3, t] } } }
    frames.sort()
    var out: [CGPoint] = []
    var previous = Double.nan
    for f in frames where f != previous {
        previous = f
        var sq = 0.0
        for axis in axes { let v = Double(sampleCurveVelocity(axis, f, fps: fps)); sq += v * v }
        let speed = sq.squareRoot()
        if speed.isFinite { out.append(CGPoint(x: f, y: speed)) }
    }
    return out
}

/// Trilhas IRMÃS (par do `sameGroup` do Android): X/Y/Z de uma propriedade,
/// componentes de um parâmetro de efeito, largura/altura da forma.
func graphSameGroup(_ a: KeyframeItem, _ b: KeyframeItem) -> Bool {
    if a.property == 31 || b.property == 31 {
        return a.property == b.property && a.effectIndex == b.effectIndex && a.paramIndex / 4 == b.paramIndex / 4
    }
    if a.property == 35 && b.property == 35 {
        return a.paramIndex == b.paramIndex || ((5...6).contains(a.paramIndex) && (5...6).contains(b.paramIndex))
    }
    if a.property > 31 || b.property > 31 {
        return a.property == b.property && a.effectIndex == b.effectIndex && a.paramIndex == b.paramIndex
    }
    func group(_ p: UInt32) -> UInt32 { p < 12 ? p / 3 : (p == 13 || p == 14 ? 4 : 100 + p) }
    return group(a.property) == group(b.property)
}

/// Trilhas animadas (2+ marcas) da camada, em ordem estável.
func graphAnimatedTracks(_ keys: [KeyframeItem]) -> [[KeyframeItem]] {
    var tracks: [[KeyframeItem]] = []
    for key in keys {
        if let i = tracks.firstIndex(where: { curveSameTrack($0[0], key) }) { tracks[i].append(key) } else { tracks.append([key]) }
    }
    func order(_ k: KeyframeItem) -> (UInt32, UInt32, UInt32) { (k.property, k.property < 31 ? 0 : k.effectIndex, k.paramIndex) }
    return tracks.map { track in track.sorted { $0.time < $1.time } }
        .filter { $0.count >= 2 }
        .sorted { order($0[0]) < order($1[0]) }
}

/// O que o gráfico mostra numa camada: a mesma trilha de `like` se ela anima
/// ali, senão uma irmã, senão a primeira animada ([] = nada para mostrar).
func graphTrackFor(_ keys: [KeyframeItem], like: KeyframeItem?) -> [KeyframeItem] {
    let tracks = graphAnimatedTracks(keys)
    if let like {
        if let same = tracks.first(where: { curveSameTrack($0[0], like) }) { return same }
        let sibling = preferredCurveTrack(tracks.filter { graphSameGroup($0[0], like) })
        if sibling.count >= 2 { return sibling }
    }
    return preferredCurveTrack(tracks)
}

/// O grupo inteiro de `track` na camada (a escolhida sempre entra).
func graphGroup(_ keys: [KeyframeItem], _ track: [KeyframeItem]) -> [[KeyframeItem]] {
    guard let head = track.first else { return [] }
    let group = graphAnimatedTracks(keys).filter { graphSameGroup($0[0], head) }
    return group.contains(where: { curveSameTrack($0[0], head) }) ? group : [track] + group
}

/// O trecho sob o cabeçote (a última marca abre o trecho que chega nela); −1 = nenhum.
func graphSegmentIndexAt(_ track: [KeyframeItem], _ local: Int32) -> Int {
    guard track.count >= 2 else { return -1 }
    return min(track.count - 2, max(0, track.lastIndex(where: { $0.time <= local }) ?? 0))
}

/// O trecho que o painel mostra para a marca escolhida em `time`.
func graphSegmentIndexOf(_ track: [KeyframeItem], _ time: Int32) -> Int {
    guard track.count >= 2 else { return -1 }
    let i = track.firstIndex(where: { $0.time == time }) ?? max(0, track.lastIndex(where: { $0.time <= time }) ?? 0)
    return min(i, track.count - 2)
}

private struct TrackGraphViewport: Equatable {
    var from: Double, to: Double, low: Double, high: Double
    var duration: Double { max(1, to - from) }
    var range: Double { max(0.0001, high - low) }
    func transformed(zoom: Double, dx: Double = 0, dy: Double = 0) -> TrackGraphViewport {
        let duration = min(1e9, max(1, self.duration / min(4, max(0.25, zoom))))
        let range = min(1e12, max(0.0001, self.range / min(4, max(0.25, zoom))))
        let from = min(1e9 - duration, max(-1e9, self.from + (self.duration - duration) * 0.5 - dx * self.duration))
        let low = self.low + (self.range - range) * 0.5 + dy * self.range
        return TrackGraphViewport(from: from, to: from + duration, low: low, high: low + range)
    }
}

@MainActor
private struct NativeTrackGraph: View {
    @EnvironmentObject private var model: AureaModel
    let layer: Int64
    let keys: [KeyframeItem]
    let speed: Bool
    @State private var viewport = TrackGraphViewport(from: 0, to: 100, low: 0, high: 1)
    /// Um traço por trilha do grupo; a escolhida (editável) é a última.
    @State private var samples: [[CGPoint]] = []
    @State private var width: CGFloat = 0
    @State private var drag: GraphDrag?
    @State private var multi = false
    @State private var picked = Set<Int32>()
    @GestureState private var touching = false
    /// Pinça em curso: a janela do começo dela e o arrasto do dedo naquele instante
    /// (o arrasto que segue move a janela junto: zoom e pan de dois dedos).
    @State private var pinchBase: TrackGraphViewport?
    @State private var pinchTranslation: CGSize = .zero
    @State private var lastTranslation: CGSize = .zero
    /// Alça de velocidade (SpeedGraphHandles.kt). Com a força ×power a
    /// inclinação nas pontas vira inclinação^power; o arrasto desfaz a potência.
    private struct SpeedHandle {
        let key: KeyframeItem
        let end: KeyframeItem
        let incoming: Bool
        /// As alças GRAVADAS (sem prender): o arrasto só escreve o par desta alça.
        let handles: [Float]
        let base: Double
        let power: Int
        let fraction: Double
        let velocity: Double
        var frame: Double { Double(key.time) + (Double(end.time) - Double(key.time)) * fraction }
    }
    /// Posição com outro eixo marcado nos MESMOS instantes: velocidade espacial.
    private var spatialAxes: [[KeyframeItem]] {
        guard speed, let first = keys.first, first.property < 3 else { return [] }
        return group.filter { !curveSameTrack($0[0], first) && $0[0].property < 3 && $0[0].effectIndex == first.effectIndex }
            .filter { axis in keys.allSatisfy { k in axis.contains { $0.time == k.time } } }
    }
    private var speedHandles: [SpeedHandle] {
        guard speed, keys.count >= 2 else { return [] }
        var result: [SpeedHandle] = []
        let fps: Double = max(1, Double(model.status.compFps))
        let axes = spatialAxes
        for index in 0..<(keys.count - 1) {
            let a: KeyframeItem = keys[index]
            let b: KeyframeItem = keys[index + 1]
            let duration: Double = Double(b.time) - Double(a.time)
            var difference: Double = Double(b.value) - Double(a.value)
            if !axes.isEmpty {
                // |Δp|: o módulo do deslocamento nos eixos do grupo.
                var sq = difference * difference
                for axis in axes {
                    guard let va = axis.first(where: { $0.time == a.time }), let vb = axis.first(where: { $0.time == b.time }) else { continue }
                    let d = Double(vb.value) - Double(va.value); sq += d * d
                }
                difference = sq.squareRoot()
            }
            let base: Double = difference * fps / duration
            let raw = model.engine.trackEasing(layer, property: a.property, effect: a.effectIndex, param: a.paramIndex, time: a.time).map(\.floatValue)
            guard raw.count >= 4, base.isFinite, abs(base) > 0.000001 else { continue }
            let ease = CurveEase(interpolation: a.interpolation, x1: raw[0], y1: raw[1], x2: raw[2], y2: raw[3], power: raw.count >= 5 ? Int(raw[4]) : 1)
            guard ease.hasHandles else { continue }
            var h: [Float] = ease.handles
            if a.interpolation == 1 { h = [0.33333334,0.33333334,0.6666667,0.6666667] }
            // As curvas nomeadas ignoram a força no motor (`keyframe_ease`).
            let power = ease.isBezier ? min(3, max(1, ease.power)) : 1
            for incoming in [false, true] {
                let location = model.engine.speedGraphTangent(h.map { NSNumber(value: $0) }, incoming: incoming,
                    power: UInt32(power), base: Float(base), fraction: 0, velocity: 0, editing: false)
                guard location.count == 2 else { continue }
                result.append(SpeedHandle(key: a, end: b, incoming: incoming, handles: h, base: base,
                    power: power, fraction: location[0].doubleValue, velocity: location[1].doubleValue))
            }
        }
        return result
    }
    private struct GraphDrag {
        let initial: TrackGraphViewport
        let key: KeyframeItem?
        var currentTime: Int32 = 0
        var previous: Int32?
        var next: Int32?
        var began = false
        var group: [KeyframeItem] = []
        var originalPeers: [KeyframeItem] = []
        var groupDelta: Int32 = 0
        var handle: SpeedHandle?
        /// Tocou num losango de trilha irmã: o toque só troca a trilha editável.
        var picked = false
    }
    private var start: Int32 { Int32(floor(viewport.from)) }
    private var end: Int32 { max(start + 1, Int32(ceil(viewport.to))) }
    private var signature: String {
        guard let first = keys.first else { return "" }
        return "\(layer):\(first.property):\(first.effectIndex):\(first.paramIndex):\(speed)"
    }
    /// Bugs 0.3.4 (bug 10): o GRUPO (X/Y/Z, componentes) sem a ordem. Trocar a
    /// trilha editável dentro dele (tocar num ponto do X com o Y escolhido) não
    /// reinicia o arrasto, a janela nem a seleção (par do `groupKey` do TrackGraph.kt).
    private var groupSignature: String {
        "\(layer):\(speed):" + group.map { "\($0[0].property):\($0[0].effectIndex):\($0[0].paramIndex)" }.sorted().joined(separator: ",")
    }
    /// O grupo inteiro (X/Y/Z, componentes) com a trilha escolhida por último.
    private var group: [[KeyframeItem]] {
        guard let first = keys.first else { return [] }
        let all = graphGroup(model.keysForLayer(layer) ?? [], keys)
        return all.filter { !curveSameTrack($0[0], first) } + all.filter { curveSameTrack($0[0], first) }
    }
    private func ease(_ key: KeyframeItem) -> CurveEase {
        let h = model.engine.trackEasing(layer, property: key.property, effect: key.effectIndex, param: key.paramIndex, time: key.time).map(\.floatValue)
        return CurveEase(interpolation: key.interpolation, x1: h.count >= 4 ? h[0] : 0.33, y1: h.count >= 4 ? h[1] : 0,
            x2: h.count >= 4 ? h[2] : 0.67, y2: h.count >= 4 ? h[3] : 1, power: h.count >= 5 ? Int(h[4]) : 1)
    }
    /// A mesma conta do motor (`graphCurve`), não uma amostra de frames.
    private func read(from: Double, to: Double, perFrame: Double? = nil) -> [[CGPoint]] {
        guard to > from else { return [] }
        let fps = Float(max(1, Double(model.status.compFps)))
        let density = perFrame ?? (width > 0 ? Double(width) / max(1, to - from) / 2 : 1)
        let curves = group.map { graphCurveKeys($0, ease: ease) }
        let perAxis = curves.map { graphCurve($0, from: from, to: to, pointsPerFrame: density, speed: speed, fps: fps) }
        // Espacial: os eixos apagados embaixo e o módulo como curva ativa (a última).
        if !spatialAxes.isEmpty { return perAxis + [spatialSpeedCurve(curves, from: from, to: to, pointsPerFrame: density, fps: fps)] }
        return perAxis
    }
    private func reload() { samples = read(from: viewport.from, to: viewport.to) }
    private func fit() {
        let tracks = group
        guard let low = tracks.compactMap({ $0.first?.time }).min(), let high = tracks.compactMap({ $0.last?.time }).max() else { return }
        let to = max(low + 1, high)
        let full = read(from: Double(low), to: Double(to), perFrame: 2).flatMap { $0 }
        let values = full.map { Double($0.y) } + (speed ? speedHandles.map(\.velocity) + [0] : tracks.flatMap { $0 }.map { Double($0.value) })
        let bottom = values.min() ?? 0, top = values.max() ?? 1
        // Margem relativa à faixa (o piso de 0,1 achatava faixas pequenas).
        let span = top - bottom
        let margin = span > 1e-6 ? span * 0.12 : max(abs(top) * 0.1, 0.05)
        let timeMargin = max(1, (Double(to) - Double(low)) * 0.06)
        viewport = TrackGraphViewport(from: Double(low) - timeMargin, to: Double(to) + timeMargin, low: bottom - margin, high: top + margin)
        reload()
    }
    /// Cor de uma trilha irmã: X vermelho, Y verde, Z azul.
    private func axisColor(_ key: KeyframeItem) -> Color {
        let axis = key.property == 31 ? Int(key.paramIndex % 4) : (key.property < 12 ? Int(key.property % 3) : 3)
        return [Color(red: 1, green: 0.42, blue: 0.42), Color(red: 0.42, green: 0.84, blue: 0.48), Color(red: 0.36, green: 0.61, blue: 1), AureaColors.muted][axis]
    }
    private func point(_ frame: Double, _ value: Double, _ size: CGSize, _ view: TrackGraphViewport) -> CGPoint {
        CGPoint(x: (frame - view.from) / view.duration * Double(size.width),
            y: Double(size.height) - (value - view.low) / view.range * Double(size.height))
    }
    var body: some View {
        VStack(spacing: 0) {
            HStack(spacing: 6) {
                if !speed {
                    Button(multi ? AureaText.t("i18n_done_n", picked.count) : AureaText.t("panel_selecionar")) { multi.toggle(); if !multi { picked.removeAll() } }
                        .font(.aurea(size: 11)).frame(minHeight: 44).accessibilityIdentifier("curve.multi")
                }
                Text(String(format: "%.3g%@", viewport.high, speed ? " /s" : ""))
                    .font(.aurea(size: 10)).foregroundStyle(AureaColors.muted)
                Spacer(minLength: 0)
                Button("−") { viewport = viewport.transformed(zoom: 1 / 1.5) }.frame(width: 44, height: 44)
                Button("+") { viewport = viewport.transformed(zoom: 1.5) }.frame(width: 44, height: 44)
                Button(AureaText.t("panel_ajustar")) { fit() }.font(.aurea(size: 11))
                    .frame(minWidth: 44, minHeight: 44).contentShape(Rectangle()).accessibilityIdentifier("curve.fit")
            }.foregroundStyle(AureaColors.accent)
            if multi && !speed {
                ScrollView(.horizontal, showsIndicators: false) { HStack(spacing: 16) {
                    Button(AureaText.t("common_all")) { picked = Set(keys.map(\.time)) }
                    Spacer(minLength: 0)
                    Button(AureaText.t("common_copy")) { _ = model.engine.keyframeSelection(layer, references: references(keys.filter { picked.contains($0.time) }), action: 0, delta: 0) }.disabled(picked.isEmpty)
                    Button(AureaText.t("common_duplicate")) {
                        guard let row = model.layers.first(where: { $0.id == layer }), let last = keys.last else { return }
                        let target = Int64(last.time) + 1 + Int64(row.startFrame) - Int64(row.offsetFrames)
                        guard target >= Int64(Int32.min), target <= Int64(Int32.max) else { return }
                        if model.engine.keyframeSelection(layer, references: references(keys.filter { picked.contains($0.time) }), action: 0, delta: 0) > 0 {
                            model.engine.pasteKeyframes([NSNumber(value: layer)], atFrame: Int32(target)); model.refreshModel(force: true)
                        }
                    }.disabled(picked.isEmpty)
                    Spacer(minLength: 0)
                    Button(AureaText.t("common_paste")) { model.engine.pasteKeyframes([NSNumber(value: layer)], atFrame: Int32(clamping: model.status.playhead)); model.refreshModel(force: true) }
                    Spacer(minLength: 0)
                    Button(AureaText.t("common_delete")) {
                        if model.engine.keyframeSelection(layer, references: references(keys.filter { picked.contains($0.time) }), action: 2, delta: 0) > 0 {
                            picked.removeAll(); model.refreshModel(force: true)
                        }
                    }.disabled(picked.isEmpty)
                }.font(.aurea(size: 11)).frame(minHeight: 44).foregroundStyle(AureaColors.accent) }
            }
            GeometryReader { geometry in
                Canvas { context, size in
                    let view = viewport
                    func plot(_ frame: Double, _ value: Double) -> CGPoint {
                        CGPoint(x: (frame - view.from) / view.duration * Double(size.width),
                            y: Double(size.height) - (value - view.low) / view.range * Double(size.height))
                    }
                    func line(_ a: CGPoint, _ b: CGPoint, color: Color, width: CGFloat = 1) {
                        var path = Path(); path.move(to: a); path.addLine(to: b)
                        context.stroke(path, with: .color(color), lineWidth: width)
                    }
                    for index in 1...3 {
                        let x = size.width * CGFloat(index) / 4, y = size.height * CGFloat(index) / 4
                        line(CGPoint(x: x, y: 0), CGPoint(x: x, y: size.height), color: .white.opacity(0.1))
                        line(CGPoint(x: 0, y: y), CGPoint(x: size.width, y: y), color: .white.opacity(0.1))
                    }
                    let zero = plot(viewport.from, 0).y
                    if zero >= 0 && zero <= size.height { line(CGPoint(x: 0, y: zero), CGPoint(x: size.width, y: zero), color: .white.opacity(0.3)) }
                    let tracks = group
                    for (curveIndex, curve) in samples.enumerated() {
                        let active = curveIndex == samples.count - 1
                        var path = Path()
                        for (index, sample) in curve.enumerated() {
                            let p = plot(Double(sample.x), Double(sample.y))
                            if index == 0 { path.move(to: p) } else { path.addLine(to: p) }
                        }
                        let tint = active || !tracks.indices.contains(curveIndex) ? AureaColors.accent : axisColor(tracks[curveIndex][0]).opacity(0.55)
                        context.stroke(path, with: .color(tint), lineWidth: active ? 2 : 1.5)
                        if !active && !speed && tracks.indices.contains(curveIndex) {
                            for key in tracks[curveIndex] {
                                let p = plot(Double(key.time), Double(key.value))
                                context.fill(Path(ellipseIn: CGRect(x: p.x - 4, y: p.y - 4, width: 8, height: 8)), with: .color(tint))
                            }
                        }
                    }
                    for handle in speedHandles {
                        let p = plot(handle.frame, handle.velocity)
                        line(plot(Double(handle.incoming ? handle.end.time : handle.key.time), handle.velocity), p, color: AureaColors.muted)
                        let dot = Path(ellipseIn: CGRect(x:p.x-9,y:p.y-9,width:18,height:18))
                        context.stroke(dot, with:.color(AureaColors.accent),lineWidth:2.5)
                    }
                    if !speed {
                        for key in keys {
                            let p = plot(Double(key.time), Double(key.value))
                            let dot = Path(ellipseIn: CGRect(x: p.x - 8, y: p.y - 8, width: 16, height: 16))
                            context.fill(dot, with: .color((multi ? picked.contains(key.time) : key.time == model.curveSelectedTime) ? .white : AureaColors.accent))
                        }
                    }
                    let x = plot(Double(model.localPlayhead), 0).x
                    if x >= 0 && x <= size.width { line(CGPoint(x: x, y: 0), CGPoint(x: x, y: size.height), color: AureaColors.danger) }
                }.clipped().contentShape(Rectangle()).accessibilityIdentifier("curve.trackGraph")
                .gesture(DragGesture(minimumDistance: 0)
                    .updating($touching) { _, active, _ in active = true }
                    .onChanged { move($0, size: geometry.size) }
                    .onEnded { _ in finish(toggle: true) })
                // Pinça: zoom no tempo e no valor; o dedo que anda leva a janela junto.
                .simultaneousGesture(MagnificationGesture()
                    .onChanged { scale in pinch(Double(scale), size: geometry.size) }
                    .onEnded { _ in pinchBase = nil })
                .onAppear { width = geometry.size.width }
                .onChange(of: geometry.size.width) { value in width = value; reload() }
            }
            // O gráfico das trilhas e a legenda de baixo (valor mínimo · faixa de
            // quadros) ficam LTR: o eixo X é o tempo.
            .keepLtr()
            HStack {
                Text(String(format: "%.3g%@", viewport.low, speed ? " /s" : ""))
                Spacer()
                Text("\(start)–\(end) f")
            }.font(.aurea(size: 10)).foregroundStyle(AureaColors.muted).keepLtr()
        }
        .onAppear { fit() }
        .onChange(of: groupSignature) { _ in finish(); multi = false; picked.removeAll(); fit() }
        // Outra trilha do MESMO grupo: só redesenha (a escolhida passa a ser a de cima).
        .onChange(of: signature) { _ in reload() }
        .onChange(of: viewport) { _ in reload() }
        // O cabeçote saiu da janela (scrub, play, outro trecho): a janela vai atrás dele.
        .onChange(of: model.localPlayhead) { frame in
            let f = Double(frame)
            if drag == nil && (f < viewport.from || f > viewport.to) {
                let half = viewport.duration / 2
                viewport = TrackGraphViewport(from: f - half, to: f + half, low: viewport.low, high: viewport.high)
            }
        }
        // Otimização geral: relê pela `curveRevision` (no gesto, só com conteúdo ou keyframe novo).
        .onChange(of: model.curveRevision) { _ in reload(); picked.formIntersection(Set(keys.map(\.time))) }
        .onChange(of: touching) { active in if !active && drag?.began == true { finish() } }
        .onDisappear { finish() }
    }
    private func pinch(_ scale: Double, size: CGSize) {
        guard size.width > 0, size.height > 0, scale.isFinite, scale > 0 else { return }
        if pinchBase == nil {
            // O segundo dedo transforma o gesto em zoom: a edição da marca (se
            // começou) fecha aqui e o resto do arrasto não agarra nada.
            if drag?.began == true { finish() }
            pinchBase = drag?.initial ?? viewport
            pinchTranslation = lastTranslation
            drag = GraphDrag(initial: viewport, key: nil, picked: true)
        }
        guard let base = pinchBase else { return }
        viewport = base.transformed(zoom: scale,
            dx: Double((lastTranslation.width - pinchTranslation.width) / size.width),
            dy: Double((lastTranslation.height - pinchTranslation.height) / size.height))
    }
    private func move(_ value: DragGesture.Value, size: CGSize) {
        guard size.width > 0, size.height > 0 else { return }
        lastTranslation = value.translation
        if let base = pinchBase {
            viewport = base.transformed(zoom: max(0.25, min(4, base.duration / viewport.duration)),
                dx: Double((lastTranslation.width - pinchTranslation.width) / size.width),
                dy: Double((lastTranslation.height - pinchTranslation.height) / size.height))
            return
        }
        if drag == nil {
            var nearest: KeyframeItem?
            var distance = CGFloat(28 * 28) // 56 pt de alvo: o dedo acerta a marca sem mirar
            if !speed {
                for key in keys {
                    let p = point(Double(key.time), Double(key.value), size, viewport)
                    let dx = p.x - value.startLocation.x, dy = p.y - value.startLocation.y
                    let d = dx * dx + dy * dy
                    if d <= distance { nearest = key; distance = d }
                }
            }
            // Losango de uma trilha IRMÃ: tocar troca a trilha editável. Bug 10
            // (0.3.4): e o mesmo dedo já arrasta o ponto tocado (antes era preciso
            // soltar e tocar de novo). Na seleção múltipla, só troca (como antes).
            if nearest == nil && !speed, let first = keys.first {
                var sibling: KeyframeItem?
                var best = CGFloat(28 * 28)
                for key in group.flatMap({ $0 }) where !curveSameTrack(key, first) {
                    let p = point(Double(key.time), Double(key.value), size, viewport)
                    let dx = p.x - value.startLocation.x, dy = p.y - value.startLocation.y
                    if dx * dx + dy * dy <= best { sibling = key; best = dx * dx + dy * dy }
                }
                if let sibling {
                    model.curveProperty = sibling.property; model.curveEffect = sibling.effectIndex
                    model.curveParam = sibling.paramIndex; model.curveSelectedTime = sibling.time
                    if multi {
                        drag = GraphDrag(initial: viewport, key: nil, picked: true)
                        return
                    }
                    nearest = sibling
                }
            }
            drag = GraphDrag(initial: viewport, key: nearest, currentTime: nearest?.time ?? 0,
                previous: nearest.flatMap { selected in keys.last(where: { $0.time < selected.time })?.time },
                next: nearest.flatMap { selected in keys.first(where: { $0.time > selected.time })?.time })
            if let nearest {
                let peers = model.graphKeyGroup(layer, nearest)
                drag?.originalPeers = peers
                let tracks = (model.keysForLayer(layer) ?? []).filter { candidate in peers.contains { curveSameTrack($0, candidate) } }
                drag?.previous = tracks.filter { $0.time < nearest.time }.map(\.time).max()
                drag?.next = tracks.filter { $0.time > nearest.time }.map(\.time).min()
            }
            if speed {
                for handle in speedHandles {
                    let p = point(handle.frame,handle.velocity,size,viewport)
                    let dx = p.x-value.startLocation.x, dy = p.y-value.startLocation.y
                    let d = dx*dx+dy*dy
                    if d <= distance { drag?.handle = handle; distance = d }
                }
            }
            if multi, let nearest { drag?.group = picked.contains(nearest.time) ? keys.filter { picked.contains($0.time) } : [nearest] }
            if let nearest { model.curveSelectedTime = nearest.time }
        }
        guard var current = drag, !current.picked else { return }
        if let handle = current.handle {
            guard current.began || hypot(value.translation.width,value.translation.height) >= 4 else { return }
            let frames = Double(handle.end.time) - Double(handle.key.time)
            let fraction = handle.fraction + Double(value.translation.width / size.width) * current.initial.duration / frames
            let velocity = handle.velocity - Double(value.translation.height / size.height) * current.initial.range
            let h = model.engine.speedGraphTangent(handle.handles.map { NSNumber(value: $0) }, incoming: handle.incoming,
                power: UInt32(handle.power), base: Float(handle.base), fraction: Float(fraction), velocity: Float(velocity), editing: true)
            guard h.count == 4 else { return }
            if !current.began { model.beginGesture("editar velocidade do intervalo");current.began = true }
            // A curva é da PROPRIEDADE, como no painel de curva: força 0 (mantém)
            // e eixos ligados — o motor leva a mesma curva a X/Y/Z (também na 2D).
            let key = handle.key
            model.engine.editTrackKey(layer,property:key.property,effect:key.effectIndex,param:key.paramIndex,
                time:key.time,action:3,value:key.value,targetTime:key.time,interpolation:2,
                handles:h + [NSNumber(value: handle.power), NSNumber(value: 1)])
            drag = current; model.refreshModel(force:true)
        } else if let key = current.key {
            guard current.began || hypot(value.translation.width, value.translation.height) >= 4 else { return }
            let rawValue = Double(key.value) - Double(value.translation.height / size.height) * current.initial.range
            // 1.2.0 (F10): ímã no valor dos vizinhos e nas marcas redondas (6 pt).
            let neighborValues = (model.keysForLayer(layer) ?? []).filter { curveSameTrack($0, key) && ($0.time == current.previous || $0.time == current.next) }.map { Double($0.value) }
            let changed = snapGraphValue(rawValue, neighbors: neighborValues, gridStep: graphGridStep(current.initial.range),
                                         tolerance: 6 / Double(size.height) * current.initial.range)
            guard changed.isFinite, abs(changed) <= Double(Float.greatestFiniteMagnitude) else { return }
            if !current.began { model.beginGesture("editar keyframe no gráfico"); current.began = true }
            if multi && !current.group.isEmpty {
                let desired = Double(value.translation.width / size.width) * current.initial.duration
                guard desired.isFinite else { return }
                let delta = Int32(clamping: Int64(min(Double(Int32.max), max(Double(Int32.min), desired.rounded()))))
                let step = Int64(delta) - Int64(current.groupDelta)
                if step >= Int64(Int32.min) && step <= Int64(Int32.max) && step != 0,
                   model.engine.keyframeSelection(layer, references: references(current.group, offset: current.groupDelta), action: 1, delta: Int32(step)) > 0 {
                    current.groupDelta = delta
                    picked = Set(current.group.map { Int32(clamping: Int64($0.time) + Int64(delta)) })
                    model.refreshModel(force: true)
                }
                drag = current
                return
            }
            let low = current.previous.map { Int64($0) + 1 } ?? Int64(Int32.min)
            let high = current.next.map { Int64($0) - 1 } ?? Int64(Int32.max)
            let desired = (Double(key.time) + Double(value.translation.width / size.width) * current.initial.duration).rounded()
            guard desired.isFinite, low <= high else { return }
            let target = Int32(min(Double(high), max(Double(low), desired)))
            let live = key
            let peers = current.originalPeers.isEmpty ? [key] : current.originalPeers
            for peer in peers {
                if target != current.currentTime {
                    model.engine.editTrackKey(layer, property: peer.property, effect: peer.effectIndex, param: peer.paramIndex,
                        time: current.currentTime, action: 2, value: peer.value, targetTime: target, interpolation: peer.interpolation, handles: [])
                }
                if peer.property == key.property || (model.scaleAxesLinked && (3...5).contains(key.property)) {
                    let amount = peer.property == key.property || live.value == 0 ? Float(changed) : peer.value * (Float(changed) / live.value)
                    model.engine.editTrackKey(layer, property: peer.property, effect: peer.effectIndex, param: peer.paramIndex,
                        time: target, action: 0, value: amount, targetTime: target, interpolation: peer.interpolation, handles: [])
                }
            }
            current.currentTime = target
            drag = current
            model.curveSelectedTime = target
            model.refreshModel(force: true)
        } else {
            viewport = current.initial.transformed(zoom: 1,
                dx: Double(value.translation.width / size.width), dy: Double(value.translation.height / size.height))
        }
    }
    private func references(_ selected: [KeyframeItem], offset: Int32 = 0) -> [NSNumber] {
        selected.flatMap { key in
            [NSNumber(value: key.property), NSNumber(value: key.effectIndex), NSNumber(value: key.paramIndex), NSNumber(value: Int64(key.time) + Int64(offset))]
        }
    }
    private func finish(toggle: Bool = false) {
        if toggle && multi, let current = drag, !current.began, let key = current.key {
            if picked.contains(key.time) { picked.remove(key.time) } else { picked.insert(key.time) }
        }
        let began = drag?.began == true; drag = nil; pinchBase = nil
        if began { model.endGesture() }
    }
}
