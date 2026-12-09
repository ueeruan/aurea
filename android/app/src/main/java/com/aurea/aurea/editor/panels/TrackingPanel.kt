package com.aurea.aurea.editor.panels

import androidx.activity.compose.rememberLauncherForActivityResult
import androidx.activity.result.contract.ActivityResultContracts
import androidx.compose.foundation.Canvas
import androidx.compose.foundation.background
import androidx.compose.foundation.gestures.detectTapGestures
import androidx.compose.foundation.gestures.detectTransformGestures
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.Row
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableIntStateOf
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.rememberCoroutineScope
import androidx.compose.runtime.setValue
import androidx.compose.foundation.layout.Spacer
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.height
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.widthIn
import androidx.compose.foundation.rememberScrollState
import androidx.compose.foundation.lazy.LazyColumn
import androidx.compose.foundation.lazy.items
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.foundation.verticalScroll
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.runtime.DisposableEffect
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.mutableFloatStateOf
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.launch
import kotlinx.coroutines.withContext
import androidx.compose.ui.geometry.Offset
import androidx.compose.ui.geometry.Size
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.window.Dialog
import kotlin.math.cos
import kotlin.math.sin
import androidx.compose.ui.input.pointer.pointerInput
import androidx.compose.ui.Modifier
import androidx.compose.ui.res.stringResource
import com.aurea.aurea.R
import androidx.compose.ui.draw.clip
import androidx.compose.ui.text.TextStyle
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.unit.dp
import androidx.compose.ui.unit.sp
import androidx.compose.ui.platform.LocalContext
import androidx.compose.ui.Alignment
import androidx.compose.ui.platform.testTag
import com.aurea.aurea.ui.ds.AureaToggle
import com.aurea.aurea.ui.ds.ChoiceChips
import kotlin.math.roundToInt
import androidx.compose.ui.semantics.semantics
import androidx.compose.ui.semantics.contentDescription
import androidx.compose.ui.semantics.selected
import androidx.compose.ui.semantics.ProgressBarRangeInfo
import androidx.compose.ui.semantics.progressBarRangeInfo
import androidx.compose.ui.semantics.setProgress
import androidx.compose.ui.semantics.LiveRegionMode
import androidx.compose.ui.semantics.liveRegion
import androidx.compose.foundation.layout.heightIn
import androidx.compose.foundation.layout.FlowRow
import androidx.compose.foundation.layout.ExperimentalLayoutApi
import com.aurea.aurea.ui.i18n.EngineText
import com.aurea.aurea.ui.theme.AureaColors
import com.aurea.aurea.ui.theme.AureaType
import com.aurea.aurea.ui.theme.LayerType
import com.aurea.aurea.ui.theme.tocavel
import com.aurea.aurea.ui.theme.CupertinoIcon
import com.aurea.aurea.ui.theme.CupertinoGlyph
import com.aurea.aurea.editor.SectionBarButton
import com.aurea.aurea.effects.EffectTool
import com.aurea.aurea.ui.ds.AureaActionSheet
import com.aurea.aurea.ui.ds.SheetAction

@Composable
internal fun MotionTrackerPanel(env: PanelEnv) {
    val store = env.store
    DisposableEffect(store) { onDispose { if (store.pointPick != null) store.cancelMotionPick() } }
    TrackerRemoveAction(env, EffectTool.Tracking)
    TrackPanelBody("tracker.motion.panel") {
        if (store.editingLayers.any { it.id == store.primary && it.kind == LayerType.Video.kind }) {
            MotionTrackSection(env)
        } else {
            Text(stringResource(R.string.trk_video_required), color = AureaColors.Muted)
        }
    }
}

@Composable
internal fun CameraTrackerPanel(env: PanelEnv) {
    val store = env.store
    TrackerRemoveAction(env, EffectTool.CameraTrack)
    TrackPanelBody("tracker.camera.panel") {
        if (store.editingLayers.any { it.id == store.primary && it.kind == LayerType.Video.kind }) {
            CameraTrackSection(env)
        } else {
            Text(stringResource(R.string.trk_video_required), color = AureaColors.Muted)
        }
    }
}

/**
 * 1.1.6: a 🗑 da barra da seção nos painéis dos rastreadores. É o "apagar" que
 * os outros efeitos têm na ficha (tocar a linha de um rastreador abre este
 * painel, não a ficha). Pede confirmação dizendo o que sai (a análise do vídeo)
 * e o que fica (câmera, nulos, o que já foi aplicado); apaga com Desfazer no
 * aviso e fecha o painel. Ids `tracker.camera.remove` / `tracker.motion.remove`
 * (iguais no iOS).
 */
@Composable
private fun TrackerRemoveAction(env: PanelEnv, tool: EffectTool) {
    val store = env.store
    var ask by remember { mutableStateOf(false) }
    val camera = tool == EffectTool.CameraTrack
    val effectId = store.effects.firstOrNull { it.typeId == tool.typeId }?.effectId
    val locked = store.editingLayers.any { it.id == store.primary && it.locked }
    val label = stringResource(R.string.trk_remove_tracker)
    PublishBarActions(null) {
        SectionBarButton(label, if (camera) "tracker.camera.remove" else "tracker.motion.remove", on = false,
            enabled = effectId != null && !locked, onClick = { ask = true }) {
            CupertinoIcon(CupertinoGlyph.Trash, 20.dp, it)
        }
    }
    if (ask && effectId != null) {
        AureaActionSheet(
            title = stringResource(if (camera) R.string.cam_tracker_title else R.string.trk_motion_title),
            message = stringResource(if (camera) R.string.trk_remove_camera_msg else R.string.trk_remove_motion_msg),
            actions = listOf(SheetAction(label, destructive = true) {
                ask = false
                store.removeEffectWithUndo(effectId)
                env.onClose()
            }),
            onDismiss = { ask = false },
        )
    }
}

