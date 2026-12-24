package com.aurea.aurea.editor.panels

import androidx.activity.compose.rememberLauncherForActivityResult
import androidx.activity.result.PickVisualMediaRequest
import androidx.activity.result.contract.ActivityResultContracts
import androidx.annotation.StringRes
import androidx.compose.foundation.Canvas
import androidx.compose.foundation.background
import androidx.compose.foundation.border
import androidx.compose.foundation.gestures.awaitEachGesture
import androidx.compose.foundation.gestures.awaitFirstDown
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.RowScope
import androidx.compose.foundation.layout.Spacer
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.height
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.size
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.material3.LinearProgressIndicator
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableFloatStateOf
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.rememberUpdatedState
import androidx.compose.runtime.saveable.rememberSaveable
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.clip
import androidx.compose.ui.geometry.Offset
import androidx.compose.ui.geometry.Size
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.graphics.Path
import androidx.compose.ui.graphics.StrokeCap
import androidx.compose.ui.graphics.drawscope.DrawScope
import androidx.compose.ui.graphics.drawscope.Stroke
import androidx.compose.ui.graphics.drawscope.rotate
import androidx.compose.ui.input.pointer.pointerInput
import androidx.compose.ui.platform.testTag
import androidx.compose.ui.res.stringResource
import androidx.compose.ui.semantics.CustomAccessibilityAction
import androidx.compose.ui.semantics.LiveRegionMode
import androidx.compose.ui.semantics.Role
import androidx.compose.ui.semantics.contentDescription
import androidx.compose.ui.semantics.customActions
import androidx.compose.ui.semantics.disabled
import androidx.compose.ui.semantics.liveRegion
import androidx.compose.ui.semantics.selected
import androidx.compose.ui.semantics.semantics
import androidx.compose.ui.semantics.stateDescription
import androidx.compose.ui.text.TextStyle
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.text.style.TextAlign
import androidx.compose.ui.text.style.TextOverflow
import androidx.compose.ui.unit.dp
import androidx.compose.ui.unit.sp
import com.aurea.aurea.R
import com.aurea.aurea.editor.CharacterInfo
import com.aurea.aurea.editor.CharacterPads
import com.aurea.aurea.editor.CharacterParam
import com.aurea.aurea.state.EditorStore
import com.aurea.aurea.ui.ds.KeyframeLook
import com.aurea.aurea.ui.theme.AureaColors
import com.aurea.aurea.ui.theme.AureaType
import com.aurea.aurea.ui.theme.CupertinoGlyph
import com.aurea.aurea.ui.theme.CupertinoIcon
import com.aurea.aurea.ui.theme.tocavel
import kotlin.math.roundToInt

/**
 * AUREA LIVE2D: um toque transforma a imagem num personagem (rosto achado,
 * partes separadas, piscando e respirando) e daí tudo é direto: tocar na parte do
 * corpo e arrastar, tocar numa pose ou num movimento pronto ou copiar o rosto de
 * um vídeo. As regras moram no motor (EngineCharacter.cpp); gêmeo
 * iOS: CharacterPanelView.swift.
 */
@Composable
internal fun CharacterPanel(env: PanelEnv) {
    val store = env.store
    val layer = store.primary
    val revision = store.rigRevision
    val info = remember(layer, revision, store.curveRevision, store.panelPlayhead) { layer?.let { store.characterInfo(it) } }
    var tab by rememberSaveable { mutableStateOf(TAB_FACE) }
    if (store.characterParts.layer != null) {
        CharacterPartsPanel(env)
        return
    }
    val ready = info != null && info.exists
    val tabs = if (!ready) emptyList() else listOf(
        PanelTab(TAB_FACE, stringResource(R.string.l2d_tab_face), glyph = CupertinoGlyph.PersonCropCircle, tag = "live2d.aba.rosto"),
        PanelTab(TAB_EXPRESSION, stringResource(R.string.l2d_tab_expression), glyph = CupertinoGlyph.Sparkles, tag = "live2d.aba.expressao"),
        PanelTab(TAB_MOTION, stringResource(R.string.l2d_tab_motion), glyph = CupertinoGlyph.Waveform, tag = "live2d.aba.movimento"),
        PanelTab(TAB_VIDEO, stringResource(R.string.l2d_tab_video), glyph = CupertinoGlyph.Videocam, tag = "live2d.aba.video"),
        PanelTab(TAB_ADJUST, stringResource(R.string.l2d_tab_adjust), glyph = CupertinoGlyph.SliderHorizontal3, tag = "live2d.aba.ajustes"),
    )
    PanelFrame(
        rail = PanelRail(
            onBack = env.onClose,
            supportsAnimation = ready,
            keyframeLook = when {
                info?.poseHere == true -> KeyframeLook.KeyHere
                info?.animated == true -> KeyframeLook.Animated
                else -> KeyframeLook.None
            },
            onKeyframe = if (layer != null && info != null && info.exists && !info.locked) ({ store.characterPoseKey(layer) }) else null,
        ),
        tabs = tabs,
        selectedTab = tab,
        onTab = { tab = it },
    ) {
        Column(Modifier.fillMaxWidth().padding(start = 6.dp, end = 8.dp, top = 4.dp, bottom = 10.dp).testTag("live2d.painel")) {
            when {
                layer == null || info == null -> KitHint(stringResource(R.string.l2d_pick_image))
                !info.exists -> CreateFace(env, store, layer)
                info.locked -> KitHint(stringResource(R.string.editor_camada_bloqueada_desbloqueie_editar))
                tab == TAB_EXPRESSION -> ExpressionFace(store, layer, info)
                tab == TAB_MOTION -> MotionFace(env, store, layer, info)
                tab == TAB_VIDEO -> VideoFace(env, store, layer, info)
                tab == TAB_ADJUST -> AdjustFace(env, store, layer, info)
                else -> ControlsFace(env, store, layer, info)
            }
        }
    }
}

private const val TAB_FACE = "live2d.rosto"
private const val TAB_EXPRESSION = "live2d.expressao"
private const val TAB_MOTION = "live2d.movimento"
private const val TAB_VIDEO = "live2d.video"
private const val TAB_ADJUST = "live2d.ajustes"

// --- Criar -------------------------------------------------------------------------

