package com.aurea.aurea.editor

import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.offset
import androidx.compose.foundation.layout.size
import androidx.compose.foundation.layout.width
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.derivedStateOf
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableFloatStateOf
import androidx.compose.runtime.mutableIntStateOf
import androidx.compose.runtime.mutableLongStateOf
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.setValue
import androidx.compose.runtime.withFrameMillis
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.alpha
import androidx.compose.ui.geometry.Offset
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.graphics.drawscope.DrawScope
import androidx.compose.ui.graphics.drawscope.Stroke
import androidx.compose.ui.input.pointer.AwaitPointerEventScope
import androidx.compose.ui.input.pointer.PointerInputChange
import androidx.compose.ui.platform.LocalDensity
import androidx.compose.ui.platform.testTag
import androidx.compose.ui.res.stringResource
import androidx.compose.ui.semantics.contentDescription
import androidx.compose.ui.semantics.liveRegion
import androidx.compose.ui.semantics.LiveRegionMode
import androidx.compose.ui.semantics.semantics
import androidx.compose.ui.semantics.stateDescription
import androidx.compose.ui.text.TextStyle
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.text.style.TextAlign
import androidx.compose.ui.unit.IntOffset
import androidx.compose.ui.unit.dp
import androidx.compose.ui.unit.sp
import com.aurea.aurea.R
import com.aurea.aurea.editor.panels.effectTypeId
import com.aurea.aurea.editor.panels.paramOf
import com.aurea.aurea.editor.panels.stagePointEligible
import com.aurea.aurea.editor.panels.typeOf
import com.aurea.aurea.editor.panels.writeParamVector
import com.aurea.aurea.engine.EffectParam
import com.aurea.aurea.ui.theme.LayerType
import com.aurea.aurea.engine.ParamControl
import com.aurea.aurea.engine.ParamType
import com.aurea.aurea.state.EditorStore
import com.aurea.aurea.ui.ds.FxParamMath
import com.aurea.aurea.ui.theme.AureaColors
import com.aurea.aurea.ui.theme.AureaType
import com.aurea.aurea.ui.theme.CupertinoGlyph
import com.aurea.aurea.ui.theme.CupertinoIcon
import kotlin.math.hypot
import kotlin.math.roundToInt

/**
 * PARÂMETRO DE EFEITO ATIVO NO PREVIEW.
 *
 * Omega efeitos (0.3.2, área 07, P1-2), como a referência (`EditActivity.bL`,
 * `lG.Pl3`/`lG.Q`): tocar no rótulo (ou num eixo) de um ponto, XYZ ou orientação
 * ATIVA o parâmetro. Aparece no centro do preview o GUIA "deslize para ajustar"
 * com o nome do parâmetro, e QUALQUER arrasto no preview (fora das alças das
 * outras ferramentas) ajusta o valor de forma RELATIVA:
 *
 *  - ponto em fração da camada (`kParamRelative`): a variação do dedo em fração
 *    da camada — o ponto segue o dedo (homografia da caixa da camada, exata com
 *    a camada girada em 3D);
 *  - outros pontos: Δ px de tela × passo do motor (regra da referência);
 *  - XYZ: os dois primeiros componentes;
 *  - orientação: trackball sobre α/β/γ ([FxParamMath.trackball]).
 *
 * Um passo de desfazer por gesto. Tocar sem arrastar SAI do modo. A alça do
 * ponto relativo (P1-5 antigo) fica como MARCADOR: arrastar nela continua
 * absoluto. Palco 3D seco: o modo só existe com o parâmetro ativo.
 * Par do iOS: `SaberStage.swift` (`EffectPointStageOverlay`) e `EditorView.swift`.
 */
internal object EffectPointStage {
    var layer by mutableLongStateOf(0L)
    var effect by mutableIntStateOf(-1)
    var param by mutableIntStateOf(-1)
    /** Eixo escolhido (Point/XYZ) e o controle do motor (Point, Xyz, Orientation). */
    var component by mutableIntStateOf(0)
    var control by mutableIntStateOf(ParamControl.POINT)

