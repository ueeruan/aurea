// =============================================================================
//  Aurea / platform / ios / app / CutModel.swift
//
//  AUREACUT · o modelo da tela (par do cut/CutModel.kt). Aqui não há regra de
//  edição: o motor (EngineCut.cpp) corta, empurra e escolhe a faixa. Esta parte
//  só organiza o que ele devolve nas fileiras que a pessoa vê.
// =============================================================================
import Foundation

/// A ordem das fileiras na tela, de cima para baixo.
enum CutLaneKind: Int { case main, overlay, text, sticker, effect, audio }

struct CutClip: Equatable {
    let id: Int64
    let kind: UInt32
    let start: Int
    let end: Int
    let track: UInt32
    let main: Bool
    let adjustment: Bool
    /// A linha do motor (nome, som, mudo, bloqueio…); nil só nos testes.
    var row: LayerItem? = nil
    var length: Int { end - start }
    func has(_ frame: Int) -> Bool { frame >= start && frame < end }
}

struct CutLane: Equatable {
    let kind: CutLaneKind
    let track: UInt32
    let clips: [CutClip]
}

/// A emenda de dois clipes da trilha principal: o quadradinho da transição.
struct CutSeam: Equatable {
    let outgoing: Int64
    let incoming: Int64
    let frame: Int
    func touches(_ id: Int64?) -> Bool { id == outgoing || id == incoming }
}

struct CutBoard: Equatable {
    let lanes: [CutLane]
    let main: CutLane?
    let rest: [CutLane]
    let seams: [CutSeam]
    let end: Int

    static let empty = CutBoard([])

    init(_ lanes: [CutLane]) {
        self.lanes = lanes
        let main = lanes.first { $0.kind == .main }
        self.main = main
        rest = lanes.filter { $0.kind != .main }
        var seams: [CutSeam] = []
        if let clips = main?.clips {
            for (a, b) in zip(clips, clips.dropFirst()) where a.end == b.start {
                seams.append(CutSeam(outgoing: a.id, incoming: b.id, frame: b.start))
            }
        }
        self.seams = seams
        var end = 0
        for lane in lanes { for clip in lane.clips { end = max(end, clip.end) } }
        self.end = end
    }

    func find(_ id: Int64?) -> CutClip? {
        guard let id else { return nil }
        for lane in lanes { if let clip = lane.clips.first(where: { $0.id == id }) { return clip } }
        return nil
    }

    func laneOf(_ id: Int64?) -> CutLane? {
        guard let id else { return nil }
        return lanes.first { lane in lane.clips.contains { $0.id == id } }
    }

    func has(_ kind: CutLaneKind) -> Bool { lanes.contains { $0.kind == kind } }

    /// O clipe da trilha principal que o cabeçote atravessa (no fim do vídeo, o último).
    func mainAt(_ frame: Int) -> CutClip? {
        guard let clips = main?.clips else { return nil }
        return clips.first { $0.has(frame) } ?? clips.last { frame >= $0.end }
    }

    /// Começo e fim de todos os clipes, menos `except`: onde o arrasto encosta.
    func edges(except: Int64) -> [Int] {
        var out: Set<Int> = [0]
        for lane in lanes { for clip in lane.clips where clip.id != except { out.insert(clip.start); out.insert(clip.end) } }
        return out.sorted()
    }
}

enum CutModel {
    static func of(_ row: LayerItem) -> CutClip {
        CutClip(id: row.id, kind: row.kind, start: Int(row.startFrame), end: Int(row.endFrame), track: row.trackId,
                main: row.magnetic, adjustment: row.adjustment, row: row)
    }

    static func kindOf(_ clip: CutClip) -> CutLaneKind {
        if clip.main { return .main }
        if clip.kind == 3 { return .audio }
        if clip.adjustment || clip.kind == 7 { return .effect }
        if clip.kind == 4 { return .text }
        if clip.kind == 1 || clip.kind == 2 || clip.kind == 12 { return .overlay }
        return .sticker
    }

    private struct LaneKey: Hashable { let kind: Int; let track: Int64 }

