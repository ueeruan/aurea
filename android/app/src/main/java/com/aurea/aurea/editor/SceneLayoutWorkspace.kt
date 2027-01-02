package com.aurea.aurea.editor

import com.aurea.aurea.ui.i18n.KeepLtr
import androidx.compose.animation.AnimatedVisibility
import androidx.compose.animation.fadeIn
import androidx.compose.animation.fadeOut
import androidx.compose.foundation.background
import androidx.compose.foundation.Canvas
import androidx.compose.foundation.border
import androidx.compose.foundation.gestures.detectHorizontalDragGestures
import androidx.compose.ui.geometry.CornerRadius
import androidx.compose.ui.geometry.Offset
import androidx.compose.ui.geometry.Size
import androidx.compose.ui.graphics.Path
import androidx.compose.ui.graphics.drawscope.Stroke
import androidx.compose.ui.text.TextStyle
import androidx.compose.ui.text.drawText
import androidx.compose.ui.text.rememberTextMeasurer
import androidx.compose.ui.text.style.TextOverflow
import kotlin.math.abs
import kotlin.math.roundToInt
import androidx.compose.foundation.shape.CircleShape
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.ui.Alignment
import androidx.compose.ui.draw.clip
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.semantics.contentDescription
import androidx.compose.ui.semantics.role
import androidx.compose.ui.semantics.selected
import androidx.compose.ui.semantics.semantics
import androidx.compose.ui.semantics.stateDescription
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.text.style.TextAlign
import androidx.compose.ui.unit.sp
import com.aurea.aurea.ui.theme.AureaColors
import com.aurea.aurea.ui.theme.AureaSkin
import androidx.compose.ui.graphics.toArgb
import com.aurea.aurea.ui.theme.CupertinoGlyph
import com.aurea.aurea.ui.theme.CupertinoIcon
import com.aurea.aurea.ui.theme.LayerType
import com.aurea.aurea.ui.theme.tocavel
import com.aurea.aurea.ui.ds.AnchoredMenu
import com.aurea.aurea.ui.ds.AureaSurfaceTone
import com.aurea.aurea.ui.ds.MenuEntry
import kotlinx.coroutines.delay
import androidx.compose.foundation.horizontalScroll
import androidx.compose.foundation.verticalScroll
import androidx.compose.foundation.gestures.awaitEachGesture
import androidx.compose.foundation.gestures.awaitFirstDown
import androidx.compose.foundation.rememberScrollState
import androidx.compose.foundation.layout.*
import androidx.compose.foundation.text.KeyboardOptions
import androidx.compose.material3.*
import androidx.compose.runtime.*
import androidx.compose.ui.window.Dialog
import com.aurea.aurea.editor.panels.EditorPanel
import com.aurea.aurea.editor.panels.PanelContent
import com.aurea.aurea.editor.panels.AureaPropertyPanel
import androidx.compose.ui.focus.onFocusChanged
import androidx.compose.ui.input.pointer.PointerEventPass
import androidx.compose.ui.input.pointer.pointerInput
import androidx.compose.ui.text.TextRange
import androidx.compose.ui.text.input.TextFieldValue
import androidx.compose.ui.Modifier
import androidx.compose.ui.platform.testTag
import androidx.compose.ui.res.stringResource
import androidx.compose.ui.draw.clipToBounds
import androidx.compose.foundation.layout.displayCutoutPadding
import androidx.compose.runtime.DisposableEffect
import com.aurea.aurea.R
import androidx.compose.ui.text.input.KeyboardType
import androidx.compose.ui.unit.Dp
import androidx.compose.ui.unit.dp
import com.aurea.aurea.editor.panels.curveStart
import com.aurea.aurea.editor.panels.sameTrack
import com.aurea.aurea.editor.panels.effectTypeId
import com.aurea.aurea.effects.PluginRuntime
import com.aurea.aurea.effects.scenePluginMenuEntries
import androidx.activity.compose.rememberLauncherForActivityResult
import androidx.activity.result.contract.ActivityResultContracts
import com.aurea.aurea.state.EditorStore

