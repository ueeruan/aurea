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
    var transform by remember { mutableStateOf(false) }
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
        transform = false
        chooseArea(AREA_CAMERA_SCULPT)
    }
    val menus = studioMenus(store, selected, openMaterial, openLights) { chooseArea(AREA_SKELETON) }
    LaunchedEffect(store.primary) { if (store.primary == null) transform = false }
    val needKeys = stringResource(R.string.s3d_curve_need_keys)
    val openCurve = {
        val lane = store.primary?.let { SceneLane(it, if (rigPoseActive(store)) store.poseBone else -1) }
        val start = lane?.let { store.curveStart(laneTrack(store, it)) }
        if (lane != null && start != null) {
            store.selectKeyframe(lane.layer, start)
            materialPanel = EditorPanel.Curve; materials = true
        } else store.showToast(needKeys)
    }
    val moreEntries = listOf(
        MenuEntry.Item(stringResource(R.string.s3d_fullscreen), glyph = CupertinoGlyph.Fullscreen) { fullscreen = !fullscreen },
        MenuEntry.Item(stringResource(R.string.s3d_area_properties), glyph = CupertinoGlyph.SliderHorizontal3, enabled = selected != null) { chooseArea(1) },
        MenuEntry.Item(stringResource(R.string.s3d_menu_view), submenu = menus.view),
        MenuEntry.Item(stringResource(R.string.s3d_menu_object), submenu = menus.mode),
        MenuEntry.Item(stringResource(R.string.s3d_menu_select), submenu = menus.select),
        MenuEntry.Item(stringResource(R.string.s3d_tool_hand), glyph = CupertinoGlyph.HandRaised) {
            if (rigPoseActive(store)) store.choosePoseTool(com.aurea.aurea.state.POSE_TOOL_HAND)
            else store.chooseSceneTool(com.aurea.aurea.state.SCENE_TOOL_HAND)
        },
        MenuEntry.Item(stringResource(R.string.s3d_menu_select), glyph = CupertinoGlyph.SmallcircleCircle) {
            if (rigPoseActive(store)) store.choosePoseTool(com.aurea.aurea.state.POSE_TOOL_SELECT)
            else store.chooseSceneTool(com.aurea.aurea.state.SCENE_TOOL_SELECT)
        },
        MenuEntry.Item(stringResource(R.string.skeleton_ik), glyph = CupertinoGlyph.Link, enabled = rigPoseActive(store)) { store.choosePoseTool(com.aurea.aurea.state.POSE_TOOL_IK) },
        MenuEntry.Item(stringResource(R.string.s3d_prev_key), glyph = CupertinoGlyph.BackwardEnd) { store.stepToKeyframe(-1) },
        MenuEntry.Item(stringResource(R.string.s3d_next_key), glyph = CupertinoGlyph.ForwardEnd) { store.stepToKeyframe(1) },
        MenuEntry.Item(stringResource(if (store.autoKeyTransforms) R.string.s3d_autokey_on else R.string.s3d_autokey_off), checked = store.autoKeyTransforms, keepOpen = true) { store.autoKeyTransforms = !store.autoKeyTransforms },
        MenuEntry.Item(stringResource(R.string.s3d_curve), glyph = CupertinoGlyph.Scribble, enabled = selected != null, onClick = openCurve),
        MenuEntry.Item(stringResource(R.string.s3d_delete_key), glyph = CupertinoGlyph.Xmark, enabled = selected != null) {
            store.primary?.let { id ->
                val lane = SceneLane(id, if (rigPoseActive(store)) store.poseBone else -1)
                val shift = laneShift(store, id)
                store.deleteKeyframesTogether(id, laneKeys(store, lane).filter { it.time + shift == store.playhead })
            }
        },
    ) + listOfNotNull(
        if (isCamera) {
            MenuEntry.Item(stringResource(R.string.camera_sculpt_title), glyph = CupertinoGlyph.Scribble,
                enabled = canSculptCamera, tag = "scene.more.cameraSculpt", onClick = openCameraSculpt)
        } else null,
    ) + menus.more
    androidx.activity.compose.BackHandler(enabled = hierarchy || transform || area != 0 || expanded || addMenu || fullscreen) {
        when {
            addMenu -> addMenu = false
            hierarchy -> hierarchy = false
            area != 0 -> chooseArea(0)
            transform -> transform = false
            expanded -> expanded = false
            else -> fullscreen = false
        }
    }
    BoxWithConstraints(Modifier.fillMaxSize().background(AureaColors.Background)) {
        val available = maxHeight
        val fontScale = androidx.compose.ui.platform.LocalDensity.current.fontScale.coerceIn(1f, 2f)
        val headerHeight = (48f + 12f * (fontScale - 1f)).dp
        val dockHeight = (70f + 18f * (fontScale - 1f)).dp
        val transportHeight = 44.dp
        val hierarchyWidth = minOf(300.dp, maxWidth * .65f, (maxWidth - 108.dp).coerceAtLeast(0.dp))
        Column(Modifier.fillMaxSize()) {
            SceneMobileHeader(
                store, ui, selected?.name, headerHeight, hierarchy,
                onHierarchy = { hierarchy = !hierarchy },
                onAdd = { hierarchy = false; addMenu = true },
                entries = moreEntries,
            )
            Box(Modifier.fillMaxWidth().weight(1f).background(AureaColors.EditorCanvas)) {
                KeepLtr { stage(Modifier.fillMaxSize()) }
                SceneViewportControls(store, Modifier.align(Alignment.TopStart).padding(8.dp))
                val hierarchyShape = RoundedCornerShape(14.dp)
                if (hierarchy) Box(Modifier.align(Alignment.TopEnd).padding(8.dp)
                    .width(hierarchyWidth).fillMaxHeight(if (wide) 1f else .68f)
                    .clip(hierarchyShape).background(AureaColors.EditorPanel)
                    .border(1.dp, AureaColors.EditorBarLine, hierarchyShape).testTag("scene.hierarchy.panel")) {
                    StudioOutliner(store)
                }
                Column(Modifier.align(Alignment.BottomCenter).fillMaxWidth().padding(horizontal = 8.dp, vertical = 6.dp),
                    horizontalAlignment = Alignment.CenterHorizontally, verticalArrangement = Arrangement.spacedBy(6.dp)) {
                    if (transform && selected != null && !rigPoseActive(store)) SceneXYZControls(store)
                    if (store.rigFixMode && store.humanoidJoints != null) RigFixBar(store)
                }
            }
            if (!fullscreen) {
                SceneMobileTransport(store, expanded, { expanded = !expanded })
                val panelOpen = area == 1 || area == AREA_SKELETON || area == AREA_CAMERA_SCULPT
                val roomBelowPreview = (available - headerHeight - transportHeight - 80.dp).coerceAtLeast(0.dp)
                val panelHeight = minOf((available * .32f).coerceIn(96.dp, 230.dp), roomBelowPreview)
                val lowerHeight = if (panelOpen) panelHeight else dockHeight
                val desiredTimeline = if (expanded) (available * .40f).coerceIn(96.dp, 280.dp)
                    else (available * .24f).coerceIn(64.dp, 130.dp) + ((fontScale - 1f) * 20f).dp
                val timelineHeight = minOf(desiredTimeline, (roomBelowPreview - lowerHeight).coerceAtLeast(0.dp))
                if (timelineHeight >= 30.dp) Box(Modifier.fillMaxWidth().height(timelineHeight)) {
                    var picked by remember(store.primary) { mutableStateOf<Pair<SceneLane, Int>?>(null) }
                    SceneAnimation(store, picked, { picked = it }, {
                        val lane = picked?.first ?: store.primary?.let { SceneLane(it, if (rigPoseActive(store)) store.poseBone else -1) }
                        val start = lane?.let { store.curveStart(laneTrack(store, it)) }
                        if (lane != null && start != null) {
                            store.selectKeyframe(lane.layer, start)
                            materialPanel = EditorPanel.Curve; materials = true
                        }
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
                    Column(Modifier.fillMaxWidth().height(panelHeight).background(AureaColors.EditorPanel)) {
                        Row(verticalAlignment = Alignment.CenterVertically) {
                            ScenePanelBack { chooseArea(0) }
                            Text(
                                stringResource(if (area == AREA_SKELETON) R.string.skeleton_title else R.string.s3d_area_properties),
                                color = AureaColors.Text, fontSize = 14.sp, fontWeight = FontWeight.SemiBold,
                            )
                        }
                        if (area == AREA_SKELETON) {
                            SceneToolbar(store, Modifier.fillMaxWidth())
                            com.aurea.aurea.editor.panels.SkeletonPanel(store, Modifier.fillMaxWidth().weight(1f))
                        } else StudioProperties(store, openMaterial, openLights)
                    }
                } else SceneMobileDock(store, ui, dockHeight, openMaterial, openLights,
                    onAddon = openAddon, onDrawPlane = drawPlane, onImportAddon = {
                        addonPicker.launch(arrayOf("application/zip", "application/octet-stream", "*/*"))
                    },
                    onTransform = { tool ->
                        if (rigPoseActive(store)) store.choosePoseTool(if (tool == com.aurea.aurea.state.GIZMO_MOVE) com.aurea.aurea.state.POSE_TOOL_MOVE else com.aurea.aurea.state.POSE_TOOL_ROTATE)
                        else store.chooseSceneTool(tool)
                        transform = true
                    }, onAnimation = { expanded = !expanded; transform = false }, onPivot = {
                        com.aurea.aurea.editor.panels.PanelRequests.transformTab = com.aurea.aurea.editor.panels.TransformTab.Pivo
                        materialPanel = EditorPanel.Transform; materials = true
                    }, onParts = {
                        com.aurea.aurea.editor.panels.Element3DRequest.tab = com.aurea.aurea.editor.panels.Tab3D.Parts
                        openMaterial()
                    }, onCameraSculpt = openCameraSculpt,
                    onBack = { transform = false; store.clearSelection() })
            }
        }
    }
}

@Composable
private fun SceneMobileHeader(
    store: EditorStore, ui: EditorUi, selectedName: String?, height: Dp,
    hierarchy: Boolean, onHierarchy: () -> Unit, onAdd: () -> Unit, entries: List<MenuEntry>,
) {
    Column(Modifier.fillMaxWidth().height(height).background(AureaColors.EditorBar)) {
        Row(Modifier.weight(1f).padding(horizontal = 4.dp), verticalAlignment = Alignment.CenterVertically) {
            SceneMobileIcon(CupertinoGlyph.ChevronLeft, stringResource(R.string.editor_voltar_editor), "scene.home", onClick = store::exitSceneEditor)
            Column(Modifier.weight(1f).padding(horizontal = 4.dp)) {
                Text(stringResource(R.string.scene_workspace), color = AureaColors.Text, fontSize = 15.sp,
                    fontWeight = FontWeight.SemiBold, maxLines = 1, overflow = TextOverflow.Ellipsis,
                    modifier = Modifier.testTag("scene.header.title"))
                if (!selectedName.isNullOrBlank()) Text(selectedName, color = AureaColors.Muted, fontSize = 11.sp,
                    maxLines = 1, overflow = TextOverflow.Ellipsis)
            }
            SceneMobileIcon(CupertinoGlyph.RectangleStack, stringResource(R.string.editor_escalonar_camadas),
                "scene.hierarchy", hierarchy, onClick = onHierarchy)
            SceneMobileIcon(CupertinoGlyph.Plus, stringResource(R.string.panel_adicionar), "scene.add", prominent = true, onClick = onAdd)
            SceneMobileMenu(entries, "scene.header.more")
            SceneMobileIcon(CupertinoGlyph.SquareArrowUp, stringResource(R.string.om_tb_share), "scene.export") {
                if (store.playing) store.pause()
                ui.exporting = true
            }
        }
        HorizontalDivider(color = AureaColors.EditorBarLine)
    }
}

@Composable
private fun SceneViewportControls(store: EditorStore, modifier: Modifier) {
    val shape = RoundedCornerShape(12.dp)
    Row(modifier.clip(shape).background(AureaColors.EditorBar.copy(alpha = .94f))
        .border(1.dp, AureaColors.EditorBarLine, shape)) {
        SceneMobileIcon(
            if (store.sceneCameraView) CupertinoGlyph.Cube else CupertinoGlyph.Videocam,
            stringResource(if (store.sceneCameraView) R.string.s3d_view_perspective else R.string.s3d_view_camera),
            "scene.viewport.camera", store.sceneCameraView, enabled = store.sculpt?.spatialCamera != true,
            onClick = store::toggleSceneCameraView,
        )
        SceneMobileIcon(CupertinoGlyph.CameraViewfinder, stringResource(R.string.s3d_view_frame),
            "scene.viewport.frame", onClick = { sceneFrameAll(store) })
    }
}

@Composable
private fun SceneMobileIcon(glyph: Char, label: String, tag: String, selected: Boolean = false,
                            enabled: Boolean = true, prominent: Boolean = false, destructive: Boolean = false,
                            onClick: () -> Unit) {
    Box(Modifier.size(44.dp).testTag(tag)
        .semantics {
            contentDescription = label
            role = androidx.compose.ui.semantics.Role.Button
            if (selected) this.selected = true
        }
        .tocavel(enabled = enabled, haptic = true, onClick = onClick), contentAlignment = Alignment.Center) {
        val tint = when {
            !enabled -> AureaColors.Disabled
            prominent -> AureaColors.OnAction
            selected -> AureaColors.Accent
            destructive -> AureaColors.Danger
            else -> AureaColors.Text
        }
        val fill = when {
            prominent -> AureaColors.Brand
            selected -> AureaColors.AccentDim
            else -> Color.Transparent
        }
        Box(Modifier.size(34.dp).clip(RoundedCornerShape(9.dp)).background(fill), contentAlignment = Alignment.Center) {
            CupertinoIcon(glyph, 20.dp, tint)
        }
    }
}

@Composable
private fun SceneMobileMenu(entries: List<MenuEntry>, tag: String) {
    var open by remember { mutableStateOf(false) }
    Box {
        SceneMobileIcon(CupertinoGlyph.Ellipsis, stringResource(R.string.s3d_more), tag) { open = true }
        AnchoredMenu(open, { open = false }, entries, tone = AureaSurfaceTone.Editor, alignEnd = true, tag = "$tag.list")
    }
}

@Composable
private fun SceneMobileTransport(store: EditorStore, expanded: Boolean, onExpand: () -> Unit) {
    Box(Modifier.fillMaxWidth().height(44.dp).background(AureaColors.EditorBar)) {
        Row(Modifier.align(Alignment.CenterStart)) {
            SceneMobileIcon(CupertinoGlyph.ArrowUturnLeft, stringResource(R.string.editor_desfazer), "scene.undo", enabled = store.project.canUndo, onClick = store::undo)
            SceneMobileIcon(CupertinoGlyph.ArrowUturnRight, stringResource(R.string.editor_refazer), "scene.redo", enabled = store.project.canRedo, onClick = store::redo)
            val selection = store.selection
            if (selection.isNotEmpty()) {
                SceneMobileIcon(CupertinoGlyph.Trash,
                    stringResource(if (selection.size == 1) R.string.editor_excluir_camada else R.string.editor_excluir_selecao),
                    "scene.delete", enabled = store.layers.any { it.id in selection && !it.locked }, destructive = true) {
                    store.deleteLayers(selection, ripple = false)
                }
            }
        }
        Box(Modifier.align(Alignment.Center)) {
            SceneMobileIcon(if (store.playing) CupertinoGlyph.PauseFill else CupertinoGlyph.PlayFill,
                stringResource(if (store.playing) R.string.s3d_pause else R.string.s3d_play), "scene.transport.play", onClick = store::togglePlayback)
        }
        Row(Modifier.align(Alignment.CenterEnd)) {
            SceneMobileIcon(CupertinoGlyph.SuitDiamond, stringResource(R.string.s3d_insert_key_desc), "scene.key", enabled = store.primary != null) {
                if (rigPoseActive(store)) store.togglePoseKey(store.poseBone < 0)
                else store.primary?.let { store.toggleTransformKeyframe(IntArray(9) { it }, it) }
            }
            SceneMobileIcon(if (expanded) CupertinoGlyph.ChevronDown else CupertinoGlyph.ChevronUp,
                stringResource(if (expanded) R.string.s3d_mobile_collapse else R.string.panel_expandir), "scene.timeline.expand", expanded, onClick = onExpand)
        }
    }
}

@Composable
private fun ScenePanelBack(onBack: () -> Unit) {
    SceneMobileIcon(CupertinoGlyph.ChevronLeft, stringResource(R.string.edit_back), "scene.dock.back", onClick = onBack)
}

@Composable
private fun SceneMobileDock(store: EditorStore, ui: EditorUi, height: Dp,
                            onMaterial: () -> Unit, onLights: () -> Unit, onAddon: (Int) -> Unit,
                            onDrawPlane: () -> Unit, onImportAddon: () -> Unit, onTransform: (Int) -> Unit,
                            onAnimation: () -> Unit, onPivot: () -> Unit, onParts: () -> Unit,
                            onCameraSculpt: () -> Unit, onBack: () -> Unit) {
    val selected = store.layers.firstOrNull { it.id == store.primary }
    Row(Modifier.fillMaxWidth().height(height).background(AureaColors.EditorBar)
        .padding(start = 4.dp, end = 4.dp, top = 6.dp, bottom = 6.dp)
        .testTag("scene.dock"), verticalAlignment = Alignment.CenterVertically) {
        if (selected != null) ScenePanelBack(onBack)
        Row(Modifier.weight(1f).fillMaxHeight().horizontalScroll(rememberScrollState()),
            horizontalArrangement = Arrangement.spacedBy(4.dp)) {
            if (selected == null) {
                SceneDockAction(CupertinoGlyph.Cube, stringResource(R.string.s3d_mobile_models), "scene.add.model") {
                    ui.addTab = AddTab.Model3D; ui.adding = true
                }
                SceneDockAction(CupertinoGlyph.Videocam, stringResource(R.string.panel_camera_3d), "scene.add.camera") { store.addCamera() }
                SceneDockAction(CupertinoGlyph.Lightbulb, stringResource(R.string.pn_t3d_lighting), "scene.add.light", onClick = onLights)
                SceneDockAction(CupertinoGlyph.PhotoOnRectangle, stringResource(R.string.sh_add_tab_media), "scene.add.media") {
                    ui.addTab = AddTab.Media; ui.adding = true
                }
                SceneDockAction(CupertinoGlyph.Textformat, stringResource(R.string.sh_add_text_3d), "scene.add.text",
                    locked = com.aurea.aurea.effects.Text3DGate.locked()) { store.addText3D() }
            } else {
                if (selected.kind == LayerType.Camera.kind && !selected.locked && store.groupInnerSelection == null)
                    SceneDockAction(CupertinoGlyph.Scribble, stringResource(R.string.camera_sculpt_title),
                        "scene.camera.sculpt", onClick = onCameraSculpt)
                SceneDockAction(CupertinoGlyph.Move, stringResource(R.string.gizmo_tool_move), "scene.tool.move",
                    store.gizmoTool == com.aurea.aurea.state.GIZMO_MOVE, hint = gizmoToolHint(store, com.aurea.aurea.state.GIZMO_MOVE)) { onTransform(com.aurea.aurea.state.GIZMO_MOVE) }
                SceneDockAction(CupertinoGlyph.ArrowCounterclockwise, stringResource(R.string.gizmo_tool_rotate), "scene.tool.rotate",
                    store.gizmoTool == com.aurea.aurea.state.GIZMO_ROTATE, hint = gizmoToolHint(store, com.aurea.aurea.state.GIZMO_ROTATE)) { onTransform(com.aurea.aurea.state.GIZMO_ROTATE) }
                if (!rigPoseActive(store)) SceneDockAction(CupertinoGlyph.ArrowDownRightSquare, stringResource(R.string.gizmo_tool_scale), "scene.tool.scale",
                    store.gizmoTool == com.aurea.aurea.state.GIZMO_SCALE, hint = gizmoToolHint(store, com.aurea.aurea.state.GIZMO_SCALE)) { onTransform(com.aurea.aurea.state.GIZMO_SCALE) }
                if (selected.kind == LayerType.Model3D.kind || store.shape3d != null || store.text3d != null || store.image3d != null)
                    SceneDockAction(CupertinoGlyph.CubeFill, stringResource(R.string.scene_material), "scene.material", onClick = onMaterial)
                if (selected.kind == LayerType.Light.kind)
                    SceneDockAction(CupertinoGlyph.Lightbulb, stringResource(R.string.pn_t3d_lighting), "scene.light", onClick = onLights)
                SceneDockAction(CupertinoGlyph.Play, stringResource(R.string.s3d_animation), "scene.animation", onClick = onAnimation)
                if (selected.kind == LayerType.Model3D.kind || store.shape3d != null)
                    SceneDockAction(CupertinoGlyph.SquareOnSquare, stringResource(R.string.shape3d_parts), "scene.parts", onClick = onParts)
                SceneDockAction(CupertinoGlyph.SmallcircleCircle, stringResource(R.string.om_ap_tf_pivot), "scene.pivot", onClick = onPivot)
            }
            var addons by remember { mutableStateOf(false) }
            Box {
                SceneDockAction(CupertinoGlyph.Sparkles, stringResource(R.string.scene_addons), "scene.addons") { addons = true }
                val modelSelected = selected?.kind == LayerType.Model3D.kind && store.detail?.locked != true
                val plugins = if (addons) scenePluginMenuEntries(store, onAddon) else emptyList()
                val tools = listOf(
                    MenuEntry.Item(stringResource(R.string.fx_model_repeat), CupertinoGlyph.SquareOnSquare,
                        enabled = modelSelected, tag = "scene.addons.repeater") { onAddon(effectTypeId("aurea.3d.replicator")) },
                    MenuEntry.Item(stringResource(R.string.fx3d_name_deform), CupertinoGlyph.Scribble,
                        enabled = modelSelected, tag = "scene.addons.deform") { onAddon(effectTypeId("aurea.3d.deform")) },
                    MenuEntry.Item(stringResource(R.string.fx3d_name_scatter), CupertinoGlyph.Sparkles,
                        enabled = modelSelected, tag = "scene.addons.scatter") { onAddon(effectTypeId("aurea.3d.scatter_surface")) },
                    MenuEntry.Item(stringResource(R.string.fx3d_name_physics), CupertinoGlyph.ArrowDownToLine,
                        enabled = modelSelected, tag = "scene.addons.physics") { onAddon(effectTypeId("aurea.3d.physics")) },
                    MenuEntry.Item(stringResource(R.string.fx3d_name_camera_motion), CupertinoGlyph.Videocam,
                        enabled = selected?.kind == LayerType.Camera.kind && store.detail?.locked != true,
                        tag = "scene.addons.cameraMotion") { onAddon(effectTypeId("aurea.camera.motion")) },
                    MenuEntry.Item(stringResource(R.string.fx_model_toon), CupertinoGlyph.CubeFill,
                        enabled = modelSelected, tag = "scene.addons.toon") { onAddon(effectTypeId("aurea.3d.toon")) },
                    MenuEntry.Item(stringResource(R.string.scene_drawing_plane), CupertinoGlyph.Pencil,
                        tag = "scene.addons.drawing", onClick = onDrawPlane),
                    MenuEntry.Divider,
                    MenuEntry.Item(stringResource(R.string.plug_install), CupertinoGlyph.Folder,
                        enabled = store.busyMessage == null, tag = "scene.plugins.install", onClick = onImportAddon),
                ) + plugins
                AnchoredMenu(addons, { addons = false }, tools, tone = AureaSurfaceTone.Editor, alignEnd = true, tag = "scene.addons.list")
            }
        }
    }
}

@Composable
private fun SceneDockAction(glyph: Char, label: String, tag: String, selected: Boolean = false, locked: Boolean = false, hint: String? = null, onClick: () -> Unit) {
    Column(Modifier.widthIn(min = 68.dp).fillMaxHeight().testTag(tag)
        .clip(RoundedCornerShape(12.dp)).background(if (selected) AureaColors.AccentDim else AureaColors.EditorGlyphBox)
        .semantics(mergeDescendants = true) {
            contentDescription = label
            role = androidx.compose.ui.semantics.Role.Button
            if (selected) this.selected = true
            hint?.let { stateDescription = it }
        }
        .tocavel(haptic = true, onClick = onClick).padding(horizontal = 10.dp),
        horizontalAlignment = Alignment.CenterHorizontally, verticalArrangement = Arrangement.Center) {
        Box {
            CupertinoIcon(glyph, 21.dp, if (selected) AureaColors.Accent else AureaColors.Text)
            // 0.5.4: recurso pago sem o acesso (Texto 3D): o cadeado do Hyper.
            if (locked) com.aurea.aurea.effects.HyperLockBadge(Modifier.align(Alignment.TopEnd).offset(x = 14.dp, y = (-6).dp))
        }
        Spacer(Modifier.height(4.dp))
        Text(label, color = AureaColors.Text, fontSize = 11.sp, maxLines = 1)
    }
}

@Composable
private fun SceneXYZControls(store: EditorStore) {
    val detail = store.detail?.takeIf { it.id == store.primary } ?: return
    val tool = store.gizmoTool
    val values = when (tool) {
        com.aurea.aurea.state.GIZMO_ROTATE -> detail.rotation
        com.aurea.aurea.state.GIZMO_SCALE -> detail.scale
        else -> detail.position
    }
    val property = when (tool) {
        com.aurea.aurea.state.GIZMO_ROTATE -> com.aurea.aurea.engine.TrackProperty.ROTATION_X
        com.aurea.aurea.state.GIZMO_SCALE -> com.aurea.aurea.engine.TrackProperty.SCALE_X
        else -> com.aurea.aurea.engine.TrackProperty.POSITION_X
    }
    Row(Modifier.fillMaxWidth().background(AureaColors.EditorPanel, RoundedCornerShape(10.dp))
        .padding(horizontal = 6.dp, vertical = 2.dp).testTag("scene.transform.panel"), horizontalArrangement = Arrangement.spacedBy(6.dp)) {
        listOf("X", "Y", "Z").forEachIndexed { axis, label ->
            SceneNumberField(values.getOrElse(axis) { 0f }, label, "${detail.id}.$property.$axis",
                { store.setTransform(property + axis, it, detail.id) }, Modifier.weight(1f).testTag("scene.transform.$axis"))
        }
    }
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

/** O que os menus da cena oferecem: modo, vista, seleção e o menu do objeto ou da pose. */
private class StudioMenus(val mode: List<MenuEntry>, val view: List<MenuEntry>, val select: List<MenuEntry>, val more: List<MenuEntry>)

@Composable
private fun studioMenus(store: EditorStore, selected: com.aurea.aurea.engine.LayerRow?,
                        openMaterial: () -> Unit, openLights: () -> Unit, openSkeleton: () -> Unit): StudioMenus {
    val pose = rigPoseActive(store)
    val isModel = selected?.kind == LayerType.Model3D.kind
    val viewEntry = { label: String, yaw: Float, pitch: Float -> MenuEntry.Item(label) { store.snapSceneView(yaw, pitch) } }
    val canPose = isModel && store.poseBones != null
    val mode = listOf<MenuEntry>(
        MenuEntry.Item(stringResource(R.string.s3d_mode_object), glyph = CupertinoGlyph.CubeFill, selected = !pose, checked = !pose) { if (store.rigPoseMode) store.setRigPose(false) },
        MenuEntry.Item(stringResource(R.string.s3d_mode_pose), glyph = CupertinoGlyph.PersonCropCircle, enabled = canPose, selected = pose, checked = pose) { if (!store.rigPoseMode) store.setRigPose(true) },
        MenuEntry.Item(stringResource(if (store.gizmoLocalSpace) R.string.s3d_space_local else R.string.s3d_space_global), keepOpen = true) { store.toggleGizmoSpace() },
    )
    val view = buildList<MenuEntry> {
                add(MenuEntry.Item(stringResource(R.string.s3d_view_frame), glyph = CupertinoGlyph.Fullscreen) { sceneFrameAll(store) })
                add(MenuEntry.Item(stringResource(R.string.s3d_view_camera), glyph = CupertinoGlyph.Videocam,
                    checked = store.sceneCameraView, enabled = store.sculpt?.spatialCamera != true) { store.toggleSceneCameraView() })
                add(MenuEntry.Divider)
                add(viewEntry(stringResource(R.string.om_view_front), 0f, 0f))
                add(viewEntry(stringResource(R.string.om_view_back), 180f, 0f))
                add(viewEntry(stringResource(R.string.om_view_left), -90f, 0f))
                add(viewEntry(stringResource(R.string.om_view_right), 90f, 0f))
                add(viewEntry(stringResource(R.string.om_view_top), store.sceneYaw, 80f))
                add(viewEntry(stringResource(R.string.om_view_bottom), store.sceneYaw, -80f))
                add(MenuEntry.Divider)
                add(MenuEntry.Item(stringResource(R.string.s3d_overlays), glyph = CupertinoGlyph.Eye, checked = !ViewModes.hideOverlay, keepOpen = true) { ViewModes.hideOverlay = !ViewModes.hideOverlay })
                if (pose) add(MenuEntry.Item(stringResource(R.string.skeleton_show), checked = !store.skeletonHidden, keepOpen = true) { store.showSkeleton(store.skeletonHidden) })
            }
    val objects = store.layers.filter { it.isThreeD }
    val select = buildList<MenuEntry> {
                if (pose) {
                    add(MenuEntry.Item(stringResource(R.string.s3d_select_none), enabled = store.poseBone >= 0) { store.choosePoseBone(-1) })
                    add(MenuEntry.Item(stringResource(R.string.skeleton_bones), glyph = CupertinoGlyph.PersonCropCircle) { openSkeleton() })
                } else {
                    add(MenuEntry.Item(stringResource(R.string.s3d_select_all)) { store.selectAll() })
                    add(MenuEntry.Item(stringResource(R.string.s3d_select_none), enabled = store.selection.isNotEmpty()) { store.clearSelection() })
                    if (objects.isNotEmpty()) add(MenuEntry.Divider)
                    objects.forEach { o -> add(MenuEntry.Item(o.name, glyph = LayerType.of(o.kind).glyph, checked = o.id == store.primary) { store.select(o.id, openOptions = false) }) }
                }
            }
    val more = if (pose) {
                buildList<MenuEntry> {
                    add(MenuEntry.Item(stringResource(R.string.rig_key_bone), glyph = CupertinoGlyph.SuitDiamond, enabled = store.poseBone >= 0) { store.togglePoseKey(false) })
                    add(MenuEntry.Item(stringResource(R.string.rig_key_all), glyph = CupertinoGlyph.SuitDiamond) { store.togglePoseKey(true) })
                    add(MenuEntry.Divider)
                    add(MenuEntry.Item(stringResource(R.string.skeleton_copy)) { store.copyPose() })
                    add(MenuEntry.Item(stringResource(R.string.skeleton_paste), enabled = store.poseClipboard != null) { store.pastePose() })
                    add(MenuEntry.Item(stringResource(R.string.skeleton_mirror_pose)) { store.mirrorPose(true) })
                    add(MenuEntry.Divider)
                    add(MenuEntry.Item(stringResource(R.string.skeleton_zero_pose)) { store.zeroPose(true) })
                    add(MenuEntry.Item(stringResource(R.string.rig_reset_all), glyph = CupertinoGlyph.ArrowCounterclockwise) { store.resetPose(true) })
                }
            } else {
                buildList<MenuEntry> {
                    val has = selected != null
                    add(MenuEntry.Item(stringResource(R.string.s3d_insert_key_desc), glyph = CupertinoGlyph.SuitDiamond, enabled = has) {
                        store.primary?.let { store.toggleTransformKeyframe(IntArray(9) { i -> i }, it) }
                    })
                    add(MenuEntry.Item(stringResource(R.string.s3d_duplicate), glyph = CupertinoGlyph.DocOnDoc, enabled = has) { store.duplicateLayers() })
                    if (isModel || (selected?.kind == LayerType.Text.kind && selected.isThreeD)) {
                        add(MenuEntry.Divider)
                        add(MenuEntry.Item(stringResource(R.string.scene_material), glyph = CupertinoGlyph.CubeFill) { openMaterial() })
                    }
                    if (selected?.kind == LayerType.Light.kind) {
                        add(MenuEntry.Divider)
                        add(MenuEntry.Item(stringResource(R.string.pn_t3d_lighting), glyph = CupertinoGlyph.Lightbulb) { openLights() })
                    }
                    if (isModel) {
                        add(MenuEntry.Divider)
                        add(MenuEntry.Item(stringResource(R.string.skeleton_title), glyph = CupertinoGlyph.PersonCropCircle) { openSkeleton() })
                        add(MenuEntry.Item(stringResource(R.string.mocap_title), glyph = CupertinoGlyph.Videocam) {
                            com.aurea.aurea.editor.panels.Element3DRequest.tab = com.aurea.aurea.editor.panels.Tab3D.Rig
                            openMaterial()
                        })
                    }
                    add(MenuEntry.Divider)
                    add(MenuEntry.Item(selected?.let { stringResource(R.string.s3d_delete_named, it.name) } ?: stringResource(R.string.s3d_nothing_selected),
                        glyph = CupertinoGlyph.Trash, enabled = has, destructive = true) { selected?.let { store.deleteLayers(listOf(it.id)) } })
                }
            }
    return StudioMenus(mode, view, select, more)
}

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
        Row(Modifier.fillMaxWidth().clip(RoundedCornerShape(12.dp)).background(AureaColors.Brand)
            .tocavel(haptic = true) { onClose(); ui.addTab = AddTab.Model3D; ui.adding = true }
            .padding(horizontal = 14.dp, vertical = 12.dp), verticalAlignment = Alignment.CenterVertically) {
            CupertinoIcon(CupertinoGlyph.CubeFill, 20.dp, AureaColors.OnAction)
            Spacer(Modifier.width(10.dp))
            Column(Modifier.weight(1f)) {
                Text(stringResource(R.string.s3d_import_model), color = AureaColors.OnAction, fontSize = 14.sp, fontWeight = FontWeight.SemiBold)
                Text(stringResource(R.string.s3d_import_formats), color = AureaColors.OnAction.copy(alpha = .75f), fontSize = 11.sp)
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
private fun StudioSection(t: String) = Text(t.uppercase(), color = AureaColors.Muted, fontSize = 11.sp, fontWeight = FontWeight.SemiBold)

@Composable
private fun StudioTile(glyph: Char, label: String, modifier: Modifier, locked: Boolean = false, shape: Int? = null, onClick: () -> Unit) {
    val desc = stringResource(R.string.s3d_add_named, label)
    Column(modifier.clip(RoundedCornerShape(12.dp)).background(AureaColors.SurfaceHigh).tocavel(haptic = true, onClick = onClick)
        .padding(vertical = 12.dp, horizontal = 4.dp).semantics { contentDescription = desc }, horizontalAlignment = Alignment.CenterHorizontally) {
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
    val bones = store.poseBones
    val rows = buildList {
        objects.filter { !expanded || it.id == layer || laneKeys(store, SceneLane(it.id)).isNotEmpty() }.forEach { o ->
            add(SceneLane(o.id))
            if (o.id == layer && bones != null && !folded) {
                for (i in 0 until bones.size / BONE_FLOATS) add(SceneLane(o.id, bones[i * BONE_FLOATS].toInt()))
            }
        }
    }
    val keysOf = remember(store.keyframes, store.layers, rows) { rows.associateWith { laneFrames(store, it) } }
    val fontScale = androidx.compose.ui.platform.LocalDensity.current.fontScale.coerceIn(1f, 2f)
    val rowH = (26f + (fontScale - 1f) * 14f).dp
    val rulerH = (24f + (fontScale - 1f) * 10f).dp
    val scroll = rememberScrollState()
    // Escolheu um osso na viewport: a lista vai até ele.
    val density = androidx.compose.ui.platform.LocalDensity.current
    LaunchedEffect(store.poseBone, pose) {
        val at = rows.indexOfFirst { it.layer == layer && it.node == store.poseBone }
        val h = with(density) { rowH.roundToPx() }
        if (pose && at >= 0 && (at * h < scroll.value || (at + 1) * h > scroll.value + scroll.viewportSize)) scroll.animateScrollTo(at * h)
    }
    val measurer = rememberTextMeasurer()
    val keyColor = AureaColors.Brand; val keyPicked = AureaColors.Keyframe; val head = AureaColors.Accent
    val grid = AureaColors.TickWeak; val muted = AureaColors.Muted; val line = AureaColors.EditorBarLine
    val activeLane = picked?.first ?: layer?.let { SceneLane(it, if (pose) store.poseBone else -1) }
    val wide = sceneWide()
    val labelWidth = if (expanded) { if (wide) 168.dp else 140.dp } else if (wide) 120.dp else 110.dp
    Column(Modifier.fillMaxSize()) {
      Box(Modifier.fillMaxWidth().weight(1f)) {
      Row(Modifier.fillMaxSize()) {
        Column(Modifier.width(labelWidth).fillMaxHeight()) {
            Box(Modifier.fillMaxWidth().height(rulerH), contentAlignment = Alignment.CenterStart) {
                Text(editClock(store.playhead, fps), color = AureaColors.Muted, fontSize = 11.sp, modifier = Modifier.padding(start = 8.dp))
            }
            Column(Modifier.verticalScroll(scroll)) {
                rows.forEach { lane ->
                    val bone = lane.node >= 0
                    val row = objects.firstOrNull { it.id == lane.layer }
                    val on = lane.layer == layer && lane.node == (if (pose) store.poseBone else -1)
                    val here = store.playhead in keysOf[lane].orEmpty()
                    Row(Modifier.fillMaxWidth().height(rowH).background(if (on) AureaColors.EditorRowPill else Color.Transparent)
                        .tocavel {
                            if (bone) { if (!store.rigPoseMode) store.setRigPose(true); store.choosePoseBone(lane.node) }
                            else store.select(lane.layer, openOptions = false)
                        }.padding(start = if (bone) 26.dp else 8.dp, end = 2.dp), verticalAlignment = Alignment.CenterVertically) {
                        if (!bone && row != null) {
                            Box(Modifier.size(22.dp).tocavel { store.setLayerVisible(row.id, !row.visible) }, contentAlignment = Alignment.Center) {
                                CupertinoIcon(if (row.visible) CupertinoGlyph.Eye else CupertinoGlyph.EyeSlash, 15.dp, AureaColors.Muted)
                            }
                            Spacer(Modifier.width(4.dp))
                            if (row.id == layer && bones != null) Box(Modifier.size(18.dp).tocavel { folded = !folded }, contentAlignment = Alignment.Center) {
                                CupertinoIcon(if (folded) CupertinoGlyph.ChevronRight else CupertinoGlyph.ChevronDown, 10.dp, AureaColors.Muted)
                            }
                        } else if (bone) { CupertinoIcon(CupertinoGlyph.Link, 12.dp, AureaColors.Muted); Spacer(Modifier.width(6.dp)) }
                        Text(if (bone) store.modelNodeName(lane.node) else row?.name.orEmpty(), color = if (on) AureaColors.Text else AureaColors.Muted, fontSize = 12.sp,
                            maxLines = 1, overflow = TextOverflow.Ellipsis, modifier = Modifier.weight(1f))
                        // Cheio = há chave neste instante. Tocar põe ou tira a chave da linha.
                        Box(Modifier.size(26.dp).tocavel(haptic = true) {
                            if (bone) {
                                if (!store.rigPoseMode) store.setRigPose(true)
                                store.choosePoseBone(lane.node)
                                store.togglePoseKey(false)
                            } else store.toggleTransformKeyframe(IntArray(9) { it }, lane.layer)
                        }, contentAlignment = Alignment.Center) {
                            Box(Modifier.size(11.dp).clip(CircleShape).background(if (here) keyColor else Color.Transparent)
                                .border(1.dp, if (here) keyColor else AureaColors.Muted, CircleShape))
                        }
                    }
                }
            }
        }
        Box(Modifier.width(1.dp).fillMaxHeight().background(line))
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
                drawLine(line.copy(alpha = .5f), Offset(0f, top + rh), Offset(size.width, top + rh), 1f)
                val cy = top + rh / 2
                val move = dragging?.takeIf { it.first == lane }
                val frames = keysOf[lane].orEmpty().map { f0 -> if (move != null && f0 == move.second) move.third else f0 }
                if (frames.size >= 2) drawLine(keyColor.copy(alpha = .5f), Offset(x(frames.min().toFloat()), cy), Offset(x(frames.max().toFloat()), cy), 1.dp.toPx())
                keysOf[lane].orEmpty().forEach { f0 ->
                    val f = if (move != null && f0 == move.second) move.third else f0
                    val c = Offset(x(f.toFloat()), cy); val rr = 5.5.dp.toPx()
                    val p = Path().apply { moveTo(c.x, c.y - rr); lineTo(c.x + rr, c.y); lineTo(c.x, c.y + rr); lineTo(c.x - rr, c.y); close() }
                    drawPath(p, if (picked?.first == lane && picked.second == f0) keyPicked else keyColor)
                }
            }
            drawRect(AureaColors_ruler(line), Offset.Zero, Size(size.width, rt))
            val firstSecond = if (expanded) 0f else geometry.frameAt(0f) / fps
            val lastSecond = if (expanded) seconds else geometry.frameAt(size.width) / fps
            var t = kotlin.math.floor(firstSecond / stepS) * stepS
            while (t <= lastSecond + .001f) {
                val xx = x(t * fps)
                drawLine(grid, Offset(xx, rt - 6.dp.toPx()), Offset(xx, rt), 1f)
                val text = if (stepS < 1f) "%.1fs".format(java.util.Locale.ROOT, t) else "${t.toInt()}s"
                val l = measurer.measure(text, TextStyle(color = muted, fontSize = 10.sp))
                drawText(l, topLeft = Offset(xx + 3.dp.toPx(), 2.dp.toPx()))
                for (k in 1..4) { val xm = x((t + stepS * k / 5f) * fps); if (xm < size.width) drawLine(grid.copy(alpha = .5f), Offset(xm, rt - 3.dp.toPx()), Offset(xm, rt), 1f) }
                t += stepS
            }
            val px = x((if (expanded) store.playhead.coerceIn(0, end).toFloat() else center))
            drawLine(head, Offset(px, rt), Offset(px, size.height), 1.5.dp.toPx())
            drawRoundRect(head, Offset(px - 6.dp.toPx(), 3.dp.toPx()), Size(12.dp.toPx(), rt - 8.dp.toPx()), CornerRadius(3.dp.toPx()))
        }
        if (wide && expanded) {
            Box(Modifier.width(1.dp).fillMaxHeight().background(line))
            SceneCurveGraph(store, activeLane, onCurve, Modifier.width(176.dp).fillMaxHeight())
        }
      }
      if (!expanded) Box(Modifier.align(Alignment.TopCenter).width(1.dp).fillMaxHeight().testTag("scene.playhead"))
      }
       if (!wide && expanded) {
          Box(Modifier.fillMaxWidth().height(1.dp).background(line))
          SceneCurveGraph(store, activeLane, onCurve, Modifier.fillMaxWidth().height(84.dp))
      }
    }
}

private fun AureaColors_ruler(line: Color) = line.copy(alpha = .25f)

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
private fun StudioProperties(store: EditorStore, openMaterial: () -> Unit, openLights: () -> Unit) {
    val d = store.detail?.takeIf { it.id == store.primary }
    val row = store.layers.firstOrNull { it.id == store.primary }
    Column(Modifier.fillMaxSize().verticalScroll(rememberScrollState()).padding(10.dp), verticalArrangement = Arrangement.spacedBy(6.dp)) {
        if (d == null || row == null) {
            Text(stringResource(R.string.s3d_nothing_selected), color = AureaColors.Muted, fontSize = 12.sp); return@Column
        }
        val t = com.aurea.aurea.engine.TrackProperty
        Row(verticalAlignment = Alignment.CenterVertically) {
            CupertinoIcon(LayerType.of(row.kind).glyph, 14.dp, AureaColors.Muted)
            Spacer(Modifier.width(6.dp))
            Text(row.name, color = AureaColors.Text, fontSize = 13.sp, fontWeight = FontWeight.SemiBold, maxLines = 1,
                overflow = TextOverflow.Ellipsis, modifier = Modifier.weight(1f))
            val keyed = (0..8).any { d.hasKeyAtPlayhead(it) }
            Text(if (keyed) stringResource(R.string.s3d_key_here, store.playhead) else stringResource(R.string.s3d_no_key),
                color = if (keyed) AureaColors.Keyframe else AureaColors.Muted, fontSize = 11.sp)
        }
        Row(horizontalArrangement = Arrangement.spacedBy(6.dp)) {
            if (row.kind == LayerType.Model3D.kind || (row.kind == LayerType.Text.kind && row.isThreeD))
                StudioMiniPill(CupertinoGlyph.CubeFill, stringResource(R.string.scene_material), openMaterial)
            if (row.kind == LayerType.Light.kind) StudioMiniPill(CupertinoGlyph.Lightbulb, stringResource(R.string.pn_t3d_lighting), openLights)
            if (row.kind == LayerType.Model3D.kind && store.poseBones != null && !store.rigPoseMode)
                StudioMiniPill(CupertinoGlyph.PersonCropCircle, stringResource(R.string.rig_pose)) { store.setRigPose(true) }
        }
        // 0.4.6: AutoRig 3D e Motion Capture direto da Cena 3D (o painel abre na aba Esqueleto).
        if (row.kind == LayerType.Model3D.kind) Row(horizontalArrangement = Arrangement.spacedBy(6.dp)) {
            StudioMiniPill(CupertinoGlyph.Sparkles, stringResource(R.string.rig3d_autorig)) { store.startAutoRig() }
            StudioMiniPill(CupertinoGlyph.Videocam, stringResource(R.string.mocap_title)) {
                com.aurea.aurea.editor.panels.Element3DRequest.tab = com.aurea.aurea.editor.panels.Tab3D.Rig
                openMaterial()
            }
        }
        StudioVec3(stringResource(R.string.s3d_position), d.position, "", 1f, 10f, 0) { k, v -> store.setTransform(t.POSITION_X + k, v, d.id) }
        StudioVec3(stringResource(R.string.s3d_rotation), d.rotation, "°", .5f, 5f, 0) { k, v -> store.setTransform(t.ROTATION_X + k, v, d.id) }
        StudioVec3(stringResource(R.string.s3d_scale), d.scale, "", .01f, .1f, 2) { k, v -> store.setTransform(t.SCALE_X + k, v, d.id) }
    }
}

@Composable
private fun StudioMiniPill(glyph: Char, label: String, onClick: () -> Unit) {
    Row(Modifier.height(40.dp).clip(RoundedCornerShape(10.dp)).background(AureaColors.EditorRowPill)
        .tocavel(haptic = true, onClick = onClick).padding(horizontal = 12.dp), verticalAlignment = Alignment.CenterVertically) {
        CupertinoIcon(glyph, 14.dp, AureaColors.Text)
        Spacer(Modifier.width(6.dp))
        Text(label, color = AureaColors.Text, fontSize = 12.sp, maxLines = 1)
    }
}

@Composable
private fun StudioVec3(label: String, v: List<Float>, unit: String, speed: Float, step: Float, decimals: Int, onChange: (Int, Float) -> Unit) {
    Text(label, color = AureaColors.Muted, fontSize = 11.sp)
    Column(verticalArrangement = Arrangement.spacedBy(1.dp)) {
        listOf("X", "Y", "Z").forEachIndexed { k, n ->
            val shape = when (k) {
                0 -> RoundedCornerShape(topStart = 10.dp, topEnd = 10.dp)
                2 -> RoundedCornerShape(bottomStart = 10.dp, bottomEnd = 10.dp)
                else -> RoundedCornerShape(0.dp)
            }
            StudioNumber(n, v.getOrElse(k) { 0f }, unit, step, speed, decimals, shape) { onChange(k, it) }
        }
    }
}

/** Campo numérico no jeito do Blender: arrastar na horizontal muda; ‹ › dão passos. */
@Composable
private fun StudioNumber(label: String, value: Float, unit: String, step: Float, speed: Float, decimals: Int,
                         shape: RoundedCornerShape, onChange: (Float) -> Unit) {
    var acc by remember { mutableFloatStateOf(0f) }
    val current by rememberUpdatedState(value)
    val change by rememberUpdatedState(onChange)
    val text = "%.${decimals}f".format(java.util.Locale.ROOT, value) + unit
    KeepLtr {
        Row(Modifier.fillMaxWidth().height(40.dp).clip(shape).background(AureaColors.EditorGlyphBox)
            .pointerInput(Unit) {
                detectHorizontalDragGestures(onDragStart = { acc = current }) { ch, dx -> ch.consume(); acc += dx * speed; change(acc) }
            }.semantics { contentDescription = "$label $text" },
            verticalAlignment = Alignment.CenterVertically) {
            Box(Modifier.size(40.dp).tocavel { change(current - step) }, contentAlignment = Alignment.Center) {
                CupertinoIcon(CupertinoGlyph.ChevronLeft, 12.dp, AureaColors.Muted)
            }
            Text(label, color = AureaColors.Muted, fontSize = 12.sp)
            Spacer(Modifier.weight(1f))
            Text(text, color = AureaColors.Text, fontSize = 12.sp)
            Spacer(Modifier.weight(1f))
            Box(Modifier.size(40.dp).tocavel { change(current + step) }, contentAlignment = Alignment.Center) {
                CupertinoIcon(CupertinoGlyph.ChevronRight, 12.dp, AureaColors.Muted)
            }
        }
    }
}

@Composable
private fun StudioOutliner(store: EditorStore) {
    val objects = store.layers.filter { it.isThreeD }
    val bones = store.poseBones?.takeIf { store.rigPoseMode }
    var folded by remember { mutableStateOf(emptySet<Long>()) }
    Column(Modifier.fillMaxSize().verticalScroll(rememberScrollState()).padding(vertical = 4.dp)) {
        Text(stringResource(R.string.editor_escalonar_camadas), color = AureaColors.Text, fontSize = 13.sp, fontWeight = FontWeight.SemiBold,
            modifier = Modifier.padding(horizontal = 10.dp, vertical = 6.dp))
        objects.forEach { o ->
            val hasBones = bones != null && bones.isNotEmpty() && o.id == store.primary
            val visibilityLabel = stringResource(if (o.visible) R.string.editor_ocultar_camada else R.string.editor_mostrar_camada)
            val expandLabel = stringResource(if (o.id in folded) R.string.panel_expandir else R.string.s3d_mobile_collapse)
            Row(Modifier.fillMaxWidth().height(44.dp).testTag("scene.hierarchy.row.${o.id}")
                .background(if (o.id == store.primary) AureaColors.AccentDim else Color.Transparent)
                .semantics { contentDescription = o.name; role = androidx.compose.ui.semantics.Role.Button }
                .tocavel { store.select(o.id, openOptions = false) }, verticalAlignment = Alignment.CenterVertically) {
                if (hasBones) Box(Modifier.size(36.dp, 44.dp).testTag("scene.hierarchy.expand.${o.id}")
                    .semantics { contentDescription = expandLabel; role = androidx.compose.ui.semantics.Role.Button }
                    .tocavel { folded = if (o.id in folded) folded - o.id else folded + o.id }, contentAlignment = Alignment.Center) {
                    CupertinoIcon(if (o.id in folded) CupertinoGlyph.ChevronRight else CupertinoGlyph.ChevronDown, 12.dp, AureaColors.Muted)
                } else Spacer(Modifier.width(12.dp))
                CupertinoIcon(LayerType.of(o.kind).glyph, 18.dp, AureaColors.Muted)
                Text(o.name, color = AureaColors.Text, fontSize = 12.sp, maxLines = 1, overflow = TextOverflow.Ellipsis,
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
    Row(Modifier.fillMaxWidth().height(44.dp).background(if (on) AureaColors.Brand.copy(alpha = .35f) else Color.Transparent)
        .tocavel(onClick = onClick).padding(start = (10 + depth * 14).dp, end = 6.dp), verticalAlignment = Alignment.CenterVertically) {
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
private fun SceneRoundButton(glyph: Char, description: String, onClick: () -> Unit) {
    Box(Modifier.size(40.dp).clip(CircleShape).background(ShellColors.FloatingDark)
        .semantics { contentDescription = description }.tocavel(haptic = true, onClick = onClick),
        contentAlignment = Alignment.Center) {
        CupertinoIcon(glyph, 19.dp, AureaColors.Text)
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

/** Keep the user's exact text/caret while typing; evaluated Float updates must
 * never reformat a focused field or append a decimal zero into the next key. */
@Composable
private fun SceneNumberField(value: Float, label: String, identity: String, onEdit: (Float) -> Unit, modifier: Modifier = Modifier) {
    key(identity) {
        var draft by remember { mutableStateOf(TextFieldValue(value.toString())) }
        var focused by remember { mutableStateOf(false) }
        var pointerDown by remember { mutableStateOf(false) }
        var selectOnFocus by remember { mutableStateOf(false) }
        LaunchedEffect(value, focused) {
            if (!focused) draft = TextFieldValue(value.toString())
        }
        LaunchedEffect(focused, pointerDown, selectOnFocus) {
            if (focused && !pointerDown && selectOnFocus) {
                // Also covers keyboard/accessibility focus. Let Foundation finish
                // positioning the caret before applying the initial selection.
                withFrameNanos { }
                if (focused && !pointerDown && selectOnFocus) {
                    draft = draft.copy(selection = TextRange(0, draft.text.length))
                    selectOnFocus = false
                }
            }
        }
        OutlinedTextField(draft, { next ->
            if (next.text != draft.text) selectOnFocus = false
            draft = next
            // O teclado decimal em português escreve "1,5": sem a troca o valor era ignorado.
            next.text.replace(',', '.').toFloatOrNull()?.takeIf { it.isFinite() }?.let(onEdit)
        }, label = { Text(label) }, singleLine = true,
            // Número sempre LTR: em RTL "-1.5" sairia "1.5-".
            textStyle = androidx.compose.material3.LocalTextStyle.current.copy(textDirection = androidx.compose.ui.text.style.TextDirection.Ltr),
            keyboardOptions = KeyboardOptions(keyboardType = KeyboardType.Decimal),
            modifier = modifier
                .pointerInput(Unit) {
                    awaitEachGesture {
                        awaitFirstDown(requireUnconsumed = false, pass = PointerEventPass.Initial)
                        pointerDown = true
                        do {
                            val event = awaitPointerEvent(PointerEventPass.Final)
                        } while (event.changes.any { it.pressed })
                        // Observe, never consume: later taps, selection handles and
                        // long presses retain the text field's normal behavior.
                        pointerDown = false
                    }
                }
                .onFocusChanged { state ->
                    if (state.isFocused && !focused) selectOnFocus = true
                    if (!state.isFocused) selectOnFocus = false
                    focused = state.isFocused
                })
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

/** "mm:ss" do quadro. */
private fun editClock(frame: Int, fps: Float): String {
    val seconds = (frame.coerceAtLeast(0) / fps.coerceAtLeast(1f)).toInt()
    return "%02d:%02d".format(java.util.Locale.ROOT, seconds / 60, seconds % 60)
}
