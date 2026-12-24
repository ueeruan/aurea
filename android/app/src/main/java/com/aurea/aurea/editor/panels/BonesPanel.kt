package com.aurea.aurea.editor.panels

import androidx.compose.foundation.ScrollState
import androidx.compose.foundation.background
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.ColumnScope
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.Spacer
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.heightIn
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.size
import androidx.compose.foundation.layout.width
import androidx.compose.foundation.shape.CircleShape
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.foundation.verticalScroll
import androidx.compose.material3.AlertDialog
import androidx.compose.material3.OutlinedTextField
import androidx.compose.material3.Text
import androidx.compose.material3.TextButton
import androidx.compose.runtime.Composable
import androidx.compose.runtime.DisposableEffect
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.getValue
import androidx.compose.runtime.key
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.clip
import androidx.compose.ui.platform.testTag
import androidx.compose.ui.res.stringResource
import androidx.compose.ui.semantics.Role
import androidx.compose.ui.semantics.contentDescription
import androidx.compose.ui.semantics.role
import androidx.compose.ui.semantics.selected
import androidx.compose.ui.semantics.semantics
import androidx.compose.ui.semantics.stateDescription
import androidx.compose.ui.text.TextStyle
import androidx.compose.ui.text.style.TextOverflow
import androidx.compose.ui.unit.dp
import androidx.compose.ui.unit.sp
import com.aurea.aurea.R
import com.aurea.aurea.editor.RigStage
import com.aurea.aurea.editor.rigLayerKind
import com.aurea.aurea.state.EditorStore
import com.aurea.aurea.ui.ds.FxRow
import com.aurea.aurea.ui.ds.KeyframeLook
import com.aurea.aurea.ui.theme.AureaColors
import com.aurea.aurea.ui.theme.AureaType
import com.aurea.aurea.ui.theme.CupertinoGlyph
import com.aurea.aurea.ui.theme.LayerType
import com.aurea.aurea.ui.theme.tocavel

// =============================================================================
// OSSOS (20/12/2026, pedido dos usuários aprovado pelo dono): criador de ossos 2D
// para camadas de imagem, forma, texto, grupo e nulo. No padrão de edição do AUREA
// (docs/rea/AM_fluxo_edicao_5.0.273.md §§ 9–14): trilho ‹ ◆ à esquerda, cartões que
// recolhem e abas em coluna de ícones à direita — Montar, Animar e Prender.
//
//  · Montar: a árvore dos ossos, nome, apagar, raio de influência da pele (imagem) e o
//    esqueleto automático de personagem. Na prévia: tocar cria a raiz, arrastar cria cada
//    osso (editor/RigStage.kt).
//  · Animar: rotação do osso (posição na raiz) em régua, com o ◆ do trilho; na prévia,
//    arrastar a ponta posa com keyframe (IK na ponta da corrente).
//  · Prender: camadas presas ao osso escolhido ("Prender a um osso", agora também 2D).
//
// Regras no motor (EngineRig.cpp, timeline/Rig.hpp). Par do iOS: BonesPanel.swift.
// =============================================================================

private const val HEADER = 8
private const val FLOATS = 11

/** Uma junta do esqueleto, lida de Engine::query_rig_bones. */
private class BoneRow(val f: FloatArray, val at: Int, val index: Int) {
    val id get() = f[at].toInt()
    val parent get() = f[at + 1].toInt()
    val depth get() = f[at + 2].toInt()
    val angle get() = f[at + 3]
    val angleKeyHere get() = f[at + 4] > .5f
    val angleAnimated get() = f[at + 5] > .5f
    val moveX get() = f[at + 6]
    val moveY get() = f[at + 7]
    val rootKeyHere get() = f[at + 8] > .5f
    val rootAnimated get() = f[at + 9] > .5f
    val attached get() = f[at + 10].toInt()
    val root get() = parent < 0
}

private fun rowsOf(f: FloatArray): List<BoneRow> {
    if (f.size < HEADER) return emptyList()
    val n = f[1].toInt()
    return (0 until n).filter { HEADER + (it + 1) * FLOATS <= f.size }.map { BoneRow(f, HEADER + it * FLOATS, it) }
}

