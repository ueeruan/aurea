package com.aurea.aurea.editor.panels

import android.net.Uri
import androidx.activity.compose.rememberLauncherForActivityResult
import androidx.activity.result.contract.ActivityResultContracts
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.padding
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.rememberCoroutineScope
import androidx.compose.runtime.setValue
import androidx.compose.ui.Modifier
import androidx.compose.ui.platform.testTag
import androidx.compose.ui.res.stringResource
import androidx.compose.ui.text.TextStyle
import androidx.compose.ui.unit.dp
import androidx.compose.ui.unit.sp
import com.aurea.aurea.R
import com.aurea.aurea.state.PbrArchiveMaterial
import com.aurea.aurea.ui.ds.AureaDialog
import com.aurea.aurea.ui.ds.DialogAction
import com.aurea.aurea.ui.ds.DialogRole
import com.aurea.aurea.ui.theme.AureaColors
import com.aurea.aurea.ui.theme.AureaType
import kotlinx.coroutines.launch

/** Os nomes dos 6 mapas (mesma ordem da forma 3D, do terreno e do motor). */
internal val PbrMapNames = intArrayOf(R.string.pbr_base_color, R.string.pbr_normal, R.string.pbr_roughness,
    R.string.pbr_metallic, R.string.pbr_ao, R.string.pbr_height)

/**
 * 1.2.0 (F7): "Importar material (.zip)". Escolhe o ZIP do site como veio (sem
 * renomear), o motor reconhece os mapas pelo nome; com vários materiais no pacote,
 * a pessoa escolhe um. Embaixo, o que foi reconhecido e o que não — os mapas que
 * faltarem ou vierem errados se trocam nas linhas de mapa de sempre.
 * Par do iOS: `PbrArchiveButton` (Shape3DViews.swift).
 */
@Composable
internal fun PbrArchiveButton(
    tag: String,
    enabled: Boolean = true,
    run: suspend (Uri) -> Pair<Int, List<PbrArchiveMaterial>>,
    apply: (PbrArchiveMaterial) -> Unit,
) {
    val scope = rememberCoroutineScope()
    var busy by remember { mutableStateOf(false) }
    var summary by remember { mutableStateOf<String?>(null) }
    var choices by remember { mutableStateOf<List<PbrArchiveMaterial>>(emptyList()) }
    val mapLabels = PbrMapNames.map { stringResource(it) }
    val recognizedFmt = stringResource(R.string.f7_import_recognized)
    val unknownFmt = stringResource(R.string.f7_import_unknown)
    val dxText = stringResource(R.string.f7_import_dx)
    val noneText = stringResource(R.string.f7_import_none)
    fun use(m: PbrArchiveMaterial) {
        apply(m)
        val parts = mutableListOf(String.format(recognizedFmt, m.name, m.recognized.joinToString(", ") { mapLabels[it] }))
        if (m.normalDirectX) parts += dxText
        if (m.unknown.isNotEmpty()) parts += String.format(unknownFmt, m.unknown.size)
        summary = parts.joinToString("\n")
    }
    val picker = rememberLauncherForActivityResult(ActivityResultContracts.OpenDocument()) { uri ->
        if (uri == null) return@rememberLauncherForActivityResult
        busy = true
        summary = null
        scope.launch {
            val (code, mats) = run(uri)
            busy = false
            when {
                code != 0 || mats.isEmpty() -> summary = noneText
                mats.size == 1 -> use(mats.first())
                else -> choices = mats
            }
        }
    }
    Column(Modifier.fillMaxWidth().padding(vertical = kitSide(4.dp))) {
        if (com.aurea.aurea.ui.ds.LocalAmParams.current) AmNavRow(com.aurea.aurea.ui.theme.CupertinoGlyph.Plus, stringResource(if (busy) R.string.pbr_applying else R.string.f7_import_zip), tag, enabled = enabled && !busy) {
            picker.launch(arrayOf("application/zip", "application/x-zip-compressed", "application/octet-stream"))
        } else KitChip(stringResource(if (busy) R.string.pbr_applying else R.string.f7_import_zip), on = false,
            Modifier.testTag(tag)) {
            if (enabled && !busy) picker.launch(arrayOf("application/zip", "application/x-zip-compressed", "application/octet-stream"))
        }
        summary?.let {
            Text(it, Modifier.padding(top = 4.dp, start = kitInset(), end = kitInset()).testTag("$tag.summary"),
                style = AureaType.Base.merge(TextStyle(fontSize = 12.sp, color = AureaColors.Muted)))
        }
    }
    if (choices.isNotEmpty()) {
        AureaDialog(
            title = stringResource(R.string.f7_import_choose),
            onDismiss = { choices = emptyList() },
            tag = "$tag.choose",
            actions = choices.map { m ->
                DialogAction(m.name, DialogRole.Neutral) { choices = emptyList(); use(m) }
            } + DialogAction(stringResource(R.string.common_cancel), DialogRole.Negative),
        )
    }
}
