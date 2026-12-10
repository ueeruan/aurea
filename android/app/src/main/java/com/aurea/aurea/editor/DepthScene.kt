package com.aurea.aurea.editor

import android.app.Application
import androidx.annotation.StringRes
import androidx.compose.foundation.background
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.heightIn
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.selection.selectable
import androidx.compose.foundation.selection.selectableGroup
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.material3.LinearProgressIndicator
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableFloatStateOf
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.clip
import androidx.compose.ui.platform.testTag
import androidx.compose.ui.res.stringResource
import androidx.compose.ui.semantics.LiveRegionMode
import androidx.compose.ui.semantics.Role
import androidx.compose.ui.semantics.contentDescription
import androidx.compose.ui.semantics.heading
import androidx.compose.ui.semantics.liveRegion
import androidx.compose.ui.semantics.role
import androidx.compose.ui.semantics.semantics
import androidx.compose.ui.semantics.toggleableState
import androidx.compose.ui.state.ToggleableState
import androidx.compose.ui.text.TextStyle
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.text.style.TextAlign
import androidx.compose.ui.unit.dp
import androidx.compose.ui.unit.sp
import com.aurea.aurea.R
import com.aurea.aurea.engine.AureaEngine
import androidx.compose.material3.Slider
import androidx.compose.material3.SliderDefaults
import androidx.compose.ui.semantics.stateDescription
import com.aurea.aurea.ui.ds.AureaToggle
import com.aurea.aurea.ui.i18n.AppText
import com.aurea.aurea.ui.theme.AureaColors
import com.aurea.aurea.ui.theme.AureaType
import com.aurea.aurea.ui.theme.CupertinoGlyph
import com.aurea.aurea.ui.theme.CupertinoIcon
import com.aurea.aurea.ui.theme.tocavel
import kotlinx.coroutines.CoroutineScope
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.launch
import kotlinx.coroutines.withContext
import org.json.JSONObject

/**
 * 1.1.6 "Cena 3D (IA)" (par de `DepthSceneView.swift` no iOS): um toque monta a
 * cena pelo motor (`Engine::depth_scene`) — relevo 3D pela profundidade da IA,
 * o sujeito numa camada própria, câmera com movimento e a luz (Luz 3D no escuro
 * ou feixes e névoa). Tudo
 * vira camadas e efeitos comuns, editáveis depois; um Desfazer volta tudo.
 */
internal data class DepthSceneTarget(val layer: Long, val name: String?, val video: Boolean, val project: Long, val composition: Long)

/** O movimento da câmera; [requestValue] é o nome que o motor entende. */
internal enum class DepthSceneMove(val requestValue: String, @StringRes val title: Int) {
    None("none", R.string.depth_scene_move_none),
    Dolly("dolly", R.string.depth_scene_move_dolly),
    Truck("truck", R.string.depth_scene_move_truck),
    Orbit("orbit", R.string.depth_scene_move_orbit),
    Crane("crane", R.string.depth_scene_move_crane),
}

/** O estilo da luz; [requestValue] é o nome que o motor entende. */
internal enum class DepthSceneLight(val requestValue: String, @StringRes val title: Int) {
    Dark3d("dark3d", R.string.depth_scene_light_dark3d),
    Volumetric("volumetric", R.string.depth_scene_light_volumetric),
}

