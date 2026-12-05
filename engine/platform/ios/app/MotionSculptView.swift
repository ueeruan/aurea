import SwiftUI

// =============================================================================
// 1.1.1 MOTION SCULPT no padrão dos painéis do Aurea: abas à direita (Gravar ·
// Ajustar · Trecho), linhas de parâmetro (NativePanelRuler: régua + caixa de
// valor que abre o teclado) e blocos de ação. A animação segue a velocidade do
// dedo: devagar anda devagar, rápido anda rápido, parado fica parado. A regra
// mora no motor (Engine::motion_sculpt); gêmeo Android: MotionSculptPanel.kt.
// =============================================================================
@MainActor struct MotionSculptView: View {
    @EnvironmentObject private var model: AureaModel
    @State private var tab = MotionSculptView.tabRecord
    private let onApply: (() -> Void)?
    static let tabRecord = "sculpt.gravar", tabAdjust = "sculpt.ajustar", tabPart = "sculpt.trecho"

    init(onApply: (() -> Void)? = nil) {
        self.onApply = onApply
    }

    var body: some View {
        PanelFrame(rail: PanelRail(onBack: { model.sculptDone(applyPendingAdjustment: true); model.panel = .none }, moreEntries: {
            [MenuEntry.item(AureaText.t("sculpt_discard"), glyph: CupertinoGlyph.Trash, tag: "sculpt.descartar") {
                model.sculptCancel(); model.panel = .none
            }]
        }, supportsAnimation: false),
                   tabs: [
                    PanelTab(id: Self.tabRecord, label: AureaText.t("sculpt_tab_record"), glyph: CupertinoGlyph.Scribble, tag: "sculpt.aba.gravar"),
                    PanelTab(id: Self.tabAdjust, label: AureaText.t("sculpt_tab_adjust"), glyph: CupertinoGlyph.SliderHorizontal3, tag: "sculpt.aba.ajustar"),
                    PanelTab(id: Self.tabPart, label: AureaText.t("sculpt_tab_part"), glyph: CupertinoGlyph.Scissors, tag: "sculpt.aba.trecho"),
                   ],
                   selectedTab: tab, onTab: { tab = $0 }) {
            if let s = model.sculpt {
                MotionSculptBody(state: s, tab: $tab, onApply: {
                    if s.camera { model.transformTab = 0 }
                    model.sculptDone(applyPendingAdjustment: true)
                    if let onApply { onApply() }
                    else { model.openPanel(.transform) }
                })
                    .padding(.leading, 8).padding(.trailing, 12).padding(.top, 6).padding(.bottom, 10)
            }
        }
        .onAppear { openSession() }
        .onChange(of: model.primarySelection) { _ in openSession() }
        .onDisappear {
            guard let s = model.sculpt else { return }
            if s.applied > 0 { model.sculptDone() } else { model.sculptCancel() }
        }
    }

    /// Abrir o painel abre a sessão na camada escolhida; trocar de camada recomeça.
    private func openSession() {
        guard let layer = model.primarySelection else { model.panel = .none; return }
        if let current = model.sculpt, current.layer == layer { return }
        if model.sculpt != nil { model.sculptDone() }
        if !model.sculptOpen(layer) { model.panel = .none }
    }
}

@MainActor private struct MotionSculptBody: View {
    @EnvironmentObject private var model: AureaModel
    @ObservedObject var state: SculptState
    @Binding var tab: String
    let onApply: () -> Void