@Composable
private fun CreateFace(env: PanelEnv, store: EditorStore, layer: Long) {
    val row = store.editingLayers.firstOrNull { it.id == layer }
    if (row?.kind != 2) {
        KitHint(stringResource(R.string.l2d_pick_image))
        return
    }
    if (row.locked) {
        KitHint(stringResource(R.string.editor_camada_bloqueada_desbloqueie_editar))
        return
    }
    KitHint(stringResource(if (store.characterAlive) R.string.l2d_create_hint else R.string.l2d_create_still))
    ToggleLine(stringResource(R.string.l2d_alive), store.characterAlive, Modifier.testTag("live2d.sozinho")) { store.characterAlive = it }
    Spacer(Modifier.height(6.dp))
    Row(Modifier.fillMaxWidth(), horizontalArrangement = Arrangement.spacedBy(6.dp)) {
        Live2DTile(stringResource(R.string.l2d_create), CupertinoGlyph.WandStars, accent = true, tag = "live2d.criar", weight = 2f) {
            store.characterCreate(layer)
        }
        Live2DTile(stringResource(R.string.face_rig_adjust), CupertinoGlyph.HandRaised, tag = "live2d.pontos") { openPoints(env, store) }
    }
}

/** Marcar olhos e boca à mão: o cartão do rig de rosto, com as alças no palco. */
private fun openPoints(env: PanelEnv, store: EditorStore) {
    if (com.aurea.aurea.editor.addFaceRig(store)) env.onOpenPanel(EditorPanel.Effects)
}

// --- Controles ---------------------------------------------------------------------------

private enum class BodyPart(@StringRes val label: Int, val tag: String) {
    Head(R.string.l2d_pad_head, "cabeca"), Eyes(R.string.l2d_copy_eyes, "olhos"), Mouth(R.string.l2d_part_mouth, "boca"),
    Hair(R.string.l2d_part_hair, "cabelo"), Body(R.string.l2d_sway, "corpo"), Arms(R.string.l2d_part_arms, "bracos"),
    Hands(R.string.l2d_part_hands, "maos"), Legs(R.string.l2d_part_legs, "pernas"),
}

/** As partes do corpo à vista, todas de uma vez; embaixo, só os controles da escolhida. */
@Composable
private fun ControlsFace(env: PanelEnv, store: EditorStore, layer: Long, info: CharacterInfo) {
    var part by rememberSaveable { mutableStateOf(BodyPart.Head) }
    if (info.split) {
        ToggleLine(stringResource(R.string.l2d_pads_on), CharacterPads.on, Modifier.testTag("live2d.natela")) { CharacterPads.on = it }
        if (CharacterPads.on) KitHint(stringResource(R.string.l2d_pads_hint))
        Spacer(Modifier.height(6.dp))
    }
    BodyPart.entries.chunked(4).forEach { row ->
        Row(Modifier.fillMaxWidth().padding(bottom = 6.dp), horizontalArrangement = Arrangement.spacedBy(6.dp)) {
            row.forEach { p ->
                val there = when (p) {
                    BodyPart.Arms -> info.arms
                    BodyPart.Hands -> info.hand(0) || info.hand(1)
                    BodyPart.Legs -> info.legs
                    BodyPart.Hair -> info.split
                    else -> true
                }
                PartChip(stringResource(p.label), p == part, there, "live2d.parte.${p.tag}") { part = p }
            }
        }
    }
    when (part) {
        BodyPart.Head -> {
            PosePad(stringResource(R.string.l2d_pad_head), info[CharacterParam.TURN] / 30f, info[CharacterParam.NOD] / 30f, PadFigure.Head,
                tag = "live2d.cabeca", onMove = { x, y, continuing ->
                    store.characterSet(layer, intArrayOf(CharacterParam.TURN, CharacterParam.NOD), floatArrayOf(x * 30f, y * 30f), continuing)
                }, onEnd = { store.rigGestureEnd() })
            KitHint(stringResource(R.string.l2d_pad_hint))
            Plain(env, store, layer, R.string.l2d_tilt, info[CharacterParam.TILT], -30f, 30f, 0f, "°", "live2d.inclinar", CharacterParam.TILT)
        }
        BodyPart.Eyes -> EyesPart(env, store, layer, info)
        BodyPart.Mouth -> {
            Percent(env, store, layer, R.string.l2d_mouth, info[CharacterParam.MOUTH], 0f, 0f, "live2d.boca", CharacterParam.MOUTH)
            Percent(env, store, layer, R.string.l2d_smile, info[CharacterParam.SMILE], -1f, 0f, "live2d.sorriso", CharacterParam.SMILE)
            // − = redonda ("o"), + = esticada ("i"): o desenho de uma folha só não tem como.
            if (info.split) Percent(env, store, layer, R.string.l2d_mouth_form, info[CharacterParam.MOUTH_FORM], -1f, 0f, "live2d.boca.formato", CharacterParam.MOUTH_FORM)
        }
        BodyPart.Hair ->
            if (info.split) {
                PosePad(stringResource(R.string.l2d_pad_hair), info[CharacterParam.HAIR_PULL_X], info[CharacterParam.HAIR_PULL_Y], PadFigure.Hair,
                    tag = "live2d.puxar", onMove = { x, y, continuing ->
                        store.characterSet(layer, intArrayOf(CharacterParam.HAIR_PULL_X, CharacterParam.HAIR_PULL_Y), floatArrayOf(x, y), continuing)
                    }, onEnd = { store.rigGestureEnd() })
                Percent(env, store, layer, R.string.l2d_hair, info[CharacterParam.HAIR], 0f, 0.5f, "live2d.cabelo", CharacterParam.HAIR)
                KitHint(stringResource(R.string.l2d_hair_hint))
            } else KitHint(stringResource(R.string.l2d_hair_none))
        BodyPart.Body -> {
            Plain(env, store, layer, R.string.l2d_lean, info[CharacterParam.SWAY], -10f, 10f, 0f, "°", "live2d.corpo", CharacterParam.SWAY)
            Percent(env, store, layer, R.string.l2d_breath, info[CharacterParam.BREATH], 0f, 0.5f, "live2d.corpo.respirar", CharacterParam.BREATH)
        }
        BodyPart.Arms -> LimbPart(env, store, layer, info, arm = true)
        BodyPart.Hands -> HandsPart(env, store, layer, info)
        BodyPart.Legs -> LimbPart(env, store, layer, info, arm = false)
    }
    KitHint(stringResource(R.string.l2d_pose_hint))
}

