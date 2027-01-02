// =============================================================================
//  Aurea / platform / ios / app / TimelineModel.swift
//
//  PORTE de `TimelineMetrics.kt` + `TimelineModel.kt` + `TimelineState.kt`
//  (as duas últimas classes de material: linhas prontas para o pintor, tira de
//  miniaturas e waveform).
//
//  TimelineMetrics é a geometria em PX/pt: a MESMA conta serve para pintar e
//  para tocar (o que se vê é o que responde ao dedo). No iOS 1 pt = 1 dp, então
//  `density` = 1 (é o mesmo número que os testes de JVM do Android usam).
// =============================================================================
import CoreGraphics
import Foundation
import SwiftUI
import UIKit

// =============================================================================
// Geometria (TimelineMetrics.kt)
// =============================================================================
struct TimelineMetrics {
    let density: CGFloat
    let fontScale: CGFloat

    init(density: CGFloat = 1, fontScale: CGFloat = 1) {
        self.density = density
        self.fontScale = fontScale
    }

    private func dp(_ v: CGFloat) -> CGFloat { v * density }

    // --- Régua e linhas (redesenho 2026-09-29) -----------------------------------
    private var textScale: CGFloat { min(max(fontScale, 1), 2) - 1 }
    private var reference: Bool { EditorTimelineRefresh.enabled }
    /// UI v2 (19/12/2026): os tamanhos medidos na linha do tempo do Alight Motion 5.0.273. Par do `am` do TimelineMetrics.kt.
    var am: Bool { reference && UiV2.shared.ligada }
    /// Large text grows rows without overlapping neighboring interactions.
    var rulerTicks: CGFloat { dp(AureaTimeline.rulerTicks) }
    var rowsTop: CGFloat { dp(reference ? AureaTimeline.referenceRowsTop + 14 * textScale : AureaTimeline.rulerTicks + AureaTimeline.rulerGap) }
    /// 31/12/2026 (pedido do dono): camadas um pouco mais altas, 34 com barra de 29 (eram 28 e 23).
    var row: CGFloat { dp(reference ? (am ? 34 : AureaTimeline.referenceRow) + 24 * textScale : AureaTimeline.row) }
    var pillTop: CGFloat { dp(reference ? 1 : 4) }
    var pillHeight: CGFloat { reference ? row - dp(am ? 2 : 4) : dp(32) }   // 17/12: pílula de 28 com vão de 4 (vídeo do Alight)
    var pillRadius: CGFloat { pillHeight / 2 }
    var barTop: CGFloat { reference ? dp(AureaTimeline.referenceBarTop) : pillTop + dp(2) }
    var bar: CGFloat { dp(reference ? (am ? 29 : AureaTimeline.referenceBar) + 20 * textScale : AureaTimeline.bar) }
    // Omega (área 03): cartão com cantos de 3 (antes 1,5).
    var barRadius: CGFloat { dp(reference ? AureaTimeline.omegaBarRadius : AureaTimeline.barRadius) }
    var track: CGFloat { dp(11) }
    /// Começo da faixa dos losangos (medido do topo da barra).
    var trackTop: CGFloat { bar - track }
    /// Folga abaixo das linhas (a última não cola na borda).
    var bottomPad: CGFloat { dp(reference ? 0 : 24) }

    // --- Pílula da fileira (olho + quadradinho do glifo, colada à esquerda) -------
    /// Largura da pílula; as barras passam por BAIXO dela (ela é opaca).
    /// Omega: a pílula vai de x −8 a 62; só 62 ficam à vista.
    var headerColumn: CGFloat { dp(reference ? (am ? 96 : AureaTimeline.omegaHeaderColumn) : AureaTimeline.headerColumn) }
    /// Visibility occupies the first 44pt; the thumbnail opens layer tracks.
    var eyeIcon: CGFloat { reference ? 18 : 20 }
    var eyeCx: CGFloat { dp(am ? 15 : (reference ? 17 : 16)) }
    var eyeHitRight: CGFloat { dp(am ? 28 : (reference ? 36 : 28)) }
    /// Símbolos de 3D e de desfoque de movimento no cabeçalho de cada camada (19/12/2026, pedido do
    /// dono): olho 0–28 · miniatura 28–51 · 3D 51–73,5 · desfoque 73,5–96. Só na UI v2 (`am`).
    var switch3dLeft: CGFloat { dp(51) }
    var switchBlurLeft: CGFloat { dp(73.5) }
    var switch3dCx: CGFloat { dp(62) }
    var switchBlurCx: CGFloat { dp(83.5) }
    let switchGlyph: CGFloat = 15
    /// Barras finas de rolagem (UI v2): 2,5 (6 na mão), a 2 da borda; alcance do dedo 16.
    var barThin: CGFloat { dp(2.5) }
    var barThick: CGFloat { dp(6) }
    var barInset: CGFloat { dp(2) }
    var barMin: CGFloat { dp(32) }
    var barReach: CGFloat { dp(16) }
    /// Thumbnail 20 × 20 at x42..62 in the expanded 70pt header.
    var glyphBoxLeft: CGFloat { dp(reference ? 34 : 38) }
    var glyphBox: CGFloat { dp(20) }
    var glyphBoxRadius: CGFloat { dp(3) }
    var glyphBoxStroke: CGFloat { dp(1.5) }
    let glyphText: CGFloat = 11
    let glyphIcon: CGFloat = 12
    var shapeDot: CGFloat { dp(10) }
    /// Cadeado pequeno depois do quadradinho.
    let gutterLock: CGFloat = 10
    var lockCx: CGFloat { dp(66) }
    /// Trilhas de propriedade: ▸/▾ numa coluna de 28 e o nome a partir de x 30.
    var laneChevronCx: CGFloat { dp(16) }
    var laneHeader: CGFloat { dp(28) }
    var laneLabelX: CGFloat { dp(30) }

    // --- Régua ------------------------------------------------------------------
    /// Riscos de 1 pt: fortes de 12, finos de 6.
    var tickMajorTop: CGFloat { 0 }
    var tickMinorTop: CGFloat { 0 }
    var tickBottom: CGFloat { dp(12) }
    var tickMinorBottom: CGFloat { dp(6) }
    var tickMajorWidth: CGFloat { dp(1) }
    var tickMinorWidth: CGFloat { dp(1) }
    var tickLabelGap: CGFloat { dp(3) }

    // --- Conteúdo da barra --------------------------------------------------------
    var stripe: CGFloat { dp(AureaTimeline.clipStripe) }
    var padL: CGFloat { dp(8) }
    var padR: CGFloat { dp(8) }
    var padLNarrow: CGFloat { dp(6) }
    var padRNarrow: CGFloat { dp(3) }
    var narrowBar: CGFloat { dp(46) }
    let typeIcon: CGFloat = AureaTimeline.clipIcon
    var iconGap: CGFloat { dp(6) }
    let lockIcon: CGFloat = 10
    var lockGap: CGFloat { dp(5) }
    var arrowSlot: CGFloat { dp(22) }
    let arrowGlyph: CGFloat = 14
    let menuGlyph: CGFloat = 14
    var iconMinBar: CGFloat { dp(28) }
    var nameMinBar: CGFloat { dp(52) }
    var lockGapMinBar: CGFloat { dp(70) }
    var menuMinBar: CGFloat { dp(90) }
    var selStroke: CGFloat { dp(AureaTimeline.clipSelStroke) }
    var multiStroke: CGFloat { dp(AureaTimeline.clipSelStroke) }
    var lightLine: CGFloat { dp(1) }
    /// O toque do corpo inclui mais 4 pt abaixo da barra.
    var bodyHitBottom: CGFloat { bar + dp(4) }
    var arrowTouchPad: CGFloat { dp(6) }
    /// Fileira compacta, clipe escolhido (Efeitos.dc.html; par do TimelineMetrics.kt):
    /// tampa branca "‹" de 34 antes do início real do clipe (tocar = voltar), contorno
    /// branco de 1,5 e a ponta esquerda arredondada (raio 14, preso à meia barra).
    var capWidth: CGFloat { dp(34) }
    var capStroke: CGFloat { dp(1.5) }
    var capRadius: CGFloat { min(dp(14), bar / 2) }
    let capGlyph: CGFloat = 14
    var capNameGap: CGFloat { dp(10) }

    // --- External trim handles: decoration outside the real temporal edges ------
    var trimWidth: CGFloat { dp(reference ? AureaTimeline.referenceTrimWidth : 16) }
    var trimTop: CGFloat { dp(reference ? 0 : 2) }
    var trimInsetStart: CGFloat { trimWidth }
    var trimInsetEnd: CGFloat { dp(0) }
    var trimRadius: CGFloat { reference ? barRadius : dp(4) }
    var gripWidth: CGFloat { dp(2) }
    var gripHeight: CGFloat { dp(14) }
    /// Folga de toque para FORA da barra, além do desenho.
    var trimTouchOut: CGFloat { dp(13) }

    // --- Losango ------------------------------------------------------------------
    var diamond: CGFloat { dp(EditorTimelineRefresh.enabled ? 10 : 9) }
    var diamondRadius: CGFloat { dp(2) }
    var diamondStroke: CGFloat { dp(1.2) }
    /// Centro do losango: 22 abaixo do topo da barra (pode passar um pouco da base dela).
    var diamondCyNormal: CGFloat { bar / 2 }
    var diamondCyCompact: CGFloat { bar / 2 }
    var keyTouchHalf: CGFloat { dp(14) }
    /// Folga do losango até o alvo mínimo de 48 pt; cede às alças, tampa e setas (par do Android).
    var keyHitHalf: CGFloat { dp(24) }
    /// 0.3.6 (keys): meia altura do alvo do losango da camada escolhida (44 pt; a
    /// linha tem 28). Passa para a régua e as vizinhas só onde um losango responde
    /// (`nearKeyHit` da TimelineView). Par do Android.
    var keyReachV: CGFloat { dp(22) }
    /// Toque num losango aceita um dedo que rola um pouco mais antes de virar scrub.
    var keyTapSlop: CGFloat { dp(12) }
    /// Histerese do arrasto de losango: o frame só troca depois de meio frame + isto.
    var keyDragHysteresis: CGFloat { dp(3) }
    var keyGlyphHalf: CGFloat { dp(6) }
    var keyTouchTop: CGFloat { 0 }
    var keyMergeGap: CGFloat { dp(4) }
    var keyPillHeight: CGFloat { dp(10) }
    var keyPillMinWidth: CGFloat { dp(16) }
    let keyDragScale: CGFloat = 1.4
    var balloonPadH: CGFloat { dp(5) }
    var balloonPadV: CGFloat { dp(2) }
    var balloonRadius: CGFloat { dp(4) }
    var balloonGap: CGFloat { dp(3) }

