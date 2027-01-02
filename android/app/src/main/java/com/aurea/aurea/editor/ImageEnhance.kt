package com.aurea.aurea.editor

import android.graphics.Bitmap
import androidx.annotation.StringRes
import androidx.compose.foundation.Image
import androidx.compose.foundation.background
import androidx.compose.foundation.gestures.awaitEachGesture
import androidx.compose.foundation.gestures.awaitFirstDown
import androidx.compose.foundation.gestures.calculateCentroid
import androidx.compose.foundation.gestures.calculatePan
import androidx.compose.foundation.gestures.calculateZoom
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.BoxWithConstraints
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.fillMaxHeight
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.height
import androidx.compose.foundation.layout.heightIn
import androidx.compose.foundation.layout.navigationBarsPadding
import androidx.compose.foundation.layout.offset
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.size
import androidx.compose.foundation.layout.statusBarsPadding
import androidx.compose.foundation.layout.width
import androidx.compose.foundation.layout.widthIn
import androidx.compose.material3.CircularProgressIndicator
import androidx.compose.material3.LinearProgressIndicator
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.runtime.CompositionLocalProvider
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableFloatStateOf
import androidx.compose.runtime.mutableIntStateOf
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.clipToBounds
import androidx.compose.ui.draw.drawWithContent
import androidx.compose.ui.geometry.Offset
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.graphics.FilterQuality
import androidx.compose.ui.graphics.asImageBitmap
import androidx.compose.ui.graphics.drawscope.clipRect
import androidx.compose.ui.graphics.graphicsLayer
import androidx.compose.ui.input.pointer.pointerInput
import androidx.compose.ui.input.pointer.positionChanged
import androidx.compose.ui.layout.ContentScale
import androidx.compose.ui.platform.LocalDensity
import androidx.compose.ui.platform.LocalLayoutDirection
import androidx.compose.ui.platform.testTag
import androidx.compose.ui.res.stringResource
import androidx.compose.ui.semantics.LiveRegionMode
import androidx.compose.ui.semantics.ProgressBarRangeInfo
import androidx.compose.ui.semantics.contentDescription
import androidx.compose.ui.semantics.heading
import androidx.compose.ui.semantics.liveRegion
import androidx.compose.ui.semantics.progressBarRangeInfo
import androidx.compose.ui.semantics.semantics
import androidx.compose.ui.semantics.setProgress
import androidx.compose.ui.semantics.stateDescription
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.text.style.TextAlign
import androidx.compose.ui.unit.IntOffset
import androidx.compose.ui.unit.LayoutDirection
import androidx.compose.ui.unit.dp
import androidx.compose.ui.window.Dialog
import androidx.compose.ui.window.DialogProperties
import com.aurea.aurea.R
import com.aurea.aurea.editor.panels.AmChoiceRow
import com.aurea.aurea.engine.AureaEngine
import com.aurea.aurea.ui.ds.AureaMin
import com.aurea.aurea.ui.ds.MinParam
import com.aurea.aurea.ui.ds.MinRuler
import com.aurea.aurea.ui.theme.AureaColors
import com.aurea.aurea.ui.theme.AureaType
import com.aurea.aurea.ui.theme.CupertinoGlyph
import com.aurea.aurea.ui.theme.CupertinoIcon
import com.aurea.aurea.ui.theme.tocavel
import java.nio.ByteBuffer
import kotlin.math.abs
import kotlin.math.roundToInt
import kotlinx.coroutines.CoroutineScope
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.Job
import kotlinx.coroutines.delay
import kotlinx.coroutines.launch
import kotlinx.coroutines.withContext

/** A foto escolhida e o projeto em que ela estava: o resultado só entra se nada mudou. */
internal data class ImageEnhanceTarget(val layer: Long, val project: Long, val composition: Long)

