package com.aurea.aurea.editor

import androidx.compose.foundation.background
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.Spacer
import androidx.compose.foundation.layout.fillMaxHeight
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.height
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.size
import androidx.compose.foundation.layout.width
import androidx.compose.foundation.rememberScrollState
import androidx.compose.foundation.verticalScroll
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.runtime.DisposableEffect
import androidx.compose.runtime.derivedStateOf
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableIntStateOf
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.remember
import androidx.compose.runtime.saveable.rememberSaveable
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.platform.testTag
import androidx.compose.ui.res.stringResource
import androidx.compose.ui.semantics.Role
import androidx.compose.ui.semantics.contentDescription
import androidx.compose.ui.semantics.selected
import androidx.compose.ui.semantics.semantics
import androidx.compose.ui.semantics.stateDescription
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.text.style.TextAlign
import androidx.compose.ui.text.style.TextOverflow
import androidx.compose.ui.unit.dp
import com.aurea.aurea.R
import com.aurea.aurea.editor.panels.CameraScaleFace
import com.aurea.aurea.editor.panels.EditorPanel
import com.aurea.aurea.editor.panels.HumanRow
import com.aurea.aurea.editor.panels.PanelEnv
import com.aurea.aurea.editor.panels.TransformTab
import com.aurea.aurea.editor.panels.cameraTrackLook
import com.aurea.aurea.editor.panels.curveStart
import com.aurea.aurea.editor.panels.curveTrack
import com.aurea.aurea.editor.panels.openTrackCurve
import com.aurea.aurea.editor.panels.primaryKeys
import com.aurea.aurea.editor.panels.resetTransformFace
import com.aurea.aurea.editor.panels.transformKeyProperties
import com.aurea.aurea.editor.panels.transformLook
import com.aurea.aurea.editor.panels.transformTrack
import com.aurea.aurea.editor.panels.uses3D
import com.aurea.aurea.engine.AureaEngine
import com.aurea.aurea.engine.TrackKey
import com.aurea.aurea.engine.TrackProperty
import com.aurea.aurea.state.EditorStore
import com.aurea.aurea.ui.ds.AnchoredMenu
import com.aurea.aurea.ui.ds.AureaToggle
import com.aurea.aurea.ui.ds.KeyframeDiamondIcon
import com.aurea.aurea.ui.ds.KeyframeLook
import com.aurea.aurea.ui.ds.MenuEntry
import com.aurea.aurea.ui.theme.AureaColors
import com.aurea.aurea.ui.theme.AureaType
import com.aurea.aurea.ui.theme.LayerType
import com.aurea.aurea.ui.theme.tocavel
import kotlin.math.max
import kotlin.math.roundToInt

// =============================================================================
//  OS PAINÉIS PRÓPRIOS DO ESTÚDIO (1.1.5): Transformar, com uma régua por eixo, e
//  Som (Volume ou Suavizar). Os outros são os painéis do AUREA na mesma moldura.
// =============================================================================

/** O que o rodapé pediu aos painéis. */
internal object StudioRequests {
    var fades by mutableStateOf(false)
    /** Aba de Editar texto (Fonte, Estilo, Tipografia, Animação) e o cartão de animação aberto. */
    var textTab by mutableIntStateOf(0)
    var textMotion by mutableIntStateOf(0)
    /** Aba de Transformar pedida por atalho (Aurea PC); o painel atende e limpa. */
    var transformTab by mutableStateOf<TransformTab?>(null)
}

private val StudioFaces = listOf(
    TransformTab.Mover to R.string.studio_position,
    TransformTab.Escalar to R.string.om_ap_tf_scale,
    TransformTab.Girar to R.string.studio_rotation,
    TransformTab.Inclinar to R.string.studio_skew,
    TransformTab.Pivo to R.string.studio_anchor,
)

/** O ângulo do desfoque de movimento da camada escolhida (0 = desligado). */
internal fun studioBlurAngle(store: EditorStore): Int {
    if (store.detail?.motionBlur != true || !store.compMotionBlur) return 0
    return (store.layerMotionBlurLength * store.shutterAngle).roundToInt()
}

/** Liga o desfoque da camada em [angle] graus; liga também o da composição, sem mexer no obturador dela. */
internal fun setStudioBlurAngle(store: EditorStore, layer: Long, angle: Int) {
    val on = store.detail?.motionBlur == true
    if (angle == 0) { if (on) store.setLayerMotionBlur(layer, false); return }
    store.beginGesture("desfoque de movimento")
    if (!store.compMotionBlur) store.setCompositionMotionBlur(true)
    if (!on) store.setLayerMotionBlur(layer, true)
    store.changeLayerMotionBlurLength(angle / max(1f, store.shutterAngle))
    store.endGesture()
}