    /** Guia: rótulo, tempos e um contador que redispara a animação. */
    var guideLabel by mutableStateOf("")
    var guide by mutableStateOf(FxParamMath.Guide.Short)
    var guideToken by mutableLongStateOf(0L)

    fun show(layerId: Long, effectId: Int, paramIndex: Int, axis: Int = 0, kind: Int = ParamControl.POINT) {
        layer = layerId
        effect = effectId
        param = paramIndex
        component = axis
        control = kind
    }

    /** Mostra o guia "deslize para ajustar" com o nome do parâmetro. */
    fun showGuide(label: String, duration: FxParamMath.Guide) {
        guideLabel = label
        guide = duration
        guideToken++
    }

    fun hide() {
        param = -1
        guideToken++   // apaga o guia que ainda estivesse na tela
        guideLabel = ""
    }

    /** O parâmetro ativo é este? */
    fun isActive(layerId: Long?, effectId: Int, paramIndex: Int): Boolean =
        param >= 0 && layerId != null && layer == layerId && effect == effectId && param == paramIndex
}

/** Parâmetro que pode ser ativado no preview: ponto 2D/3D visível. */
internal fun effectParamDraggable(type: Int, flags: Int): Boolean =
    (type == ParamType.POINT2D || type == ParamType.POINT3D) && (flags and ParamType.FLAG_HIDDEN) == 0

/** O modo "ajustar parâmetro" vale agora? (camada única, livre, parâmetro ativo existente). */
internal fun effectParamDragActive(store: EditorStore): Boolean {
    val s = EffectPointStage
    if (s.param < 0 || s.effect < 0 || store.selection.size != 1 || store.primary != s.layer) return false
    val d = store.detail ?: return false
    if (d.id != s.layer || d.locked) return false
    val p = store.paramOf(s.effect, s.param) ?: return false
    return effectParamDraggable(p.type, p.flags) && p.enabled
}

/** A alça (marcador) do ponto ativo está no palco? (ponto em fração da camada). */
internal fun effectPointActive(store: EditorStore): Boolean {
    if (!effectParamDragActive(store)) return false
    val s = EffectPointStage
    val p = store.paramOf(s.effect, s.param) ?: return false
    if (!stagePointEligible(p.type, p.flags) || s.control == ParamControl.ORIENTATION) return false
    // O Saber (núcleo único) já desenha os dois pontos dele.
    if (saberActive(store) && s.effect == SaberStage.effect && (s.param == SaberStage.START || s.param == SaberStage.END)) return false
    return true
}

/** O ponto ativo na tela (px do palco), ou nulo. */
private fun effectPointScreen(store: EditorStore, m: StageMapper): Offset? {
    val c = saberCorners(store, m) ?: return null
    val v = store.paramOf(EffectPointStage.effect, EffectPointStage.param)?.value ?: return null
    if (v.size < 2 || !v[0].isFinite() || !v[1].isFinite()) return null
    val p = FloatArray(2)
    saberUvToComp(c, v[0], v[1], p)
    return Offset(m.sx(p[0]), m.sy(p[1]))
}

private val PointInk = Color(0xFF6FC3FF)

/** Liquid Glass: com um dos dois centros ativo, o canto da peça muda o tamanho. */
internal val LiquidGlassType = effectTypeId("aurea.stylize.liquid_lens")
private const val GLASS_SHAPE = 0
private const val GLASS_CENTER = 2
private const val GLASS_WIDTH = 3
private const val GLASS_CENTER_B = 17
private const val GLASS_WIDTH_B = 18
private const val GLASS_SHAPE_LAYER = 21

/** A peça ativa: centro e meia caixa em fração da camada, e quanto 1% vale em cada eixo. */
private class GlassBox(val width: EffectParam, val height: EffectParam, val u: Float, val v: Float,
                       val halfU: Float, val halfV: Float, val unitU: Float, val unitV: Float, val circle: Boolean)

