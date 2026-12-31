package com.aurea.aurea.editor.panels

import androidx.compose.foundation.background
import androidx.compose.foundation.horizontalScroll
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.Spacer
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.height
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.size
import androidx.compose.foundation.layout.width
import androidx.compose.foundation.rememberScrollState
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.saveable.rememberSaveable
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.clip
import androidx.compose.ui.platform.testTag
import androidx.compose.ui.res.stringResource
import androidx.compose.ui.semantics.contentDescription
import androidx.compose.ui.semantics.selected
import androidx.compose.ui.semantics.semantics
import androidx.compose.ui.text.TextStyle
import androidx.compose.ui.unit.dp
import androidx.compose.ui.unit.sp
import com.aurea.aurea.R
import com.aurea.aurea.ui.theme.AureaColors
import com.aurea.aurea.ui.theme.AureaType
import com.aurea.aurea.ui.theme.tocavel
import kotlin.math.roundToInt

/** O efeito do motor que guarda o kit de céu da nuvem 3D (cloud3d::Param). */
internal const val CLOUD3D_KEY = "aurea.shape3d.cloud"
private const val PARAM_TYPE = 0
private const val PARAM_SEED = 1

/** Os 20 tipos, na ordem do motor (cloud3d::kTypeCount), em cinco grupos. */
private val CloudGroups: List<Pair<Int, List<Pair<Int, Int>>>> = listOf(
    R.string.cloud3d_group_low to listOf(
        0 to R.string.fxo_cloud_cumulus, 1 to R.string.fxo_cloud_towering_cumulus, 2 to R.string.fxo_cloud_stratus,
        3 to R.string.fxo_cloud_stratocumulus, 4 to R.string.fxo_cloud_nimbostratus),
    R.string.cloud3d_group_mid to listOf(
        5 to R.string.fxo_cloud_altocumulus, 6 to R.string.fxo_cloud_altostratus, 7 to R.string.fxo_cloud_lenticular),
    R.string.cloud3d_group_high to listOf(
        8 to R.string.fxo_cloud_cirrus, 9 to R.string.fxo_cloud_cirrostratus, 10 to R.string.fxo_cloud_cirrocumulus),
    R.string.cloud3d_group_storm to listOf(
        11 to R.string.fxo_cloud_cumulonimbus, 12 to R.string.fxo_cloud_mammatus, 13 to R.string.fxo_cloud_shelf,
        14 to R.string.fxo_cloud_roll),
    R.string.cloud3d_group_ground to listOf(
        15 to R.string.fxo_cloud_fog_bank, 16 to R.string.fxo_cloud_mist, 17 to R.string.fxo_cloud_smoke,
        18 to R.string.fxo_cloud_dust, 19 to R.string.fxo_cloud_ash),
)

/**
 * Aba CÉU da nuvem 3D (10/12/2026): o tipo em fichas por grupo (baixas, médias,
 * altas, tempestade, rasteiras), "Sortear" outra forma do mesmo tipo e, abaixo,
 * o efeito Nuvem 3D do motor (Forma · Luz · Movimento · Realismo), com os
 * keyframes de qualquer efeito. Nuvem antiga (sem o efeito) continua igual até
 * a pessoa escolher um tipo. Par do iOS: `CloudSkyTab` em Panel3DView.swift.
 */