internal class DepthSceneState(
    private val app: Application,
    private val engine: AureaEngine,
    private val scope: CoroutineScope,
    private val stillCurrent: (DepthSceneTarget) -> Boolean,
) {
    var target by mutableStateOf<DepthSceneTarget?>(null)
        private set
    var separate by mutableStateOf(true)
    var light by mutableStateOf(true)
    var fog by mutableStateOf(true)
    var dust by mutableStateOf(true)
    var lightStyle by mutableStateOf(DepthSceneLight.Dark3d)
    var sweep by mutableStateOf(true)
    var light2 by mutableStateOf(false)
    var lens by mutableStateOf(true)
    var move by mutableStateOf(DepthSceneMove.Dolly)
    var strength by mutableFloatStateOf(50f)
    var depth by mutableFloatStateOf(50f)
    var running by mutableStateOf(false)
        private set
    var error by mutableStateOf<Int?>(null)
        private set

    fun open(source: DepthSceneTarget) {
        if (running) return
        target = source
        error = null
    }

    /** Enquanto monta, a folha fica: o motor termina sozinho (sem cancelamento parcial). */
    fun dismiss() {
        if (!running) target = null
    }

    /** O pedido JSON do motor (os nomes das camadas no idioma do app). */
    internal fun request(): String = JSONObject()
        .put("separate", separate)
        .put("light", light)
        .put("lightStyle", lightStyle.requestValue)
        .put("fog", light && lightStyle == DepthSceneLight.Volumetric && fog)
        .put("dust", light && lightStyle == DepthSceneLight.Volumetric && dust)
        .put("sweep", light && lightStyle == DepthSceneLight.Dark3d && sweep)
        .put("light2", light && lightStyle == DepthSceneLight.Dark3d && light2)
        .put("lens", move != DepthSceneMove.None && lens)
        .put("move", move.requestValue)
        .put("strength", strength.toDouble())
        .put("depth", depth.toDouble())
        .put("subjectName", AppText.get(app, R.string.depth_scene_subject))
        .put("cameraName", AppText.get(app, R.string.depth_scene_camera))
        .toString()

    fun start(onDone: (layer: Long, subject: Long, cameraKept: Boolean) -> Unit) {
        val source = target ?: return
        if (running) return
        if (!stillCurrent(source)) {
            error = R.string.depth_scene_error_source
            return
        }
        val body = request()
        running = true
        error = null
        scope.launch {
            val result = try {
                withContext(Dispatchers.Default) { JSONObject(engine.depthScene(source.layer, body)) }
            } catch (_: Exception) {
                null
            } finally {
                running = false
            }
            when {
                !stillCurrent(source) -> target = null
                result?.optBoolean("ok") == true -> {
                    target = null
                    onDone(result.optLong("layer"), result.optLong("subject"), result.optBoolean("cameraKept"))
                }
                else -> error = errorForCode(result?.optString("error"))
            }
        }
    }

    @StringRes
    private fun errorForCode(code: String?): Int = when (code) {
        "source", "media", "project" -> R.string.depth_scene_error_source
        "exists" -> R.string.depth_scene_error_exists
        "busy" -> R.string.depth_scene_error_busy
        else -> R.string.depth_scene_error_generic
    }
}

