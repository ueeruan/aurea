package com.aurea.aurea.editor

import kotlin.math.max
import kotlin.math.min

/**
 * As alturas das zonas do editor, resolvidas de uma vez. Tudo em dp.
 *
 * Omega fundação (F6, geometria da referência): no telefone em retrato o topo
 * tem 42, o transporte 46 e embaixo fica uma ZONA FIXA de 280 (timeline +
 * barra de adicionar, ou a timeline com o painel da camada de 200 por cima).
 * A prévia é o que sobra. O inspetor aberto reserva mais altura para os
 * controles, mas trocar entre suas abas mantém a mesma altura da prévia. Sem a
 * divisa arrastável no retrato (decisão D2). 0.3.3 recursos: a divisa volta
 * (`preferred` em [EditorLayout.solve]). O layout largo continua o do AUREA.
 */
internal data class EditorMetrics(
    val topBar: Float,
    val preview: Float,
    val strip: Float,
    val transport: Float,
    val timeline: Float,
    val sheet: Float,
    /**
     * Omega fundação: a folha é desenhada POR CIMA da timeline (o painel da
     * camada de 200 dp cobre a zona por baixo). Falso = empilhada embaixo dela.
     */
    val overlay: Boolean = false,
) {
    /** A zona inferior inteira: timeline + folha empilhada (com [overlay], só a timeline). */
    val zone: Float get() = timeline + if (overlay) 0f else sheet

    /** A parte da timeline à vista (com [overlay], o que o painel não cobre: 80 dp). */
    val visibleTimeline: Float get() = if (overlay) max(0f, timeline - sheet) else timeline

    /** O que a timeline tem coberto embaixo (o `obscuredBottom` da área 03). */
    val obscuredTimeline: Float get() = if (overlay) min(sheet, timeline) else 0f

    /** Soma das faixas empilhadas: é sempre a altura da área do editor. */
    val total: Float get() = topBar + preview + strip + transport + zone
}

/** O que ocupa a zona do painel contextual. */
internal enum class SheetContent { None, Hint, Dock, Panel, Curve, Batch, Adding, AddBar }

internal data class FloatingCurveMetrics(val width: Float, val height: Float, val bottom: Float)

/** UI v2 (teste): deslizar o painel para baixo fecha (o AM não tem; pedido do prompt da v2). */
internal object UiV2Panel {
    /** O dedo desce isto (dp) antes de o painel fechar. */
    const val SWIPE_CLOSE_DP = 56f

    /** O arrasto só fecha se começar na faixa de cima do painel (cabeçalho), como no iOS. */
    const val HEADER_DP = 48f

    /** Fecha quando o arrasto desceu [closeAfter] px e é mais vertical que horizontal (2:1). */
    fun closes(dx: Float, dy: Float, closeAfter: Float): Boolean = dy >= closeAfter && dy >= 2f * kotlin.math.abs(dx)
}

internal object EditorLayout {
    /** Barra superior da referência (botões de 40 com alvo de 44+). */
    const val TOP_BAR = 42f
    /** Barra de reprodução da referência. */
    const val TRANSPORT = 46f
    const val STRIP = 0f
    const val FLOATING_CURVE_MARGIN = 16f
    /** Prévia natural do layout antigo (fica para quem lê o token). */
    const val PREVIEW_NATURAL_FRACTION = 0.45f
    const val TIMELINE_MIN = 110f
    const val PREVIEW_MIN = 96f
    private const val SHEET_HANDLE = 12f             // ContextSheet.handleHeight
    /** Lote: 4 + tempo 52 + 8 + tela 48 + 8 de respiro. */
    private const val BATCH_BODY = 120f
    private const val HINT_BODY = 30f
    /** A barra fixa de adicionar do AUREA (fica, exceção do dono): 6 + categorias de 64. */
    const val ADD_BAR = 70f
    // --- Omega adicionar (área 08, P0-1) ----------------------------------------
    /**
     * O conteúdo do botão aberto na barra de adicionar: a área de conteúdo do
     * popup da referência (251 − 58 de abas = 193). Fica POR CIMA da timeline,
     * logo acima da barra (que não sai do lugar): a zona continua 210 + 70.
     */
    const val ADD_CONTENT = 340f
    private const val ADD_TIMELINE_VISIBLE = 48f

    /** Altura do catálogo, reservando uma faixa tocável da timeline para fechá-lo. */
    fun addContent(m: EditorMetrics): Float = min(ADD_CONTENT, m.timeline - min(ADD_TIMELINE_VISIBLE, m.timeline * 0.25f))

