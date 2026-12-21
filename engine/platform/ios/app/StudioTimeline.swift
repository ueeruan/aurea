import SwiftUI
import UIKit

// =============================================================================
//  AS FAIXAS DO ESTÚDIO (1.1.5), par do StudioTimeline.kt. Cada faixa é uma linha
//  do motor (`trackId`), da frente para o fundo, com uma ou mais camadas lado a
//  lado. O cabeçote fica parado no meio e o conteúdo desliza embaixo dele.
//
//  Arrastar rola; pinça aproxima; toque escolhe. Só a camada escolhida tem alças
//  (aparar) e keyframes que respondem; segurar uma camada a move no tempo e entre
//  faixas; a alça da direita reordena a faixa. As regras são do motor.
// =============================================================================

extension Font {
    /// Itálico da Edição: a Roboto do app só tem o corte reto, a do sistema tem o itálico de verdade.
    static func studioItalic(_ size: CGFloat, _ weight: Font.Weight) -> Font { .system(size: size, weight: weight).italic() }
}

enum StudioDim {
    static let rulerH: CGFloat = 46
    static let rulerSingleH: CGFloat = 36
    static let rowH: CGFloat = 36
    static let pitch: CGFloat = 40
    static let eyeW: CGFloat = 38
    static let handleW: CGFloat = 40
    static let radius: CGFloat = 8
    static let edge: CGFloat = 14
}

/// Uma faixa: as camadas que dividem a mesma linha, em ordem de tempo.
struct StudioRow: Identifiable {
    let id: String
    let clips: [LayerItem]
    /// A posição da camada da frente (0 = a primeira da lista do motor).
    let frontIndex: Int
    let front: LayerItem

    var visible: Bool { clips.contains { $0.visible } }
    var audio: Bool { front.kind == 3 }
    func has(_ layer: Int64) -> Bool { clips.contains { $0.id == layer } }

    /// Alguma OUTRA camada da faixa ocupa [start, end)? Devolve a primeira.
    func overlap(_ layer: Int64, start: Int32, end: Int32) -> LayerItem? {
        clips.first { $0.id != layer && $0.startFrame < end && $0.endFrame > start }
    }

    /// As faixas, da frente para o fundo; as de som vêm depois das visuais.
    /// Linha 0 (projeto antigo): a camada é a própria faixa.
    static func make(_ layers: [LayerItem]) -> [StudioRow] {
        var order: [String] = []
        var groups: [String: [Int]] = [:]
        for (index, layer) in layers.enumerated() {
            let key: String = layer.trackId != 0 ? "t\(layer.trackId)" : "l\(layer.id)"
            if groups[key] == nil { order.append(key) }
            groups[key, default: []].append(index)
        }
        var rows: [StudioRow] = []
        for key in order {
            guard let indices = groups[key], let first = indices.first else { continue }
            let clips: [LayerItem] = indices.map { layers[$0] }.sorted { $0.startFrame < $1.startFrame }
            rows.append(StudioRow(id: key, clips: clips, frontIndex: first, front: layers[first]))
        }
        // A lista já sai na ordem da frente; separar por tipo mantém essa ordem.
        return rows.filter { !$0.audio } + rows.filter { $0.audio }
    }

    /// Os índices das faixas do mesmo tipo (visual ou som): uma camada só anda entre elas.
    static func span(_ rows: [StudioRow], audio: Bool) -> Range<Int> {
        let visual = rows.filter { !$0.audio }.count
        return audio ? visual..<rows.count : 0..<visual
    }
}

/// Os keyframes que a faixa mostra, em ordem de tempo. Aparar um clipe com curva
/// de velocidade faz o motor trocá-la por um tempo quadro a quadro: esses pontos
/// não são do usuário e ficam de fora.
@MainActor final class StudioKeyCache {
    private var entries: [Int64: (source: [KeyframeItem], shown: [KeyframeItem])] = [:]

    func get(_ layer: Int64, _ keys: [KeyframeItem]?) -> [KeyframeItem] {
        guard let keys, !keys.isEmpty else { return [] }
        if let hit = entries[layer], hit.source == keys { return hit.shown }
        if entries.count > 256 { entries.removeAll() }
        let shown = Self.visible(keys)
        entries[layer] = (keys, shown)
        return shown
    }

    static func visible(_ keys: [KeyframeItem]) -> [KeyframeItem] {
        let remap: [Int32] = keys.filter { $0.property == 30 }.map { $0.time }
        var baked = false
        if remap.count > 8, let first = remap.min(), let last = remap.max() {
            baked = Int(last) - Int(first) < remap.count * 2
        }
        return keys.filter { $0.timelineVisible && !(baked && $0.property == 30) }.sorted { $0.time < $1.time }
    }
}

// =============================================================================
// Ações nas faixas (as mesmas contas do Android)
// =============================================================================

@MainActor enum StudioOps {
    /// Sobe ou desce uma camada: sozinha na faixa, a faixa troca de lugar com a
    /// vizinha; numa faixa dividida, ela sai para uma faixa própria desse lado.
    static func shift(_ model: AureaModel, layer: Int64, up: Bool) {
        let all = StudioRow.make(model.layers)
        guard let own = all.first(where: { $0.has(layer) }) else { return }
        let rows = Array(all[StudioRow.span(all, audio: own.audio)])
        guard let index = rows.firstIndex(where: { $0.has(layer) }) else { return }
        let alone = rows[index].clips.count == 1
        func row(_ i: Int) -> StudioRow? { rows.indices.contains(i) ? rows[i] : nil }
        let anchor: StudioRow?
        if up && alone {
            guard let above = row(index - 1) else { return }
            anchor = above
        } else if up {
            anchor = rows[index]
        } else if alone {
            guard index < rows.count - 1 else { return }
            anchor = row(index + 2)
        } else {
            anchor = row(index + 1)
        }
        let target: Int64 = anchor?.clips.first { $0.id != layer }?.id ?? 0
        model.moveLayerToRow(layer, anchor: target, mode: 0)
    }

    /// Leva a faixa inteira para logo acima de `before` (nulo = fundo), num passo de desfazer.
    static func moveRow(_ model: AureaModel, _ row: StudioRow, before: StudioRow?) {
        guard before?.id != row.id, let lead = row.clips.first else { return }
        model.beginGesture("mover faixa")
        // A 1ª camada abre a faixa no lugar novo; as outras entram nela (não se sobrepõem no tempo).
        if model.moveLayerToRow(lead.id, anchor: before?.front.id ?? 0, mode: 0) {
            for clip in row.clips.dropFirst() { model.moveLayerToRow(clip.id, anchor: lead.id, mode: 1) }
        }
        model.endGesture()
    }

