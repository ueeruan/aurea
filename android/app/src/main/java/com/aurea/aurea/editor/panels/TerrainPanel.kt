package com.aurea.aurea.editor.panels

import android.graphics.Bitmap
import androidx.activity.compose.rememberLauncherForActivityResult
import androidx.activity.result.contract.ActivityResultContracts
import androidx.compose.foundation.Canvas
import androidx.compose.foundation.background
import androidx.compose.foundation.gestures.detectDragGestures
import androidx.compose.foundation.gestures.detectTapGestures
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.aspectRatio
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.heightIn
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.widthIn
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.material3.LinearProgressIndicator
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableFloatStateOf
import androidx.compose.runtime.mutableIntStateOf
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.saveable.rememberSaveable
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.clip
import androidx.compose.ui.geometry.Offset
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.graphics.asImageBitmap
import androidx.compose.ui.graphics.drawscope.Stroke
import androidx.compose.ui.input.pointer.pointerInput
import androidx.compose.ui.platform.testTag
import androidx.compose.ui.res.stringResource
import androidx.compose.ui.semantics.Role
import androidx.compose.ui.semantics.contentDescription
import androidx.compose.ui.semantics.role
import androidx.compose.ui.semantics.semantics
import androidx.compose.ui.text.TextStyle
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.unit.IntSize
import androidx.compose.ui.unit.dp
import androidx.compose.ui.unit.sp
import com.aurea.aurea.R
import com.aurea.aurea.state.TerrainField
import com.aurea.aurea.state.TerrainState
import com.aurea.aurea.ui.theme.AureaColors
import com.aurea.aurea.ui.theme.AureaType
import com.aurea.aurea.ui.theme.tocavel

/*
 * 1.1.5 TERRENO 3D no painel 3D: a aba Forma (estilo, geração, forma, erosão,
 * água, mistura, esculpir e mapa de altura) e a aba Material (materiais por
 * altura/inclinação/curvatura). A prévia ao vivo é o próprio palco: cada mudança
 * gera o terreno de novo no motor (fora da main thread, TerrainState). Par do iOS:
 * TerrainPanel.swift.
 */

internal val TerrainPresetNames = intArrayOf(
    R.string.terrain_preset_mountains, R.string.terrain_preset_hills, R.string.terrain_preset_dunes,
    R.string.terrain_preset_canyon, R.string.terrain_preset_islands, R.string.terrain_preset_plains,
)
/** Lado máximo da área de esculpir e a faixa livre de cada lado para rolar (par do iOS). */
private val SculptPadMaxSide = 220.dp
private val SculptPadGutter = 48.dp

private val NoiseNames = intArrayOf(R.string.terrain_noise_perlin, R.string.terrain_noise_ridged, R.string.terrain_noise_voronoi)
private val MaterialNames = intArrayOf(
    R.string.terrain_mat_grass, R.string.terrain_mat_rock, R.string.terrain_mat_snow,
    R.string.terrain_mat_sand, R.string.terrain_mat_dirt, R.string.terrain_mat_gravel,
)
private val SlotNames = intArrayOf(R.string.terrain_slot_ground, R.string.terrain_slot_slope, R.string.terrain_slot_peak, R.string.terrain_slot_shore)
private val BrushNames = intArrayOf(
    R.string.terrain_brush_raise, R.string.terrain_brush_lower, R.string.terrain_brush_smooth,
    R.string.terrain_brush_flatten, R.string.terrain_brush_paint, R.string.terrain_brush_erase,
)

/** Linha de valor do terreno: `scale` converte a receita para a tela (ex.: 0..1 → %). */
@Composable
private fun TRow(
    env: PanelEnv, label: String, f: FloatArray, field: Int, min: Float, max: Float, unit: String, decimals: Int,
    default: Float, scale: Float = 1f, step: Float = 0.5f, integer: Boolean = false,
) {
    val terrain = env.store.terrain
    fun stored(v: Float) = (v / scale).let { if (integer) kotlin.math.round(it) else it }
    HumanRow(
        env, label, f[field] * scale, step, min, max, unit, decimals, default * scale,
        onStart = { terrain.beginGesture() },
        onValue = { v -> terrain.set(lazy = true) { it[field] = stored(v) } },
        onEnd = { terrain.endGesture() },
        onCommit = { v -> terrain.set { it[field] = stored(v) } },
        keyTag = "terrain.$field",
    )
}