@Composable
private fun TrackPanelBody(tag: String, content: @Composable () -> Unit) {
    Column(Modifier.fillMaxSize().testTag(tag).verticalScroll(rememberScrollState())
        .padding(start = 14.dp, end = 14.dp, top = 10.dp, bottom = 16.dp),
        verticalArrangement = Arrangement.spacedBy(5.dp)) {
        content()
    }
}

@Composable
internal fun TrackingStageProgress(store: com.aurea.aurea.state.EditorStore) {
    val camera = store.cameraTrack?.takeIf { it.state == 1 }
    val motion = store.motionStatus.takeIf { it[0].toInt() == 1 }
    val landmark = store.landmarkProgress
    val progress = (camera?.progress ?: motion?.get(1) ?: landmark ?: return)
        .takeIf { it.isFinite() }?.coerceIn(0f, 1f) ?: return
    val label = when {
        camera != null -> if (progress < .5f) R.string.cam_stage_features else R.string.cam_stage_solve
        else -> R.string.trk_motion_title
    }
    Column(
        Modifier.widthIn(max = 230.dp).clip(RoundedCornerShape(12.dp)).background(AureaColors.EditorPanelHigh)
            .padding(horizontal = 12.dp, vertical = 8.dp).testTag("stage.tracker.progress")
            .semantics { liveRegion = LiveRegionMode.Polite },
        verticalArrangement = Arrangement.spacedBy(4.dp),
    ) {
        Text(stringResource(label), style = AureaType.Base.merge(TextStyle(fontSize = 12.sp, fontWeight = FontWeight.SemiBold)))
        androidx.compose.material3.LinearProgressIndicator(
            progress = { progress }, modifier = Modifier.fillMaxWidth(),
            color = AureaColors.Accent, trackColor = AureaColors.Chip,
        )
        Text(stringResource(R.string.edt_track_analyzing, (progress * 100).roundToInt()), fontSize = 11.sp, color = AureaColors.Muted)
    }
}


@Composable
@OptIn(ExperimentalLayoutApi::class)
private fun TrackingChoices(options: List<String>, selected: Int, onSelect: (Int) -> Unit) {
    FlowRow(horizontalArrangement = Arrangement.spacedBy(8.dp)) {
        options.forEachIndexed { index, label ->
            androidx.compose.material3.FilterChip(
                selected = selected == index,
                onClick = { onSelect(index) },
                modifier = Modifier.heightIn(min = 48.dp),
                colors = androidx.compose.material3.FilterChipDefaults.filterChipColors(
                    selectedContainerColor = AureaColors.AccentDim, selectedLabelColor = AureaColors.Accent,
                    containerColor = AureaColors.Background, labelColor = AureaColors.Muted),
                label = { Text(label) },
            )
        }
    }
}