    /** Fileira rápida e fichas compactas; todos os alvos têm ao menos 48 dp. */
    const val DOCK_QUICK = 48f
    const val DOCK_TILE = 60f
    /** 8 de topo, rápida, duas fichas com intervalo de 8 e 8 de base. */
    const val DOCK = 8f + DOCK_QUICK + 2f * (8f + DOCK_TILE) + 8f

    // --- Zona inferior ---------------------------------------------------------
    private const val LAYER_PANEL = 200f
    private const val INSPECTOR_PANEL = 368f

    /** A zona da camada cresce com a fonte do sistema. */
    fun layerPanel(fontScale: Float = 1f): Float = LAYER_PANEL + 40f * (fontScale.coerceIn(1f, 2f) - 1f)

    /**
     * 0.3.6: o teto dos painéis de propriedade. Com a divisa no alto (ou a Edição numa
     * tela alta) o painel ocupava a zona inteira — 600 dp e mais para meia dúzia de
     * linhas. Passando disso, a timeline fica com o resto. Cresce com a fonte.
     */
    const val PANEL_MAX = 440f
    fun panelMax(fontScale: Float = 1f): Float = PANEL_MAX + 60f * (fontScale.coerceIn(1f, 2f) - 1f)

    // 0.3.4 painéis: o painel de propriedade sobe até logo abaixo da linha em foco.
    /** Régua da timeline (`TimelineMetrics.rowsTop`): 42 em 1×, +14 por 1× de fonte. */
    const val FOCUS_RULER = 42f
    /** A linha da camada em foco (`TimelineMetrics.row`): 32 em 1×, +24 por 1× de fonte. */
    const val FOCUS_ROW = 32f
    /** Folga entre a linha em foco e o topo do painel. */
    const val FOCUS_GAP = 10f
    const val TIMELINE_FOCUS = FOCUS_RULER + FOCUS_ROW + FOCUS_GAP

    /**
     * A faixa de timeline que fica à vista com o painel aberto: régua + a linha
     * da camada em foco + a folga. Cresce com a
     * fonte junto com a régua e a linha (senão a linha some atrás do painel).
     */
    fun timelineFocus(fontScale: Float = 1f): Float {
        val s = fontScale.coerceIn(1f, 2f) - 1f
        return FOCUS_RULER + 14f * s + FOCUS_ROW + 24f * s + FOCUS_GAP
    }

    /** A zona da timeline em repouso, com espaço adicional para fontes maiores. */
    fun bottomZone(fontScale: Float = 1f): Float = layerPanel(fontScale) + timelineFocus(fontScale)

    // --- 20/12/2026 (pedido dos usuários, aprovado pelo dono): o painel de baixo ajustável ----
    // Só no fluxo novo ([solve] com `fixedPreview`). A pessoa arrasta a alça do painel (a doca da
    // camada e os painéis de ferramenta têm a MESMA altura) e a prévia fica com o que ele soltar;
    // a altura é guardada no aparelho. Medido no emulador (411 × 914 dp): o painel tinha 200 dp sem
    // a divisa e 272 dp com a divisa arrastada para cima (cresce junto com a zona).
    /**
     * A altura padrão (era 200): a menor em que o trilho ‹ ◆ curva ⋯ cabe sem rolar (4 × 44 dp
     * abaixo dos 8 dp de borda) e as ferramentas da camada ainda ficam com 50 dp (57 × 0,88).
     */
    const val PANEL_DEFAULT = 184f
    /** A mais baixa: o título de um cartão (42) e uma linha de parâmetro (52) com as folgas. */
    const val PANEL_MIN = 136f
    /** Passo do ajuste pelo TalkBack/VoiceOver. */
    const val PANEL_STEP = 24f
    /** A faixa de cima do painel que pega o arrasto da alça (8 de borda + 16 do conteúdo). */
    const val PANEL_HANDLE_TOUCH = 24f

    fun panelDefault(fontScale: Float = 1f): Float = PANEL_DEFAULT + 40f * (fontScale.coerceIn(1f, 2f) - 1f)
    fun panelMin(fontScale: Float = 1f): Float = PANEL_MIN + 40f * (fontScale.coerceIn(1f, 2f) - 1f)

    /** O painel mais alto: a prévia fica com o piso dela à vista, e nunca passa de [panelMax]. */
    fun panelCeiling(totalHeight: Float, fontScale: Float = 1f): Float {
        val ws = workspace(totalHeight)
        return max(0f, min(panelMax(fontScale), ws - min(PREVIEW_MIN, ws * 0.25f) - timelineFocus(fontScale)))
    }

    /** A altura do painel: a escolhida ([preferred] > 0) ou a padrão, dentro dos limites. */
    fun panelHeight(preferred: Float, totalHeight: Float, fontScale: Float = 1f): Float {
        val wanted = if (preferred > 0f && preferred.isFinite()) preferred else panelDefault(fontScale)
        val ceiling = panelCeiling(totalHeight, fontScale)
        return wanted.coerceIn(min(panelMin(fontScale), ceiling), ceiling)
    }

