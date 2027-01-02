package com.aurea.aurea.editor

import com.aurea.aurea.ui.theme.AureaSkin
import androidx.compose.foundation.background
import androidx.compose.foundation.border
import androidx.compose.foundation.gestures.awaitEachGesture
import androidx.compose.foundation.gestures.awaitFirstDown
import androidx.compose.foundation.gestures.detectTapGestures
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.heightIn
import androidx.compose.foundation.layout.width
import androidx.compose.foundation.layout.Spacer
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.runtime.derivedStateOf
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateListOf
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import android.app.Application
import android.content.res.Resources
import androidx.compose.ui.platform.LocalContext
import androidx.compose.ui.platform.testTag
import androidx.compose.ui.res.stringResource
import com.aurea.aurea.R
import com.aurea.aurea.config.UiV2
import com.aurea.aurea.editor.panels.EditorPanel
import com.aurea.aurea.editor.panels.TrackingStageProgress
import com.aurea.aurea.ui.i18n.AppText
import androidx.compose.ui.draw.clip
import androidx.compose.ui.draw.clipToBounds
import androidx.compose.ui.draw.drawBehind
import androidx.compose.ui.geometry.Offset
import androidx.compose.ui.geometry.Size
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.graphics.Path
import androidx.compose.ui.graphics.StrokeCap
import androidx.compose.ui.graphics.StrokeJoin
import androidx.compose.ui.graphics.drawscope.DrawScope
import androidx.compose.ui.graphics.drawscope.Stroke
import androidx.compose.ui.hapticfeedback.HapticFeedback
import androidx.compose.ui.hapticfeedback.HapticFeedbackType
import androidx.compose.ui.input.pointer.AwaitPointerEventScope
import androidx.compose.ui.input.pointer.PointerEvent
import androidx.compose.ui.input.pointer.PointerInputChange
import androidx.compose.ui.input.pointer.PointerId
import androidx.compose.ui.input.pointer.PointerInputScope
import androidx.compose.ui.input.pointer.pointerInput
import androidx.compose.ui.platform.LocalDensity
import androidx.compose.ui.platform.LocalHapticFeedback
import androidx.compose.ui.semantics.contentDescription
import androidx.compose.ui.semantics.LiveRegionMode
import androidx.compose.ui.semantics.liveRegion
import androidx.compose.ui.semantics.semantics
import androidx.compose.ui.semantics.stateDescription
import androidx.compose.ui.text.TextStyle
import androidx.compose.ui.text.font.FontFamily
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.text.style.TextOverflow
import androidx.compose.ui.unit.dp
import androidx.compose.ui.unit.sp
import com.aurea.aurea.engine.LayerDetail
import com.aurea.aurea.engine.PerfStats
import com.aurea.aurea.engine.TrackProperty
import com.aurea.aurea.state.EditorStore
import com.aurea.aurea.state.GIZMO_LENGTH
import com.aurea.aurea.state.GIZMO_MOVE
import com.aurea.aurea.state.GIZMO_ROTATE
import com.aurea.aurea.state.GIZMO_SCALE
import com.aurea.aurea.ui.theme.AureaColors
import com.aurea.aurea.ui.theme.AureaType
import com.aurea.aurea.ui.theme.CupertinoGlyph
import com.aurea.aurea.ui.theme.CupertinoIcon
import com.aurea.aurea.ui.theme.LayerType
import com.aurea.aurea.ui.theme.tocavel
import java.util.Locale
import kotlin.math.abs
import kotlin.math.atan2
import kotlin.math.hypot
import androidx.compose.foundation.gestures.detectDragGestures
import kotlin.math.max
import kotlin.math.min
import kotlin.math.roundToInt
import kotlin.math.sign

/**
 * A prévia (palco): a superfície do motor (com o respiro de 8 dp da A.01), o
 * overlay de seleção/alças/encaixe e os gestos, o chip de resolução e o HUD.
 *
 * Nenhum estado de UI é lido no CORPO deste composable: a seleção, o
 * transform e o tempo são lidos no desenho do overlay (invalida só o
 * desenho) e nos eventos de toque. A SurfaceView não recompõe nunca.
 */
@Composable
internal fun PreviewStage(store: EditorStore, ui: EditorUi, modifier: Modifier) {
    com.aurea.aurea.editor.timeline.MarkerEditor(store)
    com.aurea.aurea.editor.timeline.LayerMarkerEditor(store)   // timeline do AE: marca da camada
    val mapper = remember { StageMapper() }
    val haptic = LocalHapticFeedback.current
    val insetPx = 0f
    // Pontos do rastreio de câmera no vídeo (painel de Rastreio aberto).
    val showCamera = ui.panel == EditorPanel.CameraTracking
    // O cabeçote só é lido com o rastreio de câmera à mostra: lido aqui, o palco
    // inteiro recompunha a cada quadro tocando.
    if (showCamera) CameraTrackFollower(store) else androidx.compose.runtime.LaunchedEffect(store.cameraTrack, store.primary) { store.refreshCameraFeatures(false) }
    // Zoom da vista: cada projeto abre no encaixe (o motor pode trazer um zoom
    // salvo no arquivo; aqui a vista e o motor voltam juntos a 100 %).
    androidx.compose.runtime.LaunchedEffect(store) {
        androidx.compose.runtime.snapshotFlow { store.project.path }.collect { StageView.reset(store) }
    }
    // The display pass can blend the grid with pixels from the native surface.
    val context = LocalContext.current
    androidx.compose.runtime.LaunchedEffect(store, ui, context) {
        ViewModes.load(context)
        val desktop = com.aurea.aurea.ui.platform.PlatformFeatures.desktopAe
        androidx.compose.runtime.snapshotFlow {
            val chrome = desktop || (!store.rawPlayback && !ui.fullscreen)
            val bits = (if (ViewModes.grid && chrome) 1 else 0) or (if (chrome) ViewModes.social shl 3 else 0) or
                (if (desktop && ViewModes.safe) 2 else 0) or (if (desktop && ViewModes.rulers) 4 else 0)
            Triple(store.project.path, bits to ViewModes.gridSpacing, ViewModes.gridAppearance)
        }.collect { (_, controls, look) -> store.setPreviewGuides(controls.first, controls.second.toFloat(), look.rgb, look.blend.wire) }
    }
    Box(modifier.testTag("editor.stage").background(AureaColors.EditorTopBar).clipToBounds()) {
        PreviewSurface(store, Modifier.fillMaxSize())
        if (!store.rawPlayback) Spacer(
            Modifier
                .fillMaxSize()
                .pointerInput(store) { stageGestures(store, ui, mapper, haptic) }
                .drawBehind { drawStageOverlay(store, ui, mapper, insetPx) },
        )
        // Omega aparência (P1-1, P1-4): conta-gotas ao vivo e pontas do degradê, por
        // cima dos gestos do palco (ColorStage.kt); sem pedido, não põe nada.
        if (!store.rawPlayback) com.aurea.aurea.editor.panels.ColorStageOverlay(store, mapper)
        // Aurea Live2D com o painel aberto: os quadradinhos em volta do personagem (CharacterPads.kt).
        val pads = characterPadsActive(store, ui)
        CharacterPadsStage(store, ui, mapper)
        if (showCamera && store.cameraFeatures != null && store.pointPick == null) {
            CameraTrackerStage(store, mapper)
        }
        if (store.cameraContextMenu) com.aurea.aurea.ui.i18n.LocaleDirection {
            androidx.compose.material3.AlertDialog(
                onDismissRequest = { store.cameraContextMenu = false },
                title = { androidx.compose.material3.Text(stringResource(R.string.cam_tracker_title)) },
                text = {
                    androidx.compose.foundation.layout.Column {
                        listOf(R.string.panel_criar_camera, R.string.trk_create_null, R.string.cam_create_shape, R.string.cam_create_text, R.string.cam_create_solid)
                            .map { stringResource(it) }.forEachIndexed { index, title ->
                            androidx.compose.material3.TextButton(onClick = { store.createCameraTrackObject(index) }, enabled = index == 0 || store.cameraSelectedCount > 0) {
                                androidx.compose.material3.Text(title)
                            }
                        }
                    }
                },
                confirmButton = { androidx.compose.material3.TextButton(onClick = { store.cameraContextMenu = false }) { androidx.compose.material3.Text(stringResource(R.string.common_close)) } },
                containerColor = AureaColors.EditorTopBar,
                titleContentColor = AureaColors.Text,
                textContentColor = AureaColors.Text,
            )
        }
        LockBanner(store, Modifier.align(Alignment.TopCenter).padding(top = 8.dp, start = 8.dp, end = 8.dp))
        RealCameraBar(store, Modifier.align(Alignment.TopCenter).padding(top = 8.dp, start = 8.dp, end = 8.dp))
        VectorToolBanner(store, Modifier.align(Alignment.BottomCenter).padding(bottom = 10.dp, start = 8.dp, end = 8.dp))
        RigModeBar(store, Modifier.align(Alignment.TopCenter).padding(top = 8.dp, start = 8.dp, end = 8.dp))
        PreviewBufferBadge(store, Modifier.align(Alignment.BottomCenter).padding(horizontal = 12.dp, vertical = 8.dp))
        if (!store.rawPlayback && !ui.fullscreen) {
            Column(Modifier.align(Alignment.TopCenter).padding(horizontal = 8.dp, vertical = 8.dp), horizontalAlignment = Alignment.CenterHorizontally) {
                TrackingStageProgress(store)
                CutoutStageStatus(store, Modifier)
            }
        }
        // Omega chrome (área 02, P1-2): o botão de modo zoom do canvas e o
        // rótulo "NN%" no canto sup-esq (o chip "250 %" saiu: o 100 % mora no
        // número da coluna de modos).
        // Na Cena 3D a vista mora na coluna da direita (Scene3DViewport.kt).
        if (!store.rawPlayback && !ui.fullscreen && !store.sceneEditor && !pads && store.uiMode == com.aurea.aurea.state.UI_MODE_COMPOSITION) CanvasZoomMode(store, Modifier.align(Alignment.TopStart))
        // 0.4.1 (mockup "interface 03"): grade, modos de visão e zoom flutuando no canto sup-dir.
        if (!store.rawPlayback && !ui.fullscreen && !store.sceneEditor && !pads && store.uiMode == com.aurea.aurea.state.UI_MODE_COMPOSITION) StageFloatPills(store, Modifier.align(Alignment.TopEnd))
        // 0.4.6: o nome da vista do AE escolhida (Frente, Topo, Vista personalizada 1…).
        if (!store.rawPlayback) StageViewLabel(store, Modifier.align(Alignment.BottomEnd).padding(end = 6.dp))
        // Na Cena 3D as ferramentas ficam na barra da esquerda (Scene3DViewport.kt).
        if (store.selection.size == 1 && !store.rawPlayback && !store.sceneEditor && !pads) {
            // Na Edição a "Vista 3D" ocupa o canto e o auto-keyframe fica no menu da barra.
            val studio = store.uiMode == com.aurea.aurea.state.UI_MODE_EDIT
            Row(Modifier.align(Alignment.BottomStart).padding(8.dp).padding(bottom = if (studio) 50.dp else 0.dp)
                // Visual novo: os três moram numa cápsula só.
                .then(if (AureaSkin.on) Modifier.background(AureaColors.Chip, RoundedCornerShape(24.dp)) else Modifier)) {
                if (store.gizmoAxes) {
                    val toolLabel = stringResource(R.string.gizmo_tool_label)
                    val toolName = stringResource(when (store.gizmoTool) {
                        GIZMO_ROTATE -> R.string.gizmo_tool_rotate
                        GIZMO_SCALE -> R.string.gizmo_tool_scale
                        else -> R.string.gizmo_tool_move
                    })
                    val trackballHint = gizmoToolHint(store, store.gizmoTool)
                    androidx.compose.material3.TextButton(
                        onClick = store::cycleGizmoTool,
                        contentPadding = androidx.compose.foundation.layout.PaddingValues(0.dp),
                        modifier = Modifier.width(48.dp).heightIn(min = 48.dp).then(if (AureaSkin.on) Modifier else Modifier.background(AureaColors.EditorPanelHigh, RoundedCornerShape(8.dp)))
                            .testTag("gizmo.tool").semantics { contentDescription = "$toolLabel: $toolName"; trackballHint?.let { stateDescription = it } },
                    ) {
                        CupertinoIcon(when (store.gizmoTool) {
                            GIZMO_ROTATE -> CupertinoGlyph.ArrowCounterclockwise
                            GIZMO_SCALE -> CupertinoGlyph.ArrowDownRightSquare
                            else -> CupertinoGlyph.ArrowUpDownSquare
                        }, size = 22.dp, tint = AureaColors.Accent)
                    }
                }
                // Mundo/Local vale para mover; girar e escala usam os eixos da camada.
                val spaceDescription = stringResource(if (store.gizmoLocalSpace) R.string.i18n_local_xyz else R.string.i18n_world_xyz)
                val autoKeyDescription = stringResource(if (store.autoKeyTransforms) R.string.i18n_autokey_on else R.string.i18n_autokey_off)
                if (store.gizmoAxes && store.gizmoTool == GIZMO_MOVE) androidx.compose.material3.TextButton(
                    onClick = store::toggleGizmoSpace,
                    contentPadding = androidx.compose.foundation.layout.PaddingValues(0.dp),
                    modifier = Modifier.width(48.dp).heightIn(min = 48.dp).then(if (AureaSkin.on) Modifier else Modifier.background(AureaColors.EditorPanelHigh, RoundedCornerShape(8.dp)))
                        .testTag("gizmo.space").semantics { contentDescription = spaceDescription },
                ) { CupertinoIcon(if (store.gizmoLocalSpace) CupertinoGlyph.CubeFill else CupertinoGlyph.Cube, size = 22.dp, tint = AureaColors.Text) }
                if (!store.sceneEditor && !studio) androidx.compose.material3.TextButton(
                    onClick = {
                        store.autoKeyTransforms = !store.autoKeyTransforms
                        store.showToast(AppText.get(store.getApplication<Application>(), if (store.autoKeyTransforms) R.string.edt_autokey_on_hint else R.string.edt_autokey_off_hint))
                    },
                    contentPadding = androidx.compose.foundation.layout.PaddingValues(0.dp),
                    modifier = Modifier.width(48.dp).heightIn(min = 48.dp).then(if (AureaSkin.on) Modifier else Modifier.background(AureaColors.EditorPanelHigh, RoundedCornerShape(8.dp)))
                        .testTag("stage.autokey").semantics { contentDescription = autoKeyDescription },
                ) { CupertinoIcon(if (store.autoKeyTransforms) CupertinoGlyph.SuitDiamondFill else CupertinoGlyph.SuitDiamond, size = 22.dp, tint = if (store.autoKeyTransforms) AureaColors.Accent else AureaColors.Text) }
            }
        }
        PerfHud(store, Modifier.align(Alignment.TopStart).padding(start = 8.dp, top = 6.dp))
        // A alça do ponto de efeito para o leitor de tela (o desenho é do Canvas).
        EffectPointA11y(store, mapper)
        // Omega efeitos (área 07, P1-2): o guia "deslize para ajustar" no centro do preview.
        EffectParamGuide()
        // Omega chrome (área 02, P0-5): a coluna de modos de visão, presa à
        // direita da prévia (abre pelo último botão do transporte).
        if (!store.rawPlayback && !ui.fullscreen && !store.sceneEditor) {
            ViewModeColumn(
                store,
                viewModeColumnWidth(androidx.compose.ui.platform.LocalConfiguration.current.screenWidthDp),
                Modifier.align(Alignment.TopEnd),
            )
        }
        // Aurea Live2D, "Corrigir partes": a tela de pintar cobre o palco inteiro (CharacterParts.kt).
        CharacterPartsStage(store, ui)
    }
}

/**
 * Só aparece enquanto o play espera o buffer. O "Prévia em memória · N
 * quadros" saiu do palco (atrapalhava): a faixa da timeline já mostra o cache.
 */
@Composable
private fun PreviewBufferBadge(store: EditorStore, modifier: Modifier = Modifier) {
    val preview = store.preview
    if (!preview.buffering) return
    val label = stringResource(R.string.preview_buffer_preparing, preview.bufferedFrames, preview.bufferTarget)
    Text(
        label,
        style = AureaType.Base.merge(TextStyle(fontSize = 12.sp, color = AureaColors.Text)),
        modifier = modifier.clip(RoundedCornerShape(8.dp)).background(AureaColors.EditorPanelHigh)
            .semantics { liveRegion = LiveRegionMode.Polite }
            .testTag("preview.buffer.status").padding(horizontal = 10.dp, vertical = 6.dp),
    )
}

/** Faixa do modo vetorial: o que o dedo faz agora e "Concluir" (volta ao palco normal). */
@Composable
private fun VectorToolBanner(store: EditorStore, modifier: Modifier) {
    val tool = store.vectorTool
    if (tool == 0) return
    val finishLabel = stringResource(R.string.editor_concluir_desenho)
    Row(
        modifier
            .clip(RoundedCornerShape(AureaSkin.radius(10.dp, 20.dp)))
            .background(AureaColors.EditorPanelHigh)
            .border(1.dp, ShellColors.AccentHalf, RoundedCornerShape(AureaSkin.radius(10.dp, 20.dp)))
            .padding(start = 12.dp, end = 4.dp),
        verticalAlignment = Alignment.CenterVertically,
    ) {
        Text(
            if (tool == 2) stringResource(R.string.editor_mao_livre_desenhe_dedo)
            else when (PointTool.effective(VectorStageState.pointTool, store.vectorPathAt?.path?.v?.size ?: 0)) {
                PointTool.ADD -> stringResource(R.string.editor_adicionar_toque_linha_ou_vazio_arraste)
                PointTool.REMOVE -> stringResource(R.string.editor_remover_toque_ponto_apagar)
                PointTool.CORNER -> stringResource(R.string.editor_canto_suave_toque_ponto_alternar)
                else -> stringResource(R.string.editor_selecionar_arraste_pontos_alcas)
            },
            maxLines = 1,
            overflow = TextOverflow.Ellipsis,
            style = AureaType.Base.merge(TextStyle(fontSize = 12.sp, fontWeight = FontWeight.W600)),
            modifier = Modifier.weight(1f, fill = false),
        )
        Spacer(Modifier.width(6.dp))
        Box(
            Modifier
                .heightIn(min = 36.dp)
                .semantics { contentDescription = finishLabel }
                .tocavel(haptic = true) { store.chooseVectorTool(0) }
                .padding(horizontal = 4.dp),
            contentAlignment = Alignment.Center,
        ) {
            Text(
                stringResource(R.string.editor_concluir),
                style = AureaType.Base.merge(TextStyle(fontSize = 11.5.sp, fontWeight = FontWeight.W700, color = AureaColors.OnAccent)),
                modifier = Modifier
                    .clip(RoundedCornerShape(50))
                    .background(AureaColors.Accent)
                    .padding(horizontal = 10.dp, vertical = 4.dp),
            )
        }
    }
}

