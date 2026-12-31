package com.aurea.aurea.editor.panels

import androidx.compose.foundation.layout.offset
import com.aurea.aurea.ui.theme.AureaSkin
import androidx.annotation.StringRes
import androidx.compose.foundation.background
import androidx.compose.foundation.horizontalScroll
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.BoxScope
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.ColumnScope
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.Spacer
import androidx.compose.foundation.layout.fillMaxHeight
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.height
import androidx.compose.foundation.layout.heightIn
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.width
import androidx.compose.foundation.rememberScrollState
import androidx.compose.foundation.selection.toggleable
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.foundation.verticalScroll
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.runtime.DisposableEffect
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.derivedStateOf
import androidx.compose.runtime.getValue
import androidx.compose.runtime.key
import androidx.compose.runtime.mutableIntStateOf
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.saveable.rememberSaveable
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.clip
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.graphics.Shape
import androidx.compose.ui.platform.LocalContext
import androidx.compose.ui.platform.testTag
import androidx.compose.ui.res.stringResource
import androidx.compose.ui.semantics.collapse
import androidx.compose.ui.semantics.contentDescription
import androidx.compose.ui.semantics.expand
import androidx.compose.ui.semantics.onClick
import androidx.compose.ui.semantics.selected
import androidx.compose.ui.semantics.semantics
import androidx.compose.ui.semantics.stateDescription
import androidx.compose.ui.text.TextStyle
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.text.style.TextAlign
import androidx.compose.ui.text.style.TextDirection
import androidx.compose.ui.text.style.TextOverflow
import androidx.compose.ui.unit.dp
import androidx.compose.ui.unit.sp
import com.aurea.aurea.R
import com.aurea.aurea.engine.ExpressionLook
import com.aurea.aurea.engine.LayerDetail
import com.aurea.aurea.engine.TrackKey
import com.aurea.aurea.engine.TrackProperty
import com.aurea.aurea.state.EditorStore
import com.aurea.aurea.ui.ds.KeyframeLook
import com.aurea.aurea.ui.ds.KeypadRequest
import com.aurea.aurea.ui.ds.MenuEntry
import com.aurea.aurea.ui.ds.numeroPtBr
import com.aurea.aurea.ui.theme.AureaColors
import com.aurea.aurea.ui.theme.AureaType
import com.aurea.aurea.ui.theme.CupertinoGlyph
import com.aurea.aurea.ui.theme.CupertinoIcon
import com.aurea.aurea.ui.theme.LayerType
import com.aurea.aurea.ui.theme.tocavel
import kotlin.math.abs
import kotlin.math.max
import kotlin.math.min
import kotlin.math.roundToInt
import kotlin.math.roundToLong

/**
 * As faces de Transformar (Omega 0.3.2, área 05, P0-2). Na tela: **Mover ⇄ Pivô**
 * (a mesma aba; o 2º toque troca), **Girar**, **Escala** e **Inclinar** (não na
 * câmera). Desfoque de movimento (botão da barra da camada) e Animadores
 * (navegador de Efeitos › Funções do Aurea) são extras do AUREA: abrem esta
 * moldura já na face deles (Funções, 13/11/2026; antes, pelo ⋯).
 * [Opacidade] saiu (fica em Mesclagem e opacidade) e [Lente] saiu para Opções da
 * câmera; os dois continuam aqui por compatibilidade (testes, pedidos antigos) e
 * a tela devolve para Mover se alguém pedir.
 *
 * [title] vai para o cabeçalho ("Transformar · Mover"); [props] é o grupo que o
 * losango crava no 2D (vazio = face sem keyframe); [id] é o id da aba na moldura.
 */
enum class TransformTab(@StringRes val title: Int, val props: IntArray, val id: String) {
    Mover(R.string.om_ap_tf_move, intArrayOf(TrackProperty.POSITION_X, TrackProperty.POSITION_Y), "move"),
    Escalar(R.string.om_ap_tf_scale, intArrayOf(TrackProperty.SCALE_X, TrackProperty.SCALE_Y), "scale"),
    Girar(R.string.om_ap_tf_rotate, intArrayOf(TrackProperty.ROTATION_Z), "rotate"),
    /** Fora da tela desde a Omega (Mesclagem e opacidade). */
    Opacidade(R.string.panel_opacidade, intArrayOf(TrackProperty.OPACITY), "opacity"),
    Pivo(R.string.om_ap_tf_pivot, intArrayOf(TrackProperty.ANCHOR_X, TrackProperty.ANCHOR_Y), "pivot"),
    Desfoque(R.string.panel_desfoque_movimento, intArrayOf(), "motionblur"),
    /** Animadores da camada (entrada/saída/wiggle; ◇ por linha, dentro do cartão). */
    Animadores(R.string.la_animators, intArrayOf(), "animators"),
    /** Fora da tela desde a Omega (Opções da câmera, [CameraOptionsPanel]). */
    Lente(R.string.lens_title, intArrayOf(), "lens"),
    /** Inclinação X/Y em graus (trilhas SkewX 13 / SkewY 14; core/LayerSkew.hpp). */
    Inclinar(R.string.om_ap_tf_skew, intArrayOf(TrackProperty.SKEW_X, TrackProperty.SKEW_Y), "skew");

    companion object {
        fun byId(id: String): TransformTab? = entries.firstOrNull { it.id == id }
    }
}

private val RotationProps = intArrayOf(TrackProperty.ROTATION_X, TrackProperty.ROTATION_Y, TrackProperty.ROTATION_Z)

/** The rail diamond keys every axis exposed by the current dimension mode. */
internal fun transformKeyProperties(tab: TransformTab, threeD: Boolean, axis: Int = 2): IntArray = when {
    tab == TransformTab.Girar -> if (threeD) RotationProps.copyOf() else intArrayOf(RotationProps[2])
    threeD && tab == TransformTab.Mover -> intArrayOf(TrackProperty.POSITION_X, TrackProperty.POSITION_Y, TrackProperty.POSITION_Z)
    threeD && tab == TransformTab.Escalar -> intArrayOf(TrackProperty.SCALE_X, TrackProperty.SCALE_Y, TrackProperty.SCALE_Z)
    threeD && tab == TransformTab.Pivo -> intArrayOf(TrackProperty.ANCHOR_X, TrackProperty.ANCHOR_Y, TrackProperty.ANCHOR_Z)
    else -> tab.props
}

