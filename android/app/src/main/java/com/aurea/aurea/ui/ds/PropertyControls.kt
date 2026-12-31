package com.aurea.aurea.ui.ds

import androidx.compose.ui.text.style.TextDirection
import com.aurea.aurea.engine.ExpressionLook
import androidx.compose.animation.core.animateDpAsState
import androidx.compose.animation.core.tween
import androidx.compose.foundation.Canvas
import androidx.compose.foundation.background
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.BoxWithConstraints
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.ExperimentalLayoutApi
import androidx.compose.foundation.layout.FlowRow
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.RowScope
import androidx.compose.foundation.layout.Spacer
import androidx.compose.foundation.layout.fillMaxHeight
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.height
import androidx.compose.foundation.layout.offset
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.size
import androidx.compose.foundation.layout.width
import androidx.compose.ui.layout.boundsInRoot
import androidx.compose.ui.layout.onGloballyPositioned
import androidx.compose.foundation.shape.CircleShape
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.foundation.text.BasicText
import androidx.compose.foundation.text.TextAutoSize
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.runtime.CompositionLocalProvider
import androidx.compose.runtime.DisposableEffect
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableFloatStateOf
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.rememberUpdatedState
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.hapticfeedback.HapticFeedbackType
import androidx.compose.ui.platform.LocalHapticFeedback
import androidx.compose.ui.platform.LocalLayoutDirection
import androidx.compose.ui.platform.testTag
import androidx.compose.ui.semantics.*
import androidx.compose.ui.Modifier
import androidx.compose.ui.composed
import androidx.compose.ui.draw.alpha
import androidx.compose.ui.draw.clip
import androidx.compose.ui.draw.shadow
import androidx.compose.ui.geometry.CornerRadius
import androidx.compose.ui.geometry.Offset
import androidx.compose.ui.geometry.Size
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.graphics.Path
import androidx.compose.ui.graphics.StrokeCap
import androidx.compose.ui.graphics.StrokeJoin
import androidx.compose.ui.graphics.drawscope.DrawScope
import androidx.compose.ui.graphics.drawscope.Stroke
import androidx.compose.ui.input.pointer.pointerInput
import androidx.compose.foundation.gestures.awaitEachGesture
import androidx.compose.foundation.gestures.awaitFirstDown
import androidx.compose.foundation.gestures.awaitHorizontalTouchSlopOrCancellation
import androidx.compose.ui.input.pointer.positionChange
import androidx.compose.ui.graphics.lerp
import androidx.compose.foundation.layout.heightIn
import androidx.compose.ui.text.TextStyle
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.text.style.TextAlign
import androidx.compose.ui.text.style.TextDecoration
import androidx.compose.ui.text.style.TextOverflow
import androidx.compose.ui.unit.Dp
import androidx.compose.ui.unit.LayoutDirection
import androidx.compose.ui.unit.dp
import androidx.compose.ui.unit.em
import androidx.compose.ui.unit.sp
import com.aurea.aurea.ui.theme.AureaColors
import com.aurea.aurea.ui.theme.AureaType
import com.aurea.aurea.ui.theme.AureaIconStyle
import com.aurea.aurea.ui.theme.tocavel
import java.util.Locale
import kotlin.math.abs
import kotlin.math.floor
import kotlin.math.min

// =============================================================================
// Número pt-BR
// =============================================================================

/**
 * O número em pt-BR, com casas FIXAS (decisão D-1 = [A]): vírgula decimal e
 * sempre as mesmas casas ("0,82", "100,0%"). Casas variáveis fazem a caixa
 * "dançar" de largura durante o arrasto (bug B-03); o "-0,0" que o
 * arredondamento de um negativo minúsculo produz vira "0,0" para o campo não
 * piscar o sinal.
 */
fun numeroPtBr(v: Float, casas: Int = 1): String {
    val n = if (v.isFinite()) v else 0f
    val c = casas.coerceIn(0, 6)
    var s = String.format(Locale.ROOT, "%.${c}f", n)
    if (s.startsWith("-") && s.drop(1).all { it == '0' || it == '.' }) s = s.drop(1)
    // Vírgula só nos idiomas que usam vírgula decimal (pt, es, ru, id); em inglês "1.5".
    return if (java.text.DecimalFormatSymbols.getInstance(Locale.getDefault()).decimalSeparator == ',') s.replace('.', ',') else s
}

/** Axis chips omit redundant fractional zeroes; entry and accessibility keep full precision. */
fun compactPropertyNumber(value: Float, decimals: Int): String {
    val full = numeroPtBr(value, decimals)
    return if (decimals > 0) full.trimEnd('0').trimEnd('.', ',') else full
}

/**
 * Número + unidade como a A.01 escrevia: símbolos colados ("100,0%", "45°",
 * "30,0px"); palavra com espaço ("0,00 stops"), senão a unidade gruda no
 * número e vira ruído.
 */
fun comUnidade(texto: String, unit: String): String = when {
    unit.isEmpty() -> texto
    unit.length <= 2 || !unit.all { it.isLetter() } -> texto + unit
    else -> "$texto $unit"
}

// =============================================================================
// Estado do keyframe (três estados, calculados dos dados do store)
// =============================================================================

/** O que o losango mostra: parado, animado sem marca aqui, marca no cabeçote. */
enum class KeyframeLook { None, Animated, KeyHere }

// =============================================================================
// Régua de riscos (fita)
// =============================================================================

/** Passo entre riscos (redesenho 2026-09-29: 14 riscos na régua da linha de 40 dp). */
val TickStep: Dp = 11.dp

/**
 * Cores e medidas da LINHA DE PARÂMETRO do redesenho aprovado em 2026-09-29
 * (`docs/design/redesenho-2026-09-29/Efeitos.dc.html`): painel, cartão do
 * efeito, rótulo, caixa de valor e riscos. O destaque vem do tema (#6FAED9).
 */
object ParamRowColors {
    val Panel = Color(0xFF121826)
    val Card = Color(0xFF252F43)
    val LabelOn = Color(0xFF121826)
    val LabelOff = Color(0xFF2B364B)
    val LabelOffText = Color(0xFFAAB6C3)
    val ValueBox = Color(0xFF1B2333)
    val RailLine = Color(0xFF222B3B)
    val RailDisabled = Color(0xFF3E4859)
    val TickEdge = Color(0xFF3C475C)
    val TickCenter = Color(0xFF97A3BA)
    val RgbText = Color(0xFF6F8A9E)
    val SwatchBorder = Color(0xFF3C475C)
}

/** Em seção estreita o rótulo sobe e a régua usa a largura toda: espremida, não dá para arrastar. */
val LocalParamRowStacked = androidx.compose.runtime.compositionLocalOf { false }

/**
 * 18/12/2026 (painéis 3D refeitos): com a linha empilhada, o rótulo vira texto simples com o
 * VALOR na mesma linha (tocar abre o teclado) e a régua fica embaixo, sem a pílula do rótulo
 * nem a caixa grande do valor. Par do iOS: `NativePanelRuler(minimal:)`.
 */