    var body: some View {
        VStack(alignment: .leading, spacing: 4) {
            if state.phase == .choose {
                choose
            } else if state.phase == .ready || state.phase == .recording {
                recording
            } else if tab == MotionSculptView.tabAdjust {
                adjust
            } else if tab == MotionSculptView.tabPart {
                part
            } else {
                record
            }
        }
        // Ver de novo: a prévia para no fim do trecho.
        .onChange(of: model.status.playhead) { frame in
            if model.status.playing != 0, state.phase == .review, frame >= state.previewEndFrame { model.pause() }
        }
        // Gravou: o Ajustar abre sozinho.
        .onChange(of: state.applied) { applied in
            if applied > 0, state.phase == .review, tab == MotionSculptView.tabRecord { tab = MotionSculptView.tabAdjust }
        }
        .onChange(of: state.phase) { phase in
            if phase == .review, state.hasTake, tab == MotionSculptView.tabRecord { tab = MotionSculptView.tabAdjust }
        }
    }

    // MARK: faces

    /// A camada já tem um Motion Sculpt: abrir os ajustes dele ou gravar um novo.
    private var choose: some View {
        VStack(alignment: .leading, spacing: 4) {
            hint(AureaText.t("sculpt_existing"))
            HStack(spacing: 6) {
                SculptTile(title: AureaText.t("sculpt_edit"), glyph: CupertinoGlyph.SliderHorizontal3, accent: true,
                           id: "sculpt.editar") { model.sculptEdit(); tab = MotionSculptView.tabAdjust }
                SculptTile(title: AureaText.t("sculpt_new"), glyph: CupertinoGlyph.Scribble, id: "sculpt.novo") {
                    model.sculptNew(); tab = MotionSculptView.tabRecord
                }
            }
            .padding(.top, 6)
            hint(AureaText.t("sculpt_new_hint"))
        }
    }

    private var record: some View {
        VStack(alignment: .leading, spacing: 4) {
            hint(AureaText.t(state.camera ? "camera_sculpt_hint" : "sculpt_intro"))
            NativePanelToggle(AureaText.t("sculpt_free"), checked: state.free) { model.sculptSetFree($0) }
                .accessibilityIdentifier("sculpt.livre")
            if state.free {
                hint(AureaText.t("sculpt_free_hint"))
            } else {
                NativePanelRuler(label: AureaText.t("sculpt_duration"), value: Float(state.seconds), step: 0.1, range: 0.2...60,
                                 unit: "s", decimals: 1, reset: 1.5, keypad: true, identifier: "sculpt.duracao") {
                    model.sculptSetSeconds(Double($0))
                }
            }
            hint(AureaText.t("sculpt_starts_at", timecode(state.startFrame)))
            HStack(spacing: 6) {
                SculptTile(title: AureaText.t(state.hasTake ? "sculpt_record_again" : "sculpt_record"),
                           glyph: CupertinoGlyph.Scribble, accent: true, id: "sculpt.gravar") { model.sculptArm(part: false) }
                SculptTile(title: AureaText.t("sculpt_play"), glyph: CupertinoGlyph.PlayFill, enabled: state.hasTake,
                           id: "sculpt.ver") { model.sculptPlay() }
                SculptTile(title: AureaText.t("sculpt_apply"), glyph: CupertinoGlyph.CheckmarkCircle, enabled: state.hasTake,
                           id: "sculpt.aplicar", action: onApply)
            }
            .padding(.top, 6)
        }
    }

    private var recording: some View {
        let live = state.phase == .recording
        return VStack(alignment: .leading, spacing: 8) {
            Text(AureaText.t(live ? "sculpt_recording" : "sculpt_drag_now"))
                .font(.aurea(size: 15, weight: .bold))
                .foregroundStyle(live ? AureaColors.accent : AureaColors.text)
                .frame(maxWidth: .infinity)
                .accessibilityIdentifier("sculpt.estado")
            // Tempo gravado: pelo gesto conta os segundos; com duração fixa (ou no trecho), a barra enche.
            if state.free && !state.recBlend {
                Text(seconds(state.elapsed)).font(.aurea(size: 22, weight: .bold)).foregroundStyle(AureaColors.text)
                    .frame(maxWidth: .infinity)
            } else {
                ProgressView(value: min(1, max(0, state.progress))).tint(AureaColors.accent)
            }
            hint(AureaText.t(live ? "sculpt_release_hint" : state.camera ? "camera_sculpt_hint" : "sculpt_drag_hint"))
            if !live {
                HStack(spacing: 6) {
                    SculptTile(title: AureaText.t("common_cancel"), glyph: CupertinoGlyph.ArrowCounterclockwise, id: "sculpt.cancelar") {
                        state.phase = state.hasTake ? .review : .setup
                    }
                }
            }
        }
    }