    // --- Cabeçote e relógio ----------------------------------------------------------
    /// Cabeçote branco (2 pt na timeline do celular, par do Android), de y 36 (abaixo do relógio) até o fim.
    var playhead: CGFloat { dp(am ? 2 : reference ? 1.5 : AureaTimeline.playhead) }
    var playheadTop: CGFloat { dp(reference ? 35 + 14 * textScale : 36) }
    /// Compacto (painel aberto): o cabeçote vermelho de antes, de cima a baixo.
    var compactPlayhead: CGFloat { dp(1.6) }
    var knob: CGFloat { dp(8) }
    var knobRadius: CGFloat { dp(2) }
    /// Triângulo do cabeçote no alto da régua (camada escolhida): 10 × 8, no destaque.
    var markerWidth: CGFloat { dp(10) }
    var markerHeight: CGFloat { dp(8) }
    /// Faixa do relógio (MM:SS:FF), centrado no cabeçote.
    var timecodeTop: CGFloat { dp(14) }
    var timecodeBottom: CGFloat { dp(36) }
    /// Relógio de 16 pt, sublinhado de 1,5 pt da largura do texto em y 30.
    var timecodeFont: CGFloat { reference ? 14 * min(max(fontScale, 1), 2) : 16 }
    var underlineTop: CGFloat { dp(reference ? 30 + 14 * textScale : 30) }
    var underlineHeight: CGFloat { dp(1.5) }
    /// Estilo caixa: 26 de alto, borda de 1,5 no destaque, raio 4, 6 de lado, 15 pt.
    let timecodeBoxFont: CGFloat = 15
    var timecodeBoxHeight: CGFloat { dp(26) }
    var timecodeBoxStroke: CGFloat { dp(1.5) }
    var timecodeBoxRadius: CGFloat { dp(4) }
    var timecodeBoxPad: CGFloat { dp(6) }

    // --- Gestos -------------------------------------------------------------------------
    var snapClip: CGFloat { dp(12) }
    var snapKey: CGFloat { dp(8) }
    /// Faixa da auto-rolagem: 48 pt no máximo (menos numa janela baixa, ver `AutoScroll.zone`).
    var autoEdge: CGFloat { dp(reference ? 38 : 48) }
    /// Velocidade no fundo da faixa (pt/s); a rampa começa em 0 na entrada dela.
    var autoSpeed: CGFloat { dp(reference ? 120 : 360) }
    /// Trilha baixa: a vizinha também responde até este tanto do centro dela (alvo ≥ 32 pt).
    var laneTouchReach: CGFloat { dp(16) }
    var autoIntent: CGFloat { dp(4) }
    /// O `touchSlop` do Android e o eixo do toque longo (A.01) valem 8 dp.
    var axisSlop: CGFloat { dp(8) }
    var flingMin: CGFloat { dp(50) }

    // --- Guias ----------------------------------------------------------------------------
    var guide: CGFloat { dp(1) }
    var reorderLine: CGFloat { dp(2) }
    var reorderDot: CGFloat { dp(3) }

    // --- Omega 0.3.2 (área 03), par do TimelineMetrics.kt -------------------------------
    /// Pílula do cabeçalho: começa 8 fora da tela (x −8) e vai até `headerColumn`.
    var omegaPillLeft: CGFloat { dp(-8) }
    /// Topo da pílula medido do topo da LINHA (1 de margem em cima e embaixo).
    var omegaPillTop: CGFloat { dp(am ? 1 : 2) }
    var omegaPillBorder: CGFloat { dp(0.5) }
    /// Faixa da etiqueta à esquerda: 2 à vista, de y 1,8 até 2 antes do fim da linha.
    var omegaTagWidth: CGFloat { dp(2) }
    var omegaTagTop: CGFloat { dp(1.8) }
    var omegaTagBottomGap: CGFloat { dp(2) }
    var omegaEyeGlyph: CGFloat { 18 }
    var omegaCheckGlyph: CGFloat { 16 }
    /// Miniatura da camada no cabeçalho: 20 × 23 em x 34..54 (ajustada).
    var omegaThumbLeft: CGFloat { dp(am ? 29 : 34) }
    var omegaThumbWidth: CGFloat { dp(20) }
    var omegaThumbHeight: CGFloat { dp(am ? 17 : 20) }
    /// Recorte: a miniatura anda 7 para a esquerda e fica com 83 %.
    var omegaClipShift: CGFloat { dp(7) }
    var omegaClipScale: CGFloat { 0.83 }
    var omegaClipIndicatorCx: CGFloat { dp(am ? 48 : 55) }
    var omegaClipIndicatorCy: CGFloat { dp(20) }
    var omegaLockCx: CGFloat { dp(am ? 45 : 50) }
    var omegaLockCy: CGFloat { dp(7) }
    /// Alça ≡ da linha: 8 × 7 a 5 da borda direita; o toque longo nela reordena.
    var omegaGripRight: CGFloat { dp(5) }
    var omegaGripWidth: CGFloat { dp(8) }
    // 2.0.0: a folhinha do clipe fora da vista (EdgeFlag). Par do TimelineMetrics.kt.
    var edgeFlagRight: CGFloat { dp(25) }
    var edgeFlagGap: CGFloat { dp(4) }
    var edgeFlagHeight: CGFloat { dp(22) }
    var edgeFlagArrow: CGFloat { dp(18) }
    var edgeFlagInset: CGFloat { dp(9) }
    var omegaGripZone: CGFloat { dp(am ? 35 : 30) }
    /// Tempo atual: aba de 70 × 18 com o canto de cima à esquerda chanfrado.
    var omegaTabTop: CGFloat { dp(18 + 7 * textScale) }
    var omegaTabHeight: CGFloat { dp(18 + 7 * textScale) }
    var omegaTabMinWidth: CGFloat { dp(70) }
    var omegaTabPad: CGFloat { dp(5) }
    var omegaTabRadius: CGFloat { dp(2) }
    var omegaTabChamfer: CGFloat { dp(6) }
    var omegaTabStroke: CGFloat { dp(1) }
    var omegaTimecodeBaseline: CGFloat { omegaTabTop + dp(13 + 6 * textScale) }
    /// Zona do toque no tempo atual: 100 × 38 centrada, de y 5 a 43.
    var omegaTimeTouchHalf: CGFloat { dp(50) }
    var omegaTimeTouchTop: CGFloat { dp(5) }
    var omegaTimeTouchBottom: CGFloat { dp(43) }
    var omegaTick: CGFloat { dp(1) }
    /// Marcador: fio de 1 pela régua e bandeirola de 5 (2; 4 no quadro atual).
    var omegaMarkerFlag: CGFloat { dp(5) }
    var omegaMarkerFlagTip: CGFloat { dp(1) }
    var omegaMarkerFlagSmall: CGFloat { dp(2) }
    var omegaMarkerFlagLarge: CGFloat { dp(4) }
    /// Toque na régua em cima da marca do cursor: abre o editor dela.
    var omegaMarkerNear: CGFloat { dp(8) }
    /// Toque na régua: só bem em cima da marca o cursor encosta nela (1.2.6; eram 8 pt).
    var omegaMarkerPull: CGFloat { dp(3) }
    /// Rótulo do clipe: 14 para dentro do cartão.
    var omegaLabelInset: CGFloat { dp(am ? 14 : 6) }
    /// 17/12 (vídeo do Alight no iPhone): faixa do cursor sobre o clipe, losango na mão
    /// (22 de altura, sobe 42 acima do centro da barra, nunca acima de 13) e a marca do mover na régua.
    var omegaNowBand: CGFloat { dp(12) }
    var omegaKeyLift: CGFloat { dp(22) }
    var omegaKeyLiftRise: CGFloat { dp(42) }
    var omegaKeyLiftMinCy: CGFloat { dp(13) }
    var omegaMoveMark: CGFloat { dp(2) }
    /// Losangos: 0,65 × barra em edição, 0,4 × barra nos outros parâmetros (2:3).
    var omegaKeyEdit: CGFloat { bar * 0.65 }
    var omegaKeyAlt: CGFloat { bar * 0.4 }
    var omegaKeyStroke: CGFloat { dp(1) }
    var omegaKeyAltStroke: CGFloat { dp(0.5) }
    var omegaKeyRing: CGFloat { dp(4) }
    var omegaZebraMin: CGFloat { dp(4) }
    var omegaWave: CGFloat { dp(1) }
    var omegaShadow: CGFloat { dp(0.5) }
    var omegaLiftShadow: CGFloat { dp(8) }
    /// 0.3.4 (bugs-034, cores): fio do realce no topo do cartão (1) e desfoque da sombra do rótulo (1,5).
    var omegaSheenLine: CGFloat { dp(1) }
    var omegaLabelShadow: CGFloat { dp(1.5) }
    /// Alças do foco: pílula de 26 × barra com a ponta de fora redonda.
    var omegaHandle: CGFloat { dp(26) }
    var omegaHandleChevron: CGFloat { dp(5) }
    var omegaHandleStroke: CGFloat { dp(2) }
}

// =============================================================================
// Tipos de camada (AureaTokens.LayerType) — cor e glifo do desenho da barra
// =============================================================================
enum TimelineLayerType: Int, CaseIterable {
    case video = 0, image, audio, text, shape, null, adjustment, camera, light, model3D, particles, group

    /// O `kind` do motor (LayerRow.kind).
    var kind: Int { rawValue + 1 }

    var color: Color { Color(hex: argb) }

