package com.aurea.aurea.editor.panels

import androidx.compose.foundation.background
import androidx.compose.foundation.border
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.RowScope
import androidx.compose.foundation.layout.Spacer
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.height
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.runtime.DisposableEffect
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.saveable.rememberSaveable
import androidx.compose.runtime.setValue
import androidx.compose.runtime.snapshotFlow
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.clip
import androidx.compose.ui.platform.testTag
import androidx.compose.ui.res.stringResource
import androidx.compose.ui.semantics.LiveRegionMode
import androidx.compose.ui.semantics.Role
import androidx.compose.ui.semantics.contentDescription
import androidx.compose.ui.semantics.disabled
import androidx.compose.ui.semantics.liveRegion
import androidx.compose.ui.semantics.semantics
import androidx.compose.ui.text.TextStyle
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.text.style.TextAlign
import androidx.compose.ui.text.style.TextOverflow
import androidx.compose.ui.unit.dp
import androidx.compose.ui.unit.sp
import com.aurea.aurea.R
import com.aurea.aurea.state.EditorStore
import com.aurea.aurea.ui.ds.MenuEntry
import com.aurea.aurea.state.EditorStore.SculptPhase
import com.aurea.aurea.ui.theme.AureaColors
import com.aurea.aurea.ui.theme.AureaType
import com.aurea.aurea.ui.theme.CupertinoGlyph
import com.aurea.aurea.ui.theme.CupertinoIcon
import com.aurea.aurea.ui.theme.LayerType
import com.aurea.aurea.ui.theme.tocavel

/**
 * 1.1.1 MOTION SCULPT no padrão dos painéis do Aurea: abas à direita (Gravar ·
 * Ajustar · Trecho), linhas de parâmetro (régua + caixa de valor que abre o
 * teclado) e blocos de ação. A animação segue a velocidade do dedo: devagar
 * anda devagar, rápido anda rápido, parado fica parado. A regra mora no motor
 * (Engine::motion_sculpt); gêmeo iOS: MotionSculptView.swift.
 */
@Composable
internal fun MotionSculptPanel(env: PanelEnv) {
    val store = env.store
    val layer = store.primary
    // Abrir o painel abre a sessão na camada escolhida; trocar de camada recomeça.
    val inlineCamera = store.groupInnerSelection != null && store.detail?.kind == LayerType.Camera.kind
    LaunchedEffect(layer, inlineCamera) {
        val current = store.sculpt
        if (layer == null) { env.onClose(); return@LaunchedEffect }
        if (inlineCamera) {
            if (current != null) store.sculptDone()
            env.onClose()
            return@LaunchedEffect
        }
        if (current == null || current.layer != layer) {
            if (current != null) store.sculptDone()
            if (!store.sculptOpen(layer)) env.onClose()
        }
    }
    // Sair do painel por outro caminho: o que foi aplicado fica; a gravação em curso para.
    DisposableEffect(store) {
        onDispose {
            val s = store.sculpt ?: return@onDispose
            if (s.applied > 0) store.sculptDone() else store.sculptCancel()
        }
    }
    val s = store.sculpt
    var tab by rememberSaveable { mutableStateOf(TAB_RECORD) }
    // Ver de novo: a prévia para no fim do trecho.
    LaunchedEffect(s) {
        if (s == null) return@LaunchedEffect
        snapshotFlow { store.playing to store.playhead }.collect { (playing, frame) ->
            if (playing && s.phase == SculptPhase.Review && frame >= s.endFrame) store.pause()
        }
    }
    // Gravou: o Ajustar abre sozinho.
    LaunchedEffect(s?.phase, s?.applied) {
        if (s != null && s.phase == SculptPhase.Review && s.hasTake && tab == TAB_RECORD) tab = TAB_ADJUST
    }
    val discard = stringResource(R.string.sculpt_discard)
    val tabs = listOf(
        PanelTab(TAB_RECORD, stringResource(R.string.sculpt_tab_record), glyph = CupertinoGlyph.Scribble, tag = "sculpt.aba.gravar"),
        PanelTab(TAB_ADJUST, stringResource(R.string.sculpt_tab_adjust), glyph = CupertinoGlyph.SliderHorizontal3, tag = "sculpt.aba.ajustar"),
        PanelTab(TAB_PART, stringResource(R.string.sculpt_tab_part), glyph = CupertinoGlyph.Scissors, tag = "sculpt.aba.trecho"),
    )
    PanelFrame(
        rail = PanelRail(
            onBack = { store.sculptDone(); env.onClose() },
            supportsAnimation = false,
            moreEntries = listOf(MenuEntry.Item(discard, glyph = CupertinoGlyph.Trash, tag = "sculpt.descartar") {
                store.sculptCancel(); env.onClose()
            }),
        ),
        tabs = tabs,
        selectedTab = tab,
        onTab = { tab = it },
    ) {
        if (s == null) return@PanelFrame
        Column(Modifier.fillMaxWidth().padding(start = 6.dp, end = 8.dp, top = 4.dp, bottom = 10.dp)) {
            when {
                s.phase == SculptPhase.Choose -> ChooseFace(store) { tab = it }
                s.phase == SculptPhase.Ready || s.phase == SculptPhase.Recording -> RecordingFace(s)
                tab == TAB_ADJUST -> AdjustFace(env, store, s)
                tab == TAB_PART -> PartFace(env, store, s)
                else -> RecordFace(env, store, s)
            }
        }
    }
}