/** Mobile scene workspace. Rendering and object/pose gestures keep their shared owner. */
@Composable
internal fun SceneLayoutWorkspace(store: EditorStore, ui: EditorUi, stage: @Composable (Modifier) -> Unit) {
    var materials by remember { mutableStateOf(false) }
    var lights by remember { mutableStateOf(false) }
    var addMenu by remember { mutableStateOf(false) }
    var area by remember { mutableIntStateOf(0) }
    var hierarchy by remember { mutableStateOf(false) }
    var expanded by remember { mutableStateOf(false) }
    var materialPanel by remember { mutableStateOf(EditorPanel.Element3D) }
    var addonEffect by remember { mutableStateOf<Int?>(null) }
    val addonPicker = rememberLauncherForActivityResult(ActivityResultContracts.OpenDocument()) { uri ->
        if (uri != null) PluginRuntime.beginInstall(uri)
    }
    val wide = sceneWide()
    var fullscreen by androidx.compose.runtime.saveable.rememberSaveable { mutableStateOf(false) }
    // Deitado a altura é pouca: as barras do sistema saem para dar espaço às viewports.
    val context = androidx.compose.ui.platform.LocalContext.current
    DisposableEffect(context, wide) {
        val bars = context.sceneActivity()?.window?.let { androidx.core.view.WindowCompat.getInsetsController(it, it.decorView) }
        if (wide) {
            bars?.systemBarsBehavior = androidx.core.view.WindowInsetsControllerCompat.BEHAVIOR_SHOW_TRANSIENT_BARS_BY_SWIPE
            bars?.hide(androidx.core.view.WindowInsetsCompat.Type.systemBars())
        }
        onDispose { if (wide) bars?.show(androidx.core.view.WindowInsetsCompat.Type.systemBars()) }
    }
    if (ui.adding) Dialog(onDismissRequest = { ui.adding = false }) {
        Surface { Box(Modifier.fillMaxWidth().fillMaxHeight(.8f)) { AddLayerPanel(store, ui) } }
    }
    if (addMenu) SceneSheet(onDismiss = { addMenu = false }) {
        Box(Modifier.fillMaxWidth().fillMaxHeight(.7f).testTag("scene.add.panel")) {
            StudioAddMenu(store, ui) { addMenu = false }
        }
    }
    // Relatórios #26/#27: as folhas da Cena deixam a cena à vista (antes 80 % da altura,
    // a mudança no material ou na luz só aparecia ao fechar o menu).
    if (materials) SceneSheet(onDismiss = { materials = false }) {
        Column(Modifier.fillMaxWidth().fillMaxHeight(.52f)) {
            PanelContent(store = store, panel = materialPanel, onClose = { materials = false },
                onOpenPanel = { materialPanel = it }, onOpenEffectsBrowser = { ui.effectsBrowser = true },
                modifier = Modifier.fillMaxWidth().weight(1f), alwaysHeader = true, focusedEffectType = addonEffect)
            if (materialPanel == EditorPanel.Curve) {
                PlayButton(store, Modifier.width(48.dp).align(Alignment.CenterHorizontally), tag = "curve.scene.play")
            }
        }
    }
    if (lights) SceneSheet(onDismiss = { lights = false }) {
        Column(Modifier.fillMaxWidth().fillMaxHeight(.42f)) {
            SceneSheetHeader(stringResource(R.string.pn_t3d_lighting)) { lights = false }
            Column(Modifier.fillMaxWidth().weight(1f).verticalScroll(rememberScrollState()).padding(horizontal = 12.dp).padding(bottom = 12.dp)) {
                SceneLightAddButtons(store)
                val light = remember(store.primary, store.curveRevision, store.detail, store.sceneSettingsRevision, store.panelPlayhead) { store.lightInfo() }
                light?.let { values -> AureaPropertyPanel(store, "light", values, onOpenCurve = {
                    lights = false; materialPanel = EditorPanel.Curve; materials = true
                }) }
            }
        }
    }
    val selected = store.layers.firstOrNull { it.id == store.primary }
    val openMaterial = { addonEffect = null; materialPanel = EditorPanel.Element3D; materials = true }
    val openLights = { lights = true }
    val isModel = selected?.kind == LayerType.Model3D.kind
    val isCamera = selected?.kind == LayerType.Camera.kind
    val canSculptCamera = isCamera && selected?.locked == false && store.groupInnerSelection == null
    val openAddon: (Int) -> Unit = { type ->
        if (store.effects.none { it.typeId == type }) store.addEffectAndFocus(type)
        addonEffect = type
        materialPanel = EditorPanel.Effects
        materials = true
    }
    val drawPlane = {
        store.exitSceneEditor()
        store.startDrawing(inScene = true)
    }
    // O painel 3D e os menus abrem o Esqueleto: ele vira a área de baixo.
    LaunchedEffect(store.skeletonPanel) { if (store.skeletonPanel) area = AREA_SKELETON }
    LaunchedEffect(isModel) { if (!isModel && area == AREA_SKELETON) area = 0 }
    LaunchedEffect(canSculptCamera) { if (!canSculptCamera && area == AREA_CAMERA_SCULPT) area = 0 }
    val chooseArea = { i: Int -> area = i; store.openSkeletonPanel(i == AREA_SKELETON) }
    val openCameraSculpt = {
        hierarchy = false
        fullscreen = false
        chooseArea(AREA_CAMERA_SCULPT)
    }
    val needKeys = stringResource(R.string.s3d_curve_need_keys)
    val openCurve = { lane: SceneLane? ->
        val start = lane?.let { store.curveStart(laneTrack(store, it)) }
        if (lane != null && start != null) {
            store.selectKeyframe(lane.layer, start)
            materialPanel = EditorPanel.Curve; materials = true
        } else store.showToast(needKeys)
    }
    val moreEntries = sceneMoreEntries(store, fullscreen) { fullscreen = !fullscreen }
    val viewEntries = sceneViewEntries(store)
    val pose = rigPoseActive(store)
    val keyHere = when {
        pose -> store.primary?.let { id -> store.playhead in laneFrames(store, SceneLane(id, store.poseBone)) } == true
        else -> store.detail?.takeIf { it.id == store.primary }?.let { d -> (0..8).any { d.hasKeyAtPlayhead(it) } } == true
    }
    androidx.activity.compose.BackHandler(enabled = hierarchy || area != 0 || expanded || addMenu || fullscreen || store.primary != null) {
        when {
            addMenu -> addMenu = false
            hierarchy -> hierarchy = false
            area != 0 -> chooseArea(0)
            expanded -> expanded = false
            fullscreen -> fullscreen = false
            else -> store.clearSelection()
        }
    }
    BoxWithConstraints(Modifier.fillMaxSize().background(AureaColors.Background)) {
        val available = maxHeight
        val fontScale = androidx.compose.ui.platform.LocalDensity.current.fontScale.coerceIn(1f, 2f)
        val headerHeight = SceneDims.Header + (12f * (fontScale - 1f)).dp
        val listWidth = minOf(300.dp, maxWidth * .72f)
        Column(Modifier.fillMaxSize()) {
            SceneMobileHeader(store, selected, headerHeight, hierarchy, onList = { hierarchy = !hierarchy }, entries = moreEntries)
            Box(Modifier.fillMaxWidth().weight(1f).background(AureaColors.EditorCanvas)) {
                KeepLtr { stage(Modifier.fillMaxSize()) }
                SceneViewTabs(store, Modifier.align(Alignment.TopStart).padding(start = 4.dp))
                SceneCompass(store, viewEntries, Modifier.align(Alignment.TopEnd).padding(end = 4.dp))
                if (hierarchy) {
                    // Tocar fora da lista fecha.
                    Box(Modifier.fillMaxSize().pointerInput(Unit) { awaitEachGesture { awaitFirstDown(); hierarchy = false } })
                    Box(Modifier.align(Alignment.TopStart).padding(start = 8.dp, end = 8.dp, bottom = 8.dp)
                        .width(listWidth).heightIn(max = if (wide) available else available * .5f)
                        .clip(RoundedCornerShape(topStart = 6.dp, topEnd = 20.dp, bottomEnd = 6.dp, bottomStart = 20.dp))
                        .background(AureaSkin.panel).testTag("scene.hierarchy.panel")) {
                        StudioOutliner(store) { hierarchy = false }
                    }
                }
                Column(Modifier.align(Alignment.BottomCenter).fillMaxWidth().padding(horizontal = 8.dp, vertical = 6.dp),
                    horizontalAlignment = Alignment.CenterHorizontally, verticalArrangement = Arrangement.spacedBy(6.dp)) {
                    if (store.rigFixMode && store.humanoidJoints != null) RigFixBar(store)
                }
            }
            if (!fullscreen) {
                SceneMobileTransport(store, expanded, keyHere, onKey = {
                    if (pose) store.togglePoseKey(store.poseBone < 0)
                    else store.primary?.let { store.toggleTransformKeyframe(IntArray(9) { it }, it) }
                }) { expanded = !expanded }
                val panelOpen = area == AREA_SKELETON || area == AREA_CAMERA_SCULPT
                val roomBelowPreview = (available - headerHeight - SceneDims.Transport - 80.dp).coerceAtLeast(0.dp)
                val panelHeight = minOf((available * .32f).coerceIn(96.dp, 230.dp), roomBelowPreview)
                val fontGrowth = ((fontScale - 1f) * 20f).dp
                // Aberta, a timeline toma o lugar dos eixos; deitado os dois cabem numa linha.
                val showAxes = !expanded || wide
                val lowerHeight = when {
                    panelOpen -> panelHeight
                    selected == null -> if (wide) 70.dp else SceneDims.AddHead + SceneDims.Tools + 14.dp
                    wide -> SceneDims.Tools + (if (pose) 0.dp else SceneDims.Axis) + 8.dp
                    else -> SceneDims.Tabs + SceneDims.Tools + 8.dp + (if (showAxes && !pose) SceneDims.Axis * 3 else 0.dp)
                } + fontGrowth
                val lanes = when { pose -> 4; selected != null -> 1; else -> store.layers.count { it.isThreeD } }
                val curve = laneHasCurve(store, store.primary?.let { SceneLane(it, if (pose) store.poseBone else -1) })
                val allLanes = store.layers.count { it.isThreeD } + (store.poseBones?.let { it.size / BONE_FLOATS } ?: 0)
                // A altura é a do que há para mostrar: poucas camadas não deixam um vazio embaixo.
                val openTimeline = SceneDims.Ruler + SceneDims.Lane * allLanes + (if (curve && !wide) 93.dp else 8.dp) + fontGrowth
                val desiredTimeline = if (expanded) minOf(openTimeline, (available * .40f).coerceIn(96.dp, 300.dp))
                    else minOf(SceneDims.Ruler + SceneDims.Lane * lanes + 8.dp, (available * .28f).coerceAtLeast(68.dp)) + fontGrowth
                val timelineHeight = minOf(desiredTimeline, (roomBelowPreview - minOf(lowerHeight, 116.dp)).coerceAtLeast(0.dp))
                if (timelineHeight >= 30.dp) Box(Modifier.fillMaxWidth().height(timelineHeight)) {
                    var picked by remember(store.primary) { mutableStateOf<Pair<SceneLane, Int>?>(null) }
                    SceneAnimation(store, picked, { picked = it }, {
                        openCurve(picked?.first ?: store.primary?.let { SceneLane(it, if (pose) store.poseBone else -1) })
                    }, expanded)
                }
                if (area == AREA_CAMERA_SCULPT) {
                    PanelContent(
                        store, EditorPanel.MotionSculpt, onClose = { chooseArea(0) },
                        onOpenPanel = {
                            chooseArea(0)
                            addonEffect = null
                            materialPanel = it
                            materials = true
                        },
                        onOpenEffectsBrowser = { ui.effectsBrowser = true },
                        modifier = Modifier.fillMaxWidth().height(panelHeight),
                        alwaysHeader = true,
                    )
                } else if (panelOpen) {
                    Column(Modifier.fillMaxWidth().height(panelHeight).clip(ScenePanelShape).background(AureaSkin.panel)) {
                        Row(verticalAlignment = Alignment.CenterVertically) {
                            ScenePanelBack { chooseArea(0) }
                            Text(
                                stringResource(R.string.skeleton_title),
                                color = AureaColors.Text, fontSize = 14.sp, fontWeight = FontWeight.SemiBold,
                            )
                        }
                        SceneToolbar(store, Modifier.fillMaxWidth())
                        com.aurea.aurea.editor.panels.SkeletonPanel(store, Modifier.fillMaxWidth().weight(1f))
                    }
                } else SceneBottomSheet((roomBelowPreview - timelineHeight).coerceAtLeast(96.dp)) {
                    if (selected == null) SceneAddPanel(sceneAddTools(store, ui, openLights), wide) { addMenu = true }
                    else SceneObjectPanel(store, selected, sceneObjectTools(store, selected, openMaterial, openLights, canSculptCamera,
                        onCameraSculpt = openCameraSculpt,
                        onAnimation = { expanded = !expanded },
                        onParts = {
                            com.aurea.aurea.editor.panels.Element3DRequest.tab = com.aurea.aurea.editor.panels.Tab3D.Parts
                            openMaterial()
                        },
                        onSkeleton = { chooseArea(AREA_SKELETON) },
                        onPivot = {
                            com.aurea.aurea.editor.panels.PanelRequests.transformTab = com.aurea.aurea.editor.panels.TransformTab.Pivo
                            materialPanel = EditorPanel.Transform; materials = true
                        },
                        onAddon = openAddon, onDrawPlane = drawPlane,
                        onImportAddon = { addonPicker.launch(arrayOf("application/zip", "application/octet-stream", "*/*")) }),
                        wide, showAxes, onTool = { tool ->
                            if (pose) store.choosePoseTool(if (tool == com.aurea.aurea.state.GIZMO_MOVE) com.aurea.aurea.state.POSE_TOOL_MOVE else com.aurea.aurea.state.POSE_TOOL_ROTATE)
                            else store.chooseSceneTool(tool)
                        }, onDeselect = store::clearSelection)
                }
            }
        }
    }
}