@Composable
internal fun CloudSkyTab(env: PanelEnv, host: FxHost? = null) {
    val store = env.store
    val type = effectTypeId(CLOUD3D_KEY)
    val effect = store.effects.firstOrNull { it.typeId == type }
    val params = effect?.let { store.effectParams[it.effectId] }.orEmpty()
    val typeParam = params.firstOrNull { it.index == PARAM_TYPE }
    val seedParam = params.firstOrNull { it.index == PARAM_SEED }
    val current = typeParam?.value?.getOrNull(0)?.roundToInt() ?: -1
    // Nuvem antiga: o toque num tipo põe o efeito; o tipo entra quando ele aparecer.
    var pending by rememberSaveable(store.primary) { mutableStateOf(-1) }
    LaunchedEffect(effect?.effectId, typeParam != null, pending) {
        val p = typeParam
        if (pending >= 0 && effect != null && p != null) {
            store.setEffectParam(effect.effectId, p, pending.toFloat())
            pending = -1
        }
    }
    fun pick(t: Int) {
        if (effect != null && typeParam != null) store.setEffectParam(effect.effectId, typeParam, t.toFloat())
        else if (effect == null) {
            pending = t
            store.addEffect(type, listOfNotNull(store.primary))
        }
    }
    val rerollDesc = stringResource(R.string.cloud3d_reroll_desc)
    if (com.aurea.aurea.ui.ds.LocalAmParams.current) {
        val chosen = CloudGroups.flatMap { it.second }.firstOrNull { it.first == (if (pending >= 0) pending else current) }
        val entries = CloudGroups.flatMap { (group, types) ->
            listOf(com.aurea.aurea.ui.ds.MenuEntry.Header(stringResource(group))) + types.map { (value, res) ->
                com.aurea.aurea.ui.ds.MenuEntry.Item(stringResource(res), selected = value == current, tag = "panel3d.sky.type.$value") { pick(value) }
            }
        }
        val bare = com.aurea.aurea.ui.ds.LocalAureaMin.current
        val head: @Composable () -> Unit = {
            Row(Modifier.fillMaxWidth().then(if (bare) Modifier else Modifier.padding(horizontal = 6.dp).padding(top = 6.dp).clip(RoundedCornerShape(5.dp)).background(AureaColors.FxListSurface))
                .testTag("panel3d.sky"), verticalAlignment = Alignment.CenterVertically) {
                val title = stringResource(R.string.cloud3d_type_title)
                AmLabel(title)
                com.aurea.aurea.ui.ds.FxDropdownBox(chosen?.let { stringResource(it.second) } ?: "—", entries, Modifier.weight(1f), tag = "panel3d.sky.type", contentDescription = title)
                if (effect != null && seedParam != null) Box(Modifier.size(48.dp, 44.dp).testTag("panel3d.sky.reroll").semantics { contentDescription = rerollDesc }
                    .tocavel(onClick = {
                        val seed = seedParam.value.getOrNull(0)?.roundToInt() ?: 0
                        var next = (1..99_999).random()
                        if (next == seed) next = next % 99_999 + 1
                        store.setEffectParam(effect.effectId, seedParam, next.toFloat())
                    }), contentAlignment = Alignment.Center) {
                    com.aurea.aurea.ui.theme.CupertinoIcon(com.aurea.aurea.ui.theme.CupertinoGlyph.Arrow2Squarepath, 19.dp, AureaColors.Accent)
                } else Spacer(Modifier.width(6.dp))
            }
        }
        if (effect != null && host != null) EffectsPanel(env, focusedType = type, host = FxHost(host.tabs, host.selectedTab, host.onTab, head))
        else Column(Modifier.fillMaxSize()) { head(); KitHint(stringResource(R.string.cloud3d_legacy_hint)) }
        return
    }
    Column(Modifier.fillMaxSize().testTag("panel3d.sky")) {
        Column(Modifier.padding(start = 14.dp, end = 14.dp, top = 10.dp, bottom = 4.dp)) {
            Row(verticalAlignment = Alignment.CenterVertically) {
                Text(stringResource(R.string.cloud3d_type_title), modifier = Modifier.weight(1f),
                    style = AureaType.Base.merge(TextStyle(fontSize = 12.sp, color = AureaColors.Muted)))
                if (effect != null && seedParam != null) {
                    val seed = seedParam.value.getOrNull(0)?.roundToInt() ?: 0
                    Text("${stringResource(R.string.cloud3d_seed)} $seed",
                        style = AureaType.Base.merge(TextStyle(fontSize = 11.5.sp, color = AureaColors.Muted)))
                    Spacer(Modifier.width(8.dp))
                    Box(Modifier.clip(RoundedCornerShape(8.dp)).background(AureaColors.Chip)
                        .tocavel(onClick = {
                            var next = (1..99_999).random()
                            if (next == seed) next = next % 99_999 + 1
                            store.setEffectParam(effect.effectId, seedParam, next.toFloat())
                        })
                        .semantics { contentDescription = rerollDesc }
                        .testTag("panel3d.sky.reroll")
                        .padding(horizontal = 12.dp, vertical = 6.dp)) {
                        Text(stringResource(R.string.cloud3d_reroll), style = AureaType.Base.merge(TextStyle(fontSize = 12.sp, color = AureaColors.Text)))
                    }
                }
            }
            if (effect == null) {
                Spacer(Modifier.height(6.dp))
                Text(stringResource(R.string.cloud3d_legacy_hint),
                    style = AureaType.Base.merge(TextStyle(fontSize = 12.sp, color = AureaColors.Muted)))
            }
            // Duas linhas: o grupo (abre no do tipo atual) e os tipos dele.
            val currentGroup = CloudGroups.indexOfFirst { g -> g.second.any { it.first == current || it.first == pending } }
            var shownGroup by rememberSaveable(store.primary) { mutableStateOf(-1) }
            val shown = if (shownGroup >= 0) shownGroup else currentGroup.coerceAtLeast(0)
            Spacer(Modifier.height(8.dp))
            Row(Modifier.fillMaxWidth().horizontalScroll(rememberScrollState()), horizontalArrangement = Arrangement.spacedBy(6.dp)) {
                CloudGroups.forEachIndexed { i, (group, _) ->
                    val on = i == shown
                    Box(Modifier.clip(RoundedCornerShape(14.dp))
                        .background(if (on) AureaColors.ContentStrongLine else AureaColors.Chip.copy(alpha = 0f))
                        .tocavel(onClick = { shownGroup = i })
                        .semantics { selected = on }
                        .testTag("panel3d.sky.group.$i")
                        .padding(horizontal = 10.dp, vertical = 4.dp)) {
                        Text(stringResource(group), style = AureaType.Base.merge(TextStyle(fontSize = 11.5.sp,
                            color = if (on) AureaColors.Text else AureaColors.Muted)))
                    }
                }
            }
            CloudGroups.getOrNull(shown)?.let { (group, types) ->
                val groupName = stringResource(group)
                Spacer(Modifier.height(6.dp))
                Row(Modifier.fillMaxWidth().horizontalScroll(rememberScrollState()), horizontalArrangement = Arrangement.spacedBy(6.dp)) {
                    types.forEach { (value, res) ->
                        val on = value == current || value == pending
                        val name = stringResource(res)
                        Box(Modifier.clip(RoundedCornerShape(8.dp))
                            .background(if (on) AureaColors.Accent else AureaColors.Chip)
                            .tocavel(onClick = { pick(value) })
                            .semantics { contentDescription = "$groupName: $name"; selected = on }
                            .testTag("panel3d.sky.type.$value")
                            .padding(horizontal = 11.dp, vertical = 6.dp)) {
                            Text(name, style = AureaType.Base.merge(TextStyle(fontSize = 12.sp,
                                color = if (on) AureaColors.OnAccent else AureaColors.Text)))
                        }
                    }
                }
            }
            if (effect != null) {
                Spacer(Modifier.height(8.dp))
                Text(stringResource(R.string.cloud3d_hint),
                    style = AureaType.Base.merge(TextStyle(fontSize = 11.5.sp, color = AureaColors.Muted)))
            }
        }
        // Forma, Luz, Movimento e Realismo: o cartão do efeito (seções, ◆ e curvas de sempre).
        if (effect != null) Box(Modifier.weight(1f)) { EffectsPanel(env, focusedType = type) }
    }
}