/** O botão do desfoque com o menu 0/90/180/270/360, usado na barra da camada e em Transformar. */
@Composable
internal fun StudioBlurButton(store: EditorStore, tag: String) {
    var menu by remember { mutableStateOf(false) }
    val layer = store.primary ?: return
    val angle = studioBlurAngle(store)
    val label = stringResource(R.string.panel_desfoque_movimento)
    val enabled = store.detail?.locked != true
    Box {
        Box(
            Modifier.size(44.dp).testTag(tag).semantics { contentDescription = label; stateDescription = "$angle°"; selected = angle > 0 }
                .tocavel(enabled = enabled) { menu = true },
            contentAlignment = Alignment.Center,
        ) { EditToolIcon(EditIcon.MotionBlur, if (!enabled) AureaColors.Disabled else if (angle > 0) AureaColors.Accent else AureaColors.Text, 21.dp) }
        AnchoredMenu(menu, { menu = false }, listOf(0, 90, 180, 270, 360).map { value ->
            MenuEntry.Item("$value°", selected = value == angle, tag = "$tag.$value") { setStudioBlurAngle(store, layer, value) }
        }, width = 120.dp)
    }
}

/** A barra do painel: à esquerda o que a tela pedir, no meio curva + keyframe, à direita restaurar. */
@Composable
private fun StudioKeyBar(look: KeyframeLook, curveReady: Boolean, onCurve: () -> Unit, onKey: () -> Unit, onReset: () -> Unit, leading: @Composable () -> Unit) {
    val curve = stringResource(R.string.panel_curva)
    val key = stringResource(if (look == KeyframeLook.KeyHere) R.string.panel_tirar_keyframe_daqui else R.string.panel_marcar_keyframe_aqui)
    val reset = stringResource(R.string.studio_reset)
    Box(Modifier.fillMaxWidth().height(44.dp).background(AureaColors.EditorBar).padding(horizontal = 8.dp)) {
        Box(Modifier.align(Alignment.CenterStart)) { leading() }
        Row(Modifier.align(Alignment.Center)) {
            Box(Modifier.size(48.dp, 44.dp).testTag("studio.curve").semantics { contentDescription = curve }.tocavel(enabled = curveReady, onClick = onCurve),
                contentAlignment = Alignment.Center) { EditToolIcon(EditIcon.Curve, if (curveReady) AureaColors.Text else AureaColors.Disabled, 21.dp) }
            Box(Modifier.size(48.dp, 44.dp).testTag("studio.key").semantics { contentDescription = key }.tocavel(haptic = true, onClick = onKey),
                contentAlignment = Alignment.Center) { KeyframeDiamondIcon(look, enabled = true) }
        }
        Box(Modifier.align(Alignment.CenterEnd).size(44.dp).testTag("studio.reset").semantics { contentDescription = reset }.tocavel(onClick = onReset),
            contentAlignment = Alignment.Center) { EditToolIcon(EditIcon.Reset, AureaColors.Text, 20.dp) }
    }
}

@Composable
internal fun StudioTabs(labels: List<String>, current: Int, tag: String, onPick: (Int) -> Unit) {
    Row(Modifier.fillMaxWidth().height(40.dp).background(AureaColors.EditorBar)) {
        labels.forEachIndexed { i, label ->
            val on = i == current
            Box(
                Modifier.weight(1f).fillMaxHeight().testTag("$tag.$i").semantics { selected = on }.tocavel(shrink = 1f, role = Role.Tab) { onPick(i) },
                contentAlignment = Alignment.Center,
            ) {
                Text(label, style = AureaType.of(12f, if (on) FontWeight.W700 else FontWeight.W500, color = if (on) AureaColors.Accent else AureaColors.Text),
                    maxLines = 1, overflow = TextOverflow.Ellipsis, textAlign = TextAlign.Center, modifier = Modifier.padding(horizontal = 2.dp))
                if (on) Box(Modifier.align(Alignment.BottomCenter).width(24.dp).height(2.dp).background(AureaColors.Accent))
            }
        }
    }
}