/**
 * X/Y/Z SÓ QUANDO SE APLICA: camada 3D de verdade (objeto 3D, câmera, luz, nulo
 * 3D) ou 2D que JÁ usa a terceira dimensão (inclinada em X/Y, com profundidade
 * ou com esses keyframes).
 */
internal fun uses3D(d: com.aurea.aurea.engine.LayerDetail?): Boolean {
    if (d == null) return false
    if (d.kind == LayerType.Model3D.kind || d.kind == LayerType.Camera.kind || d.kind == LayerType.Light.kind) return true
    if (d.flags and com.aurea.aurea.engine.PodLayout.FLAG_FORCE_2D != 0) return false
    if ((d.flags and com.aurea.aurea.engine.PodLayout.FLAG_THREE_D) != 0) return true
    if (abs(d.rotation[0]) > 0.01f || abs(d.rotation[1]) > 0.01f || abs(d.position[2]) > 0.01f) return true
    return d.isAnimated(TrackProperty.ROTATION_X) || d.isAnimated(TrackProperty.ROTATION_Y) || d.isAnimated(TrackProperty.POSITION_Z)
}

internal fun animatorRailTrack(count: Int, focused: TrackKey?, saved: TrackKey?): TrackKey? =
    listOfNotNull(focused, saved).firstOrNull {
        it.property == TrackProperty.LAYER_ANIM_PARAM && it.effectIndex in 0 until count && it.paramIndex in 0..29
    } ?: if (count > 0) TrackKey(TrackProperty.LAYER_ANIM_PARAM, 0, 0) else null

/** A face que a tela mostra para o pedido [tab] (as que saíram voltam para Mover). */
internal fun visibleTransformFace(tab: TransformTab, isCamera: Boolean): TransformTab = when (tab) {
    TransformTab.Opacidade, TransformTab.Lente -> TransformTab.Mover
    TransformTab.Inclinar -> if (isCamera) TransformTab.Mover else tab
    else -> tab
}

/**
 * MOVER E TRANSFORMAR na moldura comum ([PanelFrame], 200 dp): coluna esquerda
 * ‹ · ◆ · curva · = · ⋯, o conteúdo da face e as abas de ícone à direita.
 */
