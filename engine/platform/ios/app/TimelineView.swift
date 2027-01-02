// Direct port of Android TimelinePainter, TimelineHit and TimelineController.
// The core remains the only owner of layers, animation tracks and media.
import SwiftUI
import UIKit
import Combine

/// 0.3.3 recursos: a cor de uma marca com a correção da área 03 (`MarkerColors.display`:
/// R no byte baixo; as marcas gravadas pela 0.3.2 com literais ARGB crus aparecem certas).
private func markerTint(_ packed: UInt32) -> Color {
    let argb = MarkerColors.display(packed)
    return Color(.sRGB, red: Double((argb >> 16) & 255) / 255, green: Double((argb >> 8) & 255) / 255,
                 blue: Double(argb & 255) / 255, opacity: 1)
}

struct MarkerEditorSheet: View {
    @EnvironmentObject private var model: AureaModel
    @Environment(\.dismiss) private var dismiss
    let original: Int64
    let isNew: Bool
    @State private var name: String
    @State private var frameText: String
    @State private var color: UInt32
    @State private var failure = false
    // Timeline do AE: duração (quadros) e comentário da marca.
    @State private var durationText = "0"
    @State private var comment = ""
    @State private var loadedDetails = false
    // 0.3.3 recursos: o marcador antigo (a paleta de seis cores da 0.3.2) volta, com a
    // correção da área 03: o motor guarda RGBA com o R no byte BAIXO (Marker::color) e
    // `MarkerColors.pack` grava a cor certa; as marcas da 0.3.2 aparecem certas (`display`).
    private let palette: [UInt32] = MarkerColors.legacy.map { MarkerColors.pack($0) }
    init(frame: Int64, color: UInt32, label: String, isNew: Bool = false) {
        original = frame
        self.isNew = isNew
        _name = State(initialValue: label)
        _frameText = State(initialValue: String(frame))
        // Marca nova: a cor padrão do motor (o amarelo da 0.3.2; par do Android).
        _color = State(initialValue: isNew ? MarkerColors.engineDefault : color)
    }
    var body: some View {
        NavigationView {
            Form {
                TextField(AureaText.t("marker_name"), text: $name, prompt: Text(AureaText.t("marker_name_hint")))
                    .onChange(of: name) { value in if value.count > 200 { name = String(value.prefix(200)) } }
                TextField(AureaText.t("marker_frame"), text: $frameText).keyboardType(.numberPad)
                Text(Timecode.format(Int32(clamping: max(0, Int64(frameText) ?? 0)), Float(model.compositionFps)))
                Button(AureaText.t("marker_at_playhead")) { frameText = String(model.status.playhead) }
                MarkerExtraFields(durationText: $durationText, comment: $comment)
                HStack(spacing: 0) {
                    let chosen = MarkerColors.legacyIndex(color)
                    ForEach(Array(palette.enumerated()), id: \.offset) { index, packed in
                        Button { color = packed } label: {
                            Circle().fill(markerTint(packed)).frame(width: chosen == index ? 32 : 22, height: chosen == index ? 32 : 22)
                                .frame(maxWidth: .infinity).frame(height: 44)
                        }.buttonStyle(.borderless).accessibilityLabel(AureaText.t("marker_color", index + 1))
                            .accessibilityIdentifier("marker.color.\(index)")
                    }
                }
                Text(AureaText.t(failure ? "marker_error" : "marker_hint")).font(.footnote)
                if !isNew {
                    Button(AureaText.t("common_delete"), role: .destructive) { model.deleteMarker(original); dismiss() }
                }
            }
            .navigationTitle(AureaText.t("marker_edit"))
            .onAppear {
                guard !loadedDetails else { return }
                loadedDetails = true
                if !isNew, let details = model.markerDetails(original) { durationText = String(details.0); comment = details.1 }
            }
            .toolbar {
                ToolbarItem(placement: .cancellationAction) { Button(AureaText.t("common_cancel")) { dismiss() } }
                ToolbarItem(placement: .confirmationAction) {
                    Button(AureaText.t("common_save")) {
                        let length = Int64(durationText.isEmpty ? "0" : durationText)
                        if let target = Int64(frameText), let length, length >= 0,
                           model.editMarkerFull(from: isNew ? -1 : original, to: target, color: color, label: name,
                                                duration: length, comment: comment) { dismiss() }
                        else { failure = true }
                    }
                }
            }
        }
    }
}

// =============================================================================
// Timeline do AE (EngineAeTimeline.cpp): duração/comentário das marcas, o
// editor da marca de CAMADA, o passo do "Escalonar" e a área de trabalho. O
// mesmo do Android (editor/timeline/AeTimeline.kt).
// =============================================================================

/// Duração (quadros, com o tempo ao lado) e comentário de uma marca.
struct MarkerExtraFields: View {
    @EnvironmentObject private var model: AureaModel
    @Binding var durationText: String
    @Binding var comment: String
    var body: some View {
        TextField(AureaText.t("aet_marker_duration"), text: $durationText).keyboardType(.numberPad)
            .onChange(of: durationText) { value in
                let digits = String(value.filter(\.isNumber).prefix(9))
                if digits != value { durationText = digits }
            }
            .accessibilityIdentifier("marker.duration")
        Text(Timecode.format(Int32(clamping: max(0, Int64(durationText) ?? 0)), Float(model.compositionFps)))
            .font(.footnote).foregroundColor(.secondary)
        TextField(AureaText.t("aet_marker_comment"), text: $comment, prompt: Text(AureaText.t("aet_marker_comment_hint")), axis: .vertical)
            .lineLimit(2...4)
            .onChange(of: comment) { value in if value.count > 1000 { comment = String(value.prefix(1000)) } }
            .accessibilityIdentifier("marker.comment")
    }
}

/// Editor da marca da CAMADA (anda com o clipe; `thisLayer.marker` lê). Nova só no Salvar.
struct LayerMarkerEditorSheet: View {
    @EnvironmentObject private var model: AureaModel
    @Environment(\.dismiss) private var dismiss
    let layer: Int64
    let original: Int64
    let isNew: Bool
    @State private var name = ""
    @State private var frameText: String
    @State private var durationText = "0"
    @State private var comment = ""
    @State private var color: UInt32 = MarkerColors.engineDefault
    @State private var failure = false
    @State private var loaded = false
    private let palette: [UInt32] = MarkerColors.legacy.map { MarkerColors.pack($0) }
    init(layer: Int64, frame: Int64, isNew: Bool) {
        self.layer = layer
        original = frame
        self.isNew = isNew
        _frameText = State(initialValue: String(frame))
    }
    var body: some View {
        NavigationView {
            Form {
                if let row = model.layers.first(where: { $0.id == layer }) { Text(row.name).font(.footnote).foregroundColor(.secondary) }
                TextField(AureaText.t("marker_name"), text: $name, prompt: Text(AureaText.t("marker_name_hint")))
                    .onChange(of: name) { value in if value.count > 200 { name = String(value.prefix(200)) } }
                    .accessibilityIdentifier("layerMarker.name")
                TextField(AureaText.t("marker_frame"), text: $frameText).keyboardType(.numberPad)
                Text(Timecode.format(Int32(clamping: max(0, Int64(frameText) ?? 0)), Float(model.compositionFps)))
                Button(AureaText.t("marker_at_playhead")) { frameText = String(model.status.playhead) }
                MarkerExtraFields(durationText: $durationText, comment: $comment)
                HStack(spacing: 0) {
                    let chosen = MarkerColors.legacyIndex(color)
                    ForEach(Array(palette.enumerated()), id: \.offset) { index, packed in
                        Button { color = packed } label: {
                            Circle().fill(markerTint(packed)).frame(width: chosen == index ? 32 : 22, height: chosen == index ? 32 : 22)
                                .frame(maxWidth: .infinity).frame(height: 44)
                        }.buttonStyle(.borderless).accessibilityLabel(AureaText.t("marker_color", index + 1))
                            .accessibilityIdentifier("layerMarker.color.\(index)")
                    }
                }
                Text(AureaText.t(failure ? "marker_error" : "aet_layer_marker_hint")).font(.footnote)
                if !isNew {
                    Button(AureaText.t("common_delete"), role: .destructive) { model.deleteLayerMarker(layer, frame: original); dismiss() }
                        .accessibilityIdentifier("layerMarker.delete")
                }
            }
            .navigationTitle(AureaText.t("aet_layer_marker_edit"))
            .onAppear {
                guard !loaded else { return }
                loaded = true
                guard !isNew else { return }
                if let text = model.layerMarkerText(layer, frame: original) { name = text.0; comment = text.1 }
                if let item = model.layerMarker(layer, at: original) { durationText = String(item.duration); color = item.color }
            }
            .toolbar {
                ToolbarItem(placement: .cancellationAction) { Button(AureaText.t("common_cancel")) { dismiss() } }
                ToolbarItem(placement: .confirmationAction) {
                    Button(AureaText.t("common_save")) {
                        let length = Int64(durationText.isEmpty ? "0" : durationText)
                        if let target = Int64(frameText), let length,
                           model.editLayerMarker(layer, from: isNew ? -1 : original, to: target, color: color, label: name,
                                                 duration: length, comment: comment) { dismiss() }
                        else { failure = true }
                    }.accessibilityIdentifier("layerMarker.save")
                }
            }
        }
    }
}

/// O passo do "Escalonar" (`Engine::stagger_layers`): −/+ em quadros, camadas ou só keyframes.
struct StaggerStepperView: View {
    @EnvironmentObject private var model: AureaModel
    @State private var step = 3
    @State private var keysOnly = false
    private var enabled: Bool { model.layers.filter { model.selection.contains($0.id) && !$0.locked }.count >= 2 }
    var body: some View {
        HStack(spacing: 6) {
            Text(AureaText.t("aet_stagger")).font(.system(size: 13)).foregroundColor(AureaColors.text)
            Button { step = Self.next(step, -1) } label: { Text("−").font(.system(size: 18)).frame(width: 36, height: 44) }
                .buttonStyle(.plain).accessibilityLabel(AureaText.t("aet_stagger_less")).accessibilityIdentifier("stagger.minus")
            Text("\(step)").font(.system(size: 14)).frame(width: 40)
                .accessibilityLabel(AureaText.t("aet_stagger_step_value", step)).accessibilityIdentifier("stagger.value")
            Button { step = Self.next(step, 1) } label: { Text("+").font(.system(size: 18)).frame(width: 36, height: 44) }
                .buttonStyle(.plain).accessibilityLabel(AureaText.t("aet_stagger_more")).accessibilityIdentifier("stagger.plus")
            Toggle(AureaText.t("aet_stagger_keys_only"), isOn: $keysOnly).font(.system(size: 12)).fixedSize()
                .accessibilityIdentifier("stagger.keysOnly")
            Spacer(minLength: 0)
            Button(AureaText.t("aet_stagger_apply")) { model.staggerSelection(step: step, keysOnly: keysOnly) }
                .disabled(!enabled).font(.system(size: 13)).padding(.horizontal, 10).frame(height: 36)
                .background(AureaColors.surfaceHigh, in: RoundedRectangle(cornerRadius: 8))
                .accessibilityIdentifier("stagger.apply")
        }.padding(.horizontal, 8)
    }
    /// O mesmo contador do Android (`Stagger.step`): nunca para no 0 e fica em [−120, 120].
    static func next(_ current: Int, _ delta: Int) -> Int {
        var value = min(120, max(-120, current + delta))
        if value == 0 { value = delta > 0 ? 1 : -1 }
        return value
    }
}

/// Como o relógio (MM:SS:FF) aparece sobre o cabeçote: sublinhado (editor
/// principal) ou numa caixa com borda no destaque (estado da camada/efeitos).
enum TimecodeStyle { case underline, box }

/// Relatório #10: a escala da fonte do sistema (corpo / 17), lida uma vez e refeita só
/// quando a pessoa muda o tamanho do texto.
@MainActor
enum TimelineFontScale {
    private static var cached: CGFloat?
    private static var observer: NSObjectProtocol?
    static var current: CGFloat {
        if let cached { return cached }
        let value = UIFont.preferredFont(forTextStyle: .body).pointSize / 17
        cached = value
        if observer == nil {
            observer = NotificationCenter.default.addObserver(forName: UIContentSizeCategory.didChangeNotification,
                                                              object: nil, queue: .main) { _ in TimelineFontScale.cached = nil }
        }
        return value
    }
}

@MainActor
struct TimelineView: View {
    @EnvironmentObject private var model: AureaModel
    /// Camada escolhida com a doca aberta (layout de celular): a timeline vira a
    /// fileira única dela, como com painel aberto (EditorScreen.kt `compactDock`).
    var compactDock = false
    /// 0.3.6: a base da timeline coberta pelo painel por cima (doca, painel, adicionar):
    /// a camada escolhida rola para ficar à vista acima dele (par do `obscuredBottom` do Android).
    var obscuredBottom: CGFloat = 0
    /// 1.1.6: com uma camada escolhida a timeline continua com todas ("as outras somem").
    // 19/12/2026 (pedido do dono: idêntico ao AM 5.0.273): com a v2, escolher uma camada recolhe
    // a timeline para a faixa dela, como no Alight Motion; o chip volta a mostrar todas.
    @State private var showAllLayers = !UiV2.shared.ligada
    /// Estilo do relógio sobre o cabeçote (o mesmo parâmetro do Android).
    var timecodeStyle: TimecodeStyle = .underline
    var floatingCurve = false
    /// O cabeçote a cada quadro da tela durante o play (ver `PlayheadClock`).
    @EnvironmentObject private var clock: PlayheadClock
    @State private var pps = Zoom.defaultPPS
    @State private var scrollY: CGFloat = 0
    @State private var heldView: Double?
    /// UI v2: o elástico das pontas, em px já amortecidos (`Elastic`). overX < 0 = a vista passou do
    /// começo; overY < 0 = a lista passou do topo. O tempo e o cabeçote não saem do lugar.
    @State private var overX: CGFloat = 0
    @State private var overY: CGFloat = 0
    @State private var springX = false
    @State private var springY = false
    @State private var springVX: CGFloat = 0
    @State private var springVY: CGFloat = 0
    @State private var motion = TimelineMotionV2()
    @State private var gesture: Interaction?
    @State private var pinchPPS = Zoom.defaultPPS
    @State private var pinching = false
    /// UI v2: o quadro que estava sob os dedos no começo da pinça (nil = pinça da v1).
    @State private var pinchFocusFrame: Double?
    @State private var guide = Snap.none
    @State private var selectedKey: (layer: Int64, frame: Int32, track: TimelineTrack?)?
    @State private var reorderSource = -1
    @State private var reorderTarget = -1
    @State private var reorderTop: CGFloat = 0
    @State private var reorderGrabOffset: CGFloat = 0
    /// Arrasto vertical de UM trecho (como na referência): o trecho no ar (0 = nenhum),
    /// o topo dele na janela (segue o dedo), a fileira de onde saiu e onde cai.
    @State private var liftId: Int64 = 0
    @State private var liftTop: CGFloat = 0
    @State private var liftGrabOffset: CGFloat = 0
    @State private var liftSource = -1
    @State private var liftDrop = TimelineRowDrop.Target.none
    @State private var scrollVelocity: CGFloat = 0
    @State private var lastPointer = CGPoint.zero
    @State private var pendingPointer = false
    @State private var mediaDirty = false
    /// Otimização geral: marcar mídia para reler liga o relógio da timeline (`ticker`).
    private var mediaNeedsRefresh: Bool {
        get { mediaDirty }
        nonmutating set {
            mediaDirty = newValue
            if newValue { ticker.wake() }
        }
    }
    @State private var thumbnails: [Int64: [MediaTile]] = [:]
    /// Miniatura do quadradinho da pílula (imagem/vídeo), por fileira.
    @State private var pillThumbs: [Int64: UIImage] = [:]
    @State private var waves: [Int64: TimelineWaveStrip.Entry] = [:]
    @State private var markers: [Marker] = []
    @State private var markersRevision: UInt32 = .max
    @State private var markersFrames: [Int64] = []
    /// Camadas com as trilhas abertas: VÁRIAS de uma vez, cada uma com o seu ▸/▾.
    /// Omega (área 03, D-1): moram no modelo — o ⋮ da camada abre e fecha.
    private var expandedLayers: Set<Int64> {
        get { model.timelineExpandedLayers }
        nonmutating set { model.timelineExpandedLayers = newValue }
    }
    /// Trilhas de grupo (Posição, Escala...) abertas nos eixos.
    @State private var openGroups: Set<TimelineLaneGroupKey> = []
    /// Retângulo da seleção de losangos (cantos no CONTEÚDO: frame e y com a rolagem).
    @State private var boxRect: (f0: Double, y0: CGFloat, f1: Double, y1: CGFloat)?
    @State private var rowCache = TimelineRowCache()
    @State private var rowLayoutCache = TimelineRowLayoutCache()
    /// Otimização geral: os efeitos das camadas com trilhas abertas (ver `TimelineLaneEffects`).
    @State private var laneEffects = TimelineLaneEffects()
    @State private var thumbCache = TimelineThumbStrip()
    @State private var waveCache = TimelineWaveStrip(capacity: 2048)
    /// Auto-rolagem nas bordas virou scrub do motor (par do Android `holdView`):
    /// abre um scrub só na primeira volta e fecha no `finish`.
    @State private var autoScrubbing = false
    /// Rolagem da lista inteira guardada enquanto a fileira compacta está à vista
    /// (`TimelineCompactScroll`): sair do compacto volta para ela.
    @State private var compactSavedScroll: CGFloat?
    /// Fade das fileiras novas (`TimelineRowFade`): camada nascida → instante
    /// (systemUptime). A leitura anterior das camadas e o projeto dela.
    @State private var rowBornState: [Int64: TimeInterval] = [:]
    /// Otimização geral: uma fileira nascendo liga o relógio (o fade anda a cada tique).
    private var rowBorn: [Int64: TimeInterval] {
        get { rowBornState }
        nonmutating set {
            rowBornState = newValue
            if !newValue.isEmpty { ticker.wake() }
        }
    }
    @State private var fadeKnown: [Int64]?
    @State private var fadeProject = ""
    /// Relógio do fade: muda a cada tique enquanto há fileira nascendo (redesenha).
    @State private var fadeClock: TimeInterval = 0
    // Relatório #10: `m` é lido centenas de vezes por quadro; a escala da fonte vem do
    // cache (antes cada leitura criava uma UIFont).
    private var m: TimelineMetrics { TimelineMetrics(fontScale: EditorTimelineRefresh.enabled ? TimelineFontScale.current : 1) }
    private var haptics: TimelineHaptics { TimelineHaptics.shared }
    // Relatório #10: o relógio de 60 Hz é um só por timeline. Com `let`, cada vez que a
    // view era refeita (todo quadro do scroll) nascia um Timer novo e o onReceive
    // reassinava: o tique atrasava ou nem chegava enquanto o dedo mexia.
    // Otimização geral: ele só roda com trabalho por quadro (gesto, inércia, fade,
    // pulso, miniaturas por vir); parado, nenhum tique acorda a main (`TimelineTicker`).
    @State private var ticker = TimelineTicker()

    private struct MediaTile { var localFrame: Double; var width: CGFloat; var image: UIImage }
    /// 0.3.2: `label` = o nome da marca ("" = sem nome), desenhado na régua.
    private struct Marker { var frame: Int32; var packedColor: UInt32; var kind: UInt32; var label: String = "" }
    /// `.keys`: arrasto de um losango ESCOLHIDO — a seleção de keyframes inteira anda junta.
    /// `.step`: fileira compacta — o arrasto vertical passa pelas camadas (roda).
    /// `.box`: modo "Selecionar" — arrastar no vazio desenha o retângulo de seleção dos losangos.
    /// `.lift`: toque longo + vertical num trecho — só ELE sobe/desce (a linha não vai junto).
    /// `.stretch`: Omega (P1-8) — a alça de velocidade do foco (prévia; o motor estica ao soltar).
    /// `.workArea`: timeline do AE — uma alça da área de trabalho na régua.
    private enum Mode { case scrub, scroll, step, move, trimStart, trimEnd, key, keys, reorder, hold, blocked, box, lift, sweep, stretch, workArea, bar }
    /// Timeline do AE: rascunho do arrasto da alça (−1 início, 1 fim) que o pintor desenha.
    @State private var workAreaDraft: [Int64]?
    @State private var workAreaHandle = 0
    private struct CaptionTrim {
        let layer: Int64
        let block: Int64
        let start: Int64
        let end: Int64
        let lower: Int64
        let upper: Int64
        let pointer: Double
        let left: Bool
        var sent: Int64
    }
    @State private var captionTrim: CaptionTrim?
    /// Varredura do modo de escolher várias camadas: as que o dedo já somou.
    @State private var sweepSeen = Set<Int64>()
    /// 0.5.3 (grupo aberto na timeline): dois toques na camada de dentro entram no grupo;
    /// o toque longo no corpo dela começa o mover depois de o dedo andar.
    @State private var lastInnerTap: GroupInnerKey?
    @State private var lastInnerTapAt: TimeInterval = 0
    @State private var pendingInnerLift = false
    // --- Omega 0.3.2 (área 03) ------------------------------------------------------
    /// Clipes levantados no mover (pulso e sombra forte) e o começo do pulso.
    @State private var movingIds = Set<Int64>()
    @State private var liftStart: TimeInterval = 0
    /// Relógio do pulso de 130 ms: muda a cada tique enquanto ele dura (redesenha).
    @State private var pulseClock: TimeInterval = 0
    /// Régua em realce no mover: início/fim originais e os novos.
    @State private var moveOrig: (start: Int32, end: Int32)?
    @State private var moveNew: (start: Int32, end: Int32)?
    /// Alças do foco: 0 em repouso, 1 tocada, 2 arrastando, 3 escondidas (o clipe anda).
    @State private var handleState = 0
    /// Prévia da alça de velocidade: a camada e o início/fim novos.
    @State private var stretch: (id: Int64, start: Int32, end: Int32)?
    /// Inércia do scrub (P1-4): pt/s no eixo do tempo; o scrub do motor fica aberto até parar.
    @State private var scrubVelocity: CGFloat = 0
    @State private var scrubFlinging = false
    /// Depois do olho, um toque nestes 200 ms não sai do foco.
    @State private var eyeToggledAt: TimeInterval = 0
    /// O último toque no clipe: o segundo logo depois revela as trilhas.
    @State private var lastBodyTap: Int64 = -1
    @State private var lastBodyTapAt: TimeInterval = 0
    /// A camada que estava no foco (o fade de 600 ms ao voltar à visão geral).
    @State private var focusedLayer: Int64?
    /// Clipe levantado pelo toque longo e ainda parado: o arrasto (só no tempo) o move;
    /// soltar sem mover não faz nada e a pinça não escolhe nada (par do Android).
    @State private var pendingLift: Int64?
    /// Menu ancorado na aba do tempo atual (P1-3, segurar o relógio).
    @State private var timeMenuOpen = false
    /// Layouts dos rótulos (reticências no meio), por camada e largura em degraus.
    @State private var omegaText = TimelineOmegaTextCache()
    private struct Interaction {
        var mode: Mode
        var start: CGPoint
        var view: Double
        var scroll: CGFloat
        var row: TimelineRow?
        var hit: TimelineHit
        var selection: [LayerItem]
        var snapTargets: [Int32]
        var keyIndex: Int = -1
        var keyFrame: Int32 = 0
        var movingKeys: [KeyframeItem] = []
        var movingAdjustmentSummary = false
        var keyLimits: (lo: Int32, hi: Int32) = (0, 0)
        /// `.keys`: instante do losango pego no começo (keyFrame = grabFrame + sentDelta).
        var grabFrame: Int32 = 0
        var sentDelta: Int32 = 0
        /// `.move` numa linha magnética: último ALVO absoluto já enviado ao
        /// motor (a reordenação é medida em frame, não em deslocamento).
        var sentFrame: Int64 = -1
        /// `.box`: a seleção de keyframes do começo do arrasto (o retângulo SOMA a ela).
        var boxBase: TimelineKeySelection?
        var undoOpen = false
        /// Teto da auto-rolagem deste gesto (`GestureLimit`), congelado no começo:
        /// o `navigationEnd` vivo cresce com o próprio clipe arrastado e virava catraca.
        var limit: Int64 = GestureLimit.none
        /// Omega: a duração da camada no começo do aparar/esticar (a "Mudança" da barra de info).
        var originalDuration: Int32 = 0
    }
    /// Painel aberto: sempre a fileira única. Doca aberta: a fileira única SÓ
    /// sem trilhas de propriedade abertas e fora do modo de escolher keyframes —
    /// senão a timeline volta inteira e dá para mexer (par do Timeline.kt).
    /// Toque na régua com um painel aberto (par do Android `closePanelFromRuler`): fecha o
    /// painel e consome o toque, sem levar o cursor. Devolve se fechou.
    private func rulerClosesPanel() -> Bool {
        guard model.panel != .none && model.panel != .dock else { return false }
        if ProcessInfo.processInfo.systemUptime - eyeToggledAt < 0.2 { return true }
        selectedKey = nil
        model.clearTimelineKeySelection()
        model.panel = .none
        UISelectionFeedbackGenerator().selectionChanged()
        return true
    }

    /// 18/12 (pedido do dono, par do Android `leaveSelectionFromRuler`): com camada escolhida,
    /// o toque na régua ou no tempo só desfaz a seleção; o cursor não anda. Escolhendo várias,
    /// o lote só sai pelo "Concluir". Devolve se consumiu o toque.
    private func rulerLeavesSelection() -> Bool {
        guard !model.selection.isEmpty, !model.timelineLayerSelectMode else { return false }
        if ProcessInfo.processInfo.systemUptime - eyeToggledAt < 0.2 { return true }
        selectedKey = nil
        model.clearTimelineKeySelection()
        model.editorBackFromTimeline()
        UISelectionFeedbackGenerator().selectionChanged()
        return true
    }

    private var compact: Bool {
        // 1.2.4 (item 6, visto no emulador Android): a camada de dentro de um grupo aberto escolhida deixa a
        // timeline inteira. A fileira única achava a camada pelo id e caía numa de FORA com o mesmo id.
        guard !floatingCurve, !showAllLayers, model.groupInnerSelection == nil else { return false }
        let panel = model.sheetContent == .panel || model.sheetContent == .curve
        let dock = compactDock && model.sheetContent == .dock
        return timelineCompact(panel: panel, dock: dock, tracksOpen: dock && tracksOpen,
                               selectingKeys: model.timelineKeySelectMode || model.timelineLayerSelectMode)
    }
    /// Compacta só por causa da doca (a calha abre as trilhas em vez de sair).
    private var compactByDock: Bool { compact && compactDock && model.sheetContent == .dock }
    /// Trilhas abertas de uma camada que ainda existe.
    private var tracksOpen: Bool {
        guard !expandedLayers.isEmpty else { return false }
        return model.layers.contains { expandedLayers.contains($0.id) }
    }
    private var fps: Float { TimeAxis.safeFps(Float(model.compositionFps)) }
    /// Chave do zoom/rolagem guardados: o projeto aberto.
    private var memoryKey: String { model.projectURL?.path ?? model.projectName }
    private var ppf: CGFloat { TimeAxis.pxPerFrame(pps: pps, density: 1, fps: fps) }
    /// A vista sem o elástico: o tempo sob o cabeçote.
    private var restFrame: Double { heldView ?? clock.view }
    private var viewFrame: Double { overX == 0 ? restFrame : restFrame + Double(overX / max(0.0001, ppf)) }
    /// A rolagem à vista: a da lista mais o elástico da ponta enquanto ele dura.
    private var shownScroll: CGFloat { compact ? 0 : scrollY + overY }
    private var focusTracks: [TimelineTrack]? {
        model.panel == .curve ? [TimelineTrack(property: Int(model.curveProperty), effect: model.curveEffect, param: model.curveParam)] : model.timelineFocus
    }
    private var rowLayout: TimelineRowLayout {
        let compact = self.compact
        let focus = focusTracks
        let expanded = compact ? [] : expandedLayers
        let layerHeight = m.row
        // Otimização geral: as trilhas abertas só se refazem quando os EFEITOS delas
        // mudam (antes, a cada revisão do modelo, mexendo em qualquer camada).
        let key = TimelineRowLayoutCache.Key(
            model: ObjectIdentifier(model), rowsRevision: model.timelineRowsRevision,
            effectRevision: expanded.isEmpty ? 0 : laneEffects.refresh(model, expanded: expanded),
            compact: compact, hideShy: model.hideShy, primary: compact || focus != nil ? model.primarySelection : nil,
            focusedTracks: focus, expanded: expanded, openGroups: expanded.isEmpty ? [] : openGroups,
            rowHeight: layerHeight, laneHeight: timelineLaneHeight)
        return rowLayoutCache.get(key) {
            TimelineRowLayout(rows: buildRows(compact: compact, focus: focus, expanded: expanded)) { row in
                rowHeight(row, standardHeight: layerHeight)
            }
        }
    }

    private var rows: [TimelineRow] { rowLayout.rows }

    private func buildRows(compact: Bool, focus: [TimelineTrack]?, expanded: Set<Int64>) -> [TimelineRow] {
        let cached = rowCache.build(model.layers, model.keyframes)
        let all = rowCache.focused(cached, id: model.primarySelection, tracks: focus, layers: model.layers, keys: model.keyframes)
        // Uma fileira por LINHA. No compacto, a linha inteira da escolhida: depois
        // de um split os dois pedaços continuam à vista (só o trecho escolhido
        // fazia a metade nova sumir, e o corte parecia não ter funcionado).
        // Omega (P0-1): uma camada por linha, sem mudar o motor (o `trackId` fica).
        let lines = EditorTimelineRefresh.enabled ? timelineLayerRows(all, perLayer: true)
            : rowCache.shared(all, focus: model.primarySelection, tracks: focus)
        // AE "Ocultar camadas tímidas": depois do cache das linhas (a chave não muda a geração dele).
        let shared = timelineWithoutShy(lines, hide: model.hideShy)
        if compact {
            guard let primary = model.primarySelection else { return [] }
            // Omega (P1-7): o foco mostra SÓ a linha da camada escolhida.
            if EditorTimelineRefresh.enabled { return shared.filter { $0.track == nil && $0.id == primary } }
            return shared.filter { $0.segment(primary) != nil }
        }
        let lanes = laneEffects
        let withLanes = expandedTimelineRows(shared, expanded: expanded, openGroups: openGroups, keys: model.keyframes, effects: { id in
            lanes.effects(model, id)
        })
        // 0.5.3: grupos abertos NA timeline (o conteúdo recuado embaixo de cada um).
        let inner = model.groupInnerRows
        guard !inner.isEmpty else { return withLanes }
        // 1.2.4 (item 6): a camada de dentro escolhida mostra os losangos dela.
        let innerSelection = model.groupInnerSelection
        let innerKeys = innerSelection.flatMap { model.keysForLayer($0.layer) } ?? []
        return timelineWithInlineGroups(withLanes, inner: innerGroupTimelineRows(inner, selection: innerSelection, keys: innerKeys))
    }
    /// 0.5.3: a linha está escolhida — a de dentro de um grupo pela seleção interna (os ids se repetem).
    private func isRowSelected(_ row: TimelineRow) -> Bool {
        row.inner ? model.groupInnerSelection == GroupInnerKey(group: row.group, layer: row.id) : model.selection.contains(row.id)
    }
    /// 0.5.3: a linha de dentro (grupo, camada) como está agora.
    private func innerRow(group: Int64, id: Int64) -> TimelineRow? {
        rows.first { $0.inner && $0.group == group && $0.id == id }
    }
    private func x(_ frame: Double, width: CGFloat) -> CGFloat {
        TimeAxis.xOf(frame: frame, view: viewFrame, pxPerFrame: ppf, centerX: width / 2)
    }
    private func frame(_ x: CGFloat, width: CGFloat) -> Double {
        TimeAxis.frameAt(x: x, view: viewFrame, pxPerFrame: ppf, centerX: width / 2)
    }
    private func maxScroll(_ height: CGFloat) -> CGFloat {
        // 0.3.6: a parte coberta pelo painel por cima não conta como vista.
        compact ? 0 : max(0, (rowLayout.tops.last ?? 0) + m.bottomPad - (height - m.rowsTop - max(0, obscuredBottom)))
    }

    /// 0.3.6: o zoom inicial do projeto (ajustar à duração) só com a timeline JÁ
    /// medida. Com a largura ainda 0 (primeiro passe do layout logo depois de abrir
    /// o projeto) o ajuste dava o zoom mínimo e os clipes sumiam; a medida chega
    /// pelo `onChange(of: size)`. Devolve se o zoom ficou decidido.
    @discardableResult
    private func initialZoom(size: CGSize) -> Bool {
        if let saved = TimelineViewMemory.state[memoryKey] {
            pps = saved.pps; scrollY = min(saved.scrollY, maxScroll(size.height))
            // Nasceu já compacta (painel aberto): a rolagem da lista fica guardada para a volta.
            if compact { compactSavedScroll = saved.scrollY }
            return true
        }
        guard size.width > 0, size.height > 0 else { return false }
        let seconds = CGFloat(model.compositionDuration) / CGFloat(fps)
        if seconds >= Zoom.autoFitMinSeconds { pps = Zoom.autoFit(availableDp: size.width - 32, seconds: seconds) }
        TimelineViewMemory.state[memoryKey] = (pps, scrollY)
        return true
    }