    @ViewBuilder private var adjust: some View {
        if !state.hasTake {
            hint(AureaText.t("sculpt_record_first"))
        } else {
            VStack(alignment: .leading, spacing: 4) {
                hint(AureaText.t("sculpt_points_count", state.keys.count))
                percent(AureaText.t("sculpt_smoothing"), \.smoothing, reset: 0.5, id: "sculpt.suavizar")
                percent(AureaText.t("sculpt_intensity"), \.intensity, reset: 1, id: "sculpt.intensidade")
                percent(AureaText.t("sculpt_detail"), \.detail, reset: 0.5, id: "sculpt.pontos")
                Text(AureaText.t("sculpt_speed")).font(.aurea(size: 13, weight: .bold)).foregroundStyle(AureaColors.muted).padding(.top, 6)
                ScrollView(.horizontal, showsIndicators: false) {
                    HStack(spacing: 6) {
                        ForEach(0..<3, id: \.self) { i in
                            NativePanelChip(AureaText.t(["sculpt_speed_recorded", "sculpt_speed_constant", "sculpt_speed_eased"][i]),
                                            selected: state.speed == i, horizontal: 14, height: 36, radius: 9, fontSize: 12.5, bold: true) {
                                if state.speed != i { state.speed = i; model.sculptAdjust() }
                            }
                            .accessibilityIdentifier("sculpt.velocidade.\(i)")
                        }
                    }
                }
                .frame(height: 48)
                if state.camera {
                    percent(AureaText.t("camera_sculpt_depth"), \.orbitTravel, reset: 0.5, id: "sculpt.camera.depth")
                    hint(AureaText.t("camera_sculpt_depth_hint"))
                } else {
                    NativePanelToggle(AureaText.t("sculpt_follow"), checked: state.follow) { state.follow = $0; model.sculptAdjust() }
                        .accessibilityIdentifier("sculpt.seguir")
                    hint(AureaText.t("sculpt_follow_hint"))
                }
                HStack(spacing: 6) {
                    SculptTile(title: AureaText.t("sculpt_play"), glyph: CupertinoGlyph.PlayFill, id: "sculpt.ver.ajuste") { model.sculptPlay() }
                    SculptTile(title: AureaText.t("sculpt_apply"), glyph: CupertinoGlyph.CheckmarkCircle,
                               accent: true, id: "sculpt.aplicar.ajuste", action: onApply)
                }
                .padding(.top, 6)
            }
        }
    }

    @ViewBuilder private var part: some View {
        if !state.hasTake {
            hint(AureaText.t("sculpt_record_first"))
        } else {
            VStack(alignment: .leading, spacing: 4) {
                hint(AureaText.t("sculpt_part_hint"))
                NativePanelRuler(label: AureaText.t("sculpt_part_from"), value: Float(state.partFrom), step: 0.05,
                                 range: 0...Float(max(0.2, state.seconds)), unit: "s", decimals: 2, reset: 0, keypad: true,
                                 identifier: "sculpt.trecho.de") { state.partFrom = min(max(0, Double($0)), state.partTo - 0.2) }
                NativePanelRuler(label: AureaText.t("sculpt_part_to"), value: Float(state.partTo), step: 0.05,
                                 range: 0...Float(max(0.2, state.seconds)), unit: "s", decimals: 2, reset: Float(state.seconds), keypad: true,
                                 identifier: "sculpt.trecho.ate") { state.partTo = min(state.seconds, max(state.partFrom + 0.2, Double($0))) }
                HStack(spacing: 6) {
                    SculptTile(title: AureaText.t("sculpt_part_record"), glyph: CupertinoGlyph.Scribble, accent: true,
                               id: "sculpt.regravar.trecho") { model.sculptArm(part: true) }
                }
                .padding(.top, 6)
            }
        }
    }

