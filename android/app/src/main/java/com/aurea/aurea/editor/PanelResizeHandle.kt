package com.aurea.aurea.editor

import androidx.compose.foundation.background
import androidx.compose.foundation.gestures.awaitEachGesture
import androidx.compose.foundation.gestures.awaitFirstDown
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.BoxScope
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.height
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.size
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.runtime.Composable
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.clip
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.input.pointer.PointerEventPass
import androidx.compose.ui.input.pointer.pointerInput
import androidx.compose.ui.platform.testTag
import androidx.compose.ui.res.stringResource
import androidx.compose.ui.semantics.ProgressBarRangeInfo
import androidx.compose.ui.semantics.contentDescription
import androidx.compose.ui.semantics.progressBarRangeInfo
import androidx.compose.ui.semantics.semantics
import androidx.compose.ui.semantics.setProgress
import androidx.compose.ui.semantics.stateDescription
import androidx.compose.ui.unit.dp
import com.aurea.aurea.R
import kotlin.math.abs
import kotlin.math.hypot
import kotlin.math.roundToInt

/**
 * 20/12/2026 (pedido dos usuários, aprovado pelo dono): a alça do painel de baixo. Arrastar a
 * borda de cima do painel (doca da camada ou painel de ferramenta) deixa ele mais baixo ou mais
 * alto, entre [min] e [max]; a prévia fica com o resto (EditorLayout.panelHeight). Par do iOS:
 * `PanelResizeHandle` em EditorView.swift.
 */
internal class PanelResize(
    /** A altura do painel agora (dp). */
    val height: Float,
    val min: Float,
    val max: Float,
    /** Nova altura (dp), durante o arrasto. */
    val set: (Float) -> Unit,
    /** O arrasto acabou: guardar no aparelho. */
    val commit: () -> Unit,
)

/**
 * O arrasto da alça: começa na faixa de cima do painel ([EditorLayout.PANEL_HANDLE_TOUCH]) e só
 * fica com o gesto quando ele é vertical. Toques e arrastos de lado continuam com o conteúdo
 * (os controles do topo do painel não perdem o toque); o arrasto que a alça pegou é consumido,
 * e por isso não fecha o painel nem mexe nos controles por baixo.
 */
internal fun Modifier.panelResizeDrag(resize: () -> PanelResize?): Modifier =
    pointerInput(Unit) {
        awaitEachGesture {
            val down = awaitFirstDown(requireUnconsumed = false, pass = PointerEventPass.Initial)
            if (down.position.y > EditorLayout.PANEL_HANDLE_TOUCH * density) return@awaitEachGesture
            val r = resize() ?: return@awaitEachGesture
            var dx = 0f
            var dy = 0f
            val from = r.height
            var dragging = false
            while (true) {
                val ev = awaitPointerEvent(PointerEventPass.Initial)
                val ch = ev.changes.firstOrNull { it.id == down.id }
                if (ch == null || !ch.pressed) {
                    if (dragging) { ch?.consume(); r.commit() }
                    break
                }
                dx += ch.position.x - ch.previousPosition.x
                dy += ch.position.y - ch.previousPosition.y
                if (!dragging) {
                    if (hypot(dx, dy) <= viewConfiguration.touchSlop) continue
                    if (abs(dy) <= abs(dx)) break
                    dragging = true
                }
                ch.consume()
                // Subir o dedo levanta a borda: o painel cresce.
                r.set((from - dy / density).coerceIn(r.min, r.max))
            }
        }
    }

/**
 * O tracinho no topo do painel (48 × 4, como o da barra de reprodução). Para o TalkBack é um
 * controle ajustável: deslizar para cima/baixo muda a altura em [EditorLayout.PANEL_STEP].
 */
@Composable
internal fun BoxScope.PanelResizeGrabber(resize: PanelResize) {
    val label = stringResource(R.string.editor_painel_altura)
    val hint = stringResource(R.string.editor_painel_altura_dica)
    Box(
        Modifier
            .align(Alignment.TopCenter)
            .fillMaxWidth(0.4f)
            .height(EditorLayout.PANEL_HANDLE_TOUCH.dp)
            .testTag("editor.panelHandle")
            .semantics {
                contentDescription = "$label. $hint"
                stateDescription = "${resize.height.roundToInt()} dp"
                progressBarRangeInfo = ProgressBarRangeInfo(resize.height, resize.min..resize.max, 0)
                setProgress { value ->
                    // O TalkBack pede passos pequenos: arredonda para o passo da alça.
                    val step = if (value >= resize.height) EditorLayout.PANEL_STEP else -EditorLayout.PANEL_STEP
                    resize.set((resize.height + step).coerceIn(resize.min, resize.max))
                    resize.commit()
                    true
                }
            },
    ) {
        Box(
            Modifier.align(Alignment.TopCenter).padding(top = 3.dp).size(48.dp, 4.dp)
                .clip(RoundedCornerShape(2.dp)).background(Color.White.copy(alpha = 0.5f)),
        )
    }
}