@Composable
private fun MotionTrackSection(env: PanelEnv) {
    val store = env.store
    val source = store.primary
    var tool by remember(source) { mutableIntStateOf(0) }
    var setup by remember(source) { mutableStateOf(false) }
    var advanced by remember(source) { mutableStateOf(false) }
    var moreMethods by remember(source) { mutableStateOf(false) }
    var chooseTarget by remember(source) { mutableIntStateOf(0) }
    var lock by remember(source) { mutableStateOf(false) }
    var smooth by remember(source) { mutableFloatStateOf(.5f) }
    var zoom by remember(source) { mutableFloatStateOf(1.15f) }
    var crop by remember(source) { mutableIntStateOf(1) }
    val s = store.motionStatus
    val state = s[0].toInt()
    val mode = s[4].toInt()
    LaunchedEffect(source) { store.refreshMotionStatus() }
    LaunchedEffect(state) { if (state == 1) setup = false }
    val hyperLabel = stringResource(R.string.hyper_title)

    store.landmarkProgress?.let { progress ->
        androidx.compose.material3.LinearProgressIndicator(progress = { progress }, modifier = Modifier.fillMaxWidth())
        Text(stringResource(R.string.edt_track_analyzing, (progress * 100).roundToInt()))
        androidx.compose.material3.TextButton(onClick = store::cancelLandmarks) { Text(stringResource(R.string.common_cancel)) }
        return
    }

    when {
        store.pointPick != null -> {
            Text(stringResource(R.string.edt_track_points_selected, store.motionPicked))
            Action(stringResource(R.string.trk_track_selection), "", enabled = store.motionPointsReady,
                tag = "tracking.confirm", primary = true, onClick = store::confirmMotionPoints)
            Row {
                androidx.compose.material3.TextButton(onClick = store::removeMotionPoint, enabled = store.motionPicked > 0) {
                    Text(stringResource(R.string.trk_remove_last_point))
                }
                androidx.compose.material3.TextButton(onClick = store::cancelMotionPick) { Text(stringResource(R.string.common_cancel)) }
            }
        }

        state == 1 -> {
            androidx.compose.material3.LinearProgressIndicator(progress = { s[1].coerceIn(0f, 1f) }, modifier = Modifier.fillMaxWidth())
            Text(stringResource(R.string.edt_track_analyzing, (s[1] * 100).roundToInt()))
            Row {
                val paused = s[11] != 0f
                androidx.compose.material3.TextButton(onClick = { store.pauseMotion(!paused) }) {
                    Text(stringResource(if (paused) R.string.trk_resume else R.string.trk_pause))
                }
                androidx.compose.material3.TextButton(onClick = store::cancelMotion) { Text(stringResource(R.string.common_cancel)) }
            }
        }

        state == 5 -> {
            Text(stringResource(R.string.motion_repair_ready))
            Row {
                androidx.compose.material3.TextButton(onClick = { store.finishMotionRepair(true) }) { Text(stringResource(R.string.common_apply)) }
                androidx.compose.material3.TextButton(onClick = { store.finishMotionRepair(false) }) { Text(stringResource(R.string.common_cancel)) }
            }
        }

        state == 2 && !setup -> {
            if (mode == 4) {
                Action(stringResource(R.string.trk_apply_stabilization), "",
                    tag = "tracker.motion.applyStabilization", primary = true) { store.applyMotion(3, lock, smooth, zoom, crop) }
            } else {
                Action(stringResource(R.string.trk_create_null), stringResource(R.string.edt_track_null_note), primary = true) { store.applyMotion(0) }
                androidx.compose.material3.TextButton(onClick = { chooseTarget = 1 }) {
                    Text(stringResource(R.string.trk_link_layer))
                }
                if (mode in 0..1) androidx.compose.material3.TextButton(onClick = {
                    store.applyMotion(3, lock = true, maxScale = 1f, crop = 0)
                }) { Text(stringResource(R.string.editor_estabilizar_pelo_ponto)) }
                if (mode in 2..3) {
                    androidx.compose.material3.TextButton(onClick = { store.applyMotion(6) }) { Text(stringResource(R.string.trk_create_mask)) }
                    androidx.compose.material3.TextButton(onClick = { chooseTarget = 2 }) { Text(stringResource(R.string.trk_tool_corner_pin)) }
                }
            }
            if (chooseTarget != 0) MotionTargetDialog(store, chooseTarget) { chooseTarget = 0 }
            androidx.compose.material3.TextButton(onClick = { setup = true }) { Text(stringResource(R.string.panel_analisar_novo)) }
            TrackerAdvanced(advanced, "tracking.advanced") { advanced = !advanced }
            if (advanced) {
                if (mode == 4) {
                    Row(verticalAlignment = Alignment.CenterVertically) {
                        Text(stringResource(R.string.trk_lock_camera), modifier = Modifier.weight(1f))
                        AureaToggle(checked = lock, onCheckedChange = { lock = it })
                    }
                    Text(stringResource(R.string.trk_smoothness, "%.1f".format(smooth)))
                    androidx.compose.material3.Slider(value = smooth, onValueChange = { smooth = it }, valueRange = .1f..2f)
                    Text(stringResource(R.string.trk_max_zoom, ((zoom - 1) * 100).toInt()))
                    androidx.compose.material3.Slider(value = zoom, onValueChange = { zoom = it }, valueRange = 1f..1.5f)
                    androidx.compose.material3.TextButton(onClick = { crop = (crop + 1) % 3 }) {
                        Text(stringResource(R.string.trk_crop_fmt, stringResource(listOf(R.string.trk_crop_none, R.string.trk_crop_static, R.string.trk_crop_dynamic)[crop])))
                    }
                } else {
                    Row(verticalAlignment = Alignment.CenterVertically) {
                        Text(stringResource(R.string.trk_show_trails), modifier = Modifier.weight(1f))
                        AureaToggle(checked = store.motionTrailVisible, onCheckedChange = { store.motionTrailVisible = it })
                    }
                }
                MotionReview(env)
                Text(stringResource(R.string.trk_stats, s[3].toInt(), s[2].toInt(), (s[7] * 100).toInt(), "%.2f".format(s[8])), fontSize = 12.sp)
            }
            if (s[5] > 0f) Text(stringResource(R.string.track_lost_frames_note, s[5].toInt()), color = AureaColors.Muted, fontSize = 12.sp)
        }

        else -> {
            val tools = listOf(R.string.trk_tool_point, R.string.trk_tool_two_points, R.string.trk_object,
                R.string.trk_surface_quick, R.string.trk_tool_corner_pin, R.string.trk_tool_stabilizer, R.string.trk_tool_planar)
            val main = listOf(0, 3, 5)
            TrackingChoices(main.map { stringResource(tools[it]) }, main.indexOf(tool)) { tool = main[it] }
            val pickedMode = when (tool) { 0, 1 -> tool; 2, 3, 6 -> 2; 4 -> 3; else -> 4 }
            val hint = when (tool) {
                2 -> R.string.trk_object_hint
                3 -> R.string.trk_surface_hint
                5 -> R.string.edt_track_global_motion
                else -> R.string.edt_track_pick_points
            }
            val title = stringResource(tools[tool])
            val action = if (tool in 2..4 || tool == 6) "$title · $hyperLabel" else title
            Action(action, stringResource(hint), tag = "tracker.motion.start", primary = true) {
                when (tool) {
                    2, 3 -> store.beginMotionPick(2, rectangle = true, confirm = true, modelOverride = tool)
                    else -> store.beginMotionPick(pickedMode, confirm = true)
                }
            }
            if (tool <= 1) androidx.compose.material3.TextButton(onClick = { store.beginMotionPick(pickedMode, auto = true) },
                modifier = Modifier.testTag("tracking.autoPoint")) { Text(stringResource(R.string.trk_auto_point)) }
            if (tool == 5) androidx.compose.material3.TextButton(onClick = { store.beginPointPick(stabilize = true, confirm = true) }) {
                Text(stringResource(R.string.editor_estabilizar_pelo_ponto))
            }
            if (state == 2) androidx.compose.material3.TextButton(onClick = { setup = false }) {
                Text(stringResource(R.string.trk_back_to_result))
            }
            Box {
                androidx.compose.material3.TextButton(onClick = { moreMethods = true }, modifier = Modifier.testTag("tracking.moreMethods")) {
                    Text(stringResource(R.string.trk_more_methods))
                    CupertinoIcon(CupertinoGlyph.ChevronDown, 14.dp, AureaColors.Muted)
                }
                androidx.compose.material3.DropdownMenu(expanded = moreMethods, onDismissRequest = { moreMethods = false }) {
                    for (index in listOf(1, 2, 4, 6)) {
                        androidx.compose.material3.DropdownMenuItem(text = { Text(stringResource(tools[index])) }, onClick = {
                            tool = index
                            moreMethods = false
                        })
                    }
                }
            }
            TrackerAdvanced(advanced, "tracking.advanced") { advanced = !advanced }
            if (advanced) {
                if (tool != 5) TrackingChoices(
                    listOf(stringResource(R.string.trk_direction_forward), stringResource(R.string.trk_direction_backward)),
                    if (store.motionBackward) 1 else 0, { store.motionBackward = it == 1 },
                )
                androidx.compose.material3.TextButton(onClick = store::restoreMotion) { Text(stringResource(R.string.trk_restore)) }
                Row {
                    androidx.compose.material3.TextButton(onClick = { store.trackLandmarks(true) }, modifier = Modifier.testTag("tracking.face")) {
                        Text("${stringResource(R.string.trk_face)} · $hyperLabel")
                    }
                    androidx.compose.material3.TextButton(onClick = { store.trackLandmarks(false) }, modifier = Modifier.testTag("tracking.body")) {
                        Text("${stringResource(R.string.trk_body)} · $hyperLabel")
                    }
                }
                Text(stringResource(R.string.trk_motion), style = AureaType.Base)
                TrackingChoices(listOf(R.string.trk_auto, R.string.trk_motion_position, R.string.trk_motion_prs, R.string.trk_motion_perspective)
                    .map { stringResource(it) }, store.motionModel, { store.motionModel = it })
                if (tool <= 1) {
                    Text(stringResource(R.string.trk_feature_radius, store.motionFeature.toInt()))
                    androidx.compose.material3.Slider(value = store.motionFeature, onValueChange = { store.motionFeature = it }, valueRange = 6f..48f)
                    Text(stringResource(R.string.trk_search_radius, store.motionSearch.toInt()))
                    androidx.compose.material3.Slider(value = store.motionSearch, onValueChange = { store.motionSearch = it }, valueRange = 16f..192f)
                    Text(stringResource(R.string.trk_min_confidence, (store.motionConfidence * 100).roundToInt()))
                    androidx.compose.material3.Slider(value = store.motionConfidence, onValueChange = { store.motionConfidence = it }, valueRange = 0.4f..0.95f)
                    Row(verticalAlignment = Alignment.CenterVertically) {
                        Text(stringResource(R.string.trk_validate_backward), modifier = Modifier.weight(1f))
                        AureaToggle(checked = store.motionValidateBack, onCheckedChange = { store.motionValidateBack = it })
                    }
                }
            }
        }
    }
    if (store.motionMessage.isNotEmpty() && state in 3..4) {
        Text(store.motionMessage, color = AureaColors.Muted, fontSize = 12.sp)
    }
}

