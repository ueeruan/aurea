package com.aurea.aurea.editor

import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.padding
import androidx.compose.material3.AlertDialog
import androidx.compose.material3.OutlinedTextField
import androidx.compose.material3.Text
import androidx.compose.material3.TextButton
import androidx.compose.runtime.Composable
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.setValue
import androidx.compose.ui.Modifier
import androidx.compose.ui.platform.testTag
import androidx.compose.ui.res.stringResource
import androidx.compose.ui.semantics.ProgressBarRangeInfo
import androidx.compose.ui.semantics.contentDescription
import androidx.compose.ui.semantics.progressBarRangeInfo
import androidx.compose.ui.semantics.semantics
import androidx.compose.ui.semantics.setProgress
import androidx.compose.ui.semantics.stateDescription
import androidx.compose.ui.unit.dp
import com.aurea.aurea.R
import com.aurea.aurea.editor.panels.ChipRow
import com.aurea.aurea.editor.panels.KitChip
import com.aurea.aurea.editor.panels.KitHint
import com.aurea.aurea.editor.panels.ScrollTabs
import com.aurea.aurea.editor.panels.ToggleLine
import com.aurea.aurea.state.EditorStore
import com.aurea.aurea.ui.ds.KeyframeLook
import com.aurea.aurea.ui.ds.PropertyRow
import kotlin.math.abs
import kotlin.math.roundToInt

/**
 * 1.1.6 — rig do Fantoche no cartão do efeito: tipos de pino, malha, balanço
 * (física das cadeias de pinos) e parâmetros do rig. O motor guarda e resolve
 * tudo (Engine::query_puppet_rig / puppet_rig_edit); aqui só os controles. O
 * mesmo cartão existe no iOS (PuppetStage.swift).
 */
internal object PuppetRig {
    // Engine.hpp: kPuppetRigHeader / PinFloats / ChainFloats / ParamFloats.
    const val HEADER = 8
    const val PIN = 7
    const val CHAIN = 23
    const val PARAM = 6
    const val MAX_CHAINS = 6
    const val MAX_PARAMS = 8

    // Engine::PuppetRigOp.
    const val SET_PIN_TYPE = 0
    const val SET_PIN_ANGLE = 1
    const val SET_PIN_SHAPE = 2
    const val ADD_CHAIN = 3
    const val DELETE_CHAIN = 4
    const val SET_CHAIN_FIELD = 5
    const val APPLY_PRESET = 6
    const val ADD_PARAM = 7
    const val DELETE_PARAM = 8
    const val SET_PARAM_VALUE = 9
    const val SET_PARAM_RANGE = 10
    const val CLEAR_POSE = 11
    const val POSE_MOVE_PIN = 12
    const val TOGGLE_PARAM_KEY = 13
    const val SET_MESH = 14

    // Puppet.hpp: tipos de pino e campos da cadeia (a régua j da consulta = campo 4 + j).
    const val PIN_POSITION = 0
    const val PIN_STARCH = 1
    const val PIN_BEND = 2
    const val PIN_OVERLAP = 3
    const val FIELD_FIRST = 4
    const val FIELD_SEED = 13
    const val FIELD_AUTO = 14
    const val FIELD_LOCK_ROOT = 15
}

/** Leitura da consulta do motor (layout no Engine.hpp). */
internal class PuppetRigInfo(private val raw: FloatArray) {
    val ok = raw.size >= PuppetRig.HEADER && raw[0] > 0.5f
    val pins = if (ok) raw[1].toInt() else 0
    val triangles get() = raw[4]
    val expansion get() = raw[5]
    val rigidity get() = raw[6]
    private val chainBase = PuppetRig.HEADER + pins * PuppetRig.PIN
    private val paramBase = chainBase + PuppetRig.MAX_CHAINS * PuppetRig.CHAIN