/** Transformar da Edição: aba por grupo e uma régua por eixo (Z quando a camada usa 3D). */
@Composable
internal fun StudioTransformPanel(env: PanelEnv) {
    val store = env.store
    val detail = store.detail ?: return
    val camera = detail.kind == LayerType.Camera.kind
    val faces = if (camera) StudioFaces.filter { it.first != TransformTab.Inclinar } else StudioFaces
    var picked by rememberSaveable { mutableIntStateOf(0) }
    val asked = StudioRequests.transformTab
    LaunchedEffect(asked) {
        if (asked == null) return@LaunchedEffect
        faces.indexOfFirst { it.first == asked }.let { if (it >= 0) picked = it }
        StudioRequests.transformTab = null
    }
    val index = picked.coerceIn(0, faces.lastIndex)
    val face = faces[index].first
    val show3D by remember(store) { derivedStateOf { uses3D(store.detail) } }
    val lens = camera && face == TransformTab.Escalar
    val props = if (lens) intArrayOf(TrackProperty.FOCAL_LENGTH) else transformKeyProperties(face, show3D)
    DisposableEffect(store, store.projectGeneration, store.composition?.id, store.primary, face, show3D) {
        store.timelineFocus = props.map { TrackKey(it) }
        onDispose { store.timelineFocus = null }
    }
    val look by remember(store, face, show3D, lens) {
        derivedStateOf { if (lens) cameraTrackLook(store, TrackProperty.FOCAL_LENGTH) else transformLook(store.detail, props) }
    }
    val curveKeys by remember(store, face, show3D, lens) { derivedStateOf { curveTrack(props.map { store.primaryKeys().transformTrack(it) }) } }
    val start = store.curveStart(curveKeys)
    Column(Modifier.fillMaxSize().testTag("studio.transform")) {
        StudioTabs(faces.map { stringResource(it.second) }, index, "studio.transform.tab") { picked = it }
        if (lens) Column(Modifier.weight(1f).fillMaxWidth()) { CameraScaleFace(env) }
        else Column(Modifier.weight(1f).fillMaxWidth().verticalScroll(rememberScrollState()).padding(horizontal = 10.dp, vertical = 6.dp)) {
            StudioAxes(env, face, props)
        }
        StudioKeyBar(look, start != null,
            onCurve = {
                val layer = store.primary
                val from = store.curveStart(curveKeys)
                if (layer != null && from != null) { store.selectKeyframe(layer, from); env.onOpenPanel(EditorPanel.Curve) }
            },
            onKey = { if (lens) store.toggleCameraLensKey(EditorStore.CAMERA_LENS_FOCAL) else store.toggleTransformKeyframe(props) },
            onReset = { resetTransformFace(store, face, show3D, camera) },
        ) { StudioBlurButton(store, "studio.transform.blur") }
    }
}

@Composable
private fun StudioAxes(env: PanelEnv, face: TransformTab, props: IntArray) {
    val store = env.store
    val d = store.detail ?: return
    val percent = face == TransformTab.Escalar
    val values = when (face) {
        TransformTab.Mover -> d.position
        TransformTab.Escalar -> d.scale.map { it * 100f }
        TransformTab.Girar -> d.rotation
        TransformTab.Inclinar -> d.skew
        else -> d.anchor
    }
    val unit = when (face) { TransformTab.Escalar -> "%"; TransformTab.Girar, TransformTab.Inclinar -> "°"; else -> "px" }
    val step = when (face) { TransformTab.Escalar, TransformTab.Girar -> 0.5f; TransformTab.Inclinar -> 0.2f; else -> 1f }
    var active by remember(d.id, face) { mutableIntStateOf(0) }
    // A escala presa parte sempre do começo do gesto: não acumula arredondamento.
    val from = remember(d.id) { FloatArray(3) { 1f } }
    fun hold() { store.detail?.scale?.forEachIndexed { i, v -> if (i < 3) from[i] = v } }
    fun write(axis: Int, property: Int, shown: Float) {
        if (!shown.isFinite()) return
        val v = if (percent) shown / 100f else shown
        if (!percent || !store.scaleAxesLinked) { store.setTransform(property, v); return }
        val base = from[axis]
        val depth = props.size == 3
        when {
            depth && base != 0f -> store.setScale3(AureaEngine.gestureScale3D(d.kind, from[0], from[1], from[2], 3, v / base))
            depth -> store.setScale3(floatArrayOf(v, v, v))
            base != 0f -> store.setTransform2(TrackProperty.SCALE_X, from[0] * v / base, TrackProperty.SCALE_Y, from[1] * v / base)
            else -> store.setTransform2(TrackProperty.SCALE_X, v, TrackProperty.SCALE_Y, v)
        }
    }
    val single = face == TransformTab.Girar && props.size == 1
    props.forEachIndexed { i, property ->
        val axis = if (single) 2 else i
        HumanRow(
            env, label = "XYZ"[axis].toString(), value = values.getOrElse(axis) { 0f }, step = step,
            min = Float.NEGATIVE_INFINITY, max = Float.POSITIVE_INFINITY, unit = unit, decimals = 1, default = null,
            onStart = { if (store.playing) store.pause(); hold(); active = i; store.beginGesture("transformar") },
            onValue = { write(axis, property, it) }, onEnd = { store.endGesture() },
            onCommit = { hold(); write(axis, property, it) }, selected = i == active, onSelect = { active = i },
            keyTag = "studio.transform.${face.id}.$axis",
        )
    }
    if (percent) Row(Modifier.fillMaxWidth().height(44.dp), verticalAlignment = Alignment.CenterVertically) {
        EditToolIcon(EditIcon.Link, if (store.scaleAxesLinked) AureaColors.Accent else AureaColors.Muted, 18.dp)
        Spacer(Modifier.width(8.dp))
        Text(stringResource(R.string.om_ap_tf_link), style = AureaType.of(13f), modifier = Modifier.weight(1f))
        AureaToggle(checked = store.scaleAxesLinked, onCheckedChange = { store.scaleAxesLinked = it }, modifier = Modifier.testTag("studio.scale.link"))
    }
}

