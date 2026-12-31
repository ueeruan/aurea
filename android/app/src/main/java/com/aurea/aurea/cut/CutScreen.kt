package com.aurea.aurea.cut

import androidx.compose.foundation.background
import androidx.compose.foundation.gestures.detectHorizontalDragGestures
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.Spacer
import androidx.compose.foundation.layout.WindowInsets
import androidx.compose.foundation.layout.consumeWindowInsets
import androidx.compose.foundation.layout.fillMaxHeight
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.height
import androidx.compose.foundation.layout.heightIn
import androidx.compose.foundation.layout.imePadding
import androidx.compose.foundation.layout.navigationBars
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.width
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.derivedStateOf
import androidx.compose.runtime.getValue
import androidx.compose.runtime.remember
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.clip
import androidx.compose.ui.draw.drawBehind
import androidx.compose.ui.geometry.CornerRadius
import androidx.compose.ui.geometry.Offset
import androidx.compose.ui.geometry.Size
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.input.pointer.pointerInput
import androidx.compose.ui.platform.testTag
import androidx.compose.ui.res.stringResource
import androidx.compose.ui.semantics.contentDescription
import androidx.compose.ui.semantics.semantics
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.text.style.TextOverflow
import androidx.compose.ui.unit.dp
import com.aurea.aurea.R
import com.aurea.aurea.engine.TrackProperty
import com.aurea.aurea.state.EditorStore
import com.aurea.aurea.ui.theme.AureaColors
import com.aurea.aurea.ui.theme.AureaType
import com.aurea.aurea.ui.theme.LayerType
import com.aurea.aurea.ui.theme.tocavel
import kotlin.math.max
import kotlin.math.min

// =============================================================================
//  AUREACUT · a tela. Prévia em cima, transporte, linha do tempo e a barra de
//  ferramentas embaixo. Um painel ocupa o lugar da linha do tempo; deitado ou
//  no tablet ele fica ao lado da prévia e a linha do tempo não some.
// =============================================================================

@Composable
internal fun AureaCutEditor(store: EditorStore, state: CutState, w: Float, h: Float, onExport: () -> Unit) {
    LaunchedEffect(store) { store.loadCutPreferences() }
    val board by remember(store) { derivedStateOf { CutModel.board(store.layers.filter { !it.cutAdjustment }.map(CutModel::of)) } }
    // Desfazer pode levar embora o clipe de um painel aberto.
    LaunchedEffect(store.primary, state.panel) {
        if (state.panel?.needsClip == true && store.primary == null) state.closeAll()
    }
    // Depois do último quadro a prévia fica preta: o cabeçote volta para ele quando o vídeo encurta.
    LaunchedEffect(board.end, store.playing) { if (!store.playing && board.end > 0 && store.playhead >= board.end) store.seek(board.end - 1) }
    // Celular deitado: não há altura para empilhar, então a edição vai para o lado da prévia.
    val low = w > h && h < 520f
    val wide = w >= 700f && w > h && !low
    val full = state.fullscreen
    Column(Modifier.fillMaxSize().background(AureaColors.EditorCanvas).consumeWindowInsets(WindowInsets.navigationBars).imePadding().testTag("aureacut")) {
        if (!full) CutTopBar(store, state, onExport)
        val timeline: @Composable (Modifier) -> Unit = { modifier ->
            CutTimeline(store, state, board, modifier,
                onAddMedia = { state.open(CutPanel.Media(overlay = false)) },
                onHint = { if (it == CutLaneKind.Audio) state.open(CutPanel.Audio) else newText(store, state) },
                onSeam = { seam -> store.clearSelection(); state.open(CutPanel.Transition(seam.outgoing, seam.incoming)) },
                onTap = { leaveForSelection(store, state) })
        }
        // A prévia fica sempre neste lugar da árvore: a superfície que muda de pai guarda o tamanho velho e distorce.
        Row(Modifier.weight(1f).fillMaxWidth()) {
            Column(Modifier.weight(1f).fillMaxHeight()) {
                CutStage(store, state, board, Modifier.weight(1f).fillMaxWidth()) { state.open(CutPanel.Text(0)) }
                if (!full) CutTransport(store, state, board)
            }
            if (wide && !full && state.panel != null) Box(Modifier.width(min(400f, w * .42f).dp)) { CutPanelHost(store, state, board) }
            if (low && !full) Column(Modifier.width((w * .54f).dp).fillMaxHeight()) {
                if (state.panel != null) Box(Modifier.weight(1f).fillMaxWidth()) { CutPanelHost(store, state, board) }
                else {
                    timeline(Modifier.weight(1f).fillMaxWidth())
                    CutDock(store, state, board)
                }
            }
        }
        if (full) CutFullscreenBar(store, state, board)
        else if (wide) {
            timeline(Modifier.fillMaxWidth().height(max(170f, h * .32f).dp))
            CutDock(store, state, board)
        } else if (!low) {
            val lower = (h * .40f).coerceIn(236f, 420f)
            when (val panel = state.panel) {
                null -> {
                    timeline(Modifier.fillMaxWidth().height((lower - 64f).dp))
                    CutDock(store, state, board)
                }
                // Digitando, o teclado já ocupa a metade de baixo: o painel fica só com o campo e as abas.
                is CutPanel.Text -> if (panel.tab == 0) Box(Modifier.fillMaxWidth().height(172.dp)) { CutPanelHost(store, state, board) }
                    else Box(Modifier.fillMaxWidth().height(lower.dp)) { CutPanelHost(store, state, board) }
                is CutPanel.Media -> Box(Modifier.fillMaxWidth().height((h * .58f).dp)) { CutPanelHost(store, state, board) }
                else -> Box(Modifier.fillMaxWidth().height(lower.dp)) { CutPanelHost(store, state, board) }
            }
        }
    }
}