@Composable
private fun ScenePanelBack(onBack: () -> Unit) {
    SceneMobileIcon(CupertinoGlyph.ChevronLeft, stringResource(R.string.edit_back), "scene.dock.back", onClick = onBack)
}

/** Nada escolhido: o que entra na cena com um toque (o + abre a lista completa). */
@Composable
private fun sceneAddTools(store: EditorStore, ui: EditorUi, onLights: () -> Unit): List<SceneTool> = listOf(
    SceneTool(CupertinoGlyph.Cube, stringResource(R.string.s3d_mobile_models), "scene.add.model") { ui.addTab = AddTab.Model3D; ui.adding = true },
    SceneTool(CupertinoGlyph.Textformat, stringResource(R.string.sh_add_text_3d), "scene.add.text",
        locked = com.aurea.aurea.effects.Text3DGate.locked()) { store.addText3D() },
    SceneTool(CupertinoGlyph.Lightbulb, stringResource(R.string.s3d_tab_light), "scene.add.light", onClick = onLights),
    SceneTool(CupertinoGlyph.Videocam, stringResource(R.string.scene_view_camera), "scene.add.camera") { store.addCamera() },
    SceneTool(CupertinoGlyph.PhotoOnRectangle, stringResource(R.string.sh_add_tab_media), "scene.add.media") { ui.addTab = AddTab.Media; ui.adding = true },
)

/** Objeto escolhido: só as ferramentas que valem para ele. */
@Composable
private fun sceneObjectTools(store: EditorStore, selected: com.aurea.aurea.engine.LayerRow, onMaterial: () -> Unit, onLights: () -> Unit,
                             canSculptCamera: Boolean, onCameraSculpt: () -> Unit, onAnimation: () -> Unit, onParts: () -> Unit,
                             onSkeleton: () -> Unit, onPivot: () -> Unit, onAddon: (Int) -> Unit, onDrawPlane: () -> Unit,
                             onImportAddon: () -> Unit): List<SceneTool> {
    val isModel = selected.kind == LayerType.Model3D.kind
    val isCamera = selected.kind == LayerType.Camera.kind
    var addons by remember { mutableStateOf(false) }
    val tools = mutableListOf<SceneTool>()
    if (canSculptCamera) tools += SceneTool(CupertinoGlyph.Scribble, stringResource(R.string.camera_sculpt_title), "scene.camera.sculpt", onClick = onCameraSculpt)
    if (isModel || store.shape3d != null || store.text3d != null || store.image3d != null)
        tools += SceneTool(CupertinoGlyph.CircleLefthalfFill, stringResource(R.string.scene_material), "scene.material", onClick = onMaterial)
    if (selected.kind == LayerType.Light.kind) tools += SceneTool(CupertinoGlyph.Lightbulb, stringResource(R.string.pn_t3d_lighting), "scene.light", onClick = onLights)
    tools += SceneTool(CupertinoGlyph.Scribble, stringResource(R.string.s3d_animation), "scene.animation", onClick = onAnimation)
    if (isModel || store.shape3d != null) tools += SceneTool(CupertinoGlyph.SquareOnSquare, stringResource(R.string.shape3d_parts), "scene.parts", onClick = onParts)
    if (isModel) tools += SceneTool(CupertinoGlyph.PersonCropCircle, stringResource(R.string.skeleton_title), "scene.skeleton", onClick = onSkeleton)
    tools += SceneTool(CupertinoGlyph.SmallcircleCircle, stringResource(R.string.om_ap_tf_pivot), "scene.pivot", onClick = onPivot)
    val unlocked = store.detail?.locked != true
    val model = isModel && unlocked
    val entries = listOf(
        MenuEntry.Item(stringResource(R.string.fx_model_repeat), CupertinoGlyph.SquareOnSquare, enabled = model, tag = "scene.addons.repeater") { onAddon(effectTypeId("aurea.3d.replicator")) },
        MenuEntry.Item(stringResource(R.string.fx3d_name_deform), CupertinoGlyph.Scribble, enabled = model, tag = "scene.addons.deform") { onAddon(effectTypeId("aurea.3d.deform")) },
        MenuEntry.Item(stringResource(R.string.fx3d_name_scatter), CupertinoGlyph.Sparkles, enabled = model, tag = "scene.addons.scatter") { onAddon(effectTypeId("aurea.3d.scatter_surface")) },
        MenuEntry.Item(stringResource(R.string.fx3d_name_physics), CupertinoGlyph.ArrowDownToLine, enabled = model, tag = "scene.addons.physics") { onAddon(effectTypeId("aurea.3d.physics")) },
        MenuEntry.Item(stringResource(R.string.fx3d_name_force), CupertinoGlyph.SmallcircleCircle, enabled = model, tag = "scene.addons.force") { onAddon(effectTypeId("aurea.3d.force_field")) },
        MenuEntry.Item(stringResource(R.string.fx3d_name_camera_motion), CupertinoGlyph.Videocam, enabled = isCamera && unlocked, tag = "scene.addons.cameraMotion") { onAddon(effectTypeId("aurea.camera.motion")) },
        MenuEntry.Item(stringResource(R.string.fx_model_toon), CupertinoGlyph.CubeFill, enabled = model, tag = "scene.addons.toon") { onAddon(effectTypeId("aurea.3d.toon")) },
        // O que não serve para este objeto não aparece (antes ficava apagado, enchendo a lista).
    ).filter { it.enabled } + listOf(
        MenuEntry.Item(stringResource(R.string.scene_drawing_plane), CupertinoGlyph.Pencil, tag = "scene.addons.drawing", onClick = onDrawPlane),
        MenuEntry.Divider,
        MenuEntry.Item(stringResource(R.string.plug_install), CupertinoGlyph.Folder, enabled = store.busyMessage == null, tag = "scene.plugins.install", onClick = onImportAddon),
    ) + if (addons) scenePluginMenuEntries(store, onAddon) else emptyList()
    tools += SceneTool(CupertinoGlyph.Sparkles, stringResource(R.string.scene_extras), "scene.addons", menu = {
        AnchoredMenu(addons, { addons = false }, entries, tone = AureaSurfaceTone.Editor, alignEnd = true, tag = "scene.addons.list")
    }) { addons = true }
    return tools
}