private const val TAB_RECORD = "sculpt.gravar"
private const val TAB_ADJUST = "sculpt.ajustar"
private const val TAB_PART = "sculpt.trecho"

@Composable
private fun RecordFace(env: PanelEnv, store: EditorStore, s: EditorStore.SculptState) {
    KitHint(stringResource(when {
        s.spatialCamera -> R.string.camera_sculpt_scene_hint
        s.camera -> R.string.camera_sculpt_hint
        else -> R.string.sculpt_intro
    }))
    if (s.camera && !s.hasTake) {
        CameraTargetRow(store, s.layer)
        CameraOrbitRange(env, s)
    }
    ToggleLine(stringResource(R.string.sculpt_free), s.free) { store.sculptSetFree(it) }
    if (s.free) KitHint(stringResource(R.string.sculpt_free_hint))
    else HumanRow(env, stringResource(R.string.sculpt_duration), s.seconds, 0.1f, 0.2f, 60f, "s", 1, 1.5f,
        onStart = {}, onValue = { store.sculptSetSeconds(it) }, onEnd = {}, onCommit = { store.sculptSetSeconds(it) },
        keyTag = "sculpt.duracao")
    KitHint(stringResource(R.string.sculpt_starts_at, sculptTimecode(s.startFrame, store.project.fps)))
    Spacer(Modifier.height(6.dp))
    Row(Modifier.fillMaxWidth(), horizontalArrangement = Arrangement.spacedBy(6.dp)) {
        SculptTile(stringResource(if (s.hasTake) R.string.sculpt_record_again else R.string.sculpt_record),
            CupertinoGlyph.Scribble, accent = true, tag = "sculpt.gravar") { store.sculptArm(part = false) }
        SculptTile(stringResource(R.string.sculpt_play), CupertinoGlyph.PlayFill, enabled = s.hasTake, tag = "sculpt.ver") {
            store.sculptPlay()
        }
        SculptTile(stringResource(R.string.sculpt_apply), CupertinoGlyph.CheckmarkCircle, enabled = s.hasTake, tag = "sculpt.aplicar") {
            store.sculptDone(); env.onOpenPanel(EditorPanel.Transform)
        }
    }
}

/** A camada já tem um Motion Sculpt: abrir os ajustes dele ou gravar um novo. */
@Composable
private fun ChooseFace(store: EditorStore, onTab: (String) -> Unit) {
    KitHint(stringResource(R.string.sculpt_existing))
    Spacer(Modifier.height(6.dp))
    Row(Modifier.fillMaxWidth(), horizontalArrangement = Arrangement.spacedBy(6.dp)) {
        SculptTile(stringResource(R.string.sculpt_edit), CupertinoGlyph.SliderHorizontal3, accent = true, tag = "sculpt.editar") {
            store.sculptEdit(); onTab(TAB_ADJUST)
        }
        SculptTile(stringResource(R.string.sculpt_new), CupertinoGlyph.Scribble, tag = "sculpt.novo") {
            store.sculptNew(); onTab(TAB_RECORD)
        }
    }
    KitHint(stringResource(R.string.sculpt_new_hint))
}