@Composable
private fun MotionTargetDialog(store: com.aurea.aurea.state.EditorStore, action: Int, close: () -> Unit) {
    val sources = if (action == 2) listOf(LayerType.Video, LayerType.Image)
        else listOf(LayerType.Video, LayerType.Image, LayerType.Text, LayerType.Shape, LayerType.Null, LayerType.Particles, LayerType.Group)
    val targetKinds = sources.map(LayerType::kind)
    val targets = store.editingLayers.filter {
        it.id != store.primary && !it.isThreeD && !it.hasParent && !it.adjustment && it.kind in targetKinds
    }
    Dialog(onDismissRequest = close) {
        Column(Modifier.fillMaxWidth().clip(RoundedCornerShape(14.dp)).background(AureaColors.Background).padding(14.dp)) {
            Text(stringResource(if (action == 2) R.string.trk_tool_corner_pin else R.string.trk_link_layer),
                style = AureaType.Base.merge(TextStyle(fontWeight = FontWeight.W700)))
            if (targets.isEmpty()) {
                Text(stringResource(R.string.track_no_target), color = AureaColors.Muted, modifier = Modifier.padding(vertical = 12.dp))
            } else {
                LazyColumn(Modifier.fillMaxWidth().heightIn(max = 300.dp)) {
                    items(targets, key = { it.id }) { layer ->
                        androidx.compose.material3.TextButton(onClick = {
                            close()
                            store.applyMotion(action, target = layer.id)
                        }, modifier = Modifier.fillMaxWidth()) {
                            Text(layer.name, maxLines = 1, overflow = androidx.compose.ui.text.style.TextOverflow.Ellipsis)
                        }
                    }
                }
            }
            androidx.compose.material3.TextButton(onClick = close) { Text(stringResource(R.string.common_cancel)) }
        }
    }
}

@Composable
private fun TrackerAdvanced(expanded: Boolean, tag: String, onClick: () -> Unit) {
    androidx.compose.material3.TextButton(onClick = onClick, modifier = Modifier.testTag(tag).semantics { selected = expanded }) {
        Text(stringResource(if (expanded) R.string.trk_hide_advanced else R.string.trk_show_advanced))
        CupertinoIcon(if (expanded) CupertinoGlyph.ChevronUp else CupertinoGlyph.ChevronDown, 14.dp, AureaColors.Muted)
    }
}