/** O ⋯ da cena: o que vale para a tela e, com objeto escolhido, duplicar e excluir. */
@Composable
private fun sceneMoreEntries(store: EditorStore, fullscreen: Boolean, onFullscreen: () -> Unit): List<MenuEntry> {
    val on = stringResource(R.string.common_on)
    val off = stringResource(R.string.common_off)
    val out = mutableListOf<MenuEntry>(
        MenuEntry.Item(stringResource(R.string.scene_axes), glyph = CupertinoGlyph.Cube, keepOpen = true, tag = "scene.more.axes",
            shortcut = stringResource(if (store.gizmoLocalSpace) R.string.scene_axes_local else R.string.scene_axes_world)) { store.toggleGizmoSpace() },
        MenuEntry.Item(stringResource(R.string.scene_autokey), glyph = CupertinoGlyph.SuitDiamond, keepOpen = true, tag = "scene.more.autokey",
            shortcut = if (store.autoKeyTransforms) on else off) { store.autoKeyTransforms = !store.autoKeyTransforms },
        MenuEntry.Item(stringResource(R.string.scene_guides), glyph = if (ViewModes.hideOverlay) CupertinoGlyph.EyeSlash else CupertinoGlyph.Eye, keepOpen = true, tag = "scene.more.guides",
            shortcut = stringResource(if (ViewModes.hideOverlay) R.string.scene_guides_off else R.string.scene_guides_on)) { ViewModes.hideOverlay = !ViewModes.hideOverlay },
        MenuEntry.Item(stringResource(R.string.s3d_fullscreen), glyph = if (fullscreen) CupertinoGlyph.FullscreenExit else CupertinoGlyph.Fullscreen, checked = fullscreen, tag = "scene.more.fullscreen", onClick = onFullscreen),
    )
    val selection = store.selection
    if (selection.isNotEmpty()) {
        val rows = store.layers.filter { it.id in selection }
        out += MenuEntry.Divider
        out += MenuEntry.Item(stringResource(R.string.s3d_duplicate), glyph = CupertinoGlyph.DocOnDoc, tag = "scene.duplicate") { store.duplicateLayers() }
        out += MenuEntry.Item(if (rows.size == 1) stringResource(R.string.s3d_delete_named, rows[0].name) else stringResource(R.string.editor_excluir_selecao),
            glyph = CupertinoGlyph.Trash, enabled = rows.any { !it.locked }, destructive = true, tag = "scene.delete") { store.deleteLayers(selection, ripple = false) }
    }
    return out
}

/** As vistas prontas (toque na bússola) e as duas maneiras de tocar na cena sem mexer no objeto. */
@Composable
private fun sceneViewEntries(store: EditorStore): List<MenuEntry> {
    val pose = rigPoseActive(store)
    val view = { label: String, yaw: Float, pitch: Float -> MenuEntry.Item(label) { store.snapSceneView(yaw, pitch) } }
    return listOf(
        MenuEntry.Item(stringResource(R.string.s3d_view_frame), glyph = CupertinoGlyph.CameraViewfinder, tag = "scene.viewport.frame") { sceneFrameAll(store) },
        MenuEntry.Divider,
        view(stringResource(R.string.om_view_front), 0f, 0f),
        view(stringResource(R.string.om_view_back), 180f, 0f),
        view(stringResource(R.string.om_view_left), -90f, 0f),
        view(stringResource(R.string.om_view_right), 90f, 0f),
        view(stringResource(R.string.om_view_top), store.sceneYaw, 80f),
        view(stringResource(R.string.om_view_bottom), store.sceneYaw, -80f),
        MenuEntry.Divider,
        MenuEntry.Item(stringResource(R.string.s3d_tool_hand), glyph = CupertinoGlyph.HandRaised, checked = store.sceneHand) {
            if (pose) store.choosePoseTool(if (store.sceneHand) com.aurea.aurea.state.POSE_TOOL_ROTATE else com.aurea.aurea.state.POSE_TOOL_HAND)
            else store.chooseSceneTool(if (store.sceneHand) store.gizmoTool else com.aurea.aurea.state.SCENE_TOOL_HAND)
        },
        MenuEntry.Item(stringResource(R.string.s3d_menu_select), glyph = CupertinoGlyph.SmallcircleCircle, checked = store.sceneSelectOnly && !store.sceneHand) {
            val picking = store.sceneSelectOnly && !store.sceneHand
            if (pose) store.choosePoseTool(if (picking) com.aurea.aurea.state.POSE_TOOL_ROTATE else com.aurea.aurea.state.POSE_TOOL_SELECT)
            else store.chooseSceneTool(if (picking) store.gizmoTool else com.aurea.aurea.state.SCENE_TOOL_SELECT)
        },
    )
}

/**
 * 0.5.2: adicionar luz direto na folha de Iluminação (par do `SceneLightControls`
 * do iOS): pontual, paralela, spot, ambiente e o Flare 3D. A luz nova vira a
 * selecionada e o painel logo abaixo já é o dela.
 */
@Composable
private fun SceneLightAddButtons(store: EditorStore) {
    // Tipos do motor (Engine::add_light): 0 paralela, 1 pontual, 2 spot, 3 ambiente, 4 Flare 3D.
    val kinds = listOf(
        R.string.scene_light_directional to 0,
        R.string.scene_light_point to 1,
        R.string.scene_light_spot to 2,
        R.string.scene_light_ambient to 3,
        R.string.scene_flare3d to EditorStore.LIGHT_FLARE,
    )
    Column(Modifier.fillMaxWidth().padding(top = 4.dp, bottom = 12.dp), verticalArrangement = Arrangement.spacedBy(8.dp)) {
        kinds.chunked(3).forEach { row ->
            Row(Modifier.fillMaxWidth(), horizontalArrangement = Arrangement.spacedBy(8.dp)) {
                row.forEach { (label, kind) ->
                    val text = stringResource(label)
                    val description = stringResource(R.string.s3d_add_named, text)
                    Box(Modifier.weight(1f).heightIn(min = 44.dp).clip(RoundedCornerShape(8.dp)).background(AureaColors.SurfaceHigh)
                        .semantics { contentDescription = description; role = androidx.compose.ui.semantics.Role.Button }
                        .tocavel(haptic = true) { store.addLight(kind) }
                        .padding(horizontal = 6.dp, vertical = 10.dp).testTag("scene.light.add.$kind"),
                        contentAlignment = Alignment.Center) {
                        Text(text, color = AureaColors.Text, fontSize = 13.sp, fontWeight = FontWeight.Medium, maxLines = 1,
                            overflow = TextOverflow.Ellipsis, textAlign = TextAlign.Center)
                    }
                }
                repeat(3 - row.size) { Spacer(Modifier.weight(1f)) }
            }
        }
    }
}

/** Deitado (ou tablet): uma linha de barra e o gráfico ao lado da timeline. */
@Composable
private fun sceneWide(): Boolean {
    val configuration = androidx.compose.ui.platform.LocalConfiguration.current
    return configuration.screenWidthDp >= 600 && configuration.screenWidthDp > configuration.screenHeightDp
}

private tailrec fun android.content.Context.sceneActivity(): android.app.Activity? = when (this) {
    is android.app.Activity -> this
    is android.content.ContextWrapper -> baseContext.sceneActivity()
    else -> null
}

private const val AREA_SKELETON = 3
private const val AREA_CAMERA_SCULPT = 4

// --- Cena 3D: menu Adicionar -------------------------------------------------------

@Composable
private fun StudioAddMenu(store: EditorStore, ui: EditorUi, onClose: () -> Unit) {
    Column(Modifier.fillMaxSize()) {
        SceneSheetHeader(stringResource(R.string.panel_adicionar).removePrefix("+ "), closeTag = "scene.add.close", onClose = onClose)
        StudioAddChoices(store, ui, onClose, Modifier.weight(1f))
    }
}

