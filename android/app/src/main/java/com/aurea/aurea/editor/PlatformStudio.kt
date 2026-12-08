package com.aurea.aurea.editor

import androidx.compose.runtime.Composable
import androidx.compose.runtime.getValue
import androidx.compose.runtime.setValue
import androidx.compose.ui.Modifier
import com.aurea.aurea.engine.LayerRow
import com.aurea.aurea.state.EditorStore

/** As peças da Edição, prontas para a plataforma arrumar na tela. */
internal class StudioSlots(
    val layer: LayerRow?,
    /** O painel da direita tem o que mostrar (painel da camada ou edição de texto). */
    val panelOpen: Boolean,
    val texting: Boolean,
    val topBar: @Composable () -> Unit,
    val textBar: @Composable () -> Unit,
    val preview: @Composable (Modifier) -> Unit,
    val playBar: @Composable () -> Unit,
    val levels: @Composable () -> Unit,
    val timeline: @Composable (Modifier) -> Unit,
    val panelBar: @Composable () -> Unit,
    val panel: @Composable (Modifier) -> Unit,
    /** As ferramentas da camada (ou da seleção), em pé. */
    val tools: @Composable (Modifier) -> Unit,
)

/**
 * Pontos de troca da Edição para o Aurea PC (desktop/src/main/kotlin/replace/PcStudio.kt).
 * No celular e no tablet fica tudo nulo e a tela é a de sempre.
 */
internal object PlatformStudio {
    /** O arranjo de computador: as mesmas peças, com a timeline na largura toda. */
    var layout: (@Composable (EditorStore, EditorUi, StudioSlots) -> Unit)? = null

    /** A dica do mouse de um botão (nome e atalho), pela `testTag` dele. */
    var tip: (@Composable (tag: String, label: String, content: @Composable () -> Unit) -> Unit)? = null

    /** Menu do botão direito numa camada, na posição do ponteiro (px da timeline). */
    var clipMenu: (@Composable (EditorStore, Long, onDismiss: () -> Unit) -> Unit)? = null

    /** Duplo clique numa camada. */
    var onOpen: ((EditorStore, LayerRow) -> Unit)? = null

    /** Chamado quando a tela de edição acabou de registrar o "voltar" dela. */
    var onShell: (() -> Unit)? = null

    /** A altura das faixas no computador, em dp: baixa quando o projeto tem muitas camadas. */
    var rowHeight: ((EditorStore) -> Float)? = null

    /** O cabeçalho da faixa no computador: o olho e o número (V1, A1), com o menu do botão direito. */
    var trackHead: (@Composable (EditorStore, StudioRow, name: String, height: androidx.compose.ui.unit.Dp, tint: androidx.compose.ui.graphics.Color) -> Unit)? = null

    /** O vão escolhido entre dois clipes (só no computador). */
    var gap by androidx.compose.runtime.mutableStateOf<StudioGap?>(null)

    /** O vídeo pronto na tela final do computador. */
    var resultVideo: (@Composable (android.net.Uri, Modifier) -> Unit)? = null

    /** Exportação pronta no computador: o texto do botão e como mostrar o arquivo na pasta. */
    var reveal: Pair<Int, (android.net.Uri) -> Unit>? = null

    val desktop: Boolean get() = layout != null
}

@Composable
internal fun StudioTip(tag: String, label: String, content: @Composable () -> Unit) {
    val tip = PlatformStudio.tip
    if (tip == null) content() else tip(tag, label, content)
}
