package com.aurea.aurea.cut

import androidx.annotation.StringRes
import androidx.compose.foundation.background
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.fillMaxHeight
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.height
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.width
import androidx.compose.foundation.layout.widthIn
import androidx.compose.foundation.layout.IntrinsicSize
import androidx.compose.foundation.lazy.LazyRow
import androidx.compose.foundation.lazy.items
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.clip
import androidx.compose.ui.platform.testTag
import androidx.compose.ui.res.stringResource
import androidx.compose.ui.semantics.semantics
import androidx.compose.ui.text.style.TextAlign
import androidx.compose.ui.text.style.TextOverflow
import androidx.compose.ui.unit.dp
import com.aurea.aurea.R
import com.aurea.aurea.editor.panels.Grade
import com.aurea.aurea.editor.panels.effectTypeId
import com.aurea.aurea.state.EditorStore
import com.aurea.aurea.state.UI_MODE_COMPOSITION
import com.aurea.aurea.ui.theme.AureaColors
import com.aurea.aurea.ui.theme.AureaType
import com.aurea.aurea.ui.theme.LayerType
import com.aurea.aurea.ui.theme.tocavel

// =============================================================================
//  AUREACUT · a barra de ferramentas. Sem nada escolhido ela cria; com um clipe
//  escolhido ela mostra só o que serve para aquele tipo de clipe.
// =============================================================================

internal class CutTool(val icon: CutIcon, @StringRes val label: Int, val tag: String, val on: Boolean = false, val enabled: Boolean = true, val run: () -> Unit)

@Composable
internal fun CutDock(store: EditorStore, state: CutState, board: CutBoard) {
    val clip = board.find(store.primary)
    val tools = if (clip == null) rootTools(store, state, board) else clipTools(store, state, board, clip)
    val list = state.dock
    // Fechar um painel volta à ferramenta de onde ele saiu; outro clipe recomeça a barra.
    LaunchedEffect(clip?.id) { if (state.dockOf != clip?.id) { state.dockOf = clip?.id; list.scrollToItem(0) } }
    Row(Modifier.fillMaxWidth().height(64.dp).background(AureaColors.EditorPanel).testTag("cut.dock"), verticalAlignment = Alignment.CenterVertically) {
        if (clip != null) Box(Modifier.padding(start = 6.dp).width(32.dp).height(50.dp).clip(RoundedCornerShape(9.dp)).background(AureaColors.Chip), contentAlignment = Alignment.Center) {
            CutIconButton(CutIcon.Back, stringResource(R.string.ac_back), "cut.dock.back", size = 32.dp, glyph = 18.dp) { store.clearSelection() }
        }
        LazyRow(Modifier.weight(1f).fillMaxHeight(), state = list, contentPadding = androidx.compose.foundation.layout.PaddingValues(horizontal = 4.dp), verticalAlignment = Alignment.CenterVertically) {
            items(tools, key = { it.tag }) { tool -> CutToolButton(tool) }
        }
    }
}

@Composable
private fun CutToolButton(tool: CutTool) {
    val ink = when { !tool.enabled -> AureaColors.Disabled; tool.on -> AureaColors.Accent; else -> AureaColors.Text }
    // A palavra mais comprida manda na largura: nenhuma quebra no meio.
    Column(Modifier.widthIn(min = 66.dp).width(IntrinsicSize.Min).fillMaxHeight().testTag("cut.tool.${tool.tag}").semantics(mergeDescendants = true) {}.tocavel(enabled = tool.enabled, onClick = tool.run),
        horizontalAlignment = Alignment.CenterHorizontally, verticalArrangement = Arrangement.Center) {
        CutGlyph(tool.icon, ink, 23.dp)
        Text(stringResource(tool.label), style = AureaType.of(10.5f, color = ink, lineHeight = 1.1f), maxLines = 2, overflow = TextOverflow.Ellipsis, textAlign = TextAlign.Center,
            modifier = Modifier.padding(top = 4.dp, start = 2.dp, end = 2.dp))
    }
}