    /// A cor do tipo em ARGB opaco (a mesma de `LayerType.color` no Android); o cartão
    /// da timeline parte dela (`ClipColors.solid`).
    var argb: UInt32 {
        switch self {
        case .video:      return 0xFF6A52E0
        case .image:      return 0xFF3D6FD9
        case .audio:      return 0xFF1F8C93
        case .text:       return 0xFFB07A16
        case .shape:      return 0xFF2E9459
        case .null:       return 0xFF444C5C
        case .adjustment: return 0xFF5A4A7A
        case .camera:     return 0xFF2A7B9B
        case .light:      return 0xFFC06A24
        case .model3D:    return 0xFFC06A24
        case .particles:  return 0xFFB0417A
        case .group:      return 0xFF4C5566
        }
    }

    /// Os mesmos codepoints da fonte CupertinoIcons embarcada no Android.
    var glyph: Character {
        switch self {
        case .video:      return CupertinoGlyph.VideocamFill
        case .image:      return CupertinoGlyph.PhotoFill
        case .audio:      return CupertinoGlyph.MusicNote
        case .text:       return CupertinoGlyph.Textformat
        case .shape:      return CupertinoGlyph.Circle   // 0.3.4: contorno (AureaIconStyle)
        case .null:       return CupertinoGlyph.SmallcircleCircle
        case .adjustment: return CupertinoGlyph.SliderHorizontal3
        case .camera:     return CupertinoGlyph.CameraFill
        case .light:      return CupertinoGlyph.Lightbulb
        case .model3D:    return CupertinoGlyph.CubeFill
        case .particles:  return CupertinoGlyph.Sparkles
        case .group:      return CupertinoGlyph.FolderFill
        }
    }

    static func of(_ kind: UInt32) -> TimelineLayerType {
        TimelineLayerType(rawValue: Int(kind) - 1) ?? .null
    }
}

// =============================================================================
// Linhas (TimelineModel.kt)
// =============================================================================
/**
 * Uma linha da timeline, derivada do que o modelo LEU do motor (não é cópia
 * editável: some e renasce a cada revisão). Existe para o pintor não alocar por
 * quadro: o nome e os instantes de keyframe saem prontos daqui.
 */
struct TimelineRow {
    let id: Int64
    let type: TimelineLayerType
    let start: Int32
    let end: Int32
    let offset: Int32
    let visible: Bool
    let locked: Bool
    /// LINHA MAGNÉTICA: os cortes desta camada andam como faixa de montagem.
    let magnetic: Bool
    let animated: Bool
    let name: String
    /// Etiqueta de cor (0 = nenhuma; i = `labelPalette[i - 1]`).
    let label: UInt32
    /// Instantes com keyframe (qualquer trilha), em frames da TIMELINE, ordenados e sem repetição.
    let instants: [Int32]
    /// Keyframes de cada instante (todas as trilhas que têm marca ali), paralelo a `instants`.
    let keysAt: [[KeyframeItem]]
    var track: TimelineTrack? = nil
    /// A LINHA da timeline (`LayerItem.trackId`); 0 = sem linha (projeto antigo: a camada é a linha dela).
    var line: UInt32 = 0
    /// FILEIRA COMPARTILHADA: os trechos da MESMA linha que dividem esta
    /// fileira, lado a lado, em ordem de tempo. nil = fileira de um trecho só
    /// (ela mesma). Os campos desta fileira são só o resumo dela (pílula,
    /// altura); quem se desenha, se toca e se edita é cada trecho de `segments`.
    var shared: [TimelineRow]? = nil
    /// Instantes dos OUTROS parâmetros animados (fora do foco do painel), em
    /// frames da timeline: desenhados esmaecidos, sem toque (`KeyEmphasis`).
    /// Vazio sem painel focado — aí `instants` já tem todos.
    var dimInstants: [Int32] = []
    /// Relatório #31: há keyframe escondido pelo corte antes do início / depois do fim
    /// do clipe (a timeline marca a borda; a curva até ele é editável).
    var hiddenBefore = false
    var hiddenAfter = false

    /// Tem losango à vista, forte ou esmaecido (o trilho e o nome sobem).
    var hasKeys: Bool { !instants.isEmpty || !dimInstants.isEmpty }
    /// Máscara de recorte: recortada pela camada abaixo (indicador na pílula).
    var clipToBelow: Bool = false
    /// Tímida (o Shy do AE): sai da lista com "Ocultar camadas tímidas" (`timelineWithoutShy`).
    var shy: Bool = false
    /// 0.5.3 (grupo aberto na timeline): != 0 = camada de DENTRO desse grupo da
    /// composição aberta, recuada embaixo dele. O `id` só vale junto com o grupo.
    var group: Int64 = 0
    /// Linha de dentro que dá para mover/aparar no lugar (o grupo anda 1:1).
    var inlineEditable: Bool = true
    /// Símbolos do cabeçalho (19/12/2026, pedido do dono): camada 3D e desfoque de movimento.
    var threeD: Bool = false
    var motionBlur: Bool = false
    var inner: Bool { group != 0 }
    /// A camada tem os símbolos de 3D e desfoque no cabeçalho? (som, trilha e linha de dentro não).
    var hasSwitches: Bool { track == nil && group == 0 && type != .audio }
    /// Sempre 3D (modelo, câmera e luz): o símbolo fica aceso e não desliga, como na barra da camada.
    var intrinsic3D: Bool { (8...10).contains(Int(type.kind)) }

    /// Os trechos desenhados e tocados nesta fileira: os da linha, ou só ela.
    var segments: [TimelineRow] { shared ?? [self] }

    /// O trecho `id` desta fileira (nil = não mora aqui).
    func segment(_ id: Int64) -> TimelineRow? {
        guard let shared else { return self.id == id ? self : nil }
        return shared.first { $0.id == id }
    }

    /// Vídeo e imagem têm miniatura no motor; o resto é só a cor.
    var hasThumbs: Bool { track == nil && (type == .video || type == .image) }

    func toLocal(_ timelineFrame: Int32) -> Int32 {
        Keyframes.toLocal(timelineFrame, start, offset)
    }
}

func buildTimelineRow(_ l: LayerItem, _ all: [KeyframeItem]) -> TimelineRow {
    // The shared flag includes an animation key exactly at the clip's end.
    // Never reapply the render interval's exclusive end to editable anchors.
    let keys = all.filter { $0.timelineVisible }.sorted { $0.time < $1.time }
    var instants: [Int32] = []
    var groups: [[KeyframeItem]] = []
    var from = 0
    while from < keys.count {
        var to = from + 1
        while to < keys.count && keys[to].time == keys[from].time { to += 1 }
        instants.append(Keyframes.toTimeline(keys[from].time, l.startFrame, l.offsetFrames))
        groups.append(Array(keys[from..<to]))
        from = to
    }
    var row = TimelineRow(id: l.id,
                       type: TimelineLayerType.of(l.kind),
                       start: l.startFrame,
                       end: l.endFrame,
                       offset: l.offsetFrames,
                       visible: l.visible,
                       locked: l.locked,
                       magnetic: l.magnetic,
                       animated: l.animated || !keys.isEmpty,
                       name: l.name,
                       label: l.label,
                       instants: instants,
                       keysAt: groups,
                       line: l.trackId,
                       clipToBelow: l.clipToBelow,
                       shy: l.shy,
                       threeD: l.threeD, motionBlur: l.motionBlur)
    for key in all where !key.timelineVisible {
        let t = Keyframes.toTimeline(key.time, l.startFrame, l.offsetFrames)
        if t < l.startFrame { row.hiddenBefore = true } else if t > l.endFrame { row.hiddenAfter = true }
    }
    return row
}

/// 0.5.3 ("Please let us expand group, seeing all contents of it without
/// ungrouping!!"): as camadas de dentro de cada grupo aberto entram logo depois
/// da linha do grupo (e das trilhas abertas dele). Par do `withInlineGroups` do Android.
func timelineWithInlineGroups(_ rows: [TimelineRow], inner: [Int64: [TimelineRow]]) -> [TimelineRow] {
    guard !inner.isEmpty else { return rows }
    var out: [TimelineRow] = []
    out.reserveCapacity(rows.count + inner.values.reduce(0) { $0 + $1.count })
    var i = 0
    while i < rows.count {
        let r = rows[i]
        out.append(r)
        i += 1
        guard r.track == nil, !r.inner, r.type == .group else { continue }
        while i < rows.count, rows[i].track != nil, rows[i].id == r.id { out.append(rows[i]); i += 1 }
        if let list = inner[r.id] { out.append(contentsOf: list) }
    }
    return out
}

/// A linha recuada de uma camada de dentro de um grupo. 1.2.4 (Discord, item 6): a camada de
/// dentro ESCOLHIDA mostra os losangos dela (`keys` = `AureaModel.keysForLayer`); as outras
/// continuam sem. O motor manda o início no tempo de fora e o offset da própria camada.
/// Par do `innerGroupRow` do Android.
func innerGroupTimelineRow(_ g: GroupInnerRow, keys: [KeyframeItem] = []) -> TimelineRow {
    let l = g.layer
    let k: TimelineRow? = keys.isEmpty ? nil : buildTimelineRow(l, keys)
    var row = TimelineRow(id: l.id, type: TimelineLayerType.of(l.kind), start: l.startFrame, end: l.endFrame,
                          offset: l.offsetFrames, visible: l.visible, locked: l.locked, magnetic: false,
                          animated: k?.animated ?? l.animated, name: l.name, label: l.label,
                          instants: k?.instants ?? [], keysAt: k?.keysAt ?? [])
    row.hiddenBefore = k?.hiddenBefore ?? false
    row.hiddenAfter = k?.hiddenAfter ?? false
    row.shy = l.shy
    row.group = g.group
    row.inlineEditable = g.editable
    return row
}

/// As linhas de dentro de cada grupo aberto; só a camada escolhida recebe `keys`.
/// Par do `innerGroupModels` do Android.
func innerGroupTimelineRows(_ map: [Int64: [GroupInnerRow]], selection: GroupInnerKey?, keys: [KeyframeItem]) -> [Int64: [TimelineRow]] {
    var out: [Int64: [TimelineRow]] = [:]
    for (group, list) in map {
        out[group] = list.map { g in
            innerGroupTimelineRow(g, keys: selection == GroupInnerKey(group: group, layer: g.layer.id) ? keys : [])
        }
    }
    return out
}