    fun dockTile(fontScale: Float = 1f): Float = DOCK_TILE + 28f * (fontScale.coerceIn(1f, 2f) - 1f)

    /** A doca com [rows] fileiras de fichas (1 ou 2): a altura é a do conteúdo. */
    fun dock(rows: Int, fontScale: Float = 1f): Float = 8f + DOCK_QUICK + rows.coerceIn(1, 2) * (8f + dockTile(fontScale)) + 8f

    /** Folga do palco em volta do quadro ajustado (layout antigo; fica para quem lê o token). */
    const val PREVIEW_FIT_MARGIN = 16f

    fun workspace(totalHeight: Float) = max(0f, totalHeight - TOP_BAR - TRANSPORT - STRIP)

    // 0.3.3 recursos: a divisa palco/timeline volta (arrastar o transporte na vertical).
    /** A menor zona inferior que a divisa deixa: timeline mínima (110) + barra de adicionar (70). */
    const val ZONE_MIN = TIMELINE_MIN + ADD_BAR

    /** O palco mais alto possível arrastando a divisa: a zona nunca fica abaixo de [ZONE_MIN]. */
    fun maxPreview(totalHeight: Float) = max(PREVIEW_MIN, workspace(totalHeight) - ZONE_MIN)

    /**
     * O retrato do telefone (e do tablet em pé): prévia = área − 42 − 46 − zona.
     * O inspetor e o catálogo aberto reservam mais espaço na zona inferior.
     * - [SheetContent.AddBar]: timeline e a barra de adicionar (70) embaixo;
     * - [SheetContent.Dock], [SheetContent.Panel], [SheetContent.Curve]: timeline na
     *   zona inteira e a folha sobreposta ([EditorMetrics.overlay]);
     * - [SheetContent.None]: só a timeline; Hint, Batch e Adding: empilhados embaixo dela.
     * Tela baixa demais: a prévia fica no piso e a zona encolhe (a soma é sempre a altura).
     *
     * 0.3.3 recursos: [preferred] > 0 é a altura da prévia que a pessoa escolheu
     * arrastando a divisa (guardada no aparelho), de [PREVIEW_MIN] até
     * [maxPreview]: a zona cresce (mais timeline) ou encolhe até [ZONE_MIN]. O painel
     * da camada (Dock/Panel/Curve) e o adicionar aberto precisam da zona inteira:
     * com a prévia maior que a automática, ela devolve o espaço enquanto eles estão
     * abertos. Sem preferência, a prévia ocupa o espaço que sobra da zona automática.
     * 0.3.4 painéis: Panel e Curve ocupam a zona inteira menos [timelineFocus]
     * (régua + a linha em foco + folga): com a divisa no alto o painel cresce em vez
     * de deixar um vazio de timeline por cima dele.
     * [width] e [aspect] ficam na assinatura para quem já chamava.
     */
    @Suppress("UNUSED_PARAMETER")
    fun solve(
        totalHeight: Float,
        content: SheetContent,
        fullscreen: Boolean,
        width: Float = 0f,
        aspect: Float = 0f,
        preferred: Float = 0f,
        dockRows: Int = 2,
        fontScale: Float = 1f,
        fixedPreview: Boolean = false,
        // 20/12/2026: a altura do painel escolhida na alça (0 = [PANEL_DEFAULT]); só com [fixedPreview].
        panelPreferred: Float = 0f,
    ): EditorMetrics {
        if (fullscreen) {
            return EditorMetrics(0f, max(0f, totalHeight - TRANSPORT), 0f, TRANSPORT, 0f, 0f)
        }
        val ws = workspace(totalHeight)
        val panel = layerPanel(fontScale)
        val focus = timelineFocus(fontScale)
        val previewFloor = min(PREVIEW_MIN, ws * 0.25f)
        // 20/12/2026: no fluxo novo a zona em repouso é o painel escolhido + a faixa de foco, e
        // abrir a doca ou um painel continua sem mudar a prévia.
        val restZone = if (fixedPreview) panelHeight(panelPreferred, totalHeight, fontScale) + focus else bottomZone(fontScale)
        // UI v2 (teste, T5 do AM): o painel abre por cima da timeline e o preview fica do mesmo tamanho.
        val targetZone = when (content) {
            SheetContent.Panel -> if (fixedPreview) restZone else INSPECTOR_PANEL + (panel - LAYER_PANEL) + focus
            SheetContent.Adding -> ADD_BAR + ADD_CONTENT + ADD_TIMELINE_VISIBLE
            else -> restZone
        }
        val automatic = max(previewFloor, ws - targetZone).coerceAtMost(ws)
        // 0.3.3 recursos: a altura arrastada na divisa (0 = automática).
        val chosen = if (preferred > 0f && preferred.isFinite()) {
            preferred.coerceIn(previewFloor, max(previewFloor, ws - ZONE_MIN)).coerceAtMost(ws)
        } else automatic
        // UI v2: o painel não encolhe a prévia AUTOMÁTICA; uma divisa arrastada para cima
        // ainda devolve o espaço (senão painel e doca ficavam espremidos em ~96 dp).
        val needsWholeZone = content == SheetContent.Dock || content == SheetContent.Panel ||
            content == SheetContent.Curve || content == SheetContent.Adding
        val preview = if (needsWholeZone) min(chosen, automatic) else chosen
        val zone = ws - preview

        fun stacked(body: Float): EditorMetrics {
            val sheet = body.coerceIn(0f, zone)
            return EditorMetrics(TOP_BAR, preview, STRIP, TRANSPORT, zone - sheet, sheet)
        }
        fun over(body: Float): EditorMetrics {
            // Ao menos a faixa de foco da timeline fica à vista (menos numa tela baixa).
            // 0.3.4 painéis: o teto é metade da zona (com 0,3 a faixa de foco da fonte grande cortava a linha).
            val sheet = min(body, max(0f, zone - min(focus, zone * 0.5f)))
            return EditorMetrics(TOP_BAR, preview, STRIP, TRANSPORT, zone, max(0f, sheet), overlay = true)
        }
        return when (content) {
            SheetContent.None -> stacked(0f)
            SheetContent.AddBar -> stacked(ADD_BAR)
            SheetContent.Hint -> stacked(SHEET_HANDLE + HINT_BODY)
            SheetContent.Batch -> stacked(SHEET_HANDLE + BATCH_BODY)
            // Omega adicionar: a mesma zona da barra (210 + 70); o conteúdo fica por cima da timeline.
            SheetContent.Adding -> stacked(ADD_BAR)
            // 20/12/2026: no fluxo novo a doca tem a altura do painel (a alça vale para os dois e
            // a troca doca ↔ ferramenta não pula); as ferramentas da camada escalam com ela.
            SheetContent.Dock -> over(if (fixedPreview) min(zone, panelMax(fontScale)) else min(dock(dockRows, fontScale), panel))
            // 0.3.4 painéis: o painel de propriedade ocupa a zona inteira até logo abaixo
            // da linha em foco (régua + linha + folga), também com a divisa no alto:
            // nada de 200 fixo com um vazio de timeline por cima.
            // 0.3.6: até [panelMax]; o que passa disso fica com a timeline.
            SheetContent.Panel, SheetContent.Curve -> over(min(zone, panelMax(fontScale)))
        }
    }

