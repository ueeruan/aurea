package com.aurea.aurea.editor

import android.app.Application
import androidx.annotation.StringRes
import androidx.compose.foundation.background
import androidx.compose.foundation.border
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.ExperimentalLayoutApi
import androidx.compose.foundation.layout.FlowRow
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
import androidx.compose.runtime.mutableIntStateOf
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
import androidx.compose.ui.text.style.TextOverflow
import androidx.compose.ui.unit.dp
import androidx.compose.ui.unit.sp
import com.aurea.aurea.R
import com.aurea.aurea.engine.AureaEngine
import com.aurea.aurea.ui.ds.AureaToggle
import com.aurea.aurea.ui.i18n.AppText
import com.aurea.aurea.ui.theme.AureaColors
import com.aurea.aurea.ui.theme.AureaType
import com.aurea.aurea.ui.theme.CupertinoGlyph
import com.aurea.aurea.ui.theme.CupertinoIcon
import com.aurea.aurea.ui.theme.tocavel
import java.util.concurrent.atomic.AtomicBoolean
import kotlinx.coroutines.CancellationException
import kotlinx.coroutines.CoroutineScope
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.delay
import kotlinx.coroutines.isActive
import kotlinx.coroutines.launch
import kotlinx.coroutines.withContext
import org.json.JSONArray
import org.json.JSONObject

internal data class AreaDeepLightTarget(val layer: Long?, val name: String?, val project: Long, val composition: Long)

internal const val AREA_DEEP_LIGHT_MAP_OUTPUT = 9

internal enum class AreaDeepLightMode(val requestValue: String, @StringRes val title: Int) {
    Relight("relight", R.string.deep_light_tab_relight),
    Passes("passes", R.string.deep_light_tab_passes),
    Cinematic("cinematic", R.string.deep_light_tab_cinematic),
    Maps("maps", R.string.deep_light_tab_maps);

    val generatesPasses: Boolean get() = this == Passes || this == Cinematic
}

internal val areaDeepLightPassNames = listOf(
    R.string.deep_light_pass_source,
    R.string.deep_light_pass_alpha,
    R.string.deep_light_pass_depth,
    R.string.deep_light_pass_normal,
    R.string.deep_light_pass_base_color,
    R.string.deep_light_pass_roughness,
    R.string.deep_light_pass_specular,
    R.string.deep_light_pass_metallic,
)