val LocalParamRowMinimal = androidx.compose.runtime.compositionLocalOf { false }

/**
 * 19/12/2026 (UI v2): dentro do painel 3D e das Legendas as linhas usam o desenho dos
 * parâmetros do Alight Motion — rótulo 74 · régua · valor 56, 52 dp, como os Efeitos
 * ([FxParamLabel]/[FxValueBox]). Vale acima de [LocalParamRowStacked]/[LocalParamRowMinimal].
 */
val LocalAmParams = androidx.compose.runtime.compositionLocalOf { false }

/** O rótulo da linha enxuta: texto, ◆ pequeno quando tem keyframe; tocar escolhe a linha. */
@Composable
fun MinimalParamHeader(
    label: String,
    selected: Boolean,
    keyframe: KeyframeLook,
    valueText: String?,
    enabled: Boolean,
    onSelect: (() -> Unit)?,
    onLongClick: (() -> Unit)?,
    onTapValue: (() -> Unit)?,
) {
    Row(Modifier.fillMaxWidth().height(30.dp), verticalAlignment = Alignment.CenterVertically) {
        Row(
            Modifier.weight(1f).height(30.dp)
                .then(if (onSelect != null || onLongClick != null) Modifier.tocavel(shrink = 1f, onLongClick = onLongClick, onClick = { onSelect?.invoke() }) else Modifier),
            verticalAlignment = Alignment.CenterVertically,
        ) {
            if (keyframe != KeyframeLook.None) {
                Canvas(Modifier.size(8.dp)) {
                    val p = Path().apply {
                        moveTo(size.width / 2f, 0f); lineTo(size.width, size.height / 2f)
                        lineTo(size.width / 2f, size.height); lineTo(0f, size.height / 2f); close()
                    }
                    if (keyframe == KeyframeLook.KeyHere) drawPath(p, AureaColors.Keyframe)
                    else drawPath(p, AureaColors.Keyframe, style = Stroke(1.dp.toPx()))
                }
                Spacer(Modifier.width(7.dp))
            }
            Text(
                label, maxLines = 1, overflow = TextOverflow.Ellipsis,
                style = AureaType.Base.merge(TextStyle(fontSize = 13.5.sp,
                    fontWeight = if (selected) FontWeight.W700 else FontWeight.W500,
                    color = if (selected) AureaColors.Accent else AureaColors.Text)),
            )
        }
        if (valueText != null) Box(
            Modifier.heightIn(min = 30.dp).clip(RoundedCornerShape(8.dp)).background(ParamRowColors.ValueBox)
                .then(if (onTapValue != null) Modifier.tocavel(enabled = enabled, shrink = 1f, onClick = onTapValue) else Modifier)
                .padding(horizontal = 10.dp),
            contentAlignment = Alignment.Center,
        ) {
            Text(valueText, maxLines = 1, style = AureaType.Base.merge(TextStyle(fontSize = 13.5.sp, fontWeight = FontWeight.W600,
                color = if (enabled) AureaColors.Text else AureaColors.Muted, fontFeatureSettings = "tnum", textDirection = TextDirection.Ltr)))
        }
    }
}

object ParamRowDims {
    val Row = 56.dp
    val Gap = 6.dp
    val LabelW = 76.dp
    val LabelH = 52.dp
    val ValueW = 76.dp
    val Radius = 6.dp
}

/**
 * A RÉGUA DE RISCOS, pintada num Canvas só (trinta riscos como widgets seriam
 * trinta nós refeitos a cada quadro do arrasto).
 *
 * Os riscos SEGUEM O DEDO: a posição de cada um é `centro - valor/porDp`, então
 * arrastar para a esquerda aumenta o valor e os riscos andam para a esquerda —
 * a conta, os riscos e o número concordam. [value] é lido DENTRO do desenho:
 * mudar o valor só repinta, não recompõe. Os riscos acendem perto do centro
 * ([ParamRowMath.tickBrightness]) e a linha do meio é a do destaque.
 *
 * @param active centro aceso (a régua em edição); a outra do par fica branca.
 * @param min @param max a faixa do valor (05/12/2026, testadora: "when it gets to 0,
 *   there was a remaining slider still available on the left"): sem riscos além
 *   dela — a fita acaba num risco de ponta no limite e os últimos riscos antes
 *   dele esmaecem. A faixa se estende até o valor mostrado (digitado além dela).
 */
@Composable
fun TickRuler(
    value: () -> Float,
    unitsPerDp: Float,
    active: Boolean,
    modifier: Modifier = Modifier,
    verticalPadding: Dp = 8.dp,
    min: Float = Float.NEGATIVE_INFINITY,
    max: Float = Float.POSITIVE_INFINITY,
) {
    Canvas(modifier) { drawTicks(value(), unitsPerDp, active, verticalPadding.toPx(), min, max) }
}

/** Esmaecimento dos riscos até o limite da faixa: some nos últimos [TICK_LIMIT_FADE] riscos. */
private const val TICK_LIMIT_FADE = 3f

private fun DrawScope.drawTicks(value: Float, unitsPerDp: Float, active: Boolean, pad: Float,
                                rangeMin: Float, rangeMax: Float) {
    val top = pad
    val bottom = size.height - pad
    if (bottom <= top || size.width <= 0f) return
    val step = TickStep.toPx()
    // Os riscos têm ~70 % da altura da linha do meio (22 de 32 na referência).
    val inset = (bottom - top) * 0.155f
    val w = 1.dp.toPx()
    val center = size.width / 2f
    // Onde o valor ZERO cai no papel, em px a partir da borda esquerda.
    val perPx = if (unitsPerDp > 0f) unitsPerDp / density else 1f
    val v = if (value.isFinite()) value else 0f
    val base = -v / perPx + center
    // A faixa no papel (px): fora dela não há riscos. Estendida até o valor mostrado.
    val (lo, hi) = dragBounds(
        if (rangeMin.isNaN()) Float.NEGATIVE_INFINITY else rangeMin,
        if (rangeMax.isNaN()) Float.POSITIVE_INFINITY else rangeMax,
        v,
    )
    val loX = if (lo.isFinite()) center + (lo - v) / perPx else Float.NEGATIVE_INFINITY
    val hiX = if (hi.isFinite()) center + (hi - v) / perPx else Float.POSITIVE_INFINITY
    val slack = step * 0.01f
    val whole = floor(base / step)
    var x = base - whole * step - step
    while (x <= size.width) {
        val b = ParamRowMath.tickBrightness(x, size.width)
        if (b > 0f && x >= loX - slack && x <= hiX + slack) {
            // Perto do limite os riscos apagam (a fita "acaba" ali).
            val toEdge = kotlin.math.min(x - loX, hiX - x) / step
            val edge = if (toEdge.isFinite()) (toEdge / TICK_LIMIT_FADE).coerceIn(0.35f, 1f) else 1f
            drawLine(
                color = lerp(ParamRowColors.TickEdge, ParamRowColors.TickCenter, b * b).copy(alpha = min(1f, b * 4f) * edge),
                start = Offset(x, top + inset),
                end = Offset(x, bottom - inset),
                strokeWidth = w,
            )
        }
        x += step
    }
    // O risco de ponta: a fita termina ali, um pouco mais alto e claro.
    for (ex in floatArrayOf(loX, hiX)) {
        if (!ex.isFinite() || ex < 0f || ex > size.width) continue
        val b = ParamRowMath.tickBrightness(ex, size.width)
        if (b <= 0f) continue
        drawLine(
            color = lerp(ParamRowColors.TickEdge, ParamRowColors.TickCenter, kotlin.math.max(b, 0.6f)).copy(alpha = min(1f, b * 4f)),
            start = Offset(ex, top + inset * 0.5f),
            end = Offset(ex, bottom - inset * 0.5f),
            strokeWidth = w * 1.5f,
        )
    }
    drawLine(
        color = if (active) AureaColors.Accent else AureaColors.Playhead,
        start = Offset(center, top),
        end = Offset(center, bottom),
        strokeWidth = 2.dp.toPx(),
    )
}