@Composable
private fun EyesPart(env: PanelEnv, store: EditorStore, layer: Long, info: CharacterInfo) {
    PosePad(stringResource(R.string.l2d_pad_gaze), info[CharacterParam.GAZE_X], info[CharacterParam.GAZE_Y], PadFigure.Eyes,
        tag = "live2d.olhar", onMove = { x, y, continuing ->
            store.characterSet(layer, intArrayOf(CharacterParam.GAZE_X, CharacterParam.GAZE_Y), floatArrayOf(x, y), continuing)
        }, onEnd = { store.rigGestureEnd() })
    Percent(env, store, layer, R.string.l2d_eyes, (info[CharacterParam.EYE_LEFT] + info[CharacterParam.EYE_RIGHT]) / 2f, 0f, 1.5f,
        "live2d.olhos", CharacterParam.EYE_LEFT, CharacterParam.EYE_RIGHT)
    Percent(env, store, layer, R.string.l2d_brows, (info[CharacterParam.BROW_LEFT] + info[CharacterParam.BROW_RIGHT]) / 2f, -1f, 0f,
        "live2d.sobrancelhas", CharacterParam.BROW_LEFT, CharacterParam.BROW_RIGHT)
    var more by rememberSaveable { mutableStateOf(false) }
    AdvancedSection(more, { more = !more }) {
        Column {
            Percent(env, store, layer, R.string.l2d_eye_left, info[CharacterParam.EYE_LEFT], 0f, 1.5f, "live2d.olho.esq", CharacterParam.EYE_LEFT)
            Percent(env, store, layer, R.string.l2d_eye_right, info[CharacterParam.EYE_RIGHT], 0f, 1.5f, "live2d.olho.dir", CharacterParam.EYE_RIGHT)
            Percent(env, store, layer, R.string.l2d_brow_left, info[CharacterParam.BROW_LEFT], -1f, 0f, "live2d.sobrancelha.esq", CharacterParam.BROW_LEFT)
            Percent(env, store, layer, R.string.l2d_brow_right, info[CharacterParam.BROW_RIGHT], -1f, 0f, "live2d.sobrancelha.dir", CharacterParam.BROW_RIGHT)
        }
    }
}

/**
 * Um quadro por braço (ou perna), no lado em que ele está na imagem. Braço: para
 * cima levanta, para o lado dobra. Perna: para o lado abre, para cima dobra.
 */
@Composable
private fun LimbPart(env: PanelEnv, store: EditorStore, layer: Long, info: CharacterInfo, arm: Boolean) {
    val found = BooleanArray(2) { if (arm) info.arm(it) else info.leg(it) }
    if (!found[0] && !found[1]) {
        LimbMissing(if (arm) R.string.l2d_arms_none else R.string.l2d_legs_none)
        return
    }
    val pair = found[0] && found[1]
    var both by rememberSaveable { mutableStateOf(false) }
    val lift = if (arm) CharacterParam.ARM_LIFT else CharacterParam.LEG_LIFT
    val bend = if (arm) CharacterParam.ELBOW else CharacterParam.KNEE
    Row(Modifier.fillMaxWidth(), horizontalArrangement = Arrangement.spacedBy(8.dp)) {
        for (side in 0..1) if (found[side]) {
            val inward = if (side == 0) 1f else -1f
            val label = when {
                arm && side == 0 -> R.string.l2d_arm_left
                arm -> R.string.l2d_arm_right
                side == 0 -> R.string.l2d_leg_left
                else -> R.string.l2d_leg_right
            }
            val up = info[lift + side]
            val folded = info[bend + side]
            val x = if (arm) inward * folded / 100f else -inward * (if (up > 0f) up / 60f else up / 45f)
            val y = if (arm) -(if (up > 0f) up / 120f else up / 60f) else -folded / 80f
            PosePad(stringResource(label), x, y, if (arm) PadFigure.Arm else PadFigure.Leg, inward, if (arm) "live2d.braco.$side" else "live2d.perna.$side",
                onMove = { px, py, continuing ->
                    val rise = if (arm) -py else -inward * px
                    val raised = rise * (if (arm) (if (rise > 0f) 120f else 60f) else (if (rise > 0f) 60f else 45f))
                    val bent = if (arm) inward * px * 100f else -py * 80f
                    if (both && pair) store.characterSet(layer, intArrayOf(lift, lift + 1, bend, bend + 1), floatArrayOf(raised, raised, bent, bent), continuing)
                    else store.characterSet(layer, intArrayOf(lift + side, bend + side), floatArrayOf(raised, bent), continuing)
                }, onEnd = { store.rigGestureEnd() })
        }
    }
    KitHint(stringResource(if (arm) R.string.l2d_arm_hint else R.string.l2d_leg_hint))
    if (pair) ToggleLine(stringResource(R.string.l2d_both), both, Modifier.testTag("live2d.juntos")) { both = it }
    if (arm) return
    for (side in 0..1) if (info.foot(side)) {
        val feet = if (both && info.foot(0) && info.foot(1)) intArrayOf(CharacterParam.FOOT, CharacterParam.FOOT + 1) else intArrayOf(CharacterParam.FOOT + side)
        Plain(env, store, layer, if (side == 0) R.string.l2d_foot_left else R.string.l2d_foot_right, info[CharacterParam.FOOT + side], -45f, 45f, 0f, "°",
            "live2d.pe.$side", *feet)
    }
}

@Composable
private fun HandsPart(env: PanelEnv, store: EditorStore, layer: Long, info: CharacterInfo) {
    if (!info.hand(0) && !info.hand(1)) {
        LimbMissing(R.string.l2d_hands_none)
        return
    }
    val pair = info.hand(0) && info.hand(1)
    var both by rememberSaveable { mutableStateOf(false) }
    for (side in 0..1) if (info.hand(side)) {
        val hands = if (both && pair) intArrayOf(CharacterParam.HAND, CharacterParam.HAND + 1) else intArrayOf(CharacterParam.HAND + side)
        Plain(env, store, layer, if (side == 0) R.string.l2d_hand_left else R.string.l2d_hand_right, info[CharacterParam.HAND + side], -60f, 60f, 0f, "°",
            "live2d.mao.$side", *hands)
    }
    if (pair) ToggleLine(stringResource(R.string.l2d_both), both, Modifier.testTag("live2d.juntos")) { both = it }
    KitHint(stringResource(R.string.l2d_hand_hint))
}

@Composable
private fun LimbMissing(@StringRes text: Int) {
    KitHint(stringResource(text))
    KitHint(stringResource(R.string.l2d_limb_old))
}