private fun glassBox(store: EditorStore, m: StageMapper): GlassBox? {
    val s = EffectPointStage
    if (!effectPointActive(store) || store.typeOf(s.effect) != LiquidGlassType) return null
    val second = s.param == GLASS_CENTER_B
    if (!second && s.param != GLASS_CENTER) return null
    val d = store.detail ?: return null
    val shape = store.paramOf(s.effect, GLASS_SHAPE)?.value?.firstOrNull()?.roundToInt() ?: return null
    // A forma vem da camada, da máscara ou de outra camada: não há caixa para arrastar.
    if (shape == 4 || (store.paramOf(s.effect, GLASS_SHAPE_LAYER)?.value?.firstOrNull() ?: 0f) != 0f) return null
    if (shape == 0 && (d.kind == LayerType.Text.kind || (d.kind == LayerType.Shape.kind && !d.adjustment) || (d.adjustment && d.maskCount > 0))) return null
    val first = if (second) GLASS_WIDTH_B else GLASS_WIDTH
    val width = store.paramOf(s.effect, first) ?: return null
    val height = store.paramOf(s.effect, first + 1) ?: return null
    val center = store.paramOf(s.effect, s.param)?.value ?: return null
    val lw = if (d.adjustment) m.compW else d.sourceWidth.toFloat()
    val lh = if (d.adjustment) m.compH else d.sourceHeight.toFloat()
    if (!(lw > 0f) || !(lh > 0f) || center.size < 2) return null
    val side = minOf(lw, lh) * 0.01f
    var w = width.value.firstOrNull() ?: return null
    var h = height.value.firstOrNull() ?: return null
    if (!w.isFinite() || !h.isFinite()) return null
    if (shape == 3) { w = kotlin.math.sqrt(maxOf(w * h, 0f)); h = w }
    return GlassBox(width, height, center[0], center[1], w * side / lw * 0.5f, h * side / lh * 0.5f, side / lw, side / lh, shape == 3)
}

private fun glassScreen(c: FloatArray, m: StageMapper, u: Float, v: Float): Offset {
    val p = FloatArray(2)
    saberUvToComp(c, u, v, p)
    return Offset(m.sx(p[0]), m.sy(p[1]))
}

/** A alça no canto de baixo à direita; numa peça pequena ela se afasta do centro para caber o dedo. */
private fun glassHandle(c: FloatArray, m: StageMapper, box: GlassBox, apart: Float): Offset {
    val center = glassScreen(c, m, box.u, box.v)
    val corner = glassScreen(c, m, box.u + box.halfU, box.v + box.halfV)
    val way = corner - center
    val length = way.getDistance()
    return when {
        length >= apart -> corner
        length > 0.5f -> center + way * (apart / length)
        else -> center + Offset(apart, apart) * 0.7071f
    }
}

private fun DrawScope.drawGlassBox(store: EditorStore, m: StageMapper) {
    val box = glassBox(store, m) ?: return
    val c = saberCorners(store, m) ?: return
    val path = androidx.compose.ui.graphics.Path()
    for ((i, k) in listOf(-1f to -1f, 1f to -1f, 1f to 1f, -1f to 1f).withIndex()) {
        val p = glassScreen(c, m, box.u + box.halfU * k.first, box.v + box.halfV * k.second)
        if (i == 0) path.moveTo(p.x, p.y) else path.lineTo(p.x, p.y)
    }
    path.close()
    val dash = androidx.compose.ui.graphics.PathEffect.dashPathEffect(floatArrayOf(5.dp.toPx(), 5.dp.toPx()))
    drawPath(path, ShellColors.OutlineUnder, style = Stroke(2.5.dp.toPx(), pathEffect = dash))
    drawPath(path, Color.White.copy(alpha = 0.8f), style = Stroke(1.dp.toPx(), pathEffect = dash))
    val o = glassHandle(c, m, box, 52.dp.toPx())
    drawCircle(ShellColors.OutlineUnder, 9.dp.toPx(), o)
    drawCircle(Color.White, 7.dp.toPx(), o)
    drawCircle(PointInk, 4.dp.toPx(), o)
}

/** O dedo caiu na alça de tamanho do vidro? */
internal fun pickGlassSize(store: EditorStore, m: StageMapper, x: Float, y: Float, reach: Float, apart: Float): Boolean {
    val box = glassBox(store, m) ?: return false
    val c = saberCorners(store, m) ?: return false
    val o = glassHandle(c, m, box, apart)
    return hypot(x - o.x, y - o.y) < reach
}