@Composable
private fun MotionReview(env: PanelEnv) {
    val store = env.store
    val source = store.primary ?: return
    val status = store.motionStatus
    val bins = remember(source, status[2], status[5], status[7], store.sceneSettingsRevision) { store.motionReview(source) }
    if (bins.size <= 2 || !bins[0].isFinite() || !bins[1].isFinite()) return
    val first = bins[0].roundToInt()
    // 1.0.6: faixa invertida do motor fazia o coerceIn lançar no desenho.
    val last = maxOf(first, bins[1].roundToInt())
    var repairFirst by remember(source) { mutableStateOf<Int?>(null) }
    val label = stringResource(R.string.trk_review)
    val scope = rememberCoroutineScope()
    val context = LocalContext.current
    val failed = stringResource(R.string.trk_csv_failed)
    var exporting by remember { mutableStateOf(false) }
    // Capture the source when opening the system picker. A later selection
    // change must not export another clip.
    var exportSource by remember { mutableStateOf(source) }
    val save = rememberLauncherForActivityResult(ActivityResultContracts.CreateDocument("text/csv")) { uri ->
        if (uri != null) {
            exporting = true
            val requested = exportSource
            scope.launch {
                val success = withContext(Dispatchers.IO) {
                    runCatching {
                        val csv = store.motionCsv(requested) ?: return@runCatching false
                        context.contentResolver.openOutputStream(uri, "wt")?.bufferedWriter()?.use { it.write(csv) } != null
                    }.getOrDefault(false)
                }
                exporting = false
                if (!success) store.showToast(failed)
            }
        }
    }
    Text(label, style = AureaType.Base)
    Canvas(Modifier.fillMaxWidth().height(42.dp).testTag("tracking.review")
        .pointerInput(first, last) {
            detectTapGestures { p ->
                store.seek(first + ((last - first) * (p.x / size.width).coerceIn(0f, 1f)).roundToInt())
            }
        }.semantics {
            contentDescription = label
            progressBarRangeInfo = ProgressBarRangeInfo(store.playhead.coerceIn(first, last).toFloat(), first.toFloat()..last.toFloat())
            setProgress { store.seek(it.roundToInt().coerceIn(first, last)); true }
        }) {
        val width = size.width / (bins.size - 2)
        for (i in 2 until bins.size) {
            val confidence = bins[i].coerceIn(0f, 1f)
            val height = size.height * (.18f + .82f * confidence)
            val color = if (bins[i] < 0) Color(0xFFCB5C62) else AureaColors.Accent.copy(alpha = .35f + .65f * confidence)
            drawRect(color, Offset((i - 2) * width, size.height - height), Size(width, height))
        }
        val x = size.width * (store.playhead - first).coerceIn(0, last - first) / (last - first).coerceAtLeast(1)
        drawLine(Color(0xFFFF6268), Offset(x, 0f), Offset(x, size.height), strokeWidth = 2.dp.toPx())
    }
    androidx.compose.material3.TextButton(enabled = !exporting, onClick = {
        exportSource = source
        save.launch("aurea-motion.csv")
    }) { Text(stringResource(R.string.trk_export_csv)) }
    if (status[4].toInt() in 2..3 && store.pointPick == null) {
        val start = repairFirst
        if (start == null) {
            androidx.compose.material3.TextButton(enabled = store.playhead in first until last,
                onClick = { repairFirst = store.playhead }, modifier = Modifier.testTag("tracking.repair.start")) {
                Text(stringResource(R.string.motion_repair_range))
            }
        } else {
            Text(stringResource(R.string.motion_repair_end), color = AureaColors.Muted)
            androidx.compose.material3.TextButton(enabled = store.playhead in (start + 1)..last, onClick = {
                store.beginMotionRepair(start, store.playhead)
                repairFirst = null
            }) { Text(stringResource(R.string.motion_repair_corners)) }
            androidx.compose.material3.TextButton(onClick = { repairFirst = null }) {
                Text(stringResource(R.string.common_cancel))
            }
        }
    }
}

/**
 * CÂMERA 3D: analisa o movimento da câmera do vídeo (pontos, rastreio,
 * solve) em segundo plano e cria uma câmera 3D animada — modelos 3D ligados
 * ao Nulo da cena ficam presos no vídeo.
 */