/**
 * O GESTO de um número: arrasto horizontal que ACUMULA desde o início
 * (`novo = início + andado × porDp`, preso na faixa). Somar delta a delta
 * sobre o valor que volta do motor acumularia o arredondamento dele e o
 * desenho descolaria do dedo. A régua corre sob o indicador: esquerda aumenta.
 *
 * O início e o fim do gesto são avisados para quem abre/fecha o passo de
 * desfazer (um arrasto = um desfazer). Cancelamento também fecha.
 *
 * Valor já FORA da faixa da régua (digitado além do slider): a faixa do gesto
 * se estende até ele ([dragBounds]) — o primeiro toque não o puxa de volta, e o
 * arrasto continua do valor mostrado, sem salto.
 *
 * CONTROLE FINO ([ParamRowMath.scrubGain]): com dois dedos na régua o passo cai
 * a 1/10; arrastando devagar, a 1/4 (e volta a 1:1 com a velocidade).
 *
 * ÍMÃ ([RulerDetent], 05/12/2026): cruzar um dos [snaps] (o zero por padrão; quem
 * sabe o padrão do parâmetro passa [ParamRowMath.snapPoints] com ele) gruda o
 * valor por [ParamRowMath.DETENT_DP] dp de dedo, com um toque leve de vibração;
 * continuar arrastando solta. `snaps` vazio desliga.
 */
fun Modifier.valueDrag(
    enabled: Boolean,
    start: () -> Float,
    unitsPerDp: () -> Float,
    min: Float,
    max: Float,
    onStart: () -> Unit,
    onValue: (Float) -> Unit,
    onEnd: () -> Unit,
    snaps: FloatArray = ParamRowMath.DEFAULT_SNAPS,
    /**
     * Ganho CONSTANTE: o arrasto devagar não reduz o passo (dois dedos continuam em 1/10).
     * UI v2: a régua de Inclinar anda assim. A de Escalar, não (era lenta demais, 19/12/2026).
     */
    steady: Boolean = false,
): Modifier = if (!enabled) this else composed {
    val readSteady by rememberUpdatedState(steady)
    val readStart by rememberUpdatedState(start)
    val readUnits by rememberUpdatedState(unitsPerDp)
    val begin by rememberUpdatedState(onStart)
    val send by rememberUpdatedState(onValue)
    val finish by rememberUpdatedState(onEnd)
    val readSnaps by rememberUpdatedState(snaps)
    val haptic = LocalHapticFeedback.current
    this.then(Modifier.mouseScrub({ readStart() }, { readUnits() }, min, max, { begin() }, { send(it) }, { finish() })).pointerInput(min, max) {
        val lo = if (min.isNaN()) Float.NEGATIVE_INFINITY else min
        val hi = if (max.isNaN()) Float.POSITIVE_INFINITY else max
        awaitEachGesture {
            val down = awaitFirstDown(requireUnconsumed = false)
            var over = 0f
            // Só o arrasto HORIZONTAL é da régua; o vertical fica para a rolagem.
            val first = awaitHorizontalTouchSlopOrCancellation(down.id) { change, amount ->
                change.consume()
                over = amount
            } ?: return@awaitEachGesture
            val s = readStart()
            val from = if (s.isFinite()) s else 0f
            // O andado mora no ímã (RulerDetent): sem encaixe por perto é o andado de sempre.
            val detent = RulerDetent(readSnaps)
            var sent = from
            var pointer = first.id
            var last = first.uptimeMillis
            // Controle fino (ParamRowMath): dois dedos = 1/10; devagar = 1/4.
            var speed = ParamRowMath.smoothSpeed(
                ParamRowMath.FAST_SPEED,
                (first.position.x - down.position.x) / density,
                (first.uptimeMillis - down.uptimeMillis).toFloat(),
            )
            fun step(dxPx: Float, dtMs: Float, pointers: Int) {
                val dxDp = dxPx / density
                speed = ParamRowMath.smoothSpeed(speed, dxDp, dtMs)
                val units = readUnits()
                val gain = if (readSteady) (if (pointers >= 2) ParamRowMath.TWO_FINGER_GAIN else 1f) else ParamRowMath.scrubGain(pointers, speed)
                if (detent.step(-dxDp, gain, from, units, lo, hi)) {
                    haptic.performHapticFeedback(HapticFeedbackType.TextHandleMove)
                }
                val v = detent.value(from, units, lo, hi)
                // UI v2 (teste): encostar no mínimo ou no máximo vibra uma vez.
                if (com.aurea.aurea.config.UiV2.ligada && FxParamMath.reachedLimit(sent, v, lo, hi)) {
                    haptic.performHapticFeedback(HapticFeedbackType.TextHandleMove)
                }
                if (v.isFinite()) { sent = v; send(v) }
            }
            begin()
            try {
                step(over, 16f, 1)
                while (true) {
                    val event = awaitPointerEvent()
                    val pressed = event.changes.filter { it.pressed }
                    if (pressed.isEmpty()) break
                    val main = pressed.firstOrNull { it.id == pointer }
                    if (main == null) {
                        // O dedo que arrastava saiu: segue com outro, sem salto.
                        pointer = pressed.first().id
                        last = pressed.first().uptimeMillis
                        continue
                    }
                    val dx = main.position.x - main.previousPosition.x
                    val dt = (main.uptimeMillis - last).toFloat()
                    last = main.uptimeMillis
                    event.changes.forEach { if (it.positionChange() != Offset.Zero) it.consume() }
                    if (dx != 0f) step(dx, dt, pressed.size)
                }
            } finally {
                finish()
            }
        }
    }
}

/**
 * AUREA PC: as réguas na tela, para o mouse mudar o valor arrastando o número ou
 * o nome ao lado delas, como no After Effects (PcScrub.kt). Desligado no celular.
 */