/**
 * A faixa do cadeado (`FaixaDeBloqueio` compacta), no lugar das alças que
 * somem: sem ela a camada travada parece normal e o dedo só descobre
 * tentando arrastar. O "Desbloquear" agora tem texto escuro sobre o
 * destaque (branco dava 2,2:1 — bug 11) e alvo de 36 dp de altura.
 */
@Composable
private fun LockBanner(store: EditorStore, modifier: Modifier) {
    val lockedId by remember {
        derivedStateOf {
            val id = store.primary
            if (id != null && store.selection.size == 1 && store.layers.firstOrNull { it.id == id }?.locked == true) id else null
        }
    }
    val id = lockedId ?: return
    val unlockLabel = stringResource(R.string.editor_desbloquear)
    Row(
        modifier
            .clip(RoundedCornerShape(AureaSkin.radius(10.dp, 20.dp)))
            .background(AureaColors.EditorPanelHigh)
            .border(1.dp, ShellColors.AccentHalf, RoundedCornerShape(AureaSkin.radius(10.dp, 20.dp)))
            .padding(start = 10.dp, end = 4.dp),
        verticalAlignment = Alignment.CenterVertically,
    ) {
        CupertinoIcon(CupertinoGlyph.LockFill, 13.dp, AureaColors.Accent)
        Spacer(Modifier.width(7.dp))
        Text(
            stringResource(R.string.editor_camada_bloqueada),
            maxLines = 1,
            overflow = TextOverflow.Ellipsis,
            style = AureaType.Base.merge(TextStyle(fontSize = 12.sp, fontWeight = FontWeight.W600)),
            modifier = Modifier.weight(1f, fill = false),
        )
        Spacer(Modifier.width(4.dp))
        Box(
            Modifier
                .heightIn(min = 36.dp)
                .semantics { contentDescription = unlockLabel }
                .tocavel(haptic = true) { store.setLayerLocked(id, false) }
                .padding(horizontal = 4.dp),
            contentAlignment = Alignment.Center,
        ) {
            Text(
                stringResource(R.string.editor_desbloquear),
                style = AureaType.Base.merge(TextStyle(fontSize = 11.5.sp, fontWeight = FontWeight.W700, color = AureaColors.OnAccent)),
                modifier = Modifier
                    .clip(RoundedCornerShape(50))
                    .background(AureaColors.Accent)
                    .padding(horizontal = 10.dp, vertical = 4.dp),
            )
        }
    }
}

// =============================================================================
// Composição ↔ tela
// =============================================================================

/**
 * Mapeia px da composição ↔ px do palco com a MESMA conta da saída do motor
 * (Renderer.cpp, "saida"): encaixe `min(w/cw, h/ch)` centrado na superfície,
 * que fica 8 dp para dentro do palco. Atualizado a cada desenho; os gestos
 * usam o último valor. Arrays reaproveitados: nada aloca por quadro.
 */
internal class StageMapper {
    var fit = 0f
    var ox = 0f
    var oy = 0f
    var compW = 0f
    var compH = 0f
    var boxW = 0f
    var boxH = 0f
    var valid = false

    /** Cantos da camada principal na tela (TL, TR, BR, BL). */
    val corners = FloatArray(8)

    /** Setas na tela (ponta, x/y): 0 = eixo X, 1 = eixo Y. Só no 2D. */
    val handles = FloatArray(4)
    var handlesValid = false
    var markerAnchorValid = false
    var markerAnchorX = 0f
    var markerAnchorY = 0f

    val scratch = FloatArray(8)
    val path = Path()
    val maskPath = Path()

    // Traços do overlay, recriados só quando a densidade muda (o desenho roda
    // a cada quadro durante a reprodução e não deve alocar).
    private var strokeDensity = 0f
    var outlineUnder = Stroke(1f)
    var outlineOver = Stroke(1f)
    var batchUnder = Stroke(1f)
    var batchOver = Stroke(1f)
    var ring15 = Stroke(1f)

    fun strokesFor(density: Float) {
        if (density == strokeDensity) return
        strokeDensity = density
        outlineUnder = Stroke(3.5f * density, join = StrokeJoin.Round)
        outlineOver = Stroke(2f * density, join = StrokeJoin.Round)
        batchUnder = Stroke(2.5f * density, join = StrokeJoin.Round)
        batchOver = Stroke(1.5f * density, join = StrokeJoin.Round)
        ring15 = Stroke(1.5f * density)
    }

    /** Encaixe em 1× (sem o zoom da vista) e o zoom/pan da vista em uso. */
    var baseFit = 0f
    var zoom = 1f
    var panX = 0f
    var panY = 0f

    fun update(w: Float, h: Float, inset: Float, cw: Int, ch: Int, fill: Boolean,
               zoom: Float = 1f, panX: Float = 0f, panY: Float = 0f) {
        boxW = w
        boxH = h
        val sw = w - 2 * inset
        val sh = h - 2 * inset
        if (cw <= 0 || ch <= 0 || sw <= 0f || sh <= 0f) {
            valid = false
            return
        }
        compW = cw.toFloat()
        compH = ch.toFloat()
        baseFit = if (fill) max(sw / compW, sh / compH) else min(sw / compW, sh / compH)
        // Zoom da vista (StageView): a mesma conta do passe de saída do motor,
        // então alças, toque e arrasto seguem exatos com a prévia ampliada.
        this.zoom = zoom
        this.panX = panX
        this.panY = panY
        this.inset = inset
        fit = baseFit * zoom
        ox = StageZoomMath.origin(w, inset, compW, baseFit, zoom, panX)
        oy = StageZoomMath.origin(h, inset, compH, baseFit, zoom, panY)
        valid = true
    }

    private var inset = 0f

    /** Troca só o zoom/pan da vista (durante a pinça, antes do próximo desenho). */
    fun applyView(zoom: Float, panX: Float, panY: Float) {
        if (!valid) return
        this.zoom = zoom
        this.panX = panX
        this.panY = panY
        fit = baseFit * zoom
        ox = StageZoomMath.origin(boxW, inset, compW, baseFit, zoom, panX)
        oy = StageZoomMath.origin(boxH, inset, compH, baseFit, zoom, panY)
    }

    fun sx(cx: Float) = ox + cx * fit
    fun sy(cy: Float) = oy + cy * fit
    fun cx(sx: Float) = (sx - ox) / fit
    fun cy(sy: Float) = (sy - oy) / fit
}

// =============================================================================
// Desenho: moldura, alças e linhas de encaixe (px de tela)
// =============================================================================

private fun DrawScope.drawStageOverlay(store: EditorStore, ui: EditorUi, m: StageMapper, inset: Float) {
    val project = store.project
    m.update(size.width, size.height, inset, project.width, project.height, false, StageView.zoom, StageView.panX, StageView.panY)
    m.strokesFor(density)
    m.handlesValid = false
    m.markerAnchorValid = false
    if (!m.valid) return
    // O tamanho da composição em 1× define os degraus de zoom da coluna.
    StageView.noteExtent(m.compW * m.baseFit, m.compH * m.baseFit)
    // Borda do quadro: dá para ver onde a composição termina mesmo com o fundo
    // do projeto da cor da área de trabalho (só na prévia, nunca no export).
    drawRect(Color.White.copy(alpha = .16f), topLeft = Offset(m.sx(0f), m.sy(0f)),
        size = androidx.compose.ui.geometry.Size(m.sx(project.width.toFloat()) - m.sx(0f), m.sy(project.height.toFloat()) - m.sy(0f)),
        style = Stroke(1.dp.toPx()))
    val cameraSculpt = store.sculpt?.takeIf { it.camera }
    val spatialSculpt = cameraSculpt?.takeIf { it.spatialCamera }
    if (cameraSculpt != null && spatialSculpt == null && cameraSculpt.phase in CAMERA_SCULPT_DRAW_PHASES) {
        drawSculpt(store, m, cameraSculpt)
        return
    }
    // 0.4.1: o "olho" do palco escondeu contorno e alças (ver o quadro limpo).
    if (ViewModes.hideOverlay && spatialSculpt == null) return
    // 0.4.6: nas vistas do AE (Frente..Personalizada) o chão e os eixos guiam, como na cena 3D.
    if (!store.sceneEditor && store.viewMode >= 2) {
        store.viewOrbit   // lido aqui: orbitar/aproximar redesenha as guias
        val lines = store.sceneGuideLines()
        for (i in lines.indices step 5) {
            val color = when (lines[i + 4].toInt()) { 1 -> Color(0xFFFFCC55); 2 -> Color.Cyan; else -> Color.Gray.copy(alpha = .22f) }
            drawLine(color, Offset(m.sx(lines[i]), m.sy(lines[i + 1])), Offset(m.sx(lines[i + 2]), m.sy(lines[i + 3])), 1.dp.toPx())
        }
    }
    if (store.sceneEditor) {
        // Lidos AQUI para a órbita pelo dedo redesenhar guias e gizmo (as
        // linhas saem do motor, que não é estado do Compose).
        store.sceneYaw; store.scenePitch; store.sceneDistance; store.sceneCameraView
        val lines = store.sceneGuideLines()
        val hiddenGuides = SceneWorkspaceHost.hiddenGuides   // Aurea PC: sobreposições (0 = todas)
        for (i in lines.indices step 5) {
            val kind = lines[i + 4].toInt()
            if (hiddenGuides != 0 && kind in 0..30 && (hiddenGuides ushr kind) and 1 != 0) continue
            // Durante o Sculpting, a câmera acompanhada está na ponta da trajetória.
            if (spatialSculpt != null && kind == 1) continue
            val color = when (kind) {
                1 -> Color(0xFFFFCC55); 2 -> Color.Cyan
                3 -> Color.White.copy(alpha = .10f)        // chão quadriculado
                4 -> PoseAxisColors[0].copy(alpha = .75f)  // eixo X
                5 -> PoseAxisColors[2].copy(alpha = .75f)  // eixo Z
                else -> Color.Gray.copy(alpha = .22f)
            }
            drawLine(color, Offset(m.sx(lines[i]), m.sy(lines[i + 1])), Offset(m.sx(lines[i + 2]), m.sy(lines[i + 3])), (if (kind >= 4) 1.5.dp else 1.dp).toPx())
        }
        if (spatialSculpt != null) {
            drawCameraSculpt(store, m, spatialSculpt)
            return
        }
        // Pose do rig (RigPoseStage.kt): juntas e ossos no lugar do gizmo da camada.
        // AutoRig 3D (0.3.6): Corrigir esqueleto e os controladores IK.
        if (rigFixActive(store)) { drawRigFixOverlay(store, m); return }
        if (rigPoseActive(store)) { drawRigPoseOverlay(store, m); drawRigIkHandles(store, m); return }
        if (!store.sceneSelectOnly) store.gizmo?.let { if (!drawTrackball(store, m)) drawGizmo(m, it, store.gizmoTool) }
        return
    }
    // Rig 2D: o palco é do esqueleto (juntas e ossos), sem alças da camada.
    if (rigActive(store)) {
        drawRigOverlay(store, m)
        return
    }
    // Malha de deformação (cartão do efeito aberto): grade e vértices (MeshWarpStage.kt).
    if (meshWarpActive(store)) {
        drawMeshWarpOverlay(store, m)
        return
    }
    // Fantoche no modo de pinos: malha deformada e pinos (PuppetStage.kt).
    if (puppetActive(store)) {
        drawPuppetOverlay(store, m)
        return
    }
    // 1.2.0 (F9): Deformadores em "Editar grade": grades e pontos (DeformerStage.kt).
    if (deformerActive(store)) {
        drawDeformerOverlay(store, m)
        return
    }
    // Rig 2D de rosto em "Ajustar pontos": elipses e alças (FaceRigStage.kt).
    if (faceRigActive(store)) {
        drawFaceRigOverlay(store, m)
        return
    }
    // Aurea Live2D: o palco é dos quadradinhos, sem as alças da camada.
    if (characterPadsActive(store, ui)) return
    // Saber com o cartão aberto (núcleo único): início e fim do núcleo (SaberStage.kt).
    if (saberActive(store)) drawSaberOverlay(store, m)
    // Ponto de efeito ativo (parâmetro tocado no cartão): a alça dele (EffectPointStage.kt).
    if (effectPointActive(store)) drawEffectPointOverlay(store, m)
    // Forma 3D com parte escolhida: um ponto no centro de cada parte (o gizmo segue abaixo).
    if (shapePartActive(store)) drawShapePartOverlay(store, m)
    // Roto Brush: o traço ao vivo no lugar das alças da camada.
    if (rotoPaintActive(store)) {
        drawRotoOverlay(m)
        return
    }
    // Omega conteúdo (área 06): desenho e Editar pontos tomam o palco; no modo de
    // texto, a alça de largura da caixa (ContentStage.kt).
    if (drawOmegaContentOverlay(store, ui, m)) return
    // Modo vetorial (pontos / mão livre): o palco é do caminho, sem alças da camada.
    if (store.vectorTool != 0) {
        drawVectorOverlay(store, m)
        return
    }

    // Linha de encaixe: só durante o arrasto e só no eixo que encaixou.
    val snapStroke = 1.5.dp.toPx()
    val snapX = ui.snapX
    if (!snapX.isNaN()) drawLine(ShellColors.SnapLine, Offset(m.sx(snapX), m.oy), Offset(m.sx(snapX), m.sy(m.compH)), snapStroke)
    val snapY = ui.snapY
    if (!snapY.isNaN()) drawLine(ShellColors.SnapLine, Offset(m.ox, m.sy(snapY)), Offset(m.sx(m.compW), m.sy(snapY)), snapStroke)
    // Omega aparência: guias do ímã do trackpad (painel Mover) e a trajetória da
    // posição (P1-2 / P1-3; desenho em editor/panels/TransformStage.kt).
    com.aurea.aurea.editor.panels.drawTransformStageGuides(this, store, m)

    // Rastreio de câmera: os pontos seguidos neste quadro (amarelo = entrou no
    // solve, vermelho = rejeitado), como no AE.
    store.cameraFeatures?.let { f ->
        store.cameraTarget?.let { ring ->
            if (ring.size >= 6) {
                val path = androidx.compose.ui.graphics.Path()
                path.moveTo(m.sx(ring[0]), m.sy(ring[1]))
                for (i in 2 until ring.size step 2) path.lineTo(m.sx(ring[i]), m.sy(ring[i + 1]))
                path.close()
                drawPath(path, Color.Green.copy(alpha = .15f))
                drawPath(path, Color.Green, style = androidx.compose.ui.graphics.drawscope.Stroke(2.dp.toPx()))
            }
        }
        val arm = store.cameraPointSize.dp.toPx()
        val w = 1.2.dp.toPx()
        val outlines = Path()
        val selectedPoints = Path()
        val solvedPoints = Path()
        val rejectedPoints = Path()
        fun cross(path: Path, x: Float, y: Float, radius: Float) {
            path.moveTo(x - radius, y); path.lineTo(x + radius, y)
            path.moveTo(x, y - radius); path.lineTo(x, y + radius)
        }
        var k = 0
        while (k + 5 < f.size) {
            if (store.cameraGoodPointsOnly && f[k + 2] < 0.4f) { k += 6; continue }
            val x = m.sx(f[k]); val y = m.sy(f[k + 1])
            val selected = f[k + 4] > 0.5f
            cross(outlines, x, y, arm + 1)
            cross(if (selected) selectedPoints else if (f[k + 2] > 0.5f) solvedPoints else rejectedPoints, x, y, arm)
            k += 6
        }
        drawPath(outlines, Color.Black.copy(alpha = .5f), style = Stroke(w + 1.5f))
        val markerStroke = Stroke(w)
        drawPath(rejectedPoints, TrackRejected, style = markerStroke)
        drawPath(solvedPoints, TrackSolved, style = markerStroke)
        drawPath(selectedPoints, Color.Green, style = markerStroke)
    }
    if (ui.panel == EditorPanel.Tracking) {
        store.motionTrail()?.let { trail ->
            val previous = arrayOfNulls<Offset>(4)
            for (i in trail.indices step 4) {
                val point = trail[i].toInt()
                if (point !in previous.indices) continue
                if (trail[i + 3] <= 0f) {
                    previous[point] = null
                    continue
                }
                val at = Offset(m.sx(trail[i + 1]), m.sy(trail[i + 2]))
                previous[point]?.let { drawLine(TrackSolved.copy(alpha = .70f), it, at, 1.3.dp.toPx()) }
                previous[point] = at
            }
        }
        store.pickedMotionPoints().forEach { (x, y) ->
            drawMotionPin(Offset(m.sx(x), m.sy(y)), TrackSolved)
        }
        store.motionPointSamples()?.let { samples ->
            for (i in samples.indices step 3) {
                if (!samples[i].isFinite() || !samples[i + 1].isFinite()) continue
                val at = Offset(m.sx(samples[i]), m.sy(samples[i + 1]))
                val confidence = samples[i + 2]
                val color = if (confidence <= 0) TrackRejected else TrackSolved.copy(alpha = .45f + .55f * confidence.coerceIn(0f, 1f))
                drawMotionPin(at, color)
            }
        }
        store.motionSurface()?.let { surface ->
            if ((0 until 4).all { surface[it * 3 + 2] > 0f && surface[it * 3].isFinite() && surface[it * 3 + 1].isFinite() }) {
                val path = Path().apply {
                    moveTo(m.sx(surface[0]), m.sy(surface[1]))
                    for (index in 1..3) lineTo(m.sx(surface[index * 3]), m.sy(surface[index * 3 + 1]))
                    close()
                }
                drawPath(path, TrackSolved.copy(alpha = .12f))
                drawPath(path, TrackSolved, style = Stroke(1.5.dp.toPx()))
                for (index in 0 until 4) {
                    drawMotionPin(Offset(m.sx(surface[index * 3]), m.sy(surface[index * 3 + 1])), TrackSolved)
                }
            }
        }
    }

    // Rastreio de ponto: a mira onde o dedo está (bloco seguido + janela de busca).
    store.pickCursor?.let { p ->
        val c = Offset(m.sx(p.x), m.sy(p.y))
        val boxes = store.pickBoxes
        val inner = boxes[0] * 0.5f * m.fit
        val outer = boxes[1] * 0.5f * m.fit
        val stroke = 1.5.dp.toPx()
        drawRect(Color.Black.copy(alpha = 0.55f), Offset(c.x - outer, c.y - outer), androidx.compose.ui.geometry.Size(outer * 2, outer * 2), style = Stroke(stroke + 2f))
        drawRect(TrackSolved, Offset(c.x - outer, c.y - outer), androidx.compose.ui.geometry.Size(outer * 2, outer * 2), style = Stroke(stroke))
        drawRect(Color.Black.copy(alpha = 0.55f), Offset(c.x - inner, c.y - inner), androidx.compose.ui.geometry.Size(inner * 2, inner * 2), style = Stroke(stroke + 2f))
        drawRect(Color.White, Offset(c.x - inner, c.y - inner), androidx.compose.ui.geometry.Size(inner * 2, inner * 2), style = Stroke(stroke))
        val arm = 10.dp.toPx()
        drawLine(Color.Black.copy(alpha = 0.55f), Offset(c.x - arm, c.y), Offset(c.x + arm, c.y), stroke + 2f)
        drawLine(Color.Black.copy(alpha = 0.55f), Offset(c.x, c.y - arm), Offset(c.x, c.y + arm), stroke + 2f)
        drawLine(Color.White, Offset(c.x - arm, c.y), Offset(c.x + arm, c.y), stroke)
        drawLine(Color.White, Offset(c.x, c.y - arm), Offset(c.x, c.y + arm), stroke)
    }

    // 1.1.1 Motion Sculpt: rastro do dedo e contorno da camada gravando; caminho e pontos na revisão.
    store.sculpt?.let { drawSculpt(store, m, it) }

    // Painel de Máscara aberto: os caminhos da camada (a editada com pontos e alças).
    val masking = maskMode(store, ui)
    if (ui.panel == com.aurea.aurea.editor.panels.EditorPanel.Mask) {
        store.masks?.let { drawMasks(m, it, store.maskEdit, store.maskPoint, store.maskDrawing) }
        drawMaskPointMarks(store, m)
        // Lote M (só o Aurea PC): as alças do feather de largura variável.
        if (com.aurea.aurea.ui.platform.PlatformFeatures.desktopAe) drawMaskFeatherOverlay(store, m)
    }

    val selection = store.selection
    LayerResizeStage.count = 0
    val d = store.detail ?: return
    if (selection.isEmpty()) return
    val playhead = store.playhead

    // Caixa escondida (StagePrefs): nada de contorno, centro nem setas — a
    // camada segue escolhida e os gestos continuam valendo.
    val chrome = !StagePrefs.hideSelectionBox
    // Outras do lote: traço de fundo 2,5 + traço 1,5 em destaque. Ler
    // `layers` aqui faz o desenho acompanhar quando SÓ elas mudam (alinhar).
    if (chrome && selection.size > 1 && store.layers.isNotEmpty()) {
        // 1.1.4: o detalhe do lote vem do store (lido com o da principal); só a
        // camada recém-escolhida, antes da próxima releitura, é consultada aqui.
        val lot = store.selectionDetails
        for (id in selection) {
            if (id == d.id) continue
            val od = lot[id] ?: store.queryDetail(id) ?: continue
            if (od.adjustment || !activeAt(od, playhead) || !toScreenCorners(od, m, m.scratch)) continue
            outline(m, m.scratch, m.batchUnder, m.batchOver, AureaColors.Accent)
        }
    }
    // Ajuste vale para o quadro inteiro: a caixa do nulo por trás dele só confundia.
    if (d.adjustment && store.gizmo == null) return
    if (!activeAt(d, playhead) || !toScreenCorners(d, m, m.corners)) return
    // Principal: escuro 55 % em 3,5 e destaque em 2 (travada: secundário).
    if (chrome) outline(m, m.corners, m.outlineUnder, m.outlineOver, if (d.locked) AureaColors.Muted else AureaColors.Accent)
    if (selection.size != 1 || d.locked || masking) return   // no modo de máscara o toque é do caminho
    // Editar forma: alças de tamanho e raio da silhueta no lugar de escala/giro.
    if (shapeEditMode(store, ui)) {
        drawShapeEditHandles(store, m)
        return
    }
    // Só o centro e as setas dos eixos: alça de canto (giro/escala) em camada
    // pequena ficava em cima do corpo e roubava o arrasto. Girar e escalar é
    // pela pinça (e, no 3D, pela ferramenta do gizmo).
    // Face Pivô aberta: só a mira do pivô (o arrasto move ELE, não a camada).
    if (pivotMode(store, ui)) {
        val p = m.scratch
        val g = store.gizmo
        if (g != null && g.size >= 2 && g[0].isFinite() && g[1].isFinite()) { p[0] = g[0]; p[1] = g[1] }
        else d.parentToComp(d.position[0], d.position[1], p)
        drawPivotCrosshair(Offset(m.sx(p[0]), m.sy(p[1])))
        return
    }
    // Setas XYZ e trackball: só no editor de cena 3D (têm prioridade no toque).
    if (store.gizmoAxes) store.gizmo?.let { if (!drawTrackball(store, m)) drawGizmo(m, it, store.gizmoTool) }
    if (!chrome || store.pointPick != null || ui.panel == EditorPanel.Tracking || ui.panel == EditorPanel.CameraTracking) return
    val anchor = m.scratch
    val gizmo = store.gizmo
    if (gizmo != null) { anchor[0] = gizmo[0]; anchor[1] = gizmo[1] }
    else d.parentToComp(d.position[0], d.position[1], anchor)
    m.markerAnchorX = m.sx(anchor[0]); m.markerAnchorY = m.sy(anchor[1])
    m.markerAnchorValid = store.pointPick == null
    // 0.2.7: fora da cena 3D o palco é só POSIÇÃO (arrastar o corpo, o marcador
    // do centro) e PIVÔ (face Pivô) — sem setas de eixo, como no app antigo.
    // As setas X/Y/Z voltam no editor de cena 3D (`gizmoAxes`).
    if (gizmo == null) {
        // Alças brancas de esticar (LayerResizeStage.kt).
        drawLayerResizeHandles(m)
    }
    val center = Offset(m.markerAnchorX, m.markerAnchorY)
    val color = if (store.markers.frames.binarySearch(playhead) >= 0) Color(0xFFFFD34D) else Color.White
    val radius = 7.dp.toPx()
    drawCircle(ShellColors.OutlineUnder, radius + 2.dp.toPx(), center)
    drawCircle(color, radius, center, style = m.ring15)
    drawLine(color, center - Offset(radius + 3.dp.toPx(), 0f), center + Offset(radius + 3.dp.toPx(), 0f), 1.dp.toPx())
    drawLine(color, center - Offset(0f, radius + 3.dp.toPx()), center + Offset(0f, radius + 3.dp.toPx()), 1.dp.toPx())
}