internal class AreaDeepLightState(
    private val app: Application,
    private val engine: AureaEngine,
    private val scope: CoroutineScope,
    private val stillCurrent: (AreaDeepLightTarget) -> Boolean,
) {
    var target by mutableStateOf<AreaDeepLightTarget?>(null)
        private set
    var mode by mutableStateOf(AreaDeepLightMode.Relight)
        private set
    var useScene by mutableStateOf(false)
    private var hideStandardBackground by mutableStateOf(false)
    private var hideCinematicBackground by mutableStateOf(true)
    var hideBackground: Boolean
        get() = if (mode == AreaDeepLightMode.Cinematic) hideCinematicBackground else hideStandardBackground
        set(value) {
            if (mode == AreaDeepLightMode.Cinematic) hideCinematicBackground = value
            else hideStandardBackground = value
        }
    var running by mutableStateOf(false)
        private set
    var cancelling by mutableStateOf(false)
        private set
    var progress by mutableIntStateOf(0)
        private set
    var error by mutableStateOf<Int?>(null)
        private set
    private val cancelRequested = AtomicBoolean(false)

    fun open(source: AreaDeepLightTarget) {
        if (running) return
        target = source
        mode = AreaDeepLightMode.Relight
        useScene = source.layer == null
        hideStandardBackground = false
        hideCinematicBackground = true
        error = null
    }

    fun dismiss() {
        if (running) cancel() else target = null
    }

    fun cancel() {
        if (!running || cancelRequested.getAndSet(true)) return
        cancelling = true
        engine.areaDeepLightProgress(cancel = true)
    }

    fun chooseMode(value: AreaDeepLightMode) {
        if (running || mode == value || (value == AreaDeepLightMode.Cinematic && target?.layer == null)) return
        mode = value
        error = null
    }

    fun start(
        onMaps: (layer: Long) -> Boolean,
        onDone: (group: Long, foreground: Long, contentFrame: Long, mode: AreaDeepLightMode) -> Unit,
    ) {
        val source = target ?: return
        if (running) return
        if (!stillCurrent(source)) {
            error = R.string.deep_light_error_source
            return
        }
        if (mode == AreaDeepLightMode.Maps) {
            val layer = source.layer ?: return
            if (onMaps(layer)) target = null else error = R.string.deep_light_maps_error
            return
        }
        val output = mode
        val passes = output.generatesPasses
        val cinematic = output == AreaDeepLightMode.Cinematic
        val layer = if (useScene && !cinematic) 0L else source.layer ?: return
        val groupName = when (output) {
            AreaDeepLightMode.Cinematic -> R.string.deep_light_tab_cinematic
            AreaDeepLightMode.Passes -> R.string.deep_light_tab_passes
            else -> R.string.deep_light_title
        }
        val request = JSONObject()
            .put("groupName", AppText.get(app, groupName))
            .put("passOutput", if (passes) AreaDeepLightMode.Passes.requestValue else output.requestValue)
            .put("relightName", AppText.get(app, R.string.deep_light_tab_relight))
            .put("foregroundName", AppText.get(app, R.string.deep_light_foreground))
            .put("backgroundName", AppText.get(app, R.string.deep_light_background))
            .put("foregroundOnly", hideBackground)
            .apply {
                if (cinematic) {
                    put("cinematic", true)
                    put("stageName", AppText.get(app, R.string.deep_light_cinematic_stage))
                    put("particlesName", AppText.get(app, R.string.deep_light_cinematic_particles))
                    put("gradeName", AppText.get(app, R.string.deep_light_cinematic_grade))
                }
                if (passes) put("passNames", JSONArray(areaDeepLightPassNames.map { AppText.get(app, it) }))
            }
            .toString()
        running = true
        cancelling = false
        cancelRequested.set(false)
        progress = 0
        error = null
        scope.launch {
            val ticker = launch {
                while (isActive) {
                    delay(160)
                    // Reenvia um cancelamento solicitado antes de o worker nativo registrar o novo trabalho.
                    val percent = engine.areaDeepLightProgress(cancel = cancelRequested.get())
                    if (percent in 1..99) progress = percent
                }
            }
            val result = try {
                withContext(Dispatchers.Default) {
                    if (cancelRequested.get()) null else JSONObject(engine.areaDeepLight(layer, request))
                }
            } catch (cancelled: CancellationException) {
                engine.areaDeepLightProgress(cancel = true)
                throw cancelled
            } catch (_: Exception) {
                null
            } finally {
                ticker.cancel()
                running = false
                cancelling = false
            }
            val group = result?.optLong("layer") ?: 0L
            val code = result?.optString("error")
            when {
                !stillCurrent(source) -> target = null
                result?.optBoolean("ok") == true && group != 0L -> {
                    target = null
                    onDone(group, result.optLong("foreground"), result.optLong("contentFrame"), output)
                }
                cancelRequested.get() || code == "cancelled" -> target = null
                else -> error = errorForCode(code, cinematic)
            }
        }
    }

    @StringRes
    private fun errorForCode(code: String?, cinematic: Boolean): Int = when (code) {
        "source", "target", "layer", "stale", "changed", "locked", "media", "capture", "project" -> R.string.deep_light_error_source
        "busy" -> R.string.deep_light_error_busy
        "matte", "empty", "no_subject", "subject", "model", "analysis" ->
            if (cinematic) R.string.deep_light_cinematic_matte_error else R.string.deep_light_error_subject
        "effects" -> R.string.deep_light_error_effects
        else -> R.string.deep_light_error_generic
    }
}