@Composable
internal fun TransformPanel(env: PanelEnv, tab: TransformTab, onTab: (TransformTab) -> Unit) {
    val store = env.store
    TransformPrefs.load(LocalContext.current)
    var wholeText by remember(store.primary) { mutableStateOf(false) }
    // Relatório #24: a animação de texto (entrada, saída, revelação…) do texto 3D fica
    // na mesma face das letras, por letra, sem ir ao menu do texto 2D.
    var lettersAnim by remember(store.primary) { mutableStateOf(false) }
    if (tab == TransformTab.Girar && store.text3d != null && !wholeText) {
        Column(Modifier.fillMaxSize()) {
            Row(Modifier.fillMaxWidth().padding(horizontal = 12.dp), verticalAlignment = Alignment.CenterVertically) {
                Text(stringResource(R.string.t3d_letters), modifier = Modifier.weight(1f), color = AureaColors.Accent)
                androidx.compose.material3.TextButton(onClick = { lettersAnim = !lettersAnim }) {
                    Text(stringResource(if (lettersAnim) R.string.panel_rotacao else R.string.t3a_title))
                }
                androidx.compose.material3.TextButton(onClick = { wholeText = true }) { Text(stringResource(R.string.t3d_whole_object)) }
            }
            if (lettersAnim) {
                Column(Modifier.weight(1f).fillMaxWidth().verticalScroll(rememberScrollState()).padding(horizontal = 12.dp)) {
                    Text3DAnimSection(env, parts = false)
                }
            } else {
                Box(Modifier.weight(1f)) { EffectsPanel(env, focusedType = effectTypeId("aurea.text3d.layout")) }
            }
        }
        return
    }
    val isCamera = store.detail?.kind == LayerType.Camera.kind
    val face = visibleTransformFace(tab, isCamera)
    // 1.2.0 (pedido do dono): o gizmo 3D do palco segue a aba — Mover = setas,
    // Girar = trackball, Escalar = cubos (o resto deixa as setas de mover).
    LaunchedEffect(face) {
        store.followTransformTab(when (face) {
            TransformTab.Girar -> com.aurea.aurea.state.GIZMO_ROTATE
            TransformTab.Escalar -> com.aurea.aurea.state.GIZMO_SCALE
            else -> com.aurea.aurea.state.GIZMO_MOVE
        })
    }
    // UI v2: o palco sabe a aba aberta (StageMath.flowFaceGestures decide os gestos da prévia).
    DisposableEffect(face) {
        com.aurea.aurea.editor.StageTransformFace.id = face.id
        onDispose { com.aurea.aurea.editor.StageTransformFace.id = null }
    }
    LaunchedEffect(tab, isCamera) {
        if (face != tab) {
            onTab(face)
            // Pedido antigo da Lente numa câmera: as opções moram no painel próprio.
            if (tab == TransformTab.Lente && isCamera) env.onOpenPanel(EditorPanel.Camera)
        }
    }
    val show3D by remember(store) { derivedStateOf { uses3D(store.detail) } }
    // Eixo da roda no 3D (padrão Z) e o modo do Mover (XY ou Z): por camada.
    var pickedAxis by rememberSaveable(store.primary) { mutableIntStateOf(2) }
    val axis = if (show3D) pickedAxis.coerceIn(0, 2) else 2
    var moveZ by rememberSaveable(store.primary) { mutableStateOf(false) }
    val cameraScale = isCamera && face == TransformTab.Escalar
    // An explicit Z edit can begin at zero, before the layer is classified as 3D.
    val positionDepth = face == TransformTab.Mover && moveZ
    val keyProps = if (cameraScale) intArrayOf(TrackProperty.FOCAL_LENGTH)
        else transformKeyProperties(face, show3D || positionDepth, axis)
    val props = when {
        cameraScale -> intArrayOf()
        face == TransformTab.Girar -> intArrayOf(RotationProps[axis])
        positionDepth -> intArrayOf(TrackProperty.POSITION_Z)
        else -> face.props
    }
    val layerAnimator = if (face == TransformTab.Animadores) animatorRailTrack(store.layerAnimators.size,
        store.timelineFocus?.singleOrNull(), store.transformAnimatorFocus?.takeIf { it.first == store.primary }?.second) else null
    val textAnimator = store.timelineFocus?.singleOrNull()?.takeIf {
        face == TransformTab.Animadores && it.property == TrackProperty.TEXT_ANIM_PARAM && it.effectIndex in store.textAnimators.indices
    }
    val animator = textAnimator ?: layerAnimator
    DisposableEffect(store, store.projectGeneration, store.composition?.id, store.primary, face, show3D, positionDepth, axis, layerAnimator, cameraScale) {
        if (textAnimator != null) store.timelineFocus = listOf(textAnimator)
        else if (layerAnimator != null) store.focusLayerAnimator(layerAnimator)
        else store.timelineFocus = keyProps.map { TrackKey(it) }
        onDispose { store.timelineFocus = null }
    }
    val canKey = keyProps.isNotEmpty() || animator != null
    val look by remember(store, face, axis, show3D, positionDepth, animator, cameraScale) {
        derivedStateOf {
            when {
                textAnimator != null -> {
                    val flags = store.textAnimValue(textAnimator.effectIndex, textAnimator.paramIndex)[1].toInt()
                    when {
                        flags and 2 != 0 -> KeyframeLook.KeyHere
                        flags and 1 != 0 -> KeyframeLook.Animated
                        else -> KeyframeLook.None
                    }
                }
                layerAnimator != null -> {
                    val values = store.layerAnimators.getOrNull(layerAnimator.effectIndex)
                    val bit = 1 shl layerAnimator.paramIndex
                    when {
                        values != null && values[25].toInt() and bit != 0 -> KeyframeLook.KeyHere
                        values != null && values[24].toInt() and bit != 0 -> KeyframeLook.Animated
                        else -> KeyframeLook.None
                    }
                }
                cameraScale -> cameraTrackLook(store, TrackProperty.FOCAL_LENGTH)
                keyProps.isEmpty() -> KeyframeLook.None
                else -> transformLook(store.detail, keyProps)
            }
        }
    }
    val curveKeys by remember(store, face, axis, show3D, animator, moveZ, cameraScale) {
        derivedStateOf {
            if (animator != null) return@derivedStateOf store.primaryKeys().filter {
                it.property == animator.property && it.effectIndex == animator.effectIndex && it.paramIndex == animator.paramIndex
            }.sortedBy { it.time }
            val candidates = (props.toList() + keyProps.toList()).distinct()
            curveTrack(candidates.map { store.primaryKeys().transformTrack(it) })
        }
    }
    val exprKeys = props.map { TrackKey(it) }
    val exprLook by remember(store, face, axis, show3D, moveZ, cameraScale) { derivedStateOf { store.expressionLook(exprKeys) } }
    // Expressão na unidade da tela: escala em %, ângulos em °, o resto em px.
    val exprTitle = when (face) {
        TransformTab.Girar -> stringResource(R.string.edt_rotation_axis, "XYZ"[axis].toString())
        TransformTab.Mover -> if (moveZ) stringResource(R.string.panel_profundidade_z) else stringResource(face.title)
        else -> stringResource(face.title)
    }
    val exprScale = if (face == TransformTab.Escalar) 100f else 1f
    val exprUnit = when (face) {
        TransformTab.Escalar -> "%"
        TransformTab.Girar, TransformTab.Inclinar -> "°"
        else -> "px"
    }

    val onKeyframe: (() -> Unit)? = when {
        textAnimator != null -> { { store.toggleTextAnimKey(textAnimator.effectIndex, textAnimator.paramIndex) } }
        layerAnimator != null -> { { store.toggleLayerAnimKey(layerAnimator.effectIndex, layerAnimator.paramIndex) } }
        cameraScale -> { { store.toggleCameraLensKey(EditorStore.CAMERA_LENS_FOCAL) } }
        keyProps.isNotEmpty() -> { { store.toggleTransformKeyframe(keyProps) } }
        else -> null
    }
    // ◆ segurado: apaga as marcas da face num passo de desfazer (deleteAllKeyframes agrupa).
    val onDeleteAll: (() -> Unit)? = if (canKey) {
        {
            val tracks = if (animator != null) listOf(animator) else keyProps.map { TrackKey(it) }
            store.primary?.let { id -> store.deleteAllKeyframes(id, tracks) }
        }
    } else null
    val onCurve: (() -> Unit)? = if (canKey) {
        {
            val layer = store.primary
            val start = store.curveStart(curveKeys)
            if (layer != null && start != null) {
                store.selectKeyframe(layer, start)
                env.onOpenPanel(EditorPanel.Curve)
            }
        }
    } else null
    val onExpression: (() -> Unit)? = if (props.isNotEmpty()) ({ store.openExpression(exprTitle, exprKeys, exprScale, exprUnit) }) else null

    val more = transformMoreEntries(
        env = env, face = face, axis = axis, show3D = show3D, isCamera = isCamera,
        curveKeys = curveKeys, exprLook = exprLook, onExpression = onExpression, onTab = onTab,
    )

    val tabs = buildList {
        add(PanelTab(TransformTab.Mover.id, stringResource(R.string.om_ap_tf_move), glyph = CupertinoGlyph.Move,
            alt = PanelTab(TransformTab.Pivo.id, stringResource(R.string.om_ap_tf_pivot), glyph = CupertinoGlyph.SmallcircleCircle)))
        add(PanelTab(TransformTab.Girar.id, stringResource(R.string.om_ap_tf_rotate), glyph = CupertinoGlyph.ArrowCounterclockwise))
        add(PanelTab(TransformTab.Escalar.id, stringResource(R.string.om_ap_tf_scale), glyph = CupertinoGlyph.ArrowDownRightSquare))
        if (!isCamera) add(PanelTab(TransformTab.Inclinar.id, stringResource(R.string.om_ap_tf_skew), glyph = CupertinoGlyph.Rhombus))
    }
    // Desfoque de movimento e Animadores (⋯): nenhuma aba acesa.
    val selectedId = when (face) {
        TransformTab.Desfoque, TransformTab.Animadores -> null
        else -> face.id
    }
    Box(Modifier.fillMaxSize()) {
        PanelFrame(
            rail = PanelRail(
                onBack = env.onClose,
                keyframeLook = look,
                onKeyframe = onKeyframe,
                onDeleteAllKeyframes = onDeleteAll,
                onCurve = onCurve,
                curveReady = store.curveStart(curveKeys) != null,
                expression = exprLook,
                onExpression = onExpression,
                moreEntries = more,
                moreActive = face == TransformTab.Desfoque || face == TransformTab.Animadores,
            ),
            tabs = tabs,
            selectedTab = selectedId,
            onTab = { id -> TransformTab.byId(id)?.let(onTab) },
            scrollContent = false,
            tallHeader = { TransformSummary(store, tabs, onTab) },
            iconTabs = com.aurea.aurea.editor.amFlowOn,
        ) {
            // O Mover não depende do 3D: arrastar o Z de uma camada 2D liga o "3D em uso"
            // no meio do gesto, e recriar a face cancelaria o arrasto.
            key(store.projectGeneration, store.composition?.id, store.primary, face, if (face == TransformTab.Mover) null else show3D) {
                when (face) {
                    TransformTab.Mover -> MoveFace(env, zMode = moveZ, onZMode = { moveZ = it })
                    TransformTab.Pivo -> PivotFace(env, depth = show3D)
                    TransformTab.Girar -> RotateFace(
                        env, depth = show3D, axis = axis, onAxis = { pickedAxis = it },
                        onLetters = if (store.text3d != null) ({ wholeText = false }) else null,
                    )
                    TransformTab.Escalar -> if (isCamera) CameraScaleFace(env) else ScaleFace(env, depth = show3D)
                    TransformTab.Inclinar -> SkewFace(env)
                    TransformTab.Desfoque -> MotionBlurFace(env)
                    TransformTab.Animadores -> AnimatorsFace(env)
                    TransformTab.Opacidade, TransformTab.Lente -> Unit
                }
            }
        }
        // Ids próprios das abas (além de `panel.tab.<i>` da moldura).
        PanelTabTags(buildList {
            add(if (face == TransformTab.Pivo) "transform.tab.pivot" else "transform.tab.move")
            add("transform.tab.rotate")
            add("transform.tab.scale")
            if (!isCamera) add("transform.tab.skew")
        }, if (com.aurea.aurea.editor.amFlowOn && !LocalTallPanel.current) iconTabsWidth() else PanelFrameDefaults.RailWidth)
    }
}