/**
 * Setas X/Y/Z do gizmo, ferramenta Mover/Girar/Escala, botão Mundo/Local e
 * trackball. Na 0.2.7 ficaram só no editor de cena 3D; na 1.2.0 o dono pediu
 * de volta no palco comum para camada 3D (como no iOS) — a aba do Transformar
 * escolhe a ferramenta. Camada 2D não tem gizmo (o motor devolve vazio).
 */
internal val EditorStore.gizmoAxes: Boolean get() = (!sceneEditor || !sceneSelectOnly || gizmoAxesForTests) && gizmo != null

/** A face Pivô do Transformar manda no palco (fora da cena 3D solta). */
internal fun pivotMode(store: EditorStore, ui: EditorUi): Boolean =
    PivotStage.active && ui.panel == com.aurea.aurea.editor.panels.EditorPanel.Transform &&
        !store.sceneEditor && store.vectorTool == 0 && store.pointPick == null

/** Mira do pivô: anel em destaque, cruz que passa do anel e ponto no centro. */
private fun DrawScope.drawPivotCrosshair(c: Offset) {
    val ring = 12.dp.toPx()
    val arm = 22.dp.toPx()
    val under = ShellColors.OutlineUnder
    drawLine(under, c - Offset(arm, 0f), c + Offset(arm, 0f), 4.dp.toPx())
    drawLine(under, c - Offset(0f, arm), c + Offset(0f, arm), 4.dp.toPx())
    drawCircle(under, ring, c, style = Stroke(4.5.dp.toPx()))
    drawLine(AureaColors.Accent, c - Offset(arm, 0f), c + Offset(arm, 0f), 1.5.dp.toPx())
    drawLine(AureaColors.Accent, c - Offset(0f, arm), c + Offset(0f, arm), 1.5.dp.toPx())
    drawCircle(AureaColors.Accent, ring, c, style = Stroke(2.dp.toPx()))
    drawCircle(under, 3.5.dp.toPx(), c)
    drawCircle(Color.White, 2.5.dp.toPx(), c)
}

/**
 * Arrastar com a face Pivô aberta: o pivô anda o mesmo que o dedo (relativo,
 * o dedo não cobre a mira) e a posição compensa — a imagem não sai do lugar.
 * Tocar sem arrastar leva o pivô ao ponto tocado. UM passo de desfazer.
 */
private suspend fun androidx.compose.ui.input.pointer.AwaitPointerEventScope.pivotGesture(
    store: EditorStore,
    ui: EditorUi,
    m: StageMapper,
    d: LayerDetail,
    down: androidx.compose.ui.input.pointer.PointerInputChange,
    slop: Float,
    haptic: HapticFeedback,
) {
    val start = FloatArray(2)
    val g = store.gizmo
    if (g != null && g.size >= 2 && g[0].isFinite() && g[1].isFinite()) { start[0] = g[0]; start[1] = g[1] }
    else d.parentToComp(d.position[0], d.position[1], start)
    val session = PivotDragSession(store, d, start[0], start[1])
    val downX = down.position.x
    val downY = down.position.y
    var dragging = false
    var lifted = false
    try {
        while (true) {
            val ev = awaitPointerEvent()
            val ch = ev.changes.firstOrNull { it.id == down.id }
            for (c in ev.changes) c.consume()
            if (ch == null) break
            if (!ch.pressed) { lifted = true; break }
            val x = ch.position.x
            val y = ch.position.y
            if (!dragging && hypot(x - downX, y - downY) > slop) {
                dragging = true
                if (store.playing) store.pause()
                ui.manipulating = true
                store.beginGesture("mover pivô")
            }
            if (dragging) session.moveTo(session.startX + m.cx(x) - m.cx(downX), session.startY + m.cy(y) - m.cy(downY))
        }
    } finally {
        if (dragging) {
            store.endGesture()
            ui.manipulating = false
        }
    }
    if (!dragging && lifted) {
        store.beginGesture("mover pivô")
        session.moveTo(m.cx(downX), m.cy(downY))
        store.endGesture()
        haptic.performHapticFeedback(HapticFeedbackType.TextHandleMove)
    }
}

private val TrackSolved = Color(0xFFFFD34D)

private fun DrawScope.drawMotionPin(anchor: Offset, color: Color) {
    if (!anchor.x.isFinite() || !anchor.y.isFinite()) return
    val head = anchor - Offset(0f, 12.dp.toPx())
    val dark = Color.Black.copy(alpha = .82f)
    val pinSize = 5.5.dp.toPx()
    drawLine(dark, head, anchor, strokeWidth = 4.dp.toPx(), cap = StrokeCap.Round)
    drawLine(color, head, anchor, strokeWidth = 2.dp.toPx(), cap = StrokeCap.Round)
    drawCircle(dark, pinSize + 1.5.dp.toPx(), head)
    drawCircle(color, pinSize, head)
    drawCircle(dark, 2.dp.toPx(), head)
}
private val TrackRejected = Color(0xFFFF5A5A)

/** Ponta de cada eixo na tela (Z colapsado vira uma alça ao lado da origem). */
private fun gizmoTips(m: StageMapper, g: FloatArray, zOffset: Float): FloatArray {
    val t = FloatArray(8)
    t[0] = m.sx(g[0]); t[1] = m.sy(g[1])
    for (i in 1..3) { t[i * 2] = m.sx(g[i * 2]); t[i * 2 + 1] = m.sy(g[i * 2 + 1]) }
    return GizmoGeometry.tips(t, zOffset / 44f)
}

/**
 * Gizmo 3D: eixos X, Y e Z na origem da camada, em traço branco fino. A ponta
 * diz a ferramenta: seta = mover, quadradinho = escala (o centro escala os três
 * juntos); o Girar é o de TrackballStage.kt. Desenho em GizmoStage.kt.
 */
private fun DrawScope.drawGizmo(m: StageMapper, g: FloatArray, tool: Int) {
    drawGizmoHandles(gizmoTips(m, g, 44.dp.toPx()), tool)
}

/**
 * Arrasto numa alça do gizmo 3D. O eixo escolhido no toque fica travado até o
 * dedo subir, e a projeção do início vale o gesto inteiro (a alça tem tamanho
 * fixo na tela; o ganho não muda com o zoom). Mover anda no eixo Mundo/Local;
 * Girar muda a Rotação do eixo — arrasto transversal à alça ou, com o eixo
 * apontando para a câmera, o ângulo varrido em volta do centro; Escala muda a
 * Escala do eixo pelo quanto o dedo anda ao longo da alça ([axis] 3 = o
 * quadrado do centro, os três juntos). Rotação e escala são ABSOLUTAS desde o
 * toque: sem deriva, sem salto e sem Z inesperado. Um passo de desfazer, e só
 * se algo mudou; toque parado no centro continua marcando o beat.
 */