    var body: some View {
        GeometryReader { geometry in
            let size = geometry.size
            let fadeNow = fadeClock
            let pulseNow = pulseClock
            Canvas { context, canvasSize in
                // Omega 0.3.2 (área 03): a timeline da referência tem o pintor dela.
                if EditorTimelineRefresh.enabled {
                    drawOmega(&context, size: canvasSize, now: fadeNow, pulse: pulseNow)
                } else {
                    drawRows(&context, size: canvasSize, now: fadeNow)
                    drawRuler(&context, size: canvasSize)
                    drawPreviewBuffer(&context, size: canvasSize)
                    drawPlayhead(&context, size: canvasSize)
                }
            }
            .accessibilityChildren {
                // Otimização geral: os filhos por camada existem sempre (VoiceOver, Controle
                // Assistivo, Controle por Voz), mas só se refazem quando a lista, os nomes,
                // a visibilidade ou a seleção mudam (`TimelineLayerA11y`), não a cada
                // publicação do modelo.
                TimelineLayerA11y(key: TimelineLayerA11yKey(revision: model.layerA11yRevision, selection: model.selection,
                                                            omega: EditorTimelineRefresh.enabled)) {
                if EditorTimelineRefresh.enabled { omegaLayerAccessibility }
                else { ForEach(model.layers) { layer in
                    Button(layer.name) { model.selectTimelineLayer(layer.id) }
                        .accessibilityValue(AureaText.t(layer.visible ? "common_on" : "common_off"))
                        .accessibilityAddTraits(model.selection.contains(layer.id) ? .isSelected : [])
                        .accessibilityAction(named: Text(AureaText.t(layer.visible ? "editor_ocultar_camada" : "editor_mostrar_camada"))) {
                            model.engine.setLayer(layer.id, visible: !layer.visible); model.refreshModel(force: true)
                        }
                        .accessibilityIdentifier("timeline.layer.\(layer.id)")
                    if layer.clipToBelow {
                        // Mesmo id do Android: o leitor de tela ouve a máscara de recorte.
                        Text(layer.name + ": " + AureaText.t("editor_recortada_camada_abaixo"))
                            .accessibilityIdentifier("timeline.layer.\(layer.id).clip")
                    }
                } }
                }
                .equatable()
                if EditorTimelineRefresh.enabled { omegaTimeAccessibility }
                if !model.previewBufferRanges.isEmpty {
                    Text(AureaText.t("preview_buffer_timeline", model.previewTimelineCachedFrames))
                        .accessibilityIdentifier("timeline.preview.buffer")
                }
            }
            // 1.2.5: imagem de fundo dos Ajustes, só desenho, entre o fundo e as faixas.
            .background(AppBackdropLayer(surface: .timeline))
            .background(EditorTimelineRefresh.enabled ? AureaColors.editorCanvas : AureaTimeline.background)
            .overlay {
                TimelineGestureSurface(
                    tap: { point, origin in tap(point, width: size.width, origin: origin) },
                    pan: { state, start, point, velocity in pan(state, start: start, point: point, velocity: velocity, size: size) },
                    hold: { state, start, point in hold(state, start: start, point: point, size: size) },
                    pinch: { state, scale, focus, touches in pinch(state, scale, focus, touches: touches, width: size.width) },
                    // Omega (P1-1/P1-7): o prazo do toque longo depende do alvo.
                    holdDuration: { point in
                        // O dedo acabou de descer: a barra de rolagem pede um instante parado antes do arrasto.
                        motion.touchDownAt = ProcessInfo.processInfo.systemUptime
                        motion.height = size.height
                        return omegaHoldDuration(point, width: size.width)
                    }
                )
            }
            // Por cima da superfície de gestos: o toque num botão não chega à timeline.
            .overlay(alignment: keyBarAlignment) { keyActionBar }
            // 0.3.3 recursos: a barra do "Selecionar várias" da 0.3.2 volta (contador ·
            // Todas · Limpar · Concluir). Na Omega fica logo acima da barra flutuante da
            // seleção múltipla (42 + 6), que mora na base da zona. Par do Android.
            .overlay(alignment: .bottom) { layerPickBar.padding(.bottom, EditorTimelineRefresh.enabled ? 48 : 0) }
            // 17/12 (vídeo do Alight): a leitura do gesto mora na barra de reprodução (TransportView).
            // Omega (P1-3): a âncora do menu do tempo atual (a zona de 100 × 38 da aba, sem toque próprio).
            .overlay(alignment: .top) {
                if EditorTimelineRefresh.enabled {
                    Color.clear.frame(width: 100, height: 38).padding(.top, 5).allowsHitTesting(false)
                        .aureaAnchoredMenu(isPresented: $timeMenuOpen, tag: "timeline.currentTime.menu") { omegaTimeMenuEntries() }
                }
            }
            .overlay(alignment: .topLeading) {
                // 0.3.3 recursos: o botão "Todas/Seleção" da 0.3.2 volta: com camada escolhida
                // (foco de uma linha), mostra todas as camadas e volta só à escolhida.
                if !floatingCurve && !model.selection.isEmpty && (EditorTimelineRefresh.enabled
                    ? (model.sheetContent == .dock || model.sheetContent == .panel || model.sheetContent == .curve)
                    : (compactDock || model.sheetContent == .panel || model.sheetContent == .curve)) {
                    // 0.3.4 presets: pílula pequena (24) centrada na faixa da régua; estilo
                    // explícito (o estilo herdado desenhava uma mancha oval cinza que vazava).
                    // Alvo de 44 invisível em volta. Par do Android (Timeline.kt).
                    Button { showAllLayers.toggle() } label: {
                        Text(AureaText.t(showAllLayers ? "timeline_selection_short" : "timeline_all_short"))
                            .font(.aurea(size: 11.5, weight: .semibold)).lineLimit(1)
                            .foregroundStyle(showAllLayers ? AureaColors.accent : AureaColors.text)
                            .padding(.horizontal, 10).frame(height: 24)
                            .background(showAllLayers ? AureaColors.accentDim : AureaColors.chip, in: Capsule())
                            .padding(.horizontal, 8).frame(minWidth: 44).frame(height: 44)
                            .contentShape(Rectangle())
                    }.buttonStyle(AureaPressStyle())
                        .accessibilityLabel(AureaText.t(showAllLayers ? "timeline_selected_only" : "timeline_show_all"))
                        .accessibilityIdentifier("timeline.showAllLayers")
                }
            }
            .onAppear {
                // 1.2.4 (Discord, item 11): o chip Todas/Seleção também volta como estava no
                // projeto (antes voltava ao padrão quando a timeline saía da tela). Par do Android.
                if let saved = TimelineViewMemory.showAll[memoryKey], saved != showAllLayers { showAllLayers = saved }
                // A timeline some e volta (painel, doca, rotação): o zoom e a
                // rolagem do projeto voltam como estavam. Ajustar à duração só
                // na PRIMEIRA vez de cada projeto (par do Android).
                initialZoom(size: size)
                haptics.prepare()
                refreshMarkers()
                refreshMedia(size: size)
                // Miniaturas que não couberam nesta leva chegam nos próximos tiques.
                ticker.wake()
                noteLayers(model.timelineLayerIDs)
                if compact { focusedLayer = model.primarySelection }
                // 0.3.3 recursos: sem a dica "toque no relógio" (o marcador antigo voltou).
            }
            .onChange(of: guide) { snap in if snap != Snap.none { haptics.snap() } }
            .onChange(of: pps) { value in TimelineViewMemory.state[memoryKey] = (value, rememberedScroll) }
            .onChange(of: scrollY) { _ in TimelineViewMemory.state[memoryKey] = (pps, rememberedScroll) }
            .onChange(of: showAllLayers) { value in TimelineViewMemory.showAll[memoryKey] = value }
            .onChange(of: model.timelineLayerIDs) { ids in noteLayers(ids) }
            .onChange(of: model.status.thumbnailGeneration) { _ in mediaNeedsRefresh = true }
            .onChange(of: model.memoryCacheEpoch) { _ in
                thumbCache = TimelineThumbStrip()
                thumbnails = [:]; pillThumbs = [:]
                mediaNeedsRefresh = true
            }
            .onChange(of: model.status.playhead) { _ in mediaNeedsRefresh = true }
            .onChange(of: model.status.modelRevision) { _ in refreshMarkers(); mediaNeedsRefresh = true }
            .onChange(of: model.markerFrames) { _ in refreshMarkers() }
            .onChange(of: scrollY) { _ in mediaNeedsRefresh = true }
            .onChange(of: pps) { _ in mediaNeedsRefresh = true }
            .onChange(of: heldView) { _ in mediaNeedsRefresh = true }
            .onChange(of: size) { next in
                // 0.3.6: a primeira medida de verdade decide o zoom inicial (ver `initialZoom`).
                if TimelineViewMemory.state[memoryKey] == nil { initialZoom(size: next) }
                scrollY = min(scrollY, maxScroll(next.height)); mediaNeedsRefresh = true
                revealSelection(size: next)
            }
            .onChange(of: model.primarySelection) { _ in revealSelection(size: size); mediaNeedsRefresh = true }
            // 0.3.6: a doca/painel abre depois da escolha: a camada sobe para cima dele.
            .onChange(of: obscuredBottom) { _ in revealSelection(size: size) }
            .onChange(of: model.curveSelectedTime) { time in
                if !model.timelineKeyDragActive, let time, let id = model.primarySelection, let row = segmentRow(id),
                   model.canEditTimelineKeyframe(id, property: model.curveProperty, effectId: model.curveEffect) {
                    selectedKey = (id, Keyframes.toTimeline(time, row.start, row.offset),
                        TimelineTrack(property: Int(model.curveProperty), effect: model.curveEffect, param: model.curveParam))
                    // Fora do modo de escolha, a seleção da barra acompanha o keyframe do gráfico.
                    if !model.timelineKeySelectMode, let current = model.timelineKeySelection, current.layer == id {
                        let ref = TimelineKeyRef(property: model.curveProperty, effect: model.curveEffect, param: model.curveParam, time: time)
                        let next = TimelineKeySelection(layer: id, keys: [ref])
                        if next != current { model.timelineKeySelection = next }
                    }
                }
            }
            .onChange(of: compact) { entering in
                // Referência (`originalScrollY`): o compacto zera (uma fileira só) e,
                // ao sair, a lista volta na rolagem em que estava — antes zerava também.
                let next = TimelineCompactScroll.transition(entering: entering, current: scrollY, saved: compactSavedScroll,
                                                            maxScroll: entering ? 0 : maxScroll(size.height))
                scrollVelocity = 0
                compactSavedScroll = next.saved
                scrollY = next.scroll
                mediaNeedsRefresh = true
                // Omega (P1-9): ao voltar do foco, a linha da camada que estava nele surge
                // com o fade de 600 ms (exceto vídeo, como na referência).
                if EditorTimelineRefresh.enabled {
                    if entering { focusedLayer = model.primarySelection }
                    else if let id = focusedLayer {
                        focusedLayer = nil
                        if let layer = model.layers.first(where: { $0.id == id }), TimelineLayerType.of(layer.kind) != .video {
                            let now = ProcessInfo.processInfo.systemUptime
                            rowBorn[id] = now
                            fadeClock = now
                        }
                    }
                }
            }
            .onChange(of: model.primarySelection) { primary in
                if let primary, compact && EditorTimelineRefresh.enabled { focusedLayer = primary }
            }
            .onReceive(ticker.ticks) { _ in tick(size: size) }
            .onDisappear { finishCaptionTrim(); finish(cancelled: true); endScrubFling(); pinching = false; ticker.sleep() }
            .clipped()
        }
        // A timeline não espelha em árabe: quadro 0 à esquerda, o tempo anda
        // para a direita, e as barras de ação por cima seguem o mesmo eixo
        // (par do KeepLtr do TimelineHost). Os gestos (UIKit) já são absolutos.
        .keepLtr()
    }

    // MARK: Barra de ações da seleção de keyframes (par do KeyActionBar do Android)
    /// Com painel aberto (timeline compacta, uma linha) só o "Selecionar" cabe,
    /// por cima da régua; ligar o modo fecha o painel e a barra inteira aparece
    /// embaixo. Todos = todos os keyframes da camada que a timeline mostra;
    /// Colar = no cabeçote; Duplicar = 1 frame depois do último escolhido.
    private var keyBarAlignment: Alignment { compact ? .topTrailing : .bottom }

    @ViewBuilder private var keyActionBar: some View {
        if let selection = model.timelineKeySelection {
            let mode: Bool = model.timelineKeySelectMode
            let count: Int = selection.count
            let title: String = mode ? AureaText.t("panel_selecionar") + " · \(count)" : AureaText.t("panel_selecionar")
            if compact {
                keyAction(title, id: "timeline.keys.select", active: mode) { model.changeTimelineKeySelectMode(!mode) }
                    .background(RoundedRectangle(cornerRadius: 14).fill(Color.black.opacity(0.8)))
                    .padding(.trailing, 6)
            } else {
                // Otimização geral: sem ler o motor no body (o modelo guarda e relê).
                let canPaste: Bool = model.keyClipboardReady
                let canEdit = count > 0 && model.canEditTimelineSelection(selection)
                ScrollView(.horizontal, showsIndicators: false) {
                    HStack(spacing: 0) {
                        keyAction(title, id: "timeline.keys.select", active: mode) { model.changeTimelineKeySelectMode(!mode) }
                        keyAction(AureaText.t("common_all"), id: "timeline.keys.all") { model.selectAllTimelineKeys() }
                        keyAction(AureaText.t("common_copy"), id: "timeline.keys.copy", enabled: count > 0 && !selection.crossLayer) { model.copyTimelineKeys() }
                        keyAction(AureaText.t("common_paste"), id: "timeline.keys.paste", enabled: canPaste) { model.pasteTimelineKeys() }
                        keyAction(AureaText.t("common_duplicate"), id: "timeline.keys.duplicate", enabled: canEdit && !selection.crossLayer) { model.duplicateTimelineKeys() }
                        keyAction(AureaText.t("common_delete"), id: "timeline.keys.delete", enabled: canEdit, danger: true) { model.deleteTimelineKeys() }
                        // Timeline do AE: Easy Ease (F9), só entrada, só saída e escalar no tempo.
                        keyAction(AureaText.t("aet_easy_ease"), id: "timeline.keys.easyEase", enabled: canEdit) { model.easeTimelineKeys(0) }
                        keyAction(AureaText.t("aet_easy_ease_in"), id: "timeline.keys.easyEaseIn", enabled: canEdit) { model.easeTimelineKeys(1) }
                        keyAction(AureaText.t("aet_easy_ease_out"), id: "timeline.keys.easyEaseOut", enabled: canEdit) { model.easeTimelineKeys(2) }
                        keyScaleMenu(enabled: canEdit && count > 1)
                        keyAction(AureaText.t("editor_concluir"), id: "timeline.keys.done") { model.clearTimelineKeySelection() }
                    }
                    .padding(.horizontal, 4)
                }
                .fixedSize(horizontal: false, vertical: true)
                .background(RoundedRectangle(cornerRadius: 14).fill(Color.black.opacity(0.8)))
                .padding(.horizontal, 8)
                .padding(.bottom, 6)
            }
        }
    }

    // MARK: Barra do modo "Selecionar várias camadas" (par do LayerPickBar do Android)
    /// Mesmo desenho da barra dos keyframes: contador, Todas, Limpar e Concluir.
    /// Some quando há keyframes escolhidos (a barra deles manda).
    @ViewBuilder private var layerPickBar: some View {
        if model.timelineLayerSelectMode && model.timelineKeySelection == nil {
            let count: Int = model.selection.count
            ScrollView(.horizontal, showsIndicators: false) {
                HStack(spacing: 0) {
                    keyAction(AureaText.t("panel_selecionar") + " · \(count)", id: "timeline.layers.select", active: true) { model.changeTimelineLayerSelectMode(false) }
                    keyAction(AureaText.t("common_all"), id: "timeline.layers.all", enabled: model.layers.count >= 2) { model.selectAll() }
                    keyAction(AureaText.t("editor_limpar_selecao"), id: "timeline.layers.clear", enabled: count > 0) { model.clearSelection() }
                    keyAction(AureaText.t("editor_concluir"), id: "timeline.layers.done") { model.changeTimelineLayerSelectMode(false) }
                }
                .padding(.horizontal, 4)
            }
            .fixedSize(horizontal: false, vertical: true)
            .background(RoundedRectangle(cornerRadius: 14).fill(Color.black.opacity(0.8)))
            .padding(.horizontal, 8)
            .padding(.bottom, 6)
        }
    }

    /// Timeline do AE: "Escalar tempo" da seleção (em volta do primeiro key): ×½, ×¾, ×1½, ×2.
    private func keyScaleMenu(enabled: Bool) -> some View {
        let factors: [Double] = [0.5, 0.75, 1.5, 2.0]
        let labels: [String] = ["50%", "75%", "150%", "200%"]
        return Menu {
            ForEach(0..<factors.count, id: \.self) { index in
                Button(AureaText.t("aet_keys_scale_to", NSString(string: labels[index]))) { model.scaleTimelineKeys(factors[index]) }
                    .accessibilityIdentifier("timeline.keys.scale.\(labels[index])")
            }
        } label: {
            Text(AureaText.t("aet_keys_scale"))
                .font(.aurea(size: 13))
                .lineLimit(1)
                .foregroundColor(enabled ? Color.white : AureaColors.muted)
                .padding(.horizontal, 12)
                .frame(minWidth: 44, minHeight: 44)
                .contentShape(Rectangle())
        }
        .disabled(!enabled)
        .accessibilityIdentifier("timeline.keys.scale")
    }

    /// Botão da barra: alvo de 44 pt no mínimo.
    private func keyAction(_ title: String, id: String, enabled: Bool = true, active: Bool = false,
                           danger: Bool = false, action: @escaping () -> Void) -> some View {
        let tint: Color
        if !enabled { tint = AureaColors.muted }
        else if danger { tint = AureaColors.danger }
        else if active { tint = AureaColors.accent }
        else { tint = Color.white }
        let fill: Color = active ? AureaColors.accent.opacity(0.28) : Color.clear
        return Button(action: action) {
            Text(title)
                .font(.aurea(size: 13))
                .lineLimit(1)
                .foregroundColor(tint)
                .padding(.horizontal, 12)
                .frame(minWidth: 44, minHeight: 44)
                .background(RoundedRectangle(cornerRadius: 10).fill(fill))
                .contentShape(Rectangle())
        }
        .buttonStyle(.plain)
        .disabled(!enabled)
        .accessibilityIdentifier(id)
    }

    /// O losango principal (âmbar) faz parte da seleção de keyframes?
    private func primaryInKeySelection(_ current: (layer: Int64, frame: Int32, track: TimelineTrack?)) -> Bool {
        guard let keys = model.timelineKeySelection, keys.layer == current.layer, let track = current.track,
              let layer = model.layers.first(where: { $0.id == current.layer }) else { return false }
        let local: Int32 = Keyframes.toLocal(current.frame, layer.startFrame, layer.offsetFrames)
        let ref = TimelineKeyRef(property: UInt32(clamping: track.property), effect: track.effect, param: track.param, time: local)
        return keys.keys.contains(ref)
    }

    /// Instantes da linha com algum keyframe da seleção (paralelo a `instants`); nil = nenhum.
    private func pickedInstants(_ row: TimelineRow) -> [Bool]? {
        guard let selection = model.timelineKeySelection, !selection.on(row.id).isEmpty else { return nil }
        var out = [Bool](repeating: false, count: row.keysAt.count)
        var any = false
        for index in 0..<row.keysAt.count where selection.containsAny(on: row.id, row.keysAt[index]) {
            out[index] = true
            any = true
        }
        return any ? out : nil
    }

    // MARK: Android painter
    /// Régua (0..30): riscos de 1 pt do zero (no cabeçote fixo) para a direita,
    /// base em y 22; rótulos pequenos e apagados; as marcas por cima.
    private func drawRuler(_ context: inout GraphicsContext, size: CGSize) {
        context.fill(Path(CGRect(x: 0, y: 0, width: size.width, height: m.rowsTop)), with: .color(AureaTimeline.background))
        let steps = RulerSteps.of(pps: pps, fps: fps)
        let t0 = frame(0, width: size.width) / Double(fps)
        let t1 = frame(size.width, width: size.width) / Double(fps)
        var major = Path(), minor = Path()
        if t1 >= 0 {
            let first = max(0, Int(floor(max(0, t0) / steps.majorSeconds)))
            let last = max(first, Int(ceil(t1 / steps.majorSeconds)))
            for k in first...last {
                let seconds = Double(k) * steps.majorSeconds
                let px = x(seconds * Double(fps), width: size.width)
                major.move(to: CGPoint(x: px, y: m.tickMajorTop)); major.addLine(to: CGPoint(x: px, y: m.tickBottom))
                if !steps.frameMinors && steps.subdivisions > 1 {
                    for j in 1..<steps.subdivisions {
                        let sx = x((seconds + Double(j) * steps.majorSeconds / Double(steps.subdivisions)) * Double(fps), width: size.width)
                        if sx >= -1 && sx <= size.width + 1 {
                            minor.move(to: CGPoint(x: sx, y: m.tickMinorTop)); minor.addLine(to: CGPoint(x: sx, y: m.tickMinorBottom))
                        }
                    }
                }
                if steps.labels && px >= -40 && px <= size.width {
                    let label = Text(Timecode.rulerLabel(timelineFrame(seconds))).font(.aurea(size: 9, weight: .medium)).monospacedDigit().foregroundColor(AureaTimeline.rulerMajor)
                    context.draw(context.resolve(label), at: CGPoint(x: px + m.tickLabelGap, y: 0), anchor: .topLeading)
                }
            }
            if steps.frameMinors {
                let firstFrame = max(0, Int64(ceil(t0 * Double(fps))))
                let lastFrame = Int64(floor(t1 * Double(fps)))
                if lastFrame >= firstFrame {
                    for f in firstFrame...lastFrame {
                        let sec = Double(f) / Double(fps)
                        if abs(sec - (sec / steps.majorSeconds).rounded() * steps.majorSeconds) * Double(fps) >= 0.5 {
                            let px = x(Double(f), width: size.width)
                            minor.move(to: CGPoint(x: px, y: m.tickMinorTop)); minor.addLine(to: CGPoint(x: px, y: m.tickMinorBottom))
                        }
                    }
                }
            }
        }
        context.stroke(minor, with: .color(AureaTimeline.rulerMinor), lineWidth: m.tickMinorWidth)
        context.stroke(major, with: .color(AureaTimeline.rulerMajor), lineWidth: m.tickMajorWidth)
        drawLegacyMarkers(&context, size: size)
        drawTimecode(&context, size: size)
    }

    /// O marcador da 0.3.2 na régua (também na Omega desde a 0.3.3): triângulo na
    /// cor da marca, fio até os tiques e o nome à direita, cortado antes da
    /// próxima marca (ou da borda) — o mesmo desenho do Android (`drawMarkers`).
    private func drawLegacyMarkers(_ context: inout GraphicsContext, size: CGSize) {
        for (index, marker) in markers.enumerated() {
            let px = x(Double(marker.frame), width: size.width), half = m.tickBottom * 0.28
            // 0.3.2: o nome da marca à direita do triângulo, cortado antes da
            // próxima marca (ou da borda) — o mesmo desenho do Android.
            if !marker.label.isEmpty {
                let nextX = index + 1 < markers.count ? x(Double(markers[index + 1].frame), width: size.width) : size.width
                let left = px + half + 3, avail = min(nextX - half, size.width) - left - 2
                if avail >= 18 && left < size.width {
                    let name = context.resolve(Text(marker.label).font(.system(size: 10, weight: .semibold))
                        .foregroundColor(.white.opacity(0.85)))
                    context.drawLayer { layer in
                        layer.clip(to: Path(CGRect(x: left, y: 0, width: avail, height: m.tickBottom)))
                        layer.draw(name, at: CGPoint(x: left, y: 1), anchor: .topLeading)
                    }
                }
            }
            guard px >= -half && px <= size.width + half else { continue }
            let s = max(marker.kind == 1 ? half * 0.7 : half, 3.5)
            // 0.3.3 recursos: a cor com a correção da área 03 (`MarkerColors.display`).
            let color = markerTint(marker.packedColor)
            var path = Path(); path.move(to: CGPoint(x: px - s, y: 0)); path.addLine(to: CGPoint(x: px + s, y: 0))
            path.addLine(to: CGPoint(x: px, y: s * 1.4)); path.closeSubpath()
            context.fill(path, with: .color(color))
            var line = Path(); line.move(to: CGPoint(x: px, y: s * 1.4)); line.addLine(to: CGPoint(x: px, y: m.tickBottom))
            context.stroke(line, with: .color(color), lineWidth: marker.kind == 1 ? 1 : 1.5)
        }
    }


    private func drawPreviewBuffer(_ context: inout GraphicsContext, size: CGSize) {
        for range in model.previewBufferRanges {
            guard let span = TimelinePreviewBuffer.span(range, view: viewFrame, pxPerFrame: ppf, width: size.width) else { continue }
            let rect = CGRect(x: span.lowerBound, y: m.rulerTicks - TimelinePreviewBuffer.height,
                              width: span.upperBound - span.lowerBound, height: TimelinePreviewBuffer.height)
            context.fill(Path(rect), with: .color(AureaTimeline.previewBuffer))
        }
    }

    /// O relógio na faixa 30..60, centrado no cabeçote, numa ficha escura (0.4.1).
    private func drawTimecode(_ context: inout GraphicsContext, size: CGSize) {
        let text = Timecode.format(Int32(clamping: self.clock.frame), fps)
        let cx = size.width / 2
        // 0.4.1 (mockup "interface 03"): o tempo numa ficha (#141417, fio de 8 %, cantos
        // de 10) com os dígitos no destaque, no lugar do sublinhado branco.
        let clock = Text(text).font(.aurea(size: m.timecodeFont, weight: .bold)).monospacedDigit().foregroundColor(AureaColors.accent)
        let resolved = context.resolve(clock)
        let measured = resolved.measure(in: CGSize(width: size.width, height: m.timecodeBottom))
        let midY = (m.timecodeTop + m.underlineTop) / 2
        let padH: CGFloat = 7
        let chip = CGRect(x: cx - measured.width / 2 - padH, y: midY - measured.height / 2 - 1,
                          width: measured.width + 2 * padH, height: measured.height + 2)
        let chipPath = Path(roundedRect: chip, cornerRadius: 10, style: .continuous)
        context.fill(chipPath, with: .color(Color(red: 0x14 / 255, green: 0x14 / 255, blue: 0x17 / 255)))
        context.stroke(chipPath, with: .color(Color.white.opacity(0.08)), lineWidth: 1)
        context.draw(resolved, at: CGPoint(x: cx, y: midY), anchor: .center)
    }

    /// Fio branco de 1 pt, com a mesma origem temporal dos clipes e losangos.
    /// A faixa do relógio interrompe o fio; a seleção não muda sua posição.
    private func drawPlayhead(_ context: inout GraphicsContext, size: CGSize) {
        let cx = x(clock.view, width: size.width)
        let tint = AureaColors.playhead
        let top = min(m.playheadTop, size.height)
        context.fill(Path(CGRect(x: cx - m.playhead / 2, y: top, width: m.playhead, height: size.height - top)), with: .color(tint))
        context.fill(Path(CGRect(x: cx - m.playhead / 2, y: 0, width: m.playhead, height: m.rulerTicks)), with: .color(tint))
    }

    private func drawRows(_ context: inout GraphicsContext, size: CGSize, now: TimeInterval) {
        var c = context
        c.clip(to: Path(CGRect(x: 0, y: m.rowsTop, width: size.width, height: max(0, size.height - m.rowsTop))))
        let layout = rowLayout
        let visibleRows = layout.rows
        let tops = layout.tops
        let rowsTop = m.rowsTop
        let scroll: CGFloat = shownScroll
        let preview = reorderSource >= 0 && !compact ? Reorder.preview(tops: tops, ids: timelineGroupKeys(visibleRows), source: reorderSource, target: reorderTarget, dragTop: reorderTop - rowsTop + scroll) : nil
        let lifted = preview.flatMap { $0.sourceStart >= 0 ? $0.sourceStart..<$0.sourceEnd : nil }
        let paintIndices = layout.paintOrder(from: scroll, to: scroll + size.height - rowsTop, lifted: lifted)
        if let preview, lifted != nil {
            let y = m.rowsTop + preview.gapTop - scrollY
            c.fill(Path(CGRect(x: 0, y: y, width: size.width, height: m.reorderLine)), with: .color(AureaColors.accent))
        }
        for index in paintIndices {
            let row = visibleRows[index]
            let top = rowsTop + tops[index] - scroll + (preview?.offsets[index] ?? 0)
            let height = tops[index + 1] - tops[index]
            if top + height < rowsTop || top > size.height { continue }
            if lifted?.contains(index) == true {
                let rect = Path(CGRect(x: 0, y: top, width: size.width, height: height))
                c.fill(rect, with: .color(AureaTimeline.background))
                c.fill(rect, with: .color(AureaColors.accent.opacity(0.14)))
            }
            if liftDrop.kind == .join && liftDrop.row == index {
                // A linha que recebe o trecho no ar acende inteira.
                c.fill(Path(CGRect(x: m.headerColumn, y: top, width: size.width - m.headerColumn, height: height)),
                       with: .color(AureaColors.accent.opacity(0.18)))
            }
            // Fileira recém-criada: surge com fade (TimelineRowFade, 600 ms).
            faded(&c, alpha: rowAlpha(row, now: now)) { rc in
                guard let shared = row.shared else {
                    // O trecho no ar sai da fileira dele (é desenhado sob o dedo).
                    if row.id != liftId { drawRow(&rc, row: row, top: top, width: size.width) }
                    return
                }
                // FILEIRA COMPARTILHADA: cada trecho da linha no seu tempo, lado a
                // lado. Os escolhidos por cima — contorno e alças passam por cima do
                // vizinho encostado, que é onde o dedo os pega.
                var onScreen = false, offLeft = false, offRight = false
                for segment in shared {
                    let x0 = x(Double(segment.start), width: size.width), x1 = x(Double(segment.end), width: size.width)
                    if x1 >= -m.barRadius && x0 <= size.width + m.barRadius { onScreen = true }
                    else if x0 > size.width { offRight = true }
                    else { offLeft = true }
                }
                for segment in shared where !model.selection.contains(segment.id) && segment.id != liftId { drawRow(&rc, row: segment, top: top, width: size.width, arrows: false) }
                for segment in shared where model.selection.contains(segment.id) && segment.id != liftId { drawRow(&rc, row: segment, top: top, width: size.width, arrows: false) }
                // Linha inteira fora da janela: UMA seta por lado (legenda nunca teve seta).
                if !onScreen && !model.captionTracks.contains(where: { $0.layer == shared[0].id }) {
                    let tint = AureaTimeline.tone(row.type).stripe.opacity(row.visible ? 0.9 : 0.45)
                    if offRight { drawEdgeArrow(&rc, toRight: true, top: top, width: size.width, tint: tint) }
                    if offLeft { drawEdgeArrow(&rc, toRight: false, top: top, width: size.width, tint: tint) }
                }
            }
        }
        // A PÍLULA de cada fileira, opaca, por cima das barras (elas passam por baixo).
        for index in paintIndices {
            let row = visibleRows[index]
            let rowTop = rowsTop + tops[index] - scroll + (preview?.offsets[index] ?? 0)
            guard rowTop + tops[index + 1] - tops[index] >= rowsTop && rowTop <= size.height else { continue }
            faded(&c, alpha: rowAlpha(row, now: now)) { pc in
                guard let track = row.track else {
                    drawPill(&pc, row: row, rowTop: rowTop, width: size.width)
                    return
                }
                // Trilha de GRUPO: ▸/▾ (tocar abre/fecha os eixos), mais claro; um eixo
                // sob o grupo aberto fica sem glifo (o recuo do nome diz de quem é).
                let cy = rowTop + timelineLaneHeight / 2
                if track.group {
                    let open = openGroups.contains(TimelineLaneGroupKey(layer: row.id, track: track))
                    glyph(&pc, open ? CupertinoGlyph.ChevronDown : CupertinoGlyph.ChevronRight, size: 10, tint: AureaColors.text, x: m.laneChevronCx, y: cy)
                } else if let group = timelineTrackGroup(track), openGroups.contains(TimelineLaneGroupKey(layer: row.id, track: group)) {
                    // eixo de um grupo aberto
                } else {
                    glyph(&pc, CupertinoGlyph.ChevronRight, size: 10, tint: AureaTimeline.gutterEye, x: m.laneChevronCx, y: cy)
                }
            }
        }
        if guide != Snap.none {
            let gx = x(Double(guide), width: size.width)
            if gx >= m.headerColumn && gx <= size.width {
                c.fill(Path(CGRect(x: gx - m.guide / 2, y: m.rowsTop, width: m.guide, height: size.height - m.rowsTop)), with: .color(AureaColors.accent))
            }
        }
        // Trecho no ar (arrasto vertical de UM trecho): o traço de inserção entre
        // as fileiras e o trecho sob o dedo, por cima de tudo.
        if liftId != 0 && !compact {
            if liftDrop.kind == .insert && liftDrop.lineY.isFinite {
                let y = m.rowsTop + liftDrop.lineY - scrollY
                c.fill(Path(CGRect(x: 0, y: y - m.reorderLine / 2, width: size.width, height: m.reorderLine)), with: .color(AureaColors.accent))
                c.fill(Path(ellipseIn: CGRect(x: m.headerColumn - m.reorderDot, y: y - m.reorderDot, width: m.reorderDot * 2, height: m.reorderDot * 2)),
                       with: .color(AureaColors.accent))
            }
            if let lifted = visibleRows.lazy.compactMap({ $0.segment(liftId) }).first {
                let x0 = x(Double(lifted.start), width: size.width)
                let x1 = x(Double(lifted.end), width: size.width)
                c.fill(Path(CGRect(x: x0, y: liftTop, width: x1 - x0, height: rowHeight(lifted))), with: .color(AureaColors.accent.opacity(0.22)))
                drawRow(&c, row: lifted, top: liftTop, width: size.width, arrows: false)
            }
        }
        // Retângulo da seleção de losangos (cantos presos ao conteúdo).
        if let box = boxRect {
            let xa = x(box.f0, width: size.width), xb = x(box.f1, width: size.width)
            let ya = m.rowsTop + box.y0 - scrollY, yb = m.rowsTop + box.y1 - scrollY
            let rect = CGRect(x: min(xa, xb), y: min(ya, yb), width: abs(xb - xa), height: abs(yb - ya))
            c.fill(Path(rect), with: .color(AureaColors.accent.opacity(0.14)))
            c.stroke(Path(rect), with: .color(AureaColors.accent), lineWidth: m.guide)
        }
    }

    /// A pílula colada à esquerda (0..78, 28 de alto, cantos 0 à esquerda e 14
    /// à direita): olho em x 16 (riscado se oculta), quadradinho 22 × 22 do tipo
    /// em x 32..54 e o cadeado pequeno em x 66. No lote ganha o destaque; com as
    /// trilhas abertas, o quadradinho ganha a borda no destaque.
    private func drawPill(_ context: inout GraphicsContext, row: TimelineRow, rowTop: CGFloat, width: CGFloat) {
        let top = rowTop + m.pillTop
        let rect = CGRect(x: 0, y: top, width: m.headerColumn, height: m.pillHeight)
        let shape = Path(UIBezierPath(roundedRect: rect, byRoundingCorners: [.topRight, .bottomRight],
                                      cornerRadii: CGSize(width: m.pillRadius, height: m.pillRadius)).cgPath)
        let inBatch = model.selection.count >= 2 && row.segments.contains { model.selection.contains($0.id) }
        let open = row.segments.contains { expandedLayers.contains($0.id) }
        context.fill(shape, with: .color(AureaColors.editorRowPill))
        if inBatch {
            context.fill(shape, with: .color(AureaColors.accent.opacity(0.22)))
            context.stroke(shape, with: .color(AureaColors.accent), lineWidth: m.glyphBoxStroke)
        }
        let cy = top + m.pillHeight / 2
        if model.timelineLayerSelectMode {
            // Escolhendo várias camadas: o olho dá lugar ao ✓ das escolhidas (TimelinePainter.kt).
            if row.segments.contains(where: { model.selection.contains($0.id) }) {
                glyph(&context, CupertinoGlyph.CheckmarkCircleFill, size: m.eyeIcon, tint: AureaColors.accent, x: m.eyeCx, y: cy)
            }
        } else {
            glyph(&context, row.visible ? CupertinoGlyph.Eye : CupertinoGlyph.EyeSlash, size: m.eyeIcon,
                  tint: row.visible ? AureaColors.text : AureaColors.muted, x: m.eyeCx, y: cy)
        }
        // Máscara de recorte: o quadradinho encolhe e encosta à direita, "pendurado"
        // na camada de baixo, com o "↳" na frente dele (TimelinePainter.kt).
        let side: CGFloat = row.clipToBelow ? m.glyphBox * 0.82 : m.glyphBox
        let box = CGRect(x: m.glyphBoxLeft + m.glyphBox - side, y: cy - side / 2, width: side, height: side)
        if row.clipToBelow {
            context.draw(Text("\u{21B3}").font(.aurea(size: 11, weight: .bold)).foregroundColor(AureaColors.muted),
                         at: CGPoint(x: box.minX - 1, y: cy), anchor: .trailing)
        }
        var inner = context
        inner.opacity = row.visible ? 1 : AureaTimeline.hiddenAlpha + 0.2
        drawGlyphBox(&inner, row: row, box: box)
        if open {
            context.stroke(Path(roundedRect: box.insetBy(dx: m.glyphBoxStroke / 2, dy: m.glyphBoxStroke / 2), cornerRadius: m.glyphBoxRadius),
                           with: .color(AureaColors.accent), lineWidth: m.glyphBoxStroke)
        }
        if row.locked {
            glyph(&context, CupertinoGlyph.LockFill, size: m.gutterLock, tint: AureaColors.muted, x: m.lockCx, y: cy)
        }
    }

    /// O quadradinho do tipo: "T" no texto, ponto âmbar na forma, a miniatura
    /// (cortada para preencher) na imagem/vídeo, a nota no áudio, o glifo do tipo no resto.
    private func drawGlyphBox(_ context: inout GraphicsContext, row: TimelineRow, box: CGRect) {
        let shape = Path(roundedRect: box, cornerRadius: m.glyphBoxRadius)
        let center = CGPoint(x: box.midX, y: box.midY)
        let media: Bool = row.type == .video || row.type == .image
        if media, let image = pillThumbs[timelineMediaKey(row)], image.size.width > 0, image.size.height > 0 {
            var clipped = context
            clipped.clip(to: shape)
            let scale: CGFloat = max(box.width / image.size.width, box.height / image.size.height)
            let w: CGFloat = image.size.width * scale
            let h: CGFloat = image.size.height * scale
            clipped.draw(Image(uiImage: image), in: CGRect(x: center.x - w / 2, y: center.y - h / 2, width: w, height: h))
            return
        }
        let fill: Color = media ? AureaTimeline.tone(row.type).body : AureaColors.editorGlyphBox
        context.fill(shape, with: .color(fill))
        switch row.type {
        case .text:
            context.draw(Text("T").font(.aurea(size: m.glyphText, weight: .bold)).foregroundColor(AureaColors.text), at: center)
        case .shape:
            let r: CGFloat = m.shapeDot / 2
            context.fill(Path(ellipseIn: CGRect(x: center.x - r, y: center.y - r, width: r * 2, height: r * 2)), with: .color(AureaTimeline.pillShapeDot))
        case .audio:
            glyph(&context, CupertinoGlyph.MusicNote, size: m.glyphIcon, tint: AureaTimeline.pillAudioNote, x: center.x, y: center.y)
        case .video, .image:
            glyph(&context, row.type.glyph, size: m.glyphIcon, tint: AureaTimeline.tone(row.type).text, x: center.x, y: center.y)
        default:
            glyph(&context, row.type.glyph, size: m.glyphIcon, tint: AureaColors.muted, x: center.x, y: center.y)
        }
    }

    /// Seta na borda: o clipe está para aquele lado (linha vazia parecia camada
    /// quebrada). `top` = topo da FILEIRA; a seta fica no meio da barra.
    private func drawEdgeArrow(_ context: inout GraphicsContext, toRight: Bool, top: CGFloat, width: CGFloat, tint: Color) {
        let tip = toRight ? width - 10 : m.headerColumn + 10, back = toRight ? tip - 7 : tip + 7
        let cy = top + m.barTop + m.bar / 2
        var arrow = Path(); arrow.move(to: CGPoint(x: tip, y: cy))
        arrow.addLine(to: CGPoint(x: back, y: cy - 6)); arrow.addLine(to: CGPoint(x: back, y: cy + 6)); arrow.closeSubpath()
        context.fill(arrow, with: .color(tint))
    }