    /// Se a camada caiu em cima da vizinha da mesma faixa, ganha uma faixa própria logo acima.
    static func separate(_ model: AureaModel, _ layer: Int64, start: Int32, end: Int32) {
        guard let row = StudioRow.make(model.layers).first(where: { $0.has(layer) }),
              let other = row.overlap(layer, start: start, end: end) else { return }
        model.moveLayerToRow(layer, anchor: other.id, mode: 0)
    }

    /// Leva a camada para começar em `start`.
    static func moveTo(_ model: AureaModel, _ layer: LayerItem, start: Int32) {
        let delta = start - layer.startFrame
        guard delta != 0 else { return }
        model.beginGesture("mover")
        model.moveLayers([layer.id], deltaFrames: Int(delta))
        separate(model, layer.id, start: start, end: layer.endFrame + delta)
        model.endGesture()
    }
}

// =============================================================================
// A vista
// =============================================================================

private enum StudioDragKind { case trimIn, trimOut, move, keys, row }

private struct StudioDrag {
    let kind: StudioDragKind
    let clip: LayerItem
    let row: Int
    let keys: [KeyframeItem]
    let grabFrame: CGFloat
    let snap: EditSnapTargets?
    let startScroll: CGFloat
    var pointer: CGPoint
    var delta: Int32 = 0
    var snapped: Int32 = -1
    /// Faixa de destino (uma antes da primeira do tipo = acima dela; uma depois da última = abaixo).
    var target: Int
    var trims: Bool { kind == .trimIn || kind == .trimOut }
}

private struct StudioMarker: Equatable {
    let frame: Int64
    let color: UInt32
}

/// `single`: só a faixa da camada escolhida (com um painel aberto embaixo).
struct StudioTimeline: View {
    @EnvironmentObject private var model: AureaModel
    let single: Bool
    var bottomInset: CGFloat = 0
    var onMusic: (() -> Void)? = nil

    var body: some View {
        let all = StudioRow.make(model.layers)
        let primary = model.primarySelection ?? 0
        let rows: [StudioRow] = single ? all.filter { $0.has(primary) } : all
        // A faixa "Adicionar música" fica no fim enquanto o projeto não tem som próprio.
        let noSound: Bool = !model.layers.contains { $0.kind == 3 }
        let music: (() -> Void)? = !single && !all.isEmpty && noSound ? onMusic : nil
        ZStack {
            StudioLanes(clock: model.playheadClock, rows: rows, single: single, bottomInset: bottomInset, onMusic: music)
            if all.isEmpty {
                Text(AureaText.t("studio_empty")).font(.aurea(size: 13)).foregroundColor(AureaColors.muted)
                    .allowsHitTesting(false)
            }
        }
        .background(AureaColors.editorCanvas)
        .clipped()
        .keepLtr()
        .accessibilityElement(children: .contain)
        .accessibilityLabel(AureaText.t("studio_timeline"))
        .accessibilityIdentifier("studio.timeline")
    }
}

/// 1.2.4 (Discord, itens 10 e 11): zoom e rolagem da timeline inteira da Edição por projeto.
/// Ao abrir um painel a faixa entra no lugar e a timeline inteira é recriada ao fechar; antes
/// ela voltava no topo e no zoom padrão. Par do `StudioTimelineMemory` do Android.
@MainActor
enum StudioTimelineMemory {
    static var state: [String: (pxPerSecond: CGFloat, scrollY: CGFloat)] = [:]
}

private struct StudioLanes: View {
    private enum Touch { case idle, waiting, scrub, drag, ignored }

    @EnvironmentObject private var model: AureaModel
    let clock: PlayheadClock
    let rows: [StudioRow]
    let single: Bool
    let bottomInset: CGFloat
    let onMusic: (() -> Void)?

    @State private var width: CGFloat = 0
    @State private var height: CGFloat = 0
    @State private var pxPerSecond: CGFloat = 79
    @State private var zoomStart: CGFloat?
    @State private var scrollFrames: CGFloat = 0
    @State private var scrollY: CGFloat = 0
    @State private var drag: StudioDrag?
    @State private var touch = Touch.idle
    @State private var touchStart: CGPoint = .zero
    @State private var touchLast: CGPoint = .zero
    @State private var scrubbing = false
    @State private var longPress: DispatchWorkItem?
    @State private var edgeScroll: Task<Void, Never>?
    @State private var markers: [StudioMarker] = []
    @State private var thumbs = TimelineThumbStrip()
    @State private var waves = EditWaveCache()
    @State private var keyCache = StudioKeyCache()
    @GestureState private var touching = false

    private let slop: CGFloat = 6
    private var fps: CGFloat { CGFloat(max(model.compositionFps, 1)) }
    private var px: CGFloat { pxPerSecond / fps }
    private var rulerH: CGFloat { single ? StudioDim.rulerSingleH : StudioDim.rulerH }
    private var center: CGFloat { width / 2 }
    private var duration: CGFloat { CGFloat(max(0, model.compositionDuration)) }
    private var contentBottom: CGFloat {
        let lines: Int = rows.count + (onMusic != nil ? 1 : 0)
        return rulerH + CGFloat(lines) * StudioDim.pitch + bottomInset
    }

    /// 1.2.4: a chave do projeto na memória (a mesma da `TimelineView`).
    private var memoryKey: String { model.projectURL?.path ?? model.projectName }
    /// 1.2.4: só a timeline inteira guarda zoom e rolagem (a faixa de um painel não).
    private func rememberView() {
        guard !single else { return }
        StudioTimelineMemory.state[memoryKey] = (pxPerSecond, max(0, scrollY))
    }

    private func frameAt(_ x: CGFloat) -> CGFloat { scrollFrames + (x - center) / px }
    private func rowAt(_ y: CGFloat) -> Int { Int(((y - rulerH + scrollY) / StudioDim.pitch).rounded(.down)) }
    private func clampX() { scrollFrames = min(max(0, scrollFrames), duration) }
    private func clampY() { scrollY = min(max(0, scrollY), max(0, contentBottom - height)) }