@Composable
private fun RecordingFace(s: EditorStore.SculptState) {
    val recording = s.phase == SculptPhase.Recording
    Spacer(Modifier.height(6.dp))
    Text(
        stringResource(if (recording) R.string.sculpt_recording else R.string.sculpt_drag_now),
        modifier = Modifier.fillMaxWidth().semantics { liveRegion = LiveRegionMode.Polite }.testTag("sculpt.estado"),
        textAlign = TextAlign.Center,
        style = AureaType.Base.merge(TextStyle(fontSize = 15.sp, fontWeight = FontWeight.W700,
            color = if (recording) AureaColors.Accent else AureaColors.Text)),
    )
    Spacer(Modifier.height(8.dp))
    // Tempo gravado: pelo gesto conta os segundos; com duração fixa (ou no trecho), a barra enche.
    if (s.free && !s.recBlend) {
        Text(sculptSeconds(s.elapsed), modifier = Modifier.fillMaxWidth(), textAlign = TextAlign.Center,
            style = AureaType.Base.merge(TextStyle(fontSize = 22.sp, fontWeight = FontWeight.W700)))
    } else {
        androidx.compose.material3.LinearProgressIndicator(
            progress = { s.progress }, modifier = Modifier.fillMaxWidth(),
            color = AureaColors.Accent, trackColor = AureaColors.Chip,
        )
    }
    Spacer(Modifier.height(8.dp))
    KitHint(stringResource(when {
        recording -> R.string.sculpt_release_hint
        s.spatialCamera -> R.string.camera_sculpt_scene_hint
        else -> R.string.sculpt_drag_hint
    }))
    if (!recording) {
        Spacer(Modifier.height(8.dp))
        Row(Modifier.fillMaxWidth(), horizontalArrangement = Arrangement.spacedBy(6.dp)) {
            SculptTile(stringResource(R.string.common_cancel), CupertinoGlyph.ArrowCounterclockwise, tag = "sculpt.cancelar") {
                s.phase = if (s.hasTake) SculptPhase.Review else SculptPhase.Setup
            }
        }
    }
}

@Composable
private fun AdjustFace(env: PanelEnv, store: EditorStore, s: EditorStore.SculptState) {
    if (!s.hasTake) {
        KitHint(stringResource(R.string.sculpt_record_first))
        return
    }
    KitHint(stringResource(R.string.sculpt_points_count, s.keys.size / 2))
    SculptPercent(env, stringResource(R.string.sculpt_smoothing), s.smoothing, 50f, "sculpt.suavizar") { s.smoothing = it }
    SculptPercent(env, stringResource(R.string.sculpt_intensity), s.intensity, 100f, "sculpt.intensidade") { s.intensity = it }
    SculptPercent(env, stringResource(R.string.sculpt_detail), s.detail, 50f, "sculpt.pontos") { s.detail = it }
    KitTitle(stringResource(R.string.sculpt_speed))
    ScrollTabs(
        listOf(stringResource(R.string.sculpt_speed_recorded), stringResource(R.string.sculpt_speed_constant),
            stringResource(R.string.sculpt_speed_eased)),
        s.speed,
        onSelect = { if (s.speed != it) { s.speed = it; store.sculptAdjust() } },
        modifier = Modifier.testTag("sculpt.velocidade"),
    )
    if (s.camera) {
        CameraOrbitRange(env, s)
    } else {
        ToggleLine(stringResource(R.string.sculpt_follow), s.follow) { s.follow = it; store.sculptAdjust() }
        KitHint(stringResource(R.string.sculpt_follow_hint))
    }
    Spacer(Modifier.height(6.dp))
    Row(Modifier.fillMaxWidth(), horizontalArrangement = Arrangement.spacedBy(6.dp)) {
        SculptTile(stringResource(R.string.sculpt_play), CupertinoGlyph.PlayFill, tag = "sculpt.ver.ajuste") { store.sculptPlay() }
        SculptTile(stringResource(R.string.sculpt_apply), CupertinoGlyph.CheckmarkCircle, accent = true, tag = "sculpt.aplicar.ajuste") {
            store.sculptDone(); env.onOpenPanel(EditorPanel.Transform)
        }
    }
}