@Composable
internal fun DepthSceneSheet(state: DepthSceneState, onDone: (layer: Long, subject: Long, cameraKept: Boolean) -> Unit) {
    val target = state.target ?: return
    val enabled = !state.running
    ShellMenuSheet(onDismiss = state::dismiss) {
        Column(
            Modifier.fillMaxWidth()
                .padding(horizontal = 20.dp, vertical = 8.dp).testTag("depthScene.sheet"),
            verticalArrangement = Arrangement.spacedBy(12.dp),
        ) {
            Row(verticalAlignment = Alignment.CenterVertically, horizontalArrangement = Arrangement.spacedBy(8.dp)) {
                CupertinoIcon(CupertinoGlyph.Cube, 22.dp, AureaColors.Accent)
                Text(
                    stringResource(R.string.depth_scene_title),
                    Modifier.semantics { heading() },
                    style = AureaType.Base.merge(TextStyle(fontSize = 19.sp, fontWeight = FontWeight.W600, color = AureaColors.Text)),
                )
            }
            Text(
                stringResource(R.string.depth_scene_intro),
                style = AureaType.Base.merge(TextStyle(fontSize = 13.sp, color = AureaColors.Muted)),
            )
            if (!target.name.isNullOrBlank()) {
                Text(
                    target.name, maxLines = 1,
                    style = AureaType.Base.merge(TextStyle(fontSize = 13.sp, fontWeight = FontWeight.W600, color = AureaColors.Text)),
                )
            }
            SceneSwitch(R.string.depth_scene_separate, "depthScene.separate", state.separate, enabled) { state.separate = it }
            SceneSwitch(R.string.depth_scene_light, "depthScene.light", state.light, enabled) { state.light = it }
            if (state.light) {
                SceneChoices(
                    R.string.depth_scene_light_style, DepthSceneLight.entries, state.lightStyle, enabled,
                    tag = { "depthScene.lightStyle.${it.requestValue}" }, title = { it.title },
                ) { state.lightStyle = it }
                if (state.lightStyle == DepthSceneLight.Dark3d) {
                    SceneSwitch(R.string.depth_scene_sweep, "depthScene.sweep", state.sweep, enabled) { state.sweep = it }
                    SceneSwitch(R.string.depth_scene_light2, "depthScene.light2", state.light2, enabled) { state.light2 = it }
                } else {
                    SceneSwitch(R.string.depth_scene_fog, "depthScene.fog", state.fog, enabled) { state.fog = it }
                    SceneSwitch(R.string.depth_scene_dust, "depthScene.dust", state.dust, enabled) { state.dust = it }
                }
            }
            SceneChoices(
                R.string.depth_scene_move, DepthSceneMove.entries, state.move, enabled,
                tag = { "depthScene.move.${it.requestValue}" }, title = { it.title },
            ) { state.move = it }
            if (state.move != DepthSceneMove.None) {
                SceneSwitch(R.string.depth_scene_lens, "depthScene.lens", state.lens, enabled) { state.lens = it }
                SceneSlider(R.string.depth_scene_strength, "depthScene.strength", state.strength, enabled) { state.strength = it }
            }
            SceneSlider(R.string.depth_scene_depth, "depthScene.depth", state.depth, enabled) { state.depth = it }
            if (state.running) {
                Text(
                    stringResource(if (target.video && state.separate) R.string.depth_scene_running_video else R.string.depth_scene_running),
                    Modifier.semantics { liveRegion = LiveRegionMode.Polite },
                    style = AureaType.Base.merge(TextStyle(fontSize = 13.sp, color = AureaColors.Text)),
                )
                LinearProgressIndicator(Modifier.fillMaxWidth().testTag("depthScene.progress"), color = AureaColors.Accent)
            }
            state.error?.let { error ->
                Text(
                    stringResource(error),
                    Modifier.testTag("depthScene.error").semantics { liveRegion = LiveRegionMode.Polite },
                    style = AureaType.Base.merge(TextStyle(fontSize = 13.sp, color = AureaColors.Warning)),
                )
            }
            Row(Modifier.fillMaxWidth(), horizontalArrangement = Arrangement.spacedBy(8.dp)) {
                SceneButton(R.string.common_close, "depthScene.close", Modifier.weight(1f), primary = false, enabled = enabled, onClick = state::dismiss)
                SceneButton(R.string.depth_scene_action, "depthScene.start", Modifier.weight(1.65f), primary = true, enabled = enabled) {
                    state.start(onDone)
                }
            }
        }
    }
}

