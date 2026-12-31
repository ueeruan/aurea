package com.aurea.aurea.editor.panels

import androidx.compose.foundation.Canvas
import androidx.compose.foundation.ScrollState
import androidx.compose.foundation.gestures.awaitEachGesture
import androidx.compose.foundation.gestures.awaitFirstDown
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.aspectRatio
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.widthIn
import androidx.compose.foundation.verticalScroll
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.runtime.DisposableEffect
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.rememberUpdatedState
import androidx.compose.runtime.saveable.rememberSaveable
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.geometry.Offset
import androidx.compose.ui.graphics.Brush
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.graphics.drawscope.Stroke
import androidx.compose.ui.input.pointer.pointerInput
import androidx.compose.ui.platform.testTag
import androidx.compose.ui.res.stringResource
import androidx.compose.ui.semantics.CustomAccessibilityAction
import androidx.compose.ui.semantics.contentDescription
import androidx.compose.ui.semantics.customActions
import androidx.compose.ui.semantics.semantics
import androidx.compose.ui.semantics.stateDescription
import androidx.compose.ui.unit.dp
import com.aurea.aurea.R
import com.aurea.aurea.state.Shape3DInfo
import com.aurea.aurea.state.Text3DInfo
import com.aurea.aurea.ui.ds.minText
import com.aurea.aurea.ui.theme.AureaColors
import com.aurea.aurea.ui.theme.AureaSkin
import kotlin.math.PI
import kotlin.math.asin
import kotlin.math.cos
import kotlin.math.hypot
import kotlin.math.roundToInt
import kotlin.math.sin

// =============================================================================
// O PAINEL 3D SEM CAIXAS (31/12/2026): um painel só para o objeto, com tudo em abas de
// texto — Material · Cor · Imagem · Luz · Partes · (o que o objeto tiver) · Cena. As regras
// continuam no motor. Par do iOS: Panel3DMin.swift.
// =============================================================================

/** O que está aberto dentro da Cena quando outra tela pede (Chão, ou Luz/Efeitos/Qualidade). */
internal object Scene3DOpen { var fold by mutableStateOf<Tab3D?>(null) }

@Composable
internal fun Element3DMinPanel(
    env: PanelEnv, objectTabs: List<Tab3D>, text: Text3DInfo?, image: FloatArray?, shape: Shape3DInfo?, terrain: FloatArray?, imported: Boolean,
    chosen: Int, onChoose: (Int) -> Unit,
) {
    val store = env.store
    val tabs = objectTabs + Tab3D.Mood
    val wanted = Element3DRequest.face
    // Outra tela pediu um assunto (Cor, Objeto, Rig ou Cena): abre na aba dele.
    LaunchedEffect(wanted, objectTabs) {
        val now = tabs.firstOrNull { it.ordinal == chosen }
        val set = wanted.tabs ?: return@LaunchedEffect
        if (now == null || now !in set) tabs.firstOrNull { it in set }?.let { onChoose(it.ordinal) }
    }
    val picked = Tab3D.entries.getOrNull(chosen)
    // Luz, Chão, Efeitos e Qualidade da cena moram dentro da aba Cena.
    LaunchedEffect(picked) {
        if (picked in SceneTabs3D && picked != Tab3D.Mood) { Scene3DOpen.fold = picked; onChoose(Tab3D.Mood.ordinal) }
    }
    val tab = if (picked in SceneTabs3D) Tab3D.Mood else tabs.firstOrNull { it == picked } ?: tabs.first()
    LaunchedEffect(tab, store.primary) { Model3DKeys.clear() }
    DisposableEffect(Unit) { onDispose { Model3DKeys.clear(); Scene3DOpen.fold = null } }
    val name = store.editingLayers.firstOrNull { it.id == store.primary }?.name?.takeIf { it.isNotBlank() }
    PublishBarTitle(name)
    AmParams {
        val frameTabs = tabs.map {
            val label = when {
                it == Tab3D.Look || (it == Tab3D.Material && terrain != null) -> R.string.ui3d_tab_material
                it == Tab3D.Mood -> R.string.amin_scene
                else -> it.label
            }
            PanelTab(it.name, stringResource(label), glyph = it.glyph, tag = "panel3d.tab.${it.name.lowercase()}")
        }
        val pick: (String) -> Unit = { id ->
            tabs.firstOrNull { it.name == id }?.let { onChoose(it.ordinal); Element3DRequest.face = Face3D.of(it) }
        }
        if (tab == Tab3D.Sky && store.effects.any { it.typeId == effectTypeId(CLOUD3D_KEY) }) CloudSkyTab(env, FxHost(frameTabs, tab.name, pick) {})
        else PanelFrame(rail = PanelRail(onBack = env.onClose), modifier = Modifier.testTag("panel3d"), tabs = frameTabs, selectedTab = tab.name, onTab = pick, scrollContent = false) {
            if (tab == Tab3D.Sky) CloudSkyTab(env)
            else Column(Modifier.fillMaxSize().verticalScroll(remember(tab) { ScrollState(0) }).padding(bottom = 16.dp)) {
                if (text != null && com.aurea.aurea.effects.Text3DGate.locked()) Text3DLockedNotice { store.hyperLockedPrompt = true }
                when {
                    tab == Tab3D.Shadow -> LightMinPage(env)
                    tab == Tab3D.Mood -> SceneMinPage(env)
                    tab == Tab3D.Material && terrain != null -> { TerrainMaterialTab(env, terrain); LightMinPage(env) }
                    else -> androidx.compose.runtime.CompositionLocalProvider(
                        LocalMinTabTitles provides setOf(stringResource(R.string.ui3d_tab_material), stringResource(tab.label)),
                    ) { Tab3DContent(env, tab, objectTabs, null, text, image, shape, terrain, imported) }
                }
            }
        }
    }
}