/** O nome da junta: o dado pela pessoa, "Raiz" ou "Osso N" (N = ordem de criação). */
@Composable
private fun boneLabel(names: Array<String>, row: BoneRow): String =
    names.getOrNull(row.index)?.takeIf { it.isNotBlank() }
        ?: if (row.root) stringResource(R.string.bones2d_root) else stringResource(R.string.bones2d_bone_n, row.index)

private fun look(here: Boolean, animated: Boolean) = when {
    here -> KeyframeLook.KeyHere
    animated -> KeyframeLook.Animated
    else -> KeyframeLook.None
}

@Composable
internal fun BonesPanel(env: PanelEnv) {
    val store = env.store
    val layer = store.primary ?: return
    val row = store.editingLayers.firstOrNull { it.id == layer }
    if (row == null || !rigLayerKind(row.kind)) {
        AmParams { PanelFrame(rail = PanelRail(onBack = env.onClose, supportsAnimation = false)) { KitHint(stringResource(R.string.bones2d_desc)) } }
        return
    }
    // O palco entra nos ossos com o painel e sai com ele (a prévia volta a deformar).
    DisposableEffect(layer) {
        BonesTab.attach = false
        RigStage.openFor(store, layer)
        Model3DKeys.clear()
        onDispose { RigStage.close(store); Model3DKeys.clear() }
    }
    val tab = when (RigStage.mode) { RigStage.SETUP -> 0; else -> if (BonesTab.attach) 2 else 1 }
    val tabs = listOf(
        PanelTab("0", stringResource(R.string.bones2d_tab_setup), glyph = CupertinoGlyph.Wrench, tag = "bones.tab.setup"),
        PanelTab("1", stringResource(R.string.bones2d_tab_animate), glyph = CupertinoGlyph.Rhombus, tag = "bones.tab.animate"),
        PanelTab("2", stringResource(R.string.bones2d_tab_attach), glyph = CupertinoGlyph.Link, tag = "bones.tab.attach"),
    )
    // Lidos aqui: editar, andar o cabeçote ou desfazer relê o esqueleto.
    val revision = store.rigRevision
    val playhead = store.panelPlayhead
    val curves = store.curveRevision
    val data = remember(layer, revision, playhead, curves, store.layers) { store.rigBones(layer) }
    val names = remember(layer, revision, curves, store.layers) { store.rigJointNames(layer) }
    val rows = rowsOf(data)
    // A junta escolhida sumiu (desfazer, apagar): nada escolhido.
    LaunchedEffect(rows.size, RigStage.selected) {
        if (RigStage.selected >= 0 && rows.none { it.id == RigStage.selected }) RigStage.selected = -1
    }
    AmParams {
        PanelFrame(
            rail = PanelRail(onBack = env.onClose, keyframeLook = Model3DKeys.look, onKeyframe = Model3DKeys.toggle,
                supportsAnimation = tab != 0),
            modifier = Modifier.testTag("bones.panel"),
            tabs = tabs, selectedTab = tab.toString(),
            onTab = { t ->
                Model3DKeys.clear()
                BonesTab.attach = t == "2"
                RigStage.setMode(store, if (t == "0") RigStage.SETUP else RigStage.ANIMATE)
            },
            scrollContent = false,
        ) {
            key(tab) {
                Column(Modifier.fillMaxSize().verticalScroll(remember { ScrollState(0) }).padding(horizontal = 6.dp).padding(bottom = 24.dp)) {
                    SkeletonCard(store, layer, rows, names, tab)
                    val chosen = rows.firstOrNull { it.id == RigStage.selected }
                    when (tab) {
                        0 -> SetupCards(env, layer, data, rows, names, chosen, row.locked)
                        1 -> AnimateCards(env, layer, chosen, names, row.locked)
                        else -> AttachCards(store, layer, chosen, names)
                    }
                }
            }
        }
    }
}

/** Um arrasto de régua = um passo de desfazer: o 1º valor abre o passo, os outros continuam nele. */
private class RulerGesture { var sent = false }

/** A aba Prender usa o palco do Animar; guarda qual das duas está aberta. */
private object BonesTab {
    var attach by mutableStateOf(false)
}

