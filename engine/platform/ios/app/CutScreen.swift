// =============================================================================
//  Aurea / platform / ios / app / CutScreen.swift
//
//  AUREACUT · a tela. Prévia em cima, transporte, linha do tempo e a barra de
//  ferramentas embaixo. Um painel ocupa o lugar da linha do tempo; deitado ou
//  no tablet ele fica ao lado da prévia e a linha do tempo não some.
//  Par do cut/CutScreen.kt.
// =============================================================================
import SwiftUI

@MainActor struct AureaCutEditor: View {
    @EnvironmentObject private var model: AureaModel
    @ObservedObject private var state = CutState.shared
    /// O tamanho sem o teclado: digitar não muda a divisão da tela.
    @State private var size: CGSize = .zero

    private var board: CutBoard {
        let rows: [LayerItem] = model.layers.filter { !$0.cutAdjustment }
        return CutModel.board(rows.map { CutModel.of($0) })
    }

    var body: some View {
        let board: CutBoard = self.board
        ZStack {
            GeometryReader { geometry in
                Color.clear
                    .onAppear { size = geometry.size }
                    .onChange(of: geometry.size) { size = $0 }
            }
            .ignoresSafeArea(.keyboard)
            if size.width > 1 { layout(board, w: size.width, h: size.height) }
        }
        .background(AureaColors.editorCanvas.ignoresSafeArea())
        .environmentObject(state)
        .accessibilityElement(children: .contain)
        .accessibilityIdentifier("aureacut")
        .onAppear {
            state.reset()
            model.loadCutPreferences()
            holdPlayhead()
        }
        .onChange(of: board.end) { _ in holdPlayhead() }
        .onChange(of: model.status.playing) { _ in holdPlayhead() }
        .onChange(of: model.primarySelection) { _ in dropOrphan() }
        .onChange(of: state.panel) { _ in dropOrphan() }
    }

    /// Depois do último quadro a prévia fica preta: o cabeçote volta para ele quando o vídeo encurta.
    private func holdPlayhead() {
        let end = Int64(board.end)
        if model.status.playing == 0 && end > 0 && model.status.playhead >= end { model.seek(toFrame: end - 1) }
    }

    /// Desfazer pode levar embora o clipe de um painel aberto.
    private func dropOrphan() {
        if state.panel?.needsClip == true && model.primarySelection == nil { state.closeAll() }
    }

    /// A prévia fica sempre no mesmo ramo: girar, abrir painel ou ir à tela cheia não recria a superfície.
    private func layout(_ board: CutBoard, w: CGFloat, h: CGFloat) -> some View {
        // Celular deitado: não há altura para empilhar, então a edição vai para o lado da prévia.
        let low: Bool = w > h && h < 520
        let wide: Bool = w >= 700 && w > h && !low
        let full = state.fullscreen
        return VStack(spacing: 0) {
            if !full { CutTopBar() }
            HStack(spacing: 0) {
                VStack(spacing: 0) {
                    CutStage(board: board, onEditText: { state.open(.text(tab: 0)) })
                        .frame(maxWidth: .infinity, maxHeight: .infinity)
                    if !full { CutTransport(clock: model.playheadClock, board: board) }
                }
                if wide && !full && state.panel != nil {
                    CutPanelHost(board: board).frame(width: min(400, w * 0.42))
                }
                if low && !full { beside(board).frame(width: w * 0.54) }
            }
            .frame(maxHeight: .infinity)
            if full {
                CutFullscreenBar(clock: model.playheadClock, board: board)
            } else if wide {
                timeline(board).frame(height: max(170, h * 0.32))
                CutDock(board: board)
            } else if !low {
                lower(board, h)
            }
        }
    }

    @ViewBuilder private func beside(_ board: CutBoard) -> some View {
        if state.panel != nil {
            CutPanelHost(board: board).frame(maxWidth: .infinity, maxHeight: .infinity)
        } else {
            VStack(spacing: 0) {
                timeline(board).frame(maxHeight: .infinity)
                CutDock(board: board)
            }
        }
    }

    @ViewBuilder private func lower(_ board: CutBoard, _ h: CGFloat) -> some View {
        let height: CGFloat = min(max(h * 0.40, 236), 420)
        if let panel = state.panel {
            CutPanelHost(board: board)
                .frame(maxWidth: .infinity)
                .frame(height: panelHeight(panel, h, height))
        } else {
            timeline(board).frame(height: height - 64)
            CutDock(board: board)
        }
    }

    private func panelHeight(_ panel: CutPanel, _ h: CGFloat, _ lower: CGFloat) -> CGFloat {
        switch panel {
        // Digitando, o teclado já ocupa a metade de baixo: o painel fica só com o campo e as abas.
        case .text(let tab): return tab == 0 ? 172 : lower
        case .media: return h * 0.58
        default: return lower
        }
    }