/// AE "Ocultar camadas tímidas": com a chave da composição ligada, as fileiras
/// tímidas saem da timeline (o quadro não muda). Sem tímida, a MESMA lista
/// volta (par do `withoutShy` do Android).
func timelineWithoutShy(_ rows: [TimelineRow], hide: Bool) -> [TimelineRow] {
    guard hide, rows.contains(where: { $0.shy }) else { return rows }
    return rows.filter { !$0.shy }
}

/**
 * Fileiras por LINHA (`trackId`) — o mesmo do Android (`sharedRows`): trechos
 * da mesma linha dividem UMA fileira, lado a lado no tempo. A fileira fica na
 * posição do trecho MAIS ALTO da linha na ordem de desenho. Camada sem par
 * (linha só dela, ou linha 0 de projeto antigo) volta como estava. Trechos da
 * mesma linha que se SOBREPÕEM no tempo não se escondem: o que não cabe desce
 * para uma fileira logo abaixo, da mesma linha.
 */
func timelineSharedRows(_ rows: [TimelineRow]) -> [TimelineRow] {
    var byLine: [UInt32: [TimelineRow]] = [:]
    var anyShared = false
    for row in rows where row.line != 0 && row.track == nil {
        byLine[row.line, default: []].append(row)
        if byLine[row.line]!.count >= 2 { anyShared = true }
    }
    guard anyShared else { return rows }
    var out: [TimelineRow] = []
    out.reserveCapacity(rows.count)
    var emitted = Set<UInt32>()
    for row in rows {
        guard row.line != 0, row.track == nil, let group = byLine[row.line], group.count >= 2 else {
            out.append(row)
            continue
        }
        // Já saiu inteira com o trecho mais alto dela.
        if !emitted.insert(row.line).inserted { continue }
        let ordered = group.sorted {
            if $0.start != $1.start { return $0.start < $1.start }
            if $0.end != $1.end { return $0.end < $1.end }
            return $0.id < $1.id
        }
        var packed: [[TimelineRow]] = []
        var ends: [Int32] = []
        for segment in ordered {
            var k = 0
            while k < packed.count && ends[k] > segment.start { k += 1 }
            if k == packed.count {
                packed.append([segment])
                ends.append(segment.end)
            } else {
                packed[k].append(segment)
                ends[k] = max(ends[k], segment.end)
            }
        }
        for segments in packed {
            out.append(segments.count == 1 ? segments[0] : timelineSharedRow(line: row.line, segments))
        }
    }
    return out
}

/// Omega (área 03, P1-5/P1-7): um par rótulo–valor da barra de informação do
/// gesto da timeline (mover, aparar, alça de velocidade, losango).
struct TimelineInfoItem: Equatable {
    let label: String
    let value: String
}

/// Omega (área 03, P0-1): UMA camada por linha, na ordem de desenho (a de cima
/// primeiro), como na referência. O motor continua com o `trackId` e o ripple
/// magnético; nada no arquivo muda. Fora da Omega, as fileiras por LINHA.
func timelineLayerRows(_ rows: [TimelineRow], perLayer: Bool) -> [TimelineRow] {
    perLayer ? rows : timelineSharedRows(rows)
}

/// O resumo de uma fileira compartilhada: a pílula acende se algum trecho aparece e trava se todos travam.
private func timelineSharedRow(line: UInt32, _ segments: [TimelineRow]) -> TimelineRow {
    let head = segments[0]
    var start = head.start, end = head.end
    var visible = false, locked = true, magnetic = false, animated = false
    for s in segments {
        start = min(start, s.start); end = max(end, s.end)
        visible = visible || s.visible
        locked = locked && s.locked
        magnetic = magnetic || s.magnetic
        animated = animated || s.animated
    }
    return TimelineRow(id: head.id, type: head.type, start: start, end: end, offset: 0,
                       visible: visible, locked: locked, magnetic: magnetic, animated: animated,
                       name: head.name, label: head.label, instants: [], keysAt: [],
                       line: line, shared: segments, clipToBelow: head.clipToBelow,
                       threeD: head.threeD, motionBlur: head.motionBlur)
}

/// Chave de GRUPO de cada fileira para reordenar na vertical (o mesmo do
/// Android): fileiras seguidas com a mesma chave andam juntas. Trilha de
/// propriedade aberta anda com a camada dona; as fileiras de uma linha andam
/// juntas; o resto é a própria camada.
func timelineGroupKeys(_ rows: [TimelineRow], byLine: Bool = true) -> [Int64] {
    var keys = [Int64](repeating: 0, count: rows.count)
    for (i, row) in rows.enumerated() {
        if row.track != nil && i > 0 { keys[i] = keys[i - 1] }
        // Omega (área 03, P0-1): uma camada por linha; cada fileira anda sozinha.
        else if byLine && row.line != 0 { keys[i] = Int64.min + Int64(row.line) }
        else { keys[i] = row.id }
    }
    return keys
}

/// Reordenar na vertical um GRUPO de camadas (os trechos de uma linha andam
/// juntos) com o comando de sempre, que leva UMA camada a uma posição da lista
/// (0 = topo). O grupo vai inteiro para logo ACIMA da camada mais alta do
/// destino (subindo) ou logo ABAIXO dela (descendo). Devolve os passos
/// (camada, posição final); uma camada sozinha dá UM passo, o mesmo de antes.
enum TimelineRowOrder {
    static func moves(order: [Int64], block: Set<Int64>, anchor: Int64, up: Bool) -> [(id: Int64, index: Int)] {
        guard !block.isEmpty, !block.contains(anchor) else { return [] }
        let rest = order.filter { !block.contains($0) }
        let moving = order.filter { block.contains($0) }
        guard let at = rest.firstIndex(of: anchor), !moving.isEmpty else { return [] }
        let p = up ? at : at + 1
        let target = Array(rest[0..<p]) + moving + Array(rest[p...])
        var current = order
        var out: [(id: Int64, index: Int)] = []
        func move(_ id: Int64, _ to: Int) {
            guard let from = current.firstIndex(of: id), from != to else { return }
            current.remove(at: from)
            current.insert(id, at: to)
            out.append((id: id, index: to))
        }
        // Subindo, de cima para baixo; descendo, de baixo para cima.
        let steps: [Int] = up ? Array(moving.indices) : Array(moving.indices.reversed())
        for j in steps { move(moving[j], p + j) }
        if current != target {
            // Rede de segurança: posição a posição.
            current = order
            out.removeAll()
            for k in target.indices where current[k] != target[k] { move(target[k], k) }
        }
        return out
    }
}

/// Uma geometria por revisão das fileiras e suas alturas na tela.
struct TimelineRowLayout {
    let rows: [TimelineRow]
    let tops: [CGFloat]
    let mainCamera: Int?

    init(rows: [TimelineRow], height: (TimelineRow) -> CGFloat) {
        self.rows = rows
        var offsets = [CGFloat](repeating: 0, count: rows.count + 1)
        var camera: Int?
        for (index, row) in rows.enumerated() {
            offsets[index + 1] = offsets[index] + height(row)
            if camera == nil, row.track == nil, !row.inner, row.type == .camera, row.visible { camera = index }
        }
        tops = offsets
        mainCamera = camera
    }

    func rowIndex(at y: CGFloat) -> Int {
        guard y >= 0 else { return -1 }
        var low = 0, high = rows.count
        while low < high {
            let middle = (low + high) / 2
            if tops[middle + 1] <= y { low = middle + 1 }
            else { high = middle }
        }
        return low
    }

    func visibleRows(from start: CGFloat, to end: CGFloat) -> Range<Int> {
        let first = max(0, rowIndex(at: start))
        let last = min(rows.count, rowIndex(at: end) + 1)
        return first..<max(first, last)
    }

    func paintOrder(from start: CGFloat, to end: CGFloat, lifted: Range<Int>?) -> [Int] {
        guard let lifted else { return Array(visibleRows(from: start, to: end)) }
        var order = Array(rows.indices)
        order.removeSubrange(lifted)
        order.append(contentsOf: lifted)
        return order
    }
}

@MainActor final class TimelineRowLayoutCache {
    struct Key: Equatable {
        let model: ObjectIdentifier
        let rowsRevision: UInt64
        let effectRevision: UInt32
        let compact: Bool
        let hideShy: Bool
        let primary: Int64?
        let focusedTracks: [TimelineTrack]?
        let expanded: Set<Int64>
        let openGroups: Set<TimelineLaneGroupKey>
        let rowHeight: CGFloat
        let laneHeight: CGFloat
    }

    private var key: Key?
    private var layout: TimelineRowLayout?

    func get(_ key: Key, build: () -> TimelineRowLayout) -> TimelineRowLayout {
        if self.key == key, let layout { return layout }
        let next = build()
        self.key = key
        layout = next
        return next
    }
}

/**
 * Linhas feitas de novo SÓ onde a camada mudou. Cada revisão do modelo relê as
 * camadas do motor; aqui a linha velha volta quando tempo, estado, nome e a
 * lista de keyframes não mudaram. Arrastar um clipe entre 1000 refaz 1 linha.
 */
@MainActor final class TimelineRowCache {
    private struct Cached {
        let start: Int32
        let end: Int32
        let offset: Int32
        let visible: Bool
        let locked: Bool
        let animated: Bool
        let kind: UInt32
        let name: String
        let keys: [KeyframeItem]
        let row: TimelineRow

        func matches(_ l: LayerItem, _ keys: [KeyframeItem]) -> Bool {
            self.keys == keys && kind == l.kind && row.id == l.id &&
                start == l.startFrame && end == l.endFrame && offset == l.offsetFrames &&
                visible == l.visible && locked == l.locked && animated == l.animated &&
                name == l.name && row.label == l.label &&
                row.magnetic == l.magnetic && row.line == l.trackId &&
                row.clipToBelow == l.clipToBelow && row.shy == l.shy &&
                row.threeD == l.threeD && row.motionBlur == l.motionBlur
        }
    }