/** Painel alto: os valores da camada em cima dos controles; tocar numa linha abre a aba dela. */
@Composable
private fun TransformSummary(store: EditorStore, tabs: List<PanelTab>, onTab: (TransformTab) -> Unit) {
    val d = store.detail ?: return
    fun n(v: Float, digits: Int = 1) = com.aurea.aurea.ui.ds.numeroPtBr(v, digits)
    tabs.forEach { tab ->
        val target = TransformTab.byId(tab.id) ?: return@forEach
        val value = when (target) {
            TransformTab.Mover -> "X ${n(d.position[0])}   Y ${n(d.position[1])}   Z ${n(d.position[2])}"
            TransformTab.Girar -> "${n(d.rotation[2])}°"
            TransformTab.Escalar -> "${n(d.scale[0] * 100f)}%   ${n(d.scale[1] * 100f)}%"
            TransformTab.Inclinar -> "X ${n(d.skew[0])}°   Y ${n(d.skew[1])}°"
            else -> return@forEach
        }
        if (target == TransformTab.Escalar && d.kind == LayerType.Camera.kind) return@forEach
        Row(
            Modifier.fillMaxWidth().heightIn(min = 44.dp).testTag("transform.summary.${tab.id}").semantics(mergeDescendants = true) {}
                .tocavel(shrink = 1f) { onTab(target) }.padding(horizontal = 16.dp),
            verticalAlignment = Alignment.CenterVertically,
        ) {
            Text(tab.label, modifier = Modifier.weight(1f), style = AureaType.Base.merge(TextStyle(fontSize = 13.sp, color = AureaColors.Muted)))
            Text(value, maxLines = 1, style = AureaType.Base.merge(TextStyle(fontSize = 13.sp, color = AureaColors.Text, textDirection = TextDirection.Ltr)).merge(AureaType.Tabular))
        }
    }
}