@Composable
private fun RowScope.PartChip(label: String, selected: Boolean, there: Boolean, tag: String, onClick: () -> Unit) {
    Box(
        Modifier.weight(1f).height(44.dp).clip(RoundedCornerShape(10.dp)).background(if (selected) AureaColors.AccentDim else AureaColors.Chip)
            .then(if (selected) Modifier.border(1.5.dp, AureaColors.Accent, RoundedCornerShape(10.dp)) else Modifier)
            .testTag(tag).semantics { this.selected = selected }
            .tocavel(shrink = 0.97f, haptic = true, role = Role.Tab, onClick = onClick).padding(horizontal = 3.dp),
        contentAlignment = Alignment.Center,
    ) {
        Text(label, maxLines = 1, overflow = TextOverflow.Ellipsis, textAlign = TextAlign.Center,
            style = AureaType.Base.merge(TextStyle(fontSize = 12.5.sp, fontWeight = FontWeight.W600,
                color = if (selected) AureaColors.Accent else if (there) AureaColors.Text else AureaColors.Muted)))
    }
}

/** Régua de um valor 0..1 (ou −1..1) em %, ligada a um ou dois controles do motor. */
@Composable
private fun Percent(env: PanelEnv, store: EditorStore, layer: Long, @StringRes label: Int, value: Float, min: Float, default: Float, tag: String,
                    vararg params: Int) = Rule(env, store, layer, label, value, min, 1f, default, 100f, "%", tag, params)

@Composable
private fun Plain(env: PanelEnv, store: EditorStore, layer: Long, @StringRes label: Int, value: Float, min: Float, max: Float, default: Float,
                  unit: String, tag: String, vararg params: Int) = Rule(env, store, layer, label, value, min, max, default, 1f, unit, tag, params)

@Composable
private fun Rule(env: PanelEnv, store: EditorStore, layer: Long, @StringRes label: Int, value: Float, min: Float, max: Float, default: Float,
                 scale: Float, unit: String, tag: String, params: IntArray) {
    // Um arrasto da régua = um passo de desfazer.
    val gesture = remember(layer, tag) { booleanArrayOf(false) }
    fun write(shown: Float, continuing: Boolean) =
        store.characterSet(layer, params, FloatArray(params.size) { shown / scale }, continuing)
    Box(Modifier.testTag(tag)) {
        HumanRow(env, stringResource(label), value * scale, if (scale > 1f) 1f else (max - min) / 120f, min * scale, max * scale, unit, 0, default * scale,
            onStart = { gesture[0] = false },
            onValue = { if (write(it, gesture[0])) gesture[0] = true },
            onEnd = { store.rigGestureEnd() },
            onCommit = { write(it, false); store.rigGestureEnd() },
            keyTag = tag)
    }
}

private enum class PadFigure { Head, Eyes, Hair, Arm, Leg }

/** O quadro sozinho na linha. */
@Composable
private fun PosePad(label: String, x: Float, y: Float, figure: PadFigure, tag: String, onMove: (Float, Float, Boolean) -> Unit, onEnd: () -> Unit) =
    Row(Modifier.fillMaxWidth()) { PosePad(label, x, y, figure, 1f, tag, onMove, onEnd) }

/**
 * Quadro de arrastar: o ponto é onde o rosto (ou o olhar, o braço, a perna) está.
 * Dois toques centralizam. [inward] = para que lado da tela fica o corpo (braço e perna).
 */
@Composable
private fun RowScope.PosePad(label: String, x: Float, y: Float, figure: PadFigure, inward: Float, tag: String, onMove: (Float, Float, Boolean) -> Unit, onEnd: () -> Unit) {
    val send by rememberUpdatedState(onMove)
    val end by rememberUpdatedState(onEnd)
    val nowX by rememberUpdatedState(x)
    val nowY by rememberUpdatedState(y)
    val accent = AureaColors.Accent
    val line = AureaColors.Muted.copy(alpha = 0.35f)
    val ink = AureaColors.Text
    val center = stringResource(R.string.l2d_pad_center)
    val state = "${(x * 100).roundToInt()}, ${(y * 100).roundToInt()}"
    val left = stringResource(R.string.l2d_dir_left)
    val right = stringResource(R.string.l2d_dir_right)
    val up = stringResource(R.string.l2d_dir_up)
    val down = stringResource(R.string.l2d_dir_down)
    fun step(dx: Float, dy: Float): Boolean {
        send((nowX + dx).coerceIn(-1f, 1f), (nowY + dy).coerceIn(-1f, 1f), false)
        end()
        return true
    }
    Column(Modifier.weight(1f), horizontalAlignment = Alignment.CenterHorizontally) {
        Canvas(
            Modifier.fillMaxWidth().height(132.dp).clip(RoundedCornerShape(12.dp)).background(AureaColors.Chip)
                .border(1.dp, AureaColors.Muted.copy(alpha = 0.25f), RoundedCornerShape(12.dp))
                .testTag(tag)
                .semantics {
                    contentDescription = label
                    stateDescription = state
                    customActions = listOf(
                        CustomAccessibilityAction(left) { step(-0.2f, 0f) }, CustomAccessibilityAction(right) { step(0.2f, 0f) },
                        CustomAccessibilityAction(up) { step(0f, -0.2f) }, CustomAccessibilityAction(down) { step(0f, 0.2f) },
                        CustomAccessibilityAction(center) { send(0f, 0f, false); end(); true },
                    )
                }
                .pointerInput(Unit) {
                    var lastTap = 0L
                    awaitEachGesture {
                        // Consome já no toque: o painel não rola por baixo do quadro.
                        val first = awaitFirstDown(requireUnconsumed = false)
                        first.consume()
                        val fromX = nowX
                        val fromY = nowY
                        val reachX = size.width * 0.42f
                        val reachY = size.height * 0.42f
                        var moved = false
                        var sent = false
                        while (true) {
                            val change = awaitPointerEvent().changes.firstOrNull { it.id == first.id } ?: break
                            change.consume()
                            if (!change.pressed) break
                            val d = change.position - first.position
                            if (!moved && d.getDistance() < viewConfiguration.touchSlop * 0.5f) continue
                            moved = true
                            // O ponto anda junto com o dedo, sem pular para debaixo dele.
                            send((fromX + d.x / reachX).coerceIn(-1f, 1f), (fromY + d.y / reachY).coerceIn(-1f, 1f), sent)
                            sent = true
                        }
                        if (moved) {
                            lastTap = 0L
                            end()
                        } else if (first.uptimeMillis - lastTap < viewConfiguration.doubleTapTimeoutMillis) {
                            lastTap = 0L
                            send(0f, 0f, false)
                            end()
                        } else lastTap = first.uptimeMillis
                    }
                },
        ) {
            val c = Offset(size.width / 2f, size.height / 2f)
            val dot = Offset(c.x + x.coerceIn(-1f, 1f) * size.width * 0.42f, c.y + y.coerceIn(-1f, 1f) * size.height * 0.42f)
            drawLine(line, Offset(c.x, 0f), Offset(c.x, size.height), 1.dp.toPx())
            drawLine(line, Offset(0f, c.y), Offset(size.width, c.y), 1.dp.toPx())
            val r = size.minDimension * 0.3f
            when (figure) {
                PadFigure.Head -> drawHead(c, r, x, y, ink)
                PadFigure.Eyes -> drawEyes(c, r, x, y, ink)
                PadFigure.Hair -> drawHair(c, r, x, y, ink)
                PadFigure.Arm -> drawLimb(Offset(c.x + inward * r * 0.6f, c.y - r * 0.2f), r, -inward,
                    18f + (if (y < 0f) -y * 120f else -y * 60f), x * inward * 100f, ink)
                PadFigure.Leg -> drawLimb(Offset(c.x + inward * r * 0.3f, c.y - r), r, -inward,
                    6f + (-inward * x).let { if (it > 0f) it * 60f else it * 45f }, y * 80f, ink)
            }
            drawCircle(accent.copy(alpha = 0.25f), 15.dp.toPx(), dot)
            drawCircle(accent, 8.dp.toPx(), dot)
        }
        Text(label, Modifier.padding(top = 3.dp),
            style = AureaType.Base.merge(TextStyle(fontSize = 12.sp, fontWeight = FontWeight.W600, color = AureaColors.Text)))
    }
}