@Composable
private fun StudioAddChoices(store: EditorStore, ui: EditorUi, onClose: () -> Unit, modifier: Modifier) {
    Column(modifier.fillMaxWidth().verticalScroll(rememberScrollState()).padding(12.dp),
        verticalArrangement = Arrangement.spacedBy(10.dp)) {
        Row(Modifier.fillMaxWidth().clip(RoundedCornerShape(topStart = 18.dp, topEnd = 6.dp, bottomEnd = 18.dp, bottomStart = 6.dp)).background(AureaSkin.play)
            .tocavel(haptic = true) { onClose(); ui.addTab = AddTab.Model3D; ui.adding = true }
            .padding(horizontal = 14.dp, vertical = 12.dp), verticalAlignment = Alignment.CenterVertically) {
            CupertinoIcon(CupertinoGlyph.CubeFill, 20.dp, Color.White)
            Spacer(Modifier.width(10.dp))
            Column(Modifier.weight(1f)) {
                Text(stringResource(R.string.s3d_import_model), color = Color.White, fontSize = 14.sp, fontWeight = FontWeight.SemiBold)
                Text(stringResource(R.string.s3d_import_formats), color = Color.White.copy(alpha = .75f), fontSize = 11.sp)
            }
        }
        StudioSection(stringResource(R.string.shape3d_title))
        // Shape3DKind (engine/include/aurea/scene3d/Shape3D.hpp): 0 cubo, 1 esfera,
        // 2 cilindro, 3 cone, 4 pirâmide, 5 toro.
        val meshes = listOf(R.string.s3d_cube to 0, R.string.s3d_sphere to 1, R.string.s3d_cylinder to 2,
            R.string.s3d_cone to 3, R.string.s3d_pyramid to 4, R.string.s3d_torus to 5)
        meshes.chunked(3).forEach { row ->
            Row(horizontalArrangement = Arrangement.spacedBy(6.dp)) {
                row.forEach { (label, kind) ->
                    StudioTile(CupertinoGlyph.CubeFill, stringResource(label), Modifier.weight(1f), shape = kind) {
                        onClose()
                        store.addShape3D(kind)
                    }
                }
            }
        }
        StudioSection(stringResource(R.string.s3d_section_other))
        val text3dLabel = stringResource(R.string.sh_add_text_3d)
        val text3dLocked = com.aurea.aurea.effects.Text3DGate.locked()
        val others = listOf<Triple<Char, String, () -> Unit>>(
            Triple(CupertinoGlyph.Textformat, text3dLabel) { store.addText3D() },
            Triple(CupertinoGlyph.PhotoOnRectangle, stringResource(R.string.sh_add_tab_media)) {
                ui.addTab = AddTab.Media; ui.adding = true
            },
            Triple(CupertinoGlyph.Lightbulb, stringResource(R.string.scene_light_point)) { store.addLight(1) },
            Triple(CupertinoGlyph.Lightbulb, stringResource(R.string.scene_light_directional)) { store.addLight(0) },
            Triple(CupertinoGlyph.Lightbulb, stringResource(R.string.scene_light_spot)) { store.addLight(2) },
            // AE compositing (bug B9): 3 = luz ambiente; o Flare 3D passou para 4 (Engine::kAddLightFlare).
            Triple(CupertinoGlyph.Lightbulb, stringResource(R.string.scene_light_ambient)) { store.addLight(3) },
            Triple(CupertinoGlyph.Sparkles, stringResource(R.string.scene_flare3d)) { store.addLight(EditorStore.LIGHT_FLARE) },
            Triple(CupertinoGlyph.Videocam, stringResource(R.string.panel_camera_3d)) { store.addCamera() },
            Triple(CupertinoGlyph.SmallcircleCircle, stringResource(R.string.s3d_empty)) { store.addNull(true) },
            Triple(CupertinoGlyph.Camera, stringResource(R.string.real_camera_title)) { store.startRealCamera() },
            Triple(CupertinoGlyph.Pencil, stringResource(R.string.scene_drawing_plane)) { store.exitSceneEditor(); store.startDrawing(inScene = true) },
        )
        others.chunked(3).forEach { row ->
            Row(horizontalArrangement = Arrangement.spacedBy(6.dp)) {
                row.forEach { (glyph, label, action) ->
                    StudioTile(glyph, label, Modifier.weight(1f), locked = label == text3dLabel && text3dLocked) { onClose(); action() }
                }
                repeat(3 - row.size) { Spacer(Modifier.weight(1f)) }
            }
        }
    }
}

@Composable
private fun StudioSection(t: String) = Text(t, color = AureaColors.Muted, fontSize = 12.5.sp, fontWeight = FontWeight.SemiBold)

@Composable
private fun StudioTile(glyph: Char, label: String, modifier: Modifier, locked: Boolean = false, shape: Int? = null, onClick: () -> Unit) {
    val desc = stringResource(R.string.s3d_add_named, label)
    Column(modifier.tocavel(haptic = true, onClick = onClick)
        .padding(vertical = 10.dp, horizontal = 4.dp).semantics { contentDescription = desc }, horizontalAlignment = Alignment.CenterHorizontally) {
        Box {
            if (shape == null) CupertinoIcon(glyph, 22.dp, AureaColors.Text)
            else Canvas(Modifier.size(26.dp)) { drawShape3DIcon(shape) }
            // 0.5.4: recurso pago sem o acesso (Texto 3D): o cadeado do Hyper.
            if (locked) com.aurea.aurea.effects.HyperLockBadge(Modifier.align(Alignment.TopEnd).offset(x = 14.dp, y = (-6).dp))
        }
        Spacer(Modifier.height(6.dp))
        Text(label, color = AureaColors.Text, fontSize = 12.sp, maxLines = 1, overflow = TextOverflow.Ellipsis)
    }
}

// --- Cena 3D: área de baixo --------------------------------------------------------

private data class SceneLane(val layer: Long, val node: Int = -1)

/** As chaves que a linha mostra. São as mesmas da timeline principal: não há cópia. */
private fun laneKeys(store: EditorStore, lane: SceneLane): List<com.aurea.aurea.engine.KeyframeRow> {
    val all = store.keyframes[lane.layer].orEmpty()
    return if (lane.node >= 0) all.filter { it.property == com.aurea.aurea.engine.TrackProperty.BONE_POSE && it.effectIndex == lane.node && it.timelineVisible }
    else all.filter { it.effectIndex < 0 && it.property <= 12 && it.timelineVisible }
}

/** Uma trilha só da linha (um eixo do osso): é a que o gráfico mostra. */
private fun laneTrack(store: EditorStore, lane: SceneLane): List<com.aurea.aurea.engine.KeyframeRow> {
    val all = laneKeys(store, lane)
    val first = all.firstOrNull() ?: return emptyList()
    return all.filter { it.sameTrack(first) }.sortedBy { it.time }
}

/** Tempo local da camada → quadro da composição. */
private fun laneShift(store: EditorStore, layer: Long): Int =
    store.layers.firstOrNull { it.id == layer }?.let { it.startFrame - it.offsetFrames } ?: 0

private fun laneFrames(store: EditorStore, lane: SceneLane): List<Int> {
    val shift = laneShift(store, lane.layer)
    return laneKeys(store, lane).map { it.time + shift }.distinct().sorted()
}

/** A lista de ossos, a timeline em segundos e o gráfico da curva, lado a lado. */
/** Uma curva precisa de dois keyframes na mesma trilha. */
private fun laneHasCurve(store: EditorStore, lane: SceneLane?): Boolean = lane != null && laneTrack(store, lane).size >= 2