@OptIn(ExperimentalLayoutApi::class)
@Composable
internal fun AreaDeepLightSheet(
    state: AreaDeepLightState,
    onMaps: (layer: Long) -> Boolean,
    onDone: (group: Long, foreground: Long, contentFrame: Long, mode: AreaDeepLightMode) -> Unit,
) {
    val target = state.target ?: return
    val enabled = !state.running
    val passes = state.mode.generatesPasses
    val maps = state.mode == AreaDeepLightMode.Maps
    val cinematic = state.mode == AreaDeepLightMode.Cinematic
    ShellMenuSheet(onDismiss = state::dismiss) {
        Column(
            Modifier.fillMaxWidth().padding(horizontal = 20.dp, vertical = 8.dp).testTag("deepLight.sheet"),
            verticalArrangement = Arrangement.spacedBy(12.dp),
        ) {
            Row(verticalAlignment = Alignment.CenterVertically, horizontalArrangement = Arrangement.spacedBy(8.dp)) {
                CupertinoIcon(CupertinoGlyph.Lightbulb, 22.dp, AureaColors.Accent)
                Text(
                    stringResource(R.string.deep_light_title),
                    Modifier.semantics { heading() },
                    style = AureaType.Base.merge(TextStyle(fontSize = 19.sp, fontWeight = FontWeight.W600, color = AureaColors.Text)),
                )
            }
            Column(
                Modifier.fillMaxWidth().clip(RoundedCornerShape(12.dp))
                    .background(AureaColors.Chip).padding(4.dp).selectableGroup(),
                verticalArrangement = Arrangement.spacedBy(4.dp),
            ) {
                AreaDeepLightMode.entries.chunked(2).forEach { modes ->
                    Row(Modifier.fillMaxWidth(), horizontalArrangement = Arrangement.spacedBy(4.dp)) {
                        modes.forEach { mode ->
                            val active = state.mode == mode
                            val available = enabled && (mode != AreaDeepLightMode.Cinematic || target.layer != null)
                            Box(
                                Modifier.weight(1f).heightIn(min = 48.dp).clip(RoundedCornerShape(9.dp))
                                    .background(if (active) AureaColors.Accent else AureaColors.Chip)
                                    .testTag("deepLight.mode.${mode.requestValue}")
                                    .selectable(active, available, role = Role.Tab) { state.chooseMode(mode) }
                                    .padding(8.dp),
                                contentAlignment = Alignment.Center,
                            ) {
                                Text(
                                    stringResource(mode.title),
                                    style = AureaType.Base.merge(TextStyle(
                                        fontSize = 14.sp, fontWeight = FontWeight.W600,
                                        color = when {
                                            active -> AureaColors.OnAccent
                                            !available && enabled -> AureaColors.Muted
                                            else -> AureaColors.Text
                                        },
                                    )),
                                )
                            }
                        }
                    }
                }
            }
            Text(
                stringResource(when (state.mode) {
                    AreaDeepLightMode.Relight -> R.string.deep_light_relight_intro
                    AreaDeepLightMode.Passes -> R.string.deep_light_passes_intro
                    AreaDeepLightMode.Cinematic -> R.string.deep_light_cinematic_intro
                    AreaDeepLightMode.Maps -> if (target.layer != null) R.string.deep_light_maps_intro else R.string.deep_light_maps_select
                }),
                style = AureaType.Base.merge(TextStyle(fontSize = 13.sp, color = AureaColors.Muted)),
            )
            if (target.layer != null && !maps) {
                Text(
                    stringResource(R.string.deep_light_source),
                    style = AureaType.Base.merge(TextStyle(fontSize = 13.sp, fontWeight = FontWeight.W600, color = AureaColors.Text)),
                )
                Column(Modifier.selectableGroup(), verticalArrangement = Arrangement.spacedBy(6.dp)) {
                    SourceChoice(R.string.deep_light_source_layer, target.name, "deepLight.source.layer", cinematic || !state.useScene, enabled && !cinematic) {
                        state.useScene = false
                    }
                    if (!cinematic) {
                        SourceChoice(R.string.deep_light_source_scene, null, "deepLight.source.scene", state.useScene, enabled) {
                            state.useScene = true
                        }
                    }
                }
            }
            if (state.useScene && !maps && !cinematic) {
                Text(
                    stringResource(R.string.deep_light_source_scene_hint),
                    style = AureaType.Base.merge(TextStyle(fontSize = 13.sp, color = AureaColors.Muted)),
                )
            }
            if (passes) {
                FlowRow(
                    Modifier.fillMaxWidth(),
                    horizontalArrangement = Arrangement.spacedBy(6.dp),
                    verticalArrangement = Arrangement.spacedBy(6.dp),
                ) {
                    for (name in areaDeepLightPassNames) {
                        Text(
                            stringResource(name),
                            Modifier.clip(RoundedCornerShape(8.dp)).background(AureaColors.Chip)
                                .padding(horizontal = 9.dp, vertical = 5.dp),
                            style = AureaType.Base.merge(TextStyle(fontSize = 12.sp, color = AureaColors.Text)),
                        )
                    }
                }
            }
            if (!maps) {
                Row(
                    Modifier.fillMaxWidth().heightIn(min = 48.dp),
                    verticalAlignment = Alignment.CenterVertically,
                ) {
                    val label = stringResource(if (cinematic) R.string.deep_light_cinematic_cutout else R.string.deep_light_hide_background)
                    Text(label, Modifier.weight(1f), style = AureaType.Base.merge(TextStyle(fontSize = 15.sp, color = AureaColors.Text)))
                    AureaToggle(state.hideBackground, { state.hideBackground = it }, enabled = enabled,
                        modifier = Modifier.testTag("deepLight.hideBackground").semantics {
                            role = Role.Switch
                            contentDescription = label
                            toggleableState = ToggleableState(state.hideBackground)
                        })
                }
            }
            if (state.running) {
                val status = stringResource(when {
                    state.cancelling -> R.string.deep_light_cancelling
                    passes -> R.string.deep_light_passes_running
                    else -> R.string.deep_light_running
                })
                Text(
                    status,
                    Modifier.semantics { liveRegion = LiveRegionMode.Polite },
                    style = AureaType.Base.merge(TextStyle(fontSize = 13.sp, color = AureaColors.Text)),
                )
                if (state.progress == 0 || state.cancelling) {
                    LinearProgressIndicator(Modifier.fillMaxWidth().testTag("deepLight.progress"), color = AureaColors.Accent)
                } else {
                    LinearProgressIndicator(
                        progress = { state.progress / 100f },
                        modifier = Modifier.fillMaxWidth().testTag("deepLight.progress"),
                        color = AureaColors.Accent,
                    )
                }
            }
            state.error?.let { error ->
                Text(
                    stringResource(error),
                    Modifier.testTag("deepLight.error").semantics { liveRegion = LiveRegionMode.Polite },
                    style = AureaType.Base.merge(TextStyle(fontSize = 13.sp, color = AureaColors.Warning)),
                )
            }
            Row(Modifier.fillMaxWidth(), horizontalArrangement = Arrangement.spacedBy(8.dp)) {
                if (state.running) {
                    DeepLightButton(
                        R.string.common_cancel, "deepLight.cancel", Modifier.fillMaxWidth(), primary = false,
                        enabled = !state.cancelling, onClick = state::cancel,
                    )
                } else {
                    DeepLightButton(R.string.common_close, "deepLight.close", Modifier.weight(1f), primary = false, onClick = state::dismiss)
                    val action = when (state.mode) {
                        AreaDeepLightMode.Relight -> R.string.deep_light_relight_action
                        AreaDeepLightMode.Passes -> R.string.deep_light_passes_action
                        AreaDeepLightMode.Cinematic -> R.string.deep_light_cinematic_action
                        AreaDeepLightMode.Maps -> R.string.deep_light_maps_action
                    }
                    DeepLightButton(action, "deepLight.start", Modifier.weight(1.65f), primary = true, enabled = !maps || target.layer != null) {
                        state.start(onMaps, onDone)
                    }
                }
            }
        }
    }
}