    var body: some View {
        GeometryReader { geometry in
            let size = geometry.size
            ZStack(alignment: .topLeading) {
                StudioCanvas(clock: clock, rows: rows, drag: drag, markers: markers, px: px, scroll: scrollFrames, scrollY: scrollY,
                             rulerH: rulerH, handleW: single ? 0 : StudioDim.handleW, fps: fps, music: onMusic != nil,
                             thumbs: thumbs, waves: waves, keyCache: keyCache, onFrame: follow)
                    .frame(width: size.width, height: size.height)
                    .contentShape(Rectangle())
                    .gesture(touchGesture)
                    .simultaneousGesture(zoomGesture)
                // Rolando, o olho some por baixo da régua, como a faixa dele.
                rowTargets(size)
                    .frame(width: size.width, height: max(0, size.height - rulerH), alignment: .topLeading)
                    .clipped()
                    .offset(y: rulerH)
            }
            .onAppear {
                width = size.width; height = size.height
                // 1.2.4 (Discord, itens 10 e 11): a timeline inteira volta (o painel fechou)
                // com o zoom e a rolagem do projeto, não no topo nem no zoom padrão.
                if !single, let saved = StudioTimelineMemory.state[memoryKey] { pxPerSecond = saved.pxPerSecond; scrollY = saved.scrollY; clampY() }
                scrollFrames = CGFloat(clock.frame); clampX(); reloadMarkers(); reveal()
            }
            .onChange(of: size) { next in width = next.width; height = next.height; clampX(); clampY(); reveal() }
        }
        .onDisappear(perform: cancelTouch)
        .onChange(of: model.primarySelection) { _ in reveal() }
        .onChange(of: pxPerSecond) { _ in rememberView() }
        .onChange(of: scrollY) { _ in rememberView() }
        .onChange(of: rows.count) { _ in clampY(); reveal() }
        .onChange(of: bottomInset) { _ in clampY(); reveal() }
        .onChange(of: model.compositionDuration) { _ in if drag == nil { clampX() } }
        .onChange(of: model.markerFrames) { _ in reloadMarkers() }
        .onChange(of: model.status.modelRevision) { _ in reloadMarkers() }
        .onChange(of: touching) { down in
            // O fim normal passa pelo `onEnded`; aqui só o toque que o sistema cancelou.
            if !down { DispatchQueue.main.async { if !touching { cancelTouch() } } }
        }
        .accessibilityScrollAction { edge in scrollByAccessibility(edge) }
    }

    /// Reprodução e arrasto usam o mesmo quadro embaixo da linha do meio.
    private func follow(_ frame: Int64) {
        guard drag == nil, touch != .scrub, zoomStart == nil else { return }
        scrollFrames = CGFloat(frame)
        clampX()
    }

    private func reloadMarkers() {
        let raw = model.engine.markers()
        var next: [StudioMarker] = []
        var i = 0
        while i + 2 < raw.count {
            next.append(StudioMarker(frame: raw[i].int64Value, color: raw[i + 1].uint32Value))
            i += 3
        }
        if next != markers { markers = next }
    }

    /// A camada escolhida rola para dentro da vista, acima da barra de edição rápida.
    private func reveal() {
        guard height > 0, drag == nil, let primary = model.primarySelection,
              let index = rows.firstIndex(where: { $0.has(primary) }) else { return }
        let top: CGFloat = CGFloat(index) * StudioDim.pitch - scrollY
        let room: CGFloat = height - rulerH - bottomInset
        if top < 0 { scrollY += top } else if top + StudioDim.pitch > room { scrollY += top + StudioDim.pitch - room }
        clampY()
    }

    private func scrollByAccessibility(_ edge: Edge) {
        if edge == .top || edge == .bottom {
            let distance: CGFloat = max(StudioDim.pitch, height - rulerH - StudioDim.pitch)
            scrollY += edge == .bottom ? distance : -distance
            clampY()
            return
        }
        let distance: CGFloat = max(1, width / px * 0.8)
        model.pause()
        scrollFrames += edge == .trailing ? distance : -distance
        clampX()
        model.seek(toFrame: Int64(scrollFrames.rounded()))
    }

    // --- O que responde ao leitor de tela, e o olho --------------------------

    private func rowTargets(_ size: CGSize) -> some View {
        let first: Int = max(0, Int((scrollY / StudioDim.pitch).rounded(.down)))
        let last: Int = min(rows.count, Int(((scrollY + size.height - rulerH) / StudioDim.pitch).rounded(.down)) + 1)
        let visible: [Int] = first < last ? Array(first..<last) : []
        return ZStack(alignment: .topLeading) {
            Color.clear.allowsHitTesting(false)
            ForEach(visible, id: \.self) { index in
                let top: CGFloat = CGFloat(index) * StudioDim.pitch - scrollY
                ForEach(rows[index].clips) { clip in clipTarget(clip, row: index, top: top) }
                eye(rows[index], index: index).offset(y: top)
            }
        }
    }

    private func eye(_ row: StudioRow, index: Int) -> some View {
        let shown = row.visible
        return Button {
            model.beginGesture("olho da faixa")
            model.mutate { core in for clip in row.clips { core.setLayer(clip.id, visible: !shown) } }
            model.endGesture()
        } label: {
            EditToolIcon(icon: shown ? .eye : .eyeOff, color: shown ? AureaColors.muted : AureaColors.disabled, size: 18)
                .frame(width: StudioDim.eyeW, height: StudioDim.rowH)
                .background(StudioEyeShape().fill(AureaColors.editorRowPill))
                .contentShape(Rectangle())
        }
        .buttonStyle(AureaPressStyle(shrink: 0.9))
        .accessibilityLabel(AureaText.t("studio_visible", row.front.name))
        .accessibilityAddTraits(shown ? [.isButton, .isSelected] : .isButton)
        .accessibilityIdentifier("studio.row.\(index).eye")
    }

    /// A camada para o leitor de tela e os testes; o toque de verdade é do Canvas.
    @ViewBuilder private func clipTarget(_ clip: LayerItem, row: Int, top: CGFloat) -> some View {
        let left: CGFloat = max(0, center + (CGFloat(clip.startFrame) - scrollFrames) * px)
        let right: CGFloat = min(width, center + (CGFloat(clip.endFrame) - scrollFrames) * px)
        if right - left >= 1 {
            let picked = model.selection.contains(clip.id)
            Color.clear
                .frame(width: right - left, height: StudioDim.rowH)
                .offset(x: left, y: top)
                .allowsHitTesting(false)
                .accessibilityElement()
                .accessibilityLabel(clip.name)
                .accessibilityAddTraits(picked ? [.isButton, .isSelected] : .isButton)
                .accessibilityAction {
                    if model.timelineLayerSelectMode { model.toggleTimelineLayerPick(clip.id) } else { model.select(layerId: clip.id) }
                }
                .accessibilityIdentifier("studio.clip.\(row)")
        }
    }

    // --- Toque ---------------------------------------------------------------

    private var touchGesture: some Gesture {
        DragGesture(minimumDistance: 0)
            .updating($touching) { _, state, _ in state = true }
            .onChanged { value in
                if touch == .idle { touchBegan(value.startLocation) }
                touchMoved(value.location)
            }
            .onEnded { value in touchEnded(value.location) }
    }

    private var zoomGesture: some Gesture {
        MagnificationGesture()
            .onChanged { scale in
                // Um arrasto em curso (aparar, mover) continua com um dedo.
                guard drag == nil else { return }
                if zoomStart == nil {
                    zoomStart = pxPerSecond
                    longPress?.cancel(); longPress = nil
                    if touch != .idle { touch = .ignored }
                }
                let next: CGFloat = (zoomStart ?? pxPerSecond) * scale
                pxPerSecond = min(max(next, 0.15 * fps), 40 * fps)
            }
            .onEnded { _ in zoomStart = nil }
    }