/** O ⋯ de Transformar: redefinir (da face e tudo), as ações de sempre e os extras do AUREA. */
@Composable
private fun transformMoreEntries(
    env: PanelEnv,
    face: TransformTab,
    axis: Int,
    show3D: Boolean,
    isCamera: Boolean,
    curveKeys: List<com.aurea.aurea.engine.KeyframeRow>,
    exprLook: ExpressionLook,
    onExpression: (() -> Unit)?,
    onTab: (TransformTab) -> Unit,
): List<MenuEntry> {
    val store = env.store
    val resetFaceLabel = when (face) {
        TransformTab.Mover -> stringResource(R.string.om_ap_tf_reset_position)
        TransformTab.Pivo -> stringResource(R.string.om_ap_tf_reset_pivot)
        TransformTab.Girar -> stringResource(R.string.om_ap_tf_reset_rotation)
        TransformTab.Escalar -> stringResource(R.string.om_ap_tf_reset_scale)
        TransformTab.Inclinar -> stringResource(R.string.om_ap_tf_reset_skew)
        else -> null
    }
    val resetAll = stringResource(R.string.om_ap_tf_reset_all)
    val copy = stringResource(R.string.transform_copy)
    val paste = stringResource(R.string.transform_paste)
    val turnsTitle = "${stringResource(R.string.edt_rotation_axis, "XYZ"[axis].toString())} · ${stringResource(R.string.edt_rotation_turns)}"
    val previous = stringResource(R.string.panel_keyframe_anterior)
    val next = stringResource(R.string.panel_proximo_keyframe)
    val expression = if (exprLook == ExpressionLook.None) stringResource(R.string.panel_adicionar_expressao) else stringResource(R.string.panel_editar_expressao)
    val rotate3D = stringResource(R.string.panel_girar_3d_x_y)
    val show3DLabel = stringResource(R.string.panel_mostrar_x_y_z_3d)
    val fill = stringResource(R.string.panel_preencher)
    val fit = stringResource(R.string.panel_ajustar)
    val compSize = stringResource(R.string.panel_tamanho_composicao)
    val snap = stringResource(R.string.om_ap_tf_snap)
    val accelerate = stringResource(R.string.om_ap_tf_accelerate)
    // AE animation: Auto-Orientar (lido do motor; a revisão relê depois de cada troca).
    val autoOrientTitle = stringResource(R.string.ae_anim_auto_orient)
    val orientOff = stringResource(R.string.ae_anim_auto_orient_off)
    val orientPath = stringResource(R.string.ae_anim_auto_orient_path)
    val orientCamera = stringResource(R.string.ae_anim_auto_orient_camera)
    val orient = remember(store.aeAnimRevision, store.primary, store.detail) { store.layerAutoOrient() }
    val navigation = store.trackNavigation(curveKeys)
    val detail = store.detail
    val fitState = if (face == TransformTab.Escalar && !isCamera) mediaFitState(store) else null
    return buildList {
        if (resetFaceLabel != null) add(MenuEntry.Item(resetFaceLabel, tag = "transform.reset.${face.id}") {
            resetTransformFace(store, face, show3D, isCamera)
        })
        add(MenuEntry.Item(resetAll, tag = "transform.reset.all") { resetWholeTransform(store, show3D, isCamera) })
        add(MenuEntry.Divider)
        add(MenuEntry.Item(copy, glyph = CupertinoGlyph.DocOnDoc) { store.copyTransform() })
        if (store.clipboard and 16 != 0) add(MenuEntry.Item(paste, glyph = CupertinoGlyph.DocOnClipboard) { store.pasteTransform() })
        if (face == TransformTab.Girar) add(MenuEntry.Item(turnsTitle) {
            val angle = store.detail?.rotation?.get(axis) ?: 0f
            val (turns, rest) = rotationTurns(angle)
            val owner = store.primary
            val generation = store.projectGeneration
            val composition = store.composition?.id
            env.openKeypad(KeypadRequest(turnsTitle, turns.toFloat(), "x", Float.NEGATIVE_INFINITY, Float.POSITIVE_INFINITY, 0) {
                if (store.primary == owner && store.projectGeneration == generation && store.composition?.id == composition)
                    store.setTransform(RotationProps[axis], it.roundToInt() * 360f + rest, owner)
            })
        })
        add(MenuEntry.Item(previous, enabled = navigation?.hasPrevious == true) {
            navigation?.takeIf { it.hasPrevious }?.let { store.pause(); store.seek(it.previousFrame) }
        })
        add(MenuEntry.Item(next, enabled = navigation?.hasNext == true) {
            navigation?.takeIf { it.hasNext }?.let { store.pause(); store.seek(it.nextFrame) }
        })
        if (onExpression != null) add(MenuEntry.Item(expression, tag = "transform.more.expression") { onExpression() })
        if (face == TransformTab.Girar && !show3D) {
            // O antigo botão "Girar em 3D" da face (2D): liga X/Y/Z na camada.
            add(MenuEntry.Item(rotate3D, glyph = CupertinoGlyph.Cube, tag = "transform.enable3d") { store.enableLayer3D() })
        } else if (detail != null && detail.flags and com.aurea.aurea.engine.PodLayout.FLAG_THREE_D == 0 && detail.kind !in 8..10) {
            add(MenuEntry.Item(show3DLabel, glyph = CupertinoGlyph.Cube) { store.enableLayer3D() })
        }
        if (fitState != null) {
            // Preencher / Ajustar / Tamanho da composição (saíram da face Escala).
            add(MenuEntry.Divider)
            add(MenuEntry.Item(fill, checked = fitState == 0, tag = "transform.fit.fill") {
                store.primary?.let { com.aurea.aurea.editor.LayerOps.fitToCanvas(store, listOf(it), fill = true) }
            })
            add(MenuEntry.Item(fit, checked = fitState == 1, tag = "transform.fit.contain") {
                store.primary?.let { com.aurea.aurea.editor.LayerOps.fitToCanvas(store, listOf(it), fill = false) }
            })
            add(MenuEntry.Item(compSize, tag = "transform.fit.composition") {
                store.primary?.let { com.aurea.aurea.editor.LayerOps.makeCompositionSize(store, it) }
            })
        }
        if (face == TransformTab.Mover) {
            add(MenuEntry.Divider)
            add(MenuEntry.Item(snap, checked = TransformPrefs.snap, keepOpen = true, tag = "transform.more.snap") { TransformPrefs.toggleSnap() })
            add(MenuEntry.Item(accelerate, checked = TransformPrefs.accelerate, keepOpen = true, tag = "transform.more.accelerate") {
                TransformPrefs.toggleAccelerate()
            })
        }
        // AE animation: Auto-Orientar. Ao longo do caminho, o X da camada (o olhar,
        // na câmera) segue o caminho de movimento; para a câmera, a camada 3D a encara.
        if (detail != null && (face == TransformTab.Mover || face == TransformTab.Girar)) {
            add(MenuEntry.Divider)
            add(MenuEntry.Header(autoOrientTitle, tag = "transform.autoorient"))
            add(MenuEntry.Item(orientOff, checked = orient == 0, tag = "transform.autoorient.0") { store.setLayerAutoOrient(0) })
            add(MenuEntry.Item(orientPath, checked = orient == 1, tag = "transform.autoorient.1") { store.setLayerAutoOrient(1) })
            if (show3D && !isCameraOrLight(detail))
                add(MenuEntry.Item(orientCamera, checked = orient == 2, tag = "transform.autoorient.2") { store.setLayerAutoOrient(2) })
        }
        // Funções (13/11/2026): o ⋯ de Transformar fica só com o que é de Transformar.
        // Desfoque de movimento abre pelo botão da barra da camada; Animadores, pelo
        // navegador de Efeitos (Funções do Aurea); Opções da câmera, pelo Editar da câmera.
    }
}