private fun rootTools(store: EditorStore, state: CutState, board: CutBoard): List<CutTool> {
    fun open(panel: CutPanel) { store.pause(); state.open(panel) }
    val under = board.mainAt(store.playhead)
    return listOf(
        CutTool(CutIcon.Scissors, R.string.ac_tool_edit, "edit", enabled = under != null) {
            under?.let { if (!it.has(store.playhead)) store.seek(it.end - 1); store.select(it.id, openOptions = false) }
        },
        CutTool(CutIcon.Music, R.string.ac_tool_audio, "audio") { open(CutPanel.Audio) },
        CutTool(CutIcon.Text, R.string.ac_tool_text, "text") { newText(store, state) },
        CutTool(CutIcon.Sticker, R.string.ac_tool_stickers, "stickers") { open(CutPanel.Stickers) },
        CutTool(CutIcon.Overlay, R.string.ac_tool_overlay, "overlay") { open(CutPanel.Media(overlay = true)) },
        CutTool(CutIcon.Effects, R.string.ac_tool_effects, "effects") { open(CutPanel.Effects(clip = false)) },
        CutTool(CutIcon.Captions, R.string.ac_tool_captions, "captions") { open(CutPanel.Captions) },
        CutTool(CutIcon.Filter, R.string.ac_tool_filters, "filters") { open(CutPanel.Filters(clip = false)) },
        CutTool(CutIcon.Adjust, R.string.ac_tool_adjust, "adjust") { open(CutPanel.Adjust(clip = false)) },
        CutTool(CutIcon.Ratio, R.string.ac_tool_ratio, "ratio") { open(CutPanel.Ratio) },
        CutTool(CutIcon.Background, R.string.ac_tool_background, "background") { open(CutPanel.Background) },
    )
}

/** Põe (ou acha) o efeito [key] no clipe escolhido e abre os controles dele. */
internal fun openNamedEffect(store: EditorStore, state: CutState, key: String, @StringRes title: Int) {
    val id = store.primary ?: return
    val type = effectTypeId(key)
    store.pause()
    val had = store.effects.any { it.typeId == type }
    if (!had) store.addEffect(type, listOf(id))
    store.effects.lastOrNull { it.typeId == type }?.let { state.open(CutPanel.EffectControls(it.effectId, title, if (!had && title == R.string.ac_tool_crop) store.mergeUndo() else -1L)) }
}