    /** Linha do pino `pin` (índice do motor) ou −1. */
    fun pinRow(pin: Int): Int {
        if (!ok) return -1
        for (k in 0 until pins) {
            val o = PuppetRig.HEADER + k * PuppetRig.PIN
            if (o + PuppetRig.PIN <= raw.size && raw[o].toInt() == pin) return o
        }
        return -1
    }
    fun pinType(pin: Int): Int = pinRow(pin).let { if (it < 0) 0 else raw[it + 1].toInt() }
    fun pinAngle(pin: Int): Float = pinRow(pin).let { if (it < 0) 0f else raw[it + 2] }
    fun pinAmount(pin: Int): Float = pinRow(pin).let { if (it < 0) 0f else raw[it + 3] }
    fun pinReach(pin: Int): Float = pinRow(pin).let { if (it < 0) 0f else raw[it + 4] }
    fun pinChain(pin: Int): Int = pinRow(pin).let { if (it < 0) -1 else raw[it + 5].toInt() }
    fun pinAngleKeyHere(pin: Int): Boolean = pinRow(pin).let { it >= 0 && raw[it + 6] >= 99.5f }
    fun bendPins(): Set<Int> {
        val out = HashSet<Int>()
        for (k in 0 until pins) {
            val o = PuppetRig.HEADER + k * PuppetRig.PIN
            if (o + PuppetRig.PIN <= raw.size && raw[o + 1].toInt() == PuppetRig.PIN_BEND) out += raw[o].toInt()
        }
        return out
    }

    private fun chain(c: Int) = chainBase + c * PuppetRig.CHAIN
    fun chainOn(c: Int): Boolean = ok && chain(c) + PuppetRig.CHAIN <= raw.size && raw[chain(c)] > 0.5f
    fun chainPins(c: Int): List<Int> {
        if (!chainOn(c)) return emptyList()
        val n = raw[chain(c) + 1].toInt().coerceIn(0, 8)
        return (0 until n).map { raw[chain(c) + 3 + it].toInt() }.filter { it >= 0 }
    }
    fun chainPreset(c: Int): Int = if (chainOn(c)) raw[chain(c) + 2].toInt() else 0
    /** Campo da física (Puppet.hpp ChainField, 4..15). */
    fun chainField(c: Int, field: Int): Float = if (chainOn(c)) raw[chain(c) + 11 + (field - PuppetRig.FIELD_FIRST)] else 0f
    fun chains(): List<Int> = (0 until PuppetRig.MAX_CHAINS).filter { chainOn(it) }

    private fun param(p: Int) = paramBase + p * PuppetRig.PARAM
    fun paramUsed(p: Int): Boolean = ok && param(p) + PuppetRig.PARAM <= raw.size && raw[param(p)] > 0.5f
    fun paramSymmetric(p: Int): Boolean = paramUsed(p) && raw[param(p) + 1] > 0.5f
    fun paramValue(p: Int): Float = if (paramUsed(p)) raw[param(p) + 2] else 0f
    fun paramKeyHere(p: Int): Boolean = paramUsed(p) && raw[param(p) + 3] > 0.5f
    fun paramAnimated(p: Int): Boolean = paramUsed(p) && raw[param(p) + 4] > 0.5f
    fun params(): List<Int> = (0 until PuppetRig.MAX_PARAMS).filter { paramUsed(it) }
}

private fun fmt(v: Float, digits: Int): String =
    if (digits == 0) v.roundToInt().toString() else String.format(java.util.Locale.ROOT, "%.${digits}f", v)

/**
 * Régua do rig: a linha de régua do app com o que o leitor de tela precisa
 * (valor, faixa e ajuste direto). `onValue(v, continuing)`.
 */
@Composable
private fun RigSlider(
    label: String, value: Float, min: Float, max: Float, digits: Int, tag: String,
    onValue: (Float, Boolean) -> Unit, onEnd: () -> Unit,
    keyframe: KeyframeLook = KeyframeLook.None, onKey: () -> Unit = {}, enabled: Boolean = true,
) {
    var dragging by remember { mutableStateOf(false) }
    PropertyRow(
        label = label,
        value = value,
        unitsPerDp = (max - min) / 180f,
        min = min,
        max = max,
        format = { fmt(it, digits) },
        selected = keyframe != KeyframeLook.None,
        onSelect = onKey,
        onGestureStart = { dragging = false },
        onValue = { v -> onValue(v.coerceIn(min, max), dragging); dragging = true },
        onGestureEnd = { if (dragging) onEnd(); dragging = false },
        onTapValue = {},
        modifier = Modifier.testTag(tag).semantics {
            contentDescription = label
            stateDescription = fmt(value, digits)
            progressBarRangeInfo = ProgressBarRangeInfo(value.coerceIn(min, max), min..max)
            setProgress { next -> onValue(next.coerceIn(min, max), false); onEnd(); true }
        },
        keyframe = keyframe,
        enabled = enabled,
    )
}