    private func touchBegan(_ start: CGPoint) {
        touch = zoomStart == nil ? .waiting : .ignored
        touchStart = start
        touchLast = start
        guard touch == .waiting else { return }
        let work = DispatchWorkItem { if touch == .waiting { begin(held: true) } }
        longPress = work
        DispatchQueue.main.asyncAfter(deadline: .now() + 0.4, execute: work)
    }

    private func touchMoved(_ location: CGPoint) {
        if touch == .waiting {
            guard hypot(location.x - touchStart.x, location.y - touchStart.y) > slop else { return }
            begin(held: false)
        }
        if touch == .scrub {
            scrollFrames -= (location.x - touchLast.x) / px
            clampX()
            scrub()
            if !single { scrollY -= location.y - touchLast.y; clampY() }
        } else if touch == .drag, var current = drag {
            current.pointer = location
            update(&current)
            drag = current
        }
        touchLast = location
    }

    private func touchEnded(_ location: CGPoint) {
        let ended = touch
        if ended == .waiting {
            finishTouch()
            if zoomStart == nil && !isHandle(touchStart) { tap(touchStart) }
            return
        }
        if ended == .drag, var current = drag {
            current.pointer = location
            update(&current)
            commit(current)
            finishDrag(current)
        }
        finishTouch()
    }

    private func finishTouch() {
        longPress?.cancel(); longPress = nil
        if scrubbing {
            scrubbing = false
            model.engine.run { $0.scrubEnd() }
            model.optimisticPlayhead(clock.frame)
        }
        touch = .idle
    }

    /// O sistema cancelou o toque (ou a tela saiu): nada do arrasto é gravado.
    private func cancelTouch() {
        guard touch != .idle || drag != nil else { return }
        if let current = drag { finishDrag(current) }
        finishTouch()
    }

    private func finishDrag(_ current: StudioDrag) {
        edgeScroll?.cancel(); edgeScroll = nil
        drag = nil
        if current.trims { model.endGesture() }
        clampX()
        if scrollFrames != current.startScroll { model.seek(toFrame: Int64(scrollFrames.rounded())) }
        else { scrollFrames = CGFloat(clock.frame) }
    }

    private func scrub() {
        let target = Int64(scrollFrames.rounded())
        guard target != clock.frame else { return }
        if !scrubbing {
            model.engine.run { $0.scrubBegin() }
            scrubbing = true
        }
        model.timelineScrub(target)
    }

    private func isHandle(_ p: CGPoint) -> Bool {
        !single && p.y >= rulerH && p.x > width - StudioDim.handleW && rows.indices.contains(rowAt(p.y))
    }

    private func clipAt(_ p: CGPoint) -> (row: Int, clip: LayerItem)? {
        guard p.y >= rulerH else { return nil }
        let index = rowAt(p.y)
        guard rows.indices.contains(index) else { return nil }
        let frame = frameAt(p.x)
        let reach: CGFloat = StudioDim.edge / px
        let clips = rows[index].clips
        if let main = clips.first(where: { $0.id == model.primarySelection }),
           frame >= CGFloat(main.startFrame) - reach, frame <= CGFloat(main.endFrame) + reach { return (index, main) }
        guard let under = clips.first(where: { frame >= CGFloat($0.startFrame) && frame < CGFloat($0.endFrame) }) else { return nil }
        return (index, under)
    }

    private func knob(_ clip: LayerItem, _ x: CGFloat) -> StudioDragKind? {
        guard clip.id == model.primarySelection, !model.timelineLayerSelectMode else { return nil }
        let left: CGFloat = center + (CGFloat(clip.startFrame) - scrollFrames) * px
        let right: CGFloat = center + (CGFloat(clip.endFrame) - scrollFrames) * px
        let inside: CGFloat = min(StudioDim.edge, (right - left) / 4)
        if x <= left + inside { return .trimIn }
        return x >= right - inside ? .trimOut : nil
    }

    /// O quadro da composição em que o keyframe aparece.
    private func keyFrame(_ key: KeyframeItem, _ clip: LayerItem) -> Int32 { key.time + clip.startFrame - clip.offsetFrames }

    private func keysAt(_ clip: LayerItem, _ x: CGFloat) -> [KeyframeItem] {
        guard clip.id == model.primarySelection else { return [] }
        let keys = keyCache.get(clip.id, model.keyframes[clip.id])
        let frame = frameAt(x)
        var near: KeyframeItem?
        var best = CGFloat.infinity
        for key in keys {
            let distance: CGFloat = abs(CGFloat(keyFrame(key, clip)) - frame)
            if distance < best { best = distance; near = key }
        }
        guard let near, best * px <= StudioDim.edge * 0.8 else { return [] }
        return keys.filter { $0.time == near.time }
    }

    private func markerNear(_ x: CGFloat) -> Int64? {
        let frame = frameAt(x)
        let near = markers.map { $0.frame }.min { abs(CGFloat($0) - frame) < abs(CGFloat($1) - frame) }
        guard let near, abs(CGFloat(near) - frame) * px < StudioDim.edge else { return nil }
        return near
    }

    private func snaps(_ clip: LayerItem) -> EditSnapTargets? {
        guard model.snapping else { return nil }
        var out: [Int32] = [Int32(clamping: clock.frame), 0]
        for marker in markers { out.append(Int32(clamping: marker.frame)) }
        for layer in model.layers where layer.id != clip.id { out.append(layer.startFrame); out.append(layer.endFrame) }
        return EditSnapTargets(out)
    }

    /// O toque virou gesto: passou da folga ou ficou parado (`held`).
    private func begin(held: Bool) {
        longPress?.cancel(); longPress = nil
        let p = touchStart
        let hit = clipAt(p)
        if isHandle(p) {
            let index = rowAt(p.y)
            start(.row, row: index, clip: rows[index].front, held: held)
        } else if let hit, let kind = knob(hit.clip, p.x) {
            start(kind, row: hit.row, clip: hit.clip, held: held)
        } else if held, let hit {
            let keys = keysAt(hit.clip, p.x)
            start(keys.isEmpty ? .move : .keys, row: hit.row, clip: hit.clip, keys: keys, held: true)
            if drag != nil && !model.selection.contains(hit.clip.id) { model.select(layerId: hit.clip.id) }
        } else if held, p.y < rulerH, let marker = markerNear(p.x) {
            UIImpactFeedbackGenerator(style: .medium).impactOccurred()
            touch = .ignored
            model.openMarkerEditor(marker)
            return
        }
        if drag == nil {
            if model.status.playing != 0 { model.pause() }
            touch = .scrub
        }
    }