private suspend fun androidx.compose.ui.input.pointer.AwaitPointerEventScope.gizmoGesture(
    store: EditorStore,
    m: StageMapper,
    gz: FloatArray,
    tips: FloatArray,
    axis: Int,
    tool: Int,
    down: androidx.compose.ui.input.pointer.PointerInputChange,
    zOff: Float,
    haptic: HapticFeedback,
) {
    val d = store.detail ?: return
    val ox = tips[0]
    val oy = tips[1]
    // Projeção crua de GIZMO_LENGTH unidades no eixo, congelada no toque.
    val ax = if (axis < 3) m.sx(gz[(axis + 1) * 2]) - ox else 0f
    val ay = if (axis < 3) m.sy(gz[(axis + 1) * 2 + 1]) - oy else 0f
    val len2 = ax * ax + ay * ay
    val rawExtent = max((1..3).maxOf { hypot(m.sx(gz[it * 2]) - ox, m.sy(gz[it * 2 + 1]) - oy) }, 0.0001f)
    // Eixo quase apontando para a câmera: a alça vira um toco ao lado do centro.
    val facing = axis < 3 && hypot(ax, ay) * 80.dp.toPx() / rawExtent < zOff * 0.6f
    // Alça como desenhada: a escala mede o dedo ao longo DELA.
    val hx = if (axis < 3) tips[(axis + 1) * 2] - ox else 0f
    val hy = if (axis < 3) tips[(axis + 1) * 2 + 1] - oy else 0f
    val hLen = max(hypot(hx, hy), 1f)
    // Forma 3D com parte escolhida: girar/escalar partem dos valores DA PARTE.
    val partBase = if (tool == GIZMO_ROTATE || tool == GIZMO_SCALE) store.shapeGizmoBase(tool == GIZMO_ROTATE) else null
    val base = partBase ?: when (tool) {
        GIZMO_ROTATE -> d.rotation
        GIZMO_SCALE -> d.scale
        else -> d.position
    }.toFloatArray()
    if (base.size < 3) return
    val axisName = if (axis < 3) "XYZ"[axis].toString() else "XYZ"
    val label = when (tool) {
        GIZMO_ROTATE -> "girar no eixo $axisName"
        GIZMO_SCALE -> if (axis == 3) "escala uniforme" else "escala no eixo $axisName"
        else -> "mover no eixo $axisName"
    }
    val slop = ShellDims.HandleSlop.toPx()
    val degPerPx = 0.5f / 1.dp.toPx()
    val uniformPx = 120.dp.toPx()
    var last = down.position
    var lastAngle = atan2(down.position.y - oy, down.position.x - ox)
    var swept = 0f
    var along = 0f
    var began = false
    var moved = false
    var upTime = down.uptimeMillis
    var pinch: PointerEvent? = null
    // O valor em cima da ponta (GizmoStage.kt): a posição no eixo do mundo, quanto andou no eixo
    // local ou numa parte, os graus girados e a escala em %.
    var walked = 0f
    val worldMove = !store.gizmoLocalSpace && store.shapePartOf(store.primary) < 0
    fun tag(v: Float, unit: String = "") { if (v.isFinite()) GizmoDrag.value = "${v.roundToInt()}$unit" }
    when (tool) {
        GIZMO_ROTATE -> tag(0f, "°")
        GIZMO_SCALE -> tag(base[if (axis == 3) 0 else axis] * 100f, "%")
        else -> tag(if (worldMove) base[axis] else 0f)
    }
    GizmoDrag.axis = axis   // só o eixo agarrado continua no palco (GizmoStage.kt)
    try {
        while (true) {
            val e = awaitPointerEvent()
            if (e.changes.count { it.pressed } > 1) {
                if (store.sceneEditor && SceneWorkspaceHost.pointer == null) pinch = e
                break
            }
            val c = e.changes.firstOrNull { it.id == down.id } ?: break
            c.consume()
            upTime = c.uptimeMillis
            if (!c.pressed) break
            if (!moved && hypot(c.position.x - down.position.x, c.position.y - down.position.y) < slop) continue
            moved = true
            // O 1º passo conta desde o toque: a alça alcança o dedo sem perder a folga.
            val dx = c.position.x - last.x
            val dy = c.position.y - last.y
            last = c.position
            if (dx == 0f && dy == 0f) continue
            if (!began) {
                store.beginGesture(label)
                began = true
            }
            when (tool) {
                GIZMO_ROTATE -> {
                    if (facing || len2 <= 1f) {
                        val a = atan2(c.position.y - oy, c.position.x - ox)
                        swept += Math.toDegrees(wrapRad(a - lastAngle).toDouble()).toFloat()
                        lastAngle = a
                    } else {
                        val l = kotlin.math.sqrt(len2)
                        swept += (-dx * ay + dy * ax) / l * degPerPx
                    }
                    val out = base.copyOf()
                    out[axis] = base[axis] + swept
                    tag(swept, "°")
                    store.gizmoSetComponents(TrackProperty.ROTATION_X, out)
                }
                GIZMO_SCALE -> {
                    along += when {
                        axis == 3 -> dx - dy
                        facing -> -dy
                        else -> (dx * hx + dy * hy) / hLen
                    }
                    var out = base.copyOf()
                    val f = if (axis == 3) kotlin.math.exp(along / uniformPx) else max(0.01f, 1f + along / hLen)
                    if (partBase != null) {
                        // Parte da forma 3D: escala própria, Z absoluto.
                        if (axis == 3) for (i in 0..2) out[i] = gizmoScale(base[i] * f)
                        else out[axis] = gizmoScale(base[axis] * f)
                    } else {
                        // Camada: a regra de profundidade do motor (Z de conteúdo
                        // acompanha X) — o volume não estica (GestureMath.hpp).
                        out = com.aurea.aurea.engine.AureaEngine.gestureScale3D(d.kind, base[0], base[1], base[2], axis, f)
                        for (i in 0..2) out[i] = gizmoScale(out[i])
                    }
                    tag(out[if (axis == 3) 0 else axis] * 100f, "%")
                    store.gizmoSetComponents(TrackProperty.SCALE_X, out)
                }
                else -> {
                    val amount = if (axis == 2 && facing) {
                        // Olhando reto para Z: arrastar para cima afasta (Z+ é para dentro).
                        -dy / m.fit * 2f
                    } else if (len2 > 1f) {
                        (dx * ax + dy * ay) / len2 * GIZMO_LENGTH
                    } else {
                        0f
                    }
                    if (amount != 0f) {
                        walked += amount
                        store.gizmoDrag(axis, amount)
                        tag(if (worldMove) store.detail?.position?.getOrNull(axis) ?: (base[axis] + walked) else walked)
                    }
                }
            }
        }
    } finally {
        // Pointer input is cancelled when the stage leaves composition.
        // Always close history grouping so later edits and autosave
        // do not remain part of this interrupted drag.
        if (began) store.endGesture()
        GizmoDrag.axis = -1
    }
    pinch?.let {
        scenePinchGesture(store, m, it)
        return
    }
    // Toque parado no quadrado do centro = o toque da âncora (marcar o beat). Só na interface
    // clássica: na v2 o marcador mora na timeline (1.2.6: aqui ainda nascia um "do nada").
    if (!moved && axis == 3 && m.markerAnchorValid && !stageFlowOn) {
        if (upTime - down.uptimeMillis >= viewConfiguration.longPressTimeoutMillis) store.editMarkerAtPlayhead()
        else store.toggleMarkerAt(store.playhead)
        haptic.performHapticFeedback(HapticFeedbackType.LongPress)
    }
}

/** Escala do gizmo: mantém o sinal (espelho) e |escala| em [0,001; 100]. */
private fun gizmoScale(v: Float): Float {
    if (!v.isFinite()) return 1f
    val s = if (v < 0f) -1f else 1f
    return s * abs(v).coerceIn(0.001f, 100f)
}

private fun activeAt(d: LayerDetail, frame: Int) = frame >= d.startFrame && frame < d.endFrame

/** Último toque no vazio da cena (toque duplo = vista inicial). */
private object SceneTap { var at = 0L; var x = 0f; var y = 0f }

internal object SceneGestureRules {
    const val TAP_SELECT = 1
    const val TAP_DESELECT = 2
    const val TAP_EMPTY = 3

    /** Toque parado: escolher o objeto, soltar o já escolhido ou toque no vazio. */
    fun tap(primary: Long?, selectionSize: Int, picked: Long?): Int = when {
        picked == null -> TAP_EMPTY
        primary == picked && selectionSize == 1 -> TAP_DESELECT
        else -> TAP_SELECT
    }
}

/**
 * 0.4.6: navegar na vista do AE escolhida no palco (só a prévia muda). Um dedo
 * orbita a Vista personalizada (nas ortogonais não gira); dois dedos aproximam.
 */
private suspend fun androidx.compose.ui.input.pointer.AwaitPointerEventScope.viewModeGesture(
    store: EditorStore,
    down: androidx.compose.ui.input.pointer.PointerInputChange,
) {
    val degPerPx = 0.35f / 1.dp.toPx()
    val orbit = store.viewMode >= 8
    var last = down.position
    var span0 = 0f
    while (true) {
        val e = awaitPointerEvent()
        val pressed = e.changes.filter { it.pressed }
        if (pressed.isEmpty()) break
        e.changes.forEach { it.consume() }
        if (pressed.size >= 2) {
            val a = pressed[0].position
            val b = pressed[1].position
            val span = hypot(a.x - b.x, a.y - b.y).coerceAtLeast(1f)
            if (span0 > 0f) store.navigateView(0f, 0f, span0 / span)
            span0 = span
            continue
        }
        if (span0 > 0f) continue          // sobrou um dedo da pinça: nada
        val c = e.changes.firstOrNull { it.id == down.id } ?: break
        if (orbit) store.navigateView(-(c.position.x - last.x) * degPerPx, (c.position.y - last.y) * degPerPx)
        last = c.position
    }
}

/** O centro da pinça desloca a vista enquanto a abertura aproxima ou afasta. */
internal suspend fun AwaitPointerEventScope.scenePinchGesture(
    store: EditorStore,
    m: StageMapper,
    initial: PointerEvent,
) {
    SceneTap.at = 0L
    val minimumSpan = 16.dp.toPx()
    var event = initial
    var first: PointerId? = null
    var second: PointerId? = null
    while (true) {
        event.changes.forEach { it.consume() }
        val pressed = event.changes.filter { it.pressed }
        if (pressed.isEmpty()) return
        val a = pressed.firstOrNull { it.id == first }
        val b = pressed.firstOrNull { it.id == second }
        if (a != null && b != null) {
            val pan = (a.position - a.previousPosition + b.position - b.previousPosition) / (2f * m.fit)
            val span = (a.position - b.position).getDistance()
            val previousSpan = (a.previousPosition - b.previousPosition).getDistance()
            val zoom = if (span >= minimumSpan && previousSpan >= minimumSpan) previousSpan / span else 1f
            store.navigateSceneViewport(pan.x, pan.y, zoom)
        } else {
            // A entrada ou troca de um dedo estabelece uma nova referência.
            first = pressed[0].id
            second = pressed.getOrNull(1)?.id
        }
        event = awaitPointerEvent()
    }
}

/** Um dedo orbita (ou usa a Mão); tocar continua selecionando. */
private suspend fun AwaitPointerEventScope.sceneGesture(
    store: EditorStore,
    m: StageMapper,
    down: PointerInputChange,
    slop: Float,
    haptic: HapticFeedback,
    selectByTap: Boolean = true,
) {
    val degPerPx = 0.35f / 1.dp.toPx()
    var last = down.position
    var moved = false
    while (true) {
        val event = awaitPointerEvent()
        if (event.changes.count { it.pressed } >= 2) {
            scenePinchGesture(store, m, event)
            return
        }
        val change = event.changes.firstOrNull { it.id == down.id } ?: return
        change.consume()
        if (!change.pressed) break
        val delta = change.position - last
        if ((!moved && delta.getDistance() <= slop) || delta == Offset.Zero) continue
        if (!moved) SceneTap.at = 0L
        moved = true
        last = change.position
        if (store.sceneHand) store.navigateSceneViewport(delta.x / m.fit, delta.y / m.fit, 1f)
        else store.orbitSceneViewport(-delta.x * degPerPx, delta.y * degPerPx)
    }
    if (moved || !selectByTap) return
    val picked = store.scenePick(m.cx(down.position.x), m.cy(down.position.y), 36.dp.toPx() / m.fit)
        ?: store.primary?.takeIf { store.detail?.kind in listOf(LayerType.Null.kind, LayerType.Camera.kind, LayerType.Light.kind) }
    when (SceneGestureRules.tap(store.primary, store.selection.size, picked)) {
        SceneGestureRules.TAP_SELECT -> {
            store.select(picked ?: return)
            haptic.performHapticFeedback(HapticFeedbackType.TextHandleMove)
            return
        }
        // Bug 9: o 2º toque no escolhido solta a seleção e a câmera volta.
        SceneGestureRules.TAP_DESELECT -> {
            store.clearSelection()
            haptic.performHapticFeedback(HapticFeedbackType.TextHandleMove)
            return
        }
    }
    val now = down.uptimeMillis
    val again = now - SceneTap.at < 320L && hypot(down.position.x - SceneTap.x, down.position.y - SceneTap.y) < 48.dp.toPx()
    SceneTap.at = if (again) 0L else now
    SceneTap.x = down.position.x; SceneTap.y = down.position.y
    if (again) store.resetSceneView() else store.clearSelection()
}

private fun toScreenCorners(d: LayerDetail, m: StageMapper, out: FloatArray): Boolean {
    if (!LayerGeometry.corners(d, out)) return false
    for (i in 0 until 4) {
        out[i * 2] = m.sx(out[i * 2])
        out[i * 2 + 1] = m.sy(out[i * 2 + 1])
    }
    return true
}

private fun DrawScope.outline(m: StageMapper, pts: FloatArray, under: Stroke, over: Stroke, color: Color) {
    val p = m.path
    p.reset()
    p.moveTo(pts[0], pts[1])
    p.lineTo(pts[2], pts[3])
    p.lineTo(pts[4], pts[5])
    p.lineTo(pts[6], pts[7])
    p.close()
    drawPath(p, ShellColors.OutlineUnder, style = under)
    drawPath(p, color, style = over)
}

// =============================================================================
// Gestos do palco (§3.4): um dono por gesto, nunca troca no meio
// =============================================================================

private const val TARGET_EMPTY = 0
private const val TARGET_HANDLE = 1
private const val TARGET_LAYER = 2

private const val MODE_PENDING = 0
private const val MODE_MOVE = 1
private const val MODE_PINCH = 4
private const val MODE_IDLE = 5      // gesto recusado ou pinça encerrada: espera todos subirem
private const val MODE_VIEW = 6      // pinça da VISTA: zoom em torno dos dedos + pan de dois dedos
private const val MODE_PAN = 7       // um dedo no vazio com a vista ampliada: passeia a vista

/**
 * Um gesto da vista (zoom/pan do palco): guarda o começo e escreve valores
 * absolutos (nada acumula por evento), como o [StageEdit].
 */
private class ViewGesture(private val store: EditorStore, private val m: StageMapper, private val minimumSpan: Float) {
    private var z0 = 1f
    private var px0 = 0f
    private var py0 = 0f
    private var span0 = 1f
    private var mx0 = 0f
    private var my0 = 0f

    fun start(ax: Float, ay: Float, bx: Float, by: Float) {
        z0 = StageView.zoom
        px0 = StageView.panX
        py0 = StageView.panY
        span0 = max(1f, hypot(ax - bx, ay - by))
        mx0 = (ax + bx) / 2
        my0 = (ay + by) / 2
    }

    /** Pinça: zoom pela razão da abertura, o ponto sob o meio dos dedos segue o meio. */
    fun pinch(ax: Float, ay: Float, bx: Float, by: Float) {
        if (!ax.isFinite() || !ay.isFinite() || !bx.isFinite() || !by.isFinite()) return
        val span = hypot(ax - bx, ay - by)
        val z = if (span >= minimumSpan && span0 >= minimumSpan)
            StageZoomMath.clampZoom(z0 * span / span0) else z0
        val mx = (ax + bx) / 2
        val my = (ay + by) / 2
        val px = StageZoomMath.pinchPan(px0, z0, z, mx0, mx, m.boxW / 2)
        val py = StageZoomMath.pinchPan(py0, z0, z, my0, my, m.boxH / 2)
        apply(z, px, py)
        // Rebase on the clamped result: reversing at 1×/8× or a pan edge
        // responds immediately, without having to undo finger overshoot.
        z0 = StageView.zoom; px0 = StageView.panX; py0 = StageView.panY
        span0 = span; mx0 = mx; my0 = my
    }

    fun startPan() {
        z0 = StageView.zoom
        px0 = StageView.panX
        py0 = StageView.panY
    }

    /** Um dedo: só o pan (o zoom fica). */
    fun pan(dx: Float, dy: Float) = apply(z0, px0 + dx, py0 + dy)

    private fun apply(z: Float, px: Float, py: Float) {
        val cx = StageZoomMath.clampPan(px, z, m.compW * m.baseFit)
        val cy = StageZoomMath.clampPan(py, z, m.compH * m.baseFit)
        StageView.set(store, z, cx, cy)
        m.applyView(StageView.zoom, StageView.panX, StageView.panY)
    }
}

/**
 * O árbitro do palco. No toque: seta de eixo (r 26, a mais próxima; mover
 * travado em X ou Y) > dentro da camada JÁ escolhida > camada de cima visível
 * > vazio. Solta sem andar = toque (escolhe a de cima; vazio desseleciona).
 * Anda 18 dp (4 numa seta) = arrasto do alvo. 2º dedo = pinça da camada
 * escolhida (escala + giro, zona morta de 4°, nunca posição). Cada gesto
 * contínuo é UM passo de desfazer.
 */