    private var sharedGeneration: UInt64 = .max
    private var sharedFocusID: Int64?
    private var sharedTracks: [TimelineTrack]?
    private var sharedResult: [TimelineRow] = []

    /// Uma fileira por LINHA, refeita só quando as linhas por camada mudam
    /// (mesma chave do `focused`: revisão das camadas + foco de trilhas).
    func shared(_ rows: [TimelineRow], focus: Int64?, tracks: [TimelineTrack]?) -> [TimelineRow] {
        let focusID: Int64? = tracks == nil ? nil : focus
        if sharedGeneration == generation && sharedFocusID == focusID && sharedTracks == tracks { return sharedResult }
        sharedGeneration = generation; sharedFocusID = focusID; sharedTracks = tracks
        sharedResult = timelineSharedRows(rows)
        return sharedResult
    }

    private var byId: [Int64: Cached] = [:]
    private var ordered: [Cached] = []
    private var last: [TimelineRow] = []
    private var generation: UInt64 = 0
    private var focusedGeneration: UInt64 = .max
    private var focusedID: Int64?
    private var focusedTracks: [TimelineTrack] = []
    private var focusedResult: [TimelineRow] = []

    func focused(_ base: [TimelineRow], id: Int64?, tracks: [TimelineTrack]?, layers: [LayerItem], keys: [Int64: [KeyframeItem]]) -> [TimelineRow] {
        guard let id, let tracks else {
            focusedID = nil
            return base
        }
        if focusedGeneration == generation && focusedID == id && focusedTracks == tracks { return focusedResult }
        focusedGeneration = generation; focusedID = id; focusedTracks = tracks
        // Painel focado: na principal, o parâmetro dele forte (o único que se
        // toca e arrasta) e os outros parâmetros animados esmaecidos (par do
        // `buildFocusedRow` do Android; antes sumiam da barra).
        focusedResult = base.map { row in
            guard row.id == id, let layer = layers.first(where: { $0.id == id }) else { return row }
            var strong = buildTimelineRow(layer, (keys[id] ?? []).filter { key in
                tracks.contains { $0.property == Int(key.property) && $0.effect == key.effectIndex && $0.param == key.paramIndex }
            })
            strong.dimInstants = KeyEmphasis.dimmed(row.instants, strong: strong.instants)
            return strong
        }
        return focusedResult
    }

    func build(_ layers: [LayerItem], _ keyframes: [Int64: [KeyframeItem]]) -> [TimelineRow] {
        // Nada mudou (o caso comum: revisão que não mexeu na timeline): a MESMA
        // lista de antes, sem alocar.
        if layers.count == ordered.count {
            var same = true
            for i in 0..<layers.count {
                if i >= ordered.count || !ordered[i].matches(layers[i], keyframes[layers[i].id] ?? []) {
                    same = false
                    break
                }
            }
            if same { return last }
        }
        var next: [Int64: Cached] = [:]
        next.reserveCapacity(layers.count * 2)
        var byPos: [Cached] = []
        byPos.reserveCapacity(layers.count)
        var out: [TimelineRow] = []
        out.reserveCapacity(layers.count)
        for l in layers {
            let keys = keyframes[l.id] ?? []
            let old = byId[l.id]
            let c: Cached
            if let old, old.matches(l, keys) {
                c = old
            } else {
                c = Cached(start: l.startFrame, end: l.endFrame, offset: l.offsetFrames,
                           visible: l.visible, locked: l.locked, animated: l.animated,
                           kind: l.kind, name: l.name, keys: keys,
                           row: buildTimelineRow(l, keys))
            }
            next[l.id] = c
            byPos.append(c)
            out.append(c.row)
        }
        byId = next
        ordered = byPos
        last = out
        generation &+= 1
        return out
    }
}

// =============================================================================
// Miniaturas (TimelineState.kt, ThumbStrip)
// =============================================================================
/**
 * Miniaturas da tira, indexadas pelo balde de 250 ms da MÍDIA (não pelo frame
 * da timeline): mover ou aparar o clipe não troca a chave, então a tira não
 * pisca nem pede de novo ao motor. LRU limitado.
 */
/// 0.5.3: chave de mídia (miniatura/onda) de uma camada de DENTRO de um grupo aberto
/// na timeline: o grupo misturado ao id (as tabelas de ids das composições se repetem).
func timelineInnerMediaKey(_ group: Int64, _ layer: Int64) -> Int64 {
    layer ^ (group &* -0x61c8864680b583eb) ^ Int64.min
}

/// A chave de mídia da linha: o id na composição aberta; a mistura com o grupo nas de dentro.
func timelineMediaKey(_ row: TimelineRow) -> Int64 {
    row.inner ? timelineInnerMediaKey(row.group, row.id) : row.id
}

@MainActor final class TimelineThumbStrip {
    private struct Key: Hashable {
        let layer: Int64
        let bucket: Int32
        let height: Int
    }

    private var hits: [Key: UIImage] = [:]
    private var order: [Key] = []
    private var misses: [Key: Int] = [:]
    private var aspects: [Int64: CGFloat] = [:]

    /// Largura/altura da miniatura da camada (16:9 até a primeira chegar). Pela
    /// DONA (`AureaModel.thumbOwner`): o pedaço de um corte usa a medida do original.
    func aspect(_ model: AureaModel, _ layer: Int64, group: Int64 = 0) -> CGFloat {
        aspects[group == 0 ? model.thumbOwner(layer) : timelineInnerMediaKey(group, layer)] ?? 16.0 / 9.0
    }

    /**
     * Perguntas ao motor que ainda cabem neste quadro. A que acerta cria uma
     * UIImage na thread da UI: rolando rápido, dezenas de baldes novos por
     * quadro viravam engasgo. O resto espera o próximo quadro (`starved`).
     */
    var budget = Int.max
    private(set) var starved = false
    /// 1.0.6: pedido recusado por falta de memória (`thumbnailWorkAllowed`). Antes isso
    /// marcava `starved`, e a timeline repedia A CADA TIQUE (60 Hz) enquanto a pressão
    /// durasse, regravando o estado e redesenhando o Canvas inteiro: CPU 90 s em ~150 s
    /// (EXCESSIVE_RESOURCE_USAGE do MetricKit, drawOmega na main). Quem chama só repede
    /// quando a memória voltar.
    private(set) var blocked = false

    func beginFrame(_ queries: Int) {
        budget = queries
        starved = false
        blocked = false
    }

    func get(_ model: AureaModel, layer: Int64, bucket: Int32, timelineFrame: Int32, heightPx: Int, generation: UInt32, group: Int64 = 0) -> UIImage? {
        // Os dois lados de um corte dividem a chave (mesma mídia, mesma origem).
        // 0.5.3: camada de dentro de um grupo aberto — o grupo entra na chave (ids se repetem).
        let owner = group == 0 ? model.thumbOwner(layer) : timelineInnerMediaKey(group, layer)
        let key = Key(layer: owner, bucket: bucket, height: heightPx)
        if let hit = hits[key] { return hit }
        guard model.thumbnailWorkAllowed else { blocked = true; return nil }
        if let missed = misses[key], missed == Int(generation) { return nil }
        if budget <= 0 { starved = true; return nil }
        budget -= 1
        var w: UInt32 = 0
        let fetched: Data? = group == 0
            ? model.engine.thumbnail(forLayer: layer, frame: timelineFrame, height: UInt32(max(1, heightPx)), outWidth: &w)
            : model.engine.thumbnail(forGroup: group, layer: layer, frame: timelineFrame, height: UInt32(max(1, heightPx)), outWidth: &w)
        guard let data = fetched,
              w > 0, heightPx > 0,
              let image = UIImage.fromRGBA(data, width: Int(w), height: heightPx) else {
            if misses.count > 512 { misses.removeAll() }
            misses[key] = Int(generation)
            return nil
        }
        misses.removeValue(forKey: key)
        if hits.count >= 240, let oldest = order.first {
            order.removeFirst()
            hits.removeValue(forKey: oldest)
        }
        order.append(key)
        hits[key] = image
        if aspects[owner] == nil, image.size.height > 0 {
            aspects[owner] = min(max(image.size.width / image.size.height, 0.3), 4)
        }
        return image
    }
}

// =============================================================================
// Waveform (TimelineState.kt, WaveStrip)
// =============================================================================
/**
 * Waveform da timeline guardada por linha em grade fixa do tempo, numa janela
 * maior que a tela. Antes cada linha de áudio/vídeo visível perguntava ao motor
 * A CADA QUADRO; agora pergunta quando a vista sai da janela, o degrau de zoom
 * muda ou o modelo muda.
 */
@MainActor final class TimelineWaveStrip {
    struct Entry {
        var generation: UInt32 = .max
        var fpb = 0.0
        var w0: Int64 = 0
        var w1: Int64 = 0
        var count = 0
        var data: [UInt8]

        func at(_ k: Int64) -> Int {
            guard k >= w0, k < w0 + Int64(count) else { return 0 }
            return Int(data[Int(k - w0)])
        }
    }

    private let capacity: Int
    private var entries: [Int64: Entry] = [:]
    private var order: [Int64] = []
    /// Perguntas feitas ao motor (telemetria).
    private(set) var queries = 0
    /// Relatório #10: a revisão do modelo que vale para o som; segura durante um gesto
    /// (arrastar um clipe mudava a revisão a cada quadro e refazia TODAS as ondas à vista).
    var heldRevision: UInt32 = 0

    init(capacity: Int) { self.capacity = capacity }