    private func start(_ kind: StudioDragKind, row: Int, clip: LayerItem, keys: [KeyframeItem] = [], held: Bool) {
        if held || clip.locked { UIImpactFeedbackGenerator(style: .medium).impactOccurred() }
        if clip.locked { return }
        if model.status.playing != 0 { model.pause() }
        let began = StudioDrag(kind: kind, clip: clip, row: row, keys: keys, grabFrame: frameAt(touchStart.x),
                               snap: kind == .row ? nil : snaps(clip), startScroll: scrollFrames, pointer: touchStart, target: row)
        if began.trims { model.beginGesture("aparar") }
        drag = began
        touch = .drag
        if kind != .row { startEdgeScroll() }
    }

    /// Dedo perto da borda: o tempo continua andando sozinho.
    private func startEdgeScroll() {
        edgeScroll?.cancel()
        edgeScroll = Task { @MainActor in
            while !Task.isCancelled {
                try? await Task.sleep(nanoseconds: 16_000_000)
                guard !Task.isCancelled, var current = drag else { return }
                let zone: CGFloat = 44
                let x = current.pointer.x
                var push: CGFloat = 0
                if x < zone { push = (x - zone) / zone } else if x > width - zone { push = (x - width + zone) / zone }
                if push == 0 { continue }
                scrollFrames = max(0, scrollFrames + min(max(push, -1), 1) * 9 / px)
                update(&current)
                drag = current
            }
        }
    }

    /// Reposiciona o arrasto pelo dedo (também quando a faixa rola sozinha na borda).
    private func update(_ current: inout StudioDrag) {
        let clip = current.clip
        let span = StudioRow.span(rows, audio: clip.kind == 3)
        if current.kind == .row {
            let line = Int(((current.pointer.y - rulerH + scrollY) / StudioDim.pitch).rounded())
            current.target = min(max(line, span.lowerBound), span.upperBound)
            return
        }
        let raw = Int32((frameAt(current.pointer.x) - current.grabFrame).rounded())
        var delta = raw
        var snapped: Int32 = -1
        if let targets = current.snap {
            let reach: CGFloat = 9 / px
            let anchors: [Int32]
            switch current.kind {
            case .trimIn: anchors = [clip.startFrame]
            case .trimOut: anchors = [clip.endFrame]
            case .keys: anchors = current.keys.first.map { [keyFrame($0, clip)] } ?? []
            default: anchors = [clip.startFrame, clip.endFrame]
            }
            for anchor in anchors {
                let hit = targets.closest(anchor + raw, reach: reach)
                if hit != anchor + raw { delta = hit - anchor; snapped = hit; break }
            }
        }
        if current.kind == .move {
            delta = max(delta, -clip.startFrame)
            current.target = min(max(rowAt(current.pointer.y), span.lowerBound - 1), span.upperBound)
        }
        if snapped >= 0 && snapped != current.snapped { UISelectionFeedbackGenerator().selectionChanged() }
        current.snapped = snapped
        guard delta != current.delta else { return }
        current.delta = delta
        // Aparar vai ao motor a cada passo: quem limita (mídia, vizinhos) é ele.
        if current.kind == .trimIn { model.trimStart(clip.id, at: Int64(max(0, clip.startFrame + delta))) }
        if current.kind == .trimOut { model.trimEnd(clip.id, at: Int64(clip.endFrame + delta)) }
    }

    private func commit(_ current: StudioDrag) {
        let clip = current.clip
        switch current.kind {
        case .trimIn, .trimOut: break
        case .keys:
            guard current.delta != 0 else { return }
            let picked = TimelineKeySelection(layer: clip.id).toggledGroup(current.keys)
            _ = model.engine.keyframeSelection(clip.id, references: picked.references(on: clip.id), action: 1, delta: current.delta)
            model.clearTimelineKeySelection()
            model.refreshModel(force: true)
        case .row:
            guard rows.indices.contains(current.row), current.target != current.row, current.target != current.row + 1 else { return }
            let row = rows[current.row]
            let before: StudioRow? = rows.indices.contains(current.target) && rows[current.target].audio == row.audio ? rows[current.target] : nil
            StudioOps.moveRow(model, row, before: before)
        case .move: commitMove(current)
        }
    }

    private func commitMove(_ current: StudioDrag) {
        let clip = current.clip
        let many = model.selection.count > 1 && model.selection.contains(clip.id)
        let moving: [LayerItem] = many ? model.layers.filter { model.selection.contains($0.id) && !$0.locked } : [clip]
        let earliest: Int32 = moving.map { $0.startFrame }.min() ?? 0
        let delta: Int32 = max(current.delta, -earliest)
        let changesRow = !many && !single && current.target != current.row
        guard delta != 0 || changesRow else { return }
        model.beginGesture("mover")
        if delta != 0 { model.moveLayers(moving.map { $0.id }, deltaFrames: Int(delta)) }
        if changesRow {
            let span = StudioRow.span(rows, audio: clip.kind == 3)
            if current.target < span.lowerBound {
                let first: LayerItem? = span.isEmpty ? nil : rows[span.lowerBound].clips.first { $0.id != clip.id }
                if let first { model.moveLayerToRow(clip.id, anchor: first.id, mode: 0) }
            } else if !span.contains(current.target) {
                model.moveLayerToRow(clip.id, anchor: 0, mode: 0)
            } else {
                let into: Int64 = rows[current.target].front.id
                if !model.moveLayerToRow(clip.id, anchor: into, mode: 1) { model.moveLayerToRow(clip.id, anchor: into, mode: 0) }
            }
        } else if !many {
            StudioOps.separate(model, clip.id, start: clip.startFrame + delta, end: clip.endFrame + delta)
        }
        model.endGesture()
    }

    private func tap(_ p: CGPoint) {
        let frame = frameAt(p.x)
        if p.y < rulerH {
            model.pause()
            let last: CGFloat = max(0, duration - 1)
            model.seek(toFrame: markerNear(p.x) ?? Int64(min(max(0, frame.rounded()), last)))
            return
        }
        guard let hit = clipAt(p) else {
            if let onMusic, rowAt(p.y) == rows.count, frame >= 0, frame <= duration, !model.timelineLayerSelectMode { onMusic(); return }
            if !single && !model.timelineLayerSelectMode { model.clearSelection() }
            return
        }
        let clip = hit.clip
        if model.timelineLayerSelectMode { model.toggleTimelineLayerPick(clip.id); return }
        if let key = keysAt(clip, p.x).first {
            model.pause()
            model.tapTimelineKey(clip.id, key)
            model.seek(toFrame: Int64(keyFrame(key, clip)))
        } else if clip.id != model.primarySelection || model.selection.count > 1 {
            model.select(layerId: clip.id)
        } else if !single {
            model.clearSelection()
        }
    }
}