private suspend fun PointerInputScope.stageGestures(
    store: EditorStore,
    ui: EditorUi,
    m: StageMapper,
    haptic: HapticFeedback,
) {
    val slop = ShellDims.TouchSlop.toPx()
    val handleSlop = ShellDims.HandleSlop.toPx()
    val hitSlack = ShellDims.HitSlack.toPx()
    val axisTarget = ShellDims.AxisHandleTarget.toPx()
    val edit = StageEdit(
        store, ui, m, haptic,
        snapTol = STAGE_ANCHOR_SNAP.toPx(),
    )
    val view = ViewGesture(store, m, 16.dp.toPx())

    awaitEachGesture {
        val down = awaitFirstDown(requireUnconsumed = false)
        val downX = down.position.x
        val downY = down.position.y
        // Armado, o traço recebe o dedo antes das ferramentas de navegação e manipulação.
        val sculpt = store.sculpt
        val sculptPhase = sculpt?.phase
        if (m.valid && (sculptPhase == EditorStore.SculptPhase.Ready || sculptPhase == EditorStore.SculptPhase.Recording)) {
            sculptGesture(store, m, down, slop)
            return@awaitEachGesture
        }
        // Aurea PC (Cena 3D no jeito do Blender): botão do meio, Alt+arrasto e o clique do modo
        // modal são da área de trabalho do PC. Nulo no celular e no tablet: nada muda.
        if (store.sceneEditor && m.valid) {
            val platformPointer = SceneWorkspaceHost.pointer
            if (platformPointer != null && with(platformPointer) { press(store, m, down) }) return@awaitEachGesture
            if (sculpt?.spatialCamera == true && platformPointer == null) {
                // O Sculpting preserva a câmera escolhida e esconde as alças da camada.
                sceneGesture(store, m, down, slop, haptic, selectByTap = false)
                return@awaitEachGesture
            }
        }

        // Rig 2D: criar/mover juntas (Montar) ou posar (Animar).
        if (rigActive(store)) {
            rigGesture(store, m, down)
            return@awaitEachGesture
        }
        if (meshWarpActive(store)) {
            meshWarpGesture(store, m, down)
            return@awaitEachGesture
        }
        if (puppetActive(store)) {
            puppetGesture(store, m, down)
            return@awaitEachGesture
        }
        if (deformerActive(store)) {
            deformerGesture(store, m, down)
            return@awaitEachGesture
        }
        if (faceRigActive(store)) {
            faceRigGesture(store, m, down)
            return@awaitEachGesture
        }
        // Aurea Live2D: a bolinha em cima do personagem também arrasta a parte.
        if (m.valid && characterPadsActive(store, ui)) {
            val part = pickCharacterPart(store, m, downX, downY, characterPartReach())
            if (part >= 0) {
                characterPartGesture(store, down, part)
                return@awaitEachGesture
            }
        }
        // Saber (cartão aberto, núcleo único): os pontos de início/fim têm a vez;
        // fora deles, o palco segue normal.
        // Ponto de efeito ativo: a alça tem a vez; fora dela, o palco segue normal.
        if (m.valid && pickGlassSize(store, m, downX, downY, 24.dp.toPx(), 52.dp.toPx())) {
            glassSizeGesture(store, m, down)
            return@awaitEachGesture
        }
        if (m.valid && effectPointActive(store) && pickEffectPoint(store, m, downX, downY, 24.dp.toPx())) {
            effectPointGesture(store, m, down)
            return@awaitEachGesture
        }
        if (m.valid && saberActive(store)) {
            val handle = pickSaberHandle(store, m, downX, downY, 24.dp.toPx())
            if (handle >= 0) {
                saberGesture(store, m, down, handle)
                return@awaitEachGesture
            }
        }
        // Roto Brush (RotoPaint.kt): o dedo pinta traços de objeto/fundo.
        if (rotoPaintActive(store)) {
            rotoGesture(store, m, down)
            return@awaitEachGesture
        }
        // Omega conteúdo (área 06): traço do desenho, pontos do contorno e a alça
        // de largura da caixa de texto (ContentStage.kt).
        if (omegaContentGesture(store, ui, m, down)) return@awaitEachGesture
        // Modo vetorial: pontos do caminho ou traço da mão livre.
        if (store.vectorTool != 0) {
            vectorGesture(store, m, down)
            return@awaitEachGesture
        }
        // Omega efeitos (área 07, P1-2): parâmetro de ponto/orientação ATIVO no
        // painel de efeitos — arrastar em qualquer lugar do preview ajusta o valor
        // de forma RELATIVA (a alça, acima, continua absoluta); tocar sai do modo.
        if (m.valid && effectParamDragActive(store)) {
            effectParamRelativeGesture(store, m, down, slop)
            return@awaitEachGesture
        }
        // Lote K (AE): Motion Sketch — arrastar a camada escolhida grava a posição
        // enquanto a prévia toca (a regra dos keys mora no motor).
        if (m.valid && store.motionSketch && com.aurea.aurea.ui.platform.PlatformFeatures.desktopAe) {
            motionSketchGesture(store, m, down, slop)
            return@awaitEachGesture
        }

        // Face Pivô aberta: o dedo move o PIVÔ (a imagem fica parada).
        if (m.valid && pivotMode(store, ui)) {
            val d = store.detail
            if (d != null && store.selection.size == 1 && !d.locked && activeAt(d, store.playhead)) {
                pivotGesture(store, ui, m, d, down, 8.dp.toPx(), haptic)
                return@awaitEachGesture
            }
        }

        // Editar forma: as alças da silhueta (tamanho/raio) têm a vez.
        if (!store.sceneEditor && m.valid && shapeEditMode(store, ui)) {
            val sh = pickShapeHandle(downX, downY, 26.dp.toPx())
            if (sh >= 0) {
                shapeEditGesture(store, m, sh, down)
                return@awaitEachGesture
            }
        }

        // Alças brancas de esticar da camada 2D (desenhadas no último quadro):
        // as setas de eixo e a âncora ganham empate.
        if (m.valid && LayerResizeStage.count > 0 && store.gizmo == null && pickHandle(m, downX, downY, axisTarget) < 0 &&
            hypot(downX - m.markerAnchorX, downY - m.markerAnchorY) > 20.dp.toPx()) {
            val rh = pickLayerResizeHandle(downX, downY, 22.dp.toPx())
            if (rh >= 0) {
                layerResizeGesture(store, m, rh, down)
                return@awaitEachGesture
            }
        }

        // Gizmo 3D: tocar numa alça trava AQUELE eixo até soltar o dedo.
        val gz = store.gizmo
        // Ferramenta Girar: o trackball (TrackballStage.kt) no lugar das alças.
        if (m.valid && trackballActive(store) && trackballGesture(store, m, down, slop)) return@awaitEachGesture
        if (store.gizmoAxes && gz != null && gz.size == 8 && gz.all { it.isFinite() } && store.selection.size == 1 && m.valid && !trackballActive(store)) {
            val zOff = 44.dp.toPx()
            val tips = gizmoTips(m, gz, zOff)
            val reach = 24.dp.toPx()
            val tool = store.gizmoTool
            var axis = -1
            var best = reach
            for (i in 1..3) {
                val dd = kotlin.math.hypot(downX - tips[i * 2], downY - tips[i * 2 + 1])
                if (dd < best) { best = dd; axis = i - 1 }
            }
            // Escala: o quadrado do centro escala X, Y e Z juntos.
            if (axis < 0 && tool == GIZMO_SCALE && kotlin.math.hypot(downX - tips[0], downY - tips[1]) < 20.dp.toPx()) axis = 3
            if (axis >= 0) {
                gizmoGesture(store, m, gz, tips, axis, tool, down, zOff, haptic)
                return@awaitEachGesture
            }
        }

        if (store.sceneEditor) {
            // Pose do rig: junta perto do dedo ou osso escolhido = gira o osso;
            // senão o dedo orbita a cena como sempre.
            // AutoRig 3D (0.3.6): junta canônica (Corrigir esqueleto) e alvo/polo do IK antes do osso.
            if (m.valid && rigFixActive(store) && pickFixJoint(store, m, down.position.x, down.position.y, 36.dp.toPx()) >= 0) {
                rigFixGesture(store, m, down, slop)
                return@awaitEachGesture
            }
            if (m.valid && rigPoseActive(store) && !store.sceneSelectOnly &&
                pickIkHandle(store, m, down.position.x, down.position.y, 24.dp.toPx()) != null) {
                rigIkGesture(store, m, down, slop)
                return@awaitEachGesture
            }
            // Pose: o gesto inteiro é do esqueleto; no vazio ele orbita e aproxima a vista.
            if (m.valid && rigPoseActive(store)) {
                rigPoseGesture(store, m, down, slop)
                return@awaitEachGesture
            }
            if (m.valid) {
                // Aurea PC: clique escolhe e arrastar no vazio abre a caixa (nulo = o toque de sempre).
                val platformPointer = SceneWorkspaceHost.pointer
                if (platformPointer != null) with(platformPointer) { gesture(store, m, down) } else sceneGesture(store, m, down, slop, haptic)
            }
            return@awaitEachGesture
        }
        // 0.4.6: vistas do AE (Frente..Base, Personalizada). Sem nada escolhido e
        // nada sob o dedo: um dedo orbita a personalizada, a pinça aproxima a vista.
        if (m.valid && store.viewNavigable && store.selection.isEmpty() &&
            store.scenePick(m.cx(downX), m.cy(downY), 36.dp.toPx() / m.fit) == null) {
            viewModeGesture(store, down)
            return@awaitEachGesture
        }

        // 0.4.6: caminho de movimento (face Mover): o canto ou a ponta de uma alça
        // sob o dedo curva a trajetória, como no After Effects.
        if (m.valid && store.showMotionPath) {
            val hit = com.aurea.aurea.editor.panels.motionPathHit(store, m, downX, downY, 22.dp.toPx())
            if (hit != null) {
                down.consume()
                var moved = false
                try {
                    do {
                        val ev = awaitPointerEvent()
                        val ch = ev.changes.firstOrNull { it.id == down.id } ?: break
                        if (!moved && kotlin.math.hypot(ch.position.x - downX, ch.position.y - downY) < slop) { if (!ch.pressed) break; continue }
                        ch.consume()
                        if (ch.pressed) {
                            com.aurea.aurea.editor.panels.motionPathDrag(store, m, hit.first, hit.second, ch.position.x, ch.position.y, !moved)
                            moved = true
                        }
                    } while (ch.pressed)
                } finally {
                    if (moved) store.endGesture()
                }
                if (!moved && hit.second == 0) com.aurea.aurea.editor.panels.motionPathReset(store, hit.first)
                return@awaitEachGesture
            }
        }

        // Forma 3D com parte escolhida: tocar escolhe a parte, arrastar move,
        // pinça escala e gira — só a parte (ShapePartStage.kt).
        if (m.valid && shapePartActive(store)) {
            shapePartGesture(store, m, down, slop)
            return@awaitEachGesture
        }

        // Pick Focus da lente: a mira segue o dedo; soltar mede a distância até o
        // 3D sob o ponto (px da composição) e grava a distância de foco.
        if (store.focusPick) {
            var upX = downX
            var upY = downY
            if (m.valid) store.pickCursor = Offset(m.cx(downX), m.cy(downY))
            do {
                val ev = awaitPointerEvent()
                val ch = ev.changes.firstOrNull { it.id == down.id } ?: break
                ch.consume()
                upX = ch.position.x
                upY = ch.position.y
                if (m.valid) store.pickCursor = Offset(m.cx(upX), m.cy(upY))
            } while (ch.pressed)
            if (m.valid) store.finishFocusPick(m.cx(upX), m.cy(upY)) else store.cancelFocusPick()
            return@awaitEachGesture
        }

        // Escolhendo o ponto do rastreio: a mira segue o dedo (dá para ajustar
        // antes de soltar); soltar vira a coordenada da camada.
        if (store.pointPick != null) {
            val d = store.detail
            val q = FloatArray(8)
            var upX = downX
            var upY = downY
            // Mira = o bloco MÍNIMO seguido e a janela de busca do rastreio de
            // ponto (raios do painel, na análise de até 720 linhas / 1280
            // colunas, como o motor) → px da composição. O motor aumenta o
            // bloco até caber o objeto tocado. Calculada no toque.
            if (d != null && LayerGeometry.corners(d, q)) {
                val layerW = LayerGeometry.width(d).coerceAtLeast(1f)
                val layerH = LayerGeometry.height(d).coerceAtLeast(1f)
                val thumb = layerH / minOf(720f, layerH, kotlin.math.floor(1280f * layerH / layerW)).coerceAtLeast(1f)
                val compPerLayer = kotlin.math.hypot(q[2] - q[0], q[3] - q[1]) / layerW
                val inner = (2f * kotlin.math.round(store.motionFeature / thumb).coerceAtLeast(3f) + 1f) * thumb
                val outer = inner + 2f * (store.motionSearch / thumb).coerceIn(4f, 160f) * thumb
                store.pickBoxes = floatArrayOf(inner * compPerLayer, outer * compPerLayer)
            }
            if (m.valid) store.pickCursor = Offset(m.cx(downX), m.cy(downY))
            do {
                val ev = awaitPointerEvent()
                val ch = ev.changes.firstOrNull { it.id == down.id } ?: break
                ch.consume()
                upX = ch.position.x
                upY = ch.position.y
                if (m.valid) store.pickCursor = Offset(m.cx(upX), m.cy(upY))
            } while (ch.pressed)
            if (d != null && m.valid && LayerGeometry.corners(d, q)) {
                val cx = m.cx(upX)
                val cy = m.cy(upY)
                // Afim pelos cantos TL, TR, BL: p = TL + u·(TR − TL) + v·(BL − TL).
                val ax = q[2] - q[0]; val ay = q[3] - q[1]
                val bx = q[6] - q[0]; val by = q[7] - q[1]
                val det = ax * by - ay * bx
                if (kotlin.math.abs(det) > 1e-6f) {
                    val px = cx - q[0]; val py = cy - q[1]
                    val u = (px * by - py * bx) / det
                    val v = (ax * py - ay * px) / det
                    if (u in 0f..1f && v in 0f..1f) {
                        store.finishPointPick(u * LayerGeometry.width(d), v * LayerGeometry.height(d))
                    } else {
                        store.pickCursor = null
                        store.showToast(AppText.get(store.getApplication<Application>(), R.string.sh_tap_inside_video))
                    }
                }
            }
            return@awaitEachGesture
        }

        // Modo de máscara: o gesto edita o caminho da máscara escolhida.
        val ms = store.masks
        val editMask = store.maskEdit
        if (maskMode(store, ui) && ms != null && editMask != null && m.valid && ms.layer == store.primary) {
            // Lote M (só o Aurea PC): com a ferramenta de feather ligada o gesto edita os pontos de feather.
            if (com.aurea.aurea.ui.platform.PlatformFeatures.desktopAe && MaskFeatherTool.active) maskFeatherGesture(store, m, ms, editMask, down)
            else maskGesture(store, m, ms, editMask, down, slop, 28.dp.toPx(), haptic)
            return@awaitEachGesture
        }

        // --- Alvo anotado no toque (nada muda ainda).
        var target = TARGET_EMPTY
        var handle = -1
        var targetLayer = 0L
        if (m.valid) {
            handle = pickHandle(m, downX, downY, axisTarget)
            if (handle >= 0) {
                target = TARGET_HANDLE
            } else {
                val d = store.detail
                val cx = m.cx(downX)
                val cy = m.cy(downY)
                val selectedSlack = if (d?.kind == LayerType.Model3D.kind && m.fit > 0f) hitSlack * (20f / 12f) / m.fit else 0f
                if (d != null && store.selection.size == 1 && activeAt(d, store.playhead) && LayerGeometry.contains(d, cx, cy, selectedSlack)) {
                    target = TARGET_LAYER
                    targetLayer = d.id
                } else {
                    // Seleção múltipla: dentro de uma das escolhidas vale ela
                    // (o arrasto leva o grupo), mesmo com outra por cima.
                    (if (store.selection.size >= 2) hitSelected(store, cx, cy) else null)?.let {
                        target = TARGET_LAYER
                        targetLayer = it
                    } ?: hitLayer(store, cx, cy, 0f, includeLocked = true)?.let {
                        target = TARGET_LAYER
                        targetLayer = it
                    }
                }
            }
        }

        // Nulls, the active camera and lights have no visible surface to hit:
        // one finger moves the selected light (beta 07/10, light "doesn't follow").
        if (target == TARGET_EMPTY && store.selection.size == 1 &&
            store.detail?.kind in listOf(LayerType.Null.kind, LayerType.Camera.kind, LayerType.Light.kind) &&
            store.primary?.let { store.previewGestureBasis(it) } != null) {
            target = TARGET_LAYER; targetLayer = store.primary ?: 0L
        }
        // UI v2 — fluxo de mover medido no Alight Motion 5.0.273 (19/12/2026,
        // docs/rea/AM_fluxo_edicao_5.0.273.md): com camada escolhida o arrasto é DELA,
        // comece no vazio ou sobre outra camada; sem nada escolhido, arrastar sobre uma
        // camada só a escolhe. O toque parado continua igual (escolhe / limpa a seleção).
        var selectOnly = false
        if (m.valid) {
            val sel = store.selection
            val chosen = store.detail
            val movable = if (sel.size == 1) chosen != null && !chosen.locked && activeAt(chosen, store.playhead) else sel.size >= 2
            when (StageMath.flowDrag(stageFlowOn, StageView.zoomLock, target == TARGET_HANDLE, sel.size, movable,
                target == TARGET_LAYER, target == TARGET_LAYER && (targetLayer in sel || targetLayer == store.primary))) {
                StageMath.FLOW_SELECTION -> { target = TARGET_LAYER; targetLayer = store.primary ?: sel.first() }
                StageMath.FLOW_SELECT_ONLY -> selectOnly = true
            }
        }
        // UI v2: o que a prévia aceita na aba aberta do Mover e transformar.
        val faceGestures = StageMath.flowFaceGestures(stageFlowOn, StageTransformFace.id)
        var mode = MODE_PENDING
        val anchorDistance = hypot(downX - m.markerAnchorX, downY - m.markerAnchorY)
        // A âncora só marca se o dedo não caiu sobre OUTRA camada visível por
        // cima: tocar num texto no meio de um vídeo selecionado é selecionar o
        // texto, não marcar o vídeo (era marca "do nada").
        // UI v2: tocar no meio da camada não marca o instante (o marcador mora no relógio da timeline).
        val anchorTap = !stageFlowOn && m.markerAnchorValid && anchorDistance <= 24.dp.toPx() &&
            (handle < 0 || anchorDistance < hypot(downX - m.handles[handle * 2], downY - m.handles[handle * 2 + 1])) &&
            (!m.valid || hitLayer(store, m.cx(downX), m.cy(downY), 0f, includeLocked = false).let { it == null || it == store.primary })
        var lastTouchTime = down.uptimeMillis
        var anchorMoved = false
        var multi = false
        var p1: PointerId? = null
        var p2: PointerId? = null
        edit.reset()
        try {
            while (true) {
                val event = awaitPointerEvent()
                lastTouchTime = event.changes.maxOfOrNull { it.uptimeMillis } ?: lastTouchTime
                event.changes.firstOrNull { it.id == down.id }?.let {
                    if (hypot(it.position.x - downX, it.position.y - downY) > 8.dp.toPx()) anchorMoved = true
                }
                var pressed = 0
                for (c in event.changes) if (c.pressed) pressed++
                if (pressed == 0) break

                // --- Segundo dedo: vira pinça (fecha o arrasto antes).
                if (pressed >= 2 && mode != MODE_PINCH && mode != MODE_VIEW && mode != MODE_IDLE) {
                    multi = true
                    edit.end()
                    val a = event.changes.first { it.pressed }
                    val b = event.changes.last { it.pressed }
                    val d = store.detail
                    val slack = if (m.fit > 0f) hitSlack / m.fit else 0f
                    val midX = (a.position.x + b.position.x) / 2
                    val midY = (a.position.y + b.position.y) / 2
                    // Lupa ligada: a pinça é SEMPRE da vista. Senão, só é da
                    // camada escolhida quando os dedos estão sobre ela.
                    if (!StageView.zoomLock && store.selection.size == 1 && faceGestures and StageMath.FACE_PINCH == 0) {
                        // UI v2: nesta aba do Mover e transformar dois dedos não escalam (nem a vista).
                        mode = MODE_IDLE
                    } else if (!StageView.zoomLock && d != null && m.valid && store.selection.size == 1 && !d.locked &&
                        activeAt(d, store.playhead) &&
                        (StageMath.flowPinchAnywhere(stageFlowOn, StageView.zoomLock, store.selection.size) ||
                            store.previewGestureBasis(d.id) != null || LayerGeometry.contains(d, m.cx(a.position.x), m.cy(a.position.y), slack) ||
                            LayerGeometry.contains(d, m.cx(b.position.x), m.cy(b.position.y), slack) ||
                            LayerGeometry.contains(d, m.cx(midX), m.cy(midY), slack))
                    ) {
                        p1 = a.id
                        p2 = b.id
                        edit.startPinch(d, a.position.x, a.position.y, b.position.x, b.position.y)
                        mode = MODE_PINCH
                    } else if (m.valid) {
                        // Pinça da vista: sem camada sob os dedos (ou lupa ligada).
                        p1 = a.id
                        p2 = b.id
                        view.start(a.position.x, a.position.y, b.position.x, b.position.y)
                        mode = MODE_VIEW
                    } else {
                        mode = MODE_IDLE
                    }
                }

                when (mode) {
                    MODE_PENDING -> {
                        val c = event.changes.firstOrNull { it.id == down.id }
                        if (c != null && c.pressed) {
                            val moved = hypot(c.position.x - downX, c.position.y - downY)
                            val threshold = if (target == TARGET_HANDLE) handleSlop else slop
                            if (moved > threshold && target == TARGET_EMPTY && StageView.zoomed && m.valid) {
                                // Vazio com a vista ampliada: um dedo passeia a vista.
                                view.startPan()
                                mode = MODE_PAN
                                view.pan(c.position.x - downX, c.position.y - downY)
                            } else if (moved > threshold && target == TARGET_LAYER && faceGestures and StageMath.FACE_DRAG == 0) {
                                // UI v2: nesta aba do Mover e transformar o arrasto não move a camada.
                                mode = MODE_IDLE
                            } else if (moved > threshold) {
                                mode = startDrag(store, edit, target, handle, targetLayer, downX, downY, selectOnly)
                                // O 1º passo aplica a folga inteira: o objeto fica sob o dedo.
                                edit.step(mode, c.position.x, c.position.y)
                            }
                        }
                    }
                    MODE_MOVE -> {
                        val c = event.changes.firstOrNull { it.id == down.id }
                        if (c == null || !c.pressed) mode = MODE_IDLE
                        else edit.step(mode, c.position.x, c.position.y)
                    }
                    MODE_PINCH -> {
                        val a = event.changes.firstOrNull { it.id == p1 }
                        val b = event.changes.firstOrNull { it.id == p2 }
                        // Saiu um dedo da pinça da camada: o que sobra não faz nada.
                        if (a == null || b == null || !a.pressed || !b.pressed) { edit.end(); mode = MODE_IDLE }
                        else edit.pinch(a.position.x, a.position.y, b.position.x, b.position.y)
                    }
                    MODE_VIEW -> {
                        val a = event.changes.firstOrNull { it.id == p1 }
                        val b = event.changes.firstOrNull { it.id == p2 }
                        if (a == null || b == null || !a.pressed || !b.pressed) mode = MODE_IDLE
                        else view.pinch(a.position.x, a.position.y, b.position.x, b.position.y)
                    }
                    MODE_PAN -> {
                        val c = event.changes.firstOrNull { it.id == down.id }
                        if (c == null || !c.pressed) mode = MODE_IDLE
                        else view.pan(c.position.x - downX, c.position.y - downY)
                    }
                }
                for (c in event.changes) c.consume()
            }
        } finally {
            edit.end()
        }

        // --- Solta sem andar: toque. Nunca mexe no relógio.
        if (mode == MODE_PENDING && !multi && !anchorMoved && anchorTap && m.valid) {
            if (lastTouchTime - down.uptimeMillis >= viewConfiguration.longPressTimeoutMillis) store.editMarkerAtPlayhead()
            else store.toggleMarkerAt(store.playhead)
            haptic.performHapticFeedback(HapticFeedbackType.LongPress)
            return@awaitEachGesture
        }
        if (mode == MODE_PENDING && !multi && target != TARGET_HANDLE && m.valid) {
            val cx = m.cx(downX)
            val cy = m.cy(downY)
            val selected3D = store.detail?.takeIf { it.kind == LayerType.Model3D.kind && store.selection.size == 1
                && activeAt(it, store.playhead) && store.layers.any { row -> row.id == it.id && row.visible && !row.locked }
                && LayerGeometry.contains(it, cx, cy, if (m.fit > 0f) hitSlack * (20f / 12f) / m.fit else 0f) }?.id
            // Exato primeiro; sem acerto, com a folga do dedo (uma consulta ao motor).
            val hit = selected3D ?: hitLayer(store, cx, cy, 0f, includeLocked = false,
                fallbackSlack = if (m.fit > 0f) hitSlack / m.fit else 0f)
            // Segurar uma camada no palco soma (ou tira) ela da seleção e liga o
            // modo de escolher várias — a barra de grupo/máscara aparece no topo.
            val held = lastTouchTime - down.uptimeMillis >= viewConfiguration.longPressTimeoutMillis
            if (hit != null && held) {
                if (store.selection.isEmpty()) store.select(hit) else store.toggleLayerPick(hit)
                store.changeLayerSelectMode(true)
                haptic.performHapticFeedback(HapticFeedbackType.LongPress)
            } else if (hit != null) {
                // Omega conteúdo (área 06, P0-7): o segundo toque na mesma camada abre o editor do tipo.
                if (!omegaContentDoubleTap(store, ui, hit, down.uptimeMillis, viewConfiguration.doubleTapTimeoutMillis)) {
                    // UI v2 (medido no AM 5.0.273): com uma camada escolhida, tocar em OUTRA só solta a
                    // seleção; o toque seguinte escolhe.
                    if (StageMath.flowTapClears(stageFlowOn, store.selection.size, hit == store.primary || hit in store.selection)) store.clearSelection()
                    else if (store.primary != hit || store.selection.size != 1) store.select(hit)
                }
            } else if (!held) {
                store.clearSelection()
            }
        }
    }
}