@Composable
private fun SceneAnimation(store: EditorStore, picked: Pair<SceneLane, Int>?, onPick: (Pair<SceneLane, Int>?) -> Unit, onCurve: () -> Unit, expanded: Boolean = true) {
    val end = (store.project.durationFrames.coerceAtLeast(2)) - 1
    val fps = store.project.fps.toFloat().coerceAtLeast(1f)
    val layer = store.primary
    val pose = store.rigPoseMode && store.poseBones != null
    // Chave sendo arrastada: linha, de onde saiu e onde está agora.
    var dragging by remember(layer) { mutableStateOf<Triple<SceneLane, Int, Int>?>(null) }
    var gestureCenter by remember(layer, expanded) { mutableFloatStateOf(Float.NaN) }
    val objects = store.layers.filter { it.isThreeD }
    var folded by remember(layer) { mutableStateOf(false) }
    // Os ossos entram na lista só na pose ou com a timeline aberta.
    val bones = store.poseBones?.takeIf { pose || expanded }
    val rows = buildList {
        objects.filter { expanded || layer == null || it.id == layer }.forEach { o ->
            add(SceneLane(o.id))
            if (o.id == layer && bones != null && !folded) {
                for (i in 0 until bones.size / BONE_FLOATS) add(SceneLane(o.id, bones[i * BONE_FLOATS].toInt()))
            }
        }
    }
    val hasCurve = laneHasCurve(store, picked?.first ?: layer?.let { SceneLane(it, if (pose) store.poseBone else -1) })
    val keysOf = remember(store.keyframes, store.layers, rows) { rows.associateWith { laneFrames(store, it) } }
    val fontScale = androidx.compose.ui.platform.LocalDensity.current.fontScale.coerceIn(1f, 2f)
    val rowH = SceneDims.Lane + ((fontScale - 1f) * 14f).dp
    val rulerH = SceneDims.Ruler + ((fontScale - 1f) * 10f).dp
    val scroll = rememberScrollState()
    // Escolheu um osso na viewport: a lista vai até ele.
    val density = androidx.compose.ui.platform.LocalDensity.current
    LaunchedEffect(store.poseBone, pose) {
        val at = rows.indexOfFirst { it.layer == layer && it.node == store.poseBone }
        val h = with(density) { rowH.roundToPx() }
        if (pose && at >= 0 && (at * h < scroll.value || (at + 1) * h > scroll.value + scroll.viewportSize)) scroll.animateScrollTo(at * h)
    }
    val measurer = rememberTextMeasurer()
    val leaf = remember { Path() }
    val canvas = AureaColors.Background
    val keyPicked = AureaColors.Keyframe; val head = AureaSkin.play; val headLine = AureaColors.Text; val ink = Color(com.aurea.aurea.editor.timeline.AmClipColors.INK)
    val grid = AureaColors.TickWeak; val muted = AureaColors.Muted; val line = AureaColors.EditorBarLine
    val brand = AureaSkin.brand
    // As camadas na cor do tema, como na timeline principal (AmClipColors).
    val bodies = remember(brand) { com.aurea.aurea.editor.timeline.AmClipColors.table(brand.toArgb()) }
    val activeLane = picked?.first ?: layer?.let { SceneLane(it, if (pose) store.poseBone else -1) }
    val wide = sceneWide()
    val labelWidth = if (wide) 140.dp else 104.dp
    Column(Modifier.fillMaxSize()) {
      Box(Modifier.fillMaxWidth().weight(1f)) {
      Row(Modifier.fillMaxSize()) {
        Column(Modifier.width(labelWidth).fillMaxHeight()) {
            Spacer(Modifier.height(rulerH))
            Column(Modifier.verticalScroll(scroll)) {
                rows.forEach { lane ->
                    val bone = lane.node >= 0
                    val row = objects.firstOrNull { it.id == lane.layer }
                    val on = lane.layer == layer && lane.node == (if (pose) store.poseBone else -1)
                    val name = if (bone) store.modelNodeName(lane.node) else row?.name.orEmpty()
                    Row(Modifier.fillMaxWidth().height(rowH)
                        .semantics(mergeDescendants = true) { contentDescription = name; role = androidx.compose.ui.semantics.Role.Button; selected = on }
                        .tocavel {
                            if (bone) { if (!store.rigPoseMode) store.setRigPose(true); store.choosePoseBone(lane.node) }
                            else store.select(lane.layer, openOptions = false)
                        }.padding(start = if (bone) 24.dp else 12.dp, end = 4.dp), verticalAlignment = Alignment.CenterVertically) {
                        val tint = if (on) AureaColors.Text else AureaColors.Muted
                        if (bone) CupertinoIcon(CupertinoGlyph.Link, 11.dp, tint)
                        else if (row != null && row.id == layer && bones != null) Box(Modifier.size(24.dp, rowH).tocavel { folded = !folded }, contentAlignment = Alignment.CenterStart) {
                            CupertinoIcon(if (folded) CupertinoGlyph.ChevronRight else CupertinoGlyph.ChevronDown, 11.dp, AureaColors.Muted)
                        } else if (row != null) CupertinoIcon(if (row.visible) LayerType.of(row.kind).glyph else CupertinoGlyph.EyeSlash, 15.dp, tint)
                        Spacer(Modifier.width(6.dp))
                        Text(name, color = tint, fontSize = 12.5.sp, fontWeight = if (on) FontWeight.W700 else FontWeight.W500,
                            maxLines = 1, overflow = TextOverflow.Ellipsis, modifier = Modifier.weight(1f))
                    }
                }
            }
        }
        Spacer(Modifier.width(1.dp))
        Canvas(Modifier.weight(1f).fillMaxHeight().clipToBounds().testTag("scene.timeline").pointerInput(rows, keysOf, end, expanded, labelWidth) {
            awaitEachGesture {
                val down = awaitFirstDown()
                val originFrame = store.playhead.toFloat().coerceIn(0f, end.toFloat())
                val geometry = SceneTimelineGeometry(size.width.toFloat(), labelWidth.toPx(), density.density, fps, end, expanded, originFrame)
                if (!expanded) gestureCenter = originFrame
                if (store.playing) store.pause()
                val row = ((down.position.y - rulerH.toPx() + scroll.value) / rowH.toPx()).toInt()
                val track = if (down.position.y > rulerH.toPx()) rows.getOrNull(row) else null
                val frames = track?.let { keysOf[it] }.orEmpty()
                val near = frames.minByOrNull { abs(geometry.xOf(it.toFloat()) - down.position.x) }?.takeIf { abs(geometry.xOf(it.toFloat()) - down.position.x) < 14.dp.toPx() }
                if (near != null && track != null) {
                    onPick(track to near)
                    if (track.layer != layer) store.select(track.layer, openOptions = false)
                    if (track.node >= 0) {
                        if (!store.rigPoseMode) store.setRigPose(true)
                        store.choosePoseBone(track.node)
                    } else if (rigPoseActive(store)) store.choosePoseBone(-1)
                    store.seek(near)
                } else {
                    onPick(null)
                    if (expanded) store.seek(geometry.frameAt(down.position.x))
                }
                val slop = 6.dp.toPx()
                var moved = false
                try {
                    while (true) {
                        val e = awaitPointerEvent(); val ch = e.changes.firstOrNull { it.pressed } ?: break
                        val deltaX = ch.position.x - down.position.x
                        if (!moved && abs(deltaX) > slop) moved = true
                        if (near == null) {
                            if (expanded) store.seek(geometry.frameAt(ch.position.x))
                            else if (moved) {
                                gestureCenter = geometry.pannedFrame(deltaX)
                                store.seek(gestureCenter.roundToInt())
                            }
                        } else if (track != null && moved) {
                            dragging = Triple(track, near, geometry.frameAt(geometry.xOf(near.toFloat()) + deltaX))
                        }
                        ch.consume()
                    }
                    if (near == null && !moved && !expanded) store.seek(geometry.frameAt(down.position.x))
                    // All properties at the grabbed instant move in one original undo command.
                    dragging?.let { (lane, from, to) ->
                        if (to != from) {
                            val shift = laneShift(store, lane.layer)
                            store.moveKeyframesTogether(lane.layer, laneKeys(store, lane).filter { it.time + shift == from }, to - from)
                            onPick(lane to to)
                            store.seek(to)
                        }
                    }
                } finally {
                    dragging = null
                    gestureCenter = Float.NaN
                }
            }
        }) {
            val center = if (gestureCenter.isFinite()) gestureCenter else store.playhead.toFloat()
            val geometry = SceneTimelineGeometry(size.width, labelWidth.toPx(), density.density, fps, end, expanded, center)
            fun x(f: Float) = geometry.xOf(f)
            val rt = rulerH.toPx(); val rh = rowH.toPx()
            // Régua em segundos: o menor passo com rótulos a pelo menos 56 dp.
            val seconds = end / fps
            val stepS = listOf(.1f, .25f, .5f, 1f, 2f, 5f, 10f, 30f, 60f).firstOrNull { it * fps * geometry.pixelsPerFrame >= 56.dp.toPx() } ?: 120f
            rows.forEachIndexed { r, lane ->
                val top = rt + r * rh - scroll.value
                if (top + rh < rt || top > size.height) return@forEachIndexed
                val cy = top + rh / 2
                val row = if (lane.node < 0) objects.firstOrNull { it.id == lane.layer } else null
                val on = lane.layer == layer
                if (row != null) {
                    val left = x(row.startFrame.toFloat()); val right = x(row.endFrame.toFloat())
                    val gap = 3.dp.toPx()
                    if (right > 0f && left < size.width && right - left > 1f) {
                        AureaSkin.leafInto(leaf, left, top + gap, right, top + rh - gap, this.density)
                        drawPath(leaf, Color(bodies.getOrElse(row.kind) { bodies[0] }), alpha = when { !row.visible -> .22f; on -> 1f; else -> .55f })
                    }
                }
                val move = dragging?.takeIf { it.first == lane }
                val frames = keysOf[lane].orEmpty().map { f0 -> if (move != null && f0 == move.second) move.third else f0 }
                if (row == null && frames.size >= 2) drawLine(muted.copy(alpha = .5f), Offset(x(frames.min().toFloat()), cy), Offset(x(frames.max().toFloat()), cy), 1.dp.toPx())
                keysOf[lane].orEmpty().forEach { f0 ->
                    val f = if (move != null && f0 == move.second) move.third else f0
                    val c = Offset(x(f.toFloat()), cy); val rr = 5.5.dp.toPx()
                    val p = Path().apply { moveTo(c.x, c.y - rr); lineTo(c.x + rr, c.y); lineTo(c.x, c.y + rr); lineTo(c.x - rr, c.y); close() }
                    drawPath(p, if (picked?.first == lane && picked.second == f0) keyPicked else ink, alpha = if (on) 1f else .6f)
                }
            }
            // A régua fica por cima das camadas quando a lista corre.
            drawRect(canvas, Offset.Zero, Size(size.width, rt))
            val firstSecond = if (expanded) 0f else geometry.frameAt(0f) / fps
            val lastSecond = if (expanded) seconds else geometry.frameAt(size.width) / fps
            var t = kotlin.math.floor(firstSecond / stepS) * stepS
            while (t <= lastSecond + .001f) {
                val xx = x(t * fps)
                drawLine(grid, Offset(xx, rt - 6.dp.toPx()), Offset(xx, rt), 1f)
                val text = if (stepS < 1f) "%.1fs".format(java.util.Locale.ROOT, t) else "${t.toInt()}s"
                val l = measurer.measure(text, TextStyle(color = muted, fontSize = 10.sp))
                drawText(l, topLeft = Offset(xx - l.size.width / 2f, 2.dp.toPx()))
                for (k in 1..4) { val xm = x((t + stepS * k / 5f) * fps); if (xm < size.width) drawLine(grid.copy(alpha = .5f), Offset(xm, rt - 3.dp.toPx()), Offset(xm, rt), 1f) }
                t += stepS
            }
            val px = x((if (expanded) store.playhead.coerceIn(0, end).toFloat() else center))
            drawLine(headLine, Offset(px, rt - 4.dp.toPx()), Offset(px, size.height), 2.dp.toPx(), androidx.compose.ui.graphics.StrokeCap.Round)
            val time = measurer.measure(editClock((if (expanded) store.playhead.coerceIn(0, end) else center.roundToInt()), fps),
                TextStyle(color = Color.White, fontSize = 11.sp, fontWeight = FontWeight.W700, fontFeatureSettings = "tnum"))
            val half = time.size.width / 2f + 9.dp.toPx()
            // Aberta, a ficha encosta na borda em vez de sair da tela.
            val tx = if (size.width > half * 2f) px.coerceIn(half, size.width - half) else px
            AureaSkin.leafInto(leaf, tx - half, 1.dp.toPx(), tx + half, rt - 3.dp.toPx(), this.density)
            drawPath(leaf, head)
            drawText(time, topLeft = Offset(tx - time.size.width / 2f, (rt - 2.dp.toPx() - time.size.height) / 2f))
        }
        if (wide && expanded && hasCurve) {
            Box(Modifier.width(1.dp).fillMaxHeight().background(line))
            SceneCurveGraph(store, activeLane, onCurve, Modifier.width(176.dp).fillMaxHeight())
        }
      }
      if (!expanded) Box(Modifier.align(Alignment.TopCenter).width(1.dp).fillMaxHeight().testTag("scene.playhead"))
      }
       if (!wide && expanded && hasCurve) {
          Box(Modifier.fillMaxWidth().height(1.dp).background(line))
          SceneCurveGraph(store, activeLane, onCurve, Modifier.fillMaxWidth().height(84.dp))
      }
    }
}