@Composable
private fun CameraTrackSection(env: PanelEnv) {
    val store = env.store
    val source = store.primary
    val result = store.selectedCameraTrack
    var mode by remember(source) { mutableIntStateOf(1) }
    var advanced by remember(source) { mutableStateOf(false) }
    var reconstruction by remember(source) { mutableStateOf(false) }
    var cameraMotion by remember(source) { mutableIntStateOf(0) }
    var knownFov by remember(source) { mutableFloatStateOf(0f) }
    var distanceText by remember(source) { mutableStateOf("100") }
    var pointDisplay by remember(source) { mutableStateOf(false) }
    var calibration by remember(source) { mutableStateOf(false) }
    var objectMenu by remember(source) { mutableStateOf(false) }
    var objectKind by remember(source) { mutableIntStateOf(1) }
    var shotType by remember(source) { mutableIntStateOf(0) }
    var lens by remember(source) { mutableStateOf(false) }
    val lensMode = if (lens) 1 else 0
    val objectTitles = listOf(R.string.cam_create_null_anchor, R.string.cam_create_camera_shape, R.string.cam_create_camera_text, R.string.cam_create_camera_solid)

    when {
        result?.state == 1 -> {
            Text(stringResource(if (result.progress < .5f) R.string.cam_stage_features else R.string.cam_stage_solve),
                style = AureaType.Base.merge(TextStyle(fontWeight = FontWeight.W600)))
            androidx.compose.material3.LinearProgressIndicator(
                progress = { result.progress.coerceIn(0f, 1f) }, modifier = Modifier.fillMaxWidth(),
            )
            Text(stringResource(R.string.edt_track_analyzing, (result.progress * 100).roundToInt()), color = AureaColors.Muted, fontSize = 12.sp)
            androidx.compose.material3.TextButton(onClick = store::cancelCameraTrack) { Text(stringResource(R.string.common_cancel)) }
        }

        result?.state == 2 -> {
            val kind = if (result.rotationOnly) R.string.panel_camera_so_gira_lugar_sem_profundidade else R.string.panel_movimento_camera_encontrado
            Text(stringResource(kind), style = AureaType.Base.merge(TextStyle(fontWeight = FontWeight.W600)))
            if (!result.rotationOnly) {
                Text(stringResource(if (store.cameraTargetMode) R.string.cam_drag_surface else R.string.cam_tap_hint),
                    color = AureaColors.Muted, fontSize = 12.sp, modifier = Modifier.testTag("cam.select.hint"))
            }
            Action(stringResource(R.string.panel_criar_camera), stringResource(R.string.cam_create_camera_desc),
                tag = "tracker.camera.create", primary = true) { store.createCameraTrackObject(0) }

            if (!result.rotationOnly && store.cameraSelectedCount > 0) {
                val quality = stringResource(when {
                    result.solved != result.frames || result.errorPx > 2f -> R.string.cam_quality_poor
                    result.errorPx > 1f -> R.string.cam_quality_fair
                    result.errorPx > .5f -> R.string.cam_quality_good
                    else -> R.string.cam_quality_excellent
                })
                Text(stringResource(R.string.cam_solve_quality, quality, store.cameraSelectedCount), color = AureaColors.Muted, fontSize = 12.sp)
                Box {
                    androidx.compose.material3.OutlinedButton(onClick = { objectMenu = true }) {
                        Text(stringResource(objectTitles[objectKind - 1]))
                        CupertinoIcon(CupertinoGlyph.ChevronDown, 14.dp, AureaColors.Text)
                    }
                    androidx.compose.material3.DropdownMenu(expanded = objectMenu, onDismissRequest = { objectMenu = false }) {
                        objectTitles.forEachIndexed { index, title ->
                            androidx.compose.material3.DropdownMenuItem(text = { Text(stringResource(title)) }, onClick = {
                                objectKind = index + 1
                                objectMenu = false
                            })
                        }
                    }
                }
                Action(stringResource(R.string.cam_place_selected), stringResource(R.string.cam_place_on_points)) { store.createCameraTrackObject(objectKind) }
            }

            TrackerAdvanced(advanced, "cam.step.redo") { advanced = !advanced }
            if (advanced) {
                androidx.compose.material3.TextButton(onClick = { reconstruction = true }, modifier = Modifier.testTag("cam.reconstruction")) {
                    Text(stringResource(R.string.trk_reconstruction))
                }
                if (reconstruction) CameraReconstructionDialog(env) { reconstruction = false }
                Text(stringResource(R.string.cam_average_error, "%.2f".format(result.averageErrorPx)) +
                    (if (result.shotType == 1) " · " + stringResource(R.string.cam_zoom_range, result.fovStart.roundToInt(), result.fovEnd.roundToInt()) else "") +
                    (if (result.lensSolved) " · " + stringResource(R.string.cam_lens_values, "%.3f".format(result.k1), if (result.k2Solved) "%.3f".format(result.k2) else "0") else ""),
                    modifier = Modifier.testTag("cam.average_error"), color = AureaColors.Muted, fontSize = 12.sp)
                Text(stringResource(R.string.cam_stats, result.solved, result.frames, result.points, result.tracks, "%.2f".format(result.errorPx), "%.1f".format(result.fovDeg)),
                    color = AureaColors.Muted, fontSize = 12.sp)
                if (result.lensSolved) {
                    Action(stringResource(R.string.cam_lens_remove), stringResource(R.string.cam_lens_remove_desc)) { store.addCameraLensEffect(false) }
                    Action(stringResource(R.string.cam_lens_apply), stringResource(R.string.cam_lens_apply_desc)) { store.addCameraLensEffect(true) }
                }
                androidx.compose.material3.TextButton(onClick = { pointDisplay = !pointDisplay }) { Text(stringResource(R.string.cam_point_display)) }
                if (pointDisplay) {
                    androidx.compose.material3.FilterChip(selected = store.cameraGoodPointsOnly,
                        onClick = { store.cameraGoodPointsOnly = !store.cameraGoodPointsOnly },
                        label = { Text(stringResource(R.string.cam_good_points)) })
                    androidx.compose.material3.FilterChip(selected = store.cameraMultiSelect,
                        onClick = { store.cameraMultiSelect = !store.cameraMultiSelect },
                        label = { Text(stringResource(R.string.cam_multi_select)) })
                    androidx.compose.material3.TextButton(onClick = { store.cameraTargetMode = !store.cameraTargetMode }) {
                        Text(stringResource(if (store.cameraTargetMode) R.string.cam_drag_surface else R.string.cam_drag_box))
                    }
                    Text(stringResource(R.string.fx_tamanho_ponto), fontSize = 12.sp)
                    androidx.compose.material3.Slider(value = store.cameraPointSize, onValueChange = { store.cameraPointSize = it }, valueRange = 2f..8f)
                }
                if (store.cameraSelectedCount > 0 && !result.rotationOnly) {
                    androidx.compose.material3.TextButton(onClick = { calibration = !calibration }) { Text(stringResource(R.string.cam_reference_controls)) }
                    if (calibration) {
                        androidx.compose.material3.TextButton(onClick = { store.calibrateCamera(0) }) { Text(stringResource(R.string.cam_set_origin)) }
                        if (store.cameraSelectedCount >= 3) androidx.compose.material3.TextButton(onClick = { store.calibrateCamera(1) }) {
                            Text(stringResource(R.string.cam_set_ground))
                        }
                        if (store.cameraSelectedCount == 2) {
                            androidx.compose.material3.OutlinedTextField(value = distanceText, onValueChange = { distanceText = it },
                                label = { Text(stringResource(R.string.cam_distance)) }, singleLine = true)
                            androidx.compose.material3.TextButton(onClick = { distanceText.replace(',', '.').toFloatOrNull()?.let { store.calibrateCamera(2, it) } }) {
                                Text(stringResource(R.string.cam_set_scale))
                            }
                        }
                        store.editingLayers.filter { it.kind == LayerType.Model3D.kind }.forEach { layer ->
                            androidx.compose.material3.TextButton(onClick = { store.placeTrackedModel(layer.id) }) { Text(stringResource(R.string.cam_place_3d, layer.name)) }
                        }
                    }
                }
                CameraQualityPicker(mode) { mode = it }
                CameraSolveOptions(shotType, { shotType = it }, cameraMotion, { cameraMotion = it }, knownFov, { knownFov = it }, lens, { lens = it }, current = result.fovDeg)
                Action(stringResource(R.string.cam_resolve), stringResource(R.string.cam_resolve_desc)) {
                    store.refineCamera(false, cameraMotion, knownFov, shotType, lensMode)
                }
                if (store.cameraSelectedCount > 0) {
                    Action(stringResource(R.string.cam_delete_resolve), stringResource(R.string.cam_delete_resolve_desc)) {
                        store.refineCamera(true, cameraMotion, knownFov, shotType, lensMode)
                    }
                }
                Action(stringResource(R.string.panel_analisar_novo), stringResource(R.string.panel_modo_escolhido_acima)) {
                    store.startCameraTrack(mode, cameraMotion, knownFov, shotType, lensMode)
                }
            }
        }

        else -> {
            if (result != null && result.state in 3..4) {
                Text(if (result.state == 4) stringResource(R.string.panel_analise_cancelada)
                    else stringResource(R.string.edt_track_solve_failed, EngineText.reason(LocalContext.current, result.message)),
                    color = AureaColors.Muted, fontSize = 12.sp)
            }
            Action(stringResource(R.string.panel_analisar_camera), stringResource(R.string.panel_acha_movimento_camera_video_roda_segundo),
                tag = "tracker.camera.analyze", primary = true) {
                store.startCameraTrack(mode, cameraMotion, knownFov, shotType, lensMode)
            }
            TrackerAdvanced(advanced, "cam.analyze.options") { advanced = !advanced }
            if (advanced) {
                CameraQualityPicker(mode) { mode = it }
                CameraSolveOptions(shotType, { shotType = it }, cameraMotion, { cameraMotion = it }, knownFov, { knownFov = it }, lens, { lens = it })
            }
        }
    }
}

