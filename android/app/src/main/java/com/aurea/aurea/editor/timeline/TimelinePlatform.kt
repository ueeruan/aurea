package com.aurea.aurea.editor.timeline

import androidx.compose.runtime.getValue
import androidx.compose.runtime.setValue

/**
 * Diferenças de entrada por plataforma na timeline. No celular e no tablet
 * (toque) tudo fica falso: arrastar o clipe rola/varre, e mover pede segurar.
 * O Aurea PC liga [mouseDragMovesClips]: com o MOUSE, arrastar o corpo do
 * clipe já o move, como nos editores de computador (o toque não muda).
 */
object TimelinePlatform {
    /** As ferramentas de corte do computador; no celular fica sempre [CutTool.Select]. */
    enum class CutTool { Select, Ripple, Roll, Razor, Slip, Slide, Stretch, Track }
    var tool by androidx.compose.runtime.mutableStateOf(CutTool.Select)

    /** O quadro embaixo de um x (px) da timeline da Edição, para soltar mídia no ponto certo. */
    @Volatile var frameAt: ((Float) -> Int)? = null

    /** A camada da frente da faixa embaixo de um y (px) da timeline; 0 = fora das faixas. */
    @Volatile var rowAt: ((Float) -> Long)? = null

    @Volatile var mouseDragMovesClips: Boolean = false

    /**
     * Tempo ancorado no INÍCIO, como no After Effects (Aurea PC): o 0 fica à
     * esquerda, a vista rola por conta própria e o cabeçote anda pela régua.
     * Falso (celular e tablet): o cabeçote fixo no meio e o conteúdo corre.
     */
    @Volatile var anchorAtStart: Boolean = false

    /** O cursor de esticar do computador (nulo no celular). */
    @Volatile var resizeCursor: androidx.compose.ui.input.pointer.PointerIcon? = null
}