/// A aba do olho: presa à borda esquerda, só os cantos da direita arredondados.
private struct StudioEyeShape: Shape {
    func path(in rect: CGRect) -> Path {
        Path(UIBezierPath(roundedRect: rect, byRoundingCorners: [.topRight, .bottomRight],
                          cornerRadii: CGSize(width: StudioDim.radius, height: StudioDim.radius)).cgPath)
    }
}

// =============================================================================
// O desenho. Só esta vista observa o relógio. Onda e miniatura saem antes do
// Canvas, dos caches.
// =============================================================================

private struct StudioCanvas: View {
    @EnvironmentObject private var model: AureaModel
    @ObservedObject var clock: PlayheadClock
    let rows: [StudioRow]
    let drag: StudioDrag?
    let markers: [StudioMarker]
    let px: CGFloat
    let scroll: CGFloat
    let scrollY: CGFloat
    let rulerH: CGFloat
    let handleW: CGFloat
    let fps: CGFloat
    let music: Bool
    let thumbs: TimelineThumbStrip
    let waves: EditWaveCache
    let keyCache: StudioKeyCache
    let onFrame: (Int64) -> Void

    private struct Tile {
        let image: UIImage
        let x: CGFloat
    }
    private struct Paint {
        let clip: LayerItem
        let shift: Int32
        let top: CGFloat
        let left: CGFloat
        let right: CGFloat
        let selected: Bool
        let primary: Bool
        let wave: EditWaveCache.Wave?
        let fpb: Double
        let buckets: ClosedRange<Int64>?
        let tiles: [Tile]
        let keys: [KeyframeItem]
        let held: Int32?
        let heldDelta: Int32
        var picture: Bool { !clip.adjustment && (clip.kind == 1 || clip.kind == 2) }
    }

    /// Cor e ícone da camada na Edição.
    private static func look(_ clip: LayerItem) -> (Color, EditIcon) {
        if clip.adjustment { return (Color(hex: 0xFFA463F2), .effects) }
        switch clip.kind {
        case 3: return (Color(hex: 0xFF12B48B), .music)
        case 4: return (Color(hex: 0xFF7C6BFF), .text)
        case 5: return (Color(hex: 0xFF2FA9EE), .shapes)
        case 6: return (Color(hex: 0xFFFA5F73), .nullObject)
        case 7: return (Color(hex: 0xFFA463F2), .effects)
        case 8: return (Color(hex: 0xFFF5B21B), .cameraView)
        case 9: return (Color(hex: 0xFFE39A2D), .adjust)
        case 10: return (Color(hex: 0xFFF27F3D), .cube)
        case 11: return (Color(hex: 0xFFE85FA8), .particles)
        case 12: return (Color(hex: 0xFF5F7BEA), .groupLayers)
        default: return (Color(hex: 0xFF596274), .media)
        }
    }

    var body: some View {
        let frame = clock.frame
        GeometryReader { proxy in
            let size = proxy.size
            let _ = thumbs.beginFrame(12)
            let paints = clipPaints(size)
            let dragged = draggedPaint(size)
            Canvas { context, canvas in
                var lanes = context
                lanes.clip(to: Path(CGRect(x: 0, y: rulerH, width: canvas.width, height: max(0, canvas.height - rulerH))))
                for paint in paints { drawClip(lanes, paint, width: canvas.width, playhead: frame) }
                if music { drawMusicRow(lanes, width: canvas.width) }
                if let dragged { drawMove(lanes, dragged, size: canvas, playhead: frame) }
                drawSnap(lanes, size: canvas)
                if handleW > 0 { drawHandles(lanes, width: canvas.width) }
                drawRowDrag(lanes, width: canvas.width)
                drawRuler(context, size: canvas)
                drawPlayhead(context, size: canvas)
            }
        }
        .onChange(of: frame) { onFrame($0) }
        .accessibilityHidden(true)
    }

    private func rowTop(_ index: Int) -> CGFloat { rulerH + CGFloat(index) * StudioDim.pitch - scrollY }
    private func xOf(_ frame: CGFloat, _ width: CGFloat) -> CGFloat { width / 2 + (frame - scroll) * px }

    private func clipPaints(_ size: CGSize) -> [Paint] {
        var out: [Paint] = []
        let moving: Int64? = drag?.kind == .move ? drag?.clip.id : nil
        for (index, row) in rows.enumerated() {
            let top = rowTop(index)
            if top > size.height || top + StudioDim.rowH < rulerH { continue }
            for clip in row.clips where clip.id != moving {
                if let paint = paint(clip, shift: 0, top: top, width: size.width) { out.append(paint) }
            }
        }
        return out
    }

    private func draggedPaint(_ size: CGSize) -> Paint? {
        guard let drag, drag.kind == .move else { return nil }
        let top: CGFloat = drag.target == drag.row ? rowTop(drag.row) : drag.pointer.y - StudioDim.rowH / 2
        return paint(drag.clip, shift: drag.delta, top: top, width: size.width)
    }

    private func paint(_ clip: LayerItem, shift: Int32, top: CGFloat, width: CGFloat) -> Paint? {
        let left = xOf(CGFloat(clip.startFrame + shift), width)
        let right = xOf(CGFloat(clip.endFrame + shift), width)
        guard right >= 0, left <= width else { return nil }
        let from = max(left, 0), to = min(right, width)
        let generation = model.status.thumbnailGeneration
        var wave: EditWaveCache.Wave?
        var fpb = 1.0
        var buckets: ClosedRange<Int64>?
        if clip.kind == 3 {
            fpb = WaveGrid.framesPerBucket(targetPx: 1.5, pxPerFrame: px)
            let origin = xOf(CGFloat(shift), width)
            let a = max(Double((from - origin) / px), Double(clip.startFrame))
            let b = min(Double((to - origin) / px), Double(clip.endFrame))
            let first = WaveGrid.bucketAt(a, fpb), last = WaveGrid.bucketAt(b - 1e-6, fpb)
            if last >= first {
                buckets = first...last
                wave = waves.get(model, clip: clip, fpb: fpb, generation: generation, first: first, last: last)
            }
        }
        var tiles: [Tile] = []
        if !clip.adjustment && (clip.kind == 1 || clip.kind == 2) {
            let side = StudioDim.rowH
            let heightPx = min(max(Int((side * UIScreen.main.scale).rounded()), 16), 192)
            var k = max(0, Int(((from - left) / side).rounded(.down)))
            while left + CGFloat(k) * side < to {
                let offset = Int64((CGFloat(k) * side / px).rounded())
                let raw = Int64(clip.startFrame) + offset
                let bucket = Int32(clamping: min(max(raw, Int64(clip.startFrame)), Int64(max(clip.startFrame, clip.endFrame - 1))))
                if let image = thumbs.get(model, layer: clip.id, bucket: bucket, timelineFrame: bucket, heightPx: heightPx, generation: generation) {
                    tiles.append(Tile(image: image, x: left + CGFloat(k) * side))
                }
                k += 1
            }
        }
        let holding = drag?.kind == .keys && drag?.clip.id == clip.id
        let held: Int32? = holding ? drag?.keys.first?.time : nil
        let dragging = drag?.kind == .move && drag?.clip.id == clip.id
        return Paint(clip: clip, shift: shift, top: top, left: left, right: right,
                     selected: dragging || model.selection.contains(clip.id), primary: dragging || clip.id == model.primarySelection,
                     wave: wave, fpb: fpb, buckets: buckets, tiles: tiles,
                     keys: keyCache.get(clip.id, model.keyframes[clip.id]), held: held, heldDelta: holding ? drag?.delta ?? 0 : 0)
    }

