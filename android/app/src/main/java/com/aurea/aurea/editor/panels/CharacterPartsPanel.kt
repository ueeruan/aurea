package com.aurea.aurea.editor.panels

import androidx.activity.compose.BackHandler
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.Spacer
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.height
import androidx.compose.foundation.layout.padding
import androidx.compose.runtime.Composable
import androidx.compose.ui.Modifier
import androidx.compose.ui.platform.testTag
import androidx.compose.ui.res.stringResource
import androidx.compose.ui.unit.dp
import com.aurea.aurea.R
import com.aurea.aurea.editor.CharacterPartsState
import com.aurea.aurea.editor.PartRoleItem
import com.aurea.aurea.editor.PartTool
import com.aurea.aurea.ui.theme.CupertinoGlyph

/**
 * "Corrigir partes" no painel: a ferramenta, a parte certa e o pincel, nos cartões do fluxo
 * de edição. A tela de pintar é o palco (CharacterParts.kt); gêmeo iOS: CharacterPartsView.swift.
 */
@Composable
internal fun CharacterPartsPanel(env: PanelEnv) {
    val parts = env.store.characterParts
    BackHandler { parts.finish() }
    PanelFrame(rail = PanelRail(onBack = { parts.finish() }, supportsAnimation = false)) {
        AmParams {
            Column(Modifier.fillMaxWidth().padding(bottom = 10.dp).testTag("live2d.corrigir.painel")) {
                Row(Modifier.fillMaxWidth().padding(top = 4.dp), horizontalArrangement = Arrangement.spacedBy(6.dp)) {
                    AmTile(CupertinoGlyph.ArrowUturnLeft, stringResource(R.string.common_undo), "live2d.corrigir.desfazer", parts.steps == 0, Modifier.weight(1f)) { parts.undo() }
                    AmTile(CupertinoGlyph.Xmark, stringResource(R.string.common_cancel), "live2d.corrigir.cancelar", false, Modifier.weight(1f)) { parts.close() }
                    AmTile(CupertinoGlyph.CheckmarkAlt, stringResource(R.string.common_apply), "live2d.corrigir.aplicar", !parts.changed, Modifier.weight(1f)) { parts.finish() }
                }
                AmCard(stringResource(R.string.l2d_fix_tool), tag = "live2d.corrigir.ferramenta") {
                    Column(Modifier.padding(horizontal = 11.dp)) { KitHint(stringResource(R.string.l2d_fix_hint)) }
                    AmChoiceRow(stringResource(R.string.l2d_fix_tool),
                        listOf(R.string.l2d_fix_brush, R.string.l2d_fix_fill, R.string.l2d_fix_pick).map { stringResource(it) },
                        parts.tool.ordinal, "live2d.corrigir.ferramentas") { parts.tool = PartTool.entries[it] }
                    if (parts.tool == PartTool.Brush) {
                        HumanRow(env, stringResource(R.string.l2d_fix_size), parts.radius * 1000f, 1f, 2f, 120f, "", 0, 20f,
                            onStart = {}, onValue = { parts.radius = it / 1000f }, onEnd = {}, onCommit = { parts.radius = it / 1000f }, keyTag = "live2d.corrigir.tamanho")
                        AmToggleRow(stringResource(R.string.l2d_fix_snap), parts.snap, Modifier.testTag("live2d.corrigir.traco")) { parts.snap = it }
                    }
                }
                Roles(R.string.l2d_pad_head, "cabeca", CharacterPartsState.Head, parts)
                Roles(R.string.l2d_copy_eyes, "olhos", CharacterPartsState.Eyes, parts)
                Roles(R.string.l2d_sway, "corpo", CharacterPartsState.Body, parts)
                Spacer(Modifier.height(6.dp))
                RoleRows(CharacterPartsState.offered(CharacterPartsState.Out, parts.present), parts)
            }
        }
    }
}

@Composable
private fun Roles(title: Int, tag: String, items: List<PartRoleItem>, parts: CharacterPartsState) {
    AmCard(stringResource(title), tag = "live2d.corrigir.$tag") { RoleRows(CharacterPartsState.offered(items, parts.present), parts) }
}

@Composable
private fun RoleRows(items: List<PartRoleItem>, parts: CharacterPartsState) {
    items.chunked(3).forEach { row ->
        Row(Modifier.fillMaxWidth().padding(horizontal = 6.dp), horizontalArrangement = Arrangement.spacedBy(6.dp)) {
            row.forEach { item ->
                AmChip(stringResource(item.label), parts.role == item.role, Modifier.weight(1f).testTag("live2d.papel.${item.role}")) {
                    parts.choose(item.role)
                    // Escolher uma parte é para pintar: "Identificar" já fez o papel dele.
                    if (parts.tool == PartTool.Pick) parts.tool = PartTool.Brush
                }
            }
            repeat(3 - row.size) { Spacer(Modifier.weight(1f)) }
        }
    }
}