    // MARK: peças

    /// Linha de parâmetro 0–100 % do Aurea; reaplica quando a régua solta (um passo de desfazer por ajuste).
    private func percent(_ label: String, _ key: ReferenceWritableKeyPath<SculptState, Double>, reset: Float, id: String) -> some View {
        NativePanelRuler(label: label, value: Float(state[keyPath: key] * 100), step: 1, range: 0...100, unit: "%",
                         decimals: 0, reset: reset * 100, keypad: true, identifier: id) {
            state[keyPath: key] = Double($0) / 100
            model.sculptAdjustSoon()
        }
    }

    private func hint(_ text: String) -> some View {
        Text(text).font(.aurea(size: 12)).foregroundStyle(AureaColors.muted).fixedSize(horizontal: false, vertical: true)
            .padding(.vertical, 2)
    }

    private func seconds(_ v: Double) -> String {
        String(format: "%.1f s", v).replacingOccurrences(of: ".", with: ",")
    }

    private func timecode(_ frame: Int64) -> String {
        let total = Double(frame) / max(1, state.fps)
        let m = Int(total / 60), sec = total - Double(m) * 60
        return String(format: "%d:%04.1f", m, sec).replacingOccurrences(of: ".", with: ",")
    }
}

/// O bloco de ação dos painéis do Aurea (ícone + nome, 60 pt; `accent` = a ação principal). Par do SculptTile do Android.
@MainActor private struct SculptTile: View {
    let title: String
    let glyph: Character
    var enabled = true
    var accent = false
    let id: String
    let action: () -> Void
    var body: some View {
        let tint: Color = !enabled ? AureaColors.railDisabled : accent ? AureaColors.accent : AureaColors.text
        Button(action: action) {
            VStack(spacing: 4) {
                CupertinoGlyph.text(glyph, size: 20, color: tint)
                Text(title).font(.aurea(size: 10.5, weight: .semibold)).foregroundStyle(tint)
                    .lineLimit(2).multilineTextAlignment(.center)
            }
            .padding(.horizontal, 2)
            .frame(maxWidth: .infinity).frame(height: 60)
            .background(RoundedRectangle(cornerRadius: 10).fill(accent && enabled ? AureaColors.accentDim : AureaColors.chip))
            .overlay(RoundedRectangle(cornerRadius: 10).stroke(accent && enabled ? AureaColors.accent : .clear, lineWidth: 1.5))
        }
        .buttonStyle(AureaPressStyle(shrink: 1))
        .disabled(!enabled)
        .accessibilityLabel(title)
        .accessibilityIdentifier(id)
    }
}

