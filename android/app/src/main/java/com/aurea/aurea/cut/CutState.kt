package com.aurea.aurea.cut

import androidx.compose.foundation.lazy.LazyListState
import androidx.compose.runtime.Stable
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableFloatStateOf
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.setValue
import com.aurea.aurea.state.EditorStore

/** O que ocupa a parte de baixo no lugar da barra de ferramentas. */
internal sealed interface CutPanel {
    /** [layer] != null = trocar a mídia desse clipe. */
    data class Media(val overlay: Boolean, val replace: Long? = null) : CutPanel
    data object Audio : CutPanel
    data object Voice : CutPanel
    data class Text(val tab: Int) : CutPanel
    data object Stickers : CutPanel
    data object Captions : CutPanel
    data object Ratio : CutPanel
    data object Background : CutPanel
    data object Project : CutPanel
    data object Speed : CutPanel
    data object Volume : CutPanel
    data object Animation : CutPanel
    data object Mask : CutPanel
    data object Transform : CutPanel
    data object Blend : CutPanel
    data object ShapeColor : CutPanel
    /** Catálogo; [clip] = o efeito entra no clipe escolhido, senão numa camada de efeito sobre o vídeo. */
    data class Effects(val clip: Boolean, val sound: Boolean = false) : CutPanel
    /** Os controles de um efeito que já está na camada escolhida; [title] troca o nome dele. [idle] = a marca de desfazer
     *  de logo depois de criado, para o efeito que sozinho não faz nada (recorte): sair sem mexer tira ele. */
    data class EffectControls(val effectId: Int, val title: Int = 0, val idle: Long = -1L) : CutPanel
    data class Filters(val clip: Boolean) : CutPanel
    data class Adjust(val clip: Boolean) : CutPanel
    data class Transition(val outgoing: Long, val incoming: Long) : CutPanel
}

/** Só estado de tela: nada aqui vai para o projeto. */
@Stable
internal class CutState {
    var panel by mutableStateOf<CutPanel?>(null)
        private set
    private val back = ArrayDeque<CutPanel>()

    var fullscreen by mutableStateOf(false)

    /** A rolagem da barra de ferramentas e o clipe a que ela pertence. */
    val dock = LazyListState()
    var dockOf: Long? = null

    // --- Linha do tempo ---------------------------------------------------------
    /** Pontos por segundo: não muda com o fps do projeto. */
    var zoom by mutableFloatStateOf(64f)
    /** A vista presa num quadro enquanto a pessoa apara ou arrasta (NaN = segue o cabeçote). */
    var hold by mutableFloatStateOf(Float.NaN)
    var scrollY by mutableFloatStateOf(0f)

    // --- Prévia -----------------------------------------------------------------
    /** Guias de centro acesas durante o arrasto (px da composição; NaN = apagada). */
    var guideX by mutableFloatStateOf(Float.NaN)
    var guideY by mutableFloatStateOf(Float.NaN)

    fun open(next: CutPanel) { back.clear(); panel = next }
    /** Abre por cima do painel atual: o ✓ volta para ele. */
    fun push(next: CutPanel) { panel?.let(back::addLast); panel = next }
    fun close() { panel = back.removeLastOrNull() }
    fun closeAll() { back.clear(); panel = null }
}

/** Fecha o painel e o que ele tinha aberto no motor (texto em edição, máscara em edição). */
internal fun leavePanel(store: EditorStore, state: CutState) {
    when (state.panel) {
        is CutPanel.Text -> store.closeTextEdit()
        CutPanel.Mask -> store.maskEdit = null
        else -> Unit
    }
    state.close()
}

/** O Voltar do aparelho fecha uma coisa por vez; false = não havia nada do AUREACUT aberto. */
internal fun cutBack(store: EditorStore, state: CutState): Boolean {
    when {
        state.panel != null -> leavePanel(store, state)
        state.fullscreen -> state.fullscreen = false
        else -> return false
    }
    return true
}

/** O painel que o agente (AureaMCP) pediu para mostrar; false = não é um destes. */
internal fun openCutPanel(store: EditorStore, state: CutState, name: String): Boolean {
    store.pause()
    val clip = store.primary != null
    state.open(when (name) {
        "media" -> CutPanel.Media(overlay = false)
        "captions" -> CutPanel.Captions
        "effects" -> CutPanel.Effects(clip)
        "audio" -> CutPanel.Audio
        "text" -> if (store.textDetail != null) CutPanel.Text(2) else return false
        else -> return false
    })
    return true
}