object MouseScrub {
    class Ruler(val start: () -> Float, val unitsPerDp: () -> Float, val min: Float, val max: Float,
                val begin: () -> Unit, val send: (Float) -> Unit, val end: () -> Unit) {
        var bounds: androidx.compose.ui.geometry.Rect = androidx.compose.ui.geometry.Rect.Zero
        /** A janela em que a régua está: um painel solto do PC, ou nulo na principal. */
        var host: Any? = null
    }
    @Volatile var enabled = false
    val rulers = ArrayList<Ruler>()
}

val LocalScrubHost = androidx.compose.runtime.staticCompositionLocalOf<Any?> { null }

internal fun Modifier.mouseScrub(start: () -> Float, unitsPerDp: () -> Float, min: Float, max: Float,
                                 begin: () -> Unit, send: (Float) -> Unit, end: () -> Unit): Modifier =
    if (!MouseScrub.enabled) this else composed {
        val ruler = androidx.compose.runtime.remember(min, max) { MouseScrub.Ruler(start, unitsPerDp, min, max, begin, send, end) }
        ruler.host = LocalScrubHost.current
        androidx.compose.runtime.DisposableEffect(ruler) { MouseScrub.rulers += ruler; onDispose { MouseScrub.rulers -= ruler } }
        Modifier.onGloballyPositioned { ruler.bounds = it.boundsInRoot() }
    }

/**
 * Faixa de UM arrasto da régua: [min]..[max], estendida até o valor de partida
 * [from] quando ele está fora (valor digitado além do slider). Dentro da faixa,
 * é a própria faixa. Nunca troca os lados (min > max vira a faixa ordenada).
 */
internal fun dragBounds(min: Float, max: Float, from: Float): Pair<Float, Float> {
    val lo = kotlin.math.min(min, max)
    val hi = kotlin.math.max(min, max)
    if (!from.isFinite()) return lo to hi
    return kotlin.math.min(lo, from) to kotlin.math.max(hi, from)
}

// =============================================================================
// Caixa de valor ("pílula")
// =============================================================================

/**
 * A CAIXA DE VALOR [A] (`CampoDeValor`): 0.3.4 painéis — altura 36, raio 8, fundo `campo`,
 * número 15 sp w600 em `destaque` SUBLINHADO (o sublinhado é a promessa de que
 * dá para digitar; sem [onTap] não há sublinhado). O número encolhe antes de
 * vazar (a escala não tem teto). Rótulo opcional embaixo, 12 sp muted.
 * Medidas de `PanelMetrics` (eram 24 / 13 / 9).
 */
@Composable
fun ValueBox(
    text: String,
    modifier: Modifier = Modifier,
    // 0.3.4 painéis: as medidas centrais dos campos (PanelMetrics, par do iOS): 72 × 36, número 15.
    width: Dp = com.aurea.aurea.editor.panels.PanelMetrics.FieldWidth,
    color: Color = AureaColors.Accent,
    label: String? = null,
    enabled: Boolean = true,
    onLongPress: (() -> Unit)? = null,
    onTap: (() -> Unit)?,
) {
    val tappable = onTap != null && enabled
    val metrics = com.aurea.aurea.editor.panels.PanelMetrics
    Column(
        modifier
            .width(width)
            .heightIn(min = 48.dp)
            .then(
                if (onTap != null || onLongPress != null) {
                    Modifier.tocavel(enabled = enabled, shrink = 1f, onLongClick = onLongPress, onClick = { onTap?.invoke() })
                } else {
                    Modifier
                },
            ),
        horizontalAlignment = Alignment.CenterHorizontally,
        verticalArrangement = Arrangement.Center,
    ) {
        Box(
            Modifier
                .fillMaxWidth()
                .heightIn(min = metrics.FieldHeight)
                .clip(RoundedCornerShape(8.dp))
                .background(AureaColors.Chip)
                .padding(horizontal = 4.dp),
            contentAlignment = Alignment.Center,
        ) {
            val c = if (enabled) color else AureaColors.Muted
            BasicText(
                text = text,
                maxLines = 1,
                autoSize = TextAutoSize.StepBased(minFontSize = metrics.FieldValueMin, maxFontSize = metrics.FieldValue, stepSize = 0.5.sp),
                style = AureaType.Base.merge(
                    TextStyle(
                        fontSize = metrics.FieldValue,
                        fontWeight = FontWeight.W600,
                        color = c,
                        textAlign = TextAlign.Center,
                        textDecoration = if (tappable) TextDecoration.Underline else TextDecoration.None,
                        fontFeatureSettings = "tnum",
                        // Número com sinal/unidade sempre LTR: em RTL "-12,5" viraria "12,5-".
                        textDirection = TextDirection.Ltr,
                    ),
                ),
            )
        }
        if (!label.isNullOrEmpty()) {
            Spacer(Modifier.height(metrics.FieldLabelGap))
            Text(
                label,
                maxLines = 1,
                overflow = TextOverflow.Ellipsis,
                style = AureaType.Base.merge(TextStyle(fontSize = metrics.FieldLabel, color = AureaColors.Muted, textAlign = TextAlign.Center)),
            )
        }
    }
}

// =============================================================================
// Chip do rótulo e linha de propriedade [A]
// =============================================================================

/**
 * O RÓTULO DA LINHA (redesenho 2026-09-29): botão 70 × 36, raio 6, SEMPRE
 * sublinhado (a promessa de que toca). Escolhido = fundo escuro #121826 e texto
 * no destaque em negrito; os outros #2B364B com texto apagado. Rótulo longo
 * encolhe para 11 sp e quebra em duas linhas ([ParamRowMath.labelFontSp]).
 *
 * [keyframe] desenha um losango pequeno no canto quando a trilha anima (cheio =
 * marca no cabeçote) — é o que diz, linha a linha, o que o losango do trilho
 * esquerdo vai fazer, sem ocupar largura (a linha não pula ao nascer a 1ª marca,
 * bug B-02).
 *
 * [expression] desenha um "=" no canto direito quando a trilha tem expressão
 * (destaque = ligada, apagado = desligada, vermelho = com erro); segurar o
 * rótulo ([onLongClick]) abre o menu do parâmetro.
 */