    /**
     * Layout largo A.01: SÓ em paisagem com largura ≥ 600. Tablet EM PÉ usa o
     * layout do celular (palco, transporte, timeline e doca empilhados): o
     * "≥ 900 mesmo em pé" mandava tablet grande para o largo, com a coluna da
     * direita só com a dica — "a UI inteira sumiu" no tablet (par do iOS).
     */
    fun isWide(width: Float, height: Float) = width >= 520f && width > height && height < 600f || width >= 900f && width > height

    fun wideTimeline(totalHeight: Float) = ((totalHeight - TOP_BAR - TRANSPORT - STRIP) * 0.34f).coerceIn(88f, 280f)

    fun wideSheetWidth(width: Float) = (width * 0.4f).coerceIn(240f, 460f)

    fun editIsWide(width: Float, height: Float) = width >= 600f && width > height

    fun floatingCurve(
        width: Float,
        height: Float,
        compositionZone: Float,
        wide: Boolean,
        inspectorWidth: Float,
    ): FloatingCurveMetrics {
        val margin = FLOATING_CURVE_MARGIN
        val timeline = wideTimeline(height)
        val belowWideTransport = wide && timeline - margin * 2f >= 180f
        val bottomInset = when {
            !wide || belowWideTransport -> 0f
            else -> timeline + TRANSPORT
        }
        val verticalSpace = when {
            belowWideTransport -> timeline
            wide -> height - TOP_BAR - bottomInset
            else -> compositionZone
        }
        val cardWidth = minOf(width * 0.62f, 440f, width - inspectorWidth - 2f * margin).coerceAtLeast(0f)
        val cardHeight = min(cardWidth * 0.64f, verticalSpace - 2f * margin).coerceAtLeast(0f)
        return FloatingCurveMetrics(cardWidth, cardHeight, bottomInset + margin)
    }
}