/** Arrasto do canto: largura e altura juntas, com o centro parado. Um passo de desfazer. */
internal suspend fun AwaitPointerEventScope.glassSizeGesture(store: EditorStore, m: StageMapper, down: PointerInputChange) {
    val c = saberCorners(store, m) ?: return
    val start = glassBox(store, m) ?: return
    val effect = EffectPointStage.effect
    down.consume()
    val from = FloatArray(2)
    val uv = FloatArray(2)
    if (!saberCompToUv(c, m.cx(down.position.x), m.cy(down.position.y), from)) return
    var began = false
    try {
        while (true) {
            val e = awaitPointerEvent()
            val ch = e.changes.firstOrNull { it.id == down.id } ?: break
            ch.consume()
            if (!ch.pressed) break
            if (!m.valid || !saberCompToUv(c, m.cx(ch.position.x), m.cy(ch.position.y), uv)) continue
            var w = (start.halfU + uv[0] - from[0]) * 2f / start.unitU
            var h = (start.halfV + uv[1] - from[1]) * 2f / start.unitV
            if (!w.isFinite() || !h.isFinite()) continue
            if (start.circle) { w = maxOf(w, h); h = w }
            val width = store.paramOf(effect, start.width.index) ?: continue
            val height = store.paramOf(effect, start.height.index) ?: continue
            if (!began) { store.beginGesture("tamanho do vidro"); began = true }
            store.setEffectParam(effect, width, w.coerceIn(width.hardMin, width.hardMax))
            store.setEffectParam(effect, height, h.coerceIn(height.hardMin, height.hardMax))
        }
    } finally {
        if (began) store.endGesture()
    }
}

/** Alça: anel com miolo e cruz fina (lê como "posição", não como o anel do Saber). */
internal fun DrawScope.drawEffectPointOverlay(store: EditorStore, m: StageMapper) {
    store.playhead   // andar o cabeçote redesenha (ponto animado)
    drawGlassBox(store, m)
    val o = effectPointScreen(store, m) ?: return
    val r = 9.dp.toPx()
    val under = ShellColors.OutlineUnder
    val arm = r + 6.dp.toPx()
    drawLine(under, Offset(o.x - arm, o.y), Offset(o.x + arm, o.y), 3.dp.toPx())
    drawLine(under, Offset(o.x, o.y - arm), Offset(o.x, o.y + arm), 3.dp.toPx())
    drawLine(Color.White, Offset(o.x - arm, o.y), Offset(o.x - r, o.y), 1.5.dp.toPx())
    drawLine(Color.White, Offset(o.x + r, o.y), Offset(o.x + arm, o.y), 1.5.dp.toPx())
    drawLine(Color.White, Offset(o.x, o.y - arm), Offset(o.x, o.y - r), 1.5.dp.toPx())
    drawLine(Color.White, Offset(o.x, o.y + r), Offset(o.x, o.y + arm), 1.5.dp.toPx())
    drawCircle(under, r + 2.dp.toPx(), o)
    drawCircle(PointInk, r - 1.dp.toPx(), o, style = Stroke(2.5.dp.toPx()))
    drawCircle(PointInk, 3.dp.toPx(), o)
}

/** O dedo caiu na alça? */
internal fun pickEffectPoint(store: EditorStore, m: StageMapper, x: Float, y: Float, reach: Float): Boolean {
    val o = effectPointScreen(store, m) ?: return false
    return hypot(x - o.x, y - o.y) < reach
}

