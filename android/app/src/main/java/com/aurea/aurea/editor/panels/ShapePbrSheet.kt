package com.aurea.aurea.editor.panels

import android.graphics.Bitmap
import android.graphics.Paint
import android.net.Uri
import androidx.activity.compose.rememberLauncherForActivityResult
import androidx.activity.result.contract.ActivityResultContracts
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.Canvas
import androidx.compose.foundation.gestures.detectDragGestures
import androidx.compose.foundation.gestures.detectTapGestures
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.aspectRatio
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.rememberScrollState
import androidx.compose.foundation.verticalScroll
import androidx.compose.material3.Button
import androidx.compose.material3.AlertDialog
import androidx.compose.material3.ExperimentalMaterial3Api
import androidx.compose.material3.FilterChip
import androidx.compose.material3.HorizontalDivider
import androidx.compose.material3.LinearProgressIndicator
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.ModalBottomSheet
import androidx.compose.material3.PrimaryTabRow
import androidx.compose.material3.Slider
import androidx.compose.material3.Switch
import androidx.compose.material3.Tab
import androidx.compose.material3.Text
import androidx.compose.material3.TextButton
import androidx.compose.runtime.Composable
import androidx.compose.runtime.DisposableEffect
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableIntStateOf
import androidx.compose.runtime.mutableStateMapOf
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.rememberCoroutineScope
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.geometry.Offset
import androidx.compose.ui.graphics.asImageBitmap
import androidx.compose.ui.input.pointer.pointerInput
import androidx.compose.ui.platform.LocalContext
import androidx.compose.ui.platform.testTag
import androidx.compose.ui.res.stringResource
import androidx.compose.ui.unit.dp
import androidx.compose.ui.unit.IntSize
import com.aurea.aurea.R
import com.aurea.aurea.state.EditorStore
import com.aurea.aurea.state.humanErrorResource
import kotlin.math.roundToInt
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.launch
import kotlinx.coroutines.withContext
import java.io.File
import com.aurea.aurea.state.PbrArchiveMaterial

@Composable
internal fun ShapePbrEntry(store: EditorStore, layer: Long) {
    var open by remember(layer) { mutableStateOf(false) }
    // 18/12/2026: linha de navegação (ícone, nome, ›) no lugar do texto solto.
    NavRow3D(com.aurea.aurea.ui.theme.CupertinoGlyph.SquareOnSquare, stringResource(R.string.pbr_title), "shape3d.pbr") { open = true }
    if (open) {
        val options = remember(layer) { FloatArray(8) }
        val installed = remember(layer) { store.shapePbrOptions(layer, options) }
        if (installed >= 0) ShapePbrSheet(store, layer, installed, options) { open = false }
    }
}