/**
 * AureaEnchance Image 1.0 (par de `ImageEnhanceView.swift`): a foto da camada restaurada
 * e ampliada pelo motor (`Engine::image_enhance_*`) em segundo plano. Abre já trabalhando
 * em 2x; a pessoa compara, regula a intensidade e aplica num único Desfazer.
 */
internal class ImageEnhanceState(
    private val engine: AureaEngine,
    private val scope: CoroutineScope,
    private val stillCurrent: (ImageEnhanceTarget) -> Boolean,
) {
    enum class Step { Working, Ready, Stopped, Applying }

    var target by mutableStateOf<ImageEnhanceTarget?>(null)
        private set
    var step by mutableStateOf(Step.Stopped)
        private set
    var scale by mutableIntStateOf(2)
        private set
    var progress by mutableFloatStateOf(0f)
        private set
    var amount by mutableFloatStateOf(100f)
    var before by mutableStateOf<Bitmap?>(null)
        private set
    var after by mutableStateOf<Bitmap?>(null)
        private set
    /** "1200 × 800 → 2400 × 1600"; vazio até o motor saber. */
    var sizes by mutableStateOf("")
        private set
    @get:StringRes var error by mutableStateOf<Int?>(null)
        private set
    private var job: Job? = null

    fun open(layer: ImageEnhanceTarget) {
        if (target != null) return
        target = layer
        scale = 2
        amount = 100f
        before = null
        run(2)
    }

    fun changeScale(value: Int) {
        if (step == Step.Applying || (value == scale && step != Step.Stopped)) return
        run(value)
    }

    fun retry() { if (step == Step.Stopped) run(scale) }

    fun cancel() { if (step == Step.Working) engine.imageEnhanceCancel() }

    fun close() {
        if (step == Step.Applying) return
        job?.cancel()
        job = null
        engine.imageEnhanceDiscard()
        target = null
        before = null
        after = null
        sizes = ""
        error = null
        step = Step.Stopped
    }

    private fun run(value: Int) {
        val source = target ?: return
        job?.cancel()
        scale = value
        step = Step.Working
        progress = 0f
        after = null
        sizes = ""
        error = null
        job = scope.launch {
            // Um por vez no motor: o anterior termina o bloco em que está e sai.
            engine.imageEnhanceCancel()
            while (engine.imageEnhanceStatus()[0] == RUNNING) delay(40)
            val code = withContext(Dispatchers.Default) { engine.imageEnhanceStart(source.layer, value) }
            if (code != 0) { stop(code.toLong() and 0xffff); return@launch }
            while (true) {
                val s = engine.imageEnhanceStatus()
                progress = (s[2] / 1000f).coerceIn(0f, 1f)
                if (before == null && s[5] > 0) before = preview(false)
                when (s[0]) {
                    RUNNING -> delay(120)
                    READY -> {
                        // As duas do tamanho do resultado: deslizam uma sobre a outra sem salto.
                        val a = preview(false)
                        val b = preview(true)
                        if (a == null || b == null) { engine.imageEnhanceDiscard(); stop(OUT_OF_MEMORY); return@launch }
                        before = a
                        after = b
                        sizes = "${s[5]} × ${s[6]} → ${s[7]} × ${s[8]}"
                        step = Step.Ready
                        return@launch
                    }
                    CANCELLED -> { step = Step.Stopped; return@launch }
                    else -> { stop(s[1] and 0xffff); return@launch }
                }
            }
        }
    }

    private fun stop(code: Long) {
        error = if (code == OUT_OF_MEMORY) R.string.image_enhance_error_memory else R.string.image_enhance_error
        step = Step.Stopped
    }

    private suspend fun preview(enhanced: Boolean): Bitmap? = withContext(Dispatchers.Default) {
        try {
            val size = IntArray(2)
            val rgba = engine.imageEnhancePreview(enhanced, PREVIEW_SIDE, size) ?: return@withContext null
            if (size[0] <= 0 || size[1] <= 0 || rgba.size < size[0] * size[1] * 4) return@withContext null
            Bitmap.createBitmap(size[0], size[1], Bitmap.Config.ARGB_8888).apply { copyPixelsFromBuffer(ByteBuffer.wrap(rgba)) }
        } catch (_: OutOfMemoryError) { null }
    }

    fun apply(onDone: () -> Unit) {
        val source = target ?: return
        if (step != Step.Ready) return
        step = Step.Applying
        error = null
        job = scope.launch {
            val code = if (stillCurrent(source)) withContext(Dispatchers.Default) { engine.imageEnhanceApply(amount / 100f) } else 1
            step = Step.Ready
            if (code == 0) { close(); onDone() } else error = R.string.image_enhance_error_apply
        }
    }

    private companion object {
        const val RUNNING = 1L
        const val READY = 2L
        const val CANCELLED = 4L
        const val PREVIEW_SIDE = 2560
        /** `Errc::OutOfMemory` (core/Result.hpp). */
        const val OUT_OF_MEMORY = 8L
    }
}

