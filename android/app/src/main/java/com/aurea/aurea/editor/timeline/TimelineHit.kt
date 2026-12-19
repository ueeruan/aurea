package com.aurea.aurea.editor.timeline

import kotlin.math.abs
import kotlin.math.max
import kotlin.math.min

/** O que o dedo pegou. */
internal enum class HitKind {
    NONE, RULER, HEADER_EYE, HEADER, KEYFRAME, TRIM_START, TRIM_END, ARROW_PREV, ARROW_NEXT, CAP_BACK, BODY,
    /** Omega (área 03, P1-3): a zona de 100 × 38 dp do tempo atual, por cima da régua. */
    CURRENT_TIME,
}

/** Símbolos do cabeçalho da camada ([TimelineMetrics.switch3dLeft]). */
internal enum class HeaderSwitch {
    THREE_D, MOTION_BLUR;

    companion object {
        /** O símbolo sob o dedo em [x] (null = olho, miniatura ou fora do cabeçalho). */
        fun at(m: TimelineMetrics, x: Float): HeaderSwitch? = when {
            !m.am || x < m.switch3dLeft || x >= m.headerColumn -> null
            x < m.switchBlurLeft -> THREE_D
            else -> MOTION_BLUR
        }
    }
}

/** Omega (área 03, P1-3): o dedo está na zona do tempo atual (centrada no cabeçote)? */
internal fun omegaCurrentTimeHit(m: TimelineMetrics, x: Float, y: Float, centerX: Float): Boolean =
    m.referenceTrial && y >= m.omegaTimeTouchTop && y <= m.omegaTimeTouchBottom &&
        kotlin.math.abs(x - centerX) <= m.omegaTimeTouchHalf

/**
 * Hit-test de UMA linha, com a mesma geometria do pintor. Prioridade (spec
 * 03 §5.1): calha > losango > alça de trim > tampa ‹ / setas ‹ › > corpo > vazio.
 *
 * Pura: recebe tudo em px (coordenadas da timeline; `y` relativo ao topo da
 * linha) e devolve o tipo; o índice do losango vai em `out[0]` (−1 se nenhum).
 */
internal object RowHit {

    /** Onde o conteúdo da barra começa: gruda depois da coluna das pílulas quando a ponta está escondida. */
    fun contentLeft(m: TimelineMetrics, x0: Float, x1: Float): Float =
        max(x0, m.headerColumn) + if (x1 - x0 < m.narrowBar) m.padLNarrow else m.padL

    /** Onde o conteúdo termina: a seta › fica à vista mesmo com a barra passando da borda (print t2). */
    fun contentRight(m: TimelineMetrics, x0: Float, x1: Float, width: Float): Float =
        min(x1, width) - if (x1 - x0 < m.narrowBar) m.padRNarrow else m.padR

    /** "O que não se vê não se apara": ponta embaixo da coluna das pílulas não tem alça. */
    fun startHandleVisible(m: TimelineMetrics, x0: Float): Boolean = x0 >= m.headerColumn

    fun endHandleVisible(x1: Float, width: Float): Boolean = x1 <= width

    /** A tampa fica antes da borda temporal real; o scroll nunca a prende ao cabeçalho. */
    fun capLeft(m: TimelineMetrics, x0: Float): Float = x0 - m.capWidth

    /** Onde a seta › começa; a ‹ fica logo antes dela (as duas juntas na ponta direita). */
    fun nextArrowLeft(m: TimelineMetrics, x0: Float, x1: Float, width: Float): Float =
        contentRight(m, x0, x1, width) - m.arrowSlot

    fun hit(
        m: TimelineMetrics,
        x: Float,
        y: Float,
        width: Float,
        x0: Float,
        x1: Float,
        handles: Boolean,
        compact: Boolean,
        keysEnabled: Boolean,
        instants: IntArray,
        view: Double,
        pxPerFrame: Float,
        centerX: Float,
        out: IntArray,
        canEditKey: (Int) -> Boolean = { true },
    ): HitKind {
        out[0] = -1
        if (y < 0f || y >= m.row) return HitKind.NONE
        // Pílula: o olho no começo (esconde/mostra); o resto é a miniatura do
        // tipo (tocar abre/fecha as trilhas, segurar trava/reordena).
        if (x < m.headerColumn) return if (x < m.eyeHitRight) HitKind.HEADER_EYE else HitKind.HEADER

        // O alvo de um losango editável conserva a folga junto às alças. O
        // centro ainda tem prioridade sobre a tampa e as setas do modo antigo.
        var key = -1
        var keyDistance = m.keyHitHalf
        val keyCy = if (compact) m.diamondCyCompact else m.diamondCyNormal
        if (keysEnabled && abs(y - keyCy) <= m.keyTouchHalf && instants.isNotEmpty()) {
            val left = TimeAxis.frameAt(x - m.keyHitHalf, view, pxPerFrame, centerX)
            val right = TimeAxis.frameAt(x + m.keyHitHalf, view, pxPerFrame, centerX)
            val first = Keyframes.nearestIndex(instants, left)
            val last = Keyframes.nearestIndex(instants, right)
            for (i in first..last) {
                val dx = abs(TimeAxis.xOf(instants[i].toDouble(), view, pxPerFrame, centerX) - x)
                if (dx <= keyDistance && (key < 0 || dx < keyDistance) && canEditKey(i)) {
                    key = i
                    keyDistance = dx
                }
            }
        }

        // A alça curta ocupa só a sua metade do clipe e segue ativa ao lado
        // dos losangos, dentro da área reservada à borda.
        val overBar = y < m.bodyHitBottom
        val mid = (x0 + x1) / 2f
        val inStart = handles && overBar && startHandleVisible(m, x0) &&
            x >= x0 - m.trimInsetStart - m.trimTouchOut &&
            x < min(x0 - m.trimInsetStart + m.trimWidth, mid)
        val inEnd = handles && overBar && endHandleVisible(x1, width) &&
            x > max(x1 - ClipGeometry.trimPaintEndInset(x1 - x0, m.trimWidth), mid) &&
            x <= x1 - m.trimInsetEnd + m.trimWidth + m.trimTouchOut

        if (key >= 0 && (keyDistance <= m.keyTouchHalf || inStart || inEnd)) {
            out[0] = key
            return HitKind.KEYFRAME
        }
        if (inStart) return HitKind.TRIM_START
        if (inEnd) return HitKind.TRIM_END
        if (!m.referenceTrial && compact && overBar && x >= capLeft(m, x0) && x < x0) return HitKind.CAP_BACK
        if (!m.referenceTrial && overBar && x >= x0 && x <= x1 && compact) {
            // Redesenho 2026-09-29: a tampa branca "‹" na ponta esquerda
            // volta (sai da seção); as setas de trocar de camada ‹ › moram
            // juntas na ponta direita (não disputam com a tampa).
            val next = nextArrowLeft(m, x0, x1, width)
            val prev = next - m.arrowSlot
            if (prev >= max(x0, m.headerColumn)) {
                if (x >= next && x <= next + m.arrowSlot + m.arrowTouchPad) return HitKind.ARROW_NEXT
                if (x >= prev - m.arrowTouchPad && x < next) return HitKind.ARROW_PREV
            }
        }
        if (key >= 0) {
            out[0] = key
            return HitKind.KEYFRAME
        }
        if (overBar && x >= x0 && x <= x1) return HitKind.BODY
        return HitKind.NONE
    }
}