@OptIn(ExperimentalMaterial3Api::class)
@Composable
private fun ShapePbrSheet(store: EditorStore, layer: Long, installed: Int, initial: FloatArray, close: () -> Unit) {
    val mapNames = intArrayOf(R.string.pbr_base_color, R.string.pbr_normal, R.string.pbr_roughness,
        R.string.pbr_metallic, R.string.pbr_ao, R.string.pbr_height)
    val tabs = intArrayOf(R.string.pbr_base, R.string.pbr_overlay, R.string.pbr_blend)
    val modes = intArrayOf(R.string.pbr_uniform, R.string.pbr_mask, R.string.pbr_noise, R.string.pbr_height, R.string.pbr_curvature)
    var tab by remember { mutableIntStateOf(0) }
    var picking by remember { mutableIntStateOf(-1) }
    var options by remember { mutableStateOf(initial.copyOf()) }
    var applying by remember { mutableStateOf(false) }
    var error by remember { mutableIntStateOf(0) }
    var painting by remember { mutableStateOf(false) }
    var paintedFile by remember { mutableStateOf<File?>(null) }
    DisposableEffect(paintedFile) {
        val file = paintedFile
        onDispose { file?.delete() }
    }
    val edits = remember { mutableStateMapOf<Int, Uri?>() }
    val picker = rememberLauncherForActivityResult(ActivityResultContracts.OpenDocument()) { uri ->
        if (uri != null && picking >= 0) edits[picking] = uri
        picking = -1
    }
    fun set(index: Int, value: Float) { options = options.copyOf().also { it[index] = value } }
    fun has(slot: Int): Boolean = if (edits.containsKey(slot)) edits[slot] != null else installed and (1 shl slot) != 0
    fun pick(slot: Int) {
        picking = slot
        picker.launch(arrayOf("image/*"))
    }
    ModalBottomSheet(onDismissRequest = { if (!applying) close() }) {
        Column(Modifier.fillMaxWidth().padding(horizontal = 16.dp)) {
            Text(stringResource(R.string.pbr_title), style = MaterialTheme.typography.titleLarge)
            PrimaryTabRow(selectedTabIndex = tab, modifier = Modifier.padding(top = 8.dp)) {
                tabs.forEachIndexed { index, name ->
                    Tab(selected = tab == index, enabled = !applying, onClick = { tab = index },
                        text = { Text(stringResource(name)) })
                }
            }
            Column(Modifier.weight(1f, fill = false).verticalScroll(rememberScrollState())
                .padding(vertical = 10.dp), verticalArrangement = Arrangement.spacedBy(4.dp)) {
                if (tab < 2) {
                    // 1.2.0 (F7): o pacote PBR em ZIP preenche os mapas desta aba (corrigíveis abaixo).
                    PbrArchiveButton("shape3d.pbr.zip$tab", enabled = !applying, run = { store.importPbrArchive(it) }) { m ->
                        for (i in 0 until PbrArchiveMaterial.SHAPE_MAPS) {
                            m.maps.getOrNull(i)?.takeIf { it.isNotEmpty() }?.let { edits[tab * mapNames.size + i] = Uri.fromFile(File(it)) }
                        }
                        if (m.normalDirectX) set(7, 1f)
                    }
                    mapNames.forEachIndexed { index, name ->
                        val slot = tab * mapNames.size + index
                        MapRow(name, has(slot), applying, { pick(slot) }, { edits[slot] = null })
                    }
                } else {
                    Text(stringResource(R.string.pbr_mode), style = MaterialTheme.typography.labelLarge)
                    for (group in modes.indices.chunked(2)) {
                        Row(horizontalArrangement = Arrangement.spacedBy(8.dp)) {
                            for (i in group) {
                                FilterChip(selected = options[1].toInt() == i, onClick = { set(1, i.toFloat()) },
                                    enabled = !applying, label = { Text(stringResource(modes[i])) })
                            }
                        }
                    }
                    if (options[1] == 1f) {
                        MapRow(R.string.pbr_mask, has(12), applying, { pick(12) }, { edits[12] = null })
                        TextButton(onClick = { painting = true }, enabled = !applying) {
                            Text(stringResource(R.string.pbr_paint))
                        }
                    }
                    Parameter(R.string.pbr_strength, options[2], 0f..1f, !applying, "${(options[2] * 100).roundToInt()}%") { set(2, it) }
                    if (options[1] > 0f) {
                        Parameter(R.string.pbr_threshold, options[4], 0f..1f, !applying, "${(options[4] * 100).roundToInt()}%") { set(4, it) }
                        Parameter(R.string.pbr_softness, options[5], 0f..1f, !applying, "${(options[5] * 100).roundToInt()}%") { set(5, it) }
                    }
                    if (options[1] == 2f)
                        Parameter(R.string.pbr_noise_scale, options[6], 1f..48f, !applying, options[6].roundToInt().toString()) { set(6, it) }
                    HorizontalDivider()
                    Parameter(R.string.pbr_repeat, options[3], .25f..64f, !applying,
                        "×" + (options[3] * 4).roundToInt() / 4f) { set(3, (it * 4).roundToInt() / 4f) }
                    Text(stringResource(R.string.pbr_resolution), style = MaterialTheme.typography.labelLarge)
                    Row(horizontalArrangement = Arrangement.spacedBy(8.dp)) {
                        for (size in listOf(1024f, 2048f))
                            FilterChip(selected = size == options[0], enabled = !applying, onClick = { set(0, size) },
                                label = { Text(if (size == 1024f) "1K" else "2K") })
                    }
                    Row(Modifier.fillMaxWidth(), verticalAlignment = Alignment.CenterVertically) {
                        Text(stringResource(R.string.pbr_normal_flip), Modifier.weight(1f))
                        Switch(checked = options[7] > 0f, onCheckedChange = { set(7, if (it) 1f else 0f) }, enabled = !applying)
                    }
                }
            }
            if (error != 0) Text(
                stringResource(if (error == 14) R.string.pbr_map_error else humanErrorResource(error)),
                color = MaterialTheme.colorScheme.error,
            )
            if (applying) LinearProgressIndicator(Modifier.fillMaxWidth())
            Button(
                onClick = {
                    error = 0
                    applying = true
                    store.applyShapePbr(layer, edits.toMap(), options.copyOf()) { code ->
                        applying = false
                        if (code == 0) close() else error = code
                    }
                },
                enabled = !applying,
                modifier = Modifier.fillMaxWidth().padding(vertical = 10.dp).testTag("shape3d.pbr.apply"),
            ) { Text(stringResource(if (applying) R.string.pbr_applying else R.string.pbr_apply)) }
        }
    }
    if (painting) PbrMaskPainter(close = { painting = false }) { file ->
        paintedFile = file
        edits[12] = Uri.fromFile(file)
        painting = false
    }
}