/** A cabecinha do quadro: vira e acena junto, para mostrar o que o gesto faz. */
private fun DrawScope.drawHead(c: Offset, r: Float, x: Float, y: Float, ink: Color) {
    val faint = ink.copy(alpha = 0.45f)
    val stroke = Stroke(1.6.dp.toPx(), cap = StrokeCap.Round)
    drawOval(faint, Offset(c.x - r * 0.82f, c.y - r), Size(r * 1.64f, r * 2f), style = stroke)
    val f = Offset(c.x + x * r * 0.42f, c.y + y * r * 0.36f)
    for (s in SIDES) drawOval(faint, Offset(f.x + s * r * 0.32f - r * 0.08f, f.y - r * 0.2f), Size(r * 0.16f, r * 0.3f))
    val mouth = Path().apply {
        moveTo(f.x - r * 0.2f, f.y + r * 0.4f)
        quadraticBezierTo(f.x, f.y + r * 0.54f, f.x + r * 0.2f, f.y + r * 0.4f)
    }
    drawPath(mouth, faint, style = stroke)
}

private fun DrawScope.drawEyes(c: Offset, r: Float, x: Float, y: Float, ink: Color) {
    val faint = ink.copy(alpha = 0.45f)
    val stroke = Stroke(1.6.dp.toPx())
    for (s in SIDES) {
        val e = Offset(c.x + s * r * 0.95f, c.y)
        drawOval(faint, Offset(e.x - r * 0.7f, e.y - r * 0.5f), Size(r * 1.4f, r), style = stroke)
        drawCircle(faint, r * 0.26f, Offset(e.x + x * r * 0.36f, e.y + y * r * 0.2f))
    }
}

/** A cabecinha com três mechas de cada lado, que vão para onde o dedo puxa. */
private fun DrawScope.drawHair(c: Offset, r: Float, x: Float, y: Float, ink: Color) {
    drawHead(c, r * 0.8f, 0f, 0f, ink)
    val stroke = Stroke(2.2.dp.toPx(), cap = StrokeCap.Round)
    for (s in SIDES) for (k in 0..2) {
        val from = Offset(c.x + s * r * (0.35f + 0.16f * k), c.y - r * (0.72f - 0.2f * k))
        val to = Offset(from.x + s * r * 0.35f + x * r * 0.9f, c.y + r * 0.95f + y * r * 0.45f)
        val strand = Path().apply { moveTo(from.x, from.y); quadraticBezierTo(from.x + s * r * 0.35f, c.y, to.x, to.y) }
        drawPath(strand, ink.copy(alpha = 0.45f), style = stroke)
    }
}

/** Braço ou perna de palito: [open] e [bend] em graus, [outward] = lado de fora na tela. */
private fun DrawScope.drawLimb(root: Offset, r: Float, outward: Float, open: Float, bend: Float, ink: Color) {
    val faint = ink.copy(alpha = 0.45f)
    fun along(from: Offset, degrees: Float, length: Float): Offset {
        val a = Math.toRadians(degrees.toDouble())
        return Offset(from.x + outward * length * kotlin.math.sin(a).toFloat(), from.y + length * kotlin.math.cos(a).toFloat())
    }
    val mid = along(root, open, r)
    val end = along(mid, open + bend, r)
    val w = 5.dp.toPx()
    drawLine(faint, root, mid, w, StrokeCap.Round)
    drawLine(faint, mid, end, w, StrokeCap.Round)
    drawCircle(faint, w, root)
    drawCircle(faint, w * 0.9f, end)
}

private val SIDES = floatArrayOf(-1f, 1f)

// --- Expressão ------------------------------------------------------------------------

/** O desenho de cada expressão: olhos, boca e sobrancelhas, na escala dos controles. */
private class MiniFace(@StringRes val label: Int, val eyeL: Float, val eyeR: Float, val smile: Float, val mouth: Float, val browL: Float,
                       val browR: Float, val gaze: Float = 0f, val tilt: Float = 0f)

/** Na ordem de `Engine::character_expression`. */
private val Expressions = listOf(
    MiniFace(R.string.l2d_ex_neutral, 1f, 1f, 0f, 0f, 0f, 0f),
    MiniFace(R.string.l2d_ex_happy, 0.9f, 0.9f, 0.8f, 0f, 0.35f, 0.35f),
    MiniFace(R.string.l2d_ex_laughing, 0f, 0f, 1f, 0.6f, 0.6f, 0.6f),
    MiniFace(R.string.l2d_ex_sad, 0.65f, 0.65f, -0.8f, 0f, 0.45f, 0.45f),
    MiniFace(R.string.l2d_ex_angry, 0.78f, 0.78f, -0.55f, 0f, -1f, -1f),
    MiniFace(R.string.l2d_ex_surprised, 1f, 1f, 0f, 0.75f, 1f, 1f),
    MiniFace(R.string.l2d_ex_shy, 0.72f, 0.72f, 0.4f, 0f, 0f, 0f, gaze = -0.8f, tilt = -10f),
    MiniFace(R.string.l2d_ex_wink, 1f, 0f, 0.6f, 0f, 0.4f, -0.3f, tilt = 8f),
    MiniFace(R.string.l2d_ex_sleepy, 0.28f, 0.28f, 0f, 0f, -0.15f, -0.15f),
    MiniFace(R.string.l2d_ex_smug, 0.9f, 0.75f, 0.45f, 0f, 0.9f, -0.45f, gaze = 0.5f, tilt = -6f),
)