@Composable
internal fun ImageEnhanceScreen(state: ImageEnhanceState, onDone: () -> Unit) {
    if (state.target == null) return
    Dialog(
        onDismissRequest = state::close,
        properties = DialogProperties(usePlatformDefaultWidth = false, dismissOnClickOutside = false, decorFitsSystemWindows = false),
    ) {
        AureaMin(on = true) {
            Column(
                Modifier.fillMaxSize().background(AureaColors.AddPanel).statusBarsPadding().navigationBarsPadding().testTag("imageEnhance.screen"),
                horizontalAlignment = Alignment.CenterHorizontally,
            ) {
                val busy = state.step == ImageEnhanceState.Step.Applying
                Row(Modifier.fillMaxWidth().height(48.dp), verticalAlignment = Alignment.CenterVertically) {
                    val close = stringResource(R.string.common_close)
                    Box(
                        Modifier.size(48.dp).testTag("imageEnhance.close").semantics { contentDescription = close }
                            .tocavel(enabled = !busy, onClick = state::close),
                        contentAlignment = Alignment.Center,
                    ) { CupertinoIcon(CupertinoGlyph.Xmark, 18.dp, AureaColors.Text) }
                    Text(
                        stringResource(R.string.image_enhance_title), Modifier.weight(1f).semantics { heading() },
                        style = AureaType.of(16f, FontWeight.W600), maxLines = 1,
                    )
                    if (busy) CircularProgressIndicator(Modifier.padding(end = 16.dp).size(20.dp), color = AureaColors.Accent, strokeWidth = 2.dp)
                    else if (state.step == ImageEnhanceState.Step.Ready) {
                        WordButton(R.string.image_enhance_apply, "imageEnhance.apply", AureaColors.Accent) { state.apply(onDone) }
                    }
                }
                Comparison(state, Modifier.weight(1f).fillMaxWidth())
                Column(Modifier.widthIn(max = 560.dp).fillMaxWidth().padding(vertical = 6.dp)) {
                    Progress(state)
                    AmChoiceRow(
                        stringResource(R.string.image_enhance_scale), listOf("2x", "4x"), if (state.scale == 4) 1 else 0, "imageEnhance.scale",
                        enabled = !busy,
                    ) { state.changeScale(if (it == 1) 4 else 2) }
                    val label = stringResource(R.string.image_enhance_amount)
                    val ready = state.step == ImageEnhanceState.Step.Ready
                    MinParam(label = label, value = percent(state.amount), enabled = ready) { ruler ->
                        MinRuler(
                            label = label, value = state.amount, unitsPerDp = 0.35f, min = 0f, max = 100f, decimals = 0, format = ::percent,
                            onStart = {}, onValue = { state.amount = it }, onEnd = {}, modifier = ruler.testTag("imageEnhance.amount"), enabled = ready,
                        )
                    }
                }
            }
        }
    }
}