    /// Um TRECHO (a fileira inteira, quando ela tem um só). `arrows` = falso na
    /// fileira compartilhada: quem decide a seta da borda é a fileira.
    /// `rowTop` = topo da FILEIRA; a barra começa `barTop` abaixo (2 sob a pílula).
    private func drawRow(_ context: inout GraphicsContext, row: TimelineRow, top rowTop: CGFloat, width: CGFloat, arrows: Bool = true) {
        if let track = row.track {
            // Trilha BAIXA (16 pt): nome e losangos na mesma faixa, centrados;
            // os losangos por cima do nome (par do TimelinePainter). O nome começa
            // em x 30, logo depois da coluna do ▸/▾ (não depois da pílula).
            let cy = rowTop + timelineLaneHeight / 2
            var line = Path(); line.move(to: CGPoint(x: m.laneLabelX, y: rowTop + timelineLaneHeight)); line.addLine(to: CGPoint(x: width, y: rowTop + timelineLaneHeight))
            context.stroke(line, with: .color(.white.opacity(0.06)), lineWidth: 1)
            let label = context.resolve(Text(row.name).font(.aurea(size: 11)).foregroundColor(track.group ? AureaColors.text : AureaColors.muted))
            var title = context
            title.clip(to: Path(CGRect(x: m.laneLabelX, y: rowTop, width: max(0, width - m.laneLabelX - 4), height: timelineLaneHeight)))
            title.draw(label, at: CGPoint(x: m.laneLabelX, y: cy), anchor: .leading)
            drawKeys(&context, row: row, top: cy - m.diamondCyNormal, width: width)
            return
        }
        let top = rowTop + m.barTop
        if let track = model.captionTracks.first(where: { $0.layer == row.id }) {
            for block in track.segments {
                let left = x(Double(block.start) + Double(row.start) - Double(row.offset), width: width)
                let right = x(Double(block.end) + Double(row.start) - Double(row.offset), width: width) - 2
                if right < 0 || left > width || right <= left { continue }
                let rect = CGRect(x: max(0, left), y: top, width: min(width, right) - max(0, left), height: m.bar)
                var clipped = context
                clipped.clip(to: Path(rect))
                let tone = AureaTimeline.tone(row.type)
                clipped.fill(Path(roundedRect: rect, cornerRadius: m.barRadius), with: .color(model.selection.contains(row.id) ? tone.stripe.opacity(0.7) : tone.body))
                clipped.draw(Text(block.text).font(.aurea(size: 11)).foregroundColor(tone.text), at: CGPoint(x: rect.minX + 5, y: top + 7), anchor: .topLeading)
                // 0.5.3: o bloco escolhido na aba Legendas ganha o contorno de destaque (o desenho da faixa não muda).
                if model.captionSelection.contains(block.id) {
                    context.stroke(Path(roundedRect: rect.insetBy(dx: 1, dy: 1), cornerRadius: m.barRadius), with: .color(AureaColors.accent), lineWidth: 2)
                    if rect.width > 16 {
                        for edge in [rect.minX + 4, rect.maxX - 4] {
                            var handle = Path()
                            handle.move(to: CGPoint(x: edge, y: top + m.bar * 0.25))
                            handle.addLine(to: CGPoint(x: edge, y: top + m.bar * 0.75))
                            context.stroke(handle, with: .color(AureaColors.accent), lineWidth: 2)
                        }
                    }
                }
            }
            return
        }
        // Clip edges are temporal coordinates. Touch padding belongs to hit
        // testing; a minimum painted width must never move the end handle.
        let x0 = x(Double(row.start), width: width), x1 = x(Double(row.end), width: width)
        let selected = model.selection.contains(row.id)
        let capped = compact && selected && !EditorTimelineRefresh.enabled
        let visualLeft = capped ? TimelineHit.capLeft(m, x0) : x0
        if x1 >= -m.barRadius && visualLeft <= width + m.barRadius {
            let left = max(visualLeft, -m.capRadius * 2), right = min(x1, width + m.barRadius * 2)
            let bodyLeft = min(max(x0, left), right)
            let rect = CGRect(x: left, y: top, width: right - left, height: m.bar)
            // Fileira compacta, clipe escolhido: ponta esquerda bem redonda (raio 14).
            let shape = capped ? cappedShape(rect) : Path(roundedRect: rect, cornerRadius: m.barRadius)
            // Bloco no tom médio do tipo; camada oculta: a fileira inteira a 40 %.
            let tone = AureaTimeline.tone(row.type)
            var bar = context; bar.clip(to: shape)
            // A decoração externa não muda a origem de miniaturas, ondas ou keyframes.
            bar.clip(to: Path(CGRect(x: bodyLeft, y: top, width: right - bodyLeft, height: m.bar)))
            bar.opacity = row.visible ? 1 : AureaTimeline.hiddenAlpha
            bar.fill(shape, with: .color(tone.body))
            if row.track == nil, let tiles = thumbnails[timelineMediaKey(row)], !tiles.isEmpty {
                drawFilmstrip(&bar, row: row, tiles: tiles, top: top, x0: x0, x1: x1, width: width)
            }
            // Trilho dos losangos só quando a linha tem keyframe à vista.
            let keysShown = KeyframeVisibility.visible(showAll: model.showAllKeyframes, isPropertyLane: false, selected: selected)
            if keysShown && row.hasKeys {
                bar.fill(Path(CGRect(x: left, y: top + m.trackTop, width: right - left, height: m.track)), with: .color(.black.opacity(0.22)))
            }
            if row.track == nil { drawWave(&bar, row: row, top: top, x0: x0, x1: x1, width: width, tone: tone) }
            // Faixa sólida de 3 pt na borda esquerda SÓ quando a camada tem etiqueta de cor.
            if row.label > 0 && Int(row.label) <= AureaColors.labelPalette.count {
                bar.fill(Path(CGRect(x: x0, y: top, width: m.stripe, height: m.bar)), with: .color(AureaColors.labelPalette[Int(row.label) - 1]))
            }
            if capped {
                // A borda direita da tampa coincide com o início temporal do clipe.
                let capL = TimelineHit.capLeft(m, x0), capR = min(x0, right)
                if capR > capL {
                    var cap = context; cap.clip(to: shape)
                    cap.fill(Path(CGRect(x: capL, y: top, width: capR - capL, height: m.bar)), with: .color(AureaTimeline.clipSelected))
                    glyph(&cap, CupertinoGlyph.ChevronLeft, size: m.capGlyph, tint: Color(red: 0x16 / 255, green: 0x1C / 255, blue: 0x2A / 255), x: capL + m.capWidth / 2, y: top + m.bar / 2)
                }
            }
            // `arrows` falso = trecho de fileira compartilhada: o cadeado dele fica na barra.
            drawContent(&bar, row: row, top: top, x0: x0, x1: x1, width: width, tone: tone, segmentLock: !arrows)
            if capped || selected {
                // Centered strokes and hand-built corner arcs stay bounded;
                // a one-frame bar never paints past its true end at low zoom.
                var outline = context; outline.clip(to: Path(rect))
                let requested = capped ? m.capStroke : (model.selection.count >= 2 ? m.multiStroke : m.selStroke)
                let stroke = ClipGeometry.strokeWidth(width: rect.width, height: rect.height, requested: requested)
                if rect.width <= stroke {
                    outline.fill(Path(rect), with: .color(AureaTimeline.clipSelected))
                } else {
                    let inner = rect.insetBy(dx: stroke / 2, dy: stroke / 2)
                    let radius = ClipGeometry.cornerRadius(width: inner.width, height: inner.height, requested: m.barRadius - stroke / 2)
                    outline.stroke(capped ? cappedShape(inner) : Path(roundedRect: inner, cornerRadius: radius), with: .color(AureaTimeline.clipSelected), lineWidth: stroke)
                }
            } else if rect.width > 2 {
                // 0.4.1 (mockup "interface 03"): o contornozinho de 1 pt na cor do tipo (a 45 %)
                // em volta de todo clipe não escolhido. Par do Android.
                var outline = context; outline.clip(to: Path(rect))
                outline.opacity = row.visible ? 1 : AureaTimeline.hiddenAlpha
                let inner = rect.insetBy(dx: 0.5, dy: 0.5)
                let radius = ClipGeometry.cornerRadius(width: inner.width, height: inner.height, requested: m.barRadius - 0.5)
                outline.stroke(Path(roundedRect: inner, cornerRadius: radius), with: .color(tone.stripe.opacity(0.45)), lineWidth: 1)
            }
            if row.track == nil && model.selection.count == 1 && selected && !row.locked {
                // A tampa "‹" já é a alça branca da ponta esquerda (o dedo ali também apara).
                let handleWidth = ClipGeometry.trimPaintWidth(clipWidth: x1 - x0, requested: m.trimWidth)
                if !capped && x0 >= m.headerColumn { drawHandle(&context, left: x0 - handleWidth, top: top, start: true, width: handleWidth) }
                if x1 <= width { drawHandle(&context, left: x1 - ClipGeometry.trimPaintEndInset(clipWidth: x1 - x0, requested: m.trimWidth), top: top, start: false, width: handleWidth) }
            }
        } else if row.track == nil && arrows {
            // Clipe fora da janela: seta na borda para o lado dele (par do
            // TimelinePainter) — linha vazia parecia camada quebrada.
            drawEdgeArrow(&context, toRight: x0 > width, top: rowTop, width: width, tint: AureaTimeline.tone(row.type).stripe.opacity(row.visible ? 0.9 : 0.45))
        }
        // "Keyframes de todas as camadas" desligado: só as escolhidas mostram os losangos.
        if KeyframeVisibility.visible(showAll: model.showAllKeyframes, isPropertyLane: false, selected: model.selection.contains(row.id)) {
            // Camada não selecionada: losangos só de referência, esmaecidos.
            var keys = context
            if !KeyframeVisibility.editable(selected: model.selection.contains(row.id), keySelectMode: model.timelineKeySelectMode) {
                keys.opacity = KeyframeVisibility.lockedAlpha
            }
            drawKeys(&keys, row: row, top: top, width: width)
        }
    }

    /// Tira de miniaturas da imagem/vídeo com divisórias finas; um véu leve à
    /// esquerda deixa o nome legível por cima da imagem.
    private func drawFilmstrip(_ context: inout GraphicsContext, row: TimelineRow, tiles: [MediaTile], top: CGFloat, x0: CGFloat, x1: CGFloat, width: CGFloat) {
        var dividers = Path()
        for tile in tiles {
            let px = x(Double(row.start) - Double(row.offset) + tile.localFrame, width: width)
            context.draw(Image(uiImage: tile.image), in: CGRect(x: px, y: top, width: tile.width, height: m.bar))
            if px > x0 + 1 { dividers.addRect(CGRect(x: px, y: top, width: m.lightLine, height: m.bar)) }
        }
        context.fill(dividers, with: .color(AureaTimeline.filmDivider))
        let veil = Gradient(stops: [.init(color: .black.opacity(0.35), location: 0), .init(color: .black.opacity(0), location: 0.5)])
        let barRect = CGRect(x: x0, y: top, width: max(1, x1 - x0), height: m.bar)
        context.fill(Path(barRect), with: .linearGradient(veil, startPoint: CGPoint(x: x0, y: top), endPoint: CGPoint(x: x1, y: top)))
    }

    /// Conteúdo do clipe: [‹] · nome (11 pt, 8 de recuo) · ◇ · [›] ou o ≡ escuro
    /// perto do fim, na tinta do tipo. O tipo e o cadeado moram na pílula.
    private func drawContent(_ context: inout GraphicsContext, row: TimelineRow, top: CGFloat, x0: CGFloat, x1: CGFloat, width: CGFloat, tone: ClipTone, segmentLock: Bool) {
        let barWidth = x1 - x0
        let cl = TimelineHit.contentLeft(m, x0, x1), cr = TimelineHit.contentRight(m, x0, x1, width)
        guard cr > cl else { return }
        // Sem losangos o conteúdo centra na barra; com eles, sobe para a faixa de cima.
        let cy = EditorTimelineRefresh.enabled || !row.hasKeys ? top + m.bar / 2 : top + m.trackTop / 2
        // Fileira compacta, trecho escolhido: tampa "‹" + nome 13 semibold + setas ‹ › à direita.
        if !EditorTimelineRefresh.enabled && self.compact && model.selection.contains(row.id) {
            drawCappedContent(&context, row: row, cy: cy, x0: x0, x1: x1, width: width, cr: cr)
            return
        }
        var px = cl
        // Trecho travado dentro de uma fileira compartilhada: o cadeado fica na barra
        // (a pílula só trava quando a linha inteira trava).
        if row.locked && segmentLock && barWidth > m.iconMinBar {
            glyph(&context, CupertinoGlyph.LockFill, size: m.lockIcon, tint: tone.text, x: px + m.lockIcon / 2, y: cy)
            px += m.lockIcon + (barWidth > m.lockGapMinBar ? m.lockGap : 0)
        }
        let menuRight = x1 - (barWidth < m.narrowBar ? m.padRNarrow : m.padR)
        let right = barWidth > m.menuMinBar ? min(cr, menuRight - m.menuGlyph) : cr
        let avail = right - px
        if barWidth > m.nameMinBar && !row.name.isEmpty && avail > 8 {
            let nameSize: CGFloat = EditorTimelineRefresh.enabled ? 10 * m.fontScale : 11
            let name = fittedName(row.name, width: floor(avail / 12) * 12, size: nameSize)
            let resolved = context.resolve(Text(name).font(.aurea(size: nameSize, weight: .medium)).tracking(aureaTracking(-0.1)).foregroundColor(tone.text))
            context.draw(resolved, at: CGPoint(x: px, y: cy), anchor: .leading)
        }
        if !EditorTimelineRefresh.enabled && barWidth > m.menuMinBar && menuRight <= width + m.menuGlyph {
            glyph(&context, CupertinoGlyph.LineHorizontal3, size: m.menuGlyph, tint: AureaTimeline.barGrip, x: menuRight - m.menuGlyph / 2, y: top + m.bar / 2)
        }
    }

    /// Barra do clipe escolhido na fileira compacta: ponta esquerda de raio 14, direita a de sempre.
    private func cappedShape(_ rect: CGRect) -> Path {
        let l = ClipGeometry.cornerRadius(width: rect.width, height: rect.height, requested: m.capRadius)
        let r = ClipGeometry.cornerRadius(width: rect.width, height: rect.height, requested: m.barRadius)
        var p = Path()
        p.move(to: CGPoint(x: rect.minX + l, y: rect.minY))
        p.addLine(to: CGPoint(x: rect.maxX - r, y: rect.minY))
        p.addArc(center: CGPoint(x: rect.maxX - r, y: rect.minY + r), radius: r, startAngle: .degrees(-90), endAngle: .degrees(0), clockwise: false)
        p.addLine(to: CGPoint(x: rect.maxX, y: rect.maxY - r))
        p.addArc(center: CGPoint(x: rect.maxX - r, y: rect.maxY - r), radius: r, startAngle: .degrees(0), endAngle: .degrees(90), clockwise: false)
        p.addLine(to: CGPoint(x: rect.minX + l, y: rect.maxY))
        p.addArc(center: CGPoint(x: rect.minX + l, y: rect.maxY - l), radius: l, startAngle: .degrees(90), endAngle: .degrees(180), clockwise: false)
        p.addLine(to: CGPoint(x: rect.minX, y: rect.minY + l))
        p.addArc(center: CGPoint(x: rect.minX + l, y: rect.minY + l), radius: l, startAngle: .degrees(180), endAngle: .degrees(270), clockwise: false)
        p.closeSubpath()
        return p
    }

    /// Conteúdo do clipe escolhido na fileira compacta (Efeitos.dc.html): depois
    /// da tampa "‹", o nome 13 pt semibold; as setas ‹ › de trocar de camada juntas
    /// na ponta direita (mesma geometria do `TimelineHit`).
    private func drawCappedContent(_ context: inout GraphicsContext, row: TimelineRow, cy: CGFloat, x0: CGFloat, x1: CGFloat, width: CGFloat, cr: CGFloat) {
        let contentStart = max(x0, m.headerColumn)
        let next = TimelineHit.nextArrowLeft(m, x0, x1, width), prev = next - m.arrowSlot
        let arrows = prev >= contentStart
        if arrows {
            glyph(&context, CupertinoGlyph.ChevronLeft, size: m.arrowGlyph, tint: .white.opacity(0.7), x: prev + m.arrowSlot / 2, y: cy)
            glyph(&context, CupertinoGlyph.ChevronRight, size: m.arrowGlyph, tint: .white.opacity(0.7), x: next + m.arrowSlot / 2, y: cy)
        }
        let px = contentStart + m.capNameGap
        let avail = (arrows ? prev : cr) - px
        guard !row.name.isEmpty && avail > 8 else { return }
        let name = fittedName(row.name, width: floor(avail / 12) * 12, size: 13, weight: .semibold)
        let resolved = context.resolve(Text(name).font(.aurea(size: 13, weight: .semibold)).foregroundColor(.white))
        context.draw(resolved, at: CGPoint(x: px, y: cy), anchor: .leading)
    }

    private func drawHandle(_ context: inout GraphicsContext, left: CGFloat, top: CGFloat, start: Bool, width: CGFloat) {
        guard width > 0 else { return }
        if EditorTimelineRefresh.enabled {
            context.fill(Path(roundedRect: CGRect(x: left, y: top, width: width, height: m.bar), cornerRadius: ClipGeometry.cornerRadius(width: width, height: m.bar, requested: m.trimRadius)), with: .color(AureaTimeline.clipSelected))
            if width >= 10 * m.density {
                glyph(&context, start ? CupertinoGlyph.ChevronLeft : CupertinoGlyph.ChevronRight, size: 10, tint: .black,
                      x: left + width / 2, y: top + m.bar / 2)
            }
            return
        }
        let height = m.bar - m.trimTop * 2
        context.fill(Path(roundedRect: CGRect(x: left, y: top + m.trimTop, width: width, height: height), cornerRadius: ClipGeometry.cornerRadius(width: width, height: height, requested: m.trimRadius)), with: .color(AureaTimeline.clipSelected))
        if width >= m.gripWidth * 2 {
            context.fill(Path(CGRect(x: left + (width - m.gripWidth) / 2, y: top + (m.bar - m.gripHeight) / 2, width: m.gripWidth, height: m.gripHeight)), with: .color(.black.opacity(0.38)))
        }
    }

    private func drawKeys(_ context: inout GraphicsContext, row: TimelineRow, top: CGFloat, width: CGFloat) {
        let cy = top + (compact ? m.diamondCyCompact : m.diamondCyNormal)
        hiddenKeyEdges(&context, row: row, cy: cy, width: width)
        // Primeiro os dos OUTROS parâmetros, esmaecidos (160/255) e por baixo.
        if !row.dimInstants.isEmpty { drawDimKeys(&context, instants: row.dimInstants, cy: cy, width: width) }
        guard !row.instants.isEmpty else { return }
        var groups = [Int32](repeating: 0, count: 2 * Int((width + 2 * m.keyTouchHalf) / m.keyMergeGap) + 8)
        let count = Keyframes.visibleGroups(row.instants, view: viewFrame, pxPerFrame: ppf, centerX: width / 2, width: width, margin: m.keyTouchHalf, mergeGap: m.keyMergeGap, out: &groups)
        // O losango sob o cabeçote acende na cor de destaque (KeyEmphasis).
        let playhead = timelineFrame(Double(clock.frame))
        let selectedIndex = lowerBound(row.instants, selectedKey?.frame ?? Snap.none)
        let selectedTrackMatches = selectedIndex < row.instants.count && row.instants[selectedIndex] == selectedKey?.frame && row.keysAt[selectedIndex].contains { key in
            selectedKey?.track == TimelineTrack(property: Int(key.property), effect: key.effectIndex, param: key.paramIndex)
        }
        let chosen = selectedKey?.layer == row.id && selectedTrackMatches ? selectedKey?.frame ?? Snap.none : Snap.none
        // Seleção de keyframes da timeline: azul com anel branco (o principal segue âmbar).
        let picked: [Bool]? = pickedInstants(row)
        let dragMode: Bool = gesture?.mode == .key || gesture?.mode == .keys
        let dragTrackMatches = row.track == nil || gesture?.row?.track == nil || gesture?.row?.track == row.track
        let dragFrame = dragMode && gesture?.row?.id == row.id && dragTrackMatches ? gesture?.keyFrame ?? Snap.none : Snap.none
        for group in 0..<count {
            let i = Int(groups[group * 2]), j = Int(groups[group * 2 + 1])
            let px = x(Double(row.instants[i]), width: width)
            let on = Keyframes.groupHas(row.instants, i, j, chosen)
            var inSelection = false
            if let picked {
                for k in i...j where picked[k] { inSelection = true; break }
            }
            if i == j {
                drawKeyDiamond(&context, frame: row.instants[i], px: px, cy: cy, on: on, inSelection: inSelection, dragging: row.instants[i] == dragFrame,
                               atPlayhead: row.instants[i] == playhead)
            } else {
                let lastX = x(Double(row.instants[j]), width: width), pillWidth = max(lastX - px, m.keyPillMinWidth)
                let rect = CGRect(x: (px + lastX - pillWidth) / 2, y: cy - m.keyPillHeight / 2, width: pillWidth, height: m.keyPillHeight)
                context.fill(Path(roundedRect: rect, cornerRadius: m.keyPillHeight / 2), with: .color(inSelection ? Color(hex: 0x4DA3FF) : Color.white.opacity(0.9)))
                let border: Color = inSelection ? Color.white : Color.black.opacity(0.85)
                let borderWidth: CGFloat = inSelection ? 2 : m.diamondStroke
                context.stroke(Path(roundedRect: rect.insetBy(dx: m.diamondStroke / 2, dy: m.diamondStroke / 2), cornerRadius: m.keyPillHeight / 2), with: .color(border), lineWidth: borderWidth)
                // A faixa resume chaves densas; as chaves em foco conservam seu centro temporal.
                // Boundaries paint first; selected/dragged keys paint last.
                // Keep the last occurrence so a boundary key chosen by the
                // user is not painted early and covered by a nearby anchor.
                let focus = [row.start, row.end, playhead, chosen, dragFrame]
                for (position, frame) in focus.enumerated() {
                    guard !focus.dropFirst(position + 1).contains(frame), Keyframes.groupHas(row.instants, i, j, frame) else { continue }
                    let index = lowerBound(row.instants, frame)
                    drawKeyDiamond(&context, frame: frame, px: x(Double(frame), width: width), cy: cy,
                                   on: frame == chosen, inSelection: picked?[index] == true, dragging: frame == dragFrame,
                                   atPlayhead: frame == playhead)
                }
            }
        }
    }

    /// Losangos dos outros parâmetros animados (painel focado noutro): a mesma
    /// figura branca numa camada a 160/255, sem escolha, seleção nem arrasto —
    /// só dizem "aqui também tem animação" (par do `drawDimDiamonds` do Android).
    private func drawDimKeys(_ context: inout GraphicsContext, instants: [Int32], cy: CGFloat, width: CGFloat) {
        var groups = [Int32](repeating: 0, count: 2 * Int((width + 2 * m.keyTouchHalf) / m.keyMergeGap) + 8)
        let count = Keyframes.visibleGroups(instants, view: viewFrame, pxPerFrame: ppf, centerX: width / 2, width: width, margin: m.keyTouchHalf, mergeGap: m.keyMergeGap, out: &groups)
        guard count > 0 else { return }
        var dim = context
        dim.opacity = context.opacity * KeyEmphasis.dimAlpha
        dim.drawLayer { layer in
            for group in 0..<count {
                let i = Int(groups[group * 2]), j = Int(groups[group * 2 + 1])
                let px = x(Double(instants[i]), width: width)
                if i == j {
                    drawKeyDiamond(&layer, frame: instants[i], px: px, cy: cy, on: false, inSelection: false, dragging: false)
                } else {
                    let lastX = x(Double(instants[j]), width: width), pillWidth = max(lastX - px, m.keyPillMinWidth)
                    let rect = CGRect(x: (px + lastX - pillWidth) / 2, y: cy - m.keyPillHeight / 2, width: pillWidth, height: m.keyPillHeight)
                    layer.fill(Path(roundedRect: rect, cornerRadius: m.keyPillHeight / 2), with: .color(Color.white.opacity(0.9)))
                    layer.stroke(Path(roundedRect: rect.insetBy(dx: m.diamondStroke / 2, dy: m.diamondStroke / 2), cornerRadius: m.keyPillHeight / 2),
                                 with: .color(Color.black.opacity(0.85)), lineWidth: m.diamondStroke)
                }
            }
        }
    }

    private func drawKeyDiamond(_ context: inout GraphicsContext, frame: Int32, px: CGFloat, cy: CGFloat, on: Bool, inSelection: Bool, dragging: Bool,
                                atPlayhead: Bool = false) {
        let fill: Color
        switch KeyEmphasis.tone(chosen: on, picked: inSelection, underPlayhead: atPlayhead) {
        case .chosen: fill = AureaTimeline.keyframeOn
        case .picked: fill = Color(hex: 0x4DA3FF)
        // O losango sob o cabeçote: na cor de destaque do tema.
        case .playhead: fill = AureaColors.accent
        case .off: fill = Color.white.opacity(0.9)
        }
        let side = m.diamond * (dragging ? m.keyDragScale : 1)
        var diamond = context; diamond.translateBy(x: px, y: cy); diamond.rotate(by: .degrees(45))
        let glow = side / 2 * 1.3
        diamond.fill(Path(roundedRect: CGRect(x: -glow, y: -glow, width: glow * 2, height: glow * 2), cornerRadius: m.diamondRadius * 1.5), with: .color(on ? AureaTimeline.keyframeOn.opacity(0.35) : .black.opacity(0.3)))
        diamond.fill(Path(roundedRect: CGRect(x: -side / 2, y: -side / 2, width: side, height: side), cornerRadius: m.diamondRadius), with: .color(fill))
        diamond.stroke(Path(roundedRect: CGRect(x: -side / 2, y: -side / 2, width: side, height: side).insetBy(dx: m.diamondStroke / 2, dy: m.diamondStroke / 2), cornerRadius: m.diamondRadius), with: .color(.black.opacity(0.85)), lineWidth: m.diamondStroke)
        if inSelection {
            // Anel branco POR FORA do contorno: escolhido se lê em qualquer fundo.
            let ring: CGFloat = 2
            let outer: CGFloat = side / 2 + ring / 2 + m.diamondStroke / 2
            let ringRect = CGRect(x: -outer, y: -outer, width: outer * 2, height: outer * 2)
            diamond.stroke(Path(roundedRect: ringRect, cornerRadius: m.diamondRadius + ring), with: .color(.white), lineWidth: ring)
        }
        if dragging {
            let text = context.resolve(Text(Timecode.format(frame, fps)).font(.aurea(size: 10, weight: .bold)).monospacedDigit().foregroundColor(.white))
            let measured = text.measure(in: CGSize(width: 180, height: 20))
            let rect = CGRect(x: px - measured.width / 2 - m.balloonPadH, y: cy - side * 1.4142135 / 2 - m.balloonGap - measured.height - m.balloonPadV * 2, width: measured.width + m.balloonPadH * 2, height: measured.height + m.balloonPadV * 2)
            context.fill(Path(roundedRect: rect, cornerRadius: m.balloonRadius), with: .color(.black.opacity(0.82)))
            context.draw(text, at: CGPoint(x: rect.midX, y: rect.midY))
        }
    }

    private func drawWave(_ context: inout GraphicsContext, row: TimelineRow, top: CGFloat, x0: CGFloat, x1: CGFloat, width: CGFloat, tone: ClipTone) {
        guard let wave = waves[timelineMediaKey(row)] else { return }
        let left = max(x0 + m.stripe, 0), right = min(x1, width)
        guard right > left else { return }
        let audio = row.type == .audio
        let areaTop = top + m.trackTop * (audio ? 0.62 : 0.8), bottom = top + m.bar - m.lightLine
        let mid = (areaTop + bottom) / 2, half = (bottom - areaTop) / 2
        let first = WaveGrid.bucketAt(frame(left, width: width), wave.fpb), last = WaveGrid.bucketAt(frame(right, width: width), wave.fpb)
        var path = Path()
        if last >= first {
            for bucket in first...last {
                let amplitude = CGFloat(wave.at(bucket)) / 255 * half
                let px = x((Double(bucket) + 0.5) * wave.fpb, width: width)
                guard amplitude >= 0.5 && px >= left && px <= right else { continue }
                path.move(to: CGPoint(x: px, y: mid - amplitude)); path.addLine(to: CGPoint(x: px, y: mid + amplitude))
            }
        }
        // Onda no tom médio do tipo (a do áudio mais forte que a do vídeo).
        context.stroke(path, with: .color(tone.wave.opacity(audio ? 0.9 : 0.6)), lineWidth: max(1, CGFloat(wave.fpb) * ppf * 0.72))
    }

    private func glyph(_ context: inout GraphicsContext, _ glyph: Character, size: CGFloat, tint: Color, x: CGFloat, y: CGFloat) {
        // 0.3.4: o glifo no estilo do app (cheio → contorno, `AureaIconStyle`), desenhado
        // uma vez, como o `CupertinoGlyph.text`. Par do `drawGlyph` do TimelinePainter.kt.
        if UiV2.shared.ligada, let bold = BoldGlyph.forGlyph(glyph) {
            // UI v2: o desenho encorpado (o mesmo do CupertinoGlyph.text), direto no canvas.
            BoldIconData.draw(bold, in: &context, rect: CGRect(x: x - size / 2, y: y - size / 2, width: size, height: size), tint: tint)
            return
        }
        context.draw(Text(String(AureaIconStyle.glyph(glyph))).font(CupertinoFont.font(size)).foregroundColor(tint), at: CGPoint(x: x, y: y))
    }
    private func fittedName(_ name: String, width: CGFloat, size: CGFloat = 11, weight: UIFont.Weight = .medium) -> String {
        let attributes: [NSAttributedString.Key: Any] = [.font: UIFont.systemFont(ofSize: size, weight: weight), .kern: size == 11 ? -0.1 : 0]
        if (name as NSString).size(withAttributes: attributes).width <= width { return name }
        let letters = Array(name)
        var lo = 0, hi = letters.count
        while lo < hi {
            let n = (lo + hi + 1) / 2
            if ((String(letters.prefix(n)) + "…") as NSString).size(withAttributes: attributes).width <= width { lo = n } else { hi = n - 1 }
        }
        return String(letters.prefix(lo)) + "…"
    }

    private func refreshMedia(size: CGSize) {
        guard size.width > 0 && size.height > 0 else { return }
        thumbCache.beginFrame(6)
        // Relatório #10: fora de gesto o som segue a revisão do modelo; durante, fica a
        // de antes, e só o trecho que mudou de lugar (chave com início e deslocamento) refaz.
        if gesture == nil { waveCache.heldRevision = model.status.modelRevision }
        let layout = rowLayout
        let scroll: CGFloat = shownScroll
        let viewport = layout.visibleRows(from: scroll, to: scroll + size.height - m.rowsTop)
        let visible = layout.rows[viewport.lowerBound..<min(layout.rows.count, viewport.upperBound + 2)]
        var next: [Int64: [MediaTile]] = [:], nextWaves: [Int64: TimelineWaveStrip.Entry] = [:]
        // Quadradinho da pílula: o 1º quadro do trecho (o mesmo balde e altura da
        // tira da barra, então divide o cache com ela).
        var nextPill: [Int64: UIImage] = [:]
        for row in visible where row.track == nil {
            let head = row.segments[0]
            guard head.hasThumbs else { continue }
            let bucket = head.type == .image ? -1 : Thumbs.bucketOf(Double(head.offset), fps)
            let request = head.type == .image ? head.start : Keyframes.toTimeline(Thumbs.requestLocalFrame(bucket, fps), head.start, head.offset)
            let pillKey = timelineMediaKey(row)
            if let image = thumbCache.get(model, layer: head.id, bucket: bucket, timelineFrame: request, heightPx: Int(m.bar), generation: model.status.thumbnailGeneration, group: head.group) {
                nextPill[pillKey] = image
            } else if let old = pillThumbs[pillKey] {
                nextPill[pillKey] = old
            }
        }
        // Miniaturas e som são de cada TRECHO (a fileira compartilhada tem vários).
        for row in visible.flatMap({ $0.segments }) where row.track == nil {
            let x0 = x(Double(row.start), width: size.width), x1 = x(Double(row.end), width: size.width)
            let left = max(x0, 0), right = min(x1, size.width)
            guard right > left else { continue }
            let mediaKey = timelineMediaKey(row)
            if row.hasThumbs {
                let tileWidth = m.bar * thumbCache.aspect(model, row.id, group: row.group)
                let origin = x(Double(row.start) - Double(row.offset), width: size.width)
                let start = max(0, Int(floor((left - origin) / tileWidth))), end = Int(floor((right - origin) / tileWidth))
                var tiles: [MediaTile] = []
                if end >= start {
                    for index in start...end {
                        let local = Double(CGFloat(index) * tileWidth / ppf)
                        let bucket = row.type == .image ? -1 : Thumbs.bucketOf(local, fps)
                        let request = row.type == .image ? row.start : Keyframes.toTimeline(Thumbs.requestLocalFrame(bucket, fps), row.start, row.offset)
                        if let image = thumbCache.get(model, layer: row.id, bucket: bucket, timelineFrame: request, heightPx: Int(m.bar), generation: model.status.thumbnailGeneration, group: row.group) {
                            tiles.append(MediaTile(localFrame: local, width: tileWidth, image: image))
                        }
                    }
                }
                next[mediaKey] = tiles
            }
            if row.type == .audio || row.type == .video {
                let fpb = WaveGrid.framesPerBucket(targetPx: 1.5, pxPerFrame: ppf)
                let firstBucket = WaveGrid.bucketAt(frame(max(x0 + m.stripe, 0), width: size.width), fpb), lastBucket = WaveGrid.bucketAt(frame(right, width: size.width), fpb)
                let place = UInt32(truncatingIfNeeded: Int64(row.start) &* 31 &+ Int64(row.offset))
                nextWaves[mediaKey] = waveCache.get(model, layer: row.id, generation: waveCache.heldRevision &+ model.status.thumbnailGeneration &+ place,
                                                    fpb: fpb, first: firstBucket, last: lastBucket, group: row.group)
            }
        }
        // 1.0.6: só grava o que mudou. Cada gravação destes @State (UIImage não é
        // Equatable) invalidava a timeline e redesenhava o Canvas inteiro.
        if !Self.sameTiles(thumbnails, next) { thumbnails = next }
        if !Self.sameWaves(waves, nextWaves) { waves = nextWaves }
        if !Self.samePills(pillThumbs, nextPill) { pillThumbs = nextPill }
    }

    private static func sameTiles(_ a: [Int64: [MediaTile]], _ b: [Int64: [MediaTile]]) -> Bool {
        guard a.count == b.count else { return false }
        for (key, left) in a {
            guard let right = b[key], left.count == right.count else { return false }
            for index in left.indices {
                let l = left[index], r = right[index]
                if l.image !== r.image || l.localFrame != r.localFrame || l.width != r.width { return false }
            }
        }
        return true
    }

    private static func sameWaves(_ a: [Int64: TimelineWaveStrip.Entry], _ b: [Int64: TimelineWaveStrip.Entry]) -> Bool {
        guard a.count == b.count else { return false }
        for (key, l) in a {
            guard let r = b[key], l.generation == r.generation, l.fpb == r.fpb, l.w0 == r.w0, l.w1 == r.w1, l.count == r.count else { return false }
        }
        return true
    }

    private static func samePills(_ a: [Int64: UIImage], _ b: [Int64: UIImage]) -> Bool {
        guard a.count == b.count else { return false }
        for (key, image) in a {
            guard let other = b[key], other === image else { return false }
        }
        return true
    }

    // Marker updates are independent of thumbnail work and its frame budget.
    private func refreshMarkers() {
        let markerKey = (model.status.modelRevision, model.markerFrames)
        if markerKey.0 != markersRevision || markerKey.1 != markersFrames {
            markersRevision = markerKey.0; markersFrames = markerKey.1
            let values = model.engine.markers()
            markers = stride(from: 0, to: values.count - values.count % 3, by: 3).map {
                let frame = values[$0].int32Value, kind = values[$0 + 2].uint32Value
                // Batidas (kind 1) não têm nome próprio na régua: só as marcas da pessoa.
                return Marker(frame: frame, packedColor: values[$0 + 1].uint32Value, kind: kind,
                              label: kind == 1 ? "" : model.engine.markerLabel(Int64(frame)))
            }
        }
    }

    // MARK: Android controller and hit priorities
    /// LINHA MAGNÉTICA é a faixa de montagem do vídeo: ela cresce para a forma
    /// de onda do som caber legível, que é o que se olha ao cortar. Os vizinhos
    /// acompanham, porque as posições saem de `rowTop`, não de um múltiplo fixo.
    private func rowHeight(_ row: TimelineRow, standardHeight: CGFloat? = nil) -> CGFloat {
        // Fileira compartilhada: a altura do trecho mais alto dela.
        let height = standardHeight ?? m.row
        if let shared = row.shared { return shared.reduce(0) { max($0, rowHeight($1, standardHeight: height)) } }
        if row.track != nil { return timelineLaneHeight }
        if row.magnetic, row.type == .video { return height * 1.9 }
        return height
    }
    private func rowTop(_ index: Int) -> CGFloat {
        let tops = rowLayout.tops
        return tops[min(max(0, index), tops.count - 1)]
    }
    private func rowIndex(_ y: CGFloat) -> Int { rowLayout.rowIndex(at: y) }

    /// O trecho `id`, esteja ele sozinho na fileira ou dividindo a linha.
    private func segmentRow(_ id: Int64) -> TimelineRow? {
        // As linhas de dentro de um grupo aberto têm ids de OUTRA composição.
        for row in rows where !row.inner { if let segment = row.segment(id) { return segment } }
        return nil
    }
    /// Alças de aparar: só no trecho que é a ÚNICA escolha (Omega: só no foco, P1-7).
    private func handlesOn(_ row: TimelineRow) -> Bool {
        // 0.5.3: a camada de dentro escolhida tem as alças na visão geral (o grupo continua fechado).
        if row.inner { return row.inlineEditable && !row.locked && !compact && isRowSelected(row) }
        return row.track == nil && model.selection.count == 1 && model.selection.contains(row.id) && !row.locked
            // UI v2 (teste): as alças também na visão geral (no AM a borda apara direto, T7).
            && (!EditorTimelineRefresh.enabled || compact || UiV2.shared.ligada)
    }
    /// Hit-test de UM trecho na fileira (a mesma geometria do pintor).
    private func hitSegment(_ row: TimelineRow, x px: CGFloat, y: CGFloat, width: CGFloat) -> TimelineHit {
        let x0 = x(Double(row.start), width: width), x1 = x(Double(row.end), width: width)
        // Com 2+ camadas escolhidas o arrasto move o LOTE: o losango não pega o
        // dedo (par do Android `keysEnabled = !multi()`), exceto no modo de
        // escolher keyframes.
        let multi = model.selection.count >= 2 && !model.timelineKeySelectMode
        let keysShown: Bool = !row.inner && !multi && KeyframeVisibility.visible(showAll: model.showAllKeyframes, isPropertyLane: row.track != nil, selected: model.selection.contains(row.id))
            && KeyframeVisibility.editable(selected: model.selection.contains(row.id), keySelectMode: model.timelineKeySelectMode,
                                           isPropertyLane: row.track != nil)
        let touchable: [Int32] = keysShown ? row.instants : []
        // Trilha: só a coluna do ▸/▾ (28) é cabeçalho; fileira: a pílula (70), com o olho em x < 28.
        let lane: Bool = row.track != nil
        let canSelectSummary = !touchable.isEmpty && (allowsAdjustmentSummary(row) || allowsSummaryDrag(row))
        return TimelineHit.test(m, point: CGPoint(x: px, y: y), width: width, x0: x0, x1: x1, handles: handlesOn(row), compact: compact && isRowSelected(row), instants: touchable, view: viewFrame, ppf: ppf,
                                header: lane ? m.laneHeader : m.headerColumn, eyeRight: lane ? 0 : m.eyeHitRight,
                                canEditKey: { index in canSelectSummary || row.keysAt[index].contains { canEditKey(row, $0) } })
    }
    private func canEditKey(_ row: TimelineRow, _ key: KeyframeItem) -> Bool {
        model.canEditTimelineKeyframe(row.id, property: key.property, effectId: key.effectIndex)
    }

    private func allowsAdjustmentSummary(_ row: TimelineRow) -> Bool {
        row.track == nil && !row.inner && model.canSelectAdjustmentKeySummary(row.id)
    }

    private func adjustmentSummaryKeys(_ row: TimelineRow, index: Int) -> [KeyframeItem] {
        guard allowsAdjustmentSummary(row), row.keysAt.indices.contains(index) else { return [] }
        let keys = row.keysAt[index]
        return keys.contains { !canEditKey(row, $0) } ? keys : []
    }

    /// Feedback 10/12: o resumo da camada escolhida (qualquer tipo) arrasta todos os
    /// keyframes do instante, com ou sem painel aberto — antes, num losango só de efeito o
    /// arrasto caía no corpo e deslizava o clipe. Par do Android: TimelineController.kt.
    private func allowsSummaryDrag(_ row: TimelineRow) -> Bool {
        row.track == nil && !row.inner && model.canDragTimelineSummaryKeys(row.id)
    }