/** Abertura (graus, a partir de "para baixo") de braço, antebraço e perna, esquerda e direita. Na ordem de `Engine::character_body_pose`. */
private class MiniBody(@StringRes val label: Int, val left: Pair<Float, Float>, val right: Pair<Float, Float>, val legs: Float = 6f)

private val BodyPoses = listOf(
    MiniBody(R.string.l2d_bp_drawing, 18f to 10f, 18f to 10f),
    MiniBody(R.string.l2d_bp_open, 86f to 88f, 86f to 88f),
    MiniBody(R.string.l2d_bp_up, 148f to 170f, 148f to 170f),
    MiniBody(R.string.l2d_bp_wave, 18f to 10f, 70f to 168f),
    MiniBody(R.string.l2d_bp_waist, 42f to -48f, 42f to -48f),
    MiniBody(R.string.l2d_bp_step, 20f to 12f, 20f to 12f, legs = 20f),
)

private fun DrawScope.drawBody(b: MiniBody, ink: Color) {
    val u = size.minDimension
    val c = center.x
    val w = 2.4.dp.toPx()
    drawCircle(ink, u * 0.12f, Offset(c, u * 0.14f))
    drawLine(ink, Offset(c, u * 0.3f), Offset(c, u * 0.6f), w * 1.6f, StrokeCap.Round)
    fun line(from: Offset, side: Float, degrees: Float, length: Float): Offset {
        val a = Math.toRadians(degrees.toDouble())
        val to = Offset(from.x + side * length * kotlin.math.sin(a).toFloat(), from.y + length * kotlin.math.cos(a).toFloat())
        drawLine(ink, from, to, w, StrokeCap.Round)
        return to
    }
    for (s in SIDES) {
        val arm = if (s < 0) b.left else b.right
        line(line(Offset(c + s * u * 0.07f, u * 0.32f), s, arm.first, u * 0.18f), s, arm.second, u * 0.18f)
        line(Offset(c + s * u * 0.04f, u * 0.62f), s, b.legs, u * 0.34f)
    }
}

@Composable
private fun ExpressionFace(store: EditorStore, layer: Long, info: CharacterInfo) {
    if (info.arms || info.legs) {
        KitTitle(stringResource(R.string.l2d_body_poses))
        Row(Modifier.fillMaxWidth().padding(bottom = 6.dp), horizontalArrangement = Arrangement.spacedBy(5.dp)) {
            BodyPoses.forEachIndexed { index, pose ->
                val name = stringResource(pose.label)
                val ink = AureaColors.Text
                Column(
                    Modifier.weight(1f).height(78.dp).clip(RoundedCornerShape(10.dp)).background(AureaColors.Chip)
                        .testTag("live2d.pose.$index").semantics(mergeDescendants = true) { contentDescription = name }
                        .tocavel(shrink = 0.96f, haptic = true, role = Role.Button) { store.characterBodyPose(layer, index) }
                        .padding(vertical = 5.dp, horizontal = 2.dp),
                    horizontalAlignment = Alignment.CenterHorizontally, verticalArrangement = Arrangement.Center,
                ) {
                    Canvas(Modifier.size(42.dp)) { drawBody(pose, ink) }
                    Spacer(Modifier.height(3.dp))
                    Text(name, maxLines = 1, overflow = TextOverflow.Ellipsis, textAlign = TextAlign.Center,
                        style = AureaType.Base.merge(TextStyle(fontSize = 10.sp, fontWeight = FontWeight.W600, color = ink)))
                }
            }
        }
        KitTitle(stringResource(R.string.l2d_face_poses))
    }
    KitHint(stringResource(R.string.l2d_expression_hint))
    Spacer(Modifier.height(6.dp))
    Expressions.chunked(5).forEachIndexed { rowIndex, row ->
        Row(Modifier.fillMaxWidth().padding(bottom = 6.dp), horizontalArrangement = Arrangement.spacedBy(6.dp)) {
            row.forEachIndexed { i, face ->
                val index = rowIndex * 5 + i
                val name = stringResource(face.label)
                val ink = AureaColors.Text
                Column(
                    Modifier.weight(1f).height(78.dp).clip(RoundedCornerShape(10.dp)).background(AureaColors.Chip)
                        .testTag("live2d.expressao.$index").semantics(mergeDescendants = true) { contentDescription = name }
                        .tocavel(shrink = 0.96f, haptic = true, role = Role.Button) { store.characterExpression(layer, index) }
                        .padding(vertical = 6.dp),
                    horizontalAlignment = Alignment.CenterHorizontally, verticalArrangement = Arrangement.Center,
                ) {
                    Canvas(Modifier.size(40.dp)) { drawMini(face, ink) }
                    Spacer(Modifier.height(3.dp))
                    Text(name, maxLines = 1, overflow = TextOverflow.Ellipsis, textAlign = TextAlign.Center,
                        style = AureaType.Base.merge(TextStyle(fontSize = 10.5.sp, fontWeight = FontWeight.W600, color = ink)))
                }
            }
        }
    }
}

private fun DrawScope.drawMini(f: MiniFace, ink: Color) = rotate(f.tilt) {
    val c = center
    val r = size.minDimension * 0.46f
    val w = Stroke(1.7.dp.toPx(), cap = StrokeCap.Round)
    drawCircle(ink.copy(alpha = 0.12f), r, c)
    drawCircle(ink, r, c, style = w)
    for (s in SIDES) {
        val open = if (s < 0) f.eyeL else f.eyeR
        val brow = if (s < 0) f.browL else f.browR
        val e = Offset(c.x + s * r * 0.38f + f.gaze * r * 0.12f, c.y - r * 0.1f)
        if (open < 0.1f) {
            drawPath(arc(e.x - r * 0.17f, e.y + r * 0.04f, e.x, e.y - r * 0.14f, e.x + r * 0.17f, e.y + r * 0.04f), ink, style = w)
        } else drawOval(ink, Offset(e.x - r * 0.1f, e.y - r * 0.17f * open), Size(r * 0.2f, r * 0.34f * open))
        // Brava: a ponta de dentro desce.
        val by = c.y - r * (0.45f + 0.1f * brow)
        val inner = if (brow < 0f) -brow * r * 0.18f else 0f
        drawLine(ink, Offset(c.x + s * r * 0.55f, by), Offset(c.x + s * r * 0.2f, by + inner), 1.5.dp.toPx(), StrokeCap.Round)
    }
    val m = Offset(c.x, c.y + r * 0.42f)
    if (f.mouth > 0.05f && f.smile > 0.3f) {
        drawPath(arc(m.x - r * 0.32f, m.y - r * 0.08f, m.x, m.y + r * 0.6f, m.x + r * 0.32f, m.y - r * 0.08f).apply { close() }, ink)
    } else if (f.mouth > 0.05f) {
        drawOval(ink, Offset(m.x - r * 0.13f, m.y - r * 0.16f), Size(r * 0.26f, r * 0.36f))
    } else {
        val edge = m.y - f.smile * r * 0.1f
        drawPath(arc(m.x - r * 0.28f, edge, m.x, m.y + f.smile * r * 0.3f, m.x + r * 0.28f, edge), ink, style = w)
    }
}