@Composable
fun PropertyLabelChip(
    label: String,
    selected: Boolean,
    modifier: Modifier = Modifier,
    keyframe: KeyframeLook = KeyframeLook.None,
    expression: ExpressionLook = ExpressionLook.None,
    onLongClick: (() -> Unit)? = null,
    onClick: (() -> Unit)? = null,
    width: Dp = ParamRowDims.LabelW,
) {
    if (LocalAmParams.current) {
        FxParamLabel(label, FxRow.Ruler - 7.dp, modifier.padding(FxRow.Margin), width = width, active = selected, keyframe = keyframe,
            expression = expression, onClick = onClick, onLongClick = onLongClick)
        return
    }
    val stacked = LocalParamRowStacked.current
    Box(
        modifier
            .then(if (stacked) Modifier.fillMaxWidth().height(30.dp) else Modifier.size(width = width, height = ParamRowDims.LabelH))
            .clip(RoundedCornerShape(ParamRowDims.Radius))
            .background(if (selected) ParamRowColors.LabelOn else ParamRowColors.LabelOff)
            .then(
                if (onClick != null || onLongClick != null) {
                    Modifier.tocavel(shrink = 1f, onLongClick = onLongClick, onClick = { onClick?.invoke() })
                } else {
                    Modifier
                },
            )
            .padding(horizontal = 4.dp),
        contentAlignment = Alignment.Center,
    ) {
        // Palavra longa ("Profundidade") encolhe até caber em vez de virar
        // "Profundida…" (até 70% do tamanho; depois disso, reticências).
        var shrink by remember(label) { mutableFloatStateOf(1f) }
        Text(
            label,
            maxLines = if (stacked) 1 else ParamRowMath.labelMaxLines(label),
            overflow = TextOverflow.Ellipsis,
            onTextLayout = { if (it.hasVisualOverflow && shrink > 0.72f) shrink = (shrink - 0.06f).coerceAtLeast(0.72f) },
            style = AureaType.Base.merge(
                TextStyle(
                    fontSize = (14f * shrink).sp,
                    lineHeight = 1.1.em,
                    fontWeight = if (selected) FontWeight.W700 else FontWeight.W400,
                    textAlign = TextAlign.Center,
                    color = if (selected) AureaColors.Accent else ParamRowColors.LabelOffText,
                    textDecoration = TextDecoration.None,
                ),
            ),
        )
        if (keyframe != KeyframeLook.None) {
            Canvas(
                Modifier
                    .align(Alignment.TopStart)
                    .offset(x = (-1).dp, y = 3.dp)
                    .size(7.dp),
            ) {
                val p = Path().apply {
                    moveTo(size.width / 2f, 0f)
                    lineTo(size.width, size.height / 2f)
                    lineTo(size.width / 2f, size.height)
                    lineTo(0f, size.height / 2f)
                    close()
                }
                if (keyframe == KeyframeLook.KeyHere) {
                    drawPath(p, AureaColors.Keyframe)
                } else {
                    drawPath(p, AureaColors.Keyframe, style = Stroke(1.dp.toPx()))
                }
            }
        }
        if (expression != ExpressionLook.None) ExpressionBadge(expression, Modifier.align(Alignment.TopEnd).offset(x = 2.dp))
    }
}

/**
 * A CAIXA DE VALOR da linha (redesenho 2026-09-29): 62 × 36, raio 6, #1B2333,
 * número 13 sp alinhado à DIREITA com algarismos tabulares (não dança durante o
 * arrasto); encolhe antes de vazar. Tocar abre o teclado.
 */
@Composable
fun ParamValueBox(
    text: String,
    modifier: Modifier = Modifier,
    width: Dp = ParamRowDims.ValueW,
    enabled: Boolean = true,
    onTap: (() -> Unit)?,
    axis: String? = null,
    selected: Boolean = false,
    color: Color = AureaColors.Text,
    onLongPress: (() -> Unit)? = null,
) {
    Box(
        modifier
            .size(width = width, height = ParamRowDims.LabelH)
            .clip(RoundedCornerShape(ParamRowDims.Radius))
            .background(if (selected) ParamRowColors.LabelOn else ParamRowColors.ValueBox)
            .then(if (onTap != null) Modifier.tocavel(enabled = enabled, shrink = 1f, onLongClick = onLongPress, onClick = onTap) else Modifier)
            .padding(horizontal = 4.dp),
        contentAlignment = Alignment.Center,
    ) {
        Column(horizontalAlignment = Alignment.CenterHorizontally, verticalArrangement = Arrangement.Center) {
        BasicText(
            text = text,
            maxLines = 1,
            overflow = TextOverflow.Ellipsis,
            autoSize = TextAutoSize.StepBased(minFontSize = 12.sp, maxFontSize = 16.sp, stepSize = 0.5.sp),
            style = AureaType.Base.merge(
                TextStyle(
                    fontSize = 16.sp,
                    color = if (enabled) color else AureaColors.Muted,
                    textAlign = TextAlign.Center,
                    fontFeatureSettings = "tnum",
                    textDirection = TextDirection.Ltr,
                ),
            ),
        )
        if (axis != null) Text(axis, style = AureaType.Base.merge(TextStyle(fontSize = 12.sp, color = AureaColors.Muted)))
        }
    }
}

/** Cor do "=" de expressão. */
fun expressionColor(look: ExpressionLook): Color = when (look) {
    ExpressionLook.Error -> Color(0xFFFF6B5E)
    ExpressionLook.On -> AureaColors.Accent
    else -> AureaColors.Muted
}

/** O "=" pequeno das linhas com expressão. */
@Composable
fun ExpressionBadge(look: ExpressionLook, modifier: Modifier = Modifier) {
    Text(
        "=",
        modifier = modifier,
        style = AureaType.Base.merge(
            TextStyle(fontSize = 11.sp, lineHeight = 1.em, fontWeight = FontWeight.W800, color = expressionColor(look)),
        ),
    )
}

/**
 * A LINHA DE PARÂMETRO (redesenho 2026-09-29, Efeitos.dc.html): 40 dp =
 * `[rótulo 70×36] 6 [régua] 6 [valor 62×36]`.
 *
 * O valor mostrado é o do MOTOR ([value]); enquanto o dedo arrasta, a linha
 * mostra o valor em voo (o motor recebe cada passo ao vivo) para a régua não
 * esperar a volta. Começar a arrastar também escolhe a linha. A régua aceita
 * controle fino (dois dedos ou arrasto lento, ver [valueDrag]).
 */