@Composable
private fun CameraReconstructionDialog(env: PanelEnv, close: () -> Unit) {
    val store = env.store
    val source = store.primary ?: return
    var rows by remember(source) { mutableStateOf(FloatArray(0)) }
    var yaw by remember { mutableFloatStateOf(-.35f) }
    var pitch by remember { mutableFloatStateOf(-.20f) }
    var zoom by remember { mutableFloatStateOf(1f) }
    var pan by remember { mutableStateOf(Offset.Zero) }
    var panning by remember { mutableStateOf(false) }
    var revision by remember { mutableIntStateOf(0) }
    val playhead = store.playhead
    LaunchedEffect(source, playhead, revision) {
        rows = withContext(Dispatchers.Default) { store.cameraReconstruction(source, playhead) }
    }
    val title = stringResource(R.string.trk_reconstruction)
    fun project(row: Int, width: Float, height: Float): Offset {
        val x = rows[row + 2]
        val y = rows[row + 3]
        val z = rows[row + 4]
        val horiz = cos(yaw) * x + sin(yaw) * z
        val depth = -sin(yaw) * x + cos(yaw) * z
        val vert = cos(pitch) * y - sin(pitch) * depth
        val scale = minOf(width, height) * .31f * zoom
        return Offset(width / 2 + pan.x + scale * horiz, height / 2 + pan.y + scale * vert)
    }
    Dialog(onDismissRequest = close) {
        Column(Modifier.fillMaxWidth().clip(RoundedCornerShape(14.dp)).background(AureaColors.Background)
            .verticalScroll(rememberScrollState()).padding(14.dp)) {
            Text(title, style = AureaType.Base.merge(TextStyle(fontWeight = FontWeight.W700)))
            Canvas(Modifier.fillMaxWidth().height(240.dp).clip(RoundedCornerShape(8.dp))
                .background(AureaColors.Chip).testTag("cam.reconstruction.canvas")
                .pointerInput(panning) {
                    detectTransformGestures { _, delta, scale, _ ->
                        zoom = (zoom * scale).coerceIn(.35f, 5f)
                        if (panning) pan += delta
                        else {
                            yaw += delta.x * .009f
                            pitch = (pitch + delta.y * .009f).coerceIn(-1.55f, 1.55f)
                        }
                    }
                }
                .pointerInput(rows, yaw, pitch, zoom, pan) {
                    detectTapGestures { tap ->
                        val target = rows.indices.step(6).filter { rows[it] == 0f }
                            .minByOrNull { (project(it, size.width.toFloat(), size.height.toFloat()) - tap).getDistanceSquared() }
                        if (target != null && (project(target, size.width.toFloat(), size.height.toFloat()) - tap).getDistance() < 24.dp.toPx()) {
                            store.selectReconstructionPoint(rows[target + 1].toInt())
                            revision++
                        }
                    }
                }
                .semantics { contentDescription = title }) {
                val pointRows = rows.indices.step(6)
                fun p(i: Int) = project(i, size.width, size.height)
                var previous: Int? = null
                val frustum = ArrayList<Int>(5)
                val axes = ArrayList<Int>(4)
                var gridStart: Int? = null
                for (i in pointRows) when (rows[i].toInt()) {
                    0 -> drawCircle(if (rows[i + 5] > 0) Color(0xFF58E29B) else AureaColors.Accent,
                        (if (rows[i + 5] > 0) 3.5f else 1.8f).dp.toPx(), p(i))
                    1 -> {
                        previous?.let {
                            drawLine(if (rows[i + 5] > 2f) Color(0xFFE68A77) else Color(0xFFBEA8FF), p(it), p(i), 1.5.dp.toPx())
                        }
                        previous = i
                    }
                    2 -> frustum.add(i)
                    3 -> {
                        val start = gridStart
                        if (start != null) drawLine(AureaColors.Muted.copy(alpha = .30f), p(start), p(i))
                        gridStart = if (start == null) i else null
                    }
                    4 -> axes.add(i)
                }
                if (frustum.size == 5) for (i in 1..4) {
                    drawLine(Color.White, p(frustum[0]), p(frustum[i]))
                    drawLine(Color.White, p(frustum[i]), p(frustum[if (i == 4) 1 else i + 1]))
                }
                if (axes.size == 4) {
                    listOf(Color(0xFFFF6268), Color(0xFF58E29B), Color(0xFF72AFFF)).forEachIndexed { i, color ->
                        drawLine(color, p(axes[0]), p(axes[i + 1]), 1.8.dp.toPx())
                    }
                }
            }
            TrackingChoices(listOf(stringResource(R.string.trk_orbit), stringResource(R.string.trk_pan)), if (panning) 1 else 0) { panning = it == 1 }
            androidx.compose.material3.Slider(value = zoom, onValueChange = { zoom = it }, valueRange = .35f..5f,
                modifier = Modifier.semantics { contentDescription = "Zoom" })
            val path = rows.indices.step(6).filter { rows[it] == 1f }
            if (path.size >= 2) {
                val frames = rows[path.first() + 1]..rows[path.last() + 1]
                if (frames.endInclusive > frames.start) {
                    val label = stringResource(R.string.trk_camera_frame)
                    androidx.compose.material3.Slider(value = playhead.toFloat().coerceIn(frames),
                        onValueChange = { store.seek(it.roundToInt()) }, valueRange = frames,
                        modifier = Modifier.semantics { contentDescription = label })
                }
            }
            if (store.cameraSelectedCount > 0) {
                androidx.compose.material3.TextButton(onClick = { store.calibrateCamera(0); revision++ }) { Text(stringResource(R.string.cam_set_origin)) }
                androidx.compose.material3.TextButton(enabled = store.cameraSelectedCount >= 3, onClick = { store.calibrateCamera(1); revision++ }) { Text(stringResource(R.string.cam_set_ground)) }
                androidx.compose.material3.TextButton(onClick = { close(); store.createCameraTrackObject(1) }) { Text(stringResource(R.string.cam_create_null_anchor)) }
            }
            androidx.compose.material3.TextButton(onClick = close) { Text(stringResource(R.string.common_cancel)) }
        }
    }
}