/**
 * As camadas escolhidas que andam num mover em grupo, com o detalhe de
 * PARTIDA: sem as travadas, sem as fora do tempo que têm posição animada
 * (o keyframe cairia fora do clipe) e sem quem já é levado por um pai
 * também escolhido.
 */
private fun groupMovers(store: EditorStore): List<LayerDetail> {
    val t = store.playhead
    val byId = LinkedHashMap<Long, LayerDetail>()
    // 18/12/2026: o detalhe das escolhidas numa consulta só (antes, uma por camada).
    val rows = store.layers.associateBy { it.id }
    val wanted = store.selection.filter { id -> rows[id]?.let { !it.locked && it.kind != LayerType.Audio.kind } == true }
    val batch = store.queryDetails(wanted.filter { it != store.primary || store.detail == null })
    for (id in store.selection) {
        val row = rows[id] ?: continue
        if (row.locked || row.kind == LayerType.Audio.kind) continue
        val d = (if (id == store.primary) store.detail else null) ?: batch[id] ?: continue
        val animated = d.isAnimated(TrackProperty.POSITION_X) || d.isAnimated(TrackProperty.POSITION_Y)
        if (animated && !activeAt(d, t)) continue
        byId[id] = d
    }
    val parents = HashMap<Long, Long>()
    val roots = StageMath.moveRoots(byId.keys) { id ->
        byId[id]?.parentId ?: parents.getOrPut(id) { store.queryDetail(id)?.parentId ?: 0L }
    }
    return roots.mapNotNull { byId[it] }
}

/** A camada escolhida (de cima para baixo) sob o ponto, na seleção múltipla. */
private fun hitSelected(store: EditorStore, cx: Float, cy: Float): Long? {
    // Motor: um lock só; travada e opacidade não contam aqui (como abaixo).
    store.hitTestStage(cx, cy, 0f, -1f, includeLocked = true, ignoreOpacity = true, only = store.selection)
        ?.let { return it.takeIf { id -> id != 0L } }
    val t = store.playhead
    for (row in store.layers) {
        if (row.id !in store.selection || !row.visible || row.kind == LayerType.Audio.kind || !LayerGeometry.activeAt(row, t)) continue
        val d = store.queryDetail(row.id) ?: continue
        if (LayerGeometry.contains(d, cx, cy, 0f)) return row.id
    }
    return null
}

/**
 * O fluxo de mover da UI v2 (StageMath.flowDrag) vale no toque do celular e do tablet.
 * No Aurea PC o ponteiro segue o After Effects: clicar no vazio não leva a camada.
 */
private val stageFlowOn: Boolean
    get() = amFlowOn

/** O fluxo do Alight Motion (UI v2 no toque): lido pelo palco e pelos painéis. */
internal val amFlowOn: Boolean
    get() = UiV2.ligada && !com.aurea.aurea.ui.platform.PlatformFeatures.desktopAe

/**
 * A aba aberta do "Mover e transformar" (`TransformTab.id`), ou null com o painel fechado.
 * O painel escreve, o gesto do palco lê ([StageMath.flowFaceGestures]).
 */
internal object StageTransformFace {
    @Volatile var id: String? = null
}

/** Começa o arrasto do alvo anotado no toque; devolve o modo. */
private fun startDrag(store: EditorStore, edit: StageEdit, target: Int, handle: Int, layer: Long, downX: Float, downY: Float,
                      selectOnly: Boolean = false): Int {
    return when (target) {
        TARGET_HANDLE -> {
            // Seta do eixo: o mesmo mover, travado em X (0) ou Y (1) desde o toque.
            val d = store.detail ?: return MODE_IDLE
            edit.startMove(d, downX, downY, axis = handle + 1)
            MODE_MOVE
        }
        TARGET_LAYER -> {
            // 2+ escolhidas e o dedo numa delas: o grupo inteiro anda junto
            // (as travadas ficam), sem desfazer a seleção.
            if (store.selection.size >= 2 && layer in store.selection) {
                val movers = groupMovers(store)
                if (movers.isEmpty()) {
                    store.showToast(AppText.get(store.getApplication<Application>(), R.string.sh_layer_locked_unlock_to_move))
                    return MODE_IDLE
                }
                edit.startGroupMove(movers, downX, downY)
                return MODE_MOVE
            }
            // UI v2: sem nada escolhido, o arrasto só escolhe (StageMath.flowDrag).
            if (selectOnly) {
                store.select(layer)
                return MODE_IDLE
            }
            // Arrastar escolhe a camada no COMEÇO do gesto.
            if (store.primary != layer || store.selection.size != 1) store.select(layer)
            val row = store.layers.firstOrNull { it.id == layer }
            val d = store.detail
            when {
                row == null || d == null || d.id != layer -> MODE_IDLE
                row.locked -> {
                    // Recusa, e diz por quê (uma vez por gesto).
                    store.showToast(AppText.get(store.getApplication<Application>(), R.string.sh_layer_locked_unlock_to_move))
                    MODE_IDLE
                }
                else -> {
                    edit.startMove(d, downX, downY)
                    MODE_MOVE
                }
            }
        }
        else -> MODE_IDLE   // vazio em 1×: nada (ampliado, o arbitro já passeia a vista)
    }
}

/**
 * O estado de UM gesto de edição no palco (valores iniciais, trava de eixo,
 * alvos de encaixe) e os passos que viram comandos do store. Reaproveitado
 * entre gestos: `reset` no começo, nada aloca por evento.
 */
private class StageEdit(
    private val store: EditorStore,
    private val ui: EditorUi,
    private val m: StageMapper,
    private val haptic: HapticFeedback,
    private val snapTol: Float,
) {
    private var began = false
    private var previewBasis: FloatArray? = null
    private var pinchCx = 0f
    private var pinchCy = 0f
    private var pinchPanActive = false

    // Mover
    private var pos0x = 0f
    private var pos0y = 0f
    private var downCx = 0f
    private var downCy = 0f
    private var axisLock = 0              // 1 = só horizontal, 2 = só vertical (setas de eixo)

    // Escala / giro (pinça)
    private var sx0 = 1f
    private var sy0 = 1f
    private var sz0 = 1f
    private var threeD = false
    private var kind0 = 0
    private var rot0 = 0f
    private val pinchTracker = StagePinchTracker()
    private var pinchLayer = 0L
    private var rotActive = false
    private var rotOffset = 0f
    /** UI v2 (AM 5.0.273): pinça 2D = escala em torno do foco dos dedos, sem giro e sem encaixe. */
    private var focalPinch = false
    // Encaixes da pinça (NaN = solto): giro em múltiplos de 45°, escala em 100%.
    private var rotSnap = Float.NaN
    private var scaleSnap = Float.NaN

    // Mover em grupo (2+ camadas escolhidas): o detalhe de PARTIDA de cada uma
    // (posição local e pai → composição) e o centro da caixa que abraça todas.
    private val group = ArrayList<LayerDetail>()
    private var groupCx0 = Float.NaN
    private var groupCy0 = Float.NaN

    fun reset() {
        previewBasis = null
        began = false
        axisLock = 0
        rotActive = false
        rotSnap = Float.NaN
        scaleSnap = Float.NaN
        group.clear()
    }

    /** Fecha o passo de desfazer (se houve mudança) e apaga o que o gesto desenhava. */
    fun end() {
        if (began) store.endGesture()
        began = false
        ui.manipulating = false
        ui.snapX = Float.NaN
        ui.snapY = Float.NaN
        ui.grabbedHandle = -1
    }

    private fun begin(label: String) {
        if (!began) {
            store.beginGesture(label)
            began = true
        }
    }

    /** Arrastar pausa a reprodução e troca o transporte pela barra de informações. */
    private fun engage() {
        if (store.playing) store.pause()
        ui.manipulating = true
    }

    private val pt = FloatArray(2)
    private var moveDetail: LayerDetail? = null

    private fun keepTransform(d: LayerDetail) {
        sx0 = d.scale[0]
        sy0 = d.scale[1]
        sz0 = d.scale.getOrElse(2) { 1f }
        // Camada 3D (tem gizmo): a pinça escala o volume inteiro (X, Y e a profundidade
        // efetiva) pela regra do motor, sem achatar nem esticar.
        threeD = d.kind in 8..10 || d.flags and com.aurea.aurea.engine.PodLayout.FLAG_THREE_D != 0
        kind0 = d.kind
        rot0 = d.rotation[2]
    }

    /** Mesmo fator para todos os eixos, com os limites definidos no motor. */
    private fun clampFactor(f: Float): Float {
        return if (threeD) com.aurea.aurea.engine.AureaEngine.clampPinchFactor3D(kind0, f, sx0, sy0, sz0)
        else com.aurea.aurea.engine.AureaEngine.clampPinchFactor(f, sx0, sy0, sz0, false)
    }

    /** [axis]: 0 = livre (trava sozinho pelo gesto), 1 = só X, 2 = só Y (seta). */
    fun startMove(d: LayerDetail, x: Float, y: Float, axis: Int = 0) {
        previewBasis = if (axis == 0) store.previewGestureBasis(d.id) else null
        // Tudo em px da composição (mundo); só no fim volta ao espaço do pai.
        moveDetail = d
        d.parentToComp(d.position[0], d.position[1], pt)
        pos0x = pt[0]
        pos0y = pt[1]
        downCx = m.cx(x)
        downCy = m.cy(y)
        axisLock = axis
        if (axis != 0) ui.grabbedHandle = axis - 1
        group.clear()
        engage()
    }

    /**
     * Mover em grupo: todas as [layers] andam o MESMO delta da composição,
     * cada uma no espaço do seu pai. O encaixe no centro usa o centro da
     * caixa que abraça o grupo inteiro.
     */
    fun startGroupMove(layers: List<LayerDetail>, x: Float, y: Float) {
        group.clear()
        group.addAll(layers)
        moveDetail = null
        val q = FloatArray(8)
        val sets = ArrayList<FloatArray>(layers.size)
        for (d in layers) if (LayerGeometry.corners(d, q)) sets.add(q.copyOf())
        val box = StageMath.unionBox(sets)
        groupCx0 = if (box != null) (box[0] + box[2]) / 2 else Float.NaN
        groupCy0 = if (box != null) (box[1] + box[3]) / 2 else Float.NaN
        downCx = m.cx(x)
        downCy = m.cy(y)
        axisLock = 0
        engage()
    }

    fun startPinch(d: LayerDetail, ax: Float, ay: Float, bx: Float, by: Float) {
        pinchPanActive = false
        keepTransform(d)
        previewBasis = if (threeD) store.previewGestureBasis(d.id) else null
        pinchCx = m.cx((ax + bx) * .5f); pinchCy = m.cy((ay + by) * .5f)
        pinchLayer = d.id
        focalPinch = stageFlowOn && !threeD && previewBasis == null
        if (focalPinch) {
            moveDetail = d
            d.parentToComp(d.position[0], d.position[1], pt)
            pos0x = pt[0]
            pos0y = pt[1]
        }
        pinchTracker.start(ax, ay, bx, by, snapTol * (16f / 6f))
        rotActive = false
        // Já parado num encaixe: fica preso sem tique até sair e voltar.
        rotSnap = StageMath.snapStep(rot0, StageMath.ROT_STEP, Float.NaN, StageMath.ROT_ENTER, StageMath.ROT_EXIT)
        scaleSnap = StageMath.snapTarget(abs(sx0), 1f, Float.NaN, StageMath.SCALE_ENTER, StageMath.SCALE_EXIT)
        engage()
    }

    fun step(mode: Int, x: Float, y: Float) {
        if (mode == MODE_MOVE) {
            previewBasis?.let { basis ->
                if (moveDetail?.id != store.primary || store.detail?.locked != false) return
                // 0.2.7 (pedido do dono: "só posição e pivô"): um dedo MOVE a
                // camada 3D no plano da vista, como no 2D. Antes um dedo girava
                // e só as setas X/Y/Z moviam — e elas agora são do editor de cena.
                begin("mover 3D")
                store.gizmoSetComponents(TrackProperty.POSITION_X,
                    com.aurea.aurea.engine.AureaEngine.previewGestureValue(basis, m.cx(x)-downCx, m.cy(y)-downCy, false))
                return
            }
            if (group.isNotEmpty()) moveGroup(x, y) else move(x, y)
        }
    }

    private fun moveGroup(x: Float, y: Float) {
        var dx = m.cx(x) - downCx
        var dy = m.cy(y) - downCy
        // O mesmo encaixe do mover de uma camada, no centro da caixa do grupo.
        val tol = if (m.fit > 0f) snapTol / m.fit else 0f
        var snapX = Float.NaN
        var snapY = Float.NaN
        if (!groupCx0.isNaN() && !stageFlowOn) {
            snapX = anchorSnap(groupCx0 + dx, m.compW / 2, tol)
            snapY = anchorSnap(groupCy0 + dy, m.compH / 2, tol)
            if (!snapX.isNaN()) dx = snapX - groupCx0
            if (!snapY.isNaN()) dy = snapY - groupCy0
        }
        if ((!snapX.isNaN() && snapX != ui.snapX) || (!snapY.isNaN() && snapY != ui.snapY)) {
            haptic.performHapticFeedback(HapticFeedbackType.TextHandleMove)
        }
        ui.snapX = snapX
        ui.snapY = snapY
        begin("mover")
        for (d in group) {
            StageMath.moveInParent(d.parentAffine, d.position[0], d.position[1], dx, dy, pt)
            store.setTransform2(TrackProperty.POSITION_X, pt[0], TrackProperty.POSITION_Y, pt[1], layer = d.id)
        }
    }

    private fun move(x: Float, y: Float) {
        val cx = m.cx(x)
        val cy = m.cy(y)
        // Absoluto desde o toque (nada acumula por evento) e LIVRE nos dois
        // eixos, como no app antigo: só as setas de eixo travam um lado.
        var nx = pos0x + (cx - downCx)
        var ny = pos0y + (cy - downCy)
        if (axisLock == 1) ny = pos0y
        if (axisLock == 2) nx = pos0x
        // Encaixe do app antigo: o PONTO DA CAMADA (a âncora, onde fica a
        // posição) no centro da composição, a poucos dp de tela. Um alvo só:
        // nada de ímãs nas bordas e nas outras camadas puxando o dedo.
        val tol = if (m.fit > 0f) snapTol / m.fit else 0f
        // UI v2: o arrasto na prévia é livre, sem ímã (lido no código e medido no AM 5.0.273).
        val free = stageFlowOn && axisLock == 0
        val snapX = if (axisLock != 2 && !free) anchorSnap(nx, m.compW / 2, tol) else Float.NaN
        val snapY = if (axisLock != 1 && !free) anchorSnap(ny, m.compH / 2, tol) else Float.NaN
        if (!snapX.isNaN()) nx = snapX
        if (!snapY.isNaN()) ny = snapY
        if ((!snapX.isNaN() && snapX != ui.snapX) || (!snapY.isNaN() && snapY != ui.snapY)) {
            haptic.performHapticFeedback(HapticFeedbackType.TextHandleMove)
        }
        ui.snapX = snapX
        ui.snapY = snapY
        begin("mover")
        val d = moveDetail
        if (d != null) {
            d.compToParent(nx, ny, pt)
            nx = pt[0]
            ny = pt[1]
        }
        store.setTransform2(TrackProperty.POSITION_X, nx, TrackProperty.POSITION_Y, ny)
    }

    fun pinch(ax: Float, ay: Float, bx: Float, by: Float) {
        if (store.primary != pinchLayer || store.detail?.locked != false) return
        previewBasis?.let { basis ->
            val dx = m.cx((ax+bx)*.5f)-pinchCx; val dy = m.cy((ay+by)*.5f)-pinchCy
            if (hypot(dx,dy) * m.fit > 3f) pinchPanActive = true
            if (pinchPanActive) {
                begin("pan 3D")
                store.gizmoSetComponents(TrackProperty.POSITION_X,
                    com.aurea.aurea.engine.AureaEngine.previewGestureValue(basis, dx, dy, false))
            }
        }
        if (!pinchTracker.update(ax, ay, bx, by, ::clampFactor)) return
        var f = pinchTracker.factor
        val deg = pinchTracker.degrees
        // Zona morta de 4°: sem ela toda pinça de escala entortava a camada.
        if (!focalPinch && !rotActive && abs(deg) > 4f) {
            rotActive = true
            rotOffset = 4f * sign(deg)
        }
        // Escala 100%: a escala X (em módulo) prende em 1 perto dele.
        val ref = abs(sx0)
        if (ref > 1e-4f && !focalPinch) {
            val s = StageMath.snapTarget(ref * f, 1f, scaleSnap, StageMath.SCALE_ENTER, StageMath.SCALE_EXIT)
            if (StageMath.snapEntered(scaleSnap, s)) haptic.performHapticFeedback(HapticFeedbackType.TextHandleMove)
            scaleSnap = s
            if (!s.isNaN()) f = clampFactor(1f / ref)
        }
        begin("pinça")
        // 3D: a profundidade efetiva acompanha (Z gravado é relativo a X no
        // conteúdo) — multiplicar Z aqui também esticava o volume (fator²).
        if (threeD) store.gizmoSetComponents(TrackProperty.SCALE_X,
            com.aurea.aurea.engine.AureaEngine.gestureScale3D(kind0, sx0, sy0, sz0, 3, f))
        else store.setTransform2(TrackProperty.SCALE_X, sx0 * f, TrackProperty.SCALE_Y, sy0 * f)
        if (focalPinch) {
            // O ponto sob os dedos fica sob os dedos: a camada cresce em torno do foco e
            // acompanha o deslocamento dele (como no Alight Motion).
            val nx = m.cx((ax + bx) * .5f) + (pos0x - pinchCx) * f
            val ny = m.cy((ay + by) * .5f) + (pos0y - pinchCy) * f
            val d = moveDetail
            if (d != null) {
                d.compToParent(nx, ny, pt)
                store.setTransform2(TrackProperty.POSITION_X, pt[0], TrackProperty.POSITION_Y, pt[1])
            }
        }
        if (rotActive) {
            // Giro: prende nos múltiplos de 45° (0, 45, 90…) com um tique.
            var r = rot0 + deg - rotOffset
            val s = StageMath.snapStep(r, StageMath.ROT_STEP, rotSnap, StageMath.ROT_ENTER, StageMath.ROT_EXIT)
            if (StageMath.snapEntered(rotSnap, s)) haptic.performHapticFeedback(HapticFeedbackType.TextHandleMove)
            rotSnap = s
            if (!s.isNaN()) r = s
            store.setTransform(TrackProperty.ROTATION_Z, r)
        }
    }
}