@Composable
private fun PbrMaskPainter(close: () -> Unit, useMask: (File) -> Unit) {
    val context = LocalContext.current
    val scope = rememberCoroutineScope()
    val raster = remember { Bitmap.createBitmap(512, 512, Bitmap.Config.ARGB_8888).apply { eraseColor(android.graphics.Color.BLACK) } }
    val image = remember(raster) { raster.asImageBitmap() }
    val canvas = remember(raster) { android.graphics.Canvas(raster) }
    val brush = remember { Paint(Paint.ANTI_ALIAS_FLAG).apply { strokeWidth = 36f; strokeCap = Paint.Cap.ROUND } }
    var revision by remember { mutableIntStateOf(0) }
    var erase by remember { mutableStateOf(false) }
    var saving by remember { mutableStateOf(false) }
    var error by remember { mutableStateOf(false) }
    fun stroke(from: Offset, to: Offset, bounds: IntSize) {
        if (bounds.width < 1 || bounds.height < 1) return
        brush.color = if (erase) android.graphics.Color.BLACK else android.graphics.Color.WHITE
        val sx = 512f / bounds.width
        val sy = 512f / bounds.height
        if (from == to) canvas.drawCircle(to.x * sx, to.y * sy, brush.strokeWidth / 2, brush)
        else canvas.drawLine(from.x * sx, from.y * sy, to.x * sx, to.y * sy, brush)
        revision++
    }
    AlertDialog(
        onDismissRequest = { if (!saving) close() },
        title = { Text(stringResource(R.string.pbr_paint)) },
        text = {
            Column(verticalArrangement = Arrangement.spacedBy(10.dp)) {
                Text(stringResource(R.string.pbr_paint_help))
                Canvas(Modifier.fillMaxWidth().aspectRatio(1f)
                    .testTag("shape3d.pbr.maskCanvas")
                    .pointerInput(erase, saving) { if (!saving) detectTapGestures { stroke(it, it, size) } }
                    .pointerInput(erase, saving) {
                        if (!saving) detectDragGestures(onDragStart = { stroke(it, it, size) }) { change, amount ->
                            stroke(change.position - amount, change.position, size)
                            change.consume()
                        }
                    }) {
                    if (revision >= 0) drawImage(image, dstSize = IntSize(size.width.roundToInt(), size.height.roundToInt()))
                }
                FilterChip(selected = erase, onClick = { erase = !erase }, enabled = !saving,
                    label = { Text(stringResource(R.string.pbr_erase)) })
                if (error) Text(stringResource(R.string.pbr_apply_error), color = MaterialTheme.colorScheme.error)
            }
        },
        confirmButton = {
            TextButton(enabled = !saving && revision > 0, onClick = {
                saving = true
                scope.launch {
                    val file = withContext(Dispatchers.IO) {
                        runCatching {
                            val temp = File.createTempFile("pbr-mask-", ".png", context.cacheDir)
                            try {
                                temp.outputStream().use { check(raster.compress(Bitmap.CompressFormat.PNG, 100, it)) }
                                temp
                            } catch (failure: Exception) {
                                temp.delete()
                                throw failure
                            }
                        }.getOrNull()
                    }
                    saving = false
                    if (file != null) useMask(file) else error = true
                }
            }) { Text(stringResource(R.string.pbr_use_mask)) }
        },
        dismissButton = {
            TextButton(enabled = !saving, onClick = close) { Text(stringResource(R.string.common_close)) }
        },
    )
}

@Composable
private fun MapRow(name: Int, present: Boolean, busy: Boolean, choose: () -> Unit, clear: () -> Unit) {
    Row(Modifier.fillMaxWidth(), verticalAlignment = Alignment.CenterVertically) {
        Text(stringResource(name), Modifier.weight(1f), style = MaterialTheme.typography.bodyMedium)
        TextButton(onClick = choose, enabled = !busy) {
            Text(stringResource(if (present) R.string.pbr_replace else R.string.pbr_choose))
        }
        if (present) TextButton(onClick = clear, enabled = !busy) { Text(stringResource(R.string.pbr_remove)) }
    }
}

@Composable
private fun Parameter(name: Int, value: Float, range: ClosedFloatingPointRange<Float>, enabled: Boolean,
                      display: String, change: (Float) -> Unit) {
    Row(Modifier.fillMaxWidth()) {
        Text(stringResource(name), Modifier.weight(1f))
        Text(display)
    }
    Slider(value, change, enabled = enabled, valueRange = range)
}