    /// Os keyframes do instante que o arrasto do resumo leva (vazio = o caminho de sempre).
    private func summaryDragKeys(_ row: TimelineRow, index: Int) -> [KeyframeItem] {
        let adjustment = adjustmentSummaryKeys(row, index: index)
        if !adjustment.isEmpty { return adjustment }
        guard allowsSummaryDrag(row), row.keysAt.indices.contains(index) else { return [] }
        let keys = row.keysAt[index]
        return keys.contains { !canEditKey(row, $0) } ? keys : []
    }
    /// O que o dedo pegou: o TRECHO (na pílula de uma fileira compartilhada, a
    /// fileira); `index` do resultado é a fileira inteira sob o dedo.
    /// 0.3.6 (keys, item 2): o losango da camada escolhida tem alvo de 44 pt na
    /// vertical (`keyReachV` × 2; a linha tem 28). Toque na régua, no vazio ou no
    /// corpo da vizinha, mas perto do losango, vai para ele — antes a régua
    /// buscava, o vazio saía do foco e a vizinha era escolhida. Alça, cabeçalho
    /// e losango da própria linha continuam na frente. Par do Android.
    private func hit(_ point: CGPoint, width: CGFloat) -> (TimelineRow?, TimelineHit) {
        let found = rowHit(point, width: width)
        guard [TimelineHit.Kind.ruler, .none, .body].contains(found.1.kind) else { return found }
        return nearKeyHit(point, width: width) ?? found
    }
    /// Losango de uma linha de camada (não trilha) com o centro a até `keyReachV` do dedo.
    private func nearKeyHit(_ point: CGPoint, width: CGFloat) -> (TimelineRow?, TimelineHit)? {
        guard point.x >= m.headerColumn else { return nil }
        let current = rows
        guard !current.isEmpty else { return nil }
        let scroll: CGFloat = shownScroll
        let center = rowIndex(point.y - m.rowsTop + scroll)
        var best: (TimelineRow?, TimelineHit)?
        var bestDy = CGFloat.greatestFiniteMagnitude
        for j in (center - 1)...(center + 1) where current.indices.contains(j) {
            let row = current[j]
            guard row.track == nil else { continue }   // trilhas abertas: laneHit
            let dy = abs(point.y - (m.rowsTop + rowTop(j) - scroll + m.barTop + m.diamondCyNormal))
            guard dy <= m.keyReachV, dy < bestDy else { continue }
            for segment in row.shared ?? [row] {
                var result = hitSegment(segment, x: point.x, y: m.diamondCyNormal, width: width)
                guard result.kind == .key else { continue }
                result.index = j
                best = (segment, result)
                bestDy = dy
                break
            }
        }
        return best
    }
    private func rowHit(_ point: CGPoint, width: CGFloat) -> (TimelineRow?, TimelineHit) {
        // 0.3.3 recursos: o marcador antigo voltou — o relógio é parte da régua
        // (tocar não marca, segurar não abre menu); marca-se pelo botão do
        // transporte, pela âncora do palco ou pelo menu (como na 0.3.2).
        if point.y < m.rowsTop { return (nil, TimelineHit(kind: .ruler)) }
        let layout = rowLayout
        let compact = self.compact
        let contentY = point.y - m.rowsTop + shownScroll
        let index = layout.rowIndex(at: contentY)
        let current = layout.rows
        guard current.indices.contains(index) else { return (nil, TimelineHit(kind: .none)) }
        let row = current[index]
        let y = contentY - layout.tops[index]
        // y medido do topo da BARRA (a barra começa `barTop` abaixo do topo da fileira).
        let localY = row.track == nil ? y - m.barTop : m.diamondCyNormal
        if row.track != nil && !compact { return laneHit(layout, index: index, x: point.x, contentY: contentY, width: width) }
        guard let shared = row.shared else {
            var result = hitSegment(row, x: point.x, y: localY, width: width)
            if row.track != nil && result.kind != .key { result = TimelineHit(kind: .body) }
            result.index = index
            return (row, result)
        }
        // FILEIRA COMPARTILHADA: a pílula é da fileira; o resto é de UM trecho.
        if point.x < m.headerColumn {
            var result = hitSegment(shared[0], x: point.x, y: localY, width: width)
            result.index = index
            return (row, result)
        }
        // Prioridade (a mesma do Android): alça/losango do trecho escolhido >
        // o trecho sob o dedo (o escolhido, se as barras mínimas se cruzam;
        // senão o de cima no desenho) > qualquer folga de toque que responda.
        var best: (row: TimelineRow, hit: TimelineHit, score: Int)?
        for segment in shared {
            let result = hitSegment(segment, x: point.x, y: localY, width: width)
            if result.kind == .none { continue }
            let x0 = x(Double(segment.start), width: width), x1 = x(Double(segment.end), width: width)
            let score: Int
            if result.kind == .key { score = 5 }
            else if handlesOn(segment) && (result.kind == .trimStart || result.kind == .trimEnd) { score = 4 }
            else if result.kind == .back && model.selection.contains(segment.id) { score = 4 }
            else if point.x >= x0 && point.x <= x1 { score = model.selection.contains(segment.id) ? 3 : 2 }
            else { score = 1 }
            let bestScore: Int = best?.score ?? 0
            if score > bestScore || (score == 2 && bestScore == 2) { best = (row: segment, hit: result, score: score) }
        }
        guard let chosen = best else { return (shared[0], TimelineHit(kind: .none, index: index)) }
        var result = chosen.hit
        result.index = index
        return (chosen.row, result)
    }
    /// Toque numa TRILHA baixa (par do `laneHit` do Android): o losango da trilha
    /// sob o dedo; senão o da vizinha mais perto (alvo ≥ 32 pt). Na calha, a
    /// trilha de GRUPO devolve `.header` (abre/fecha os eixos); o resto é `.body`.
    private func laneHit(_ layout: TimelineRowLayout, index: Int, x px: CGFloat, contentY: CGFloat, width: CGFloat) -> (TimelineRow?, TimelineHit) {
        let list = layout.rows
        let order = TimelineLaneTouch.order(isLane: { list.indices.contains($0) && list[$0].track != nil }, tops: layout.tops, index: index, y: contentY, reach: m.laneTouchReach)
        for j in order where list.indices.contains(j) {
            let lane = list[j]
            var result = hitSegment(lane, x: px, y: m.diamondCyNormal, width: width)
            if result.kind == .key || (result.kind == .header && lane.track?.group == true) {
                result.index = j
                return (lane, result)
            }
        }
        return (list[index], TimelineHit(kind: .body, index: index))
    }
    /// `origin`: onde o dedo pousou (nil = o próprio ponto, toque sintetizado).
    private func tap(_ point: CGPoint, width: CGFloat, origin: CGPoint? = nil) {
        if selectCaptionBlock(point, width: width) { return }
        // Omega 0.3.2 (área 03): os toques da referência (P1-1, P1-2, P1-3).
        if EditorTimelineRefresh.enabled { omegaTap(point, width: width); return }
        // Toque que só PAROU a rolagem inércia não é toque (igual ao Android).
        let stoppedFling = abs(scrollVelocity) > 1
        scrollVelocity = 0
        if stoppedFling { return }
        let (row, touched) = hit(point, width: width)
        // Na fileira compacta, sair (tirar a seleção) só com toque de verdade: um
        // arrasto curto que o pan não chegou a pegar passa do slop do Android
        // (8) e não desmarca — arrastar na barra compacta só rola.
        if compact, let origin, hypot(point.x - origin.x, point.y - origin.y) > m.axisSlop,
           [TimelineHit.Kind.none, .body, .trimStart, .trimEnd].contains(touched.kind) {
            return
        }
        switch touched.kind {
        case .ruler:
            // 17/12 (pedido do dono, como no Alight): com um painel aberto, a régua só o fecha.
            if rulerClosesPanel() { return }
            if rulerLeavesSelection() { return }
            // Régua = buscar. Não cria marca: ela divide a faixa com o relógio
            // e o topo do cabeçote, e cada busca deixava uma marca "do nada".
            rulerSeek(point.x, width: width)
        case .none:
            selectedKey = nil; model.clearTimelineKeySelection()
            // Escolhendo várias camadas, errar o clipe não desfaz o lote (sai-se pelo "Concluir").
            if !model.timelineLayerSelectMode { model.editorBackFromTimeline() }
        case .eye:
            guard let row else { return }
            // Escolhendo várias camadas o olho vira o ✓: o toque soma/tira a camada.
            if model.timelineLayerSelectMode && row.track == nil { model.toggleTimelineLayerPick(row.id); return }
            // Numa fileira compartilhada o olho vale para a LINHA toda, num passo de desfazer.
            let visible = !row.visible
            if row.shared != nil { model.engine.run { $0.beginUndoGroup() } }
            for segment in row.segments where segment.visible != visible || row.shared == nil {
                model.engine.setLayer(segment.id, visible: visible)
            }
            if row.shared != nil { model.engine.run { $0.endUndoGroup() } }
            model.refreshModel(force: true)
        case .previous, .next:
            guard let selected = model.primarySelection, let index = model.layers.firstIndex(where: { $0.id == selected }) else { return }
            let neighbor = index + (touched.kind == .previous ? 1 : -1)
            if model.layers.indices.contains(neighbor) { model.select(layerId: model.layers[neighbor].id, additive: false) }
        case .key:
            guard let row, row.keysAt.indices.contains(touched.key) else { return }
            // No modo de escolher camadas o losango do resumo é parte do clipe.
            if model.timelineLayerSelectMode && row.track == nil && !model.timelineKeySelectMode {
                model.toggleTimelineLayerPick(row.id)
                UISelectionFeedbackGenerator().selectionChanged()
                return
            }
            keyTap(row, index: touched.key)
        default:
            guard let row else { return }
            // Escolhendo keyframes, o corpo da camada da seleção (barra ou trilha) não
            // abre painel nem doca; a pílula ainda abre/fecha as trilhas.
            if touched.kind != .header && model.timelineKeySelectMode && model.timelineKeySelection?.layer == row.id { return }
            if touched.kind == .header, let track = row.track {
                // ▸/▾ da trilha de GRUPO: mostra/esconde as trilhas por eixo.
                if track.group {
                    let key = TimelineLaneGroupKey(layer: row.id, track: track)
                    if openGroups.contains(key) { openGroups.remove(key) } else { openGroups.insert(key) }
                    UISelectionFeedbackGenerator().selectionChanged()
                }
                return
            }
            if let track = row.track {
                if !laneCurveTap(row, x: point.x, width: width) { trackTap(row, track) }
                return
            }
            if touched.kind == .header {
                if compact && !compactByDock { showAllLayers = true }
                // Fileira compartilhada: abre as trilhas do trecho escolhido nela
                // (senão do primeiro); tocar de novo fecha, seja qual for o aberto.
                // Na fileira compacta da doca o ícone do tipo ABRE as trilhas (e a
                // timeline volta inteira) em vez de sair.
                // Cada fileira tem o seu ▸/▾: as outras camadas abertas continuam abertas.
                if !compact && row.segments.contains(where: { expandedLayers.contains($0.id) }) { expandedLayers.subtract(row.segments.map(\.id)) }
                else { expandedLayers.insert((row.segments.first { model.selection.contains($0.id) } ?? row.segments[0]).id) }
                UISelectionFeedbackGenerator().selectionChanged()
                return
            }
            let timelineOnly: Bool = !model.selection.isEmpty && model.selection == model.timelineOnlySelection
            switch timelineLayerTap(picking: model.timelineLayerSelectMode, compact: compact, selected: model.selection.count,
                                    tappedSelected: model.selection.contains(row.id), timelineOnly: timelineOnly) {
            case .leaveCompact:
                selectedKey = nil
                if !staysInAdjustmentTools(row) { model.editorBackFromTimeline() }
            case .toggle:
                selectedKey = nil
                if model.timelineLayerSelectMode { model.toggleTimelineLayerPick(row.id) }
                else { model.select(layerId: row.id, additive: true) }
                UISelectionFeedbackGenerator().selectionChanged()
            case .replace: pause(); selectedKey = nil; model.selectTimelineLayer(row.id)
            // Tocar de novo na escolhida a solta (a doca fecha: volta a barra de adicionar).
            case .deselect:
                selectedKey = nil
                if !staysInAdjustmentTools(row) { model.clearSelection() }
            }
        }
    }

    private func staysInAdjustmentTools(_ row: TimelineRow) -> Bool {
        (model.panel == .none || model.panel == .dock) && !model.showAddLayer &&
            row.track == nil && isRowSelected(row) && model.selectedLayer?.opensAdjustmentEffects == true
    }

    private func pickAdjustmentSummary(_ row: TimelineRow, index: Int, keys: [KeyframeItem]) {
        guard let key = keys.first else { return }
        pause()
        model.selectAdjustmentSummaryKeys(row.id, keys)
        if model.timelineKeySelection?.contains(key) == true {
            selectedKey = (row.id, row.instants[index], TimelineTrack(property: Int(key.property), effect: key.effectIndex, param: key.paramIndex))
        } else if let current = selectedKey, !primaryInKeySelection(current) {
            selectedKey = nil
        }
    }

    /// Losango tocado: escolhe a camada, leva o cabeçote ao instante e abre a
    /// curva; no modo "Selecionar" soma/tira sem buscar (o mesmo de antes).
    private func keyTap(_ row: TimelineRow, index: Int) {
        guard row.keysAt.indices.contains(index) else { return }
        let summary = adjustmentSummaryKeys(row, index: index)
        if !summary.isEmpty {
            pickAdjustmentSummary(row, index: index, keys: summary)
            UISelectionFeedbackGenerator().selectionChanged()
            return
        }
        let group = row.keysAt[index].filter { canEditKey(row, $0) }
        if group.isEmpty, !model.timelineKeySelectMode, allowsSummaryDrag(row) {
            // Losango só de efeitos com o painel fechado: escolhe os keyframes do instante
            // (a barra de keyframes abre), como na camada de ajuste.
            pickAdjustmentSummary(row, index: index, keys: row.keysAt[index])
            UISelectionFeedbackGenerator().selectionChanged()
            return
        }
        guard let first = group.first else { return }
        pause()
        // Correção #5 (0.4.4): no resumo (e na trilha de grupo) o 1º losango do instante
        // podia ser de uma trilha sem trecho (1 marca): prefere a marca que abre um
        // trecho, para a curva abrir (par do TimelineController.kt).
        let key = group.first { k in
            let probe = model.engine.keyframeNavigation(row.id, property: k.property, effect: k.effectIndex,
                param: k.paramIndex, compositionFrame: Int64(row.instants[index]))
            return ((probe?["flags"]?.uint32Value ?? 0) & 8) != 0
        } ?? first
        let track = TimelineTrack(property: Int(key.property), effect: key.effectIndex, param: key.paramIndex)
        if model.timelineKeySelectMode {
            // Modo "Selecionar": soma/tira (trilha: 1 keyframe; resumo: o instante
            // inteiro), sem buscar (a vista É o cabeçote) e sem abrir a curva.
            model.toggleTimelineKeys(row.id, group)
            if model.timelineKeySelection?.contains(key) == true {
                selectedKey = (row.id, row.instants[index], track)
            } else if let current = selectedKey, !primaryInKeySelection(current) {
                // O principal saiu da seleção: fica sem principal (nenhum losango âmbar).
                selectedKey = nil
            }
            UISelectionFeedbackGenerator().selectionChanged()
            return
        }
        model.select(layerId: row.id, additive: false)
        selectedKey = (row.id, row.instants[index], track)
        model.seek(toFrame: Int64(row.instants[index]))
        model.tapTimelineKey(row.id, key)
        if row.track?.group == true {
            // Trilha de grupo: todos os eixos daquele instante ficam escolhidos.
            model.timelineKeySelection = TimelineKeySelection(layer: row.id, keys: Set(group.map { TimelineKeyRef($0) }))
        }
        let navigation = model.engine.keyframeNavigation(row.id, property: key.property, effect: key.effectIndex,
            param: key.paramIndex, compositionFrame: Int64(row.instants[index]))
        if let flags = navigation?["flags"]?.uint32Value, flags & 8 != 0,
           let start = navigation?["segmentStart"]?.int64Value {
            model.openCurve(property: key.property, effect: key.effectIndex, param: key.paramIndex,
                            time: Int32(clamping: start))
        } else if key.property != 44 && (model.panel == .none || model.panel == .dock || model.panel == .effects) {
            // Sem trecho: a curva não abre (o mesmo aviso do Android, sem o painel piscar).
            model.toast = AureaText.t("pn_curve_need_two_keys")
        }
    }

    /// Fundo de uma trilha de propriedade: abre o painel dela (o mesmo de antes).
    /// Abre (ou fecha) as trilhas da camada, com cada eixo na sua trilha.
    private func revealLanes(_ row: TimelineRow) {
        UISelectionFeedbackGenerator().selectionChanged()
        pause()
        if row.segments.contains(where: { expandedLayers.contains($0.id) }) {
            expandedLayers.subtract(row.segments.map(\.id))
            return
        }
        if !model.selection.contains(row.id) { model.select(layerId: row.id, additive: false) }
        let target = (row.segments.first { model.selection.contains($0.id) } ?? row.segments[0]).id
        for key in model.keyframes[target] ?? [] where key.timelineVisible {
            let track = TimelineTrack(property: Int(key.property), effect: key.effectIndex, param: key.paramIndex)
            if let group = timelineTrackGroup(track) { openGroups.insert(TimelineLaneGroupKey(layer: target, track: group)) }
        }
        if compact && !compactByDock { showAllLayers = true }
        expandedLayers.insert(target)
    }

    /// Toque na linha entre duas chaves da trilha: abre a curva desse trecho.
    private func laneCurveTap(_ row: TimelineRow, x px: CGFloat, width: CGFloat) -> Bool {
        let at = Double(timelineFrame(frame(px, width: width)))
        guard row.instants.count >= 2 else { return false }
        for i in 0..<(row.instants.count - 1) where at >= Double(row.instants[i]) && at < Double(row.instants[i + 1]) {
            guard row.keysAt[i].contains(where: { canEditKey(row, $0) }),
                  row.keysAt[i + 1].contains(where: { canEditKey(row, $0) }) else { return false }
            keyTap(row, index: i)
            return true
        }
        return false
    }

    private func trackTap(_ row: TimelineRow, _ track: TimelineTrack) {
        model.select(layerId: row.id, additive: false)
        switch track.property {
        case 30, 31, 44: model.openPanel(.effects)
        case 32: model.openPanel(.audio)
        case 33: model.openPanel(.textAnimation)
        case 34: model.openPanel(.vector)
        case 48:
            // Keys de forma do contorno: Editar pontos no modo keyframes.
            model.vectorGroup = track.effect; model.chooseContour(Int(track.param))
            EditPointsState.shared.keysMode = true
            model.openPanel(.editPoints)
        case 43, 49:
            model.openPanel(.mask)
            model.selectedMask = track.effect; model.maskDrawing = false; model.selectedMaskPoint = nil
            model.timelineFocus = [track]
        case 35: model.openPanel(.shape)
        case 36: model.openPanel(.particles)
        case 37: model.openPanel(.layer3D)
        case 39: model.openPanel(.speed)
        default: model.openPanel(.transform)
        }
    }

    private func pause() { if model.status.playing != 0 { model.playPause() } }
    /// Modo "Selecionar": arrastar no VAZIO (ou no fundo de uma trilha) desenha o
    /// retângulo e escolhe os losangos dentro; fora do modo, rola/scrub.
    private func boxStarts(_ row: TimelineRow?, _ touched: TimelineHit) -> Bool {
        model.timelineKeySelectMode && model.timelineKeySelection != nil && !compact
            && (touched.kind == .none || (touched.kind == .body &&
                (row?.track != nil || row.map(allowsAdjustmentSummary) == true)))
    }
    // A agulha só entra como alvo na timeline de Edição.
    private func targets(excluding: Set<Int64>, own: TimelineRow?, edges: Bool, keys: Bool) -> [Int32] {
        var result = [Int32(0)] + markers.map(\.frame)
        // UI v2 (teste): o cabeçote também é alvo (o prompt da v2; o AM não tem).
        if UiV2.shared.animV2 { result.append(Int32(clamping: Int64(timelineFrame(Double(clock.frame))))) }
        if !compact {
            // Cada TRECHO é um alvo (o vizinho na mesma fileira também).
            for row in rows.flatMap({ $0.segments }) where !excluding.contains(row.id) { result += [row.start, row.end] + row.instants }
        }
        if let own {
            if edges { result += [own.start, own.end] }
            if keys { result += own.instants }
        }
        return Snap.sortedDistinct(result)
    }
    private func begin(_ mode: Mode, start: CGPoint, width: CGFloat) {
        ticker.wake()
        scrollVelocity = 0
        let (row, touched) = hit(start, width: width)
        let insideGroup = row?.inner == true
        if mode == .move, let row, !insideGroup, !model.selection.contains(row.id) {
            model.select(layerId: row.id, additive: false, openOptions: false)
        }
        // 0.5.3: a camada de dentro de um grupo aberto anda sozinha (ids de outra composição).
        var selected: [LayerItem] = mode == .move && !insideGroup ? model.layers.filter { model.selection.contains($0.id) } : []
        if mode == .move, let row, !insideGroup, !selected.contains(where: { $0.id == row.id }), let item = model.layers.first(where: { $0.id == row.id }) { selected = [item] }
        var next = Interaction(mode: mode, start: start, view: viewFrame, scroll: scrollY, row: row, hit: touched, selection: selected, snapTargets: [])
        if mode == .step { next.scroll = 0 }
        if m.am && mode == .scrub {
            // A vista pega no meio da volta do elástico continua de onde está.
            next.view = restFrame + Double(Elastic.unrubber(overX, size: width) / max(0.0001, ppf))
            springX = false
        }
        if m.am && mode == .scroll {
            next.scroll = scrollY + Elastic.unrubber(overY, size: viewHeight)
            springY = false
        }
        if mode == .bar { springY = false; haptics.tick() }
        if mode == .move || mode == .key || mode == .keys || mode == .trimStart || mode == .trimEnd || mode == .box || mode == .stretch {
            let nav = model.navigationEnd
            // Sem a leitura do motor (navigationEnd = Int64.max), usa o fim das camadas.
            let navEnd = nav == Int64.max ? Int64(rows.map(\.end).max() ?? 0) : nav
            next.limit = GestureLimit.autoScrollLimit(startNavEnd: navEnd, startDuration: model.compositionDuration, fps: model.compositionFps)
        }
        if [.move, .key, .trimStart, .trimEnd].contains(mode) {
            let excluded = Set(mode == .move ? selected.map(\.id) : row.map { [$0.id] } ?? [])
            next.snapTargets = targets(excluding: excluded, own: row, edges: mode == .key, keys: mode == .trimStart || mode == .trimEnd)
        }
        // Reordenar na vertical leva a FILEIRA inteira (numa linha compartilhada,
        // todos os trechos): basta um trecho travado para recusar.
        let lane: TimelineRow? = rows.indices.contains(touched.index) ? rows[touched.index] : row
        let laneLocked = lane?.segments.contains(where: \.locked) ?? false
        if mode == .move && (selected.contains(where: \.locked) || (insideGroup && row?.locked == true)) || (mode == .key || mode == .trimStart || mode == .trimEnd || mode == .lift || mode == .stretch) && row?.locked == true || mode == .reorder && laneLocked {
            next.mode = .blocked
            haptics.warning()
        }
        // 1.1.5: o losango da camada de ajuste arrasta os keyframes do instante (ou o lote
        // escolhido que o contém), com a camada escolhida ou não — nunca a camada inteira.
        // Feedback 10/12: o mesmo vale para o resumo da camada comum escolhida.
        let summary = next.mode == .key ? row.map { summaryDragKeys($0, index: touched.key) } ?? [] : []
        // Na camada comum, UM keyframe escolhido (toque) não vira lote: o losango leva o
        // instante inteiro.
        let normalSummary = row.map { !allowsAdjustmentSummary($0) } ?? false
        let pickedBatch = row.map { model.timelineKeySelection?.containsAny(on: $0.id, summary) ?? false } ?? false
            && (!normalSummary || (model.timelineKeySelection?.count ?? 0) >= 2 || model.timelineKeySelectMode)
        if next.mode == .key, let row, !summary.isEmpty, !pickedBatch {
            pickAdjustmentSummary(row, index: touched.key, keys: summary)
        }
        let summaryBatch = !summary.isEmpty && model.timelineKeySelection?.layer == row?.id
            && !(model.timelineKeySelection?.keys.isEmpty ?? true)
        // Losango ESCOLHIDO (lote de 2+ ou modo de escolha): a seleção inteira anda junta.
        if next.mode == .key, let row, row.instants.indices.contains(touched.key),
           let original = model.timelineKeySelection,
           original.count >= 2 || model.timelineKeySelectMode || summaryBatch,
           summary.isEmpty || summaryBatch,
           original.containsAny(on: row.id, summary.isEmpty ? row.keysAt[touched.key].filter { canEditKey(row, $0) } : summary) {
            var peers: [Int64: [KeyframeItem]] = [:]
            for layer in original.layerIds {
                peers[layer] = (model.keyframes[layer] ?? []).filter { original.on(layer).contains(TimelineKeyRef($0)) }
                    .flatMap { model.graphKeyGroup(layer, $0) }
            }
            let keys = model.editableTimelineKeys(original.plusAll(peers), includingAdjustmentSummary: summaryBatch,
                                                  movingSummary: summaryBatch)
            model.timelineKeySelection = keys
            next.mode = .keys
            next.movingAdjustmentSummary = summaryBatch
            next.keyIndex = touched.key
            next.grabFrame = row.instants[touched.key]
            next.keyFrame = next.grabFrame
            // Cada camada da seleção (pode abranger várias) fica dentro do próprio clipe.
            next.keyLimits = keys.shiftLimits { id in
                guard let clip = segmentRow(id) else { return nil }
                return (start: clip.start, end: clip.end, offset: clip.offset)
            }
        }
        if next.mode == .key, !summary.isEmpty { next.mode = .blocked }
        if next.mode == .key, let row, row.instants.indices.contains(touched.key) {
            next.keyIndex = touched.key; next.keyFrame = row.instants[touched.key]
            var refs = Set<TimelineKeyRef>()
            next.movingKeys = row.keysAt[touched.key].filter { canEditKey(row, $0) }
                .flatMap { model.graphKeyGroup(row.id, $0) }.filter { key in
                    canEditKey(row, key) &&
                    refs.insert(TimelineKeyRef(property: key.property, effect: key.effectIndex, param: key.paramIndex, time: key.time)).inserted
            }
            let instants = row.instants.enumerated().filter { i, _ in row.keysAt[i].contains { candidate in
                next.movingKeys.contains { $0.property == candidate.property && $0.effectIndex == candidate.effectIndex && $0.paramIndex == candidate.paramIndex }
            } }.map { $0.element }
            next.keyLimits = Keyframes.dragLimits(instants, instants.firstIndex(of: next.keyFrame) ?? 0, start: row.start, end: row.end)
            if let key = next.movingKeys.first { selectedKey = (row.id, next.keyFrame, TimelineTrack(property: Int(key.property), effect: key.effectIndex, param: key.paramIndex)) }
            // Re-selecting the same layer closed its dock and changed the
            // geometry beneath the active gesture.
            if model.selection != [row.id] { model.select(layerId: row.id, additive: false, openOptions: false) }
        }
        if next.mode == .reorder, let row {
            reorderSource = rows.indices.contains(touched.index) ? touched.index : (rows.firstIndex(where: { $0.id == row.id }) ?? -1)
            reorderTarget = reorderSource
            reorderTop = m.rowsTop + rowTop(max(0, reorderSource)) - scrollY
            reorderGrabOffset = start.y - reorderTop
            if EditorTimelineRefresh.enabled {
                // Omega (P1-6): reordenar pelo fundo da linha ou pela alça ≡ não mexe na seleção.
            } else if touched.kind == .header, let lane {
                // Pela pílula: escolhe o primeiro trecho só se nenhum da fileira está escolhido.
                if !lane.segments.contains(where: { model.selection.contains($0.id) }) {
                    model.select(layerId: lane.segments[0].id, additive: false, openOptions: false)
                }
            } else if !model.selection.contains(row.id) {
                model.select(layerId: row.id, additive: false, openOptions: false)
            }
        }
        if next.mode == .lift, let row {
            // O trecho sai da fileira e segue o dedo; a linha dele fica.
            liftSource = rows.lastIndex(where: { $0.segment(row.id) != nil }) ?? touched.index
            liftId = row.id
            liftTop = m.rowsTop + rowTop(max(0, liftSource)) - scrollY
            liftGrabOffset = start.y - liftTop
            liftDrop = .none
            if !model.selection.contains(row.id) { model.select(layerId: row.id, additive: false, openOptions: false) }
        }
        // UI v2 (gravação do dono no AM): a reprodução continua enquanto a camada troca de lugar.
        if next.mode != .hold && next.mode != .blocked && next.mode != .scroll && next.mode != .step && next.mode != .bar
            && !(m.am && next.mode == .reorder) { pause() }
        // O dedo pegou algo para editar: um toque leve (par do Android `light()`).
        switch next.mode {
        case .move, .trimStart, .trimEnd, .key, .keys: haptics.light()
        case .reorder, .lift: haptics.heavy()
        default: break
        }
        if next.mode == .scrub {
            heldView = m.am ? limitView(next.view) : next.view; model.engine.run { $0.scrubBegin() }
        }
        // Omega (P1-7/P1-8): a alça arrastada a 50 % e a duração de partida (a "Mudança").
        if next.mode == .trimStart || next.mode == .trimEnd || next.mode == .stretch, let row {
            next.originalDuration = row.end - row.start
            handleState = 2
            if next.mode == .stretch { stretch = (id: row.id, start: row.start, end: row.end); omegaSpeedInfo(old: next.originalDuration, new: next.originalDuration) }
            else if EditorTimelineRefresh.enabled { omegaTrimInfo(row.id, originalDuration: next.originalDuration) }
        }
        if next.mode == .box {
            next.boxBase = model.timelineKeySelection
            let f0 = frame(start.x, width: width), y0 = start.y - m.rowsTop + scrollY
            boxRect = (f0, y0, f0, y0)
        }
        model.timelineKeyDragActive = next.mode == .key || next.mode == .keys
        gesture = next
    }

    private func selectCaptionBlock(_ point: CGPoint, width: CGFloat) -> Bool {
        let (row, touched) = hit(point, width: width)
        guard let row, !row.inner, row.track == nil, touched.kind == .body, point.x >= m.headerColumn,
              let track = model.captionTracks.first(where: { $0.layer == row.id }) else { return false }
        let local = frame(point.x, width: width) - Double(row.start) + Double(row.offset)
        guard let block = track.segments.first(where: { local >= Double($0.start) && local < Double($0.end) }) else { return false }
        model.select(layerId: row.id, openOptions: false)
        model.captionSelection = [block.id]
        // O painel de texto edita o bloco no cabeçote: ele vai até o bloco tocado.
        let first = Int64(block.start) + Int64(row.start) - Int64(row.offset)
        let last = Int64(block.end) + Int64(row.start) - Int64(row.offset)
        let now = model.status.playhead
        if now < first || now >= last { pause(); model.seek(toFrame: max(first, Int64(row.start))) }
        return true
    }

    private func beginCaptionTrim(_ point: CGPoint, width: CGFloat) {
        let (row, _) = hit(point, width: width)
        guard let row, !row.inner, row.track == nil, !row.locked, point.x >= m.headerColumn, model.captionSelection.count == 1,
              let track = model.captionTracks.first(where: { $0.layer == row.id }),
              let index = track.segments.firstIndex(where: { model.captionSelection.contains($0.id) }) else { return }
        let block = track.segments[index]
        let shift = Int64(row.start) - Int64(row.offset)
        let left = x(Double(Int64(block.start) + shift), width: width)
        let right = x(Double(Int64(block.end) + shift), width: width)
        guard min(abs(point.x - left), abs(point.x - right)) <= 16 else { return }
        let trimLeft = abs(point.x - left) <= abs(point.x - right)
        let lower = index > 0 ? Int64(track.segments[index - 1].end) : 0
        let upper = index + 1 < track.segments.count ? Int64(track.segments[index + 1].start)
            : max(Int64(block.end), model.compositionDuration - shift)
        pause()
        model.beginGesture(AureaText.t("panel_legendas"))
        captionTrim = CaptionTrim(layer: row.id, block: block.id, start: Int64(block.start), end: Int64(block.end),
                                  lower: lower, upper: upper, pointer: frame(point.x, width: width), left: trimLeft,
                                  sent: trimLeft ? Int64(block.start) : Int64(block.end))
    }

    private func updateCaptionTrim(_ point: CGPoint, width: CGFloat) {
        guard var trim = captionTrim else { return }
        let delta = Int64((frame(point.x, width: width) - trim.pointer).rounded())
        let target = trim.left ? min(max(trim.start + delta, trim.lower), trim.end - 1)
            : min(max(trim.end + delta, trim.start + 1), trim.upper)
        guard target != trim.sent else { return }
        let command: [String: Any] = ["op": "trim", "ids": [trim.block],
                                      "start": trim.left ? target : trim.start, "end": trim.left ? trim.end : target]
        guard let bytes = try? JSONSerialization.data(withJSONObject: command),
              let json = String(data: bytes, encoding: .utf8),
              model.engine.editCaptionTrack(trim.layer, command: json) else { return }
        trim.sent = target
        captionTrim = trim
        model.captionsChanged()
    }

    private func finishCaptionTrim() {
        guard captionTrim != nil else { return }
        captionTrim = nil
        model.endGesture()
    }

    private func pan(_ state: UIGestureRecognizer.State, start: CGPoint, point: CGPoint, velocity: CGPoint, size: CGSize) {
        guard !pinching else { return }
        ticker.wake()
        if state == .began { beginCaptionTrim(start, width: size.width) }
        if captionTrim != nil {
            if state == .changed || state == .ended { updateCaptionTrim(point, width: size.width) }
            if state == .ended || state == .cancelled || state == .failed { finishCaptionTrim() }
            return
        }
        if state == .began && EditorTimelineRefresh.enabled {
            // Omega (P1-4): eixo a 45°, o tempo com inércia; editar pede o toque longo.
            endScrubFling()
            let (row, touched) = hit(start, width: size.width)
            let dx = point.x - start.x, dy = point.y - start.y
            let horizontal = TimelinePress.horizontal(dx, dy)
            let mode: Mode
            let handle = touched.kind == .ruler && !compact ? workAreaHandleAt(start, width: size.width) : 0
            // Timeline do AE: as alças da área de trabalho na régua.
            if handle != 0 { workAreaHandle = handle; mode = .workArea }
            // 0.5.3: alça da camada de dentro escolhida (grupo aberto na timeline).
            else if let row, row.inner, horizontal, touched.kind == .trimStart || touched.kind == .trimEnd {
                mode = innerRefused(row) ? .blocked : (touched.kind == .trimStart ? .trimStart : .trimEnd)
            }
            else if compact || UiV2.shared.ligada, horizontal, !model.speedHandlesActive, touched.kind == .trimStart || touched.kind == .trimEnd {
                mode = touched.kind == .trimStart ? .trimStart : .trimEnd
            }
            else if model.timelineLayerSelectMode && touched.kind == .header && row?.track == nil && !compact && !horizontal { mode = .sweep }
            // Nas trilhas, no foco e no lote de ajuste, o losango anda sem toque longo. 17/12 (vídeo
            // do Alight no iPhone): com a UI v2, também na visão geral (antes rolava a timeline).
            else if (compact || UiV2.shared.ligada || row?.track != nil || row.map(allowsAdjustmentSummary) == true) &&
                        touched.kind == .key && TimelinePress.timeEdit(dx, dy) { mode = .key }
            else if boxStarts(row, touched) { mode = .box }
            // UI v2: segurar a barra de rolagem um instante e arrastar leva a lista por ela.
            else if !horizontal && onScrollBar(start, width: size.width) { mode = .bar }
            else { mode = horizontal ? .scrub : (compact ? .blocked : .scroll) }
            begin(mode, start: start, width: size.width)
            if mode == .sweep { sweepSeen = []; sweep(at: start, start: start, width: size.width) }
        } else if state == .began {
            let (row, touched) = hit(start, width: size.width)
            let dx = point.x - start.x, dy = point.y - start.y
            // Lista inteira: a rolagem vertical ganha já em ~31° (scrollWins);
            // fileira compacta: o empate de 45° (o vertical ali troca de camada).
            let horizontal = compact ? TimelinePress.horizontal(dx, dy) : !TimelinePress.scrollWins(dx, dy)
            // Editar (losango, alça, mover) exige eixo claro, 2:1.
            let edit = TimelinePress.timeEdit(dx, dy)
            let mode: Mode
            if edit && touched.kind == .key { mode = .key }
            else if edit && touched.kind == .trimStart { mode = .trimStart }
            else if edit && touched.kind == .trimEnd { mode = .trimEnd }
            // Modo "Selecionar": arrastar no VAZIO (ou no fundo de uma trilha) desenha o
            // retângulo e escolhe os losangos dentro; fora do modo, rola/scrub.
            else if boxStarts(row, touched) { mode = .box }
            // Escolhendo várias camadas: arrastar na vertical pela coluna das
            // pílulas soma cada camada por onde o dedo passa (TimelineController.kt).
            else if model.timelineLayerSelectMode && touched.kind == .header && row?.track == nil && !compact && !horizontal { mode = .sweep }
            else { mode = horizontal ? .scrub : (compact ? .step : .scroll) }
            begin(mode, start: start, width: size.width)
            if mode == .sweep { sweepSeen = []; sweep(at: start, start: start, width: size.width) }
        }
        if state == .began || state == .changed { lastPointer = point; pendingPointer = true }
        if state == .ended {
            update(point, size: size)
            let wasScroll = gesture?.mode == .scroll
            // 1.1.6: sem a inércia do scrub da Omega (P1-4): "solto e ele se mexe
            // sozinho"; o cabeçote fica no quadro em que o dedo soltou.
            // UI v2 (teste): a inércia volta só na v2, com τ ≈ 156 ms (T1 do AM).
            // 19/12/2026 (estudo novo do AM 5.0.273, pedido do dono: idêntico): a inércia vale
            // com a v2 ligada, também com a "Animação clássica" (par do TimelineController.kt).
            if gesture?.mode == .scrub && overX != 0 { bounceX(-velocity.x * Elastic.resistance, width: size.width) }
            else if gesture?.mode == .scroll && overY != 0 { bounceY(-velocity.y * Elastic.resistance, height: size.height) }
            else if gesture?.mode == .scrub && UiV2.shared.ligada && abs(velocity.x) >= m.flingMin {
                scrubFlinging = true; scrubVelocity = -velocity.x
            }
            finish(cancelled: false)
            if wasScroll && overY == 0 && abs(velocity.y) >= m.flingMin { scrollVelocity = -velocity.y }
        } else if state == .cancelled || state == .failed { finish(cancelled: true) }
    }