/** Arrasto da alça (absoluto). Chamado com o primeiro toque; consome até o dedo subir. */
internal suspend fun AwaitPointerEventScope.effectPointGesture(store: EditorStore, m: StageMapper, down: PointerInputChange) {
    val effect = EffectPointStage.effect
    val index = EffectPointStage.param
    val c = saberCorners(store, m) ?: return
    down.consume()
    val uv = FloatArray(2)
    var began = false
    try {
        while (true) {
            val e = awaitPointerEvent()
            val ch = e.changes.firstOrNull { it.id == down.id } ?: break
            ch.consume()
            if (!ch.pressed) break
            if (!m.valid || !saberCompToUv(c, m.cx(ch.position.x), m.cy(ch.position.y), uv)) continue
            val param = store.paramOf(effect, index) ?: continue
            if (!began) { store.beginGesture("mover ponto do efeito"); began = true }
            store.setEffectPoint(effect, param, uv[0], uv[1])
        }
    } finally {
        // O palco pode sair da tela no meio do arrasto (girar, voltar): sem fechar, as próximas edições virariam um desfazer só.
        if (began) store.endGesture()
    }
}

/**
 * Omega efeitos (P1-2): ARRASTO RELATIVO em qualquer lugar do preview com o
 * parâmetro ativo. Passou do [slop] = gesto (um passo de desfazer); soltou sem
 * andar = toque, que sai do modo.
 */
internal suspend fun AwaitPointerEventScope.effectParamRelativeGesture(
    store: EditorStore,
    m: StageMapper,
    down: PointerInputChange,
    slop: Float,
) {
    val s = EffectPointStage
    val effect = s.effect
    val index = s.param
    val control = s.control
    val first = store.paramOf(effect, index) ?: return
    val start = first.value.copyOf()
    val relative = (first.flags and ParamType.FLAG_RELATIVE) != 0
    val corners = saberCorners(store, m)
    val uv0 = FloatArray(2)
    val uv = FloatArray(2)
    val hasUv = relative && corners != null && saberCompToUv(corners, m.cx(down.position.x), m.cy(down.position.y), uv0)
    val step = if (first.step > 0f && first.step.isFinite()) first.step else 1f
    var moved = false
    var began = false
    var prev = down.position
    down.consume()
    fun norm(p: Offset): Offset {
        val w = m.compW.takeIf { it > 0f } ?: 1f
        val h = m.compH.takeIf { it > 0f } ?: 1f
        return Offset(m.cx(p.x) / w * 2f - 1f, m.cy(p.y) / h * 2f - 1f)
    }
    try {
        while (true) {
            val e = awaitPointerEvent()
            val ch = e.changes.firstOrNull { it.id == down.id } ?: break
            if (!ch.pressed) break
            if (!moved) {
                if ((ch.position - down.position).getDistance() < slop) continue
                moved = true
            }
            ch.consume()
            if (!m.valid) continue
            val param = store.paramOf(effect, index) ?: continue
            if (!began) {
                store.beginGesture("ajustar ${param.label}")
                began = true
            }
            when {
                control == ParamControl.ORIENTATION && param.type == ParamType.POINT3D -> {
                    val a = norm(prev)
                    val b = norm(ch.position)
                    prev = ch.position
                    val v = param.value
                    val r = FxParamMath.trackball(v[0], v[1], v[2], a.x, a.y, b.x, b.y)
                    store.writeParamVector(effect, param, floatArrayOf(r[0], r[1], r[2], v.getOrElse(3) { 0f }))
                }
                hasUv && corners != null -> {
                    if (!saberCompToUv(corners, m.cx(ch.position.x), m.cy(ch.position.y), uv)) continue
                    store.setEffectPoint(effect, param, start[0] + (uv[0] - uv0[0]), start[1] + (uv[1] - uv0[1]))
                }
                else -> {
                    // Referência: valor + (dx, dy em px de tela) × passo.
                    val dx = (ch.position.x - down.position.x) * step
                    val dy = (ch.position.y - down.position.y) * step
                    store.setEffectPoint(effect, param, start[0] + dx, start[1] + dy)
                }
            }
        }
    } finally {
        if (began) store.endGesture()
    }
    if (!began && !moved) s.hide()
}

/**
 * Nó de acessibilidade da alça (o desenho mora no Canvas do palco): mesmo id do
 * iOS, `stage.effect_point`, com o nome do parâmetro e a dica do gesto.
 */