private fun clipTools(store: EditorStore, state: CutState, board: CutBoard, clip: CutClip): List<CutTool> {
    fun open(panel: CutPanel) { store.pause(); state.open(panel) }
    val row = clip.row
    val d = store.detail?.takeIf { it.id == clip.id }
    val lane = CutModel.kindOf(clip)
    val video = clip.kind == LayerType.Video.kind
    val sound = clip.kind == LayerType.Audio.kind
    val text = clip.kind == LayerType.Text.kind
    val shape = clip.kind == LayerType.Shape.kind
    val picture = video || clip.kind == LayerType.Image.kind || clip.kind == LayerType.Group.kind
    val special = !picture && !sound && !text && !shape && !clip.adjustment
    val free = row?.locked != true
    val grade = effectTypeId(Grade.KEY)
    val timed = store.playhead > clip.start && store.playhead < clip.end
    val out = ArrayList<CutTool>()
    fun tool(icon: CutIcon, @StringRes label: Int, tag: String, on: Boolean = false, enabled: Boolean = true, run: () -> Unit) { out += CutTool(icon, label, tag, on, enabled && free, run) }

    if (text) tool(CutIcon.Edit, R.string.ac_tool_edit_text, "editText") { open(CutPanel.Text(0)) }
    if (text) tool(CutIcon.Style, R.string.ac_tool_style, "style") { open(CutPanel.Text(2)) }
    tool(CutIcon.Scissors, R.string.ac_tool_split, "split", enabled = timed) { store.splitAtPlayhead(listOf(clip.id)) }
    if (video || sound) tool(CutIcon.Speed, R.string.ac_tool_speed, "speed") { open(CutPanel.Speed) }
    if (row?.hasSound == true || sound) tool(CutIcon.Volume, R.string.ac_tool_volume, "volume") { open(CutPanel.Volume) }
    if (picture || shape) tool(CutIcon.Animation, R.string.ac_tool_animation, "animation") { open(CutPanel.Animation) }
    if (text) tool(CutIcon.Animation, R.string.ac_tool_animation, "animation") { open(CutPanel.Text(3)) }
    tool(CutIcon.Trash, R.string.ac_tool_delete, "delete") { store.deleteLayers(listOf(clip.id), ripple = clip.main) }
    if (shape) tool(CutIcon.Style, R.string.ac_tool_color, "color") { open(CutPanel.ShapeColor) }
    if (!sound) tool(CutIcon.Effects, R.string.ac_tool_effects, "effects", on = store.effects.any { !it.isDecoration && it.typeId != grade }) { open(CutPanel.Effects(clip = true)) }
    if (picture || clip.adjustment) {
        tool(CutIcon.Filter, R.string.ac_tool_filters, "filters", on = gradeOf(store, Grade.ROLE_FILTER) != null) { open(CutPanel.Filters(clip = true)) }
        tool(CutIcon.Adjust, R.string.ac_tool_adjust, "adjust", on = gradeOf(store, Grade.ROLE_ADJUST) != null) { open(CutPanel.Adjust(clip = true)) }
    }
    if (video || clip.kind == LayerType.Image.kind) tool(CutIcon.Cutout, R.string.ac_tool_cutout, "cutout") {
        if (store.removeBackground(clip.id)) store.effects.lastOrNull { it.typeId == com.aurea.aurea.editor.panels.BG_REMOVE_TYPE_ID }
            ?.let { state.open(CutPanel.EffectControls(it.effectId, R.string.ac_tool_cutout)) }
    }
    if (picture) {
        tool(CutIcon.Mask, R.string.ac_tool_mask, "mask", on = store.masks?.masks?.isNotEmpty() == true) { open(CutPanel.Mask) }
        tool(CutIcon.Crop, R.string.ac_tool_crop, "crop") { openNamedEffect(store, state, "aurea.transform.crop", R.string.ac_tool_crop) }
        tool(CutIcon.Chroma, R.string.ac_tool_chroma, "chroma") { openNamedEffect(store, state, "aurea.key.chroma", R.string.ac_tool_chroma) }
    }
    if (!sound && !clip.adjustment) {
        tool(CutIcon.Move, R.string.ac_tool_transform, "transform") { open(CutPanel.Transform) }
        tool(CutIcon.Opacity, R.string.ac_tool_blend, "blend") { open(CutPanel.Blend) }
    }
    if (sound || row?.hasSound == true) {
        tool(CutIcon.Voice, R.string.ac_tool_sound_effects, "soundEffects") { open(CutPanel.Effects(clip = true, sound = true)) }
        tool(CutIcon.Beats, R.string.ac_tool_beats, "beats", enabled = !store.detectingBeats) { store.detectBeatsForLayer(clip.id) }
    }
    if (picture && clip.main) tool(CutIcon.ToOverlay, R.string.ac_tool_to_overlay, "toOverlay") { store.cutToOverlay(clip.id) }
    if (lane == CutLaneKind.Overlay) tool(CutIcon.ToMain, R.string.ac_tool_to_main, "toMain") { store.cutToMain(clip.id) }
    if (video || clip.kind == LayerType.Image.kind) tool(CutIcon.Replace, R.string.ac_tool_replace, "replace") { open(CutPanel.Media(overlay = false, replace = clip.id)) }
    tool(CutIcon.Copy, R.string.ac_tool_duplicate, "duplicate") { store.cutDuplicate(clip.id) }
    if (video) {
        tool(CutIcon.Freeze, R.string.ac_tool_freeze, "freeze", enabled = clip.has(store.playhead)) { store.freezeFrame(clip.id) }
        tool(CutIcon.Reverse, R.string.ac_tool_reverse, "reverse", on = d?.reversed == true) { store.setLayerReversed(d?.reversed != true) }
    }
    if (video && row?.hasSound == true) tool(CutIcon.Detach, R.string.ac_tool_extract, "extract") { store.extractAudio(clip.id) }
    if (text) tool(CutIcon.Captions, R.string.ac_tool_captions, "captions") { open(CutPanel.Captions) }
    if (!sound && !clip.adjustment) tool(CutIcon.Blur, R.string.ac_tool_motion_blur, "motionBlur", on = d?.motionBlur == true) {
        val on = d?.motionBlur != true
        if (on && !store.compMotionBlur) store.setCompositionMotionBlur(true)
        store.setLayerMotionBlur(clip.id, on)
    }
    if (!clip.main && !sound) tool(CutIcon.Link, R.string.ac_tool_follow, "follow", on = store.cutFollow) {
        store.changeCutFollow(!store.cutFollow)
    }
    if (!sound) tool(if (row?.visible == false) CutIcon.EyeOff else CutIcon.Eye, if (row?.visible == false) R.string.ac_tool_show else R.string.ac_tool_hide, "visible") { store.setLayerVisible(clip.id, row?.visible == false) }
    // Câmera, luz, 3D e partículas têm ferramentas próprias na Composição.
    if (special) tool(CutIcon.Diamond3D, R.string.ac_tool_composition, "composition") { store.setUiMode(UI_MODE_COMPOSITION) }
    return if (free) out else listOf(CutTool(CutIcon.Settings, R.string.ac_tool_unlock, "unlock") { store.setLayerLocked(clip.id, false) }) + out
}