    /// A entrada da camada com `[first, last]` coberto, pedindo ao motor só se preciso; nil = sem som.
    func get(
        _ model: AureaModel, layer: Int64, generation: UInt32,
        fpb: Double, first: Int64, last: Int64, group: Int64 = 0
    ) -> Entry? {
        guard last >= first, last - first + 1 <= Int64(capacity) else { return nil }
        // 0.5.3: camada de dentro de um grupo aberto — chave própria (ids se repetem).
        let slot = group == 0 ? layer : timelineInnerMediaKey(group, layer)
        if let e = entries[slot], e.generation == generation, e.fpb == fpb, first >= e.w0, last < e.w1 {
            return e.count > 0 ? e : nil
        }
        let win = WaveGrid.window(first: first, last: last, max: capacity)
        let n = Int(win.1 - win.0)
        queries += 1
        let got: Data? = group == 0
            ? model.engine.waveform(forLayer: layer, startFrame: Double(win.0) * fpb, framesPerBucket: fpb, count: UInt32(max(0, n)))
            : model.engine.waveform(forGroup: group, layer: layer, startFrame: Double(win.0) * fpb, framesPerBucket: fpb, count: UInt32(max(0, n)))
        var e = entries[slot] ?? Entry(data: [UInt8](repeating: 0, count: capacity))
        e.generation = generation
        e.fpb = fpb
        e.w0 = win.0
        e.w1 = win.1
        let bytes = got.map { [UInt8]($0.prefix(capacity)) } ?? []
        e.count = min(bytes.count, n)
        if e.count > 0 { e.data.replaceSubrange(0..<e.count, with: bytes[0..<e.count]) }
        if entries[slot] == nil {
            if order.count >= 32, let oldest = order.first {
                order.removeFirst()
                entries.removeValue(forKey: oldest)
            }
            order.append(slot)
        }
        entries[slot] = e
        return e.count > 0 ? e : nil
    }
}

/// Uma trilha real do motor, uma seção (property −1) sem keyframes sintéticos,
/// ou — com `group` — a TRILHA DE GRUPO de uma propriedade de vários eixos
/// (Posição X/Y/Z, Escala, Rotação, Âncora...): property/param são os do 1º eixo
/// e a trilha junta os keyframes de todos. Só vista e gesto (par do Android).
struct TimelineTrack: Hashable {
    let property: Int
    var effect: UInt32 = .max
    var param: UInt32 = 0
    var group: Bool = false
}

/// O grupo de eixos de uma trilha (a trilha-base, com `group`), ou nil quando a
/// propriedade é de um componente só (par do `trackGroup` do Android).
func timelineTrackGroup(_ t: TimelineTrack) -> TimelineTrack? {
    if t.group { return t }
    if (0...11).contains(t.property) { return TimelineTrack(property: t.property / 3 * 3, effect: t.effect, param: t.param, group: true) }
    if t.property == 13 || t.property == 14 { return TimelineTrack(property: 13, effect: t.effect, param: t.param, group: true) }
    if t.property == 42 && t.param <= 8 { return TimelineTrack(property: 42, effect: t.effect, param: t.param / 3 * 3, group: true) }
    return nil
}

/// Um grupo de eixos aberto (▾) numa camada.
struct TimelineLaneGroupKey: Hashable {
    let layer: Int64
    let track: TimelineTrack
}

// Nomes das trilhas no idioma do app (as mesmas chaves tl_* do Android).
private func timelineAxisName(_ property: Int) -> String? {
    let bases = ["tl_position", "tl_scale", "tl_rotation", "tl_anchor"], axes = ["X", "Y", "Z"]
    switch property {
    case 0...11: return AureaText.t(bases[property / 3]) + " " + axes[property % 3]
    case 12: return AureaText.t("tl_opacity")
    case 13, 14: return AureaText.t("tl_skew") + " " + axes[property - 13]
    default: return nil
    }
}

private func timelinePartAxisName(_ param: Int) -> String? {
    let bases = ["tl_position", "tl_rotation", "tl_scale"], axes = ["X", "Y", "Z"]
    guard param >= 0, param / 3 < bases.count else { return nil }
    return AureaText.t(bases[param / 3]) + " " + axes[param % 3]
}

private func timelineTrackName(_ track: TimelineTrack, _ effects: [EffectItem]) -> String {
    let effect = Int(UInt64(track.effect) &+ 1), param = Int(track.param)
    if track.group {
        switch track.property {
        case 0: return AureaText.t("tl_position")
        case 3: return AureaText.t("tl_scale")
        case 6: return AureaText.t("tl_rotation")
        case 9: return AureaText.t("tl_anchor")
        case 13: return AureaText.t("tl_skew")
        case 42:
            let parts = ["tl_position", "tl_rotation", "tl_scale"]
            let i = param / 3
            return AureaText.t("tl_part", effect, i < parts.count ? AureaText.t(parts[i]) : String(track.param))
        default: return AureaText.t("tl_3d", track.property)
        }
    }
    if let axis = timelineAxisName(track.property) { return axis }
    switch track.property {
    case 30: return AureaText.t("tl_time_remap")
    case 39: return AureaText.t("tl_speed")
    case 40: return AureaText.t("tl_animator", effect, param + 1)
    case 31: return (effects.first { $0.effectId == track.effect }?.name ?? AureaText.t("tl_effect")) + " · \(UInt64(track.param) + 1)"
    case 44: return AureaText.t("fx_name_mesh_warp")
    case 29: return AureaText.t("text_letter_spacing")
    case 46: return AureaText.t("panel_margem_inicial")
    case 47: return AureaText.t("text027_path_last_margin")
    case 48: return AureaText.t("om_pts_contour_n", param + 1)
    // AE animation: texto-fonte e o Ponto de Interesse da câmera de dois nós.
    case 50: return AureaText.t("ae_anim_source_text")
    case 51, 52, 53: return AureaText.t("ae_anim_poi_axis", ["X", "Y", "Z"][track.property - 51])
    // Painel 3D › Animação: a Evolução do clipe do modelo (v75).
    case 54: return AureaText.t("m3d_anim_progress")
    case 55: return AureaText.t("m3d_anim_speed")
    // 0.5.4 Cartoon do texto 3D: largura (0) e cor R/G/B (1..3) do contorno.
    case 56: return param == 0 ? AureaText.t("t3d_cartoon_outline_width")
        : AureaText.t("t3d_cartoon_outline_color") + " " + (param >= 1 && param <= 3 ? ["R", "G", "B"][param - 1] : String(param))
    // 1.1.6 Luz do objeto com ◆: luz e reflexo (0), giro (1), exposição (2), altura (3).
    case 57:
        let names = ["m3d_obj_light_intensity", "pn_env_rotate_light", "scene_exposure", "m3d_obj_light_elevation"]
        return param >= 0 && param < names.count ? AureaText.t(names[param]) : AureaText.t("m3d_obj_light")
    case 32: return AureaText.t("tl_audio", param + 1)
    case 33:
        let names: [Int: String] = [0: "panel_inicio", 1: "panel_fim", 2: "ios_anim_delay_between", 3: "panel_intensidade", 9: "fxl_random_seed", 10: "panel_posicao_x",
                                    11: "panel_posicao_y", 12: "pn_depth", 13: "fx_escala_x", 14: "fx_escala_y", 15: "edt_rotation_x", 16: "edt_rotation_y",
                                    17: "edt_rotation_z", 18: "panel_opacidade", 19: "ios_spacing", 20: "panel_desfoque", 21: "ios_skew",
                                    22: "panel_contorno", 23: "ios_scramble_letter"]
        if let key = names[Int(track.param)] { return AureaText.t("edt_animation_n", effect) + " · " + AureaText.t(key) }
        return AureaText.t("tl_text_anim", effect, param + 1)
    case 49:
        return AureaText.t("tl_mask", effect, AureaText.t("panel_caminho"))
    case 43:
        let labels = ["tl_feather", "tl_expansion", "tl_opacity"]
        return AureaText.t("tl_mask", effect, param < labels.count ? AureaText.t(labels[param]) : String(track.param))
    // Operadores de caminho (AE shape operators): "Operador 1 · 3" (operador, parâmetro).
    case 34: return param >= 0x10000 ? AureaText.t("ae_shapeop_lane", (param - 0x10000) / 16 + 1, (param - 0x10000) % 16 + 1) : AureaText.t("tl_vector", param + 1)
    case 35: return AureaText.t("tl_shape", param + 1)
    case 36: return AureaText.t("tl_particles", param + 1)
    case 37:
        let labels = ["R", "G", "B", AureaText.t("tl_alpha"), AureaText.t("tl_metallic"), AureaText.t("tl_roughness")]
        return AureaText.t("tl_material", effect, param < labels.count ? labels[param] : String(track.param))
    case 42:
        return AureaText.t("tl_part", effect, timelinePartAxisName(param) ?? String(track.param))
    default: return AureaText.t("tl_3d", track.property)
    }
}

/// Compatível com a versão de UMA camada aberta.
func expandedTimelineRows(_ base: [TimelineRow], expanded: Int64?, keys: [Int64: [KeyframeItem]], effects: [EffectItem]) -> [TimelineRow] {
    guard let expanded else { return base }
    return expandedTimelineRows(base, expanded: [expanded], openGroups: [], keys: keys, effects: { _ in effects })
}