/** A árvore dos ossos: tocar escolhe (a prévia acende o mesmo osso). */
@Composable
private fun SkeletonCard(store: EditorStore, layer: Long, rows: List<BoneRow>, names: Array<String>, tab: Int) {
    AmCard(stringResource(R.string.bones2d_skeleton), tag = "bones.tree") {
        if (rows.isEmpty()) {
            KitHint(stringResource(R.string.bones2d_empty))
            return@AmCard
        }
        // Em ordem de árvore: cada junta logo abaixo do pai.
        val ordered = remember(rows.map { it.id to it.parent }) { treeOrder(rows) }
        ordered.forEach { r ->
            val label = boneLabel(names, r)
            val keyed = tab != 0 && (if (r.root) r.rootKeyHere else r.angleKeyHere)
            val level = stringResource(R.string.bones2d_a11y_level, r.depth) +
                if (r.attached > 0) " · " + stringResource(R.string.bones2d_a11y_attached, r.attached) else ""
            Row(
                Modifier.fillMaxWidth().heightIn(min = 44.dp).padding(horizontal = 6.dp, vertical = 1.dp)
                    .clip(RoundedCornerShape(5.dp))
                    .background(if (r.id == RigStage.selected) AureaColors.FxSegmentPick else androidx.compose.ui.graphics.Color.Transparent)
                    .testTag("bones.row.${r.id}")
                    .semantics(mergeDescendants = true) {
                        role = Role.RadioButton
                        selected = r.id == RigStage.selected
                        contentDescription = label
                        stateDescription = level
                    }
                    .tocavel(shrink = 1f) { RigStage.selected = if (RigStage.selected == r.id) -1 else r.id }
                    .padding(start = (10 + 14 * r.depth.coerceAtMost(8)).dp, end = 10.dp),
                verticalAlignment = Alignment.CenterVertically,
            ) {
                androidx.compose.foundation.layout.Box(Modifier.size(if (r.root) 10.dp else 8.dp).clip(CircleShape)
                    .background(if (r.root) AureaColors.Text else BoneDot))
                Spacer(Modifier.width(10.dp))
                Text(label, maxLines = 1, overflow = TextOverflow.Ellipsis, modifier = Modifier.weight(1f),
                    style = AureaType.Base.merge(TextStyle(fontSize = 14.sp,
                        color = if (r.id == RigStage.selected) AureaColors.Accent else AureaColors.Text)))
                if (r.attached > 0) {
                    com.aurea.aurea.ui.theme.CupertinoIcon(CupertinoGlyph.Link, 12.dp, AureaColors.FxTipText)
                    Text(" ${r.attached}", style = AureaType.Base.merge(TextStyle(fontSize = 12.sp, color = AureaColors.FxTipText)))
                }
                if (keyed) Text(" ◆", style = AureaType.Base.merge(TextStyle(fontSize = 12.sp, color = AureaColors.Accent)))
            }
        }
    }
}

private val BoneDot = androidx.compose.ui.graphics.Color(0xFFFFD166)

private fun treeOrder(rows: List<BoneRow>): List<BoneRow> {
    val out = ArrayList<BoneRow>(rows.size)
    val byParent = rows.groupBy { if (it.root) -1 else it.parent }
    fun walk(parent: Int, guard: Int) {
        if (guard > 64) return
        byParent[parent]?.forEach { r -> if (out.none { it.id == r.id }) { out.add(r); walk(r.id, guard + 1) } }
    }
    walk(-1, 0)
    rows.forEach { r -> if (out.none { it.id == r.id }) out.add(r) }   // dado sem raiz: não some da lista
    return out
}