@Composable
private fun TChips(f: FloatArray, field: Int, names: IntArray, tag: String, values: List<Float>? = null) {
    val terrain = com.aurea.aurea.editor.panels.LocalTerrain.current ?: return
    ChipRow {
        names.forEachIndexed { i, name ->
            val value = values?.getOrNull(i) ?: i.toFloat()
            KitChip(stringResource(name), on = kotlin.math.abs(f[field] - value) < 0.01f, Modifier.testTag("$tag.$i")) {
                terrain.set { it[field] = value }
            }
        }
    }
}

/** O estado do terreno para os chips (evita passar o store em cada chamada). */
internal val LocalTerrain = androidx.compose.runtime.compositionLocalOf<TerrainState?> { null }

@Composable
private fun TerrainButton(label: String, tag: String, enabled: Boolean = true, onClick: () -> Unit) {
    Box(
        Modifier.fillMaxWidth().heightIn(min = 44.dp).testTag(tag)
            .semantics(mergeDescendants = true) { role = Role.Button }
            .tocavel(enabled = enabled, shrink = 1f, onClick = onClick),
        contentAlignment = Alignment.CenterStart,
    ) {
        Text(label, style = AureaType.Base.merge(TextStyle(fontSize = 13.5.sp, fontWeight = FontWeight.W600,
            color = if (enabled) AureaColors.Accent else AureaColors.Muted)))
    }
}

@Composable
private fun TerrainBusy(terrain: TerrainState) {
    val working = stringResource(R.string.terrain_working)
    if (terrain.busy) Column(Modifier.fillMaxWidth().padding(horizontal = 10.dp, vertical = 4.dp)) {
        LinearProgressIndicator(Modifier.fillMaxWidth().semantics { contentDescription = working })
    }
}