/// Trilhas abertas de VÁRIAS camadas (par do `expandedRows` do Android): uma
/// propriedade de vários eixos com 2+ eixos animados vira UMA trilha de grupo
/// (um losango por instante, a união dos eixos); o grupo aberto mostra as
/// trilhas por eixo logo abaixo. Um eixo sozinho continua sendo a trilha dele.
func expandedTimelineRows(_ base: [TimelineRow], expanded: Set<Int64>, openGroups: Set<TimelineLaneGroupKey>, keys: [Int64: [KeyframeItem]], effects: (Int64) -> [EffectItem]) -> [TimelineRow] {
    if expanded.isEmpty { return base }
    return base.flatMap { row -> [TimelineRow] in
        // Numa fileira compartilhada, as trilhas abertas são do TRECHO aberto
        // (tempo e keyframes dele) e entram logo abaixo da fileira.
        guard let owner = row.segments.first(where: { expanded.contains($0.id) }) else { return [row] }
        let fx = effects(owner.id)
        var lanes = [row]
        func lane(_ track: TimelineTrack, _ name: String, _ values: [KeyframeItem] = []) {
            let groups = Dictionary(grouping: values, by: { $0.time })
            let times = groups.keys.sorted()
            lanes.append(TimelineRow(id: owner.id, type: owner.type, start: owner.start, end: owner.end, offset: owner.offset,
                visible: owner.visible, locked: owner.locked, magnetic: owner.magnetic, animated: !values.isEmpty, name: name, label: owner.label,
                instants: times.map { Keyframes.toTimeline($0, owner.start, owner.offset) }, keysAt: times.map { groups[$0]! }, track: track))
        }
        lane(TimelineTrack(property: -1), "  " + AureaText.t("panel_transformar"))
        for effect in fx { lane(TimelineTrack(property: 31, effect: effect.effectId, param: .max), "  " + fxEffectDisplayName(effect.typeId, effect.name)) }
        let tracks = Dictionary(grouping: (keys[owner.id] ?? []).filter { $0.timelineVisible }, by: { TimelineTrack(property: Int($0.property), effect: $0.effectIndex, param: $0.paramIndex) })
        let ordered = tracks.keys.sorted {
            if $0.property != $1.property { return $0.property < $1.property }
            if $0.effect != $1.effect { return $0.effect < $1.effect }
            return $0.param < $1.param
        }
        // Os eixos animados de cada grupo (só 2+ vira trilha de grupo).
        var members: [TimelineTrack: [TimelineTrack]] = [:]
        for track in ordered { if let g = timelineTrackGroup(track) { members[g, default: []].append(track) } }
        var emitted = Set<TimelineTrack>()
        for track in ordered {
            guard let group = timelineTrackGroup(track), let axes = members[group], axes.count >= 2 else {
                lane(track, "  " + timelineTrackName(track, fx), tracks[track] ?? [])
                continue
            }
            if !emitted.insert(group).inserted { continue }
            lane(group, "  " + timelineTrackName(group, fx), axes.flatMap { tracks[$0] ?? [] })
            if openGroups.contains(TimelineLaneGroupKey(layer: owner.id, track: group)) {
                for axis in axes { lane(axis, "      " + timelineTrackName(axis, fx), tracks[axis] ?? []) }
            }
        }
        return lanes
    }
}

/// Altura de uma trilha de propriedade: baixa (16 pt), para caberem muitas.
let timelineLaneHeight: CGFloat = 24

/// Folga vertical de toque das trilhas baixas (par do `LaneTouch` do Android):
/// a fileira sob o dedo e depois a trilha vizinha cujo centro está a até
/// `reach` do dedo (a mais perto primeiro) — alvo de cada losango ≥ 32 pt.
enum TimelineLaneTouch {
    static func order(isLane: (Int) -> Bool, tops: [CGFloat], index: Int, y: CGFloat, reach: CGFloat) -> [Int] {
        guard index >= 0, index + 1 < tops.count else { return [index] }
        var near: [(Int, CGFloat)] = []
        for j in [index - 1, index + 1] where j >= 0 && j + 1 < tops.count && isLane(j) {
            let d = abs((tops[j] + tops[j + 1]) / 2 - y)
            if d <= reach { near.append((j, d)) }
        }
        // Estável no empate (a de cima primeiro), como o Android.
        if near.count == 2 && near[1].1 < near[0].1 { near.swapAt(0, 1) }
        return [index] + near.map { $0.0 }
    }
}

/// Seleção por RETÂNGULO no modo "Selecionar" (par do `BoxSelect` do Android):
/// os keyframes cujos losangos têm o centro dentro de [frameLo, frameHi] ×
/// [yLo, yHi] (tempo da timeline e y de conteúdo), por camada.
enum TimelineBoxSelect {
    static func pick(rows: [TimelineRow], tops: [CGFloat], keyCy: (TimelineRow) -> CGFloat,
                     frameLo: Double, frameHi: Double, yLo: CGFloat, yHi: CGFloat,
                     keysVisible: (TimelineRow) -> Bool,
                     keySelectable: (TimelineRow, KeyframeItem) -> Bool = { _, _ in true }) -> [Int64: [KeyframeItem]] {
        var out: [Int64: [KeyframeItem]] = [:]
        var seen: [Int64: Set<TimelineKeyRef>] = [:]
        let lo = (min(frameLo, frameHi) - 1e-9).rounded(.up)
        let hi = (max(frameLo, frameHi) + 1e-9).rounded(.down)
        let top = min(yLo, yHi), bottom = max(yLo, yHi)
        for (i, row) in rows.enumerated() where i < tops.count {
            let cy = tops[i] + keyCy(row)
            if cy < top || cy > bottom { continue }
            for segment in row.segments where keysVisible(segment) {
                for (k, t) in segment.instants.enumerated() where Double(t) >= lo && Double(t) <= hi {
                    for key in segment.keysAt[k] where keySelectable(segment, key) {
                        if seen[segment.id, default: []].insert(TimelineKeyRef(key)).inserted {
                            out[segment.id, default: []].append(key)
                        }
                    }
                }
            }
        }
        return out
    }
}

// =============================================================================
// Seleção de keyframes da timeline (KeySelection.kt)
// =============================================================================
/// Um keyframe pela TRILHA (propriedade, efeito, componente) e tempo LOCAL da
/// camada — sem valor nem curva: a chave que o motor entende em
/// `keyframeSelection` (4 números por keyframe).
struct TimelineKeyRef: Hashable {
    let property: UInt32
    let effect: UInt32
    let param: UInt32
    let time: Int32

    func matches(_ key: KeyframeItem) -> Bool {
        key.property == property && key.effectIndex == effect && key.paramIndex == param && key.time == time
    }
}

extension TimelineKeyRef {
    init(_ key: KeyframeItem) {
        self.init(property: key.property, effect: key.effectIndex, param: key.paramIndex, time: key.time)
    }
}

/// UMA camada e um conjunto de keyframes de QUALQUER trilha dela. Mesmo
/// contrato do Android (`KeySelection`): trilha alterna 1 keyframe; resumo
/// alterna o instante inteiro; mover desloca todas as referências pelo mesmo
/// delta; se alguma referência sumiu dos keyframes relidos, a seleção inteira
/// é descartada.
struct TimelineKeySelection: Equatable {
    let layer: Int64
    var keys: Set<TimelineKeyRef> = []
    /// Keyframes escolhidos em OUTRAS camadas (do app antigo: no modo
    /// "Selecionar" losangos de outra fileira somam). `layer` continua a
    /// principal (Copiar/Colar/Duplicar); mover e excluir valem para todas.
    var others: [Int64: Set<TimelineKeyRef>] = [:]

    var count: Int { others.values.reduce(keys.count) { $0 + $1.count } }
    var isEmpty: Bool { count == 0 }
    var crossLayer: Bool { !others.isEmpty }

    /// As referências de uma camada (vazio se ela não tem nada escolhido).
    func on(_ id: Int64) -> Set<TimelineKeyRef> { id == layer ? keys : (others[id] ?? []) }

    /// Camadas com algum keyframe escolhido (a principal primeiro, as outras em ordem de id).
    var layerIds: [Int64] {
        var out: [Int64] = keys.isEmpty ? [] : [layer]
        for id in others.keys.sorted() where !(others[id] ?? []).isEmpty { out.append(id) }
        return out
    }

    func containsAny(on id: Int64, _ group: [KeyframeItem]) -> Bool {
        let refs = on(id)
        if refs.isEmpty { return false }
        for key in group where refs.contains(TimelineKeyRef(key)) { return true }
        return false
    }

    /// Alterna o grupo na camada dada: na principal ou numa das outras.
    func toggledGroup(on id: Int64, _ group: [KeyframeItem]) -> TimelineKeySelection {
        if id == layer { return toggledGroup(group) }
        if group.isEmpty { return self }
        var refs = Set<TimelineKeyRef>()
        for key in group { refs.insert(TimelineKeyRef(key)) }
        var current = others[id] ?? []
        if refs.isSubset(of: current) { current.subtract(refs) } else { current.formUnion(refs) }
        var next = self
        next.others[id] = current.isEmpty ? nil : current
        return next
    }

    /// Quanto a seleção inteira pode andar para cada camada ficar no próprio
    /// clipe; `clip` dá (início, fim, deslocamento) de cada camada. O mais
    /// restritivo de todas (par do `shiftLimits` do Android).
    func shiftLimits(_ clip: (Int64) -> (start: Int32, end: Int32, offset: Int32)?) -> (lo: Int32, hi: Int32) {
        var lo = Int64.min
        var hi = Int64.max
        for id in layerIds {
            guard let c = clip(id) else { continue }
            let refs = on(id)
            let minT = refs.map(\.time).min() ?? 0
            let maxT = refs.map(\.time).max() ?? 0
            let first = Int64(Keyframes.toTimeline(minT, c.start, c.offset))
            let last = Int64(Keyframes.toTimeline(maxT, c.start, c.offset))
            lo = max(lo, min(0, Int64(c.start) - first))
            hi = min(hi, max(0, Int64(c.end) - last))
        }
        return (lo == Int64.min ? 0 : Int32(clamping: lo), hi == Int64.max ? 0 : Int32(clamping: hi))
    }

    /// Todas as camadas continuam válidas? `current` nil = a camada sumiu.
    func validatedAll(_ current: (Int64) -> [KeyframeItem]?) -> TimelineKeySelection? {
        for id in layerIds {
            guard let rows = current(id) else { return nil }
            var present = Set<TimelineKeyRef>()
            for key in rows { present.insert(TimelineKeyRef(key)) }
            if !on(id).isSubset(of: present) { return nil }
        }
        return self
    }

    /// Empacotado para o motor, só das referências de uma camada.
    func references(on id: Int64) -> [NSNumber] { Self.pack(on(id)) }

    func contains(_ key: KeyframeItem) -> Bool { keys.contains(TimelineKeyRef(key)) }

    func containsAny(_ group: [KeyframeItem]) -> Bool {
        for key in group where keys.contains(TimelineKeyRef(key)) { return true }
        return false
    }

    /// Entra tudo o que falta do grupo; se já estava todo escolhido, sai todo.
    func toggledGroup(_ group: [KeyframeItem]) -> TimelineKeySelection {
        if group.isEmpty { return self }
        var refs = Set<TimelineKeyRef>()
        for key in group { refs.insert(TimelineKeyRef(key)) }
        var next = self
        if refs.isSubset(of: keys) { next.keys.subtract(refs) } else { next.keys.formUnion(refs) }
        return next
    }