@Composable
private fun Action(title: String, detail: String, enabled: Boolean = true, tag: String? = null, primary: Boolean = false, onClick: () -> Unit) {
    Column(
        Modifier.fillMaxWidth().then(if (tag != null) Modifier.testTag(tag) else Modifier)
            .clip(RoundedCornerShape(12.dp)).background(if (primary) AureaColors.AccentDim else AureaColors.Chip)
            .tocavel(enabled = enabled, shrink = 1f, onClick = onClick).padding(horizontal = 14.dp, vertical = 12.dp),
    ) {
        Text(title, style = AureaType.Base.merge(TextStyle(fontSize = 14.sp, fontWeight = FontWeight.W600,
            color = if (!enabled) AureaColors.Muted else if (primary) AureaColors.Accent else AureaColors.Text)))
        if (detail.isNotEmpty()) {
            Spacer(Modifier.height(2.dp))
            Text(detail, style = AureaType.Base.merge(TextStyle(fontSize = 12.sp, color = AureaColors.Muted)))
        }
    }
}

@Composable
private fun CameraQualityPicker(mode: Int, onSelect: (Int) -> Unit) {
    Row(Modifier.fillMaxWidth(), horizontalArrangement = Arrangement.spacedBy(8.dp)) {
        listOf(R.string.panel_rapido, R.string.panel_equilibrado, R.string.panel_alta_qualidade).forEachIndexed { index, label ->
            Box(Modifier.weight(1f).heightIn(min = 48.dp).clip(RoundedCornerShape(8.dp))
                .background(if (mode == index) AureaColors.AccentDim else AureaColors.Chip)
                .semantics { selected = mode == index }
                .tocavel(shrink = 1f, onClick = { onSelect(index) }).padding(8.dp), contentAlignment = Alignment.Center) {
                Text(stringResource(label), style = AureaType.Base.merge(TextStyle(fontSize = 12.sp,
                    color = if (mode == index) AureaColors.Accent else AureaColors.Text)), textAlign = androidx.compose.ui.text.style.TextAlign.Center)
            }
        }
    }
}

/**
 * 0.3.0: como o solve trata a câmera — as opções do 3D Camera Tracker do AE com
 * nome próprio: tipo de tomada (ângulo fixo, zoom variável, ângulo informado),
 * método (automático, típico, cena quase plana, tripé) e a distorção da lente.
 * [method] usa os códigos do motor: 0 auto, 1 típico, 2 tripé, 3 quase plana.
 */
@Composable
private fun CameraSolveOptions(
    shotType: Int, onShot: (Int) -> Unit,
    method: Int, onMethod: (Int) -> Unit,
    fov: Float, onFov: (Float) -> Unit,
    lens: Boolean, onLens: (Boolean) -> Unit,
    current: Float = 0f,
) {
    val label = AureaType.Base.merge(TextStyle(fontSize = 12.sp, color = AureaColors.Muted))
    Text(stringResource(R.string.cam_shot_type), style = label, modifier = Modifier.padding(top = 8.dp))
    ChoiceChips(listOf(R.string.cam_shot_fixed, R.string.cam_shot_zoom, R.string.cam_shot_known).map { stringResource(it) }, shotType, { picked ->
        onShot(picked)
        onFov(if (picked == 2) (if (fov > 0f) fov else if (current > 0f) current.coerceIn(10f, 120f) else 50f) else 0f)
    }, Modifier.testTag("cam.shot"))
    if (shotType == 2) {
        Text(stringResource(R.string.cam_fov_value, fov.roundToInt()), style = label)
        androidx.compose.material3.Slider(value = fov.coerceIn(10f, 120f), onValueChange = onFov, valueRange = 10f..120f)
    }
    Text(stringResource(R.string.cam_method), style = label)
    val order = listOf(0, 1, 3, 2)
    ChoiceChips(listOf(R.string.trk_auto, R.string.cam_method_typical, R.string.cam_method_flat, R.string.cam_tripod).map { stringResource(it) },
        order.indexOf(method).coerceAtLeast(0), { onMethod(order[it]) }, Modifier.testTag("cam.method"))
    Row(Modifier.fillMaxWidth().heightIn(min = 48.dp), verticalAlignment = Alignment.CenterVertically) {
        Column(Modifier.weight(1f)) {
            Text(stringResource(R.string.cam_lens_estimate), style = AureaType.Base.merge(TextStyle(fontSize = 13.sp)))
            Text(stringResource(R.string.cam_lens_hint), style = label)
        }
        Box(Modifier.testTag("cam.lens")) { AureaToggle(checked = lens, onCheckedChange = onLens) }
    }
}