private fun percent(v: Float): String = "${v.roundToInt()}%"

/** Uma linha só: o andamento com Cancelar, o tamanho de saída, ou o motivo de ter parado com Tentar de novo. */
@Composable
private fun Progress(state: ImageEnhanceState) {
    Row(
        Modifier.fillMaxWidth().heightIn(min = 44.dp).padding(start = 14.dp),
        verticalAlignment = Alignment.CenterVertically, horizontalArrangement = Arrangement.spacedBy(10.dp),
    ) {
        when (state.step) {
            ImageEnhanceState.Step.Working -> {
                val doing = stringResource(R.string.image_enhance_working)
                val done = percent(state.progress * 100f)
                LinearProgressIndicator(
                    progress = { state.progress }, color = AureaColors.Accent, trackColor = AureaColors.Chip,
                    modifier = Modifier.weight(1f).testTag("imageEnhance.progress").semantics { contentDescription = doing; stateDescription = done },
                )
                Text(done, style = AureaType.of(13f, FontWeight.W600))
                WordButton(R.string.common_cancel, "imageEnhance.cancel", AureaColors.Text, onClick = state::cancel)
            }
            ImageEnhanceState.Step.Stopped -> {
                Text(
                    stringResource(state.error ?: R.string.image_enhance_cancelled), Modifier.weight(1f).semantics { liveRegion = LiveRegionMode.Polite },
                    style = AureaType.of(13f, color = if (state.error != null) AureaColors.Warning else AureaColors.Muted),
                )
                WordButton(R.string.image_enhance_start, "imageEnhance.start", AureaColors.Accent, onClick = state::retry)
            }
            else -> Text(
                state.error?.let { stringResource(it) } ?: state.sizes,
                Modifier.weight(1f).padding(end = 14.dp).testTag("imageEnhance.size").semantics { liveRegion = LiveRegionMode.Polite },
                style = AureaType.of(13f, color = if (state.error != null) AureaColors.Warning else AureaColors.Muted),
            )
        }
    }
}

@Composable
private fun WordButton(@StringRes label: Int, tag: String, color: Color, onClick: () -> Unit) {
    Box(
        Modifier.heightIn(min = 48.dp).testTag(tag).tocavel(onClick = onClick).padding(horizontal = 16.dp),
        contentAlignment = Alignment.Center,
    ) { Text(stringResource(label), style = AureaType.of(15f, FontWeight.W600, color = color), maxLines = 1) }
}

/**
 * Antes à esquerda do traço, depois à direita. Um dedo move o traço; com zoom, um dedo longe
 * dele move a foto. Dois dedos ampliam. Toque duplo alterna entre a foto inteira e 4 vezes.
 */