@Composable
internal fun EffectPointA11y(store: EditorStore, m: StageMapper) {
    // Derivados: o detalhe muda a cada quadro da reprodução; o nó só recompõe
    // quando a alça aparece/some ou troca de parâmetro.
    val active by remember(store) { derivedStateOf { effectPointActive(store) } }
    if (!active) return
    val name by remember(store) {
        derivedStateOf { store.paramOf(EffectPointStage.effect, EffectPointStage.param)?.label.orEmpty() }
    }
    val label = stringResource(R.string.fxui_stage_point, name)
    val hint = stringResource(R.string.fxui_stage_point_hint)
    val half = with(LocalDensity.current) { 22.dp.toPx() }
    Box(
        Modifier
            .offset {
                val o = if (m.valid) effectPointScreen(store, m) else null
                if (o == null) IntOffset(-10000, -10000) else IntOffset((o.x - half).roundToInt(), (o.y - half).roundToInt())
            }
            .size(44.dp)
            .testTag("stage.effect_point")
            .semantics {
                contentDescription = label
                stateDescription = hint
            },
    )
    val glass by remember(store) { derivedStateOf { store.typeOf(EffectPointStage.effect) == LiquidGlassType } }
    if (!glass) return
    val sizeLabel = stringResource(R.string.fxlg_size_handle)
    val sizeHint = stringResource(R.string.fxlg_size_hint)
    val apart = with(LocalDensity.current) { 52.dp.toPx() }
    Box(
        Modifier
            .offset {
                val c = if (m.valid) saberCorners(store, m) else null
                val box = if (c != null) glassBox(store, m) else null
                if (c == null || box == null) IntOffset(-10000, -10000)
                else glassHandle(c, m, box, apart).let { IntOffset((it.x - half).roundToInt(), (it.y - half).roundToInt()) }
            }
            .size(44.dp)
            .testTag("stage.glass_size")
            .semantics {
                contentDescription = sizeLabel
                stateDescription = sizeHint
            },
    )
}

/**
 * O GUIA "DESLIZE PARA AJUSTAR" no centro do preview (referência:
 * `previewSwipeGuide*`): glifo de deslizar + "Deslize para ajustar" 10 sp no
 * texto + o nome do parâmetro 10 sp negrito no destaque. Tempos
 * [FxParamMath.Guide]: entra, espera, sai. Id `stage.effect.guide`.
 */
@Composable
internal fun EffectParamGuide(modifier: Modifier = Modifier) {
    val token = EffectPointStage.guideToken
    val label = EffectPointStage.guideLabel
    val kind = EffectPointStage.guide
    var alpha by remember { mutableFloatStateOf(0f) }
    LaunchedEffect(token) {
        if (label.isEmpty()) {
            alpha = 0f
            return@LaunchedEffect
        }
        val begin = withFrameMillis { it }
        while (true) {
            val t = withFrameMillis { it } - begin
            alpha = kind.alphaAt(t)
            if (t >= kind.total) break
        }
        alpha = 0f
    }
    if (alpha <= 0f || label.isEmpty()) return
    val text = stringResource(R.string.om_fx_swipe_to_adjust)
    Box(modifier.fillMaxSize(), contentAlignment = Alignment.Center) {
        Column(
            Modifier
                .alpha(alpha)
                .width(100.dp)
                .testTag("stage.effect.guide")
                .semantics(mergeDescendants = true) {
                    contentDescription = "$text · $label"
                    liveRegion = LiveRegionMode.Polite
                },
            horizontalAlignment = Alignment.CenterHorizontally,
            verticalArrangement = Arrangement.spacedBy(2.dp),
        ) {
            CupertinoIcon(CupertinoGlyph.ArrowLeftRight, 22.dp, AureaColors.Text)
            Text(
                text,
                style = AureaType.Base.merge(TextStyle(fontSize = 10.sp, color = AureaColors.Text, textAlign = TextAlign.Center)),
            )
            Text(
                label,
                maxLines = 1,
                style = AureaType.Base.merge(
                    TextStyle(fontSize = 10.sp, fontWeight = FontWeight.Bold, color = AureaColors.Accent, textAlign = TextAlign.Center),
                ),
            )
        }
    }
}