/** As quatro abas do rig: Pinos, Malha, Balanço e Parâmetros. */
@Composable
internal fun PuppetRigTools(store: EditorStore, layer: Long, effect: Int, editing: Boolean, locked: Boolean) {
    val revision = store.rigRevision
    val rig = remember(layer, effect, revision, store.curveRevision, store.panelPlayhead) {
        PuppetRigInfo(store.puppetRig(layer, effect))
    }
    if (!rig.ok) return
    PuppetStage.bendPins = rig.bendPins()
    val tabs = listOf(
        stringResource(R.string.puppet_tab_pins), stringResource(R.string.puppet_tab_mesh),
        stringResource(R.string.puppet_tab_sway), stringResource(R.string.puppet_tab_params),
    )
    Column(Modifier.fillMaxWidth().padding(top = 6.dp)) {
        ScrollTabs(tabs, PuppetStage.tab, onSelect = { t ->
            PuppetStage.tab = t
            if (t != 2) PuppetStage.picking = null
            if (t != 3) PuppetStage.posing = false
        }, modifier = Modifier.testTag("fx.puppet.tabs"))
        when (PuppetStage.tab) {
            0 -> PinTab(store, layer, effect, rig, locked)
            1 -> MeshTab(store, layer, effect, rig, locked)
            2 -> SwayTab(store, layer, effect, rig, editing, locked)
            else -> ParamTab(store, layer, effect, rig, editing, locked)
        }
    }
}

@Composable
private fun PinTab(store: EditorStore, layer: Long, effect: Int, rig: PuppetRigInfo, locked: Boolean) {
    val pin = PuppetStage.selected
    if (pin < 0 || rig.pinRow(pin) < 0) {
        KitHint(stringResource(R.string.puppet_pin_hint))
        return
    }
    val type = rig.pinType(pin)
    val names = listOf(R.string.puppet_pin_position, R.string.puppet_pin_starch, R.string.puppet_pin_bend, R.string.puppet_pin_overlap)
    ChipRow {
        names.forEachIndexed { t, name ->
            KitChip(stringResource(name), on = type == t, modifier = Modifier.testTag("fx.puppet.pinType.$t")) {
                if (!locked) store.puppetRigEdit(layer, effect, PuppetRig.SET_PIN_TYPE, pin, 0, floatArrayOf(t.toFloat()))
            }
        }
    }
    KitHint(stringResource(R.string.puppet_pin_types_hint))
    val end = { store.rigGestureEnd() }
    when (type) {
        PuppetRig.PIN_STARCH, PuppetRig.PIN_OVERLAP -> {
            val overlap = type == PuppetRig.PIN_OVERLAP
            RigSlider(stringResource(if (overlap) R.string.puppet_pin_front else R.string.puppet_pin_amount),
                rig.pinAmount(pin), if (overlap) -100f else 0f, 100f, 0, "fx.puppet.pinAmount",
                { v, c -> store.puppetRigEdit(layer, effect, PuppetRig.SET_PIN_SHAPE, pin, 0, floatArrayOf(v, Float.NaN), c) }, end,
                enabled = !locked)
        }
        PuppetRig.PIN_BEND -> {
            val look = if (rig.pinAngleKeyHere(pin)) KeyframeLook.KeyHere else KeyframeLook.None
            RigSlider(stringResource(R.string.puppet_pin_angle), rig.pinAngle(pin), -180f, 180f, 0, "fx.puppet.pinAngle",
                { v, c -> store.puppetRigEdit(layer, effect, PuppetRig.SET_PIN_ANGLE, pin, -1, floatArrayOf(v), c) }, end,
                keyframe = look, enabled = !locked)
        }
    }
    if (type != PuppetRig.PIN_POSITION) {
        RigSlider(stringResource(R.string.puppet_pin_reach), rig.pinReach(pin) * 100f, 1f, 100f, 0, "fx.puppet.pinReach",
            { v, c -> store.puppetRigEdit(layer, effect, PuppetRig.SET_PIN_SHAPE, pin, 0, floatArrayOf(Float.NaN, v / 100f), c) }, end,
            enabled = !locked)
    }
}