@Composable
fun PropertyRow(
    label: String,
    value: Float,
    unitsPerDp: Float,
    min: Float,
    max: Float,
    format: (Float) -> String,
    selected: Boolean,
    onSelect: () -> Unit,
    onGestureStart: () -> Unit,
    onValue: (Float) -> Unit,
    onGestureEnd: () -> Unit,
    onTapValue: () -> Unit,
    modifier: Modifier = Modifier,
    keyframe: KeyframeLook = KeyframeLook.None,
    enabled: Boolean = true,
    expression: ExpressionLook = ExpressionLook.None,
    onExpression: (() -> Unit)? = null,
    /** Ímã da régua: o zero e, quando a linha sabe, o padrão ([ParamRowMath.snapPoints]). */
    snaps: FloatArray = ParamRowMath.DEFAULT_SNAPS,
) {
    var dragging by remember { mutableStateOf(false) }
    var live by remember { mutableFloatStateOf(value) }
    // O gesto vive mais que uma composição: lê SEMPRE os callbacks e o valor
    // atuais (um callback velho escreveria com o parâmetro de antes da 1ª marca).
    val current by rememberUpdatedState(value)
    val step by rememberUpdatedState(unitsPerDp)
    val select by rememberUpdatedState(onSelect)
    val begin by rememberUpdatedState(onGestureStart)
    val send by rememberUpdatedState(onValue)
    val end by rememberUpdatedState(onGestureEnd)
    val shown = if (dragging) live else value
    if (LocalAureaMin.current) {
        MinParam(label, format(shown), modifier, selected = selected, enabled = enabled, look = keyframe, expression = expression,
            onLabel = onSelect, onLabelLong = onExpression, onValue = onTapValue) { m ->
            MinRuler(label, value, unitsPerDp, min, max, 3, format, { live = current; dragging = true; select(); begin() }, { live = it; send(it) }, { dragging = false; end() },
                m, enabled, snaps.toList())
        }
        return
    }
    val am = LocalAmParams.current
    val stacked = !am && LocalParamRowStacked.current
    val minimal = stacked && LocalParamRowMinimal.current
    val rulerHeight = if (am) FxRow.Ruler - 12.dp else if (minimal) 40.dp else ParamRowDims.LabelH
    Column(modifier.fillMaxWidth().alpha(if (enabled) 1f else 0.45f).padding(vertical = if (minimal) 4.dp else if (stacked) 3.dp else 0.dp)) {
    if (minimal) MinimalParamHeader(label, selected || dragging, keyframe, format(shown), enabled, onSelect, onExpression, onTapValue)
    else if (stacked) PropertyLabelChip(label, selected, keyframe = keyframe, expression = expression, onLongClick = onExpression, onClick = onSelect)
    Row(
        Modifier
            .fillMaxWidth()
            // 13/11/2026 (pedido do dono: deslizantes do 3D compactos): a régua empilhada tem a
            // altura da régua normal (52), par do iOS (`NativePanelRuler` empilhada).
            .height(if (am) FxRow.Ruler else if (minimal) 40.dp else if (stacked) ParamRowDims.LabelH else ParamRowDims.Row),
        verticalAlignment = Alignment.CenterVertically,
    ) {
        if (am) FxParamLabel(label, FxRow.Ruler - 7.dp, Modifier.padding(FxRow.Margin), active = selected || dragging, enabled = enabled,
            keyframe = keyframe, expression = expression, onClick = onSelect, onLongClick = onExpression)
        else if (!stacked) {
            PropertyLabelChip(label, selected, keyframe = keyframe, expression = expression, onLongClick = onExpression, onClick = onSelect)
            Spacer(Modifier.width(ParamRowDims.Gap))
        }
        TickRuler(
            value = { if (dragging) live else current },
            unitsPerDp = unitsPerDp,
            active = selected || dragging,
            verticalPadding = 2.dp,
            min = min,
            max = max,
            modifier = Modifier
                .weight(1f)
                .height(rulerHeight)
                .then(if (am) Modifier.semantics {
                    contentDescription = label
                    stateDescription = format(shown)
                    if (min.isFinite() && max.isFinite() && max > min && !shown.isNaN()) progressBarRangeInfo = ProgressBarRangeInfo(shown.coerceIn(min, max), min..max)
                    if (!enabled) disabled() else setProgress { next ->
                        if (next.isFinite()) { begin(); send(next.coerceIn(min, max)); end(); true } else false
                    }
                } else Modifier)
                .valueDrag(
                    enabled = enabled,
                    start = { current },
                    unitsPerDp = { step },
                    min = min,
                    max = max,
                    onStart = {
                        live = current
                        dragging = true
                        select()
                        begin()
                    },
                    onValue = { v ->
                        live = v
                        send(v)
                    },
                    onEnd = {
                        dragging = false
                        end()
                    },
                    snaps = snaps,
                ),
        )
        if (am) FxValueBox(format(shown), FxRow.Ruler - 7.dp, Modifier.padding(FxRow.Margin), enabled = enabled, onClick = onTapValue)
        if (!am && !minimal) Spacer(Modifier.width(ParamRowDims.Gap))
        if (!am && !minimal) ParamValueBox(format(shown), enabled = enabled, onTap = onTapValue)
    }
    }
}