@Composable
private fun Comparison(state: ImageEnhanceState, modifier: Modifier) {
    var split by remember { mutableFloatStateOf(0.5f) }
    var zoom by remember { mutableFloatStateOf(1f) }
    var pan by remember { mutableStateOf(Offset.Zero) }
    val before = state.before
    val after = state.after
    val what = stringResource(R.string.image_enhance_compare)
    // Antes e depois têm lado fixo: a tela não espelha em árabe.
    CompositionLocalProvider(LocalLayoutDirection provides LayoutDirection.Ltr) {
        BoxWithConstraints(
            modifier.clipToBounds().background(Color.Black).testTag("imageEnhance.compare")
                .semantics {
                    contentDescription = what
                    if (after != null) {
                        stateDescription = percent(split * 100f)
                        progressBarRangeInfo = ProgressBarRangeInfo(split, 0f..1f)
                        setProgress { split = it.coerceIn(0f, 1f); true }
                    }
                }
                .pointerInput(before != null, after != null) {
                    if (before == null) return@pointerInput
                    val grab = 28.dp.toPx()
                    var lastTap = 0L
                    var lastAt = Offset.Zero
                    fun hold(next: Offset, z: Float): Offset {
                        val x = size.width * (z - 1f) / 2f
                        val y = size.height * (z - 1f) / 2f
                        return Offset(next.x.coerceIn(-x, x), next.y.coerceIn(-y, y))
                    }
                    awaitEachGesture {
                        val down = awaitFirstDown()
                        val divider = after != null && (zoom <= 1.01f || abs(down.position.x - split * size.width) < grab)
                        var moved = 0f
                        var pinched = false
                        while (true) {
                            val event = awaitPointerEvent()
                            val fingers = event.changes.count { it.pressed }
                            if (fingers == 0) break
                            if (fingers >= 2) {
                                pinched = true
                                val next = (zoom * event.calculateZoom()).coerceIn(1f, 12f)
                                val center = event.calculateCentroid() - Offset(size.width / 2f, size.height / 2f)
                                // O ponto entre os dedos fica parado enquanto a foto cresce.
                                pan = hold(center - (center - pan) * (next / zoom) + event.calculatePan(), next)
                                zoom = next
                            } else if (!pinched) {
                                val step = event.calculatePan()
                                moved += step.getDistance()
                                if (divider) { if (moved > 4f) split = (event.changes.first { it.pressed }.position.x / size.width).coerceIn(0f, 1f) }
                                else if (zoom > 1f) pan = hold(pan + step, zoom)
                            }
                            event.changes.forEach { if (it.positionChanged()) it.consume() }
                        }
                        if (!pinched && moved < 12f) {
                            if (down.uptimeMillis - lastTap < 320 && (down.position - lastAt).getDistance() < 48.dp.toPx()) {
                                if (zoom > 1.01f) { zoom = 1f; pan = Offset.Zero }
                                else { zoom = 4f; pan = hold((Offset(size.width / 2f, size.height / 2f) - down.position) * 3f, 4f) }
                                lastTap = 0L
                            } else { lastTap = down.uptimeMillis; lastAt = down.position }
                        }
                    }
                },
            contentAlignment = Alignment.Center,
        ) {
            val width = with(LocalDensity.current) { maxWidth.toPx() }
            val view = Modifier.fillMaxSize().graphicsLayer { scaleX = zoom; scaleY = zoom; translationX = pan.x; translationY = pan.y }
            if (before == null) {
                if (state.step == ImageEnhanceState.Step.Working) CircularProgressIndicator(Modifier.size(28.dp), color = AureaColors.Accent)
                return@BoxWithConstraints
            }
            Image(remember(before) { before.asImageBitmap() }, null, view, contentScale = ContentScale.Fit, filterQuality = FilterQuality.Medium)
            if (after == null) return@BoxWithConstraints
            Box(Modifier.fillMaxSize().drawWithContent { clipRect(left = size.width * split) { this@drawWithContent.drawContent() } }) {
                Image(remember(after) { after.asImageBitmap() }, null, view, contentScale = ContentScale.Fit,
                    alpha = (state.amount / 100f).coerceIn(0f, 1f), filterQuality = FilterQuality.Medium)
            }
            Box(Modifier.align(Alignment.CenterStart).offset { IntOffset((width * split).roundToInt() - 1.dp.roundToPx(), 0) }
                .width(2.dp).fillMaxHeight().background(Color.White))
            Side(R.string.fx_browser_before, Modifier.align(Alignment.TopStart))
            Side(R.string.fx_browser_after, Modifier.align(Alignment.TopEnd))
        }
    }
}

@Composable
private fun Side(@StringRes label: Int, modifier: Modifier) {
    Text(
        stringResource(label), modifier.padding(10.dp).background(Color.Black.copy(alpha = 0.5f)).padding(horizontal = 6.dp, vertical = 2.dp),
        style = AureaType.of(12f, FontWeight.W600, color = Color.White), textAlign = TextAlign.Center,
    )
}