    /// SOMA (sem alternar) os keyframes de cada camada — a seleção por
    /// retângulo; a principal fica a mesma (par do `plusAll` do Android).
    func plusAll(_ picked: [Int64: [KeyframeItem]]) -> TimelineKeySelection {
        if picked.isEmpty { return self }
        var next = self
        for (id, group) in picked where !group.isEmpty {
            var refs = Set<TimelineKeyRef>()
            for key in group { refs.insert(TimelineKeyRef(key)) }
            if id == layer { next.keys.formUnion(refs) }
            else { next.others[id, default: []].formUnion(refs) }
        }
        return next
    }

    /// Todas as referências andam `delta` frames (depois que o motor aceitou o mesmo delta).
    func shifted(_ delta: Int32) -> TimelineKeySelection {
        if delta == 0 { return self }
        func move(_ refs: Set<TimelineKeyRef>) -> Set<TimelineKeyRef> {
            var moved = Set<TimelineKeyRef>()
            for ref in refs {
                let time = Int32(clamping: Int64(ref.time) + Int64(delta))
                moved.insert(TimelineKeyRef(property: ref.property, effect: ref.effect, param: ref.param, time: time))
            }
            return moved
        }
        return TimelineKeySelection(layer: layer, keys: move(keys), others: others.mapValues(move))
    }

    /// Continua valendo só se TODA referência ainda existe; senão nil.
    func validated(_ current: [KeyframeItem]) -> TimelineKeySelection? {
        if keys.isEmpty { return self }
        var present = Set<TimelineKeyRef>()
        for key in current { present.insert(TimelineKeyRef(key)) }
        return keys.isSubset(of: present) ? self : nil
    }

    var minTime: Int32 {
        var result = Int32.max
        for ref in keys where ref.time < result { result = ref.time }
        return keys.isEmpty ? 0 : result
    }

    var maxTime: Int32 {
        var result = Int32.min
        for ref in keys where ref.time > result { result = ref.time }
        return keys.isEmpty ? 0 : result
    }

    /// Empacotado para o motor: propriedade, efeito, componente, tempo local.
    func references() -> [NSNumber] { Self.pack(keys) }

    private static func pack(_ refs: Set<TimelineKeyRef>) -> [NSNumber] {
        var out: [NSNumber] = []
        out.reserveCapacity(refs.count * 4)
        for ref in refs {
            out.append(NSNumber(value: ref.property))
            out.append(NSNumber(value: ref.effect))
            out.append(NSNumber(value: ref.param))
            out.append(NSNumber(value: Int64(ref.time)))
        }
        return out
    }

    /// "Duplicar": a cópia começa 1 frame depois do ÚLTIMO escolhido (o motor
    /// cola ancorado no mais cedo). nil se estoura o Int32 do motor.
    func duplicateDelta() -> Int32? {
        if keys.isEmpty { return nil }
        let delta: Int64 = Int64(maxTime) + 1 - Int64(minTime)
        let last: Int64 = Int64(maxTime) + delta
        if last > Int64(Int32.max) { return nil }
        return Int32(delta)
    }

    static func single(_ layer: Int64, _ key: KeyframeItem) -> TimelineKeySelection {
        TimelineKeySelection(layer: layer, keys: [TimelineKeyRef(key)])
    }

    /// "Todos": todos os keyframes que a timeline mostra da camada (respeita o foco de trilhas).
    static func all(_ layer: Int64, _ keys: [KeyframeItem], focus: [TimelineTrack]?) -> TimelineKeySelection {
        var refs = Set<TimelineKeyRef>()
        for key in keys {
            if let focus {
                let track = TimelineTrack(property: Int(key.property), effect: key.effectIndex, param: key.paramIndex)
                if !focus.contains(track) { continue }
            }
            refs.insert(TimelineKeyRef(key))
        }
        return TimelineKeySelection(layer: layer, keys: refs)
    }
}

/// Quem mostra (e deixa tocar) os losangos de keyframe na timeline — o mesmo
/// do Android (`KeyframeVisibility`): trilha aberta sempre; a linha da camada,
/// com "Keyframes de todas as camadas" ligado ou quando ela está escolhida.
enum KeyframeVisibility {
    static func visible(showAll: Bool, isPropertyLane: Bool, selected: Bool) -> Bool {
        return showAll || isPropertyLane || selected
    }
    /// Como na referência: só a camada SELECIONADA edita os losangos (tocar,
    /// arrastar); das outras eles aparecem esmaecidos, só de referência, e o
    /// toque cai na camada. Pedidos explícitos continuam alcançando: o modo
    /// "escolher keyframes" e as trilhas de propriedade que o usuário abriu.
    /// Par do Android (`KeyframeVisibility.editable`).
    static func editable(selected: Bool, keySelectMode: Bool, isPropertyLane: Bool = false) -> Bool {
        return selected || keySelectMode || isPropertyLane
    }
    /// Opacidade dos losangos só de referência.
    static let lockedAlpha: Double = 0.35
}

/// O que o dedo QUIS, decidido uma vez por gesto — o mesmo do Android (`Press`).
/// Rolar e fazer scrub não custam nada e ficam nos 45°; EDITAR o projeto (mover
/// clipe, aparar, arrastar losango, reordenar) exige eixo claro, 2:1 — o empate
/// de 45° classificava uma rolagem um pouco torta como "mover clipe", e a camada
/// era escolhida e ia junto com o dedo.
/// Contas puras do arrasto de losango (par do `KeyDrag.kt`). Beta "é difícil
/// mover o keyframe": o frame só troca depois de meio frame + uma histerese
/// pequena (sem tremer na fronteira; some de longe, quando um px vale vários
/// frames).
enum KeyDrag {
    static func quantize(_ desired: Double, current: Int32, pxPerFrame: CGFloat, hysteresisPx: CGFloat) -> Int32 {
        guard desired.isFinite else { return current }
        let extra: Double = pxPerFrame > 0 && pxPerFrame.isFinite ? min(0.25, Double(hysteresisPx / pxPerFrame)) : 0
        if abs(desired - Double(current)) <= 0.5 + extra { return current }
        return Int32(max(-2147483648.0, min(2147483647.0, (desired + 0.5).rounded(.down))))
    }
}

enum TimelinePress {
    static let editRatio: CGFloat = 2
    static func horizontal(_ dx: CGFloat, _ dy: CGFloat) -> Bool { abs(dx) >= abs(dy) }
    /// Rolar a pilha ganha cedo: |dy| ≥ 0,6·|dx| (≈ 31° da horizontal) — o dedo
    /// que sobe um pouco torto quer ver as outras camadas. Só na lista inteira;
    /// na fileira compacta vale o empate de 45° (`horizontal`). Par do
    /// `Press.scrollWins` do Android.
    static let scrollRatio: CGFloat = 0.6
    static func scrollWins(_ dx: CGFloat, _ dy: CGFloat) -> Bool { dy != 0 && abs(dy) >= scrollRatio * abs(dx) }
    /// Claramente no eixo do tempo: mover, aparar, arrastar losango.
    static func timeEdit(_ dx: CGFloat, _ dy: CGFloat) -> Bool { abs(dx) >= editRatio * abs(dy) }
    /// Claramente na pilha: reordenar.
    static func stackEdit(_ dx: CGFloat, _ dy: CGFloat) -> Bool { abs(dy) >= editRatio * abs(dx) }
    /// Fileira compacta: o arrasto vertical passa pelas camadas como uma roda —
    /// cada altura de linha é uma camada; `travel` = quanto o dedo SUBIU
    /// (positivo = a de baixo). Par do `Press.compactSteps` do Android.
    static func compactSteps(_ travel: CGFloat, row: CGFloat) -> Int {
        guard travel.isFinite, row.isFinite, row > 0 else { return 0 }
        return Int(travel / row)
    }
}

/// A timeline vira a fileira única da camada? (par do `timelineCompact` do
/// Android). Painel aberto: sempre. Doca aberta: só sem trilhas de propriedade
/// abertas e fora do modo de escolher keyframes — senão fica inteira, para
/// dar para mexer nas trilhas e nos losangos.
func timelineCompact(panel: Bool, dock: Bool, tracksOpen: Bool, selectingKeys: Bool) -> Bool {
    if panel { return true }
    return dock && !tracksOpen && !selectingKeys
}

/// O que um toque no corpo de um clipe faz com a seleção de camadas (par do
/// `layerTap` do Android). Modo "Selecionar várias camadas" (do app antigo):
/// soma/tira, antes de tudo. Fora dele: compacto = sai do painel (noutro pedaço
/// da linha, troca); lote de 2+
/// = soma/tira; senão troca a escolhida.
/// Tocar de novo na única escolhida (com as opções abertas) a solta, como no
/// app antigo; escolhida só "na mão" da timeline (`timelineOnly`), o toque abre
/// as opções. Outra camada troca direto.
enum TimelineLayerTap: Equatable { case leaveCompact, toggle, replace, deselect }

func timelineLayerTap(picking: Bool, compact: Bool, selected: Int,
                      tappedSelected: Bool = false, timelineOnly: Bool = false) -> TimelineLayerTap {
    if picking { return .toggle }
    // Na fileira compacta os outros pedaços da mesma linha aparecem: tocar num
    // deles troca a escolhida; tocar na própria sai do painel.
    if compact { return tappedSelected ? .leaveCompact : .replace }
    if selected >= 2 { return .toggle }
    if selected == 1 && tappedSelected && !timelineOnly { return .deselect }
    return .replace
}

/// "Escalonar": a conta da UI antes do motor (par do `Stagger` do Android).
enum StaggerPlan {
    static let minStep: Int = -120
    static let maxStep: Int = 120
    static let defaultStep: Int = 3

    /// Próximo valor do contador: anda `delta`, nunca para no 0 e fica na faixa.
    static func step(_ current: Int, _ delta: Int) -> Int {
        var next: Int = min(max(current + delta, minStep), maxStep)
        if next == 0 { next = delta > 0 ? 1 : -1 }
        return next
    }
}