@Composable
internal fun TerrainShapeTab(env: PanelEnv, f: FloatArray) {
    val terrain = env.store.terrain
    androidx.compose.runtime.CompositionLocalProvider(LocalTerrain provides terrain) {
        TerrainBusy(terrain)
        EnvSection(stringResource(R.string.terrain_presets), null) {
            ChipRow {
                TerrainPresetNames.forEachIndexed { i, name ->
                    KitChip(stringResource(name), on = f[TerrainField.PRESET].toInt() == i, Modifier.testTag("terrain.preset.$i")) {
                        terrain.applyPreset(i)
                    }
                }
            }
        }
        EnvSection(stringResource(R.string.terrain_generation), null) {
            KitTitle(stringResource(R.string.terrain_noise))
            TChips(f, TerrainField.NOISE_TYPE, NoiseNames, "terrain.noise")
            TRow(env, stringResource(R.string.terrain_scale), f, TerrainField.SCALE, 0.25f, 32f, "", 2, 3f, step = 0.05f)
            TRow(env, stringResource(R.string.terrain_octaves), f, TerrainField.OCTAVES, 1f, 10f, "", 0, 6f, step = 0.05f, integer = true)
            TRow(env, stringResource(R.string.terrain_persistence), f, TerrainField.PERSISTENCE, 5f, 95f, "%", 0, 0.5f, scale = 100f)
            TRow(env, stringResource(R.string.terrain_lacunarity), f, TerrainField.LACUNARITY, 1.5f, 3.5f, "", 2, 2f, step = 0.02f)
            TRow(env, stringResource(R.string.terrain_warp), f, TerrainField.WARP, 0f, 100f, "%", 0, 0f, scale = 100f)
            TRow(env, stringResource(R.string.terrain_seed), f, TerrainField.SEED, 0f, 999999f, "", 0, 1f, step = 5f, integer = true)
            TerrainButton(stringResource(R.string.terrain_new_seed), "terrain.reseed") { terrain.reseed() }
        }
        EnvSection(stringResource(R.string.terrain_shape), null) {
            TRow(env, stringResource(R.string.terrain_size), f, TerrainField.SIZE, 1f, 100f, " m", 1, 10f, step = 0.1f)
            TRow(env, stringResource(R.string.terrain_max_height), f, TerrainField.MAX_HEIGHT, 0.05f, 50f, " m", 2, 2.5f, step = 0.02f)
            KitTitle(stringResource(R.string.terrain_resolution))
            val cap = f[TerrainField.MAX_RESOLUTION].takeIf { it > 0f } ?: 512f
            ChipRow {
                listOf(64f, 128f, 256f, 512f).filter { it <= cap }.forEach { r ->
                    KitChip("${r.toInt()}²", on = f[TerrainField.RESOLUTION] == r, Modifier.testTag("terrain.resolution.${r.toInt()}")) {
                        terrain.set { it[TerrainField.RESOLUTION] = r }
                    }
                }
            }
            TRow(env, stringResource(R.string.terrain_falloff), f, TerrainField.FALLOFF, 0f, 100f, "%", 0, 0f, scale = 100f)
            TRow(env, stringResource(R.string.terrain_exponent), f, TerrainField.EXPONENT, 0.3f, 4f, "×", 2, 1f, step = 0.02f)
            TRow(env, stringResource(R.string.terrain_plateau), f, TerrainField.PLATEAU, 0f, 100f, "%", 0, 1f, scale = 100f)
            TRow(env, stringResource(R.string.terrain_terraces), f, TerrainField.TERRACES, 0f, 32f, "", 0, 0f, step = 0.1f, integer = true)
            if (f[TerrainField.TERRACES] >= 2f)
                TRow(env, stringResource(R.string.terrain_terrace_strength), f, TerrainField.TERRACE_STRENGTH, 0f, 100f, "%", 0, 0.7f, scale = 100f)
        }
        EnvSection(stringResource(R.string.terrain_erosion), stringResource(R.string.terrain_erosion_hint)) {
            TRow(env, stringResource(R.string.terrain_hydraulic), f, TerrainField.HYDRAULIC, 0f, 100f, "%", 0, 0f, scale = 100f)
            TRow(env, stringResource(R.string.terrain_thermal), f, TerrainField.THERMAL, 0f, 100f, "%", 0, 0f, scale = 100f)
            TRow(env, stringResource(R.string.terrain_talus), f, TerrainField.TALUS, 10f, 70f, "°", 0, 35f)
        }
        EnvSection(stringResource(R.string.terrain_water), null, on = f[TerrainField.WATER] >= 0.5f,
            onSwitch = { on -> terrain.set { it[TerrainField.WATER] = if (on) 1f else 0f } }) {
            TRow(env, stringResource(R.string.terrain_sea_level), f, TerrainField.SEA_LEVEL, 0f, 100f, "%", 0, 0.3f, scale = 100f)
            TRow(env, stringResource(R.string.terrain_water_opacity), f, TerrainField.WATER_OPACITY, 5f, 100f, "%", 0, 0.75f, scale = 100f)
            val at = TerrainField.WATER_R
            ColorLine(stringResource(R.string.terrain_water_color), com.aurea.aurea.ui.ds.swatchColor(f[at], f[at + 1], f[at + 2])) {
                terrain.beginGesture()
                env.openColor(ColorRequest(floatArrayOf(f[at], f[at + 1], f[at + 2], 1f), onChange = { r, g, b, _ ->
                    terrain.set(lazy = true) { it[at] = r; it[at + 1] = g; it[at + 2] = b }
                }, onDone = { terrain.endGesture() }))
            }
        }
        EnvSection(stringResource(R.string.terrain_blend), null, on = f[TerrainField.BLEND] >= 0.5f,
            onSwitch = { on -> terrain.set { it[TerrainField.BLEND] = if (on) 1f else 0f } }) {
            TRow(env, stringResource(R.string.terrain_blend_weight), f, TerrainField.BLEND_WEIGHT, 0f, 100f, "%", 0, 0.5f, scale = 100f)
            KitTitle(stringResource(R.string.terrain_blend_mask))
            TChips(f, TerrainField.BLEND_MASK, intArrayOf(R.string.terrain_mask_uniform, R.string.terrain_mask_height, R.string.terrain_mask_painted), "terrain.mask")
            KitTitle(stringResource(R.string.terrain_blend_mode))
            TChips(f, TerrainField.BLEND_MODE, intArrayOf(R.string.terrain_mode_mix, R.string.terrain_mode_add, R.string.terrain_mode_max), "terrain.blendMode")
            KitTitle(stringResource(R.string.terrain_second_noise))
            TChips(f, TerrainField.SECOND_TYPE, NoiseNames, "terrain.secondNoise")
            TRow(env, stringResource(R.string.terrain_scale), f, TerrainField.SECOND_SCALE, 0.25f, 32f, "", 2, 3f, step = 0.05f)
            TRow(env, stringResource(R.string.terrain_octaves), f, TerrainField.SECOND_OCTAVES, 1f, 10f, "", 0, 6f, step = 0.05f, integer = true)
            TRow(env, stringResource(R.string.terrain_persistence), f, TerrainField.SECOND_PERSISTENCE, 5f, 95f, "%", 0, 0.5f, scale = 100f)
            TerrainButton(stringResource(R.string.terrain_new_seed), "terrain.reseed2") { terrain.reseed(second = true) }
        }
        EnvSection(stringResource(R.string.terrain_sculpt), stringResource(R.string.terrain_sculpt_hint)) {
            TerrainSculptPad(env, f)
        }
        EnvSection(stringResource(R.string.terrain_heightmap), null) { TerrainHeightmapSection(env, f) }
    }
}