@Composable
private fun PartFace(env: PanelEnv, store: EditorStore, s: EditorStore.SculptState) {
    if (!s.hasTake) {
        KitHint(stringResource(R.string.sculpt_record_first))
        return
    }
    KitHint(stringResource(R.string.sculpt_part_hint))
    val range = s.seconds
    HumanRow(env, stringResource(R.string.sculpt_part_from), s.partFrom, 0.05f, 0f, range, "s", 2, 0f,
        onStart = {}, onValue = { s.partFrom = it.coerceIn(0f, s.partTo - 0.2f) }, onEnd = {},
        onCommit = { s.partFrom = it.coerceIn(0f, s.partTo - 0.2f) }, keyTag = "sculpt.trecho.de")
    HumanRow(env, stringResource(R.string.sculpt_part_to), s.partTo, 0.05f, 0f, range, "s", 2, range,
        onStart = {}, onValue = { s.partTo = it.coerceIn(s.partFrom + 0.2f, range) }, onEnd = {},
        onCommit = { s.partTo = it.coerceIn(s.partFrom + 0.2f, range) }, keyTag = "sculpt.trecho.ate")
    Spacer(Modifier.height(6.dp))
    Row(Modifier.fillMaxWidth(), horizontalArrangement = Arrangement.spacedBy(6.dp)) {
        SculptTile(stringResource(R.string.sculpt_part_record), CupertinoGlyph.Scribble, accent = true, tag = "sculpt.regravar.trecho") {
            store.sculptArm(part = true)
        }
    }
}

/** Linha de parâmetro 0–100 % do Aurea; aplica de novo ao soltar (um passo de desfazer por ajuste). */
@Composable
private fun SculptPercent(env: PanelEnv, label: String, value: Float, default: Float, tag: String, set: (Float) -> Unit) {
    HumanRow(env, label, value * 100f, 1f, 0f, 100f, "%", 0, default,
        onStart = {}, onValue = { set(it / 100f) }, onEnd = { env.store.sculptAdjust() },
        onCommit = { set(it / 100f); env.store.sculptAdjust() }, keyTag = tag)
}

@Composable
private fun CameraOrbitRange(env: PanelEnv, s: EditorStore.SculptState) {
    SculptPercent(env, stringResource(R.string.camera_sculpt_depth), s.orbitRange, 50f, "camera.sculpt.orbitRange") {
        s.orbitRange = it
    }
    KitHint(stringResource(R.string.camera_sculpt_depth_hint))
}

/** O bloco de ação dos painéis do Aurea (ícone + nome, 60 dp; [accent] = a ação principal). */
@Composable
private fun RowScope.SculptTile(
    label: String,
    glyph: Char,
    enabled: Boolean = true,
    accent: Boolean = false,
    tag: String,
    onClick: () -> Unit,
) {
    val tint = when {
        !enabled -> AureaColors.RailDisabled
        accent -> AureaColors.Accent
        else -> AureaColors.Text
    }
    Column(
        Modifier
            .weight(1f)
            .height(60.dp)
            .clip(RoundedCornerShape(10.dp))
            .background(if (accent && enabled) AureaColors.AccentDim else AureaColors.Chip)
            .then(if (accent && enabled) Modifier.border(1.5.dp, AureaColors.Accent, RoundedCornerShape(10.dp)) else Modifier)
            .testTag(tag)
            .semantics { contentDescription = label; if (!enabled) disabled() }
            .then(if (enabled) Modifier.tocavel(shrink = 1f, haptic = true, role = Role.Button, onClick = onClick) else Modifier)
            .padding(horizontal = 2.dp, vertical = 6.dp),
        horizontalAlignment = Alignment.CenterHorizontally,
        verticalArrangement = Arrangement.Center,
    ) {
        CupertinoIcon(glyph, 20.dp, tint)
        Spacer(Modifier.height(4.dp))
        Text(label, maxLines = 2, overflow = TextOverflow.Ellipsis, textAlign = TextAlign.Center,
            style = AureaType.Base.merge(TextStyle(fontSize = 10.5.sp, lineHeight = 12.sp, fontWeight = FontWeight.W600, color = tint)))
    }
}

private fun sculptSeconds(v: Float): String = "%.1f s".format(v).replace('.', ',')

private fun sculptTimecode(frame: Int, fps: Float): String {
    val f = if (fps > 0f) fps else 30f
    val total = frame / f
    val m = (total / 60f).toInt()
    val sec = total - m * 60f
    return "%d:%04.1f".format(m, sec).replace('.', ',')
}