/** One label and ruler for a vector; selecting an axis keeps all channels visible. */
@Composable
fun VectorPropertyRow(
    label: String,
    values: List<Float>,
    axisLabels: List<String>,
    selectedAxis: Int,
    unitsPerDp: Float,
    min: Float,
    max: Float,
    format: (Float) -> String,
    selected: Boolean,
    onSelectAxis: (Int) -> Unit,
    onGestureStart: (Int) -> Unit,
    onValue: (Int, Float) -> Unit,
    onGestureEnd: () -> Unit,
    onTapValue: (Int) -> Unit,
    modifier: Modifier = Modifier,
    keyframes: List<KeyframeLook> = emptyList(),
    enabled: Boolean = true,
    expression: ExpressionLook = ExpressionLook.None,
    onExpression: (() -> Unit)? = null,
    tag: String = "property.vector",
    displayFormat: (Float) -> String = format,
    focusedPanel: Boolean = false,
) {
    if (values.isEmpty() || values.size != axisLabels.size) return
    val axis = selectedAxis.coerceIn(values.indices)
    var dragging by remember { mutableStateOf(false) }
    var gestureAxis by remember { mutableStateOf(axis) }
    var live by remember { mutableFloatStateOf(values[axis]) }
    val current by rememberUpdatedState(values)
    val step by rememberUpdatedState(unitsPerDp)
    val choose by rememberUpdatedState(onSelectAxis)
    val begin by rememberUpdatedState(onGestureStart)
    val send by rememberUpdatedState(onValue)
    val finish by rememberUpdatedState(onGestureEnd)
    fun end() { if (dragging) { dragging = false; finish() } }
    DisposableEffect(Unit) { onDispose { end() } }
    val shownAxis = if (dragging) gestureAxis else axis
    val look = keyframes.getOrElse(shownAxis) { KeyframeLook.None }
    if (LocalAureaMin.current) {
        MinParam(label, "", modifier.testTag(tag), selected = selected, enabled = enabled, look = look, expression = expression,
            onLabel = { choose(axis) }, onLabelLong = onExpression,
            values = {
                CompositionLocalProvider(LocalLayoutDirection provides LayoutDirection.Ltr) {
                    axisLabels.forEachIndexed { c, name ->
                        val on = c == shownAxis
                        val v = if (dragging && c == gestureAxis) live else values[c]
                        Row(
                            Modifier.fillMaxHeight().testTag("$tag.axis.$c").semantics(mergeDescendants = true) {
                                contentDescription = "$label · $name"; stateDescription = format(v); role = Role.Button; this.selected = on
                            }.tocavel(enabled = enabled, shrink = 0.96f, onLongClick = { choose(c); onTapValue(c) }) { if (selected && on) onTapValue(c) else choose(c) }.padding(start = 9.dp),
                            verticalAlignment = Alignment.CenterVertically,
                        ) {
                            Text(name, style = AureaType.Base.merge(TextStyle(fontSize = 12.sp, fontWeight = FontWeight.W700, color = if (on) com.aurea.aurea.ui.theme.AureaSkin.brand else AureaColors.Muted)))
                            Spacer(Modifier.width(4.dp))
                            Text(displayFormat(v), maxLines = 1, style = minText(on, 13.5f).copy(fontWeight = if (on) FontWeight.W600 else FontWeight.W500, fontFeatureSettings = "tnum"))
                        }
                    }
                }
            }) { m ->
            MinRuler("$label · ${axisLabels[shownAxis]}", values[axis], unitsPerDp, min, max, 3, format,
                { gestureAxis = axis; live = current[axis]; dragging = true; choose(axis); begin(axis) }, { live = it; send(gestureAxis, it) }, ::end, m.testTag("$tag.ruler"), enabled)
        }
        return
    }
    BoxWithConstraints(modifier.fillMaxWidth().heightIn(min = ParamRowDims.Row).testTag(tag)
        .alpha(if (enabled) 1f else .45f)) {
        val gaps = 4.dp * (values.size - 1)
        val desiredWidth = if (values.any { displayFormat(it).length > 6 }) 64.dp else 44.dp
        val axisWidth = ((maxWidth - gaps) / values.size).coerceIn(44.dp, desiredWidth)
        val axesWidth = axisWidth * values.size + gaps
        // A usable ruler takes priority over squeezing everything onto one line.
        val inline = !focusedPanel && maxWidth >= 44.dp + axesWidth + 84.dp
        val headerInline = maxWidth >= 44.dp + axesWidth + 12.dp
        val labelWidth = (maxWidth - axesWidth - if (focusedPanel) 12.dp else 84.dp).coerceIn(44.dp, ParamRowDims.LabelW)
        val focusedRulerHeight = (maxHeight - if (headerInline) 60.dp else 116.dp).coerceIn(44.dp, 120.dp)
        @Composable fun name() {
            PropertyLabelChip(label, selected, keyframe = look, expression = expression,
                onLongClick = if (enabled) onExpression else null,
                onClick = if (enabled) ({ choose(axis) }) else null,
                width = if (inline || focusedPanel && headerInline) labelWidth else ParamRowDims.LabelW)
        }
        @Composable fun ruler(rulerModifier: Modifier) {
            TickRuler(value = { if (dragging) live else current[axis] },
                unitsPerDp = step, active = selected || dragging, verticalPadding = 4.dp, min = min, max = max,
                modifier = rulerModifier.testTag("$tag.ruler")
                    .semantics {
                        contentDescription = "$label · ${axisLabels[shownAxis]}"
                        stateDescription = format(if (dragging) live else values[shownAxis])
                        if (min.isFinite() && max.isFinite() && !values[shownAxis].isNaN()) progressBarRangeInfo = ProgressBarRangeInfo(values[shownAxis].coerceIn(min, max), min..max)
                        if (!enabled) disabled() else {
                            onClick { onTapValue(shownAxis); true }
                            setProgress { next ->
                                if (next.isFinite()) { choose(shownAxis); send(shownAxis, next.coerceIn(min, max)); true } else false
                            }
                        }
                    }
                    .valueDrag(enabled, { current[axis] }, { step }, min, max,
                        onStart = { gestureAxis = axis; live = current[axis]; dragging = true; choose(axis); begin(axis) },
                        onValue = { next -> live = next; send(gestureAxis, next) }, onEnd = ::end))
        }
        @Composable fun axes() {
            CompositionLocalProvider(LocalLayoutDirection provides LayoutDirection.Ltr) {
                Row(horizontalArrangement = Arrangement.spacedBy(4.dp)) {
                    axisLabels.forEachIndexed { component, name ->
                        val value = if (dragging && component == gestureAxis) live else values[component]
                        ParamValueBox(displayFormat(value), width = axisWidth, axis = name,
                            selected = selected && component == shownAxis, enabled = enabled,
                            color = when (component) { 0 -> AureaColors.Keyframe; 2 -> AureaColors.Accent; else -> AureaColors.Text },
                            modifier = Modifier.testTag("$tag.axis.$component").semantics(mergeDescendants = true) {
                                contentDescription = "$label · $name"
                                stateDescription = format(value)
                                role = Role.Button
                                this.selected = selected && component == shownAxis
                                if (!enabled) disabled()
                            },
                            onTap = {
                                if (!dragging) {
                                    if (selected && component == axis) onTapValue(component) else choose(component)
                                }
                            }, onLongPress = { if (!dragging) { choose(component); onTapValue(component) } })
                    }
                }
            }
        }
        @Composable fun RowScope.controls() {
            ruler(Modifier.weight(1f).height(ParamRowDims.LabelH)); Spacer(Modifier.width(6.dp)); axes()
        }
        if (focusedPanel) Column(Modifier.fillMaxWidth().fillMaxHeight()) {
            if (headerInline) Row(Modifier.fillMaxWidth(), verticalAlignment = Alignment.CenterVertically) {
                name(); Spacer(Modifier.weight(1f).width(12.dp)); axes()
            } else Column(verticalArrangement = Arrangement.spacedBy(4.dp)) {
                name()
                Row(Modifier.fillMaxWidth(), horizontalArrangement = Arrangement.End) { axes() }
            }
            Spacer(Modifier.height(8.dp))
            // The focused transform owns the space below the values. Keep the
            // ruler broad and centered there instead of squeezing it beside the name.
            Box(Modifier.weight(1f).fillMaxWidth(), contentAlignment = Alignment.Center) {
                ruler(Modifier.fillMaxWidth().height(focusedRulerHeight))
            }
        } else if (inline) Row(verticalAlignment = Alignment.CenterVertically) {
            name(); Spacer(Modifier.width(6.dp)); controls()
        } else Column(verticalArrangement = Arrangement.spacedBy(4.dp)) {
            Row(verticalAlignment = Alignment.CenterVertically) {
                name(); Spacer(Modifier.width(6.dp)); ruler(Modifier.weight(1f).height(ParamRowDims.LabelH))
            }
            Row(Modifier.fillMaxWidth(), horizontalArrangement = Arrangement.End) { axes() }
        }
    }
}

/**
 * Linha "rótulo + controle livre" (interruptor, escolha, cor): o mesmo rótulo
 * de 70 à esquerda para a coluna dos nomes não pular entre tipos.
 */