    private func drawClip(_ context: GraphicsContext, _ paint: Paint, width: CGFloat, playhead: Int64) {
        let clip = paint.clip
        let (color, icon) = Self.look(clip)
        let alpha: Double = clip.visible ? 1 : 0.4
        let w = max(paint.right - paint.left, 2)
        let block = Path(roundedRect: CGRect(x: paint.left, y: paint.top, width: w, height: StudioDim.rowH), cornerRadius: StudioDim.radius)
        context.fill(block, with: .color(color.opacity(alpha)))
        if clip.kind == 3 { drawWave(context, paint, width: width, alpha: alpha) }
        if paint.picture {
            // Vídeo e imagem: só a tira de quadros, sem nome.
            var images = context
            images.clip(to: block)
            images.opacity = alpha
            for tile in paint.tiles { drawTile(images, tile, top: paint.top) }
        } else {
            // O nome acompanha a vista, depois da aba do olho.
            let from = max(paint.left, min(StudioDim.eyeW + 4, paint.right))
            drawName(context, icon, clip.name, from: from, to: min(paint.right, width), top: paint.top, color: Color.white.opacity(0.9 * alpha))
        }
        if paint.selected {
            let outline = CGRect(x: paint.left, y: paint.top + 1, width: w, height: StudioDim.rowH - 2)
            context.stroke(Path(roundedRect: outline, cornerRadius: StudioDim.radius), with: .color(AureaColors.text), lineWidth: 2)
        }
        drawKeys(context, paint, width: width, playhead: playhead)
        if paint.primary && paint.shift == 0 {
            drawKnob(context, x: paint.left - 4, top: paint.top)
            drawKnob(context, x: paint.right - 4, top: paint.top)
        }
    }

    /// Um quadro da tira: quadrado, cortado do meio da miniatura.
    private func drawTile(_ context: GraphicsContext, _ tile: Tile, top: CGFloat) {
        let side = StudioDim.rowH
        let size = tile.image.size
        guard size.width > 0, size.height > 0 else { return }
        let k = max((side + 1) / size.width, side / size.height)
        let w = size.width * k, h = size.height * k
        var cell = context
        cell.clip(to: Path(CGRect(x: tile.x, y: top, width: side + 1, height: side)))
        cell.draw(Image(uiImage: tile.image), in: CGRect(x: tile.x + (side - w) / 2, y: top + (side - h) / 2, width: w, height: h))
    }

    private func drawWave(_ context: GraphicsContext, _ paint: Paint, width: CGFloat, alpha: Double) {
        guard let wave = paint.wave, let buckets = paint.buckets else { return }
        let origin = xOf(CGFloat(paint.shift), width)
        let mid = paint.top + StudioDim.rowH / 2
        var path = Path()
        for b in buckets {
            let v = CGFloat(wave.at(b)) / 255
            if v <= 0 { continue }
            let x = origin + CGFloat((Double(b) + 0.5) * paint.fpb) * px
            let half = v * StudioDim.rowH / 2 * 0.92
            path.move(to: CGPoint(x: x, y: mid - half))
            path.addLine(to: CGPoint(x: x, y: mid + half))
        }
        context.stroke(path, with: .color(Color.white.opacity(0.35 * alpha)), lineWidth: max(1, CGFloat(paint.fpb) * px * 0.72))
    }

    /// Ícone + nome em itálico, cortado com reticências no fim do bloco.
    private func drawName(_ context: GraphicsContext, _ icon: EditIcon, _ name: String, from: CGFloat, to: CGFloat, top: CGFloat, color: Color) {
        let side: CGFloat = 17
        guard to - from >= side + 8 else { return }
        var glyph = context
        glyph.translateBy(x: from + 8, y: top + (StudioDim.rowH - side) / 2)
        glyph.scaleBy(x: side / 24, y: side / 24)
        for path in icon.paths {
            if icon.filled { glyph.fill(path, with: .color(color)) }
            else { glyph.stroke(path, with: .color(color), style: StrokeStyle(lineWidth: 2, lineCap: .round, lineJoin: .round)) }
        }
        let x = from + side + 14
        let room = to - x - 8
        guard room >= 14 else { return }
        let text = context.resolve(Text(name).font(Font.studioItalic(13, .semibold)).foregroundColor(color))
        // Altura de uma linha: o texto quebra nela e o que sobra vira reticências.
        let line = text.measure(in: CGSize(width: 10_000, height: 100)).height
        context.draw(text, in: CGRect(x: x, y: top + (StudioDim.rowH - line) / 2, width: room, height: line))
    }

    /// Keyframes: um losango por instante; os escolhidos para arrastar seguem o dedo.
    private func drawKeys(_ context: GraphicsContext, _ paint: Paint, width: CGFloat, playhead: Int64) {
        let clip = paint.clip
        let y = paint.top + StudioDim.rowH - 8
        var last: Int32?
        for key in paint.keys where key.time != last {
            last = key.time
            let held = paint.held == key.time
            let frame = key.time + clip.startFrame + paint.shift - clip.offsetFrames + (held ? paint.heldDelta : 0)
            let x = xOf(CGFloat(frame), width)
            if x < paint.left - 1 || x > paint.right + 1 || x < 0 || x > width { continue }
            let r: CGFloat = held ? 7 : paint.primary ? 5 : 3.5
            var diamond = Path()
            diamond.move(to: CGPoint(x: x, y: y - r))
            diamond.addLine(to: CGPoint(x: x + r, y: y))
            diamond.addLine(to: CGPoint(x: x, y: y + r))
            diamond.addLine(to: CGPoint(x: x - r, y: y))
            diamond.closeSubpath()
            let hot = held || Int64(frame) == playhead
            context.fill(diamond, with: .color(hot ? AureaColors.accent : Color.white))
            context.stroke(diamond, with: .color(Color.black.opacity(0.6)), lineWidth: 1)
        }
    }