    private func hold(_ state: UIGestureRecognizer.State, start: CGPoint, point: CGPoint, size: CGSize) {
        guard !pinching else { return }
        ticker.wake()
        // Omega 0.3.2 (área 03): o toque longo da referência (P1-1, P1-5, P1-6, P1-7).
        if EditorTimelineRefresh.enabled { omegaHold(state, start: start, point: point, size: size); return }
        if state == .began {
            begin(.hold, start: start, width: size.width)
            // Só quando o dedo está sobre algo que o toque longo pega (clipe,
            // pílula, losango); no vazio e na régua não vibra (par do Android).
            if let g = gesture, g.row != nil, g.hit.kind != .none, g.hit.kind != .ruler { haptics.medium() }
        }
        if state == .changed, let g = gesture, g.mode == .hold {
            let dx = point.x - start.x, dy = point.y - start.y
            if hypot(dx, dy) >= m.axisSlop {
                let horizontal = compact ? TimelinePress.horizontal(dx, dy) : !TimelinePress.scrollWins(dx, dy)
                // Só um eixo CLARO edita: tempo 2:1 move, pilha 2:1 reordena; a diagonal só rola.
                let time = TimelinePress.timeEdit(dx, dy), stack = TimelinePress.stackEdit(dx, dy)
                let mode: Mode
                if boxStarts(g.row, g.hit) { mode = .box }
                else if (g.row?.track != nil && g.hit.kind != .key) || g.row == nil || g.hit.kind == .none || g.hit.kind == .ruler || g.hit.kind == .eye { mode = horizontal ? .scrub : (compact ? .step : .scroll) }
                else if g.hit.kind == .key { mode = time ? .key : (compact ? .step : .scroll) }
                else if g.hit.kind == .header { mode = !time && !compact ? .reorder : .blocked }
                else if time || compact { mode = .move }
                // Na pilha, o TRECHO sobe/desce sozinho (como na referência);
                // a linha inteira anda pela pílula.
                else { mode = stack ? .lift : .scroll }
                if mode == .move, let row = g.row, !model.selection.contains(row.id) {
                    model.select(layerId: row.id, additive: model.selection.count >= 2, openOptions: false)
                }
                begin(mode, start: start, width: size.width)
            }
        }
        if state == .began || state == .changed { lastPointer = point; pendingPointer = true }
        if state == .ended {
            update(point, size: size)
            if let g = gesture, g.mode == .hold, let row = g.row {
                if g.row?.track != nil {
                    tap(start, width: size.width)
                } else if g.hit.kind == .header {
                    // Segurar a pílula trava/destrava: a linha toda numa fileira compartilhada.
                    let locked = !row.locked
                    if row.shared != nil { model.engine.run { $0.beginUndoGroup() } }
                    for segment in row.segments where segment.locked != locked || row.shared == nil {
                        model.engine.setLayer(segment.id, locked: locked)
                    }
                    if row.shared != nil { model.engine.run { $0.endUndoGroup() } }
                    model.refreshModel(force: true)
                } else if g.hit.kind == .key { tap(start, width: size.width) }
                else if g.hit.kind != .eye && g.hit.kind != .none {
                    // Escolhendo várias camadas, segurar parado vale o mesmo que tocar.
                    if model.timelineLayerSelectMode { model.toggleTimelineLayerPick(row.id) }
                    else {
                        if !model.selection.contains(row.id) { model.select(layerId: row.id, additive: !model.selection.isEmpty) }
                        model.changeTimelineLayerSelectMode(true)
                    }
                }
            }
            finish(cancelled: false)
        } else if state == .cancelled || state == .failed { finish(cancelled: true) }
    }

    /// Cada camada sob o dedo (na coluna das pílulas) entra na seleção uma vez.
    private func sweep(at point: CGPoint, start: CGPoint, width: CGFloat) {
        let (row, _) = hit(CGPoint(x: start.x, y: point.y), width: width)
        guard let row, row.track == nil, sweepSeen.insert(row.id).inserted, !model.selection.contains(row.id) else { return }
        model.toggleTimelineLayerPick(row.id)
        haptics.tick()
    }
    private func update(_ point: CGPoint, size: CGSize) {
        guard var g = gesture else { return }
        let delta = frame(point.x, width: size.width) - TimeAxis.frameAt(x: g.start.x, view: g.view, pxPerFrame: ppf, centerX: size.width / 2)
        switch g.mode {
        case .sweep:
            sweep(at: point, start: g.start, width: size.width)
        case .scrub:
            let desired = g.view - Double((point.x - g.start.x) / ppf)
            holdView(desired)
            if m.am { overX = Elastic.rubber(CGFloat(desired - limitView(desired)) * ppf, size: size.width) }
        case .scroll:
            scrollList(to: g.scroll - (point.y - g.start.y), height: size.height)
        case .bar:
            scrollList(to: g.scroll + (point.y - g.start.y) * motion.barRatio, height: size.height)
        case .step:
            // Fileira compacta: sem lista para rolar, o arrasto vertical troca de
            // camada como as setas ‹ › (dedo para cima = a de baixo). `scroll`
            // guarda quanto do arrasto já virou passo.
            let steps = TimelinePress.compactSteps(g.start.y - point.y - g.scroll, row: m.row)
            guard steps != 0 else { return }
            g.scroll += CGFloat(steps) * m.row
            gesture = g
            guard let selected = model.primarySelection, let index = model.layers.firstIndex(where: { $0.id == selected }) else { return }
            let neighbor = index + (steps > 0 ? 1 : -1)
            if model.layers.indices.contains(neighbor) {
                model.select(layerId: model.layers[neighbor].id, additive: false)
                haptics.tick()
            }
        case .lift:
            liftTop = point.y - liftGrabOffset
            guard let row = g.row else { return }
            let layout = rowLayout
            // Fora da timeline: soltar ali cancela.
            let outside = point.x < 0 || point.x > size.width || point.y < 0 || point.y > size.height
            let next = outside ? TimelineRowDrop.Target.none
                : TimelineRowDrop.target(rows: layout.rows, tops: layout.tops, y: point.y - m.rowsTop + scrollY, moving: row, source: liftSource)
            if next != liftDrop {
                if next.kind != .none { haptics.tick() }
                liftDrop = next
            }
        case .reorder:
            reorderTop = point.y - reorderGrabOffset
            let target = min(max(0, rowIndex(point.y - m.rowsTop + scrollY)), max(0, rows.count - 1))
            if target != reorderTarget { reorderTarget = target; haptics.tick() }
        case .move where g.row?.inner == true:
            // 0.5.3: camada de dentro de um grupo aberto — o motor move na composição de dentro.
            guard let row = g.row else { return }
            let floor = innerFloor(row)
            let target = max(floor, GestureLimit.clampFrame(timelineFrame(Double(row.start) + delta), limit: g.limit))
            let change = target - row.start
            if change != g.sentDelta {
                openUndo(&g)
                if model.setGroupLayerRanges(group: row.group, layers: [row.id], starts: [row.start + change], ends: [row.end + change]) {
                    g.sentDelta = change
                }
                if EditorTimelineRefresh.enabled { omegaMoveInfo(start: row.start + g.sentDelta, delta: g.sentDelta) }
            }
        case .trimStart where g.row?.inner == true, .trimEnd where g.row?.inner == true:
            guard let row = g.row else { return }
            let origin = g.mode == .trimStart ? row.start : row.end
            let target = max(innerFloor(row), GestureLimit.clampFrame(timelineFrame(Double(origin) + delta), limit: g.limit))
            let current = innerRow(group: row.group, id: row.id) ?? row
            if (g.mode == .trimStart ? target != current.start : target != current.end) {
                openUndo(&g)
                model.trimGroupClip(group: row.group, layer: row.id, operation: g.mode == .trimStart ? 0 : 1, frame: target)
            }
        case .move:
            guard let row = g.row, let earliest = g.selection.map(\.startFrame).min(), let latest = g.selection.map(\.endFrame).max() else { return }
            // LINHA MAGNÉTICA: arrastar na horizontal REORDENA a fita em vez de
            // soltar o trecho no tempo — os vizinhos abrem espaço e a linha
            // volta a ficar encostada. Com a linha desligada vale o movimento
            // livre de sempre.
            if row.magnetic, g.selection.count == 1 {
                let desired = Double(row.start) + delta
                let snapped = model.snapping ? Snap.nearest(g.snapTargets, desired, extra: Snap.none, tol: Double(m.snapClip / ppf)) : Snap.none
                let target = Int64(GestureLimit.clampFrame(max(0, snapped == Snap.none ? timelineFrame(desired) : snapped), limit: g.limit))
                if target != g.sentFrame {
                    openUndo(&g)
                    if model.reorderClip(row.id, toFrame: target) { g.sentFrame = target }
                }
                guide = snapped
                return
            }
            let desired = timelineFrame(Double(row.start) + delta)
            let snapped = model.snapping ? Snap.span(g.snapTargets, start: desired, length: row.end - row.start, extra: Snap.none, tol: Double(m.snapClip / ppf)) : (start: desired, guide: Snap.none)
            let change = Int32(clamping: max(-Int64(earliest), min(Int64(GestureLimit.maxShift(maxEnd: latest, limit: g.limit)), Int64(snapped.start) - Int64(row.start))))
            guide = Int64(row.start) + Int64(change) == Int64(snapped.start) ? snapped.guide : Snap.none
            if change != g.sentDelta {
                openUndo(&g)
                for item in g.selection {
                    model.engine.setLayer(item.id, startFrame: item.startFrame + change, endFrame: item.endFrame + change, offsetFrames: item.offsetFrames, setOffset: false)
                }
                g.sentDelta = change; model.refreshModel(force: true)
                // Omega (P1-5): a régua realça os tiques novos e a barra de info segue o dedo.
                if EditorTimelineRefresh.enabled {
                    moveNew = (start: Int32(clamping: Int64(row.start) + Int64(change)), end: Int32(clamping: Int64(row.end) + Int64(change)))
                    omegaMoveInfo(start: Int32(clamping: Int64(earliest) + Int64(change)), delta: change)
                }
            }
        case .trimStart, .trimEnd:
            guard let row = g.row else { return }
            let origin = g.mode == .trimStart ? row.start : row.end
            let desired = Double(origin) + delta
            let snapped = model.snapping ? Snap.nearest(g.snapTargets, desired, extra: Snap.none, tol: Double(m.snapClip / ppf)) : Snap.none
            let magneticStart = g.mode == .trimStart && (model.editMode || row.magnetic)
            let proposed = snapped == Snap.none ? timelineFrame(desired) : snapped
            let target = GestureLimit.clampFrame(magneticStart ? proposed : max(0, proposed), limit: g.limit)
            let change = Int32(clamping: Int64(target) - Int64(origin))
            if change != g.sentDelta {
                openUndo(&g)
                if g.mode == .trimStart {
                    if magneticStart, let current = model.layers.first(where: { $0.id == row.id }) {
                        model.trimStart(row.id, at: Int64(current.startFrame) + Int64(change) - Int64(g.sentDelta))
                        if let changed = model.layers.first(where: { $0.id == row.id }) {
                            g.sentDelta += current.duration - changed.duration
                        }
                    } else { model.trimStart(row.id, at: Int64(target)) }
                } else { model.trimEnd(row.id, at: Int64(target)) }
                if !magneticStart { g.sentDelta = change }
                // Omega (P1-7): a barra de info com os seis campos do corte.
                if EditorTimelineRefresh.enabled { omegaTrimInfo(row.id, originalDuration: g.originalDuration) }
            }
            guide = snapped
        case .stretch:
            // Omega (P1-8): só a prévia da largura; o motor estica ao soltar (finish).
            guard let row = g.row, let current = stretch else { return }
            let left = g.hit.kind == .trimStart
            let origin = left ? row.start : row.end
            let edge = GestureLimit.clampFrame(max(0, timelineFrame(Double(origin) + delta)), limit: g.limit)
            stretch = left ? (id: current.id, start: min(edge, row.end - 1), end: current.end) : (id: current.id, start: current.start, end: max(edge, row.start + 1))
            if let s = stretch { omegaSpeedInfo(old: g.originalDuration, new: s.end - s.start) }
        case .key:
            guard let row = g.row, row.instants.indices.contains(g.keyIndex) else { return }
            let origin = row.instants[g.keyIndex]
            let desired = Double(origin) + delta
            let snapped = model.snapping ? Snap.nearest(g.snapTargets, desired, extra: Snap.none, tol: Double(m.snapKey / ppf)) : Snap.none
            let quantized = KeyDrag.quantize(desired, current: g.keyFrame, pxPerFrame: ppf, hysteresisPx: m.keyDragHysteresis)
            let target = min(g.keyLimits.hi, max(g.keyLimits.lo, snapped == Snap.none ? quantized : snapped))
            if target != g.keyFrame {
                openUndo(&g)
                let source = row.toLocal(g.keyFrame), destination = row.toLocal(target)
                let references = g.movingKeys.flatMap { key in
                    [NSNumber(value: key.property), NSNumber(value: key.effectIndex), NSNumber(value: key.paramIndex), NSNumber(value: source)]
                }
                // Commit all axes together and only advance the drag source
                // after acceptance. A refused collision must not lose the key.
                guard model.engine.keyframeSelection(row.id, references: references, action: 1, delta: destination - source) > 0 else { guide = Snap.none; break }
                g.keyFrame = target
                haptics.tick() // um tique por frame que o losango anda
                if let key = g.movingKeys.first { selectedKey = (row.id, target, TimelineTrack(property: Int(key.property), effect: key.effectIndex, param: key.paramIndex)) }
                // Fora do modo de escolha, a seleção da barra acompanha o losango movido.
                if !model.timelineKeySelectMode, model.timelineKeySelection != nil, let key = g.movingKeys.first {
                    var moved: KeyframeItem = key
                    moved.time = destination
                    model.tapTimelineKey(row.id, moved)
                }
                model.curveSelectedTime = destination
                model.refreshModel(force: true)
                // Omega (P1-7): `mm:ss:ff (xx,x %)` e o deslocamento na barra de info.
                if EditorTimelineRefresh.enabled { omegaKeyInfo(row, frame: target, origin: origin) }
            }
            guide = snapped == target ? snapped : Snap.none
        case .keys:
            // Cada passo manda ao motor só o INCREMENTO desde o último aceito;
            // colisão recusada deixa a seleção onde estava.
            let desired: Double = Double(g.grabFrame) + delta
            let snapped: Int32 = model.snapping ? Snap.nearest(g.snapTargets, desired, extra: Snap.none, tol: Double(m.snapKey / ppf)) : Snap.none
            let target: Int32 = snapped == Snap.none ? KeyDrag.quantize(desired, current: g.keyFrame, pxPerFrame: ppf, hysteresisPx: m.keyDragHysteresis) : snapped
            let raw: Int64 = Int64(target) - Int64(g.grabFrame)
            let want: Int32 = Int32(clamping: min(Int64(g.keyLimits.hi), max(Int64(g.keyLimits.lo), raw)))
            if want != g.sentDelta {
                openUndo(&g)
                let step: Int32 = Int32(clamping: Int64(want) - Int64(g.sentDelta))
                // O losango principal acompanha, se ele faz parte da seleção.
                var primaryMoves = false
                if let current = selectedKey { primaryMoves = primaryInKeySelection(current) }
            if model.shiftTimelineKeys(step, movingAdjustmentSummary: g.movingAdjustmentSummary) {
                    if primaryMoves, let current = selectedKey {
                        let frame: Int32 = Int32(clamping: Int64(current.frame) + Int64(step))
                        selectedKey = (current.layer, frame, current.track)
                    }
                    g.sentDelta = want
                    g.keyFrame = Int32(clamping: Int64(g.grabFrame) + Int64(want))
                    haptics.tick()
                }
            }
            guide = snapped != Snap.none && snapped == g.keyFrame ? snapped : Snap.none
        case .box:
            // Cantos no CONTEÚDO: a auto-rolagem nas bordas estende o retângulo.
            guard let base = g.boxBase else { return }
            let f0 = TimeAxis.frameAt(x: g.start.x, view: g.view, pxPerFrame: ppf, centerX: size.width / 2)
            let y0 = g.start.y - m.rowsTop + g.scroll
            let f1 = frame(point.x, width: size.width), y1 = point.y - m.rowsTop + scrollY
            boxRect = (f0, y0, f1, y1)
            let layout = rowLayout
            let diamondCy = m.barTop + m.diamondCyNormal
            let showAll = model.showAllKeyframes, selection = model.selection
            let adjustment = model.primarySelection.flatMap { model.canSelectAdjustmentKeySummary($0) ? $0 : nil }
            let picked = TimelineBoxSelect.pick(rows: layout.rows, tops: layout.tops, keyCy: { $0.track != nil ? timelineLaneHeight / 2 : diamondCy },
                frameLo: f0, frameHi: f1, yLo: y0, yHi: y1,
                keysVisible: { KeyframeVisibility.visible(showAll: showAll, isPropertyLane: $0.track != nil, selected: selection.contains($0.id)) },
                keySelectable: { row, key in
                    (row.id == adjustment && row.track == nil && !row.inner) || canEditKey(row, key)
                })
            let next = model.editableTimelineKeys(base.plusAll(picked), includingAdjustmentSummary: true)
            if model.timelineKeySelectMode && next != model.timelineKeySelection { model.timelineKeySelection = next }
        case .workArea:
            let area = model.workArea
            guard area.count == 2 else { break }
            let f = min(max(0, Int64(timelineFrame(frame(point.x, width: size.width)))), max(1, model.compositionDuration))
            workAreaDraft = workAreaHandle < 0 ? [min(f, area[1] - 1), area[1]] : [area[0], max(f, area[0] + 1)]
        case .hold, .blocked: break
        }
        gesture = g
    }

    /// Timeline do AE: alça da área de trabalho sob o dedo (alvo de 22 pt): −1 início, 1 fim, 0 nenhuma.
    private func workAreaHandleAt(_ point: CGPoint, width: CGFloat) -> Int {
        let area = model.workArea
        guard area.count == 2, point.y < m.rowsTop else { return 0 }
        let d0 = abs(point.x - x(Double(area[0]), width: width)), d1 = abs(point.x - x(Double(area[1]), width: width))
        if min(d0, d1) > 22 { return 0 }
        return d0 <= d1 ? -1 : 1
    }
    private func openUndo(_ g: inout Interaction) {
        if !g.undoOpen { model.beginGesture("timeline"); g.undoOpen = true }
    }
    private func limitView(_ v: Double) -> Double {
        min(TimeAxis.clampView(v, durationFrames: Int32(clamping: model.compositionDuration)), Double(model.navigationEnd))
    }
    // --- UI v2: elástico das pontas e barra de rolagem (par do TimelineController.kt) ---
    private var viewHeight: CGFloat { max(1, motion.height) }
    private func bounceX(_ v: CGFloat, width: CGFloat) {
        springVX = Elastic.bounceVelocity(v, size: width); springX = true; ticker.wake()
    }
    private func bounceY(_ v: CGFloat, height: CGFloat) {
        springVY = Elastic.bounceVelocity(v, size: height); springY = true; ticker.wake()
    }
    /// Rola a lista até `raw`; na UI v2 o que passa da ponta vira elástico.
    private func scrollList(to raw: CGFloat, height: CGFloat) {
        let rest = min(maxScroll(height), max(0, raw))
        scrollY = rest
        if m.am { overY = Elastic.rubber(raw - rest, size: height) }
    }
    /// O dedo segurou a barra fina da direita antes de arrastar?
    private func onScrollBar(_ point: CGPoint, width: CGFloat) -> Bool {
        guard m.am, !compact, let bar = motion.barFrame, motion.barRatio > 0,
              ProcessInfo.processInfo.systemUptime - motion.touchDownAt >= ScrollBars.grab else { return false }
        return point.x >= width - m.barReach && point.y >= bar.lowerBound - m.barReach && point.y <= bar.upperBound + m.barReach
    }
    private func holdView(_ desired: Double) {
        let target = limitView(desired)
        let frame = Int64(timelineFrame(target))
        heldView = target
        model.engine.run { $0.scrub(toFrame: frame) }; model.optimisticPlayhead(frame)
    }
    private func finish(cancelled: Bool) {
        pendingPointer = false
        guard let g = gesture else { return }
        // Gesto cortado no meio do elástico (2º dedo, cancelado, barra solta): volta da mesma forma.
        if overX != 0 && !springX { springVX = 0; springX = true }
        if overY != 0 && !springY { springVY = 0; springY = true }
        // Timeline do AE: soltar a alça grava a área (um passo de desfazer no motor).
        if g.mode == .workArea {
            if !cancelled, let draft = workAreaDraft, draft.count == 2, draft != model.workArea {
                model.setWorkArea(start: draft[0], end: draft[1])
                haptics.light()
            }
            workAreaDraft = nil
            workAreaHandle = 0
        }
        if g.mode == .reorder && !cancelled, g.row != nil, rows.indices.contains(reorderTarget), reorderTarget != reorderSource {
            commitReorder(source: reorderSource, target: reorderTarget)
        }
        if g.mode == .lift && !cancelled, let row = g.row, liftDrop.kind != .none,
           model.moveLayerToRow(row.id, anchor: liftDrop.anchor, mode: liftDrop.mode) {
            haptics.light()
            UIAccessibility.post(notification: .announcement,
                                 argument: AureaText.t(liftDrop.kind == .join ? "track2_row_joined" : "track2_row_moved"))
        }
        // VoiceOver: o arrasto só com gesto anuncia onde o keyframe ficou (par do Android).
        if !cancelled, g.mode == .key || g.mode == .keys, let row = g.row {
            let origin: Int32 = g.mode == .keys ? g.grabFrame : (row.instants.indices.contains(g.keyIndex) ? row.instants[g.keyIndex] : g.keyFrame)
            if g.keyFrame != origin {
                UIAccessibility.post(notification: .announcement, argument: Timecode.format(g.keyFrame, Float(model.compositionFps)))
            }
        }
        // Omega (P1-8): soltar a alça de velocidade estica a camada no motor (um passo).
        if g.mode == .stretch && !cancelled, let s = stretch, let row = g.row, s.start != row.start || s.end != row.end {
            if model.stretchLayerSpan(s.id, start: Int64(s.start), end: Int64(s.end)) { haptics.light() }
        }
        // Omega (P1-4): com a inércia do scrub, o scrub do motor fica aberto até ela parar.
        let flinging = g.mode == .scrub && scrubFlinging && !cancelled
        if g.mode == .scrub && !flinging { model.engine.run { $0.scrubEnd() } }
        if autoScrubbing {
            model.engine.run { $0.scrubEnd() }
            if let held = heldView { model.optimisticPlayhead(Int64(timelineFrame(held))) }
            autoScrubbing = false
        }
        if g.undoOpen { model.endGesture() }
        model.timelineKeyDragActive = false
        gesture = nil; guide = Snap.none; reorderSource = -1; reorderTarget = -1; boxRect = nil
        if !flinging { heldView = nil; scrubFlinging = false; scrubVelocity = 0 }
        liftId = 0; liftSource = -1; liftDrop = .none
        // Omega (área 03): o clipe desce, a régua sai do realce, a barra de info some.
        movingIds = []; moveOrig = nil; moveNew = nil; handleState = 0; stretch = nil; pendingLift = nil
        if model.timelineInfo != nil { model.timelineInfo = nil }
    }

    /// Omega (P1-4): para a inércia do scrub e fecha o scrub do motor (um toque só para).
    @discardableResult private func endScrubFling() -> Bool {
        guard scrubFlinging else { return false }
        scrubFlinging = false
        scrubVelocity = 0
        model.engine.run { $0.scrubEnd() }
        if let held = heldView { model.optimisticPlayhead(Int64(timelineFrame(held))) }
        heldView = nil
        return true
    }

    /// Solta a fileira `source` sobre a fileira `target` (o mesmo do Android):
    /// o grupo dela (a camada, ou a linha inteira) vai para logo acima/abaixo
    /// do grupo do destino, num passo de desfazer. Uma camada sozinha manda o
    /// MESMO comando de sempre.
    private func commitReorder(source: Int, target: Int) {
        let list = rows
        guard list.indices.contains(source), list.indices.contains(target) else { return }
        let from = list[source], to = list[target]
        if from.inner || to.inner {
            if from.inner, to.inner, from.group == to.group,
               model.reorderGroupInner(group: from.group, layer: from.id, target: to.id) { haptics.light() }
            return
        }
        // Omega (P0-1/P1-6): uma camada por linha; cada fileira anda sozinha.
        let keys = timelineGroupKeys(list, byLine: !EditorTimelineRefresh.enabled)
        guard keys.indices.contains(source), keys.indices.contains(target), keys[source] != keys[target] else { return }
        var block = Set<Int64>(), anchors = Set<Int64>()
        for (i, row) in list.enumerated() where row.track == nil {
            if keys[i] == keys[source] { for s in row.segments { block.insert(s.id) } }
            else if keys[i] == keys[target] { for s in row.segments { anchors.insert(s.id) } }
        }
        let order = model.layers.map(\.id)
        // A fileira do destino está onde está a camada MAIS ALTA dela.
        guard let anchor = order.first(where: { anchors.contains($0) }) else { return }
        let moves = TimelineRowOrder.moves(order: order, block: block, anchor: anchor, up: target < source)
        guard !moves.isEmpty else { return }
        let count = order.count
        model.engine.run { $0.beginUndoGroup() }
        for move in moves {
            model.engine.run { $0.setLayerOrder(move.id, newIndex: UInt32(count - 1 - move.index)) }
        }
        model.engine.run { $0.endUndoGroup() }
        haptics.light()
        model.refreshModel(force: true)
    }

    /// A pinça amplia em volta do cabeçote sem fazer scrub ou pausar.
    /// UI v2 com a "Animação clássica" desligada: o instante sob os dedos fica sob os
    /// dedos (T3 do AM); com o cabeçote fixo no meio, a vista anda pelo scrub do motor.
    /// 18/12 (item 9): com a v2 de fábrica (clássica ligada, padrão da 1.2.0) a pinça volta
    /// a ampliar em volta do cabeçote (par do Android): ancorar nos dedos fazia a timeline
    /// rolar sozinha (e pausar) a cada zoom.
    private func pinch(_ state: UIGestureRecognizer.State, _ scale: CGFloat, _ focus: CGPoint, touches: Int, width: CGFloat) {
        // 19/12/2026: o dono pediu a linha do tempo idêntica à do AM 5.0.273 (âncora no foco
        // da pinça, lida no código): a âncora nos dedos volta a valer com a v2 ligada.
        let anchored = UiV2.shared.ligada
        if state == .began {
            finish(cancelled: true); endScrubFling(); scrollVelocity = 0; pinching = true
            pinchPPS = pps
            haptics.tick()
            if anchored {
                pinchFocusFrame = frame(focus.x, width: width)
                // Par do Android (holdView): a pinça ancorada pausa; o scrub não volta a tocar no fim.
                pause()
                model.engine.run { $0.scrubBegin() }
            }
        }
        if pinching && (state == .began || state == .changed) {
            let next = Zoom.clamp(pinchPPS * scale)
            if abs(next - pps) > 0.001 { pps = next }
            // Com um dedo só (o outro saiu), o centro vira esse dedo: a vista não pula.
            if anchored, touches >= 2, let f = pinchFocusFrame {
                holdView(UiV2Gestures.anchoredView(focusFrame: f, focusX: focus.x, centerX: width / 2,
                                                   pxPerFrame: TimeAxis.pxPerFrame(pps: next, density: 1, fps: fps)))
            }
        }
        if state == .ended || state == .cancelled || state == .failed {
            pinching = false
            if pinchFocusFrame != nil {
                pinchFocusFrame = nil
                model.engine.run { $0.scrubEnd() }
                if let held = heldView { model.optimisticPlayhead(Int64(timelineFrame(held))) }
                heldView = nil
            }
        }
    }
    private func tick(size: CGSize) {
        let now = ProcessInfo.processInfo.systemUptime
        if !rowBorn.isEmpty {
            // Fade das fileiras novas: o relógio anda (redesenha) até o último terminar.
            rowBorn = rowBorn.filter { now - $0.value < TimelineRowFade.duration }
            fadeClock = now
        }
        let dt = CGFloat(ticker.lastTick > 0 ? min(0.05, max(0, now - ticker.lastTick)) : 1.0 / 60)
        ticker.lastTick = now
        if springX {
            (overX, springVX) = Elastic.spring(overX, springVX, dt: dt)
            if overX == 0 && springVX == 0 { springX = false }
        }
        if springY {
            (overY, springVY) = Elastic.spring(overY, springVY, dt: dt)
            if overY == 0 && springVY == 0 { springY = false }
        }
        // UI v2: fileiras a caminho do lugar e barras sumindo redesenham até terminar.
        if motion.needsFrame(now) { fadeClock = now }
        // Touch delivery can exceed display cadence. Apply only the newest
        // sample each tick and always flush the release position in pan/hold.
        if pendingPointer {
            pendingPointer = false
            update(lastPointer, size: size)
        }
        // Omega (P1-5): o pulso de 130 ms do clipe levantado redesenha enquanto dura.
        if !movingIds.isEmpty && now - liftStart < LiftPulse.duration + 1.0 / 60 { pulseClock = now }
        // Omega (P1-4): inércia do scrub, com a desaceleração da rolagem vertical.
        if gesture == nil && scrubFlinging {
            let desired = restFrame + Double(scrubVelocity * dt / max(0.0001, ppf))
            let clamped = min(TimeAxis.clampView(desired, durationFrames: Int32(clamping: model.compositionDuration)), Double(model.navigationEnd))
            let advanced = abs(clamped - restFrame) > 1e-6
            holdView(desired)
            // UI v2: bateu na ponta com velocidade, passa um pouco e volta.
            if m.am && clamped != desired { bounceX(scrubVelocity, width: size.width) }
            scrubVelocity *= UiV2.shared.ligada ? CGFloat(UiV2Gestures.flingDecay(dt: Double(dt)))
                : CGFloat(pow(0.998, Double(dt) * 1000))
            // Bateu no começo da composição (ou no fim da navegação), ou parou: fecha o scrub.
            if abs(scrubVelocity) < 12 || !advanced { endScrubFling() }
        }
        if let g = gesture {
            // Auto-rolagem em RAMPA (par do Android): faixa min(48, 1/3 da janela),
            // velocidade cresce com o quanto o dedo entrou nela, até 360 pt/s.
            var moved = false
            if g.mode == .move || g.mode == .key || g.mode == .keys || g.mode == .trimStart || g.mode == .trimEnd || g.mode == .box || g.mode == .stretch {
                let zone = AutoScroll.zone(maxZone: m.autoEdge, viewport: size.width - m.headerColumn)
                // Omega (P1-5): 38 das bordas, 1× ao entrar e até 5× na borda (120 pt/s × fator).
                let factor = EditorTimelineRefresh.enabled
                    ? OmegaScroll.edgeFactor(pos: lastPointer.x, from: g.start.x, start: 0, end: size.width,
                                             zone: AutoScroll.zone(maxZone: m.autoEdge, viewport: size.width), intent: m.autoIntent)
                    : AutoScroll.speed(pos: lastPointer.x, from: g.start.x, start: m.headerColumn, end: size.width, zone: zone, intent: m.autoIntent)
                if factor != 0 {
                    // Auto-scroll moves the presentation window; the editing gesture
                    // reapplies its absolute target and the core remains authoritative.
                    // Teto do gesto: a vista não passa de max(conteúdo, duração) + 10 s do começo.
                    let next = GestureLimit.clampView(viewFrame + Double(AutoScroll.step(factor: factor, maxSpeed: m.autoSpeed, dt: dt) / ppf), current: viewFrame, limit: g.limit)
                    let target = min(TimeAxis.clampView(next, durationFrames: Int32(clamping: model.compositionDuration)), Double(model.navigationEnd))
                    // Scrub, não seek: o seek republicava o status e relia os
                    // painéis 60 vezes por segundo (a borda engasgava).
                    if !autoScrubbing { model.engine.run { $0.scrubBegin() }; autoScrubbing = true }
                    heldView = target; model.timelineScrub(Int64(timelineFrame(target)))
                    moved = true
                }
            }
            if (g.mode == .reorder || g.mode == .box || g.mode == .lift) && !compact {
                let zone = AutoScroll.zone(maxZone: m.autoEdge, viewport: size.height - m.rowsTop)
                // Omega (P1-6): faixas próprias do reordenar (em cima até rowsTop + 19).
                let factor = EditorTimelineRefresh.enabled && g.mode == .reorder
                    ? OmegaScroll.reorderFactor(y: lastPointer.y, height: size.height, rowsTop: m.rowsTop, zone: m.autoEdge)
                    : AutoScroll.speed(pos: lastPointer.y, from: g.start.y, start: m.rowsTop, end: size.height, zone: zone, intent: m.autoIntent)
                if factor != 0 {
                    scrollY = min(maxScroll(size.height), max(0, scrollY + AutoScroll.step(factor: factor, maxSpeed: m.autoSpeed, dt: dt)))
                    moved = true
                }
            }
            if moved { update(lastPointer, size: size) }
        } else if abs(scrollVelocity) > 1 {
            let next = min(maxScroll(size.height), max(0, scrollY + scrollVelocity * dt))
            // Inércia com a desaceleração do UIScrollView (0,998 por ms): a lista
            // desliza como qualquer lista do iOS; 0,94 por quadro parava seco.
            if next == scrollY {
                if m.am { bounceY(scrollVelocity, height: size.height) }
                scrollVelocity = 0
            } else {
                scrollY = next; scrollVelocity *= CGFloat(pow(0.998, Double(dt) * 1000))
                if abs(scrollVelocity) < 12 { scrollVelocity = 0 }
            }
        }
        // 1.0.6: sem memória (`blocked`) não repede a cada tique; só quando ela voltar.
        if mediaNeedsRefresh || thumbCache.starved || (thumbCache.blocked && model.thumbnailWorkAllowed) {
            mediaNeedsRefresh = false
            refreshMedia(size: size)
        }
        // Otimização geral: sem trabalho por quadro, o relógio para (ver `tickNeeded`).
        if !tickNeeded(now: now) { ticker.sleep() }
    }
    /// Há o que fazer no próximo tique? As mesmas condições do corpo do `tick`.
    /// `blocked` continua tiquando (sem pedir nada) para reler quando a memória voltar.
    private func tickNeeded(now: TimeInterval) -> Bool {
        gesture != nil || pendingPointer || scrubFlinging || abs(scrollVelocity) > 1 || !rowBorn.isEmpty
            || (!movingIds.isEmpty && now - liftStart < LiftPulse.duration + 1.0 / 60)
            || springX || springY || motion.gliding || (m.am && motion.barShowing(now - 0.05))
            || mediaNeedsRefresh || thumbCache.starved || thumbCache.blocked
    }
    /// Desenha `body` com a opacidade `alpha` aplicada ao GRUPO (uma camada só,
    /// par do `saveLayer` do Android): barra, miniaturas e losangos não somam
    /// transparência uns sobre os outros. Opaco: direto no contexto.
    private func faded(_ context: inout GraphicsContext, alpha: Double, _ body: (inout GraphicsContext) -> Void) {
        guard alpha < 1 else { body(&context); return }
        var outer = context
        outer.opacity = context.opacity * alpha
        outer.drawLayer { layer in body(&layer) }
    }

    /// A rolagem que a memória do projeto guarda: no compacto, a da lista inteira.
    private var rememberedScroll: CGFloat { compact ? (compactSavedScroll ?? scrollY) : scrollY }

    /// Nova leitura das camadas da composição aberta: as que nasceram começam o
    /// fade (par do `TimelineController.noteLayers` do Android).
    private func noteLayers(_ ids: [Int64]) {
        let previous: [Int64]? = fadeProject == memoryKey ? fadeKnown : nil
        fadeProject = memoryKey
        fadeKnown = ids
        // Omega (P1-9): o fade é da linha que SAI do foco, não da camada nova.
        if EditorTimelineRefresh.enabled { return }
        let born = TimelineRowFade.born(previous: previous, current: ids)
        guard !born.isEmpty else { return }
        let now = ProcessInfo.processInfo.systemUptime
        for id in born { rowBorn[id] = now }
        fadeClock = now
    }

    /// Opacidade da fileira agora (1 = parada). Só anima se TODOS os trechos são
    /// novos: um corte (o pedaço novo divide a linha velha) não pisca.
    private func rowAlpha(_ row: TimelineRow, now: TimeInterval) -> Double {
        guard !rowBorn.isEmpty else { return 1 }
        var oldest = TimeInterval.greatestFiniteMagnitude
        for segment in row.segments {
            guard let born = rowBorn[segment.id] else { return 1 }
            oldest = min(oldest, born)
        }
        return TimelineRowFade.alpha(now - oldest)
    }

    private func revealSelection(size: CGSize) {
        guard !compact, gesture == nil, let id = model.primarySelection, let index = rows.firstIndex(where: { $0.segment(id) != nil }) else { return }
        let top = rowTop(index), bottom = top + rowHeight(rows[index])
        // 0.3.6: a vista é o que fica ACIMA do painel por cima (doca, painel, adicionar).
        let visibleHeight = TimelineReveal.viewport(height: size.height, rowsTop: m.rowsTop, obscured: obscuredBottom)
        guard visibleHeight > 0 else { return }
        let target = TimelineReveal.target(top: top, bottom: bottom, scroll: scrollY, viewport: visibleHeight)
        if target != scrollY { scrollY = min(maxScroll(size.height), max(0, target)) }
    }
}