/**
 * Preencher (0) / Ajustar (1) / nenhum (−1) para a escala atual; nulo quando a
 * camada não tem tamanho de mídia (os itens do ⋯ não aparecem).
 */
private fun mediaFitState(store: EditorStore): Int? {
    val d = store.detail ?: return null
    if (!com.aurea.aurea.editor.LayerGeometry.hasSize(d) || d.kind == LayerType.Audio.kind) return null
    val cw = store.project.width.toFloat()
    val ch = store.project.height.toFloat()
    val w = com.aurea.aurea.editor.LayerGeometry.width(d)
    val h = com.aurea.aurea.editor.LayerGeometry.height(d)
    if (w <= 0f || h <= 0f || cw <= 0f || ch <= 0f) return null
    val cover = max(cw / w, ch / h)
    val contain = min(cw / w, ch / h)
    val s = d.scale
    return when {
        abs(abs(s[0]) - cover) < 1e-3f && abs(abs(s[1]) - cover) < 1e-3f -> 0
        abs(abs(s[0]) - contain) < 1e-3f && abs(abs(s[1]) - contain) < 1e-3f -> 1
        else -> -1
    }
}

// =============================================================================
// Redefinir (⋯): cada um num passo de desfazer
// =============================================================================

private fun isCameraOrLight(d: LayerDetail) = d.kind == LayerType.Camera.kind || d.kind == LayerType.Light.kind

/** Pivô no centro da mídia (o objeto 3D centrado tem o centro no zero). */
private fun resetPivot(store: EditorStore, d: LayerDetail, show3D: Boolean) {
    val centered = d.kind == LayerType.Model3D.kind
    val ax = if (centered) 0f else com.aurea.aurea.editor.LayerGeometry.width(d) / 2f
    val ay = if (centered) 0f else com.aurea.aurea.editor.LayerGeometry.height(d) / 2f
    store.setTransform2(TrackProperty.ANCHOR_X, ax, TrackProperty.ANCHOR_Y, ay)
    if (show3D && d.anchor[2] != 0f) store.setTransform(TrackProperty.ANCHOR_Z, 0f)
}

private fun resetRotation(store: EditorStore, d: LayerDetail, show3D: Boolean) {
    if (show3D) {
        if (d.rotation[0] != 0f) store.setTransform(TrackProperty.ROTATION_X, 0f)
        if (d.rotation[1] != 0f) store.setTransform(TrackProperty.ROTATION_Y, 0f)
    }
    store.setTransform(TrackProperty.ROTATION_Z, 0f)
}

private fun resetScale(store: EditorStore) {
    if (store.editingLayers.firstOrNull { it.id == store.primary }?.isThreeD == true) store.setScale3(floatArrayOf(1f, 1f, 1f))
    else store.setTransform2(TrackProperty.SCALE_X, 1f, TrackProperty.SCALE_Y, 1f)
}

private fun resetSkew(store: EditorStore) {
    store.setTransform2(TrackProperty.SKEW_X, 0f, TrackProperty.SKEW_Y, 0f)
}

/** Câmera: a "escala" é o ângulo de visão; volta ao padrão do motor (50°). */
private fun resetCameraView(store: EditorStore) {
    store.setCameraLens(EditorStore.CAMERA_LENS_FOCAL, CameraLens.focalFromFov(CameraLens.DEFAULT_FOV))
}

internal fun resetTransformFace(store: EditorStore, face: TransformTab, show3D: Boolean, isCamera: Boolean) {
    val d = store.detail ?: return
    store.beginGesture("redefinir")
    when (face) {
        TransformTab.Mover -> store.resetLayerPosition()
        TransformTab.Pivo -> resetPivot(store, d, show3D)
        TransformTab.Girar -> resetRotation(store, d, show3D)
        TransformTab.Escalar -> if (isCamera) resetCameraView(store) else resetScale(store)
        TransformTab.Inclinar -> resetSkew(store)
        else -> Unit
    }
    store.endGesture()
}

/** "Redefinir transformação": posição, pivô, rotação, escala e inclinação num passo só. */
internal fun resetWholeTransform(store: EditorStore, show3D: Boolean, isCamera: Boolean) {
    if (store.detail == null) return
    store.beginGesture("redefinir transformação")
    store.resetLayerPosition()
    store.detail?.let { resetPivot(store, it, show3D) }
    store.detail?.let { resetRotation(store, it, show3D) }
    if (!isCamera) {
        resetScale(store)
        resetSkew(store)
    }
    store.endGesture()
}

// =============================================================================
// Peças comuns das faces: campo 72 × 36 e ids das abas
// =============================================================================

/**
 * Medidas do campo (pílula X | Y, Z, Largura/Altura, Inclinação). 0.3.4 painéis:
 * vêm das medidas centrais ([PanelMetrics]); eram 63 × 25 com texto 10/9.
 */