@Composable
private fun SourceChoice(
    @StringRes title: Int, detail: String?, tag: String, selected: Boolean, enabled: Boolean, onClick: () -> Unit,
) {
    val shape = RoundedCornerShape(11.dp)
    Row(
        Modifier.fillMaxWidth().heightIn(min = 48.dp).clip(shape)
            .background(AureaColors.Chip)
            .border(1.dp, if (selected) AureaColors.Accent else AureaColors.Border, shape)
            .testTag(tag).selectable(selected, enabled, role = Role.RadioButton, onClick = onClick)
            .padding(horizontal = 12.dp, vertical = 8.dp),
        verticalAlignment = Alignment.CenterVertically,
        horizontalArrangement = Arrangement.spacedBy(10.dp),
    ) {
        Column(Modifier.weight(1f)) {
            Text(
                stringResource(title),
                style = AureaType.Base.merge(TextStyle(fontSize = 14.sp, fontWeight = FontWeight.W600, color = AureaColors.Text)),
            )
            if (!detail.isNullOrBlank()) {
                Text(
                    detail, maxLines = 1, overflow = TextOverflow.Ellipsis,
                    style = AureaType.Base.merge(TextStyle(fontSize = 12.sp, color = AureaColors.Muted)),
                )
            }
        }
        if (selected) CupertinoIcon(CupertinoGlyph.CheckmarkAlt, 18.dp, AureaColors.Accent)
    }
}

@Composable
private fun DeepLightButton(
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