@Composable
private fun TerrainSculptPad(env: PanelEnv, f: FloatArray) {
    val terrain = env.store.terrain
    var brush by rememberSaveable { mutableIntStateOf(0) }
    var radius by rememberSaveable { mutableFloatStateOf(0.08f) }
    var strength by rememberSaveable { mutableFloatStateOf(0.5f) }
    var bitmap by remember { mutableStateOf<Bitmap?>(null) }
    var cursor by remember { mutableStateOf<Offset?>(null) }
    LaunchedEffect(terrain.layer, terrain.revision) { bitmap = terrain.preview(256) ?: bitmap }
    ChipRow {
        BrushNames.forEachIndexed { i, name ->
            KitChip(stringResource(name), on = brush == i, Modifier.testTag("terrain.brush.$i")) { brush = i }
        }
    }
    if (brush >= 4 && (f[TerrainField.BLEND] < 0.5f || f[TerrainField.BLEND_MASK].toInt() != 2)) {
        // A máscara só vale com "Misturar outro terreno" em "Onde pintar": liga os dois num toque.
        TerrainButton(stringResource(R.string.terrain_mask_painted), "terrain.maskOn") {
            terrain.set { it[TerrainField.BLEND] = 1f; it[TerrainField.BLEND_MASK] = 2f }
        }
    }
    HumanRow(env, stringResource(R.string.terrain_brush_size), radius * 100f, 0.2f, 1f, 50f, "%", 0, 8f,
        onStart = {}, onValue = { radius = it / 100f }, onEnd = {}, onCommit = { radius = it / 100f }, keyTag = "terrain.brushSize")
    HumanRow(env, stringResource(R.string.terrain_brush_strength), strength * 100f, 0.5f, 1f, 100f, "%", 0, 50f,
        onStart = {}, onValue = { strength = it / 100f }, onEnd = {}, onCommit = { strength = it / 100f }, keyTag = "terrain.brushStrength")
    val description = stringResource(R.string.terrain_sculpt_area)
    fun uv(p: Offset, size: IntSize) = if (size.width > 0 && size.height > 0)
        (p.x / size.width).coerceIn(0f, 1f) to (p.y / size.height).coerceIn(0f, 1f) else 0.5f to 0.5f
    // 1.1.6: a área de pintar tinha a largura toda do painel (quadrada): no celular ela
    // enchia o painel e o arrasto de pintar (detectDragGestures) pegava todo toque — não
    // dava mais para rolar de volta. Agora ela tem no máximo SculptPadMaxSide e sempre
    // sobram faixas dos dois lados (e acima/abaixo) onde o arrasto ROLA o painel.
    // Dentro dela, um dedo continua pintando. Par do TerrainSculptPad do iOS.
    Box(Modifier.fillMaxWidth().padding(vertical = 6.dp, horizontal = SculptPadGutter), contentAlignment = Alignment.Center) {
    Box(
        Modifier.widthIn(max = SculptPadMaxSide).fillMaxWidth().aspectRatio(1f).clip(RoundedCornerShape(10.dp))
            .background(AureaColors.SurfaceHigh)
            .testTag("terrain.sculptPad")
            .semantics { contentDescription = description }
            .pointerInput(brush, radius, strength, terrain.layer) {
                detectTapGestures { p ->
                    val (u, v) = uv(p, size)
                    terrain.sculpt(brush, u, v, radius, strength, 0)
                    terrain.sculpt(brush, u, v, radius, strength, 2)
                }
            }
            .pointerInput(brush, radius, strength, terrain.layer) {
                var last = Offset.Zero
                detectDragGestures(
                    onDragStart = { p -> last = p; cursor = p; val (u, v) = uv(p, size); terrain.sculpt(brush, u, v, radius, strength, 0) },
                    onDragEnd = { cursor = null; val (u, v) = uv(last, size); terrain.sculpt(brush, u, v, radius, strength, 2) },
                    onDragCancel = { cursor = null; val (u, v) = uv(last, size); terrain.sculpt(brush, u, v, radius, strength, 2) },
                ) { change, _ ->
                    last = change.position
                    cursor = change.position
                    val (u, v) = uv(change.position, size)
                    terrain.sculpt(brush, u, v, radius, strength, 1)
                }
            },
    ) {
        Canvas(Modifier.matchParentSize()) {
            bitmap?.let { bmp ->
                drawImage(bmp.asImageBitmap(), dstSize = androidx.compose.ui.unit.IntSize(this.size.width.toInt(), this.size.height.toInt()))
            }
            cursor?.let { c -> drawCircle(Color.White, radius = radius * this.size.width, center = c, style = Stroke(1.5.dp.toPx())) }
        }
    }
    }
    Row(horizontalArrangement = Arrangement.spacedBy(12.dp)) {
        if (f[TerrainField.HAS_SCULPT] >= 0.5f)
            Box(Modifier.weight(1f)) { TerrainButton(stringResource(R.string.terrain_clear_sculpt), "terrain.clearSculpt") { terrain.reset(0) } }
        if (f[TerrainField.HAS_MASK] >= 0.5f)
            Box(Modifier.weight(1f)) { TerrainButton(stringResource(R.string.terrain_clear_mask), "terrain.clearMask") { terrain.reset(1) } }
    }
}