internal object TfFieldDims {
    val Width = PanelMetrics.FieldWidth
    val Height = PanelMetrics.FieldHeight
    val Radius = PanelMetrics.FieldRadius
    val Gap = PanelMetrics.FieldGap
}

internal val TfPillStart: Shape = RoundedCornerShape(topStart = TfFieldDims.Radius, bottomStart = TfFieldDims.Radius)
internal val TfPillEnd: Shape = RoundedCornerShape(topEnd = TfFieldDims.Radius, bottomEnd = TfFieldDims.Radius)
private val SkinField: Shape = RoundedCornerShape(13.dp)
internal val TfPillAlone: Shape = RoundedCornerShape(TfFieldDims.Radius)

/**
 * Um campo [TfFieldDims] (fundo `campo`) com o valor em [PanelMetrics.FieldValue]
 * (ativo no destaque; encolhe antes de vazar) e o rótulo de
 * [PanelMetrics.FieldLabel] embaixo. A área de toque tem ao menos 44 dp de altura.
 */
@Composable
internal fun TfField(
    text: String,
    label: String,
    description: String,
    active: Boolean,
    tag: String,
    modifier: Modifier = Modifier,
    shape: Shape = TfPillAlone,
    enabled: Boolean = true,
    activeColor: Color = AureaColors.Accent,
    idleColor: Color = AureaColors.Text,
    onLongClick: (() -> Unit)? = null,
    onClick: () -> Unit,
) {
    // Visual do AUREA: a letra do eixo entra na caixa.
    val inside = AureaSkin.on && label.length <= 2
    Column(
        modifier
            .width(TfFieldDims.Width)
            .heightIn(min = PanelMetrics.Touch)
            .testTag(tag)
            .semantics(mergeDescendants = true) {
                contentDescription = description
                selected = active
            }
            .tocavel(enabled = enabled, shrink = 1f, onLongClick = onLongClick, onClick = onClick),
        horizontalAlignment = Alignment.CenterHorizontally,
    ) {
        Box(
            Modifier.fillMaxWidth().heightIn(min = TfFieldDims.Height).clip(if (AureaSkin.on) SkinField else shape).background(AureaColors.Chip)
                .padding(start = if (inside) 17.dp else 4.dp, end = if (inside) 6.dp else 4.dp),
            contentAlignment = Alignment.Center,
        ) {
            if (inside) Text(
                label, maxLines = 1, modifier = Modifier.align(Alignment.CenterStart).offset(x = (-9).dp),
                style = AureaType.Base.merge(TextStyle(fontSize = 10.sp, fontWeight = FontWeight.W700, color = AureaColors.Muted)),
            )
            // 0.3.4 painéis: 15 sp; encolhe (até 9) antes de vazar — número longo ou fonte grande.
            androidx.compose.foundation.text.BasicText(
                text,
                maxLines = 1,
                autoSize = androidx.compose.foundation.text.TextAutoSize.StepBased(
                    minFontSize = PanelMetrics.FieldValueMin, maxFontSize = PanelMetrics.FieldValue, stepSize = 0.5.sp),
                style = AureaType.Base.merge(TextStyle(
                    fontSize = PanelMetrics.FieldValue,
                    fontWeight = FontWeight.W600,
                    color = if (!enabled) AureaColors.Muted else if (active) activeColor else idleColor,
                    textAlign = TextAlign.Center,
                    fontFeatureSettings = "tnum",
                    textDirection = TextDirection.Ltr,
                )),
            )
        }
        if (!inside) Text(
            label,
            maxLines = 1,
            overflow = TextOverflow.Ellipsis,
            modifier = Modifier.padding(top = PanelMetrics.FieldLabelGap),
            style = AureaType.Base.merge(TextStyle(fontSize = PanelMetrics.FieldLabel, color = AureaColors.Muted, textAlign = TextAlign.Center)),
        )
    }
}

/** O fio de 1 dp entre X e Y da pílula. */
@Composable
internal fun TfPillGap() {
    Spacer(Modifier.width(if (AureaSkin.on) 6.dp else 1.dp))
}

/**
 * Ids próprios das abas por cima da coluna direita do [PanelFrame] (que só
 * marca `panel.tab.<i>`). Caixas sem toque: o toque e o leitor de tela continuam
 * na aba de baixo; o id serve aos testes de UI, iguais ao iOS.
 */
@Composable
internal fun BoxScope.PanelTabTags(tags: List<String>, width: androidx.compose.ui.unit.Dp = PanelFrameDefaults.RailWidth) {
    if (tags.size < 2) return
    Row(Modifier.matchParentSize()) {
        Spacer(Modifier.weight(1f))
        Column(Modifier.width(width).fillMaxHeight()) {
            tags.forEach { tag ->
                Box(Modifier.weight(1f).fillMaxWidth().testTag(tag))
            }
        }
    }
}

/**
 * Rotação em voltas + resto, como o AE mostra ("2x +30°"): as voltas truncam
 * para o zero e o resto tem o MESMO sinal (−405° = "-1x -45°"). Conta em
 * décimos de grau para 719,99° não virar "1x +360°".
 */
internal fun rotationTurns(angle: Float): Pair<Int, Float> {
    val tenths = (angle.toDouble() * 10.0).roundToLong()
    val turns = tenths / 3600L
    return turns.toInt() to ((tenths - turns * 3600L) / 10.0).toFloat()
}

// =============================================================================
// Extras do AUREA (pelo ⋯): desfoque de movimento e animadores
// =============================================================================

@Composable
private fun ColumnScope.AnimatorsFace(env: PanelEnv) {
    val store = env.store
    Column(
        Modifier.weight(1f).fillMaxWidth().verticalScroll(rememberScrollState()).padding(start = 8.dp, top = 6.dp, end = 12.dp, bottom = 10.dp),
    ) {
        LayerAnimSection(env)
        if (store.detail?.kind == LayerType.Text.kind || store.text3d != null) {
            TextAnimSection(env)
        }
    }
}