    private func timeline(_ board: CutBoard) -> some View {
        CutTimeline(
            board: board,
            onAddMedia: { state.open(.media(overlay: false)) },
            onHint: { kind in
                if kind == .audio { state.open(.audio) } else { cutNewText(model, state) }
            },
            onSeam: { seam in
                model.clearSelection()
                state.open(.transition(outgoing: seam.outgoing, incoming: seam.incoming))
            },
            onTap: { leaveForSelection(model, state) })
    }
}

private extension CutPanel {
    /// Painéis do clipe escolhido: sem ele não há o que mostrar.
    var needsClip: Bool {
        switch self {
        case .media(_, let replace): return replace != nil
        case .text, .speed, .volume, .animation, .mask, .transform, .blend, .shapeColor, .effectControls: return true
        case .effects(let clip, _): return clip
        case .filters(let clip): return clip
        case .adjust(let clip): return clip
        default: return false
        }
    }
}

/// Texto novo no cabeçote, já com o teclado aberto.
@MainActor func cutNewText(_ model: AureaModel, _ state: CutState) {
    let id: Int64 = model.cutCreate { model.addText(openEditor: false) }
    if id >= 0 { state.open(.text(tab: 0)) }
}

@MainActor private struct CutTopBar: View {
    @EnvironmentObject private var model: AureaModel
    @EnvironmentObject private var state: CutState

    private func openProject() {
        model.pause()
        state.open(.project)
    }

    private var quality: String {
        let height = min(model.compositionWidth, model.compositionHeight)
        return height >= 2160 ? "4K" : "\(height)p"
    }

    var body: some View {
        HStack(spacing: 0) {
            CutIconButton(icon: .close, label: AureaText.t("ac_close_project"), tag: "cut.close") { model.closeProject() }
            title.frame(maxWidth: .infinity, alignment: .leading)
            Button(action: openProject) {
                Text(quality).font(.aurea(size: 12.5, weight: .semibold)).foregroundStyle(AureaColors.text)
                    .padding(.horizontal, 10).frame(minHeight: 32)
                    .background(AureaColors.chip, in: RoundedRectangle(cornerRadius: 8))
            }
            .buttonStyle(AureaPressStyle())
            .accessibilityIdentifier("cut.quality")
            export.padding(.horizontal, 8)
        }
        .padding(.horizontal, 4)
        .frame(height: 48)
    }

    private var title: some View {
        Button(action: openProject) {
            HStack(spacing: 4) {
                Text(model.projectName).font(.aurea(size: 15, weight: .semibold)).foregroundStyle(AureaColors.text).lineLimit(1)
                CutGlyph(icon: .down, color: AureaColors.muted, size: 16)
            }
            .padding(.horizontal, 6)
            .frame(minHeight: 44)
            .contentShape(Rectangle())
        }
        .buttonStyle(AureaPressStyle(shrink: 1))
        .accessibilityLabel(AureaText.t("ac_project") + " " + model.projectName)
        .accessibilityIdentifier("cut.title")
    }

    private var export: some View {
        Button {
            model.pause()
            model.openExport()
        } label: {
            Text(AureaText.t("ac_export")).font(.aurea(size: 13.5, weight: .semibold)).foregroundStyle(AureaColors.onAccent).lineLimit(1)
                .padding(.horizontal, 14).frame(minHeight: 34)
                .background(AureaColors.accent, in: RoundedRectangle(cornerRadius: 9))
        }
        .buttonStyle(AureaPressStyle())
        .accessibilityIdentifier("cut.export")
    }
}

/// No fim do vídeo, tocar recomeça.
@MainActor private func cutPlay(_ model: AureaModel, _ board: CutBoard) {
    let end = Int64(board.end)
    if model.status.playing == 0 && end > 0 && model.status.playhead >= end - 1 { model.seek(toFrame: 0) }
    model.playPause()
}

@MainActor private struct CutPlayButton: View {
    @EnvironmentObject private var model: AureaModel
    let board: CutBoard
    var body: some View {
        let playing = model.status.playing != 0
        CutIconButton(icon: playing ? .pause : .play, label: AureaText.t(playing ? "ac_pause" : "ac_play"), tag: "cut.play", glyph: 26) {
            cutPlay(model, board)
        }
    }
}

@MainActor private struct CutTransport: View {
    @EnvironmentObject private var model: AureaModel
    @EnvironmentObject private var state: CutState
    @ObservedObject var clock: PlayheadClock
    let board: CutBoard

    /// Posição, escala, giro e opacidade.
    private static let clipKeys: [UInt32] = [0, 1, 3, 4, 8, 12]
    private static let soundKeys: [UInt32] = [32]