/** O gráfico da trilha escolhida, em % entre o menor e o maior valor. Tocar abre o editor. */
@Composable
private fun SceneCurveGraph(store: EditorStore, lane: SceneLane?, onOpen: () -> Unit, modifier: Modifier) {
    val keys = remember(store.keyframes, lane) { lane?.let { laneTrack(store, it) }.orEmpty() }
    val measurer = rememberTextMeasurer()
    val brand = AureaColors.Brand; val accent = AureaColors.Accent; val grid = AureaColors.EditorBarLine; val muted = AureaColors.Muted
    val description = stringResource(R.string.s3d_curve)
    Canvas(modifier.semantics { contentDescription = description }.tocavel(onClick = onOpen).testTag("scene.graph")) {
        val left = 30.dp.toPx(); val top = 12.dp.toPx(); val bottom = size.height - 12.dp.toPx(); val right = size.width - 8.dp.toPx()
        fun y(p: Float) = bottom - p / 100f * (bottom - top)
        for (p in listOf(0f, 50f, 100f)) {
            drawLine(grid.copy(alpha = .5f), Offset(left, y(p)), Offset(right, y(p)), 1f)
            val l = measurer.measure("${p.toInt()}", TextStyle(color = muted, fontSize = 10.sp))
            drawText(l, topLeft = Offset(left - l.size.width - 5.dp.toPx(), y(p) - l.size.height / 2f))
        }
        drawLine(grid, Offset(left, top), Offset(left, bottom), 1f)
        if (keys.size < 2) return@Canvas
        val t0 = keys.first().time; val t1 = keys.last().time.coerceAtLeast(t0 + 1)
        val lo = keys.minOf { it.value }; val hi = keys.maxOf { it.value }
        val span = (hi - lo).takeIf { it > 1e-5f }
        fun pct(v: Float) = if (span == null) 50f else (v - lo) / span * 100f
        fun x(t: Float) = left + (t - t0) / (t1 - t0) * (right - left)
        val curve = Path()
        keys.zipWithNext().forEachIndexed { i, (a, b) ->
            if (i == 0) curve.moveTo(x(a.time.toFloat()), y(pct(a.value)))
            for (k in 1..16) {
                val u = k / 16f; val e = u * u * (3f - 2f * u)
                curve.lineTo(x(a.time + (b.time - a.time) * u), y(pct(a.value + (b.value - a.value) * e)))
            }
        }
        drawPath(curve, brand, style = Stroke(2.dp.toPx()))
        keys.forEach { drawCircle(accent, 3.dp.toPx(), Offset(x(it.time.toFloat()), y(pct(it.value)))) }
    }
}