private fun arc(x0: Float, y0: Float, cx: Float, cy: Float, x1: Float, y1: Float): Path = Path().apply {
    moveTo(x0, y0)
    quadraticBezierTo(cx, cy, x1, y1)
}

// --- Movimento --------------------------------------------------------------------------

/** Na ordem de `Engine::character_motion`. */
private val Motions = listOf(
    R.string.l2d_mv_yes to CupertinoGlyph.CheckmarkAlt, R.string.l2d_mv_no to CupertinoGlyph.Xmark,
    R.string.l2d_mv_talk to CupertinoGlyph.BubbleLeft, R.string.l2d_mv_dance to CupertinoGlyph.MusicNote2,
    R.string.l2d_mv_look to CupertinoGlyph.Eye, R.string.l2d_mv_laugh to CupertinoGlyph.Star,
    R.string.l2d_mv_sway to CupertinoGlyph.ArrowLeftRight, R.string.l2d_mv_shake to CupertinoGlyph.Bolt,
    R.string.l2d_mv_wave to CupertinoGlyph.HandRaised, R.string.l2d_mv_cheer to CupertinoGlyph.Sparkles,
    R.string.l2d_mv_walk to CupertinoGlyph.Hare,
)

@Composable
private fun MotionFace(env: PanelEnv, store: EditorStore, layer: Long, info: CharacterInfo) {
    var seconds by rememberSaveable { mutableFloatStateOf(2f) }
    KitHint(stringResource(R.string.l2d_motion_hint))
    Spacer(Modifier.height(6.dp))
    Motions.chunked(4).forEachIndexed { rowIndex, row ->
        Row(Modifier.fillMaxWidth().padding(bottom = 6.dp), horizontalArrangement = Arrangement.spacedBy(6.dp)) {
            row.forEachIndexed { i, (label, glyph) ->
                val index = rowIndex * 4 + i
                // Acenar e comemorar pedem um braço; andar, as pernas.
                val able = if (index < 8) true else if (index == 10) info.legs else info.arms
                Live2DTile(stringResource(label), glyph, enabled = able, tag = "live2d.movimento.$index") { store.characterMotion(layer, index, seconds) }
            }
            repeat(4 - row.size) { Spacer(Modifier.weight(1f)) }
        }
    }
    if (!info.arms && !info.legs) KitHint(stringResource(R.string.l2d_motion_limbs))
    HumanRow(env, stringResource(R.string.l2d_motion_time), seconds, 0.1f, 0.4f, 30f, "s", 1, 2f,
        onStart = {}, onValue = { seconds = it }, onEnd = {}, onCommit = { seconds = it }, keyTag = "live2d.duracao")
}

// --- Vídeo --------------------------------------------------------------------------------

@Composable
private fun VideoFace(env: PanelEnv, store: EditorStore, layer: Long, info: CharacterInfo) {
    val copy = store.characterCopy
    val gallery = rememberLauncherForActivityResult(ActivityResultContracts.PickVisualMedia()) { uri ->
        if (uri != null) store.characterCopyFile(layer, uri)
    }
    if (copy.running) {
        Text(stringResource(R.string.l2d_video_reading, (copy.progress * 100).toInt()),
            Modifier.fillMaxWidth().padding(vertical = 8.dp).semantics { liveRegion = LiveRegionMode.Polite }.testTag("live2d.video.lendo"),
            textAlign = TextAlign.Center,
            style = AureaType.Base.merge(TextStyle(fontSize = 15.sp, fontWeight = FontWeight.W700, color = AureaColors.Text)))
        LinearProgressIndicator(progress = { copy.progress }, modifier = Modifier.fillMaxWidth(), color = AureaColors.Accent, trackColor = AureaColors.Chip)
        Spacer(Modifier.height(10.dp))
        Row(Modifier.fillMaxWidth()) {
            Live2DTile(stringResource(R.string.common_cancel), CupertinoGlyph.Xmark, tag = "live2d.video.cancelar") { copy.cancel() }
        }
        return
    }
    KitHint(stringResource(R.string.l2d_video_hint))
    copy.error?.let {
        Text(stringResource(it), Modifier.padding(top = 6.dp).semantics { liveRegion = LiveRegionMode.Polite }.testTag("live2d.video.erro"),
            style = AureaType.Base.merge(TextStyle(fontSize = 13.sp, fontWeight = FontWeight.W600, color = AureaColors.Accent)))
    }
    Spacer(Modifier.height(8.dp))
    Row(Modifier.fillMaxWidth()) {
        Live2DTile(stringResource(R.string.l2d_video_gallery), CupertinoGlyph.PhotoOnRectangle, accent = !info.copied, tag = "live2d.video.galeria") {
            gallery.launch(PickVisualMediaRequest(ActivityResultContracts.PickVisualMedia.VideoOnly))
        }
    }
    val videos = store.editingLayers.filter { it.kind == 1 }
    if (videos.isNotEmpty()) {
        KitTitle(stringResource(R.string.l2d_video_timeline))
        videos.take(12).chunked(2).forEach { row ->
            Row(Modifier.fillMaxWidth().padding(bottom = 6.dp), horizontalArrangement = Arrangement.spacedBy(6.dp)) {
                row.forEach { v ->
                    Live2DTile(v.name?.ifBlank { null } ?: stringResource(R.string.target_video), CupertinoGlyph.Videocam, tag = "live2d.video.camada") {
                        store.characterCopyLayer(layer, v.id)
                    }
                }
                if (row.size == 1) Spacer(Modifier.weight(1f))
            }
        }
    }
    if (!info.copied) return
    KitTitle(stringResource(R.string.l2d_video_tune))
    CopyPercent(env, store, layer, R.string.l2d_strength, copy.strength, 200f, 100f, "live2d.intensidade") { copy.strength = it }
    CopyPercent(env, store, layer, R.string.l2d_smooth, copy.smoothing, 100f, 40f, "live2d.suavidade") { copy.smoothing = it }
    CopyToggle(store, layer, R.string.l2d_mirror, copy.mirror, "live2d.espelhar") { copy.mirror = it }
    CopyToggle(store, layer, R.string.l2d_pad_head, copy.head, "live2d.copiar.cabeca") { copy.head = it }
    CopyToggle(store, layer, R.string.l2d_copy_eyes, copy.eyes, "live2d.copiar.olhos") { copy.eyes = it }
    CopyToggle(store, layer, R.string.l2d_mouth, copy.mouth, "live2d.copiar.boca") { copy.mouth = it }
    CopyToggle(store, layer, R.string.l2d_brows, copy.brows, "live2d.copiar.sobrancelhas") { copy.brows = it }
    CopyToggle(store, layer, R.string.l2d_sway, copy.body, "live2d.copiar.corpo") { copy.body = it }
}