/**
 * DESFOQUE DE MOVIMENTO DA CAMADA (F10): só o que é desta camada — liga (e liga o
 * do projeto, se estava desligado: o motor só borra com os dois ligados), o
 * comprimento do rastro e o desfoque dentro do vídeo. O obturador, a fase e as
 * amostras são da composição e moram em Ajustes do projeto › Prévia e render
 * (o link no fim abre lá).
 */
@Composable
private fun ColumnScope.MotionBlurFace(env: PanelEnv) {
    val store = env.store
    val d = store.detail ?: return
    val on = d.motionBlur && store.compMotionBlur
    Column(
        Modifier.weight(1f).fillMaxWidth().testTag("motionblur.panel").verticalScroll(rememberScrollState()).padding(start = 8.dp, top = 6.dp, end = 12.dp, bottom = 10.dp),
    ) {
        BlurToggleRow(stringResource(R.string.panel_desfoque_movimento), stringResource(R.string.panel_borra_camada_direcao_ela_move), on) { v ->
            if (v) {
                if (!store.compMotionBlur) store.setCompositionMotionBlur(true)
                if (!d.motionBlur) store.setLayerMotionBlur(d.id, true)
            } else {
                store.setLayerMotionBlur(d.id, false)
            }
        }
        if (on) {
            // Comprimento do rastro SÓ desta camada (× o obturador do projeto).
            val lengthLabel = stringResource(R.string.la_motion_blur_length)
            val length = store.layerMotionBlurLength * 100f
            com.aurea.aurea.ui.ds.PropertyRow(
                label = lengthLabel,
                value = length,
                unitsPerDp = 0.5f,
                min = 0f,
                max = 400f,
                format = { "${numeroPtBr(it, 0)}%" },
                selected = false,
                onSelect = {},
                modifier = Modifier.testTag("motionblur.length"),
                onGestureStart = { store.beginGesture("comprimento do desfoque") },
                onValue = { store.changeLayerMotionBlurLength(it.coerceIn(0f, 400f) / 100f) },
                onGestureEnd = { store.endGesture() },
                onTapValue = {
                    env.openKeypad(KeypadRequest(lengthLabel, length, "%", 0f, 400f, 0) { store.changeLayerMotionBlurLength(it / 100f) })
                },
            )
            Text(
                stringResource(R.string.la_motion_blur_length_hint),
                modifier = Modifier.padding(top = 4.dp, start = 4.dp),
                style = AureaType.Base.merge(TextStyle(fontSize = PanelMetrics.Note, lineHeight = 16.sp, color = AureaColors.Muted)),
            )
        }
        if (d.kind == LayerType.Video.kind) {
            Spacer(Modifier.height(8.dp))
            BlurToggleRow(stringResource(R.string.panel_desfoque_movimento_video), stringResource(R.string.panel_borra_mexe_dentro_video), d.vectorBlur) { store.setVectorBlur(d.id, it) }
        }
        // O obturador da composição (ângulo, fase, amostras): Ajustes do projeto.
        Spacer(Modifier.height(6.dp))
        val linkTitle = stringResource(R.string.fn_mb_comp_link)
        val linkHint = stringResource(R.string.fn_mb_comp_link_desc)
        Row(
            Modifier.fillMaxWidth().heightIn(min = 48.dp).testTag("motionblur.compSettings")
                .semantics(mergeDescendants = true) { contentDescription = "$linkTitle. $linkHint" }
                .tocavel(shrink = 1f) { com.aurea.aurea.editor.ProjectSettingsRequest.openAt(com.aurea.aurea.editor.ProjectSettingsTab.Render) }
                .padding(vertical = 6.dp).padding(start = 4.dp),
            verticalAlignment = Alignment.CenterVertically,
        ) {
            Column(Modifier.weight(1f)) {
                Text(linkTitle, style = AureaType.Base.merge(TextStyle(fontSize = PanelMetrics.ChipText, fontWeight = FontWeight.W600, color = AureaColors.Text)))
                Text(linkHint, style = AureaType.Base.merge(TextStyle(fontSize = PanelMetrics.Note, lineHeight = 16.sp, color = AureaColors.Muted)))
            }
            Spacer(Modifier.width(10.dp))
            CupertinoIcon(CupertinoGlyph.ChevronRight, 14.dp, AureaColors.Muted)
        }
    }
}

/** Linha com título, dica e interruptor (desfoque de movimento e opções da câmera). */
@Composable
internal fun BlurToggleRow(label: String, hint: String, checked: Boolean, modifier: Modifier = Modifier, onChange: (Boolean) -> Unit) {
    Row(modifier.fillMaxWidth().padding(vertical = 6.dp).padding(start = 4.dp), verticalAlignment = Alignment.CenterVertically) {
        Column(Modifier.weight(1f)) {
            Text(label, style = AureaType.Base.merge(TextStyle(fontSize = PanelMetrics.ChipText, fontWeight = FontWeight.W600, color = AureaColors.Text)))
            if (hint.isNotEmpty()) Text(hint, style = AureaType.Base.merge(TextStyle(fontSize = PanelMetrics.Note, lineHeight = 16.sp, color = AureaColors.Muted)))
        }
        Spacer(Modifier.width(10.dp))
        com.aurea.aurea.ui.ds.AureaToggle(checked = checked, onCheckedChange = onChange)
    }
}

/**
 * Centraliza uma fileira de campos no topo da face. [scroll]: rola de lado se não
 * couber (só fora do trackpad — dentro dele o arrasto é do trackpad).
 */
@Composable
internal fun TfFieldRow(
    top: androidx.compose.ui.unit.Dp,
    modifier: Modifier = Modifier,
    scroll: Boolean = false,
    content: @Composable () -> Unit,
) {
    Box(modifier.fillMaxWidth().padding(top = top), contentAlignment = Alignment.TopCenter) {
        Row(
            (if (scroll) Modifier.horizontalScroll(rememberScrollState()) else Modifier).padding(horizontal = 6.dp),
            verticalAlignment = Alignment.Top,
            horizontalArrangement = Arrangement.Center,
        ) { content() }
    }
}