@Composable
private fun StudioOutliner(store: EditorStore, onPicked: () -> Unit) {
    val objects = store.layers.filter { it.isThreeD }
    val bones = store.poseBones?.takeIf { store.rigPoseMode }
    var folded by remember { mutableStateOf(emptySet<Long>()) }
    Column(Modifier.fillMaxWidth().verticalScroll(rememberScrollState()).padding(bottom = 6.dp)) {
        Row(Modifier.fillMaxWidth().height(44.dp).padding(start = 14.dp), verticalAlignment = Alignment.CenterVertically) {
            Text(stringResource(R.string.scene_objects), color = AureaColors.Muted, fontSize = 12.5.sp, fontWeight = FontWeight.SemiBold, maxLines = 1,
                overflow = TextOverflow.Ellipsis, modifier = Modifier.weight(1f))
            if (store.layers.size > 1) Box(Modifier.fillMaxHeight().testTag("scene.hierarchy.all").tocavel(haptic = true) { store.selectAll() }.padding(horizontal = 14.dp),
                contentAlignment = Alignment.Center) {
                Text(stringResource(R.string.s3d_select_all), color = AureaColors.Text, fontSize = 13.sp, fontWeight = FontWeight.SemiBold, maxLines = 1)
            }
        }
        objects.forEach { o ->
            val hasBones = bones != null && bones.isNotEmpty() && o.id == store.primary
            val visibilityLabel = stringResource(if (o.visible) R.string.editor_ocultar_camada else R.string.editor_mostrar_camada)
            val expandLabel = stringResource(if (o.id in folded) R.string.panel_expandir else R.string.s3d_mobile_collapse)
            Row(Modifier.fillMaxWidth().height(44.dp).testTag("scene.hierarchy.row.${o.id}")
                .semantics { contentDescription = o.name; role = androidx.compose.ui.semantics.Role.Button; selected = o.id in store.selection }
                .tocavel {
                    store.select(o.id, openOptions = false)
                    // Na pose a lista continua: o próximo toque costuma ser num osso.
                    if (!store.rigPoseMode) onPicked()
                }, verticalAlignment = Alignment.CenterVertically) {
                if (hasBones) Box(Modifier.size(36.dp, 44.dp).testTag("scene.hierarchy.expand.${o.id}")
                    .semantics { contentDescription = expandLabel; role = androidx.compose.ui.semantics.Role.Button }
                    .tocavel { folded = if (o.id in folded) folded - o.id else folded + o.id }, contentAlignment = Alignment.Center) {
                    CupertinoIcon(if (o.id in folded) CupertinoGlyph.ChevronRight else CupertinoGlyph.ChevronDown, 12.dp, AureaColors.Muted)
                } else Spacer(Modifier.width(8.dp))
                com.aurea.aurea.ui.ds.MinDot(o.id in store.selection)
                Spacer(Modifier.width(8.dp))
                CupertinoIcon(LayerType.of(o.kind).glyph, 18.dp, if (o.id in store.selection) AureaColors.Text else AureaColors.Muted)
                Text(o.name, color = if (o.id in store.selection) AureaColors.Text else AureaColors.Muted, fontSize = 13.5.sp,
                    fontWeight = if (o.id in store.selection) FontWeight.W700 else FontWeight.W500, maxLines = 1, overflow = TextOverflow.Ellipsis,
                    modifier = Modifier.weight(1f).padding(horizontal = 8.dp))
                SceneMobileIcon(if (o.visible) CupertinoGlyph.Eye else CupertinoGlyph.EyeSlash, visibilityLabel, "scene.hierarchy.visible.${o.id}") {
                    store.setLayerVisible(o.id, !o.visible)
                }
            }
            if (bones != null && o.id == store.primary && o.id !in folded) {
                val count = bones.size / BONE_FLOATS
                fun depth(i: Int): Int { var dd = 0; var p = bones[i * BONE_FLOATS + 1].toInt(); while (p >= 0 && dd < 64) { dd++; p = bones[p * BONE_FLOATS + 1].toInt() }; return dd }
                for (i in 0 until count) {
                    val node = bones[i * BONE_FLOATS].toInt()
                    StudioOutRow(2 + depth(i).coerceAtMost(8), null, store.modelNodeName(node), store.poseBone == node, false, null) {
                        store.choosePoseBone(node)
                    }
                }
            }
        }
    }
}

@Composable
private fun StudioOutRow(depth: Int, glyph: Char?, name: String, on: Boolean, keyed: Boolean,
                         delete: Pair<String, () -> Unit>?, onClick: () -> Unit) {
    Row(Modifier.fillMaxWidth().height(44.dp).tocavel(onClick = onClick).padding(start = (10 + depth * 14).dp, end = 6.dp), verticalAlignment = Alignment.CenterVertically) {
        if (glyph != null) CupertinoIcon(glyph, 14.dp, AureaColors.Muted)
        else Text("◇", color = AureaColors.Muted, fontSize = 11.sp)
        Spacer(Modifier.width(6.dp))
        Text(name, color = if (on) AureaColors.Text else AureaColors.Muted, fontSize = 13.sp, maxLines = 1,
            overflow = TextOverflow.Ellipsis, modifier = Modifier.weight(1f))
        if (keyed) Text("◆", color = AureaColors.Keyframe, fontSize = 10.sp)
        if (delete != null) Box(Modifier.size(44.dp).clip(RoundedCornerShape(8.dp)).tocavel(onClick = delete.second)
            .semantics { contentDescription = delete.first }, contentAlignment = Alignment.Center) {
            CupertinoIcon(CupertinoGlyph.Trash, 14.dp, AureaColors.Muted)
        }
    }
}

/**
 * Folha de baixo da Cena 3D (material e luz): luz ~42 %, material ~52 % da tela, e deixa a
 * cena à vista em cima, com véu leve (o [com.aurea.aurea.ui.ds.AureaModalSheet]
 * escurece demais para ver o material mudar). Par do iOS: `.sheet` com
 * `.presentationDetents([.medium, .large])` no SceneLayoutWorkspace.
 */
@OptIn(ExperimentalMaterial3Api::class)
@Composable
private fun SceneSheet(onDismiss: () -> Unit, content: @Composable () -> Unit) {
    ModalBottomSheet(
        onDismissRequest = onDismiss,
        sheetState = rememberModalBottomSheetState(skipPartiallyExpanded = true),
        containerColor = AureaColors.EditorPanel,
        contentColor = AureaColors.Text,
        scrimColor = Color.Transparent,   // #27: a cena muda ao vivo sem véu por cima
        shape = RoundedCornerShape(topStart = 18.dp, topEnd = 18.dp),
        dragHandle = {
            Box(Modifier.padding(top = 10.dp, bottom = 6.dp).size(width = 36.dp, height = 5.dp)
                .clip(RoundedCornerShape(3.dp)).background(Color(0x2EFFFFFF)))
        },
    ) {
        Column(Modifier.navigationBarsPadding()) { content() }
    }
}

/** Título da folha + Fechar (48 dp). */
@Composable
private fun SceneSheetHeader(title: String, closeTag: String? = null, onClose: () -> Unit) {
    val close = stringResource(R.string.common_close)
    Row(Modifier.fillMaxWidth().height(48.dp).padding(start = 16.dp, end = 4.dp), verticalAlignment = Alignment.CenterVertically) {
        Text(title, color = AureaColors.Text, fontSize = 15.sp, fontWeight = FontWeight.W600, maxLines = 1, modifier = Modifier.weight(1f))
        Box(Modifier.size(48.dp).then(if (closeTag != null) Modifier.testTag(closeTag) else Modifier)
            .semantics { contentDescription = close }.tocavel(onClick = onClose), contentAlignment = Alignment.Center) {
            CupertinoIcon(CupertinoGlyph.Xmark, 16.dp, AureaColors.Muted)
        }
    }
}

@Composable
private fun ScenePillButton(glyph: Char, label: String, onClick: () -> Unit) {
    Row(Modifier.height(40.dp).clip(RoundedCornerShape(20.dp)).background(ShellColors.FloatingDark)
        .tocavel(haptic = true, onClick = onClick).padding(horizontal = 14.dp), verticalAlignment = Alignment.CenterVertically) {
        CupertinoIcon(glyph, 16.dp, AureaColors.Text)
        Spacer(Modifier.width(6.dp))
        Text(label, color = AureaColors.Text, fontSize = 13.sp, fontWeight = FontWeight.W500, maxLines = 1)
    }
}

/** Barra do Corrigir esqueleto (AutoRig 3D, 0.3.6): dica, progresso dos pesos e concluir. */
@Composable
private fun RigFixBar(store: EditorStore) {
    val working = store.autoRigState == 1
    val text = if (working) stringResource(R.string.rig3d_working, (store.autoRigProgress * 100f).toInt().coerceIn(0, 100))
               else stringResource(R.string.rig3d_fix_hint)
    Text(text, color = AureaColors.Text, fontSize = 12.sp,
        textAlign = TextAlign.Center, modifier = Modifier.padding(horizontal = 24.dp)
            .background(ShellColors.FloatingDark, RoundedCornerShape(12.dp)).padding(horizontal = 12.dp, vertical = 8.dp))
    Row(Modifier.fillMaxWidth().horizontalScroll(rememberScrollState()).padding(horizontal = 12.dp),
        horizontalArrangement = Arrangement.spacedBy(8.dp), verticalAlignment = Alignment.CenterVertically) {
        if (working) ScenePillButton(CupertinoGlyph.ArrowCounterclockwise, stringResource(R.string.rig3d_cancel)) { store.cancelAutoRig() }
        ScenePillButton(CupertinoGlyph.CheckmarkAlt, stringResource(R.string.rig_done)) { store.setRigFix(false) }
    }
}

/** "mm:ss:qq" do quadro. */
private fun editClock(frame: Int, fps: Float): String {
    val safe = fps.coerceAtLeast(1f)
    val at = frame.coerceAtLeast(0)
    val seconds = (at / safe).toInt()
    val rest = (at - kotlin.math.ceil(seconds * safe).toInt()).coerceAtLeast(0)
    return "%02d:%02d:%02d".format(java.util.Locale.ROOT, seconds / 60, seconds % 60, rest)
}