    private var time: some View {
        let fps: Double = model.compositionFps
        return HStack(spacing: 0) {
            Text(CutModel.clock(Int(clock.frame), fps)).font(.aurea(size: 12, weight: .semibold)).foregroundStyle(AureaColors.text)
            Text(" / " + CutModel.clock(board.end, fps)).font(.aurea(size: 12)).foregroundStyle(AureaColors.subtle)
        }
        .lineLimit(1)
        .padding(.leading, 8)
        .accessibilityElement(children: .combine)
        .accessibilityIdentifier("cut.time")
    }

    /// O clipe que aceita keyframe no cabeçote.
    private var keyable: CutClip? {
        guard let clip = board.find(model.primarySelection), !clip.adjustment, clip.has(Int(clock.frame)), clip.row?.locked != true else { return nil }
        return clip
    }

    @ViewBuilder private var key: some View {
        if let clip = keyable {
            let keys: [UInt32] = clip.kind == 3 ? Self.soundKeys : Self.clipKeys
            let here: Bool = CutDetail.keyed(model, keys)
            CutIconButton(icon: here ? .keyFull : .key, label: AureaText.t(here ? "ac_key_remove" : "ac_key_add"), tag: "cut.key",
                          tint: here ? AureaColors.accent : AureaColors.text, size: 40) {
                model.pause()
                CutDetail.toggleKey(model, keys)
            }
        }
    }

    var body: some View {
        HStack(spacing: 0) {
            time.frame(maxWidth: .infinity, alignment: .leading)
            CutPlayButton(board: board)
            HStack(spacing: 0) {
                key
                CutIconButton(icon: .undo, label: AureaText.t("ac_undo"), tag: "cut.undo", enabled: model.status.canUndo != 0, size: 40) { model.undo() }
                CutIconButton(icon: .redo, label: AureaText.t("ac_redo"), tag: "cut.redo", enabled: model.status.canRedo != 0, size: 40) { model.redo() }
                CutIconButton(icon: .full, label: AureaText.t("ac_fullscreen"), tag: "cut.full", size: 40) { state.fullscreen = true }
            }
            .frame(maxWidth: .infinity, alignment: .trailing)
        }
        .padding(.horizontal, 6)
        .frame(height: 44)
        .keepLtr()
    }
}

@MainActor private struct CutFullscreenBar: View {
    @EnvironmentObject private var model: AureaModel
    @EnvironmentObject private var state: CutState
    @ObservedObject var clock: PlayheadClock
    let board: CutBoard
    @State private var seeking = false

    var body: some View {
        let fps: Double = model.compositionFps
        HStack(spacing: 0) {
            CutPlayButton(board: board)
            Text(CutModel.clock(Int(clock.frame), fps)).font(.aurea(size: 12)).foregroundStyle(AureaColors.text)
            bar.frame(height: 44).padding(.horizontal, 12)
            Text(CutModel.clock(board.end, fps)).font(.aurea(size: 12)).foregroundStyle(AureaColors.muted)
            CutIconButton(icon: .shrink, label: AureaText.t("ac_fullscreen_exit"), tag: "cut.full.exit") { state.fullscreen = false }
        }
        .padding(.horizontal, 6)
        .frame(height: 56)
        .keepLtr()
        .onDisappear(perform: endSeek)
    }

    private var bar: some View {
        GeometryReader { geometry in
            let w: CGFloat = geometry.size.width
            let part: CGFloat = board.end > 0 ? min(max(CGFloat(clock.frame) / CGFloat(board.end), 0), 1) : 0
            ZStack(alignment: .leading) {
                Capsule().fill(AureaColors.chipHigh).frame(height: 3)
                Capsule().fill(AureaColors.accent).frame(width: w * part, height: 3)
                Circle().fill(Color.white).frame(width: 12, height: 12).offset(x: w * part - 6)
            }
            .frame(maxHeight: .infinity)
            .contentShape(Rectangle())
            .gesture(DragGesture(minimumDistance: 8)
                .onChanged { seek($0.location.x, w) }
                .onEnded { _ in endSeek() })
        }
        .accessibilityElement()
        .accessibilityLabel(AureaText.t("ac_position"))
        .accessibilityValue(CutModel.clock(Int(clock.frame), model.compositionFps))
        .accessibilityIdentifier("cut.full.seek")
    }

    private func seek(_ x: CGFloat, _ w: CGFloat) {
        guard w > 0 else { return }
        if !seeking {
            seeking = true
            model.pause()
            model.engine.run { $0.scrubBegin() }
        }
        let part: CGFloat = min(max(x / w, 0), 1)
        model.timelineScrub(Int64(part * CGFloat(board.end)))
    }

    private func endSeek() {
        guard seeking else { return }
        seeking = false
        model.engine.run { $0.scrubEnd() }
        model.optimisticPlayhead(clock.frame)
    }
}