@Composable
fun PropertyCustomRow(
    label: String,
    selected: Boolean,
    onSelect: () -> Unit,
    modifier: Modifier = Modifier,
    keyframe: KeyframeLook = KeyframeLook.None,
    minHeight: Dp = ParamRowDims.Row,
    expression: ExpressionLook = ExpressionLook.None,
    onExpression: (() -> Unit)? = null,
    content: @Composable () -> Unit,
) {
    if (LocalParamRowStacked.current && !LocalAmParams.current) {
        Column(modifier.fillMaxWidth().padding(vertical = 3.dp)) {
            if (LocalParamRowMinimal.current) MinimalParamHeader(label, selected, keyframe, null, true, onSelect, onExpression, null)
            else PropertyLabelChip(label, selected, keyframe = keyframe, expression = expression, onLongClick = onExpression, onClick = onSelect)
            Box(Modifier.fillMaxWidth().heightIn(min = 44.dp), contentAlignment = Alignment.CenterStart) { content() }
        }
        return
    }
    Row(
        modifier
            .fillMaxWidth()
            .heightIn(min = minHeight),
        verticalAlignment = Alignment.CenterVertically,
    ) {
        PropertyLabelChip(label, selected, keyframe = keyframe, expression = expression, onLongClick = onExpression, onClick = onSelect)
        Spacer(Modifier.width(ParamRowDims.Gap))
        Box(Modifier.weight(1f), contentAlignment = Alignment.CenterStart) { content() }
    }
}

// =============================================================================
// Interruptor e escolha
// =============================================================================

/**
 * O INTERRUPTOR (CupertinoSwitch da A.01): 51 × 31, ligado em `acao` #245D8C,
 * desligado em `campoAlto`; bola branca de 27 que desliza em 200 ms.
 */
val LocalToggleOffTrack = androidx.compose.runtime.compositionLocalOf<Color?> { null }

@Composable
fun AureaToggle(
    checked: Boolean,
    onCheckedChange: (Boolean) -> Unit,
    modifier: Modifier = Modifier,
    enabled: Boolean = true,
) {
    // Efeitos e 3D sem caixas: a chave menor (42 × 25), a mesma forma.
    val small = LocalAureaMin.current
    val knob = if (small) 21.dp else 27.dp
    val x by animateDpAsState(if (checked) (if (small) 19.dp else 22.dp) else 2.dp, tween(200), label = "toggle")
    Box(
        modifier
            .size(width = if (small) 42.dp else 51.dp, height = if (small) 25.dp else 31.dp)
            .alpha(if (enabled) 1f else 0.45f)
            .clip(RoundedCornerShape(15.5.dp))
            .background(if (checked) AureaColors.Action else LocalToggleOffTrack.current ?: AureaColors.ChipHigh)
            .tocavel(enabled = enabled, shrink = 1f) { onCheckedChange(!checked) },
    ) {
        Box(
            Modifier
                .offset(x = x, y = 2.dp)
                .size(knob)
                .shadow(2.dp, CircleShape)
                .background(Color.White, CircleShape),
        )
    }
}

/**
 * A ESCOLHA COM TUDO À VISTA (`_LinhaDeEscolha` da A.01): chips em fileira que
 * quebra linha, vão 6; aceso = `destaqueApagado` + texto `destaque`.
 */
@OptIn(ExperimentalLayoutApi::class)
@Composable
fun ChoiceChips(
    options: List<String>,
    selected: Int,
    onSelect: (Int) -> Unit,
    modifier: Modifier = Modifier,
) {
    FlowRow(
        modifier.padding(vertical = 6.dp),
        horizontalArrangement = Arrangement.spacedBy(6.dp),
        verticalArrangement = Arrangement.spacedBy(6.dp),
    ) {
        options.forEachIndexed { i, o ->
            val on = i == selected
            Box(
                Modifier
                    .clip(RoundedCornerShape(8.dp))
                    .background(if (on) AureaColors.AccentDim else AureaColors.Chip)
                    .tocavel(shrink = 1f) { onSelect(i) }
                    .padding(horizontal = 11.dp, vertical = 6.dp),
            ) {
                Text(o, style = AureaType.Base.merge(TextStyle(fontSize = 12.sp, color = if (on) AureaColors.Accent else AureaColors.Text)))
            }
        }
    }
}

// =============================================================================
// Ícones pintados do trilho (losango de keyframe e curva)
// =============================================================================

/**
 * O LOSANGO DO TRILHO [A] (`_DiamondKeyframePainter`): losango vazado com "+"
 * (sem marca aqui) ou "−" (há marca aqui). Três estados de cor, lidos do store:
 * parado = branco, animado sem marca aqui = `keyframe`, marca aqui = `destaque`.
 * Sem alvo = `#434956`.
 */
@Composable
fun KeyframeDiamondIcon(look: KeyframeLook, enabled: Boolean, modifier: Modifier = Modifier) {
    Canvas(modifier.size(22.dp)) {
        val color = when {
            !enabled -> AureaColors.RailDisabled
            look == KeyframeLook.KeyHere -> AureaColors.Accent
            look == KeyframeLook.Animated -> AureaColors.Keyframe
            else -> Color.White
        }
        val inset = 2.dp.toPx()
        val c = Offset(size.width / 2f, size.height / 2f)
        val p = Path().apply {
            moveTo(c.x, inset)
            lineTo(size.width - inset, c.y)
            lineTo(c.x, size.height - inset)
            lineTo(inset, c.y)
            close()
        }
        // 0.3.4: o traço fino do estilo dos ícones (AureaIconStyle.Line na caixa de 24), cantos redondos.
        val w = AureaIconStyle.Line * size.minDimension / 24f
        drawPath(p, color, style = Stroke(w, join = StrokeJoin.Round))
        val arm = 3.5.dp.toPx()
        drawLine(color, Offset(c.x - arm, c.y), Offset(c.x + arm, c.y), w, StrokeCap.Round)
        if (look != KeyframeLook.KeyHere) drawLine(color, Offset(c.x, c.y - arm), Offset(c.x, c.y + arm), w, StrokeCap.Round)
    }
}

/**
 * O ÍCONE DE CURVA DO TRILHO [A] (`_CurveIconPainter`): caixa arredondada a 50 %
 * + curva em S. Inativo `#434956`; animado `destaque`; senão muted.
 */
@Composable
fun CurveRailIcon(enabled: Boolean, animated: Boolean, modifier: Modifier = Modifier) {
    Canvas(modifier.size(20.dp)) {
        val color = when {
            !enabled -> AureaColors.RailDisabled
            animated -> AureaColors.Accent
            else -> AureaColors.Muted
        }
        val one = 1.dp.toPx()
        // 0.3.4: o traço fino do estilo dos ícones (AureaIconStyle.Line na caixa de 24).
        val w = AureaIconStyle.Line * size.minDimension / 24f
        drawRoundRect(
            color = color.copy(alpha = 0.5f),
            topLeft = Offset(one, one),
            size = Size(size.width - 2 * one, size.height - 2 * one),
            cornerRadius = CornerRadius(4.dp.toPx()),
            style = Stroke(w),
        )
        val p = Path().apply {
            moveTo(4.dp.toPx(), size.height - 5.dp.toPx())
            cubicTo(
                size.width * 0.45f, size.height - 5.dp.toPx(),
                size.width * 0.55f, 5.dp.toPx(),
                size.width - 4.dp.toPx(), 5.dp.toPx(),
            )
        }
        drawPath(p, color, style = Stroke(w, cap = StrokeCap.Round))
    }
}