/** A posição da luz na bola: giro e altura viram um ponto; atrás do objeto, o ponto fica vazado. */
internal object LightBallMath {
    /** (x, y) de −1 a 1 (y para baixo). */
    fun point(rotation: Float, elevation: Float): Offset {
        val r = rotation * PI.toFloat() / 180f
        val e = elevation.coerceIn(-90f, 90f) * PI.toFloat() / 180f
        return Offset(sin(r) * cos(e), -sin(e))
    }
    fun behind(rotation: Float): Boolean = cos(rotation * PI / 180.0) < -1e-4
    /** O giro e a altura do ponto tocado, na frente do objeto (fora da bola encosta na borda). */
    fun light(x: Float, y: Float): Pair<Float, Float> {
        val d = hypot(x, y)
        val k = if (d > 1f) 1f / d else 1f
        val e = asin((-y * k).coerceIn(-1f, 1f))
        val c = cos(e)
        val r = if (c < 1e-3f) 0f else asin((x * k / c).coerceIn(-1f, 1f))
        return (r * 180f / PI.toFloat()) to (e * 180f / PI.toFloat())
    }
}

/** A bola em que se arrasta a luz. */
@Composable
internal fun LightBall(rotation: Float, elevation: Float, lit: Boolean, enabled: Boolean, onStart: () -> Unit, onMove: (Float, Float) -> Unit, onEnd: () -> Unit, modifier: Modifier = Modifier) {
    val begin by rememberUpdatedState(onStart)
    val move by rememberUpdatedState(onMove)
    val end by rememberUpdatedState(onEnd)
    var live by remember { mutableStateOf<Pair<Float, Float>?>(null) }
    val (rot, ele) = live ?: (rotation to elevation)
    val label = stringResource(R.string.amin_light_position)
    val steps = listOf(R.string.amin_left to (-10f to 0f), R.string.amin_right to (10f to 0f), R.string.amin_up to (0f to 10f), R.string.amin_down to (0f to -10f)).map { (k, d) -> stringResource(k) to d }
    Canvas(
        modifier.aspectRatio(1f).testTag("panel3d.light.ball")
            .semantics {
                contentDescription = label
                stateDescription = "${rot.roundToInt()}°, ${ele.roundToInt()}°"
                if (enabled) customActions = steps.map { (name, d) ->
                    CustomAccessibilityAction(name) { begin(); move(rotation + d.first, (elevation + d.second).coerceIn(-90f, 90f)); end(); true }
                }
            }
            .pointerInput(enabled) {
                if (!enabled) return@pointerInput
                awaitEachGesture {
                    val down = awaitFirstDown()
                    val radius = size.width / 2f * 0.92f
                    fun at(p: Offset) = LightBallMath.light((p.x - size.width / 2f) / radius, (p.y - size.height / 2f) / radius)
                    begin()
                    try {
                        var p = down.position
                        down.consume()
                        while (true) {
                            val v = at(p); live = v; move(v.first, v.second)
                            val e = awaitPointerEvent()
                            val c = e.changes.firstOrNull { it.id == down.id } ?: break
                            c.consume()
                            if (!c.pressed) break
                            p = c.position
                        }
                    } finally { live = null; end() }
                }
            },
    ) {
        val r = size.minDimension / 2f * 0.92f
        val at = LightBallMath.point(rot, ele)
        val behind = LightBallMath.behind(rot)
        val spot = center + Offset(at.x * r * 0.72f, at.y * r * 0.72f)
        val bright = if (behind) 0.25f else if (lit) 1f else 0.55f
        drawCircle(
            Brush.radialGradient(
                0f to Color(0xFFF1F5FA).copy(alpha = bright).compositeOverGray(), 0.45f to Color(0xFF8D9AA9), 1f to Color(0xFF2B3641),
                center = spot, radius = r * 1.75f,
            ), r, center,
        )
        val knob = center + Offset(at.x * r * 0.86f, at.y * r * 0.86f)
        if (behind) drawCircle(AureaSkin.brand, 8.dp.toPx(), knob, style = Stroke(2.5.dp.toPx()))
        else { drawCircle(AureaSkin.brand, 10.dp.toPx(), knob); drawCircle(Color.White, 6.dp.toPx(), knob) }
    }
}

private fun Color.compositeOverGray(): Color {
    val g = 0x5C / 255f
    return Color(red * alpha + g * (1 - alpha), green * alpha + g * (1 - alpha), blue * alpha + g * (1 - alpha))
}

/** Imagem da aba Luz: a bola à esquerda e os ajustes à direita (estreito demais: um embaixo do outro). */
@Composable
internal fun LightMinFrame(ball: @Composable (Modifier) -> Unit, rows: @Composable () -> Unit) {
    Row(Modifier.fillMaxWidth().padding(top = 4.dp), verticalAlignment = Alignment.CenterVertically) {
        Column(Modifier.weight(0.36f).padding(start = 12.dp), horizontalAlignment = Alignment.CenterHorizontally) {
            ball(Modifier.widthIn(max = 150.dp).fillMaxWidth())
            Text(stringResource(R.string.amin_drag_light), maxLines = 1, style = minText(false, 12f), modifier = Modifier.padding(top = 6.dp))
        }
        Column(Modifier.weight(0.64f)) { rows() }
    }
}