/** Painéis do clipe escolhido: sem ele não há o que mostrar. */
private val CutPanel.needsClip: Boolean get() = when (this) {
    is CutPanel.Media -> replace != null
    is CutPanel.Text, CutPanel.Speed, CutPanel.Volume, CutPanel.Animation, CutPanel.Mask, CutPanel.Transform, CutPanel.Blend, CutPanel.ShapeColor, is CutPanel.EffectControls -> true
    is CutPanel.Effects -> clip
    is CutPanel.Filters -> clip
    is CutPanel.Adjust -> clip
    else -> false
}

/** Texto novo no cabeçote, já com o teclado aberto. */
internal fun newText(store: EditorStore, state: CutState) {
    if (store.cutCreate { store.addText(openEditor = false) } >= 0) state.open(CutPanel.Text(0))
}

@Composable
private fun CutTopBar(store: EditorStore, state: CutState, onExport: () -> Unit) {
    Row(Modifier.fillMaxWidth().height(48.dp).padding(horizontal = 4.dp), verticalAlignment = Alignment.CenterVertically) {
        CutIconButton(CutIcon.Close, stringResource(R.string.ac_close_project), "cut.close") { store.closeProject() }
        val project = stringResource(R.string.ac_project)
        Row(Modifier.weight(1f).heightIn(min = 44.dp).testTag("cut.title").semantics { contentDescription = "$project ${store.project.title}" }
            .tocavel(shrink = 1f) { store.pause(); state.open(CutPanel.Project) }.padding(horizontal = 6.dp), verticalAlignment = Alignment.CenterVertically) {
            Text(store.project.title, style = AureaType.of(15f, FontWeight.W600), maxLines = 1, overflow = TextOverflow.Ellipsis, modifier = Modifier.weight(1f, fill = false))
            CutGlyph(CutIcon.Down, AureaColors.Muted, 16.dp, Modifier.padding(start = 4.dp))
        }
        val height = min(store.project.width, store.project.height)
        Box(Modifier.heightIn(min = 32.dp).clip(RoundedCornerShape(8.dp)).background(AureaColors.Chip).testTag("cut.quality").tocavel { store.pause(); state.open(CutPanel.Project) }
            .padding(horizontal = 10.dp, vertical = 7.dp)) { Text(if (height >= 2160) "4K" else "${height}p", style = AureaType.of(12.5f, FontWeight.W600)) }
        Spacer(Modifier.width(8.dp))
        val export = stringResource(R.string.ac_export)
        Box(Modifier.heightIn(min = 34.dp).clip(RoundedCornerShape(9.dp)).background(AureaColors.Accent).semantics { contentDescription = export }.testTag("cut.export")
            .tocavel { store.pause(); onExport() }.padding(horizontal = 14.dp, vertical = 8.dp)) { Text(export, style = AureaType.of(13.5f, FontWeight.W600, color = AureaColors.OnAccent), maxLines = 1) }
        Spacer(Modifier.width(8.dp))
    }
}

private val clipKeys = intArrayOf(TrackProperty.POSITION_X, TrackProperty.POSITION_Y, TrackProperty.SCALE_X, TrackProperty.SCALE_Y, TrackProperty.ROTATION_Z, TrackProperty.OPACITY)