/** Escolha única em pílulas (movimento da câmera, estilo da luz). */
@Composable
private fun <T> SceneChoices(
    @StringRes heading: Int, items: List<T>, selected: T, enabled: Boolean,
    tag: (T) -> String, title: (T) -> Int, onSelect: (T) -> Unit,
) {
    Text(
        stringResource(heading),
        Modifier.semantics { heading() },
        style = AureaType.Base.merge(TextStyle(fontSize = 13.sp, fontWeight = FontWeight.W600, color = AureaColors.Text)),
    )
    Row(
        Modifier.fillMaxWidth().clip(RoundedCornerShape(12.dp)).background(AureaColors.Chip)
            .padding(4.dp).selectableGroup(),
        horizontalArrangement = Arrangement.spacedBy(4.dp),
    ) {
        items.forEach { item ->
            val active = selected == item
            Box(
                Modifier.weight(1f).heightIn(min = 48.dp).clip(RoundedCornerShape(9.dp))
                    .background(if (active) AureaColors.Accent else AureaColors.Chip)
                    .testTag(tag(item))
                    .selectable(active, enabled, role = Role.RadioButton) { onSelect(item) }
                    .padding(horizontal = 2.dp, vertical = 8.dp),
                contentAlignment = Alignment.Center,
            ) {
                Text(
                    stringResource(title(item)), textAlign = TextAlign.Center, maxLines = 2,
                    style = AureaType.Base.merge(TextStyle(
                        fontSize = 12.sp, fontWeight = FontWeight.W600,
                        color = if (active) AureaColors.OnAccent else AureaColors.Text,
                    )),
                )
            }
        }
    }
}

@Composable
private fun SceneSwitch(@StringRes title: Int, tag: String, value: Boolean, enabled: Boolean, onChange: (Boolean) -> Unit) {
    Row(Modifier.fillMaxWidth().heightIn(min = 48.dp), verticalAlignment = Alignment.CenterVertically) {
        val label = stringResource(title)
        Text(label, Modifier.weight(1f), style = AureaType.Base.merge(TextStyle(fontSize = 15.sp, color = AureaColors.Text)))
        AureaToggle(value, onChange, enabled = enabled, modifier = Modifier.testTag(tag).semantics {
            role = Role.Switch
            contentDescription = label
            toggleableState = ToggleableState(value)
        })
    }
}

@Composable
private fun SceneSlider(@StringRes title: Int, tag: String, value: Float, enabled: Boolean, onChange: (Float) -> Unit) {
    val label = stringResource(title)
    Column(Modifier.fillMaxWidth(), verticalArrangement = Arrangement.spacedBy(4.dp)) {
        Row(Modifier.fillMaxWidth()) {
            Text(label, Modifier.weight(1f), style = AureaType.Base.merge(TextStyle(fontSize = 14.sp, color = AureaColors.Text)))
            Text("${value.toInt()}%", style = AureaType.Base.merge(TextStyle(fontSize = 14.sp, color = AureaColors.Muted)))
        }
        // Slider comum (a régua dos efeitos não desenha dentro da folha modal).
        Slider(
            value = value.coerceIn(0f, 100f),
            onValueChange = { onChange(kotlin.math.round(it)) },
            valueRange = 0f..100f,
            enabled = enabled,
            colors = SliderDefaults.colors(
                thumbColor = AureaColors.Accent, activeTrackColor = AureaColors.Accent,
                inactiveTrackColor = AureaColors.Chip,
            ),
            modifier = Modifier.fillMaxWidth().heightIn(min = 44.dp).testTag(tag)
                .semantics { contentDescription = label; stateDescription = "${value.toInt()}%" },
        )
    }
}

@Composable
private fun SceneButton(
    @StringRes title: Int, tag: String, modifier: Modifier, primary: Boolean, enabled: Boolean = true, onClick: () -> Unit,
) {
    Box(
        modifier.heightIn(min = 48.dp).clip(RoundedCornerShape(11.dp))
            .background(if (primary && enabled) AureaColors.Accent else AureaColors.Chip).testTag(tag)
            .tocavel(enabled = enabled, role = Role.Button, onClick = onClick).padding(horizontal = 8.dp, vertical = 8.dp),
        contentAlignment = Alignment.Center,
    ) {
        val color = if (!enabled) AureaColors.Muted else if (primary) AureaColors.OnAccent else AureaColors.Text
        Text(stringResource(title), style = AureaType.Base.merge(TextStyle(fontSize = 14.sp, fontWeight = FontWeight.W600, color = color)))
    }
}