    /// A alça de aparar da camada escolhida.
    private func drawKnob(_ context: GraphicsContext, x: CGFloat, top: CGFloat) {
        let rect = CGRect(x: x, y: top + 1, width: 8, height: StudioDim.rowH - 2)
        context.fill(Path(roundedRect: rect, cornerRadius: 3), with: .color(AureaColors.text))
        let line = CGRect(x: x + 3.25, y: top + StudioDim.rowH * 0.35, width: 1.5, height: StudioDim.rowH * 0.3)
        context.fill(Path(line), with: .color(AureaColors.editorCanvas))
    }

    private func drawMusicRow(_ context: GraphicsContext, width: CGFloat) {
        let end = CGFloat(max(0, model.compositionDuration))
        let top = rowTop(rows.count), left = xOf(0, width)
        let block = CGRect(x: left, y: top, width: max(end * px, 2), height: StudioDim.rowH)
        context.fill(Path(roundedRect: block, cornerRadius: StudioDim.radius), with: .color(AureaColors.editorRowPill))
        drawName(context, .music, AureaText.t("studio_add_music"), from: max(left, StudioDim.eyeW + 4), to: min(xOf(end, width), width),
                 top: top, color: AureaColors.muted)
    }

    private func highlight(_ context: GraphicsContext, row: Int, width: CGFloat) {
        let rect = CGRect(x: 0, y: rowTop(row), width: width, height: StudioDim.rowH)
        context.fill(Path(roundedRect: rect, cornerRadius: StudioDim.radius), with: .color(AureaColors.accent.opacity(0.18)))
    }

    private func dropLine(_ context: GraphicsContext, row: Int, width: CGFloat) {
        context.fill(Path(CGRect(x: 0, y: rowTop(row) - 3, width: width, height: 2)), with: .color(AureaColors.accent))
    }

    private func drawMove(_ context: GraphicsContext, _ paint: Paint, size: CGSize, playhead: Int64) {
        if let drag, drag.target != drag.row {
            let span = StudioRow.span(rows, audio: drag.clip.kind == 3)
            if span.contains(drag.target) { highlight(context, row: drag.target, width: size.width) }
            else { dropLine(context, row: max(drag.target, span.lowerBound), width: size.width) }
        }
        drawClip(context, paint, width: size.width, playhead: playhead)
    }

    private func drawSnap(_ context: GraphicsContext, size: CGSize) {
        guard let drag, drag.snapped >= 0 else { return }
        let x = xOf(CGFloat(drag.snapped), size.width)
        context.fill(Path(CGRect(x: x - 0.75, y: rulerH, width: 1.5, height: size.height)), with: .color(AureaColors.keyframe))
    }

    /// A alça de ordem à direita: o conteúdo some embaixo dela.
    private func drawHandles(_ context: GraphicsContext, width: CGFloat) {
        let start = width - handleW
        let fade = Gradient(colors: [AureaColors.editorCanvas.opacity(0), AureaColors.editorCanvas])
        for index in rows.indices {
            let top = rowTop(index)
            context.fill(Path(CGRect(x: start, y: top - 1, width: handleW, height: StudioDim.rowH + 2)),
                         with: .linearGradient(fade, startPoint: CGPoint(x: start, y: 0), endPoint: CGPoint(x: width - handleW * 0.6, y: 0)))
            for k in -1...1 {
                let y: CGFloat = top + StudioDim.rowH / 2 + CGFloat(k) * 4.5
                context.fill(Path(CGRect(x: width - handleW / 2 - 7.5, y: y - 0.75, width: 15, height: 1.5)), with: .color(AureaColors.muted))
            }
        }
    }

    private func drawRowDrag(_ context: GraphicsContext, width: CGFloat) {
        guard let drag, drag.kind == .row else { return }
        highlight(context, row: drag.row, width: width)
        dropLine(context, row: drag.target, width: width)
    }

    /// Régua só do começo ao fim do projeto: traço longo por passo, curtos no meio.
    private func drawRuler(_ context: GraphicsContext, size: CGSize) {
        let choices: [CGFloat] = [1, 2, 5, 10, 15, 30, 60, 120, 300, 600]
        let seconds: CGFloat = choices.first { $0 * fps * px >= 40 } ?? 1200
        let step = max(1, Int((seconds * fps).rounded()))
        let parts: Int = [15, 10, 6, 5, 3, 2].first { step % $0 == 0 && CGFloat(step / $0) * px >= 4.5 } ?? 1
        let small = step / parts
        let end = CGFloat(max(0, model.compositionDuration))
        let last = min(end, scroll + size.width / 2 / px)
        var tick = max(0, Int(((scroll - size.width / 2 / px) / CGFloat(small)).rounded(.down))) * small
        var long = Path(), short = Path()
        while CGFloat(tick) <= last {
            let x = xOf(CGFloat(tick), size.width)
            if tick % step == 0 { long.addRect(CGRect(x: x - 0.5, y: 0, width: 1, height: 13)) }
            else { short.addRect(CGRect(x: x - 0.5, y: 0, width: 1, height: 6)) }
            tick += small
        }
        context.fill(long, with: .color(AureaColors.muted))
        context.fill(short, with: .color(AureaColors.tickWeak))
        for marker in markers {
            let x = xOf(CGFloat(marker.frame), size.width)
            if x < -8 || x > size.width + 8 { continue }
            var flag = Path()
            flag.move(to: CGPoint(x: x - 5, y: 0))
            flag.addLine(to: CGPoint(x: x + 5, y: 0))
            flag.addLine(to: CGPoint(x: x + 5, y: 7))
            flag.addLine(to: CGPoint(x: x, y: 12))
            flag.addLine(to: CGPoint(x: x - 5, y: 7))
            flag.closeSubpath()
            context.fill(flag, with: .color(Color(hex: MarkerColors.display(marker.color))))
        }
    }

    /// O quadro atual, o tempo no meio e o cabeçote parado, interrompido por ele.
    private func drawPlayhead(_ context: GraphicsContext, size: CGSize) {
        let center = size.width / 2
        context.fill(Path(CGRect(x: center, y: 0, width: min(max(px, 3), 14), height: 6)), with: .color(AureaColors.accent))
        context.fill(Path(CGRect(x: center - 0.9, y: 0, width: 1.8, height: 13)), with: .color(AureaColors.text))
        let frame = max(0, Int(scroll.rounded()))
        let rate = max(1, Int(fps.rounded()))
        let total = frame / rate
        let clockText = String(format: "%02d:%02d:%02d", total / 60, total % 60, frame % rate)
        context.draw(Text(clockText).font(Font.aurea(size: 12, weight: .semibold).monospacedDigit()).foregroundColor(AureaColors.text),
                     at: CGPoint(x: center, y: 21), anchor: .center)
        context.fill(Path(CGRect(x: center - 0.9, y: 29, width: 1.8, height: max(0, size.height - 29))), with: .color(AureaColors.text))
    }
}
