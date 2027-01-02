// =============================================================================
//  Aurea / platform / ios / app / AureaModel.swift
//
//  A sessão do app: é ela que é dona da ponte (`AureaEngine`) e do estado que as
//  telas leem. É o equivalente do `EditorStore` do Android.
//
//  O QUE ESTE ARQUIVO NÃO FAZ: não edita o projeto. Toda alteração vira um
//  comando do motor (`aurea::Command`); nenhuma regra de timeline, efeito ou
//  keyframe é reimplementada aqui. Se uma regra aparecesse neste arquivo, o
//  mesmo projeto abriria diferente no Android e no iOS.
//
//  QUEM DIRIGE O PREVIEW: a thread de render do motor, com o CADisplayLink da
//  view só dando o pulso (`requestRender`). O SwiftUI NÃO desenha o preview e
//  não recebe bitmap nenhum.
//
//  RITMO DA UI: um tique de 5 Hz lê o `AureaStatus` e publica só o que mudou —
//  ler status a 60 Hz e publicar 30 propriedades redesenharia a tela inteira à
//  toa (e arrastaria o usuário para uma UI que engasga).
// =============================================================================
import Foundation
import simd
import AVFoundation
import Photos
import ImageIO
import Metal
import UIKit
#if canImport(BackgroundTasks)
import BackgroundTasks
#endif

// =============================================================================
// Tipos da UI, derivados do que a ponte devolve.
// =============================================================================
struct MotionBlurControls: Equatable {
    var enabled = false
    var angle: Float = 180
    var phase: Float = -90
    var samples: UInt32 = 16
    var adaptiveLimit: UInt32 = 128
    var previewSamples: UInt32 = 16
    /// 0.3.2: motion blur 3D rápido (vetores) em vez das amostras.
    var vectorBlur = false

    init() {}
    init(_ snapshot: [NSNumber]) {
        guard snapshot.count >= 6 else { return }
        let values = snapshot.map(\.floatValue)
        guard values.allSatisfy({ $0.isFinite }), values[1] >= 0, values[1] <= 720,
              values[2] >= -360, values[2] <= 360, values[3] >= 2, values[3] <= 64,
              values[4] >= values[3], values[4] <= 256, values[5] >= 1, values[5] <= 256,
              values[3].rounded() == values[3], values[4].rounded() == values[4],
              values[5].rounded() == values[5] else { return }
        enabled = values[0] != 0
        angle = values[1]; phase = values[2]
        samples = UInt32(values[3]); adaptiveLimit = UInt32(values[4]); previewSamples = UInt32(values[5])
        vectorBlur = values.count >= 7 && values[6] != 0
    }
}

struct PreRenderState: Equatable {
    var running = false
    var complete = false
    var framesDone: Int64 = 0
    var framesTotal: Int64 = 0
    var width: Int = 0
    var height: Int = 0
    var direction = 1
    var error = 0
    var diskBytes: Int64 = 0
    var residentBytes: Int64 = 0
    /// 1.0.2: trecho do cache [firstFrame, endFrame), qualidade (0 = gesto 540p) e trechos desatualizados.
    var firstFrame: Int64 = 0
    var endFrame: Int64 = 0
    var divisor = 0
    var dirtySegments = 0
    var fraction: Double { framesTotal > 0 ? min(1, max(0, Double(framesDone) / Double(framesTotal))) : 0 }
    init() {}
    init(_ values: [NSNumber]) {
        guard values.count >= 10 else { return }
        running = values[0].boolValue; complete = values[1].boolValue
        framesDone = max(0, values[2].int64Value); framesTotal = max(0, values[3].int64Value)
        width = max(0, values[4].intValue); height = max(0, values[5].intValue)
        direction = values[6].intValue < 0 ? -1 : 1; error = values[7].intValue
        diskBytes = max(0, values[8].int64Value); residentBytes = max(0, values[9].int64Value)
        if values.count >= 14 {
            firstFrame = values[10].int64Value; endFrame = values[11].int64Value
            divisor = min(8, max(0, values[12].intValue)); dirtySegments = max(0, values[13].intValue)
        }
    }
}

/// Pre Render & Pre Export (1.0.2): o trecho do painel (quadros da composição, [in, out); -1 = nenhum).
struct PreRenderRangeState: Equatable {
    var inFrame: Int64 = -1
    var outFrame: Int64 = -1
    var effectiveIn: Int64 = 0
    var effectiveOut: Int64 = 0
    var loop = false
    var divisor = 2
    var fps: Double = 30
    var chosen: Bool { inFrame >= 0 && outFrame > inFrame }
    init() {}
    init(_ v: [NSNumber]) {
        guard v.count >= 7 else { return }
        inFrame = v[0].int64Value; outFrame = v[1].int64Value
        effectiveIn = v[2].int64Value; effectiveOut = v[3].int64Value
        loop = v[4].boolValue
        divisor = [1, 2, 4, 8].contains(v[5].intValue) ? v[5].intValue : 2
        fps = v[6].doubleValue > 0 ? v[6].doubleValue : 30
    }
}

/// "Cabe ~Xs" de uma qualidade (motor: render/PreRenderPlan.hpp).
struct PreRenderFitState: Equatable {
    var width = 0, height = 0, divisor = 2, mode = 0
    var fps: Double = 30, fitsSeconds: Double = 0, rangeSeconds: Double = 0
    var bytesPerSecond: Int64 = 0, availableBytes: Int64 = 0, rangeBytes: Int64 = 0
    var fits = false
    init() {}
    init(_ v: [NSNumber]) {
        guard v.count >= 11 else { return }
        width = v[0].intValue; height = v[1].intValue; divisor = v[2].intValue; mode = v[3].intValue
        fps = v[4].doubleValue; fitsSeconds = v[5].doubleValue; rangeSeconds = v[6].doubleValue
        bytesPerSecond = v[7].int64Value; availableBytes = v[8].int64Value; rangeBytes = v[9].int64Value
        fits = v[10].boolValue
    }
}

/// O pré-export: um MP4 do trecho no cache; `stale` = uma edição mudou o trecho depois.
struct PreExportState: Equatable {
    var running = false, complete = false, stale = false
    var framesDone: Int64 = 0, framesTotal: Int64 = 0
    var inFrame: Int64 = 0, outFrame: Int64 = 0
    var width = 0, height = 0, divisor = 2, dirtySegments = 0
    var fps: Double = 30
    var bytes: Int64 = 0
    var error = 0
    var path = ""
    var fraction: Double { framesTotal > 0 ? min(1, max(0, Double(framesDone) / Double(framesTotal))) : 0 }
    /// Pronto e ainda igual à edição: o player pode tocar o vídeo.
    var playable: Bool { complete && !stale && !path.isEmpty }
    init() {}
    init(_ v: [NSNumber], path: String) {
        guard v.count >= 14 else { return }
        running = v[0].boolValue; complete = v[1].boolValue; stale = v[2].boolValue
        framesDone = v[3].int64Value; framesTotal = v[4].int64Value
        inFrame = v[5].int64Value; outFrame = v[6].int64Value
        width = v[7].intValue; height = v[8].intValue; divisor = v[9].intValue; dirtySegments = v[10].intValue
        fps = v[11].doubleValue > 0 ? v[11].doubleValue : 30
        bytes = v[12].int64Value; error = v[13].intValue
        self.path = path
    }
}

struct LayerItem: Identifiable, Equatable {
    var id: Int64
    var kind: UInt32
    var name: String
    var startFrame: Int32
    var endFrame: Int32
    var offsetFrames: Int32
    var parentIndex: Int32
    var opacity: Float
    var effectCount: UInt32
    var maskCount: UInt32
    var keyframeCount: UInt32
    var blendMode: UInt32
    var selected: Bool
    var visible: Bool
    var locked: Bool
    var solo: Bool
    var animated: Bool
    var threeD: Bool
    var label: UInt32
    var adjustment: Bool
    var guide: Bool
    /// LINHA MAGNÉTICA: os cortes desta camada andam como faixa de montagem
    /// de vídeo (aparar e apagar puxam os vizinhos DA MESMA linha).
    var magnetic: Bool
    /// A LINHA da timeline (`LayerRow::trackId`): trechos com o mesmo número
    /// dividem a mesma fileira, lado a lado no tempo. 0 = projeto antigo sem
    /// linha (a camada é a linha dela).
    var trackId: UInt32 = 0
    /// Máscara de recorte: recortada pela camada abaixo (bit 14 das flags).
    var clipToBelow: Bool = false
    /// "Criar máscara de recorte" vale agora (bit 15): o motor decide.
    var clipCandidate: Bool = false
    /// Tímida (o Shy do AE, bit 16): some da timeline com "Ocultar camadas tímidas".
    var shy: Bool = false
    /// Preservar transparência (o T do AE, bit 17): pinta só onde a pilha abaixo tem alfa.
    var preserveTransparency: Bool = false
    /// Camada de ajuste que possui uma transição entre dois clipes (bit 22).
    var cutAdjustment: Bool = false
    /// Desfoque de movimento ligado (bit 26): o símbolo dele no cabeçalho da linha do tempo.
    var motionBlur: Bool = false
    /// AUREACUT: o clipe tem som / o som dele está mudo.
    var hasSound: Bool = false
    var muted: Bool = false

    var duration: Int32 { max(0, endFrame - startFrame) }
    // A layer backed by a null can still process the composition when marked as an adjustment.
    var effectCatalogKind: UInt32 { adjustment ? UInt32(TimelineLayerType.adjustment.kind) : kind }
    var opensAdjustmentEffects: Bool { effectCatalogKind == UInt32(TimelineLayerType.adjustment.kind) && !cutAdjustment }

    /// Uma linha de `-layers` / `-groupLayers:` do motor (bridge::LayerRow).
    static func from(row: [String: Any]) -> LayerItem {
        let flags: UInt32 = (row["flags"] as? NSNumber)?.uint32Value ?? 0
        return LayerItem(id: (row["id"] as? NSNumber)?.int64Value ?? 0,
                  kind: (row["kind"] as? NSNumber)?.uint32Value ?? 0,
                  name: row["name"] as? String ?? "",
                  startFrame: (row["startFrame"] as? NSNumber)?.int32Value ?? 0,
                  endFrame: (row["endFrame"] as? NSNumber)?.int32Value ?? 0,
                  offsetFrames: (row["offsetFrames"] as? NSNumber)?.int32Value ?? 0,
                  parentIndex: (row["parentIndex"] as? NSNumber)?.int32Value ?? -1,
                  opacity: (row["opacity"] as? NSNumber)?.floatValue ?? 1,
                  effectCount: (row["effectCount"] as? NSNumber)?.uint32Value ?? 0,
                  maskCount: (row["maskCount"] as? NSNumber)?.uint32Value ?? 0,
                  keyframeCount: (row["keyframeCount"] as? NSNumber)?.uint32Value ?? 0,
                  blendMode: (row["blendMode"] as? NSNumber)?.uint32Value ?? 0,
                  selected: row["selected"] as? Bool ?? false,
                  visible: row["visible"] as? Bool ?? true,
                  locked: row["locked"] as? Bool ?? false,
                  solo: row["solo"] as? Bool ?? false,
                  animated: row["animated"] as? Bool ?? false,
                  threeD: row["threeD"] as? Bool ?? false,
                  label: (row["label"] as? NSNumber)?.uint32Value ?? 0,
                  adjustment: flags & (1 << 6) != 0,
                  guide: flags & (1 << 7) != 0,
                  magnetic: flags & (1 << 13) != 0,
                  trackId: (row["trackId"] as? NSNumber)?.uint32Value ?? 0,
                  clipToBelow: flags & (1 << 14) != 0,
                  clipCandidate: flags & (1 << 15) != 0,
                  shy: flags & (1 << 16) != 0,
                  preserveTransparency: flags & (1 << 17) != 0,
                  cutAdjustment: flags & (1 << 22) != 0,
                  motionBlur: flags & (1 << 26) != 0,
                  hasSound: flags & (1 << 23) != 0,
                  muted: flags & (1 << 24) != 0)
    }
}

/// 0.5.3 (grupo aberto na timeline): uma camada de DENTRO de um grupo da
/// composição aberta. O id só vale junto com `group` (cada composição tem os
/// seus ids); início/fim já no tempo de fora. Par do `GroupInnerRow` do Android.
struct GroupInnerRow: Equatable {
    let group: Int64
    let layer: LayerItem
    /// O grupo anda 1:1 com o tempo de dentro: dá para mover/aparar no lugar.
    let editable: Bool
}

/// A camada de dentro escolhida na timeline (grupo, camada).
struct GroupInnerKey: Equatable, Hashable {
    let group: Int64
    let layer: Int64
}

struct KeyframeItem: Identifiable, Equatable {
    var property: UInt32
    var paramIndex: UInt32
    var effectIndex: UInt32
    var time: Int32
    var value: Float
    var interpolation: UInt32
    var timelineVisible: Bool = true
    var id: String { "\(property)-\(effectIndex)-\(paramIndex)-\(time)" }
}

/// Otimização geral (par do `KeyframeSnapshot.kt`): keyframes de TODAS as camadas
/// numa consulta em bytes crus (`AureaEngine.queryAllKeyframes`), sem o
/// NSDictionary com 8 NSNumber por keyframe de `-allKeyframes`. Cada camada guarda
/// as palavras cruas da última leitura; bytes iguais = a MESMA lista de antes (o
/// mesmo buffer), então o mapa novo compara igual ao velho sem olhar keyframe por
/// keyframe e a timeline reaproveita as linhas (`TimelineRowCache`). Só a camada
/// que mudou é decodificada. Os buffers crescem com o projeto e são reaproveitados
/// (o tamanho da última leitura vale para a próxima).
final class KeyframeSnapshot {
    /// `bridge::KeyframeIndexRow` (id u64, quantidade u32, reservado) e `bridge::KeyframeRow`.
    static let indexBytes = 16
    static let rowBytes = 28
    private static let rowWords = rowBytes / 4

    private struct Entry {
        let raw: [UInt32]
        let list: [KeyframeItem]
    }
    private var entries: [Int64: Entry] = [:]
    /// Ordem da última leitura e a entrada de cada posição (a comparação sem alocar).
    private var order: [Int64] = []
    private var ordered: [Entry] = []
    /// Camada → keyframes (tempo local), como a timeline os mostra.
    private(set) var map: [Int64: [KeyframeItem]] = [:]

    private var indexCapacity = 256
    private var rowCapacity = 4096
    private var index = UnsafeMutableRawPointer.allocate(byteCount: 256 * KeyframeSnapshot.indexBytes, alignment: 16)
    private var rows = UnsafeMutableRawPointer.allocate(byteCount: 4096 * KeyframeSnapshot.rowBytes, alignment: 16)

    deinit {
        index.deallocate()
        rows.deallocate()
    }

    /// Revisão dos keyframes do motor que o `map` reflete (0 = nenhuma ainda).
    private var revision: UInt64 = 0

    /// Relê do motor; devolve se o `map` mudou (senão ele é o MESMO de antes e nada foi alocado).
    /// Otimização geral (par do `queryKeyframesSince` do Android): só as camadas cujos
    /// keyframes mudaram desde a última leitura vêm do motor; a leitura inteira fica de reserva.
    func update(_ engine: AureaEngine) -> Bool {
        if let changed = updateSince(engine) { return changed }
        return updateAll(engine)
    }

    /// nil = a consulta incremental não serviu (sem motor, ou o estado guardado não
    /// fecha com o índice): quem chama faz a leitura inteira.
    private func updateSince(_ engine: AureaEngine) -> Bool? {
        var since = revision
        while true {
            var total: UInt32 = 0
            var layers: UInt32 = 0
            var now: UInt64 = 0
            guard engine.queryKeyframes(since: since, index: index, layerCapacity: UInt32(indexCapacity), rows: rows,
                                        capacity: UInt32(rowCapacity), total: &total, layers: &layers, revision: &now) else { return nil }
            let count = Int(layers)
            let rowsTotal = Int(total)
            if since != 0 && now == since {
                // Nada mudou (o motor não escreveu nada). Outro número de camadas = estado
                // guardado de outra sessão do motor: relê tudo.
                if count == order.count { return false }
                since = 0
                continue
            }
            if count > indexCapacity || rowsTotal > rowCapacity {
                grow(layers: count, rows: rowsTotal)
                continue
            }
            if let changed = applySince(count, total: rowsTotal) {
                revision = now
                return changed
            }
            if since == 0 { return nil }
            since = 0
        }
    }

    /// Aplica a leitura incremental: camada marcada (`reserved` = 1) vem decodificada
    /// (ou a MESMA entrada, se os bytes não mudaram); as outras ficam como estavam.
    /// nil = camada não marcada que não está guardada (refazer com `since` 0).
    private func applySince(_ count: Int, total: Int) -> Bool? {
        var next: [Int64: Entry] = [:]
        next.reserveCapacity(count)
        var out: [Int64: [KeyframeItem]] = [:]
        out.reserveCapacity(count)
        var ids: [Int64] = []
        ids.reserveCapacity(count)
        var byPos: [Entry] = []
        byPos.reserveCapacity(count)
        var changed = count != order.count
        var cursor = 0
        for i in 0..<count {
            let id = layerId(i)
            let entry: Entry
            if marked(i) {
                let n = keyCount(i, cursor: cursor, total: total)
                if let prev = entries[id], same(cursor, n, prev.raw) { entry = prev } else {
                    entry = decode(cursor, n)
                    changed = true
                }
                cursor += n
            } else {
                guard let prev = entries[id] else { return nil }
                entry = prev
            }
            if !changed && order[i] != id { changed = true }
            next[id] = entry
            out[id] = entry.list
            ids.append(id)
            byPos.append(entry)
        }
        if !changed { return false }
        entries = next
        order = ids
        ordered = byPos
        map = out
        return true
    }

    private func marked(_ i: Int) -> Bool {
        UnsafeRawPointer(index).load(fromByteOffset: i * Self.indexBytes + 12, as: UInt32.self) == 1
    }

    private func grow(layers count: Int, rows total: Int) {
        if count > indexCapacity {
            while indexCapacity < count { indexCapacity *= 2 }
            index.deallocate()
            index = UnsafeMutableRawPointer.allocate(byteCount: indexCapacity * Self.indexBytes, alignment: 16)
        }
        if total > rowCapacity {
            while rowCapacity < total { rowCapacity *= 2 }
            rows.deallocate()
            rows = UnsafeMutableRawPointer.allocate(byteCount: rowCapacity * Self.rowBytes, alignment: 16)
        }
    }

    /// A leitura inteira (`query_all_keyframes`): o caminho de antes, agora de reserva.
    private func updateAll(_ engine: AureaEngine) -> Bool {
        while true {
            let r = engine.queryAllKeyframes(index: index, layerCapacity: UInt32(indexCapacity), rows: rows, capacity: UInt32(rowCapacity))
            let count = Int(r >> 32)
            let total = Int(r & 0xFFFF_FFFF)
            if count <= indexCapacity && total <= rowCapacity { return apply(count, total: total) }
            // Não coube: o motor não escreveu nada. Cresce e pergunta de novo.
            grow(layers: count, rows: total)
        }
    }

    private func layerId(_ i: Int) -> Int64 {
        Int64(bitPattern: UnsafeRawPointer(index).load(fromByteOffset: i * Self.indexBytes, as: UInt64.self))
    }

    /// Quantos keyframes da camada `i` a partir de `cursor` (nunca além do total
    /// escrito: o mesmo `cursor < total` de `-allKeyframes`).
    private func keyCount(_ i: Int, cursor: Int, total: Int) -> Int {
        let n = Int(UnsafeRawPointer(index).load(fromByteOffset: i * Self.indexBytes + 8, as: UInt32.self))
        return Swift.max(0, Swift.min(n, total - cursor))
    }

    private func apply(_ count: Int, total: Int) -> Bool {
        if unchanged(count, total: total) { return false }
        var next: [Int64: Entry] = [:]
        next.reserveCapacity(count)
        var out: [Int64: [KeyframeItem]] = [:]
        out.reserveCapacity(count)
        var ids: [Int64] = []
        ids.reserveCapacity(count)
        var byPos: [Entry] = []
        byPos.reserveCapacity(count)
        var cursor = 0
        for i in 0..<count {
            let id = layerId(i)
            let n = keyCount(i, cursor: cursor, total: total)
            let entry: Entry
            if let prev = entries[id], same(cursor, n, prev.raw) { entry = prev } else { entry = decode(cursor, n) }
            next[id] = entry
            out[id] = entry.list
            ids.append(id)
            byPos.append(entry)
            cursor += n
        }
        entries = next
        order = ids
        ordered = byPos
        map = out
        return true
    }

    /// Mesmas camadas, na mesma ordem, com os mesmos bytes: sem alocar nada.
    private func unchanged(_ count: Int, total: Int) -> Bool {
        guard count == order.count else { return false }
        var cursor = 0
        for i in 0..<count {
            if layerId(i) != order[i] { return false }
            let n = keyCount(i, cursor: cursor, total: total)
            if !same(cursor, n, ordered[i].raw) { return false }
            cursor += n
        }
        return true
    }

    private func same(_ first: Int, _ count: Int, _ raw: [UInt32]) -> Bool {
        guard raw.count == count * Self.rowWords else { return false }
        let base = UnsafeRawPointer(rows).advanced(by: first * Self.rowBytes)
        for w in 0..<raw.count where base.load(fromByteOffset: w * 4, as: UInt32.self) != raw[w] { return false }
        return true
    }

    /// As linhas `bridge::KeyframeRow` (BridgePods.hpp; os deslocamentos têm
    /// static_assert em AureaEngine.mm) viram `KeyframeItem`, como `keyframe_row_dict`.
    private func decode(_ first: Int, _ count: Int) -> Entry {
        let base = UnsafeRawPointer(rows).advanced(by: first * Self.rowBytes)
        let raw: [UInt32] = (0..<(count * Self.rowWords)).map { base.load(fromByteOffset: $0 * 4, as: UInt32.self) }
        let list: [KeyframeItem] = (0..<count).map { k in
            let o = k * Self.rowBytes
            let flags = base.load(fromByteOffset: o + 24, as: UInt32.self)
            return KeyframeItem(property: base.load(fromByteOffset: o, as: UInt32.self),
                                paramIndex: base.load(fromByteOffset: o + 20, as: UInt32.self),
                                effectIndex: base.load(fromByteOffset: o + 4, as: UInt32.self),
                                time: base.load(fromByteOffset: o + 8, as: Int32.self),
                                value: base.load(fromByteOffset: o + 12, as: Float.self),
                                interpolation: base.load(fromByteOffset: o + 16, as: UInt32.self),
                                timelineVisible: (flags & 1) == 0)
        }
        return Entry(raw: raw, list: list)
    }
}

/// Otimização geral (par do `queryLayers` do EditorStore.kt): as camadas em bytes
/// crus (`AureaEngine.queryLayerRows`), sem um NSDictionary por camada a cada
/// revisão. Bytes iguais aos da última leitura = nada a fazer (`update` devolve
/// nil); senão só as linhas que mudaram viram `LayerItem` de novo, as outras são
/// as MESMAS de antes. Mesmo resultado de `LayerItem.from(row:)` sobre `-layers`.
final class LayerRowSnapshot {
    /// `bridge::LayerRow` (BridgePods.hpp; deslocamentos com static_assert em AureaEngine.mm).
    static let rowBytes = 72
    private static let rowWords = rowBytes / 4
    /// Palavra do `nameOffset`: muda quando um nome ANTES muda, sem mudar esta camada.
    private static let nameOffsetWord = 11
    /// `kLayerRowNameBufferFull` em `reserved0` (+68): o blob de nomes não coube.
    private static let nameBufferFull: UInt32 = 1 << 1
    /// Os mesmos tetos de `read_layer_rows` (AureaEngine.mm).
    private static let maxRows = 65536
    private static let maxNameBytes = 8 * 1024 * 1024

    private var rowCapacity = 256
    private var nameCapacity = 64 * 1024
    private var rows = UnsafeMutableRawPointer.allocate(byteCount: 256 * LayerRowSnapshot.rowBytes, alignment: 16)
    private var names = UnsafeMutableRawPointer.allocate(byteCount: 64 * 1024, alignment: 16)
    /// A última leitura: palavras de cada linha, os nomes usados e os itens.
    private var lastWords: [UInt32] = []
    private var lastNames: [UInt8] = []
    private var lastCount = 0
    private var items: [LayerItem] = []

    deinit {
        rows.deallocate()
        names.deallocate()
    }

    /// As camadas da frente para o fundo, ou nil quando nada mudou desde a última leitura.
    func update(_ engine: AureaEngine) -> [LayerItem]? {
        var written = 0
        while true {
            written = Int(engine.queryLayerRows(rows, capacity: UInt32(rowCapacity), names: names, nameBytes: UInt32(nameCapacity)))
            let growRows = written == rowCapacity && rowCapacity < Self.maxRows
            var growNames = false
            if nameCapacity < Self.maxNameBytes {
                for i in 0..<written where word(i, 17) & Self.nameBufferFull != 0 {
                    growNames = true
                    break
                }
            }
            if !growRows && !growNames { break }
            if growRows {
                rowCapacity *= 2
                rows.deallocate()
                rows = UnsafeMutableRawPointer.allocate(byteCount: rowCapacity * Self.rowBytes, alignment: 16)
            }
            if growNames {
                nameCapacity *= 2
                names.deallocate()
                names = UnsafeMutableRawPointer.allocate(byteCount: nameCapacity, alignment: 16)
            }
        }
        if written == lastCount {
            var same = true
            for i in 0..<written where !sameRow(i) {
                same = false
                break
            }
            if same { return nil }
        }
        var next: [LayerItem] = []
        next.reserveCapacity(written)
        var used = 0
        for i in 0..<written {
            let span = nameSpan(word(i, 11), word(i, 12), limit: nameCapacity)
            used = max(used, span.offset + span.length)
            if i < lastCount && i < items.count && sameRow(i) { next.append(items[i]); continue }
            next.append(decode(i, span: span))
        }
        lastWords = (0..<(written * Self.rowWords)).map { UnsafeRawPointer(rows).load(fromByteOffset: $0 * 4, as: UInt32.self) }
        lastNames = Array(UnsafeRawBufferPointer(start: UnsafeRawPointer(names), count: used))
        lastCount = written
        items = next
        return next
    }

    private func word(_ row: Int, _ w: Int) -> UInt32 {
        UnsafeRawPointer(rows).load(fromByteOffset: row * Self.rowBytes + w * 4, as: UInt32.self)
    }

    /// O pedaço do blob que `slice` (AureaEngine.mm) lê: vazio fora do blob, cortado no fim dele.
    private func nameSpan(_ offset: UInt32, _ length: UInt32, limit: Int) -> (offset: Int, length: Int) {
        let o = Int(offset), n = Int(length)
        guard n > 0, o < limit else { return (0, 0) }
        return (o, min(n, limit - o))
    }

    /// A linha `i` é igual à da última leitura na mesma posição (bytes e nome).
    private func sameRow(_ i: Int) -> Bool {
        guard i < lastCount else { return false }
        let base = i * Self.rowWords
        for w in 0..<Self.rowWords where w != Self.nameOffsetWord && word(i, w) != lastWords[base + w] { return false }
        let now = nameSpan(word(i, 11), word(i, 12), limit: nameCapacity)
        let before = nameSpan(lastWords[base + 11], lastWords[base + 12], limit: lastNames.count)
        guard now.length == before.length else { return false }
        let blob = UnsafeRawPointer(names)
        for k in 0..<now.length where blob.load(fromByteOffset: now.offset + k, as: UInt8.self) != lastNames[before.offset + k] { return false }
        return true
    }

    private func decode(_ i: Int, span: (offset: Int, length: Int)) -> LayerItem {
        let p = UnsafeRawPointer(rows).advanced(by: i * Self.rowBytes)
        let name = span.length == 0 ? ""
            : (String(bytes: UnsafeRawBufferPointer(start: UnsafeRawPointer(names).advanced(by: span.offset), count: span.length), encoding: .utf8) ?? "")
        let flags = p.load(fromByteOffset: 28, as: UInt32.self)
        return LayerItem(id: Int64(bitPattern: p.load(fromByteOffset: 0, as: UInt64.self)),
                         kind: p.load(fromByteOffset: 8, as: UInt32.self),
                         name: name,
                         startFrame: p.load(fromByteOffset: 16, as: Int32.self),
                         endFrame: p.load(fromByteOffset: 20, as: Int32.self),
                         offsetFrames: p.load(fromByteOffset: 60, as: Int32.self),
                         // `-layers` não manda o pai: o mesmo -1 de `LayerItem.from(row:)`.
                         parentIndex: -1,
                         opacity: p.load(fromByteOffset: 24, as: Float.self),
                         effectCount: p.load(fromByteOffset: 32, as: UInt32.self),
                         maskCount: p.load(fromByteOffset: 36, as: UInt32.self),
                         keyframeCount: p.load(fromByteOffset: 40, as: UInt32.self),
                         blendMode: p.load(fromByteOffset: 52, as: UInt32.self),
                         selected: flags & (1 << 4) != 0,
                         visible: flags & (1 << 0) != 0,
                         locked: flags & (1 << 1) != 0,
                         solo: flags & (1 << 2) != 0,
                         animated: flags & (1 << 3) != 0,
                         threeD: flags & (1 << 5) != 0,
                         label: (flags & (0xF << 8)) >> 8,
                         adjustment: flags & (1 << 6) != 0,
                         guide: flags & (1 << 7) != 0,
                         magnetic: flags & (1 << 13) != 0,
                         trackId: p.load(fromByteOffset: 64, as: UInt32.self),
                         clipToBelow: flags & (1 << 14) != 0,
                         clipCandidate: flags & (1 << 15) != 0,
                         shy: flags & (1 << 16) != 0,
                         preserveTransparency: flags & (1 << 17) != 0,
                         cutAdjustment: flags & (1 << 22) != 0,
                         motionBlur: flags & (1 << 26) != 0,
                         hasSound: flags & (1 << 23) != 0,
                         muted: flags & (1 << 24) != 0)
    }
}

struct MaskItem: Identifiable {
    var id: UInt32
    var operation: UInt32
    var inverted: Bool
    var feather: Float
    var expansion: Float
    var opacity: Float
    var closed: Bool
    var keyed: Bool
    var points: [Float]
    var keyCount: Int = 0
    /// Queda do feather: 0 suave (gaussiana), 1 linear (float 11 do cabeçalho).
    var falloff: UInt32 = 0
}

struct EffectItem: Identifiable, Equatable {
    var effectId: UInt32
    var typeId: UInt32
    var name: String
    var enabled: Bool
    var paramCount: UInt32
    var known: Bool
    /// Omega aparência: 0 efeito comum; 2 borda, 3 sombra (decorações de Borda e sombra, fora da lista de Efeitos).
    var role: UInt32 = 0
    var id: UInt32 { effectId }
    var isDecoration: Bool { role != 0 }
    static let roleBorder: UInt32 = 2
    static let roleShadow: UInt32 = 3
}

struct EffectParamItem: Identifiable, Equatable {
    var flags: UInt32 = 0
    var index: UInt32
    var type: UInt32
    var label: String
    var unit: String
    var paramId: String
    var value: [Float]
    var defaultValue: [Float]
    var minValue: Float
    var maxValue: Float
    /// Faixa DIGITADA (teclado numérico): contém minValue...maxValue (a da régua).
    var hardMin: Float
    var hardMax: Float
    var animated: Bool
    var enumLabels: [String]
    /// Seção do painel (1..N; 0 = solto), a chave dela, o título, o interruptor
    /// (índice do Bool que liga a seção; −1 = sem) e se está aberta.
    var section: Int = 0
    var sectionId: String = ""
    var sectionLabel: String = ""
    var sectionToggle: Int = -1
    var sectionOpen: Bool = true
    /// Dica (ⓘ, só leitura) mostrada acima da linha; vazia = sem dica.
    var tip: String = ""
    // Omega efeitos (área 07, P0-1): apresentação resolvida pelo motor
    // (`FxParamControl`; par do `EffectParam` do EnginePods.kt).
    /// Controle da linha (0 = sem controle numérico).
    var control: Int = 0
    /// Valor por risco da régua, na unidade do motor (0 = sem régua).
    var step: Float = 0
    /// Origem do preenchimento do slider.
    var origin: Float = 0
    /// 1 segmentado, 2 suspenso (0 = não é escolha).
    var enumStyle: Int = 0
    /// Bit 0 = habilitado, bit 1 = disco de matiz. Linha antiga: habilitada.
    var rowFlags: UInt32 = 1
    var enabled: Bool { rowFlags & 1 != 0 }
    var id: UInt32 { index }

    var scalar: Float { value.first ?? 0 }
}

/// Omega efeitos (área 07, P0-1): espelho de `aurea::ParamControl`/`EnumStyle`
/// (mesmos números do `ParamControl` do EnginePods.kt).
enum FxParamControl {
    static let auto = 0
    static let slider = 1
    static let ruler = 2
    static let point = 3
    static let xyz = 4
    static let orientation = 5
    static let hueDisc = 6

    static let enumSegmented = 1
    static let enumDropdown = 2
}

/// Botão de um aviso: o rótulo e o que ele faz (uma vez).
struct ToastActionItem: Equatable {
    let id = UUID()
    let label: String
    let run: () -> Void
    static func == (a: ToastActionItem, b: ToastActionItem) -> Bool { a.id == b.id }
}

struct EffectCatalogItem: Identifiable, Equatable {
    var effectClass: UInt32 = 0
    var flags: UInt32 = 0
    var isNew: Bool { flags & 1 != 0 }
    var typeId: UInt32
    var name: String
    var category: String
    var paramCount: UInt32
    var id: UInt32 { typeId }

    func supportsLayer(_ kind: UInt32, textModel: Bool?, shapeModel: Bool?) -> Bool {
        if kind == 6 && flags & 8 == 0 { return false }
        let layerMask = flags >> 8
        if layerMask == 0 { return true }
        guard kind > 0, kind < 32, layerMask & (1 << kind) != 0 else { return false }
        if kind != 10 { return true }
        return (flags & 2 == 0 || textModel != false) && (flags & 4 == 0 || shapeModel != false)
    }
}

struct ProjectFile: Identifiable, Equatable {
    var url: URL
    var name: String
    var modified: Date
    var sizeBytes: Int64
    var id: String { url.path }

    var thumbnailURL: URL {
        AureaPaths.thumbs.appendingPathComponent(url.deletingPathExtension().lastPathComponent + ".jpg")
    }
}

struct ExportOptions: Equatable {
    var codec: AureaExportCodec = .h264
    var shortSide: UInt32 = 1080
    var bitrateMbps: UInt32 = 0   // 0 = automático pela qualidade (BitratePolicy do motor)
    /// Omega adicionar (área 08, P1-9): porcentagem 20..100 (o controle da página);
    /// 0, 1, 2 = as fichas antigas (Baixa, Normal, Alta). O motor converte em fator.
    var quality: UInt32 = 60
    var audioBitrateKbps: UInt32 = 256
    var aiUpscale: UInt32 = 0
    var trimToContent = true
    var fps: Double = 0   // 0 = o da composição
    /// Vídeo, quadro atual (PNG), sequência PNG (.zip) ou GIF (Exporter.kt: ExportFormat).
    var kind: ExportKind = .video
    /// PNG e sequência: lado menor; 0 = a resolução da composição.
    var imageShortSide: UInt32 = 0
    /// GIF: largura máxima (px) e quadros por segundo. A sequência usa `fps`.
    var gifWidth: UInt32 = 480
    var gifFps: Double = 15
    /// Codificador (Avançado, 0.3.0): 0 Automático, 1 Compatível (H.264 Baseline
    /// no encoder do aparelho), 2 Software. É o degrau da escada
    /// (ExportAttempts.hpp) em que o export COMEÇA; se falhar, segue dali.
    var encoder: UInt32 = 0
    /// AureaHyper (0.3.2): o job da Home passa pelo MESMO export (preparação fora
    /// da main, polling, vigia, pausa no segundo plano e retomada pelo checkpoint).
    var hyperJob: HyperJobRequest? = nil
}

/// Cancel may arrive while the serial media queue is busy or inside native
/// startup. The worker reads this token without crossing the main actor.
private final class ExportStartupRequest: @unchecked Sendable {
    private let lock = NSLock()
    private var cancelled = false
    private var paused = false
    var isCancelled: Bool {
        lock.lock(); defer { lock.unlock() }
        return cancelled
    }
    func cancel() {
        lock.lock(); defer { lock.unlock() }
        cancelled = true
    }
    /// 0.3.2: o app foi para segundo plano no "Preparando". Não é o usuário
    /// cancelando: o motor guarda o checkpoint e o export é refeito ao voltar.
    var isPaused: Bool {
        lock.lock(); defer { lock.unlock() }
        return paused
    }
    func pause() {
        lock.lock(); defer { lock.unlock() }
        paused = true
    }
}

private final class PreRenderStartupRequest: @unchecked Sendable {
    private let lock = NSLock()
    private var cancelled = false
    var isCancelled: Bool { lock.lock(); defer { lock.unlock() }; return cancelled }
    func cancel() { lock.lock(); defer { lock.unlock() }; cancelled = true }
}

/// Formato do export. `engineCode` = ImageExportFormat do motor
/// (export/ImageEncode.hpp); o vídeo usa o encoder da plataforma.
enum ExportKind: Int, CaseIterable {
    case video = -1, frame = 0, sequence = 1, gif = 2
    /// 1.2.5: WebP animado sem perda (motor export/WebpEncode.cpp); mesmas medidas do GIF.
    case webp = 3
    var engineCode: UInt32 { UInt32(max(0, rawValue)) }
    var fileExtension: String {
        switch self {
        case .video: return "mp4"
        case .frame: return "png"
        case .sequence: return "zip"
        case .gif: return "gif"
        case .webp: return "webp"
        }
    }
    /// Limites do motor (kGifMaxFrames / kSequenceMaxFrames).
    func tooLong(_ frames: Int) -> Bool {
        switch self {
        case .gif, .webp: return frames > 1800
        case .sequence: return frames > 18000
        default: return false
        }
    }
}

/// Pastas do app. O `.aurea` e a mídia importada moram em Documents; o cache de
/// pipeline e as miniaturas no caches/documents do app.
enum AureaPaths {
    static var documents: URL {
        FileManager.default.urls(for: .documentDirectory, in: .userDomainMask)[0]
    }
    static var caches: URL {
        FileManager.default.urls(for: .cachesDirectory, in: .userDomainMask)[0]
    }
    static var media: URL { documents.appendingPathComponent("Media", isDirectory: true) }
    static var thumbs: URL { documents.appendingPathComponent("Thumbs", isDirectory: true) }

    /// File providers may need to download the file before its bytes exist.
    /// Callers hold security-scoped access for the complete coordinated read.
    static func readImport<T>(_ source: URL, _ read: (URL) throws -> T) throws -> T {
        var result: Result<T, Error> = .failure(NSError(domain: NSCocoaErrorDomain, code: NSFileReadUnknownError))
        var coordinationError: NSError?
        NSFileCoordinator().coordinate(readingItemAt: source, options: [], error: &coordinationError) { readable in
            result = Result { try read(readable) }
        }
        if let error = coordinationError { throw error }
        return try result.get()
    }

    static func copyImport(_ source: URL, to destination: URL) throws {
        try readImport(source) { try FileManager.default.copyItem(at: $0, to: destination) }
    }

    static func ensureDirectories() {
        for url in [media, thumbs] {
            try? FileManager.default.createDirectory(at: url, withIntermediateDirectories: true)
        }
    }

    /// Um caminho livre dentro de Media, preservando a extensão (o decoder
    /// escolhe o demuxer por ela).
    static func mediaDestination(for name: String) -> URL {
        let ext = (name as NSString).pathExtension
        let base = (name as NSString).deletingPathExtension
        var url = media.appendingPathComponent(ext.isEmpty ? base : "\(base).\(ext)")
        var counter = 1
        while FileManager.default.fileExists(atPath: url.path) {
            url = media.appendingPathComponent(ext.isEmpty ? "\(base)-\(counter)" : "\(base)-\(counter).\(ext)")
            counter += 1
        }
        return url
    }
}

// =============================================================================
// A sessão
// =============================================================================
/// O cabeçote para a TIMELINE, a cada quadro da tela durante a reprodução.
///
/// O `status` do motor é lido a 5 Hz (`statusTimer`): publicar a árvore inteira
/// a 60 Hz redesenharia tudo por nada. Mas a timeline anda com o cabeçote — a
/// 5 Hz ela rolava aos saltos durante o play. Este relógio é um objeto à parte,
/// observado só pela timeline (e o timecode dela); um CADisplayLink o atualiza
/// enquanto o motor está reproduzindo e para sozinho na pausa.
@MainActor
final class PlayheadClock: ObservableObject {
    @Published fileprivate(set) var frame: Int64 = 0
    /// Tocando: o cabeçote fracionário (a timeline desliza a cada vsync). NaN parado.
    @Published fileprivate(set) var precise: Double = .nan
    /// Onde a timeline desenha: o fracionário perto do inteiro; longe dele (um seek
    /// que o motor ainda não aplicou) vale o inteiro.
    var view: Double {
        let whole = Double(frame)
        return !precise.isNaN && abs(precise - whole) < 1.5 ? precise : whole
    }
}

@MainActor
private final class DisplayLinkProxy: NSObject {
    let tick: () -> Void
    init(_ tick: @escaping () -> Void) { self.tick = tick }
    @objc func step(_ link: CADisplayLink) { tick() }
}

@MainActor
final class AureaModel: ObservableObject {
    /// Floats por animador de camada (Engine::kLayerAnimFloats; 32..45 = a onda, 0.5.0).
    static let layerAnimFloats = 48
    /// `addLight`: 0 direcional, 1 pontual, 2 spot, 3 ambiente, 4 Flare 3D (Engine::kAddLightFlare).
    static let lightFlare: UInt32 = 4

    // --- Ponte e estado do motor -------------------------------------------
    let engine: AureaEngine
    lazy var effectPreviews = EffectPreviewStore(engine: engine)
    /// O dispositivo Metal. É o MESMO que a view do preview usa: um layer de
    /// outro dispositivo recusa drawables.
    let device: MTLDevice?
    @Published private(set) var status = AureaStatus()
    @Published private(set) var started = false
    @Published private(set) var startError: String?
    @Published private(set) var deviceSummary = ""
    @Published private(set) var deviceReport: [String: NSNumber] = [:]
    @Published private(set) var perf: [String: Any] = [:]

    // --- Navegação ----------------------------------------------------------
    @Published var screen: Screen = .home

    // =========================================================================
    // AureaHyper (HyperView.swift, 0.3.2): substitui o "Upscale com IA". O
    // fluxo vive em HyperFlow (HyperModel.swift); o job roda pelo export daqui
    // (startHyperExport) e o resultado vira projeto. Par do Android:
    // EditorStore.hyper / Exporter.startHyper.
    // =========================================================================
    lazy var hyper: HyperFlow = HyperFlow(model: self)

    func openHyper() {
        guard screen == .home, !exporting else { return }
        hyper.reset()
        screen = .hyper
    }

    func closeHyper() {
        guard screen == .hyper, !hyper.busy else { return }
        hyper.reset()
        screen = .home
        refreshProjectList()
    }

    /// O job Hyper pelo caminho do export (sem a escada de tentativas: o motor
    /// escolhe Turbo/Lite/Max por etapa). O arquivo fica em `exportedURL`, sem
    /// ir para Fotos: o HyperFlow o transforma em projeto.
    func startHyperExport(_ job: HyperJobRequest) {
        guard started, !stopping, !exporting else { return }
        exportedURL = nil
        exportProgress = [:]; exportMessage = nil; exportCancelled = false; exportSavedToPhotos = false
        exportStalled = false
        exportWatch = ExportStallWatch()
        exportReportLog = ExportReportLog()
        exportLighterAfterClose = false
        exportPausedForBackground = false
        var options = ExportOptions()
        options.kind = .video
        options.hyperJob = job
        exportSafeMode = 0
        ProblemReport.beginExportDiagnostics(previous: engine.exportDiagnostics())
        startExportDiagnosticsTimer()
        exportedKind = .video
        pendingExportURL = job.output
        pendingExportOptions = options
        prepareExport(job.output, options: options, safeMode: 0)
    }
    @Published var fullscreen = false
    @Published var panel: PanelKind = .none
    /// Face Pivô do Transformar aberta: o arrasto no palco move o PIVÔ.
    @Published var pivotStageEdit = false
    /// Pivô no palco: só com a face aberta, fora da cena 3D solta.
    var pivotStageActive: Bool { pivotStageEdit && panel == .transform && !sceneEditor && pointPick == nil }
    @Published var showAddLayer = false
    @Published var showExport = false
    /// Busca da aba de efeitos aberta em tela cheia. Apresentada pela RAIZ do
    /// editor (EditorView): de dentro do painel o fullScreenCover não abria.
    @Published var effectSearch: EffectSearchRequest?
    @Published var transitionEditorTarget: LayerRef?
    @Published var showProjectSettings = false
    /// Funções F10: a aba aberta dos Ajustes do projeto ("format" · "render" · "editing" ·
    /// "import"). O Desfoque de movimento da camada abre direto em "render".
    @Published var projectSettingsTab = "format"
    /// Redesenho do vetor: qual tela o painel `.vector` mostra (Cor e preenchimento ou Caminhos e
    /// operadores). Quem abre o painel escolhe (par do EditorPanel.VectorFill/VectorPaths).
    @Published var vectorFace: VectorFace = .paths
    /// F6: o assunto do painel 3D (Material · Objeto 3D · Rig · Cena 3D); quem abre escolhe.
    @Published var face3D: Face3D = .all
    @Published var showSettings = false
    /// A folha de geração atual (a doca de painéis, o painel aberto ou o
    /// "adicionar camada").
    ///
    /// A doca fica SEMPRE à mão (é de onde saem os painéis): `.none` abre a
    /// doca, e não uma tela sem folha — foi o que a casca A.01 fixou, e cada
    /// ladrilho aberto é que decide a fração da folha.
    var sheetContent: SheetContent {
        // A barra de adicionar fica embaixo sem camada escolhida — e também com a
        // camada só "na mão" da timeline (segurada/arrastada sem abrir as
        // opções): a geometria não muda no meio do gesto. Escolhendo keyframes, a
        // timeline fica alta (sem barra). Igual ao EditorScreen.kt.
        let timelineOnly = groupInnerSelection == nil && !editingSelection.isEmpty && editingSelection == timelineOnlySelection
        // Omega adicionar (área 08, P0-1): o conteúdo embutido acima da barra (.adding).
        if showAddLayer { return editingSelection.isEmpty || (timelineOnly && !timelineKeySelectMode) ? .adding : .none }
        // O painel de legendas CRIA a camada: abre sem nada selecionado (igual ao Android).
        if panel == .captions { return .panel }
        if editingSelection.isEmpty { return .addBar }
        if timelineOnly && (panel == .none || panel == .dock) { return timelineKeySelectMode ? .none : .addBar }
        if editingSelection.count > 1 { return .batch }
        if panel == .curve { return .curve }
        return panel == .none || panel == .dock ? .dock : .panel
    }

    // --- Projeto ------------------------------------------------------------
    @Published private(set) var projectURL: URL?
    @Published var projectName: String = ""
    @Published private(set) var dirty = false
    @Published private(set) var projects: [ProjectFile] = []
    private var hasScannedProjectList = false
    @Published var searchQuery = ""
    @Published var sort: ProjectSort = .recent
    @Published private(set) var openingProject = false
    @Published private(set) var importingMedia = false
    /// A limpeza de som em andamento (uma de cada vez). Ver AudioCleanCard.swift.
    @Published var audioClean: AudioCleanJob?
    private var mediaCreationRequest = UUID()
    private(set) var projectGeneration = UUID()
    // Closing the editor invalidates its UI requests, but may still finish the
    // current project's cover. Replacing the document invalidates both.
    private var projectContentGeneration = UUID() { didSet { thumbOwners.removeAll() } }
    /// Pedaço de um corte → camada dona das miniaturas da timeline (o
    /// `ThumbnailCache.alias` do Android). Os dois lados de um split mostram a
    /// mesma mídia no mesmo lugar: o pedaço novo usa os ladrilhos do original em
    /// vez de pedir a tira inteira de novo ao motor (cada pedido no lock do
    /// modelo + uma UIImage na main — o "cortar fica lento" no aparelho fraco).
    /// Não é @Published: mudar não redesenha nada.
    private var thumbOwners: [Int64: Int64] = [:]
    private var pendingSplit: (before: Set<Int64>, targets: [LayerItem], at: Int32)?
    func thumbOwner(_ layer: Int64) -> Int64 { thumbOwners[layer] ?? layer }
    private var thumbnailRequest = UUID()
    private var thumbnailTask: Task<Void, Never>?
    private var beatDetectionRequest: UUID?
    private var projectOperations: Set<UUID> = []
    @Published private(set) var operationMessage = AureaText.t("ios_importing_media")
    @Published var pointPick: Bool?
    /// Pick Focus da lente armado: o próximo toque no palco mede a distância de foco.
    @Published var focusPick: Bool = false
    /// Lente da câmera selecionada (9 valores, ver `AureaEngine.cameraLens`); vazio se não é câmera.
    @Published private(set) var cameraLens: [Float] = []
    @Published var curveEffect: UInt32 = UInt32.max
    @Published var curveParam: UInt32 = 0
    func graphKeyGroup(_ layer: Int64, _ key: KeyframeItem) -> [KeyframeItem] {
        guard let row = layers.first(where: { $0.id == layer }),
              key.effectIndex == UInt32.max, key.property < 12 else { return [key] }
        let threeD = row.threeD || [UInt32(8), 9, 10].contains(row.kind)
        let linked2DScale = scaleAxesLinked && (3...4).contains(key.property)
        guard threeD || linked2DScale else { return [key] }
        let base = key.property / 3 * 3
        let peers = (keysForLayer(layer) ?? []).filter {
            $0.effectIndex == UInt32.max && $0.property >= base && $0.property < base + (threeD ? 3 : 2) && $0.time == key.time
        }
        return peers.isEmpty ? [key] : peers
    }

    @Published var curveGraphMode = 0
    @Published var scaleAxesLinked = true
    @Published var timelineKeyDragActive = false
    @Published var transformTab = 0
    @Published var transformAnimatorFocus: TimelineTrack?
    private var transformAnimatorLayer: Int64?
    func focusLayerAnimator(_ track: TimelineTrack) {
        transformAnimatorLayer = primarySelection
        if transformAnimatorFocus != track { transformAnimatorFocus = track }
        if timelineFocus != [track] { timelineFocus = [track] }
    }
    func animatorRailTrack() -> TimelineTrack? {
        guard let id = primarySelection else { return nil }
        let count = engine.layerAnimators(id).count / AureaModel.layerAnimFloats
        if let focused = timelineFocus?.first, focused.property == 40,
           Int(focused.effect) < count, focused.param < 30 { return focused }
        if transformAnimatorLayer == id, let saved = transformAnimatorFocus,
           saved.property == 40, Int(saved.effect) < count, saved.param < 30 { return saved }
        if count > 0 { return TimelineTrack(property: 40, effect: 0, param: 0) }
        return nil
    }
    @Published var curveSelectedTime: Int32?
    @Published var captionOptions: [String: NSNumber] = [:]
    @Published var vectorGroup: UInt32 = 0
    @Published var vectorPath: UInt32 = 0
    @Published var vectorFreehand = false
    @Published var vectorPointTool = 0
    @Published var shapeSizeLinked = false
    @Published var shapeSelectedParam = 5
    @Published var liveNoticePopup: LiveNoticePopupRequest?
    @Published var vectorEditingPoints = false
    /// A escolha do ímã nesta sessão; nil = o padrão do modo (`snapping`).
    @Published private var snappingChoice: Bool? = nil
    /// Ímã da linha do tempo. 19/12/2026 (pedido do dono: idêntico ao AM 5.0.273): na
    /// Composição com a v2 ele vem DESLIGADO — no Alight Motion mover, aparar e arrastar
    /// keyframe não têm ímã. Na Edição (trilha magnética) continua ligado. A opção dos
    /// ajustes do projeto troca nos dois casos. Par: EditorStore.kt.
    var snapping: Bool {
        // 1.2.6: também sem a v2 (a v2 que se desliga sozinha trazia o ímã de volta).
        get { snappingChoice ?? (uiMode == AureaUiMode.edit || uiMode == AureaUiMode.cut) }
        set { snappingChoice = newValue }
    }
    /// Losangos de keyframe em todas as linhas (padrão); desligado, só as escolhidas mostram e deixam tocar.
    @Published var showAllKeyframes: Bool = true
    @Published var autoKeyTransforms = true
    /// Como um gesto de transform escreve no motor (a MESMA regra do Android,
    /// `transformWrite`): trilha animada grava keyframe no cabeçote; na cena 3D
    /// só a trilha PARADA é deslocada. Auto-Key desligado desloca a animação
    /// inteira — MENOS em cima de um keyframe (`keyHere`), onde a edição é
    /// daquele keyframe: sem isso, ajustar no keyframe movia as duas chaves
    /// juntas e o desenho continuava parado (relato do beta).
    func transformLayout(animated: Bool, keyHere: Bool = false) -> Bool {
        animated ? !(autoKeyTransforms || keyHere) : (!autoKeyTransforms || sceneEditor)
    }
    @Published var freehandPoints: [Float] = []
    @Published var actionSheet: ActionSheetRequest?
    @Published var numericKeypad: KeypadRequest?
    @Published var colorSheet: ColorSheetRequest?
    @Published var expressionSheet: ExpressionRequest?
    @Published var namePrompt: NamePromptRequest?
    /// Aba com que o painel de presets abre na próxima vez ("Meus presets" dos efeitos).
    var presetsOpenSearch: String?
    @Published var presetsOpenKind: String?

    /// Grava um preset de efeitos do usuário (mesma pasta/formato do PresetsPanel).
    @discardableResult
    func storeEffectPreset(name: String, json: String, uniqueName: Bool = false) -> String? {
        let dir = PanelPresetKind.effects.directory
        let fm = FileManager.default
        var finalName = String(name.prefix(60)), n = 2
        while fm.fileExists(atPath: dir.appendingPathComponent(PanelPresetKind.fileName(finalName)).path) && uniqueName {
            let suffix = " \(n)"
            finalName = String(name.prefix(60 - suffix.count)) + suffix; n += 1
        }
        let fileName = PanelPresetKind.fileName(finalName)
        guard fileName != ".json" else { return nil }
        do {
            try fm.createDirectory(at: dir, withIntermediateDirectories: true)
            try json.write(to: dir.appendingPathComponent(fileName), atomically: true, encoding: .utf8)
            return finalName
        } catch { return nil }
    }

    /// Salva UM efeito da camada (parâmetros + keyframes) como preset do usuário.
    func saveEffectPreset(effectId: UInt32, name: String) {
        guard let layer = primarySelection else { return }
        let json = engine.saveEffectPreset(layer, effect: effectId, name: name)
        guard !json.isEmpty else { toast = AureaText.t("msg_esta_camada_nao_tem_efeitos"); return }
        if let saved = storeEffectPreset(name: name, json: json) { toast = AureaText.t("msg_preset_salvo", saved) }
        else { toast = AureaText.t("msg_nao_foi_possivel_salvar_o_preset") }
    }

    /// Importa efeitos de um projeto da referência (.xml/.amproj/.zip): só o que tem
    /// equivalente vira preset (o resto é aviso); com camada escolhida, aplica.
    func importAlightMotion(_ data: Data) {
        let raw = engine.importAlightMotion(data)
        let envelope = (try? JSONSerialization.jsonObject(with: Data(raw.utf8))) as? [String: Any]
        let error = envelope?["error"] as? String ?? ""
        let preset = envelope?["preset"] as? String ?? ""
        let mapped = (envelope?["mapped"] as? NSNumber)?.intValue ?? 0
        guard envelope != nil, error.isEmpty, !preset.isEmpty, mapped > 0 else {
            toast = AureaText.t("am_import_failed", error.isEmpty ? AureaText.t("am_import_nothing") : AureaEngineText.reason(error)); return
        }
        let skipped = (envelope?["skipped"] as? [Any])?.count ?? 0
        let warnings = (envelope?["warnings"] as? [Any])?.count ?? 0
        guard skipped == 0 && warnings == 0 else {
            toast = AureaText.t("am_import_lossless_required"); return
        }
        let base = (envelope?["name"] as? String).flatMap { $0.isEmpty ? nil : $0 } ?? AureaText.t("l33_import_preset_default")
        guard let saved = storeEffectPreset(name: AureaText.t("l33_import_preset_name", base), json: preset, uniqueName: true) else {
            toast = AureaText.t("msg_nao_foi_possivel_salvar_o_preset"); return
        }
        if let layer = primarySelection {
            let failure = engine.applyPreset(layer, json: preset, duration: 0)
            if !failure.isEmpty { toast = AureaText.t("msg_preset_nao_aplicado", AureaEngineText.reason(failure)); return }
            refreshModel(force: true)
        }
        toast = skipped > 0 ? AureaText.t("am_import_done_skipped", mapped, skipped, saved) : AureaText.t("am_import_done", mapped, saved)
    }
    @Published var text3DFontSheet: Text3DFontRequest?
    // Omega conteúdo (área 06, P0-1): o diálogo "Editar texto" virou o MODO DE
    // TEXTO (faixa de entrada no painel grande + barra de estilo no topo; cada
    // letra vai na hora para a camada, uma rajada de 1 s por passo de desfazer).
    // Os nomes antigos continuam como atalhos do modo. Par do EditorStore.kt.
    struct TextContentRequest: Identifiable {
        let id: Int64
        let presentationID = UUID()
        let content: String
        let is3D: Bool
        let selectAll: Bool
        var alignment: Int = 0
    }
    /// Camada no modo de texto (nil = fora do modo).
    @Published private(set) var textEditLayer: Int64?
    /// O modo abriu com o texto todo escolhido (texto recém-criado).
    @Published private(set) var textEditSelectAll = false
    /// O modo está na camada escolhida agora (barra de estilo + painel grande)?
    var textModeActive: Bool { textEditLayer != nil && textEditLayer == primarySelection }
    /// O modo visto como o pedido antigo do diálogo (compatibilidade); pôr nil sai do modo.
    var textContentRequest: TextContentRequest? {
        get {
            guard let id = textEditLayer else { return nil }
            let recipe = engine.text3D(forLayer: id) ?? [:]
            let info = recipe.isEmpty ? (engine.text(forLayer: id) ?? [:]) : recipe
            return TextContentRequest(id: id, content: info["content"] as? String ?? "", is3D: !recipe.isEmpty,
                                      selectAll: textEditSelectAll, alignment: (info["alignment"] as? NSNumber)?.intValue ?? 0)
        }
        set { if newValue == nil { finishTextTyping(); textEditLayer = nil; textEditSelectAll = false } }
    }

    func openTextContentEditor(selectAll: Bool = false) { openTextEdit(selectAll: selectAll) }

    /// Entra no modo de texto na camada escolhida (texto 2D ou 3D).
    @discardableResult
    func openTextEdit(selectAll: Bool = false) -> Bool {
        guard let id = primarySelection else { return false }
        if selectedLayer?.locked == true { toast = AureaText.t("editor_camada_bloqueada"); return false }
        guard engine.text3D(forLayer: id) != nil || engine.text(forLayer: id) != nil else { return false }
        if status.playing != 0 { playPause() }
        showAddLayer = false
        finishTextTyping()
        TextModeState.shared.popup = .none
        textEditSelectAll = selectAll
        textEditLayer = id
        return true
    }

    /// Sai do modo de texto: a rajada de digitação fecha (o texto já está no motor).
    func closeTextEdit() {
        guard textEditLayer != nil else { return }
        finishTextTyping()
        TextModeState.shared.popup = .none
        textEditLayer = nil
        textEditSelectAll = false
        refreshModel(force: true)
    }

    private var textTypingOpen = false
    private var textTypingClose: DispatchWorkItem?
    /// Uma rajada de digitação está aberta (a faixa não troca o texto por fora).
    var textTyping: Bool { textTypingOpen }
    private func finishTextTyping() {
        textTypingClose?.cancel(); textTypingClose = nil
        if textTypingOpen { textTypingOpen = false; endGesture() }
    }

    /// Uma letra a mais (ou a menos) no modo de texto: vai direto para a camada.
    /// Um passo de desfazer por rajada (fecha 1 s depois da última tecla).
    func typeText(_ content: String) {
        guard let id = textEditLayer, primarySelection == id, selectedLayer?.locked != true else { return }
        let is3D = engine.text3D(forLayer: id) != nil
        // Texto 3D vazio continua proibido: o último conteúdo válido fica.
        if is3D && content.trimmingCharacters(in: .whitespacesAndNewlines).isEmpty { return }
        if !textTypingOpen { textTypingOpen = true; beginGesture("digitar texto") }
        if is3D { reportText3D(engine.setText3D(forLayer: id, property: "content", stringValue: content, numberValue: 0)) }
        else { engine.setText(id, content: content) }
        textTypingClose?.cancel()
        let close = DispatchWorkItem { [weak self] in self?.finishTextTyping() }
        textTypingClose = close
        DispatchQueue.main.asyncAfter(deadline: .now() + 1, execute: close)
        refreshModel(force: true)
    }

    /// Alinhamento seguinte do ciclo E → C → D (barra de estilo do modo de texto).
    func cycleTextAlignment() {
        guard let id = primarySelection, selectedLayer?.locked != true else { return }
        if let recipe = engine.text3D(forLayer: id) {
            let a = (recipe["alignment"] as? NSNumber)?.intValue ?? 0
            let engine = self.engine
            rebuildMesh({ engine.setText3D(forLayer: id, property: "alignment", stringValue: nil, numberValue: Float((a + 1) % 3)) }) { applied in
                self.reportText3D(applied)
                self.refreshModel(force: true)
            }
            return
        } else {
            let a = (engine.text(forLayer: id)?["alignment"] as? NSNumber)?.intValue ?? 0
            engine.setText(id, alignment: UInt32((a + 1) % 3))
        }
        refreshModel(force: true)
    }

    /// Fonte escolhida no modo de texto ou no navegador (2D: a família; 3D: o arquivo).
    func applyFontAnywhere(_ font: ContentFontItem?) {
        guard let id = primarySelection, selectedLayer?.locked != true else { return }
        if engine.text3D(forLayer: id) != nil {
            let engine = self.engine, path = font?.path ?? ""
            rebuildMesh({ engine.setText3D(forLayer: id, property: "fontPath", stringValue: path, numberValue: 0) }) { applied in
                self.reportText3D(applied)
                self.refreshModel(force: true)
            }
            return
        } else {
            let path = font?.path ?? ""
            let ok = engine.setTextFont(forLayer: id, family: font?.family ?? "", weight: font?.weight ?? 400, italic: font?.italic ?? false,
                                        path: (font?.imported == true || path.hasPrefix(AureaPaths.documents.path)) ? path : "")
            if !ok { toast = AureaText.t("msg_nao_deu_para_ler_essa_fonte"); return }
        }
        refreshModel(force: true)
    }

    /// Apaga uma fonte importada (arquivo + lista); os textos com ela voltam à fonte padrão.
    func removeImportedFont(_ font: ContentFontItem) -> Bool {
        guard font.imported, engine.removeImportedFont(font.path) else { return false }
        FontLibrary.shared.reload(engine)
        // F11: a face sai da pasta (se nenhuma outra importada tiver a mesma chave).
        if !FontLibrary.shared.items.contains(where: { $0.imported && $0.key == font.key }) {
            FontPrefs.shared.forgetFont(font.key)
        }
        refreshModel(force: true)
        return true
    }

    // Omega conteúdo (área 06, P0-4/P0-5/P1-8): desenho e Editar pontos.
    /// A camada escolhida é de DESENHO (Engine::vector_layer_flags bit 2)?
    var isDrawingLayer: Bool {
        guard let id = primarySelection, selectedLayer?.kind == 5 else { return false }
        return engine.vectorLayerFlags(id) & 2 != 0
    }
    /// Sobe a cada mudança dos editores de conteúdo (o palco e a faixa redesenham).
    @Published var contentRevision = 0

    /// "Mão livre": camada de desenho nova, escolhida, e o editor de desenho.
    func startDrawing(inScene: Bool = false) {
        if status.playing != 0 { playPause() }
        let id = engine.addDrawingLayer()
        guard id >= 0 else { toast = AureaText.t("ios_drawing_add_failed"); return }
        if inScene { _ = engine.enableLayer3D(id) }
        vectorGroup = 0; vectorPath = 0
        selection = [id]; engine.selectLayers([NSNumber(value: id)]); showAddLayer = false
        syncAfterEdit()
        openPanel(.drawing)
    }

    /// O traço do editor de desenho (x, y em px da composição e a pressão): um grupo novo, um passo de desfazer.
    @discardableResult
    func commitDrawingStroke(tool: Int, rgba: [Float], width: Float, points: [Float]) -> Bool {
        guard let id = primarySelection, points.count >= 3 else { return false }
        let added = engine.addDrawingStroke(id, tool: UInt32(max(0, tool)), color: rgba.map { NSNumber(value: $0) }, width: width,
                                            points: points.map { NSNumber(value: $0) })
        contentRevision &+= 1
        refreshModel(force: true)
        return added >= 0
    }

    /// Operação de ponto do Editar pontos (Engine::PathOp) no contorno escolhido. Índice ou −1.
    @discardableResult
    func editVectorPath(_ op: UInt32, _ args: [Float], continuing: Bool = false) -> Int32 {
        guard let id = primarySelection else { return -1 }
        if status.playing != 0 { playPause() }
        let r = engine.editVectorPath(id, group: vectorGroup, path: vectorPath, op: op, args: args.map { NSNumber(value: $0) }, continuing: continuing)
        contentRevision &+= 1
        if continuing { refreshSelectedLayer(); invalidatePreview() } else { refreshModel(force: true) }
        return r
    }

    /// Arrasto no palco de pontos (kind 0) ou de uma alça (1 entrada, 2 saída) do contorno escolhido,
    /// de `from` a `to` em px da composição: o motor leva os dois ao plano da camada (3D: raio × plano)
    /// e aplica a regra do Editar pontos. Par do `dragVectorPathOnStage` do EditorStore.kt.
    @discardableResult
    func dragVectorPathOnStage(kind: UInt32, points: [Int], from: SIMD2<Float>, to: SIMD2<Float>, locks: UInt32, continuing: Bool) -> Int32 {
        guard let id = primarySelection else { return -1 }
        if status.playing != 0 { playPause() }
        let r = engine.dragVectorPathOnStage(id, group: vectorGroup, path: vectorPath, kind: kind, points: points.map { NSNumber(value: $0) },
                                             fromX: from.x, fromY: from.y, toX: to.x, toY: to.y, locks: locks, continuing: continuing)
        contentRevision &+= 1
        if continuing { refreshSelectedLayer(); invalidatePreview() } else { refreshModel(force: true) }
        return r
    }

    /// Pontos do contorno escolhido no palco (Engine::vector_path_stage_points).
    func vectorStagePoints() -> [Float] {
        guard let id = primarySelection else { return [] }
        return engine.vectorPathStagePoints(id, group: vectorGroup, path: vectorPath).map(\.floatValue)
    }

    /// Camada 3D de lado para a câmera: o dedo não acha o plano (aviso uma vez por arrasto).
    func warnVectorPlaneEdgeOn() { toast = AureaText.t("om_pts_3d_edge") }

    /// Troca o contorno do Editar pontos (mesmo grupo).
    func chooseContour(_ index: Int) {
        vectorPath = UInt32(max(0, index))
        contentRevision &+= 1
    }

    /// Alça de largura da caixa de texto (dx, dy em px da composição): a regra por alinhamento é do motor.
    func dragTextBoxWidth(dx: Float, dy: Float, continuing: Bool) {
        guard let id = primarySelection, engine.dragTextBoxWidth(id, dx: dx, dy: dy, continuing: continuing) else { return }
        if continuing { refreshSelectedLayer(); invalidatePreview() } else { refreshModel(force: true) }
    }
    @Published var presetDialog: PresetDialogRequest?
    @Published var curveReturnPanel: PanelKind = .none
    @Published var stageManipulating = false
    @Published var gizmoLocalSpace = false
    /// Ferramenta das alças do gizmo 3D (GIZMO_* do EditorStore): 0 mover,
    /// 1 girar (Rotação X/Y/Z), 2 escala (Escala X/Y/Z; o centro = uniforme).
    @Published var gizmoTool = 0
    /// Girar/escala editam os eixos da PRÓPRIA camada: o gizmo mostra os locais.
    var gizmoAxesLocal: Bool { gizmoLocalSpace || gizmoTool != 0 }
    func cycleGizmoTool() { gizmoTool = (gizmoTool + 1) % 3 }
    /// 1.2.0: no palco comum a aba do Transformar (`transformTab`: 1 Escala, 2 Girar)
    /// escolhe a ferramenta do gizmo 3D. Par do EditorStore.followTransformTab.
    func followTransformTab(_ tab: Int) {
        guard !sceneEditor else { return }
        let tool = tab == 2 ? 1 : tab == 1 ? 2 : 0
        if gizmoTool != tool { gizmoTool = tool }
    }
    /// Efeitos que o painel já mostrou, por camada (EffectsView revela o novo).
    var seenEffectIds: [Int64: Set<UInt32>] = [:]
    @Published var toast: String?
    /// 0.5.4: um recurso pago (texto 3D) pedido sem o acesso: o editor mostra HyperLockedSheet.
    @Published var hyperLockedPrompt = false
    /// 1.0.2: opção paga (Retime óptico › Neural (IA)) pedida sem o AureaHyper: o paywall do AureaHyper.
    /// Par de EditorStore.hyperOptionPrompt.
    @Published var hyperOptionPrompt = false
    /// 1.1.1: o efeito pago pedido sem o acesso (Area Deep Light). Par de EditorStore.hyperEffectPrompt.
    @Published var hyperEffectPrompt: PaidItem?
    var hyperOptionSubscriptionOnly = false

    func requireHyperSubscription() -> Bool {
        if HyperEntitlements.shared.accessFor(nil, subscriptionOnly: true) == .unlocked { return true }
        hyperOptionSubscriptionOnly = true
        hyperOptionPrompt = true
        return false
    }
    /// Ação do aviso ("Desfazer"), quando há; some junto com ele. Qualquer
    /// comando novo (`mutate`, `commitPendingCommands`, `beginGesture`) a tira:
    /// o passo desfeito tem de ser o que o aviso anuncia (EditorStore.kt).
    @Published var toastAction: ToastActionItem?

    /// Aviso com UMA ação; tocar roda uma vez e fecha o aviso.
    func runToastAction() {
        guard let action = toastAction else { return }
        toastAction = nil
        toast = nil
        action.run()
    }

    /// Deslizar o cartão de efeito para a esquerda: apaga (um passo) e oferece
    /// "Desfazer" no aviso — paridade com `EditorStore.removeEffectWithUndo`.
    func removeEffectWithUndo(_ effectId: UInt32) {
        guard let layer = primarySelection, selectedLayer?.locked != true else { return }
        // 1.1.6: o Camera Tracker / Motion Tracker sai com a análise guardada (regra
        // do motor no EffectRemove); a câmera, os nulos e o que já foi aplicado ficam.
        let type = effects.first(where: { $0.effectId == effectId })?.typeId
        let camera = type == FxEffectTool.cameraTrack.typeId
        let tracker = camera || type == FxEffectTool.tracking.typeId
        mutate { $0.removeEffect(effectId, fromLayer: layer) }
        refreshSelectedLayer()
        if tracker {
            if pointPick != nil { cancelMotionPick() }
            if camera { cameraFeatures = []; cameraTarget = []; cameraSelectedCount = 0 }
            refreshMotionStatus()
        }
        toast = AureaText.t(tracker ? "trk_tracker_deleted" : "fxui_effect_deleted")
        toastAction = ToastActionItem(label: AureaText.t("common_undo")) { [weak self] in
            guard let self, self.primarySelection == layer else { return }
            self.undo()
        }
    }

    // Omega efeitos (área 07, P0-5): menu ⋮ do efeito. Par do EditorStore.kt
    // (`duplicateEffect`, `pasteEffectSettings`, `clipboardEffectType`).
    /// Duplica o efeito no FIM da pilha (um desfazer) e avisa; devolve o id novo.
    @discardableResult
    func duplicateEffect(_ effectId: UInt32) -> UInt32? {
        guard let layer = primarySelection, selectedLayer?.locked != true else { return nil }
        let id = engine.duplicateEffect(effectId, inLayer: layer)
        refreshSelectedLayer()
        guard id >= 0 else { return nil }
        toast = AureaText.t("om_fx_effect_duplicated")
        return UInt32(id)
    }
    /// Cola as configurações do efeito copiado (mesmo tipo) neste efeito; um desfazer.
    @discardableResult
    func pasteEffectSettings(_ effectId: UInt32) -> Bool {
        guard let layer = primarySelection, selectedLayer?.locked != true else { return false }
        let ok = engine.pasteEffectSettings(effectId, inLayer: layer)
        refreshSelectedLayer()
        if let selected = selectedEffectId { loadParams(layerId: layer, effectId: selected) }
        if ok { toast = AureaText.t("om_fx_settings_pasted") }
        return ok
    }
    /// Tipo do efeito na área de transferência quando ela guarda UM só (0 = vazia ou vários).
    var clipboardEffectType: UInt32 { engine.clipboardEffectType }

    // --- Modelo em memória (o que a timeline e os painéis desenham) ---------
    /// Só muda quando algum dado usado nas fileiras da timeline muda.
    private(set) var timelineRowsRevision: UInt64 = 0
    private(set) var timelineLayerIDs: [Int64] = []
    @Published private(set) var layers: [LayerItem] = [] {
        didSet {
            timelineRowsRevision &+= 1
            timelineLayerIDs = layers.map(\.id)
            if Self.layerA11yChanged(oldValue, layers) { layerA11yRevision &+= 1 }
        }
    }
    /// Otimização geral: muda só quando o que os filhos de acessibilidade da timeline
    /// dizem por camada muda (ordem, nome, visível, recorte). A timeline refaz esses
    /// filhos por esta revisão e pela seleção, não a cada publicação do modelo.
    private(set) var layerA11yRevision: UInt64 = 0
    private static func layerA11yChanged(_ old: [LayerItem], _ new: [LayerItem]) -> Bool {
        guard old.count == new.count else { return true }
        for (a, b) in zip(old, new) where a.id != b.id || a.name != b.name || a.visible != b.visible || a.clipToBelow != b.clipToBelow {
            return true
        }
        return false
    }
    @Published private(set) var captionTracks: [NativeCaptionTrack] = []
    /// 0.5.3: os blocos escolhidos na aba Legendas (a aba Estilo aplica neles e a timeline os marca).
    @Published var captionSelection: Set<Int64> = []
    @Published private(set) var keyframes: [Int64: [KeyframeItem]] = [:] {
        didSet { timelineRowsRevision &+= 1 }
    }
    /// Otimização geral: as leituras em bytes crus das camadas e dos keyframes
    /// (buffers reaproveitados entre as revisões; ver `refreshModel`).
    private let layerRowSnapshot = LayerRowSnapshot()
    private let keyframeSnapshot = KeyframeSnapshot()
    @Published private(set) var selection: Set<Int64> = []
    @Published private(set) var composition: [String: Any] = [:]
    @Published private(set) var effectCatalog: [EffectCatalogItem] = []
    @Published private(set) var effects: [EffectItem] = []
    @Published private(set) var effectParams: [EffectParamItem] = []
    // Omega aparência (área 05) — os métodos estão em AppearanceModel.swift.
    /// Decorações de Borda e sombra da camada escolhida (bordas na ordem, depois a sombra).
    @Published private(set) var decorations: [EffectItem] = []
    /// Preenchimento da forma no cabeçote (24 valores; Engine::query_shape_fill). Vazio fora de forma SDF.
    @Published private(set) var shapeFill: [Float] = []
    /// Linhas-guia do ímã no palco (px da composição).
    @Published var snapGuideX: Float?
    @Published var snapGuideY: Float?
    /// Conta-gotas ao vivo no palco (P1-1).
    @Published var eyedropper: EyedropperRequest?
    /// Trajetória da posição no palco (P1-3), ligada pelo painel Mover.
    @Published var showMotionPath = false
    /// 1.1.1 Motion Sculpt: a sessão aberta (MotionSculptModel.swift) e o contador que redesenha o palco.
    @Published var sculpt: SculptState? = nil
    @Published var sculptRevision = 0
    /// Releitura do preenchimento (chamada por refreshSelectedLayer).
    func refreshShapeFill(_ layerId: Int64?) {
        let next: [Float]
        if let layerId, selectedLayer?.kind == 5 { next = engine.shapeFill(layerId).map(\.floatValue) } else { next = [] }
        if next != shapeFill { shapeFill = next }
    }
    /// Detalhe da camada escolhida (transform avaliado no playhead).
    @Published private(set) var detail: [String: Any] = [:]
    @Published private(set) var masks: [MaskItem] = []
    @Published private(set) var maskPinState = -1
    @Published private(set) var maskAffine: [Float] = [1, 0, 0, 1, 0, 0]
    /// Linha de perspectiva da matriz da máscara: (0, 0, 1) em 2D (ver Engine::query_masks).
    @Published private(set) var maskPerspective: [Float] = [0, 0, 1]
    @Published var selectedMask: UInt32?
    @Published var maskDrawing = false
    // Cache de `poseSideBones` (extensão não guarda propriedade).
    private var poseSideKey = 0
    private var poseSideCache: [Bool] = []
    @Published var selectedMaskPoint: Int?
    /// Camadas em que a ferramenta-efeito Máscara foi posta (catálogo, busca). O
    /// cartão "Máscara" da pilha fica nelas mesmo vazio — sem caminho escolhido —
    /// até o 🗑 do cartão; antes ele só existia com uma máscara pronta e sumia ao
    /// fechar o painel. Vale para o projeto aberto (paridade EditorStore.maskToolLayers).
    @Published private(set) var maskToolLayers: Set<Int64> = []
    func addMaskTool() { if let id = primarySelection, !maskToolLayers.contains(id) { maskToolLayers.insert(id) } }
    func dropMaskTool(_ layer: Int64) { if maskToolLayers.contains(layer) { maskToolLayers.remove(layer) } }

    // --- Export -------------------------------------------------------------
    @Published var exportOptions = ExportOptions()
    @Published private(set) var exportProgress: [String: Any] = [:]
    @Published private(set) var preRenderPreparing = false
    @Published private(set) var preRenderProgress = PreRenderState()
    private var preRenderStartup: PreRenderStartupRequest?
    private var preRenderCancelled = false
    // --- Pre Render & Pre Export (1.0.2; PreRenderPanelView.swift) --------------
    /// O painel aberto: o laço de status lê o trecho e o "cabe" a 5 Hz.
    @Published var preRenderPanelOpen = false
    // --- Edição automática (1.0.8; AutoEditView.swift, regras no motor: Engine::auto_edit) ---
    /// Camada de vídeo com a folha da edição automática aberta (nil = fechada).
    @Published var autoEditTarget: Int64?
    @Published var areaDeepLightTarget: LayerRef?
    var areaDeepLightAfterCatalog: LayerRef?
    /// AureaEnchance Image 1.0 (ImageEnhanceView.swift); par de EditorStore.imageEnhance.
    @Published var imageEnhanceTarget: LayerRef?
    /// 1.1.6 Cena 3D (IA) (DepthSceneView.swift); par de EditorStore.depthScene.
    @Published var depthSceneTarget: LayerRef?
    var depthSceneAfterCatalog: LayerRef?
    /// Opções, transcrição e progresso da edição automática (o par do AutoEditState do Android).
    let autoEdit = AutoEditState()
    /// 1.2.0 Biblioteca de edits (AutoEditView.swift, motor: Engine::lyric_edit): a
    /// música com a folha aberta (nil = fechada) e o estado (par de EditorStore.lyricEdits).
    @Published var lyricEditTarget: Int64?
    let lyricEdits = LyricEditState()
    /// Aurea Live2D (CharacterPanelView.swift): a cópia do vídeo em curso e o contador que relê o personagem.
    let characterCopy = CharacterCopyState()
    /// "Corrigir partes" (CharacterPartsView.swift).
    let characterParts = CharacterPartsState()
    /// "Animar sozinho" ao criar: ligado, o personagem nasce piscando e respirando; desligado, parado. Fica lembrado.
    @Published var characterAlive = UserDefaults.standard.object(forKey: "aurea.live2d.animar_sozinho") as? Bool ?? true {
        didSet { UserDefaults.standard.set(characterAlive, forKey: "aurea.live2d.animar_sozinho") }
    }
    @Published var characterRevision = 0
    @Published private(set) var preRenderRange = PreRenderRangeState()
    /// 1 Inteira, 2, 4, 8 (divisor da composição).
    @Published private(set) var preRenderQuality = 2
    /// 0 PreRender, 1 pré-export (muda a conta do "cabe").
    @Published private(set) var preRenderMode = 0
    @Published private(set) var preRenderFits: [Int: PreRenderFitState] = [:]
    @Published private(set) var preExport = PreExportState()
    @Published private(set) var preExportPreparing = false
    /// Trechos que edições desatualizaram ([de, até) em quadros): PreRender + pré-export.
    @Published private(set) var preRenderStale: [Range<Int64>] = []
    /// O MP4 do pré-export tocando no player, ou nil.
    @Published var preExportWatching: String?
    private var preExportFailedShown = 0
    @Published private(set) var exporting = false {
        // A marca de "export em andamento" só sobra se o app morrer no meio
        // (jetsam do iOS, crash): ver previousExportDied.
        didSet {
            if !exporting { UserDefaults.standard.removeObject(forKey: Self.exportInFlightKey) }
            // 0.3.2: o bloqueio automático da tela encerrava exports longos
            // (o iOS suspende o app e o motor cancela). Tela acesa durante o
            // export; o Android já fazia isso (FLAG_KEEP_SCREEN_ON).
            if exporting != oldValue { UIApplication.shared.isIdleTimerDisabled = exporting }
            // 18/11/2026: iOS 26+ — o export de vídeo pede ao sistema para
            // continuar em segundo plano (BGContinuedProcessingTask, com GPU
            // quando o aparelho e o app têm). Sem isso, a ida ao segundo plano
            // pausa e o export continua do último GOP ao voltar (como antes).
            if exporting != oldValue {
                if exporting { exportBackgroundRun.begin(title: AureaText.t("ios_export_background_title")) }
                else {
                    exportBackgroundRun.end(success: !exportCancelled)
                    finishBackgroundExportRun()
                }
            }
        }
    }
    /// Pedido ao sistema para o export seguir em segundo plano (iOS 26+).
    private let exportBackgroundRun = ExportBackgroundRun()
    /// O app foi para o segundo plano com o export seguindo (sem pausa nem suspensão).
    private var exportRunningInBackground = false
    /// Este export começou mais leve porque o app fechou no meio do anterior.
    @Published private(set) var exportLighterAfterClose = false
    /// 0.3.2 (CheckpointManager do motor): o iOS não deixa a GPU trabalhar em
    /// segundo plano, então sair do app PAUSA o export de vídeo — a suspensão
    /// do motor guarda o checkpoint (não é um cancelamento) — e, ao voltar, o
    /// MESMO export (mesma saída, opções e degrau) é refeito e continua dali.
    private var exportPausedForBackground = false
    /// A pausa pegou a partida (o "Preparando"): não há sessão do motor a conferir.
    private var exportPausedInStartup = false
    /// O app está em segundo plano (a partida pausada só recomeça na frente).
    private var appInBackground = false
    /// Esta tentativa continuou um checkpoint a partir deste percentual (-1 =
    /// começou do zero); a tela mostra "Continuando de onde parou (N%)".
    @Published private(set) var exportResumedFromPercent = -1
    /// Engine::kExportResumed / kExportResumable (AureaExportFlags).
    nonisolated static let exportFlagResumed: UInt32 = AureaExportFlag.resumed.rawValue
    nonisolated static let exportFlagResumable: UInt32 = AureaExportFlag.resumable.rawValue
    private var exportDeathChecked = false
    nonisolated static let exportInFlightKey = "aurea.export.inFlight"
    /// 0.5.3 (P1-6 / R-33): o valor da marca enquanto o export está PAUSADO
    /// pela ida ao segundo plano (rodando = o `true` de sempre, lido como 1).
    /// O iOS recolher o app suspenso com o export pausado não é a morte por
    /// memória que faz o próximo export começar mais leve.
    nonisolated static let exportInFlightPaused = 2
    /// A marca que o processo anterior deixou (0 = nenhuma). Lida e apagada uma
    /// vez por execução.
    nonisolated private static let previousExportMark: Int = {
        let mark = UserDefaults.standard.integer(forKey: exportInFlightKey)
        UserDefaults.standard.removeObject(forKey: exportInFlightKey)
        return mark
    }()
    /// 0.3.0: o processo anterior morreu no meio de um export de vídeo (iPhone
    /// 11/XR com Roto Brush, BCC Glitch, Ball Action: o iOS mata o app por
    /// memória e a escada nunca sabia). 0.5.3: só com o export rodando — a
    /// marca "pausado" não conta como morte.
    private static let previousExportDied: Bool = previousExportMark != 0 && previousExportMark != exportInFlightPaused
    /// 0.5.3: o processo anterior acabou com o export pausado em segundo plano.
    /// Não é morte por memória (nada de começar mais leve), mas o checkpoint da
    /// pausa pode estar lá: a partida ainda pergunta por ele.
    private static let previousExportPaused: Bool = previousExportMark == exportInFlightPaused
    @Published private(set) var exportPreparing = false
    @Published private(set) var exportedURL: URL?
    @Published private(set) var exportMessage: String?
    @Published private(set) var exportCancelled = false
    /// A tela desistiu de um export sem progresso por minutos (ExportStallWatch).
    @Published private(set) var exportStalled = false
    @Published private(set) var exportPublishing = false
    @Published private(set) var exportSavedToPhotos = false
    /// Formato do export em andamento ou do último pronto (título e "Abrir").
    @Published private(set) var exportedKind: ExportKind = .video
    func openExport() {
        if !exporting { exportedURL = nil; exportMessage = nil; exportCancelled = false; exportProgress = [:] }
        showExport = true
    }

    func openCurve(property: UInt32, effect: UInt32 = UInt32.max, param: UInt32 = 0, time: Int32? = nil) {
        if panel != .curve {
            curveReturnPanel = panel
            effectCurveEditor = panel == .effects && (property == 30 || property == 31)
                && canEditTimelineKeyframe(primarySelection ?? 0, property: property, effectId: effect)
                ? timelineEffectEditor : nil
        }
        curveProperty = property; curveEffect = effect; curveParam = param; curveSelectedTime = time
        openPanel(property == 44 ? .effects : .curve)
    }
    private var pendingExportURL: URL?
    private var pendingExportOptions: ExportOptions?
    private var exportStartup: ExportStartupRequest?
    private var exportBackgroundSavePending = false
    /// A última rede contra o export parado (ExportStallWatch) e o modo de
    /// segurança do vídeo em andamento (export/ExportWatchdog.hpp).
    private var exportWatch = ExportStallWatch()
    /// 0.5.3 (diagnóstico local): degraus que falharam e pausas deste export.
    private var exportReportLog = ExportReportLog()
    /// O degrau da escada de tentativas em uso (export/ExportAttempts.hpp; 0 = o pedido).
    private var exportSafeMode: UInt32 = 0
    /// 0.4.5: o degrau em que o último export de vídeo parou (só leitura, para a
    /// falha da tela Exportar dizer que a escada já foi tentada).
    var exportAttemptLevel: UInt32 { exportSafeMode }
    /// Lado menor do vídeo quando a escada exportou abaixo do pedido (0 = o pedido).
    private var exportReducedSide: UInt32 = 0
    /// Taxa do vídeo quando a escada a limitou abaixo do pedido (0 = a pedida).
    private var exportReducedFps = 0
    private let mediaQueue = DispatchQueue(label: "com.aurea.media-import", qos: .userInitiated)
    private let autosaveQueue = DispatchQueue(label: "com.aurea.autosave", qos: .utility)
    private let lifecycleQueue = DispatchQueue(label: "com.aurea.lifecycle", qos: .userInitiated)
    private var stopping = false
    private var restartAfterStop = false
    /// Capa da Home atrasada em relação ao `.aurea` (o autosave não a grava).
    private var homeCardStale = false
    private var lastAutosaveActivity = ProcessInfo.processInfo.systemUptime
    private var autosaveRetryAfter = 0.0
    private var unsavedSince = 0.0
    private var autosaving = false
    private var autosaveFailureShown = false

    // --- Ajustes ------------------------------------------------------------
    @Published var language: AureaLanguage = .systemDefault {
        didSet {
            AureaText.language = language
            UserDefaults.standard.set(language.rawValue, forKey: "aurea.language")
            syncDefaultNames()
        }
    }
    @Published var showPerf = false
    /// Tema escolhido nos Ajustes. É a identidade da raiz: trocar reconstrói
    /// as telas com a paleta nova, na hora (as cores são lidas ao desenhar).
    @Published private(set) var themeId: String = AureaTheme.palette.id
    /// F13: sobe quando um tema próprio em uso é editado (mesmo id, cores novas):
    /// junto com `themeId`, é a identidade da raiz (`themeIdentity`).
    @Published private(set) var themeRevision = 0
    var themeIdentity: String { "\(themeId)#\(themeRevision)" }
    /// `force`: reaplica mesmo com o id igual (tema próprio editado).
    func setTheme(_ id: String, force: Bool = false) {
        // F13: "custom:<id>" é um tema próprio (CustomThemes.swift); o resto, um tema pronto.
        let custom = CustomThemeStore.shared.find(id)
        let palette = custom?.palette() ?? AureaPalette.of(id)
        guard force || palette.id != themeId else { return }
        AureaTheme.palette = palette
        AureaBackdrop.shared.show(custom)
        UserDefaults.standard.set(palette.id, forKey: "aurea.theme")
        themeId = palette.id
        if force { themeRevision += 1 }
    }

    enum Screen { case home, editor, hyper }
    /// `filters`/`adjust` (0.3.0): as telas próprias do modo de edição (EditModeView.swift).
    enum PanelKind { case none, dock, transform, text, effects, layer3D, exportPanel, appearance, speed, clipEdit, audio, shape, shapeEdit, mask, textAnimation, curve, presets, particles, tracking, cameraTracking, captions, vector, filters, adjust,
        // Omega aparência (área 05): Borda e sombra e Opções da câmera.
        borderShadow, camera,
        // Omega conteúdo (área 06): o editor de desenho e o Editar pontos.
        drawing, editPoints,
        // Funções do AUREA (13/11/2026): chaves da camada e 3D da camada, abertos pelo
        // navegador de Efeitos (par de EditorPanel.LayerOptions / .Layer3D do Android).
        layerOptions, layer3DFunctions,
        // F4: Layout do texto (espaçamento, caixa, caminho, dinâmico).
        textLayout,
        // F3: Animação (camada · texto · prontas · explodir).
        animation,
        // 1.1.1: Motion Sculpt (par de EditorPanel.MotionSculpt).
        motionSculpt,
        // Aurea Live2D (par de EditorPanel.Character).
        character,
        // 20/12/2026: criador de ossos 2D (par de EditorPanel.Bones; BonesPanel.swift).
        bones,
        // 01/2027: a ficha de campos do modelo (par de EditorPanel.Mockup; Mockups.swift).
        mockup }
    @Published var curveProperty: UInt32 = 0
    @Published var timelineFocus: [TimelineTrack]? = nil
    /// Keyframes escolhidos na timeline (várias trilhas de UMA camada; ações em
    /// TimelineModel.swift). nil = barra de ações fechada.
    @Published var timelineKeySelection: TimelineKeySelection? = nil {
        didSet { if (oldValue == nil) != (timelineKeySelection == nil) { refreshKeyClipboard() } }
    }
    /// Otimização geral: há keyframes copiados (bit 8 do `clipboardState`) para o
    /// "Colar" da barra de keyframes. A barra lia o motor (com o lock do modelo)
    /// dentro do `body`; agora lê isto, relido com a barra aberta (`refreshStatus`)
    /// e logo depois de copiar.
    @Published private(set) var keyClipboardReady = false
    func refreshKeyClipboard() {
        guard timelineKeySelection != nil, started, !openingProject else { return }
        let ready = engine.clipboardState & 8 != 0
        if ready != keyClipboardReady { keyClipboardReady = ready }
    }
    /// Modo "Selecionar": tocar num losango soma/tira em vez de trocar.
    @Published var timelineKeySelectMode = false
    /// Modo "Selecionar várias camadas" (do app antigo): tocar num clipe da
    /// timeline soma/tira da seleção; a timeline fica inteira. Par do
    /// `layerSelectMode` do EditorStore.kt.
    @Published private(set) var timelineLayerSelectMode = false
    private var pendingPlayhead: Int64?
    private var pendingPlayheadUntil: TimeInterval = 0
    /// 0.3.6 (keys, item 4): pausou vindo da reprodução e o `status.playhead`
    /// ainda é o da leitura de antes (o laço lê a 5 Hz: vem quadros atrás). Corte
    /// e aparar "no cabeçote" usam então o quadro do motor (`kEditAtPlayhead`).
    /// Some na primeira leitura do motor já parado.
    private var playheadStaleAfterPause = false
    /// Tocando (ou recém-pausado): o cabeçote lido aqui está atrasado.
    var playheadIsStale: Bool { status.playing != 0 || playheadStaleAfterPause }
    /// Dividir tocando: quadros de atraso do cabeçote lido aqui que ainda contam (o motor decide).
    static let liveSplitSlack: Int64 = 8
    enum ProjectSort: String, CaseIterable, Identifiable {
        case recent, name, longest, size
        var id: String { rawValue }
        var label: String {
            switch self {
            case .recent: return AureaText.t("home_sort_recent")
            case .name: return AureaText.t("home_sort_name")
            case .longest: return AureaText.t("home_sort_longest")
            case .size: return AureaText.t("home_sort_size")
            }
        }
    }

    private var statusTimer: Timer?
    let playheadClock = PlayheadClock()
    private var playheadLink: CADisplayLink?
    private var memoryWarningObserver: NSObjectProtocol?
    private var thermalObserver: NSObjectProtocol?
    @Published private(set) var memoryCacheEpoch: UInt64 = 0
    private var memoryCheckAt: TimeInterval = 0
    private var memoryTrimAt: TimeInterval = -.infinity
    private var memoryTrimPending = false
    private var memoryTrimLevel: Int32 = 0
    private var memoryTrimRequestedLevel: Int32 = 0
    private var memoryPressureLimited = false
    var thumbnailWorkAllowed: Bool { !memoryPressureLimited }
    private var lastRevision: UInt32 = 0
    private var lastThumbGeneration: UInt32 = 0
    private var lastEnginePlayhead: Int64 = .min
    private var lastLayerSignature: String = ""

    // =========================================================================
    // Ciclo de vida
    // =========================================================================
    init() {
        AureaPaths.ensureDirectories()
        if let stored = UserDefaults.standard.string(forKey: "aurea.language"),
           let parsed = AureaLanguage(rawValue: stored) {
            language = parsed
            AureaText.language = parsed
        }
        HyperPlatform.install()
        engine = AureaEngine(cacheDirectory: AureaPaths.caches.path,
                             documentsDirectory: AureaPaths.documents.path)
        device = MTLCreateSystemDefaultDevice()
        // HomeLibrary already loads the Home list off the main thread. The editor's
        // project picker refreshes its own list when opened.
        syncDefaultNames()
    }

    /// Nomes que o motor dá às camadas novas, no idioma do app (ordem de aurea/DefaultNames.hpp).
    func syncDefaultNames() {
        engine.setDefaultNames(["target_text", "pn_text3d_title", "panel_particulas", "particular_title", "panel_legendas",
                                "panel_rastreio", "layer_tracked_camera", "sh_add_tab_draw", "layer_freehand", "scene_floor",
                                "sh_dock_mask", "tx_tab_animator", "panel_caminho", "panel_traco", "panel_contorno",
                                "marker_frame", "editor_grupo", "panel_retangulo", "panel_elipse", "editor_poligono",
                                "editor_estrela", "sh_add_null", "sh_add_null_3d", "panel_camera_3d", "target_precomp",
                                "scene_light_directional", "scene_light_point", "scene_light_spot", "scene_light_ambient",
                                "scene_flare3d",
                                // 05/12/2026: camada vetorial e as formas de add_shape, na ordem dos presets
                                // 0..34 (DefaultNames.hpp) — a forma nova nascia "Quadrado" com o app em inglês.
                                "layer_vector_drawing", "sh_add_tab_vector",
                                "sh_shape_circle", "layer_shape_rounded_square", "sh_shape_cross", "sh_shape_ring",
                                "sh_shape_triangle", "sh_shape_slice", "mask_hexagon", "sh_shape_flower",
                                "sh_shape_arrow", "mask_hexagon", "sh_shape_square", "editor_estrela",
                                "sh_shape_capsule", "layer_shape_rounded_rect", "layer_shape_right_triangle",
                                "sh_shape_octagon", "sh_shape_pentagon", "sh_shape_trapezoid",
                                "sh_shape_parallelogram", "sh_shape_star4", "sh_shape_star6", "sh_shape_gear",
                                "sh_shape_double_arrow", "sh_shape_burst", "sh_shape_line", "sh_shape_diamond",
                                "sh_shape_heart", "sh_shape_seal", "sh_shape_arc", "sh_shape_bubble",
                                "sh_shape_bolt", "sh_shape_wave", "sh_shape_blob", "sh_shape_moon",
                                "sh_shape_teardrop"].map { AureaText.t($0) })
    }

    /// Sobe o motor. Chamado quando a janela aparece (e de novo ao voltar do
    /// segundo plano, se por algum motivo ele não estiver de pé).
#if DEBUG
    private var parityPrepared = false
    @Published var parityHomePaywall = false
    /// CI only: create an actual core project and open the requested UI state.
    /// Release IPAs do not contain this entry point or fixture setup.
    func prepareParityCapture() {
        guard !parityPrepared, let scene = ProcessInfo.processInfo.environment["AUREA_PARITY_SCENE"] else { return }
        parityPrepared = true
        Task { @MainActor in
            language = .en
            var reopenedEditedProject = false
            var exportProbe: [String: Any] = [:]
            var precompProbe: [String: Any] = [:]
            var particleProbe: [String: Any] = [:]
            var faceProbe: [String: Any] = [:]
            var homeScrollProbe: [String: Any] = [:]
            var hdriProbe: [String: Any] = [:]
            var projectProbe: [String: Any] = [:]
            if scene == "paywall" {
                // A folha de assinaturas para a revisão da App Store. Abre na Home e não
                // depende do Metal: no simulador do CI o motor às vezes não sobe.
                language = .pt
                HyperEntitlements.shared.prepareParityPaywall()
                parityHomePaywall = true
            } else if scene == "home-scroll", started {
                homeScrollProbe = await prepareParityHomeScroll()
            } else if scene == "android-hdri", started {
                hdriProbe = await prepareParityHDRI()
            } else if scene == "export-render", started {
                // Viewport checks need the production MTKView attached. Creating
                // the fixture through the model opens the editor before the
                // probe replaces its core compositions; Home has no surface.
                _ = newProject(width: 1920, height: 1080, fps: 30, title: "Parity viewport")
                exportProbe = await ParityExportProbe.run(engine: engine, documents: AureaPaths.documents, model: self)
                refreshModel(force: true); enterEditor()
                if let id = layers.first?.id { select(layerId: id, additive: false); panel = .effects }
            } else if scene == "manual-android-project", started {
                // The binary project is produced by the Android instrumented
                // editing workflow. Do not reconstruct its layers on iOS.
                let url = AureaPaths.documents.appendingPathComponent("manual-editing.aurea")
                if engine.loadProject(url.path) {
                    projectURL = url; projectName = "Manual editing acceptance"
                    refreshModel(force:true); enterEditor(); seek(toFrame:0); setLooping(false)
                    if let id = layers.first(where: { $0.name == "Clip 1" })?.id {
                        select(layerId:id,additive:false); panel = .dock
                    }
                }
            } else if scene.hasPrefix("raw-"), started {
                let name = String(scene.dropFirst(4))
                let fps: Double = name.contains("60") || name.contains("vfr") ? 60 : 30
                let movie = AureaPaths.documents.appendingPathComponent(name + ".mp4")
                if FileManager.default.fileExists(atPath: movie.path),
                   newProject(width: 1920, height: 1080, fps: fps, title: "RAW playback test") {
                    let layer = engine.importVideo(movie.path, name: name)
                    if layer >= 0 {
                        refreshModel(force: true); enterEditor(); select(layerId: layer, additive: false)
                        panel = .dock; seek(toFrame: 0); setLooping(true); toggleRawPlayback()
                    }
                }
            } else if ["video-move", "playback-stress", "clip-edit", "video-text-export"].contains(scene), started {
                // Reuse the real H.264 export fixture, then import through the
                // production decoder. The UI test operates only the visible dock.
                _ = newProject(width: 1920, height: 1080, fps: 30, title: "Parity viewport")
                exportProbe = await ParityExportProbe.run(engine: engine, documents: AureaPaths.documents)
                if exportProbe["passed"] as? Bool == true,
                   let movie = exportProbe["movieFile"] as? String,
                   newProject(width: scene == "video-text-export" ? 1920 : 640,
                              height: scene == "video-text-export" ? 1080 : 360,
                              fps: 30, title: "Video dock move") {
                    let layer = engine.importVideo(AureaPaths.documents.appendingPathComponent(movie).path, name: "Dock move video")
                    if layer >= 0 {
                        if let compositionID = (engine.composition()?[AureaCompositionId] as? NSNumber)?.uint64Value {
                            engine.setComposition(compositionID, duration: ["playback-stress", "video-text-export"].contains(scene) ? 30 : 180)
                        }
                        if scene == "clip-edit" {
                            engine.setLayer(layer, startFrame: 0, endFrame: 15, offsetFrames: 5, setOffset: true)
                        }
                        refreshModel(force: true); enterEditor(); select(layerId: layer, additive: false)
                        panel = .dock; seek(toFrame: scene == "video-move" ? 60 : 0)
                        if scene == "video-text-export" {
                            let text = engine.addText("AUREA VIDEO WITH TEXT")
                            if text >= 0 {
                                engine.setLayer(text, startFrame: 0, endFrame: 30, offsetFrames: 0, setOffset: true)
                                refreshModel(force: true); select(layerId: text, additive: false); panel = .none
                            }
                        }
                        if scene == "playback-stress" {
                            _ = engine.addText("Texto durante reprodução")
                            _ = engine.createCaptions(layer, words: [["word": "Legenda", "start": 0.0, "end": 0.9]], options: [:])
                            refreshModel(force: true); select(layerId: layer, additive: false)
                            setLooping(true)
                        }
                        _ = saveProject(writeThumbnail: false)
                    }
                }
            } else if ["metal-face-culling", "metal-face-control"].contains(scene), started {
                faceProbe = prepareParityFaces(scene: scene)
            } else if ["android-precomp", "android-precomp-inside"].contains(scene), started {
                let url = AureaPaths.documents.appendingPathComponent("android-precomp.aurea")
                if engine.loadProject(url.path) {
                    projectURL = url; projectName = "Parity Precomp"; refreshModel(force: true); enterEditor()
                    precompProbe = ["loaded": true, "rootLayers": engine.layers()]
                    if let id = layers.first(where: { $0.kind == 12 })?.id {
                        select(layerId: id, additive: false); panel = .dock
                        // Save the root state before navigating into the real
                        // nested composition, so the exported fixture opens at root.
                        _ = saveProject(writeThumbnail: true)
                        if scene == "android-precomp-inside" {
                            openGroup(id); panel = .none
                            precompProbe["entered"] = engine.precompDepth == 1
                        }
                    }
                }
            } else if ["android-complex-3d", "android-complex-particles"].contains(scene), started {
                let url = AureaPaths.documents.appendingPathComponent("android-complex.aurea")
                if engine.loadProject(url.path) {
                    projectURL = url; projectName = "Parity Complex"; refreshModel(force: true); enterEditor()
                    seek(toFrame: 36)
                    let kind: UInt32 = scene == "android-complex-3d" ? 10 : 11
                    if let id = layers.first(where: { $0.kind == kind })?.id {
                        select(layerId: id, additive: false); panel = kind == 10 ? .layer3D : .particles
                        if kind == 11 { particleProbe = await captureParityParticles(layerId: id, scene: scene) }
                    }
                    _ = saveProject(writeThumbnail: true)
                }
            } else if ["android-project", "android-edited"].contains(scene), started {
                let url = AureaPaths.documents.appendingPathComponent("android-reference.aurea")
                if engine.loadProject(url.path) {
                    projectURL = url; projectName = "Project 1"; refreshModel(force: true); enterEditor()
                    if let id = layers.first?.id { select(layerId: id, additive: false); panel = .effects }
                    if scene == "android-edited" { editTransform(8, value: 15); editTransform(12, value: 0.75) }
                    _ = saveProject(writeThumbnail: true)
                    if scene == "android-edited" {
                        reopenedEditedProject = engine.loadProject(url.path)
                        refreshModel(force: true)
                        if let id = layers.first?.id { select(layerId: id, additive: false); panel = .effects }
                    }
                }
            } else if scene != "home", started {
                let fixtureTitle = scene == "project-roundtrip-v47"
                    ? "V47 UI roundtrip " + String((ProcessInfo.processInfo.environment["AUREA_UI_TEST_RUN_ID"] ?? UUID().uuidString).prefix(8))
                    : "Project 1"
                _ = newProject(width: 1920, height: 1080, fps: 30, title: fixtureTitle)
                if scene != "editor-empty" {
                    switch scene {
                    case "text-2d": addText(); textContentRequest = nil; panel = .text
                    case "text-3d": addText3D(content: AureaText.t("panel_texto"), depth: 0.25, gate: false); textContentRequest = nil; panel = .layer3D
                    case "text-edit-2d": addText()
                    case "text-edit-3d": addText3D(content: AureaText.t("panel_texto"), depth: 0.25, gate: false)
                    // Omega conteúdo (área 06): o editor de desenho e o Editar pontos.
                    case "content-drawing": startDrawing()
                    case "content-points": addVector(0)
                    case "curve-null": addNull(threeD: true); panel = .transform
                    case "transform-expression":
                        addText(); textContentRequest = nil
                        if let id = primarySelection {
                            let request = ExpressionRequest(layer: id, label: "Position",
                                tracks: [ExpressionTrack(property: 0), ExpressionTrack(property: 1)])
                            _ = engine.setExpressions(id, tracks: request.packedTracks, source: "[540, 515]")
                            refreshModel(force: true)
                        }
                        transformTab = 0; panel = .transform
                    case "rotation-isolation":
                        addNull(threeD: true)
                        if let id = primarySelection {
                            for property in UInt32(6)...UInt32(8) {
                                engine.insertKeyframe(forLayer: id, property: property, time: 0, value: 0)
                            }
                            engine.seek(toFrame: 15); refreshModel(force: true)
                        }
                        panel = .transform
                    case "curve-isolation":
                        addNull(threeD: true)
                        if let id = primarySelection {
                            for time in [Int32(0), Int32(30), Int32(60)] {
                                for property in UInt32(0)...UInt32(2) {
                                    engine.insertKeyframe(forLayer: id, property: property, time: time, value: Float(200 + time))
                                }
                            }
                            engine.seek(toFrame: 0); refreshModel(force: true)
                        }
                        panel = .transform
                    case "curve-isolation-2d":
                        // Nulo 2D: Posição X e Y são trilhas independentes (sem grupo XYZ).
                        addNull(threeD: false)
                        if let id = primarySelection {
                            for time in [Int32(0), Int32(30), Int32(60)] {
                                for property in UInt32(0)...UInt32(1) {
                                    engine.insertKeyframe(forLayer: id, property: property, time: time, value: Float(200 + time))
                                }
                            }
                            engine.seek(toFrame: 0); refreshModel(force: true)
                        }
                        panel = .transform
                    case "timeline-markers":
                        addNull(threeD: false)
                        for frame in [Int64(30), 60, 90] {
                            _ = engine.editMarker(from: -1, to: frame, color: 0xFFFF00FF, label: "Beat \(frame)")
                        }
                        refreshModel(force: true); refreshMarkers()
                        panel = .dock; seek(toFrame: 60)
                    case "timeline-keys":
                        // Posição X em 0 e 30; Escala X em 15 e 45 (seleção entre propriedades).
                        addNull(threeD: false)
                        if let id = primarySelection {
                            let keys: [(UInt32, Int32)] = [(0, 0), (0, 30), (3, 15), (3, 45)]
                            for (property, time) in keys {
                                engine.insertKeyframe(forLayer: id, property: property, time: time, value: Float(100 + time))
                            }
                            refreshModel(force: true)
                            // Camada só na timeline (sem doca): a timeline fica alta e as trilhas cabem.
                            select(layerId: id, additive: false, openOptions: false)
                            panel = .none
                            seek(toFrame: 30)
                        }
                    case "timeline-linked-scale":
                        addShape(1)
                        if let id = primarySelection {
                            engine.run { commands in
                                for time in [Int32(0), 30, 60] {
                                    commands.insertKeyframe(forLayer: id, property: 3, time: time, value: time == 30 ? 2 : 1)
                                    commands.insertKeyframe(forLayer: id, property: 4, time: time, value: time == 30 ? 4 : 2)
                                }
                                commands.seek(toFrame: 0)
                            }
                            scaleAxesLinked = true; snapping = false; refreshModel(force: true)
                            openCurve(property: 3, time: 0)
                        }
                    case "timeline-adjustment-keys":
                        addAdjustmentLayer()
                        if let id = primarySelection {
                            engine.setLayer(id, startFrame: 15, endFrame: 90, offsetFrames: 0, setOffset: true)
                            for key in ["aurea.blur.directional", "aurea.blur.box"] {
                                engine.addEffect(fxEffectTypeId(key), toLayer: id, at: UInt32.max)
                            }
                            commitPendingCommands()
                            refreshModel(force: true)
                            for (effect, time) in zip(effects, [Int32(10), 30]) {
                                engine.keyParameter(id, property: 31, effect: effect.effectId, param: 0, time: time, value: 10)
                            }
                            commitPendingCommands()
                            refreshModel(force: true)
                            panel = .dock
                            snapping = false
                            seek(toFrame: 35)
                        }
                    case "timeline-reorder":
                        for _ in 0..<8 { addShape(1) }
                    case "scene-keyframe":
                        // Nulo 3D com Posição animada no quadro 0, cabeçote no 30, já dentro da
                        // cena 3D: o teste arrasta o nulo e espera o keyframe do quadro 30.
                        addNull(threeD: true)
                        refreshModel(force: true)
                        if let id = primarySelection {
                            let position = StageGeom.floats(detail["position"])
                            for property in UInt32(0)...UInt32(2) where position.count == 3 {
                                engine.insertKeyframe(forLayer: id, property: property, time: 0, value: position[Int(property)])
                            }
                            engine.seek(toFrame: 30); refreshModel(force: true)
                        }
                        enterSceneEditor()
                    case "parent-new-null":
                        // Duas formas escolhidas juntas: o teste liga as duas a um nulo novo.
                        addShape(1); addShape(1)
                        refreshModel(force: true)
                        if let first = layers.first?.id, let last = layers.last?.id, first != last {
                            select(layerId: first, additive: false)
                            select(layerId: last, additive: true)
                        }
                    case "mask-animation":
                        addShape(1); addMask(0)
                        if let id = primarySelection, let mask = selectedMask {
                            _ = engine.toggleMaskParamKey(id, mask: mask, param: 2)
                            engine.run { $0.seek(toFrame: 30) }
                            _ = engine.setMaskParam(id, mask: mask, param: 2, value: 0.25)
                            engine.run { $0.seek(toFrame: 0) }
                            panel = .mask; refreshModel(force: true)
                        }
                    case "motion-blur-controls":
                        addShape(1)
                        if let id = primarySelection {
                            engine.run { $0.setMotionBlur(true, forLayer: id) }
                            _ = engine.setMotionBlurSettings(true, shutter: 181, phase: 45, samples: 16, adaptiveLimit: 128)
                            engine.setLayerMotionBlurLength(1.25, forLayer: id)
                            // F10: o obturador da composição mora em Ajustes do projeto › Prévia e render.
                            refreshModel(force: true); clearSelection(); projectSettingsTab = "render"; showProjectSettings = true
                        }
                    case "motion-blur-export", "simple-text-export", "multiple-text-exports":
                        let id = engine.addText("AUREA MOTION BLUR")
                        if id >= 0 {
                            let frames: Int32 = scene == "multiple-text-exports" ? 12 : 60
                            if scene == "motion-blur-export" { _ = engine.applyTextPreset(id, preset: 11) }
                            engine.run {
                                $0.setMotionBlur(scene == "motion-blur-export", forLayer: id)
                                $0.setMotionBlurSettings(scene == "motion-blur-export", shutter: 180)
                                $0.setLayer(id, startFrame: 0, endFrame: frames, offsetFrames: 0, setOffset: false)
                                $0.seek(toFrame: 0)
                            }
                            refreshModel(force: true); select(layerId: id, additive: false)
                            panel = .none
                        }
                    case "animator-curve-rail":
                        addText3D(content: "AUREA", depth: 0.25, gate: false); textContentRequest = nil
                        if let id = primarySelection {
                            _ = engine.addLayerAnimator(id); _ = engine.addLayerAnimator(id)
                            engine.run {
                                $0.keyParameter(id, property: 40, effect: 1, param: 13, time: 0, value: 0)
                                $0.keyParameter(id, property: 40, effect: 1, param: 13, time: 30, value: 200)
                                $0.seek(toFrame: 0)
                            }
                            refreshModel(force: true); transformTab = 6
                            focusLayerAnimator(TimelineTrack(property: 40, effect: 1, param: 13))
                            panel = .transform
                        }
                    case "text-animator-editing":
                        let textId = engine.addText("AUREA")
                        if textId >= 0 { refreshModel(force: true); select(layerId: textId, additive: false) }
                        if let id = primarySelection {
                            _ = engine.addTextAnimator(id, props: 1 << 9)
                            engine.setTextAnimParam(id, index: 0, param: 6, value: 1)
                            engine.toggleTextAnimKey(id, index: 0, param: 6)
                            engine.run { $0.seek(toFrame: 30) }
                            engine.setTextAnimParam(id, index: 0, param: 6, value: 0)
                            engine.run {
                                $0.seek(toFrame: 0)
                                $0.addEffect(fxEffectTypeId("aurea.text.transform"), toLayer: id, at: UInt32.max)
                            }
                            refreshModel(force: true)
                            panel = .textAnimation
                        }
                    case "text-transform":
                        // Texto sozinho com Animação aberta: o teste põe o Text Transform
                        // pela ficha e arrasta Deslocamento X e depois Y (o "não funciona").
                        let textId = engine.addText("AUREA")
                        if textId >= 0 { refreshModel(force: true); select(layerId: textId, additive: false) }
                        panel = .textAnimation
                    case "null-link":
                        // Pedido 2026-10-02: "vincula mas não mexe". Texto ligado ao
                        // 4º nulo pela MESMA função do seletor de pai; o 4º fica escolhido.
                        let text = engine.addText("ABC")
                        for _ in 0..<4 { addNull(threeD: false) }
                        refreshModel(force: true)
                        if let fourth = primarySelection, text >= 0 {
                            setParent(text, parent: fourth)
                            refreshModel(force: true)
                            select(layerId: fourth, openOptions: false)
                        }
                    case "null-add":
                        // Um nulo já criado: o teste cria mais pela barra de adicionar.
                        addNull(threeD: false)
                        refreshModel(force: true)
                    case "timeline-arrangement":
                        addShape(1); addShape(1); addShape(1)
                        refreshModel(force: true)
                        let ranges: [(Int32, Int32)] = [(10, 20), (12, 37), (71, 78)]
                        engine.run { commands in
                            for (index, row) in layers.enumerated() {
                                commands.setLayer(row.id, startFrame: ranges[index].0, endFrame: ranges[index].1,
                                                  offsetFrames: 0, setOffset: false)
                            }
                        }
                        refreshModel(force: true)
                        for (index, row) in layers.enumerated() { select(layerId: row.id, additive: index > 0) }
                    case "stagger":
                        // Três formas no mesmo início, todas escolhidas: o teste escalona pela barra de lote.
                        addShape(1); addShape(1); addShape(1)
                        refreshModel(force: true)
                        for (index, row) in layers.enumerated() { select(layerId: row.id, additive: index > 0) }
                    default: addShape(1)
                    }
                    if scene == "transform" { panel = .transform }
                    if scene == "effects" { panel = .effects }
                    if scene == "export" { openExport() }
                    if scene == "project-settings" { clearSelection(); showProjectSettings = true }
                    if scene == "shape-edit" { panel = .shapeEdit }
                    if ["curve-null", "curve-shape"].contains(scene), let id = primarySelection {
                        let property: UInt32 = scene == "curve-null" ? 1 : 35
                        let param: UInt32 = scene == "curve-null" ? 0 : 6
                        for time in [Int32(0), Int32(30)] {
                            if scene == "curve-null" {
                                engine.insertKeyframe(forLayer: id, property: property, time: time, value: time == 0 ? 200 : 450)
                            } else {
                                // seek é enfileirado e keyShape é direto: o 2º key caía no
                                // quadro 0. Inserir pela fila fixa o tempo explicitamente.
                                engine.editTrackKey(id, property: property, effect: 0, param: param, time: time, action: 4,
                                                    value: time == 0 ? 200 : 450, targetTime: time, interpolation: 2, handles: [])
                            }
                        }
                        engine.seek(toFrame: 0)
                        refreshModel(force: true)
                        panel = scene == "curve-null" ? .transform : .shapeEdit
                    }
                    if scene == "appearance" { panel = .appearance }
                    if scene == "presets" { panel = .presets }
                    if scene == "mask" { addMask(1); panel = .mask }
                }
                _ = saveProject(writeThumbnail: true)
                if scene == "project-roundtrip-v47", let url = projectURL {
                    // Read our own native writer's header. The UI test then
                    // leaves the editor and reopens this actual file from Home.
                    let bytes = (try? Data(contentsOf: url)) ?? Data()
                    let version = bytes.count >= 8 ? Int(bytes[4]) | (Int(bytes[5]) << 8) : -1
                    var loadError: NSString? = "stale fixture error"
                    var loadCode: Int32 = -99
                    let missing = url.deletingLastPathComponent().appendingPathComponent("missing-\(UUID().uuidString).aurea")
                    let missingOpened = engine.loadProject(missing.path, error: &loadError, code: &loadCode)
                    projectProbe = ["formatVersion": version,
                        "missingRejected": !missingOpened,
                        "missingCode": Int(loadCode),
                        "missingDetail": loadError as String? ?? ""]
                    loadError = "stale fixture error"; loadCode = -99
                    let opened = engine.loadProject(url.path, error: &loadError, code: &loadCode)
                    projectProbe["reopened"] = opened
                    projectProbe["successClearedError"] = opened && loadError == nil && loadCode == 0
                    refreshModel(force: true)
                    if let id = layers.first?.id { select(layerId: id, additive: false) }
                }
            }
            try? await Task.sleep(nanoseconds: 2_000_000_000)
            var frameWidth: UInt32 = 0, frameHeight: UInt32 = 0
            if started, !["home", "home-scroll"].contains(scene), let frame = await capturePreviewFrame(480),
               let preview = UIImage.fromRGBA(frame.data, width: Int(frame.width), height: Int(frame.height))?.pngData() {
                frameWidth = frame.width; frameHeight = frame.height
                try? preview.write(to: AureaPaths.documents.appendingPathComponent(scene + "-core.png"))
            }
            refreshStatus()
            if primarySelection != nil { refreshSelectedLayer() }
            let report: [String: Any] = ["scene": scene, "coreStarted": started,
                "coreError": startError ?? "", "layerCount": layers.count,
                "width": compositionWidth, "height": compositionHeight, "fps": compositionFps,
                "duration": compositionDuration, "layers": engine.layers(), "effects": effects.map { ["id": $0.effectId, "name": $0.name] },
                "project": projectURL?.lastPathComponent ?? "", "device": deviceSummary,
                "frameWidth": frameWidth, "frameHeight": frameHeight, "detail": detail,
                "renderDiagnostics": engine.renderDiagnostics(),
                "playhead": status.playhead, "particleProbe": particleProbe,
                "exportProbe": exportProbe,
                "faceProbe": faceProbe,
                "homeScrollProbe": homeScrollProbe,
                "hdriProbe": hdriProbe,
                "projectProbe": projectProbe,
                "precompProbe": precompProbe, "precompDepth": engine.precompDepth,
                "reopenedEditedProject": reopenedEditedProject,
                "uiTestRunID": ProcessInfo.processInfo.environment["AUREA_UI_TEST_RUN_ID"] ?? ""]
            if let data = AureaJSONData(report, true) {
                try? data.write(to: AureaPaths.documents.appendingPathComponent("parity-ready.json"))
            }
        }
    }

    /// The environment must come from the original Android project. Never
    /// import/reassign its HDR here: that would hide a broken asset resolver.
    private func prepareParityHDRI() async -> [String: Any] {
        let original = AureaPaths.documents.appendingPathComponent("android-hdri.aurea")
        let roundtrip = AureaPaths.documents.appendingPathComponent("android-hdri-roundtrip.aurea")
        let originalBytes = try? Data(contentsOf: original)
        var probe: [String: Any] = ["fixture": original.lastPathComponent,
            "roundtripFile": roundtrip.lastPathComponent, "loaded": false,
            "saved": false, "reopened": false, "frames": [[String: Any]]()]
        guard engine.loadProject(original.path) else { return probe }
        probe["loaded"] = true
        projectURL = original; projectName = "Parity HDRI"
        refreshModel(force: true); enterEditor()
        var frames: [[String: Any]] = []
        func prepareFrame() {
            engine.run { core in core.pause(); core.seek(toFrame: 0) }
            if let id = layers.first(where: { $0.kind == 10 })?.id {
                select(layerId: id, additive: false); panel = .layer3D
            }
        }
        func capture(_ phase: String) async {
            var width: UInt32 = 0, height: UInt32 = 0
            var row: [String: Any] = ["phase": phase, "environment": engine.environment(),
                "layers": engine.layers(), "loadNotice": engine.lastLoadNotice,
                "missingAssets": engine.lastLoadMissingAssets]
            if let id = primarySelection { row["objectEnvironment"] = engine.objectEnvironment(forLayer: id) }
            if let frame = await capturePreviewFrame(480),
               let png = UIImage.fromRGBA(frame.data, width: Int(frame.width), height: Int(frame.height))?.pngData() {
                width = frame.width; height = frame.height
                let name = "android-hdri-\(phase).png"
                do { try png.write(to: AureaPaths.documents.appendingPathComponent(name)); row["file"] = name }
                catch { row["error"] = error.localizedDescription }
            }
            var actual = AureaStatus()
            row["statusRead"] = engine.readStatus(&actual)
            row["actualFrame"] = actual.playhead
            row["width"] = width; row["height"] = height
            frames.append(row)
        }
        prepareFrame(); await capture("loaded")
        // Save to a new path: retain the approved Android input byte-for-byte.
        let saved = engine.saveProject(roundtrip.path)
        probe["saved"] = saved
        if saved, engine.loadProject(roundtrip.path) {
            probe["reopened"] = true
            projectURL = roundtrip; refreshModel(force: true)
            prepareFrame(); await capture("reopened")
        }
        probe["originalUnchanged"] = originalBytes != nil && originalBytes == (try? Data(contentsOf: original))
        probe["frames"] = frames
        refreshStatus()
        return probe
    }

    /// Actual core projects and rendered JPEGs; no UI-only cards or fake covers.
    private func prepareParityHomeScroll() async -> [String: Any] {
        let colors: [[Float]] = [
            [1, 0.1, 0.15], [0.05, 0.4, 1], [0.1, 0.9, 0.25], [0.9, 0.1, 1],
            [1, 0.6, 0.05], [0.05, 0.8, 0.9], [0.75, 0.15, 0.05], [0.3, 0.1, 1],
            [0.1, 0.65, 0.4], [1, 0.15, 0.6], [0.7, 0.75, 0.05], [0.1, 0.4, 0.95],
        ]
        var rows: [[String: Any]] = []
        for (index, color) in colors.enumerated() {
            let title = String(format: "Parity Glass %02d", index + 1)
            guard newProject(width: 1920, height: 1080, fps: 30, title: title),
                  let url = projectURL else { break }
            addShape(index.isMultiple(of: 2) ? 1 : 2)
            let id = (composition["id"] as? NSNumber)?.uint64Value ?? 0
            let linear = AureaColorSpace.displayToEngine(color[0] * 0.75, color[1] * 0.75, color[2] * 0.75, 1)
            mutate { $0.setComposition(id, backgroundR: linear[0], g: linear[1], b: linear[2], a: 1) }
            editTransform(8, value: Float(index * 11))
            let saved = saveProject(writeThumbnail: false)
            await writeProjectThumbnail(name: url.deletingPathExtension().lastPathComponent).value
            writeHomeProjectMeta(url: url, title: title, width: 1920, height: 1080,
                                 fps: 30, durationFrames: Int(compositionDuration))
            let thumbnail = AureaPaths.thumbs.appendingPathComponent(url.deletingPathExtension().lastPathComponent + ".jpg")
            rows.append(["file": url.lastPathComponent, "saved": saved,
                         "thumbnail": thumbnail.lastPathComponent,
                         "hasThumbnail": FileManager.default.fileExists(atPath: thumbnail.path)])
        }
        clearSelection(); panel = .none; screen = .home; refreshProjectList()
        return ["projects": rows, "count": rows.count]
    }

    /// Real glTF import and Metal render; the host independently counts red and
    /// green pixels. The double-sided control proves both triangles imported.
    private func prepareParityFaces(scene: String) -> [String: Any] {
        let file = scene + ".gltf"
        var probe: [String: Any] = ["fixture": file,
            "doubleSided": scene == "metal-face-control", "imported": false, "saved": false]
        guard newProject(width: 1920, height: 1080, fps: 30, title: scene) else {
            probe["error"] = "Cannot create the front-face probe project"
            return probe
        }
        let url = AureaPaths.documents.appendingPathComponent(file)
        let id = engine.importModel(url.path, name: "Front red / back green")
        guard id >= 0 else {
            probe["error"] = engine.lastImportError
            return probe
        }
        probe["imported"] = true
        probe["layerID"] = id
        refreshModel(force: true)
        select(layerId: id, additive: false)
        panel = .layer3D
        engine.run { core in core.pause(); core.seek(toFrame: 0) }
        // Saving drains queued state before capture; no timer stands in for
        // import completion or a GPU result. captureFrame performs the render.
        probe["saved"] = saveProject(writeThumbnail: false)
        return probe
    }

    /// Render the imported Android Snow layer alone, so the 3D text beneath it
    /// cannot make a broken particle pass look successful. Every capture drains
    /// the real command queue and renders the requested frame through the core.
    private func captureParityParticles(layerId: Int64, scene: String) async -> [String: Any] {
        let originalLayers = layers
        let originalParameters = engine.particleParams(layerId)
        engine.run { core in
            core.pause()
            for layer in originalLayers { core.setLayer(layer.id, visible: layer.id == layerId) }
        }
        defer {
            engine.run { core in
                for layer in originalLayers { core.setLayer(layer.id, visible: layer.visible) }
                core.seek(toFrame: 36)
            }
        }
        var frames: [[String: Any]] = []
        var rgba: [Int64: [UInt8]] = [:]
        func capture(_ requested: Int64, mode: String) async {
            var width: UInt32 = 0, height: UInt32 = 0
            var row: [String: Any] = ["requestedFrame": requested, "mode": mode]
            if let frame = await capturePreviewFrame(480),
               let image = UIImage.fromRGBA(frame.data, width: Int(frame.width), height: Int(frame.height))?.pngData() {
                width = frame.width; height = frame.height
                let file = "\(scene)-isolated-\(requested).png"
                do {
                    try image.write(to: AureaPaths.documents.appendingPathComponent(file))
                    row["file"] = file
                    rgba[requested] = [UInt8](frame.data)
                } catch { row["error"] = error.localizedDescription }
            }
            var actual = AureaStatus()
            row["statusRead"] = engine.readStatus(&actual)
            row["actualFrame"] = actual.playhead
            row["localFrame"] = engine.layerDetail(layerId)?["localPlayhead"] ?? -1
            row["width"] = width; row["height"] = height
            row["visibleLayerIDs"] = engine.layers().filter { ($0["visible"] as? Bool) == true }
                .compactMap { $0["id"] as? NSNumber }
            frames.append(row)
        }
        for frame in [Int64(0), 36, 72] {
            seek(toFrame: frame)
            await capture(frame, mode: "seek")
        }
        engine.run { core in core.scrubBegin(); core.scrub(toFrame: 59) }
        await capture(59, mode: "scrub")
        engine.run { $0.scrubEnd() }
        func changedPixels(_ first: Int64, _ second: Int64) -> Int {
            guard let a = rgba[first], let b = rgba[second], a.count == b.count else { return -1 }
            var changed = 0
            for offset in stride(from: 0, to: a.count, by: 4) {
                if (0..<3).contains(where: { abs(Int(a[offset + $0]) - Int(b[offset + $0])) > 8 }) {
                    changed += 1
                }
            }
            return changed
        }
        return ["layerID": layerId, "parameters": originalParameters,
                "parametersUnchanged": originalParameters == engine.particleParams(layerId),
                "frames": frames, "changedFromZero": changedPixels(0, 36),
                "changedBetweenTimes": changedPixels(36, 72)]
    }
#endif

    func start() {
        if stopping { restartAfterStop = true; return }
        guard !started else { return }
        var error: NSString?
        let refresh = Double(UIScreen.main.maximumFramesPerSecond > 0 ? UIScreen.main.maximumFramesPerSecond : 60)
        if engine.start(with: device, refreshRate: refresh, debug: false, error: &error) {
            started = true
            startError = nil
            deviceSummary = engine.deviceSummary
            deviceReport = engine.deviceReport()
            startStatusTimer()
            observeMemoryWarnings()
            observeThermalState()
            // "Otimizar vídeos pesados": o modo gravado vale antes do primeiro projeto.
            ProxyOptimizer.shared.onOptimized = { [weak self] in self?.toast = AureaText.t("proxy_ready") }
            ProxyOptimizer.shared.onFailed = { [weak self] in self?.toast = AureaText.t("proxy_failed") }
            ProxyOptimizer.shared.attach(engine)
            // UI v2 (teste): a qualidade cheia volta mais cedo depois do gesto (par do EditorStore.kt).
            engine.setQuickRefine(UiV2.shared.ligada)
            // UI v2 (fluxo do Alight Motion, 19/12/2026): a camada nova entra com 2 s no cabeçote (par do EditorStore.kt).
            engine.setNewLayerSeconds(UiV2.shared.ligada ? 2 : 0)
            engine.setSplitToTop(UiV2.shared.ligada)
            // 0.5.2 (StorageView.swift): caches acima do teto e sobras do tmp que
            // nenhum projeto usa saem na abertura, fora da main (par do Android).
            AureaStorage.launchCleanup(engine)
        } else {
            started = false
            startError = (error as String?).map { AureaEngineText.sentence($0) } ?? AureaText.t("ios_engine_not_started")
        }
    }

    func enterBackground() {
        guard started else { return }
        appInBackground = true
        // O play não segue soando em segundo plano (o `suspend` abaixo também
        // cala a saída; este pedido vai antes da gravação, que drena a fila).
        stopPlayback()
        releaseInterfaceCaches()
        if exportPreparing {
            suspendPreparingExport()
            return
        }
        // 0.5.3 (P0-9 / R-30): o export de vídeo em render é PAUSADO antes de
        // gravar o projeto. Até o `suspend` do fim, o export seguia mandando trabalho de Metal com o app
        // já saindo de cena; um erro de GPU nessa janela virava falha de render
        // (degrau de memória) em vez de pausa. `pauseExport` não espera: marca
        // a suspensão e acorda o export; quem aguarda ele parar é o `suspend`.
        // 18/11/2026: com o processamento continuado do iOS 26 (GPU liberada), o
        // export de vídeo SEGUE em segundo plano: só grava o projeto, sem pausar
        // nem suspender o motor (o render da prévia já está parado durante o export).
        if exporting && !exportCancelled && !exportPublishing && exportedKind == .video && pendingExportURL != nil
            && exportBackgroundRun.keepsRunningInBackground {
            exportRunningInBackground = true
            NSLog("AureaExport: continuing in background (continued processing task)")
            saveWhileExportContinues()
            exportBackgroundRun.onExpire = { [weak self] in self?.pauseBackgroundExportRun() }
            return
        }
        if exporting && !exportCancelled && !exportPublishing && exportedKind == .video && pendingExportURL != nil {
            if !exportPausedForBackground { exportReportLog.paused() }
            exportPausedForBackground = true
            engine.pauseExport()
            // 0.5.3 (P1-6 / R-33): pausado não é "morreu exportando".
            markExportInFlight(paused: true)
        }
        // 0.3.2: a suspensão PAUSA o export de vídeo em andamento (o motor
        // guarda o checkpoint); ao voltar, enterForeground o refaz e ele continua.
        if exporting && !exportCancelled && !exportPublishing && exportedKind == .video && pendingExportURL != nil {
            exportPausedForBackground = true
        }
        // Suspending cancels and drains any export before releasing decoders.
        // A codec may take time to return its last frame; never block UIKit's
        // lifecycle callback waiting for the worker (watchdog termination).
        // Grava ANTES de suspender, na mesma tarefa de segundo plano. O motor drena
        // os comandos e decide se há o que gravar — o `status.dirty` da UI chega
        // atrasado e deixava a última edição de fora.
        saveOffMain(on: lifecycleQueue, thenSuspend: true, reportFailure: true)
    }

    /// Grava o projeto (só se mudou) fora da main, dentro de uma tarefa de segundo
    /// plano. A gravação espera a trava do modelo (o render a segura), relê o projeto
    /// inteiro e faz fsync: na main, dentro do aviso de ciclo de vida, o iOS encerrava
    /// o app (0x8BADF00D, "scene-update" e "failed to terminate gracefully"). A capa
    /// fica para a próxima gravação parada: no fundo não se usa a GPU.
    private func saveOffMain(on queue: DispatchQueue, thenSuspend: Bool, reportFailure: Bool) {
        let save = screen == .editor && projectURL != nil
        guard save || thenSuspend else { return }
        // O bloco pendente da UI entra no motor já, na ordem dele.
        if save { _ = engine.flush() }
        let app = UIApplication.shared
        var task = UIBackgroundTaskIdentifier.invalid
        task = app.beginBackgroundTask(withName: thenSuspend ? "aurea-salvar-suspender" : "aurea-salvar") {
            if task != .invalid { app.endBackgroundTask(task); task = .invalid }
        }
        let native = engine, project = projectGeneration
        queue.async(qos: .userInitiated, flags: .enforceQoS) { [weak self] in
            let code = save ? native.saveProjectIfDirty() : -1
            if thenSuspend { native.suspend() }
            DispatchQueue.main.async {
                if let self, save, self.projectGeneration == project {
                    if code == 0 { self.homeCardStale = true }
                    if reportFailure {
                        if code == 0 || code == -1 { self.dirty = false }
                        else { self.toast = AureaText.t("ios_save_failed") }
                    }
                }
                if task != .invalid { app.endBackgroundTask(task); task = .invalid }
            }
        }
    }

    func enterInactive() {
        guard started else { return }
        // Permission sheets and Control Center are transient. Stop playback,
        // but keep an export alive until the app actually enters background.
        stopPlayback()
        // Feedback 10/12 (iPhone: a edição sumiu ao voltar): o `.inactive` é a
        // primeira notícia de que a pessoa pode estar saindo (seletor de apps).
        // Quem arrasta o app para fora dali mata o processo sem `.background`,
        // e a última edição (áudio, cortes) ficava fora do arquivo. Grava já,
        // como o Android no `onPause`; sem capa e sem suspender (um painel do
        // sistema por cima também deixa o app inativo). O motor só grava se há
        // o que gravar. Na fila das gravações: a `lifecycleQueue` pode estar
        // ocupada com a partida de um pré-render.
        if !exporting { saveOffMain(on: autosaveQueue, thenSuspend: false, reportFailure: false) }
    }

    /// Para a reprodução E o som (sair do editor, app inativo/em segundo
    /// plano). O motor cala o AVAudioEngine no próprio comando de pausa — não
    /// espera um quadro de render, que não vem com o palco fora da tela.
    /// Idempotente: pausar parado não faz nada.
    func stopPlayback() {
        guard started else { return }
        pendingPlayhead = nil
        engine.run { $0.pause() }
        status.playing = 0
        followPlayback(false)
    }

    /// Sair do editor / do app: grava só o que mudou (um projeto limpo não é
    /// reescrito — o `.bak` segue sendo a gravação anterior de verdade) e refaz
    /// a capa da Home quando gravou, quando ela estava atrasada ou se pedida.
    @discardableResult
    private func saveOnLeave(forceThumbnail: Bool) -> Bool {
        guard let url = projectURL else { return false }
        let code = engine.saveProjectIfDirty()
        if code != 0 && code != -1 {
            toast = AureaText.t("ios_save_failed")
            return false
        }
        if exporting {
            // The exporter owns the render context until it has drained.
            // Refresh this cover on the next idle save instead.
            homeCardStale = true
        } else if code == 0 || homeCardStale || forceThumbnail {
            writeProjectThumbnail(name: url.deletingPathExtension().lastPathComponent)
            homeCardStale = false
        }
        dirty = false
        return true
    }

    /// 0.5.3 (P1-6 / R-33): troca o valor da marca do export em andamento
    /// (exportInFlightPaused). Só mexe numa marca que existe: quem a cria é o
    /// startExport de vídeo e quem a apaga é o fim do export (`exporting`).
    private func markExportInFlight(paused: Bool) {
        // A marca que o processo anterior deixou é lida (e apagada) antes: a
        // que muda aqui é sempre a do export desta execução.
        _ = Self.previousExportMark
        let defaults = UserDefaults.standard
        guard defaults.object(forKey: Self.exportInFlightKey) != nil else { return }
        if paused { defaults.set(Self.exportInFlightPaused, forKey: Self.exportInFlightKey) }
        else { defaults.set(true, forKey: Self.exportInFlightKey) }
    }

    /// O sistema encerrou o tempo em segundo plano: o caminho de sempre —
    /// pausa com checkpoint e suspensão do motor.
    private func pauseBackgroundExportRun() {
        guard exportRunningInBackground else { return }
        exportRunningInBackground = false
        guard appInBackground else { return }
        if exporting && !exportCancelled && !exportPublishing && exportedKind == .video && pendingExportURL != nil {
            if !exportPausedForBackground { exportReportLog.paused() }
            exportPausedForBackground = true
            engine.pauseExport()
            markExportInFlight(paused: true)
        }
        suspendEngineInBackground()
    }

    /// Grava o projeto ao sair com o export seguindo (sem pausá-lo): o
    /// exportador é dono do contexto de render, a capa fica para depois.
    private func saveWhileExportContinues() {
        saveOffMain(on: autosaveQueue, thenSuspend: false, reportFailure: true)
    }

    /// O export que seguia em segundo plano acabou (pronto, falha ou cancelado):
    /// com o app ainda fora de cena, o motor é suspenso como na ida normal.
    private func finishBackgroundExportRun() {
        guard exportRunningInBackground else { return }
        exportRunningInBackground = false
        if appInBackground { suspendEngineInBackground() }
    }

    private func suspendEngineInBackground() {
        let app = UIApplication.shared
        var task = UIBackgroundTaskIdentifier.invalid
        task = app.beginBackgroundTask(withName: "aurea-suspender") {
            if task != .invalid { app.endBackgroundTask(task); task = .invalid }
        }
        let lifecycleEngine = engine
        lifecycleQueue.async {
            lifecycleEngine.suspend()
            DispatchQueue.main.async {
                if task != .invalid { app.endBackgroundTask(task); task = .invalid }
            }
        }
    }

    func enterForeground() {
        guard started else { return }
        appInBackground = false
        if exportRunningInBackground {
            // Voltou com o export ainda rodando: nada foi suspenso, nada a refazer.
            exportRunningInBackground = false
            exportBackgroundRun.onExpire = nil
            checkMemoryPressure(force: true)
            return
        }
        // 0.5.3 (P1-6 / R-33): na frente de novo, morrer no meio volta a contar.
        markExportInFlight(paused: false)
        checkMemoryPressure(force: true)
        let lifecycleEngine = engine
        lifecycleQueue.async { [weak self] in
            lifecycleEngine.resume()
            lifecycleEngine.invalidate()
            DispatchQueue.main.async {
                self?.refreshModel(force: true)
                // Depois do resume do motor: o export pausado continua.
                self?.resumePausedExport()
            }
        }
    }

    /// 0.3.2: refaz o export que a ida ao segundo plano pausou — a MESMA saída,
    /// as mesmas opções e o mesmo degrau; o motor continua do último GOP
    /// íntegro do checkpoint (ou do zero, se nenhum GOP tinha fechado).
    private func resumePausedExport() {
        guard exportPausedForBackground, !exportPreparing, !appInBackground else { return }
        exportPausedForBackground = false
        let pausedInStartup = exportPausedInStartup
        exportPausedInStartup = false
        guard started, exporting, !exportCancelled, exportedKind == .video,
              let url = pendingExportURL, let options = pendingExportOptions else { return }
        if !pausedInStartup {
            // Só refaz o que a suspensão parou: um export que terminou antes
            // dela (pronto ou com falha) segue pelo polling, como sempre.
            let progress = engine.exportProgress()
            let finished = (progress["finished"] as? NSNumber)?.boolValue ?? false
            let result = (progress["result"] as? NSNumber)?.intValue ?? 0
            if !finished || result != 25 {
                if exportTimer == nil { startExportPolling() }
                return
            }
        }
        exportTimer?.invalidate(); exportTimer = nil
        exportStalled = false
        exportWatch = ExportStallWatch()
        NSLog("AureaExport: app returned to the foreground; continuing the paused export (attempt %u)", exportSafeMode)
        exportReportLog.resumed()
        try? FileManager.default.removeItem(at: url)
        prepareExport(url, options: options, safeMode: exportSafeMode)
    }

    /// Aviso de memória do sistema — o equivalente do `onTrimMemory` do
    /// Android (MainActivity). O aviso do iOS não traz nível, então o valor é o
    /// degrau da tabela do motor (`trim_stage_for_os_level`) que devolve
    /// memória SEM derrubar o que está na tela: 15 = RUNNING_CRITICAL, que solta
    /// os quadros decodificados sem uso e o cache de render antigo. O projeto, o
    /// histórico e a timeline nunca entram (é a garantia do `trim_memory`).
    /// 0.3.2: o estado térmico do iOS vai para o motor (como o PowerManager no
    /// Android). Antes ninguém chamava `setThermalLevel`: o export não reduzia a
    /// concorrência com o aparelho quente e o aviso "aparelho quente" nunca
    /// aparecia. Os níveis são os mesmos (nominal, fair, serious, critical).
    private func observeThermalState() {
        guard thermalObserver == nil else { return }
        let apply: @MainActor (AureaModel) -> Void = { model in
            let state = ProcessInfo.processInfo.thermalState
            let level: UInt32
            switch state {
            case .nominal: level = 0
            case .fair: level = 1
            case .serious: level = 2
            case .critical: level = 3
            @unknown default: level = 5
            }
            model.engine.setThermalLevel(level, throttling: state == .serious || state == .critical)
        }
        apply(self)
        thermalObserver = NotificationCenter.default.addObserver(
            forName: ProcessInfo.thermalStateDidChangeNotification,
            object: nil, queue: .main) { [weak self] _ in
            Task { @MainActor in
                guard let self, self.started else { return }
                apply(self)
            }
        }
    }

    private func observeMemoryWarnings() {
        guard memoryWarningObserver == nil else { return }
        memoryWarningObserver = NotificationCenter.default.addObserver(
            forName: UIApplication.didReceiveMemoryWarningNotification,
            object: nil, queue: .main) { [weak self] _ in
            Task { @MainActor in
                guard let self, self.started else { return }
                self.trimForMemoryPressure(level: 15)
            }
        }
    }

    private func releaseInterfaceCaches() {
        HomeThumbCache.shared.clear()
        effectPreviews.trimMemory()
        MaterialThumbStore.shared.trimMemory()
        memoryCacheEpoch &+= 1
    }

    private func trimForMemoryPressure(level: Int32) {
        memoryPressureLimited = true
        releaseInterfaceCaches()
        memoryTrimRequestedLevel = max(memoryTrimRequestedLevel, level)
        scheduleMemoryTrimIfNeeded()
    }

    private func scheduleMemoryTrimIfNeeded() {
        guard !memoryTrimPending else { return }
        let level = memoryTrimRequestedLevel
        let now = ProcessInfo.processInfo.systemUptime
        // Critical warnings bypass the moderate trim's cooldown. If a native
        // trim is in flight, retain only the strongest request until it returns.
        guard level > 0, level > memoryTrimLevel || now - memoryTrimAt >= 5 else { return }
        memoryTrimRequestedLevel = 0
        memoryTrimLevel = level
        memoryTrimAt = now
        memoryTrimPending = true
        let native = engine
        lifecycleQueue.async { [weak self] in
            _ = native.trimMemory(level)
            DispatchQueue.main.async {
                guard let self else { return }
                self.memoryTrimPending = false
                self.scheduleMemoryTrimIfNeeded()
            }
        }
    }

    /// The process's jetsam headroom is distinct from Android's free system RAM.
    /// Poll independently of the HUD: iOS can terminate without delivering a warning.
    private func checkMemoryPressure(force: Bool = false) {
        let now = ProcessInfo.processInfo.systemUptime
        guard force || now - memoryCheckAt >= 1 else { return }
        memoryCheckAt = now
        let available = engine.availableMemoryBytes()
        // Classe de memória LOW (até ~4 GB, o mesmo corte do motor): a reserva
        // sobe de 128/64 MB para 192/96 MB, como no Android.
        let reserve: UInt64 = DeviceMemoryClass.low ? 192 * 1024 * 1024 : 128 * 1024 * 1024
        let critical: UInt64 = DeviceMemoryClass.low ? 96 * 1024 * 1024 : 64 * 1024 * 1024
        engine.reportMemoryHeadroom(available, critical: critical, lowMemory: available < critical)
        // For an app, zero can also mean its allocation limit is already exceeded.
        if available < reserve {
            let level: Int32 = available < critical ? 15 : 10
            if !memoryPressureLimited || level > max(memoryTrimLevel, memoryTrimRequestedLevel) || now - memoryTrimAt >= 5 {
                trimForMemoryPressure(level: level)
            }
        } else if available >= reserve + 64 * 1024 * 1024 || !memoryPressureLimited {
            memoryPressureLimited = false
            effectPreviews.resumeMemoryWork()
        }
    }

    func stop() {
        restartAfterStop = false
        guard !stopping else { return }
        stopping = true
        preRenderStartup?.cancel(); preRenderStartup = nil
        preRenderPreparing = false
        exportStartup?.cancel(); exportStartup = nil
        if exporting { exportCancelled = true; engine.cancelExport() }
        exportTimer?.invalidate(); exportTimer = nil
        exportDiagnosticsTimer?.invalidate(); exportDiagnosticsTimer = nil
        exportPreparing = false; exporting = false
        pendingExportURL = nil; pendingExportOptions = nil
        if let observer = memoryWarningObserver {
            NotificationCenter.default.removeObserver(observer)
            memoryWarningObserver = nil
        }
        if let observer = thermalObserver {
            NotificationCenter.default.removeObserver(observer)
            thermalObserver = nil
        }
        statusTimer?.invalidate()
        statusTimer = nil
        ProxyOptimizer.shared.detach()
        followPlayback(false)
        thumbnailTask?.cancel()
        started = false
        let native = engine, captures = mediaQueue
        lifecycleQueue.async { [weak self] in
            // Suspend cancels a cold capture. Drain the queue before deleting
            // the native host; neither the AI wait nor shutdown blocks UIKit.
            native.suspend()
            native.cancelPreRender()
            captures.sync {}
            ProxyOptimizer.shared.drain()
            native.stop()
            DispatchQueue.main.async {
                guard let self else { return }
                self.stopping = false
                if self.restartAfterStop { self.restartAfterStop = false; self.start() }
            }
        }
    }

    // =========================================================================
    // Estado do motor
    // =========================================================================
    private func startStatusTimer() {
        statusTimer?.invalidate()
        let timer = Timer(timeInterval: 0.2, repeats: true) { [weak self] _ in
            Task { @MainActor in self?.refreshStatus() }
        }
        RunLoop.main.add(timer, forMode: .common)
        statusTimer = timer
    }

    private func refreshStatus() {
        // Native startup freezes the document under modelMutex. Polling it
        // here would move that background wait straight back onto UIKit.
        // Fora de cena ninguém vê o estado, e a consulta esperava na main a trava que a
        // gravação e o `suspend` seguram; ao voltar, o enterForeground relê tudo.
        guard !appInBackground || exportRunningInBackground else { return }
        guard started, !openingProject, !exportPreparing, !exportBackgroundSavePending, !preRenderPreparing, !preExportPreparing else { return }
        var out = AureaStatus()
        guard engine.readStatus(&out) else { return }
        // Detail is evaluated at the native playhead. The optimistic timeline
        // position must not consume this change before a queued seek arrives.
        let nativePlayhead = out.playhead
        let playheadChanged = nativePlayhead != lastEnginePlayhead
        lastEnginePlayhead = nativePlayhead
        if out.playing == 0 { playheadStaleAfterPause = false }
        refreshPreviewBufferRanges(revision: out.modelRevision)
        updatePreRenderProgress()
        if preRenderPanelOpen || preExport.running || preRenderProgress.complete || preExport.complete { refreshPreRenderPanel() }
        if let pending = pendingPlayhead {
            if out.playhead == pending || ProcessInfo.processInfo.systemUptime >= pendingPlayheadUntil { pendingPlayhead = nil }
            else { out.playhead = pending }
        }
        if out.modelRevision != lastRevision {
            lastAutosaveActivity = ProcessInfo.processInfo.systemUptime
        }
        if playheadClock.frame != out.playhead { playheadClock.frame = out.playhead }
        followPlayback(out.playing != 0)
        // Só publica quando algo que a UI MOSTRA mudou: publicar a 5 Hz sem
        // filtrar redesenha a árvore inteira por nada (a FPS do painel DEV
        // muda sempre, e é para isso que existe o `showPerf`).
        if !statusEquals(out) {
            status = out
        }
        if out.modelRevision != lastRevision {
            lastRevision = out.modelRevision
            refreshModel(force: true)
        } else if playheadChanged && primarySelection != nil {
            refreshSelectedLayer(refreshEffectStack: false)
        }
        if out.thumbnailGeneration != lastThumbGeneration {
            lastThumbGeneration = out.thumbnailGeneration
        }
        if showPerf { perf = engine.perf() }
        if timelineKeySelection != nil { refreshKeyClipboard() }
        checkMemoryPressure()
        autosaveIfIdle()
    }

    private func autosaveIfIdle() {
        let now = ProcessInfo.processInfo.systemUptime
        guard status.dirty != 0 else { unsavedSince = 0; return }
        if unsavedSince == 0 { unsavedSince = now }
        guard screen == .editor, status.dirty != 0, status.playing == 0,
              !autosaving, !importingMedia, !exporting,
              (now - lastAutosaveActivity >= 3 || now - unsavedSince >= 30), now >= autosaveRetryAfter,
              let url = projectURL else { return }
        _ = engine.flush()
        autosaving = true
        let saver = engine
        autosaveQueue.async { [weak self] in
            let saved = saver.autosaveProject()
            // O `fileExists` também fora da main (disco lento em aparelho de entrada).
            let missingCard = saved && !FileManager.default.fileExists(atPath: homeMetaURL(url).path)
            DispatchQueue.main.async {
                guard let self else { return }
                self.autosaving = false
                guard self.projectURL == url else { return }
                if saved {
                    self.homeCardStale = true
                    // Projeto novo ainda sem ficha: o app morto antes de sair do
                    // editor deixava o cartão da Home sem medida nem capa.
                    if missingCard {
                        self.writeProjectThumbnail(name: url.deletingPathExtension().lastPathComponent)
                    }
                    self.autosaveRetryAfter = 0
                    self.unsavedSince = ProcessInfo.processInfo.systemUptime
                    self.autosaveFailureShown = false
                } else {
                    self.autosaveRetryAfter = ProcessInfo.processInfo.systemUptime + 30
                    if !self.autosaveFailureShown { self.toast = AureaText.t("ios_save_failed") }
                    self.autosaveFailureShown = true
                }
            }
        }
    }

    private func statusEquals(_ other: AureaStatus) -> Bool {
        let a = status
        return a.playhead == other.playhead
            && a.modelRevision == other.modelRevision
            && a.thumbnailGeneration == other.thumbnailGeneration
            && a.duration == other.duration
            && a.playing == other.playing
            && a.layerCount == other.layerCount
            && a.selectedCount == other.selectedCount
            && a.canUndo == other.canUndo
            && a.canRedo == other.canRedo
            && a.dirty == other.dirty
            && a.previewNumerator == other.previewNumerator
            && a.previewDenominator == other.previewDenominator
            && a.previewWidth == other.previewWidth
            && a.previewHeight == other.previewHeight
            && a.previewBufferStatus == other.previewBufferStatus
            && abs(a.currentFps - other.currentFps) < 0.5
            && a.state == other.state
    }

    /// Relê o modelo que as telas desenham. Barato o bastante para rodar a cada
    /// mudança de revisão (é UMA travessia por lista, ver Engine::query_*).
    ///
    /// 1.1.4 (par do `EditorStore.refreshModel`): dentro de um gesto isto roda a
    /// cada passo do arrasto, e cada consulta espera o lock do modelo que o render
    /// segura. No modo leve fica de fora o que um gesto não muda: modo de edição,
    /// tímidas, modo da interface, profundidade da composição, âncora da faixa
    /// principal e o JSON das legendas (salvo um comando de legenda no próprio
    /// gesto, ver `captionsChanged`). Uma releitura completa ainda sai a cada
    /// `gestureFullRefreshInterval` e no fim do gesto (`endGesture`).
    func refreshModel(force: Bool = false) {
        guard started, !exportPreparing, !exportBackgroundSavePending, !preRenderPreparing, !preExportPreparing else { return }
        let now = ProcessInfo.processInfo.systemUptime
        // A rajada de digitação (`textTypingOpen`) também abre um gesto, mas não é arrasto: lê tudo.
        let light = transformGestureDepth > 0 && !textTypingOpen && now - lastFullModelRefresh < Self.gestureFullRefreshInterval
        if !light { lastFullModelRefresh = now }
        refreshPreviewBufferRanges(revision: status.modelRevision)
        if !light {
            let nextEditMode = engine.timelineEditMode
            if editMode != nextEditMode { editMode = nextEditMode }
            let nextHideShy = engine.hideShy()
            if hideShy != nextHideShy { hideShy = nextHideShy }
            let nextUiMode = engine.projectUiMode
            if uiMode != nextUiMode { uiMode = nextUiMode; syncNewLayerSeconds() }
            // AUREACUT: a trilha principal existe e os cortes estão em ordem antes de a tela ler (EngineCut.cpp).
            // No meio de uma importação não: o primeiro arquivo viraria a trilha antes de o lote entrar em ordem.
            if nextUiMode == AureaUiMode.cut && !importingMedia { _ = engine.cutPrepare() }
        }
        let depth = light ? lastPrecompDepth : engine.precompDepth
        // Bug #6 (par do EditorStore.refreshModel): a composição mudou por fora do
        // abrir/fechar (desfazer com o grupo aberto, "Tirar do grupo"). Os ids de
        // camada da outra composição não valem aqui: miniaturas, trilhas abertas
        // e keyframes escolhidos recomeçam (a seleção vem do motor logo abaixo).
        if depth != lastPrecompDepth {
            lastPrecompDepth = depth
            resetGroupThumbnails()
            clearTimelineKeySelection()
            if !timelineExpandedLayers.isEmpty { timelineExpandedLayers = [] }
            // 0.5.3: grupos abertos na timeline são da composição que saiu.
            if !timelineInlineGroups.isEmpty { timelineInlineGroups = [] }
            if !groupInnerRows.isEmpty { groupInnerRows = [:] }
            if groupInnerSelection != nil { groupInnerSelection = nil }
        }
        // Desfazer/refazer, abrir projeto e ripple também mexem nas marcas: a
        // lista local não pode ficar velha (a âncora acendia numa marca extinta).
        refreshMarkers()
        refreshAeTimeline()   // timeline do AE: marcas de camada e área de trabalho
        // Cada atribuição a um @Published redesenha TODA tela que observa o
        // modelo (a timeline inteira, o preview por cima): só publica o que
        // mudou de verdade. Era o grosso da timeline lenta no iOS.
        // Otimização geral: as linhas vêm em bytes crus (`LayerRowSnapshot`); bytes
        // iguais aos da última leitura = nada a decodificar nem comparar.
        if let nextLayers = layerRowSnapshot.update(engine), nextLayers != layers {
            layers = nextLayers
        }
        refreshGroupRows()
        resolvePendingSplit()
        if !light || captionsStale { refreshCaptionTracks() }
        let nextSelection = Set(layers.filter(\.selected).map(\.id))
        if nextSelection != selection { selection = nextSelection }

        // Keyframes: uma travessia para a composição inteira, em bytes crus
        // (`KeyframeSnapshot`, par do Android). Só a camada que mudou é
        // decodificada; as outras voltam com a MESMA lista (o `!=` é imediato).
        let keysChanged = keyframeSnapshot.update(engine)
        if keysChanged {
            let byLayer = keyframeSnapshot.map
            if byLayer != keyframes { keyframes = byLayer }
        }
        // Otimização geral (par do `curveRevision` do EditorStore.kt): os painéis que
        // consultam o motor (material do 3D, curva, gráfico das trilhas) releem por
        // `curveRevision`. Fora de um gesto sobe sempre; no meio de um, só quando o
        // conteúdo (`content_revision`, que o arrasto do transform não muda) ou algum
        // keyframe mudou. O fim do gesto e a releitura completa de 1 s sobem.
        let content = engine.contentRevision
        if !light || keysChanged || content == 0 || content != lastContentRevision { curveRevision &+= 1 }
        lastContentRevision = content
        validateTimelineKeySelection()
        let nextComposition = engine.composition() ?? [:]
        if !NSDictionary(dictionary: nextComposition).isEqual(to: composition) { composition = nextComposition }
        if dirty != (status.dirty != 0) { dirty = status.dirty != 0 }
        // O catálogo de efeitos é fixo na sessão: lido uma vez, não a cada revisão.
        if effectCatalog.isEmpty {
            // Plugins (0.3.0): o motor já os carregou de Documents/Plugins; os textos por idioma vêm antes do catálogo.
            refreshPlugins()
            effectCatalog = engine.effectCatalog().map { row in
                EffectCatalogItem(effectClass: (row["effectClass"] as? NSNumber)?.uint32Value ?? 0, flags: (row["flags"] as? NSNumber)?.uint32Value ?? 0, typeId: (row["typeId"] as? NSNumber)?.uint32Value ?? 0,
                                  name: row["name"] as? String ?? "",
                                  category: row["category"] as? String ?? "",
                                  paramCount: (row["paramCount"] as? NSNumber)?.uint32Value ?? 0)
            }
        }
        refreshSelectedLayer()
        revalidateCurveKeyframe()
    }

    /// 1.1.4: quando rodou o último `refreshModel` completo (fora do modo leve do gesto).
    private var lastFullModelRefresh: TimeInterval = 0
    /// Otimização geral: ver `refreshModel` (par do `curveRevision` do Android).
    @Published private(set) var curveRevision: UInt64 = 0
    private var lastContentRevision: UInt64 = 0
    private static let gestureFullRefreshInterval: TimeInterval = 1
    /// Comando de legenda no meio de um gesto (borda do bloco na timeline): relê a faixa.
    private var captionsStale = true
    /// O JSON das faixas já lido; igual = nada a decodificar de novo.
    private var captionTracksRaw: String?
    private var captionTracksGeneration = 0
    /// JSON de legendas até este tamanho é decodificado na hora; maior, fora da main.
    private static let captionDecodeInlineBytes = 16 * 1024
    private let captionDecodeQueue = DispatchQueue(label: "com.aurea.captions.decode", qos: .userInitiated)

    /// Um comando mudou as legendas: relê a faixa mesmo dentro de um gesto (par do Android).
    func captionsChanged() {
        captionsStale = true
        refreshModel(force: true)
    }

    /// 1.1.4: o JSON traz todos os blocos e todas as palavras; decodificar a cada
    /// revisão na main travava o arrasto em projeto legendado. Mesmo texto = nada
    /// a fazer; texto grande vai para fora da main e só a leitura mais nova vale.
    private func refreshCaptionTracks() {
        captionsStale = false
        let raw = engine.captionTracks()
        if raw == captionTracksRaw { return }
        captionTracksRaw = raw
        captionTracksGeneration &+= 1
        let generation = captionTracksGeneration
        guard let data = raw.data(using: .utf8) else { return }
        if data.count < Self.captionDecodeInlineBytes {
            if let tracks = try? JSONDecoder().decode([NativeCaptionTrack].self, from: data), tracks != captionTracks { captionTracks = tracks }
            return
        }
        captionDecodeQueue.async { [weak self] in
            guard let tracks = try? JSONDecoder().decode([NativeCaptionTrack].self, from: data) else { return }
            DispatchQueue.main.async {
                guard let self, generation == self.captionTracksGeneration else { return }
                if tracks != self.captionTracks { self.captionTracks = tracks }
            }
        }
    }

    /// O que depende da camada escolhida: efeitos, parâmetros e o inspetor.
    @Published private var inlineKeys: [KeyframeItem] = []
    func keysForLayer(_ layer: Int64) -> [KeyframeItem]? {
        groupInnerSelection?.layer == layer ? inlineKeys : keyframes[layer]
    }

    private func refreshInlineKeys() {
        guard let target = groupInnerSelection else { if !inlineKeys.isEmpty { inlineKeys = [] }; return }
        let fresh = engine.keyframes(forLayer: target.layer).map { key in
            KeyframeItem(property: (key["property"] as? NSNumber)?.uint32Value ?? 0,
                paramIndex: (key["paramIndex"] as? NSNumber)?.uint32Value ?? 0,
                effectIndex: (key["effectIndex"] as? NSNumber)?.uint32Value ?? 0,
                time: (key["time"] as? NSNumber)?.int32Value ?? 0,
                value: (key["value"] as? NSNumber)?.floatValue ?? 0,
                interpolation: (key["interpolation"] as? NSNumber)?.uint32Value ?? 0,
                timelineVisible: (key["timelineVisible"] as? NSNumber)?.boolValue ?? true)
        }
        if fresh != inlineKeys { inlineKeys = fresh }
    }

    /// 1.1.4 (par do Android `selectionDetails`): o detalhe das OUTRAS camadas
    /// escolhidas, para o contorno do lote no palco. O palco lia uma por uma a cada
    /// desenho, no lock do modelo que o render segura. Não publica: muda junto com
    /// o `detail`/`layers`, que já redesenham o palco.
    private(set) var selectionDetails: [Int64: [String: Any]] = [:]
    private func refreshSelectionDetails(primary: Int64?) {
        guard selection.count > 1 else {
            if !selectionDetails.isEmpty { selectionDetails = [:] }
            return
        }
        // Otimização geral (par do `queryDetails` do Android): as outras escolhidas num
        // lock só (`query_layer_details`), com o mesmo dicionário de `layerDetail`. O
        // laço de uma em uma fica de reserva.
        let others: [Int64] = Array(selection.filter { $0 != primary })
        if !others.isEmpty, let batch = others.withUnsafeBufferPointer({ buffer in
            engine.layerDetails(buffer.baseAddress!, count: UInt32(buffer.count))
        }) {
            var next: [Int64: [String: Any]] = [:]
            next.reserveCapacity(batch.count)
            for (id, detail) in batch { next[id.int64Value] = detail }
            selectionDetails = next
            return
        }
        var next: [Int64: [String: Any]] = [:]
        for id in others {
            if let d = engine.layerDetail(id) { next[id] = d }
        }
        selectionDetails = next
    }

    func refreshSelectedLayer(refreshEffectStack: Bool = true) {
        refreshInlineKeys()
        guard !preRenderPreparing, !preExportPreparing else { return }
        guard let layerId = primarySelection, started else {
            if !effects.isEmpty { effects = [] }
            if !decorations.isEmpty { decorations = [] }   // Omega aparência
            if !shapeFill.isEmpty { shapeFill = [] }
            if !effectParams.isEmpty { effectParams = [] }
            if !detail.isEmpty { detail = [:] }
            if !selectionDetails.isEmpty { selectionDetails = [:] }
            if !cameraLens.isEmpty { cameraLens = [] }
            return
        }
        if refreshEffectStack {
          let nextEffects = engine.effects(forLayer: layerId).map { row in
            EffectItem(effectId: (row["effectId"] as? NSNumber)?.uint32Value ?? 0,
                       typeId: (row["typeId"] as? NSNumber)?.uint32Value ?? 0,
                       name: row["name"] as? String ?? "",
                       enabled: row["enabled"] as? Bool ?? true,
                       paramCount: (row["paramCount"] as? NSNumber)?.uint32Value ?? 0,
                       known: row["known"] as? Bool ?? true,
                       role: (row["role"] as? NSNumber)?.uint32Value ?? 0)
        }
          // Omega aparência: as decorações de Borda e sombra ficam fora da lista de Efeitos.
          let common = nextEffects.filter { !$0.isDecoration }
          let decor = nextEffects.filter { $0.isDecoration }
          if common != effects { effects = common }
          if decor != decorations { decorations = decor }
        }
        let nextDetail = engine.layerDetail(layerId) ?? [:]
        if !NSDictionary(dictionary: nextDetail).isEqual(to: detail) { detail = nextDetail }
        refreshSelectionDetails(primary: layerId)
        let nextLens: [Float] = selectedLayer?.kind == 8 ? engine.cameraLens(layerId).map(\.floatValue) : []
        if nextLens != cameraLens { cameraLens = nextLens }
        refreshShapeFill(layerId)   // Omega aparência
        // Pose do rig 3D (0.1.8): ossos do modelo escolhido na Cena 3D.
        let nextBones: [Float] = sceneEditor && selectedLayer?.kind == 10 ? engine.modelBones(layerId).map(\.floatValue) : []
        if nextBones != poseBones { poseBones = nextBones }
        if poseBones.isEmpty && (rigPoseMode || poseBone >= 0) { rigPoseMode = false; poseBone = -1; skeletonPanel = false }
        refreshPoseGizmo(layerId)   // Esqueleto 3D (0.4.5): anéis do osso escolhido
        refreshHumanoid(layerId)   // AutoRig 3D (0.3.6)
        if panel == .mask || panel == .vector { refreshMasks() }
        if let effectId = selectedEffectId {
            loadParams(layerId: layerId, effectId: effectId)
        }
    }

    func loadParams(layerId: Int64, effectId: UInt32) {
        if selectedEffectId != effectId { selectedEffectId = effectId }
        let typeId = effects.first { $0.effectId == effectId }?.typeId ?? 0
        let nextParams = engine.effectParams(forLayer: layerId, effectId: effectId).map { row in
            let value = (row["value"] as? [NSNumber])?.map(\.floatValue) ?? [0, 0, 0, 0]
            let def = (row["defaultValue"] as? [NSNumber])?.map(\.floatValue) ?? [0, 0, 0, 0]
            let lo: Float = (row["min"] as? NSNumber)?.floatValue ?? 0
            let hi: Float = (row["max"] as? NSNumber)?.floatValue ?? 1
            // Sem a chave (ponte antiga) ou NaN: a faixa digitada é a do slider, nunca mais estreita.
            let rawHardMin: Float = (row["hardMin"] as? NSNumber)?.floatValue ?? lo
            let rawHardMax: Float = (row["hardMax"] as? NSNumber)?.floatValue ?? hi
            let hardLo: Float = rawHardMin.isNaN ? lo : Swift.min(rawHardMin, lo)
            let hardHi: Float = rawHardMax.isNaN ? hi : Swift.max(rawHardMax, hi)
            // O motor fala pt-BR: rótulo, opções e unidade saem traduzidos pela identidade.
            let index = (row["index"] as? NSNumber)?.uint32Value ?? 0
            let text = fxLocalizedParam(typeId, index: Int(index), label: row["label"] as? String ?? "", unit: row["unit"] as? String ?? "",
                                        options: row["enumLabels"] as? [String] ?? [])
            let section = (row["section"] as? NSNumber)?.intValue ?? 0
            let sectionId = row["sectionId"] as? String ?? ""
            return EffectParamItem(flags: (row["flags"] as? NSNumber)?.uint32Value ?? 0, index: index,
                                   type: (row["type"] as? NSNumber)?.uint32Value ?? 0,
                                   label: text.label,
                                   unit: text.unit,
                                   paramId: row["id"] as? String ?? "",
                                   value: value,
                                   defaultValue: def,
                                   minValue: lo,
                                   maxValue: hi,
                                   hardMin: hardLo,
                                   hardMax: hardHi,
                                   animated: row["animated"] as? Bool ?? false,
                                   enumLabels: text.options,
                                   section: section,
                                   sectionId: sectionId,
                                   sectionLabel: fxLocalizedSection(typeId, ordinal: section, sectionId: sectionId, label: row["sectionLabel"] as? String ?? ""),
                                   sectionToggle: (row["sectionToggle"] as? NSNumber)?.intValue ?? -1,
                                   sectionOpen: (row["sectionOpen"] as? NSNumber)?.boolValue ?? true,
                                   tip: fxLocalizedTip(typeId, index: Int(index), tip: row["tip"] as? String ?? ""),
                                   // Omega efeitos (P0-1): apresentação resolvida pelo motor.
                                   control: (row["control"] as? NSNumber)?.intValue ?? 0,
                                   step: (row["step"] as? NSNumber)?.floatValue ?? 0,
                                   origin: (row["origin"] as? NSNumber)?.floatValue ?? 0,
                                   enumStyle: (row["enumStyle"] as? NSNumber)?.intValue ?? 0,
                                   rowFlags: (row["rowFlags"] as? NSNumber)?.uint32Value ?? 1)
        }
        if nextParams != effectParams { effectParams = nextParams }
    }

    @Published var selectedEffectId: UInt32?
    private struct TimelineEffectEditor: Equatable {
        let layer: Int64
        let effect: UInt32
        let remap: Bool
        let owner: UUID
    }
    @Published private var timelineEffectEditor: TimelineEffectEditor?
    private var effectCurveEditor: TimelineEffectEditor?

    func showTimelineEffectEditor(_ layer: Int64, effect: UInt32, remap: Bool, owner: UUID) {
        let next = TimelineEffectEditor(layer: layer, effect: effect, remap: remap, owner: owner)
        if timelineEffectEditor != next { timelineEffectEditor = next }
    }

    func hideTimelineEffectEditor(_ layer: Int64, effect: UInt32, owner: UUID) {
        guard timelineEffectEditor?.owner == owner,
              timelineEffectEditor?.layer == layer, timelineEffectEditor?.effect == effect else { return }
        timelineEffectEditor = nil
    }

    func clearEffectParameterFocus(owner: UUID) {
        if timelineEffectEditor == nil || timelineEffectEditor?.owner == owner { selectedEffectId = nil }
    }

    func canEditTimelineKeyframe(_ layer: Int64, property: UInt32, effectId: UInt32) -> Bool {
        guard property == 30 || property == 31 || property == 44 else { return true }
        guard editingSelection.count == 1, primarySelection == layer,
              let editor = timelineEffectEditor, editor.layer == layer else { return false }
        return property == 30 ? editor.remap : editor.effect == effectId
    }

    /// 1.1.5 (feedback: "antes dava para mover vários keyframes da camada de ajuste; agora
    /// move a camada inteira e tocar abre Efeitos"): os losangos da camada de ajuste são
    /// os keyframes dela com a camada escolhida OU solta. Tocar escolhe os do instante e
    /// arrastar os move; o painel Efeitos só abre pelo botão Efeitos.
    func canSelectAdjustmentKeySummary(_ layer: Int64) -> Bool {
        guard timelineEffectEditor == nil || primarySelection != layer, !timelineLayerSelectMode,
              groupInnerSelection == nil,
              let item = layers.first(where: { $0.id == layer }) else { return false }
        return item.opensAdjustmentEffects && !item.locked
    }

    /// Feedback 10/12 ("mover vários keyframes funciona na camada de ajuste e não na
    /// normal"): o losango do RESUMO da camada escolhida (texto, imagem, vídeo...) arrasta
    /// TODOS os keyframes do instante — transformação e efeitos —, com ou sem o painel do
    /// efeito aberto. Par do Android: `canDragTimelineSummaryKeys` (EditorStore.kt).
    func canDragTimelineSummaryKeys(_ layer: Int64) -> Bool {
        guard !timelineLayerSelectMode, groupInnerSelection == nil,
              editingSelection.count == 1, primarySelection == layer,
              let item = layers.first(where: { $0.id == layer }) else { return false }
        return !item.locked
    }

    struct EffectFocusRequest {
        let layer: Int64
        let type: UInt32
        let previous: Set<UInt32>
        var curveEffect: UInt32? = nil
        var curveParam: UInt32? = nil
    }
    var pendingEffectFocus: EffectFocusRequest?
    /// O + do trilho tocado com a curva aberta: Efeitos reabre já no catálogo.
    var pendingEffectAdd = false
    var requestedEffectFocusId: UInt32? {
        guard let request = pendingEffectFocus, request.layer == primarySelection else { return nil }
        return effects.last { effect in
            effect.typeId == request.type && (request.curveEffect.map { effect.effectId == $0 }
                ?? !request.previous.contains(effect.effectId))
        }?.effectId
    }
    func addEffectAndFocus(_ type: UInt32, layer: Int64) {
        // 0.3.2: efeito Hyper só com o acesso (a folha de efeitos já abre a tela bloqueada).
        if HyperEffectGate.locked(typeId: type) { toast = AureaText.t("hyper_effect_locked"); return }
        // Efeito que será pago numa versão futura: grátis agora, só o aviso (nada é bloqueado).
        if fxEffectFuturePaid(type) { toast = AureaText.t("effect_future_paid_notice") }
        let previous = Set(effects.map(\.effectId))
        pendingEffectFocus = EffectFocusRequest(layer: layer, type: type, previous: previous)
        seenEffectIds[layer] = previous
        engine.run { $0.addEffect(type, toLayer: layer, at: UInt32.max) }
    }

    // --- Fantoche no palco (PuppetStage.swift; espelho de EditorStore.puppet*) ---
    func puppetPins(_ layer: Int64, effect: Int32) -> [Float] { engine.puppetPins(layer, effect: effect).map(\.floatValue) }
    func puppetMesh(_ layer: Int64, effect: Int32) -> [Float] { engine.puppetMesh(layer, effect: effect).map(\.floatValue) }
    func puppetAddPin(_ layer: Int64, effect: Int32, u: Float, v: Float) -> Int32 {
        if status.playing != 0 { playPause() }
        let pin = engine.puppetAddPin(layer, effect: effect, u: u, v: v)
        if pin >= 0 { refreshModel(force: true) }
        return pin
    }
    /// Arrasto ao vivo; `continuing` = mesmo gesto (um passo de desfazer); auto-key do palco.
    func puppetMovePin(_ layer: Int64, effect: Int32, pin: Int32, u: Float, v: Float, continuing: Bool) -> Bool {
        if status.playing != 0 { playPause() }
        return engine.puppetMovePin(layer, effect: effect, pin: pin, u: u, v: v, autoKey: autoKeyTransforms, continuing: continuing)
    }
    func puppetRemovePin(_ layer: Int64, effect: Int32, pin: Int32) {
        if engine.puppetRemovePin(layer, effect: effect, pin: pin) { refreshModel(force: true) }
    }
    // 1.1.6 — rig do Fantoche (PuppetStage.swift; espelho de EditorStore.puppetRig*).
    func puppetRig(_ layer: Int64, effect: Int32) -> [Float] { engine.puppetRig(layer, effect: effect).map(\.floatValue) }
    /// Uma edição do rig; `continuing` = mesmo gesto de régua (um passo de desfazer). Devolve o código do motor.
    @discardableResult
    func puppetRigEdit(_ layer: Int64, effect: Int32, op: Int32, a: Int32, b: Int32 = 0, values: [Float] = [],
                       continuing: Bool = false) -> Int32 {
        if status.playing != 0 { playPause() }
        let result = engine.puppetRigEdit(layer, effect: effect, op: op, a: a, b: b, values: values.map { NSNumber(value: $0) },
                                          autoKey: autoKeyTransforms, continuing: continuing)
        if result >= 0 && !continuing { refreshModel(force: true) }
        return result
    }
    func puppetRigNames(_ layer: Int64, effect: Int32) -> [String] { engine.puppetRigNames(layer, effect: effect) }
    func puppetRigRename(_ layer: Int64, effect: Int32, param: Int32, name: String) {
        if engine.puppetRigRename(layer, effect: effect, param: param, name: name) { refreshModel(force: true) }
    }
    // 1.2.0 (F9) — Deformadores (DeformerStage.swift; espelho de EditorStore.deformer*).
    func deformers(_ layer: Int64, effect: Int32) -> [Float] { engine.deformers(layer, effect: effect).map(\.floatValue) }
    /// Uma edição dos deformadores; `continuing` = mesmo gesto (um passo de desfazer). Devolve o código do motor.
    @discardableResult
    func deformerEdit(_ layer: Int64, effect: Int32, op: Int32, a: Int32, b: Int32 = 0, values: [Float] = [],
                      continuing: Bool = false, autoKey: Bool? = nil) -> Int32 {
        if status.playing != 0 { playPause() }
        let result = engine.deformerEdit(layer, effect: effect, op: op, a: a, b: b, values: values.map { NSNumber(value: $0) },
                                         autoKey: autoKey ?? autoKeyTransforms, continuing: continuing)
        if result >= 0 && !continuing { refreshModel(force: true) }
        return result
    }
    /// kind 0 = deformadores, 1 = parâmetros.
    func deformerNames(_ layer: Int64, effect: Int32, kind: Int32) -> [String] { engine.deformerNames(layer, effect: effect, kind: kind) }
    func deformerRename(_ layer: Int64, effect: Int32, kind: Int32, index: Int32, name: String) {
        if engine.deformerRename(layer, effect: effect, kind: kind, index: index, name: name) { refreshModel(force: true) }
    }
    /// 0.4.5: gira os pinos de `mask` em volta do pino `pivot` (o dedo de (u0, v0) a (u1, v1)); um passo por gesto.
    func puppetRotatePins(_ layer: Int64, effect: Int32, pivot: Int32, mask: Int32, u0: Float, v0: Float, u1: Float, v1: Float,
                          continuing: Bool) -> Bool {
        if status.playing != 0 { playPause() }
        return engine.puppetRotatePins(layer, effect: effect, pivot: pivot, mask: mask, u0: u0, v0: v0, u1: u1, v1: v1,
                                       autoKey: autoKeyTransforms, continuing: continuing)
    }
    // --- Rig 2D de rosto no palco (FaceRigStage.swift; espelho de EditorStore.faceRig*) ---
    /// 10 alças (u, v) e o estado dos pontos (0 proporções, 1 só olhos, 2 olhos e boca, 3 à mão).
    func faceRigHandles(_ layer: Int64, effect: Int32) -> [Float] { engine.faceRigHandles(layer, effect: effect).map(\.floatValue) }
    /// Acha os pontos de novo nos pixels (um passo de desfazer): 2 olhos e boca, 1 só olhos, 0 proporções.
    /// 18/12/2026 (par do Android, vitals da 1.2.2): a rede de rosto leva segundos no
    /// aparelho fraco; na main, travava a tela. Roda fora da main; `done` volta na main.
    private var faceRigDetecting = false
    func faceRigAutoPlace(_ layer: Int64, effect: Int32, done: (() -> Void)? = nil) {
        guard !faceRigDetecting else { return }
        if status.playing != 0 { playPause() }
        faceRigDetecting = true
        let native = engine
        DispatchQueue.global(qos: .userInitiated).async { [weak self] in
            let quality = native.faceRigAutoPlace(layer, effect: effect)
            DispatchQueue.main.async {
                guard let self else { return }
                self.faceRigDetecting = false
                if quality >= 0 { self.refreshModel(force: true) }
                done?()
            }
        }
    }
    /// Arrasto de uma alça; `continuing` = mesmo gesto (um passo de desfazer).
    func faceRigMoveHandle(_ layer: Int64, effect: Int32, handle: Int32, u: Float, v: Float, continuing: Bool) -> Bool {
        if status.playing != 0 { playPause() }
        return engine.faceRigMoveHandle(layer, effect: effect, handle: handle, u: u, v: v, continuing: continuing)
    }
    /// Rig 2D v2 "Separar em partes" (EditorStore.faceRigSplitParts): a imagem vira
    /// uma pré-composição com uma camada por parte e o nulo "Controle do rig". O
    /// motor trabalha fora da main; o véu mostra o andamento. No fim abre a
    /// pré-composição com o Controle escolhido e o cartão do rig dele aberto.
    func faceRigSplitParts(_ layer: Int64, effect: Int32) {
        guard !importingMedia, effect >= 0 else { return }
        if status.playing != 0 { playPause() }
        let label = AureaText.t("face_rig_splitting")
        importingMedia = true
        operationMessage = label
        let native = engine
        let poll = Timer.scheduledTimer(withTimeInterval: 0.15, repeats: true) { [weak self] _ in
            Task { @MainActor in
                guard let self, self.importingMedia else { return }
                let done = min(max(native.faceRigSplitProgress(), 0), 1)
                self.operationMessage = "\(label) \(Int(done * 100))%"
            }
        }
        DispatchQueue.global(qos: .userInitiated).async { [weak self] in
            var controller: Int64 = 0
            let rig = native.faceRigSplitParts(layer, effect: effect, controller: &controller)
            DispatchQueue.main.async {
                poll.invalidate()
                guard let self else { return }
                self.importingMedia = false
                guard rig > 0 else { self.toast = AureaText.t("face_rig_split_failed"); return }
                self.syncAfterEdit()
                self.openGroup(rig)
                if controller != 0 {
                    self.select(layerId: controller, additive: false)
                    self.pendingEffectFocus = EffectFocusRequest(layer: controller, type: FaceRigStageState.type, previous: [])
                }
                self.toast = AureaText.t("face_rig_split_done")
            }
        }
    }
    /// Aurea Live2D num toque (EditorStore.characterCreate): rosto achado, partes
    /// separadas; piscando e respirando ou parado (`characterAlive`). Fica na mesma timeline.
    func characterCreate(_ layer: Int64) {
        guard !importingMedia else { return }
        let alive = characterAlive
        if status.playing != 0 { playPause() }
        let label = AureaText.t("l2d_creating")
        importingMedia = true
        operationMessage = label
        let native = engine
        let poll = Timer.scheduledTimer(withTimeInterval: 0.15, repeats: true) { [weak self] _ in
            Task { @MainActor in
                guard let self, self.importingMedia else { return }
                let done = min(max(native.faceRigSplitProgress(), 0), 1)
                self.operationMessage = "\(label) \(Int(done * 100))%"
            }
        }
        DispatchQueue.global(qos: .userInitiated).async { [weak self] in
            let made = native.characterCreate(layer, alive: alive)
            DispatchQueue.main.async {
                poll.invalidate()
                guard let self else { return }
                self.importingMedia = false
                guard made > 0 else {
                    // Errc (core/Result.hpp): cada motivo com o aviso dele.
                    switch -made {
                    case 3: self.toast = AureaText.t("l2d_create_failed")
                    case 5: self.toast = AureaText.t("sh_layers_locked_unlock_to_edit")
                    case 8, 9: self.toast = AureaText.t("msg_import_image_space_full")
                    default: self.toast = AureaText.t("l2d_create_error")
                    }
                    return
                }
                self.characterRevision += 1
                self.syncAfterEdit()
                self.select(layerId: made, additive: false, openOptions: false)
                self.toast = AureaText.t(alive ? "l2d_created" : "l2d_created_still")
            }
        }
    }
    /// Põe o Rig 2D de rosto na camada escolhida (ou abre o que ela já tem); o
    /// motor acha os pontos ao pôr. Grátis.
    func addFaceRig() {
        guard let layer = primarySelection else { return }
        let type = FaceRigStageState.type
        if effects.contains(where: { $0.typeId == type }) {
            pendingEffectFocus = EffectFocusRequest(layer: layer, type: type, previous: [])
        } else {
            addEffectAndFocus(type, layer: layer)
        }
    }
    /// A ferramenta Fantoche (a entrada "Rig" da doca): abre o cartão do efeito
    /// na camada escolhida — cria se ainda não tem — já no modo de pinos.
    func openPuppetTool() {
        guard let layer = primarySelection else { return }
        let type = PuppetStageState.type
        PuppetStageState.shared.pendingEdit = layer
        if effects.contains(where: { $0.typeId == type }) {
            pendingEffectFocus = EffectFocusRequest(layer: layer, type: type, previous: [])
        } else {
            addEffectAndFocus(type, layer: layer)
        }
        openPanel(.effects)
    }

    /// 0.4.5 "Remover fundo" (par de EditorStore.removeBackground): o efeito na camada
    /// de vídeo/imagem (o existente ou um novo, com desfazer) e, no vídeo, a análise do
    /// clipe já começa no motor. O cartão do efeito abre no painel Efeitos.
    func removeBackground(_ layer: Int64) {
        if status.playing != 0 { playPause() }
        if primarySelection != layer { select(layerId: layer, openOptions: false) }
        let effectId = engine.bgRemoveApply(layer: layer)
        guard effectId >= 0 else { toast = AureaText.t("bg_remove_failed"); return }
        pendingEffectFocus = EffectFocusRequest(layer: layer, type: fxEffectTypeId(bgRemoveEffectKey), previous: [])
        refreshModel(force: true)
        openPanel(.effects)
    }

    /// 1.1.1: o Area Deep Light é pago (AureaHyper). Par de EditorStore.areaDeepLightLocked.
    var areaDeepLightLocked: Bool { HyperEffectGate.locked(typeId: fxEffectTypeId("aurea.color.area_deep_light")) }

    func openAreaDeepLight(_ source: Int64, afterCatalog: Bool = false) {
        // Pago: toda entrada (barra do topo, modo de edição, catálogo) passa por aqui.
        if areaDeepLightLocked {
            hyperEffectPrompt = PaidItem.effect(fxEffectTypeId("aurea.color.area_deep_light"), name: AureaText.t("deep_light_title"))
            return
        }
        let layer = source == 0 ? nil : selectedLayer?.id == source ? selectedLayer : layers.first { $0.id == source }
        guard source == 0 || (layer != nil && layer?.locked == false) else { return }
        if status.playing != 0 { pause() }
        let direct = groupInnerSelection == nil && (layer?.kind == 1 || layer?.kind == 2)
        let target = LayerRef(id: direct ? source : 0)
        if afterCatalog { areaDeepLightAfterCatalog = target }
        else { areaDeepLightTarget = target }
    }

    func presentAreaDeepLightAfterCatalog() {
        presentDepthSceneAfterCatalog()
        guard let target = areaDeepLightAfterCatalog else { return }
        areaDeepLightAfterCatalog = nil
        areaDeepLightTarget = target
    }

    /// AureaEnchance Image 1.0: a foto da camada, 2x ou 4x (par de EditorStore.openImageEnhance).
    func openImageEnhance(_ source: Int64) {
        guard let layer = editingLayers.first(where: { $0.id == source }), layer.kind == 2, !layer.locked,
              AureaEngine.imageEnhanceAvailable else {
            toast = AureaText.t("image_enhance_error")
            return
        }
        if status.playing != 0 { pause() }
        imageEnhanceTarget = LayerRef(id: source)
    }

    func imageEnhanceApplied() {
        refreshModel(force: true)
        toast = AureaText.t("image_enhance_done")
        toastAction = ToastActionItem(label: AureaText.t("common_undo")) { [weak self] in self?.undo() }
    }

    /// 1.1.6 Cena 3D (IA): a imagem/vídeo escolhido (par de EditorStore.openDepthScene).
    func openDepthScene(_ source: Int64, afterCatalog: Bool = false) {
        guard let layer = editingLayers.first(where: { $0.id == source }), layer.kind == 1 || layer.kind == 2, !layer.locked else {
            toast = AureaText.t("depth_scene_error_source")
            return
        }
        if status.playing != 0 { pause() }
        if afterCatalog { depthSceneAfterCatalog = LayerRef(id: source) }
        else { depthSceneTarget = LayerRef(id: source) }
    }

    func presentDepthSceneAfterCatalog() {
        guard let target = depthSceneAfterCatalog else { return }
        depthSceneAfterCatalog = nil
        depthSceneTarget = target
    }

    /// A cena pronta: a camada do fundo escolhida com o Relevo 3D aberto em Efeitos.
    func openDepthSceneResult(_ layer: Int64, cameraKept: Bool) {
        refreshModel(force: true)
        toast = AureaText.t(cameraKept ? "depth_scene_camera_kept" : "depth_scene_done")
        guard layers.contains(where: { $0.id == layer }) else { return }
        select(layerId: layer, openOptions: false)
        pendingEffectFocus = EffectFocusRequest(layer: layer, type: fxEffectTypeId("aurea.ai.depth_relief"), previous: [])
        openPanel(.effects)
    }

    @discardableResult
    func applyAreaDeepLightMaps(_ layer: Int64) -> Bool {
        guard started, layers.contains(where: { $0.id == layer && ($0.kind == 1 || $0.kind == 2) && !$0.locked }) else { return false }
        let type = fxEffectTypeId("aurea.color.area_deep_light")
        let before = omegaEffectIds(ofType: type, layer: layer)
        let existing = before.last { id in
            engine.effectParams(forLayer: layer, effectId: id).contains { row in
                (row["index"] as? NSNumber)?.intValue == 12 &&
                    (row["value"] as? [NSNumber])?.first?.floatValue == areaDeepLightMapsOutput
            }
        }
        let effect: UInt32
        if let existing {
            effect = existing
        } else {
            beginGesture(AureaText.t("deep_light_maps_action"))
            defer { endGesture() }
            engine.run { $0.addEffect(type, toLayer: layer, at: UInt32.max) }
            let known = Set(before)
            guard let added = omegaEffectIds(ofType: type, layer: layer).last(where: { !known.contains($0) }) else { return false }
            engine.run { $0.setEffect(added, forLayer: layer, paramIndex: 12, value: areaDeepLightMapsOutput) }
            effect = added
        }
        select(layerId: layer)
        pendingEffectFocus = EffectFocusRequest(layer: layer, type: type, previous: Set(before).subtracting([effect]))
        openPanel(.effects)
        return true
    }

    var primarySelection: Int64? { groupInnerSelection?.layer ?? selection.first }
    var editingSelection: Set<Int64> { groupInnerSelection.map { Set([$0.layer]) } ?? selection }
    var editingLayers: [LayerItem] {
        if let target = groupInnerSelection { return (groupInnerRows[target.group] ?? []).map(\.layer) }
        return layers
    }


    /// A camada escolhida, para os painéis.
    var selectedLayer: LayerItem? {
        guard let id = primarySelection else { return nil }
        if let inner = groupInnerSelection {
            return groupInnerRows[inner.group]?.first { $0.layer.id == inner.layer }?.layer
        }
        return layers.first { $0.id == id }
    }

    var selectedEffectCatalogKind: UInt32 { selectedLayer?.effectCatalogKind ?? 0 }

    // =========================================================================
    // Comandos — a UI inteira passa por aqui
    // =========================================================================
    /// Envolve um bloco de comandos e manda o lote UMA vez. É o desenho do
    /// `CommandBatch` do Android: um arrasto que mexe em posição e opacidade
    /// custa UMA travessia de fronteira, não duas.
    func mutate(_ body: (AureaEngine) -> Void) {
        guard started else { return }
        if toastAction != nil { toastAction = nil }
        engine.beginBatch()
        body(engine)
        _ = engine.flush()
    }

    /// Fecha a edição do painel 3D que ainda espera o envio (90/250 ms); nil sem nada pendente.
    var flushPanel3D: (() -> Void)?

    /// Refaz a malha inteira (material do texto 3D ou da imagem 3D) fora da main. A malha leve
    /// fica pronta em até 0,4 s e segue no mesmo toque, como antes; num texto longo em aparelho
    /// lento ela leva segundos: aí entra o véu de ocupado, que segura os toques.
    func rebuildMesh(_ work: @escaping () -> Bool, done: @escaping (Bool) -> Void) {
        guard !importingMedia else { return }
        final class Outcome { var applied = false }
        let outcome = Outcome(), group = DispatchGroup(), project = projectGeneration
        DispatchQueue.global(qos: .userInitiated).async(group: group) { outcome.applied = work() }
        if group.wait(timeout: .now() + 0.4) == .success { done(outcome.applied); return }
        importingMedia = true
        operationMessage = AureaText.t("msg_preparando")
        group.notify(queue: .global(qos: .userInitiated)) {
            DispatchQueue.main.async { [weak self] in
                guard let self else { return }
                self.importingMedia = false
                if self.projectGeneration == project { done(outcome.applied) }
            }
        }
    }

    // Desfazer/refazer podem mover ou apagar os keyframes escolhidos: a seleção da timeline some.
    // A mudança 3D pendente vai antes: chegando depois, ela refazia o que o Desfazer tirou.
    func undo() { flushPanel3D?(); clearTimelineKeySelection(); noteHistoryRevision(); engine.run { $0.undo() }; syncAfterEdit(); MockupState.shared.reread(); restoreTrackingAfterHistory() }
    func redo() { flushPanel3D?(); clearTimelineKeySelection(); noteHistoryRevision(); engine.run { $0.redo() }; syncAfterEdit(); MockupState.shared.reread(); restoreTrackingAfterHistory() }

    /// Revisão do modelo quando o Desfazer/Refazer foi pedido; nula = nada a conferir.
    private var historyRevision: UInt32?
    private func noteHistoryRevision() {
        historyRevision = nil
        guard curveSelectedTime != nil, started, !openingProject, !exportPreparing, !exportBackgroundSavePending,
              !preRenderPreparing, !preExportPreparing else { return }
        var now = AureaStatus()
        if engine.readStatus(&now) { historyRevision = now.modelRevision }
    }
    /// Depois de Desfazer/Refazer: se o keyframe escolhido para a curva não existe mais, ninguém
    /// fica escolhido. O comando só vale no quadro seguinte do motor, então espera a revisão do
    /// modelo andar. Com a curva aberta não mexe: o editor troca de trecho sozinho (confere ao fechar).
    private func revalidateCurveKeyframe() {
        guard let asked = historyRevision, panel != .curve, status.modelRevision != asked else { return }
        historyRevision = nil
        guard let time = curveSelectedTime else { return }
        let keys = primarySelection.flatMap { keysForLayer($0) } ?? []
        let exists = keys.contains { key in
            key.time == time && key.property == curveProperty
                && (curveProperty < 31 || (key.effectIndex == curveEffect && key.paramIndex == curveParam))
        }
        if !exists { curveSelectedTime = nil }
    }
    private func restoreTrackingAfterHistory() {
        guard let id = primarySelection else { return }
        if !cameraFeatures.isEmpty {
            if engine.restoreCameraTrack(forLayer: id) { cameraSelectedCount = 0; refreshCameraTrackPoints() }
            else { cameraFeatures = []; cameraTarget = [] }
        }
        _ = engine.restoreMotionTrack(id); refreshMotionStatus()
    }

    func playPause() {
        pendingPlayhead = nil
        engine.run { $0.togglePlayback() }
        if status.playing != 0 { playheadStaleAfterPause = true }
        status.playing = status.playing == 0 ? 1 : 0
        followPlayback(status.playing != 0)
    }

    /// Toca a partir do cabeçote (o "Gravar voz" narra com o vídeo andando).
    func play() {
        pendingPlayhead = nil
        engine.run { $0.play() }
        status.playing = 1
        followPlayback(true)
    }

    /// Pause explicitly even if the last UI snapshot has not caught up yet.
    func pause() {
        pendingPlayhead = nil
        engine.run { $0.pause() }
        if status.playing != 0 { playheadStaleAfterPause = true }
        status.playing = 0
        followPlayback(false)
    }

    func startPreRender(_ direction: Int, groupLayer: Int64 = 0) {
        guard started, screen == .editor, !exporting, !exportPreparing, !openingProject, !importingMedia,
              !preRenderPreparing, !preRenderProgress.running else { return }
        pause()
        let request = PreRenderStartupRequest(), project = projectGeneration
        let native = engine, normalized = direction < 0 ? -1 : 1
        preRenderStartup = request
        preRenderCancelled = false
        preRenderPreparing = true
        preRenderProgress = PreRenderState()
        lifecycleQueue.async { [weak self] in
            let code: Int32
            if request.isCancelled { code = 25 }
            else if groupLayer == 0 { code = native.startPreRender(direction: Int32(normalized)) }
            else { code = native.startGroupPreRender(groupLayer, direction: Int32(normalized)) }
            if request.isCancelled { native.cancelPreRender() }
            DispatchQueue.main.async {
                guard let self, self.preRenderStartup === request else { return }
                self.preRenderStartup = nil
                self.preRenderPreparing = false
                guard self.started, self.projectGeneration == project else { return }
                if !request.isCancelled {
                    self.updatePreRenderProgress()
                    if code != 0, self.preRenderProgress.error != Int(code) {
                        self.toast = AureaText.t("prerender_failed", Self.preRenderErrorText(Int(code)))
                    }
                }
            }
        }
    }

    func cancelPreRender() {
        preRenderCancelled = true
        preRenderStartup?.cancel()
        // Cancellation only flips native flags and takes short state locks.
        // It must enter while lifecycleQueue is still preparing the snapshot.
        // started is cleared on Main before that queue can destroy the host.
        if started { engine.cancelPreRender() }
    }

    // =========================================================================
    // Pre Render & Pre Export (1.0.2). O trecho, a qualidade, o "cabe ~Xs" e os
    // trechos desatualizados moram no motor (EnginePreRenderRange.cpp); aqui
    // só o espelho para o painel e a régua (o Android tem o mesmo, EditorStore).
    // =========================================================================
    func openPreRenderPanel() {
        guard started else { return }
        if status.playing != 0 { pause() }
        preRenderPanelOpen = true
        refreshPreRenderPanel()
    }

    func closePreRenderPanel() { preRenderPanelOpen = false }

    /// Leituras curtas do motor (sem E/S além do espaço livre do disco).
    func refreshPreRenderPanel() {
        guard started, !preRenderPreparing, !preExportPreparing else { return }
        let range = PreRenderRangeState(engine.preRenderRange())
        if range != preRenderRange { preRenderRange = range }
        if preRenderPanelOpen {
            var fits: [Int: PreRenderFitState] = [:]
            for d in [1, 2, 4, 8] { fits[d] = PreRenderFitState(engine.preRenderFit(Int32(d), mode: Int32(preRenderMode))) }
            if fits != preRenderFits { preRenderFits = fits }
        }
        let values = engine.preExportStatus()
        let complete = values.count > 1 && values[1].boolValue
        let export = PreExportState(values, path: complete ? engine.preExportPath() : "")
        if export.error != 0, export.error != 25, !export.running, preExport.running, preExportFailedShown != export.error {
            preExportFailedShown = export.error
            toast = AureaText.t("prx_preexport_failed", Self.preRenderErrorText(export.error))
        }
        if export != preExport { preExport = export }
        var stale: [Range<Int64>] = []
        for mode in [Int32(0), Int32(1)] {
            let pairs = engine.preRenderDirty(mode)
            var i = 0
            while i + 1 < pairs.count {
                let from = pairs[i].int64Value, to = pairs[i + 1].int64Value
                if to > from { stale.append(from..<to) }
                i += 2
            }
        }
        if stale != preRenderStale { preRenderStale = stale }
        if preExportWatching != nil, !export.playable { preExportWatching = nil }
    }

    /// 0 Início, 1 Fim, 2 Inteiro, 3 Limpar (o trecho é da sessão, no motor).
    func preRenderRangeAction(_ action: Int) {
        guard started, !preRenderPreparing, !preExportPreparing else { return }
        pause()
        _ = engine.preRenderRangeAction(Int32(action))
        refreshPreRenderPanel()
    }

    func changePreRenderQuality(_ divisor: Int) {
        let d = [1, 2, 4, 8].contains(divisor) ? divisor : 2
        preRenderQuality = d
        if started { engine.setPreRenderQuality(Int32(d)) }
    }

    func changePreRenderMode(_ mode: Int) {
        preRenderMode = mode > 0 ? 1 : 0
        refreshPreRenderPanel()
    }

    func preRenderGoStart() { seek(toFrame: preRenderRange.effectiveIn) }
    func preRenderGoEnd() { seek(toFrame: max(preRenderRange.effectiveIn, preRenderRange.effectiveOut - 1)) }

    /// Loop do trecho: a reprodução fica presa nele e repete; ligar toca do início dele.
    func setPreRenderLoop(_ on: Bool) {
        guard started else { return }
        engine.setPreRenderLoop(on)
        setLooping(on)
        if on { seek(toFrame: preRenderRange.effectiveIn); play() } else { pause() }
        refreshPreRenderPanel()
    }

    /// PreRender do trecho na qualidade escolhida (partida na fila do ciclo de vida, como o gesto).
    func startPreRenderRange() {
        guard started, screen == .editor, !exporting, !exportPreparing, !openingProject, !importingMedia,
              !preRenderPreparing, !preRenderProgress.running else { return }
        if preExportPreparing || preExport.running { toast = AureaText.t("prx_busy"); return }
        pause()
        let request = PreRenderStartupRequest(), project = projectGeneration
        let native = engine, divisor = preRenderQuality
        preRenderStartup = request
        preRenderCancelled = false
        preRenderPreparing = true
        preRenderProgress = PreRenderState()
        lifecycleQueue.async { [weak self] in
            let code: Int32
            if request.isCancelled { code = 25 }
            else { code = native.startPreRenderRange(Int32(divisor)) }
            if request.isCancelled { native.cancelPreRender() }
            DispatchQueue.main.async {
                guard let self, self.preRenderStartup === request else { return }
                self.preRenderStartup = nil
                self.preRenderPreparing = false
                guard self.started, self.projectGeneration == project else { return }
                if !request.isCancelled {
                    self.updatePreRenderProgress()
                    if code != 0, self.preRenderProgress.error != Int(code) {
                        self.toast = AureaText.t("prerender_failed", Self.preRenderErrorText(Int(code)))
                    }
                }
                self.refreshPreRenderPanel()
            }
        }
    }

    /// Pré-export do trecho: um MP4 pelo encoder do aparelho, guardado no cache do motor.
    func startPreExport() {
        guard started, screen == .editor, !exporting, !exportPreparing, !openingProject, !importingMedia,
              !preExportPreparing, !preExport.running else { return }
        if preRenderPreparing || preRenderProgress.running { toast = AureaText.t("prx_busy"); return }
        pause()
        preExportWatching = nil
        preExportPreparing = true
        preExportFailedShown = 0
        let native = engine, divisor = preRenderQuality, project = projectGeneration
        lifecycleQueue.async { [weak self] in
            let code = native.startPreExport(Int32(divisor))
            DispatchQueue.main.async {
                guard let self else { return }
                self.preExportPreparing = false
                guard self.started, self.projectGeneration == project else { return }
                if code != 0, code != 25 {
                    self.toast = AureaText.t("prx_preexport_failed", Self.preRenderErrorText(Int(code)))
                }
                self.refreshPreRenderPanel()
            }
        }
    }

    func cancelPreExport() {
        guard started else { return }
        engine.cancelPreExport()
        refreshPreRenderPanel()
    }

    /// Toca o pré-export pronto (vídeo decodificado em vez do render ao vivo).
    func watchPreExport() {
        guard preExport.playable else { return }
        pause()
        preExportWatching = preExport.path
    }

    /// O player parou em `seconds` do vídeo: o cabeçote vai ao quadro correspondente.
    func closePreExportPlayer(seconds: Double) {
        let export = preExport
        preExportWatching = nil
        guard seconds >= 0, export.outFrame > export.inFrame else { return }
        let frame = export.inFrame + Int64(seconds * export.fps)
        seek(toFrame: min(max(frame, export.inFrame), export.outFrame - 1))
    }

    private func updatePreRenderProgress() {
        let progress = PreRenderState(engine.preRenderProgress())
        if progress.error != 0, progress.error != preRenderProgress.error, !preRenderCancelled, progress.error != 25 {
            toast = AureaText.t("prerender_failed", Self.preRenderErrorText(progress.error))
        }
        if progress != preRenderProgress { preRenderProgress = progress }
    }

    static func preRenderErrorText(_ code: Int) -> String {
        switch code {
        case 6, 24: return AureaText.t("msg_recurso_nao_suportado_neste_aparelho")
        case 8, 9: return AureaText.t("msg_memoria_insuficiente_feche_outros_apps_e")
        case 10: return AureaText.t("msg_erro_ao_ler_ou_gravar_o")
        case 14: return AureaText.t("msg_nao_foi_possivel_decodificar_a_midia")
        // 1.0.8: mídia ausente diz o que fazer (Substituir mídia), como o Android.
        case 18: return AureaText.t("msg_a_midia_original_nao_esta_mais")
        case 19: return AureaText.t("msg_a_gpu_foi_reiniciada_tente_de")
        case 20: return AureaText.t("msg_memoria_de_video_gpu_insuficiente_baixe")
        case 28: return AureaText.t("msg_sem_espaco_no_aparelho_libere_espaco")
        // 1.0.6: o texto é "%1$@": um Int ali era objc_msgSend num inteiro (SIGSEGV, 2223).
        default: return AureaText.t("msg_erro_inesperado_codigo", String(code))
        }
    }

    /// Liga/desliga o relógio da timeline (um CADisplayLink só enquanto toca).
    private func followPlayback(_ playing: Bool) {
        if playing {
            guard playheadLink == nil else { return }
            let link = CADisplayLink(target: DisplayLinkProxy { [weak self] in self?.playheadTick() },
                                     selector: #selector(DisplayLinkProxy.step(_:)))
            link.add(to: .main, forMode: .common)
            playheadLink = link
        } else {
            playheadLink?.invalidate()
            playheadLink = nil
        }
    }

    /// Um quadro da tela: só o cabeçote do motor vai para a timeline.
    private func playheadTick() {
        guard started, !exportPreparing, !exportBackgroundSavePending, !preRenderPreparing, !preExportPreparing else { followPlayback(false); return }
        var out = AureaStatus()
        guard engine.readStatus(&out) else { return }
        if playheadClock.frame != out.playhead { playheadClock.frame = out.playhead }
        let smooth = out.playing != 0 ? engine.playheadPrecise() : .nan
        if !(smooth.isNaN && playheadClock.precise.isNaN) && smooth != playheadClock.precise { playheadClock.precise = smooth }
        if out.playing == 0 {
            followPlayback(false)
            refreshStatus()
        }
    }

    var navigationEnd: Int64 { EditorTimelineRefresh.enabled ? engine.navigationEnd() : Int64.max }
    func seek(toFrame requested: Int64) {
        let frame = min(max(0, requested), navigationEnd)
        pendingPlayhead = frame
        pendingPlayheadUntil = ProcessInfo.processInfo.systemUptime + 2
        engine.run { $0.seek(toFrame: frame) }; status.playhead = frame
        playheadClock.frame = frame
        if primarySelection != nil { refreshSelectedLayer() }
    }
    func step(_ frames: Int32) { pendingPlayhead = nil; engine.run { $0.stepFrames(frames) } }
    func setLoop(_ on: Bool) { engine.run { $0.setLoop(on) } }
    func setSpeed(_ speed: Float) { engine.run { $0.setPlaybackSpeed(speed) } }
    func setPreviewScale(num: UInt32, den: UInt32, auto: Bool) {
        engine.run { $0.setPreviewScaleNumerator(num, denominator: den, automatic: auto) }
    }
    func toggleMarker() { engine.run { $0.toggleMarker(Int64(status.playhead)) } }
    /// O playhead enquanto o dedo arrasta a régua. É otimismo LOCAL e curto: o
    /// valor do MOTOR volta no próximo `fill_status` e o substitui. Sem isto, o
    /// playhead só andaria a cada 200 ms e o scrub pareceria travado.
    /// Scrub LEVE da timeline (pinça parada, auto-rolagem na borda): o motor e o
    /// relógio do cabeçote andam a cada passo, mas o `status` publicado e a
    /// releitura dos painéis ficam para o fim do gesto (`optimisticPlayhead`).
    /// Publicar 60 vezes por segundo redesenhava o app inteiro e a pinça
    /// engasgava. Exige `scrubBegin` aberto.
    func timelineScrub(_ requested: Int64) {
        let frame = min(max(0, requested), navigationEnd)
        pendingPlayhead = frame
        pendingPlayheadUntil = ProcessInfo.processInfo.systemUptime + 2
        engine.run { $0.scrub(toFrame: frame) }
        if playheadClock.frame != frame { playheadClock.frame = frame }
    }
    /// 0.5.3 (par do Android, `DETAIL_PLAYBACK_NS`): última releitura do inspetor
    /// pedida pelo arrasto da régua.
    private var lastOptimisticDetail: TimeInterval = 0
    func optimisticPlayhead(_ requested: Int64) {
        let frame = min(max(0, requested), navigationEnd)
        pendingPlayhead = frame
        pendingPlayheadUntil = ProcessInfo.processInfo.systemUptime + 2
        guard status.playhead != frame else { return }
        status.playhead = frame
        playheadClock.frame = frame
        // 0.5.3: o inspetor era relido INTEIRO a cada passo do arrasto (até 60 por
        // segundo): efeitos, detalhe, lente, forma, ossos, máscaras e parâmetros, cada
        // consulta no lock do modelo que o render segura no preparo do quadro. Como no
        // Android, 10 leituras por segundo bastam enquanto o dedo anda, e sem a pilha
        // de efeitos (não depende do cabeçote). O valor final vem do `refreshStatus`,
        // quando o motor confirma o cabeçote (`playheadChanged`).
        guard primarySelection != nil else { return }
        let now = ProcessInfo.processInfo.systemUptime
        if now - lastOptimisticDetail >= 0.1 {
            lastOptimisticDetail = now
            refreshSelectedLayer(refreshEffectStack: false)
        }
    }
    /// Redesenha e reapresenta mesmo sem mudança no modelo: a janela voltou a
    /// aparecer, ou o palco mudou de tamanho (tela cheia).
    func invalidatePreview() { engine.run { $0.invalidate() } }

    /// Fecha o lote agora. Os setters de parâmetro de efeito NÃO fecham
    /// sozinhos (um arrasto de slider emite dezenas de valores por segundo), e
    /// o motor aplica todos no mesmo bloco — uma travessia por dedo, não por
    /// pixel. Diferir este `flush` para o próximo ciclo seria pior: o
    /// `beginBatch` do próximo gesto limpa o que ainda não foi enviado.
    func commitPendingCommands() {
        if toastAction != nil { toastAction = nil }
        _ = engine.flush()
    }

    /// Agrupa a seleção numa pré-composição (o "agrupar" do Android). Uma ação
    /// de desfazer, como qualquer outra edição.
    func groupSelection() {
        guard !selection.isEmpty else { return }
        let ids = layers.filter { selection.contains($0.id) }.map { NSNumber(value: $0.id) }
        let created = engine.precomposeLayers(ids, name: nil)
        if created < 0 {
            toast = AureaText.t("msg_nao_foi_possivel_agrupar_erro", String(-created))
            return
        }
        selection = [created]
        engine.selectLayers([NSNumber(value: created)])
        refreshModel(force: true)
    }

    /// The core groups the selected layers and applies the top layer's alpha
    /// to the whole remaining composition in a single history operation.
    func groupAndMaskSelection(exclude: Bool = false) {
        guard selection.count >= 2 else { return }
        if status.playing != 0 { playPause() }
        commitPendingCommands()
        let ids = layers.filter { selection.contains($0.id) }.map { NSNumber(value: $0.id) }
        let created = engine.groupAndMask(ids, exclude: exclude, name: AureaText.t("editor_grupo"))
        guard created > 0 else {
            if created < 0 { toast = AureaText.t("editor_group_mask_failed", Int(clamping: -created)) }
            return
        }
        clearTimelineKeySelection()
        timelineLayerSelectMode = false
        selectedMask = nil; selectedMaskPoint = nil; maskDrawing = false
        timelineFocus = nil; panel = .dock
        selection = [created]
        engine.selectLayers([NSNumber(value: created)])
        refreshModel(force: true)
        toast = AureaText.t("msg_agrupado_toque_em_editar_o_grupo")
    }

    /// Alternar grupo (app antigo): um grupo escolhido desagrupa; senão as escolhidas viram grupo.
    func toggleGroup() {
        if selection.count == 1, let only = selection.first, layers.first(where: { $0.id == only })?.kind == 12 { ungroup(only) }
        else { groupSelection() }
    }

    func ungroup(_ layerId: Int64) { ungroup(groups: [layerId]) }

    /// 1.1.5: grupos que o motor só não desfez por terem efeitos (par do
    /// `EditorStore.ungroupEffectsConfirm`). Não nulo = o aviso está na tela.
    @Published var ungroupEffectsConfirm: [Int64]?

    /// Desagrupa os grupos escolhidos num passo de desfazer (par do
    /// `EditorStore.ungroupPrecomps`). A seleção passa a ser a do motor: as
    /// camadas que saíram dos grupos (o refreshModel a lê das linhas).
    func ungroup(groups ids: [Int64], effectsToAdjustment: Bool = false) {
        let groups = layers.filter { ids.contains($0.id) && $0.kind == 12 }.map { NSNumber(value: $0.id) }
        guard !groups.isEmpty else { return }
        if status.playing != 0 { playPause() }
        commitPendingCommands()
        clearTimelineKeySelection()
        let why = engine.ungroupPrecomps(groups, effectsToAdjustment: effectsToAdjustment)
        refreshModel(force: true)
        // 1.1.5 ("Desfazer pré-composição"): recusado SÓ pelos efeitos do grupo —
        // pergunta se eles vão para uma camada de ajuste (ContentView mostra o aviso).
        if why == AureaEngine.ungroupEffectsReason && !effectsToAdjustment {
            let left = layers.filter { ids.contains($0.id) && $0.kind == 12 }.map(\.id)
            if !left.isEmpty { ungroupEffectsConfirm = left; return }
        }
        toast = why.isEmpty ? AureaText.t("msg_desagrupado")
                            : AureaText.t("msg_nao_da_para_desagrupar_o_resultado", AureaEngineText.reason(why))
    }

    /// Profundidade de grupo vista na última releitura (bug #6: troca de composição).
    private var lastPrecompDepth: UInt32 = 0
    /// A Edição (StudioView.swift) vale também dentro dos grupos: ela tem a navegação por níveis.
    var usesStudio: Bool { uiMode == AureaUiMode.edit }
    /// AUREACUT (CutScreen.swift): o cortador.
    var usesCut: Bool { uiMode == AureaUiMode.cut && !sceneEditor }
    /// "Vincular à trilha" (CutStore.swift): textos, figurinhas e camadas andam junto com o clipe de baixo.
    @Published var cutFollow = true

    /// Foto, texto e figurinha novos nascem com 3 s no AUREACUT (2 s nas outras interfaces).
    private func syncNewLayerSeconds() {
        engine.setNewLayerSeconds(uiMode == AureaUiMode.cut ? 3 : UiV2.shared.ligada ? 2 : 0)
    }

    /// Renomeia o projeto ABERTO (arquivo + capa), mantendo o editor nele.
    func renameCurrentProject(to newName: String) {
        guard let url = projectURL, url.deletingPathExtension().lastPathComponent != newName else { return }
        rename(ProjectFile(url: url, name: projectName, modified: Date(), sizeBytes: 0), to: newName)
    }

    @Published private(set) var timelineOnlySelection: Set<Int64> = []

    func select(layerId: Int64, additive: Bool = false, openOptions: Bool = true) {
        if groupInnerSelection != nil { groupInnerSelection = nil }   // 0.5.3: a de dentro sai
        let previousPrimary = primarySelection
        // A seleção de keyframes é de UMA camada: trocar a principal a descarta.
        if let keys = timelineKeySelection, additive || keys.layer != layerId { clearTimelineKeySelection() }
        if primarySelection != layerId { selectedMask = nil; selectedMaskPoint = nil; maskDrawing = false; pointPick = nil; focusPick = false; freehandPoints = []; panel = .none }
        if additive {
            var next = selection
            if next.contains(layerId) { next.remove(layerId) } else { next.insert(layerId) }
            engine.run { $0.selectLayers(next.map { NSNumber(value: $0) }) }
            selection = next
        } else {
            engine.run { $0.selectLayers([NSNumber(value: layerId)]) }
            selection = [layerId]
        }
        // Tocar de novo na MESMA camada (no palco, na timeline) não fecha o
        // efeito aberto: o cartão continuava na tela mas parava de reler os
        // valores, e mexer nele parecia não fazer nada (Text Transform no iOS).
        if previousPrimary != layerId || selection.count != 1 {
            selectedEffectId = nil
            timelineEffectEditor = nil
            effectCurveEditor = nil
            if pendingEffectFocus?.layer == previousPrimary { pendingEffectFocus = nil }
        }
        timelineOnlySelection = openOptions ? [] : selection
        if selection.count != 1 { panel = .none }
        refreshSelectedLayer()
    }

    func selectTimelineLayer(_ layerId: Int64) {
        select(layerId: layerId)
    }

    func clearSelection() {
        if groupInnerSelection != nil { groupInnerSelection = nil }
        timelineOnlySelection = []
        clearTimelineKeySelection()
        selectedMask = nil; selectedMaskPoint = nil; maskDrawing = false; masks = []
        engine.run { $0.clearSelection() }
        selection = []
        panel = .none
        selectedEffectId = nil
        timelineEffectEditor = nil
        effectCurveEditor = nil
        pendingEffectFocus = nil
        refreshSelectedLayer()
    }

    func openAddLayer() {
        if status.playing != 0 { engine.run { $0.pause() }; status.playing = 0 }
        panel = .none
        showAddLayer = true
    }

    func openPanel(_ target: PanelKind) {
        if panel == .curve && target != .curve {
            if target == .effects, let editor = effectCurveEditor, editor.layer == primarySelection,
               let effect = effects.first(where: { $0.effectId == editor.effect }) {
                pendingEffectFocus = EffectFocusRequest(layer: editor.layer, type: effect.typeId,
                    previous: [], curveEffect: editor.effect,
                    curveParam: curveProperty == 31 && curveEffect == editor.effect ? curveParam : nil)
            }
            effectCurveEditor = nil
        }
        timelineOnlySelection = []
        if status.playing != 0 { engine.run { $0.pause() }; status.playing = 0 }
        showAddLayer = false
        panel = target
        revalidateCurveKeyframe()
        if target == .mask { refreshMasks() }
        if target == .vector { vectorGroup = 0; vectorPath = 0; vectorFreehand = false; vectorPointTool = 0; vectorEditingPoints = false; refreshMasks() }
    }

    func refreshMasks() {
        guard let id = primarySelection else { masks = []; return }
        if panel == .vector {
            let data = engine.vectorPath(id, group: vectorGroup, path: vectorPath).map(\.floatValue)
            // Bit3 (camada 3D): a linha de perspectiva vem nos 3 últimos floats.
            let persp = data.count >= 12 && Int(data[6]) & 8 != 0
            guard data.count >= 9, data[8] >= 0, Int(data[8]) * 6 + 9 + (persp ? 3 : 0) == data.count else { masks = []; return }
            maskAffine = Array(data.prefix(6)); maskPerspective = persp ? Array(data.suffix(3)) : [0, 0, 1]
            masks = [MaskItem(id: 0, operation: 0, inverted: false, feather: 0, expansion: 0, opacity: 1, closed: data[7] > 0.5, keyed: Int(data[6]) & 4 != 0, points: Array(data.dropFirst(9).dropLast(persp ? 3 : 0)))]
            selectedMask = 0
            return
        }
        let data = engine.maskData(id).map(\.floatValue)
        guard data.count >= 7 else { masks = []; return }
        maskAffine = Array(data.prefix(6))
        var next: [MaskItem] = [], offset = 7
        for _ in 0..<Int(data[6]) {
            guard offset + 12 <= data.count else { break }
            let h = Array(data[offset..<(offset + 12)]), count = Int(data[offset + 7]) * 6
            offset += 12
            guard count >= 0, offset + count <= data.count else { break }
            next.append(MaskItem(id: UInt32(h[0]), operation: UInt32(h[1]), inverted: h[2] > 0.5,
                                 feather: h[3], expansion: h[4], opacity: h[5], closed: h[6] > 0.5, keyed: h[9] > 0.5,
                                 points: Array(data[offset..<(offset + count)]), keyCount: Int(h[8]), falloff: h[11] > 0.5 ? 1 : 0))
            offset += count
        }
        maskPerspective = offset + 3 <= data.count ? Array(data[offset..<(offset + 3)]) : [0, 0, 1]
        maskPinState = offset + 3 < data.count ? Int(data[offset + 3]) : -1
        masks = next
        if let selectedMask, !next.contains(where: { $0.id == selectedMask }) { self.selectedMask = nil; maskDrawing = false; selectedMaskPoint = nil }
    }

    var editingMask: MaskItem? { masks.first { $0.id == selectedMask } }

    func pinLayerMasks(_ pinned: Bool) {
        guard let id = primarySelection, engine.pinLayerMasks(id, pinned: pinned) else { return }
        refreshModel(force: true)
    }

    /// Canto ↔ curva do ponto escolhido (a regra é do motor).
    func toggleMaskPointCurve(_ point: Int) {
        guard let id = primarySelection, let mask = selectedMask else { return }
        _ = engine.toggleMaskPointCurve(id, mask: mask, point: UInt32(point))
        refreshModel(force: true); refreshMasks()
    }

    func setMaskPoints(_ points: [Float], closed: Bool, undo: Bool = true) {
        guard let id = primarySelection, let mask = selectedMask else { return }
        if panel == .vector {
            let values = [closed ? Float(1) : 0, Float(points.count / 6)] + points
            _ = engine.setVectorPath(id, group: vectorGroup, path: vectorPath, values: values.map { NSNumber(value: $0) }, continuing: !undo)
            refreshMasks(); return
        }
        _ = engine.setMaskPath(id, mask: mask, points: points.map { NSNumber(value: $0) }, closed: closed, undo: undo)
        refreshMasks()
    }

    func addMask(_ shape: Int) {
        guard let id = primarySelection else { return }
        let source = (detail["sourceSize"] as? [NSNumber] ?? []).map(\.floatValue)
        let w = max(1, source.first ?? Float(compositionWidth)), h = max(1, source.count > 1 ? source[1] : Float(compositionHeight))
        let mask = shape == 2
            ? engine.addMask(id, points: [], closed: false)
            : engine.addMaskPreset(id, preset: UInt32(shape), width: w, height: h)
        guard mask >= 0 else { toast = AureaText.t("ios_mask_add_failed"); return }
        refreshModel(force: true); refreshMasks(); selectedMask = UInt32(mask); maskDrawing = shape == 2; selectedMaskPoint = nil
    }

    /// Same back order as EditorScreen.shellBack on Android.
    func editorBack() {
        guard !aeImportExecuting else { return }
        if usesCut && cutBack(self, CutState.shared) { return }
        // Omega conteúdo (área 06): o modo de texto sai primeiro.
        if textEditLayer != nil { closeTextEdit(); return }
        if showAddLayer { showAddLayer = false }
        else if fullscreen { fullscreen = false }
        else if panel != .none && panel != .dock { panel = .none }
        else if !selection.isEmpty { clearSelection() }
        else if engine.precompDepth > 0 { _ = engine.closePrecomp(); resetGroupThumbnails(); refreshModel(force: true) }
        else { closeProject() }
    }

    func editorBackFromTimeline() {
        // 0.3.6: adicionando, o toque na timeline só fecha o adicionar (par do Android).
        // Relatório #12: um toque no vazio volta de uma vez à timeline geral (fecha o
        // painel E desseleciona); antes eram dois toques (par do Android).
        if showAddLayer { showAddLayer = false }
        else {
            if panel != .none && panel != .dock { panel = .none }
            clearSelection()
        }
    }

    var localPlayhead: Int32 {
        localFrame(for: primarySelection)
    }

    func localFrame(for id: Int64?) -> Int32 {
        if let inner = groupInnerSelection, id == inner.layer,
           let detail = engine.layerDetail(inner.layer), let frame = detail["localPlayhead"] as? NSNumber {
            return frame.int32Value
        }
        guard let layer = layers.first(where: { $0.id == id }) else { return Int32(clamping: status.playhead) }
        return Int32(clamping: status.playhead - Int64(layer.startFrame) + Int64(layer.offsetFrames))
    }

    func keyProperty(_ property: UInt32, value: Float) {
        guard let id = primarySelection else { return }
        mutate { $0.insertKeyframe(forLayer: id, property: property, time: localPlayhead, value: value) }
        refreshModel(force: true)
    }

    /// A property with a track is edited at the playhead, as on Android.
    /// Writing only its base transform would be hidden by the existing track.
    func editTransform(_ property: UInt32, value: Float) {
        guard let id = primarySelection, value.isFinite, !(selectedLayer?.locked ?? false) else { return }
        if let d = engine.layerDetail(id), keyTransformGroup(id, detail: d, changes: [property: value]) { return }
        let mask = (detail["animatedMask"] as? NSNumber)?.uint32Value ?? 0
        let keyMask = (detail["keyAtPlayhead"] as? NSNumber)?.uint32Value ?? 0
        let keyed = property < 32 && mask & (1 << property) != 0
        // Trilha animada com Auto-Key marca keyframe TAMBÉM na cena 3D (como no Android).
        if property < 15 && transformLayout(animated: keyed, keyHere: property < 32 && keyMask & (1 << property) != 0) {
            mutate { $0.layoutTransform(id, property: property, value: value) }
            refreshModel(force: true); return
        }
        if property < 15 {
            // Auto-Key ligado: o motor decide pela trilha viva (o `detail`
            // publicado pode estar um quadro atrás).
            mutate { $0.gestureKeyframe(forLayer: id, property: property, value: value, wholeGroup: false) }
            refreshModel(force: true)
            return
        }
        func vector(_ key: String) -> [Float] { (detail[key] as? [NSNumber] ?? []).map(\.floatValue) }
        mutate { engine in
            if property == 12 { engine.setOpacity(forLayer: id, value: value) }
            else if property >= 13 && property <= 14 {
                var v = vector("skew"); guard v.count >= 2 else { return }
                v[Int(property - 13)] = value; engine.setSkew(forLayer: id, x: v[0], y: v[1])
            } else if property < 12 {
                let group = Int(property / 3), axis = Int(property % 3)
                var v = vector(["position", "scale", "rotation", "anchor"][group]); guard v.count >= 3 else { return }
                v[axis] = value
                switch group {
                case 0: engine.setPosition(forLayer: id, x: v[0], y: v[1], z: v[2])
                case 1: engine.setScale(forLayer: id, x: v[0], y: v[1], z: v[2])
                case 2: engine.setRotation(forLayer: id, x: v[0], y: v[1], z: v[2])
                default: engine.setAnchor(forLayer: id, x: v[0], y: v[1], z: v[2])
                }
            }
        }
        refreshSelectedLayer()
    }

    /// Depois de uma edição que muda o modelo, relê. O motor publica
    /// `modelRevision` no status; aqui a releitura é imediata para o dedo não
    /// esperar o próximo tique.
    private func syncAfterEdit() { refreshStatus(); refreshModel() }

    // =========================================================================
    // Projetos
    // =========================================================================
    func refreshProjectList() {
        let fm = FileManager.default
        let urls = (try? fm.contentsOfDirectory(at: AureaPaths.documents,
                                                includingPropertiesForKeys: [.contentModificationDateKey, .fileSizeKey],
                                                options: [.skipsHiddenFiles])) ?? []
        var found: [ProjectFile] = []
        for url in urls where url.pathExtension.lowercased() == "aurea" {
            let values = try? url.resourceValues(forKeys: [.contentModificationDateKey, .fileSizeKey])
            found.append(ProjectFile(url: url,
                                     name: url.deletingPathExtension().lastPathComponent,
                                     modified: values?.contentModificationDate ?? .distantPast,
                                     sizeBytes: Int64(values?.fileSize ?? 0)))
        }
        switch sort {
        case .recent: found.sort { $0.modified > $1.modified }
        case .name: found.sort { $0.name.localizedCaseInsensitiveCompare($1.name) == .orderedAscending }
        case .longest: found.sort { $0.modified > $1.modified }
        case .size: found.sort { $0.sizeBytes > $1.sizeBytes }
        }
        if !searchQuery.isEmpty {
            found = found.filter { $0.name.localizedCaseInsensitiveContains(searchQuery) }
        }
        hasScannedProjectList = true
        projects = found
    }

    /// Cria um projeto e entra no editor. Mesma regra do Android: a resolução é
    /// o LADO MENOR (1080p em 9:16 = 1080×1920).
    @discardableResult
    func newProject(ratio: Double, shortSide: UInt32, fps: Double, title: String) -> Bool {
        guard ratio.isFinite, ratio > 0,
              Double(shortSide) * max(ratio, 1 / ratio) < Double(UInt32.max) else {
            toast = AureaText.t("msg_nao_foi_possivel_criar_o_projeto")
            return false
        }
        let width: UInt32 = ratio >= 1 ? UInt32((Double(shortSide) * ratio).rounded()) : shortSide
        let height: UInt32 = ratio >= 1 ? shortSide : UInt32((Double(shortSide) / ratio).rounded())
        return newProject(width: width, height: height, fps: fps, title: title)
    }

    /// `fps` livre (1–240; o núcleo encaixa 29,97 → 30000/1001). `background`
    /// (RGB sRGB) é o fundo com que a composição nasce, fora do histórico;
    /// nil = preto, como sempre (`home/ProjectMenu.kt`).
    @discardableResult
    func newProject(width: UInt32, height: UInt32, fps: Double, title: String, background: [Float]? = nil,
                    uiMode: UInt32 = AureaUiMode.composition) -> Bool {
        guard canChangeProject() else { return false }
        guard started else {
            toast = startError ?? AureaText.t("engine_not_ready")
            return false
        }
        let trimmed = title.trimmingCharacters(in: .whitespacesAndNewlines)
        if trimmed.isEmpty && !hasScannedProjectList { refreshProjectList() }
        let name = trimmed.isEmpty ? AureaText.t("project_new", projects.count + 1) : trimmed
        let created: Bool
        if let bg = background, bg.count >= 3 {
            created = engine.newProjectWidth(width, height: height, fps: fps, title: name,
                                             backgroundR: bg[0], g: bg[1], b: bg[2],
                                             a: bg.count > 3 && bg[3] < 0.5 ? 0 : 1)   // alfa 0 = "Transparente"
        } else {
            created = engine.newProjectWidth(width, height: height, fps: fps, title: name)
        }
        guard created else {
            toast = AureaText.t("msg_nao_foi_possivel_criar_o_projeto")
            return false
        }
        // A interface escolhida na folha entra ANTES do primeiro salvar: o arquivo já nasce nela.
        if uiMode != AureaUiMode.composition { _ = engine.setProjectUiMode(uiMode) }
        let url = uniqueProjectURL(name)
        // The engine already owns the new document. A failed first save must
        // never leave the previous project's path attached to that document.
        projectURL = url
        projectName = name
        projectGeneration = UUID()
        projectContentGeneration = UUID()
        missingModelTextures = nil; texturesTarget = nil
        mediaCreationRequest = UUID()
        guard engine.saveProject(url.path) else {
            toast = AureaText.t("ios_project_save_failed")
            return false
        }
        refreshProjectList()
        refreshModel(force: true)
        enterEditor()
        return true
    }

    func open(_ project: ProjectFile) async -> Bool {
        guard canChangeProject() else { return false }
        guard started else {
            toast = startError ?? AureaText.t("engine_not_ready")
            return false
        }
        mediaCreationRequest = UUID()
        openingProject = true
        let loader = engine
        let path = project.url.path
        let result: (ok: Bool, detail: String?, code: Int) = await withCheckedContinuation { continuation in
            mediaQueue.async {
                var loadError: NSString?
                var loadCode: Int32 = 0
                let loaded = loader.loadProject(path, error: &loadError, code: &loadCode)
                continuation.resume(returning: (loaded, loadError as String?, Int(loadCode)))
            }
        }
        openingProject = false
        guard result.ok else {
            let reason = AureaEngineText.reason(result.detail, code: result.code)
            toast = AureaText.t("msg_nao_foi_possivel_abrir_o_projeto", reason)
            return false
        }
        projectURL = project.url
        projectName = project.name
        projectGeneration = UUID()
        projectContentGeneration = UUID()
        missingModelTextures = nil; texturesTarget = nil
        let notice = engine.lastLoadNotice
        if notice != 0 {
            // A UI AVISA em vez de esconder (o mesmo critério do Android: §55,
            // §120, §124).
            var parts: [String] = []
            if notice & 1 != 0 { parts.append(AureaText.t("ios_load_notice_recovery")) }
            if notice & 2 != 0 { parts.append(AureaText.t("ios_load_notice_missing_sections")) }
            if notice & 4 != 0 { parts.append(AureaText.t("ios_load_notice_old_format")) }
            if notice & 8 != 0 { parts.append(AureaText.t("ios_load_notice_missing_media", Int(engine.lastLoadMissingAssets))) }
            toast = parts.joined(separator: " · ")
        }
        refreshModel(force: true)
        enterEditor()
        return true
    }

    func enterEditor() {
        engine.setContentBoundedPlayback(EditorTimelineRefresh.enabled)
        timelineOnlySelection = []
        timelineLayerSelectMode = false
        // Os ids de camada recomeçam em cada projeto: o keyframe escolhido, as trilhas e os
        // grupos abertos do projeto anterior apareciam em outra camada.
        clearTimelineKeySelection()
        timelineExpandedLayers = []
        timelineInlineGroups = []
        groupInnerRows = [:]
        groupInnerSelection = nil
        panel = .none
        fullscreen = false
        screen = .editor
    }

    func closeProject() {
        guard canChangeProject() else { return }
        mediaCreationRequest = UUID()
        textContentRequest = nil
        if sceneEditor { exitSceneEditor() }
        // Antes da gravação (ela drena a fila): o áudio seguia tocando na Home.
        stopPlayback()
        guard saveOnLeave(forceThumbnail: true) else { return }
        projectGeneration = UUID()
        maskToolLayers = []
        engine.clearSelection()
        transitionEditorTarget = nil
        areaDeepLightTarget = nil
        areaDeepLightAfterCatalog = nil
        screen = .home
        // 18/12 (item 10, "zoom sozinho ao sair"; par do Android EditorScreen): a troca de
        // tela é animada (ContentView, 0,5 s) e fechar o painel/tela cheia na MESMA troca
        // animava a prévia do editor que sai (mudava de tamanho = zoom). Fecham depois da
        // saída; o enterEditor também zera os dois, caso outro projeto abra antes.
        DispatchQueue.main.asyncAfter(deadline: .now() + 0.55) { [weak self] in
            guard let self, self.screen != .editor else { return }
            self.fullscreen = false
            self.panel = .none
        }
        refreshProjectList()
    }

    @discardableResult
    func saveProject(writeThumbnail: Bool) -> Bool {
        guard let url = projectURL else { return false }
        guard engine.saveProject(url.path) else {
            toast = AureaText.t("ios_save_failed")
            return false
        }
        if writeThumbnail {
            writeProjectThumbnail(name: url.deletingPathExtension().lastPathComponent)
            homeCardStale = false
        } else {
            homeCardStale = true
        }
        dirty = false
        return true
    }

    /// Relatório #7: a importação e a gravação dela seguem com o app no fundo (o iOS
    /// congelava o app no meio e a mídia nova nunca chegava ao arquivo).
    private var importBackgroundTask: UIBackgroundTaskIdentifier = .invalid
    private func beginImportBackgroundTask() {
        guard importBackgroundTask == .invalid else { return }
        importBackgroundTask = UIApplication.shared.beginBackgroundTask(withName: "aurea-importar") { [weak self] in
            self?.endImportBackgroundTask()
        }
    }
    private func endImportBackgroundTask() {
        guard importBackgroundTask != .invalid else { return }
        UIApplication.shared.endBackgroundTask(importBackgroundTask)
        importBackgroundTask = .invalid
    }

    private func saveImportedMedia() {
        guard let url = projectURL else { endImportBackgroundTask(); return }
        let generation = projectGeneration
        let operation = beginProjectOperation()
        let saver = engine
        autosaveQueue.async { [weak self] in
            let saved = saver.saveProject(url.path)
            DispatchQueue.main.async {
                guard let self else { return }
                self.endProjectOperation(operation)
                self.endImportBackgroundTask()
                guard self.projectGeneration == generation else { return }
                if saved { self.homeCardStale = true }
                else { self.toast = AureaText.t("ios_save_failed") }
            }
        }
    }

    /// A capa do projeto na Home. É o MESMO caminho do Android: o motor
    /// renderiza o quadro do cabeçote com a política de prévia e o arquivo vai
    /// para `Thumbs/<nome>.jpg`. Isto é uma MINIATURA — o preview continua indo
    /// direto para o CAMetalLayer, sem bitmap nenhum no meio.
    @discardableResult
    private func writeProjectThumbnail(name: String) -> Task<Void, Never> {
        let project = projectContentGeneration, sourceURL = projectURL
        let request = UUID()
        thumbnailRequest = request
        thumbnailTask?.cancel()
        let task = Task { @MainActor [weak self] in
            guard let self, !Task.isCancelled,
                  self.projectContentGeneration == project, self.projectURL == sourceURL else { return }
            guard let frame = await self.capturePreviewFrame(720, previewQuality: true) else {
                if self.thumbnailRequest == request, self.projectContentGeneration == project {
                    self.homeCardStale = true
                }
                return
            }
            let jpeg: Data? = await withCheckedContinuation { continuation in
                self.mediaQueue.async {
                    let image = UIImage.fromRGBA(frame.data, width: Int(frame.width), height: Int(frame.height))
                    continuation.resume(returning: image?.jpegData(compressionQuality: 0.82))
                }
            }
            // Publish only the current request. This also protects A -> B -> A
            // when the first capture was queued before either project switch.
            guard !Task.isCancelled, self.thumbnailRequest == request,
                  self.projectContentGeneration == project, self.projectURL == sourceURL else { return }
            guard let jpeg else { self.homeCardStale = true; return }
            let url = AureaPaths.thumbs.appendingPathComponent(name + ".jpg")
            do {
                try jpeg.write(to: url, options: .atomic)
                self.homeCardStale = false
                if self.screen == .home { self.refreshProjectList() }
            } catch { self.homeCardStale = true }
        }
        thumbnailTask = task
        return task
    }

    /// Exact capture can wait for local AI. Keep that wait off the main actor;
    /// retain the bridge until it returns; stop drains this queue before teardown.
    func capturePreviewFrame(_ maxDimension: UInt32, previewQuality: Bool = false) async -> (data: Data, width: UInt32, height: UInt32)? {
        guard started, !Task.isCancelled else { return nil }
        let native = engine, project = projectContentGeneration, sourceURL = projectURL
        let frame: (data: Data, width: UInt32, height: UInt32)? = await withCheckedContinuation { continuation in
            mediaQueue.async {
                var width: UInt32 = 0, height: UInt32 = 0
                let data = previewQuality
                    ? native.capturePreviewFrame(maxDimension, outWidth: &width, outHeight: &height)
                    : native.captureFrame(maxDimension, outWidth: &width, outHeight: &height)
                guard let data,
                      width > 0, height > 0 else { continuation.resume(returning: nil); return }
                continuation.resume(returning: (data, width, height))
            }
        }
        guard started, !Task.isCancelled, projectContentGeneration == project, projectURL == sourceURL else { return nil }
        return frame
    }

    /// Conta-gotas (0.4.5, par do `captureEyedropperBitmap` do Android): o quadro da prévia
    /// com o efeito `skipEffect` da camada `skipLayer` desligado SÓ nesta captura (o verde
    /// antes do Chroma Key). Sem efeito pedido (0 / −1) = a prévia comum. Sem desfazer.
    func captureEyedropperFrame(_ maxDimension: UInt32, skipLayer: Int64, skipEffect: Int32) async -> PreviewShot? {
        guard started, !Task.isCancelled else { return nil }
        let native = engine, project = projectContentGeneration, sourceURL = projectURL
        let shot: PreviewShot? = await withCheckedContinuation { continuation in
            mediaQueue.async {
                var width: UInt32 = 0, height: UInt32 = 0
                let data = native.captureEyedropperFrame(maxDimension, skipLayer: skipLayer, skipEffect: skipEffect,
                                                         outWidth: &width, outHeight: &height)
                guard let data, let image = UIImage.fromRGBA(data, width: Int(width), height: Int(height)) else {
                    continuation.resume(returning: nil)
                    return
                }
                continuation.resume(returning: PreviewShot(image: image, rgba: data, width: Int(width), height: Int(height)))
            }
        }
        guard started, !Task.isCancelled, projectContentGeneration == project, projectURL == sourceURL else { return nil }
        return shot
    }

    /// 0.5.3 (P0-10 / R-31): o nome de arquivo seguro em Documents — barra,
    /// barra invertida, dois-pontos e caracteres de controle viram "-". É a
    /// regra de sempre do arquivo do projeto; o export montava o destino com o
    /// título cru, e uma barra apontava para uma pasta que não existe (o render
    /// inteiro terminava e a montagem falhava com erro de E/S).
    nonisolated private static func safeFileName(_ name: String) -> String {
        let invalid = CharacterSet(charactersIn: "/\\:").union(.controlCharacters)
        return name.components(separatedBy: invalid).joined(separator: "-")
    }

    private func uniqueProjectURL(_ name: String) -> URL {
        let safe = Self.safeFileName(name)
        var url = AureaPaths.documents.appendingPathComponent(safe + ".aurea")
        var counter = 1
        while FileManager.default.fileExists(atPath: url.path) {
            url = AureaPaths.documents.appendingPathComponent("\(safe) \(counter).aurea")
            counter += 1
        }
        return url
    }

    /// `.aurea.bak`, `.aurea.tmp`, `.aurea.corrompido`, `.aurea.vN.bak`: as
    /// cópias de recuperação do motor andam com o projeto (um projeto novo com o
    /// mesmo nome nunca pode "recuperar" a cópia de outro).
    private func recoveryFamily(of url: URL) -> [URL] {
        let prefix = url.lastPathComponent + "."
        let siblings = (try? FileManager.default.contentsOfDirectory(at: url.deletingLastPathComponent(),
                                                                      includingPropertiesForKeys: nil)) ?? []
        return siblings.filter { $0.lastPathComponent.hasPrefix(prefix) }
    }

    func delete(_ project: ProjectFile) {
        let family = recoveryFamily(of: project.url)
        try? FileManager.default.removeItem(at: project.url)
        for url in family { try? FileManager.default.removeItem(at: url) }
        try? FileManager.default.removeItem(at: project.thumbnailURL)
        refreshProjectList()
    }

    func rename(_ project: ProjectFile, to newName: String) {
        let invalid = CharacterSet(charactersIn: "/\\:").union(.controlCharacters)
        let newName = newName.components(separatedBy: invalid).joined(separator: "-")
            .trimmingCharacters(in: .whitespacesAndNewlines)
        guard !newName.isEmpty else { return }
        let target = AureaPaths.documents.appendingPathComponent(newName + ".aurea")
        guard !FileManager.default.fileExists(atPath: target.path) else {
            toast = AureaText.t("ios_project_name_exists")
            return
        }
        let family = recoveryFamily(of: project.url)
        do { try FileManager.default.moveItem(at: project.url, to: target) } catch {
            toast = AureaText.t("msg_nao_foi_possivel_renomear", error.localizedDescription)
            return
        }
        for url in family {
            let suffix = String(url.lastPathComponent.dropFirst(project.url.lastPathComponent.count))
            try? FileManager.default.moveItem(at: url, to: target.deletingLastPathComponent()
                .appendingPathComponent(target.lastPathComponent + suffix))
        }
        if let from = try? Data(contentsOf: project.thumbnailURL) {
            try? from.write(to: AureaPaths.thumbs.appendingPathComponent(newName + ".jpg"))
            try? FileManager.default.removeItem(at: project.thumbnailURL)
        }
        if projectURL?.path == project.url.path { projectURL = target; projectName = newName }
        refreshProjectList()
    }

    // =========================================================================
    // Importação
    // =========================================================================
    private func canChangeProject() -> Bool {
        if openingProject { toast = AureaText.t("export_service_preparing"); return false }
        if preRenderPreparing { toast = AureaText.t("prerender_preparing"); return false }
        if preExportPreparing || preExport.running { toast = AureaText.t("prx_busy"); return false }
        if exporting { toast = AureaText.t("editor_mantenha_aurea_aberto_ate_terminar"); return false }
        if importingMedia { toast = operationMessage; return false }
        if !projectOperations.isEmpty { toast = AureaText.t("ios_importing_media"); return false }
        if modelOptimize != nil { toast = AureaText.t("ios_importing_media"); return false }
        return true
    }

    /// Keep the source document active until a queued native media operation
    /// has returned, including after its view has requested cancellation.
    func beginProjectOperation() -> UUID {
        let token = UUID()
        projectOperations.insert(token)
        return token
    }

    func endProjectOperation(_ token: UUID) { projectOperations.remove(token) }
    /// Atalho da Home: primeiro cria a composição na proporção da mídia e só
    /// depois a importa. O importador do editor pressupõe um projeto aberto.
    /// `ratio`: o formato do projeto quando a mídia não tem imagem (1.2.0: música de um edit = 16:9).
    func createFromMedia(url: URL, kind: ImportKind, ratio preferredRatio: Double? = nil) {
        guard canChangeProject() else { return }
        let request = UUID()
        mediaCreationRequest = request
        let scoped = url.startAccessingSecurityScopedResource()
        Task { @MainActor in
            defer { if scoped { url.stopAccessingSecurityScopedResource() } }
            var mediaWidth: CGFloat = 0
            var mediaHeight: CGFloat = 0
            switch kind {
            case .video:
                let asset = AVURLAsset(url: url)
                if let track = try? await asset.loadTracks(withMediaType: .video).first,
                   let size = try? await track.load(.naturalSize),
                   let transform = try? await track.load(.preferredTransform) {
                    let oriented = size.applying(transform)
                    mediaWidth = abs(oriented.width)
                    mediaHeight = abs(oriented.height)
                }
            case .image:
                if let source = CGImageSourceCreateWithURL(url as CFURL, nil),
                   let properties = CGImageSourceCopyPropertiesAtIndex(source, 0, nil) as? [CFString: Any] {
                    mediaWidth = CGFloat((properties[kCGImagePropertyPixelWidth] as? NSNumber)?.intValue ?? 0)
                    mediaHeight = CGFloat((properties[kCGImagePropertyPixelHeight] as? NSNumber)?.intValue ?? 0)
                }
            default: break
            }
            guard !Task.isCancelled, mediaCreationRequest == request, canChangeProject() else { return }
            let ratio = mediaWidth.isFinite && mediaHeight.isFinite && mediaWidth > 0 && mediaHeight > 0
                ? min(5.0, max(0.2, Double(mediaWidth / mediaHeight))) : (preferredRatio ?? 9.0 / 16.0)
            let width = UInt32((ratio >= 1 ? 1080.0 * ratio : 1080.0).rounded()) & ~UInt32(1)
            let height = UInt32((ratio >= 1 ? 1080.0 : 1080.0 / ratio).rounded()) & ~UInt32(1)
            let name = url.deletingPathExtension().lastPathComponent
            guard newProject(width: width, height: height, fps: 30, title: name) else { return }
            importMedia(url: url, kind: kind)
            _ = saveProject(writeThumbnail: false)
        }
    }

    /// Copia o arquivo escolhido para o sandbox (Media/) e importa. O motor
    /// guarda o caminho RELATIVO a Documents — é o que faz o mesmo .aurea
    /// abrir no Android e no iOS.
    /// Sequential media imports keep peak decoder/image memory bounded.
    /// `windows` (1.0.2): arquivos que já são o TRECHO cortado, em Media/
    /// (OmegaTrimmedImport). `trimUs` (AureaMCP `import_device_media`): o corte
    /// [in, out] em µs de cada vídeo — a camada já sai cortada (par do Android).
    func importMediaBatch(_ items: [(URL, Bool)], windows: [URL: MediaWindow] = [:], trimUs: (Int64, Int64)? = nil,
                          blendMode: UInt32? = nil) {
        guard !items.isEmpty, !importingMedia else { return }
        importingMedia = true
        beginImportBackgroundTask()
        operationMessage = AureaText.t("ios_importing_media")
        pause()
        let importer = engine
        // "Camada" da Edição: cada mídia numa linha própria, no cabeçote.
        let asOverlay = pendingOverlayImport, overlayFrame = status.playhead
        pendingOverlayImport = false
        let cut = uiMode == AureaUiMode.cut
        let mark: Int64 = cut ? cutMark() : 0
        let scoped = items.map(\.0).filter { $0.startAccessingSecurityScopedResource() }
        mediaQueue.async { [weak self] in
            defer { scoped.forEach { $0.stopAccessingSecurityScopedResource() } }
            var imported: [Int64] = [], failures = 0, layeredFailure: (Bool, Int64)?
            // 1.1.6: espaço de imagens do projeto cheio (motor: BudgetExceeded = 9) não é
            // "arquivo ilegível" (relato AureaMCP: rig gacha recusado a partir da 34ª PNG).
            var spaceFull = false
            // Omega bugs-034 mídia: áudio escolhido na seleção de mídia vira camada de áudio
            // (fora da "Camada" da Edição); a falha diz a frase do motor, como o "Música ou som".
            var audioIds: Set<Int64> = [], audioFailure: String?
            for (url, video) in items {
                do {
                    // 0.5.2: do tmp move (e a pasta sai); conteúdo repetido vira link do que já existe.
                    // 1.0.2: o trecho cortado já está em Media/.
                    let window = windows[url]
                    let destination: URL
                    if window != nil { destination = url } else { destination = try AureaPaths.importIntoMedia(url) }
                    let name = window?.name ?? url.deletingPathExtension().lastPathComponent
                    // 0.2.7 (EditorStore.importMediaBatch): GIF toca (quadros numa pré-composição) e
                    // PSD chega com as camadas — antes os dois viravam uma imagem parada. O motor lê
                    // o arquivo inteiro na importação, então a cópia sai depois.
                    let ext = url.pathExtension.lowercased()
                    let audio = !video && OmegaPickedMedia.kind(url) == .audio
                    let layered = !video && !audio && (ext == "gif" || ext == "psd")
                    let result = audio ? importer.importAudio(destination.path, name: name)
                        : video ? importer.importVideo(destination.path, name: name, windowStartUs: window?.windowStartUs ?? 0,
                                                       originRef: window?.originRef ?? "")
                        : ext == "gif" ? importer.importGIF(destination.path, name: name)
                        : ext == "psd" ? importer.importPSD(destination.path, name: name)
                        : AureaModel.importWebpOrImage(importer, destination, name: name)
                    if layered { try? FileManager.default.removeItem(at: destination) }
                    if result >= 0 {
                        // Corte do agente: a camada já sai cortada (o mesmo passo de desfazer da importação).
                        if video, let trim = trimUs, trim.1 > trim.0 {
                            _ = importer.applyImportTiming(result, durationFrames: 0, sourceInUs: trim.0, sourceOutUs: trim.1)
                        }
                        imported.append(result); if audio { audioIds.insert(result) }
                    }
                    else {
                        failures += 1
                        if !audio && -result == 9 { spaceFull = true }
                        if layered { layeredFailure = (ext == "gif", -result) }
                        else if window == nil { try? FileManager.default.removeItem(at: destination) }
                        if audio {
                            let raw = importer.lastImportError
                            audioFailure = raw.isEmpty ? AureaText.t("ios_import_failed_code", String(-result)) : AureaEngineText.sentence(raw, code: Int(-result))
                        }
                    }
                } catch { failures += 1 }
            }
            let ids = imported, failed = failures, layeredError = layeredFailure, audioOnly = audioIds, audioError = audioFailure
            let budgetFull = spaceFull
            DispatchQueue.main.async {
                guard let self else { return }
                // Antes de `importingMedia` cair: o AureaMCP lê o resultado quando ela cai.
                self.lastImportResult = (ids.count, failed, budgetFull)
                self.importingMedia = false
                if !ids.isEmpty {
                    if cut { self.landCutImports(ids, audio: audioOnly, overlay: asOverlay, at: overlayFrame, mark: mark) }
                    else if asOverlay { self.engine.run { e in ids.forEach { if !audioOnly.contains($0) { _ = e.moveClipToOverlay($0, atFrame: overlayFrame) } } } }
                    // 1.1.5: "Sobreposições" da Edição já entra com o modo de mesclagem (Tela).
                    if let blendMode { self.mutate { e in ids.forEach { if !audioOnly.contains($0) { e.setLayer($0, blendMode: blendMode) } } } }
                    if cut && !asOverlay, let first = ids.first(where: { !audioOnly.contains($0) }) {
                        // Na trilha principal ninguém fica escolhido; o cabeçote vai ao começo do que entrou.
                        self.clearSelection()
                        self.refreshModel(force: true)
                        if let row = self.layers.first(where: { $0.id == first }) { self.seek(toFrame: Int64(row.startFrame)) }
                    } else {
                        self.engine.selectLayers(ids.map { NSNumber(value: $0) })
                        self.selection = Set(ids)
                        self.refreshModel(force: true)
                    }
                    self.saveImportedMedia()
                } else {
                    self.endImportBackgroundTask()
                }
                if let layeredError { self.toast = AureaModel.layeredImportError(gif: layeredError.0, code: layeredError.1) }
                else if let audioError { self.toast = audioError }
                else if failed > 0 && budgetFull { self.toast = AureaText.t("msg_import_image_space_full") }
                else if failed > 0 { self.toast = AureaText.t("msg_nao_consegui_ler_esse_arquivo") }
            }
        }
    }

    /// 1.1.6: o último lote de `importMediaBatch` (entraram, falharam, espaço de imagens
    /// cheio). O AureaMCP responde com isto em vez de "ok" fixo (par do McpStoreHost).
    var lastImportResult: (imported: Int, failed: Int, spaceFull: Bool) = (0, 0, false)

    // =========================================================================
    // Omega adicionar (área 08): os navegadores em tela cheia, o lote do
    // navegador de mídia (duração e corte num passo de desfazer), o áudio da
    // biblioteca do app, o grupo vazio e o projeto como camada. As regras são
    // do motor (EngineOmegaAdd.cpp); par do EditorStore (Android).
    // =========================================================================
    /// "Ver tudo" da mídia (MediaBrowserView.swift), do áudio (AudioBrowserView.swift) e dos presets.
    @Published var omegaMediaBrowser = false
    @Published var omegaAudioBrowser = false
    @Published var omegaPresetsBrowser = false
    /// 01/2027: a biblioteca de modelos (Mockups.swift).
    @Published var mockupsBrowser = false

    /// Uma mídia escolhida no navegador (arquivo já exportado do Fotos), com a
    /// duração (imagem, quadros) ou o corte (vídeo, µs).
    struct OmegaMediaPick {
        let url: URL
        let video: Bool
        var durationFrames: Int64 = 0
        var trimInUs: Int64 = 0
        var trimOutUs: Int64 = 0
        /// 1.0.2: `url` já é o TRECHO cortado, dentro de Media/ (OmegaTrimmedImport).
        var window: MediaWindow? = nil
    }

    /// 1.0.2 "importar só o trecho cortado": o arquivo em Media/ é um trecho do
    /// original que começa em `windowStartUs` (régua do original); `originRef`
    /// diz de onde veio e `name` é o nome do original para a camada.
    struct MediaWindow {
        let windowStartUs: Int64
        let originRef: String
        let name: String
    }

    /// O "Adicionar" do navegador de mídia (P1-2): uma mídia por vez dentro de UM
    /// lote do motor — duração, corte e arranjo (`placement` 0 = mesmo início,
    /// 1 = em sequência, na ordem de `picks`) num passo de desfazer só.
    func importMediaPicks(_ picks: [OmegaMediaPick], placement: UInt32) {
        guard !picks.isEmpty, !importingMedia else { return }
        importingMedia = true
        beginImportBackgroundTask()
        operationMessage = AureaText.t("ios_importing_media")
        pause()
        let importer = engine
        mediaQueue.async { [weak self] in
            importer.beginImportBatch()
            var imported: [Int64] = [], failures = 0
            var audioFailure: String?
            var pickSpaceFull = false
            for pick in picks {
                do {
                    // 1.0.2: o trecho cortado já está em Media/ (e pode ser de outro projeto também).
                    let destination: URL
                    if pick.window != nil { destination = pick.url } else { destination = try AureaPaths.importIntoMedia(pick.url) }
                    let name = pick.window?.name ?? pick.url.deletingPathExtension().lastPathComponent
                    let ext = pick.url.pathExtension.lowercased()
                    let audio = !pick.video && OmegaPickedMedia.kind(pick.url) == .audio
                    let layered = !pick.video && (ext == "gif" || ext == "psd")
                    let result = audio ? importer.importAudio(destination.path, name: name)
                         : pick.video ? importer.importVideo(destination.path, name: name,
                                                                   windowStartUs: pick.window?.windowStartUs ?? 0,
                                                                   originRef: pick.window?.originRef ?? "")
                        : ext == "gif" ? importer.importGIF(destination.path, name: name)
                        : ext == "psd" ? importer.importPSD(destination.path, name: name)
                        : AureaModel.importWebpOrImage(importer, destination, name: name)
                    if layered { try? FileManager.default.removeItem(at: destination) }
                    if result >= 0 {
                        // Duração e corte no MESMO passo (o lote está aberto).
                        if !audio && !layered && (pick.durationFrames > 0 || pick.trimOutUs > pick.trimInUs) {
                            _ = importer.applyImportTiming(result, durationFrames: pick.video ? 0 : pick.durationFrames,
                                                           sourceInUs: pick.video ? pick.trimInUs : 0, sourceOutUs: pick.video ? pick.trimOutUs : 0)
                        }
                        imported.append(result)
                    } else {
                        failures += 1
                        if !audio && -result == 9 { pickSpaceFull = true }   // 1.1.6: espaço de imagens cheio
                        if audio {
                            let raw = importer.lastImportError
                            audioFailure = raw.isEmpty ? AureaText.t("ios_import_failed_code", String(-result))
                                : AureaEngineText.sentence(raw, code: Int(-result))
                        }
                        // O trecho reaproveitado pode ser de outro projeto: fica (a limpeza do armazenamento decide).
                        if !layered && pick.window == nil { try? FileManager.default.removeItem(at: destination) }
                    }
                } catch { failures += 1 }
            }
            // Fecha o passo de desfazer mesmo se algo falhou no meio.
            _ = importer.endImportBatch(imported.map { NSNumber(value: $0) }, placement: placement)
            let ids = imported, failed = failures, audioError = audioFailure, spaceFull = pickSpaceFull
            DispatchQueue.main.async {
                guard let self else { return }
                self.importingMedia = false
                if !ids.isEmpty {
                    self.engine.selectLayers(ids.map { NSNumber(value: $0) })
                    self.selection = Set(ids)
                    self.refreshModel(force: true)
                    self.saveImportedMedia()
                } else {
                    self.endImportBackgroundTask()
                }
                if let audioError { self.toast = audioError }
                else if failed > 0 && spaceFull { self.toast = AureaText.t("msg_import_image_space_full") }
                else if failed > 0 { self.toast = AureaText.t("msg_nao_consegui_ler_esse_arquivo") }
            }
        }
    }

    /// Áudio da biblioteca do app (já em Documents/Media): entra direto, sem cópia.
    func importAudioSource(_ url: URL, name: String) {
        guard !importingMedia else { return }
        guard FileManager.default.fileExists(atPath: url.path) else { toast = AureaText.t("msg_nao_consegui_ler_esse_arquivo"); return }
        importingMedia = true
        operationMessage = AureaText.t("ios_importing_media")
        pause()
        let importer = engine
        let mark: Int64 = uiMode == AureaUiMode.cut ? cutMark() : 0
        mediaQueue.async { [weak self] in
            let result = importer.importAudio(url.path, name: name)
            let raw = importer.lastImportError
            DispatchQueue.main.async {
                guard let self else { return }
                self.importingMedia = false
                if result < 0 {
                    self.toast = raw.isEmpty ? AureaText.t("ios_import_failed_code", String(-result)) : AureaEngineText.sentence(raw, code: Int(-result))
                    return
                }
                self.landCutSound(result, mark)
                self.engine.selectLayers([NSNumber(value: result)]); self.selection = [result]
                self.refreshModel(force: true)
                _ = self.saveProject(writeThumbnail: false)
            }
        }
    }

    /// O "Salvar" do resultado (P0-11): a gravação automática em Fotos falhou ou
    /// foi negada — tenta de novo (a sequência .zip fica em Arquivos).
    func retrySaveExportToPhotos() {
        guard let url = exportedURL, !exporting, !exportPublishing, exportedKind != .sequence else { return }
        publishExportToPhotos(url)
    }

    /// "Grupo vazio" (P1-5): uma composição vazia como camada, no cabeçote.
    func addEmptyGroup(_ name: String) {
        if status.playing != 0 { pause() }
        let id = engine.addEmptyGroup(name)
        if id >= 0 { selection = [id]; engine.selectLayers([NSNumber(value: id)]) }
        else { toast = AureaText.t("ios_error_code", String(-id)) }
        showAddLayer = false
        syncAfterEdit()
    }

    /// "Elemento/Projeto" (P1-6): outro projeto como camada de grupo, no cabeçote.
    func insertProjectAsLayer(_ url: URL, title: String) {
        if url.path == projectURL?.path { toast = AureaText.t("om_add_project_self"); return }
        guard !importingMedia else { return }
        importingMedia = true
        operationMessage = AureaText.t("ios_importing_media")
        pause()
        let importer = engine
        mediaQueue.async { [weak self] in
            let result = importer.insertProject(asLayer: url.path, name: title)
            let raw = importer.lastImportError
            DispatchQueue.main.async {
                guard let self else { return }
                self.importingMedia = false
                if result < 0 {
                    let reason = raw.isEmpty ? AureaText.t("ios_error_code", String(-result)) : AureaEngineText.sentence(raw, code: Int(-result))
                    self.toast = AureaText.t("om_add_project_failed", reason)
                    return
                }
                self.engine.selectLayers([NSNumber(value: result)]); self.selection = [result]
                self.refreshModel(force: true)
                _ = self.saveProject(writeThumbnail: false)
            }
        }
    }

    /// `atPlayhead`: o clipe entra no cabeçote (o vídeo gerado pela IA), não no zero.
    func importMedia(url: URL, kind: ImportKind, objectHDRI: Int64? = nil, atPlayhead: Bool = false, showHDRIBackground: Bool = false) {
        guard !importingMedia else { return }
        // Modelo 3D: o fluxo com orçamento de memória ("Otimizar modelo").
        if kind == .model { importModelFiles(urls: [url]); return }
        operationMessage = AureaText.t("ios_importing_media")
        importingMedia = true
        beginImportBackgroundTask()
        if status.playing != 0 { engine.run { $0.pause() }; status.playing = 0 }
        let scoped = url.startAccessingSecurityScopedResource()
        let name = url.deletingPathExtension().lastPathComponent
        let importer = engine
        let mark: Int64 = uiMode == AureaUiMode.cut ? cutMark() : 0
        mediaQueue.async { [weak self] in
            defer { if scoped { url.stopAccessingSecurityScopedResource() } }
            var result: Int64 = -1
            var failure = ""
            do {
                let destination = try AureaPaths.importIntoMedia(url)
                switch kind {
                case .video: result = importer.importVideo(destination.path, name: name)
                case .audio: result = importer.importAudio(destination.path, name: name)
                case .image: result = importer.importImageFile(destination.path, name: name)
                case .model: result = importer.importModel(destination.path, name: name)
                case .hdri:
                    if let objectHDRI { result = importer.importObjectHDRI(destination.path, layer: objectHDRI) }
                    else { result = importer.importHdri(destination.path, showAsBackground: showHDRIBackground) }
                }
                if result < 0 {
                    // A frase do motor sai no idioma do app (AureaEngineText).
                    let raw = importer.lastImportError
                    if kind == .hdri, let reason = AureaModel.hdriFailure(code: -result) { failure = reason }
                    else { failure = raw.isEmpty ? AureaText.t("ios_import_failed_code", String(-result)) : AureaEngineText.sentence(raw, code: Int(-result)) }
                    try? FileManager.default.removeItem(at: destination)
                }
            } catch { failure = AureaText.t("ios_import_copy_failed", error.localizedDescription) }
            let importedId = result, importFailure = failure
            DispatchQueue.main.async {
                guard let self else { return }
                self.importingMedia = false
                if kind == .audio && importFailure.isEmpty { self.landCutSound(importedId, mark) }
                if !importFailure.isEmpty { self.toast = importFailure; self.endImportBackgroundTask(); return }
                if kind == .hdri { self.toast = AureaText.t("eng_environment_imported") }
                else { self.engine.selectLayers([NSNumber(value: importedId)]); self.selection = [importedId] }
                self.refreshModel(force: true)
                if atPlayhead && kind != .hdri { self.moveToPlayhead(importedId) }
                self.saveImportedMedia()   // termina a tarefa de fundo depois de gravar
            }
        }
    }

    /// Modelos (Mockups.swift): importa o arquivo e entrega a camada nova; quem chama a leva para o modelo.
    func importForMockup(_ url: URL, kind: ImportKind, onLayer: @escaping (Int64) -> Void) {
        guard !importingMedia else { return }
        operationMessage = AureaText.t("ios_importing_media")
        importingMedia = true
        if status.playing != 0 { pause() }
        beginImportBackgroundTask()
        let scoped = url.startAccessingSecurityScopedResource()
        let name = url.deletingPathExtension().lastPathComponent
        let importer = engine
        mediaQueue.async { [weak self] in
            defer { if scoped { url.stopAccessingSecurityScopedResource() } }
            var result: Int64 = -1
            var failure = ""
            do {
                let destination = try AureaPaths.importIntoMedia(url)
                switch kind {
                case .video: result = importer.importVideo(destination.path, name: name)
                case .audio: result = importer.importAudio(destination.path, name: name)
                default: result = importer.importImageFile(destination.path, name: name)
                }
                if result < 0 {
                    let raw = importer.lastImportError
                    failure = raw.isEmpty ? AureaText.t("ios_import_failed_code", String(-result)) : AureaEngineText.sentence(raw, code: Int(-result))
                    try? FileManager.default.removeItem(at: destination)
                }
            } catch { failure = AureaText.t("ios_import_copy_failed", error.localizedDescription) }
            let imported = result, reason = failure
            DispatchQueue.main.async {
                guard let self else { return }
                self.importingMedia = false
                if !reason.isEmpty { self.toast = reason; self.endImportBackgroundTask(); return }
                onLayer(imported)
                self.saveImportedMedia()
            }
        }
    }

    /// "Gravar voz" (VoiceRecorder.swift): a narração já nasceu em Media/, então
    /// não há cópia — entra pelo MESMO `importAudio` (desfazer, waveform e export
    /// de sempre), com o nome "Voz N". O motor põe a camada no cabeçote; como a
    /// timeline pode ter tocado junto, o cabeçote volta antes ao quadro onde a
    /// gravação começou (um passo de desfazer só). Falhou: o arquivo sai.
    /// Par do Android: `EditorStore.importVoiceRecording`.
    func importVoiceRecording(_ url: URL, atFrame frame: Int64, interrupted: Bool) {
        guard started, !importingMedia else {
            try? FileManager.default.removeItem(at: url)
            toast = AureaText.t(importingMedia ? "ios_importing_media" : "voice_save_failed")
            return
        }
        pause()
        seek(toFrame: frame)
        let name = VoiceTake.nextName(prefix: AureaText.t("voice_layer_prefix"), existing: layers.map(\.name))
        operationMessage = AureaText.t("voice_saving")
        importingMedia = true
        let importer = engine
        let mark: Int64 = uiMode == AureaUiMode.cut ? cutMark() : 0
        mediaQueue.async { [weak self] in
            // O `import_audio` drena a fila (pausa + seek) antes de ler o cabeçote.
            let result = importer.importAudio(url.path, name: name)
            let raw = result < 0 ? importer.lastImportError : ""
            DispatchQueue.main.async {
                guard let self else { return }
                self.importingMedia = false
                if result < 0 {
                    try? FileManager.default.removeItem(at: url)
                    self.toast = raw.isEmpty ? AureaText.t("voice_save_failed") : AureaEngineText.sentence(raw, code: Int(-result))
                    return
                }
                self.landCutSound(result, mark, whole: true)
                self.engine.selectLayers([NSNumber(value: result)]); self.selection = [result]
                self.refreshModel(force: true)
                self.saveImportedMedia()
                self.toast = AureaText.t(interrupted ? "voice_interrupted" : "voice_saved")
            }
        }
    }

    /// HDRI que não entrou: o código do motor (Errc) vira a frase do motivo —
    /// a mesma tabela do EditorStore.hdriErrorText no Android.
    static func hdriFailure(code: Int64) -> String? {
        switch code {
        case 3, 10: return AureaText.t("msg_hdri_err_unreadable")
        case 6, 16, 17: return AureaText.t("msg_hdri_err_format")
        case 11, 14: return AureaText.t("msg_hdri_err_corrupt")
        case 8, 9: return AureaText.t("msg_hdri_err_too_large")
        default: return nil
        }
    }

    /// Bug 0.3.6 ("as configurações do texto 3D não mudam neste projeto"): a
    /// edição recusada pelo motor só fazia o painel voltar ao valor antigo. Errc
    /// de Engine::last_text3d_status → chave da frase; nil = aplicada/cancelada.
    /// A mesma tabela de text3dErrorMessage (Scene3DInputs.kt) no Android.
    static func text3DFailureKey(code: Int32) -> String? {
        switch code {
        case 0, 25: return nil                                           // Ok, Cancelled
        case 5: return "editor_camada_bloqueada_desbloqueie_editar"      // camada bloqueada
        case 8, 9: return "t3d036_err_memory"                            // memória do projeto
        case 6: return "t3d036_err_font"                                 // nenhuma fonte
        case 2: return "t3d036_err_geometry"                             // malha não sai
        case 17: return "msg_nao_foi_possivel_importar_a_imagem"         // textura
        default: return "t3d036_err_generic"
        }
    }

    /// Já avisou desta sequência de recusas (o arrasto manda uma a cada 90 ms).
    private var text3DFailureShown = false

    /// Resultado de uma edição de texto 3D: avisa o motivo uma vez por
    /// sequência de recusas; a próxima aceita libera o aviso. Devolve `applied`.
    @discardableResult
    func reportText3D(_ applied: Bool) -> Bool {
        if applied { text3DFailureShown = false; return true }
        if !text3DFailureShown, let key = AureaModel.text3DFailureKey(code: engine.lastText3DStatus()) {
            toast = AureaText.t(key)
            text3DFailureShown = true
        }
        return false
    }

    /// "Importar texturas": a layer do modelo e os arquivos que ele referencia e não achou (só o nome).
    struct MissingModelTextures: Identifiable { let id = UUID(); let layer: Int64; let names: [String] }
    @Published var missingModelTextures: MissingModelTextures?
    /// O modelo do último pedido: o alerta fecha antes de o seletor devolver os arquivos.
    private var texturesTarget: MissingModelTextures?

    /// Copy provider files while their security scope is held. Folder imports retain
    /// relative paths, so glTF buffers and model textures remain beside the model.
    func importModelFiles(urls: [URL], displayName: String? = nil) {
        guard !importingMedia else { toast = AureaText.t("ios_importing_media"); return }
        guard !urls.isEmpty else { toast = AureaText.t("msg_esse_arquivo_nao_e_um_modelo"); return }
        // Só o .mtl/texturas (o modelo já entrou antes sem eles): religa no
        // modelo 3D selecionado, pelo mesmo caminho de "Importar texturas".
        let sideExts: Set<String> = ["mtl", "bin", "png", "jpg", "jpeg", "webp", "tga", "bmp", "psd", "gif", "ktx2", "dds", "tif", "tiff"]
        if urls.allSatisfy({ sideExts.contains($0.pathExtension.lowercased()) }),
           let layer = primarySelection, !engine.modelFolder(layer).isEmpty {
            let req = MissingModelTextures(layer: layer, names: engine.modelMissingTextures(layer))
            texturesTarget = req
            importModelTextures(urls: urls)
            return
        }
        NSLog("Aurea model import: copying %ld selected item(s)", urls.count)
        let scoped = urls.filter { $0.startAccessingSecurityScopedResource() }
        operationMessage = AureaText.t("ios_importing_media")
        importingMedia = true
        if status.playing != 0 { engine.run { $0.pause() }; status.playing = 0 }
        let importer = engine
        mediaQueue.async { [weak self] in
            defer { scoped.forEach { $0.stopAccessingSecurityScopedResource() } }
            let fm = FileManager.default
            let modelExts: Set<String> = ["glb", "gltf", "fbx", "obj"]
            let name = urls[0].deletingPathExtension().lastPathComponent
            let root = AureaPaths.media.appendingPathComponent("Modelos", isDirectory: true)
            var folder = root.appendingPathComponent(name, isDirectory: true)
            var counter = 1
            while fm.fileExists(atPath: folder.path) {
                folder = root.appendingPathComponent("\(name)-\(counter)", isDirectory: true); counter += 1
            }
            var result: Int64 = -1
            var failure = ""
            var missing: [String] = []
            do {
                try fm.createDirectory(at: folder, withIntermediateDirectories: true)
                var candidates: [URL] = []
                for source in urls {
                    let target = folder.appendingPathComponent(source.lastPathComponent)
                    guard !fm.fileExists(atPath: target.path) else { continue }
                    try AureaPaths.copyImport(source, to: target)
                    var isDir: ObjCBool = false
                    if fm.fileExists(atPath: target.path, isDirectory: &isDir), isDir.boolValue {
                        if let walk = fm.enumerator(at: target, includingPropertiesForKeys: [.isRegularFileKey], options: [.skipsHiddenFiles]) {
                            let files = walk.allObjects.compactMap { $0 as? URL }.filter { modelExts.contains($0.pathExtension.lowercased()) }
                            candidates.append(contentsOf: files.sorted { $0.path < $1.path })
                        }
                    } else if target.pathExtension.lowercased() == "zip" {
                        let extracted = folder.appendingPathComponent("archive-\(UUID().uuidString)", isDirectory: true)
                        guard let files = AureaEngine.extractModelArchive(target.path, to: extracted.path) else {
                            throw NSError(domain: "AureaModelImport", code: 10,
                                userInfo: [NSLocalizedDescriptionKey: AureaText.t("msg_nao_consegui_ler_esse_arquivo")])
                        }
                        candidates.append(contentsOf: files.map { URL(fileURLWithPath: $0) }
                            .filter { modelExts.contains($0.pathExtension.lowercased()) })
                    } else if modelExts.contains(target.pathExtension.lowercased()) { candidates.append(target) }
                    else if target.pathExtension.isEmpty && ModelPlanInfo(importer.inspectModel(target.path)).valid {
                        candidates.append(target)
                    }
                }
                if let modelURL = candidates.first {
                    // A estimativa sugere uma qualidade. O importador confirma
                    // o que cabe com os recursos reais desse aparelho.
                    let plan = ModelPlanInfo(importer.inspectModel(modelURL.path))
                    let modelName = displayName ?? modelURL.deletingPathExtension().lastPathComponent
                    if plan.heavy && !plan.tooHeavy {
                        let request = ModelOptimizeRequest(path: modelURL.path, name: modelName, folder: folder, plan: plan)
                        DispatchQueue.main.async { [weak self] in
                            guard let self else { return }
                            self.importingMedia = false
                            self.modelOptimizeQuality = plan.recommended == 0 ? 1 : plan.recommended
                            self.modelOptimize = request
                        }
                        return
                    } else {
                        result = self?.runModelImport(importer, path: modelURL.path, name: modelName, quality: 0) ?? -1
                        if result < 0 {
                            failure = Self.modelImportFailure(importer, code: result)
                        } else { missing = importer.modelMissingTextures(result) }
                    }
                } else { failure = AureaText.t("msg_esse_arquivo_nao_e_um_modelo") }
            } catch { failure = AureaText.t("ios_import_copy_failed", error.localizedDescription) }
            if result < 0 { try? fm.removeItem(at: folder) }
            let importedId = result, importFailure = failure, stillMissing = missing
            NSLog("Aurea model import: %@", failure.isEmpty ? "completed" : "failed")
            DispatchQueue.main.async {
                guard let self else { return }
                self.importingMedia = false
                if !importFailure.isEmpty { self.toast = importFailure; return }
                self.engine.selectLayers([NSNumber(value: importedId)]); self.selection = [importedId]
                self.refreshModel(force: true)
                if !stillMissing.isEmpty { self.promptModelTextures(layer: importedId, names: stillMissing) }
                _ = self.saveProject(writeThumbnail: false)
            }
        }
    }

    // MARK: "Otimizar modelo" (orçamento de memória do import 3D)

    /// O plano que o motor devolve antes do import (Engine::inspect_model).
    /// Layout em AureaEngine.h (`inspectModel:`); a conta é toda do motor.
    struct ModelPlanInfo {
        let values: [Int64]
        init(_ raw: [NSNumber]) { values = raw.map { $0.int64Value } }
        private func at(_ i: Int) -> Int64 { i < values.count ? values[i] : 0 }
        var valid: Bool { at(0) != 0 }
        var exact: Bool { at(1) != 0 }
        var heavy: Bool { valid && at(2) != 0 }
        var tooHeavy: Bool { valid && at(3) != 0 }
        var recommended: Int { Int(max(0, min(2, at(4)))) }
        var triangles: Int64 { at(5) }
        func fits(_ q: Int) -> Bool { at(10 + max(0, min(2, q))) != 0 }
        func keptTriangles(_ q: Int) -> Int64 { at(16 + max(0, min(2, q))) }
        func textureCap(_ q: Int) -> Int { Int(at(19 + max(0, min(2, q)))) }
        /// Da mais fiel à mais leve; o Original só quando cabe.
        var offered: [Int] { [0, 1, 2] }
    }

    struct ModelOptimizeRequest: Identifiable {
        let id = UUID()
        let path: String
        let name: String
        let folder: URL
        let plan: ModelPlanInfo
    }
    @Published var modelOptimize: ModelOptimizeRequest?
    @Published var modelOptimizeQuality = 1
    /// 0.3.0: o que a sondagem da sequência de imagens achou (ImageSequenceSheet), antes de "Importar".
    @Published var sequenceDraft: ImageSequenceDraft?
    /// 0.3.0: plugins de efeito instalados (FxPluginTexts guarda os textos por idioma).
    @Published private(set) var plugins: [FxPluginInfo] = []
    /// 0.3.0: o relatório da última importação do After Effects (AeImportSheet).
    @Published var aeImportResult: AeImportResult?

    /// "1,2 mi" / "850 mil" — triângulos curtos para o alerta e o aviso.
    static func modelCount(_ n: Int64) -> String {
        if n >= 1_000_000 { return String(format: "%.1f %@", Double(n) / 1_000_000, AureaText.t("model3d_million")) }
        if n >= 1_000 { return "\(n / 1_000) \(AureaText.t("model3d_thousand"))" }
        return "\(n)"
    }

    /// Erro do import em texto: −9 (BudgetExceeded) é o "pesado demais" localizado.
    static func modelImportFailure(_ importer: AureaEngine, code: Int64) -> String {
        if code == -9 { return AureaText.t("model3d_too_heavy_after") }
        let detail = importer.lastImportError
        return detail.isEmpty ? AureaText.t("ios_import_failed_code", String(-code)) : AureaEngineText.sentence(detail, code: Int(-code))
    }

    /// O import de verdade (bloqueia: fila de mídia), com as etapas do motor
    /// localizadas no aviso de progresso enquanto roda.
    func runModelImport(_ importer: AureaEngine, path: String, name: String, quality: Int) -> Int64 {
        let timer = DispatchSource.makeTimerSource(queue: .main)
        timer.schedule(deadline: .now() + 0.15, repeating: 0.15)
        timer.setEventHandler { [weak self] in
            let p = Int(importer.importModelProgress())
            let stage: String
            switch p / 1000 {
            case 1: stage = AureaText.t("msg_lendo_o_arquivo")
            case 2: stage = AureaText.t("msg_geometria")
            case 3: stage = AureaText.t("msg_texturas")
            case 4: stage = AureaText.t("msg_otimizando")
            case 5, 6: stage = AureaText.t("msg_preparando")
            case 7: stage = AureaText.t("model3d_stage_simplifying")
            default: stage = AureaText.t("msg_importando")
            }
            self?.setOperationMessage("\(stage)… \((p % 1000) / 10)%")
        }
        timer.resume()
        let result = importer.importModel(path, name: name, quality: Int32(quality))
        timer.cancel()
        return result
    }

    private func setOperationMessage(_ text: String) { operationMessage = text }

    func dismissModelOptimize(_ request: ModelOptimizeRequest) {
        modelOptimize = nil
        try? FileManager.default.removeItem(at: request.folder)
    }

    /// O botão do alerta: importa com a qualidade escolhida.
    func confirmModelOptimize(_ request: ModelOptimizeRequest, quality: Int) {
        modelOptimize = nil
        guard !importingMedia else { return }
        operationMessage = AureaText.t("ios_importing_media")
        importingMedia = true
        if status.playing != 0 { engine.run { $0.pause() }; status.playing = 0 }
        let importer = engine
        mediaQueue.async { [weak self] in
            guard let self else { return }
            let result = self.runModelImport(importer, path: request.path, name: request.name, quality: quality)
            let failure = result < 0 ? Self.modelImportFailure(importer, code: result) : ""
            let missing = result < 0 ? [] : importer.modelMissingTextures(result)
            // Câmeras do arquivo já entraram na timeline (0.1.8): o olho da camada liga/desliga.
            let cameras = result < 0 ? 0 : importer.modelCameraCount(result)
            let report = importer.lastModelImport().map { $0.int64Value }
            if result < 0 { try? FileManager.default.removeItem(at: request.folder) }
            DispatchQueue.main.async {
                self.importingMedia = false
                if !failure.isEmpty { self.toast = failure; return }
                self.engine.selectLayers([NSNumber(value: result)]); self.selection = [result]
                self.refreshModel(force: true)
                if !missing.isEmpty { self.promptModelTextures(layer: result, names: missing) }
                else if cameras > 0 { self.toast = AureaText.t("model3d_cameras_added", Int(cameras)) }
                else if quality != 0, report.count >= 2, report[0] > report[1] {
                    self.toast = AureaText.t("model3d_optimized_toast", Self.modelCount(report[0]), Self.modelCount(report[1]))
                }
                _ = self.saveProject(writeThumbnail: false)
            }
        }
    }

    func promptModelTextures(layer: Int64, names: [String]) {
        let req = MissingModelTextures(layer: layer, names: names)
        texturesTarget = req; missingModelTextures = req
    }

    /// Abre "Importar texturas" para o modelo selecionado (o painel oferece quando falta algo).
    func askModelTextures() {
        guard let id = primarySelection else { return }
        let names = engine.modelMissingTextures(id)
        if !names.isEmpty && !engine.modelFolder(id).isEmpty { promptModelTextures(layer: id, names: names) }
    }

    /// As imagens (e o .mtl) escolhidas: copiadas para a pasta do modelo — com o
    /// nome que o MODELO grava quando o do seletor bate sem diferenciar
    /// maiúsculas — e o modelo é relido. O que ainda faltar reabre o pedido.
    func importModelTextures(urls: [URL]) {
        guard let req = texturesTarget, !urls.isEmpty, !importingMedia else { return }
        texturesTarget = nil; missingModelTextures = nil
        let folderPath = engine.modelFolder(req.layer)
        guard !folderPath.isEmpty else { return }
        let folder = URL(fileURLWithPath: folderPath, isDirectory: true)
        var wanted: [String: String] = [:]
        for n in req.names { wanted[n.lowercased()] = n }
        // O .mtl escolhido com outro nome vira o .mtl que o OBJ procura.
        let mtlNames = req.names.filter { $0.lowercased().hasSuffix(".mtl") }
        let missingMtl: String? = mtlNames.count == 1 ? mtlNames[0] : nil
        operationMessage = AureaText.t("msg_texturas") + "…"
        importingMedia = true
        let importer = engine
        mediaQueue.async { [weak self] in
            var copied = 0
            var copyFailure = ""
            for url in urls {
                let scoped = url.startAccessingSecurityScopedResource()
                defer { if scoped { url.stopAccessingSecurityScopedResource() } }
                let picked = url.lastPathComponent
                let named = wanted[picked.lowercased()] ?? (picked.lowercased().hasSuffix(".mtl") ? missingMtl : nil)
                let target = folder.appendingPathComponent(named ?? picked)
                // Fora da lista: entra, mas nunca por cima de um arquivo da pasta.
                if FileManager.default.fileExists(atPath: target.path) {
                    if named == nil { copied += 1; continue }
                }
                let staged = folder.appendingPathComponent(".texture-\(UUID().uuidString).pending")
                defer { try? FileManager.default.removeItem(at: staged) }
                do {
                    try AureaPaths.copyImport(url, to: staged)
                    let size = try staged.resourceValues(forKeys: [.fileSizeKey]).fileSize ?? 0
                    guard size > 0 else { throw NSError(domain: NSCocoaErrorDomain, code: NSFileReadCorruptFileError) }
                    if FileManager.default.fileExists(atPath: target.path) {
                        _ = try FileManager.default.replaceItemAt(target, withItemAt: staged)
                    } else { try FileManager.default.moveItem(at: staged, to: target) }
                    copied += 1
                } catch {
                    copyFailure = AureaText.t("ios_import_copy_failed", error.localizedDescription)
                    NSLog("Aurea model textures: copy failed %@", error.localizedDescription)
                }
            }
            let left = copied > 0 ? importer.reloadModelTextures(req.layer) : -1
            let failure = copied == 0 ? (copyFailure.isEmpty ? AureaText.t("msg_nao_consegui_ler_esse_arquivo") : copyFailure)
                : left < 0 ? AureaEngineText.sentence(importer.lastImportError, code: Int(-left)) : copyFailure
            let still = left > 0 ? importer.modelMissingTextures(req.layer) : []
            DispatchQueue.main.async {
                guard let self else { return }
                self.importingMedia = false
                self.refreshModel(force: true)
                if left >= 0 {
                    _ = self.saveProject(writeThumbnail: false)
                    if !still.isEmpty { self.promptModelTextures(layer: req.layer, names: still) }
                }
                if !failure.isEmpty { self.toast = failure }
                else if still.isEmpty { self.toast = AureaText.t("model_textures_done") }
            }
        }
    }

    enum ImportKind { case video, audio, image, model, hdri }

    func performMediaOperation(_ message: String, operation: @escaping (AureaEngine) -> String) {
        guard !importingMedia else { return }
        importingMedia = true; operationMessage = message
        if status.playing != 0 { engine.run { $0.pause() }; status.playing = 0 }
        let native = engine
        mediaQueue.async { [weak self] in
            let error = operation(native)
            DispatchQueue.main.async {
                guard let self else { return }
                self.importingMedia = false
                self.refreshModel(force: true)
                if !error.isEmpty { self.toast = AureaEngineText.sentence(error) }
                else { _ = self.saveProject(writeThumbnail: false) }
            }
        }
    }

    @Published var cameraFeatures: [Float] = []
    @Published private(set) var cameraTrackerProgress: Double?
    private(set) var cameraTrackerSource: Int64?
    private var cameraTrackerPoll: Task<Void, Never>?

    func monitorCameraTracker(source: Int64) {
        cameraTrackerSource = source
        cameraTrackerPoll?.cancel()
        cameraTrackerPoll = Task { @MainActor in
            while !Task.isCancelled {
                let status = self.engine.cameraTrackingStatus()
                guard (status["state"] as? NSNumber)?.intValue == 1 else {
                    self.cameraTrackerProgress = nil
                    return
                }
                let value = (status["progress"] as? NSNumber)?.doubleValue ?? 0
                if self.cameraTrackerProgress != value { self.cameraTrackerProgress = value }
                try? await Task.sleep(nanoseconds: 200_000_000)
            }
        }
    }
    @Published var cameraMultiSelect = false
    @Published var cameraTargetMode = false
    @Published var cameraTarget: [Float] = []
    @Published var cameraGoodPointsOnly = true
    @Published var cameraPointSize: Double = 3
    @Published var cameraContextMenu = false
    @Published var cameraSelectedCount: UInt32 = 0

    func refreshCameraTrackPoints() {
        cameraFeatures = engine.cameraTrackDetails(atFrame: status.playhead).map(\.floatValue)
        cameraTarget = engine.cameraTrackTarget(status.playhead).map(\.floatValue)
    }
    func moveCameraTarget(_ point: CGPoint) {
        let p = cameraFeatures
        let nearby = stride(from: 0, to: p.count - p.count % 6, by: 6).filter { p[$0+2] > 0 && (!cameraGoodPointsOnly || p[$0+2] >= 0.4) }.sorted {
            hypot(p[$0] - Float(point.x), p[$0+1] - Float(point.y)) < hypot(p[$1] - Float(point.x), p[$1+1] - Float(point.y))
        }.prefix(3).map { NSNumber(value: p[$0+3]) }
        cameraSelectedCount = engine.selectCameraTrackPoints(nearby, operation: 0)
        refreshCameraTrackPoints()
    }
    func calibrateCamera(_ operation: UInt32, distance: Float = 100) {
        guard engine.calibrateCameraScene(operation, distance: distance) else { toast = AureaText.t("ios_camera_calibrate_invalid"); return }
        refreshModel(force: true); refreshCameraTrackPoints(); toast = AureaText.t("ios_camera_reference_updated")
    }
    func placeTrackedModel(_ id: Int64) {
        guard engine.placeModelOnTrack(id) else { toast = AureaText.t("ios_camera_place_needs_surface"); return }
        refreshModel(force: true); toast = AureaText.t("ios_camera_model_placed")
    }
    func selectCameraPoint(_ location: CGPoint, radius: CGFloat) {
        if status.playing != 0 { pause() }
        var best: Int? = nil
        var distance = Float(radius * radius)
        for i in stride(from: 0, to: cameraFeatures.count - cameraFeatures.count % 6, by: 6) {
            if cameraFeatures[i+2] <= 0 || (cameraGoodPointsOnly && cameraFeatures[i+2] < 0.4) { continue }
            let dx = cameraFeatures[i] - Float(location.x), dy = cameraFeatures[i+1] - Float(location.y)
            let d = dx*dx + dy*dy
            if d < distance { best = i; distance = d }
        }
        if let i = best {
            let op: UInt32 = !cameraMultiSelect ? 0 : cameraFeatures[i+4] > 0.5 ? 2 : 1
            cameraSelectedCount = engine.selectCameraTrackPoints([NSNumber(value: cameraFeatures[i+3])], operation: op)
        } else if !cameraMultiSelect {
            cameraSelectedCount = engine.selectCameraTrackPoints([], operation: 0)
        }
        refreshCameraTrackPoints()
    }
    func selectCameraPolygon(_ points: [CGPoint], frame: Int64) {
        guard points.count >= 3, frame == status.playhead else { return }
        let xy = points.flatMap { [NSNumber(value: Float($0.x)), NSNumber(value: Float($0.y))] }
        cameraSelectedCount = engine.selectCameraTrackPolygon(frame, points: xy,
            operation: cameraMultiSelect ? 1 : 0, onlyGood: cameraGoodPointsOnly)
        refreshCameraTrackPoints()
    }
    func createTrackedObject(_ kind: UInt32) {
        let error = engine.createCameraTrackObject(kind)
        if !error.isEmpty { toast = AureaEngineText.sentence(error) }
        cameraContextMenu = false
        refreshModel(force: true)
        refreshCameraTrackPoints()
    }

    @Published var motionPanelTool = 0
    @Published var motionTool: UInt32 = 0
    @Published var motionModel: UInt32 = 0
    @Published var motionBackward = false
    @Published var motionFeature: Float = 12
    @Published var motionSearch: Float = 48
    @Published var motionConfidence: Float = 0.65
    @Published var motionValidateBack = false
    @Published var motionTrailVisible = false
    @Published private(set) var landmarkProgress: Float?
    private var landmarkTask: Task<Void, Never>?

    func cancelLandmarks() { landmarkTask?.cancel() }
    func trackLandmarks(face: Bool) {
        guard landmarkTask == nil, (motionStatus["state"] as? NSNumber)?.intValue != 1,
            let layer = selectedLayer, layer.kind == 1, !layer.locked, requireHyperSubscription() else { return }
        let source = layer.id
        let path = layerSourcePath(source)
        guard !path.isEmpty else { return }
        let file = (path.hasPrefix("file:") ? URL(string: path) : nil) ?? URL(fileURLWithPath: path)
        let generation = projectGeneration
        pause()
        landmarkProgress = 0
        landmarkTask = Task {
            defer { landmarkProgress = nil; landmarkTask = nil }
            do {
                var samples = Data()
                let frames = try await MocapDetector.run(url: file, reduced: true, imageSpace: true,
                    faceOnly: face, maxFrames: 9000, progress: { [weak self] value in
                        Task { @MainActor in
                            guard self?.projectGeneration == generation, self?.landmarkTask != nil else { return }
                            self?.landmarkProgress = value.clamped(to: 0...1)
                        }
                    }, sink: { data, _, _ in samples.append(data) })
                try Task.checkCancellation()
                guard projectGeneration == generation, layerSourcePath(source) == path, requireHyperSubscription() else { return }
                guard frames >= 2 else { toast = AureaText.t("trk_landmarks_failed"); return }
                let engine = self.engine
                let measured = samples
                let count = await Task.detached { engine.applyLandmarkTracks(source, samples: measured, face: face) }.value
                guard projectGeneration == generation else { return }
                if count > 0 {
                    refreshModel(force: true)
                    toast = AureaText.t("trk_landmarks_created", Int(count))
                } else { toast = AureaText.t("trk_landmarks_failed") }
            } catch is CancellationError {
                return
            } catch {
                if projectGeneration == generation { toast = AureaText.t("trk_landmarks_failed") }
            }
        }
    }
    @Published var motionStatus: [String: Any] = [:]
    @Published var motionPicked = 0
    private var motionSeeds: [NSNumber] = []
    private var motionSource: Int64?
    /// Menu da camada: "Rastrear um ponto" (cria um Nulo que segue o ponto) e
    /// "Estabilizar pelo ponto" (o ponto fica parado na tela). Escolhe o ponto,
    /// analisa em segundo plano e APLICA sozinho ao terminar — antes a análise
    /// rodava e o resultado nunca era aplicado (nem o painel abria).
    func beginPointPick(stabilize: Bool) {
        beginMotionPick(0)
        if pointPick != nil { motionAutoApply = stabilize ? 3 : 0 }
    }
    private var motionRectanglePick = false
    private var motionModelOverride: UInt32?
    private var motionConfirmPick = false
    private var motionRepair: ClosedRange<Int64>?
    private var motionNeeded: Int { motionTool == 0 ? 1 : motionTool == 1 || motionRectanglePick ? 2 : 4 }
    var motionPointsReady: Bool { pointPick != nil && motionPicked == motionNeeded }

    func beginMotionPick(_ tool: UInt32, rectangle: Bool = false, confirm: Bool = false,
                         modelOverride: UInt32? = nil, auto: Bool = false) {
        guard let layer = selectedLayer, layer.kind == 1, !layer.locked, let id = primarySelection else { return }
        guard (engine.motionTrackStatus()["state"] as? NSNumber)?.intValue != 1, landmarkProgress == nil else { return }
        guard !(2...3).contains(tool) || requireHyperSubscription() else { return }
        engine.run { $0.pause() }
        motionAutoApply = -1
        motionRepair = nil
        motionRectanglePick = rectangle && tool == 2
        motionConfirmPick = confirm
        motionModelOverride = modelOverride
        motionTool = tool; motionSource = id; motionSeeds = []; motionPicked = 0
        if tool == 4 || (auto && tool <= 1) { startPickedMotion(); return }
        pointPick = false
        toast = AureaText.t(motionRectanglePick ? "trk_surface_hint" : tool >= 2 ? "ios_motion_tap_corners" : "ios_motion_tap_detail")
    }
    func cancelMotionPick() { pointPick = nil; motionSeeds = []; motionPicked = 0; motionAutoApply = -1; motionRectanglePick = false; motionConfirmPick = false; motionRepair = nil }
    func beginMotionRepair(first: Int64, last: Int64) {
        guard first < last, (motionStatus["state"] as? NSNumber)?.intValue == 2,
              let tool = (motionStatus["tool"] as? NSNumber)?.uint32Value, (2...3).contains(tool) else { return }
        beginMotionPick(tool, confirm: true)
        if pointPick != nil { motionRepair = first...last; seek(toFrame: first) }
    }
    func finishMotionRepair(_ accept: Bool) {
        if !engine.finishMotionRepair(accept) { toast = AureaText.t("track_start_failed") }
        refreshMotionStatus()
    }
    /// -1 nada; 0 cria o Nulo; 3 estabiliza pelo ponto — quando a análise do menu termina.
    private var motionAutoApply = -1
    private var motionPoll: Task<Void, Never>?
    func finishPointPick(_ point: CGPoint) {
        guard pointPick != nil, let id = primarySelection, id == motionSource else { cancelMotionPick(); return }
        guard !motionPointsReady else { return }
        let a = engine.maskData(id).prefix(6).map(\.floatValue)
        guard a.count == 6 else { return }
        let det = a[0] * a[3] - a[1] * a[2]
        guard abs(det) > 0.000001 else { return }
        let x = Float(point.x) - a[4], y = Float(point.y) - a[5]
        motionSeeds += [NSNumber(value: (a[3] * x - a[2] * y) / det), NSNumber(value: (-a[1] * x + a[0] * y) / det)]
        motionPicked += 1
        if !motionPointsReady { toast = AureaText.t("ios_motion_point_next", motionPicked, motionNeeded); return }
        if !motionConfirmPick { confirmMotionPoints() }
    }
    func removeMotionPoint() {
        guard pointPick != nil, motionSeeds.count >= 2 else { return }
        motionSeeds.removeLast(2)
        motionPicked -= 1
    }
    func pickedMotionPoints() -> [CGPoint] {
        let running = (motionStatus["state"] as? NSNumber)?.intValue == 1
        guard pointPick != nil || running, motionPicked > 0, let layer = motionSource, layer == primarySelection else { return [] }
        let a = engine.maskData(layer).prefix(6).map { CGFloat($0.doubleValue) }
        guard a.count == 6 else { return [] }
        return stride(from: 0, to: motionSeeds.count, by: 2).map { i in
            let x = CGFloat(motionSeeds[i].doubleValue), y = CGFloat(motionSeeds[i + 1].doubleValue)
            return CGPoint(x: a[0]*x + a[2]*y + a[4], y: a[1]*x + a[3]*y + a[5])
        }
    }
    func confirmMotionPoints() {
        guard motionPointsReady, motionSource == primarySelection else { return }
        if let first = motionRepair?.lowerBound, first != status.playhead {
            toast = AureaText.t("motion_repair_seed")
            return
        }
        if motionRectanglePick {
            let left = min(motionSeeds[0].floatValue, motionSeeds[2].floatValue)
            let right = max(motionSeeds[0].floatValue, motionSeeds[2].floatValue)
            let top = min(motionSeeds[1].floatValue, motionSeeds[3].floatValue)
            let bottom = max(motionSeeds[1].floatValue, motionSeeds[3].floatValue)
            motionSeeds = [left, top, right, top, right, bottom, left, bottom].map { NSNumber(value: $0) }
        }
        pointPick = nil; startPickedMotion()
    }
    private func startPickedMotion() {
        guard let id = motionSource else { return }
        guard !(2...3).contains(motionTool) || requireHyperSubscription() else { cancelMotionPick(); return }
        let solveModel = motionModelOverride ?? (motionRectanglePick ? 0 : motionModel)
        motionRectanglePick = false
        motionModelOverride = nil
        let range = motionRepair
        motionRepair = nil
        let started: Bool
        if let range {
            started = engine.startMotionRepair(id, tool: motionTool, first: range.lowerBound, last: range.upperBound, points: motionSeeds)
        } else {
            started = engine.startMotionTrack(id, tool: motionTool, model: solveModel, backward: motionBackward, points: motionSeeds,
                feature: motionFeature, search: motionSearch, confidence: motionConfidence, validateBack: motionValidateBack)
        }
        if !started {
            motionAutoApply = -1
            toast = AureaText.t("track_start_failed")
            refreshMotionStatus()
            return
        }
        refreshMotionStatus()
        // Acompanha a análise mesmo com o painel fechado (progresso, fim, aplicar).
        motionPoll?.cancel()
        motionPoll = Task { @MainActor in
            while !Task.isCancelled {
                let raw = self.engine.motionTrackStatus()
                if (raw["state"] as? NSNumber)?.intValue != 1 { break }
                self.refreshMotionStatus()
                try? await Task.sleep(nanoseconds: 200_000_000)
            }
            if Task.isCancelled { return }
            let auto = self.motionAutoApply
            self.motionAutoApply = -1
            let completed = self.engine.motionTrackStatus()
            let state = (completed["state"] as? NSNumber)?.intValue ?? 0
            guard state == 2, self.engine.motionTrackSource() == id else {
                if auto >= 0, state == 3, let message = completed["message"] as? String, !message.isEmpty { self.toast = AureaEngineText.sentence(message) }
                self.refreshMotionStatus()
                return
            }
            // Save A's result, without changing B after a selection switch.
            if self.primarySelection == id && auto == 3 { self.applyMotionFromSource(id, apply: 3, lock: true, smooth: 0.5, maxScale: 1, crop: 0, target: id) }
            else if self.primarySelection == id && auto == 0 { self.applyMotionFromSource(id, apply: 0, lock: false, smooth: 0.5, maxScale: 1.15, crop: 1, target: id) }
            self.refreshMotionStatus()
        }
    }
    func refreshMotionStatus() {
        var raw = engine.motionTrackStatus()
        var source = engine.motionTrackSource()
        let selected = selectedLayer?.kind == 1 ? primarySelection : nil
        if (raw["state"] as? NSNumber)?.intValue != 1, pointPick == nil, let selected, source != selected {
            _ = engine.restoreMotionTrack(selected)
            source = engine.motionTrackSource(); raw = engine.motionTrackStatus()
        }
        motionStatus = selected == source && (pointPick == nil || motionSource == source) ? raw : [:]
    }
    func restoreMotion() {
        if let id = primarySelection { _ = engine.restoreMotionTrack(id) }
        refreshMotionStatus()
    }
    func applyMotion(_ apply: UInt32, lock: Bool = false, smooth: Float = 0.5, maxScale: Float = 1.15, crop: UInt32 = 1, target: Int64? = nil) {
        guard let source = primarySelection else { return }
        if engine.motionTrackSource() != source { _ = engine.restoreMotionTrack(source) }
        applyMotionFromSource(source, apply: apply, lock: lock, smooth: smooth, maxScale: maxScale, crop: crop, target: target ?? source)
    }
    private func applyMotionFromSource(_ source: Int64, apply: UInt32, lock: Bool, smooth: Float, maxScale: Float, crop: UInt32, target: Int64) {
        guard engine.motionTrackSource() == source else { toast = AureaText.t("app_track_check_analysis"); return }
        let tool = (engine.motionTrackStatus()["tool"] as? NSNumber)?.intValue ?? 0
        guard !(2...3).contains(tool) || requireHyperSubscription() else { return }
        let error = engine.applyMotionTrack(target, apply: apply, lock: lock, smooth: smooth, maxScale: maxScale, crop: crop)
        toast = error.isEmpty ? AureaText.t("ios_motion_applied") : AureaEngineText.sentence(error)
        refreshModel(force: true); refreshMotionStatus()
    }

    func removeGaps() {
        let removed = engine.removeGaps()
        refreshModel(force: true)
        let fps = max(1, (composition["fps"] as? NSNumber)?.doubleValue ?? 30)
        toast = removed > 0 ? AureaText.t("msg_gaps_removed", String(format: "%.1f", Double(removed) / fps))
            : AureaText.t("msg_nao_ha_espacos_vazios")
    }
    func trimProjectAtPlayhead() {
        if engine.trimComposition(status.playhead) {
            refreshModel(force: true)
            toast = AureaText.t("msg_projeto_aparado_no_cabecote")
        }
    }

    func addAdjustmentLayer() {
        guard started else { return }
        engine.run { $0.beginUndoGroup() }
        let id = engine.addNull(false)
        if id >= 0 {
            engine.setLayer(id, adjustment: true)
            engine.setLayer(id, name: AureaText.t("editor_camada_ajuste"))
        }
        engine.run { $0.endUndoGroup() }
        guard id >= 0 else { toast = AureaText.t("msg_nao_foi_possivel_criar_a_camada_2", -id); return }
        showAddLayer = false
        syncAfterEdit(); selectTimelineLayer(id)
        openPanel(.effects)
        toast = AureaText.t("msg_camada_de_ajuste_adicione_efeitos_nela")
    }

    func importSvg(url: URL) {
        guard !importingMedia else { return }
        importingMedia = true; operationMessage = AureaText.t("ios_importing_media")
        let scoped = url.startAccessingSecurityScopedResource()
        let native = engine
        mediaQueue.async { [weak self] in
            defer { if scoped { url.stopAccessingSecurityScopedResource() } }
            var imported: Int64?
            do {
                let handle = try FileHandle(forReadingFrom: url)
                defer { try? handle.close() }
                var bytes = Data()
                while let chunk = try handle.read(upToCount: 65_536), !chunk.isEmpty {
                    guard bytes.count + chunk.count <= 32 * 1024 * 1024 else { throw CocoaError(.fileReadTooLarge) }
                    bytes.append(chunk)
                }
                if let text = String(data: bytes, encoding: .utf8), !text.isEmpty {
                    imported = native.importSVG(text, name: url.deletingPathExtension().lastPathComponent)
                }
            } catch { imported = nil }
            let result = imported
            DispatchQueue.main.async {
                guard let self else { return }
                self.importingMedia = false
                guard let id = result else { self.toast = AureaText.t("msg_nao_foi_possivel_ler_o_svg"); return }
                guard id >= 0 else {
                    self.toast = id == -17 ? AureaText.t("msg_svg_sem_formas_suportadas")
                        : AureaText.t("msg_nao_foi_possivel_importar_o_svg", String(-id))
                    return
                }
                self.showAddLayer = false
                self.syncAfterEdit(); self.select(layerId: id, additive: false)
                _ = self.saveProject(writeThumbnail: false)
            }
        }
    }

    func importPsd(url: URL) { importLayered(url: url, gif: false) }

    /// GIF animado (0.2.7, EditorStore.importGif): os quadros numa pré-composição, em loop.
    func importGif(url: URL) { importLayered(url: url, gif: true) }

    /// 1.2.5: WebP ANIMADO vira a mesma pré-composição em loop do GIF (ImageIO decodifica);
    /// parado (−6, NotSupported) entra como imagem comum, como antes. A cópia do WebP
    /// animado sai depois (os quadros ficam na pasta derivada), como a do GIF.
    nonisolated static func importWebpOrImage(_ importer: AureaEngine, _ destination: URL, name: String) -> Int64 {
        if destination.pathExtension.lowercased() == "webp" {
            let r = importer.importAnimatedImage(destination.path, name: name)
            if r != -6 {
                if r >= 0 { try? FileManager.default.removeItem(at: destination) }
                return r
            }
        }
        return importer.importImageFile(destination.path, name: name)
    }

    /// PSD (camadas) ou GIF (quadros) — EditorStore.importLayeredFile. O motor lê o arquivo inteiro na importação.
    private func importLayered(url: URL, gif: Bool) {
        guard !importingMedia else { return }
        importingMedia = true; operationMessage = AureaText.t(gif ? "gif_importing" : "psd_importing")
        let native = engine
        DispatchQueue.global(qos: .userInitiated).async { [weak self] in
            let scoped = url.startAccessingSecurityScopedResource()
            let name = url.deletingPathExtension().lastPathComponent
            let id = gif ? native.importGIF(url.path, name: name) : native.importPSD(url.path, name: name)
            if scoped { url.stopAccessingSecurityScopedResource() }
            DispatchQueue.main.async {
                guard let self else { return }
                self.importingMedia = false
                guard id >= 0 else { self.toast = AureaModel.layeredImportError(gif: gif, code: -id); return }
                self.showAddLayer = false; self.syncAfterEdit(); self.select(layerId: id, additive: false)
                self.toast = AureaText.t(gif ? "gif_imported" : "psd_imported")
                _ = self.saveProject(writeThumbnail: false)
            }
        }
    }

    // MARK: Distorção da lente do rastreio de câmera (0.3.0, EditorStore.addCameraLensEffect)
    /// Remover: no vídeo rastreado. Aplicar: numa camada de ajuste no topo, que distorce de
    /// novo o vídeo já corrigido e a CG por cima dele (o fluxo do After Effects).
    func addCameraLensEffect(redistort: Bool, trackedLayer: Int64?) {
        guard started else { return }
        var layer = trackedLayer ?? primarySelection ?? -1
        if redistort {
            engine.run { $0.beginUndoGroup() }
            let adj = engine.addNull(false)
            if adj >= 0 {
                engine.setLayer(adj, adjustment: true)
                engine.setLayer(adj, name: AureaText.t("cam_lens_layer"))
            }
            engine.run { $0.endUndoGroup() }
            layer = adj
        }
        guard layer >= 0 else { toast = AureaText.t("cam_lens_failed"); return }
        let failure = engine.addCameraTrackLensEffect(layer, redistort: redistort)
        refreshModel(force: true)
        toast = failure.isEmpty ? AureaText.t(redistort ? "cam_lens_added_cg" : "cam_lens_added_video") : AureaText.t("cam_lens_failed")
    }

    // MARK: Importar do After Effects (0.3.0, EditorStore.importAeFile)
    /// 1.0.8: `reasonKey`/`messageKey` = código do motor para traduzir (o texto em pt-BR fica de reserva).
    struct AeImportItem: Identifiable {
        let id = UUID(); let kind: String; let name: String; let reason: String; let line: Int
        var reasonKey = ""; var reasonArgs: [String] = []
        var composition: Int64 = 0, layer: Int64 = 0, layerName = ""
    }
    func focusReportedLayer(_ comp: Int64, layer: Int64) -> Bool {
        let route = engine.reportedLayerRoute(comp, layer: layer).map(\.int64Value)
        guard !route.isEmpty else { toast = AureaText.t("motion_control_unavailable"); return false }
        for group in route.dropLast() { openGroup(group) }
        guard (composition[AureaCompositionId] as? NSNumber)?.int64Value == comp,
              layers.contains(where: { $0.id == layer }) else { return false }
        select(layerId: layer)
        return true
    }
    struct AeImportResult: Identifiable {
        let id = UUID()
        let ok: Bool; let fileName: String; let kind: String; let message: String
        let effects: Int; let keyframes: Int; let layers: Int; let expressions: Int; let animators: Int
        let skipped: [AeImportItem]; let notes: [AeImportItem]
        /// Escritas no projeto: com `ok` falso e > 0, o script parou com erro depois de mudar algo.
        var changes: Int = 0
        var messageKey = ""; var messageArgs: [String] = []
        var hasCounts: Bool { effects + keyframes + layers + expressions + animators > 0 }
    }

    /// O próximo .ffx entra no Text Animator Pro quando pedido pelo painel de texto.
    var aeImportTextPro = false
    private var aeImportExecuting = false

    /// 1.0.8 (par do EditorStore.aeSourceKind): o arquivo do AE pelo nome ou,
    /// sem extensão conhecida, pelos primeiros bytes. "aep" (RIFX + Egg!, também
    /// o modelo .aet), "zip" (PK), "rar" (Rar!) ou nil.
    nonisolated static func aeSourceKind(_ url: URL) -> String? {
        switch url.pathExtension.lowercased() {
        case "aep", "aet": return "aep"
        case "zip": return "zip"
        case "rar": return "rar"
        default: break
        }
        let scoped = url.startAccessingSecurityScopedResource()
        defer { if scoped { url.stopAccessingSecurityScopedResource() } }
        guard let handle = try? FileHandle(forReadingFrom: url) else { return nil }
        defer { try? handle.close() }
        let header = [UInt8]((try? handle.read(upToCount: 12)) ?? Data())
        func at(_ offset: Int, _ text: String) -> Bool {
            let bytes = Array(text.utf8)
            return header.count >= offset + bytes.count && Array(header[offset ..< offset + bytes.count]) == bytes
        }
        if at(0, "RIFX") && at(8, "Egg!") { return "aep" }
        if header.count >= 4 && header[0] == 0x50 && header[1] == 0x4B &&
            ((header[2] == 3 && header[3] == 4) || (header[2] == 5 && header[3] == 6)) { return "zip" }
        if at(0, "Rar!") && header.count >= 6 && header[4] == 0x1A && header[5] == 7 { return "rar" }
        return nil
    }

    /// 1.2.7: preset (.ffx, RIFX + FaFX) ou script (.jsx) do After Effects?
    nonisolated static func isAePresetSource(_ url: URL) -> Bool {
        if ["ffx", "jsx"].contains(url.pathExtension.lowercased()) { return true }
        let scoped = url.startAccessingSecurityScopedResource()
        defer { if scoped { url.stopAccessingSecurityScopedResource() } }
        guard let handle = try? FileHandle(forReadingFrom: url) else { return false }
        defer { try? handle.close() }
        let header = [UInt8]((try? handle.read(upToCount: 12)) ?? Data())
        return header.count >= 12 && Array(header[0 ..< 4]) == Array("RIFX".utf8) && Array(header[8 ..< 12]) == Array("FaFX".utf8)
    }

    /// 1.0.8: o ZIP traz um .aep/.aet (pacote do AE)? Lê só o diretório central
    /// do fim do arquivo, sem descompactar. nil = não deu para ler.
    nonisolated static func zipHasAeProject(_ url: URL) -> Bool? {
        let scoped = url.startAccessingSecurityScopedResource()
        defer { if scoped { url.stopAccessingSecurityScopedResource() } }
        guard let handle = try? FileHandle(forReadingFrom: url),
              let size = try? handle.seekToEnd(), size >= 22 else { return nil }
        defer { try? handle.close() }
        func read(_ offset: UInt64, _ count: Int) -> [UInt8] {
            guard (try? handle.seek(toOffset: offset)) != nil else { return [] }
            return [UInt8]((try? handle.read(upToCount: count)) ?? Data())
        }
        func u16(_ b: [UInt8], _ i: Int) -> Int { Int(b[i]) | Int(b[i + 1]) << 8 }
        func u32(_ b: [UInt8], _ i: Int) -> UInt64 { UInt64(u16(b, i)) | UInt64(u16(b, i + 2)) << 16 }
        func u64(_ b: [UInt8], _ i: Int) -> UInt64 { u32(b, i) | u32(b, i + 4) << 32 }
        let tailLength = Int(min(size, 65_557))
        let tail = read(size - UInt64(tailLength), tailLength)
        guard tail.count == tailLength else { return nil }
        var eocd = -1
        var i = tail.count - 22
        while i >= 0 { if u32(tail, i) == 0x06054b50 { eocd = i; break }; i -= 1 }
        guard eocd >= 0 else { return nil }
        var cdSize = u32(tail, eocd + 12), cdOffset = u32(tail, eocd + 16)
        if cdSize == 0xffffffff || cdOffset == 0xffffffff {
            // ZIP64: o localizador fica logo antes do fim do diretório.
            let locator = eocd - 20
            guard locator >= 0, u32(tail, locator) == 0x07064b50 else { return nil }
            let record = read(u64(tail, locator + 8), 56)
            guard record.count == 56, u32(record, 0) == 0x06064b50 else { return nil }
            cdSize = u64(record, 40); cdOffset = u64(record, 48)
        }
        guard cdSize > 0, cdSize <= 64 << 20, cdOffset + cdSize <= size else { return nil }
        let directory = read(cdOffset, Int(cdSize))
        var p = 0
        while p + 46 <= directory.count && u32(directory, p) == 0x02014b50 {
            let nameLength = u16(directory, p + 28), extra = u16(directory, p + 30), comment = u16(directory, p + 32)
            guard p + 46 + nameLength <= directory.count else { break }
            let entry = String(decoding: directory[(p + 46) ..< (p + 46 + nameLength)], as: UTF8.self)
                .replacingOccurrences(of: "\\", with: "/").lowercased()
            let base = (entry as NSString).lastPathComponent
            if (entry.hasSuffix(".aep") || entry.hasSuffix(".aet")) && !entry.hasPrefix("__macosx/") && !base.hasPrefix("._") {
                return true
            }
            p += 46 + nameLength + extra + comment
        }
        return false
    }

    /// 1.0.8: arquivo de fora ("Abrir com", AirDrop) que é do After Effects:
    /// .aep/.aet, .rar ou .zip com um .aep dentro (AureaApp.onOpenURL).
    nonisolated static func isAeProjectSource(_ url: URL) -> Bool {
        switch aeSourceKind(url) {
        case "aep", "rar": return true
        case "zip": return zipHasAeProject(url) == true
        default: return false
        }
    }

    nonisolated private static func readAeFile(_ url: URL) throws -> Data {
        let scoped = url.startAccessingSecurityScopedResource()
        defer { if scoped { url.stopAccessingSecurityScopedResource() } }
        let handle = try FileHandle(forReadingFrom: url)
        defer { try? handle.close() }
        // O limite vale para os bytes lidos, inclusive quando o provedor omite o tamanho.
        let maxBytes = 64 * 1024 * 1024
        var data = Data()
        while let chunk = try handle.read(upToCount: 65_536), !chunk.isEmpty {
            guard chunk.count <= maxBytes - data.count else { throw CocoaError(.fileReadTooLarge) }
            data.append(chunk)
        }
        return data
    }

    func importAeFile(url: URL, projectFile _: Bool = false) {
        guard started, screen == .editor else { return }
        // 1.0.8: a recusa calada parecia "não importa nada"; agora diz o porquê.
        if openingProject { toast = AureaText.t("ae_import_busy"); return }
        guard canChangeProject() else { return }
        let fileName = url.lastPathComponent
        let ext = url.pathExtension.lowercased()
        if ext == "aepx" {
            toast = AureaText.t("ae_err_aepx")
            return
        }
        // 1.0.8: o tipo vem do conteúdo: projeto escolhido no seletor de preset
        // (ou o contrário) segue pelo caminho certo em vez de ser recusado.
        let sourceKind = Self.aeSourceKind(url)
        let projectFile = sourceKind != nil
        let project = projectGeneration
        let compositionID = (composition[AureaCompositionId] as? NSNumber)?.uint64Value
        importingMedia = true; operationMessage = AureaText.t("ae_importing")
        let native = engine
        let target = projectFile ? 0 : UInt64(bitPattern: primarySelection ?? 0)
        let textPro = !projectFile && aeImportTextPro
        aeImportTextPro = false
        if projectFile {
            aeImportExecuting = true
            let scoped = url.startAccessingSecurityScopedResource()
            mediaQueue.async { [weak self] in
                defer { if scoped { url.stopAccessingSecurityScopedResource() } }
                let imported = Result {
                    try Self.withStagedAeProject(url, kind: sourceKind ?? "aep") { native.importAeFile($0.path, layer: 0) }
                }
                DispatchQueue.main.async {
                    guard let self else { return }
                    self.aeImportExecuting = false
                    self.importingMedia = false
                    guard self.isCurrentAeDestination(project, compositionID) else { return }
                    switch imported {
                    case .success(let json): self.finishAeImport(json, fileName: fileName, projectFile: true)
                    case .failure(let error):
                        self.toast = AureaText.t((error as? CocoaError)?.code == .fileReadTooLarge ? "ae_project_too_big" : "ae_failed_read")
                    }
                }
            }
            return
        }
        mediaQueue.async { [weak self] in
            let read = Result { try Self.readAeFile(url) }
            DispatchQueue.main.async {
                guard let self else { return }
                guard self.isCurrentAeDestination(project, compositionID) else {
                    self.importingMedia = false
                    return
                }
                switch read {
                case .failure(let error):
                    self.importingMedia = false
                    self.toast = AureaText.t((error as? CocoaError)?.code == .fileReadTooLarge ? "ae_too_big" : "ae_failed_read")
                case .success(let data):
                    self.aeImportExecuting = true
                    self.mediaQueue.async { [weak self] in
                        let json = native.importAeData(data, fileName: fileName, layer: target, textAnimatorPro: textPro)
                        DispatchQueue.main.async {
                            guard let self else { return }
                            self.aeImportExecuting = false
                            self.importingMedia = false
                            guard self.isCurrentAeDestination(project, compositionID) else { return }
                            self.finishAeImport(json, fileName: fileName, projectFile: projectFile)
                        }
                    }
                }
            }
        }
    }

    private func isCurrentAeDestination(_ project: UUID, _ compositionID: UInt64?) -> Bool {
        started && screen == .editor && projectGeneration == project &&
            (composition[AureaCompositionId] as? NSNumber)?.uint64Value == compositionID
    }

    nonisolated private static func parseAeImportResult(_ json: String, fileName: String) -> AeImportResult? {
        guard let raw = try? JSONSerialization.jsonObject(with: Data(json.utf8)) as? [String: Any] else {
            return nil
        }
        func items(_ key: String) -> [AeImportItem] {
            (raw[key] as? [[String: Any]] ?? []).map {
                var item = AeImportItem(kind: $0["kind"] as? String ?? "", name: $0["name"] as? String ?? "",
                                        reason: $0["reason"] as? String ?? "", line: ($0["line"] as? NSNumber)?.intValue ?? 0)
                item.reasonKey = $0["reasonKey"] as? String ?? ""
                item.reasonArgs = $0["reasonArgs"] as? [String] ?? []
                item.composition = Int64(bitPattern: UInt64($0["composition"] as? String ?? "") ?? 0)
                item.layer = Int64(bitPattern: UInt64($0["layer"] as? String ?? "") ?? 0)
                item.layerName = $0["layerName"] as? String ?? ""
                return item
            }
        }
        func int(_ key: String) -> Int { (raw[key] as? NSNumber)?.intValue ?? 0 }
        var result = AeImportResult(ok: (raw["ok"] as? NSNumber)?.boolValue ?? false, fileName: fileName,
                                    kind: raw["kind"] as? String ?? "", message: raw["message"] as? String ?? "",
                                    effects: int("effects"), keyframes: int("keyframes"), layers: int("layers"),
                                    expressions: int("expressions"), animators: int("animators"),
                                    skipped: items("skipped"), notes: items("notes"), changes: int("changes"))
        result.messageKey = raw["messageKey"] as? String ?? ""
        result.messageArgs = raw["messageArgs"] as? [String] ?? []
        return result
    }

    private func finishAeImport(_ json: String, fileName: String, projectFile: Bool) {
        guard let result = Self.parseAeImportResult(json, fileName: fileName) else {
            toast = AureaText.t("ae_failed_read")
            return
        }
        aeImportResult = result
        syncAfterEdit()
        // Project imports use the ordinary background autosave path.
        if !projectFile && (result.ok || result.changes > 0) { _ = saveProject(writeThumbnail: false) }
    }

    nonisolated private static func withStagedAeProject<T>(_ source: URL, kind: String, convert: (URL) throws -> T) throws -> T {
        let directory = FileManager.default.temporaryDirectory.appendingPathComponent("aurea-ae-\(UUID().uuidString)", isDirectory: true)
        try FileManager.default.createDirectory(at: directory, withIntermediateDirectories: false)
        defer { try? FileManager.default.removeItem(at: directory) }
        // 1.0.8: a cópia leva a extensão do tipo detectado (o motor também confere os bytes).
        let nameExt = source.pathExtension.lowercased()
        let ext = ["aep", "aet", "zip", "rar"].contains(nameExt) ? nameExt : kind
        let base = nameExt == ext ? source.deletingPathExtension().lastPathComponent : source.lastPathComponent
        let destination = directory.appendingPathComponent((base.isEmpty ? "project" : base) + "." + ext)
        try AureaPaths.readImport(source) { readable in
            let input = try FileHandle(forReadingFrom: readable)
            defer { try? input.close() }
            guard FileManager.default.createFile(atPath: destination.path, contents: nil) else {
                throw CocoaError(.fileWriteUnknown)
            }
            let output = try FileHandle(forWritingTo: destination)
            defer { try? output.close() }
            var remaining = ext == "aep" || ext == "aet" ? 256 << 20 : 8 << 30
            while let chunk = try input.read(upToCount: 65_536), !chunk.isEmpty {
                guard chunk.count <= remaining else { throw CocoaError(.fileReadTooLarge) }
                try output.write(contentsOf: chunk)
                remaining -= chunk.count
            }
        }
        return try convert(destination)
    }

    /// Importa um projeto independente na biblioteca, sem trocar o projeto do
    /// editor. `fromOutside` ("Abrir com", AirDrop): vale em qualquer tela,
    /// porque a importação não mexe no projeto aberto.
    func importHomeAeProject(_ url: URL, fromOutside: Bool = false, done: @escaping () -> Void) {
        // 1.0.8: a recusa calada parecia "não importa nada"; agora diz o porquê.
        if screen != .home && !fromOutside { toast = AureaText.t("ae_project_go_home"); return }
        if openingProject { toast = AureaText.t("ae_import_busy"); return }
        guard canChangeProject() else { return }
        guard let sourceKind = Self.aeSourceKind(url) else {
            // 1.2.7: um preset não vira projeto; a mensagem diz onde ele entra.
            toast = Self.isAePresetSource(url)
                ? AureaText.t("ae_err_preset_in_editor", AureaText.t("om_settings_import"), AureaText.t("ae_import_menu"))
                : AureaText.t("ae_err_choose_project")
            return
        }
        let basename = url.deletingPathExtension().lastPathComponent
        let fallback = String(decoding: basename.utf8.prefix(120), as: UTF8.self)
        let title = uniqueHomeProjectName(fallback.isEmpty ? AureaText.t("project_file_imported_title") : fallback)
        let project = AureaPaths.documents.appendingPathComponent(title + ".aurea")
        let scoped = url.startAccessingSecurityScopedResource()
        importingMedia = true
        operationMessage = AureaText.t("ae_importing")
        mediaQueue.async { [weak self] in
            defer { if scoped { url.stopAccessingSecurityScopedResource() } }
            let imported = Result { () throws -> AeImportResult in
                let json = try Self.withStagedAeProject(url, kind: sourceKind) {
                    AureaEngine.importAeProjectFile($0.path, outputPath: project.path, title: title)
                }
                guard let report = Self.parseAeImportResult(json, fileName: url.lastPathComponent),
                      !report.ok || FileManager.default.fileExists(atPath: project.path) else {
                    throw CocoaError(.fileReadUnknown)
                }
                return report
            }
            DispatchQueue.main.async {
                guard let self else { return }
                self.importingMedia = false
                switch imported {
                case .failure(let error):
                    self.toast = AureaText.t((error as? CocoaError)?.code == .fileReadTooLarge ? "ae_project_too_big" : "ae_failed_read")
                case .success(let report):
                    if report.ok {
                        writeHomeProjectMeta(url: project, title: title, width: 0, height: 0, fps: 30, durationFrames: 0)
                        self.refreshProjectList()
                        done()
                    }
                    self.aeImportResult = report
                }
            }
        }
    }

    // MARK: Plugins de efeito (0.3.0, EditorStore.installPlugin; docs/plugins/README.md)
    // Pacotes .aureaplugin ou shaders ISF (.fs) que acrescentam efeitos à categoria
    // "Plugins". O motor valida, compila no aparelho e faz um quadro de teste.

    /// Relê a lista do motor (os nomes por idioma do navegador e dos cartões).
    func refreshPlugins() {
        applyPlugins(engine.pluginsJSON)
    }

    /// 1.0.6 (par do EditorStore.refreshPluginsOffMain): abrir a lista de plugins
    /// enquanto um plugin compila (a instalação segura o motor) travava a main na
    /// leitura da lista (ANR no Android). Lê fora da main e aplica na main.
    func refreshPluginsOffMain() {
        let native = engine
        DispatchQueue.global(qos: .userInitiated).async { [weak self] in
            let json = native.pluginsJSON
            DispatchQueue.main.async { self?.applyPlugins(json) }
        }
    }

    private func applyPlugins(_ json: String) {
        FxPluginTexts.update(json)
        plugins = FxPluginTexts.plugins
        PluginRuntime.shared.attach(self)   // 0.3.4 plugins: painéis, scripts e rede/seletor
    }

    // MARK: 0.3.4 plugins (PluginsV2.swift): o runtime de plugins usa o mesmo motor.
    func selectFromPlugin(_ ids: [Int64]) {
        selection = Set(ids)
        engine.selectLayers(ids.map { NSNumber(value: $0) })
        refreshModel(force: true)
    }
    func pluginBusy(_ message: String?) {
        importingMedia = message != nil
        if let message { operationMessage = message }
    }
    func reloadPluginCatalog() {
        refreshPlugins()
        effectCatalog = []
        refreshModel(force: true)
    }

    func installPlugin(url: URL) {
        guard !importingMedia else { return }
        importingMedia = true; operationMessage = AureaText.t("plug_installing")
        let native = engine
        mediaQueue.async { [weak self] in
            let fm = FileManager.default
            let scoped = url.startAccessingSecurityScopedResource()
            defer { if scoped { url.stopAccessingSecurityScopedResource() } }
            // O id de um ISF sai do nome do arquivo: o nome original fica (só os caracteres seguros).
            let dir = AureaPaths.caches.appendingPathComponent("plugin-install", isDirectory: true)
            try? fm.createDirectory(at: dir, withIntermediateDirectories: true)
            var name = url.lastPathComponent.replacingOccurrences(of: "[^A-Za-z0-9._-]", with: "_", options: .regularExpression)
            if !["fs", "aureaplugin", "zip"].contains((name as NSString).pathExtension.lowercased()) { name += ".aureaplugin" }
            let temp = dir.appendingPathComponent(name)
            try? fm.removeItem(at: temp)
            var raw = "error:" + AureaText.t("msg_nao_consegui_ler_esse_arquivo")
            if (try? fm.copyItem(at: url, to: temp)) != nil { raw = native.installPlugin(temp.path) }
            try? fm.removeItem(at: temp)
            DispatchQueue.main.async {
                guard let self else { return }
                self.importingMedia = false
                self.refreshPlugins()
                // O catálogo é lido uma vez por sessão: vazio = relido na próxima revisão.
                self.effectCatalog = []
                self.refreshModel(force: true)
                if raw.hasPrefix("ok:") {
                    let id = String(raw.dropFirst(3))
                    let shown = self.plugins.first { $0.id == id }.flatMap { FxPluginTexts.pick($0.names, FxPluginTexts.appTag) } ?? id
                    self.toast = AureaText.t("plug_installed", shown)
                } else {
                    self.toast = AureaText.t("plug_failed", raw.hasPrefix("error:") ? String(raw.dropFirst(6)) : raw)
                }
            }
        }
    }

    /// Projetos que usam o efeito guardam os valores; reinstalar o plugin devolve o efeito.
    func removePlugin(id: String) {
        guard engine.removePlugin(id) else { return }
        refreshPlugins()
        effectCatalog = []
        refreshModel(force: true)
    }

    // MARK: Sequência de imagens (0.3.0, EditorStore.prepareImageSequence)
    // Quadros numerados (PNG, EXR, TGA, JPG, BMP), como os renders do Blender, entram como
    // clipe com transparência. O motor lê caminhos: os quadros vão para
    // Documents/Media/sequences/ (guardado relativo, sobrevive a reabrir e ao pacote);
    // um .zip vai para Caches e o motor o extrai em Documents/Media/sequences/.
    // 0.5.2 (par do EditorStore): a pasta dos quadros soltos tem o nome da chave do
    // CONTEÚDO (o motor decide, MediaStorage::plan_frame_folder): a mesma seleção
    // importada de novo acha a pasta pronta e nada é copiado. A cópia vai para uma
    // `.parcial` que só vira a pasta depois do último quadro conferido. As cópias do
    // seletor (tmp do app) são desta operação: saem no fim dela, em qualquer desfecho.

    struct ImageSequenceDraft: Identifiable {
        let id = UUID()
        let paths: [String]
        let info: [String: Any]
        let copied: URL?
        let tempZip: URL?
        let asOverlay: Bool
        func int(_ key: String) -> Int { (info[key] as? NSNumber)?.intValue ?? 0 }
        func double(_ key: String) -> Double { (info[key] as? NSNumber)?.doubleValue ?? 0 }
        func string(_ key: String) -> String { info[key] as? String ?? "" }
        func bool(_ key: String) -> Bool { (info[key] as? NSNumber)?.boolValue ?? false }
    }

    nonisolated static let sequenceFrameExtensions: Set<String> = ["png", "exr", "tga", "jpg", "jpeg", "bmp"]

    /// Pasta (aberta no lugar) ou quadros/.zip (cópias do seletor). Copia, sonda e abre a folha.
    func prepareImageSequence(urls: [URL]) {
        guard !urls.isEmpty, !importingMedia else { return }
        let asOverlay = pendingOverlayImport
        pendingOverlayImport = false
        importingMedia = true; operationMessage = AureaText.t("seq_reading")
        let native = engine
        mediaQueue.async { [weak self] in
            let fm = FileManager.default
            let scoped = urls.filter { $0.startAccessingSecurityScopedResource() }
            defer { scoped.forEach { $0.stopAccessingSecurityScopedResource() } }
            // Cópia do seletor (asCopy) mora no tmp do app; a pasta aberta no lugar, nunca.
            let tmp = fm.temporaryDirectory.standardizedFileURL.path + "/"
            func pickerCopy(_ url: URL) -> Bool { url.standardizedFileURL.path.hasPrefix(tmp) }
            defer {
                for url in urls where pickerCopy(url) {
                    try? fm.removeItem(at: url)
                    let folder = url.deletingLastPathComponent()
                    if pickerCopy(folder), (try? fm.contentsOfDirectory(atPath: folder.path))?.isEmpty == true { try? fm.removeItem(at: folder) }
                }
            }
            var frames: [URL] = [], zip: URL?
            for url in urls {
                if (try? url.resourceValues(forKeys: [.isDirectoryKey]).isDirectory) == true {
                    // Só o primeiro nível da pasta, como o Blender grava.
                    let items = (try? fm.contentsOfDirectory(at: url, includingPropertiesForKeys: [.fileSizeKey], options: [.skipsHiddenFiles])) ?? []
                    frames += items.filter { AureaModel.sequenceFrameExtensions.contains($0.pathExtension.lowercased()) }
                } else if url.pathExtension.lowercased() == "zip" {
                    zip = url
                } else if AureaModel.sequenceFrameExtensions.contains(url.pathExtension.lowercased()) {
                    frames.append(url)
                }
            }
            func finish(_ draft: ImageSequenceDraft?, _ message: String?) {
                DispatchQueue.main.async {
                    guard let self else { return }
                    self.importingMedia = false
                    if let message { self.toast = message }
                    self.sequenceDraft = draft
                }
            }
            if zip == nil && frames.isEmpty { finish(nil, AureaText.t("seq_none_found")); return }
            let sources = zip.map { [$0] } ?? frames
            let bytes = sources.reduce(Int64(0)) { $0 + Int64((try? $1.resourceValues(forKeys: [.fileSizeKey]).fileSize) ?? 0) }
            // O .zip ocupa duas vezes (a cópia e o que o motor extrai).
            let needed = bytes * (zip != nil ? 2 : 1) + 64 * 1024 * 1024
            func noSpace() -> Bool {
                let free = (try? AureaPaths.documents.resourceValues(forKeys: [.volumeAvailableCapacityForImportantUsageKey]).volumeAvailableCapacityForImportantUsage) ?? Int64.max
                guard bytes > 0, needed > free else { return false }
                finish(nil, AureaText.t("seq_no_space", ByteCountFormatter.string(fromByteCount: needed, countStyle: .file)))
                return true
            }
            if zip != nil, noSpace() { return }
            var copied: URL?, tempZip: URL?, staging: String?, paths: [String] = []
            do {
                if let zip {
                    let dir = AureaPaths.caches.appendingPathComponent("sequences", isDirectory: true)
                    try fm.createDirectory(at: dir, withIntermediateDirectories: true)
                    let target = dir.appendingPathComponent("seq-\(Int(Date().timeIntervalSince1970 * 1000)).zip")
                    if !pickerCopy(zip) || (try? fm.moveItem(at: zip, to: target)) == nil { try fm.copyItem(at: zip, to: target) }
                    tempZip = target; paths = [target.path]
                } else {
                    // Um nome por quadro (a mesma imagem escolhida duas vezes).
                    var seen = Set<String>()
                    let unique = frames.filter { seen.insert($0.lastPathComponent).inserted }
                    var hashes: [NSNumber] = [], sizes: [NSNumber] = []
                    for frame in unique {
                        guard let key = AureaEngine.contentKey(ofFile: frame.path), key.count == 2 else { throw CocoaError(.fileReadUnknown) }
                        hashes.append(key[0]); sizes.append(key[1])
                    }
                    guard let plan = native.planSequenceFrames(names: unique.map { $0.lastPathComponent }, hashes: hashes, sizes: sizes),
                          (plan["error"] as? NSNumber)?.intValue == 0, let directory = plan["directory"] as? String else {
                        throw CocoaError(.fileWriteUnknown)
                    }
                    if (plan["reuse"] as? NSNumber)?.boolValue == true {
                        // A mesma seleção já está no app: nada a copiar, e a pasta não
                        // é desta importação (não sai no cancelar).
                        paths = [directory]
                    } else {
                        guard let target = plan["staging"] as? String, !target.isEmpty else { throw CocoaError(.fileWriteUnknown) }
                        if noSpace() { _ = native.discardSequenceFrames(target); return }
                        staging = target
                        let into = URL(fileURLWithPath: target, isDirectory: true)
                        for (i, frame) in unique.enumerated() {
                            if i % 8 == 0 {
                                let text = AureaText.t("seq_copying", i + 1, unique.count)
                                DispatchQueue.main.async { self?.operationMessage = text }
                            }
                            let destination = into.appendingPathComponent(frame.lastPathComponent)
                            // A cópia do seletor é movida (já é nossa); a pasta aberta no lugar, copiada.
                            if pickerCopy(frame), (try? fm.moveItem(at: frame, to: destination)) != nil { continue }
                            try fm.copyItem(at: frame, to: destination)
                        }
                        let done = native.commitSequenceFrames(target)
                        staging = nil   // virou a pasta final, ou o motor já a apagou no erro
                        guard let done, (done["error"] as? NSNumber)?.intValue == 0, let final = done["directory"] as? String else {
                            throw CocoaError(.fileWriteUnknown)
                        }
                        if (done["reused"] as? NSNumber)?.boolValue != true { copied = URL(fileURLWithPath: final, isDirectory: true) }
                        paths = [final]
                    }
                }
            } catch {
                if let staging { _ = native.discardSequenceFrames(staging) }
                if let copied { try? fm.removeItem(at: copied) }
                if let tempZip { try? fm.removeItem(at: tempZip) }
                finish(nil, AureaText.t("ios_import_copy_failed", error.localizedDescription)); return
            }
            DispatchQueue.main.async { self?.operationMessage = AureaText.t("seq_reading") }
            let info = native.probeImageSequence(paths)
            guard (info["ok"] as? NSNumber)?.boolValue == true else {
                if let copied { try? fm.removeItem(at: copied) }
                if let tempZip { try? fm.removeItem(at: tempZip) }
                let detail = info["detail"] as? String ?? ""
                finish(nil, AureaText.t("seq_failed", detail.isEmpty ? AureaText.t("msg_nao_consegui_ler_esse_arquivo") : AureaEngineText.sentence(detail, code: (info["error"] as? NSNumber)?.intValue ?? 0)))
                return
            }
            finish(ImageSequenceDraft(paths: paths, info: info, copied: copied, tempZip: tempZip, asOverlay: asOverlay), nil)
        }
    }

    /// "Importar" da folha: fps 0 = o sugerido; modos na ordem do motor (0 = automático).
    func importImageSequence(fps: Double, alphaMode: Int32, colorMode: Int32) {
        guard let draft = sequenceDraft, !importingMedia else { return }
        sequenceDraft = nil
        importingMedia = true; operationMessage = AureaText.t("seq_importing")
        let native = engine, overlayFrame = status.playhead
        mediaQueue.async { [weak self] in
            let id = native.importImageSequence(draft.paths, fps: fps, alphaMode: alphaMode, colorMode: colorMode)
            if let zip = draft.tempZip { try? FileManager.default.removeItem(at: zip) }
            if id < 0, let copied = draft.copied { try? FileManager.default.removeItem(at: copied) }
            let raw = id < 0 ? native.lastImportError : ""
            DispatchQueue.main.async {
                guard let self else { return }
                self.importingMedia = false
                guard id >= 0 else {
                    self.toast = AureaText.t("seq_failed", raw.isEmpty ? AureaText.t("ios_import_failed_code", String(-id)) : AureaEngineText.sentence(raw, code: Int(-id)))
                    return
                }
                if draft.asOverlay { self.engine.run { _ = $0.moveClipToOverlay(id, atFrame: overlayFrame) } }
                self.syncAfterEdit(); self.select(layerId: id, additive: false)
                self.toast = AureaText.t("seq_imported", draft.int("frameCount"))
                _ = self.saveProject(writeThumbnail: false)
            }
        }
    }

    /// "Cancelar" (ou fechar a folha): apaga a cópia — nada entrou na timeline.
    func cancelImageSequence() {
        guard let draft = sequenceDraft else { return }
        sequenceDraft = nil
        mediaQueue.async {
            if let copied = draft.copied { try? FileManager.default.removeItem(at: copied) }
            if let zip = draft.tempZip { try? FileManager.default.removeItem(at: zip) }
        }
    }

    /// O motivo da falha (EditorStore.layeredImportError): 8/9 memória, 17 formato, 11 arquivo danificado.
    static func layeredImportError(gif: Bool, code: Int64) -> String {
        if gif { return AureaText.t("gif_failed") }
        switch code {
        case 8, 9: return AureaText.t("psd_failed_too_big")
        case 17: return AureaText.t("psd_failed_format")
        case 11: return AureaText.t("psd_failed_corrupt")
        default: return AureaText.t("psd_failed")
        }
    }

    func createGrid() {
        let id = engine.createGrid(selection.map { NSNumber(value: $0) })
        guard id >= 0 else { toast = AureaText.t("grid_pick_layers"); return }
        showAddLayer = false; syncAfterEdit(); select(layerId: id, additive: false)
        openPanel(.effects)
    }

    // Omega grid (0.3.5): a grade "controlada por" um nulo (o mesmo do Android,
    // EditorStore.setGridControlNull). A regra (vínculo, compensação, ciclo) é do motor.
    func isGridController(_ layerId: Int64) -> Bool { engine.isGridController(layerId) }

    /// "Controlado por": vincula a grade ao nulo (0 = Nenhum). Um passo de desfazer.
    func setGridControlNull(_ gridId: Int64, nullId: Int64) {
        let code = engine.setGridControlNull(gridId, nullId: nullId)
        refreshModel(force: true)
        switch code {
        case GridLink.ok: toast = AureaText.t(nullId != 0 ? "om_grid_linked" : "om_grid_unlinked")
        case GridLink.cycle: toast = AureaText.t("om_grid_link_cycle")
        case GridLink.locked: toast = AureaText.t("om_grid_link_locked")
        default: toast = AureaText.t("om_grid_link_failed")
        }
    }

    /// "Criar nulo de controle": nulo 3D no centro da grade, já vinculado; a grade continua escolhida.
    func createGridControlNull(_ gridId: Int64) {
        let id = engine.createGridControlNull(gridId, name: AureaText.t("om_grid_control_null_name"))
        refreshModel(force: true)
        toast = AureaText.t(id < 0 ? "om_grid_link_failed" : "om_grid_control_null_created")
    }

    func addCatalogEffect(_ type: UInt32, layers ids: [Int64]) {
        guard !ids.isEmpty else { return }
        if HyperEffectGate.locked(typeId: type) { toast = AureaText.t("hyper_effect_locked"); return }
        // Efeito que será pago numa versão futura: grátis agora, só o aviso (nada é bloqueado).
        if fxEffectFuturePaid(type) { toast = AureaText.t("effect_future_paid_notice") }
        func add() {
            mutate { native in
                native.beginUndoGroup()
                for id in ids { native.addEffect(type, toLayer: id, at: UInt32.max) }
                native.endUndoGroup()
            }
            refreshModel(force: true)
        }
        guard type == fxEffectTypeId("aurea.key.rotobrush") else { add(); return }
        guard ids.allSatisfy({ id in editingLayers.contains { $0.id == id && ($0.kind == 1 || $0.kind == 2) } }) else { toast = AureaText.t("roto_select_media"); return }
        add()
    }

    // Omega efeitos (navegador): adicionar o efeito JÁ com uma variação. Par do
    // EditorStore.kt (`addEffectWithPreset`).
    /// Adiciona o efeito `type` às camadas escolhidas (destravadas) e aplica a
    /// variação `preset` (índice em `engine.effectPresets(type)`) no efeito NOVO de
    /// cada uma, tudo num passo de desfazer. `preset` < 0 = só o efeito.
    /// A consulta dos efeitos esvazia a fila do motor antes de ler a pilha.
    func addEffectWithPreset(_ type: UInt32, preset: Int) {
        let selected = editingSelection
        let targets = editingLayers.filter { selected.contains($0.id) && !$0.locked }.map(\.id)
        guard !targets.isEmpty else {
            toast = AureaText.t(selected.isEmpty ? "edt_cmd_select_layer" : "sh_layers_locked_unlock_to_edit")
            return
        }
        guard preset >= 0, started, !HyperEffectGate.locked(typeId: type) else {
            addCatalogEffect(type, layers: targets)
            return
        }
        var before: [Int64: [UInt32]] = [:]
        for layer in targets { before[layer] = omegaEffectIds(ofType: type, layer: layer) }
        beginGesture("adicionar efeito")
        defer { endGesture() }
        addCatalogEffect(type, layers: targets)
        for layer in targets {
            let known = Set(before[layer] ?? [])
            if let added = omegaEffectIds(ofType: type, layer: layer).last(where: { !known.contains($0) }) {
                _ = engine.applyEffectPreset(UInt32(preset), effect: added, forLayer: layer)
            }
        }
    }

    /// Os efeitos do tipo `type` na camada, na ordem da pilha (leitura direta do motor).
    private func omegaEffectIds(ofType type: UInt32, layer: Int64) -> [UInt32] {
        engine.effects(forLayer: layer).compactMap { row in
            (row["typeId"] as? NSNumber)?.uint32Value == type ? (row["effectId"] as? NSNumber)?.uint32Value : nil
        }
    }

    func detectBeats() { detectBeats(for: selectedLayer) }

    func detectBeats(for source: LayerItem?) {
        guard started, !importingMedia, let layer = source, layer.kind == 1 || layer.kind == 3 else {
            toast = AureaText.t("msg_escolha_uma_camada_de_audio_ou"); return
        }
        let request = UUID(), project = projectGeneration
        let compositionID = (composition[AureaCompositionId] as? NSNumber)?.uint64Value ?? 0
        beatDetectionRequest = request
        importingMedia = true; operationMessage = AureaText.t("msg_detectando_batidas")
        if status.playing != 0 { playPause() }
        let native = engine
        mediaQueue.async { [weak self] in
            var bpm: Double = 0
            let count = native.detectBeats(forLayer: layer.id, bpm: &bpm)
            let detectedBPM = bpm
            DispatchQueue.main.async {
                self?.finishBeatDetection(request: request, project: project, compositionID: compositionID,
                                          count: count, bpm: detectedBPM)
            }
        }
    }

    private func finishBeatDetection(request: UUID, project: UUID, compositionID: UInt64, count: Int64, bpm: Double) {
        guard beatDetectionRequest == request else { return }
        beatDetectionRequest = nil
        // A late callback must not clear another project's import/analysis flag.
        guard projectGeneration == project else { return }
        importingMedia = false
        guard started, (composition[AureaCompositionId] as? NSNumber)?.uint64Value == compositionID else { return }
        refreshModel(force: true); refreshMarkers()
        if count > 0 {
            guard bpm.isFinite, bpm >= 0, let roundedBPM = Int32(exactly: bpm.rounded()) else {
                toast = AureaText.t("msg_nao_foi_possivel_analisar_o_som", "10"); return
            }
            // The localized placeholders use %@ and must receive strings.
            toast = AureaText.t("msg_batidas_bpm", String(count), String(roundedBPM))
            _ = saveProject(writeThumbnail: false)
        } else {
            let errorCode = count == Int64.min ? Int64.max : -count
            toast = count == 0 ? AureaText.t("msg_nenhuma_batida_clara_neste_som")
                : count == -8 ? AureaText.t("ac_beats_too_long")
                : AureaText.t("msg_nao_foi_possivel_analisar_o_som", String(errorCode))
        }
    }

    /// Abaixa `music` enquanto `voice` fala: o motor acha as falas e grava os keyframes de
    /// volume num desfazer só. Par do `EditorStore.duckAudio`.
    func duckAudio(music: Int64, voice: Int64, amountDb: Float, sensitivity: Float, down: Float, up: Float) {
        guard started, !importingMedia, !exporting else { return }
        let project = projectGeneration
        let compositionID = (composition[AureaCompositionId] as? NSNumber)?.uint64Value ?? 0
        importingMedia = true; operationMessage = AureaText.t("duck_working")
        if status.playing != 0 { playPause() }
        let native = engine
        mediaQueue.async { [weak self] in
            let found = native.duckAudio(music, voice: voice, amountDb: amountDb, sensitivity: sensitivity, down: down, up: up)
            DispatchQueue.main.async {
                guard let self, self.projectGeneration == project else { return }
                self.importingMedia = false
                guard self.started, (self.composition[AureaCompositionId] as? NSNumber)?.uint64Value == compositionID else { return }
                self.refreshModel(force: true)
                switch found {
                case 1...: self.toast = AureaText.t("duck_done", Int(found)); _ = self.saveProject(writeThumbnail: false)
                case 0: self.toast = AureaText.t("duck_none")
                case -1: self.toast = AureaText.t("duck_not_together")
                case -3: self.toast = AureaText.t("duck_need_voice")
                case -6: self.toast = AureaText.t("duck_expression")
                default: self.toast = AureaText.t("msg_nao_foi_possivel_analisar_o_som", String(-found))
                }
            }
        }
    }

    /// "Só o som": a mixagem do projeto num WAV temporário, para a folha de compartilhar.
    /// Par do `EditorStore.exportAudioFile`.
    func exportAudioFile(done: @escaping (URL?) -> Void) {
        guard started, !importingMedia, !exporting else { done(nil); return }
        let project = projectGeneration
        let invalid = CharacterSet(charactersIn: "/\\:").union(.controlCharacters)
        let safe = projectName.components(separatedBy: invalid).joined(separator: "-").trimmingCharacters(in: .whitespaces)
        let sounds = FileManager.default.temporaryDirectory.appendingPathComponent("SomProjeto", isDirectory: true)
        // Os de mais de 1 h saem antes do novo (o de agora pode estar na folha de compartilhar).
        for old in (try? FileManager.default.contentsOfDirectory(at: sounds, includingPropertiesForKeys: [.contentModificationDateKey])) ?? [] {
            let date = (try? old.resourceValues(forKeys: [.contentModificationDateKey]))?.contentModificationDate ?? .distantFuture
            if date < Date().addingTimeInterval(-3600) { try? FileManager.default.removeItem(at: old) }
        }
        let directory = sounds.appendingPathComponent(UUID().uuidString, isDirectory: true)
        let out = directory.appendingPathComponent((safe.isEmpty ? "Aurea" : safe) + ".wav")
        importingMedia = true; operationMessage = AureaText.t("audio_export_working")
        toast = AureaText.t("audio_export_working")
        if status.playing != 0 { playPause() }
        let native = engine
        mediaQueue.async { [weak self] in
            try? FileManager.default.createDirectory(at: directory, withIntermediateDirectories: true)
            let code = Int(native.exportAudioFile(out.path))
            if code != 0 { try? FileManager.default.removeItem(at: directory) }
            DispatchQueue.main.async {
                guard let self, self.projectGeneration == project else { return }
                self.importingMedia = false
                self.toast = code == 0 ? AureaText.t("audio_export_done")
                    : code == 3 ? AureaText.t("audio_export_silent") : AureaModel.projectFileError(code)
                done(code == 0 ? out : nil)
            }
        }
    }

    func clearHomeCaches() {
        HomeThumbCache.shared.clear()
        // 1.0.6 (par do EditorStore.clearCache): o trim do motor espera a GPU e a
        // trava do motor — que a subida segura enquanto compila shaders. Fora da
        // main, para "Limpar cache" nunca congelar a tela (ANR no Android).
        let native = engine
        Task {
            let freed = await withCheckedContinuation { (done: CheckedContinuation<Int64, Never>) in
                DispatchQueue.global(qos: .userInitiated).async { done.resume(returning: native.trimMemory(80)) }
            }
            let disk = await effectPreviews.clear()
            toast = AureaText.t("msg_cache_cleared", String(format: "%.1f", Double(freed + disk) / (1024 * 1024)))
        }
    }

    func analyseDeviceAgain() {
        // iOS probes on every engine start; there is no persisted Android DeviceProfile to invalidate.
        deviceReport = engine.deviceReport()
        deviceSummary = engine.deviceSummary
        toast = AureaText.t("settings_device_analysed")
    }

    func addShape(_ preset: UInt32) {
        let id = engine.addShape(preset)
        if id >= 0 { selection = [id]; engine.selectLayers([NSNumber(value: id)]) }
        showAddLayer = false
        syncAfterEdit()
    }

    /// Botão "Texto": camada nova já escolhida e o teclado aberto (salvo `openEditor: false`,
    /// usado pelos presets de texto da barra de adicionar). Devolve o id (negativo = falhou).
    @discardableResult
    func addText(openEditor: Bool = true) -> Int64 {
        let id = engine.addText(AureaText.t("pn_text3d_placeholder"))
        if id >= 0 { selection = [id]; engine.selectLayers([NSNumber(value: id)]) }
        showAddLayer = false
        syncAfterEdit()
        if id >= 0 && openEditor { openTextContentEditor(selectAll: true) }
        return Int64(id)
    }

    // Bugs 0.3.4 (bug 11): "Converter em contorno" do ⋮ da camada (par do EditorStore.kt).
    /// A camada é uma forma VIVA (SDF, não vetorial) que pode virar contorno?
    func canConvertToOutline(_ layerId: Int64) -> Bool {
        guard let d = queryDetail(layerId), let kind = d["kind"] as? NSNumber,
              let shape = d["shapeTypePoints"] as? NSNumber else { return false }
        return kind.uint32Value == 5 && (shape.uint32Value & 0xFFFF) != 11
    }
    /// Forma viva → camada vetorial com a mesma silhueta (um desfazer); abre o Editar pontos.
    func convertShapeToOutline(_ layerId: Int64) {
        guard canConvertToOutline(layerId), layers.first(where: { $0.id == layerId })?.locked != true else { return }
        if status.playing != 0 { playPause() }
        guard engine.convertShapeToOutline(layerId) else {
            toast = AureaText.t("om_convert_outline_failed_035"); refreshModel(force: true); return
        }
        selection = [layerId]; engine.selectLayers([NSNumber(value: layerId)])
        syncAfterEdit(); vectorGroup = 0; vectorPath = 0; EditPointsState.shared.reset(); openPanel(.editPoints)
    }

    func addVector(_ preset: UInt32, freehand: Bool = false) {
        // Omega conteúdo (área 06, P0-4/P0-5): "Mão livre" cria a camada de DESENHO e abre
        // o editor de desenho; o caminho livre abre o Editar pontos (as ferramentas antigas saíram).
        if freehand && preset == 0 { startDrawing(); return }
        let id = engine.addVector(preset)
        guard id >= 0 else { toast = AureaText.t("ios_vector_create_failed"); return }
        selection = [id]; engine.selectLayers([NSNumber(value: id)]); showAddLayer = false
        if preset == 0 {
            syncAfterEdit(); vectorGroup = 0; vectorPath = 0; EditPointsState.shared.reset(); openPanel(.editPoints)
            return
        }
        vectorFace = .paths
        syncAfterEdit(); openPanel(.vector); maskDrawing = preset == 0; vectorFreehand = freehand
    }

    func finishFreehand() {
        guard let id = primarySelection, freehandPoints.count >= 4 else { freehandPoints = []; return }
        let added = engine.addFreehand(id, points: freehandPoints.map { NSNumber(value: $0) }, error: 2)
        freehandPoints = []
        if added >= 0 {
            vectorGroup = UInt32(max(0, engine.vectorGroups(id).count - 1)); vectorPath = 0
            refreshModel(force: true); refreshMasks()
        } else { toast = AureaText.t("ios_drawing_add_failed") }
    }

    @Published var sceneEditor = false
    /// Pose do rig 3D (0.1.8): ossos do modelo, modo de pose e o osso escolhido (nó; −1 = nenhum).
    @Published var poseBones: [Float] = []
    @Published var rigPoseMode = false
    @Published var poseBone: Int32 = -1
    /// O arrasto de osso em curso já abriu o passo de desfazer (o resto vai junto).
    var poseGestureSent = false
    /// AutoRig 3D (0.3.6 BETA): 0 sem esqueleto, 1 não humanoide, 2 rig compatível, 3 AutoRig.
    @Published var humanoidStatus = 0
    /// Trabalho do AutoRig: 0 parado, 1 processando, 2 pronto, 3 falhou, 4 cancelado.
    @Published var autoRigState = 0
    @Published var autoRigProgress: Float = 0
    var autoRigTask: Task<Void, Never>?
    /// "Corrigir esqueleto" (17 juntas canônicas na Cena 3D) e os controladores IK.
    @Published var rigFixMode = false
    @Published var humanoidJoints: [Float] = []
    @Published var humanoidIk: [Float] = []
    /// Osso escolhido no modo de pose desloca em vez de girar (o quadril).
    @Published var poseMove = false { didSet { if poseMove { poseIk = false } } }
    /// Esqueleto 3D (0.4.5): anéis do osso escolhido com raio 1 (`query_bone_gizmo`; o palco escala).
    @Published var poseGizmo: [Float] = []
    /// Esqueleto escondido no palco (o osso escolhido continua com os anéis).
    @Published var skeletonHidden = false
    /// IK simples: arrastar a junta escolhida leva os dois ossos acima.
    @Published var poseIk = false { didSet { if poseIk { poseMove = false } } }
    /// Painel "Esqueleto" aberto embaixo da Cena 3D.
    @Published var skeletonPanel = false
    /// Pose copiada ({nó, X, Y, Z} por osso) — vale para o mesmo modelo.
    @Published var poseClipboard: [Float] = []
    /// Junta canônica sendo arrastada no Corrigir esqueleto (osso, ponto em px da composição).
    @Published var rigFixDrag: (Int, SIMD2<Float>)?
    @Published var sceneYaw: Float = -30
    @Published var scenePitch: Float = 20
    @Published var sceneDistance: Float = 3
    func enterSceneEditor() {
        engine.run { $0.pause() }
        status.playing = 0; panel = .none; fullscreen = false
        sceneEditor = true
        updateSceneView()
    }
    func exitSceneEditor() {
        if sculpt?.camera == true {
            sculptDone(applyPendingAdjustment: true)
            if panel == .motionSculpt { panel = .none }
        }
        sceneEditor = false
        sceneCameraView = false
        engine.resetScenePan()
        updateSceneView()
    }
    private func updateSceneView() {
        engine.setSceneEditor(sceneEditor, yaw: sceneYaw, pitch: scenePitch, distance: sceneDistance)
        refreshSelectedLayer()
    }

    func setSceneView(yaw: Float, pitch: Float, distance: Float) {
        setSceneOrientation(yaw: Float(remainder(Double(yaw), 360)), pitch: min(80, max(-80, pitch)),
                            distance: min(10, max(0.25, distance)))
        refreshSceneViewportOverlays()
    }

    private func setSceneOrientation(yaw: Float, pitch: Float, distance: Float) {
        guard sceneCameraView || yaw != sceneYaw || pitch != scenePitch || distance != sceneDistance else { return }
        if sceneYaw != yaw { sceneYaw = yaw }
        if scenePitch != pitch { scenePitch = pitch }
        if sceneDistance != distance { sceneDistance = distance }
        if sceneCameraView { sceneCameraView = false }
        engine.setSceneEditor(sceneEditor, yaw: yaw, pitch: pitch, distance: distance)
    }

    private func refreshSceneViewportOverlays() {
        // O palco consulta grade e gizmos diretamente no motor. Só a geometria
        // projetada do rig é guardada no modelo e precisa ser atualizada aqui.
        guard let id = primarySelection else { return }
        let posing = rigPoseActive
        if posing {
            let bones = engine.modelBones(id).map(\.floatValue)
            if bones != poseBones { poseBones = bones }
            refreshPoseGizmo(id)
        }
        if posing || rigFixActive { refreshHumanoid(id) }
    }

    // MARK: Cena 3D: ferramentas e vista (par do EditorStore.kt)
    /// Ferramenta Selecionar: sem gizmo; 1 dedo só orbita e tocar escolhe.
    @Published private(set) var sceneSelectOnly = false
    /// Mãozinha: sem gizmo; 1 dedo leva a vista em vez de orbitar.
    @Published private(set) var sceneHand = false
    /// O chão e os eixos redesenham quando a vista é deslocada.
    @Published private(set) var scenePanTick = 0
    /// Olhando pela câmera ativa (a do export) em vez da vista de navegação.
    @Published private(set) var sceneCameraView = false
    /// A ferramenta Selecionar da Cena 3D; as outras são as do gizmo (0 mover, 1 girar, 2 escala).
    static let sceneToolSelect = -1
    /// A mãozinha, que leva a vista.
    static let sceneToolHand = -2
    /// Ferramentas do modo de pose (barra da esquerda).
    static let poseToolSelect = 0, poseToolRotate = 1, poseToolMove = 2, poseToolIk = 3, poseToolHand = 4

    func chooseSceneTool(_ tool: Int) {
        sceneHand = tool == Self.sceneToolHand
        sceneSelectOnly = tool == Self.sceneToolSelect || sceneHand
        if tool >= 0 { gizmoTool = tool }
    }
    func choosePoseTool(_ tool: Int) {
        sceneHand = tool == Self.poseToolHand
        sceneSelectOnly = tool == Self.poseToolSelect || sceneHand
        poseMove = tool == Self.poseToolMove
        poseIk = tool == Self.poseToolIk
    }
    func toggleSceneCameraView() {
        guard sculpt?.camera != true else { return }
        sceneCameraView.toggle()
        engine.setSceneEditor(sceneEditor && !sceneCameraView, yaw: sceneYaw, pitch: scenePitch, distance: sceneDistance)
        refreshSelectedLayer()
    }
    /// Toque num eixo do gizmo de navegação: a vista gira até lá em ~200 ms.
    func snapSceneView(yaw: Float, pitch: Float) {
        let fromYaw = sceneYaw, fromPitch = scenePitch
        var turn = (yaw - fromYaw + 180).truncatingRemainder(dividingBy: 360)
        if turn < 0 { turn += 360 }
        turn -= 180
        Task { @MainActor in
            for i in 1...12 {
                let t = Float(i) / 12, e = t * t * (3 - 2 * t)
                setSceneView(yaw: fromYaw + turn * e, pitch: fromPitch + (pitch - fromPitch) * e, distance: sceneDistance)
                try? await Task.sleep(nanoseconds: 16_000_000)
            }
        }
    }

    /// Toque duplo no vazio da cena: a vista volta ao ângulo inicial.
    func resetSceneView() {
        engine.resetScenePan()
        scenePanTick &+= 1
        setSceneView(yaw: -30, pitch: 20, distance: 3)
    }
    /// Leva a vista com o centro dos dedos (pixels da composição) e ajusta a distância.
    func navigateSceneViewport(dx: Float, dy: Float, zoomFactor: Float) {
        guard sceneEditor, dx.isFinite, dy.isFinite, zoomFactor.isFinite, zoomFactor > 0 else { return }
        let distance = min(10, max(0.25, sceneDistance * zoomFactor))
        let panned = dx != 0 || dy != 0
        guard panned || distance != sceneDistance else { return }
        setSceneOrientation(yaw: sceneYaw, pitch: scenePitch, distance: distance)
        if panned {
            engine.panSceneView(dx: dx, dy: dy)
            scenePanTick &+= 1
        }
        refreshSceneViewportOverlays()
    }

    // MARK: 0.4.6 — vistas do palco como no After Effects (só a prévia)
    /// 0 câmera ativa, 1 padrão, 2..7 frente/trás/esquerda/direita/topo/base, 8..10 personalizada 1..3.
    @Published private(set) var viewMode = 0
    /// [modo, yaw, pitch, distância, ortográfica] da vista atual (do motor).
    @Published private(set) var viewOrbit: [Float] = [0, 0, 0, 1, 0]
    /// Frente..base e personalizadas: um dedo orbita (personalizada), pinça aproxima.
    var viewNavigable: Bool { viewMode >= 2 && !sceneEditor }
    func selectViewMode(_ mode: Int) {
        guard engine.setViewMode(Int32(mode)) else { return }
        viewMode = mode
        viewOrbit = engine.queryView().map(\.floatValue)
        refreshSelectedLayer()
    }
    /// Arrasto de um dedo (graus) e pinça (fator) na vista atual.
    func navigateView(yaw dYaw: Float, pitch dPitch: Float, zoom: Float = 1) {
        guard viewMode >= 2, viewOrbit.count >= 4 else { return }
        guard engine.setViewOrbitYaw(viewOrbit[1] + dYaw, pitch: viewOrbit[2] + dPitch, distance: viewOrbit[3] * zoom) else { return }
        viewOrbit = engine.queryView().map(\.floatValue)
        refreshSelectedLayer()
    }
    // MARK: 0.4.6 — assistente de IA (AssistantView.swift)
    /// O chat do assistente aberto (tela cheia).
    @Published var assistantOpen = false
    /// O assistente pediu uma tela (o motor devolveu {"ui":"open_panel"}): fecha o chat e abre.
    func assistantOpenPanel(_ panel: String) {
        assistantOpen = false
        if usesCut && openCutPanel(self, CutState.shared, panel) { return }
        switch panel {
        case "media": omegaMediaBrowser = true
        case "export": pause(); openExport()
        case "captions": openPanel(.captions)
        case "effects": openPanel(.effects)
        case "text": openPanel(.text)
        case "audio": openPanel(.audio)
        case "scene3d": enterSceneEditor()
        default: break
        }
    }

    static func viewModeName(_ mode: Int) -> String {
        switch mode {
        case 0: return AureaText.t("om_view_active")
        case 1: return AureaText.t("om_view_default")
        case 2: return AureaText.t("om_view_front")
        case 3: return AureaText.t("om_view_back")
        case 4: return AureaText.t("om_view_left")
        case 5: return AureaText.t("om_view_right")
        case 6: return AureaText.t("om_view_top")
        case 7: return AureaText.t("om_view_bottom")
        default: return AureaText.t("om_view_custom", mode - 7)
        }
    }

    /// Objeto 3D sob o dedo (px da composição), decidido pelo motor
    /// (`Engine::scene_pick`): o raio da câmera de navegação contra o corpo real
    /// — plano do texto/forma, triângulos do texto 3D/forma 3D/modelo — em
    /// qualquer Z e órbita; ganha o mais perto. Sem corpo ali (câmera, luz,
    /// nulo), a origem mais perto até `radius`.
    func scenePick(_ point: SIMD2<Float>, radius: Float) -> Int64? {
        let id = engine.scenePick(x: point.x, y: point.y, radius: radius)
        return id != 0 ? Int64(id) : nil
    }

    private var transformGestureDepth = 0
    /// Um gesto (arrasto de régua, palco) está com o passo de desfazer aberto.
    var gestureOpen: Bool { transformGestureDepth > 0 }

    /// Posição vinda do gizmo/arrasto 3D: com Auto-Key, trilha animada grava
    /// keyframe no cabeçote (na cena 3D também); trilha parada é deslocada.
    func applyGizmoPosition(_ id: Int64, _ next: [Float]) {
        applyGizmoComponents(id, base: 0, previous: StageGeom.floats(detail["position"]), next: next)
    }

    /// Valores ABSOLUTOS de Escala (base 3) ou Rotação (base 6) XYZ vindos do
    /// gizmo/pinça 3D — calculados do início do gesto, sem deriva nem salto.
    func gizmoSetComponents(_ id: Int64, base: UInt32, values: [Float]) {
        let key = base == 0 ? "position" : base == 3 ? "scale" : base == 6 ? "rotation" : ""
        guard !key.isEmpty else { return }
        guard let current = engine.layerDetail(id) else { return }
        applyGizmoComponents(id, base: base, previous: StageGeom.floats(current[key]), next: values)
    }

    private func applyGizmoComponents(_ id: Int64, base: UInt32, previous: [Float], next: [Float]) {
        guard next.count == 3, previous.count >= 3, next.allSatisfy({ $0.isFinite }) else { return }
        guard let layerDetail = engine.layerDetail(id) else { return }
        guard (0..<3).contains(where: { abs(next[$0] - previous[$0]) >= 0.00001 }) else { return }
        let changes = Dictionary(uniqueKeysWithValues: (0..<3).map { (base + UInt32($0), next[$0]) })
        if keyTransformGroup(id, detail: layerDetail, changes: changes) { return }
        let animated = (layerDetail["animatedMask"] as? NSNumber)?.uint32Value ?? 0
        let keyMask = (layerDetail["keyAtPlayhead"] as? NSNumber)?.uint32Value ?? 0
        // Submission is asynchronous: three scalar setters would each read
        // the same old XYZ and overwrite the preceding axis command.
        mutate { core in
            for axis in 0...2 where abs(next[axis] - previous[axis]) >= 0.00001 {
                let property = base + UInt32(axis)
                // Na cena 3D também: o dedo no nulo/objeto animado grava o keyframe do cabeçote —
                // e em cima de um keyframe grava nele mesmo com o Auto-Key desligado (`transformWrite`).
                let isAnimated = animated & (UInt32(1) << property) != 0
                let isKeyHere = keyMask & (UInt32(1) << property) != 0
                if isAnimated && (autoKeyTransforms || isKeyHere) {
                    core.gestureKeyframe(forLayer: id, property: property, value: next[axis], wholeGroup: false)
                } else { core.layoutTransform(id, property: property, value: next[axis]) }
            }
        }
        refreshModel(force: true)
    }

    func addLight(_ kind: UInt32) {
        let id = engine.addLight(kind)
        guard id >= 0 else { toast = AureaText.t("scene_light_failed"); return }
        selection = [id]; engine.selectLayers([NSNumber(value: id)])
        refreshModel(force: true)
    }
    func setLightParam(_ param: UInt32, value: Float) {
        guard let id = primarySelection else { return }
        mutate { $0.setLightParam(id, param: param, value: value) }
        refreshModel(force: true)
    }
    func toggleLightKey(_ param: UInt32, value: Float) {
        guard let id = primarySelection else { return }
        let property: UInt32
        switch param { case 1...4: property = 20 + param; case 6: property = 25; case 7: property = 26; default: return }
        let here = ((detail["keyAtPlayhead"] as? NSNumber)?.uint32Value ?? 0) & (1 << property) != 0
        let local = localPlayhead
        mutate { core in
            if here { core.deleteKeyframe(forLayer: id, property: property, time: local) }
            else { core.insertKeyframe(forLayer: id, property: property, time: local, value: value) }
        }
        refreshModel(force: true)
    }

    // --- Lente da câmera 3D ---------------------------------------------------
    func setCameraObjectTarget(_ camera: Int64, target: Int64) {
        guard engine.cameraTarget(camera) != target else { return }
        guard engine.setCameraTarget(camera, target: target) else {
            toast = AureaText.t("camera_target_error")
            return
        }
        syncAfterEdit()
    }

    /// Índices de LayerSetCameraParam (ver Command.hpp): 0 mm, 1 DOF, 2 foco, 3 f/, 4 desfoque ×.
    static let cameraLensFocal: UInt32 = 0
    static let cameraLensDof: UInt32 = 1
    static let cameraLensFocus: UInt32 = 2
    static let cameraLensAperture: UInt32 = 3
    static let cameraLensBlur: UInt32 = 4
    /// A câmera afeta as camadas 2D abaixo dela (0/1).
    static let cameraAffectsBelow: UInt32 = 7
    /// 0.4.6: câmera paralela (ortográfica, `CameraData::parallel`).
    static let cameraParallel: UInt32 = 8

    /// Trilha animável de um parâmetro da lente (`aurea::TrackProperty`; DOF ligado não anima).
    func cameraLensTrack(_ param: UInt32) -> UInt32? {
        switch param {
        case AureaModel.cameraLensFocal: return 16
        case AureaModel.cameraLensFocus: return 17
        case AureaModel.cameraLensAperture: return 18
        case AureaModel.cameraLensBlur: return 38
        default: return nil
        }
    }

    /// Escreve um parâmetro da lente; trilha com keyframe → keyframe no cabeçote, senão o valor parado.
    func setCameraLens(_ param: UInt32, value: Float) {
        guard let id = primarySelection, value.isFinite else { return }
        if selectedLayer?.locked == true { toast = AureaText.t("editor_camada_bloqueada"); return }
        mutate { $0.setCameraParam(id, param: param, value: value) }
        refreshModel(force: true)
    }

    /// ◇ da lente: alterna o keyframe no cabeçote com o valor atual da lente.
    func toggleCameraLensKey(_ param: UInt32) {
        guard let id = primarySelection, let property = cameraLensTrack(param), cameraLens.count >= 9 else { return }
        let value: Float
        switch param {
        case AureaModel.cameraLensFocal: value = cameraLens[0]
        case AureaModel.cameraLensFocus: value = cameraLens[3]
        case AureaModel.cameraLensAperture: value = cameraLens[4]
        default: value = cameraLens[5]
        }
        let local: Int32 = localPlayhead
        let here: Bool = (keysForLayer(id) ?? []).contains { $0.property == property && $0.effectIndex == UInt32.max && $0.time == local }
        mutate { core in
            core.beginUndoGroup()
            if here { core.deleteKeyframe(forLayer: id, property: property, time: local) }
            else { core.insertKeyframe(forLayer: id, property: property, time: local, value: value) }
            core.endUndoGroup()
        }
        refreshModel(force: true)
    }

    /// "Tocar para focar": arma o próximo toque no palco.
    func armPickFocus() {
        guard let layer = selectedLayer, primarySelection != nil else { return }
        if layer.kind != 8 { toast = AureaText.t("lens_msg_not_camera"); return }
        if layer.locked { toast = AureaText.t("editor_camada_bloqueada"); return }
        engine.run { $0.pause() }
        cancelMotionPick()
        focusPick = true
        toast = AureaText.t("lens_msg_tap_to_focus")
    }
    func cancelFocusPick() { focusPick = false }
    /// Toque em (x, y) da composição: mede e grava a distância de foco (um comando = um desfazer).
    func finishFocusPick(_ point: CGPoint) {
        focusPick = false
        guard let id = primarySelection, selectedLayer?.kind == 8 else { return }
        let distance: Float = engine.pickFocusDistance(id, x: Float(point.x), y: Float(point.y))
        guard distance >= 0, distance.isFinite else { toast = AureaText.t("lens_msg_nothing_there"); return }
        mutate { $0.setCameraParam(id, param: AureaModel.cameraLensFocus, value: distance) }
        refreshModel(force: true)
        toast = AureaText.t("lens_msg_focus_set", numeroPtBr(distance, casas: 0))
    }

    func addCamera() {
        let id = engine.addCamera()
        if id >= 0 { selection = [id]; engine.selectLayers([NSNumber(value: id)]) }
        else { toast = AureaText.t("msg_nao_foi_possivel_criar_a_camera", String(-id)) }
        showAddLayer = false
        syncAfterEdit()
    }

    // ---- Real Camera (RealCameraStage.swift): a câmera 3D segue o iPhone ----

    /// "Real Camera" no menu de adicionar: cria a câmera e liga a sessão do sensor.
    func startRealCamera() {
        let id = engine.addCamera()
        guard id >= 0 else { toast = AureaText.t("msg_nao_foi_possivel_criar_a_camera", String(-id)); return }
        if sceneEditor { exitSceneEditor() }   // a faixa e o sensor vivem no palco normal
        pause()
        selection = [id]; engine.selectLayers([NSNumber(value: id)])
        showAddLayer = false
        syncAfterEdit()
        RealCameraState.shared.start(self, layer: id)
    }

    // The shared engine owns playback, recording history and the exact native
    // frame. Sensor callbacks never decide recording from the UI status cache.
    func realCameraStart(_ layer: Int64) -> Bool {
        guard started, layers.contains(where: { $0.id == layer }) else { return false }
        return engine.realCameraStart(layer)
    }

    func realCameraRecord(_ recording: Bool) -> Bool {
        let result = engine.realCameraRecord(recording)
        refreshStatus()
        if !recording { refreshModel(force: true) }
        return result
    }

    func realCameraSample(_ pose: simd_float4x4, timestamp: Double, positional: Bool,
                          sensitivity: Float, inverted: Bool) -> Bool {
        guard timestamp.isFinite, timestamp >= 0,
              timestamp < Double(UInt64.max) / 1.0e9 else { return false }
        let timestampNs = UInt64(timestamp * 1.0e9)
        let accepted = engine.realCameraSample(pose, timestampNs: timestampNs,
            positional: positional, sensitivity: sensitivity, inverted: inverted)
        if accepted { engine.wakeRender() }
        return accepted
    }

    func realCameraHold() -> Bool { engine.realCameraHold() }

    func realCameraRecenter() -> Bool {
        let result = engine.realCameraRecenter()
        refreshStatus()
        return result
    }

    func realCameraStop() {
        engine.realCameraStop()
        refreshStatus()
        refreshModel(force: true)
    }

    func realCameraStatus() -> [NSNumber] { engine.realCameraStatus() }

    /// Liga ou desliga o 3D de uma camada qualquer (o símbolo dela no cabeçalho da linha do tempo).
    func setLayer3D(_ id: Int64, on: Bool) {
        guard engine.setLayer3D(on, forLayer: id) else { return }
        syncAfterEdit()
    }

    /// Liga ou desliga o desfoque de movimento de uma camada, com o aviso (par do Android).
    func setLayerMotionBlur(_ id: Int64, on: Bool) {
        mutate { $0.setMotionBlur(on, forLayer: id) }
        syncAfterEdit()
        toast = AureaText.t(on ? "msg_desfoque_de_movimento_ligado" : "msg_desfoque_de_movimento_desligado")
    }

    func enableLayer3D() {
        guard let id = primarySelection, engine.enableLayer3D(id) else { return }
        syncAfterEdit()
    }

    func addNull(threeD: Bool) {
        let id = engine.addNull(threeD)
        if id >= 0 { selection = [id]; engine.selectLayers([NSNumber(value: id)]) }
        // Par do Android: o nulo que não nasce DIZ por quê (antes sumia calado).
        else { toast = AureaText.t("msg_nao_foi_possivel_criar_o_nulo", String(-id)) }
        showAddLayer = false
        syncAfterEdit()
    }

    /// 0.5.4: o texto 3D é pago (AureaHyper). Toda entrada que CRIA texto 3D passa por
    /// aqui; sem o acesso (Text3DGate) nada é criado e o editor abre a folha bloqueada
    /// do Hyper (`hyperLockedPrompt`). `gate: false` só nas cenas de teste de UI.
    /// Par de EditorStore.addText3D.
    @discardableResult
    func addText3D(content: String, depth: Float, openEditor: Bool = true, gate: Bool = true,
                   helical: Bool = false) -> Int64 {
        if gate && Text3DGate.locked() {
            showAddLayer = false
            toast = AureaText.t("text3d_locked")
            // Depois que a folha de adicionar fecha: duas apresentações juntas o SwiftUI ignora.
            DispatchQueue.main.asyncAfter(deadline: .now() + 0.35) { [weak self] in self?.hyperLockedPrompt = true }
            return -1
        }
        let id = engine.addText3D(helical ? "AUREA AUREA AUREA" : content, depth: depth, alignment: 1,
                                  r: 1, g: 1, b: 1, helical: helical)
        if id >= 0 { selection = [id]; engine.selectLayers([NSNumber(value: id)]) }
        showAddLayer = false
        syncAfterEdit()
        if id >= 0 && openEditor { openTextContentEditor(selectAll: true) }
        return Int64(id)
    }

    /// Imagem com transparência: a silhueta vira o objeto. A placa (sem alfa) fica para a
    /// opaca e para o vídeo. Par de EditorStore.layerTo3DObject.
    func layerTo3DObject(_ id: Int64, kind: UInt32, name: String, done: @escaping (Int64) -> Void) {
        let source = kind == 2 ? engine.layerSourcePath(id) : ""
        guard !source.isEmpty, !importingMedia else { done(Int64(engine.layerTo3DObject(id, name: name))); return }
        importingMedia = true
        operationMessage = AureaText.t("image3d_creating")
        let operation = beginProjectOperation()
        let engine = self.engine
        mediaQueue.async { [weak self] in
            let url = source.contains("://") ? URL(string: source) : URL(fileURLWithPath: source)
            var made: Int64 = -1
            if let url, let saved = saveShape3DImage(url), !saved.opaque { made = Int64(engine.layerToImage3D(id, path: saved.path, name: name)) }
            DispatchQueue.main.async {
                guard let self else { return }
                self.endProjectOperation(operation)
                self.importingMedia = false
                done(made >= 0 ? made : Int64(self.engine.layerTo3DObject(id, name: name)))
            }
        }
    }

    /// + › 3D › PNG para 3D. Par de EditorStore.addImage3D: a transparência da
    /// imagem dá a silhueta do objeto, e o motor a traça fora da thread principal.
    func addImage3D(url: URL) {
        guard !importingMedia else { toast = AureaText.t("ios_importing_media"); return }
        importingMedia = true
        operationMessage = AureaText.t("image3d_creating")
        let operation = beginProjectOperation()
        let project = projectGeneration
        let scoped = url.startAccessingSecurityScopedResource()
        let engine = self.engine
        let name = AureaText.t("image3d_layer")
        mediaQueue.async { [weak self] in
            defer { if scoped { url.stopAccessingSecurityScopedResource() } }
            let saved = saveShape3DImage(url)
            let id: Int64 = saved.map { Int64(engine.addImage3D($0.path, name: name)) } ?? -17   // Errc::UnsupportedFormat
            DispatchQueue.main.async {
                guard let self else { return }
                self.endProjectOperation(operation)
                self.importingMedia = false
                guard self.projectGeneration == project else { return }
                if id >= 0 {
                    self.selection = [id]; self.engine.selectLayers([NSNumber(value: id)])
                    if saved?.opaque == true { self.toast = AureaText.t("image3d_no_alpha") }
                } else {
                    let code = Int32(truncatingIfNeeded: -id)
                    self.toast = AureaText.t(code == 2 ? "image3d_err_empty" : AureaModel.text3DFailureKey(code: code) ?? "msg_nao_foi_possivel_importar_a_imagem")
                }
                self.showAddLayer = false
                self.syncAfterEdit()
            }
        }
    }

    /// 0.4.1 (mockup "interface 03"): Elementos › Aurora — camada de ajuste com o efeito Aurora.
    func addAurora() {
        let id = engine.addAurora()
        if id >= 0 { selection = [id]; engine.selectLayers([NSNumber(value: id)]) }
        showAddLayer = false
        syncAfterEdit()
    }

    /// 0.4.1: + › 3D › Reflective Floor — camada de ajuste com o efeito: o chão reflete tudo
    /// o que está abaixo (2D, 3D, partículas). Par do Android.
    func addReflectiveFloor() {
        let id = engine.addReflectiveFloor()
        if id >= 0 {
            selection = [id]; engine.selectLayers([NSNumber(value: id)])
            toast = AureaText.t("scene_floor_reflective_on")
        }
        showAddLayer = false
        syncAfterEdit()
    }

    func addParticles(_ preset: UInt32) {
        let id = engine.addParticles(preset)
        if id >= 0 { selection = [id]; engine.selectLayers([NSNumber(value: id)]) }
        showAddLayer = false
        syncAfterEdit()
    }

    // =========================================================================
    // Export
    // =========================================================================
    func startExport() {
        guard started, !stopping, !exporting else { return }
        exportedURL = nil
        exportProgress = [:]; exportMessage = nil; exportCancelled = false; exportSavedToPhotos = false
        exportStalled = false
        exportWatch = ExportStallWatch()
        exportReportLog = ExportReportLog()
        let options = exportOptions
        // Codificador escolhido no Avançado: a escada começa nesse degrau. No
        // Automático, se o app fechou no meio do export anterior, começa no
        // degrau que a escada usaria para falta de memória, e a tela diz por quê.
        var startAttempt = min(options.encoder, 2)
        exportLighterAfterClose = false
        exportPausedForBackground = false
        // 0.3.2: depois de o processo morrer no meio, a partida pergunta antes
        // ao motor por um checkpoint deste pedido (prepareExport, fora da main):
        // havendo, continua dele, no degrau que o gravou.
        var probeCheckpoint = false
        if !exportDeathChecked {
            exportDeathChecked = true
            // 0.5.3 (decisão do dono): o processo anterior morreu exportando →
            // o orçamento de memória do motor desce um degrau (até 3) e fica
            // assim até um export de vídeo terminar (ExportMemoryStep).
            if Self.previousExportDied { ExportMemoryStep.store(ExportMemoryStep.current() + 1) }
            // 0.5.3 (P1-6 / R-33): o app recolhido com o export PAUSADO em
            // segundo plano também pergunta pelo checkpoint, mas não é morte
            // por memória: sem achar, começa no degrau pedido.
            probeCheckpoint = (Self.previousExportDied || Self.previousExportPaused) && startAttempt == 0 && options.kind == .video
            // 18/11/2026: a 1a morte só aperta a memória (menos quadros em voo,
            // mesmo encoder e qualidade); o caminho mais leve do encoder só a
            // partir da 2a morte seguida (degrau de memória 2 ou mais).
            if Self.previousExportDied && startAttempt == 0 && options.kind == .video && ExportMemoryStep.current() >= 2 {
                let lighter = Self.nextExportAttempt(0, code: 8, failure: 0, stalled: false, tooLong: false, options: options)
                if lighter > 0 && lighter <= 6 {
                    NSLog("AureaExport: previous process died while exporting; starting at attempt %u", lighter)
                    startAttempt = lighter
                    exportLighterAfterClose = true
                }
            }
        }
        exportSafeMode = startAttempt
        if options.kind == .video { UserDefaults.standard.set(true, forKey: Self.exportInFlightKey) }
        ProblemReport.beginExportDiagnostics(previous: engine.exportDiagnostics())
        if options.kind == .video { startExportDiagnosticsTimer() }
        exportedKind = options.kind
        // Omega exportação (bug 1 da 0.3.4): o tipo pedido fica no log do app.
        NSLog("AureaExport: start kind=%ld engineCode=%u", options.kind.rawValue, options.kind.engineCode)
        // 0.5.3 (P0-10 / R-31): o título passa pela regra do arquivo do projeto
        // (safeFileName) antes de virar o nome do arquivo exportado.
        let safeName = Self.safeFileName(projectName)
        let base = safeName.isEmpty ? "Aurea" : safeName
        var url = AureaPaths.documents.appendingPathComponent("\(base).\(options.kind.fileExtension)")
        var counter = 1
        while FileManager.default.fileExists(atPath: url.path) {
            url = AureaPaths.documents.appendingPathComponent("\(base) \(counter).\(options.kind.fileExtension)")
            counter += 1
        }
        pendingExportURL = url
        pendingExportOptions = options
        prepareExport(url, options: options, safeMode: startAttempt, probeCheckpoint: probeCheckpoint)
    }

    /// Cleanup, snapshot and codec startup can wait. Publish busy/preparing
    /// first, then use the same queue that stop drains before bridge teardown.
    /// Safe-mode restarts also enter this path with the original frozen options.
    private func prepareExport(_ url: URL, options: ExportOptions, safeMode: UInt32, probeCheckpoint: Bool = false) {
        exportTimer?.invalidate(); exportTimer = nil
        let request = ExportStartupRequest()
        exportStartup = request
        exportResumedFromPercent = -1
        exportPreparing = true; exporting = true
        exportMessage = AureaText.t("msg_preparando")
        exportProgress = [:]
        startPreparingWatch(request)
        followPlayback(false)
        releaseInterfaceCaches()
        let native = engine, project = projectGeneration
        let imageFps = imageExportFps(options)
        // A taxa que sai de fato (0 = a do projeto): o aviso "até N qps" vale
        // também para um projeto a 120 exportado "do projeto".
        let requestedFps = options.fps > 0 ? options.fps : compositionFps
        let plannedTooLong = plannedExportSeconds(options) > Self.exportMaxSeconds
        // 0.5.3: o degrau do orçamento de memória (sobe quando o processo
        // anterior morreu exportando) vai ao motor antes de cada partida de vídeo.
        let memoryStep = ExportMemoryStep.current()
        // 0.5.3 (P2-1): a memória da escada de encoders deste aparelho.
        configureExportRungMemory()
        mediaQueue.async { [weak self] in
            var ok = false, level = safeMode
            var busyLeft = Self.exportBusyRetries
            var imageCode: Int32 = 0
            var progress: [String: Any] = [:]
            if options.kind == .video && probeCheckpoint && !request.isCancelled,
               let checkpoint = native.exportResumeCandidate(codec: options.codec, height: options.shortSide, fps: options.fps,
                   bitrateMbps: options.bitrateMbps, audioBitrateKbps: options.audioBitrateKbps, aiUpscale: options.aiUpscale,
                   trimToContent: options.trimToContent, quality: options.quality),
               let checkpointLevel = checkpoint["safeMode"]?.uint32Value {
                // O motor guardou um checkpoint deste pedido: continua dele, no
                // degrau que o gravou, em vez de começar num mais leve.
                NSLog("AureaExport: previous process died while exporting; continuing attempt %u from frame %u",
                      checkpointLevel, checkpoint["resumeFrame"]?.uint32Value ?? 0)
                level = checkpointLevel
                DispatchQueue.main.async {
                    guard let self, self.exportStartup === request else { return }
                    self.exportLighterAfterClose = false
                    self.exportMessage = AureaText.t("app_export_resumed")
                }
            }
            if let job = options.hyperJob {
                // AureaHyper: o job da Home (mesma fonte, receita e saída retomam do checkpoint).
                if !request.isCancelled {
                    let code = native.startHyperJob(job.source, recipe: job.recipe.map { NSNumber(value: $0) }, output: url.path)
                    ok = code == 0
                    if !ok { progress = ["result": NSNumber(value: code)] }
                }
            } else if options.kind == .video {
                while !request.isCancelled {
                    let previous = native.exportProgress()
                    let previousDiagnostics = native.exportDiagnostics()
                    native.setExportMemoryStep(memoryStep)
                    let code = native.startExportChecked(to: url.path, codec: options.codec,
                        height: options.shortSide, fps: options.fps, bitrateMbps: options.bitrateMbps,
                        audioBitrateKbps: options.audioBitrateKbps, aiUpscale: options.aiUpscale,
                        trimToContent: options.trimToContent, quality: options.quality, safeMode: level)
                    let diagnostics = native.exportDiagnostics()
                    // A fast failed attempt can finish between timer ticks.
                    // Persist its immutable evidence before beginning a retry.
                    DispatchQueue.main.async {
                        guard let self, self.exportStartup === request, self.started,
                              self.projectGeneration == project, self.pendingExportURL == url else { return }
                        ProblemReport.recordExportDiagnostics(diagnostics)
                    }
                    ok = code == 0
                    if ok || request.isCancelled { break }
                    progress = Self.exportStartupProgress(native.exportProgress(), previous: previous, code: code,
                        previousDiagnostics: previousDiagnostics, diagnostics: diagnostics)
                    // A escada de tentativas (export/ExportAttempts.hpp, a mesma regra do Android).
                    let failure = (progress[AureaExportFailure] as? NSNumber)?.uint32Value ?? 0
                    // 0.5.3 (diagnóstico local): o degrau que não partiu, com código e motivo.
                    let failedLevel = level
                    DispatchQueue.main.async {
                        guard let self, self.exportStartup === request else { return }
                        self.exportReportLog.attempt(level: failedLevel, code: code, failure: failure)
                    }
                    var next = Self.nextExportAttempt(level, code: code, failure: failure, stalled: false,
                                                      tooLong: code == 6 && plannedTooLong, options: options)
                    if next & Self.exportAttemptWait != 0 {
                        // O motor ainda solta o export anterior: espera e refaz o mesmo degrau.
                        if busyLeft > 0 { busyLeft -= 1; Thread.sleep(forTimeInterval: 1.5); continue }
                        next = Self.nextExportAttempt(level, code: 15, failure: 0, stalled: false, tooLong: false, options: options)
                        if next & Self.exportAttemptWait != 0 { next = 0 }
                    }
                    if next == 0 { break }
                    level = next
                    let notice = Self.exportRetryNotice(next, options: options, requestedFps: requestedFps)
                    DispatchQueue.main.async {
                        guard let self, self.exportStartup === request else { return }
                        self.exportMessage = notice
                    }
                }
            } else if !request.isCancelled {
                imageCode = native.startImageExport(to: url.path, format: options.kind.engineCode,
                    shortSide: options.imageShortSide, maxWidth: options.gifWidth,
                    fps: imageFps, trimToContent: options.trimToContent)
                ok = imageCode == 0
            }
            // Cancel may predate the native startup gate. Reapply it once a
            // context exists; never turn that race into a successful publish.
            if request.isCancelled { native.cancelExport() }
            let succeeded = ok, usedSafeMode = level, finalProgress = progress, finalImageCode = imageCode
            DispatchQueue.main.async {
                guard let self, self.exportStartup === request, self.started,
                      self.projectGeneration == project, self.pendingExportURL == url else { return }
                self.exportStartup = nil
                self.exportPreparing = false
                self.stopPreparingWatch()
                self.exportSafeMode = usedSafeMode
                if request.isPaused && !succeeded {
                    // Pausado no "Preparando" (segundo plano): saída, opções e
                    // degrau ficam; ao voltar, o mesmo export é refeito.
                    self.exportMessage = nil
                    self.exportPausedInStartup = true
                    if !self.appInBackground { self.resumePausedExport() }
                    return
                }
                self.exportReducedSide = options.kind == .video ? Self.exportReducedShortSide(usedSafeMode, options: options) : 0
                self.exportReducedFps = options.kind == .video ? Self.exportAttemptReducedFps(usedSafeMode, requestedFps: requestedFps) : 0
                self.exportMessage = nil
                if succeeded {
                    if request.isCancelled || self.exportCancelled { native.cancelExport() }
                    self.exportWatch = ExportStallWatch()
                    self.startExportPolling()
                    return
                }
                self.exporting = false
                self.recordExportDiagnostics()
                // A partida falhou: o motor não abriu este export; o destino (só dele) sai.
                DispatchQueue.global(qos: .utility).async { try? FileManager.default.removeItem(at: url) }
                self.pendingExportURL = nil; self.pendingExportOptions = nil
                self.exportProgress = finalProgress
                if request.isCancelled || self.exportCancelled { return }
                if options.kind == .video {
                    let message = finalProgress["message"] as? String ?? ""
                    let code = (finalProgress["result"] as? NSNumber)?.intValue ?? 0
                    // 0.5.2: a mesma linha do Android (Exporter: "nao iniciou"), com a
                    // etapa da partida; antes o iOS nunca gravava o último export.
                    ProblemReport.noteExport("iOS \(UIDevice.current.systemVersion): nao iniciou codigo=\(code) seguranca=\(usedSafeMode) " +
                        "formato=\(options.kind) lado=\(options.shortSide) hevc=\(options.codec == .hevc) " +
                        "\(Self.exportDiagnosticStage(self.engine.exportDiagnostics())) motor=\"\(message)\"",
                        context: self.exportReportContext())
                    self.exportMessage = code == 0 ? AureaText.t("ios_export_could_not_start")
                        : code == 2 ? AureaText.t("export_project_limit")
                        : code == 32 ? AureaText.t("expfail_render_hung")
                        : code == 6 && self.plannedExportSeconds(options) > Self.exportMaxSeconds
                        ? AureaText.t("exp_too_long_3h")
                        : Self.exportAfterLadder(AureaEngineText.sentence(message, code: code), attempt: usedSafeMode,
                                                 progress: finalProgress)
                } else {
                    self.exportMessage = finalImageCode == 2 ? AureaText.t("export_project_limit")
                        : finalImageCode == 6 && self.plannedExportSeconds(options) > Self.exportMaxSeconds
                        ? AureaText.t("exp_too_long_3h")
                        : finalImageCode == 6 && options.kind != .frame
                        ? AureaText.t("exp2_too_long") : AureaEngineText.sentence(nil, code: Int(finalImageCode))
                }
                self.toast = self.exportMessage
            }
        }
    }

    /// Only a newly published failed startup may suggest a codec retry. The
    /// native gate clears old progress before preparation; early admission
    /// errors can still leave the previous session, which must be discarded.
    nonisolated private static func exportStartupProgress(_ candidate: [String: Any], previous: [String: Any], code: Int32,
                                                        previousDiagnostics: String = "", diagnostics: String = "") -> [String: Any] {
        func token(_ raw: String) -> String? {
            guard let value = (try? JSONSerialization.jsonObject(with: Data(raw.utf8))) as? [String: Any],
                  let token = value["sessionToken"] as? String, !token.isEmpty else { return nil }
            return token
        }
        let fresh: Bool
        if let before = token(previousDiagnostics), let after = token(diagnostics) { fresh = before != after }
        else { fresh = !NSDictionary(dictionary: candidate).isEqual(to: previous) }
        guard (candidate["finished"] as? NSNumber)?.boolValue == true,
              (candidate["result"] as? NSNumber)?.int32Value == code,
              fresh else {
            return ["result": NSNumber(value: code)]
        }
        return candidate
    }

    /// O plano do export como imagem pela regra do motor (dimensões, quadros, bytes).
    func imageExportPlan() -> [String: NSNumber]? {
        let options = exportOptions
        return engine.imageExportPlan(options.kind.engineCode, shortSide: options.imageShortSide, maxWidth: options.gifWidth,
                                      fps: imageExportFps(options), trimToContent: options.trimToContent)
    }

    private func imageExportFps(_ options: ExportOptions) -> Double {
        switch options.kind {
        case .gif, .webp: return options.gifFps
        case .sequence: return options.fps
        default: return 0
        }
    }

    func cancelExport() {
        guard exporting && !exportPublishing else { return }
        // 0.2.4 (C5): o Cancelar fica sempre ativo. Tocar de novo enquanto a
        // preparação não volta (chamada nativa presa) libera a tela, como o
        // Android faz depois do watchdog.
        if exportCancelled && exportPreparing { abandonPreparingExport(AureaText.t("app_export_cancelled")); return }
        exportPausedForBackground = false
        exportCancelled = true
        exportStartup?.cancel()
        engine.cancelExport()
    }

    /// Teto do motor (EngineConfig::maxExportSeconds) e a duração pedida, só para
    /// explicar a recusa; a regra continua no motor.
    static let exportMaxSeconds: Double = 3 * 3600
    /// kExportAttemptWait / kExportAttemptBusyRetries (export/ExportAttempts.hpp).
    nonisolated static let exportAttemptWait: UInt32 = 0x100
    nonisolated static let exportBusyRetries = 2

    /// 0.5.2 (E4): "etapa=<onde a sessão está ou parou> espera=<ms>" do
    /// diagnóstico do motor (ExportDiagnostics.hpp: sessionStage, ou endedFrom
    /// quando ela já acabou em failed/cancelled) e o ponto do quadro
    /// incompleto. O mesmo texto do Android (Exporter.diagnosticStage).
    nonisolated static func exportDiagnosticStage(_ raw: String) -> String {
        guard let json = (try? JSONSerialization.jsonObject(with: Data(raw.utf8))) as? [String: Any] else { return "etapa=?" }
        let stage = json["sessionStage"] as? String ?? ""
        let ended = json["endedFrom"] as? String ?? ""
        let useEnded = (stage == "failed" || stage == "cancelled") && !ended.isEmpty
        let name = useEnded ? ended : stage
        let waited = ((useEnded ? json["endedFromMs"] : json["sessionWaitMs"]) as? NSNumber)?.int64Value ?? 0
        let site = json["incompleteSite"] as? String ?? ""
        return "etapa=\(name.isEmpty ? "?" : name) espera=\(waited)ms" + (site.isEmpty ? "" : " ponto=\(site)")
    }

    /// O próximo degrau da escada de tentativas depois de uma falha (a regra do motor).
    nonisolated static func nextExportAttempt(_ attempt: UInt32, code: Int32, failure: UInt32, stalled: Bool, tooLong: Bool,
                                              options: ExportOptions) -> UInt32 {
        AureaEngine.exportNextAttempt(attempt, code: code, failure: failure, stalled: stalled, tooLong: tooLong,
                                      shortSide: options.shortSide, fps: options.fps, hevc: options.codec == .hevc,
                                      upscale: options.aiUpscale > 0)
    }

    /// Lado menor que o degrau exporta, quando fica abaixo do pedido (0 = o pedido).
    nonisolated static func exportReducedShortSide(_ attempt: UInt32, options: ExportOptions) -> UInt32 {
        let side = AureaEngine.exportAttemptShortSide(attempt & 0xFF, requested: options.shortSide)
        return attempt > 0 && options.shortSide > 0 && side > 0 && side < options.shortSide ? side : 0
    }

    /// Taxa que o degrau exporta, quando fica abaixo da pedida (0 = a pedida).
    /// 0.3.2: o que o motor teve de reduzir (Engine::ExportFlag; antes só ia
    /// para o log). A mesma lista do Android (Exporter.qualityNotes).
    nonisolated static func exportQualityNotes(_ flags: UInt32) -> [String] {
        var notes: [String] = []
        if flags & AureaExportFlag.resolutionCapped.rawValue != 0 { notes.append(AureaText.t("export_note_resolution_capped")) }
        if flags & AureaExportFlag.blurReduced.rawValue != 0 { notes.append(AureaText.t("export_note_blur_reduced")) }
        if flags & AureaExportFlag.environmentFallback.rawValue != 0 { notes.append(AureaText.t("export_note_environment_fallback")) }
        if flags & AureaExportFlag.modelFallback.rawValue != 0 { notes.append(AureaText.t("export_note_model_fallback")) }
        if flags & AureaExportFlag.elementsOmitted.rawValue != 0 { notes.append(AureaText.t("export_note_elements_omitted")) }
        if flags & AureaExportFlag.audioOmitted.rawValue != 0 { notes.append(AureaText.t("export_note_audio_omitted")) }
        return notes
    }

    nonisolated static func exportAttemptReducedFps(_ attempt: UInt32, requestedFps: Double) -> Int {
        let cap = AureaEngine.exportAttemptFpsCap(attempt & 0xFF)
        return attempt & 0xFF > 0 && cap > 0 && requestedFps > cap + 0.01 ? Int(cap.rounded()) : 0
    }

    /// O aviso enquanto a exportação recomeça num degrau mais compatível
    /// (como no Android desde a 0.2.7: diz também quando a taxa cai).
    nonisolated static func exportRetryNotice(_ attempt: UInt32, options: ExportOptions, requestedFps: Double) -> String {
        let side = exportReducedShortSide(attempt, options: options)
        var notice = side > 0 ? AureaText.t("export_retry_lower", Int(side)) : AureaText.t("export_retry_compatible")
        let fps = exportAttemptReducedFps(attempt, requestedFps: requestedFps)
        if fps > 0 { notice += " " + AureaText.t("export_retry_fps", fps) }
        return notice
    }
    func plannedExportSeconds(_ options: ExportOptions) -> Double {
        Double(engine.exportDuration(options.trimToContent)) / max(1, compositionFps)
    }

    private func startPreparingWatch(_ request: ExportStartupRequest) {
        preparingTimer?.invalidate()
        preparingWatch = ExportStallWatch()
        let timer = Timer(timeInterval: 1, repeats: true) { [weak self] _ in
            Task { @MainActor in
                guard let self, self.exporting, self.exportPreparing, self.exportStartup === request else {
                    self?.stopPreparingWatch(); return
                }
                let message = self.engine.exportProgress()["message"] as? String ?? ""
                switch self.preparingWatch.observe(now: ProcessInfo.processInfo.systemUptime, framesDone: 0, message: message) {
                case .cancel:
                    self.exportStalled = true
                    request.cancel()
                    self.engine.cancelExport()
                case .giveUp:
                    self.abandonPreparingExport(AureaText.t("ios_export_failed_detail", AureaText.t("expfail_stuck")))
                case .running:
                    break
                }
            }
        }
        RunLoop.main.add(timer, forMode: .common)
        preparingTimer = timer
    }

    private func stopPreparingWatch() {
        preparingTimer?.invalidate(); preparingTimer = nil
    }

    /// A preparação não voltou: a tela se libera. O motor segue com o próprio
    /// prazo; o próximo export espera ou recebe o motivo dele.
    private func abandonPreparingExport(_ message: String) {
        // 0.5.2: a partida que não voltou vai para o próximo relato com a etapa
        // em que parou (a mesma linha do Android: "partida presa").
        if !exportCancelled {
            ProblemReport.noteExport("iOS \(UIDevice.current.systemVersion): partida presa " +
                "\(Self.exportDiagnosticStage(engine.exportDiagnostics())) seguranca=\(exportSafeMode) formato=\(exportedKind)",
                context: exportReportContext())
        }
        stopPreparingWatch()
        exportStartup?.cancel()
        engine.cancelExport()
        exportStartup = nil
        exportPreparing = false
        exporting = false
        pendingExportURL = nil; pendingExportOptions = nil
        exportMessage = message
        toast = message
    }

    /// Save-on-background must not contend with the snapshot on UIKit. Queue
    /// it after the cancelled startup, then suspend on the ordered lifecycle
    /// queue so a quick foreground resume cannot overtake this operation.
    private func suspendPreparingExport() {
        if exportedKind == .video, let request = exportStartup, !exportCancelled {
            // 0.3.2: pausa, não cancela — o motor para a partida (a GPU não pode
            // ser usada em segundo plano) e guarda o checkpoint; ao voltar, o
            // mesmo export é refeito (resumePausedExport).
            request.pause()
            if !exportPausedForBackground { exportReportLog.paused() }
            exportPausedForBackground = true
            engine.pauseExport()
            // 0.5.3 (P1-6 / R-33): pausado não é "morreu exportando".
            markExportInFlight(paused: true)
        } else {
            cancelExport()
        }
        exportBackgroundSavePending = true
        homeCardStale = true
        let native = engine, captures = mediaQueue, project = projectGeneration
        let save = screen == .editor && projectURL != nil
        let app = UIApplication.shared
        var task = UIBackgroundTaskIdentifier.invalid
        task = app.beginBackgroundTask(withName: "aurea-salvar-suspender") {
            if task != .invalid { app.endBackgroundTask(task); task = .invalid }
        }
        lifecycleQueue.async { [weak self] in
            let code = captures.sync { save ? native.saveProjectIfDirty() : -1 }
            native.suspend()
            DispatchQueue.main.async {
                if let self {
                    self.exportBackgroundSavePending = false
                    if self.projectGeneration == project {
                        if code == 0 || code == -1 { self.dirty = false }
                        else { self.toast = AureaText.t("ios_save_failed") }
                    }
                }
                if task != .invalid { app.endBackgroundTask(task); task = .invalid }
            }
        }
    }

    private var exportTimer: Timer?
    /// 1.0.8: conta os ticks do export para a etapa do relatório (CrashReporter.etapaExport).
    private var exportBreadcrumbTick = 0
    /// 0.2.4 (C5): o watchdog também vigia o "Preparando" (antes só o render).
    private var preparingTimer: Timer?
    private var preparingWatch = ExportStallWatch()
    private var exportDiagnosticsTimer: Timer?
    private func recordExportDiagnostics() {
        guard started, exportedKind == .video else { return }
        // 0.5.3 (diagnóstico local): o estado do aparelho e deste export entra
        // em cada amostra — é o registro que sobra quando o iOS mata o app.
        ProblemReport.exportState = exportReportState()
        ProblemReport.recordExportDiagnostics(engine.exportDiagnostics())
    }

    /// 0.5.3 (diagnóstico local, sem envio automático): memória, calor, degrau
    /// de memória, escada e pausas deste export para o registro do diagnóstico.
    /// Só números e códigos (nenhum nome de projeto, mídia ou caminho); barato
    /// o bastante para o timer de 1 s.
    private func exportReportState() -> [String: Any] {
        let info = ProcessInfo.processInfo
        let megabyte: UInt64 = 1024 * 1024
        return ["ramMB": Int(info.physicalMemory / megabyte),
                "availMB": Int(engine.availableMemoryBytes() / megabyte),
                "thermal": info.thermalState.rawValue,
                "lowPower": info.isLowPowerModeEnabled,
                "memStep": Int(ExportMemoryStep.current()),
                "ladder": exportReportLog.ladder,
                "pauses": exportReportLog.pauses,
                "resumes": exportReportLog.resumes]
    }

    /// 0.5.3 (diagnóstico local): o mesmo estado em texto, para a linha do
    /// último export com problema (ProblemReport.noteExport) — aparelho, RAM,
    /// calor, economia de energia e espaço livre (ProblemReport.deviceState),
    /// memória livre do processo, degrau de memória, escada e pausas, e por
    /// último o caminho do encoder (é o que o limite da linha corta primeiro).
    /// 0.5.3 (P2-1): a memória da escada de encoders deste aparelho (FFmpegExportSink:
    /// o degrau que falhou duas vezes é pulado; o encoder que descartou quadros vai
    /// em CBR). Em Caches; aparelho, iOS ou build do app diferentes começam do zero.
    /// A mesma regra do Android (Exporter.runExport).
    private func configureExportRungMemory() {
        AureaEngine.configureExportRungMemory(AureaPaths.caches.appendingPathComponent("export-rungs.txt").path,
            identity: "\(ProblemReport.deviceModel())|\(UIDevice.current.systemVersion)|\(ProblemReport.appBuild)")
    }
    private func exportReportContext() -> String {
        let free = engine.availableMemoryBytes() / (1024 * 1024)
        let encoder = String(AureaEngine.lastExportEncoderPath().prefix(160))
        return "\(ProblemReport.deviceState()) livre=\(free)MB passo=\(ExportMemoryStep.current()) \(exportReportLog.text)"
            + (encoder.isEmpty ? "" : " enc=\(encoder)")
    }
    private func startExportDiagnosticsTimer() {
        exportDiagnosticsTimer?.invalidate()
        let timer = Timer(timeInterval: 1, repeats: true) { [weak self] _ in
            Task { @MainActor in
                guard let self else { return }
                guard self.started, self.exporting else {
                    self.exportDiagnosticsTimer?.invalidate(); self.exportDiagnosticsTimer = nil; return
                }
                self.recordExportDiagnostics()
            }
        }
        RunLoop.main.add(timer, forMode: .common)
        exportDiagnosticsTimer = timer
    }

    /// A última rede contra "a exportação parou num percentual" — a MESMA regra
    /// do ExportStallWatchdog.kt (kExportUiStallSeconds / kExportUiGiveUpSeconds
    /// do motor, export/ExportWatchdog.hpp). O motor já tem prazo em toda
    /// espera; isto é para o que nem ele vê: sem mudança no progresso por
    /// 180 s a tela cancela; sem conclusão 15 s depois, desiste e se libera.
    struct ExportStallWatch {
        enum Verdict { case running, cancel, giveUp }
        static let stallSeconds: TimeInterval = 180
        static let giveUpSeconds: TimeInterval = 15
        /// 0.5.3 (P0-3): intervalo entre duas leituras acima disto = ninguém
        /// estava olhando (app suspenso, main presa). A mesma regra do
        /// ExportStallWatchdog.kt.
        static let observeGapSeconds: TimeInterval = 5
        /// kExportSafeModeMax e kExportRetryShift (ExportWatchdog.hpp).
        static let safeModeMax: UInt32 = 2
        static let retryShift: UInt32 = 16
        private var started = false
        private var lastDone = 0
        private var lastMessage = ""
        private var lastChange: TimeInterval = 0
        private var cancelAt: TimeInterval = 0
        private var lastObserved: TimeInterval = 0
        private(set) var cancelled = false

        mutating func observe(now: TimeInterval, framesDone: Int, message: String) -> Verdict {
            // 0.5.3 (P0-3): o tempo em que ninguém observou não conta como
            // export parado. Voltar de minutos suspenso cancelava um export
            // vivo (ou já desistia dele): as marcas andam junto com o intervalo.
            if started {
                let gap = now - lastObserved
                if gap > Self.observeGapSeconds {
                    lastChange += gap
                    if cancelled { cancelAt += gap }
                }
            }
            lastObserved = now
            if !started || framesDone != lastDone || message != lastMessage {
                started = true
                lastDone = framesDone
                lastMessage = message
                lastChange = now
            }
            if !cancelled {
                if now - lastChange < Self.stallSeconds { return .running }
                cancelled = true
                cancelAt = now
                return .cancel
            }
            return now - cancelAt >= Self.giveUpSeconds ? .giveUp : .running
        }

        /// O modo de segurança em que o motor manda refazer (bits 16..17).
        static func suggestedSafeMode(flags: UInt32) -> UInt32 { (flags >> retryShift) & 0x3 }
        /// Só sobe (nunca repete nem volta) e até o máximo; 0 = não refazer.
        static func nextSafeMode(current: UInt32, suggested: UInt32) -> UInt32 {
            suggested > current && suggested <= safeModeMax ? suggested : 0
        }
    }

    /// 0.5.3 (decisão do dono): o degrau do orçamento de memória do export,
    /// guardado entre execuções. Sobe um (até 3) quando o processo anterior
    /// morreu no meio de um export de vídeo e volta a 0 quando um export de
    /// vídeo termina; o motor o recebe antes de cada partida de vídeo
    /// (setExportMemoryStep → Engine::set_export_memory_step).
    enum ExportMemoryStep {
        static let key = "aurea.export.memoryStep"
        static let maximum = 3
        static func current() -> UInt32 {
            UInt32(min(max(UserDefaults.standard.integer(forKey: key), 0), maximum))
        }
        static func store(_ step: UInt32) {
            UserDefaults.standard.set(Int(min(step, UInt32(maximum))), forKey: key)
        }
    }

    /// 0.5.3 (diagnóstico local, sem envio automático): o que este export já
    /// tentou, para o relato — cada degrau da escada que falhou (degrau, código
    /// Errc, motivo ExportFailure, "t" = travou) e quantas vezes o segundo
    /// plano pausou e retomou. Só números; sem barras, que o relato trata como
    /// caminho de arquivo.
    struct ExportReportLog {
        static let attemptsMax = 12
        private(set) var attempts: [String] = []
        private(set) var dropped = 0
        private(set) var pauses = 0
        private(set) var resumes = 0

        mutating func attempt(level: UInt32, code: Int32, failure: UInt32, stalled: Bool = false) {
            let mark = stalled ? "t" : ""
            attempts.append("\(level & 0xFF)>c\(code)m\(failure)\(mark)")
            // O limite tira as mais antigas e conta quantas saíram.
            if attempts.count > Self.attemptsMax {
                attempts.removeFirst()
                dropped += 1
            }
        }
        mutating func paused() { pauses += 1 }
        mutating func resumed() { resumes += 1 }

        /// "0>c15m1,1>c8m4t" ("-" = nenhum degrau falhou; "+N," = N mais antigos cortados).
        var ladder: String {
            let more = dropped > 0 ? "+\(dropped)," : ""
            return more + (attempts.isEmpty ? "-" : attempts.joined(separator: ","))
        }
        var text: String { "escada=\(ladder) pausas=\(pauses) voltas=\(resumes)" }
    }

    /// Texto do motivo da falha (aurea::ExportFailure, export/ExportRules.hpp)
    /// no idioma do app — os MESMOS códigos e chaves do Exporter.kt. nil = o
    /// motor não deu motivo.
    static func exportFailureReason(_ progress: [String: Any]) -> String? {
        let code = (progress[AureaExportFailure] as? NSNumber)?.intValue ?? 0
        switch code {
        case 1: return AureaText.t("expfail_encoder")
        case 2: return AureaText.t("expfail_encoder_stalled")
        case 3: return AureaText.t("expfail_render")
        case 4: return AureaText.t("expfail_memory")
        case 5: return namedMediaFailure(progress["message"] as? String) ?? AureaText.t("expfail_media")
        case 6: return AureaText.t("expfail_file")
        case 7: return AureaText.t("msg_sem_espaco_no_aparelho_libere_espaco")
        case 8: return AureaText.t("expfail_unsupported")
        case 9: return AureaText.t("expfail_render_hung")
        // Errc::Busy: a exportação anterior não soltou o aparelho nem depois da espera.
        default: return (progress["result"] as? NSNumber)?.intValue == 32 ? AureaText.t("expfail_render_hung") : nil
        }
    }

    /// Relatório #2: o motor diz QUAL vídeo travou ("media=…;layer=…;at=…",
    /// OfflineFrameRenderer.cpp). Par do Android: Exporter.namedMedia.
    static func namedMediaFailure(_ message: String?) -> String? {
        guard let message, message.hasPrefix("media=") else { return nil }
        var parts: [String: String] = [:]
        for p in message.split(separator: ";", omittingEmptySubsequences: false) {
            let kv = p.split(separator: "=", maxSplits: 1, omittingEmptySubsequences: false)
            parts[String(kv[0])] = kv.count > 1 ? String(kv[1]) : ""
        }
        guard let media = parts["media"], !media.isEmpty else { return nil }
        return AureaText.t("expfail_media_named", media, parts["layer"] ?? "", parts["at"] ?? "")
    }

    /// 0.4.5 (bug "exportação ainda falha"): a falha que aparece DEPOIS de a
    /// escada já ter tentado modos mais compatíveis (`attempt` > 0: H.264,
    /// encoder de software, resolução menor) diz isso e leva um código curto
    /// para o suporte: E<motivo>-<código Errc>-<degrau>. O mesmo do Android
    /// (Exporter.afterLadder). Cancelado (25) e sem espaço (28) ficam como estão.
    nonisolated static func exportAfterLadder(_ message: String, attempt: UInt32, progress: [String: Any]) -> String {
        let code = (progress["result"] as? NSNumber)?.intValue ?? 0
        let failure = (progress[AureaExportFailure] as? NSNumber)?.intValue ?? 0
        let level = Int(attempt & 0xFF)
        guard level > 0, code != 0, code != 25, code != 28 else { return message }
        let trimmed = message.trimmingCharacters(in: .whitespaces)
        return trimmed + " " + AureaText.t("expfail_after_ladder", failure, code, level)
    }

    private func startExportPolling() {
        exportTimer?.invalidate()
        let timer = Timer(timeInterval: 0.35, repeats: true) { [weak self] _ in
            Task { @MainActor in
                guard let self, self.started, self.exporting, !self.exportPreparing else { return }
                @MainActor func reportFailure(_ summary: String) {
                    let stage = Self.exportDiagnosticStage(self.engine.exportDiagnostics())
                    ProblemReport.noteExport("iOS \(UIDevice.current.systemVersion): \(summary) \(stage)",
                        context: self.exportReportContext())
                }
                self.exportProgress = self.engine.exportProgress()
                // 1.0.8: a cada ~2 s, quadro e memória na etapa do relatório de fechamento.
                self.exportBreadcrumbTick += 1
                if self.exportBreadcrumbTick % 6 == 0 {
                    CrashReporter.shared.etapaExport(
                        feitos: (self.exportProgress["framesDone"] as? NSNumber)?.intValue ?? 0,
                        total: (self.exportProgress["framesTotal"] as? NSNumber)?.intValue ?? 0)
                }
                self.exportBackgroundRun.update(
                    done: (self.exportProgress["framesDone"] as? NSNumber)?.int64Value ?? 0,
                    total: (self.exportProgress["framesTotal"] as? NSNumber)?.int64Value ?? 0)
                let running = (self.exportProgress["running"] as? NSNumber)?.boolValue ?? false
                let finished = (self.exportProgress["finished"] as? NSNumber)?.boolValue ?? false
                let progressFlags = (self.exportProgress["flags"] as? NSNumber)?.uint32Value ?? 0
                // 0.3.2: continuou de um checkpoint — framesDone começa no quadro de onde continua.
                if progressFlags & Self.exportFlagResumed != 0 && self.exportResumedFromPercent < 0 {
                    let done = (self.exportProgress["framesDone"] as? NSNumber)?.intValue ?? 0
                    let total = (self.exportProgress["framesTotal"] as? NSNumber)?.intValue ?? 0
                    self.exportResumedFromPercent = total > 0 ? min(99, max(0, done * 100 / total)) : 0
                }
                if !finished {
                    // A última rede (ExportStallWatch): nada muda há minutos →
                    // cancela; nem assim conclui → a tela desiste e se libera.
                    let done = (self.exportProgress["framesDone"] as? NSNumber)?.intValue ?? 0
                    let message = self.exportProgress["message"] as? String ?? ""
                    switch self.exportWatch.observe(now: ProcessInfo.processInfo.systemUptime, framesDone: done, message: message) {
                    case .cancel:
                        self.exportStalled = true
                        self.engine.cancelExport()
                    case .giveUp:
                        self.exportTimer?.invalidate()
                        self.exportTimer = nil
                        // 0.5.3 (diagnóstico local): o degrau que travou sem concluir.
                        if !self.exportCancelled {
                            self.exportReportLog.attempt(level: self.exportSafeMode, code: 25, failure: 0, stalled: true)
                            let total = (self.exportProgress["framesTotal"] as? NSNumber)?.intValue ?? 0
                            reportFailure("vigia sem conclusao quadro=\(done)/\(total) seguranca=\(self.exportSafeMode) formato=\(self.exportedKind)")
                        }
                        if self.exportedKind == .video, !self.exportCancelled,
                           let url = self.pendingExportURL, let options = self.pendingExportOptions, options.hyperJob == nil {
                            let next = Self.nextExportAttempt(self.exportSafeMode, code: 25, failure: 0, stalled: true,
                                                              tooLong: false, options: options)
                            if next != 0 {
                                self.exportStalled = false
                                self.prepareExport(url, options: options, safeMode: next & 0xFF)
                                return
                            }
                        }
                        self.pendingExportURL = nil
                        self.pendingExportOptions = nil
                        self.exporting = false
                        self.exportStalled = true
                        self.exportMessage = AureaText.t("ios_export_failed_detail", AureaText.t("expfail_stuck"))
                        self.toast = self.exportMessage
                        return
                    case .running:
                        break
                    }
                }
                if !running && finished {
                    self.recordExportDiagnostics()
                    self.exportTimer?.invalidate()
                    self.exportTimer = nil
                    let result = (self.exportProgress["result"] as? NSNumber)?.intValue ?? 0
                    // Pausado pela ida ao segundo plano (a suspensão parou o
                    // motor): não é falha — o export continua ao voltar.
                    if result == 25, self.exportPausedForBackground { self.resumePausedExport(); return }
                    let cancelledByWatchdog = result == 25 && self.exportWatch.cancelled && !self.exportCancelled
                    self.exportStalled = cancelledByWatchdog
                    // 0.5.3 (diagnóstico local): o degrau que falhou no meio, com
                    // código e motivo, antes de a escada decidir o próximo.
                    if result != 0, !self.exportCancelled {
                        self.exportReportLog.attempt(level: self.exportSafeMode, code: Int32(result),
                            failure: (self.exportProgress[AureaExportFailure] as? NSNumber)?.uint32Value ?? 0,
                            stalled: cancelledByWatchdog)
                    }
                    // O motor guardou um checkpoint desta tentativa (o encoder
                    // caiu no meio): a MESMA tentativa continua de lá, sem descer
                    // a escada. O motor limita as repetições e exige progresso.
                    if result != 0, self.exportedKind == .video, !self.exportCancelled, !cancelledByWatchdog,
                       progressFlags & Self.exportFlagResumable != 0,
                       let url = self.pendingExportURL, let options = self.pendingExportOptions {
                        NSLog("AureaExport: export stopped with a checkpoint (code %ld); continuing attempt %u", result, self.exportSafeMode)
                        self.exportStalled = false
                        try? FileManager.default.removeItem(at: url)
                        self.prepareExport(url, options: options, safeMode: self.exportSafeMode)
                        return
                    }
                    // O encoder travou/recusou e o motor sugere o modo de
                    // segurança: refaz o vídeo do começo, com o aviso (nada de
                    // "falhou" na tela).
                    if result != 0, self.exportedKind == .video, !self.exportCancelled,
                       let url = self.pendingExportURL, let options = self.pendingExportOptions, options.hyperJob == nil {
                        let failure = (self.exportProgress[AureaExportFailure] as? NSNumber)?.uint32Value ?? 0
                        let next = Self.nextExportAttempt(self.exportSafeMode, code: Int32(result), failure: failure,
                                                          stalled: cancelledByWatchdog, tooLong: false, options: options)
                        if next != 0 {
                            self.exportStalled = false
                            try? FileManager.default.removeItem(at: url)
                            self.prepareExport(url, options: options, safeMode: next & 0xFF)
                            return
                        }
                    }
                    self.exportedURL = result == 0 && !self.exportCancelled ? self.pendingExportURL : nil
                    let hyperJob = self.pendingExportOptions?.hyperJob != nil
                    // Temporário com dono (par do Exporter.kt): falhou ou cancelou, o que
                    // o motor deixou no destino (nome novo, só deste export) sai agora,
                    // e não fica listado como "exportação guardada no app".
                    if self.exportedURL == nil, let url = self.pendingExportURL {
                        DispatchQueue.global(qos: .utility).async { try? FileManager.default.removeItem(at: url) }
                    }
                    self.pendingExportURL = nil
                    self.pendingExportOptions = nil
                    // 0.5.2: ao fim de cada export, caches acima do teto (par do Android).
                    DispatchQueue.global(qos: .utility).async { AureaStorage.trimCaches(atLaunch: false) }
                    if let url = self.exportedURL {
                        self.exportCancelled = false
                        // 0.5.3: um export de vídeo que terminou devolve o orçamento
                        // de memória ao normal (o Hyper não usa esse degrau).
                        if self.exportedKind == .video && !hyperJob { ExportMemoryStep.store(0) }
                        // AureaHyper: o arquivo vira projeto (HyperFlow.finishIfDone), não vai para Fotos.
                        if hyperJob { self.exporting = false } else { self.publishExportToPhotos(url) }
                    } else {
                        self.exporting = false
                        if !self.exportCancelled {
                            let message = self.exportProgress["message"] as? String ?? ""
                            // A causa no log (o relato do problema lê o log do app).
                            let failure = (self.exportProgress[AureaExportFailure] as? NSNumber)?.intValue ?? 0
                            let done = (self.exportProgress["framesDone"] as? NSNumber)?.intValue ?? 0
                            let total = (self.exportProgress["framesTotal"] as? NSNumber)?.intValue ?? 0
                            NSLog("%@", "AureaExport: falhou motivo=\(failure) codigo=\(result) quadro=\(done)/\(total) " +
                                  "seguranca=\(self.exportSafeMode) travou=\(self.exportStalled) motor=\(message)")
                            // 0.5.2: a mesma linha do Android (Exporter: "falhou"), que vai junto
                            // do próximo "Relatar um problema"; antes nada no iOS a gravava.
                            if result != 25 || self.exportStalled {
                                reportFailure("falhou: motivo=\(failure) codigo=\(result) " +
                                    "quadro=\(done)/\(total) seguranca=\(self.exportSafeMode) travou=\(self.exportStalled) " +
                                    "formato=\(self.exportedKind) motor=\"\(message)\"")
                            }
                            // O motivo (código estável do motor) vira texto do
                            // catálogo; a frase crua do motor (português) não
                            // vai para a tela.
                            self.exportMessage = self.exportStalled ? AureaText.t("ios_export_failed_detail", AureaText.t("expfail_stuck"))
                                : result == 28 ? AureaText.t("msg_sem_espaco_no_aparelho_libere_espaco")
                                : Self.exportAfterLadder(Self.exportFailureReason(self.exportProgress).map { AureaText.t("ios_export_failed_detail", $0) }
                                    ?? (message.isEmpty || AureaText.language.resolved != .pt ? AureaText.t("ios_export_failed") : message),
                                    attempt: self.exportSafeMode, progress: self.exportProgress)
                            self.toast = self.exportMessage
                        }
                    }
                }
            }
        }
        RunLoop.main.add(timer, forMode: .common)
        exportTimer = timer
    }

    /// MediaStore's iOS counterpart: request add-only access after a real export.
    /// The Documents copy remains available for share/open even when Photos is denied.
    private func publishExportToPhotos(_ url: URL) {
        exportPublishing = true
        // A sequência .zip não vai para Fotos: fica em Arquivos (Documents) e
        // sai pela folha de compartilhamento. 1.2.5: o WebP também (o app Fotos
        // não guarda WebP animado de forma confiável; mensagens e navegadores abrem).
        if exportedKind == .sequence || exportedKind == .webp {
            exportPublishing = false; exporting = false
            exportMessage = AureaText.t("exp2_saved_files")
            toast = AureaText.t(exportedKind == .webp ? "exp2_done_webp" : "exp2_done_sequence")
            return
        }
        let kind = exportedKind
        let readyKey = kind == .video ? "editor_video_pronto" : kind == .gif ? "exp2_done_gif" : "exp2_done_frame"
        PHPhotoLibrary.requestAuthorization(for: .addOnly) { [weak self] status in
            guard status == .authorized || status == .limited else {
                Task { @MainActor in
                    self?.exportPublishing = false; self?.exporting = false
                    self?.exportMessage = AureaText.t("ios_export_saved_allow_photos")
                    self?.toast = AureaText.t(readyKey)
                }
                return
            }
            PHPhotoLibrary.shared().performChanges({
                // PNG e GIF entram pelo arquivo (o GIF continua animado em Fotos).
                if kind == .video { PHAssetChangeRequest.creationRequestForAssetFromVideo(atFileURL: url) }
                else { PHAssetChangeRequest.creationRequestForAssetFromImage(atFileURL: url) }
            }) { saved, error in
                Task { @MainActor in
                    self?.exportSavedToPhotos = saved
                    // 0.5.2: o Fotos CONFIRMOU — das exportações deste projeto já no Fotos,
                    // só a mais nova fica no app. Recusada ou sem permissão: o arquivo fica.
                    if saved, let project = self?.projectURL?.path ?? self?.projectName {
                        DispatchQueue.global(qos: .utility).async { AureaStorage.exportSavedToPhotos(url, project: project) }
                    }
                    self?.exportPublishing = false; self?.exporting = false
                    // Confirmação visível: o vídeo está no Fotos (ou o porquê de não estar).
                    if !saved { NSLog("AureaExport: Photos save failed: %@", error?.localizedDescription ?? "-") }
                    let reduced = kind == .video ? (self?.exportReducedSide ?? 0) : 0
                    let reducedFps = kind == .video ? (self?.exportReducedFps ?? 0) : 0
                    let qualityFlags = kind == .video ? ((self?.exportProgress["flags"] as? NSNumber)?.uint32Value ?? 0) : 0
                    let qualityNotes = Self.exportQualityNotes(qualityFlags).map { "\n" + $0 }.joined()
                    self?.exportMessage = (saved ? AureaText.t("ios_export_saved_photos")
                        : AureaText.t("ios_export_photos_failed") + (error.map { " (\($0.localizedDescription))" } ?? ""))
                        + (reduced > 0 ? "\n" + AureaText.t("export_done_reduced", Int(reduced)) : "")
                        + (reducedFps > 0 ? "\n" + AureaText.t("export_done_fps", reducedFps) : "")
                        + qualityNotes
                    self?.toast = AureaText.t(readyKey)
                }
            }
        }
    }

    // =========================================================================
    // Formatação
    // =========================================================================
    func timecode(_ frame: Int64) -> String {
        let fps = max(1.0, (composition["fps"] as? NSNumber)?.doubleValue ?? 30)
        let seconds = Double(frame) / fps
        let mm = Int(seconds) / 60
        let ss = Int(seconds) % 60
        let ff = Int((seconds - Double(Int(seconds))) * fps)
        return String(format: "%02d:%02d:%02d", mm, ss, ff)
    }

    var compositionFps: Double { (composition["fps"] as? NSNumber)?.doubleValue ?? 30 }
    var compositionDuration: Int64 { (composition["duration"] as? NSNumber)?.int64Value ?? 0 }
    var compositionWidth: UInt32 { (composition["width"] as? NSNumber)?.uint32Value ?? 1920 }
    var compositionHeight: UInt32 { (composition["height"] as? NSNumber)?.uint32Value ?? 1080 }

    var previewBuffering: Bool { status.previewBufferStatus & 0x8000_0000 != 0 }
    @Published private(set) var previewBufferRanges: [Range<Int64>] = []
    @Published private(set) var localAiActivity: UInt32 = 0
    var previewTimelineCachedFrames: Int64 { previewBufferRanges.reduce(0) { $0 + $1.upperBound - $1.lowerBound } }
    private var lastPreviewAuxAt: TimeInterval = -.infinity
    private var lastPreviewAuxRevision: UInt32? = nil
    private func refreshPreviewBufferRanges(revision: UInt32) {
        let now = ProcessInfo.processInfo.systemUptime
        guard revision != lastPreviewAuxRevision || now - lastPreviewAuxAt >= 0.2 else { return }
        lastPreviewAuxAt = now
        lastPreviewAuxRevision = revision
        // Poll ranges even when the frame count stays equal: LRU replacement
        // moves the blue timeline segments without changing the count.
        let activity = engine.localAiStatus()
        if activity != localAiActivity { localAiActivity = activity }
        let pairs = engine.previewBufferRanges()
        var ranges: [Range<Int64>] = []
        ranges.reserveCapacity(pairs.count / 2)
        for index in stride(from: 0, to: pairs.count - pairs.count % 2, by: 2) {
            let start = pairs[index].int64Value, end = pairs[index + 1].int64Value
            if start >= 0 && end > start { ranges.append(start..<end) }
        }
        if ranges != previewBufferRanges { previewBufferRanges = ranges }
    }
    var previewBufferedFrames: Int { Int(status.previewBufferStatus & 0xff) }
    var previewBufferTarget: Int { Int((status.previewBufferStatus >> 8) & 0xff) }
    var previewBufferLimited: Bool { status.previewBufferStatus & 0x4000_0000 != 0 }
    /// Só enquanto o play espera o buffer; o "Prévia em memória" saiu do palco
    /// (atrapalhava) — a faixa da timeline já mostra o cache.
    var previewBufferLabel: String? {
        if previewBuffering { return AureaText.t("preview_buffer_preparing", previewBufferedFrames, previewBufferTarget) }
        return nil
    }

    // =========================================================================
    // --- casca do editor (SESSÃO B) ---
    //
    // O que o palco, as barras, o transporte e os menus precisam e a sessão
    // ainda não tinha: o MESMO recorte do `EditorStore` do Android. Nada aqui
    // guarda cópia do projeto — tudo é comando do motor (`aurea::Command`) ou
    // estado de APRESENTAÇÃO que o status do motor não carrega (o loop, o HUD,
    // o modo Edição, o obturador), exatamente como o store do Android.
    // =========================================================================

    /// Reprodução em loop: o status do motor não traz esse flag, então a sessão
    /// guarda o último pedido — é o que a casca pinta no play e marca no menu.
    @Published private(set) var looping = false
    /// HUD de desempenho na tela (DEV).
    @Published private(set) var hudVisible = false
    /// Modo Edição (timeline magnética).
    @Published private(set) var editMode = false
    /// AE "Ocultar camadas tímidas" da composição atual (a timeline filtra as tímidas).
    @Published private(set) var hideShy = false
    /// INTERFACE do projeto (0.2.5): `AureaUiMode.composition` (a principal,
    /// padrão) ou `.edit` (as mesmas camadas em faixas). Vem do
    /// motor: fica gravada no projeto e pode ser trocada a qualquer momento.
    @Published private(set) var uiMode: UInt32 = AureaUiMode.composition
    /// A próxima importação de mídia vai para uma linha própria no cabeçote.
    var pendingOverlayImport = false
    /// Marcas do projeto (só os quadros; o motor guarda cor e tipo).
    @Published private(set) var markerFrames: [Int64] = []
    struct MarkerEditingFrame: Identifiable {
        let frame: Int64
        let color: UInt32
        let label: String
        /// Rascunho: a marca só nasce no Salvar (Cancelar não deixa marca perdida).
        var isNew = false
        var id: Int64 { frame }
    }
    @Published var markerEditingFrame: MarkerEditingFrame?

    /// Caixa da seleção escondida no preview (preferência do aparelho, como
    /// StagePrefs.kt): some o contorno, o centro e as setas X/Y; a camada segue
    /// escolhida e os gestos continuam valendo. O gizmo 3D fica.
    @Published var hideSelectionBox: Bool = UserDefaults.standard.bool(forKey: "aurea.stage.hideSelectionBox") {
        didSet { UserDefaults.standard.set(hideSelectionBox, forKey: "aurea.stage.hideSelectionBox") }
    }

    /// Composition-space anchor shared by the overlay and touch hit test.
    var previewMarkerAnchor: SIMD2<Float>? {
        guard selection.count == 1, let row = selectedLayer, row.visible, !row.locked,
              status.playhead >= Int64(row.startFrame), status.playhead < Int64(row.endFrame),
              pointPick == nil, panel != .mask, panel != .vector, panel != .tracking,
              !ShapeStageGeometry.enabled(self) else { return nil }
        let gizmo = engine.gizmo(row.id, length: ShellStageGeometry.gizmoLength).map(\.floatValue)
        if gizmo.count == 8, gizmo[0].isFinite, gizmo[1].isFinite { return SIMD2(gizmo[0], gizmo[1]) }
        if hideSelectionBox || row.adjustment { return nil }   // sem centro nem setas: nada a tocar
        let position = StageGeom.floats(detail["position"])
        guard position.count >= 2 else { return nil }
        let parent = StageGeom.floats(detail["parentAffine"])
        let x = parent.count == 6 ? parent[0] * position[0] + parent[2] * position[1] + parent[4] : position[0]
        let y = parent.count == 6 ? parent[1] * position[0] + parent[3] * position[1] + parent[5] : position[1]
        return x.isFinite && y.isFinite ? SIMD2(x, y) : nil
    }

    func editMarkerAtPlayhead() { openMarkerEditor(status.playhead) }

    /// Editor da marca em `frame`; sem marca ali, abre um rascunho que só vira
    /// marca no Salvar. Segurar a âncora e desistir não deixa marca "do nada".
    func openMarkerEditor(_ frame: Int64) {
        let values = engine.markers()
        if let index = stride(from: 0, to: values.count - values.count % 3, by: 3).first(where: { values[$0].int64Value == frame }) {
            markerEditingFrame = MarkerEditingFrame(frame: frame, color: values[index + 1].uint32Value, label: engine.markerLabel(frame))
        } else {
            markerEditingFrame = MarkerEditingFrame(frame: frame, color: 0xFFF7C34F, label: "", isNew: true)
        }
    }

    /// A marca mais próxima de `frame` a até `tolerance` frames.
    func markerNear(_ frame: Int64, tolerance: Int64) -> Int64? {
        markerFrames.filter { abs($0 - frame) <= tolerance }.min { abs($0 - frame) < abs($1 - frame) }
    }

    func setLooping(_ on: Bool) {
        guard looping != on else { return }
        looping = on
        engine.run { $0.setLoop(on) }
        // 1.0.2: desligar a repetição no transporte também solta o trecho do Pre Render.
        if !on, preRenderRange.loop, started {
            engine.setPreRenderLoop(false)
            refreshPreRenderPanel()
        }
    }

    @Published private(set) var rawPlayback = false
    func toggleRawPlayback() {
        let next = !rawPlayback
        guard engine.setRawPlayback(next) else { toast = AureaText.t("ios_raw_test_needs_video"); return }
        rawPlayback = next
        hudVisible = true
    }
    func toggleHud() { hudVisible.toggle() }

    /// Marca (ou desmarca) com aviso e vibração, como no Android: marca
    /// silenciosa parecia ter aparecido "do nada".
    func toggleMarkerAt(_ frame: Int64) {
        // Música tocando: TAP → marca, TAP → marca… sem parar o som (EditorStore.markBeatLive).
        if status.playing != 0 {
            markBeatLive()
            return
        }
        // Sem pause/seek: o cabeçote já está no frame, e o seek era uma
        // descontinuidade (decoder e som re-preparados) que, com o status
        // atrasado, voltava ao cabeçote VELHO. Tocando, o motor marca no relógio.
        let target = min(max(0, frame), max(0, compositionDuration - 1))
        engine.toggleMarker(target)
        refreshModel(force: true)
        refreshMarkers()
        let on = markerFrames.contains(target)
        toast = AureaText.t(on ? "msg_marca_adicionada" : "msg_marca_removida")
        UIImpactFeedbackGenerator(style: .light).impactOccurred()
    }

    /// Marca de batida ao vivo: o motor lê o relógio do áudio no instante do
    /// toque. Não pausa, não faz seek, não alterna e não mostra toast.
    @discardableResult
    func markBeatLive() -> Bool {
        guard engine.markBeatLive() >= 0 else { return false }
        refreshMarkers()
        UIImpactFeedbackGenerator(style: .light).impactOccurred()
        return true
    }

    func editMarker(from: Int64, to: Int64, color: UInt32, label: String) -> Bool {
        let ok = engine.editMarker(from: from, to: to, color: color, label: label)
        if ok { refreshModel(force: true); refreshMarkers() }
        return ok
    }

    func deleteMarker(_ frame: Int64) {
        _ = engine.deleteMarker(frame)
        refreshModel(force: true)
        refreshMarkers()
    }

    func refreshMarkers() {
        let all = engine.markers()
        var frames: [Int64] = []
        var index = 0
        while index < all.count {
            frames.append(all[index].int64Value)
            index += 3
        }
        if frames != markerFrames { markerFrames = frames }
    }

    // =========================================================================
    // Timeline do AE (EngineAeTimeline.cpp): marcas com duração e comentário,
    // marcas de camada, área de trabalho, escalar/Easy Ease da seleção de
    // keyframes e alinhar/distribuir no motor. O mesmo contrato do Android
    // (EditorStore.kt, bloco "Timeline do AE").
    // =========================================================================
    /// Uma marca de camada, em quadros da COMPOSIÇÃO.
    struct LayerMarkerItem: Equatable {
        let layer: Int64
        let frame: Int64
        let duration: Int64
        let color: UInt32
    }
    @Published private(set) var layerMarkers: [LayerMarkerItem] = []
    /// Área de trabalho [início, fim) em quadros; vazio = a composição inteira.
    @Published private(set) var workArea: [Int64] = []
    /// Exportar só a área de trabalho (opção da sessão; o motor guarda a mesma).
    @Published private(set) var exportWorkAreaOnly = false
    struct LayerMarkerEditing: Identifiable {
        let layer: Int64
        let frame: Int64
        var isNew = false
        var id: String { "\(layer):\(frame)" }
    }
    @Published var layerMarkerEditing: LayerMarkerEditing?

    func refreshAeTimeline() {
        let values = engine.allLayerMarkers()
        var items: [LayerMarkerItem] = []
        var index = 0
        while index + 3 < values.count {
            items.append(LayerMarkerItem(layer: values[index].int64Value, frame: values[index + 1].int64Value,
                                         duration: values[index + 2].int64Value, color: values[index + 3].uint32Value))
            index += 4
        }
        if items != layerMarkers { layerMarkers = items }
        let next: [Int64] = (engine.workArea() ?? []).map(\.int64Value)
        let area: [Int64] = next.count == 2 ? next : []
        if area != workArea { workArea = area }
    }

    /// Duração (quadros) e comentário da marca da composição; nil = não há marca.
    func markerDetails(_ frame: Int64) -> (Int64, String)? {
        guard let d = engine.markerDetails(frame) else { return nil }
        return ((d["duration"] as? NSNumber)?.int64Value ?? 0, d["comment"] as? String ?? "")
    }

    /// Marca da composição com tudo (um passo de desfazer); from < 0 cria.
    func editMarkerFull(from: Int64, to: Int64, color: UInt32, label: String, duration: Int64, comment: String) -> Bool {
        let ok = engine.editMarkerEx(from: from, to: to, color: color, label: label, duration: duration, comment: comment)
        if ok { refreshModel(force: true); refreshMarkers() }
        return ok
    }

    func layerMarker(_ layer: Int64, at frame: Int64) -> LayerMarkerItem? {
        layerMarkers.first { $0.layer == layer && $0.frame == frame }
    }

    /// Editor da marca da camada; sem marca ali, um rascunho que só nasce no Salvar.
    func openLayerMarkerEditor(_ layer: Int64, frame: Int64) {
        layerMarkerEditing = LayerMarkerEditing(layer: layer, frame: max(0, frame), isNew: layerMarker(layer, at: frame) == nil)
    }

    /// Nome e comentário da marca da camada; nil = não há.
    func layerMarkerText(_ layer: Int64, frame: Int64) -> (String, String)? {
        guard let pair = engine.layerMarkerText(layer, frame: frame), pair.count == 2 else { return nil }
        return (pair[0], pair[1])
    }

    func editLayerMarker(_ layer: Int64, from: Int64, to: Int64, color: UInt32, label: String, duration: Int64, comment: String) -> Bool {
        let ok = engine.editLayerMarker(layer, from: from, to: to, color: color, label: label, duration: duration, comment: comment)
        if ok { refreshModel(force: true) }
        return ok
    }

    @discardableResult
    func moveLayerMarker(_ layer: Int64, from: Int64, to: Int64) -> Bool {
        let ok = engine.moveLayerMarker(layer, from: from, to: to)
        if ok { refreshModel(force: true) }
        return ok
    }

    func deleteLayerMarker(_ layer: Int64, frame: Int64) {
        if engine.deleteLayerMarker(layer, frame: frame) { refreshModel(force: true) }
    }

    /// Área de trabalho [start, end); start < 0 apaga. Um passo de desfazer.
    @discardableResult
    func setWorkArea(start: Int64, end: Int64) -> Bool {
        let ok = engine.setWorkArea(start: start, end: end)
        if ok { refreshModel(force: true) }
        return ok
    }

    /// O "B" do AE: a área começa no cabeçote (o fim fica, ou vai ao fim da composição).
    func setWorkAreaStartAtPlayhead() {
        let playhead = status.playhead
        let end: Int64 = workArea.count == 2 && workArea[1] > playhead ? workArea[1] : compositionDuration
        setWorkArea(start: playhead, end: end)
    }

    /// O "N" do AE: a área termina no quadro do cabeçote (inclusive).
    func setWorkAreaEndAtPlayhead() {
        let playhead = status.playhead
        let start: Int64 = workArea.count == 2 && workArea[0] <= playhead ? workArea[0] : 0
        setWorkArea(start: start, end: playhead + 1)
    }

    func clearWorkArea() { setWorkArea(start: -1, end: -1) }

    /// "Aparar composição à área de trabalho" (um passo de desfazer).
    func trimToWorkArea() {
        if status.playing != 0 { playPause() }
        if engine.trimToWorkArea() {
            refreshModel(force: true)
            refreshMarkers()
            toast = AureaText.t("aet_trimmed_to_work_area")
        }
    }

    func changeExportWorkAreaOnly(_ on: Bool) {
        exportWorkAreaOnly = on
        engine.setExportWorkAreaOnly(on)
    }

    /// Escala no tempo a seleção de keyframes em volta do PRIMEIRO escolhido (o
    /// Alt+arrastar do AE). Várias camadas = um passo; recusa em uma = tudo volta.
    func scaleTimelineKeys(_ factor: Double) {
        guard let sel = timelineKeySelection, !sel.isEmpty, factor > 0, factor != 1 else { return }
        var rows: [Int64: LayerItem] = [:]
        var anchorComp = Int64.max
        for id in sel.layerIds {
            guard let row = layers.first(where: { $0.id == id }), let first = sel.on(id).map(\.time).min() else { return }
            rows[id] = row
            anchorComp = min(anchorComp, Int64(first) + Int64(row.startFrame) - Int64(row.offsetFrames))
        }
        func anchor(_ id: Int64) -> Int64 {
            guard let row = rows[id] else { return 0 }
            return anchorComp - Int64(row.startFrame) + Int64(row.offsetFrames)
        }
        if status.playing != 0 { playPause() }
        engine.run { $0.beginUndoGroup() }
        var ok = true
        var any = false
        for id in sel.layerIds {
            if engine.scaleKeyframeSelection(id, references: sel.references(on: id), anchor: anchor(id), factor: factor) > 0 { any = true }
            else { ok = false; break }
        }
        engine.run { $0.endUndoGroup() }
        if !ok {
            if any { undo() }
            toast = AureaText.t("aet_keys_scale_refused")
            return
        }
        func mapped(_ id: Int64, _ refs: Set<TimelineKeyRef>) -> Set<TimelineKeyRef> {
            let a = anchor(id)
            return Set(refs.map { ref in
                let t = Double(Int64(ref.time) - a) * factor
                return TimelineKeyRef(property: ref.property, effect: ref.effect, param: ref.param,
                                      time: Int32(clamping: a + Int64((t + 0.5).rounded(.down))))
            })
        }
        var next = sel
        next.keys = mapped(sel.layer, sel.keys)
        for (id, refs) in sel.others { next.others[id] = mapped(id, refs) }
        timelineKeySelection = next
        curveSelectedTime = nil
        refreshModel(force: true)
    }

    /// Easy Ease (0), Easy Ease In (1) ou Out (2) nos keyframes escolhidos; um passo de desfazer.
    func easeTimelineKeys(_ mode: UInt32) {
        guard let sel = timelineKeySelection, !sel.isEmpty else { return }
        let many: Bool = sel.crossLayer
        if many { engine.run { $0.beginUndoGroup() } }
        var changed: UInt32 = 0
        for id in sel.layerIds { changed += engine.easeKeyframeSelection(id, references: sel.references(on: id), mode: mode) }
        if many { engine.run { $0.endUndoGroup() } }
        if changed == 0 { toast = AureaText.t("aet_ease_nothing"); return }
        refreshModel(force: true)
    }

    /// Alinhar (0 esquerda, 1 centro H, 2 direita, 3 topo, 4 centro V, 5 base) ou
    /// distribuir (6 horizontal, 7 vertical): a conta é do motor (B6), um passo de desfazer.
    func alignLayers(_ ids: [Int64], mode: UInt32) {
        let free: [NSNumber] = layers.filter { ids.contains($0.id) && !$0.locked }.map { NSNumber(value: $0.id) }
        guard !free.isEmpty else { return }
        if status.playing != 0 { playPause() }
        if engine.alignLayers(free, mode: mode) > 0 { refreshModel(force: true) }
    }

    func seekToNextMarker() {
        let frames = markerFrames
        guard !frames.isEmpty else { return }
        let next = frames.first { $0 > status.playhead } ?? frames[0]
        seek(toFrame: next)
    }

    // Omega timeline (área 03) -----------------------------------------------------
    /// Marcador anterior ao cabeçote (sem dar a volta); false = não há. Régua e VoiceOver.
    @discardableResult func seekToPreviousMarker() -> Bool {
        guard let target = markerFrames.last(where: { $0 < status.playhead }) else { return false }
        seek(toFrame: target)
        return true
    }
    /// Marcador seguinte ao cabeçote (sem dar a volta); false = não há.
    @discardableResult func seekToFollowingMarker() -> Bool {
        guard let target = markerFrames.first(where: { $0 > status.playhead }) else { return false }
        seek(toFrame: target)
        return true
    }
    /// Camadas com as trilhas de keyframes abertas na timeline. Na Omega a pílula
    /// seleciona a camada; as trilhas abrem pelo ⋮ da camada (decisão D-1).
    @Published var timelineExpandedLayers: Set<Int64> = []
    func toggleTimelineTracks(_ layer: Int64) {
        if timelineExpandedLayers.contains(layer) { timelineExpandedLayers.remove(layer) } else { timelineExpandedLayers.insert(layer) }
    }
    /// Barra de informação do gesto da timeline (mover, aparar, keyframe): pares
    /// rótulo–valor na ordem; nil = sem barra (par do `timelineInfo` do Android).
    @Published var timelineInfo: [TimelineInfoItem]? = nil
    /// Alça de velocidade do foco (P1-8): estica a camada mantendo o trecho da fonte.
    @discardableResult func stretchLayerSpan(_ layer: Int64, start: Int64, end: Int64) -> Bool {
        let ok = engine.stretchLayerSpan(layer, start: start, end: end)
        if ok { refreshModel(force: true) }
        return ok
    }

    // --- Obturador / desfoque de movimento da composição ---------------------
    var motionBlurControls: MotionBlurControls { MotionBlurControls(engine.motionBlurSettings()) }
    var compMotionBlur: Bool { motionBlurControls.enabled }
    var shutterAngle: Float { motionBlurControls.angle }

    private func writeMotionBlur(_ settings: MotionBlurControls) {
        let changed = engine.setMotionBlurSettings(settings.enabled, shutter: settings.angle,
            phase: settings.phase, samples: settings.samples, adaptiveLimit: settings.adaptiveLimit)
        if changed { refreshModel(force: true) }
    }

    func setCompositionMotionBlur(_ on: Bool) {
        var settings = motionBlurControls
        settings.enabled = on
        writeMotionBlur(settings)
    }

    func changeShutterAngle(_ degrees: Float) {
        guard degrees.isFinite else { return }
        var settings = motionBlurControls
        settings.angle = min(720, max(0, degrees))
        writeMotionBlur(settings)
    }

    func changeShutterPhase(_ degrees: Float) {
        guard degrees.isFinite else { return }
        var settings = motionBlurControls
        settings.phase = min(360, max(-360, degrees))
        writeMotionBlur(settings)
    }

    func centerMotionBlurExposure() {
        var settings = motionBlurControls
        settings.phase = -settings.angle / 2
        writeMotionBlur(settings)
    }

    func changeMotionBlurSamples(_ value: Float) {
        guard value.isFinite else { return }
        var settings = motionBlurControls
        settings.samples = UInt32(min(Float(min(64, settings.adaptiveLimit)), max(2, value.rounded())))
        writeMotionBlur(settings)
    }

    func changeMotionBlurAdaptiveLimit(_ value: Float) {
        guard value.isFinite else { return }
        var settings = motionBlurControls
        settings.adaptiveLimit = UInt32(min(256, max(Float(settings.samples), value.rounded())))
        writeMotionBlur(settings)
    }

    /// Motion blur 3D: rápido (vetores) ou alta qualidade (amostras); o motor decide grupo a grupo.
    func setMotionBlurVector(_ on: Bool) {
        guard motionBlurControls.vectorBlur != on, engine.setMotionBlurVector(on) else { return }
        refreshModel(force: true)
    }

    // --- Interface do projeto (0.2.5) ---------------------------------------
    /// Troca a interface do projeto (fica gravada nele).
    func setUiMode(_ mode: UInt32, announce: Bool = true) {
        guard mode != uiMode, engine.setProjectUiMode(mode) else { return }
        if status.playing != 0 { pause() }
        clearSelection()
        refreshModel(force: true)
        if announce {
            let key: String = mode == AureaUiMode.edit ? "ui_mode_switched_edit" : mode == AureaUiMode.cut ? "ac_switched" : "ui_mode_switched_composition"
            toast = AureaText.t(key)
        }
    }

    /// Transição num corte da trilha (duração por lado; um passo de desfazer).
    @discardableResult
    func setCutTransition(_ outgoing: Int64, _ incoming: Int64, type: UInt32, secondsPerSide: Double = 0.5) -> Bool {
        if status.playing != 0 { pause() }
        let frames = cutTransitionFrames(secondsPerSide)
        var ok = false
        engine.run { ok = $0.setCutTransition(from: outgoing, to: incoming, type: type, frames: frames) }
        if ok { refreshModel(force: true) }
        return ok
    }

    func cutTransitionFrames(_ secondsPerSide: Double) -> UInt32 {
        let frames = (compositionFps * secondsPerSide).rounded()
        guard frames.isFinite else { return 1 }
        return UInt32(min(Double(UInt32.max), max(1, frames)))
    }

    func transitionLayerInfo(_ layer: Int64) -> TransitionLayerInfo? {
        guard layer != 0 else { return nil }
        let info = engine.cutTransitionLayerInfo(layer)
        guard info.count == 4 else { return nil }
        return TransitionLayerInfo(cut: EditCut(outgoing: info[0].int64Value, incoming: info[1].int64Value),
                                   preset: info[2].uint32Value, frames: info[3].uint32Value)
    }

    func setCatalogCutTransition(_ cut: EditCut, preset: UInt32, secondsPerSide: Double, name: String) -> Bool {
        if status.playing != 0 { pause() }
        let frames = cutTransitionFrames(secondsPerSide)
        var layer: Int64 = 0
        engine.run { layer = $0.setCatalogCutTransition(from: cut.outgoing, to: cut.incoming, type: preset,
                                                       frames: frames, name: name) }
        guard layer != 0 else { return false }
        refreshModel(force: true)
        select(layerId: layer)
        return true
    }

    /// "Para camada" (Edição): o corte vai para uma linha própria acima da trilha principal.
    func moveClipToOverlay(_ id: Int64) {
        if status.playing != 0 { pause() }
        var ok = false
        engine.run { ok = $0.moveClipToOverlay(id, atFrame: -1) }
        if ok { refreshModel(force: true) }
    }

    /// "Para trilha principal" (Edição): o corte entra no fim da trilha principal.
    func moveClipToMainTrack(_ id: Int64) {
        if status.playing != 0 { pause() }
        var ok = false
        engine.run { ok = $0.moveClipToMainTrack(id) }
        if ok { refreshModel(force: true) }
    }

    // --- Modo Edição ---------------------------------------------------------
    func toggleEditMode() {
        let next = !engine.timelineEditMode
        engine.run { $0.setEditMode(next) }
        refreshModel(force: true)
    }

    /// LINHA MAGNÉTICA da camada: ligada, os cortes dela andam como faixa de
    /// montagem (aparar e apagar puxam os vizinhos DA MESMA linha; quem está em
    /// outra linha não anda). Um passo de desfazer.
    /// Máscara de recorte ("Criar/Liberar máscara de recorte"): a regra mora no
    /// motor (elegibilidade e cadeias); aqui só pede e relê.
    /// 0.4.6: alças do canto do caminho de movimento (keyframe de posição no
    /// quadro LOCAL `time`, px do espaço do pai). Zero = canto reto.
    func setPositionTangents(_ id: Int64, time: Int32, inHandle: SIMD2<Float>, outHandle: SIMD2<Float>) {
        if selectedLayer?.locked == true { toast = AureaText.t("editor_camada_bloqueada"); return }
        let values = [inHandle.x, inHandle.y, 0, outHandle.x, outHandle.y, 0].map { NSNumber(value: $0) }
        mutate { _ = $0.setPositionTangents(id, time: Int64(time), values: values) }
        refreshModel(force: true)
    }

    /// 0.4.6: espelhar a camada (par do EditorStore.flipLayer): a escala do eixo troca de sinal.
    func flipLayer(_ id: Int64, vertical: Bool) {
        guard let d = engine.layerDetail(id), let scale = d["scale"] as? [NSNumber], scale.count >= 2 else { return }
        if (d["locked"] as? NSNumber)?.boolValue == true { toast = AureaText.t("editor_camada_bloqueada"); return }
        beginGesture(vertical ? "espelhar vertical" : "espelhar horizontal")
        setTransform(vertical ? 4 : 3, value: -scale[vertical ? 1 : 0].floatValue, layer: id)
        endGesture()
    }

    func setLayerClipToBelow(_ id: Int64, _ on: Bool) {
        mutate { engine in _ = engine.setLayer(id, clipToBelow: on) }
        refreshModel(force: true)
    }

    // AE compositing: a regra mora no motor (EngineAeCompositing.cpp); aqui só pede e relê.
    /// Preservar transparência (o T do AE): a camada só pinta onde a pilha abaixo tem alfa.
    func setLayerPreserveTransparency(_ id: Int64, _ on: Bool) {
        mutate { engine in _ = engine.setLayer(id, preserveTransparency: on) }
        refreshModel(force: true)
    }

    /// Tímida (o Shy do AE): com "Ocultar camadas tímidas" ligado, some da timeline.
    func setLayerShy(_ id: Int64, _ on: Bool) {
        mutate { engine in _ = engine.setLayer(id, shy: on) }
        refreshModel(force: true)
    }

    /// "Ocultar camadas tímidas" da composição atual.
    func changeHideShy(_ on: Bool) {
        mutate { engine in _ = engine.setHideShy(on) }
        refreshModel(force: true)
    }

    // AE animation: texto-fonte, auto-orientar e câmera de dois nós (EngineAeAnimation.cpp).
    /// Muda a cada edição daqui: as telas releem o auto-orientar e o POI do motor.
    @Published private(set) var aeAnimRevision = 0

    /// Quadros LOCAIS dos keys do texto-fonte da camada escolhida.
    func textSourceKeyFrames() -> [Int64] {
        guard let id = primarySelection else { return [] }
        return engine.textSourceKeys(id).map { $0.int64Value }
    }

    /// "Keyframe do texto aqui": cria o key no cabeçote com o texto que aparece; havendo um ali, apaga.
    func toggleTextSourceKey() {
        guard let id = primarySelection else { return }
        let local = Int64(localPlayhead)
        let here = engine.textSourceKeys(id).contains { $0.int64Value == local }
        var ok = false
        mutate { engine in ok = here ? engine.deleteTextSourceKey(id, frame: local) : engine.addTextSourceKey(id) >= 0 }
        if ok { aeAnimRevision += 1; refreshModel(force: true) }
    }

    /// Auto-orientar da camada escolhida: 0 desligado, 1 ao longo do caminho, 2 para a câmera.
    func layerAutoOrient() -> Int {
        guard let id = primarySelection else { return 0 }
        return max(0, Int(engine.layerAutoOrient(id)))
    }

    func setLayerAutoOrient(_ mode: Int) {
        guard let id = primarySelection else { return }
        var ok = false
        mutate { engine in ok = engine.setLayerAutoOrient(id, mode: Int32(mode)) }
        if ok { aeAnimRevision += 1; refreshModel(force: true) }
    }

    /// [dois nós (0/1), x, y, z] da câmera escolhida no cabeçote; nil = não é câmera.
    func cameraPoi() -> [Float]? {
        guard let id = primarySelection, let v = engine.cameraPoi(id), v.count == 4 else { return nil }
        return v.map { $0.floatValue }
    }

    func setCameraTwoNode(_ on: Bool) {
        guard let id = primarySelection else { return }
        var ok = false
        mutate { engine in ok = engine.setCameraTwoNode(id, on: on) }
        if ok { aeAnimRevision += 1; refreshModel(force: true) }
    }

    /// Ponto de Interesse; `undo` falso = continuação de um arrasto.
    func setCameraPoi(x: Float, y: Float, z: Float, undo: Bool = true) {
        guard let id = primarySelection else { return }
        var ok = false
        mutate { engine in ok = engine.setCameraPoi(id, x: x, y: y, z: z, undo: undo) }
        if ok { aeAnimRevision += 1; refreshModel(force: true) }
    }

    /// Keyframe do Ponto de Interesse (X/Y/Z juntos) no cabeçote; havendo ali, apaga.
    func toggleCameraPoiKey() {
        guard let id = primarySelection, let poi = cameraPoi() else { return }
        let local = localPlayhead
        let props: [UInt32] = [51, 52, 53]   // TrackProperty::CameraPoiX/Y/Z
        let here = (keysForLayer(id) ?? []).contains { props.contains($0.property) && $0.time == local }
        mutate { engine in
            for (i, p) in props.enumerated() {
                if here { engine.deleteKeyframe(forLayer: id, property: p, time: local) }
                else { engine.insertKeyframe(forLayer: id, property: p, time: local, value: poi[i + 1]) }
            }
        }
        aeAnimRevision += 1
        refreshModel(force: true)
    }

    func setLayerMagneticTrack(_ id: Int64, _ on: Bool) {
        mutate { engine in _ = engine.setLayer(id, magneticTrack: on) }
        refreshModel(force: true)
        toast = AureaText.t(on ? "msg_linha_magnetica_ligada" : "msg_linha_magnetica_desligada")
    }

    /// Arrasta o trecho para outro ponto da mesma linha, com os vizinhos
    /// abrindo espaço e a fita voltando a ficar encostada — reordenar os cortes.
    @discardableResult
    func reorderClip(_ id: Int64, toFrame frame: Int64) -> Bool {
        var ok = false
        mutate { engine in ok = engine.reorderClip(id, toFrame: frame) }
        if ok { refreshModel(force: true) }
        return ok
    }

    /// Arrasto vertical de UM trecho na timeline (como na referência: só ele
    /// anda, nunca a linha inteira). mode 0 = fileira própria logo acima da
    /// fileira de `anchor` (0 = no fundo); 1 = entrar na linha de `anchor` se
    /// couber. Um passo de desfazer; false = o motor recusou (nada mudou).
    @discardableResult
    func moveLayerToRow(_ id: Int64, anchor: Int64, mode: Int) -> Bool {
        var ok = false
        mutate { engine in ok = engine.moveLayer(id, toRowOf: anchor, mode: Int32(mode)) }
        if ok { refreshModel(force: true) }
        return ok
    }

    func deleteSelectedLayers(ripple: Bool? = nil) {
        let targets = editingLayers.filter { editingSelection.contains($0.id) && !$0.locked }
        guard !targets.isEmpty else { toast = AureaText.t("editor_camada_bloqueada_desbloqueie_editar"); return }
        if status.playing != 0 { playPause() }
        let ids = targets.map { NSNumber(value: $0.id) }
        // Só linhas magnéticas participam do ripple automático, e apenas
        // enquanto o ímã geral está ligado.
        let closesGap = ripple ?? (engine.timelineEditMode && targets.contains { $0.magnetic })
        if closesGap { engine.rippleDeleteLayers(ids) }
        else { engine.deleteLayers(ids) }
        clearSelection()
        refreshModel(force: true)
    }

    func duplicateSelectedLayers(_ requested: [Int64]? = nil) {
        let ids = requested ?? editingLayers.filter { editingSelection.contains($0.id) }.map(\.id)
        guard !ids.isEmpty else { return }
        let group = groupInnerSelection?.group
        let before = Set(group.flatMap { groupInnerRows[$0] }?.map { $0.layer.id } ?? [])
        engine.duplicateLayers(ids.map { NSNumber(value: $0) })
        commitPendingCommands()
        refreshModel(force: true)
        if let group, let created = groupInnerRows[group]?.first(where: { !before.contains($0.layer.id) }) {
            selectGroupInner(group: group, layer: created.layer.id)
        }
    }

    // --- Camadas: leitura e tempo -------------------------------------------
    /// O detalhe de QUALQUER camada no cabeçote (transform avaliado, tamanho da
    /// mídia) — o `queryDetail` do store, usado pelo palco e pelos menus.
    func queryDetail(_ layerId: Int64) -> [String: Any]? { engine.layerDetail(layerId) }

    /// Camada vetorial: forma cujo tipo é o caminho editável (VECTOR_SHAPE_TYPE).
    var isVectorLayer: Bool {
        guard let kind = detail["kind"] as? NSNumber,
              let shape = detail["shapeTypePoints"] as? NSNumber else { return false }
        return kind.uint32Value == 5 && (shape.uint32Value & 0xFFFF) == 11
    }

    /// The shared engine merges markers with visible keys of the active layer.
    func stepTransport(_ direction: Int) {
        guard let target = engine.timelineNavigation(primarySelection ?? 0, compositionFrame: status.playhead,
                                                      direction: Int32(clamping: direction)) else { return }
        let frame = target.int64Value
        guard engine.seekTimelineEvent(frame) else { return }
        pendingPlayhead = frame
        pendingPlayheadUntil = ProcessInfo.processInfo.systemUptime + 2
        status.playhead = frame
        playheadClock.frame = frame
        if primarySelection != nil { refreshSelectedLayer() }
    }

    func stepToKeyframe(_ direction: Int) -> Bool {
        guard let id = primarySelection, let d = engine.layerDetail(id),
              let start = (d["startFrame"] as? NSNumber)?.int64Value,
              let offset = (d["offsetFrames"] as? NSNumber)?.int64Value else { return false }
        let times = Set((keysForLayer(id) ?? []).filter { $0.timelineVisible }.map { Int64($0.time) + start - offset }).sorted()
        let now = status.playhead
        let target = direction > 0 ? times.first { $0 > now } : times.last { $0 < now }
        guard let target else { return false }
        seek(toFrame: target)
        return true
    }

    /// Reordena na vertical: `displayIndex` é a posição na timeline (0 = topo).
    func reorderLayer(_ layerId: Int64, displayIndex: Int) {
        let count = layers.count
        guard count > 0, let index = layers.firstIndex(where: { $0.id == layerId }) else { return }
        let clamped = min(max(displayIndex, 0), count - 1)
        guard clamped != index else { return }
        engine.run { $0.setLayerOrder(layerId, newIndex: UInt32(count - 1 - clamped)) }
        refreshModel(force: true)
    }

    /// "Escalonar" as escolhidas (o mesmo do Android): cascata de `step`
    /// quadros na ordem da timeline — a de cima fica; passo negativo = de
    /// baixo para cima. `keysOnly` anda só a animação. Um passo de desfazer.
    func staggerSelection(step: Int, keysOnly: Bool) {
        let ordered: [Int64] = layers.filter { selection.contains($0.id) && !$0.locked }.map { $0.id }
        guard ordered.count >= 2 else { toast = AureaText.t("sh_pick_two_unlocked_layers"); return }
        guard step != 0 else { return }
        let chain: [Int64] = step > 0 ? ordered : Array(ordered.reversed())
        let numbers: [NSNumber] = chain.map { NSNumber(value: $0) }
        if status.playing != 0 { playPause() }
        let moved: Int32 = engine.staggerLayers(numbers, stepFrames: Int32(abs(step)), keysOnly: keysOnly)
        if moved < 0 {
            toast = AureaText.t("msg_escalonar_recusado")
            return
        }
        refreshModel(force: true)
        let key: String = keysOnly ? "msg_keyframes_escalonados" : "msg_camadas_escalonadas"
        toast = AureaText.t(key, String(Int(moved) + 1), String(abs(step)))
    }

    /// Shared C++ timing rules, identical to Android's multi-selection actions.
    func arrangeLayerTimes(_ mode: UInt32) {
        let ids = layers.filter { selection.contains($0.id) && !$0.locked }.map { NSNumber(value: $0.id) }
        if status.playing != 0 { playPause() }
        let moved = engine.arrangeLayerTimes(ids, mode: mode, playhead: status.playhead)
        if moved < 0 { toast = AureaText.t("timeline_arrange_failed") }
        else { refreshModel(force: true) }
    }

    /// Move camadas no tempo (o conteúdo anda junto). Um passo de desfazer.
    func moveLayers(_ ids: [Int64], deltaFrames: Int) {
        guard deltaFrames != 0 else { return }
        let rows = layers.filter { ids.contains($0.id) }
        guard let minStart = rows.map({ Int($0.startFrame) }).min() else { return }
        let delta = max(deltaFrames, -minStart)
        guard delta != 0 else { return }
        mutate { engine in
            for row in rows {
                engine.setLayer(row.id, startFrame: Int32(Int(row.startFrame) + delta),
                                endFrame: Int32(Int(row.endFrame) + delta),
                                offsetFrames: row.offsetFrames, setOffset: false)
            }
        }
        refreshModel(force: true)
    }

    /// Divide as camadas escolhidas no cabeçote (as que o cobrem).
    func splitAtPlayhead(_ ids: [Int64]) {
        let frame = Int32(clamping: status.playhead)
        // 0.3.6 (keys, item 4): tocando (ou recém-pausado), `status.playhead` vem
        // quadros atrás: o corte caía à esquerda de onde o cabeçote parava e, logo
        // depois do começo do clipe, nem acontecia. Aí o lote pausa e divide no
        // quadro em que a prévia parou (lido pelo motor); a folga deixa o motor
        // decidir quem o cabeçote cobre. Parado, o quadro explícito de sempre.
        let live = playheadIsStale
        let slack: Int64 = live ? Self.liveSplitSlack : 0
        let targets = editingLayers.filter {
            ids.contains($0.id) && Int64(frame) + slack > Int64($0.startFrame) && Int64(frame) < Int64($0.endFrame) + slack
        }
        guard !targets.isEmpty, started else { return }
        if let group = groupInnerSelection?.group {
            inlineCreatedAfter = (group, Set((groupInnerRows[group] ?? []).map { $0.layer.id }))
            pendingSplit = nil
        } else { pendingSplit = (Set(layers.map(\.id)), targets, frame) }
        mutate { engine in
            if live { engine.pause() }
            // Do fundo para a frente: com a metade direita indo ao topo (UI v2), a ordem entre elas se mantém.
            for row in targets.reversed() {
                if live { engine.splitLayer(atPlayhead: row.id) } else { engine.splitLayer(row.id, atFrame: frame) }
            }
        }
        if live, status.playing != 0 { playheadStaleAfterPause = true; status.playing = 0; followPlayback(false) }
        // Sem `refreshModel(force:)` aqui: o corte só vale no próximo quadro do
        // motor, e a releitura imediata lia o modelo VELHO (camadas, keyframes e
        // composição inteiros pela ponte, logo quando o corte invalida o cache
        // do preview). Uma leitura de status ~2 quadros depois pega a revisão
        // nova antes do timer de 0,2 s; se ainda não chegou, o timer pega.
        Task { @MainActor [weak self] in
            try? await Task.sleep(nanoseconds: 34_000_000)
            self?.refreshStatus()
        }
    }

    /// Pedaço novo de um corte → dono das miniaturas do original (mesma mídia, mesma origem).
    private func resolvePendingSplit() {
        guard let p = pendingSplit else { return }
        let created = layers.filter { !p.before.contains($0.id) }
        guard !created.isEmpty else { return }
        pendingSplit = nil
        for piece in created where piece.startFrame == p.at {
            guard let from = p.targets.first(where: { o in
                o.kind == piece.kind && o.trackId == piece.trackId && o.endFrame == piece.endFrame &&
                    o.startFrame &- o.offsetFrames == piece.startFrame &- piece.offsetFrames
            }) else { continue }
            if thumbOwners.count >= 4096 { thumbOwners.removeAll() }
            thumbOwners[piece.id] = thumbOwner(from.id)
        }
    }

    /// O tempo da camada mudou (velocidade, rampa, ao contrário): volta a pedir as miniaturas dela.
    func unaliasThumbs(_ layer: Int64) { thumbOwners.removeValue(forKey: layer) }

    /// Trim do INÍCIO para `frame`: o conteúdo fica parado e só a borda anda.
    @discardableResult func trimStart(_ layerId: Int64, at frame: Int64) -> Bool {
        let changed = engine.editClipTime(layerId, operation: 0, amount: frame, previous: 0, next: 0)
        refreshModel(force: true)
        return changed
    }

    @discardableResult func extendToPlayhead(_ layerId: Int64, start: Bool) -> Bool {
        let changed = engine.editClipTime(layerId, operation: start ? 8 : 9, amount: status.playhead, previous: 0, next: 0)
        refreshModel(force: true)
        return changed
    }

    /// Puxa a camada INTEIRA para o cabeçote: o clipe anda, a duração não muda e
    /// o conteúdo anda junto (o deslocamento interno fica). É o "trazer para o
    /// cabeçote" da fileira rápida — aparar come a borda, dividir corta em dois,
    /// isto só move (e é justamente para quem está FORA do cabeçote).
    func moveToPlayhead(_ layerId: Int64) {
        _ = engine.editClipTime(layerId, operation: 6, amount: status.playhead, previous: 0, next: 0)
        refreshModel(force: true)
    }

    /// Trim do FIM para `frame`. O vídeo não passa do fim da mídia.
    @discardableResult func trimEnd(_ layerId: Int64, at frame: Int64) -> Bool {
        let changed = engine.editClipTime(layerId, operation: 1, amount: frame, previous: 0, next: 0)
        refreshModel(force: true)
        return changed
    }

    /// Aparar início/fim no cabeçote (trio do painel da camada). Tocando ou
    /// recém-pausado, o motor usa o quadro em que a prévia parou
    /// (`kEditAtPlayhead`), não o `status.playhead`, que vem quadros atrás.
    @discardableResult func trimToPlayhead(_ layerId: Int64, start: Bool) -> Bool {
        let amount = playheadIsStale ? AureaEngine.editAtPlayhead : status.playhead
        return start ? trimStartToPlayhead(layerId, at: amount) : trimEnd(layerId, at: amount)
    }

    /// Aparar o início NO CABEÇOTE (trio, lote e busca): op 10 — a borda vai até
    /// `frame` mesmo com o ímã (o op 0 da alça faz ripple ali: a borda ficava e só
    /// o keyframe antes dela sumia). Par do `trimToPlayhead` do EditorStore.kt.
    @discardableResult func trimStartToPlayhead(_ layerId: Int64, at frame: Int64) -> Bool {
        let changed = engine.editClipTime(layerId, operation: 10, amount: frame, previous: 0, next: 0)
        refreshModel(force: true)
        return changed
    }

    // Omega painel: (área 04) painel da camada — as regras moram no motor
    // (EngineOmegaLayer.cpp); aqui só chama e relê (par do EditorStore.kt).
    /// Bits do painel da camada com o cabeçote atual (`LayerPanelBits`).
    func layerPanelBits(_ layerId: Int64) -> UInt32 { engine.queryLayerPanel(layerId, frame: status.playhead) }

    /// Move a camada inteira para começar (ou, com `alignEnd`, terminar) no cabeçote.
    @discardableResult func moveLayerToPlayhead(_ layerId: Int64, alignEnd: Bool) -> Bool {
        let changed = engine.moveLayerToPlayhead(layerId, frame: status.playhead, alignEnd: alignEnd)
        refreshModel(force: true)
        return changed
    }

    /// Retempo: 0 esticar início, 1 encurtar início, 2 encurtar fim, 3 esticar fim (muda a velocidade).
    @discardableResult func retimeLayerToPlayhead(_ layerId: Int64, edge: UInt32) -> Bool {
        let changed = engine.retimeLayerToPlayhead(layerId, edge: edge, frame: status.playhead)
        if changed { unaliasThumbs(layerId) }
        refreshModel(force: true)
        return changed
    }

    /// Velocidade constante nas camadas sem fonte: a animação da camada é reescalada no motor.
    @discardableResult func setLayerSpeedBaked(_ speed: Float) -> Bool {
        guard let id = primarySelection else { return false }
        let changed = engine.setLayerSpeedBaked(id, speed: speed.clamped(to: 0.05...16))
        refreshModel(force: true)
        return changed
    }

    /// ◆ segurado (P1-9): apaga TODAS as chaves da trilha, num passo de desfazer.
    func deleteAllKeyframes(_ layerId: Int64, property: UInt32) {
        let keys = (keysForLayer(layerId) ?? []).filter { $0.property == property && $0.effectIndex == .max }
        guard !keys.isEmpty else { return }
        beginGesture("apagar keyframes")
        mutate { core in for key in keys { core.deleteKeyframe(forLayer: layerId, property: property, time: key.time) } }
        endGesture()
    }

    /// A velocidade embutida do grupo está aberta: a timeline mostra as alças de velocidade.
    @Published var layerSpeedPopout = false
    /// Alças de velocidade na timeline (painel Velocidade ou a velocidade embutida do grupo).
    var speedHandlesActive: Bool { panel == .speed || layerSpeedPopout }
    /// Camadas cuja mídia ausente já foi avisada nesta sessão (o aviso sai uma vez).
    var layerPanelWarnedMissing = Set<Int64>()
    /// A última camada que entrou com animação (voltar de um painel não anima de novo).
    var layerPanelLastShown: Int64 = 0
    /// P0-6: o ⋮ que o painel aberto publica na barra da seção (`PanelBar.moreEntries`;
    /// par do `PanelBarActions.more` do Android). Nil = sem ⋮. O painel publica no
    /// `onAppear` e limpa no `onDisappear`; a barra da seção (ToolbarView) lê daqui.
    @Published var panelBarMore: (() -> [MenuEntry])? = nil
    /// O nome que o painel aberto põe na barra da seção (o efeito ou o objeto 3D). Nil = o título da seção.
    @Published var panelBarTitle: String? = nil

    func editClipTime(_ operation: UInt32, amount: Int64, previous: Int64 = 0, next: Int64 = 0) {
        guard let id = primarySelection else { return }
        if status.playing != 0 { playPause() }
        if !engine.editClipTime(id, operation: operation, amount: amount, previous: previous, next: next) {
            toast = AureaText.t("ios_clip_edit_failed")
        }
        refreshModel(force: true)
    }

    // --- Parentesco ----------------------------------------------------------
    /// Liga (ou solta, `parent` = 0) o pai. O motor compensa: a camada fica
    /// onde está na tela e passa a seguir o pai dali em diante.
    func setParent(_ layerId: Int64, parent: Int64) {
        setParentMany([layerId], parent: parent)
    }

    // --- Prender a um osso (0.5.2) — par do EditorStore.kt ----------------------
    func modelAttachBones(_ modelId: Int64) -> [Int32] { engine.modelAttachBones(modelId).map { $0.int32Value } }
    func boneName(_ modelId: Int64, _ node: Int32) -> String { engine.modelNodeName(modelId, node: node) }
    func layerParentBone(_ layerId: Int64) -> Int32 { engine.layerParentBone(layerId) }
    /// Prende `layerId` ao osso `node` do modelo (−1 = solta); `label` vai no aviso.
    func setLayerParentBone(_ layerId: Int64, model modelId: Int64, node: Int32, label: String = "") {
        if status.playing != 0 { pause() }
        let ok = engine.setLayerParentBone(layerId, model: modelId, node: node)
        refreshModel(force: true)
        if !ok { toast = AureaText.t("bone_attach_failed") }
        else if node >= 0 { toast = AureaText.t("bone_attach_done", label) }
        else { toast = AureaText.t("bone_attach_released") }
    }

    /// Vários filhos para o mesmo pai (0 = soltar), num passo de desfazer.
    func setParentMany(_ ids: [Int64], parent: Int64) {
        let children = ids.filter { $0 != parent }
        guard started, !children.isEmpty else { return }
        // Bug #9c: o motor liga todas de uma vez (Engine::set_parent_many) — um passo
        // de desfazer, compensação de cada filho e as bloqueadas de fora (par do Android).
        let changed = Int(engine.parentLayers(children.map { NSNumber(value: $0) }, to: parent))
        refreshModel(force: true)
        if changed < 0 {
            if editingLayers.contains(where: { children.contains($0.id) && $0.locked }) {
                toast = AureaText.t("editor_camada_bloqueada_desbloqueie_editar")
            } else { toast = AureaText.t("editor_parent_link_failed") }
            return
        }
        if parent != 0 { toast = AureaText.t("msg_camada_s_seguindo_o_pai_escolhido", String(changed)) }
    }

    /// "Vincular a novo nulo" (o mesmo do Android): o motor cria um nulo no
    /// centro das camadas (3D se alguma é 3D) e faz dele o pai de todas — nada
    /// sai do lugar na tela. Um passo de desfazer; o nulo novo fica selecionado.
    func parentSelectionToNewNull() {
        parentSelectionToNewNull(Array(editingSelection))
    }

    func parentSelectionToNewNull(_ ids: [Int64]) {
        guard !ids.isEmpty else { return }
        let group = groupInnerSelection?.group
        let numbers: [NSNumber] = ids.map { NSNumber(value: $0) }
        let created: Int64 = engine.parent(toNewNull: numbers)
        if created < 0 {
            toast = AureaText.t("msg_nao_foi_possivel_criar_o_nulo", String(-created))
            return
        }
        refreshModel(force: true)
        if let group { selectGroupInner(group: group, layer: created) }
        else { select(layerId: created) }
        let rows = editingLayers
        let linked = rows.filter { row in
            let index = Int(row.parentIndex)
            return ids.contains(row.id) && rows.indices.contains(index) && rows[index].id == created
        }.count
        toast = AureaText.t("msg_camadas_seguindo_novo_nulo", String(linked))
    }

    /// Pais possíveis para TODAS as escolhidas: nenhuma delas nem descendente.
    func parentCandidatesForAll(_ ids: [Int64]) -> [LayerItem] {
        guard !ids.isEmpty else { return [] }
        let rows = editingLayers
        let children = Set(ids)
        guard rows.filter({ children.contains($0.id) }).count == children.count else { return [] }
        return rows.indices.compactMap { index in
            var cursor = index
            var steps = 0
            while rows.indices.contains(cursor), steps <= rows.count {
                if children.contains(rows[cursor].id) { return nil }
                cursor = Int(rows[cursor].parentIndex)
                steps += 1
            }
            return steps <= rows.count ? rows[index] : nil
        }
    }

    // --- Grupo ---------------------------------------------------------------
    // =========================================================================
    // 0.5.3 — "Please let us expand group, seeing all contents of it without
    // ungrouping!!": o grupo abre NA timeline. As camadas de dentro aparecem
    // recuadas embaixo dele (miniatura e onda como as outras) e dá para
    // escolher, mover e aparar no lugar. O grupo continua grupo e a composição
    // aberta não muda; a regra é do motor (EngineGroupInline.cpp), a mesma do
    // Android (EditorStore.toggleInlineGroup).
    // =========================================================================
    /// Grupos (ids da composição aberta) com o conteúdo à vista na timeline.
    @Published private(set) var timelineInlineGroups: Set<Int64> = []
    /// As linhas de dentro de cada grupo aberto, relidas a cada revisão do modelo.
    @Published private(set) var groupInnerRows: [Int64: [GroupInnerRow]] = [:] {
        didSet { timelineRowsRevision &+= 1 }
    }
    private var inlineCreatedAfter: (group: Int64, before: Set<Int64>)?
    /// A camada de dentro escolhida na timeline. nil = nenhuma.
    @Published private(set) var groupInnerSelection: GroupInnerKey? {
        didSet {
            if oldValue != groupInnerSelection {
                _ = engine.setInlineEditTarget(groupInnerSelection?.group ?? 0, layer: groupInnerSelection?.layer ?? 0)
            }
        }
    }

    func isInlineGroupOpen(_ group: Int64) -> Bool { timelineInlineGroups.contains(group) }

    /// O chevron do grupo: abre/fecha o conteúdo dele na timeline (não entra no grupo).
    func toggleInlineGroup(_ group: Int64) {
        if timelineInlineGroups.contains(group) {
            timelineInlineGroups.remove(group)
            if groupInnerSelection?.group == group { groupInnerSelection = nil }
        } else {
            timelineInlineGroups.insert(group)
        }
        refreshGroupRows()
    }

    /// Escolhe uma camada de dentro (a seleção da composição aberta sai: são ids de outra tabela).
    func selectGroupInner(group: Int64, layer: Int64) {
        clearSelection()
        guard engine.setInlineEditTarget(group, layer: layer) else { return }
        groupInnerSelection = GroupInnerKey(group: group, layer: layer)
        refreshSelectedLayer()
    }

    func clearGroupInnerSelection() { if groupInnerSelection != nil { groupInnerSelection = nil } }

    func reorderGroupInner(group: Int64, layer: Int64, target: Int64) -> Bool {
        guard layer != target, let children = groupInnerRows[group],
              let child = children.first(where: { $0.layer.id == layer }), !child.layer.locked,
              let destination = children.firstIndex(where: { $0.layer.id == target }),
              engine.setInlineEditTarget(group, layer: layer) else { return false }
        engine.run { $0.setLayerOrder(layer, newIndex: UInt32(children.count - 1 - destination)) }
        _ = engine.setInlineEditTarget(groupInnerSelection?.group ?? 0, layer: groupInnerSelection?.layer ?? 0)
        refreshModel(force: true)
        return true
    }

    private func refreshGroupRows() {
        guard !timelineInlineGroups.isEmpty else {
            if !groupInnerRows.isEmpty { groupInnerRows = [:] }
            if groupInnerSelection != nil { groupInnerSelection = nil }
            return
        }
        // Grupo apagado/desagrupado (ou desfeito): sai da lista de abertos.
        let groups = layers.filter { $0.kind == UInt32(TimelineLayerType.group.kind) && timelineInlineGroups.contains($0.id) }.map(\.id)
        if groups.count != timelineInlineGroups.count { timelineInlineGroups = Set(groups) }
        var next: [Int64: [GroupInnerRow]] = [:]
        for g in groups {
            next[g] = engine.groupLayers(g).map { row in
                GroupInnerRow(group: g, layer: LayerItem.from(row: row), editable: (row["inlineEditable"] as? Bool) ?? false)
            }
        }
        if next != groupInnerRows { groupInnerRows = next }
        if let pending = inlineCreatedAfter,
           let created = next[pending.group]?.first(where: { !pending.before.contains($0.layer.id) }) {
            inlineCreatedAfter = nil
            groupInnerSelection = GroupInnerKey(group: pending.group, layer: created.layer.id)
        }
        if let key = groupInnerSelection, next[key.group]?.contains(where: { $0.layer.id == key.layer }) != true {
            groupInnerSelection = nil
        }
    }

    /// Mover/esticar camadas de dentro (tempo de fora). false = o grupo não anda 1:1 ou passou do começo.
    @discardableResult
    func setGroupLayerRanges(group: Int64, layers ids: [Int64], starts: [Int32], ends: [Int32]) -> Bool {
        guard !ids.isEmpty, ids.count == starts.count, ids.count == ends.count else { return false }
        pause()
        let ok = engine.setGroupLayerRanges(group, layers: ids.map { NSNumber(value: $0) },
                                            starts: starts.map { NSNumber(value: Int64($0)) },
                                            ends: ends.map { NSNumber(value: Int64($0)) })
        refreshModel(force: true)
        return ok
    }

    /// Aparar o início (0) ou o fim (1) de uma camada de dentro; `frame` no tempo de fora.
    @discardableResult
    func trimGroupClip(group: Int64, layer: Int64, operation: UInt32, frame: Int32) -> Bool {
        pause()
        let ok = engine.editGroupClipTime(group, layer: layer, operation: operation, frame: Int64(frame))
        refreshModel(force: true)
        return ok
    }

    @discardableResult
    func openGroup(_ layerId: Int64) -> Bool {
        guard engine.openPrecomp(layerId) else { return false }
        selection = []
        resetGroupThumbnails()
        refreshModel(force: true)
        return true
    }

    /// Edição (1.1.5): sai dos grupos até ficar no nível `level` (0 = principal).
    func closeGroups(to level: Int) {
        let open = Int(engine.precompDepth)
        guard level < open else { return }
        if status.playing != 0 { pause() }
        clearSelection()
        for _ in max(0, level)..<open { _ = engine.closePrecomp() }
        resetGroupThumbnails()
        refreshModel(force: true)
    }

    /// 0.3.0: os ids de camada se repetem entre grupos (cada composição tem a
    /// sua tabela) e as miniaturas da timeline são guardadas pelo id: ao entrar
    /// ou sair de um grupo elas recomeçam, senão a imagem de um grupo "pulava"
    /// para a camada de outro.
    private func resetGroupThumbnails() {
        thumbOwners.removeAll()
        memoryCacheEpoch &+= 1
    }

    func selectAll() {
        timelineOnlySelection = []
        clearTimelineKeySelection()
        let ids = layers.map { NSNumber(value: $0.id) }
        guard !ids.isEmpty else { return }
        engine.run { $0.selectLayers(ids) }
        selection = Set(layers.map(\.id))
        refreshSelectedLayer()
    }

    // --- Gestos e transform do palco ----------------------------------------
    /// Um gesto contínuo (arrasto, alça, pinça) = UM passo de desfazer. Abra no
    /// começo e feche no fim; tudo que for enviado no meio desfaz junto.
    func beginGesture(_ label: String) {
        if toastAction != nil { toastAction = nil }
        transformGestureDepth += 1
        engine.run { $0.beginUndoGroup() }
    }

    func endGesture() {
        transformGestureDepth = max(0, transformGestureDepth - 1)
        engine.run { $0.endUndoGroup() }
        refreshModel(force: true)
    }

    /// Muda UMA propriedade de transform, com semântica de keyframe: animada
    /// cria/atualiza o keyframe no cabeçote, senão muda o valor fixo. Rotação
    /// Animated 3D vectors always key XYZ together at the layer-local playhead.
    private func keyTransformGroup(_ id: Int64, detail d: [String: Any], changes: [UInt32: Float]) -> Bool {
        guard autoKeyTransforms, let first = changes.keys.first, first < 12 else { return false }
        if (d["force2D"] as? NSNumber)?.boolValue == true { return false }
        let base = first / 3 * 3
        guard changes.keys.allSatisfy({ $0 >= base && $0 < base + 3 }) else { return false }
        let mask = (d["animatedMask"] as? NSNumber)?.uint32Value ?? 0
        let row = layers.first { $0.id == id }
        let position = StageGeom.floats(d["position"]), rotation = StageGeom.floats(d["rotation"])
        let threeD = row?.threeD == true || [8, 9, 10].contains(row?.kind ?? 0) ||
            (position.count >= 3 && abs(position[2]) > 0.01) ||
            (rotation.count >= 2 && (abs(rotation[0]) > 0.01 || abs(rotation[1]) > 0.01)) || mask & ((1 << 2) | (1 << 6) | (1 << 7)) != 0
        guard threeD, mask & (UInt32(7) << base) != 0 else { return false }
        let current = StageGeom.floats(d[["position", "scale", "rotation", "anchor"][Int(base / 3)]])
        guard current.count >= 3 else { return false }
        let values = (0..<3).map { changes[base + UInt32($0)] ?? current[$0] }
        // O quadro é o que a prévia mostra: o motor resolve (Command.hpp kAutoKey*).
        mutate { core in
            core.beginUndoGroup()
            for axis in 0..<3 { core.gestureKeyframe(forLayer: id, property: base + UInt32(axis), value: values[axis], wholeGroup: true) }
            core.endUndoGroup()
        }
        refreshSelectedLayer()
        return true
    }

    /// Mover o pivô (par do EditorStore.setPivot): âncora XYZ e posição XYZ de
    /// uma vez — a posição compensa a âncora e a imagem não pula.
    func setPivot(_ layer: Int64, anchor: [Float], position: [Float]) {
        guard anchor.count == 3, position.count == 3, (anchor + position).allSatisfy(\.isFinite),
              let d = engine.layerDetail(layer) else { return }
        let animated = (d["animatedMask"] as? NSNumber)?.uint32Value ?? 0
        let keyMask = (d["keyAtPlayhead"] as? NSNumber)?.uint32Value ?? 0
        mutate { core in
            for (base, values) in [(UInt32(9), anchor), (UInt32(0), position)] {
                let keyed = (0..<3).contains { animated & (UInt32(1) << (base + UInt32($0))) != 0 }
                let here = (0..<3).contains { keyMask & (UInt32(1) << (base + UInt32($0))) != 0 }
                if transformLayout(animated: keyed, keyHere: here) {
                    for axis in 0..<3 { core.layoutTransform(layer, property: base + UInt32(axis), value: values[axis]) }
                } else if keyed {
                    for axis in 0..<3 { core.gestureKeyframe(forLayer: layer, property: base + UInt32(axis), value: values[axis], wholeGroup: true) }
                } else if base == 9 {
                    core.setAnchor(forLayer: layer, x: values[0], y: values[1], z: values[2])
                } else {
                    core.setPosition(forLayer: layer, x: values[0], y: values[1], z: values[2])
                }
            }
        }
        refreshSelectedLayer()
    }

    func setTransform(_ property: UInt32, value: Float, layer: Int64) {
        guard value.isFinite, let d = engine.layerDetail(layer) else { return }
        if keyTransformGroup(layer, detail: d, changes: [property: value]) { return }
        let animated = (d["animatedMask"] as? NSNumber)?.uint32Value ?? 0
        let keyMask = (d["keyAtPlayhead"] as? NSNumber)?.uint32Value ?? 0
        if property < 15 && transformLayout(animated: property < 32 && animated & (1 << property) != 0,
                                            keyHere: property < 32 && keyMask & (1 << property) != 0) {
            mutate { $0.layoutTransform(layer, property: property, value: value) }
            refreshSelectedLayer(); return
        }
        if property < 15 {
            // Auto-Key ligado: o MOTOR decide pela trilha viva — animada ganha
            // chave no quadro da prévia, parada muda o valor (par do
            // EditorStore.setTransform do Android).
            mutate { $0.gestureKeyframe(forLayer: layer, property: property, value: value, wholeGroup: false) }
            refreshSelectedLayer(); return
        }
        let local = localFrame(for: layer)
        let position = StageGeom.floats(d["position"])
        let scale = StageGeom.floats(d["scale"])
        let rotation = StageGeom.floats(d["rotation"])
        let anchor = StageGeom.floats(d["anchor"])
        func component(_ values: [Float], _ index: Int) -> Float { values.count > index ? values[index] : 0 }
        if property < 32 && animated & (1 << property) != 0 {
            mutate { engine in engine.autoKeyframe(forLayer: layer, property: property, time: local, value: value) }
        } else {
            mutate { engine in
                switch property {
                case 0: engine.setPosition(forLayer: layer, x: value, y: component(position, 1), z: component(position, 2))
                case 1: engine.setPosition(forLayer: layer, x: component(position, 0), y: value, z: component(position, 2))
                case 2: engine.setPosition(forLayer: layer, x: component(position, 0), y: component(position, 1), z: value)
                case 3: engine.setScale(forLayer: layer, x: value, y: component(scale, 1), z: component(scale, 2))
                case 4: engine.setScale(forLayer: layer, x: component(scale, 0), y: value, z: component(scale, 2))
                case 5: engine.setScale(forLayer: layer, x: component(scale, 0), y: component(scale, 1), z: value)
                case 6: engine.setRotation(forLayer: layer, x: value, y: component(rotation, 1), z: component(rotation, 2))
                case 7: engine.setRotation(forLayer: layer, x: component(rotation, 0), y: value, z: component(rotation, 2))
                case 8: engine.setRotation(forLayer: layer, x: component(rotation, 0), y: component(rotation, 1), z: value)
                case 9: engine.setAnchor(forLayer: layer, x: value, y: component(anchor, 1), z: component(anchor, 2))
                case 10: engine.setAnchor(forLayer: layer, x: component(anchor, 0), y: value, z: component(anchor, 2))
                case 11: engine.setAnchor(forLayer: layer, x: component(anchor, 0), y: component(anchor, 1), z: value)
                case 12: engine.setOpacity(forLayer: layer, value: value)
                default: break
                }
            }
        }
        refreshSelectedLayer()
    }

    /// Duas propriedades de uma vez (o arrasto da camada no palco: X e Y).
    func setTransform2(_ pa: UInt32, _ va: Float, _ pb: UInt32, _ vb: Float, layer: Int64) {
        guard va.isFinite, vb.isFinite, let d = engine.layerDetail(layer) else { return }
        if keyTransformGroup(layer, detail: d, changes: [pa: va, pb: vb]) { return }
        let animated = (d["animatedMask"] as? NSNumber)?.uint32Value ?? 0
        let keyMask = (d["keyAtPlayhead"] as? NSNumber)?.uint32Value ?? 0
        let isAnimated = (pa < 32 && animated & (1 << pa) != 0) || (pb < 32 && animated & (1 << pb) != 0)
        let keyHere = (pa < 32 && keyMask & (1 << pa) != 0) || (pb < 32 && keyMask & (1 << pb) != 0)
        if pa < 15 && pb < 15 && transformLayout(animated: isAnimated, keyHere: keyHere) {
            mutate { $0.layoutTransform(layer, property: pa, value: va); $0.layoutTransform(layer, property: pb, value: vb) }
            refreshSelectedLayer(); return
        }
        if pa < 15 && pb < 15 {
            // Arrastar no palco/almofada com Auto-Key: o MOTOR decide por trilha
            // (chave no quadro que a prévia mostra ou valor parado). Antes o
            // detalhe lido aqui decidia: atrasado, o texto animado recebia o
            // valor parado, que a animação esconde, e não andava. Um passo de desfazer.
            mutate { core in
                core.beginUndoGroup()
                core.gestureKeyframe(forLayer: layer, property: pa, value: va, wholeGroup: false)
                core.gestureKeyframe(forLayer: layer, property: pb, value: vb, wholeGroup: false)
                core.endUndoGroup()
            }
            refreshSelectedLayer(); return
        }
        let local = localFrame(for: layer)
        let position = StageGeom.floats(d["position"])
        let scale = StageGeom.floats(d["scale"])
        func component(_ values: [Float], _ index: Int) -> Float { values.count > index ? values[index] : 0 }
        mutate { engine in
            if isAnimated {
                engine.autoKeyframe(forLayer: layer, property: pa, time: local, value: va)
                engine.autoKeyframe(forLayer: layer, property: pb, time: local, value: vb)
            } else if pa == 0 && pb == 1 {
                engine.setPosition(forLayer: layer, x: va, y: vb, z: component(position, 2))
            } else if pa == 3 && pb == 4 {
                engine.setScale(forLayer: layer, x: va, y: vb, z: component(scale, 2))
            } else if pa == 9 && pb == 10 {
                engine.setAnchor(forLayer: layer, x: va, y: vb, z: 0)
            }
        }
        refreshSelectedLayer()
    }

    /// Leva o palco ao ponto pedido (usado pela mira do rastreio).
    func maskCompPoint(_ point: CGPoint) -> (Float, Float)? {
        guard let id = primarySelection else { return nil }
        let a = engine.maskData(id).prefix(6).map(\.floatValue)
        guard a.count == 6 else { return nil }
        let det = a[0] * a[3] - a[1] * a[2]
        guard abs(det) > 0.000001 else { return nil }
        let x = Float(point.x) - a[4], y = Float(point.y) - a[5]
        return ((a[3] * x - a[2] * y) / det, (-a[1] * x + a[0] * y) / det)
    }
}

// =============================================================================
// Açúcar: chamar um método simples da ponte sem repetir o lote.
// =============================================================================
extension AureaEngine {
    /// Para as chamadas que já são um comando único (play, undo, seek…).
    func run(_ body: (AureaEngine) -> Void) {
        beginBatch()
        body(self)
        _ = flush()
    }
}

extension UIImage {
    /// RGBA8 de alfa RETO → UIImage. O `alphaInfo` certo é
    /// `premultipliedLast` DEPOIS de multiplicar — o CoreGraphics não desenha
    /// alfa reto, então a conversão é feita aqui, uma vez, na miniatura.
    static func fromRGBA(_ data: Data, width: Int, height: Int) -> UIImage? {
        guard width > 0, height > 0, data.count >= width * height * 4 else { return nil }
        var premultiplied = [UInt8](data)
        for i in 0..<(width * height) {
            let a = UInt32(premultiplied[i * 4 + 3])
            if a == 0 || a == 255 { continue }
            for c in 0..<3 {
                premultiplied[i * 4 + c] = UInt8(UInt32(premultiplied[i * 4 + c]) * a / 255)
            }
        }
        let space = CGColorSpaceCreateDeviceRGB()
        let info = CGBitmapInfo(rawValue: CGImageAlphaInfo.premultipliedLast.rawValue | CGBitmapInfo.byteOrder32Big.rawValue)
        guard let provider = CGDataProvider(data: Data(premultiplied) as CFData),
              let cg = CGImage(width: width, height: height, bitsPerComponent: 8, bitsPerPixel: 32,
                               bytesPerRow: width * 4, space: space, bitmapInfo: info,
                               provider: provider, decode: nil, shouldInterpolate: false,
                               intent: .defaultIntent) else { return nil }
        return UIImage(cgImage: cg)
    }
}

// =============================================================================
// Ações da seleção de keyframes da timeline (as mesmas do EditorStore.kt)
// =============================================================================
extension AureaModel {
    func canEditTimelineSelection(_ selection: TimelineKeySelection) -> Bool {
        selection.keys.allSatisfy { canEditTimelineKeyframe(selection.layer, property: $0.property, effectId: $0.effect) } &&
            selection.others.allSatisfy { layer, refs in
                refs.allSatisfy { canEditTimelineKeyframe(layer, property: $0.property, effectId: $0.effect) }
            }
    }

    /// `movingSummary`: arrasto do lote do resumo — a camada principal leva todas as trilhas.
    func editableTimelineKeys(_ selection: TimelineKeySelection, includingAdjustmentSummary: Bool = false,
                              movingSummary: Bool = false) -> TimelineKeySelection {
        var next = selection
        let wholeSummary = includingAdjustmentSummary && canSelectAdjustmentKeySummary(selection.layer)
            || movingSummary && canDragTimelineSummaryKeys(selection.layer)
        if !wholeSummary {
            next.keys = selection.keys.filter { canEditTimelineKeyframe(selection.layer, property: $0.property, effectId: $0.effect) }
        }
        for (layer, refs) in selection.others {
            let keys = refs.filter { canEditTimelineKeyframe(layer, property: $0.property, effectId: $0.effect) }
            next.others[layer] = keys.isEmpty ? nil : keys
        }
        return next
    }

    /// Os losangos da camada de ajuste representam todos os keyframes no
    /// instante. A seleção do resumo não abre um efeito nem suas curvas.
    func selectAdjustmentSummaryKeys(_ layer: Int64, _ keys: [KeyframeItem]) {
        guard canSelectAdjustmentKeySummary(layer) || canDragTimelineSummaryKeys(layer) else { return }
        // A camada fica escolhida com a doca dela (Excluir no topo), sem abrir Efeitos.
        if primarySelection != layer || editingSelection.count != 1 { select(layerId: layer) }
        let empty = TimelineKeySelection(layer: layer)
        if timelineKeySelectMode, let selected = timelineKeySelection, selected.layer == layer {
            timelineKeySelection = selected.toggledGroup(keys)
        } else {
            timelineKeySelection = empty.toggledGroup(keys)
        }
    }

    func clearTimelineKeySelection() {
        if timelineKeySelection != nil { timelineKeySelection = nil }
        if timelineKeySelectMode { timelineKeySelectMode = false }
    }

    /// Toque simples num losango: só ele fica escolhido.
    func tapTimelineKey(_ layer: Int64, _ key: KeyframeItem) {
        guard canEditTimelineKeyframe(layer, property: key.property, effectId: key.effectIndex) else { return }
        timelineKeySelection = TimelineKeySelection.single(layer, key)
        timelineKeySelectMode = false
    }

    /// A seleção amplia a timeline ou mantém aberta a ficha de efeito em uso.
    func changeTimelineKeySelectMode(_ on: Bool) {
        if !on { timelineKeySelectMode = false; return }
        timelineLayerSelectMode = false
        let base: TimelineKeySelection
        if let current = timelineKeySelection { base = current }
        else if let id = primarySelection { base = TimelineKeySelection(layer: id) }
        else { return }
        let keepEffectOpen = timelineEffectEditor?.layer == base.layer && primarySelection == base.layer
        select(layerId: base.layer, additive: false, openOptions: keepEffectOpen)
        if !keepEffectOpen { panel = .none }
        timelineKeySelection = base
        timelineKeySelectMode = true
    }

    /// Liga/desliga "Selecionar várias camadas". Ligar fecha o painel e a
    /// escolha de keyframes; desligar ("Concluir") mantém a seleção.
    func changeTimelineLayerSelectMode(_ on: Bool) {
        if on {
            clearTimelineKeySelection()
            panel = .none
        }
        timelineLayerSelectMode = on
    }

    /// Toque num clipe no modo de escolha: soma/tira (com a doca/lote da seleção).
    func toggleTimelineLayerPick(_ layer: Int64) {
        select(layerId: layer, additive: true)
    }

    /// Modo de escolha: alterna o grupo do losango (1 keyframe numa trilha; o
    /// instante inteiro no resumo). No modo "Selecionar", losangos de OUTRA
    /// camada somam à seleção (várias camadas, como no app antigo) sem trocar a
    /// escolhida; fora dele, outra camada começa outra seleção.
    func toggleTimelineKeys(_ layer: Int64, _ keys: [KeyframeItem]) {
        let group = keys.filter { canEditTimelineKeyframe(layer, property: $0.property, effectId: $0.effectIndex) }
        if group.isEmpty { return }
        let mode = timelineKeySelectMode
        if mode, let current = timelineKeySelection, current.layer != layer {
            timelineKeySelection = current.toggledGroup(on: layer, group)
            return
        }
        if primarySelection != layer || editingSelection.count != 1 {
            select(layerId: layer, additive: false, openOptions: false)
        }
        timelineKeySelectMode = mode
        var base = TimelineKeySelection(layer: layer)
        if let current = timelineKeySelection, current.layer == layer { base = current }
        timelineKeySelection = base.toggledGroup(group)
    }

    func selectAllTimelineKeys() {
        guard let layer = timelineKeySelection?.layer ?? primarySelection else { return }
        let keys: [KeyframeItem] = keysForLayer(layer) ?? []
        // As outras camadas já escolhidas continuam na seleção.
        var next = TimelineKeySelection.all(layer, keys, focus: timelineFocus)
        if let current = timelineKeySelection, current.layer == layer { next.others = current.others }
        timelineKeySelection = editableTimelineKeys(next, includingAdjustmentSummary: timelineFocus == nil)
    }

    /// Move a seleção inteira (atômico no motor: recusa colisão com keyframe
    /// não escolhido). Só atualiza as referências se o motor aceitou.
    @discardableResult
    func shiftTimelineKeys(_ delta: Int32, movingAdjustmentSummary: Bool = false) -> Bool {
        guard let selection = timelineKeySelection, delta != 0 else { return false }
        if movingAdjustmentSummary && (!(canSelectAdjustmentKeySummary(selection.layer) || canDragTimelineSummaryKeys(selection.layer))
            || selection.keys.isEmpty) { return false }
        let sel = editableTimelineKeys(selection, includingAdjustmentSummary: movingAdjustmentSummary,
                                       movingSummary: movingAdjustmentSummary)
        guard !sel.isEmpty else { return false }
        // Várias camadas: cada uma é atômica no motor; se uma recusa (colisão),
        // as que já andaram voltam — tudo ou nada, no mesmo passo de desfazer.
        let back = sel.shifted(delta)
        var moved: [Int64] = []
        for id in sel.layerIds {
            let changed: UInt32 = engine.keyframeSelection(id, references: sel.references(on: id), action: 1, delta: delta)
            if changed > 0 { moved.append(id); continue }
            for done in moved { _ = engine.keyframeSelection(done, references: back.references(on: done), action: 1, delta: -delta) }
            if !moved.isEmpty { refreshModel(force: true) }
            return false
        }
        timelineKeySelection = back
        refreshModel(force: true)
        return true
    }

    /// Copiar animação (app antigo): todos os keyframes da camada escolhida.
    func copyAnimation() {
        guard let id = primarySelection else { return }
        let copied = engine.copyAnimation(id)
        toast = copied > 0 ? AureaText.t("msg_keyframe_s_copiado_s", NSString(string: String(copied))) : AureaText.t("msg_camada_sem_keyframes")
    }

    /// Otimizar keyframes: só a propriedade dos keyframes escolhidos (se for
    /// uma), senão todas; 1 % da amplitude de cada uma. Um passo de desfazer.
    func optimizeKeyframes() {
        guard let id = primarySelection else { return }
        var property: Int32 = -1
        if let sel = timelineKeySelection, sel.layer == id, !sel.isEmpty {
            let props = Set(sel.keys.map(\.property))
            if props.count == 1, let only = props.first { property = Int32(only) }
        }
        let removed = engine.optimizeKeyframes(id, property: property, tolerance: 0.01)
        if removed > 0 { timelineKeySelection = nil }
        refreshModel(force: true)
        toast = removed > 0 ? AureaText.t("msg_keyframes_otimizados", NSString(string: String(removed))) : AureaText.t("msg_nada_otimizar")
    }

    func copyTimelineKeys() {
        guard let sel = timelineKeySelection, !sel.isEmpty else { return }
        let copied: UInt32 = engine.keyframeSelection(sel.layer, references: sel.references(), action: 0, delta: 0)
        if copied > 0 {
            let count: NSString = NSString(string: String(copied))
            toast = AureaText.t("msg_keyframe_s_copiado_s", count)
        }
        refreshKeyClipboard()
    }

    /// Colar no cabeçote (o caminho de sempre), na camada da seleção.
    func pasteTimelineKeys() {
        guard let layer = timelineKeySelection?.layer else { return }
        engine.pasteKeyframes([NSNumber(value: layer)], atFrame: Int32(clamping: status.playhead))
        refreshModel(force: true)
    }

    /// Duplicar = copiar + colar 1 frame depois do último escolhido; as cópias viram a seleção.
    func duplicateTimelineKeys() {
        guard let selection = timelineKeySelection else { return }
        let sel = editableTimelineKeys(selection)
        guard let delta = sel.duplicateDelta(),
              let row = layers.first(where: { $0.id == sel.layer }) else { return }
        let target: Int64 = Int64(sel.maxTime) + 1 + Int64(row.startFrame) - Int64(row.offsetFrames)
        if target < Int64(Int32.min) || target > Int64(Int32.max) { return }
        let copied: UInt32 = engine.keyframeSelection(sel.layer, references: sel.references(), action: 0, delta: 0)
        if copied == 0 { return }
        if status.playing != 0 { playPause() }
        engine.pasteKeyframes([NSNumber(value: sel.layer)], atFrame: Int32(target))
        timelineKeySelection = sel.shifted(delta)
        refreshModel(force: true)
        refreshKeyClipboard()
    }

    /// Excluir a seleção inteira (um passo de desfazer); a barra fecha.
    func deleteTimelineKeys() {
        guard let selection = timelineKeySelection else { return }
        let sel = editableTimelineKeys(selection)
        guard !sel.isEmpty else { return }
        let many: Bool = sel.crossLayer
        if many { engine.run { $0.beginUndoGroup() } }
        var removed: UInt32 = 0
        for id in sel.layerIds {
            removed += engine.keyframeSelection(id, references: sel.references(on: id), action: 2, delta: 0)
        }
        if many { engine.run { $0.endUndoGroup() } }
        if removed == 0 { return }
        if let time = curveSelectedTime {
            let primary = TimelineKeyRef(property: curveProperty, effect: curveEffect, param: curveParam, time: time)
            if sel.keys.contains(primary) { curveSelectedTime = nil }
        }
        clearTimelineKeySelection()
        refreshModel(force: true)
    }

    /// A seleção some se a camada sumiu ou algum keyframe referido deixou de existir.
    func validateTimelineKeySelection() {
        guard let sel = timelineKeySelection else { return }
        let alive: Bool = layers.contains { $0.id == sel.layer }
        let ids = Set(layers.map(\.id))
        let valid = sel.validatedAll { id in ids.contains(id) ? (self.keyframes[id] ?? []) : nil }
        if !alive || valid == nil { clearTimelineKeySelection() }
    }
}

// =============================================================================
// Substituir mídia e arquivo do projeto (motor: EngineMedia.cpp e
// ProjectPackage.cpp; telas em ProjectTransfer.swift). Mesmo comportamento do
// Android (EditorStore.replaceMedia / exportProjectFile / importProjectFile).
// =============================================================================
extension AureaModel {
    func completeVideoSourcePicker(layer: Int64?, result: Result<URL, Error>) {
        guard let layer else { return }
        switch result {
        case .success(let url): replaceMedia(layer: layer, url: url, video: true, verifyUpgrade: true)
        case .failure(let error): toast = AureaText.t("layer_improve_source_failed", error.localizedDescription)
        }
    }

    /// "Substituir mídia": copia para Media/ e troca a fonte da camada. Um desfazer.
    func replaceMedia(layer: Int64, url: URL, video: Bool, verifyUpgrade: Bool = false) {
        guard !importingMedia else { return }
        if verifyUpgrade && exporting { toast = AureaText.t("msg_aguarde_a_exportacao_terminar"); return }
        importingMedia = true
        operationMessage = AureaText.t(verifyUpgrade ? "layer_improve_source_checking" : "ios_importing_media")
        let operation = beginProjectOperation()
        let scoped = url.startAccessingSecurityScopedResource()
        let name = url.deletingPathExtension().lastPathComponent
        let importer = engine
        if status.playing != 0 { engine.run { $0.pause() }; status.playing = 0 }
        DispatchQueue.global(qos: .userInitiated).async { [weak self] in
            defer { if scoped { url.stopAccessingSecurityScopedResource() } }
            var result: Int64 = -1
            var failure = ""
            do {
                let destination = try AureaPaths.importIntoMedia(url)
                result = video ? importer.replaceLayer(layer, withVideo: destination.path, name: name, verifyUpgrade: verifyUpgrade)
                               : importer.replaceLayer(layer, withImageFile: destination.path, name: name)
                if result < 0 {
                    let raw = importer.lastImportError
                    failure = raw.isEmpty ? "" : AureaEngineText.reason(raw, code: Int(-result))
                    try? FileManager.default.removeItem(at: destination)
                }
            } catch { failure = error.localizedDescription }
            let replaced = result, reason = failure
            DispatchQueue.main.async {
                guard let self else { return }
                self.endProjectOperation(operation)
                self.importingMedia = false
                if replaced < 0 {
                    if verifyUpgrade && replaced == -2 {
                        self.toast = AureaText.t("layer_improve_source_resolution")
                    } else if verifyUpgrade && replaced == -13 {
                        self.toast = AureaText.t("layer_improve_source_mismatch")
                    } else {
                        self.toast = AureaText.t(verifyUpgrade ? "layer_improve_source_failed" : "layer_replace_failed",
                                                 reason.isEmpty ? String(-replaced) : reason)
                    }
                    return
                }
                self.refreshModel(force: true)
                self.select(layerId: replaced, openOptions: false)
                self.toast = verifyUpgrade ? AureaText.t("layer_improve_source_done") : AureaText.t("layer_media_replaced", name)
                _ = self.saveProject(writeThumbnail: false)
            }
        }
    }

    /// Arquivo de origem da camada (para "Informações da mídia"); "" = nenhum.
    func layerSourcePath(_ layer: Int64) -> String { engine.layerSourcePath(layer) }

    /// Mensagem de erro do arquivo do projeto pelo código do motor (`aurea::Errc`).
    static func projectFileError(_ code: Int) -> String {
        switch code {
        case 17: return AureaText.t("project_file_err_not_project")
        case 18: return AureaText.t("project_backup_missing")
        case 12: return AureaText.t("project_file_err_newer")
        case 11, 13: return AureaText.t("project_file_err_corrupt")
        case 28: return AureaText.t("msg_sem_espaco_no_aparelho_libere_espaco")
        default: return AureaText.t("project_file_err_unreadable")
        }
    }

    private nonisolated static func writePortableProject(_ engine: AureaEngine, path: String, to output: URL,
                                                          title: String, version: String, includeMedia: Bool,
                                                          requireComplete: Bool) -> (code: Int, skipped: Int) {
        var media: [String] = []
        if includeMedia {
            if let refs = engine.projectFileMedia(path) {
                for i in stride(from: 0, to: max(0, refs.count - 3), by: 4) {
                    let url = refs[i + 1]
                    let resolved = URL(string: url).flatMap { $0.isFileURL ? $0.path : nil } ?? url
                    media += [refs[i], resolved, refs[i + 2]]
                }
            } else if requireComplete { return (11, 0) }
        }
        let plugins = includeMedia ? engine.projectFilePlugins(path) ?? [] : []
        // 1.2.0 (F12): fixado, favorito e tags acompanham o projeto exportado.
        let library = homeProjectLibrary(URL(fileURLWithPath: path)).bridge
        let result = AureaEngine.exportProjectPackage(path, to: output.path, title: title, appVersion: version, media: media,
                                                      plugins: plugins, library: library)
        return (result.first?.intValue ?? 10, result.count > 2 ? result[2].intValue : 0)
    }

    /// "Exportar arquivo do projeto": grava o pacote numa pasta temporária e
    /// devolve o arquivo para a folha de compartilhar (nil = falhou; o motivo vai no toast).
    func exportProjectFile(path: String, title: String, includeMedia: Bool, requireComplete: Bool = false, done: @escaping (URL?) -> Void) {
        if projectURL?.path == path { _ = saveProject(writeThumbnail: false) }
        let importer = engine
        let version = Bundle.main.object(forInfoDictionaryKey: "CFBundleShortVersionString") as? String ?? ""
        let invalid = CharacterSet(charactersIn: "/\\:").union(.controlCharacters)
        let safe = title.components(separatedBy: invalid).joined(separator: "-").trimmingCharacters(in: .whitespaces)
        let packages = FileManager.default.temporaryDirectory.appendingPathComponent("ArquivoProjeto", isDirectory: true)
        // 0.5.2: o pacote (com a mídia, às vezes GBs) ficava no tmp depois de
        // compartilhado. Os de mais de 1 h saem antes do novo (o de agora pode
        // estar na folha de compartilhar ou subindo para a comunidade).
        for old in (try? FileManager.default.contentsOfDirectory(at: packages, includingPropertiesForKeys: [.contentModificationDateKey])) ?? [] {
            let date = (try? old.resourceValues(forKeys: [.contentModificationDateKey]))?.contentModificationDate ?? .distantFuture
            if date < Date().addingTimeInterval(-3600) { try? FileManager.default.removeItem(at: old) }
        }
        let directory = packages.appendingPathComponent(UUID().uuidString, isDirectory: true)
        let out = directory.appendingPathComponent((safe.isEmpty ? "Aurea" : safe) + ".aureaproj")
        toast = AureaText.t("project_file_exporting")
        DispatchQueue.global(qos: .userInitiated).async { [weak self] in
            try? FileManager.default.createDirectory(at: directory, withIntermediateDirectories: true)
            let (code, skipped) = AureaModel.writePortableProject(importer, path: path, to: out, title: title, version: version,
                                                                 includeMedia: includeMedia, requireComplete: requireComplete)
            // Falhou (ou publicar exigia o projeto inteiro): o pacote pela metade é só
            // desta operação e sai agora, com a pasta dele.
            if code != 0 || (requireComplete && skipped > 0) { try? FileManager.default.removeItem(at: directory) }
            DispatchQueue.main.async {
                guard let self else { return }
                if code != 0 || (requireComplete && skipped > 0) {
                    let reason = code != 0 ? AureaModel.projectFileError(code) : AureaText.t("project_file_err_unreadable")
                    self.toast = AureaText.t("project_file_export_failed", reason)
                    done(nil)
                    return
                }
                self.toast = skipped > 0 ? AureaText.t("project_file_exported_skipped", skipped) : AureaText.t("project_file_exported")
                done(out)
            }
        }
    }

    /// "Importar arquivo do projeto": sempre um projeto NOVO (nome livre), a
    /// mídia do pacote em Media/Projetos/<nome>/. `done` roda na thread principal.
    /// `onImported` (20/12/2026, aba Modelos): o arquivo do projeto que entrou, depois de `done`
    /// (a importação já soltou o app, então dá para abrir o projeto em seguida).
    func importProjectFile(_ url: URL, onImported: ((ProjectFile) -> Void)? = nil, done: @escaping () -> Void) {
        guard canChangeProject() else { done(); return }
        importingMedia = true; operationMessage = AureaText.t("project_file_importing")
        let scoped = url.startAccessingSecurityScopedResource()
        let fallback = url.deletingPathExtension().lastPathComponent
        let name = uniqueHomeProjectName(fallback.isEmpty ? AureaText.t("project_file_imported_title") : fallback)
        let project = AureaPaths.documents.appendingPathComponent(name + ".aurea")
        let mediaDir = AureaPaths.media.appendingPathComponent("Projetos", isDirectory: true).appendingPathComponent(name, isDirectory: true)
        let temporary = FileManager.default.temporaryDirectory.appendingPathComponent("entrada-\(UUID().uuidString).aureaproj")
        toast = AureaText.t("project_file_importing")
        DispatchQueue.global(qos: .userInitiated).async { [weak self] in
            defer { if scoped { url.stopAccessingSecurityScopedResource() } }
            var r: [String] = ["10", "", "", "0", "0", "0", "0", ""]
            do {
                try AureaPaths.copyImport(url, to: temporary)
                r = AureaEngine.importProjectPackage(temporary.path, project: project.path, mediaDir: mediaDir.path)
            } catch {}
            try? FileManager.default.removeItem(at: temporary)
            let code = Int(r.first ?? "10") ?? 10
            let title = (r.count > 1 && !r[1].isEmpty) ? r[1] : name
            let missing = r.count > 4 ? Int(r[4]) ?? 0 : 0
            // 1.2.0 (F12): [5..7] = fixado, favorito, tags; os plugins vêm depois.
            let library = HomeProjectLibrary.fromImport(r)
            let plugins = stride(from: 8, to: max(8, r.count - 2), by: 3).map { (id: r[$0], file: r[$0 + 2]) }
            DispatchQueue.main.async {
                guard let self else { done(); return }
                self.importingMedia = false
                if code == 0 { PluginRuntime.shared.offerEmbedded(plugins) }
                if code == 0 {
                    // Sidecar com o título (Home); tamanho e duração vêm na primeira abertura.
                    writeHomeProjectMeta(url: project, title: title, width: 0, height: 0, fps: 30, durationFrames: 0)
                    setHomeProjectLibrary(project) { _ in library }   // 1.2.0 (F12): veio no pacote
                }
                if code != 0 { self.toast = AureaModel.projectFileError(code) }
                else if missing > 0 { self.toast = AureaText.t("project_file_imported_missing", title, missing) }
                else { self.toast = AureaText.t("project_file_imported", title) }
                done()
                if code == 0, let onImported {
                    onImported(ProjectFile(url: project, name: title, modified: Date(), sizeBytes: 0))
                }
            }
        }
    }

    func exportProjectBackup(done: @escaping (URL?) -> Void) {
        guard canChangeProject() else { return }
        if projectURL != nil && !saveProject(writeThumbnail: false) {
            toast = AureaText.t("project_file_err_unreadable")
            return
        }
        importingMedia = true
        operationMessage = AureaText.t("project_backup_saving")
        toast = operationMessage
        let engine = self.engine
        let version = Bundle.main.object(forInfoDictionaryKey: "CFBundleShortVersionString") as? String ?? ""
        let directory = FileManager.default.temporaryDirectory.appendingPathComponent("ArquivoProjeto")
            .appendingPathComponent(UUID().uuidString, isDirectory: true)
        DispatchQueue.global(qos: .utility).async { [weak self] in
            let fm = FileManager.default
            let projects = scanHomeProjects()
            let output = directory.appendingPathComponent("Aurea.aureabackup")
            let package = directory.appendingPathComponent("project.aureaproj")
            var status = 0
            var failedTitle: String?
            if !projects.isEmpty {
                do { try fm.createDirectory(at: directory, withIntermediateDirectories: true) }
                catch { status = 10 }
            }
            if status == 0 {
                for (index, entry) in projects.enumerated() {
                    let result = AureaModel.writePortableProject(engine, path: entry.file.url.path, to: package, title: entry.title,
                                                                 version: version, includeMedia: true, requireComplete: true)
                    status = result.code
                    if status == 0 && result.skipped != 0 { status = 18 }
                    if status == 0 { status = AureaEngine.appendBackupProject(package.path, to: output.path, index: index, count: projects.count) }
                    if status != 0 { failedTitle = entry.title; break }
                    try? fm.removeItem(at: package)
                }
            }
            let code = status, title = failedTitle, count = projects.count
            if code != 0 { try? fm.removeItem(at: directory) }
            DispatchQueue.main.async {
                guard let self else { return }
                self.importingMedia = false
                if code != 0 {
                    let reason = Self.projectFileError(code)
                    self.toast = title.map { AureaText.t("project_backup_project_failed", $0, reason) } ?? reason
                } else if count == 0 {
                    self.toast = AureaText.t("project_backup_empty")
                } else {
                    self.toast = AureaText.t("project_backup_saved", count)
                    done(output)
                }
            }
        }
    }

    func restoreProjectBackup(_ source: URL, done: @escaping () -> Void) {
        guard canChangeProject() else { return }
        importingMedia = true
        operationMessage = AureaText.t("project_backup_restoring")
        toast = operationMessage
        let scoped = source.startAccessingSecurityScopedResource()
        let temporary = FileManager.default.temporaryDirectory.appendingPathComponent("entrada-\(UUID().uuidString).aureabackup")
        let projects = AureaPaths.documents.path
        let media = AureaPaths.media.appendingPathComponent("Projetos", isDirectory: true).path
        DispatchQueue.global(qos: .utility).async { [weak self] in
            defer { if scoped { source.stopAccessingSecurityScopedResource() } }
            var result = ["10", "0"]
            do {
                try AureaPaths.copyImport(source, to: temporary)
                result = AureaEngine.restoreProjectBackup(temporary.path, projects: projects, media: media, batch: UUID().uuidString)
            } catch {}
            try? FileManager.default.removeItem(at: temporary)
            let code = Int(result.first ?? "10") ?? 10
            let count = Int(result.dropFirst().first ?? "0") ?? 0
            var seen = Set<String>()
            let plugins = stride(from: 2, to: max(2, result.count - 1), by: 2).compactMap { index -> (id: String, file: String)? in
                seen.insert(result[index]).inserted ? (result[index], result[index + 1]) : nil
            }
            DispatchQueue.main.async {
                guard let self else { return }
                self.importingMedia = false
                if code == 0 {
                    PluginRuntime.shared.offerEmbedded(plugins)
                    self.toast = AureaText.t("project_backup_restored", count)
                    done()
                } else {
                    self.toast = code == 17 ? AureaText.t("project_backup_invalid") : Self.projectFileError(code)
                }
            }
        }
    }
}

// =============================================================================
// Ajustar / preencher a tela, tamanho da composição e âncora predefinida
// (ferramentas do app antigo — LayerOps.kt no Android, mesma conta)
// =============================================================================
extension AureaModel {
    private struct FitGeom { let w: Float; let h: Float; let anchor: [Float]; let position: [Float]; let scale: [Float]; let rad: Float; let centered: Bool; let threeD: Bool; var kind: Int32 = 0 }

    private func fitGeom(_ id: Int64) -> FitGeom? {
        guard let d = queryDetail(id) else { return nil }
        let w = StageGeom.width(d), h = StageGeom.height(d)
        let anchor = StageGeom.floats(d["anchor"]), position = StageGeom.floats(d["position"]), scale = StageGeom.floats(d["scale"])
        let rotation = StageGeom.floats(d["rotation"])
        guard w > 0, h > 0, anchor.count >= 3, position.count >= 3, scale.count >= 2 else { return nil }
        let mask = (d["animatedMask"] as? NSNumber)?.uint32Value ?? 0
        let force2D = (d["force2D"] as? NSNumber)?.boolValue == true
        let threeD = !force2D && ([8, 9, 10].contains(StageGeom.layerKind(d)) || layers.first(where: { $0.id == id })?.threeD == true ||
            abs(position[2]) > 0.01 || (rotation.count >= 2 && (abs(rotation[0]) > 0.01 || abs(rotation[1]) > 0.01)) ||
            mask & ((1 << 2) | (1 << 6) | (1 << 7)) != 0)
        return FitGeom(w: w, h: h, anchor: anchor, position: position, scale: scale,
                       rad: (rotation.count > 2 ? rotation[2] : 0) * .pi / 180, centered: StageGeom.layerKind(d) == 10, threeD: threeD,
                       kind: Int32(StageGeom.layerKind(d)))
    }

    /// Posição que põe o CENTRO da mídia em (cx, cy) com a escala (sx, sy) e o giro atual.
    private func positionForCenter(_ g: FitGeom, sx: Float, sy: Float, cx: Float, cy: Float) -> (Float, Float) {
        let ax = g.anchor[0] + (g.centered ? g.w * 0.5 : 0), ay = g.anchor[1] + (g.centered ? g.h * 0.5 : 0)
        let dx = (g.w * 0.5 - ax) * sx, dy = (g.h * 0.5 - ay) * sy
        let c = cos(g.rad), s = sin(g.rad)
        return (cx - (dx * c - dy * s), cy - (dx * s + dy * c))
    }

    /// Ajustar à tela (cabe inteira) ou Preencher (cobre): escala uniforme,
    /// espelho preservado, centro da mídia no centro. Um passo de desfazer.
    func fitToCanvas(_ ids: [Int64], fill: Bool) {
        let cw = Float(compositionWidth), ch = Float(compositionHeight)
        let targets = ids.filter { id in !(layers.first { $0.id == id }?.locked ?? false) }.compactMap { id in fitGeom(id).map { (id, $0) } }
        guard cw > 0, ch > 0, !targets.isEmpty else { return }
        beginGesture(fill ? "preencher a tela" : "ajustar à tela")
        for (id, g) in targets {
            let values: [Float] = [cw, ch, g.w, g.h, g.scale[0], g.scale[1],
                g.anchor[0] + (g.centered ? g.w / 2 : 0), g.anchor[1] + (g.centered ? g.h / 2 : 0),
                // Match the layer renderer: stored skew does not affect placement.
                g.rad * 180 / .pi, 0, 0]
            let fit = engine.fitCanvas(values.map { NSNumber(value: $0) }, fill: fill).map(\.floatValue)
            guard fit.count == 5, fit[4] > 0 else { continue }
            let sx = fit[0], sy = fit[1], k = fit[4], p = (fit[2], fit[3])
            if g.threeD {
                // A regra do motor: Z de conteúdo é relativo a X (o volume não estica).
                gizmoSetComponents(id, base: 3, values: engine.gestureScale3D(g.kind, scaleX: g.scale[0], scaleY: g.scale[1],
                                                                              scaleZ: g.scale.count > 2 ? g.scale[2] : 1, axis: 4, factor: k).map(\.floatValue))
            } else { setTransform2(3, sx, 4, sy, layer: id) }
            setTransform2(0, p.0, 1, p.1, layer: id)
        }
        endGesture()
    }

    /// Tamanho da composição = o da camada (mídia × escala, pares); a camada vai para o centro.
    func makeCompositionSize(_ id: Int64) {
        guard let g = fitGeom(id), let comp = (composition["id"] as? NSNumber)?.uint64Value else { return }
        func even(_ v: Float) -> Int { max(2, Int((v / 2).rounded()) * 2) }
        let w = even(g.w * abs(g.scale[0])), h = even(g.h * abs(g.scale[1]))
        beginGesture("tamanho da composição")
        mutate { $0.setComposition(comp, width: UInt32(w), height: UInt32(h)) }
        let p = positionForCenter(g, sx: g.scale[0], sy: g.scale[1], cx: Float(w) / 2, cy: Float(h) / 2)
        setTransform2(0, p.0, 1, p.1, layer: id)
        endGesture()
    }

    /// Âncora predefinida: um dos 9 pontos (fx, fy ∈ 0, ½, 1) da mídia; a posição compensa.
    func presetAnchor(_ id: Int64, fx: Float, fy: Float) {
        guard let g = fitGeom(id) else { return }
        let ax = fx * g.w - (g.centered ? g.w * 0.5 : 0), ay = fy * g.h - (g.centered ? g.h * 0.5 : 0)
        let dx = (ax - g.anchor[0]) * g.scale[0], dy = (ay - g.anchor[1]) * g.scale[1]
        let c = cos(g.rad), s = sin(g.rad)
        beginGesture("âncora predefinida")
        setPivot(id, anchor: [ax, ay, g.anchor[2]], position: [g.position[0] + dx * c - dy * s, g.position[1] + dx * s + dy * c, g.position[2]])
        endGesture()
    }
}

// =============================================================================
// Formas 3D (Engine::add_shape3d e família) — as views estão em Shape3DViews.swift.
// =============================================================================
extension AureaModel {
    func addShape3D(kind: Int) {
        let key = kind < Shape3DState.names.count ? Shape3DState.names[kind] : "shape3d_title"
        let id = engine.addShape3D(kind: UInt32(kind), name: AureaText.t(key))
        if id >= 0 { selection = [id]; engine.selectLayers([NSNumber(value: id)]) }
        else { toast = AureaText.t("shape3d_add_failed") }
        showAddLayer = false
        refreshModel(force: true)
    }

    func shape3DInfo(_ id: Int64) -> Shape3DInfo? { Shape3DInfo(engine.shape3D(id).map(\.floatValue)) }

    /// Divide o cubo em `count` fatias no eixo `axis` (0 X, 1 Y, 2 Z) — Engine::split_shape3d.
    /// A camada vira um nulo 3D (mesmo id, mesmo movimento) com as fatias filhas; cada
    /// fatia é uma camada normal. A seleção fica no grupo. Um passo de desfazer.
    @discardableResult func splitShape3D(_ id: Int64, axis: Int, count: Int) -> Bool {
        let group = engine.splitShape3D(id, axis: UInt32(max(0, min(2, axis))), count: UInt32(max(0, count)))
        guard group >= 0 else {
            toast = AureaText.t("shape3d_split_failed")
            return false
        }
        Shape3DState.shared.part = -1
        Shape3DState.shared.revision += 1
        selection = [group]
        engine.selectLayers([NSNumber(value: group)])
        refreshModel(force: true)
        toast = AureaText.t("shape3d_split_done", count)
        return true
    }

    /// Os 9 canais da parte no cabeçote (posição, rotação °, escala) + bits de keyframe.
    // MARK: Pose do rig 3D (0.1.8) — RigPoseStage.kt
    /// Floats por osso de `Engine::query_model_bones`.
    static let boneFloats = 10
    var rigPoseActive: Bool { sceneEditor && rigPoseMode && selection.count == 1 && !poseBones.isEmpty }
    func setRigPose(_ on: Bool) {
        rigPoseMode = on && !poseBones.isEmpty
        if !rigPoseMode { poseBone = -1; skeletonPanel = false }
        if rigPoseActive { refreshSceneViewportOverlays() }
        else { refreshPoseGizmo(primarySelection) }
    }
    func choosePoseBone(_ node: Int32) {
        poseBone = node
        refreshPoseGizmo(primarySelection)
    }

    // MARK: Esqueleto 3D (0.4.5) — EditorStore.kt (bloco "Esqueleto 3D")
    // O motor gira, espelha e grava (EngineRigSkeleton.cpp); aqui só o estado da tela.
    /// Floats de `Engine::query_bone_gizmo` (anéis da articulação).
    static let boneGizmoFloats = 21
    func refreshPoseGizmo(_ layerId: Int64?) {
        let g: [Float] = layerId != nil && rigPoseMode && poseBone >= 0
            ? engine.boneGizmo(layerId!, node: poseBone, radius: 1).map(\.floatValue) : []
        if g != poseGizmo { poseGizmo = g.count == Self.boneGizmoFloats ? g : [] }
    }
    func openSkeletonPanel(_ on: Bool) {
        if on && !rigPoseMode { animateBones(poseBone) }
        skeletonPanel = on && rigPoseMode
    }
    /// Dedo no anel `axis` (0..2 eixo local, 3 = em volta do olhar); px da composição.
    func dragPoseRing(axis: Int, from a: SIMD2<Float>, to b: SIMD2<Float>, radius: Float) {
        guard let id = primarySelection, poseBone >= 0 else { return }
        if engine.dragBoneRing(id, node: poseBone, axis: Int32(axis), x0: a.x, y0: a.y, x1: b.x, y1: b.y, radius: radius,
                               continuing: poseGestureSent) { poseGestureSent = true }
        refreshSelectedLayer(refreshEffectStack: false)
    }
    /// IK simples: a junta escolhida anda (dx, dy) px da composição.
    func dragPoseIk(dx: Float, dy: Float) {
        guard let id = primarySelection, poseBone >= 0 else { return }
        if engine.dragBoneIk(id, node: poseBone, dx: dx, dy: dy, continuing: poseGestureSent) { poseGestureSent = true }
        refreshSelectedLayer(refreshEffectStack: false)
    }
    /// Rotação do osso nos campos numéricos (graus, Euler da camada). Um passo de desfazer.
    func setBoneRotation(_ node: Int32, x: Float, y: Float, z: Float) {
        guard let id = primarySelection else { return }
        if !engine.setBoneRotations(id, values: [NSNumber(value: Float(node)), NSNumber(value: x), NSNumber(value: y), NSNumber(value: z)],
                                    continuing: false) { toast = AureaText.t("shape3d_key_outside") }
        refreshModel(force: true)
    }
    /// Zera a rotação do osso escolhido (ou de todos) no cabeçote; key se o osso anima.
    func zeroPose(all: Bool) {
        guard let id = primarySelection else { return }
        let f = Self.boneFloats
        var rows: [NSNumber] = []
        for i in 0..<(poseBones.count / f) {
            let o = i * f, node = Int32(poseBones[o])
            if !all && node != poseBone { continue }
            if poseBones[o + 2] == 0 && poseBones[o + 3] == 0 && poseBones[o + 4] == 0 { continue }
            rows += [NSNumber(value: Float(node)), 0, 0, 0]
        }
        guard !rows.isEmpty else { return }
        if !engine.setBoneRotations(id, values: rows, continuing: false) { toast = AureaText.t("shape3d_key_outside") }
        unaliasThumbs(id)
        refreshModel(force: true)
    }
    func copyPose() {
        let f = Self.boneFloats
        var rows: [Float] = []
        for i in 0..<(poseBones.count / f) {
            let o = i * f
            rows += [poseBones[o], poseBones[o + 2], poseBones[o + 3], poseBones[o + 4]]
        }
        poseClipboard = rows
        toast = AureaText.t("skeleton_pose_copied")
    }
    /// Cola a pose copiada nos ossos que este modelo tem (um passo de desfazer).
    func pastePose() {
        guard let id = primarySelection, !poseClipboard.isEmpty else { return }
        let f = Self.boneFloats
        let nodes = Set((0..<(poseBones.count / f)).map { Int32(poseBones[$0 * f]) })
        var rows: [NSNumber] = []
        for i in 0..<(poseClipboard.count / 4) where nodes.contains(Int32(poseClipboard[i * 4])) {
            rows += (0..<4).map { NSNumber(value: poseClipboard[i * 4 + $0]) }
        }
        guard !rows.isEmpty, engine.setBoneRotations(id, values: rows, continuing: false) else {
            toast = AureaText.t("skeleton_paste_failed"); return
        }
        unaliasThumbs(id)
        refreshModel(force: true)
    }
    /// Espelhar: o osso escolhido no par dele, ou a pose inteira (`all`).
    func mirrorPose(all: Bool) {
        guard let id = primarySelection, all || poseBone >= 0 else { return }
        guard engine.mirrorBonePose(id, node: all ? -1 : poseBone) else {
            toast = AureaText.t(all ? "skeleton_mirror_nothing" : "skeleton_no_partner"); return
        }
        unaliasThumbs(id)
        refreshModel(force: true)
    }
    func bonePartner(_ node: Int32) -> Int32 {
        guard let id = primarySelection else { return -1 }
        return engine.boneMirrorPartner(id, node: node)
    }
    /// Por osso: é um ramo lateral (desenhado tracejado)? Quando um pai tem filhos que são o
    /// par esquerda/direita um do outro e também um filho do meio, o do meio continua a cadeia
    /// e o par só parte dali. Vem do espelhamento do motor, então não muda ao orbitar.
    func poseSideBones() -> [Bool] {
        let f = Self.boneFloats, b = poseBones, count = b.count / f
        var key = Int(truncatingIfNeeded: primarySelection ?? 0)
        for i in 0..<count { key = key &* 31 &+ Int(b[i * f]) &* 7 &+ Int(b[i * f + 1]) }
        if key == poseSideKey && poseSideCache.count == count { return poseSideCache }
        var side = [Bool](repeating: false, count: count)
        var children: [Int: [Int]] = [:]
        for i in 0..<count where b[i * f + 1] >= 0 { children[Int(b[i * f + 1]), default: []].append(i) }
        for kids in children.values where kids.count >= 2 {
            let nodes = kids.map { Int32(b[$0 * f]) }
            let paired = kids.filter { i in
                let partner = bonePartner(Int32(b[i * f]))
                return partner >= 0 && nodes.contains(partner)
            }
            if !paired.isEmpty && paired.count < kids.count { for i in paired { side[i] = true } }
        }
        poseSideKey = key
        poseSideCache = side
        return side
    }
    /// O que o dedo pegou: as juntas até `jointReach` e depois os ossos até `boneReach` do
    /// traço. O traço pai → filho é o osso do PAI (é ele que gira aquele pedaço).
    func pickPoseTargets(_ point: SIMD2<Float>, jointReach: Float, boneReach: Float) -> [Int32] {
        guard !skeletonHidden else { return [] }
        var out = pickPoseBones(point, reach: jointReach)
        let f = Self.boneFloats, b = poseBones
        var segments: [(Float, Int32)] = []
        let side = poseSideBones()
        for i in 0..<(b.count / f) {
            let o = i * f, parent = Int(b[o + 1])
            guard parent >= 0, !(i < side.count && side[i]), b[o + 9] > 0.5, b[parent * f + 9] > 0.5 else { continue }
            let p = parent * f
            let a = SIMD2<Float>(b[p + 7], b[p + 8]), v = SIMD2<Float>(b[o + 7], b[o + 8]) - a
            let len2 = v.x * v.x + v.y * v.y
            guard len2 > 1e-6 else { continue }
            let t = min(1, max(0, ((point.x - a.x) * v.x + (point.y - a.y) * v.y) / len2))
            let d = hypot(point.x - (a.x + v.x * t), point.y - (a.y + v.y * t))
            if d < boneReach { segments.append((d, Int32(b[p]))) }
        }
        for s in segments.sorted(by: { $0.0 < $1.0 }) where !out.contains(s.1) { out.append(s.1) }
        return out
    }
    /// Juntas perto do ponto (px da composição) dentro de `reach`, da mais perto à mais longe: os NÓS.
    func pickPoseBones(_ point: SIMD2<Float>, reach: Float) -> [Int32] {
        guard !skeletonHidden else { return [] }
        let f = Self.boneFloats
        var hits: [(Float, Int32)] = []
        for i in 0..<(poseBones.count / f) where poseBones[i * f + 9] > 0.5 {
            let d = hypot(point.x - poseBones[i * f + 7], point.y - poseBones[i * f + 8])
            if d < reach { hits.append((d, Int32(poseBones[i * f]))) }
        }
        return hits.sorted { $0.0 < $1.0 }.map(\.1)
    }
    /// Anel sob o ponto (px da composição): 0..2 eixo local, 3 = o de fora, ou −1. `ring` = raio na composição.
    func pickPoseRing(_ point: SIMD2<Float>, ring: Float, reach: Float, core: Float) -> Int {
        let g = poseGizmo
        guard g.count == Self.boneGizmoFloats, g[2] > 0.5, !poseMove, !poseIk, !sceneSelectOnly else { return -1 }
        let dc = hypot(point.x - g[0], point.y - g[1])
        if dc < core { return -1 }
        var best = reach, hit = -1
        for axis in 0..<3 {
            let o = 3 + axis * 6
            for s in 0..<64 {
                let t = Float(s) / 64 * 2 * .pi
                let cs = cos(t), sn = sin(t)
                if g[o + 2] * cs + g[o + 5] * sn < -0.05 { continue }   // só a metade da frente pega o dedo
                let d = hypot(point.x - (g[0] + (g[o] * cs + g[o + 3] * sn) * ring), point.y - (g[1] + (g[o + 1] * cs + g[o + 4] * sn) * ring))
                if d < best { best = d; hit = axis }
            }
        }
        if hit < 0 && abs(dc - ring * Self.outerRing) < reach { hit = 3 }
        return hit
    }
    /// Anel de fora (em volta do olhar) = raio × este fator (RigPoseStage.kt).
    static let outerRing: Float = 1.3
    /// Junta mais perto (px da composição) dentro de `reach`: o NÓ do osso, ou −1.
    func pickPoseBone(_ point: SIMD2<Float>, reach: Float) -> Int32 {
        var best = reach, hit: Int32 = -1
        let f = Self.boneFloats
        for i in 0..<(poseBones.count / f) where poseBones[i * f + 9] > 0.5 {
            let d = hypot(point.x - poseBones[i * f + 7], point.y - poseBones[i * f + 8])
            if d < best { best = d; hit = Int32(poseBones[i * f]) }
        }
        return hit
    }
    /// Dedo na cena: gira o osso escolhido (px da composição; twist em graus).
    func dragPoseBone(dx: Float, dy: Float, twist: Float) {
        guard let id = primarySelection, poseBone >= 0 else { return }
        // 0.3.6: "Mover" desloca o osso (o quadril) no plano da vista em vez de girar.
        let sent = poseMove && twist == 0
            ? engine.dragBoneTranslate(id, node: poseBone, dx: dx, dy: dy, continuing: poseGestureSent)
            : engine.dragBone(id, node: poseBone, dx: dx, dy: dy, twist: twist, continuing: poseGestureSent)
        if sent { poseGestureSent = true }
        refreshSelectedLayer(refreshEffectStack: false)
    }
    func endPoseGesture() { poseGestureSent = false }
    func togglePoseKey(all: Bool) {
        guard let id = primarySelection else { return }
        let node: Int32 = all ? -1 : poseBone
        guard all || node >= 0 else { return }
        if engine.toggleBoneKey(id, node: node) < 0 { toast = AureaText.t("shape3d_key_outside") }
        refreshModel(force: true)
    }
    func resetPose(all: Bool) {
        guard let id = primarySelection else { return }
        _ = engine.resetBonePose(id, node: all ? -1 : poseBone)
        unaliasThumbs(id)
        refreshModel(force: true)
    }

    // MARK: AutoRig 3D (0.3.6 BETA) — EditorStore.kt (bloco "AutoRig 3D")
    /// Floats por osso canônico de `Engine::query_humanoid_joints` e por membro de `query_humanoid_ik`.
    static let humanoidJointFloats = 8
    static let humanoidIkFloats = 7
    /// Nomes (chaves de texto) dos 17 ossos canônicos, na ordem de `rig::HumanoidBone`.
    static let humanoidBoneKeys = ["rig3d_bone_hips", "rig3d_bone_spine", "rig3d_bone_chest", "rig3d_bone_neck", "rig3d_bone_head",
        "rig3d_bone_left_upper_arm", "rig3d_bone_left_lower_arm", "rig3d_bone_left_hand",
        "rig3d_bone_right_upper_arm", "rig3d_bone_right_lower_arm", "rig3d_bone_right_hand",
        "rig3d_bone_left_upper_leg", "rig3d_bone_left_lower_leg", "rig3d_bone_left_foot",
        "rig3d_bone_right_upper_leg", "rig3d_bone_right_lower_leg", "rig3d_bone_right_foot"]
    func refreshHumanoid(_ layerId: Int64?) {
        let model = layerId != nil && selectedLayer?.kind == 10
        let status = model ? max(0, Int(engine.humanoidStatus(layerId!))) : 0
        if status != humanoidStatus { humanoidStatus = status }
        let joints: [Float] = model && status >= 1 ? engine.humanoidJoints(layerId!).map(\.floatValue) : []
        if joints != humanoidJoints { humanoidJoints = joints }
        let ik: [Float] = model && status >= 2 ? engine.humanoidIk(layerId!).map(\.floatValue) : []
        if ik != humanoidIk { humanoidIk = ik }
        if humanoidJoints.isEmpty && rigFixMode { rigFixMode = false }
    }
    private func autoRigErrorText(_ code: Int) -> String {
        AureaText.t((1...8).contains(code) ? "rig3d_err_\(code)" : "rig3d_err_9")
    }
    /// Acompanha o trabalho do motor até acabar (progresso real; cancelar no meio).
    private func watchAutoRig() {
        autoRigTask?.cancel()
        autoRigState = 1
        autoRigProgress = 0
        autoRigTask = Task { @MainActor [weak self] in
            while let self, !Task.isCancelled {
                let p = self.engine.autoRigProgress().map(\.floatValue)
                self.autoRigProgress = min(1, max(0, p.count > 1 ? p[1] : 0))
                let state = p.isEmpty ? 0 : Int(p[0])
                if state != 1 {
                    self.autoRigState = state
                    switch state {
                    case 2: self.toast = AureaText.t("rig3d_done")
                    case 3: self.toast = self.autoRigErrorText(p.count > 2 ? Int(p[2]) : 9)
                    case 4: self.toast = AureaText.t("rig3d_err_5")
                    default: break
                    }
                    if let id = self.primarySelection { self.unaliasThumbs(id) }
                    self.refreshModel(force: true)
                    break
                }
                try? await Task.sleep(nanoseconds: 120_000_000)
            }
        }
    }
    /// "AutoRig 3D" nas opções da camada 3D.
    func startAutoRig() {
        guard let id = primarySelection, autoRigState != 1 else { return }
        if engine.autoRigStart(id) { watchAutoRig() } else {
            let p = engine.autoRigProgress().map(\.floatValue)
            toast = autoRigErrorText(p.count > 2 ? Int(p[2]) : 9)
        }
    }
    func cancelAutoRig() { engine.autoRigCancel() }
    var rigFixActive: Bool { sceneEditor && rigFixMode && selection.count == 1 && !humanoidJoints.isEmpty }
    /// Liga "Corrigir esqueleto" (sai do modo de pose).
    func setRigFix(_ on: Bool) {
        if on {
            if sceneEditor { refreshHumanoid(primarySelection) }
            else { enterSceneEditor() }
        }
        rigFixMode = on && !humanoidJoints.isEmpty
        if rigFixMode { setRigPose(false) }
    }
    /// AutoRig: a junta solta no ponto (px da composição) — recalcula os pesos.
    func moveHumanoidJoint(_ bone: Int, x: Float, y: Float) {
        guard let id = primarySelection, autoRigState != 1 else { return }
        if engine.humanoidMoveJoint(id, bone: Int32(bone), x: x, y: y) { watchAutoRig() }
    }
    /// Rig importado: o osso canônico passa a ser o nó `node` (−1 = nenhum).
    func assignHumanoidBone(_ bone: Int, node: Int32) {
        guard let id = primarySelection else { return }
        if engine.humanoidAssignBone(id, bone: Int32(bone), node: node) { unaliasThumbs(id); refreshModel(force: true) }
    }
    func modelNodeName(_ node: Int32) -> String {
        guard let id = primarySelection else { return "" }
        return engine.modelNodeName(id, node: node)
    }
    /// "Animar ossos": abre a Cena 3D no modo de pose, com o osso escolhido.
    func animateBones(_ node: Int32 = -1) {
        if !sceneEditor { enterSceneEditor() }
        rigFixMode = false
        refreshModel(force: true)
        setRigPose(true)
        if node >= 0 && rigPoseMode { choosePoseBone(node) }
    }
    /// Junta canônica mais perto (px da composição) dentro de `reach`, ou −1.
    func pickFixJoint(_ point: SIMD2<Float>, reach: Float) -> Int {
        var best = reach, hit = -1
        let f = Self.humanoidJointFloats
        for b in 0..<(humanoidJoints.count / f) where humanoidJoints[b * f] >= 0 && humanoidJoints[b * f + 3] > 0.5 {
            let d = hypot(point.x - humanoidJoints[b * f + 1], point.y - humanoidJoints[b * f + 2])
            if d < best { best = d; hit = b }
        }
        return hit
    }
    /// Controlador IK perto (px da composição): (membro, é o polo) ou nil.
    func pickIkHandle(_ point: SIMD2<Float>, reach: Float) -> (Int, Bool)? {
        var best = reach
        var hit: (Int, Bool)?
        let f = Self.humanoidIkFloats
        for limb in 0..<(humanoidIk.count / f) where humanoidIk[limb * f] > 0.5 {
            let o = limb * f
            let dt = hypot(point.x - humanoidIk[o + 1], point.y - humanoidIk[o + 2])
            if dt < best { best = dt; hit = (limb, false) }
            let dp = hypot(point.x - humanoidIk[o + 3], point.y - humanoidIk[o + 4])
            if dp < best { best = dp; hit = (limb, true) }
        }
        return hit
    }
    func setHumanoidIk(_ limb: Int, on: Bool) {
        guard let id = primarySelection else { return }
        if engine.humanoidSetIk(id, limb: Int32(limb), on: on) { unaliasThumbs(id); refreshModel(force: true) }
    }
    func dragHumanoidIk(_ limb: Int, pole: Bool, dx: Float, dy: Float) {
        guard let id = primarySelection else { return }
        if engine.dragHumanoidIk(id, limb: Int32(limb), pole: pole, dx: dx, dy: dy, continuing: poseGestureSent) { poseGestureSent = true }
        refreshSelectedLayer(refreshEffectStack: false)
    }
    func toggleHumanoidIkKey(_ limb: Int) {
        guard let id = primarySelection else { return }
        if engine.toggleHumanoidIkKey(id, limb: Int32(limb)) < 0 { toast = AureaText.t("shape3d_key_outside") }
        refreshModel(force: true)
    }

    func shapePartValues(_ id: Int64, part: Int) -> [Float]? {
        let p = engine.shape3DParts(id).map(\.floatValue)
        let o = part * Shape3DState.partFloats
        guard part >= 0, o + Shape3DState.partFloats <= p.count else { return nil }
        return Array(p[o..<(o + Shape3DState.partFloats)])
    }

    /// Grava os canais `mask` da parte (canal animado = keyframe no cabeçote).
    func setShapePart(_ id: Int64, part: Int, values: [Float], mask: UInt32, inGesture: Bool) {
        let state = Shape3DState.shared
        let continuing = inGesture && state.gestureSent
        if engine.setShape3DPart(id, part: Int32(part), values: values.map { NSNumber(value: $0) }, mask: mask, continuing: continuing), inGesture {
            state.gestureSent = true
        }
        state.revision += 1
        if !inGesture { refreshModel(force: true) }
    }

    func beginShapeGesture(_ label: String) { Shape3DState.shared.gestureSent = false; beginGesture(label) }
    func endShapeGesture() { Shape3DState.shared.gestureSent = false; endGesture() }

    /// Dedo no palco: a parte anda `dx`, `dy` px da composição no plano que a câmera vê de frente.
    func shapePartDragScreen(_ id: Int64, part: Int, dx: Float, dy: Float) {
        let g = engine.shape3DPartGizmo(id, part: Int32(part), length: ShellStageGeometry.gizmoLength, localSpace: false).map(\.floatValue)
        guard g.count == 8 else { return }
        let ax = (0..<3).map { g[($0 + 1) * 2] - g[0] }, ay = (0..<3).map { g[($0 + 1) * 2 + 1] - g[1] }
        var u = 0, v = 1, area: Float = -1
        for (i, j) in [(0, 1), (0, 2), (1, 2)] {
            let a = abs(ax[i] * ay[j] - ay[i] * ax[j])
            if a > area { area = a; u = i; v = j }
        }
        guard area >= 1 else { return }
        let det = ax[u] * ay[v] - ay[u] * ax[v]
        let a = (dx * ay[v] - dy * ax[v]) / det, b = (ax[u] * dy - ay[u] * dx) / det
        let base = engine.shape3DPartMove(id, part: Int32(part), axis: UInt32(u), amount: 0).map(\.floatValue)
        let pu = engine.shape3DPartMove(id, part: Int32(part), axis: UInt32(u), amount: a * ShellStageGeometry.gizmoLength).map(\.floatValue)
        let pv = engine.shape3DPartMove(id, part: Int32(part), axis: UInt32(v), amount: b * ShellStageGeometry.gizmoLength).map(\.floatValue)
        guard base.count == 3, pu.count == 3, pv.count == 3 else { return }
        var out = [Float](repeating: 0, count: 9)
        for i in 0..<3 { out[i] = pu[i] + pv[i] - base[i] }
        setShapePart(id, part: part, values: out, mask: 0b111, inGesture: true)
    }

    /// Imagem da galeria na parte (−1 = a forma inteira): normalizada (EXIF,
    /// HEIC → JPEG/PNG, até 2048 px) e gravada em Documentos/formas3d — o
    /// projeto guarda o caminho relativo.
    /// Efeito de parte 3D já apontando para a parte `part` (0 = a 1ª); par do
    /// Android (EditorStore.addPartEffect). false = não entrou (avisa).
    @discardableResult
    func addPartEffect(_ key: String, part: Int) -> Bool {
        guard let id = primarySelection else { return false }
        commitPendingCommands()
        let fx = engine.addPartEffect(fxEffectTypeId(key), part: UInt32(max(0, part)), forLayer: id)
        refreshModel(force: true)
        if fx < 0 { toast = AureaText.t("fx3d_add_failed"); return false }
        return true
    }

    /// A imagem do "Trocar textura 3D": a mesma cópia reduzida da imagem das partes.
    func setEffectImage(_ id: Int64, effect: UInt32, url: URL) {
        setShapePartImage(id, part: 0, url: url, effect: effect)
    }

    /// `material`: 0.3.6 textura do MATERIAL do objeto 3D (Engine::set_material_texture_image).
    func applyShapePbr(_ id: Int64, files: [Int: URL], removed: Set<Int>, options: [Float],
                       finished: @escaping (Int32) -> Void) {
        guard !importingMedia, primarySelection == id else { finished(32); return }
        importingMedia = true
        operationMessage = AureaText.t("pbr_applying")
        let operation = beginProjectOperation()
        let project = projectGeneration
        let engine = self.engine
        mediaQueue.async { [weak self] in
            var updates = Dictionary(uniqueKeysWithValues: removed.map { (NSNumber(value: $0), "") })
            var created: [String] = []
            var result: Int32 = 0
            for (slot, url) in files {
                let scoped = url.startAccessingSecurityScopedResource()
                let path = saveShape3DImage(url, lossless: true)?.path
                if scoped { url.stopAccessingSecurityScopedResource() }
                guard let path else { result = 14; break }
                created.append(path)
                updates[NSNumber(value: slot)] = path
            }
            if result == 0 {
                result = engine.setShapePbr(id, updates: updates, options: options.map { NSNumber(value: $0) })
            }
            if result != 0 {
                for path in created { try? FileManager.default.removeItem(atPath: path) }
            }
            let code = result
            DispatchQueue.main.async {
                guard let self else { return }
                self.endProjectOperation(operation)
                self.importingMedia = false
                guard self.projectGeneration == project else { return }
                Shape3DState.shared.revision += 1
                self.refreshModel(force: true)
                finished(code)
            }
        }
    }

    func setShapePartImage(_ id: Int64, part: Int, url: URL, textTexture: Bool = false, effect: UInt32? = nil,
                           material: UInt32? = nil) {
        guard !importingMedia else { toast = AureaText.t("ios_importing_media"); return }
        importingMedia = true
        operationMessage = AureaText.t("ios_importing_media")
        let operation = beginProjectOperation()
        let project = projectGeneration
        let scoped = url.startAccessingSecurityScopedResource()
        let engine = self.engine
        mediaQueue.async { [weak self] in
            defer { if scoped { url.stopAccessingSecurityScopedResource() } }
            let path = saveShape3DImage(url)?.path
            let ok = path.map { file in
                if let effect { return engine.setEffectImage(file, effect: effect, forLayer: id) }
                if let material { return engine.setMaterialTextureImage(id, material: material, path: file) }
                return textTexture ? engine.setText3D(forLayer: id, property: "texturePath", stringValue: file, numberValue: 0)
                    : engine.setShape3DPartStyle(id, part: Int32(part), color: nil, image: file)
            } ?? false
            if !ok, let path { try? FileManager.default.removeItem(atPath: path) }
            DispatchQueue.main.async {
                guard let self else { return }
                self.endProjectOperation(operation)
                self.importingMedia = false
                guard self.projectGeneration == project else { return }
                if !ok { self.toast = AureaText.t("msg_nao_foi_possivel_importar_a_imagem") }
                Shape3DState.shared.revision += 1
                self.refreshModel(force: true)
            }
        }
    }
}

/// A imagem do aparelho reduzida a 2048 px em `formas3d/`: o projeto guarda o caminho.
fileprivate func saveShape3DImage(_ url: URL, lossless: Bool = false) -> (path: String, opaque: Bool)? {
    autoreleasepool {
        // ImageIO decodes directly at the requested size; Data + UIImage
        // decoded the full camera image before creating its 2048px copy.
        guard let image = decodeHomeThumbnail(path: url.path, maxPx: 2048) else { return nil }
        let info = image.cgImage?.alphaInfo ?? CGImageAlphaInfo.none
        let alpha = info != CGImageAlphaInfo.none && info != .noneSkipFirst && info != .noneSkipLast
        let png = lossless || alpha
        let bytes = png ? image.pngData() : image.jpegData(compressionQuality: 0.92)
        let dir = AureaPaths.documents.appendingPathComponent("formas3d", isDirectory: true)
        let file = dir.appendingPathComponent(UUID().uuidString + (png ? ".png" : ".jpg"))
        guard let bytes, (try? FileManager.default.createDirectory(at: dir, withIntermediateDirectories: true)) != nil,
              (try? bytes.write(to: file)) != nil else { return nil }
        return (file.path, !alpha)
    }
}

/// Classe de memória LOW no iOS: RAM física abaixo de 4608 MiB (o corte do
/// motor, DeviceCapabilities memory_tier). Caches de imagem da UI e o limiar
/// de pressão seguem a classe — o mesmo que DeviceMemoryClass no Android.
enum DeviceMemoryClass {
    static let lowTotalBytes: UInt64 = 4608 * 1024 * 1024
    static let low: Bool = ProcessInfo.processInfo.physicalMemory < lowTotalBytes
}

/// Interfaces do projeto (0.2.5). A Composição é a principal e o padrão.
enum AureaUiMode {
    static let composition: UInt32 = 0
    /// Edição (1.1.5): as camadas da Composição em faixas, cabeçote no meio e ferramentas embaixo.
    /// O 1 era a Edição antiga; o motor converte ao abrir o projeto.
    static let edit: UInt32 = 2
    /// AUREACUT: o cortador (trilha principal magnética e faixas; regras em EngineCut.cpp).
    static let cut: UInt32 = 3
}

// MARK: - Omega chrome (área 02): moldura do editor (EngineOmegaChrome.cpp)
// Par das funções do bloco "Omega chrome" do EditorStore.kt. Mesmo arquivo da
// classe: o relógio pendente do cabeçote (privado) fica ao alcance.
extension AureaModel {
    /// Trilha de grupos: os nomes das composições abertas, da principal até a atual.
    func compositionTrail() -> [String] { engine.compositionTrail() }

    /// Setas do transporte (referência): o começo, o último quadro, os
    /// marcadores e, com camada escolhida, o início, o fim e os keyframes dela.
    func stepTransportEdges(_ direction: Int) {
        guard let target = engine.transportNavigation(primarySelection ?? 0, compositionFrame: status.playhead,
                                                      direction: Int32(clamping: direction)) else { return }
        let frame = target.int64Value
        guard engine.seekTimelineEvent(frame) else { return }
        pendingPlayhead = frame
        pendingPlayheadUntil = ProcessInfo.processInfo.systemUptime + 2
        status.playhead = frame
        playheadClock.frame = frame
        if primarySelection != nil { refreshSelectedLayer() }
    }

    /// Barra inferior da seleção múltipla: 0 cortes, 1 todas depois do cabeçote, 2 todas antes.
    var multiTimeVariant: UInt32 {
        guard !editingSelection.isEmpty else { return 0 }
        return engine.multiTimeActions(editingSelection.map { NSNumber(value: $0) }, frame: status.playhead)
    }

    /// Estende o início (ou o fim) das escolhidas destravadas até o cabeçote, num passo de desfazer.
    func extendSelectionToPlayhead(start: Bool) {
        let targets = editingLayers.filter { editingSelection.contains($0.id) && !$0.locked }.map(\.id)
        guard !targets.isEmpty else { return }
        if status.playing != 0 { playPause() }
        beginGesture(start ? "estender inicio" : "estender fim")
        for id in targets { _ = engine.editClipTime(id, operation: start ? 8 : 9, amount: status.playhead, previous: 0, next: 0) }
        endGesture()
        refreshModel(force: true)
    }

    /// "Copiar camada (com estilo)": com UMA escolhida, o estilo dela também vai para colar estilo.
    func copyLayersWithStyle() {
        let ids = editingLayers.filter { editingSelection.contains($0.id) }.map { NSNumber(value: $0.id) }
        guard !ids.isEmpty else { return }
        if ids.count == 1 { engine.copyStyle(ids[0].int64Value) }
        engine.copyLayers(ids)
        toast = ids.count == 1 ? AureaText.t("msg_camada_copiada") : AureaText.t("msg_camadas_copiadas", String(ids.count))
    }

    /// As partes do estilo copiado (bits de `Engine::Style*`; 0 = nada).
    var copiedStyleParts: UInt32 { engine.copiedStyleParts() }

    func pasteCopiedLayers() {
        if let group = groupInnerSelection?.group {
            inlineCreatedAfter = (group, Set((groupInnerRows[group] ?? []).map { $0.layer.id }))
        }
        engine.pasteLayers(status.playhead)
        refreshModel(force: true)
        inlineCreatedAfter = nil
    }

    /// Cola só as partes pedidas do estilo copiado (um passo de desfazer).
    func pasteStyleParts(_ parts: UInt32) {
        let ids = editingLayers.filter { editingSelection.contains($0.id) }.map { NSNumber(value: $0.id) }
        guard !ids.isEmpty, parts != 0 else { return }
        if status.playing != 0 { playPause() }
        let n = engine.pasteStyleParts(ids, parts: parts)
        refreshModel(force: true)
        if n > 0 { toast = AureaText.t("msg_estilo_colado") }
    }

    /// Modos de visão da prévia: 0 normal, 1 só as escolhidas, 2 escolhidas a 50 %; pixels reais. Nunca no export.
    func setPreviewView(mode: UInt32, pixel: Bool) {
        let ids = mode != 0 ? selection.map { NSNumber(value: $0) } : []
        engine.setPreviewView(mode, ids: ids, pixel: pixel)
    }

    /// A cor em volta da composição na prévia: a do fundo do editor (visual do AUREA) ou a de fábrica.
    func syncPreviewSurround() {
        guard AureaSkin.on && !usesStudio else { engine.setPreviewSurround(-1); return }
        var r: CGFloat = 0, g: CGFloat = 0, b: CGFloat = 0, a: CGFloat = 1
        UIColor(AureaColors.editorCanvas).getRed(&r, green: &g, blue: &b, alpha: &a)
        let red = Int32((r * 255).rounded()), green = Int32((g * 255).rounded()), blue = Int32((b * 255).rounded())
        engine.setPreviewSurround((red << 16) | (green << 8) | blue)
    }
}

// =============================================================================
//  18/11/2026: o export de vídeo continua com o app em segundo plano (iOS 26+,
//  BGContinuedProcessingTask). O pedido é feito quando o export começa (com o
//  app na frente, como o sistema exige); o sistema mostra o progresso e pode
//  encerrar o tempo (expirationHandler → a pausa com checkpoint de sempre).
//  A GPU em segundo plano só vem com o recurso `.gpu` — que exige o
//  entitlement com.apple.developer.background-tasks.continued-processing.gpu
//  no App ID. Sem a GPU, o render não roda fora de cena e o comportamento é o
//  anterior (pausa ao sair, continua do último GOP ao voltar).
//  Info.plist: BGTaskSchedulerPermittedIdentifiers com "<bundle>.export.*".
// =============================================================================
@MainActor
final class ExportBackgroundRun {
    /// Chamado (na main) quando o sistema encerra o tempo em segundo plano.
    var onExpire: (() -> Void)?
    private var running: AnyObject?
    private var gpuGranted = false
    private var lastPercent: Int64 = -1

    /// O export pode seguir fora de cena: a tarefa começou e tem GPU.
    var keepsRunningInBackground: Bool { running != nil && gpuGranted }

    /// O identificador FIXO que o Info.plist permite (BGTaskSchedulerPermittedIdentifiers:
    /// "$(PRODUCT_BUNDLE_IDENTIFIER).export.video"). Registrar um identificador
    /// fora da lista derruba o app; registrar o mesmo duas vezes também — por
    /// isso um registro só por processo, e o handler acha a instância atual.
    private static var registeredIdentifier: String?
    private static weak var current: ExportBackgroundRun?
    private var title = ""

    func begin(title: String) {
#if compiler(>=6.2) && canImport(BackgroundTasks)
        // The iPad app runs as a normal desktop process on Apple silicon.
        // It doesn't need the iOS/iPadOS continued-processing scheduler.
        guard !ProcessInfo.processInfo.isiOSAppOnMac, #available(iOS 26.0, *) else { return }
        guard running == nil, let bundle = Bundle.main.bundleIdentifier else { return }
        let identifier = bundle + ".export.video"
        let permitted = (Bundle.main.object(forInfoDictionaryKey: "BGTaskSchedulerPermittedIdentifiers") as? [String]) ?? []
        guard permitted.contains(identifier) else { return }
        self.title = title
        Self.current = self
        if Self.registeredIdentifier != identifier {
            let registered = BGTaskScheduler.shared.register(forTaskWithIdentifier: identifier, using: nil) { task in
                guard let task = task as? BGContinuedProcessingTask else {
                    task.setTaskCompleted(success: false)
                    return
                }
                DispatchQueue.main.async {
                    guard let run = ExportBackgroundRun.current else { task.setTaskCompleted(success: false); return }
                    run.running = task
                    run.lastPercent = -1
                    task.progress.totalUnitCount = 100
                    task.expirationHandler = {
                        DispatchQueue.main.async {
                            guard let run = ExportBackgroundRun.current else { return }
                            run.running = nil
                            run.onExpire?()
                            run.onExpire = nil
                        }
                    }
                }
            }
            guard registered else { NSLog("AureaExport: continued processing task not registered"); return }
            Self.registeredIdentifier = identifier
        }
        let request = BGContinuedProcessingTaskRequest(identifier: identifier, title: title, subtitle: "0%")
        request.strategy = .fail
        gpuGranted = BGTaskScheduler.supportedResources.contains(.gpu)
        if gpuGranted { request.requiredResources = .gpu }
        do {
            try BGTaskScheduler.shared.submit(request)
        } catch {
            gpuGranted = false
            NSLog("AureaExport: continued processing task refused: %@", String(describing: error))
        }
#else
        _ = title
#endif
    }

    func update(done: Int64, total: Int64) {
#if compiler(>=6.2) && canImport(BackgroundTasks)
        guard #available(iOS 26.0, *), let task = running as? BGContinuedProcessingTask, total > 0 else { return }
        let percent = max(0, min(100, done * 100 / total))
        guard percent != lastPercent else { return }
        lastPercent = percent
        task.progress.completedUnitCount = percent
        task.updateTitle(title, subtitle: "\(percent)%")
#else
        _ = (done, total)
#endif
    }

    func end(success: Bool) {
#if compiler(>=6.2) && canImport(BackgroundTasks)
        if #available(iOS 26.0, *), let task = running as? BGContinuedProcessingTask {
            task.setTaskCompleted(success: success)
        }
#else
        _ = success
#endif
        running = nil
        gpuGranted = false
        onExpire = nil
    }
}