@Composable
private fun TerrainHeightmapSection(env: PanelEnv, f: FloatArray) {
    val terrain = env.store.terrain
    val store = env.store
    val exported = stringResource(R.string.terrain_exported)
    val failed = stringResource(R.string.terrain_export_failed)
    val importer = rememberLauncherForActivityResult(ActivityResultContracts.OpenDocument()) { uri ->
        if (uri != null) terrain.importHeightmap(uri)
    }
    val pngOut = rememberLauncherForActivityResult(ActivityResultContracts.CreateDocument("image/png")) { uri ->
        if (uri != null) terrain.exportHeightmap(uri, 0) { ok -> store.showToast(if (ok) exported else failed) }
    }
    val rawOut = rememberLauncherForActivityResult(ActivityResultContracts.CreateDocument("application/octet-stream")) { uri ->
        if (uri != null) terrain.exportHeightmap(uri, 1) { ok -> store.showToast(if (ok) exported else failed) }
    }
    TerrainButton(stringResource(R.string.terrain_import), "terrain.heightmap.import") { importer.launch(arrayOf("image/png", "image/*", "application/octet-stream", "*/*")) }
    TerrainButton(stringResource(R.string.terrain_export_png), "terrain.heightmap.png") { pngOut.launch("terreno.png") }
    TerrainButton(stringResource(R.string.terrain_export_raw), "terrain.heightmap.raw") { rawOut.launch("terreno.raw") }
    if (f[TerrainField.HAS_HEIGHTMAP] >= 0.5f) {
        TRow(env, stringResource(R.string.terrain_heightmap_mix), f, TerrainField.HEIGHTMAP_MIX, 0f, 100f, "%", 0, 1f, scale = 100f)
        TerrainButton(stringResource(R.string.terrain_remove_heightmap), "terrain.heightmap.remove") { terrain.reset(2) }
    }
}