@Composable
private fun MeshTab(store: EditorStore, layer: Long, effect: Int, rig: PuppetRigInfo, locked: Boolean) {
    val end = { store.rigGestureEnd() }
    fun send(values: FloatArray, c: Boolean) = store.puppetRigEdit(layer, effect, PuppetRig.SET_MESH, 0, 0, values, c)
    RigSlider(stringResource(R.string.puppet_mesh_triangles), rig.triangles, 20f, 1500f, 0, "fx.puppet.triangles",
        { v, c -> send(floatArrayOf(v, Float.NaN, Float.NaN), c) }, end, enabled = !locked)
    RigSlider(stringResource(R.string.puppet_mesh_expansion), rig.expansion, 0f, 100f, 0, "fx.puppet.expansion",
        { v, c -> send(floatArrayOf(Float.NaN, v, Float.NaN), c) }, end, enabled = !locked)
    RigSlider(stringResource(R.string.puppet_mesh_rigidity), rig.rigidity, 0f, 100f, 0, "fx.puppet.rigidity",
        { v, c -> send(floatArrayOf(Float.NaN, Float.NaN, v), c) }, end, enabled = !locked)
    ToggleLine(stringResource(R.string.puppet_mesh_show), PuppetStage.showMesh, Modifier.testTag("fx.puppet.showMesh")) {
        PuppetStage.showMesh = it
    }
    KitHint(stringResource(R.string.puppet_mesh_hint))
}