private fun wrapRad(a: Float): Float {
    var v = a
    val pi = Math.PI.toFloat()
    while (v > pi) v -= 2 * pi
    while (v < -pi) v += 2 * pi
    return v
}

/**
 * Encaixe do mover (app antigo): [pos] (px da composição) vira [centre] quando
 * está a menos de [tol]; senão NaN. Sem filtro de velocidade — o dedo que
 * passa pelo centro sente o encaixe, e sai dele puxando além da tolerância.
 */
internal fun anchorSnap(pos: Float, centre: Float, tol: Float): Float =
    if (tol > 0f && abs(pos - centre) < tol) centre else Float.NaN

/** Tolerância do encaixe no centro, em dp de tela (a do app antigo). */
private val STAGE_ANCHOR_SNAP = 6.dp

/** Seta de eixo sob o dedo (a mais próxima dentro do raio de toque), ou −1. */
private fun pickHandle(m: StageMapper, x: Float, y: Float, r: Float): Int {
    if (!m.handlesValid) return -1
    var best = -1
    var bestD = Float.MAX_VALUE
    for (i in 0 until 2) {
        val d = hypot(x - m.handles[i * 2], y - m.handles[i * 2 + 1])
        if (d <= r && d < bestD) {
            bestD = d
            best = i
        }
    }
    return best
}

/**
 * A camada de cima VISÍVEL no ponto (px da composição): fora áudio, oculta,
 * fora do tempo, sem tamanho e opacidade ≤ 1 %. Travada só entra como alvo de
 * arrasto (para avisar); o toque passa por ela.
 */
private fun hitLayer(store: EditorStore, cx: Float, cy: Float, slack: Float, includeLocked: Boolean, fallbackSlack: Float = -1f): Long? {
    // 18/12/2026: o motor percorre as camadas num lock só (Engine::hit_test_layers,
    // mesma regra daqui). Sem a função nativa, a conta antiga, camada por camada.
    store.hitTestStage(cx, cy, slack, fallbackSlack, includeLocked, ignoreOpacity = false, only = null)
        ?.let { return it.takeIf { id -> id != 0L } }
    return hitLayerEach(store, cx, cy, slack, includeLocked)
        ?: if (fallbackSlack >= 0f) hitLayerEach(store, cx, cy, fallbackSlack, includeLocked) else null
}

private fun hitLayerEach(store: EditorStore, cx: Float, cy: Float, slack: Float, includeLocked: Boolean): Long? {
    val t = store.playhead
    for (row in store.layers) {
        if (!row.visible || row.kind == LayerType.Audio.kind || !LayerGeometry.activeAt(row, t)) continue
        if (row.locked && !includeLocked) continue
        val d = store.queryDetail(row.id) ?: continue
        if (d.opacity <= 0.01f) continue
        if (LayerGeometry.contains(d, cx, cy, slack)) return row.id
    }
    return null
}


// =============================================================================
// Chip de resolução e HUD
// =============================================================================

/** HUD de desempenho (Fase 2, DEV): monoespaçado, canto sup-esq, semitransparente. */
@Composable
private fun PerfHud(store: EditorStore, modifier: Modifier) {
    if (!store.hudVisible) return
    val res = LocalContext.current.resources
    val perf = store.perf // Observe the sampling tick in RAW mode too.
    val text = if (store.rawPlayback) store.engineForStress.playbackReport() else hudText(res, perf, store.uiFps, store.appMemory)
    Box(
        modifier
            .clip(RoundedCornerShape(8.dp))
            .background(ShellColors.FloatingDark)
            .border(0.5.dp, AureaColors.Border, RoundedCornerShape(8.dp))
            .padding(horizontal = 10.dp, vertical = 6.dp),
    ) {
        Text(
            text,
            style = TextStyle(fontFamily = FontFamily.Monospace, fontSize = 10.sp, lineHeight = 14.sp, color = AureaColors.Accent),
        )
    }
}

/** Nome do nível térmico do motor (`ThermalState::Level`). */
private fun thermalName(res: Resources, level: Int) = res.getString(
    when (level) {
        0 -> R.string.sh_diag_thermal_normal
        1 -> R.string.sh_diag_thermal_warm
        2 -> R.string.sh_diag_thermal_serious
        3 -> R.string.sh_diag_thermal_critical
        4 -> R.string.sh_diag_thermal_emergency
        else -> R.string.sh_diag_thermal_unknown
    },
)

/**
 * Texto da HUD (Fase 8A, §3). Só aparece o que foi MEDIDO: GPU sem timestamp
 * sai "—", ritmo só depois de tocar, áudio só com a saída aberta, 3D e
 * partículas só com cena/emissor no quadro. Nada estimado para parecer bonito.
 * Uma linha = um recurso de formato; as siglas (fps, ms, MB, GPU) ficam latinas.
 */
private fun hudText(res: Resources, p: PerfStats, uiFps: Float, m: EditorStore.AppMemory): String {
    fun f1(v: Float) = String.format(Locale.ROOT, "%.1f", v)
    fun mb(b: Long) = (b / (1024 * 1024)).toString()
    fun gpu(v: Float) = if (p.gpuTimers) f1(v) else "—"
    fun rate(hits: Int, misses: Int): String {
        val total = hits + misses
        return if (total == 0) "—" else "${hits * 100 / total}% ($hits/$total)"
    }
    fun line(id: Int, vararg args: Any): String = res.getString(id, *args)
    val scale = if (p.renderScaleDen <= 1 && p.renderScaleNum <= 1) "1/1" else "${p.renderScaleNum}/${p.renderScaleDen}"
    return buildString {
        append(line(R.string.sh_diag_fps, f1(p.previewFps), f1(uiFps)))
        if (m.uiSlowFrames > 0) append(' ').append(line(R.string.sh_diag_ui_slow, m.uiSlowFrames, f1(m.uiWorstFrameMs)))
        append('\n')
        if (p.pacingSamples > 0) {
            append(line(R.string.sh_diag_pacing, f1(p.pacingP50Ms), f1(p.pacingP95Ms), f1(p.pacingP99Ms), f1(p.pacingStdMs), p.pacingSamples))
                .append('\n')
        }
        append(line(R.string.sh_diag_cpu, f1(p.cpuFrameMs), f1(p.cpuPrepareMs), f1(p.cpuRecordMs), gpu(p.gpuFrameMs), f1(p.frameBudgetMs)))
            .append('\n')
        append(line(R.string.sh_diag_decode, f1(p.decodeMs), gpu(p.colorConvMs), gpu(p.effectsMs))).append('\n')
        append(line(R.string.sh_diag_blur, gpu(p.blurMs), gpu(p.glowMs), gpu(p.compositeMs))).append('\n')
        append(line(R.string.sh_diag_output, gpu(p.outputMs), f1(p.presentMs), f1(p.acquireMs))).append('\n')
        append(line(R.string.sh_diag_dropped, p.droppedFrames, p.droppedRecent, f1(p.lastSeekMs))).append('\n')
        append(
            line(
                R.string.sh_diag_scale, scale, if (p.renderAuto) " auto" else "",
                p.previewWidth, p.previewHeight, thermalName(res, p.thermal),
            ),
        )
        if (p.heavyScale < 1f) append(' ').append(line(R.string.sh_diag_heavy, String.format(Locale.ROOT, "%.2f", p.heavyScale)))
        append('\n')
        append(line(R.string.sh_diag_cache, p.decodedCacheFrames, mb(p.decodedCacheBytes))).append('\n')
        if (p.flowCacheHits + p.flowCacheMisses + p.maskCacheHits + p.maskCacheMisses > 0) {
            append(line(R.string.sh_diag_hit_rate, rate(p.flowCacheHits, p.flowCacheMisses), rate(p.maskCacheHits, p.maskCacheMisses)))
                .append('\n')
        }
        append(line(R.string.sh_diag_ram, mb(p.ramBytes), p.memoryBudgetMB, mb(m.nativeHeapBytes), mb(m.javaHeapBytes))).append('\n')
        if (m.systemTotalBytes > 0) {
            append(line(R.string.sh_diag_system_free, mb(m.systemAvailBytes), mb(m.systemTotalBytes)))
            if (m.lowMemory) append(" · ").append(line(R.string.sh_diag_low_memory))
            append('\n')
        }
        append(line(R.string.sh_diag_gpu_memory, mb(p.gpuMemoryBytes), mb(p.gpuReservedBytes), p.gpuAllocations, mb(p.transientBytes)))
            .append('\n')
        append(line(R.string.sh_diag_passes, p.passesExecuted, p.passesCulled, p.drawCalls, p.layersRendered, p.activeEffects))
            .append('\n')
        if (p.draws3D > 0 || p.triangles3D > 0) {
            append(line(R.string.sh_diag_3d, p.draws3D, p.triangles3D, p.culled3D, mb(p.scene3dBytes))).append('\n')
        }
        if (p.particles > 0) append(line(R.string.sh_diag_particles, p.particles)).append('\n')
        if (p.audioOutputOpen) {
            append(line(R.string.sh_diag_audio, p.audioQueuedMs, p.audioOutputMs, p.audioUnderruns, p.audioMissingBlocks)).append('\n')
        }
        append(line(R.string.sh_diag_textures, p.physicalTextures, p.aliasedTextures, p.pipelinesTotal, p.pipelineCompilesLive))
            .append('\n')
        append(line(R.string.sh_diag_seeks, p.seeks, p.coalesced, p.staleFrames)).append('\n')
        append("decoder ").append(p.decoder.ifEmpty { "—" }).append(if (p.hardwareDecoder) " (HW)" else "")
            .append(if (p.zeroCopy) " · zero-copy" else "").append('\n')
        val gpuName = p.gpuName.ifEmpty { "—" }
        append(line(if (p.gpuTimers) R.string.sh_diag_gpu_timers else R.string.sh_diag_gpu_no_timestamp, gpuName))
    }
}

// =============================================================================
// Modo de máscara (roto): desenho do caminho e gestos
// =============================================================================

private val MaskEditColor = Color(0xFFFFD34D)
private val MaskOtherColor = Color(0xB3FFFFFF)

/** Painel de Máscara aberto com uma máscara escolhida: o palco edita o caminho. */
internal fun maskMode(store: EditorStore, ui: EditorUi): Boolean =
    ui.panel == com.aurea.aurea.editor.panels.EditorPanel.Mask && store.maskEdit != null && store.masks != null