/// The same priority and geometry as Android RowHit; drawing and hit testing
/// share TimelineMetrics so a handle cannot be grabbed beneath the header.
private struct TimelineHit {
    /// `currentTime`: Omega (área 03, P1-3) — a zona de 100 × 38 do tempo atual, por cima da régua.
    enum Kind { case none, ruler, eye, header, key, trimStart, trimEnd, previous, next, back, body, currentTime }
    var kind: Kind
    var key = -1
    /// A fileira sob o dedo (numa fileira compartilhada, a linha inteira); −1 = nenhuma.
    var index = -1
    static func contentLeft(_ m: TimelineMetrics, _ x0: CGFloat, _ x1: CGFloat) -> CGFloat {
        max(x0, m.headerColumn) + (x1 - x0 < m.narrowBar ? m.padLNarrow : m.padL)
    }
    static func contentRight(_ m: TimelineMetrics, _ x0: CGFloat, _ x1: CGFloat, _ width: CGFloat) -> CGFloat {
        min(x1, width) - (x1 - x0 < m.narrowBar ? m.padRNarrow : m.padR)
    }
    /// A tampa fica antes da borda temporal real; o scroll nunca a prende ao cabeçalho.
    static func capLeft(_ m: TimelineMetrics, _ x0: CGFloat) -> CGFloat { x0 - m.capWidth }
    /// Onde a seta › começa; a ‹ fica logo antes dela (as duas juntas na ponta direita).
    static func nextArrowLeft(_ m: TimelineMetrics, _ x0: CGFloat, _ x1: CGFloat, _ width: CGFloat) -> CGFloat {
        contentRight(m, x0, x1, width) - m.arrowSlot
    }
    /// `point.y` medido do topo da BARRA (a fileira vai de −barTop a row − barTop).
    /// `header`: largura da pílula (fileira) ou da coluna do ▸/▾ (trilha); `eyeRight`:
    /// o olho ocupa x < eyeRight (0 = sem olho).
    static func test(_ m: TimelineMetrics, point: CGPoint, width: CGFloat, x0: CGFloat, x1: CGFloat, handles: Bool, compact: Bool, instants: [Int32], view: Double, ppf: CGFloat,
                     header: CGFloat, eyeRight: CGFloat, canEditKey: (Int) -> Bool) -> TimelineHit {
        let x = point.x, y = point.y
        guard y >= -m.barTop && y < m.row - m.barTop else { return TimelineHit(kind: .none) }
        // Pílula: x < 28 é o olho (mostra/esconde); o resto é o cabeçalho (tocar
        // abre/fecha as trilhas, segurar trava/reordena).
        if x < header { return TimelineHit(kind: x < eyeRight ? .eye : .header) }
        // O losango editável conserva a folga junto às alças. O núcleo ainda
        // tem prioridade sobre a tampa e as setas do modo antigo, como no Android.
        var key = -1
        var keyDistance = m.keyHitHalf
        let keyCy = compact ? m.diamondCyCompact : m.diamondCyNormal
        if abs(y - keyCy) <= m.keyTouchHalf && !instants.isEmpty {
            let left = TimeAxis.frameAt(x: x - m.keyHitHalf, view: view, pxPerFrame: ppf, centerX: width / 2)
            let right = TimeAxis.frameAt(x: x + m.keyHitHalf, view: view, pxPerFrame: ppf, centerX: width / 2)
            let first = Keyframes.nearestIndex(instants, left)
            let last = Keyframes.nearestIndex(instants, right)
            for i in first...last {
                let px = TimeAxis.xOf(frame: Double(instants[i]), view: view, pxPerFrame: ppf, centerX: width / 2)
                let dx = abs(px - x)
                if dx <= keyDistance && (key < 0 || dx < keyDistance) && canEditKey(i) {
                    key = i
                    keyDistance = dx
                }
            }
        }
        let over = y < m.bodyHitBottom, mid = (x0 + x1) / 2
        let start = handles && over && x0 >= header && x >= x0 - m.trimInsetStart - m.trimTouchOut && x < min(x0 - m.trimInsetStart + m.trimWidth, mid)
        let end = handles && over && x1 <= width && x > max(x1 - ClipGeometry.trimPaintEndInset(clipWidth: x1 - x0, requested: m.trimWidth), mid) && x <= x1 - m.trimInsetEnd + m.trimWidth + m.trimTouchOut
        if key >= 0 && (keyDistance <= m.keyTouchHalf || start || end) { return TimelineHit(kind: .key, key: key) }
        if start { return TimelineHit(kind: .trimStart) }
        if end { return TimelineHit(kind: .trimEnd) }
        if !EditorTimelineRefresh.enabled && compact && over && x >= capLeft(m, x0) && x < x0 { return TimelineHit(kind: .back) }
        if !EditorTimelineRefresh.enabled && over && x >= x0 && x <= x1 && compact {
            // Redesenho 2026-09-29: a tampa branca "‹" na ponta esquerda volta
            // (sai da seção); as setas de trocar de camada ‹ › moram juntas na
            // ponta direita (par do TimelineHit.kt).
            let next = nextArrowLeft(m, x0, x1, width), prev = next - m.arrowSlot
            if prev >= max(x0, m.headerColumn) {
                if x >= next && x <= next + m.arrowSlot + m.arrowTouchPad { return TimelineHit(kind: .next) }
                if x >= prev - m.arrowTouchPad && x < next { return TimelineHit(kind: .previous) }
            }
        }
        if key >= 0 { return TimelineHit(kind: .key, key: key) }
        if over && x >= x0 && x <= x1 { return TimelineHit(kind: .body) }
        return TimelineHit(kind: .none)
    }
}

/// Vibrações da timeline com os geradores PREPARADOS uma vez (criar um por
/// toque atrasava a primeira vibração e às vezes a perdia). `snap` = o encaixe
/// num alvo (borda, cabeçote, keyframe, marca) ao mover, aparar ou arrastar
/// losango — o tique do Android `setGuide`.
@MainActor
final class TimelineHaptics {
    static let shared = TimelineHaptics()
    private let selection = UISelectionFeedbackGenerator()
    private let lightImpact = UIImpactFeedbackGenerator(style: .light)
    private let mediumImpact = UIImpactFeedbackGenerator(style: .medium)
    private let heavyImpact = UIImpactFeedbackGenerator(style: .heavy)
    private let notice = UINotificationFeedbackGenerator()
    func prepare() { selection.prepare(); lightImpact.prepare() }
    func snap() { selection.selectionChanged(); selection.prepare() }
    func tick() { selection.selectionChanged(); selection.prepare() }
    func light() { lightImpact.impactOccurred(); lightImpact.prepare() }
    func medium() { mediumImpact.impactOccurred() }
    func heavy() { heavyImpact.impactOccurred() }
    func warning() { notice.notificationOccurred(.warning) }
}

/// Zoom e rolagem da timeline por projeto: sobrevivem à timeline sumir e
/// voltar (o layout de celular recria a vista quando a doca/painel abre).
@MainActor
enum TimelineViewMemory {
    static var state: [String: (pps: CGFloat, scrollY: CGFloat)] = [:]
    /// 1.2.4 (item 11): o chip Todas/Seleção por projeto (par do `TimelineViewMemory` do Android).
    static var showAll: [String: Bool] = [:]
}

/// UIKit only arbitrates touch ownership. All coordinates remain in the same
/// point space as Canvas; it neither stores nor edits the project.
@MainActor
/// Leitor de tela: ligar e desligar o 3D e o desfoque pelo cabeçalho da camada (par do Android).
private struct LayerSwitchActions: ViewModifier {
    let layer: LayerItem
    let model: AureaModel

    private func label(_ key: String, _ on: Bool) -> Text {
        Text(AureaText.t(key) + ": " + AureaText.t(on ? "common_on" : "common_off"))
    }

    @ViewBuilder func body(content: Content) -> some View {
        if UiV2.shared.ligada && !layer.locked && layer.kind != 3 {
            let blur = content.accessibilityAction(named: label("editor_desfoque_movimento", layer.motionBlur)) {
                model.setLayerMotionBlur(layer.id, on: !layer.motionBlur)
            }
            if (8...10).contains(Int(layer.kind)) { blur } else {
                blur.accessibilityAction(named: label("sh_add_tab_3d", layer.threeD)) { model.setLayer3D(layer.id, on: !layer.threeD) }
            }
        } else { content }
    }
}