@Composable
private fun SwayTab(store: EditorStore, layer: Long, effect: Int, rig: PuppetRigInfo, editing: Boolean, locked: Boolean) {
    val chains = rig.chains()
    val picking = PuppetStage.picking
    val needPins = stringResource(R.string.puppet_sway_need_pins)
    val full = stringResource(R.string.puppet_sway_full)
    if (picking != null) {
        KitHint(stringResource(R.string.puppet_sway_pick_hint))
        KitHint(stringResource(R.string.puppet_sway_picked, picking.size))
        ChipRow {
            KitChip(stringResource(R.string.puppet_sway_create), on = picking.size >= 2, modifier = Modifier.testTag("fx.puppet.swayCreate")) {
                if (picking.size < 2) { store.showToast(needPins); return@KitChip }
                val slot = store.puppetRigEdit(layer, effect, PuppetRig.ADD_CHAIN, 0, 0, FloatArray(picking.size) { picking[it].toFloat() })
                if (slot == -2) store.showToast(full)
                if (slot >= 0) PuppetStage.chain = slot
                PuppetStage.picking = null
            }
            KitChip(stringResource(R.string.common_cancel), on = false, modifier = Modifier.testTag("fx.puppet.swayCancel")) {
                PuppetStage.picking = null
            }
        }
        return
    }
    ChipRow {
        chains.forEachIndexed { i, c ->
            KitChip(stringResource(R.string.puppet_sway_chain, i + 1), on = PuppetStage.chain == c,
                modifier = Modifier.testTag("fx.puppet.sway.$c")) { PuppetStage.chain = c }
        }
        if (!locked) KitChip(stringResource(R.string.puppet_sway_add), on = false, modifier = Modifier.testTag("fx.puppet.swayAdd")) {
            if (rig.pins < 2) { store.showToast(needPins); return@KitChip }
            if (chains.size >= PuppetRig.MAX_CHAINS) { store.showToast(full); return@KitChip }
            if (!editing) PuppetStage.editing = true
            PuppetStage.picking = emptyList()
        }
    }
    val c = PuppetStage.chain.takeIf { it in chains } ?: chains.firstOrNull()
    if (c == null) {
        KitHint(stringResource(R.string.puppet_sway_hint))
        return
    }
    if (PuppetStage.chain != c) PuppetStage.chain = c
    val presets = listOf(1 to R.string.puppet_sway_light, 2 to R.string.puppet_sway_medium, 3 to R.string.puppet_sway_heavy)
    ChipRow {
        presets.forEach { (preset, name) ->
            KitChip(stringResource(name), on = rig.chainPreset(c) == preset, modifier = Modifier.testTag("fx.puppet.preset.$preset")) {
                if (!locked) store.puppetRigEdit(layer, effect, PuppetRig.APPLY_PRESET, c, preset)
            }
        }
    }
    fun set(field: Int, v: Float, cont: Boolean) = store.puppetRigEdit(layer, effect, PuppetRig.SET_CHAIN_FIELD, c, field, floatArrayOf(v), cont)
    ToggleLine(stringResource(R.string.puppet_sway_auto), rig.chainField(c, PuppetRig.FIELD_AUTO) > 0.5f,
        Modifier.testTag("fx.puppet.swayAuto")) { if (!locked) set(PuppetRig.FIELD_AUTO, if (it) 1f else 0f, false) }
    ToggleLine(stringResource(R.string.puppet_sway_lock_root), rig.chainField(c, PuppetRig.FIELD_LOCK_ROOT) > 0.5f,
        Modifier.testTag("fx.puppet.swayLockRoot")) { if (!locked) set(PuppetRig.FIELD_LOCK_ROOT, if (it) 1f else 0f, false) }
    data class Row(val field: Int, val label: Int, val min: Float, val max: Float, val tag: String)
    val rows = listOf(
        Row(4, R.string.puppet_sway_stiffness, 0f, 100f, "stiffness"),
        Row(5, R.string.puppet_sway_damping, 0f, 100f, "damping"),
        Row(6, R.string.puppet_sway_gravity, -100f, 100f, "gravity"),
        Row(7, R.string.puppet_sway_wind, -100f, 100f, "wind"),
        Row(8, R.string.puppet_sway_speed, 10f, 400f, "speed"),
        Row(9, R.string.puppet_sway_strength, 0f, 200f, "strength"),
        Row(10, R.string.puppet_sway_wave, 0f, 100f, "wave"),
        Row(11, R.string.puppet_sway_tip_weight, 0f, 100f, "tipWeight"),
        Row(12, R.string.puppet_sway_randomness, 0f, 100f, "randomness"),
        Row(PuppetRig.FIELD_SEED, R.string.puppet_sway_seed, 0f, 9999f, "seed"),
    )
    val end = { store.rigGestureEnd() }
    rows.forEach { r ->
        RigSlider(stringResource(r.label), rig.chainField(c, r.field), r.min, r.max, 0, "fx.puppet.sway.${r.tag}",
            { v, cont -> set(r.field, v, cont) }, end, enabled = !locked)
    }
    KitHint(stringResource(R.string.puppet_sway_hint))
    if (!locked) ChipRow {
        KitChip(stringResource(R.string.puppet_sway_delete), on = false, modifier = Modifier.testTag("fx.puppet.swayDelete")) {
            store.puppetRigEdit(layer, effect, PuppetRig.DELETE_CHAIN, c)
            PuppetStage.chain = -1
        }
    }
}