/** Caminhos das máscaras da camada na tela; a editada com pontos e alças. */
private fun DrawScope.drawMasks(m: StageMapper, ms: EditorStore.MaskState, edit: Int?, sel: Int, drawing: Boolean) {
    fun sx(x: Float, y: Float) = m.sx(ms.toCompX(x, y))
    fun sy(x: Float, y: Float) = m.sy(ms.toCompY(x, y))
    val path = m.maskPath
    for (mask in ms.masks) {
        val n = mask.count
        if (n == 0) continue
        val p = mask.points
        val on = mask.id == edit
        if (mask.hidden && !on) continue   // lote M: máscara oculta (só o Aurea PC marca) some do palco
        path.reset()
        path.moveTo(sx(p[0], p[1]), sy(p[0], p[1]))
        val segs = if (mask.closed) n else n - 1
        for (i in 0 until segs) {
            val a = i * 6
            val b = ((i + 1) % n) * 6
            val c1x = p[a] + p[a + 4]
            val c1y = p[a + 1] + p[a + 5]
            val c2x = p[b] + p[b + 2]
            val c2y = p[b + 1] + p[b + 3]
            path.cubicTo(sx(c1x, c1y), sy(c1x, c1y), sx(c2x, c2y), sy(c2x, c2y), sx(p[b], p[b + 1]), sy(p[b], p[b + 1]))
        }
        if (mask.closed) path.close()
        drawPath(path, ShellColors.OutlineUnder, style = m.outlineUnder)
        drawPath(path, if (on) MaskEditColor else MaskOtherColor, style = if (on) m.outlineOver else m.batchOver)
        if (!on) continue
        // Pontos: quadrados (o 1º maior enquanto desenha: tocar nele fecha).
        val half = 4.5.dp.toPx()
        for (i in 0 until n) {
            val c = Offset(sx(p[i * 6], p[i * 6 + 1]), sy(p[i * 6], p[i * 6 + 1]))
            // After Effects: fora do desenho, o primeiro ponto do caminho fechado também aparece maior.
            val h = if (drawing && i == 0 && n >= 3) half * 1.6f else if (i == 0 && mask.closed && n >= 2) half * 1.4f else half
            drawRect(ShellColors.OutlineUnder, Offset(c.x - h - 1.5f, c.y - h - 1.5f), androidx.compose.ui.geometry.Size(2 * h + 3f, 2 * h + 3f))
            drawRect(if (i == sel) MaskEditColor else Color.White, Offset(c.x - h, c.y - h), androidx.compose.ui.geometry.Size(2 * h, 2 * h))
        }
        // Alças de bezier do ponto escolhido.
        if (sel in 0 until n) {
            val o = sel * 6
            val c = Offset(sx(p[o], p[o + 1]), sy(p[o], p[o + 1]))
            for (k in intArrayOf(2, 4)) {
                if (p[o + k] == 0f && p[o + k + 1] == 0f) continue
                val tx = p[o] + p[o + k]
                val ty = p[o + 1] + p[o + k + 1]
                val t = Offset(sx(tx, ty), sy(tx, ty))
                drawLine(ShellColors.OutlineUnder, c, t, 3f * density)
                drawLine(MaskEditColor, c, t, 1.5f * density)
                drawCircle(ShellColors.OutlineUnder, 5.25.dp.toPx(), t)
                drawCircle(MaskEditColor, 3.75.dp.toPx(), t)
            }
        }
    }
}

/**
 * Um gesto no modo de máscara. Alça do ponto escolhido > ponto > vazio.
 * Desenhando: tocar no vazio põe um ponto (arrastar puxa as alças dele,
 * simétricas); tocar no 1º ponto (com 3 ou mais) fecha. Arrastar um ponto o
 * move; arrastar uma alça curva (a oposta espelha). Um gesto = um passo de
 * desfazer (o 1º envio abre, os outros entram nele).
 */
private suspend fun androidx.compose.ui.input.pointer.AwaitPointerEventScope.maskGesture(
    store: EditorStore,
    m: StageMapper,
    ms: EditorStore.MaskState,
    editId: Int,
    down: androidx.compose.ui.input.pointer.PointerInputChange,
    slop: Float,
    reach: Float,
    haptic: HapticFeedback,
) {
    val mask = ms.find(editId) ?: return
    val n = mask.count
    var cur = mask.points.copyOf()
    val closed = mask.closed
    fun scrX(x: Float, y: Float) = m.sx(ms.toCompX(x, y))
    fun scrY(x: Float, y: Float) = m.sy(ms.toCompY(x, y))
    val dx = down.position.x
    val dy = down.position.y
    // 1 ponto, 2 alça de entrada, 3 alça de saída.
    var hitKind = 0
    var hitIdx = -1
    var best = reach
    val sel = store.maskPoint
    if (sel in 0 until n) {
        val o = sel * 6
        for ((kind, k) in listOf(2 to 2, 3 to 4)) {
            if (cur[o + k] == 0f && cur[o + k + 1] == 0f) continue
            val tx = cur[o] + cur[o + k]
            val ty = cur[o + 1] + cur[o + k + 1]
            val d = hypot(scrX(tx, ty) - dx, scrY(tx, ty) - dy)
            if (d < best) { best = d; hitKind = kind; hitIdx = sel }
        }
    }
    if (hitKind == 0) {
        for (i in 0 until n) {
            val d = hypot(scrX(cur[i * 6], cur[i * 6 + 1]) - dx, scrY(cur[i * 6], cur[i * 6 + 1]) - dy)
            if (d < best) { best = d; hitKind = 1; hitIdx = i }
        }
    }
    var undo = true
    var created = -1
    if (hitKind == 0 && store.maskDrawing) {
        val lp = ms.toLayer(m.cx(dx), m.cy(dy)) ?: return
        cur = cur.copyOf(cur.size + 6)
        cur[n * 6] = lp[0]
        cur[n * 6 + 1] = lp[1]
        created = n
        store.setMaskPoints(editId, cur, false, true)
        undo = false
        store.maskPoint = created
        haptic.performHapticFeedback(HapticFeedbackType.TextHandleMove)
    }
    var moved = false
    do {
        val e = awaitPointerEvent()
        val c = e.changes.firstOrNull { it.id == down.id } ?: break
        c.consume()
        if (!moved && hypot(c.position.x - dx, c.position.y - dy) > slop) moved = true
        if (!moved || (hitKind == 0 && created < 0)) continue
        val lp = ms.toLayer(m.cx(c.position.x), m.cy(c.position.y)) ?: continue
        val i = if (created >= 0) created else hitIdx
        val o = i * 6
        when {
            created >= 0 || hitKind == 3 -> {
                val ox = lp[0] - cur[o]
                val oy = lp[1] - cur[o + 1]
                cur[o + 4] = ox; cur[o + 5] = oy
                cur[o + 2] = -ox; cur[o + 3] = -oy
            }
            hitKind == 2 -> {
                val ix = lp[0] - cur[o]
                val iy = lp[1] - cur[o + 1]
                cur[o + 2] = ix; cur[o + 3] = iy
                cur[o + 4] = -ix; cur[o + 5] = -iy
            }
            hitKind == 1 -> {
                cur[o] = lp[0]
                cur[o + 1] = lp[1]
            }
        }
        store.setMaskPoints(editId, cur, if (created >= 0) false else closed, undo)
        undo = false
    } while (c.pressed)
    if (!moved) {
        when {
            hitKind == 1 && store.maskDrawing && hitIdx == 0 && n >= 3 -> store.closeMaskPath()
            hitKind == 1 -> store.maskPoint = hitIdx
            hitKind == 0 && !store.maskDrawing -> store.maskPoint = -1
        }
    }
    store.maskGestureEnd()
}

@Composable
private fun CameraTrackerStage(store: EditorStore, mapper: StageMapper) {
    val source = store.primary
    val targetMode = store.cameraTargetMode
    val points = remember(source, targetMode) { mutableStateListOf<Offset>() }
    val path = remember { Path() }
    val hint = stringResource(if (targetMode) R.string.cam_drag_surface_toggle else R.string.cam_tap_hint)
    Spacer(Modifier.fillMaxSize().testTag("tracker.camera.stage")
        .semantics { contentDescription = hint }
        .pointerInput(store, source) {
            detectTapGestures(
                onTap = { point ->
                    if (mapper.valid) store.selectCameraPoint(mapper.cx(point.x), mapper.cy(point.y), 24.dp.toPx() / mapper.fit)
                },
                onLongPress = { point ->
                    if (mapper.valid && store.cameraSelectedCount == 0) {
                        store.selectCameraPoint(mapper.cx(point.x), mapper.cy(point.y), 24.dp.toPx() / mapper.fit)
                    }
                    store.cameraContextMenu = true
                },
            )
        }
        .pointerInput(store, source, targetMode) {
            var frame = -1L
            var lastTargetUpdate = -1L
            var target = Offset.Unspecified
            val spacing = 2.dp.toPx()
            fun compPoint(point: Offset) = Offset(mapper.cx(point.x), mapper.cy(point.y))
            detectDragGestures(
                onDragStart = { point ->
                    points.clear()
                    frame = -1
                    if (mapper.valid && source != null) {
                        store.pause()
                        frame = store.playhead.toLong()
                        if (targetMode) {
                            target = compPoint(point)
                            lastTargetUpdate = -1
                            store.moveCameraTarget(target.x, target.y)
                        } else {
                            points.add(compPoint(point))
                        }
                    }
                },
                onDragEnd = {
                    if (targetMode && frame >= 0 && frame == store.playhead.toLong() && source == store.primary) {
                        store.moveCameraTarget(target.x, target.y)
                    } else if (!targetMode && points.size >= 3) {
                        val xy = FloatArray(points.size * 2) { i -> if (i % 2 == 0) points[i / 2].x else points[i / 2].y }
                        store.selectCameraPolygon(source, frame, xy)
                    }
                    points.clear()
                },
                onDragCancel = { points.clear() },
                onDrag = { change, _ ->
                    change.consume()
                    if (!mapper.valid || frame < 0 || frame != store.playhead.toLong() || source != store.primary) return@detectDragGestures
                    val point = compPoint(change.position)
                    if (targetMode) {
                        target = point
                        if (change.uptimeMillis - lastTargetUpdate >= 40L) {
                            store.moveCameraTarget(point.x, point.y)
                            lastTargetUpdate = change.uptimeMillis
                        }
                    } else if ((point - points.last()).getDistanceSquared() * mapper.fit * mapper.fit >= spacing * spacing) {
                        // Keep the full gesture, including very long strokes, within the engine's vertex budget.
                        if (points.size == 512) for (i in points.lastIndex - 1 downTo 1 step 2) points.removeAt(i)
                        points.add(point)
                    }
                },
            )
        }
        .drawBehind {
            if (points.size < 2 || !mapper.valid) return@drawBehind
            path.reset()
            path.moveTo(mapper.sx(points[0].x), mapper.sy(points[0].y))
            for (i in 1 until points.size) path.lineTo(mapper.sx(points[i].x), mapper.sy(points[i].y))
            if (points.size > 2) {
                path.close()
                drawPath(path, AureaColors.Accent.copy(alpha = .14f))
            }
            drawPath(path, Color.Black.copy(alpha = .65f), style = Stroke(3.5.dp.toPx(), join = StrokeJoin.Round))
            drawPath(path, AureaColors.Accent, style = Stroke(1.8.dp.toPx(), join = StrokeJoin.Round))
        })
}

@Composable
private fun CameraTrackFollower(store: EditorStore) {
    androidx.compose.runtime.LaunchedEffect(store.playhead, store.cameraTrack, store.primary) { store.refreshCameraFeatures(true) }
}

/**
 * 1.1.1 Motion Sculpt: o primeiro movimento além do [slop] começa a gravação
 * (o tempo corre de verdade); cada movimento é uma amostra; soltar — ou o
 * trecho acabar — fecha. O dedo pode pousar em qualquer lugar do palco: vale
 * o deslocamento, não o ponto.
 */
private suspend fun AwaitPointerEventScope.sculptGesture(store: EditorStore, m: StageMapper, down: PointerInputChange, slop: Float) {
    down.consume()
    var started = false
    var lastEventTime = down.uptimeMillis
    val spatialCamera = store.sculpt?.spatialCamera == true
    try {
        while (true) {
            val e = awaitPointerEvent()
            lastEventTime = e.changes.maxOfOrNull { it.uptimeMillis } ?: lastEventTime
            if (spatialCamera && e.changes.count { it.pressed } >= 2) {
                if (started) store.sculptFinish(lastEventTime)
                started = false
                scenePinchGesture(store, m, e)
                return
            }
            val ch = e.changes.firstOrNull { it.id == down.id } ?: break
            ch.consume()
            if (!ch.pressed) break
            if (!started) {
                if (hypot(ch.position.x - down.position.x, ch.position.y - down.position.y) < slop) continue
                started = store.sculptBegin(m.cx(down.position.x), m.cy(down.position.y), down.uptimeMillis)
                if (!started) break
            }
            store.sculptMove(m.cx(ch.position.x), m.cy(ch.position.y), ch.uptimeMillis)
            if (store.sculpt?.phase != EditorStore.SculptPhase.Recording) break
        }
    } finally {
        if (started) store.sculptFinish(lastEventTime)
    }
}

private val CAMERA_SCULPT_DRAW_PHASES = setOf(
    EditorStore.SculptPhase.Ready, EditorStore.SculptPhase.Recording, EditorStore.SculptPhase.Review,
)

/** Câmera e trajetória re-projetadas pelo motor conforme a vista da Scene 3D se move. */
private fun DrawScope.drawCameraSculpt(store: EditorStore, m: StageMapper, s: EditorStore.SculptState) {
    store.sceneViewTick
    store.playhead
    s.elapsed
    val written = store.projectCameraSculpt(s)
    if (written < 5) return
    val overlay = s.cameraOverlay
    fun point(index: Int): Offset? {
        val x = overlay[index]
        val y = overlay[index + 1]
        return if (x.isFinite() && y.isFinite()) Offset(m.sx(x), m.sy(y)) else null
    }
    val path = Path()
    var connected = false
    var start: Offset? = null
    for (i in 5 until written - 1 step 2) {
        val p = point(i)
        if (p == null) {
            connected = false
        } else {
            if (start == null) start = p
            if (connected) path.lineTo(p.x, p.y) else path.moveTo(p.x, p.y)
            connected = true
        }
    }
    val accent = AureaColors.Accent
    val shadow = Color.Black.copy(alpha = .8f)
    drawPath(path, shadow, style = Stroke(5.dp.toPx(), cap = StrokeCap.Round, join = StrokeJoin.Round))
    drawPath(path, accent, style = Stroke(2.5.dp.toPx(), cap = StrokeCap.Round, join = StrokeJoin.Round))
    start?.let { drawCircle(accent, 4.dp.toPx(), it); drawCircle(Color.White, 2.dp.toPx(), it) }

    val ink = Color(0xFFFFCC55)
    val camera = point(1)
    val aim = point(3)
    if (aim != null) {
        if (camera != null) drawLine(ink.copy(alpha = .62f), camera, aim, strokeWidth = 1.5.dp.toPx())
        drawCircle(shadow, 6.dp.toPx(), aim)
        drawCircle(ink, 4.dp.toPx(), aim, style = Stroke(1.5.dp.toPx()))
    }
    if (camera != null) {
        drawCircle(shadow, 11.dp.toPx(), camera)
        val u = 1.dp.toPx()
        drawRect(ink, camera - Offset(6 * u, 4 * u), Size(8 * u, 8 * u))
        val lens = Path().apply {
            moveTo(camera.x + 3 * u, camera.y - 2 * u)
            lineTo(camera.x + 7 * u, camera.y - 4 * u)
            lineTo(camera.x + 7 * u, camera.y + 4 * u)
            lineTo(camera.x + 3 * u, camera.y + 2 * u)
            close()
        }
        drawPath(lens, ink)
    }
}

/** O desenho do Motion Sculpt sobre o palco. */
private fun DrawScope.drawSculpt(store: EditorStore, m: StageMapper, s: EditorStore.SculptState) {
    val accent = AureaColors.Accent
    val shadow = Color.Black.copy(alpha = .5f)
    val width = 3.dp.toPx()
    fun polyline(points: FloatArray, color: Color, w: Float) {
        if (points.size < 4) return
        val p = Path()
        p.moveTo(m.sx(points[0]), m.sy(points[1]))
        var i = 2
        while (i + 1 < points.size) { p.lineTo(m.sx(points[i]), m.sy(points[i + 1])); i += 2 }
        drawPath(p, shadow, style = Stroke(w + 2.5f, cap = StrokeCap.Round, join = StrokeJoin.Round))
        drawPath(p, color, style = Stroke(w, cap = StrokeCap.Round, join = StrokeJoin.Round))
    }
    when (s.phase) {
        EditorStore.SculptPhase.Ready, EditorStore.SculptPhase.Recording -> {
            // O contorno da camada acompanha o dedo (a camada em si anda quando os keys entram).
            val d = if (s.camera) null else store.queryDetail(s.layer)
            if (d != null && toScreenCorners(d, m, m.scratch)) {
                val dx = m.sx(s.dragX) - m.sx(0f)
                val dy = m.sy(s.dragY) - m.sy(0f)
                for (i in 0 until 4) { m.scratch[i * 2] += dx; m.scratch[i * 2 + 1] += dy }
                outline(m, m.scratch, m.outlineUnder, m.outlineOver, accent)
            }
            polyline(s.trail, accent.copy(alpha = .9f), width)
        }
        EditorStore.SculptPhase.Review -> {
            polyline(s.path, accent.copy(alpha = .75f), 2.dp.toPx())
            val r = 5.dp.toPx()
            var i = 0
            while (i + 1 < s.keys.size) {
                val c = Offset(m.sx(s.keys[i]), m.sy(s.keys[i + 1]))
                drawCircle(shadow, r + 1.5f, c)
                drawCircle(Color.White, r, c)
                drawCircle(accent, r - 2f, c)
                i += 2
            }
        }
        EditorStore.SculptPhase.Setup, EditorStore.SculptPhase.Choose -> Unit
    }
}

/**
 * Lote K (AE): Motion Sketch. O dedo que pousa no palco com a camada escolhida
 * começa a captura (a prévia toca); cada movimento é uma amostra (quadro,
 * x, y) na composição; soltar para a prévia e grava os keys de posição.
 * Sem camada escolhida, nada acontece.
 */
private suspend fun AwaitPointerEventScope.motionSketchGesture(store: EditorStore, m: StageMapper, down: PointerInputChange, slop: Float) {
    val layer = store.primary ?: return
    down.consume()
    var started = false
    try {
        while (true) {
            val e = awaitPointerEvent()
            val ch = e.changes.firstOrNull { it.id == down.id } ?: break
            ch.consume()
            if (!ch.pressed) break
            if (!started) {
                if (hypot(ch.position.x - down.position.x, ch.position.y - down.position.y) < slop) continue
                started = store.motionSketchBegin(layer, m.cx(down.position.x), m.cy(down.position.y))
                if (!started) break
            }
            store.motionSketchSample(m.cx(ch.position.x), m.cy(ch.position.y))
        }
    } finally {
        if (started) store.motionSketchEnd()
    }
}