/** Ajuste do movimento copiado: refaz os keyframes ao soltar, sem ler o vídeo de novo. */
@Composable
private fun CopyPercent(env: PanelEnv, store: EditorStore, layer: Long, @StringRes label: Int, value: Float, max: Float, default: Float, tag: String,
                        set: (Float) -> Unit) {
    HumanRow(env, stringResource(label), value, 1f, 0f, max, "%", 0, default,
        onStart = {}, onValue = set, onEnd = { store.characterCopy.retune(layer) },
        onCommit = { set(it); store.characterCopy.retune(layer) }, keyTag = tag)
}

@Composable
private fun CopyToggle(store: EditorStore, layer: Long, @StringRes label: Int, on: Boolean, tag: String, set: (Boolean) -> Unit) {
    ToggleLine(stringResource(label), on, Modifier.testTag(tag)) { set(it); store.characterCopy.retune(layer) }
}

// --- Ajustes --------------------------------------------------------------------------------

/** O que mexe sem keyframe: piscar, balançar e respirar, com os valores de fábrica do motor (character_create). */
private val AliveParams = intArrayOf(CharacterParam.BLINK, CharacterParam.IDLE, CharacterParam.BREATH)
private val AliveDefaults = floatArrayOf(1f, 0.7f, 0.5f)

@Composable
private fun AdjustFace(env: PanelEnv, store: EditorStore, layer: Long, info: CharacterInfo) {
    val alive = AliveParams.any { info[it] > 0f }
    ToggleLine(stringResource(R.string.l2d_alive), alive, Modifier.testTag("live2d.sozinho")) { on ->
        // Um toque = um passo de desfazer: os três juntos, no valor de fábrica ou em zero.
        store.characterSet(layer, AliveParams, if (on) AliveDefaults else FloatArray(AliveParams.size), false)
        store.rigGestureEnd()
    }
    KitHint(stringResource(if (alive) R.string.l2d_alive_hint else R.string.l2d_alive_off))
    Percent(env, store, layer, R.string.l2d_blink, info[CharacterParam.BLINK], 0f, 1f, "live2d.piscar", CharacterParam.BLINK)
    Percent(env, store, layer, R.string.l2d_idle, info[CharacterParam.IDLE], 0f, 0.7f, "live2d.balancar", CharacterParam.IDLE)
    Percent(env, store, layer, R.string.l2d_breath, info[CharacterParam.BREATH], 0f, 0.5f, "live2d.respirar", CharacterParam.BREATH)
    Plain(env, store, layer, R.string.l2d_breath_rate, info[CharacterParam.BREATH_RATE], 4f, 40f, 14f, "", "live2d.ritmo", CharacterParam.BREATH_RATE)
    Spacer(Modifier.height(6.dp))
    Row(Modifier.fillMaxWidth(), horizontalArrangement = Arrangement.spacedBy(6.dp)) {
        if (info.split) {
            Live2DTile(stringResource(R.string.l2d_fix), CupertinoGlyph.Paintbrush, accent = true, tag = "live2d.corrigir") { store.characterParts.open(layer) }
            if (store.editingLayers.firstOrNull { it.id == layer }?.kind == 12)
                Live2DTile(stringResource(R.string.l2d_open_layers), CupertinoGlyph.RectangleStack, tag = "live2d.partes") { store.openPrecomp(layer) }
        } else {
            Live2DTile(stringResource(R.string.face_rig_split), CupertinoGlyph.RectangleStack, accent = true, tag = "live2d.separar") {
                store.characterCreate(layer)
            }
            Live2DTile(stringResource(R.string.face_rig_adjust), CupertinoGlyph.HandRaised, tag = "live2d.pontos") { openPoints(env, store) }
        }
        Live2DTile(stringResource(R.string.l2d_clear), CupertinoGlyph.Trash, enabled = info.animated, tag = "live2d.limpar") {
            store.characterClearKeys(layer)
        }
    }
}

/** O bloco de ação dos painéis do Aurea (ícone + nome, 60 dp; [accent] = a ação principal). */
@Composable
private fun RowScope.Live2DTile(label: String, glyph: Char, enabled: Boolean = true, accent: Boolean = false, tag: String, weight: Float = 1f,
                                onClick: () -> Unit) {
    val tint = when {
        !enabled -> AureaColors.RailDisabled
        accent -> AureaColors.Accent
        else -> AureaColors.Text
    }
    Column(
        Modifier
            .weight(weight)
            .height(60.dp)
            .clip(RoundedCornerShape(10.dp))
            .background(if (accent && enabled) AureaColors.AccentDim else AureaColors.Chip)
            .then(if (accent && enabled) Modifier.border(1.5.dp, AureaColors.Accent, RoundedCornerShape(10.dp)) else Modifier)
            .testTag(tag)
            .semantics { contentDescription = label; if (!enabled) disabled() }
            .then(if (enabled) Modifier.tocavel(shrink = 1f, haptic = true, role = Role.Button, onClick = onClick) else Modifier)
            .padding(horizontal = 4.dp, vertical = 6.dp),
        horizontalAlignment = Alignment.CenterHorizontally,
        verticalArrangement = Arrangement.Center,
    ) {
        CupertinoIcon(glyph, 20.dp, tint)
        Spacer(Modifier.height(4.dp))
        Text(label, maxLines = 2, overflow = TextOverflow.Ellipsis, textAlign = TextAlign.Center,
            style = AureaType.Base.merge(TextStyle(fontSize = 10.5.sp, lineHeight = 12.sp, fontWeight = FontWeight.W600, color = tint)))
    }
}