    /// Quem divide a mesma faixa fica na mesma fileira; a camada sem faixa tem a dela.
    static func board(_ clips: [CutClip]) -> CutBoard {
        var order: [LaneKey] = []
        var groups: [LaneKey: [CutClip]] = [:]
        for clip in clips where clip.end > clip.start {
            let kind = kindOf(clip)
            let track: Int64 = kind == .main ? 0 : (clip.track != 0 ? Int64(clip.track) : -1 - clip.id)
            let key = LaneKey(kind: kind.rawValue, track: track)
            if groups[key] == nil { order.append(key) }
            groups[key, default: []].append(clip)
        }
        struct Row { let kind: Int; let low: UInt32; let index: Int; let lane: CutLane }
        var rows: [Row] = []
        for (index, key) in order.enumerated() {
            guard let list = groups[key], let first = list.first, let kind = CutLaneKind(rawValue: key.kind) else { continue }
            let low: UInt32 = list.map(\.track).min() ?? 0
            let lane = CutLane(kind: kind, track: first.track, clips: list.sorted { $0.start < $1.start })
            rows.append(Row(kind: key.kind, low: low, index: index, lane: lane))
        }
        rows.sort { a, b in
            if a.kind != b.kind { return a.kind < b.kind }
            if a.low != b.low { return a.low < b.low }
            return a.index < b.index
        }
        return CutBoard(rows.map(\.lane))
    }

    /// Encosta em `edges` quando está a menos de `reach` quadros; -1 = não encostou.
    static func snap(_ frame: Int, _ edges: [Int], _ reach: Double) -> Int {
        guard let near = edges.min(by: { abs($0 - frame) < abs($1 - frame) }) else { return -1 }
        return Double(abs(near - frame)) <= reach ? near : -1
    }

    /// O arrasto encosta pelo começo ou pelo fim do clipe, o que estiver mais perto: (começo, borda).
    static func snapSpan(_ start: Int, _ length: Int, _ edges: [Int], _ reach: Double) -> (start: Int, edge: Int)? {
        let a = snap(start, edges, reach)
        let b = snap(start + length, edges, reach)
        let da = a < 0 ? Int.max : abs(a - start)
        let db = b < 0 ? Int.max : abs(b - start - length)
        if da == Int.max && db == Int.max { return nil }
        return da <= db ? (a, a) : (b - length, b)
    }

    /// Onde o clipe levantado cai na trilha principal: a emenda mais perto do dedo.
    static func dropSeam(_ main: CutLane, _ lifted: Int64, _ frame: Int) -> Int {
        var best = 0
        var far = Int.max
        for clip in main.clips {
            for edge in [clip.start, clip.end] where abs(edge - frame) < far { best = edge; far = abs(edge - frame) }
        }
        if let own = main.clips.first(where: { $0.id == lifted }), best == own.start || best == own.end { return own.start }
        return best
    }

    /// Minutos e segundos do transporte.
    static func clock(_ frame: Int, _ fps: Double) -> String {
        let s = max(0, Int((Double(frame) / max(fps, 1) + 1e-4).rounded(.down)))
        return String(format: "%02d:%02d", locale: Locale(identifier: "en_US_POSIX"), s / 60, s % 60)
    }

    /// A duração no canto do clipe escolhido.
    static func seconds(_ frames: Int, _ fps: Double) -> String {
        String(format: "%.1fs", locale: Locale(identifier: "en_US_POSIX"), Double(frames) / max(fps, 1))
    }

    private static let steps: [Double] = [0.1, 0.2, 0.5, 1, 2, 3, 5, 10, 15, 30, 60, 120, 300, 600]

    /// De quantos em quantos quadros a régua escreve um tempo, com pelo menos `minPx` entre eles.
    static func rulerStep(_ pxPerFrame: Double, _ fps: Double, _ minPx: Double) -> Int {
        let rate = max(fps, 1)
        let s = steps.first { $0 * rate * pxPerFrame >= minPx } ?? 600
        return max(1, Int((s * rate).rounded()))
    }

    static func rulerLabel(_ frame: Int, _ step: Int, _ fps: Double) -> String {
        let rate = Int(max(fps, 1).rounded())
        if step < rate {
            let rest = frame % rate
            if rest != 0 { return "\(rest)f" }
        }
        return clock(frame, fps)
    }
}