@Composable
internal fun TerrainMaterialTab(env: PanelEnv, f: FloatArray) {
    val terrain = env.store.terrain
    androidx.compose.runtime.CompositionLocalProvider(LocalTerrain provides terrain) {
        TerrainBusy(terrain)
        EnvSection(stringResource(R.string.terrain_materials), null) {
            val bits = f[TerrainField.CUSTOM_MAPS].toInt()
            SlotNames.forEachIndexed { slot, name ->
                if (slot == 3 && f[TerrainField.WATER] < 0.5f) return@forEachIndexed
                KitTitle(stringResource(name))
                TChips(f, TerrainField.SLOT0 + slot, MaterialNames, "terrain.slot$slot")
                TerrainSlotMaps(slot, bits)
            }
        }
        EnvSection(stringResource(R.string.panel_material), null) {
            if (f[TerrainField.SNOW_LINE] <= 1f)
                TRow(env, stringResource(R.string.terrain_snow_line), f, TerrainField.SNOW_LINE, 0f, 100f, "%", 0, 0.72f, scale = 100f)
            TRow(env, stringResource(R.string.terrain_rock_slope), f, TerrainField.ROCK_SLOPE, 5f, 85f, "°", 0, 32f)
            if (f[TerrainField.WATER] >= 0.5f)
                TRow(env, stringResource(R.string.terrain_shore_height), f, TerrainField.SHORE_HEIGHT, 0f, 30f, "%", 0, 0.04f, scale = 100f)
            TRow(env, stringResource(R.string.terrain_curvature), f, TerrainField.CURVATURE, -100f, 100f, "%", 0, 0.4f, scale = 100f)
            TRow(env, stringResource(R.string.terrain_sharpness), f, TerrainField.SHARPNESS, 0f, 100f, "%", 0, 0.5f, scale = 100f)
            TRow(env, stringResource(R.string.terrain_tiling), f, TerrainField.TILING, 1f, 128f, "×", 0, 16f, step = 0.2f)
            ToggleLine(stringResource(R.string.terrain_triplanar), f[TerrainField.TRIPLANAR] >= 0.5f, Modifier.testTag("terrain.triplanar")) { on ->
                terrain.set { it[TerrainField.TRIPLANAR] = if (on) 1f else 0f }
            }
            KitTitle(stringResource(R.string.terrain_texture_size))
            ChipRow {
                listOf(512f to "512", 1024f to "1K", 2048f to "2K").forEach { (v, label) ->
                    KitChip(label, on = f[TerrainField.TEXTURE_SIZE] == v, Modifier.testTag("terrain.texture.${v.toInt()}")) {
                        terrain.set { it[TerrainField.TEXTURE_SIZE] = v }
                    }
                }
            }
        }
    }
}

/** Mapas PBR do usuário numa posição: cor base, normal e rugosidade (os mesmos das texturas PBR). */
@Composable
private fun TerrainSlotMaps(slot: Int, bits: Int) {
    val terrain = LocalTerrain.current ?: return
    var picking by remember { mutableIntStateOf(-1) }
    val picker = rememberLauncherForActivityResult(ActivityResultContracts.OpenDocument()) { uri ->
        if (uri != null && picking >= 0) terrain.setMaterialMap(slot, picking, uri)
        picking = -1
    }
    val maps = listOf(0 to R.string.pbr_base_color, 1 to R.string.pbr_normal, 2 to R.string.pbr_roughness)
    Text(stringResource(R.string.terrain_custom_maps), Modifier.padding(top = 4.dp),
        style = AureaType.Base.merge(TextStyle(fontSize = 12.sp, color = AureaColors.Muted)))
    Row(Modifier.fillMaxWidth(), horizontalArrangement = Arrangement.spacedBy(8.dp)) {
        maps.forEach { (map, label) ->
            val has = bits and (1 shl (slot * 6 + map)) != 0
            Box(Modifier.weight(1f)) {
                KitChip(stringResource(label) + if (has) " ✓" else "", on = has, Modifier.testTag("terrain.slot$slot.map$map")) {
                    if (has) terrain.setMaterialMap(slot, map, null) else { picking = map; picker.launch(arrayOf("image/*")) }
                }
            }
        }
    }
    // 1.2.0 (F7): o pacote PBR em ZIP inteiro de uma vez (os 6 mapas do slot).
    PbrArchiveButton("terrain.slot$slot.zip", run = { terrain.importPbrArchive(it) }) { m -> terrain.applyPbrMaterial(slot, m) }
}