@Composable
private fun ParamTab(store: EditorStore, layer: Long, effect: Int, rig: PuppetRigInfo, editing: Boolean, locked: Boolean) {
    val params = rig.params()
    val names = remember(layer, effect, store.rigRevision) { store.puppetRigNames(layer, effect) }
    val full = stringResource(R.string.puppet_param_full)
    val extreme = stringResource(R.string.puppet_param_extreme)
    val newName = stringResource(R.string.puppet_param_name, params.size + 1)
    ChipRow {
        params.forEach { p ->
            KitChip(names.getOrNull(p) ?: "", on = PuppetStage.param == p, modifier = Modifier.testTag("fx.puppet.param.$p")) {
                PuppetStage.param = if (PuppetStage.param == p) -1 else p
                PuppetStage.posing = false
            }
        }
        if (!locked) KitChip(stringResource(R.string.puppet_param_add), on = false, modifier = Modifier.testTag("fx.puppet.paramAdd")) {
            if (params.size >= PuppetRig.MAX_PARAMS) { store.showToast(full); return@KitChip }
            val slot = store.puppetRigEdit(layer, effect, PuppetRig.ADD_PARAM, 0, 1)
            if (slot == -2) store.showToast(full)
            if (slot >= 0) {
                store.puppetRigRename(layer, effect, slot, newName)
                PuppetStage.param = slot
            }
        }
    }
    val p = PuppetStage.param.takeIf { it in params }
    if (p == null) {
        if (PuppetStage.param >= 0) PuppetStage.param = -1
        KitHint(stringResource(R.string.puppet_param_hint))
        return
    }
    val symmetric = rig.paramSymmetric(p)
    val look = when {
        rig.paramKeyHere(p) -> KeyframeLook.KeyHere
        rig.paramAnimated(p) -> KeyframeLook.Animated
        else -> KeyframeLook.None
    }
    val name = names.getOrNull(p) ?: ""
    RigSlider(name.ifEmpty { stringResource(R.string.puppet_param_value) }, rig.paramValue(p), if (symmetric) -1f else 0f, 1f, 2,
        "fx.puppet.paramValue",
        { v, c -> store.puppetRigEdit(layer, effect, PuppetRig.SET_PARAM_VALUE, p, 0, floatArrayOf(v), c) },
        { store.rigGestureEnd() },
        keyframe = look,
        onKey = { if (!locked) store.puppetRigEdit(layer, effect, PuppetRig.TOGGLE_PARAM_KEY, p) },
        enabled = !locked)
    ToggleLine(stringResource(R.string.puppet_param_symmetric), symmetric, Modifier.testTag("fx.puppet.paramRange")) {
        if (!locked) store.puppetRigEdit(layer, effect, PuppetRig.SET_PARAM_RANGE, p, if (it) 1 else 0)
    }
    ToggleLine(stringResource(R.string.puppet_param_pose), PuppetStage.posing, Modifier.testTag("fx.puppet.paramPose")) { on ->
        if (on && abs(rig.paramValue(p)) < 0.05f) { store.showToast(extreme); return@ToggleLine }
        PuppetStage.posing = on && !locked
        if (on && !editing) PuppetStage.editing = true
    }
    KitHint(stringResource(R.string.puppet_param_hint))
    var renaming by remember(p) { mutableStateOf(false) }
    if (!locked) ChipRow {
        KitChip(stringResource(R.string.puppet_param_rename), on = false, modifier = Modifier.testTag("fx.puppet.paramRename")) { renaming = true }
        KitChip(stringResource(R.string.puppet_param_clear), on = false, modifier = Modifier.testTag("fx.puppet.paramClear")) {
            store.puppetRigEdit(layer, effect, PuppetRig.CLEAR_POSE, p)
        }
        KitChip(stringResource(R.string.puppet_param_delete), on = false, modifier = Modifier.testTag("fx.puppet.paramDelete")) {
            store.puppetRigEdit(layer, effect, PuppetRig.DELETE_PARAM, p)
            PuppetStage.param = -1
            PuppetStage.posing = false
        }
    }
    if (renaming) {
        var text by remember { mutableStateOf(name) }
        AlertDialog(
            onDismissRequest = { renaming = false },
            title = { Text(stringResource(R.string.puppet_param_rename)) },
            text = {
                OutlinedTextField(text, { text = it.take(64) }, singleLine = true,
                    modifier = Modifier.testTag("fx.puppet.paramName"))
            },
            confirmButton = {
                TextButton(onClick = {
                    store.puppetRigRename(layer, effect, p, text)
                    renaming = false
                }) { Text(stringResource(R.string.common_save)) }
            },
            dismissButton = { TextButton(onClick = { renaming = false }) { Text(stringResource(R.string.common_cancel)) } },
        )
    }
}