/** Som da Edição: Volume (0 a 200 %, com keyframe e curva) ou Suavizar (entrada e saída). */
@Composable
internal fun StudioSoundPanel(env: PanelEnv) {
    val store = env.store
    val d = store.detail ?: return
    val fps = store.project.fps.takeIf { it > 0f } ?: 30f
    val fades = StudioRequests.fades
    val keys = store.keysForLayer(d.id).orEmpty().filter { it.property == TrackProperty.AUDIO_VOLUME }
    val volume = stringResource(R.string.panel_volume)
    val look = when {
        fades -> KeyframeLook.None
        keys.any { it.time == d.localPlayhead } -> KeyframeLook.KeyHere
        d.volumeAnimated -> KeyframeLook.Animated
        else -> KeyframeLook.None
    }
    DisposableEffect(store, store.primary, fades) {
        store.timelineFocus = if (fades) null else listOf(TrackKey(TrackProperty.AUDIO_VOLUME))
        onDispose { store.timelineFocus = null }
    }
    Column(Modifier.fillMaxSize().testTag("studio.sound")) {
        StudioTabs(listOf(volume, stringResource(R.string.studio_fade)), if (fades) 1 else 0, "studio.sound.tab") { StudioRequests.fades = it == 1 }
        Column(Modifier.weight(1f).fillMaxWidth().verticalScroll(rememberScrollState()).padding(horizontal = 10.dp, vertical = 6.dp)) {
            if (fades) {
                val longest = max(0f, (d.endFrame - d.startFrame) / fps / 2f)
                listOf(true to R.string.panel_entrada_suave, false to R.string.panel_saida_suave).forEach { (fadeIn, label) ->
                    fun write(seconds: Float) = store.setAudioFade(fadeIn, (seconds * fps).roundToInt())
                    HumanRow(env, stringResource(label), (if (fadeIn) d.audioFadeIn else d.audioFadeOut) / fps, 0.02f, 0f, longest, "s", 2, 0f,
                        onStart = { store.beginGesture("suavizar som") }, onValue = ::write, onEnd = { store.endGesture() }, onCommit = ::write,
                        keyTag = if (fadeIn) "studio.sound.in" else "studio.sound.out")
                }
            } else {
                fun write(percent: Float) = store.setAudioVolume(percent / 100f)
                HumanRow(env, volume, d.audioVolume * 100f, 0.5f, 0f, 200f, "%", 0, 100f,
                    onStart = { store.beginGesture("volume") }, onValue = ::write, onEnd = { store.endGesture() }, onCommit = ::write,
                    selected = true, keyTag = "studio.sound.volume")
                Row(Modifier.fillMaxWidth().height(44.dp), verticalAlignment = Alignment.CenterVertically) {
                    Text(stringResource(R.string.panel_mudo), style = AureaType.of(13f), modifier = Modifier.weight(1f))
                    AureaToggle(checked = d.audioMuted, onCheckedChange = { store.setAudioMuted(it) }, modifier = Modifier.testTag("studio.sound.mute"))
                }
            }
        }
        if (!fades) StudioKeyBar(look, keys.size >= 2, onCurve = { openTrackCurve(env, TrackProperty.AUDIO_VOLUME) },
            onKey = { store.toggleVolumeKeyframe() }, onReset = { store.setAudioVolume(1f) }) {}
    }
}