@Composable
private fun CutTransport(store: EditorStore, state: CutState, board: CutBoard) {
    val fps = store.project.fps.takeIf { it > 0f } ?: 30f
    Row(Modifier.fillMaxWidth().height(44.dp).padding(horizontal = 6.dp), verticalAlignment = Alignment.CenterVertically) {
        Row(Modifier.weight(1f).padding(start = 8.dp).testTag("cut.time"), verticalAlignment = Alignment.CenterVertically) {
            Text(CutModel.clock(store.playhead, fps), style = AureaType.of(12f, FontWeight.W600))
            Text(" / " + CutModel.clock(board.end, fps), style = AureaType.of(12f, color = AureaColors.Subtle), maxLines = 1)
        }
        CutIconButton(if (store.playing) CutIcon.Pause else CutIcon.Play, stringResource(if (store.playing) R.string.ac_pause else R.string.ac_play), "cut.play", glyph = 26.dp) { play(store, board) }
        Row(Modifier.weight(1f), horizontalArrangement = Arrangement.End, verticalAlignment = Alignment.CenterVertically) {
            val clip = board.find(store.primary)
            val sound = clip?.kind == LayerType.Audio.kind
            if (clip != null && !clip.adjustment && clip.has(store.playhead) && clip.row?.locked != true) {
                val d = store.detail
                val here = d != null && if (sound) d.hasKeyAtPlayhead(TrackProperty.AUDIO_VOLUME) else clipKeys.any(d::hasKeyAtPlayhead)
                CutIconButton(if (here) CutIcon.KeyFull else CutIcon.Key, stringResource(if (here) R.string.ac_key_remove else R.string.ac_key_add), "cut.key",
                    tint = if (here) AureaColors.Accent else AureaColors.Text, size = 40.dp) {
                    store.pause()
                    if (sound) store.toggleVolumeKeyframe() else store.toggleTransformKeyframe(clipKeys)
                }
            }
            CutIconButton(CutIcon.Undo, stringResource(R.string.ac_undo), "cut.undo", enabled = store.project.canUndo, size = 40.dp) { store.undo() }
            CutIconButton(CutIcon.Redo, stringResource(R.string.ac_redo), "cut.redo", enabled = store.project.canRedo, size = 40.dp) { store.redo() }
            CutIconButton(CutIcon.Full, stringResource(R.string.ac_fullscreen), "cut.full", size = 40.dp) { state.fullscreen = true }
        }
    }
}

/** No fim do vídeo, tocar recomeça. */
private fun play(store: EditorStore, board: CutBoard) {
    if (!store.playing && board.end > 0 && store.playhead >= board.end - 1) store.seek(0)
    store.togglePlayback()
}

@Composable
private fun CutFullscreenBar(store: EditorStore, state: CutState, board: CutBoard) {
    val fps = store.project.fps.takeIf { it > 0f } ?: 30f
    val label = stringResource(R.string.ac_position)
    Row(Modifier.fillMaxWidth().height(56.dp).padding(horizontal = 6.dp), verticalAlignment = Alignment.CenterVertically) {
        CutIconButton(if (store.playing) CutIcon.Pause else CutIcon.Play, stringResource(if (store.playing) R.string.ac_pause else R.string.ac_play), "cut.play", glyph = 26.dp) { play(store, board) }
        Text(CutModel.clock(store.playhead, fps), style = AureaType.of(12f))
        Box(Modifier.weight(1f).height(44.dp).padding(horizontal = 12.dp).semantics { contentDescription = label }.testTag("cut.full.seek")
            .pointerInput(board.end) {
                var frame = 0f
                fun at(x: Float) = (x / size.width).coerceIn(0f, 1f) * board.end
                detectHorizontalDragGestures(
                    onDragStart = { store.pause(); frame = at(it.x); store.scrubStart(frame.toInt()) },
                    onDragEnd = { store.scrubEnd() }, onDragCancel = { store.scrubEnd() },
                ) { change, _ -> change.consume(); store.scrubTo(at(change.position.x).toInt()) }
            }
            .drawBehind {
                val y = size.height / 2
                val k = if (board.end > 0) (store.playhead.toFloat() / board.end).coerceIn(0f, 1f) else 0f
                val r = CornerRadius(2.dp.toPx())
                drawRoundRect(AureaColors.ChipHigh, Offset(0f, y - 1.5.dp.toPx()), Size(size.width, 3.dp.toPx()), r)
                drawRoundRect(AureaColors.Accent, Offset(0f, y - 1.5.dp.toPx()), Size(size.width * k, 3.dp.toPx()), r)
                drawCircle(Color.White, 6.dp.toPx(), Offset(size.width * k, y))
            })
        Text(CutModel.clock(board.end, fps), style = AureaType.of(12f, color = AureaColors.Muted))
        CutIconButton(CutIcon.Shrink, stringResource(R.string.ac_fullscreen_exit), "cut.full.exit") { state.fullscreen = false }
    }
}