/** Montar: o osso escolhido (nome, apagar), a pele e o esqueleto pronto. */
@Composable
private fun ColumnScope.SetupCards(env: PanelEnv, layer: Long, data: FloatArray, rows: List<BoneRow>, names: Array<String>,
                                   chosen: BoneRow?, locked: Boolean) {
    val store = env.store
    var renaming by remember(layer) { mutableStateOf(false) }
    var clearing by remember(layer) { mutableStateOf(false) }
    if (chosen != null) {
        val label = boneLabel(names, chosen)
        AmCard(stringResource(R.string.bones2d_selected), tag = "bones.selected") {
            AmNavRow(CupertinoGlyph.Pencil, stringResource(R.string.bones2d_name), "bones.rename", value = label, enabled = !locked) { renaming = true }
            AmNavRow(CupertinoGlyph.Trash, stringResource(R.string.bones2d_delete), "bones.delete", enabled = !locked, danger = true, chevron = false) {
                store.rigRemoveJoint(layer, chosen.id)
                RigStage.selected = -1
            }
        }
        if (renaming) BoneRenameDialog(names.getOrNull(chosen.index).orEmpty(), onSave = {
            store.rigRenameJoint(layer, chosen.id, it)
            renaming = false
        }, onDismiss = { renaming = false })
    } else if (rows.isNotEmpty()) {
        KitHint(stringResource(R.string.bones2d_pick_bone))
    }
    val deforms = data.size >= HEADER && data[4] > .5f
    AmCard(stringResource(R.string.bones2d_skin), tag = "bones.skin") {
        if (!deforms) {
            KitHint(stringResource(R.string.bones2d_no_skin))
        } else {
            val radius = data[2]
            val auto = data[3] > .5f
            val side = maxOf(data[5], data[6], 64f)
            val g = remember(layer) { RulerGesture() }
            HumanRow(env, stringResource(R.string.bones2d_influence), radius, 0.5f, 1f, side, "px", 0, null,
                onStart = { g.sent = false },
                onValue = { if (!locked) { store.rigSetInfluence(layer, it, g.sent); g.sent = true } },
                onEnd = { store.rigGestureEnd() },
                onCommit = { if (!locked) store.rigSetInfluence(layer, it, false) }, keyTag = "bones.influence")
            AmToggleRow(stringResource(R.string.bones2d_influence_auto), auto, Modifier.testTag("bones.influence.auto"), enabled = !locked) { on ->
                store.rigSetInfluence(layer, if (on) 0f else radius, false)
            }
        }
    }
    AmCard(stringResource(R.string.bones2d_ready), tag = "bones.ready", startOpen = rows.isEmpty()) {
        if (store.detail?.kind == LayerType.Image.kind)
            AmNavRow(CupertinoGlyph.Person3, stringResource(R.string.bones2d_auto_skeleton), "bones.auto", enabled = !locked, chevron = false) {
                RigStage.selected = -1
                store.rigAutoHumanoid(layer)
            }
        if (rows.isNotEmpty())
            AmNavRow(CupertinoGlyph.XmarkCircle, stringResource(R.string.bones2d_clear), "bones.clear", enabled = !locked, danger = true, chevron = false) { clearing = true }
    }
    if (clearing) AlertDialog(
        onDismissRequest = { clearing = false },
        title = { Text(stringResource(R.string.bones2d_clear)) },
        text = { Text(stringResource(R.string.bones2d_clear_confirm)) },
        confirmButton = { TextButton(onClick = { clearing = false; RigStage.selected = -1; store.rigClear(layer) }, Modifier.testTag("bones.clear.ok")) {
            Text(stringResource(R.string.bones2d_clear), color = AureaColors.Danger) } },
        dismissButton = { TextButton(onClick = { clearing = false }) { Text(stringResource(R.string.common_cancel)) } },
    )
}