// =============================================================================
// O desenho do Motion Sculpt sobre o palco (par do drawSculpt do Stage.kt):
// gravando, o rastro do dedo e o contorno da camada acompanhando; na revisão,
// o caminho e os pontos.
// =============================================================================
@MainActor enum MotionSculptStage {
    static func draw(_ context: inout GraphicsContext, model: AureaModel, screen: (Float, Float) -> CGPoint) {
        _ = model.sculptRevision
        guard let s = model.sculpt else { return }
        if s.camera {
            _ = model.scenePanTick
            drawCamera(&context, projected: model.cameraSculptGeometry(s), screen: screen)
            return
        }
        let accent = AureaColors.accent
        func polyline(_ points: [SIMD2<Float>], width: CGFloat, opacity: Double) {
            guard points.count >= 2 else { return }
            var p = Path()
            p.move(to: screen(points[0].x, points[0].y))
            for q in points.dropFirst() { p.addLine(to: screen(q.x, q.y)) }
            context.stroke(p, with: .color(StageInk.outlineUnder), style: StrokeStyle(lineWidth: width + 2.5, lineCap: .round, lineJoin: .round))
            context.stroke(p, with: .color(accent.opacity(opacity)), style: StrokeStyle(lineWidth: width, lineCap: .round, lineJoin: .round))
        }
        switch s.phase {
        case .ready, .recording:
            var corners: [Float] = []
            if let d = model.queryDetail(s.layer), StageGeom.corners(d, &corners), corners.count >= 8 {
                var outline = Path()
                for i in 0..<4 {
                    let point = screen(corners[i * 2] + s.drag.x, corners[i * 2 + 1] + s.drag.y)
                    if i == 0 { outline.move(to: point) } else { outline.addLine(to: point) }
                }
                outline.closeSubpath()
                context.stroke(outline, with: .color(StageInk.outlineUnder), lineWidth: 3.5)
                context.stroke(outline, with: .color(accent), lineWidth: 2)
            }
            polyline(s.trail, width: 3, opacity: 0.9)
        case .review:
            polyline(s.path, width: 2, opacity: 0.75)
            for k in s.keys {
                let c = screen(k.x, k.y)
                context.fill(Path(ellipseIn: CGRect(x: c.x - 6.5, y: c.y - 6.5, width: 13, height: 13)), with: .color(StageInk.outlineUnder))
                context.fill(Path(ellipseIn: CGRect(x: c.x - 5, y: c.y - 5, width: 10, height: 10)), with: .color(.white))
                context.fill(Path(ellipseIn: CGRect(x: c.x - 3, y: c.y - 3, width: 6, height: 6)), with: .color(accent))
            }
        case .setup, .choose:
            break
        }
    }

    private static func drawCamera(_ context: inout GraphicsContext, projected: [Float], screen: (Float, Float) -> CGPoint) {
        guard projected.count >= 5, projected[0].isFinite, projected[0] >= 0,
              projected[0] <= Float((projected.count - 5) / 2) else { return }
        func point(_ i: Int) -> CGPoint? {
            guard projected[i].isFinite, projected[i + 1].isFinite else { return nil }
            return screen(projected[i], projected[i + 1])
        }
        var route = Path()
        var connected = false
        for i in 0..<Int(projected[0]) {
            guard let next = point(5 + 2 * i) else { connected = false; continue }
            if connected { route.addLine(to: next) } else { route.move(to: next) }
            connected = true
        }
        context.stroke(route, with: .color(StageInk.outlineUnder), style: StrokeStyle(lineWidth: 5, lineCap: .round, lineJoin: .round))
        context.stroke(route, with: .color(AureaColors.accent), style: StrokeStyle(lineWidth: 2.5, lineCap: .round, lineJoin: .round))

        let camera = point(1), aim = point(3)
        if let camera, let aim {
            var sight = Path(); sight.move(to: camera); sight.addLine(to: aim)
            context.stroke(sight, with: .color(.yellow.opacity(0.7)), style: StrokeStyle(lineWidth: 1.25, dash: [4, 4]))
        }
        if let aim {
            let mark = Path(ellipseIn: CGRect(x: aim.x - 4, y: aim.y - 4, width: 8, height: 8))
            context.fill(mark, with: .color(StageInk.outlineUnder))
            context.stroke(mark, with: .color(.yellow), lineWidth: 1.5)
        }
        if let camera {
            let badge = Path(ellipseIn: CGRect(x: camera.x - 12, y: camera.y - 12, width: 24, height: 24))
            context.fill(badge, with: .color(StageInk.floatingDark))
            context.stroke(badge, with: .color(AureaColors.accent), lineWidth: 1.5)
            context.draw(Text(Image(systemName: "video.fill")).font(.system(size: 11, weight: .semibold)).foregroundColor(.white), at: camera)
        }
    }
}