private struct TimelineGestureSurface: UIViewRepresentable {
    /// (onde soltou, onde pousou)
    var tap: (CGPoint, CGPoint) -> Void
    var pan: (UIGestureRecognizer.State, CGPoint, CGPoint, CGPoint) -> Void
    var hold: (UIGestureRecognizer.State, CGPoint, CGPoint) -> Void
    var pinch: (UIGestureRecognizer.State, CGFloat, CGPoint, Int) -> Void
    /// Omega (área 03): o prazo do toque longo pelo alvo sob o dedo (nil = 0,5 s de sempre).
    var holdDuration: ((CGPoint) -> TimeInterval)? = nil
    func makeCoordinator() -> Coordinator { Coordinator(self) }
    func makeUIView(context: Context) -> UIView {
        let view = UIView(); view.backgroundColor = .clear; view.isMultipleTouchEnabled = true
        #if DEBUG
        if ProcessInfo.processInfo.environment["AUREA_UI_TEST_PROBE"] == "1" {
            view.isAccessibilityElement = true
            view.accessibilityIdentifier = "aurea.parity.timeline"
            view.accessibilityLabel = AureaText.t("i18n_timeline_surface")
        }
        #endif
        let tap = UITapGestureRecognizer(target: context.coordinator, action: #selector(Coordinator.tapped(_:)))
        let pan = UIPanGestureRecognizer(target: context.coordinator, action: #selector(Coordinator.panned(_:)))
        pan.maximumNumberOfTouches = 1
        let hold = UILongPressGestureRecognizer(target: context.coordinator, action: #selector(Coordinator.held(_:)))
        // Toque longo só com o dedo QUIETO: um dedo que rasteja 4 pt em 500 ms está
        // começando a rolar — o hold falha e o pan (que espera por ele) assume.
        hold.minimumPressDuration = 0.5; hold.allowableMovement = 4
        let pinch = UIPinchGestureRecognizer(target: context.coordinator, action: #selector(Coordinator.pinched(_:)))
        pan.require(toFail: hold); tap.require(toFail: pan); tap.require(toFail: hold)
        let recognizers: [UIGestureRecognizer] = [tap, pan, hold, pinch]
        for recognizer in recognizers { recognizer.delegate = context.coordinator; view.addGestureRecognizer(recognizer) }
        return view
    }
    func updateUIView(_ uiView: UIView, context: Context) { context.coordinator.parent = self }
    final class Coordinator: NSObject, UIGestureRecognizerDelegate {
        var parent: TimelineGestureSurface
        private var holdStart = CGPoint.zero
        private var tapStart = CGPoint.zero
        private var panStart = CGPoint.zero
        init(_ parent: TimelineGestureSurface) { self.parent = parent }
        func gestureRecognizer(_ gestureRecognizer: UIGestureRecognizer, shouldRecognizeSimultaneouslyWith otherGestureRecognizer: UIGestureRecognizer) -> Bool {
            gestureRecognizer is UIPinchGestureRecognizer || otherGestureRecognizer is UIPinchGestureRecognizer
        }
        /// Onde o dedo pousou: o toque que andou além do slop não é toque.
        func gestureRecognizer(_ gestureRecognizer: UIGestureRecognizer, shouldReceive touch: UITouch) -> Bool {
            if gestureRecognizer is UITapGestureRecognizer { tapStart = touch.location(in: gestureRecognizer.view) }
            if gestureRecognizer is UIPanGestureRecognizer { panStart = touch.location(in: gestureRecognizer.view) }
            if let press = gestureRecognizer as? UILongPressGestureRecognizer {
                holdStart = touch.location(in: gestureRecognizer.view)
                // Omega (P1-1/P1-7): 95 % do toque longo no cabeçalho e no clipe, 25 %
                // nas alças e no corpo do foco, 90 % no losango do foco.
                if let duration = parent.holdDuration?(holdStart) { press.minimumPressDuration = max(0.05, duration) }
            }
            return true
        }
        @objc func tapped(_ sender: UITapGestureRecognizer) {
            if sender.state == .ended { parent.tap(sender.location(in: sender.view), tapStart) }
        }
        @objc func panned(_ sender: UIPanGestureRecognizer) {
            let point = sender.location(in: sender.view)
            parent.pan(sender.state, panStart, point, sender.velocity(in: sender.view))
        }
        @objc func held(_ sender: UILongPressGestureRecognizer) {
            let point = sender.location(in: sender.view)
            parent.hold(sender.state, holdStart, point)
        }
        @objc func pinched(_ sender: UIPinchGestureRecognizer) { parent.pinch(sender.state, sender.scale, sender.location(in: sender.view), sender.numberOfTouches) }
    }
}

// =============================================================================
// Omega 0.3.2 (área 03): a timeline da referência — par do TimelinePainter.kt e
// do TimelineController.kt. Ordem de pintura (P0-2): linhas → cabeçalhos e
// alças ≡ → régua opaca → tiques, marcadores, aba do tempo e cursor.
// =============================================================================

/// Otimização geral: o que os filhos de acessibilidade por camada da timeline mostram
/// (`AureaModel.layerA11yRevision` + seleção + qual timeline).
struct TimelineLayerA11yKey: Equatable {
    let revision: UInt64
    let selection: Set<Int64>
    let omega: Bool
}

/// Otimização geral: portão dos filhos de acessibilidade por camada. Com centenas de
/// camadas, cada publicação do modelo (status, cabeçote) refazia um botão por camada;
/// atrás deste portão eles só se refazem quando a chave muda. As ações leem o modelo
/// na hora do toque.
struct TimelineLayerA11y<Content: View>: View, Equatable {
    let key: TimelineLayerA11yKey
    @ViewBuilder let content: () -> Content

    var body: some View { content() }

    nonisolated static func == (lhs: TimelineLayerA11y, rhs: TimelineLayerA11y) -> Bool { lhs.key == rhs.key }
}

/// Otimização geral: os efeitos das camadas com trilhas abertas, relidos do motor
/// quando a revisão do modelo (ou o conjunto aberto) muda. `revision` só anda
/// quando alguma lista mudou de verdade: é ela que entra na chave do layout das
/// fileiras, então mexer em OUTRA camada não refaz mais todas as fileiras.
@MainActor final class TimelineLaneEffects {
    private var checked = false
    private var checkedRevision: UInt32 = 0
    private var checkedExpanded: Set<Int64> = []
    private var lists: [Int64: [EffectItem]] = [:]
    private(set) var revision: UInt32 = 0

    func refresh(_ model: AureaModel, expanded: Set<Int64>) -> UInt32 {
        let modelRevision = model.status.modelRevision
        if checked && modelRevision == checkedRevision && expanded == checkedExpanded { return revision }
        checked = true
        checkedRevision = modelRevision
        checkedExpanded = expanded
        var next: [Int64: [EffectItem]] = [:]
        for id in expanded { next[id] = Self.read(model, id) }
        if next != lists {
            lists = next
            revision &+= 1
        }
        return revision
    }

    /// A lista da última leitura (a mesma que decidiu a `revision`).
    func effects(_ model: AureaModel, _ id: Int64) -> [EffectItem] {
        lists[id] ?? Self.read(model, id)
    }

    private static func read(_ model: AureaModel, _ id: Int64) -> [EffectItem] {
        model.engine.effects(forLayer: id).map { row in
            EffectItem(effectId: (row["effectId"] as? NSNumber)?.uint32Value ?? 0,
                typeId: (row["typeId"] as? NSNumber)?.uint32Value ?? 0,
                name: row["name"] as? String ?? "",
                enabled: row["enabled"] as? Bool ?? true,
                paramCount: (row["paramCount"] as? NSNumber)?.uint32Value ?? 0,
                known: row["known"] as? Bool ?? true)
        }
    }
}

/// Otimização geral: o relógio de 60 Hz da timeline (antes um `Timer.publish` sempre
/// ligado, que acordava a main 60 vezes por segundo mesmo com a timeline parada).
/// `wake()` liga; o `tick` da timeline desliga com `sleep()` quando não há mais
/// trabalho por quadro. O assunto (`ticks`) é sempre o mesmo: o `onReceive` assina
/// uma vez só, como antes.
final class TimelineTicker {
    let ticks = PassthroughSubject<Void, Never>()
    /// Instante do último tique (o `dt` da inércia e da auto-rolagem); 0 = o próximo é o primeiro.
    var lastTick: TimeInterval = 0
    private var timer: AnyCancellable?

    func wake() {
        guard timer == nil else { return }
        lastTick = 0
        timer = Timer.publish(every: 1.0 / 60, on: .main, in: .common).autoconnect()
            .sink { [weak self] _ in self?.ticks.send(()) }
    }

    func sleep() {
        timer?.cancel()
        timer = nil
    }
}

/// Rótulos dos clipes com reticências no meio, por camada e largura em degraus
/// (medir texto a cada quadro custaria caro; só muda com o zoom).
@MainActor final class TimelineOmegaTextCache {
    private var names: [Int64: (bucket: Int, name: String, fitted: String)] = [:]
    /// 17/12 (vídeo do Alight): o losango na mão neste quadro (x, centro da barra), desenhado
    /// por cima da régua no fim do `drawOmega`; e o menor início dos clipes que andam (marca na régua).
    var liftPoint: CGPoint?
    var moveMarkX: CGFloat?
    private var shapesRead: Set<Int64> = []
    private var shapeKinds: [Int64: (type: Int, sides: Int, aspect: CGFloat)] = [:]
    /// Tipo, lados e largura ÷ altura da forma viva; nil = caminho livre ou vetorial.
    func shapeKind(_ id: Int64) -> (type: Int, sides: Int, aspect: CGFloat)? { shapeKinds[id] }
    private var swatchRevision: UInt64?
    private var swatchTime: TimeInterval = 0

    /// O desenho da forma, guardado: relido quando o modelo muda e no máximo 2 vezes por segundo
    /// (a consulta pega a trava do modelo, e isto roda dentro do desenho). Par do `readSwatch` do Kotlin.
    func readShape(id: Int64, revision: UInt64, params: (Int64) -> [Float]) {
        let now = CACurrentMediaTime()
        if swatchRevision != revision && now - swatchTime > 0.5 { swatchRevision = revision; swatchTime = now; shapesRead.removeAll(); shapeKinds.removeAll() }
        guard shapesRead.insert(id).inserted else { return }
        // [0] tipo · [2] lados · [5] largura · [6] altura (Engine::query_shape_params).
        let shape = params(id)
        if shape.count > 6 && shape[0].isFinite && shape[2].isFinite && shape[5].isFinite && shape[6].isFinite {
            let aspect: CGFloat = shape[5] > 0 && shape[6] > 0 ? min(max(CGFloat(shape[5] / shape[6]), 0.2), 5) : 1
            shapeKinds[id] = (type: Int(shape[0]), sides: min(max(Int(shape[2].rounded()), 3), 24), aspect: aspect)
        }
    }
    func fitted(_ id: Int64, name: String, bucket: Int, width: CGFloat) -> String {
        if let hit = names[id], hit.bucket == bucket, hit.name == name { return hit.fitted }
        let font = UIFont.systemFont(ofSize: 11, weight: .medium)
        let result = MiddleEllipsis.fit(name) { (($0 as NSString).size(withAttributes: [.font: font]).width) <= width }
        if names.count > 256 { names.removeAll() }
        names[id] = (bucket, name, result)
        return result
    }
}

/// ARGB → Color (sRGB), para a cor do cartão (`ClipColors.solid`).
private func omegaColor(_ argb: UInt32) -> Color {
    Color(.sRGB, red: Double((argb >> 16) & 0xFF) / 255, green: Double((argb >> 8) & 0xFF) / 255,
          blue: Double(argb & 0xFF) / 255, opacity: Double((argb >> 24) & 0xFF) / 255)
}

/// Losango arredondado (proporção 2:3) de altura `h`, centrado na origem.
/// 17/12 (vídeo do Alight no iPhone): o clipe que anda fica a 50 % e o cursor marca o quadro
/// atual com uma faixa branca a 45 % por cima do clipe. Iguais às do Android (TimelinePainter).
private enum TimelineLook {
    static let moveGhost: Double = 0.5
    static let nowBand = Color.white.opacity(0.45)
}

private func omegaDiamondPath(_ h: CGFloat) -> Path {
    let hh = h / 2, hw = h / 3, k: CGFloat = 0.22
    let px: [CGFloat] = [0, hw, 0, -hw], py: [CGFloat] = [-hh, 0, hh, 0]
    var path = Path()
    for i in 0..<4 {
        let p = (i + 3) % 4, q = (i + 1) % 4
        let inPoint = CGPoint(x: px[i] + (px[p] - px[i]) * k, y: py[i] + (py[p] - py[i]) * k)
        let outPoint = CGPoint(x: px[i] + (px[q] - px[i]) * k, y: py[i] + (py[q] - py[i]) * k)
        if i == 0 { path.move(to: inPoint) } else { path.addLine(to: inPoint) }
        path.addQuadCurve(to: outPoint, control: CGPoint(x: px[i], y: py[i]))
    }
    path.closeSubpath()
    return path
}

extension TimelineView {
    // MARK: Omega · gestos

    /// "Seleção múltipla" da referência: o modo de escolher várias, ou 2+ escolhidas.
    private var omegaMulti: Bool { omegaMultiSelection(layerSelectMode: model.timelineLayerSelectMode, selected: model.selection.count) }

    /// Prazo do toque longo pelo alvo sob o dedo (base 0,4 s, a do Android 12+).
    func omegaHoldDuration(_ point: CGPoint, width: CGFloat) -> TimeInterval {
        let (row, touched) = hit(point, width: width)
        let target: OmegaHold.Target
        switch touched.kind {
        case .trimStart, .trimEnd: target = .trim
        case .body: target = .body
        case .key: target = .key
        case .header: target = row?.track == nil ? .header : .other
        default: target = .other
        }
        let fraction = UiV2.shared.animV2 ? UiV2Gestures.holdFraction(target, compact: compact) : OmegaHold.fraction(target, compact: compact)
        return OmegaHold.base * fraction
    }

    /// Toques curtos (P1-1, P1-2, P1-3). No foco, qualquer toque fora do olho, de
    /// um losango e do tempo atual sai do foco.
    /// 0.5.3: o toque caiu no chevron do grupo (a caixa da miniatura na pílula, com folga de 6 pt)?
    private func groupChevronHit(_ point: CGPoint) -> Bool {
        let reach: CGFloat = 6
        return point.x >= max(m.omegaThumbLeft - reach, m.eyeHitRight) && point.x <= m.omegaThumbLeft + m.omegaThumbWidth + reach
            && point.x < m.headerColumn
    }

    /// Símbolos de 3D e de desfoque de movimento no cabeçalho (19/12/2026, pedido do dono): tocar
    /// liga ou desliga na própria camada, sem mudar a seleção; cada toque é um passo de desfazer.
    private func headerSwitchTap(_ row: TimelineRow, _ point: CGPoint) -> Bool {
        guard row.hasSwitches, compact || !omegaMulti || model.selection.isEmpty,
              let which = HeaderSwitch.at(m, x: point.x) else { return false }
        eyeToggledAt = ProcessInfo.processInfo.systemUptime
        haptics.light()
        if row.locked { model.toast = AureaText.t("editor_camada_bloqueada_desbloqueie_editar"); return true }
        switch which {
        case .threeD: if !row.intrinsic3D { model.setLayer3D(row.id, on: !row.threeD) }
        case .motionBlur: model.setLayerMotionBlur(row.id, on: !row.motionBlur)
        }
        return true
    }

    /// Linha de dentro: o 1º toque escolhe; dois toques entram no grupo com ela escolhida.
    private func innerTap(_ row: TimelineRow) {
        UISelectionFeedbackGenerator().selectionChanged()
        pause()
        let key = GroupInnerKey(group: row.group, layer: row.id)
        let now = ProcessInfo.processInfo.systemUptime
        if lastInnerTap == key && now - lastInnerTapAt <= 0.3 {
            lastInnerTap = nil
            model.openGroup(row.group)
            model.selectTimelineLayer(row.id)
            return
        }
        lastInnerTap = key
        lastInnerTapAt = now
        if isRowSelected(row) {
            if !staysInAdjustmentTools(row) { model.clearGroupInnerSelection() }
        } else {
            model.selectGroupInner(group: row.group, layer: row.id)
        }
    }

    /// 0.5.3: mover/aparar uma camada de dentro recusado (tempo do grupo alterado ou travada).
    private func innerRefused(_ row: TimelineRow) -> Bool {
        guard !row.inlineEditable || row.locked else { return false }
        haptics.warning()
        model.toast = AureaText.t(row.inlineEditable ? "editor_camada_bloqueada_desbloqueie_editar" : "om_tl_group_inline_locked_time")
        return true
    }

    /// O começo da composição de dentro no tempo de fora (a camada de dentro não passa dele).
    private func innerFloor(_ row: TimelineRow) -> Int32 {
        guard let g = segmentRow(row.group) else { return 0 }
        return max(0, g.start - g.offset)
    }

    private func omegaTap(_ point: CGPoint, width: CGFloat) {
        // Toque que só PAROU uma inércia não é toque (igual ao Android).
        let stoppedScroll = abs(scrollVelocity) > 1
        scrollVelocity = 0
        let stoppedFling = endScrubFling()
        let (row, touched) = hit(point, width: width)
        // 0.3.6 (keys): exceto no losango — ali o alvo é claro (o toque "não
        // pegava" logo depois de rolar). Par do Android.
        if (stoppedFling || stoppedScroll) && touched.kind != .key { return }
        // 0.5.3: linha de dentro de um grupo aberto — escolhe no lugar; dois toques entram no grupo.
        if let row, row.inner, !compact, touched.kind != .ruler, touched.kind != .currentTime {
            innerTap(row)
            return
        }
        // 0.5.3: o chevron do grupo (no lugar da miniatura da pílula) abre/fecha o conteúdo.
        if let row, !compact, row.track == nil, row.type == .group, groupChevronHit(point) {
            UISelectionFeedbackGenerator().selectionChanged()
            model.toggleInlineGroup(row.id)
            UIAccessibility.post(notification: .announcement, argument: AureaText.t(model.isInlineGroupOpen(row.id) ? "om_tl_group_contents_shown" : "om_tl_group_contents_hidden"))
            return
        }
        if let row, touched.kind == .header, headerSwitchTap(row, point) { return }
        if edgeFlagTap(touched, point, width: width) { return }
        switch touched.kind {
        // 18/12 (pedido do dono): o toque no tempo atual não liga mais marcador — cada toque
        // perto do cabeçote deixava um "do nada". Vale o mesmo da régua, sem levar o cursor;
        // o marcador fica no botão do transporte e no segurar do tempo.
        case .ruler, .currentTime:
            // 0.3.6: com a barra da camada ou um painel aberto por cima (foco), o toque
            // na régua é o de SAIR: fecha como o resto do foco e não leva o cabeçote.
            if compact {
                if ProcessInfo.processInfo.systemUptime - eyeToggledAt < 0.2 { return }
                selectedKey = nil
                model.editorBackFromTimeline()
                return
            }
            // 17/12 (pedido do dono, como no Alight): painel aberto com a timeline inteira (curva
            // de easing flutuante) — o toque na régua só fecha o painel; o tempo fica.
            if rulerClosesPanel() { return }
            // 18/12 (como no Alight): com camada escolhida (também no "Todas"), só desfaz a seleção.
            if rulerLeavesSelection() { return }
            guard touched.kind == .ruler else { return }
            // 0.3.3 recursos: a régua da 0.3.2 — leva o cabeçote ao instante do dedo;
            rulerSeek(point.x, width: width)
            return
        case .eye:
            guard let row else { return }
            haptics.light()
            // Com a seleção múltipla o olho some: o toque ali soma/tira a camada.
            if !compact && row.track == nil && omegaMulti && !model.selection.isEmpty {
                model.toggleTimelineLayerPick(row.id)
            } else {
                model.engine.setLayer(row.id, visible: !row.visible)
                model.refreshModel(force: true)
                eyeToggledAt = ProcessInfo.processInfo.systemUptime
            }
            return
        case .key:
            guard let row, row.keysAt.indices.contains(touched.key) else { return }
            // No modo de escolher camadas o losango do resumo é parte do clipe.
            if model.timelineLayerSelectMode && row.track == nil && !model.timelineKeySelectMode {
                model.toggleTimelineLayerPick(row.id)
                UISelectionFeedbackGenerator().selectionChanged()
                return
            }
            keyTap(row, index: touched.key)
            return
        default:
            break
        }
        if model.timelineKeySelectMode, let row, touched.kind == .body,
           (model.timelineKeySelection?.layer == row.id || allowsAdjustmentSummary(row)) { return }
        // Dois toques no clipe: revela as trilhas de todas as propriedades da camada.
        if let row, row.track == nil, touched.kind == .body, !omegaMulti {
            let now = ProcessInfo.processInfo.systemUptime
            if row.id == lastBodyTap && now - lastBodyTapAt <= 0.3 {
                lastBodyTap = -1
                revealLanes(row)
                return
            }
            lastBodyTap = row.id
            lastBodyTapAt = now
        }
        if compact {
            // Referência: no foco o toque curto sai dele (exceto logo depois do olho).
            if ProcessInfo.processInfo.systemUptime - eyeToggledAt < 0.2 { return }
            selectedKey = nil
            if let row, [.header, .body, .trimStart, .trimEnd].contains(touched.kind),
               staysInAdjustmentTools(row) { return }
            model.editorBackFromTimeline()
            return
        }
        switch touched.kind {
        case .header:
            guard let row else { return }
            if let track = row.track {
                // ▸/▾ da trilha de GRUPO: mostra/esconde as trilhas por eixo.
                if track.group {
                    let key = TimelineLaneGroupKey(layer: row.id, track: track)
                    if openGroups.contains(key) { openGroups.remove(key) } else { openGroups.insert(key) }
                    UISelectionFeedbackGenerator().selectionChanged()
                }
                return
            }
            UISelectionFeedbackGenerator().selectionChanged()
            // Com seleção múltipla: põe ou tira; sem ela: escolhe a camada, que entra em foco.
            if omegaMulti { model.toggleTimelineLayerPick(row.id) }
            else { pause(); selectedKey = nil; model.selectTimelineLayer(row.id) }
        case .body, .trimStart, .trimEnd:
            guard let row else { return }
            if model.timelineKeySelectMode && model.timelineKeySelection?.layer == row.id { return }
            if let track = row.track {
                if !laneCurveTap(row, x: point.x, width: width) { trackTap(row, track) }
                return
            }
            // UI v2 (medido no AM 5.0.273): na seleção múltipla, tocar no CLIPE sai do modo e escolhe só
            // ele; somar e tirar camadas é pelo cabeçalho. Par do `selectTap` do Kotlin.
            if m.am && model.timelineLayerSelectMode {
                pause(); selectedKey = nil
                model.changeTimelineLayerSelectMode(false)
                model.selectTimelineLayer(row.id)
                UISelectionFeedbackGenerator().selectionChanged()
                return
            }
            let timelineOnly: Bool = !model.selection.isEmpty && model.selection == model.timelineOnlySelection
            switch timelineLayerTap(picking: model.timelineLayerSelectMode, compact: false, selected: model.selection.count,
                                    tappedSelected: model.selection.contains(row.id), timelineOnly: timelineOnly) {
            case .leaveCompact: selectedKey = nil; model.editorBackFromTimeline()
            case .toggle:
                selectedKey = nil
                if model.timelineLayerSelectMode { model.toggleTimelineLayerPick(row.id) }
                else { model.select(layerId: row.id, additive: true) }
                UISelectionFeedbackGenerator().selectionChanged()
            case .replace: pause(); selectedKey = nil; model.selectTimelineLayer(row.id)
            case .deselect:
                selectedKey = nil
                if !staysInAdjustmentTools(row) { model.clearSelection() }
            }
        case .none:
            selectedKey = nil
            model.clearTimelineKeySelection()
            // Com a seleção múltipla, o vazio a limpa; sem ela, a casca decide.
            if model.timelineLayerSelectMode {
                model.clearSelection()
                model.changeTimelineLayerSelectMode(false)
            } else {
                model.editorBackFromTimeline()
            }
        default:
            break
        }
    }

    /// Régua: leva o cabeçote ao instante do dedo. 1.2.6: com batidas marcadas, quase todo
    /// toque caía a 8 pt de uma marca, puxava o cursor e abria o editor. Agora o editor só
    /// abre no toque em cima da marca em que o cursor JÁ está.
    private func rulerSeek(_ px: CGFloat, width: CGFloat) {
        let frames = markers.map { Int64($0.frame) }
        let at: (Int64) -> CGFloat = { x(Double($0), width: width) }
        UISelectionFeedbackGenerator().selectionChanged()
        let playhead = Int64(model.status.playhead)
        if MarkerNav.opens(frames, x: px, playhead: playhead, near: m.omegaMarkerNear, xOf: at) {
            model.openMarkerEditor(playhead)
            return
        }
        let marker = MarkerNav.target(frames, x: px, width: width, playhead: model.status.playhead, near: m.omegaMarkerPull, xOf: at)
        model.seek(toFrame: marker ?? Int64(max(0, timelineFrame(frame(px, width: width)))))
    }

    /// Régua: em cima de um marcador (3 pt) vai até ele; no resto leva o cursor ao
    /// quadro tocado (relatório #11 — antes só navegava entre marcadores).
    private func omegaRulerTap(_ px: CGFloat, width: CGFloat) {
        let frames = markers.map { Int64($0.frame) }
        let marker = MarkerNav.target(frames, x: px, width: width, playhead: model.status.playhead, near: m.omegaMarkerPull,
                                      xOf: { x(Double($0), width: width) })
        pause()
        model.seek(toFrame: marker ?? Int64(max(0, timelineFrame(frame(px, width: width)))))
        UISelectionFeedbackGenerator().selectionChanged()
        if model.timelineLayerSelectMode { return }
        model.editorBackFromTimeline()
    }

    /// O toque longo começa uma linha a reordenar? (fundo da linha ou alça ≡, na visão geral).
    private func omegaReorders(_ touched: TimelineHit, point: CGPoint, width: CGFloat) -> Bool {
        guard !compact, !omegaMulti, touched.kind != .key,
              rows.indices.contains(touched.index), rows[touched.index].track == nil else { return false }
        return touched.kind == .none || point.x >= width - m.omegaGripZone
    }

    /// Toque longo da Omega: o que a referência faz em cada lugar.
    private func omegaHold(_ state: UIGestureRecognizer.State, start: CGPoint, point: CGPoint, size: CGSize) {
        if state == .began {
            endScrubFling()
            let (row, touched) = hit(start, width: size.width)
            if touched.kind == .currentTime {
                // P1-3: o menu ancorado na aba do tempo (editar ou excluir o marcador do quadro).
                haptics.heavy()
                pause()
                timeMenuOpen = true
                return
            }
            if let row, row.inner, !compact {
                // 0.5.3: camada de dentro de um grupo aberto — alças aparam, o corpo move.
                if innerRefused(row) { begin(.blocked, start: start, width: size.width) }
                else if omegaReorders(touched, point: start, width: size.width) {
                    begin(.reorder, start: start, width: size.width)
                }
                else if touched.kind == .trimStart || touched.kind == .trimEnd {
                    haptics.light()
                    begin(touched.kind == .trimStart ? .trimStart : .trimEnd, start: start, width: size.width)
                } else if touched.kind == .body {
                    haptics.heavy()
                    if !isRowSelected(row) { model.selectGroupInner(group: row.group, layer: row.id) }
                    begin(.hold, start: start, width: size.width)
                    pendingInnerLift = true
                } else {
                    begin(.hold, start: start, width: size.width)
                }
            } else if boxStarts(row, touched) {
                begin(.box, start: start, width: size.width)
            } else if omegaReorders(touched, point: start, width: size.width) {
                begin(.reorder, start: start, width: size.width)
            } else if let row, compact && row.track == nil && (touched.kind == .trimStart || touched.kind == .trimEnd) {
                // Alças do foco (P1-7); com o painel Velocidade, as de velocidade (P1-8).
                haptics.light()
                let edge: Mode = touched.kind == .trimStart ? .trimStart : .trimEnd
                let mode: Mode = model.speedHandlesActive ? .stretch : edge
                begin(mode, start: start, width: size.width)
            } else if touched.kind == .key {
                haptics.light()
                begin(.key, start: start, width: size.width)
            } else if let row, row.track == nil && touched.kind == .body {
                // Levantar (P1-5): o clipe sobe na hora; o arrasto o leva (com a seleção
                // múltipla, todas as escolhidas). Nada é escolhido antes de o dedo andar.
                haptics.heavy()
                let now = ProcessInfo.processInfo.systemUptime
                movingIds = model.selection.contains(row.id) && model.selection.count >= 2 ? model.selection : [row.id]
                liftStart = now
                pulseClock = now
                begin(.hold, start: start, width: size.width)
                pendingLift = row.id
            } else if let row, !compact && row.track == nil && touched.kind == .header {
                // Segurar o cabeçalho (P1-1; A.01 cede à referência): seleção múltipla e varredura.
                haptics.heavy()
                pause()
                if !model.timelineLayerSelectMode {
                    if !(model.selection.count == 1 && model.selection.contains(row.id)) {
                        model.select(layerId: row.id, additive: false, openOptions: false)
                    }
                    model.changeTimelineLayerSelectMode(true)
                } else {
                    model.toggleTimelineLayerPick(row.id)
                }
                begin(.sweep, start: start, width: size.width)
                sweepSeen = [row.id]
            } else {
                begin(.hold, start: start, width: size.width)
            }
        }
        if state == .changed, gesture?.mode == .hold, pendingInnerLift {
            let dx = point.x - start.x, dy = point.y - start.y
            if hypot(dx, dy) >= m.axisSlop {
                pendingInnerLift = false
                pause()
                begin(.move, start: start, width: size.width)
            }
        } else if state == .changed, gesture?.mode == .hold, let lifted = pendingLift {
            let dx = point.x - start.x, dy = point.y - start.y
            if hypot(dx, dy) >= m.axisSlop {
                pendingLift = nil
                pause()
                if !model.selection.contains(lifted) { model.select(layerId: lifted, additive: omegaMulti, openOptions: false) }
                begin(.move, start: start, width: size.width)
                omegaLift()
            }
        } else if state == .changed, let g = gesture, g.mode == .hold {
            let dx = point.x - start.x, dy = point.y - start.y
            if hypot(dx, dy) >= m.axisSlop {
                let horizontal = TimelinePress.horizontal(dx, dy)
                let vertical: Mode = compact ? .blocked : .scroll
                let mode: Mode = horizontal ? .scrub : vertical
                begin(mode, start: start, width: size.width)
            }
        }
        if state == .began || state == .changed { lastPointer = point; pendingPointer = true }
        if state == .ended {
            pendingInnerLift = false
            update(point, size: size)
            finish(cancelled: false)
        } else if state == .cancelled || state == .failed { pendingInnerLift = false; finish(cancelled: true) }
    }

    /// Menu do tempo atual (P1-3): editar o marcador do quadro (ou criar um com nome)
    /// e excluí-lo, se houver. Introdução/final da referência não se aplicam; o
    /// quadro de capa (P2-6) ainda não existe no motor.
    func omegaTimeMenuEntries() -> [MenuEntry] {
        let frame = model.status.playhead
        var entries: [MenuEntry] = [
            .item(AureaText.t("marker_edit"), glyph: CupertinoGlyph.Bookmark, tag: "timeline.currentTime.menu.edit") {
                model.openMarkerEditor(frame)
            },
        ]
        if model.markerFrames.contains(frame) {
            entries.append(.item(AureaText.t("common_delete"), glyph: CupertinoGlyph.Trash, destructive: true,
                                 tag: "timeline.currentTime.menu.delete") { model.deleteMarker(frame) })
        }
        // Timeline do AE: marca na camada escolhida e a área de trabalho no cabeçote.
        if let layer = model.selection.first, model.selection.count == 1,
           model.layers.contains(where: { $0.id == layer && !$0.locked }) {
            entries.append(.item(AureaText.t("aet_layer_marker_here"), glyph: CupertinoGlyph.Bookmark,
                                 tag: "timeline.currentTime.menu.layerMarker") { model.openLayerMarkerEditor(layer, frame: frame) })
        }
        entries.append(.item(AureaText.t("aet_work_area_start_here"), tag: "timeline.currentTime.menu.workIn") {
            model.setWorkAreaStartAtPlayhead()
        })
        entries.append(.item(AureaText.t("aet_work_area_end_here"), tag: "timeline.currentTime.menu.workOut") {
            model.setWorkAreaEndAtPlayhead()
        })
        if model.workArea.count == 2 {
            entries.append(.item(AureaText.t("aet_trim_to_work_area"), tag: "timeline.currentTime.menu.trimWork") { model.trimToWorkArea() })
            entries.append(.item(AureaText.t("aet_work_area_clear"), tag: "timeline.currentTime.menu.clearWork") { model.clearWorkArea() })
        }
        return entries
    }

    /// O clipe sobe: pulso de 130 ms, sombra forte, régua em realce e a barra de info.
    private func omegaLift() {
        guard let g = gesture, g.mode == .move, let row = g.row else { return }
        // O pulso começou no toque longo; só recomeça se não houve.
        if movingIds.isEmpty {
            let now = ProcessInfo.processInfo.systemUptime
            liftStart = now
            pulseClock = now
        }
        movingIds = Set(g.selection.map(\.id))
        handleState = 3
        moveOrig = (start: row.start, end: row.end)
        moveNew = (start: row.start, end: row.end)
        omegaMoveInfo(start: g.selection.map(\.startFrame).min() ?? row.start, delta: 0)
    }

    // MARK: Omega · barra de info (P1-5 / P1-7 / P1-8)
    private func signedTime(_ delta: Int32) -> String {
        (delta < 0 ? "\u{2212}" : "+") + Timecode.format(Int32(clamping: abs(Int64(delta))), fps)
    }

    func omegaMoveInfo(start: Int32, delta: Int32) {
        model.timelineInfo = [
            TimelineInfoItem(label: AureaText.t("om_tl_info_start"), value: Timecode.format(start, fps)),
            TimelineInfoItem(label: AureaText.t("om_tl_info_offset"), value: signedTime(delta)),
        ]
    }

    func omegaTrimInfo(_ id: Int64, originalDuration: Int32) {
        guard let layer = model.layers.first(where: { $0.id == id }) else { return }
        let duration: Int32 = layer.endFrame - layer.startFrame
        model.timelineInfo = [
            TimelineInfoItem(label: AureaText.t("om_tl_info_start"), value: Timecode.format(layer.startFrame, fps)),
            TimelineInfoItem(label: AureaText.t("om_tl_info_in"), value: Timecode.format(layer.offsetFrames, fps)),
            TimelineInfoItem(label: AureaText.t("om_tl_info_end"), value: Timecode.format(layer.endFrame, fps)),
            TimelineInfoItem(label: AureaText.t("om_tl_info_out"), value: Timecode.format(layer.offsetFrames &+ duration, fps)),
            TimelineInfoItem(label: AureaText.t("om_tl_info_duration"), value: Timecode.format(duration, fps)),
            TimelineInfoItem(label: AureaText.t("om_tl_info_change"), value: signedTime(duration &- originalDuration)),
        ]
    }

    func omegaSpeedInfo(old: Int32, new: Int32) {
        model.timelineInfo = [
            TimelineInfoItem(label: AureaText.t("om_tl_info_duration"), value: Timecode.format(new, fps)),
            TimelineInfoItem(label: AureaText.t("om_tl_info_change"), value: signedTime(new &- old)),
        ]
    }

    func omegaKeyInfo(_ row: TimelineRow, frame: Int32, origin: Int32) {
        let span = Double(max(1, row.end - row.start))
        let percent = min(100, max(0, Double(frame - row.start) / span * 100))
        let formatter = NumberFormatter()
        formatter.minimumFractionDigits = 1
        formatter.maximumFractionDigits = 1
        let text = formatter.string(from: NSNumber(value: percent)) ?? String(format: "%.1f", percent)
        model.timelineInfo = [
            TimelineInfoItem(label: AureaText.t("om_tl_info_key"), value: Timecode.format(frame, fps) + " (" + text + " %)"),
            TimelineInfoItem(label: AureaText.t("om_tl_info_offset"), value: signedTime(frame &- origin)),
        ]
    }

    /// Barra de info por cima da régua enquanto o dedo arrasta (a barra de reprodução pode ler o mesmo estado).
    func omegaInfoBar(_ info: [TimelineInfoItem]) -> some View {
        HStack(spacing: 4) {
            ForEach(Array(info.enumerated()), id: \.offset) { index, item in
                if index > 0 { Spacer().frame(width: 6) }
                Text(item.label).font(.aurea(size: 11)).foregroundColor(AureaColors.muted).lineLimit(1)
                Text(item.value).font(.aurea(size: 12)).monospacedDigit().foregroundColor(AureaColors.text).lineLimit(1)
            }
        }
        .padding(.horizontal, 10)
        .padding(.vertical, 4)
        .background(RoundedRectangle(cornerRadius: 8).fill(AureaColors.editorPanel))
        .padding(.top, 2)
        .accessibilityElement(children: .combine)
        .accessibilityIdentifier("timeline.info")
        .allowsHitTesting(false)
    }

    /// A dica do marcador (P1-3), uma vez por aparelho, quando a timeline abre sem marcadores.
    func omegaMarkerHint() {
        guard EditorTimelineRefresh.enabled, !UserDefaults.standard.bool(forKey: "aurea.timeline.omegaMarkerHint") else { return }
        let model = self.model
        Task { @MainActor in
            try? await Task.sleep(nanoseconds: 900_000_000)
            guard model.markerFrames.isEmpty, !UserDefaults.standard.bool(forKey: "aurea.timeline.omegaMarkerHint") else { return }
            model.toast = AureaText.t("om_tl_marker_hint")
            UserDefaults.standard.set(true, forKey: "aurea.timeline.omegaMarkerHint")
        }
    }

    // MARK: Omega · leitor de tela (P0-3, P2-4)
    /// Cada cabeçalho é um elemento (mesmo id do Android): nome, visível/oculta,
    /// escolhida, e as ações mostrar/ocultar, pôr na seleção e mover para cima/baixo.
    /// Otimização geral: os filhos por camada (atrás do `TimelineLayerA11y`) e, à parte,
    /// os da régua e do tempo (`omegaTimeAccessibility`), na mesma ordem de antes.
    @ViewBuilder var omegaLayerAccessibility: some View {
        let layers = model.layers
        let count = layers.count
        ForEach(Array(layers.enumerated()), id: \.element.id) { index, layer in
            Button(layer.name) { model.selectTimelineLayer(layer.id) }
                .accessibilityValue(AureaText.t(layer.visible ? "om_tl_visible" : "om_tl_hidden"))
                .accessibilityAddTraits(model.selection.contains(layer.id) ? .isSelected : [])
                .accessibilityAction(named: Text(AureaText.t(layer.visible ? "editor_ocultar_camada" : "editor_mostrar_camada"))) {
                    model.engine.setLayer(layer.id, visible: !layer.visible); model.refreshModel(force: true)
                }
                .accessibilityAction(named: Text(AureaText.t("om_tl_toggle_selection"))) {
                    if !model.timelineLayerSelectMode {
                        model.select(layerId: layer.id, additive: false, openOptions: false)
                        model.changeTimelineLayerSelectMode(true)
                    } else {
                        model.toggleTimelineLayerPick(layer.id)
                    }
                }
                .modifier(LayerSwitchActions(layer: layer, model: model))
                .accessibilityAction(named: Text(AureaText.t("om_tl_move_up"))) {
                    guard index > 0 else { return }
                    model.engine.run { $0.setLayerOrder(layer.id, newIndex: UInt32(count - index)) }
                    model.refreshModel(force: true)
                }
                .accessibilityAction(named: Text(AureaText.t("om_tl_move_down"))) {
                    guard index < count - 1 else { return }
                    model.engine.run { $0.setLayerOrder(layer.id, newIndex: UInt32(count - index - 2)) }
                    model.refreshModel(force: true)
                }
                .accessibilityIdentifier("timeline.layer.\(layer.id)")
            Button(AureaText.t(layer.visible ? "editor_ocultar_camada" : "editor_mostrar_camada") + ": " + layer.name) {
                model.engine.setLayer(layer.id, visible: !layer.visible); model.refreshModel(force: true)
            }
            .accessibilityIdentifier("timeline.layer.\(layer.id).eye")
            if layer.clipToBelow {
                // Mesmo id do Android: o leitor de tela ouve a máscara de recorte.
                Text(layer.name + ": " + AureaText.t("editor_recortada_camada_abaixo"))
                    .accessibilityIdentifier("timeline.layer.\(layer.id).clip")
            }
        }
    }

    @ViewBuilder var omegaTimeAccessibility: some View {
        Text(AureaText.t("om_tl_ruler"))
            .accessibilityAction(named: Text(AureaText.t("om_tl_prev_marker"))) { model.seekToPreviousMarker() }
            .accessibilityAction(named: Text(AureaText.t("om_tl_next_marker"))) { model.seekToFollowingMarker() }
            .accessibilityIdentifier("timeline.ruler")
        Button(AureaText.t("om_tl_current_time")) { model.toggleMarkerAt(model.status.playhead) }
            .accessibilityValue(Timecode.format(Int32(clamping: model.status.playhead), fps))
            .accessibilityHint(AureaText.t("editor_marcar_ou_desmarcar_este_instante"))
            .accessibilityAction(named: Text(AureaText.t("om_tl_time_options"))) { model.openMarkerEditor(model.status.playhead) }
            // Timeline do AE: a área de trabalho também pelo VoiceOver (par do Android).
            .accessibilityAction(named: Text(AureaText.t("aet_work_area_start_here"))) { model.setWorkAreaStartAtPlayhead() }
            .accessibilityAction(named: Text(AureaText.t("aet_work_area_end_here"))) { model.setWorkAreaEndAtPlayhead() }
            .accessibilityAction(named: Text(AureaText.t("aet_work_area_clear"))) { model.clearWorkArea() }
            .accessibilityIdentifier("timeline.currentTime")
        // Alças do foco (P1-7/P1-8): aparar (ou esticar a velocidade) um quadro por vez.
        if compact, model.selection.count == 1, let id = model.primarySelection,
           let layer = model.layers.first(where: { $0.id == id }), !layer.locked {
            let speed = model.speedHandlesActive
            Text(AureaText.t(speed ? "om_tl_speed_handle_a11y" : "om_tl_trim_start_a11y", layer.name))
                .accessibilityAction(named: Text(AureaText.t("om_tl_frame_earlier"))) { omegaNudge(layer, start: true, by: -1, speed: speed) }
                .accessibilityAction(named: Text(AureaText.t("om_tl_frame_later"))) { omegaNudge(layer, start: true, by: 1, speed: speed) }
                .accessibilityIdentifier("timeline.clip.\(id).trimStart")
            Text(AureaText.t(speed ? "om_tl_speed_handle_a11y" : "om_tl_trim_end_a11y", layer.name))
                .accessibilityAction(named: Text(AureaText.t("om_tl_frame_earlier"))) { omegaNudge(layer, start: false, by: -1, speed: speed) }
                .accessibilityAction(named: Text(AureaText.t("om_tl_frame_later"))) { omegaNudge(layer, start: false, by: 1, speed: speed) }
                .accessibilityIdentifier("timeline.clip.\(id).trimEnd")
        }
    }

    /// Um quadro na borda do foco, pelo leitor de tela: aparar ou esticar a velocidade.
    private func omegaNudge(_ layer: LayerItem, start: Bool, by delta: Int64, speed: Bool) {
        let s = Int64(layer.startFrame), e = Int64(layer.endFrame)
        if start {
            let frame = s + delta
            guard frame >= 0, frame < e else { return }
            if speed { model.stretchLayerSpan(layer.id, start: frame, end: e) } else { model.trimStart(layer.id, at: frame) }
        } else {
            let frame = e + delta
            guard frame > s else { return }
            if speed { model.stretchLayerSpan(layer.id, start: s, end: frame) } else { model.trimEnd(layer.id, at: frame) }
        }
    }

    // MARK: Timeline do AE · pintura
    /// Área de trabalho na régua: faixa de 4 pt sobre o buffer da prévia, as duas
    /// alças (3 × 14 pt) que o dedo arrasta e um véu leve fora dela (par do Android).
    private func drawWorkArea(_ context: inout GraphicsContext, size: CGSize) {
        let area: [Int64] = workAreaDraft ?? model.workArea
        guard area.count == 2 else { return }
        let x0 = x(Double(area[0]), width: size.width), x1 = x(Double(area[1]), width: size.width)
        let bottom = m.rowsTop - 3
        let veil = Color.black.opacity(0.25)
        if x0 > 0 { context.fill(Path(CGRect(x: 0, y: 0, width: min(x0, size.width), height: bottom)), with: .color(veil)) }
        if x1 < size.width { context.fill(Path(CGRect(x: max(x1, 0), y: 0, width: size.width - max(x1, 0), height: bottom)), with: .color(veil)) }
        guard x1 >= 0, x0 <= size.width else { return }
        let gold = Color(.sRGB, red: 1, green: 0.79, blue: 0.30, opacity: 1)
        context.fill(Path(CGRect(x: max(x0, 0), y: bottom - 4, width: min(x1, size.width) - max(x0, 0), height: 4)), with: .color(gold.opacity(0.7)))
        context.fill(Path(roundedRect: CGRect(x: x0, y: bottom - 14, width: 3, height: 14), cornerRadius: 1.5), with: .color(gold))
        context.fill(Path(roundedRect: CGRect(x: x1 - 3, y: bottom - 14, width: 3, height: 14), cornerRadius: 1.5), with: .color(gold))
    }

    /// Marcas da camada dentro do clipe: fio, triângulo no topo e a duração como faixa na base.
    private func drawLayerMarkers(_ context: inout GraphicsContext, layer: Int64, top: CGFloat, left: CGFloat, right: CGFloat, width: CGFloat) {
        let s: CGFloat = 3.5
        for marker in model.layerMarkers where marker.layer == layer {
            let px = x(Double(marker.frame), width: width)
            if px < left - s || px > right + s { continue }
            let color = markerTint(marker.color)
            if marker.duration > 0 {
                let xe = min(x(Double(marker.frame + marker.duration), width: width), right)
                if xe > px { context.fill(Path(CGRect(x: px, y: top + m.bar - 3, width: xe - px, height: 3)), with: .color(color.opacity(0.55))) }
            }
            var line = Path()
            line.move(to: CGPoint(x: px, y: top))
            line.addLine(to: CGPoint(x: px, y: top + m.bar))
            context.stroke(line, with: .color(color), lineWidth: 1.5)
            var tri = Path()
            tri.move(to: CGPoint(x: px - s, y: top))
            tri.addLine(to: CGPoint(x: px + s, y: top))
            tri.addLine(to: CGPoint(x: px, y: top + s * 1.4))
            tri.closeSubpath()
            context.fill(tri, with: .color(color))
        }
    }

    // MARK: Omega · pintura
    func drawOmega(_ context: inout GraphicsContext, size: CGSize, now: TimeInterval, pulse: TimeInterval) {
        _ = pulse   // lido: o pulso do clipe levantado redesenha a cada tique
        omegaText.liftPoint = nil
        omegaText.moveMarkX = nil
        omegaRows(&context, size: size, now: now)
        // A régua é opaca: cobre os clipes que rolam para cima dela.
        context.fill(Path(CGRect(x: 0, y: 0, width: size.width, height: m.rowsTop)), with: .color(AureaColors.editorCanvas))
        omegaRuler(&context, size: size)
        // 17/12 (vídeo do Alight): marca verde na régua no início do clipe que está andando.
        if let mark = omegaText.moveMarkX, mark >= 0, mark <= size.width {
            context.fill(Path(CGRect(x: mark - m.omegaMoveMark / 2, y: 0, width: m.omegaMoveMark, height: m.rulerTicks)), with: .color(AureaColors.accent))
        }
        // Timeline do AE: a área de trabalho na régua (o rascunho do arrasto vale antes).
        drawWorkArea(&context, size: size)
        // UI v2: sem a faixa do cache da prévia sob a régua (não existe na imagem do dono).
        if !m.am { for range in model.previewBufferRanges {
            guard let span = TimelinePreviewBuffer.span(range, view: viewFrame, pxPerFrame: ppf, width: size.width) else { continue }
            let rect = CGRect(x: span.lowerBound, y: m.rowsTop - TimelinePreviewBuffer.height,
                              width: span.upperBound - span.lowerBound, height: TimelinePreviewBuffer.height)
            context.fill(Path(rect), with: .color(AureaTimeline.previewBuffer))
        } }
        // 0.3.3 recursos: o marcador antigo da 0.3.2 na régua — triângulo na cor da
        // marca, fio até os tiques e o NOME à direita. A bandeirola, o contorno da
        // aba e o cursor na cor da marca saíram (par do Android).
        drawLegacyMarkers(&context, size: size)
        omegaTimeTab(&context, size: size, marked: false)
        // Cursor de 1,5, interrompido na aba; a 50 % movendo.
        let tint: Color = AureaColors.playhead
        if m.am { omegaScrollBars(&context, size: size) }
        // O elástico mexe os clipes, não o cabeçote.
        let px = TimeAxis.xOf(frame: clock.view, view: restFrame, pxPerFrame: ppf, centerX: size.width / 2)
        var line = context
        if moveOrig != nil { line.opacity = 0.5 }
        line.fill(Path(CGRect(x: px - m.playhead / 2, y: 0, width: m.playhead, height: m.omegaTabTop + 1)), with: .color(tint))
        let resume = m.omegaTabTop + m.omegaTabHeight - 1
        line.fill(Path(CGRect(x: px - m.playhead / 2, y: resume, width: m.playhead, height: max(0, size.height - resume))), with: .color(tint))
        // 17/12 (vídeo do Alight): o losango na mão, 15 × 22, sobe por cima da régua.
        if let lift = omegaText.liftPoint {
            let cy = max(m.omegaKeyLiftMinCy, lift.y - m.omegaKeyLiftRise)
            let path = omegaDiamondPath(m.omegaKeyLift).applying(CGAffineTransform(translationX: lift.x, y: cy))
            context.fill(path, with: .color(AureaTimeline.keyFill))
            context.stroke(path, with: .color(AureaTimeline.keyStroke), style: StrokeStyle(lineWidth: m.omegaKeyStroke, lineJoin: .round))
        }
    }

    /// UI v2: os topos animados das fileiras enquanto uma camada troca de lugar (`RowGlide`); nil = parados.
    private func glideTops(_ rows: [TimelineRow], tops: [CGFloat], preview: Reorder.Preview?) -> [CGFloat]? {
        guard m.am, !compact, preview != nil || !motion.glide.isEmpty else {
            if !motion.glide.isEmpty { motion.glide.removeAll() }
            motion.gliding = false
            return nil
        }
        let keys = timelineGroupKeys(rows, byLine: false)
        let now = ProcessInfo.processInfo.systemUptime
        let dt = motion.glide.isEmpty ? 0 : now - motion.glideAt
        motion.glideAt = now
        var out = [CGFloat](repeating: 0, count: rows.count)
        var moving = false, ordinal = 0
        for i in rows.indices {
            ordinal = i > 0 && keys[i] == keys[i - 1] ? ordinal + 1 : 0
            let key = "\(rows[i].group).\(keys[i]).\(ordinal)"
            let target = tops[i] + (preview?.offsets[i] ?? 0)
            let held = preview.map { $0.sourceStart >= 0 && i >= $0.sourceStart && i < $0.sourceEnd } ?? false
            let y = held ? target : motion.glide[key].map { RowGlide.step($0, target, dt: dt) } ?? target
            motion.glide[key] = y
            out[i] = y
            if y != target { moving = true }
        }
        motion.gliding = moving
        if moving { ticker.wake() } else if preview == nil { motion.glide.removeAll() }
        return out
    }

    /// UI v2: as barras finas de rolagem; aparecem quando a lista ou o tempo andam e somem sozinhas.
    private func omegaScrollBars(_ context: inout GraphicsContext, size: CGSize) {
        let now = ProcessInfo.processInfo.systemUptime
        let scroll = shownScroll, view = viewFrame
        let held = gesture?.mode == .bar
        if !motion.barScroll.isNaN && (scroll != motion.barScroll || view != motion.barView || held) { motion.barMovedAt = now }
        motion.barScroll = scroll
        motion.barView = view
        let alpha = ScrollBars.alpha(now - motion.barMovedAt)
        motion.barFrame = nil
        guard alpha > 0, !compact else { return }
        ticker.wake()
        let ink = Color.white.opacity(0.45 * alpha)
        let bottom = size.height - max(0, obscuredBottom)
        // Vertical, à direita.
        let viewport = bottom - m.rowsTop
        let content = (rowLayout.tops.last ?? 0) + m.bottomPad
        let thick = held ? m.barThick : m.barThin
        let track = viewport - m.barInset * 2 - m.barThin * 2
        let v = ScrollBars.thumb(track: track, viewport: viewport, content: content, scroll: scroll - overY, over: overY, minLength: m.barMin)
        if v.length > 0 && (content > viewport || overY != 0) {
            let y = m.rowsTop + m.barInset + v.at
            context.fill(Path(roundedRect: CGRect(x: size.width - m.barInset - thick, y: y, width: thick, height: v.length), cornerRadius: thick / 2), with: .color(ink))
            motion.barFrame = y...(y + v.length)
            if !held { motion.barRatio = track > v.length ? max(0, content - viewport) / (track - v.length) : 0 }
        }
        // Horizontal, embaixo: o tempo à vista na composição inteira.
        let left = m.headerColumn + m.barInset
        let nav = model.navigationEnd
        let span = CGFloat(nav == Int64.max ? model.compositionDuration : nav) * ppf
        let h = ScrollBars.thumb(track: size.width - left - m.barInset * 2 - m.barThin, viewport: size.width, content: size.width + span,
                                 scroll: CGFloat(restFrame) * ppf, over: overX, minLength: m.barMin)
        if h.length > 0 && span > 0 {
            context.fill(Path(roundedRect: CGRect(x: left + h.at, y: bottom - m.barInset - m.barThin, width: h.length, height: m.barThin), cornerRadius: m.barThin / 2), with: .color(ink))
        }
    }

    private func omegaRows(_ context: inout GraphicsContext, size: CGSize, now: TimeInterval) {
        let layout = rowLayout
        let visibleRows = layout.rows
        guard !visibleRows.isEmpty else { return }
        let tops = layout.tops
        let rowsTop = m.rowsTop
        let scroll: CGFloat = shownScroll
        let preview: Reorder.Preview? = reorderSource >= 0 && !compact
            ? Reorder.preview(tops: tops, ids: timelineGroupKeys(visibleRows, byLine: false), source: reorderSource, target: reorderTarget, dragTop: reorderTop - rowsTop + scroll)
            : nil
        let lifted = preview.flatMap { $0.sourceStart >= 0 ? $0.sourceStart..<$0.sourceEnd : nil }
        let glide = glideTops(visibleRows, tops: tops, preview: preview)
        let order = glide != nil && lifted == nil ? Array(visibleRows.indices)
            : layout.paintOrder(from: glide == nil ? scroll : 0, to: glide == nil ? scroll + size.height - rowsTop : (tops.last ?? 0), lifted: lifted)
        let multi = omegaMulti
        let hideEyes = multi && !model.selection.isEmpty && !compact
        func topOf(_ i: Int) -> CGFloat { rowsTop - scroll + (glide?[i] ?? (tops[i] + (preview?.offsets[i] ?? 0))) }
        func heightOf(_ i: Int) -> CGFloat { tops[i + 1] - tops[i] }
        func liftAlpha(_ i: Int) -> Double { m.am && lifted?.contains(i) == true ? RowGlide.liftedAlpha : 1 }
        // 1) Fundo da linha da câmera principal (vermelho 10 %).
        if !compact, let camera = layout.mainCamera {
            let top = topOf(camera), h = heightOf(camera)
            if top + h >= rowsTop && top <= size.height {
                context.fill(Path(CGRect(x: 0, y: top, width: size.width, height: h)), with: .color(AureaTimeline.mainCameraRow))
            }
        }
        // 2) Os clipes; a linha arrastada (reordenar) por último, sobre o fundo dela.
        for i in order {
            let row = visibleRows[i]
            let top = topOf(i), h = heightOf(i)
            if top + h < rowsTop || top > size.height { continue }
            if !m.am && lifted?.contains(i) == true { context.fill(Path(CGRect(x: 0, y: top, width: size.width, height: h)), with: .color(AureaTimeline.omegaDragRow)) }
            faded(&context, alpha: rowAlpha(row, now: now) * liftAlpha(i)) { rc in
                if row.track != nil { omegaLane(&rc, row: row, rowTop: top, width: size.width) }
                else { for segment in row.segments { omegaClip(&rc, row: segment, rowTop: top, width: size.width) } }
            }
        }
        // 3) Cabeçalhos e alças ≡ por cima: as barras passam por baixo deles.
        for i in order {
            let row = visibleRows[i]
            let top = topOf(i), h = heightOf(i)
            if top + h < rowsTop || top > size.height { continue }
            faded(&context, alpha: rowAlpha(row, now: now) * liftAlpha(i)) { pc in
                if let track = row.track {
                    // Trilha de GRUPO: ▸/▾ (tocar abre/fecha os eixos); eixo de grupo aberto sem glifo.
                    let cy = top + timelineLaneHeight / 2
                    if track.group {
                        let open = openGroups.contains(TimelineLaneGroupKey(layer: row.id, track: track))
                        glyph(&pc, open ? CupertinoGlyph.ChevronDown : CupertinoGlyph.ChevronRight, size: 10, tint: AureaColors.text, x: m.laneChevronCx, y: cy)
                    } else if let group = timelineTrackGroup(track), openGroups.contains(TimelineLaneGroupKey(layer: row.id, track: group)) {
                        // eixo de um grupo aberto
                    } else {
                        glyph(&pc, CupertinoGlyph.ChevronRight, size: 10, tint: AureaTimeline.gutterEye, x: m.laneChevronCx, y: cy)
                    }
                } else {
                    let activated = !compact && multi && !row.inner && model.selection.contains(row.id)
                    omegaHeader(&pc, row: row, rowTop: top, height: h, activated: activated, hideEye: hideEyes || row.inner)
                    if !compact { omegaGrip(&pc, rowTop: top, height: h, width: size.width) }
                    omegaEdgeFlag(&pc, row: row, rowTop: top, width: size.width)
                }
            }
        }
        // 4) Retângulo da seleção de losangos (do AUREA) e fio do ímã.
        if let box = boxRect {
            let xa = x(box.f0, width: size.width), xb = x(box.f1, width: size.width)
            let ya = m.rowsTop + box.y0 - scrollY, yb = m.rowsTop + box.y1 - scrollY
            let rect = CGRect(x: min(xa, xb), y: min(ya, yb), width: abs(xb - xa), height: abs(yb - ya))
            context.fill(Path(rect), with: .color(AureaColors.accent.opacity(0.14)))
            context.stroke(Path(rect), with: .color(AureaColors.accent), lineWidth: m.guide)
        }
        if guide != Snap.none {
            let gx = x(Double(guide), width: size.width)
            if gx >= m.headerColumn && gx <= size.width {
                context.fill(Path(CGRect(x: gx - m.guide / 2, y: m.rowsTop, width: m.guide, height: size.height - m.rowsTop)), with: .color(AureaColors.accent))
            }
        }
    }

    /// 2.0.0: o clipe desta linha que está fora da vista (o mais perto) e o lado dele (`EdgeFlag`).
    private func edgeFlag(_ row: TimelineRow, width: CGFloat) -> (row: TimelineRow, side: Int)? {
        guard row.track == nil else { return nil }
        let segments = row.segments
        guard let found = EdgeFlag.nearest(segments.map { (x(Double($0.start), width: width), x(Double($0.end), width: width)) },
                                           left: m.headerColumn, right: width - m.edgeFlagRight) else { return nil }
        return (segments[found.index], found.side)
    }

    /// A folhinha na borda: a cor da camada, uma seta para o lado do clipe e o nome.
    private func omegaEdgeFlag(_ context: inout GraphicsContext, row: TimelineRow, rowTop: CGFloat, width: CGFloat) {
        guard let flag = edgeFlag(row, width: width) else { return }
        let right = width - m.edgeFlagRight, left = m.headerColumn
        let text = context.resolve(Text(flag.row.name).font(.aurea(size: 11, weight: .bold)).foregroundColor(omegaColor(AmClipColors.ink)))
        let room = EdgeFlag.maxWidth(left: left, right: right) - m.edgeFlagArrow - m.edgeFlagInset
        let shown = min(text.measure(in: CGSize(width: CGFloat.greatestFiniteMagnitude, height: m.edgeFlagHeight)).width, max(0, room))
        let w = m.edgeFlagArrow + shown + (shown > 0 ? m.edgeFlagInset : 0)
        let cy = rowTop + m.barTop + m.bar / 2
        let box = CGRect(x: flag.side > 0 ? right - w : left + m.edgeFlagGap, y: cy - m.edgeFlagHeight / 2, width: w, height: m.edgeFlagHeight)
        context.fill(AureaSkin.leaf(box), with: .color(omegaColor(AureaSkin.layerArgb(kind: flag.row.type.kind))))
        let tip: CGFloat = flag.side > 0 ? box.maxX - m.edgeFlagArrow / 2 + 2 : box.minX + m.edgeFlagArrow / 2 - 2
        let back: CGFloat = tip - CGFloat(flag.side) * 4
        var arrow = Path()
        arrow.move(to: CGPoint(x: back, y: cy - 4)); arrow.addLine(to: CGPoint(x: tip, y: cy)); arrow.addLine(to: CGPoint(x: back, y: cy + 4))
        context.stroke(arrow, with: .color(omegaColor(AmClipColors.ink)), style: StrokeStyle(lineWidth: 1.8, lineCap: .round, lineJoin: .round))
        guard shown > 0 else { return }
        let textX: CGFloat = flag.side > 0 ? box.minX + m.edgeFlagInset : box.minX + m.edgeFlagArrow
        var title = context
        title.clip(to: Path(CGRect(x: textX, y: box.minY, width: shown, height: box.height)))
        title.draw(text, at: CGPoint(x: textX, y: cy), anchor: .leading)
    }

    /// Toque na folhinha: o cabeçote vai até o clipe; a escolha das camadas não muda.
    private func edgeFlagTap(_ touched: TimelineHit, _ point: CGPoint, width: CGFloat) -> Bool {
        guard touched.kind == .none, rows.indices.contains(touched.index), let flag = edgeFlag(rows[touched.index], width: width) else { return false }
        let right = width - m.edgeFlagRight, reach = EdgeFlag.maxWidth(left: m.headerColumn, right: right)
        guard flag.side > 0 ? point.x >= right - reach : point.x <= m.headerColumn + reach else { return false }
        pause()
        model.seek(toFrame: Int64(EdgeFlag.frame(start: flag.row.start, end: flag.row.end, side: flag.side)))
        UISelectionFeedbackGenerator().selectionChanged()
        return true
    }

    /// Trilha de propriedade aberta (só do AUREA, D-1): nome e losangos editáveis.
    private func omegaLane(_ context: inout GraphicsContext, row: TimelineRow, rowTop: CGFloat, width: CGFloat) {
        let cy = rowTop + timelineLaneHeight / 2
        var line = Path()
        line.move(to: CGPoint(x: m.laneLabelX, y: rowTop + timelineLaneHeight))
        line.addLine(to: CGPoint(x: width, y: rowTop + timelineLaneHeight))
        context.stroke(line, with: .color(AureaTimeline.omegaHeaderBorder), lineWidth: 1)
        let label = context.resolve(Text(row.name).font(.aurea(size: 11)).foregroundColor(row.track?.group == true ? AureaColors.text : AureaColors.muted))
        var title = context
        title.clip(to: Path(CGRect(x: m.laneLabelX, y: rowTop, width: max(0, width - m.laneLabelX - 4), height: timelineLaneHeight)))
        title.draw(label, at: CGPoint(x: m.laneLabelX, y: cy), anchor: .leading)
        // A linha entre as chaves: tocar nela abre a curva daquele trecho.
        if row.instants.count >= 2, let first = row.instants.first, let last = row.instants.last {
            var join = Path()
            join.move(to: CGPoint(x: x(Double(first), width: width), y: cy))
            join.addLine(to: CGPoint(x: x(Double(last), width: width), y: cy))
            context.stroke(join, with: .color(AureaColors.accent.opacity(0.5)), lineWidth: 1.5)
        }
        omegaKeys(&context, row: row, cy: cy, width: width, editing: true, editH: m.omegaKeyAlt * 1.2, altH: m.omegaKeyAlt)
    }

    /// Cartão do clipe (P0-4): degradê por tipo e id, zebra, tira, onda, etiqueta e rótulo.
    private func omegaClip(_ context: inout GraphicsContext, row: TimelineRow, rowTop: CGFloat, width: CGFloat) {
        // Legenda (só do AUREA): os blocos dela, como antes.
        if !row.inner && model.captionTracks.contains(where: { $0.layer == row.id }) {
            drawRow(&context, row: row, top: rowTop, width: width, arrows: false)
            return
        }
        let top = rowTop + m.barTop
        let selected = isRowSelected(row)
        // Prévia da alça de velocidade: a largura nova enquanto o dedo arrasta.
        let preview = stretch?.id == row.id ? stretch : nil
        let startF: Int32 = preview?.start ?? row.start
        let endF: Int32 = preview?.end ?? row.end
        let x0 = x(Double(startF), width: width), x1 = x(Double(endF), width: width)
        let pad: CGFloat = m.am ? 24 : m.barRadius * 2
        if x1 >= -pad && x0 <= width + pad {
            let left = max(x0, -pad), right = min(x1, width + pad)
            let rect = CGRect(x: left, y: top, width: right - left, height: m.bar)
            let radius = ClipGeometry.cornerRadius(width: rect.width, height: rect.height, requested: m.barRadius)
            // Visual "Folha": dois cantos opostos bem redondos.
            let shape: Path = m.am ? AureaSkin.leaf(rect) : Path(roundedRect: rect, cornerRadius: radius)
            let moving = !row.inner && movingIds.contains(row.id)
            // 17/12 (vídeo do Alight no iPhone): o clipe que anda fica translúcido no lugar,
            // sem sombra nem pulso, e a régua marca o começo dele em verde.
            if moving {
                omegaText.moveMarkX = min(omegaText.moveMarkX ?? x0, x0)
            } else if !m.am {
                context.fill(Path(roundedRect: rect.offsetBy(dx: 0, dy: m.omegaShadow), cornerRadius: radius), with: .color(AureaTimeline.clipShadow))
            }
            var bar = context
            if moving { bar.opacity = TimelineLook.moveGhost }
            bar.clip(to: shape)
            // 1. 0.3.4 (bugs-034, cores): cor SÓLIDA do tipo, um pouco dessaturada (ClipColors.solid).
            // Visual "Folha": o tom do tipo na cor do tema (AmClipColors), sem zebra, realce nem faixa do cursor.
            let body: UInt32 = m.am ? AureaSkin.layerArgb(kind: row.type.kind) : ClipColors.solid(row.type.argb)
            bar.fill(Path(rect), with: .color(omegaColor(body)))
            // 2. Zebra de quadros.
            if !m.am { omegaZebra(&bar, startFrame: startF, top: top, left: left, right: right, width: width) }
            // 3. Tira de miniaturas, sem véu nem divisórias.
            if let tiles = thumbnails[timelineMediaKey(row)] {
                for tile in tiles {
                    let px = x(Double(row.start) - Double(row.offset) + tile.localFrame, width: width)
                    bar.draw(Image(uiImage: tile.image), in: CGRect(x: px, y: top, width: tile.width, height: m.bar))
                }
            }
            let media: Bool = m.am && thumbnails[timelineMediaKey(row)] != nil
            if media { bar.fill(Path(rect), with: .color(omegaColor(body).opacity(0.26))) }
            // 4. Onda.
            omegaWave(&bar, row: row, top: top, x0: x0, x1: x1, width: width)
            // 17/12 (vídeo do Alight): faixa clara de 12 onde o cursor cruza o clipe.
            let now = Int32(clamping: clock.frame)
            if !m.am && now >= startF && now < endF {
                let px = x(Double(now), width: width)
                bar.fill(Path(CGRect(x: px - m.omegaNowBand / 2, y: top, width: m.omegaNowBand, height: m.bar)), with: .color(TimelineLook.nowBand))
            }
            // 0.3.4 (bugs-034, cores): realce sutil no topo do cartão (brilho que some até 45 % da
            // altura e um fio de 1), por cima das miniaturas e da onda.
            let sheenDepth = m.bar * AureaTimeline.clipSheenDepth
            if !m.am { bar.fill(Path(CGRect(x: left, y: top, width: right - left, height: sheenDepth)),
                     with: .linearGradient(Gradient(colors: [AureaTimeline.clipSheen, AureaTimeline.clipSheen.opacity(0)]),
                                           startPoint: CGPoint(x: left, y: top), endPoint: CGPoint(x: left, y: top + sheenDepth)))
            bar.fill(Path(CGRect(x: left, y: top, width: right - left, height: m.omegaSheenLine)), with: .color(AureaTimeline.clipSheenLine)) }
            // 5. Triângulo da etiqueta no canto de cima à esquerda (catetos de meia barra).
            if row.label > 0 && Int(row.label) <= AureaColors.labelPalette.count {
                var tri = Path()
                tri.move(to: CGPoint(x: x0, y: top))
                tri.addLine(to: CGPoint(x: x0 + m.bar / 2, y: top))
                tri.addLine(to: CGPoint(x: x0, y: top + m.bar / 2))
                tri.closeSubpath()
                bar.fill(tri, with: .color(AureaColors.labelPalette[Int(row.label) - 1]))
            }
            // 6. Rótulo de 11 pt em negrito, 6 para dentro, cortado no fim do clipe (17/12).
            omegaLabel(&bar, row: row, top: top, x0: x0, x1: x1)
            // 7. Timeline do AE: as marcas da CAMADA (andam com o clipe).
            if !row.inner { drawLayerMarkers(&bar, layer: row.id, top: top, left: left, right: right, width: width) }
            if m.am && (media || selected) {
                var edge = context
                edge.clip(to: shape)
                if media { edge.stroke(shape, with: .color(omegaColor(body)), lineWidth: 3.2) }
                if selected { edge.stroke(shape, with: .color(AureaTimeline.clipSelected), lineWidth: 4) }
            }
            // Escolhida na visão geral: o contorno branco de 2 do AUREA.
            if selected && !compact && !m.am {
                var outline = context
                outline.clip(to: Path(rect))
                let stroke = ClipGeometry.strokeWidth(width: rect.width, height: rect.height, requested: m.selStroke)
                if rect.width <= stroke {
                    outline.fill(Path(rect), with: .color(AureaTimeline.clipSelected))
                } else {
                    let inner = rect.insetBy(dx: stroke / 2, dy: stroke / 2)
                    let innerRadius = ClipGeometry.cornerRadius(width: inner.width, height: inner.height, requested: m.barRadius - stroke / 2)
                    outline.stroke(Path(roundedRect: inner, cornerRadius: innerRadius), with: .color(AureaTimeline.clipSelected), lineWidth: stroke)
                }
            }
            // Alças do foco (P1-7; com o painel Velocidade, as de velocidade, P1-8).
            // UI v2 (teste): também na visão geral, onde o toque já apara (`handlesOn`).
            if (compact || UiV2.shared.ligada) && selected && model.selection.count == 1 && !row.locked && !row.inner {
                omegaHandles(&context, x0: x0, x1: x1, top: top, width: width)
            }
            // 0.5.3: a camada de dentro escolhida (grupo aberto) tem alças na visão geral.
            if !compact && selected && row.inner && row.inlineEditable && !row.locked {
                omegaHandles(&context, x0: x0, x1: x1, top: top, width: width)
            }
        }
        // Losangos (P0-6): em edição na camada escolhida; os outros, pequenos e a 160/255.
        // 1.2.4 (item 6): também na camada de dentro escolhida de um grupo aberto (só ela tem os keyframes lidos).
        if (!row.inner || selected) && KeyframeVisibility.visible(showAll: model.showAllKeyframes, isPropertyLane: false, selected: selected) {
            let editing = KeyframeVisibility.editable(selected: selected, keySelectMode: model.timelineKeySelectMode) && model.selection.count < 2
            omegaKeys(&context, row: row, cy: top + m.bar / 2, width: width, editing: editing, editH: m.omegaKeyEdit, altH: m.omegaKeyAlt)
        }
    }

    /// Zebra de quadros: faixas brancas de meio quadro, uma sim e uma não (dobra até ter 4 pt).
    private func omegaZebra(_ context: inout GraphicsContext, startFrame: Int32, top: CGFloat, left: CGFloat, right: CGFloat, width: CGFloat) {
        guard ppf > 0 else { return }
        var band = 0.5
        while CGFloat(band) * ppf < m.omegaZebraMin && band < 1e7 { band *= 2 }
        let bandPx = CGFloat(band) * ppf
        let from = max(0, Int((frame(left, width: width) - Double(startFrame)) / band))
        let to = Int(((frame(right, width: width) - Double(startFrame)) / band).rounded(.up))
        var k = from + (from & 1)
        var stripes = Path()
        var count = 0
        while k <= to && count < 4096 {
            let xa = x(Double(startFrame) + Double(k) * band, width: width)
            stripes.addRect(CGRect(x: xa, y: top, width: bandPx, height: m.bar))
            k += 2
            count += 1
        }
        context.fill(stripes, with: .color(AureaTimeline.clipZebra))
    }

    /// Onda (P0-4): barras de 1 pt centradas; no áudio a barra toda, no vídeo a faixa de baixo.
    private func omegaWave(_ context: inout GraphicsContext, row: TimelineRow, top: CGFloat, x0: CGFloat, x1: CGFloat, width: CGFloat) {
        guard row.type == .audio || row.type == .video, let wave = waves[timelineMediaKey(row)] else { return }
        let left = max(x0, 0), right = min(x1, width)
        guard right > left else { return }
        if m.am { leafWave(&context, row: row, wave: wave, top: top, left: left, right: right, width: width); return }
        let audio = row.type == .audio
        let areaTop: CGFloat = audio ? top : top + m.bar * 0.6
        let bottom: CGFloat = top + m.bar
        let mid = (areaTop + bottom) / 2, half = (bottom - areaTop) / 2
        let first = WaveGrid.bucketAt(frame(left, width: width), wave.fpb), last = WaveGrid.bucketAt(frame(right, width: width), wave.fpb)
        var path = Path()
        if last >= first {
            for bucket in first...last {
                let amplitude = CGFloat(wave.at(bucket)) / 256 * half
                let px = x((Double(bucket) + 0.5) * wave.fpb, width: width)
                guard amplitude >= 0.5 && px >= left && px <= right else { continue }
                path.move(to: CGPoint(x: px, y: mid - amplitude))
                path.addLine(to: CGPoint(x: px, y: mid + amplitude))
            }
        }
        context.stroke(path, with: .color(AureaTimeline.clipWave), lineWidth: m.omegaWave)
    }

    /// A onda do visual "Folha": barras redondas de 2 a cada 3,6; cada uma leva o pico dos blocos que cobre.
    private func leafWave(_ context: inout GraphicsContext, row: TimelineRow, wave: TimelineWaveStrip.Entry, top: CGFloat, left: CGFloat, right: CGFloat, width: CGFloat) {
        guard ppf > 0, wave.fpb > 0 else { return }
        let audio = row.type == .audio
        let areaTop: CGFloat = audio ? top : top + m.bar * 0.6
        let bottom: CGFloat = top + m.bar
        let mid: CGFloat = (areaTop + bottom) / 2, half: CGFloat = (bottom - areaTop) / 2
        // Passo em quadros: um múltiplo dos blocos lidos, para as barras não tremerem na rolagem.
        let group: Int64 = Int64(max(1, min(4096, (3.6 / ppf / CGFloat(wave.fpb)).rounded(.up))))
        let span: Double = Double(group) * wave.fpb
        let first = Int64((frame(left, width: width) / span).rounded(.down)), last = Int64((frame(right, width: width) / span).rounded(.up))
        guard last >= first, last - first < 4096 else { return }
        var path = Path()
        for index in first...last {
            let px = x((Double(index) + 0.5) * span, width: width)
            guard px >= left && px <= right else { continue }
            var peak: CGFloat = 0
            for k in 0..<min(group, 64) { peak = max(peak, CGFloat(wave.at(index * group + k)) / 256) }
            let amplitude: CGFloat = max(0.4, peak * (half - 2))
            path.move(to: CGPoint(x: px, y: mid - amplitude))
            path.addLine(to: CGPoint(x: px, y: mid + amplitude))
        }
        let ink: Color = audio ? omegaColor(AmClipColors.wave(AureaSkin.layerArgb(kind: row.type.kind))) : Color.white.opacity(0.85)
        context.stroke(path, with: .color(ink), style: StrokeStyle(lineWidth: 2, lineCap: .round))
    }

    /// Rótulo do clipe (D-3): na borda do clipe, não acompanha a rolagem; preto (branco no áudio).
    private func omegaLabel(_ context: inout GraphicsContext, row: TimelineRow, top: CGFloat, x0: CGFloat, x1: CGFloat) {
        guard !row.name.isEmpty else { return }
        let avail = (x1 - x0) - 2 * m.omegaLabelInset
        guard avail >= 8 else { return }
        // 17/12 (vídeo do Alight no iPhone): o nome inteiro em negrito, 6 para dentro, cortado
        // pela borda do próprio clipe (o contexto já está recortado no cartão). Sem o filtro de
        // sombra: ele desenhava cada rótulo fora da tela a cada quadro e pesava na rolagem.
        let ink: Color = m.am ? omegaColor(AmClipColors.ink) : AureaTimeline.clipLabel
        let text = context.resolve(Text(row.name).font(.aurea(size: m.am ? 12 : 11, weight: .bold)).foregroundColor(ink))
        context.draw(text, at: CGPoint(x: x0 + m.omegaLabelInset, y: top + m.bar / 2), anchor: .leading)
    }

    /// Losango dos outros parâmetros (e de toda camada fora de edição): branco a 160/255, traço de 0,5.
    private func omegaAltKey(_ context: inout GraphicsContext, x px: CGFloat, cy: CGFloat, h: CGFloat) {
        let path = omegaDiamondPath(h).offsetBy(dx: px, dy: cy)
        context.fill(path, with: .color(m.am ? AureaTimeline.keyFill : AureaTimeline.keyAlt))
        context.stroke(path, with: .color(AureaTimeline.keyAltStroke), lineWidth: m.omegaKeyAltStroke)
    }

    /// Losango em edição: branco com traço preto. Realçado: 85 % com o contorno em
    /// destaque por trás; empilhado: dois a ±20 % (o de baixo cinza no parcial);
    /// no arrasto, só o contorno.
    private func omegaEditKey(_ context: inout GraphicsContext, x px: CGFloat, cy: CGFloat, h: CGFloat,
                              highlighted: Bool, dragging: Bool, stacked: Bool, partial: Bool) {
        if dragging {
            context.stroke(omegaDiamondPath(h).offsetBy(dx: px, dy: cy), with: .color(AureaTimeline.keyFill), lineWidth: m.omegaKeyAltStroke)
            return
        }
        if highlighted {
            context.stroke(omegaDiamondPath(h).offsetBy(dx: px, dy: cy), with: .color(AureaColors.accent),
                           style: StrokeStyle(lineWidth: m.omegaKeyRing, lineJoin: .round))
        }
        let s: CGFloat = highlighted ? 0.85 : 1
        if stacked {
            let small = omegaDiamondPath(h * 0.75 * s), dy = h * 0.2
            let lower = small.offsetBy(dx: px, dy: cy + dy), upper = small.offsetBy(dx: px, dy: cy - dy)
            context.fill(lower, with: .color(partial ? AureaTimeline.keyPartial : AureaTimeline.keyFill))
            context.stroke(lower, with: .color(AureaTimeline.keyStroke), lineWidth: m.omegaKeyStroke)
            context.fill(upper, with: .color(AureaTimeline.keyFill))
            context.stroke(upper, with: .color(AureaTimeline.keyStroke), lineWidth: m.omegaKeyStroke)
        } else {
            let path = omegaDiamondPath(h * s).offsetBy(dx: px, dy: cy)
            context.fill(path, with: .color(AureaTimeline.keyFill))
            context.stroke(path, with: .color(AureaTimeline.keyStroke), lineWidth: m.omegaKeyStroke)
        }
    }

    /// Instantes densos (a menos de 4 pt) viram uma pílula no estilo da linha (do AUREA).
    private func omegaKeyPill(_ context: inout GraphicsContext, xa: CGFloat, xb: CGFloat, cy: CGFloat, h: CGFloat, editing: Bool) {
        let ph = h * 2 / 3
        let pillWidth = max(xb - xa, ph)
        let rect = CGRect(x: (xa + xb) / 2 - pillWidth / 2, y: cy - ph / 2, width: pillWidth, height: ph)
        let path = Path(roundedRect: rect, cornerRadius: ph / 2)
        context.fill(path, with: .color(editing || m.am ? AureaTimeline.keyFill : AureaTimeline.keyAlt))
        context.stroke(path, with: .color(editing ? AureaTimeline.keyStroke : AureaTimeline.keyAltStroke),
                       lineWidth: editing ? m.omegaKeyStroke : m.omegaKeyAltStroke)
    }

    /// Os losangos de uma linha (P0-6), centrados em `cy`.
    /// Relatório #31: um meio-losango na borda diz que há keyframe além do corte (par do Android).
    private func hiddenKeyEdges(_ context: inout GraphicsContext, row: TimelineRow, cy: CGFloat, width: CGFloat) {
        for (edge, before) in [(row.start, true), (row.end, false)] where before ? row.hiddenBefore : row.hiddenAfter {
            let ex = x(Double(edge), width: width) + (before ? 5 : -5)
            var tri = Path()
            tri.move(to: CGPoint(x: ex + (before ? -4 : 4), y: cy))
            tri.addLine(to: CGPoint(x: ex, y: cy - 4))
            tri.addLine(to: CGPoint(x: ex, y: cy + 4))
            tri.closeSubpath()
            context.fill(tri, with: .color(.white.opacity(0.75)))
        }
    }

    private func omegaKeys(_ context: inout GraphicsContext, row: TimelineRow, cy: CGFloat, width: CGFloat, editing: Bool, editH: CGFloat, altH: CGFloat) {
        hiddenKeyEdges(&context, row: row, cy: cy, width: width)
        // Os dos outros parâmetros (sem toque) primeiro, sempre pequenos.
        if !row.dimInstants.isEmpty {
            var dimGroups = [Int32](repeating: 0, count: 2 * Int((width + 2 * m.keyTouchHalf) / m.keyMergeGap) + 8)
            let count = Keyframes.visibleGroups(row.dimInstants, view: viewFrame, pxPerFrame: ppf, centerX: width / 2, width: width,
                                                margin: m.keyTouchHalf, mergeGap: m.keyMergeGap, out: &dimGroups)
            for group in 0..<count {
                let i = Int(dimGroups[group * 2]), j = Int(dimGroups[group * 2 + 1])
                let xa = x(Double(row.dimInstants[i]), width: width)
                if i == j { omegaAltKey(&context, x: xa, cy: cy, h: altH) }
                else { omegaKeyPill(&context, xa: xa, xb: x(Double(row.dimInstants[j]), width: width), cy: cy, h: altH, editing: false) }
            }
        }
        guard !row.instants.isEmpty else { return }
        // Visual "Folha": um fio escuro liga os keyframes dentro da camada.
        if m.am && row.track == nil, row.instants.count >= 2, let firstKey = row.instants.first, let lastKey = row.instants.last {
            let a: CGFloat = max(x(Double(firstKey), width: width), 0), b: CGFloat = min(x(Double(lastKey), width: width), width)
            if b > a { context.fill(Path(CGRect(x: a, y: cy - 0.75, width: b - a, height: 1.5)), with: .color(omegaColor(0x8C0C1016))) }
        }
        var groups = [Int32](repeating: 0, count: 2 * Int((width + 2 * m.keyTouchHalf) / m.keyMergeGap) + 8)
        let count = Keyframes.visibleGroups(row.instants, view: viewFrame, pxPerFrame: ppf, centerX: width / 2, width: width,
                                            margin: m.keyTouchHalf, mergeGap: m.keyMergeGap, out: &groups)
        let playhead = timelineFrame(Double(clock.frame))
        let selectedIndex = lowerBound(row.instants, selectedKey?.frame ?? Snap.none)
        let selectedTrackMatches = selectedIndex < row.instants.count && row.instants[selectedIndex] == selectedKey?.frame && row.keysAt[selectedIndex].contains { key in
            selectedKey?.track == TimelineTrack(property: Int(key.property), effect: key.effectIndex, param: key.paramIndex)
        }
        let chosen: Int32 = editing && selectedKey?.layer == row.id && selectedTrackMatches ? selectedKey?.frame ?? Snap.none : Snap.none
        let picked: [Bool]? = editing ? pickedInstants(row) : nil
        let dragMode: Bool = gesture?.mode == .key || gesture?.mode == .keys
        let dragTrackMatches = row.track == nil || gesture?.row?.track == nil || gesture?.row?.track == row.track
        let dragFrame: Int32 = dragMode && gesture?.row?.id == row.id && dragTrackMatches ? gesture?.keyFrame ?? Snap.none : Snap.none
        let focusCount: Int = editing && row.track == nil && row.id == model.primarySelection ? (focusTracks?.count ?? 0) : 0
        var dragX: CGFloat?
        for group in 0..<count {
            let i = Int(groups[group * 2]), j = Int(groups[group * 2 + 1])
            let xa = x(Double(row.instants[i]), width: width)
            if i == j {
                let f = row.instants[i]
                guard editing else { omegaAltKey(&context, x: xa, cy: cy, h: altH); continue }
                let dragging = f == dragFrame
                if dragging { dragX = xa }
                let highlighted = f == chosen || picked?[i] == true || f == playhead
                var distinct = 1
                if focusCount >= 2 {
                    var seen = Set<TimelineTrack>()
                    for key in row.keysAt[i] { seen.insert(TimelineTrack(property: Int(key.property), effect: key.effectIndex, param: key.paramIndex)) }
                    distinct = seen.count
                }
                let stacked = KeyEmphasis.stacked(focusCount: focusCount, distinctKeyed: distinct)
                omegaEditKey(&context, x: xa, cy: cy, h: editH, highlighted: highlighted, dragging: dragging, stacked: stacked, partial: stacked)
            } else {
                omegaKeyPill(&context, xa: xa, xb: x(Double(row.instants[j]), width: width), cy: cy, h: editing ? editH : altH, editing: editing)
                guard editing else { continue }
                // A pílula resume as chaves densas; as em foco ficam no tempo delas, por cima.
                for f in [chosen, dragFrame, playhead] where Keyframes.groupHas(row.instants, i, j, f) {
                    let fx = x(Double(f), width: width)
                    if f == dragFrame { dragX = fx }
                    omegaEditKey(&context, x: fx, cy: cy, h: editH, highlighted: f != dragFrame, dragging: f == dragFrame, stacked: false, partial: false)
                }
            }
        }
        if let dragX {
            // 17/12 (vídeo do Alight): o losango na mão sobe por cima da régua (fim do drawOmega);
            // o tempo vai para a barra de reprodução.
            omegaText.liftPoint = CGPoint(x: dragX, y: cy)
        }
    }

    /// Cabeçalho da linha (P0-3): pílula de x −8 a 62 (destaque na seleção
    /// múltipla), faixa da etiqueta, olho em x 17 (✓ nas escolhidas; some em todas
    /// enquanto há seleção múltipla), miniatura 20 × 23 em x 34..54, recorte e cadeado.
    private func omegaHeader(_ context: inout GraphicsContext, row: TimelineRow, rowTop: CGFloat, height: CGFloat, activated: Bool, hideEye: Bool) {
        let pillTop = rowTop + m.omegaPillTop
        let pillRect = CGRect(x: m.omegaPillLeft, y: pillTop, width: m.headerColumn - m.omegaPillLeft, height: m.pillHeight)
        let pill = Path(UIBezierPath(roundedRect: pillRect, byRoundingCorners: [.topRight, .bottomRight],
                                     cornerRadii: CGSize(width: m.pillHeight / 2, height: m.pillHeight / 2)).cgPath)
        if m.am {
            // Visual "Folha": sem pílula; o fundo cobre as barras e some num esfumado à direita.
            let solid: CGFloat = m.headerColumn - 12
            let bg: Color = AureaColors.editorCanvas
            context.fill(Path(CGRect(x: 0, y: rowTop, width: solid, height: height)), with: .color(bg))
            context.fill(Path(CGRect(x: solid, y: rowTop, width: 18, height: height)),
                         with: .linearGradient(Gradient(colors: [bg, bg.opacity(0)]), startPoint: CGPoint(x: solid, y: rowTop), endPoint: CGPoint(x: solid + 18, y: rowTop)))
            if activated {
                context.fill(Path(roundedRect: CGRect(x: 3, y: pillTop, width: solid - 3, height: m.pillHeight - 1), cornerRadius: 9), with: .color(AureaColors.accent))
            }
        } else {
            context.fill(pill, with: .color(activated ? AureaColors.accent : AureaTimeline.omegaHeader))
            context.stroke(pill, with: .color(AureaTimeline.omegaHeaderBorder), lineWidth: m.omegaPillBorder)
        }
        let cy = pillTop + m.pillHeight / 2
        if !activated && row.label > 0 && Int(row.label) <= AureaColors.labelPalette.count {
            context.fill(Path(CGRect(x: 0, y: rowTop + m.omegaTagTop, width: m.omegaTagWidth, height: max(0, height - m.omegaTagTop - m.omegaTagBottomGap))),
                         with: .color(AureaColors.labelPalette[Int(row.label) - 1]))
        }
        if activated {
            glyph(&context, CupertinoGlyph.CheckmarkCircleFill, size: m.omegaCheckGlyph, tint: AureaColors.onAccent.opacity(0.8), x: m.eyeCx, y: cy)
        } else if !hideEye {
            glyph(&context, row.visible ? CupertinoGlyph.Eye : CupertinoGlyph.EyeSlash, size: m.omegaEyeGlyph,
                  tint: AureaColors.text.opacity(row.visible ? 0.9 : 0.5), x: m.eyeCx, y: cy)
        }
        let ink: Color = activated ? AureaColors.onAccent : AureaColors.text
        let alpha: Double = row.visible ? 1 : 0.6
        let scale: CGFloat = row.clipToBelow ? m.omegaClipScale : 1
        let bw = m.omegaThumbWidth * scale, bh = m.omegaThumbHeight * scale
        let bcx = m.omegaThumbLeft + m.omegaThumbWidth / 2 - (row.clipToBelow ? m.omegaClipShift : 0)
        var thumb = context
        thumb.opacity = alpha
        let center = CGPoint(x: bcx, y: cy)
        // 0.5.3 (grupo aberto na timeline): a linha de dentro mostra o recuo — o fio
        // do grupo na borda e o "↳" no lugar do olho (o olho é do grupo).
        if row.inner {
            context.fill(Path(CGRect(x: 0, y: rowTop, width: m.omegaTagWidth, height: height)), with: .color(AureaColors.accent.opacity(0.55)))
            context.draw(Text("↳").font(.aurea(size: m.glyphText, weight: .bold)).foregroundColor(ink.opacity(0.8)), at: CGPoint(x: m.eyeCx, y: cy))
        }
        if m.am && !activated {
            leafTile(&thumb, row: row, center: center, scale: scale)
        } else { switch row.type {
        case .group where !row.inner:
            // 0.5.3: o grupo troca a pasta pelo chevron que abre o conteúdo dele na timeline.
            let open = model.isInlineGroupOpen(row.id)
            glyph(&thumb, open ? CupertinoGlyph.ChevronDown : CupertinoGlyph.ChevronRight, size: m.glyphIcon,
                  tint: open ? AureaColors.accent : ink, x: center.x, y: center.y)
        case .video, .image:
            if let image = pillThumbs[timelineMediaKey(row)], image.size.width > 0, image.size.height > 0 {
                let s = min(bw / image.size.width, bh / image.size.height)
                let w = image.size.width * s, h = image.size.height * s
                thumb.draw(Image(uiImage: image), in: CGRect(x: center.x - w / 2, y: center.y - h / 2, width: w, height: h))
            } else {
                glyph(&thumb, row.type.glyph, size: m.glyphIcon, tint: ink, x: center.x, y: center.y)
            }
        case .audio:
            glyph(&thumb, CupertinoGlyph.MusicNote, size: 10, tint: ink.opacity(0.8), x: center.x, y: center.y)
        case .text:
            thumb.draw(Text("T").font(.aurea(size: m.glyphText, weight: .bold)).foregroundColor(ink), at: center)
        case .shape:
            let r: CGFloat = m.shapeDot / 2 * scale
            thumb.fill(Path(ellipseIn: CGRect(x: center.x - r, y: center.y - r, width: r * 2, height: r * 2)), with: .color(ink))
        default:
            glyph(&thumb, row.type.glyph, size: m.glyphIcon, tint: ink, x: center.x, y: center.y)
        } }
        if row.clipToBelow {
            var indicator = context
            indicator.opacity = row.visible ? 1 : 0.5
            indicator.draw(Text("\u{21B3}").font(.aurea(size: 11, weight: .bold)).foregroundColor(ink),
                           at: CGPoint(x: m.omegaClipIndicatorCx, y: rowTop + m.omegaClipIndicatorCy))
        }
        // Símbolos de 3D e de desfoque de movimento (19/12/2026, pedido do dono): acesos no destaque.
        if m.am && !hideEye && !activated && row.hasSwitches {
            func switchInk(_ on: Bool) -> Color { on ? AureaColors.accent.opacity(alpha) : AureaTimeline.gutterEye.opacity(0.38 * alpha) }
            glyph(&context, CupertinoGlyph.Cube, size: m.switchGlyph, tint: switchInk(row.threeD || row.intrinsic3D), x: m.switch3dCx, y: cy)
            glyph(&context, CupertinoGlyph.MotionBlur, size: m.switchGlyph, tint: switchInk(row.motionBlur), x: m.switchBlurCx, y: cy)
        }
        if row.locked {
            glyph(&context, CupertinoGlyph.LockFill, size: 9, tint: AureaColors.muted, x: m.omegaLockCx, y: rowTop + m.omegaLockCy)
        }
    }

    /// O bloco do tipo na cor da camada, com o símbolo em branco (visual "Folha").
    private func leafTile(_ context: inout GraphicsContext, row: TimelineRow, center: CGPoint, scale: CGFloat) {
        let side: CGFloat = 20 * scale
        let box = CGRect(x: center.x - side / 2, y: center.y - side / 2, width: side, height: side)
        context.fill(Path(roundedRect: box, cornerRadius: 6 * scale), with: .color(omegaColor(AureaSkin.layerArgb(kind: row.type.kind))))
        let ink: Color = omegaColor(AmClipColors.ink)
        let size: CGFloat = 13 * scale
        switch row.type {
        case .group where !row.inner:
            // O grupo abre e fecha o conteúdo dele na timeline: a seta continua dizendo isso.
            glyph(&context, model.isInlineGroupOpen(row.id) ? CupertinoGlyph.ChevronDown : CupertinoGlyph.ChevronRight, size: size, tint: ink, x: center.x, y: center.y)
        case .audio:
            glyph(&context, CupertinoGlyph.MusicNote, size: size, tint: ink, x: center.x, y: center.y)
        case .text:
            context.draw(Text("T").font(.aurea(size: m.glyphText, weight: .bold)).foregroundColor(ink), at: center)
        case .shape:
            // A silhueta da forma (sem forma viva, um círculo).
            let engine = model.engine
            if !row.inner { omegaText.readShape(id: row.id, revision: UInt64(model.status.modelRevision), params: { engine.shapeParams($0).map(\.floatValue) }) }
            if let shape = omegaText.shapeKind(row.id) {
                let rect = CGRect(x: center.x - size / 2, y: center.y - size / 2, width: size, height: size)
                ShapeEditGlyph.draw(shape.type, sides: shape.sides, aspect: shape.aspect, color: ink, in: context, rect: rect)
            } else {
                let r: CGFloat = size * 0.4
                context.fill(Path(ellipseIn: CGRect(x: center.x - r, y: center.y - r, width: r * 2, height: r * 2)), with: .color(ink))
            }
        default:
            glyph(&context, row.type.glyph, size: size, tint: ink, x: center.x, y: center.y)
        }
    }

    /// Alça ≡ da linha: três barrinhas de 8 a 5 da borda direita (o toque longo reordena).
    private func omegaGrip(_ context: inout GraphicsContext, rowTop: CGFloat, height: CGFloat, width: CGFloat) {
        let cy = rowTop + height / 2
        if m.am {
            let plate = CGRect(x: width - 21, y: cy - 9.5, width: 19, height: 19)
            context.fill(Path(roundedRect: plate, cornerRadius: 6), with: .color(AureaColors.editorCanvas.opacity(0.78)))
            var lines = Path()
            for k in -1...1 {
                let y: CGFloat = cy + CGFloat(k) * 3.6
                lines.move(to: CGPoint(x: width - 16, y: y)); lines.addLine(to: CGPoint(x: width - 7, y: y))
            }
            context.stroke(lines, with: .color(AureaColors.text.opacity(0.8)), style: StrokeStyle(lineWidth: 1.3, lineCap: .round))
            return
        }
        let right = width - m.omegaGripRight, left = right - m.omegaGripWidth
        var shadows = Path(), bars = Path()
        for k in -1...1 {
            let y = cy + CGFloat(k) * 3 - 0.5
            shadows.addRect(CGRect(x: left, y: y + 1, width: m.omegaGripWidth, height: 1))
            bars.addRect(CGRect(x: left, y: y, width: m.omegaGripWidth, height: 1))
        }
        context.fill(shadows, with: .color(AureaTimeline.omegaGripShadow))
        context.fill(bars, with: .color(AureaTimeline.omegaGrip))
    }

    /// Alças do foco (P1-7): pílulas brancas por fora das bordas, alfa pelo estado do gesto.
    private func omegaHandles(_ context: inout GraphicsContext, x0: CGFloat, x1: CGFloat, top: CGFloat, width: CGFloat) {
        let alpha: Double
        switch handleState {
        case 1: alpha = 0.3
        case 2: alpha = 0.5
        case 3: alpha = 0
        default: alpha = 0.2
        }
        guard alpha > 0 else { return }
        var clipped = context
        clipped.clip(to: Path(CGRect(x: m.headerColumn, y: top - 2, width: max(0, width - m.headerColumn), height: m.bar + 4)))
        let speed = model.speedHandlesActive
        omegaHandle(&clipped, left: x0 - m.omegaHandle, top: top, start: true, alpha: alpha, speed: speed)
        omegaHandle(&clipped, left: x1, top: top, start: false, alpha: alpha, speed: speed)
    }

    /// Uma alça: a ponta de fora redonda e o chevron vazado (‹ ou ›; ≪ ≫ na velocidade).
    private func omegaHandle(_ context: inout GraphicsContext, left: CGFloat, top: CGFloat, start: Bool, alpha: Double, speed: Bool) {
        let rect = CGRect(x: left, y: top, width: m.omegaHandle, height: m.bar)
        let corners: UIRectCorner = start ? [.topLeft, .bottomLeft] : [.topRight, .bottomRight]
        let pill = Path(UIBezierPath(roundedRect: rect, byRoundingCorners: corners, cornerRadii: CGSize(width: m.bar / 2, height: m.bar / 2)).cgPath)
        let s = m.omegaHandleChevron
        let dir: CGFloat = start ? 1 : -1
        var chevron = Path()
        for offset in (speed ? [-s * 0.55, s * 0.55] : [CGFloat(0)]) {
            chevron.move(to: CGPoint(x: rect.midX + offset + dir * s / 2, y: rect.midY - s))
            chevron.addLine(to: CGPoint(x: rect.midX + offset - dir * s / 2, y: rect.midY))
            chevron.addLine(to: CGPoint(x: rect.midX + offset + dir * s / 2, y: rect.midY + s))
        }
        var outer = context
        outer.opacity = alpha
        outer.drawLayer { layer in
            layer.fill(pill, with: .color(AureaTimeline.trimGrip))
            layer.blendMode = .clear
            layer.stroke(chevron, with: .color(AureaTimeline.keyStroke),
                         style: StrokeStyle(lineWidth: m.omegaHandleStroke, lineCap: .round, lineJoin: .round))
        }
    }

    /// Régua (P0-5): tiques de 1 pendurados do alto — segundo 18, meio 12, quadro 5 —, sem rótulos.
    private func omegaRuler(_ context: inout GraphicsContext, size: CGSize) {
        let t0 = frame(0, width: size.width), t1 = frame(size.width, width: size.width)
        guard t1 >= 0 else { return }
        let fFirst = max(0, Int64(t0.rounded(.down))), fLast = Int64(t1.rounded(.up))
        let step = Int64(OmegaRuler.frameStep(pps: pps, fps: fps))
        let secStep = Int64(OmegaRuler.secondStep(pps: pps))
        let f = Double(fps)
        let sec0 = max(0, Int64((Double(fFirst) / f).rounded(.down))), sec1 = Int64((Double(fLast) / f).rounded(.up))
        var seconds = Path(), halves = Path(), frames = Path()
        func tick(_ path: inout Path, _ frameIndex: Int64, _ height: CGFloat) {
            let px = x(Double(frameIndex), width: size.width)
            guard px >= -1 && px <= size.width + 1 else { return }
            path.move(to: CGPoint(x: px, y: 0))
            path.addLine(to: CGPoint(x: px, y: height))
        }
        var s = (sec0 / secStep) * secStep
        while s <= sec1 {
            tick(&seconds, OmegaRuler.frameOf(Double(s), fps: fps), OmegaRuler.height(OmegaRuler.secondTick))
            s += secStep
        }
        if secStep == 1 && pps / 2 >= OmegaRuler.minTickDp && sec1 >= sec0 {
            for k in sec0...sec1 { tick(&halves, OmegaRuler.frameOf(Double(k) + 0.5, fps: fps), OmegaRuler.height(OmegaRuler.halfTick)) }
        }
        if secStep == 1 && Double(step) < f / 2 && sec1 >= sec0 {
            // 0.3.6: contados do começo de cada segundo e longe dos tiques maiores
            // (o passo solto caía colado no do segundo/meio segundo).
            for sec in sec0...sec1 {
                for frameIndex in OmegaRuler.frameTicks(second: sec, fps: fps, pps: pps) where frameIndex >= fFirst && frameIndex <= fLast {
                    tick(&frames, frameIndex, OmegaRuler.height(OmegaRuler.frameTick))
                }
            }
        }
        context.stroke(frames, with: .color(AureaTimeline.omegaTick), lineWidth: m.omegaTick)
        context.stroke(halves, with: .color(AureaTimeline.omegaTick), lineWidth: m.omegaTick)
        context.stroke(seconds, with: .color(AureaTimeline.omegaTick), lineWidth: m.omegaTick)
        // Mover (P1-5): os tiques do início e do fim originais em branco, os novos em destaque.
        if let moveOrig, let moveNew {
            for (frameIndex, tint) in [(moveOrig.start, AureaColors.playhead), (moveOrig.end, AureaColors.playhead),
                                       (moveNew.start, AureaColors.accent), (moveNew.end, AureaColors.accent)] {
                let px = x(Double(frameIndex), width: size.width)
                let height = OmegaRuler.height(OmegaRuler.tickClass(Int64(frameIndex), fps: fps))
                context.fill(Path(CGRect(x: px - m.omegaTick / 2, y: 0, width: m.omegaTick, height: height)), with: .color(tint))
            }
        }
    }

    /// Marcadores (P1-3): fio de 1 pela régua (≈ 59 %) e a bandeirola cheia. Devolve o do quadro atual.
    private func omegaMarkers(_ context: inout GraphicsContext, size: CGSize) -> Int? {
        var atPlayhead: Int?
        let playhead = Int32(clamping: clock.frame)
        for (index, marker) in markers.enumerated() {
            if marker.frame == playhead { atPlayhead = index }
            let px = x(Double(marker.frame), width: size.width)
            guard px >= -m.omegaMarkerFlagLarge && px <= size.width + m.omegaTick else { continue }
            let tint = AureaTimeline.bookmarks[MarkerColors.appearance(marker.packedColor) % AureaTimeline.bookmarks.count]
            context.fill(Path(CGRect(x: px - m.omegaTick / 2, y: 0, width: m.omegaTick, height: m.rowsTop)), with: .color(tint.opacity(150.0 / 255.0)))
            let d = marker.frame == playhead ? m.omegaMarkerFlagLarge : m.omegaMarkerFlagSmall
            var flag = Path()
            flag.move(to: CGPoint(x: px, y: 0))
            flag.addLine(to: CGPoint(x: px, y: m.omegaMarkerFlag))
            flag.addLine(to: CGPoint(x: px - d, y: m.omegaMarkerFlag))
            flag.addLine(to: CGPoint(x: px, y: m.omegaMarkerFlagTip))
            flag.closeSubpath()
            context.fill(flag, with: .color(tint))
        }
        return atPlayhead
    }

    /// Aba do tempo atual (P0-5): 70 × 18 centrada no cursor, cantos de 2 e o de
    /// cima à esquerda chanfrado; `MM:SS:FF` branco tabular. Num marcador, o
    /// contorno de 1 na cor do primeiro papel.
    private func omegaTimeTab(_ context: inout GraphicsContext, size: CGSize, marked: Bool) {
        let cx = size.width / 2
        let text = context.resolve(Text(Timecode.format(Int32(clamping: clock.frame), fps))
            .font(.aurea(size: m.timecodeFont, weight: .bold)).monospacedDigit().foregroundColor(.white))
        let measured = text.measure(in: CGSize(width: size.width, height: m.omegaTabHeight * 2))
        let tabWidth = max(m.omegaTabMinWidth, measured.width + 2 * m.omegaTabPad)
        let left = cx - tabWidth / 2, right = cx + tabWidth / 2
        let top = m.omegaTabTop, bottom = top + m.omegaTabHeight
        let r = m.omegaTabRadius, ch = m.omegaTabChamfer
        var tab = Path()
        tab.move(to: CGPoint(x: left + ch, y: top))
        tab.addLine(to: CGPoint(x: right - r, y: top))
        tab.addQuadCurve(to: CGPoint(x: right, y: top + r), control: CGPoint(x: right, y: top))
        tab.addLine(to: CGPoint(x: right, y: bottom - r))
        tab.addQuadCurve(to: CGPoint(x: right - r, y: bottom), control: CGPoint(x: right, y: bottom))
        tab.addLine(to: CGPoint(x: left + r, y: bottom))
        tab.addQuadCurve(to: CGPoint(x: left, y: bottom - r), control: CGPoint(x: left, y: bottom))
        tab.addLine(to: CGPoint(x: left, y: top + ch))
        tab.closeSubpath()
        if m.am {
            let tube = CGRect(x: left - 3, y: top, width: tabWidth + 6, height: bottom - top)
            context.fill(Path(roundedRect: tube, cornerRadius: tube.height / 2),
                         with: .linearGradient(AureaSkin.tubeGradient, startPoint: CGPoint(x: cx, y: top), endPoint: CGPoint(x: cx, y: bottom)))
        } else { context.fill(tab, with: .color(AureaTimeline.omegaTimeTab)) }
        if marked { context.stroke(tab, with: .color(AureaTimeline.bookmarks[0]), lineWidth: m.omegaTabStroke) }
        context.draw(text, at: CGPoint(x: cx, y: (top + bottom) / 2), anchor: .center)
    }
}