/** Animar: a rotação do osso (ou a posição da raiz) em régua, com o ◆ do trilho. */
@Composable
private fun AnimateCards(env: PanelEnv, layer: Long, chosen: BoneRow?, names: Array<String>, locked: Boolean) {
    val store = env.store
    if (chosen == null) {
        KitHint(stringResource(R.string.bones2d_pick_bone))
        return
    }
    AmCard(boneLabel(names, chosen), tag = "bones.pose") {
        if (chosen.root) {
            val keyLook = look(chosen.rootKeyHere, chosen.rootAnimated)
            val toggle = { store.rigToggleJointKey(layer, chosen.id) }
            val g = remember(layer, chosen.id) { RulerGesture() }
            HumanRow(env, stringResource(R.string.bones2d_pos_x), chosen.moveX, 1f, -10000f, 10000f, "px", 1, 0f,
                onStart = { g.sent = false },
                onValue = { if (!locked) { store.rigSetRootMove(layer, chosen.id, it, chosen.moveY, g.sent); g.sent = true } },
                onEnd = { store.rigGestureEnd() },
                onCommit = { if (!locked) store.rigSetRootMove(layer, chosen.id, it, chosen.moveY, false) },
                keyframe = keyLook, onKeyframe = toggle, keyTag = "bones.root.x")
            HumanRow(env, stringResource(R.string.bones2d_pos_y), chosen.moveY, 1f, -10000f, 10000f, "px", 1, 0f,
                onStart = { g.sent = false },
                onValue = { if (!locked) { store.rigSetRootMove(layer, chosen.id, chosen.moveX, it, g.sent); g.sent = true } },
                onEnd = { store.rigGestureEnd() },
                onCommit = { if (!locked) store.rigSetRootMove(layer, chosen.id, chosen.moveX, it, false) },
                keyframe = keyLook, onKeyframe = toggle, keyTag = "bones.root.y")
        } else {
            val g = remember(layer, chosen.id) { RulerGesture() }
            HumanRow(env, stringResource(R.string.bones2d_rotation), chosen.angle, 0.5f, -720f, 720f, "°", 1, 0f,
                onStart = { g.sent = false },
                onValue = { if (!locked) { store.rigSetJointAngle(layer, chosen.id, it, g.sent); g.sent = true } },
                onEnd = { store.rigGestureEnd() },
                onCommit = { if (!locked) store.rigSetJointAngle(layer, chosen.id, it, false) },
                keyframe = look(chosen.angleKeyHere, chosen.angleAnimated),
                onKeyframe = { store.rigToggleJointKey(layer, chosen.id) }, keyTag = "bones.angle")
        }
        KitHint(stringResource(R.string.bones2d_animate_note))
    }
}

/** Prender: quem segue o osso escolhido e as camadas que podem passar a segui-lo. */
@Composable
private fun AttachCards(store: EditorStore, layer: Long, chosen: BoneRow?, names: Array<String>) {
    if (chosen == null) {
        KitHint(stringResource(R.string.bones2d_pick_bone))
        return
    }
    val label = boneLabel(names, chosen)
    val revision = store.rigRevision
    val attached = remember(layer, chosen.id, revision, store.layers) { store.rigAttachedLayers(layer, chosen.id).toSet() }
    val rows = store.editingLayers
    AmCard(stringResource(R.string.bones2d_attached), tag = "bones.attached") {
        val mine = rows.filter { it.id in attached }
        if (mine.isEmpty()) KitHint(stringResource(R.string.bones2d_attach_none))
        mine.forEach { l ->
            AmNavRow(CupertinoGlyph.Link, l.name.ifBlank { stringResource(LayerType.of(l.kind).labelRes) }, "bones.attached.${l.id}",
                value = stringResource(R.string.bones2d_release), enabled = !l.locked, chevron = false) {
                store.setLayerParentBone(l.id, layer, -1)
            }
        }
    }
    // Quem pode seguir: as outras camadas visuais, menos as que estão acima desta na cadeia de pais.
    val ancestors = remember(rows, layer) {
        val out = HashSet<Long>()
        var cur = rows.firstOrNull { it.id == layer }
        var guard = 0
        while (cur != null && guard++ < 256) {
            out.add(cur.id)
            cur = rows.getOrNull(cur.parentIndex)
        }
        out
    }
    AmCard(stringResource(R.string.bones2d_attach_layer), tag = "bones.attach") {
        rows.filter { it.id !in ancestors && it.id !in attached && it.kind != LayerType.Audio.kind && it.kind != LayerType.Camera.kind }
            .forEach { l ->
                AmNavRow(null, l.name.ifBlank { stringResource(LayerType.of(l.kind).labelRes) }, "bones.attach.${l.id}", enabled = !l.locked) {
                    store.setLayerParentBone(l.id, layer, chosen.id, label)
                }
            }
    }
}

@Composable
private fun BoneRenameDialog(initial: String, onSave: (String) -> Unit, onDismiss: () -> Unit) {
    var text by remember { mutableStateOf(initial) }
    AlertDialog(
        onDismissRequest = onDismiss,
        title = { Text(stringResource(R.string.bones2d_rename)) },
        text = { OutlinedTextField(text, { text = it.take(64) }, singleLine = true, modifier = Modifier.testTag("bones.rename.field")) },
        confirmButton = { TextButton(onClick = { onSave(text) }, Modifier.testTag("bones.rename.ok")) { Text(stringResource(R.string.common_save)) } },
        dismissButton = { TextButton(onClick = onDismiss) { Text(stringResource(R.string.common_cancel)) } },
    )
}
