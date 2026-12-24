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
import androidx.compose.runtime.rememberUpdatedState
import androidx.compose.runtime.DisposableEffect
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
 *
 * 1.2.0 (bloco B): Forma ganha tipos de água (oceano, lago, rio, lagoa, cachoeira,
 * pântano) com ondas/espuma/cáusticas/areia molhada, a seção Neve e o Vento;
 * Material ganha Superfície (qualidade, deslocamento, anti-repetição, normal de
 * detalhe) e Pintar materiais (camada, pincel, máscara por altura/inclinação/
 * curvatura). Tudo novo começa desligado.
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
private val WaterTypeNames = intArrayOf(
    R.string.terrain_water_simple, R.string.terrain_water_ocean, R.string.terrain_water_lake, R.string.terrain_water_river,
    R.string.terrain_water_pond, R.string.terrain_water_waterfall, R.string.terrain_water_swamp,
)
private val QualityNames = intArrayOf(R.string.terrain_quality_low, R.string.terrain_quality_medium, R.string.terrain_quality_high)
private val PaintMaskNames = intArrayOf(
    R.string.terrain_mask_none, R.string.terrain_mask_by_height, R.string.terrain_mask_by_slope, R.string.terrain_mask_by_curvature,
)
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
private fun TChips(f: FloatArray, field: Int, names: IntArray, tag: String, values: List<Float>? = null, title: String? = null) {
    val terrain = com.aurea.aurea.editor.panels.LocalTerrain.current ?: return
    if (title != null && com.aurea.aurea.ui.ds.LocalAmParams.current) {
        fun at(i: Int) = values?.getOrNull(i) ?: i.toFloat()
        AmChoiceRow(title, names.map { stringResource(it) }, names.indices.indexOfFirst { kotlin.math.abs(f[field] - at(it)) < 0.01f }, tag) { i ->
            terrain.set { it[field] = at(i) }
        }
        return
    }
    if (title != null) KitTitle(title)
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
    if (com.aurea.aurea.ui.ds.LocalAmParams.current) { AmNavRow(null, label, tag, enabled = enabled, chevron = false, onClick = onClick); return }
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
            KitChoice(stringResource(R.string.terrain_presets), TerrainPresetNames.map { stringResource(it) }, f[TerrainField.PRESET].toInt(), "terrain.preset", titled = false) {
                terrain.applyPreset(it)
            }
        }
        EnvSection(stringResource(R.string.terrain_generation), null) {
            TChips(f, TerrainField.NOISE_TYPE, NoiseNames, "terrain.noise", title = stringResource(R.string.terrain_noise))
            TRow(env, stringResource(R.string.terrain_scale), f, TerrainField.SCALE, 0.25f, 32f, "", 2, 3f, step = 0.05f)
            TRow(env, stringResource(R.string.terrain_octaves), f, TerrainField.OCTAVES, 1f, 10f, "", 0, 6f, step = 0.05f, integer = true)
            TRow(env, stringResource(R.string.terrain_persistence), f, TerrainField.PERSISTENCE, 5f, 95f, "%", 0, 0.5f, scale = 100f)
            TRow(env, stringResource(R.string.terrain_lacunarity), f, TerrainField.LACUNARITY, 1.5f, 3.5f, "", 2, 2f, step = 0.02f)
            TRow(env, stringResource(R.string.terrain_warp), f, TerrainField.WARP, 0f, 100f, "%", 0, 0f, scale = 100f)
            TRow(env, stringResource(R.string.terrain_seed), f, TerrainField.SEED, 0f, 999999f, "", 0, 1f, step = 5f, integer = true)
            TerrainButton(stringResource(R.string.terrain_new_seed), "terrain.reseed") { terrain.reseed() }
        }
        EnvSection(stringResource(R.string.terrain_shape), null, startOpen = !com.aurea.aurea.ui.ds.LocalAmParams.current) {
            TRow(env, stringResource(R.string.terrain_size), f, TerrainField.SIZE, 1f, 100f, " m", 1, 10f, step = 0.1f)
            TRow(env, stringResource(R.string.terrain_max_height), f, TerrainField.MAX_HEIGHT, 0.05f, 50f, " m", 2, 2.5f, step = 0.02f)
            val cap = f[TerrainField.MAX_RESOLUTION].takeIf { it > 0f } ?: 512f
            val sizes = listOf(64f, 128f, 256f, 512f).filter { it <= cap }
            KitChoice(stringResource(R.string.terrain_resolution), sizes.map { "${it.toInt()}²" }, sizes.indexOf(f[TerrainField.RESOLUTION]), "terrain.resolution") { i ->
                terrain.set { it[TerrainField.RESOLUTION] = sizes[i] }
            }
            TRow(env, stringResource(R.string.terrain_falloff), f, TerrainField.FALLOFF, 0f, 100f, "%", 0, 0f, scale = 100f)
            TRow(env, stringResource(R.string.terrain_exponent), f, TerrainField.EXPONENT, 0.3f, 4f, "×", 2, 1f, step = 0.02f)
            TRow(env, stringResource(R.string.terrain_plateau), f, TerrainField.PLATEAU, 0f, 100f, "%", 0, 1f, scale = 100f)
            TRow(env, stringResource(R.string.terrain_terraces), f, TerrainField.TERRACES, 0f, 32f, "", 0, 0f, step = 0.1f, integer = true)
            if (f[TerrainField.TERRACES] >= 2f)
                TRow(env, stringResource(R.string.terrain_terrace_strength), f, TerrainField.TERRACE_STRENGTH, 0f, 100f, "%", 0, 0.7f, scale = 100f)
        }
        EnvSection(stringResource(R.string.terrain_erosion), stringResource(R.string.terrain_erosion_hint), startOpen = !com.aurea.aurea.ui.ds.LocalAmParams.current) {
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
            // 1.2.0 (F5): tipos de água (o motor troca a cor pela do tipo).
            TChips(f, TerrainField.WATER_TYPE, WaterTypeNames, "terrain.waterType", title = stringResource(R.string.terrain_water_type))
            val type = f[TerrainField.WATER_TYPE].toInt()
            if (type > 0) {
                TRow(env, stringResource(R.string.terrain_wave_height), f, TerrainField.WAVE_HEIGHT, 0f, 200f, "%", 0, 1f, scale = 100f)
                TRow(env, stringResource(R.string.terrain_water_clarity), f, TerrainField.WATER_CLARITY, 0f, 100f, "%", 0, 0.5f, scale = 100f)
                TRow(env, stringResource(R.string.terrain_foam), f, TerrainField.FOAM, 0f, 100f, "%", 0, 0.5f, scale = 100f)
                TRow(env, stringResource(R.string.terrain_caustics), f, TerrainField.CAUSTICS, 0f, 100f, "%", 0, 0.5f, scale = 100f)
                TRow(env, stringResource(R.string.terrain_wet_shore), f, TerrainField.WET_SHORE, 0f, 100f, "%", 0, 0.5f, scale = 100f)
                if (type == 3 || type == 5)
                    TRow(env, stringResource(R.string.terrain_flow_speed), f, TerrainField.FLOW_SPEED, 0f, 100f, "%", 0, 0.5f, scale = 100f)
            }
        }
        // 1.2.0 (F4): neve que acumula no plano e escorrega das encostas.
        EnvSection(stringResource(R.string.terrain_snow), stringResource(R.string.terrain_snow_hint), on = f[TerrainField.SNOW] > 0f,
            onSwitch = { on -> terrain.set { it[TerrainField.SNOW] = if (on) 0.6f else 0f } }) {
            TRow(env, stringResource(R.string.terrain_snow_amount), f, TerrainField.SNOW, 1f, 100f, "%", 0, 0.6f, scale = 100f)
            TRow(env, stringResource(R.string.terrain_snow_depth), f, TerrainField.SNOW_DEPTH, 0f, 5f, " m", 2, 0.1f, step = 0.01f)
            TRow(env, stringResource(R.string.terrain_snow_slope), f, TerrainField.SNOW_SLOPE, 10f, 80f, "°", 0, 40f)
            TRow(env, stringResource(R.string.terrain_snow_drift), f, TerrainField.SNOW_DRIFT, 0f, 100f, "%", 0, 0f, scale = 100f)
            TRow(env, stringResource(R.string.terrain_snow_melt), f, TerrainField.SNOW_MELT, 0f, 100f, "%", 0, 0f, scale = 100f)
            TRow(env, stringResource(R.string.terrain_snow_sparkle), f, TerrainField.SNOW_SPARKLE, 0f, 100f, "%", 0, 0.5f, scale = 100f)
            TRow(env, stringResource(R.string.terrain_snow_subsurface), f, TerrainField.SNOW_SUBSURFACE, 0f, 100f, "%", 0, 0.5f, scale = 100f)
        }
        // Vento: montes de neve e ondas (só aparece com uma das duas ligada).
        if (f[TerrainField.SNOW] > 0f || (f[TerrainField.WATER] >= 0.5f && f[TerrainField.WATER_TYPE] >= 0.5f)) {
            EnvSection(stringResource(R.string.terrain_wind), null, startOpen = !com.aurea.aurea.ui.ds.LocalAmParams.current) {
                TRow(env, stringResource(R.string.terrain_wind_dir), f, TerrainField.WIND_DIR, 0f, 359f, "°", 0, 45f, step = 1f)
                TRow(env, stringResource(R.string.terrain_wind_strength), f, TerrainField.WIND_STRENGTH, 0f, 100f, "%", 0, 0.4f, scale = 100f)
            }
        }
        EnvSection(stringResource(R.string.terrain_blend), null, on = f[TerrainField.BLEND] >= 0.5f,
            onSwitch = { on -> terrain.set { it[TerrainField.BLEND] = if (on) 1f else 0f } }) {
            TRow(env, stringResource(R.string.terrain_blend_weight), f, TerrainField.BLEND_WEIGHT, 0f, 100f, "%", 0, 0.5f, scale = 100f)
            TChips(f, TerrainField.BLEND_MASK, intArrayOf(R.string.terrain_mask_uniform, R.string.terrain_mask_height, R.string.terrain_mask_painted), "terrain.mask", title = stringResource(R.string.terrain_blend_mask))
            TChips(f, TerrainField.BLEND_MODE, intArrayOf(R.string.terrain_mode_mix, R.string.terrain_mode_add, R.string.terrain_mode_max), "terrain.blendMode", title = stringResource(R.string.terrain_blend_mode))
            TChips(f, TerrainField.SECOND_TYPE, NoiseNames, "terrain.secondNoise", title = stringResource(R.string.terrain_second_noise))
            TRow(env, stringResource(R.string.terrain_scale), f, TerrainField.SECOND_SCALE, 0.25f, 32f, "", 2, 3f, step = 0.05f)
            TRow(env, stringResource(R.string.terrain_octaves), f, TerrainField.SECOND_OCTAVES, 1f, 10f, "", 0, 6f, step = 0.05f, integer = true)
            TRow(env, stringResource(R.string.terrain_persistence), f, TerrainField.SECOND_PERSISTENCE, 5f, 95f, "%", 0, 0.5f, scale = 100f)
            TerrainButton(stringResource(R.string.terrain_new_seed), "terrain.reseed2") { terrain.reseed(second = true) }
        }
        EnvSection(stringResource(R.string.terrain_sculpt), stringResource(R.string.terrain_sculpt_hint), startOpen = !com.aurea.aurea.ui.ds.LocalAmParams.current) {
            TerrainSculptPad(env, f)
        }
        EnvSection(stringResource(R.string.terrain_heightmap), null, startOpen = !com.aurea.aurea.ui.ds.LocalAmParams.current) { TerrainHeightmapSection(env, f) }
    }
}

@Composable
private fun TerrainSculptPad(env: PanelEnv, f: FloatArray) {
    val terrain = env.store.terrain
    var brush by rememberSaveable { mutableIntStateOf(0) }
    var radius by rememberSaveable { mutableFloatStateOf(0.08f) }
    var strength by rememberSaveable { mutableFloatStateOf(0.5f) }
    KitChoice(stringResource(R.string.terrain_paint_brush), BrushNames.map { stringResource(it) }, brush, "terrain.brush", titled = false) { brush = it }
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
    TerrainPad(terrain, radius, "terrain.sculptPad", stringResource(R.string.terrain_sculpt_area)) { u, v, phase ->
        terrain.sculpt(brush, u, v, radius, strength, phase)
    }
    Row(horizontalArrangement = Arrangement.spacedBy(12.dp)) {
        if (f[TerrainField.HAS_SCULPT] >= 0.5f)
            Box(Modifier.weight(1f)) { TerrainButton(stringResource(R.string.terrain_clear_sculpt), "terrain.clearSculpt") { terrain.reset(0) } }
        if (f[TerrainField.HAS_MASK] >= 0.5f)
            Box(Modifier.weight(1f)) { TerrainButton(stringResource(R.string.terrain_clear_mask), "terrain.clearMask") { terrain.reset(1) } }
    }
}

/**
 * Área do pincel: o terreno visto de cima; arrastar manda os toques em UV com a
 * fase (0 começo, 1 arrasto, 2 fim). Usada pelo esculpir e pela pintura (1.2.0).
 *
 * 1.1.6: a área de pintar tinha a largura toda do painel (quadrada): no celular ela
 * enchia o painel e o arrasto de pintar (detectDragGestures) pegava todo toque — não
 * dava mais para rolar de volta. Agora ela tem no máximo SculptPadMaxSide e sempre
 * sobram faixas dos dois lados (e acima/abaixo) onde o arrasto ROLA o painel.
 * Dentro dela, um dedo continua pintando. Par do TerrainSculptPad do iOS.
 */
@Composable
private fun TerrainPad(terrain: TerrainState, radius: Float, tag: String, description: String, onStroke: (Float, Float, Int) -> Unit) {
    var bitmap by remember { mutableStateOf<Bitmap?>(null) }
    var cursor by remember { mutableStateOf<Offset?>(null) }
    val stroke by rememberUpdatedState(onStroke)
    // Traço em curso (último ponto em UV). Se a área sai da tela no meio do traço o gesto não avisa o fim,
    // e o terreno ficava na malha rápida e parava de acompanhar o desfazer.
    val lastUv = remember { arrayOfNulls<Pair<Float, Float>>(1) }
    val strokeLayer = terrain.layer
    DisposableEffect(strokeLayer) {
        onDispose {
            val open = lastUv[0]
            lastUv[0] = null
            if (open != null) { if (terrain.layer == strokeLayer) stroke(open.first, open.second, 2) else terrain.dropStroke() }
        }
    }
    LaunchedEffect(terrain.layer, terrain.revision) { bitmap = terrain.preview(256) ?: bitmap }
    fun uv(p: Offset, size: IntSize) = if (size.width > 0 && size.height > 0)
        (p.x / size.width).coerceIn(0f, 1f) to (p.y / size.height).coerceIn(0f, 1f) else 0.5f to 0.5f
    Box(Modifier.fillMaxWidth().padding(vertical = 6.dp, horizontal = SculptPadGutter), contentAlignment = Alignment.Center) {
    Box(
        Modifier.widthIn(max = SculptPadMaxSide).fillMaxWidth().aspectRatio(1f).clip(RoundedCornerShape(10.dp))
            .background(AureaColors.SurfaceHigh)
            .testTag(tag)
            .semantics { contentDescription = description }
            .pointerInput(terrain.layer) {
                detectTapGestures { p ->
                    val (u, v) = uv(p, size)
                    stroke(u, v, 0)
                    stroke(u, v, 2)
                }
            }
            .pointerInput(terrain.layer) {
                var last = Offset.Zero
                detectDragGestures(
                    onDragStart = { p -> last = p; cursor = p; val (u, v) = uv(p, size); lastUv[0] = u to v; stroke(u, v, 0) },
                    onDragEnd = { cursor = null; lastUv[0] = null; val (u, v) = uv(last, size); stroke(u, v, 2) },
                    onDragCancel = { cursor = null; lastUv[0] = null; val (u, v) = uv(last, size); stroke(u, v, 2) },
                ) { change, _ ->
                    last = change.position
                    cursor = change.position
                    val (u, v) = uv(change.position, size)
                    lastUv[0] = u to v
                    stroke(u, v, 1)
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
}

/** 1.2.0 (F6): pintar materiais — camada, pincel (tamanho, força, suavidade) e máscara da camada. */
@Composable
private fun TerrainPaintSection(env: PanelEnv, f: FloatArray) {
    val terrain = env.store.terrain
    var slot by rememberSaveable { mutableIntStateOf(1) }
    var erase by rememberSaveable { mutableStateOf(false) }
    var radius by rememberSaveable { mutableFloatStateOf(0.08f) }
    var strength by rememberSaveable { mutableFloatStateOf(0.5f) }
    var softness by rememberSaveable { mutableFloatStateOf(0.5f) }
    KitChoice(stringResource(R.string.terrain_paint_layer), SlotNames.map { stringResource(it) }, slot, "terrain.paintLayer") { slot = it }
    KitChoice(stringResource(R.string.terrain_paint), listOf(stringResource(R.string.terrain_paint_brush), stringResource(R.string.terrain_paint_erase)),
        if (erase) 1 else 0, "terrain.paintBrush", titled = false) { erase = it == 1 }
    HumanRow(env, stringResource(R.string.terrain_brush_size), radius * 100f, 0.2f, 1f, 50f, "%", 0, 8f,
        onStart = {}, onValue = { radius = it / 100f }, onEnd = {}, onCommit = { radius = it / 100f }, keyTag = "terrain.paintSize")
    HumanRow(env, stringResource(R.string.terrain_brush_strength), strength * 100f, 0.5f, 1f, 100f, "%", 0, 50f,
        onStart = {}, onValue = { strength = it / 100f }, onEnd = {}, onCommit = { strength = it / 100f }, keyTag = "terrain.paintStrength")
    HumanRow(env, stringResource(R.string.terrain_brush_softness), softness * 100f, 0.5f, 0f, 100f, "%", 0, 50f,
        onStart = {}, onValue = { softness = it / 100f }, onEnd = {}, onCommit = { softness = it / 100f }, keyTag = "terrain.paintSoftness")
    TerrainPad(terrain, radius, "terrain.paintPad", stringResource(R.string.terrain_paint_area)) { u, v, phase ->
        terrain.paint(slot, erase, u, v, radius, strength, softness, phase)
    }
    // A máscara da camada escolhida: só onde a altura/inclinação/curvatura está na faixa.
    TChips(f, TerrainField.PAINT_MASK_BY0 + slot, PaintMaskNames, "terrain.paintMask", title = stringResource(R.string.terrain_paint_mask))
    if (f[TerrainField.PAINT_MASK_BY0 + slot] >= 0.5f) {
        TRow(env, stringResource(R.string.terrain_paint_min), f, TerrainField.PAINT_MIN0 + slot, 0f, 100f, "%", 0, 0f, scale = 100f)
        TRow(env, stringResource(R.string.terrain_paint_max), f, TerrainField.PAINT_MAX0 + slot, 0f, 100f, "%", 0, 1f, scale = 100f)
    }
    if (f[TerrainField.HAS_PAINT].toInt() != 0)
        TerrainButton(stringResource(R.string.terrain_clear_paint), "terrain.clearPaint") { terrain.reset(4) }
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
                TChips(f, TerrainField.SLOT0 + slot, MaterialNames, "terrain.slot$slot", title = stringResource(name))
                TerrainSlotMaps(slot, bits)
            }
        }
        // 1.2.0 (F3): superfície (relevo do material, anti-repetição, detalhe) e qualidade.
        EnvSection(stringResource(R.string.terrain_surface), stringResource(R.string.terrain_surface_hint), startOpen = !com.aurea.aurea.ui.ds.LocalAmParams.current) {
            TChips(f, TerrainField.SURFACE_QUALITY, QualityNames, "terrain.quality", title = stringResource(R.string.terrain_quality))
            if (!com.aurea.aurea.ui.ds.LocalAmParams.current) Text(stringResource(R.string.terrain_quality_hint), Modifier.padding(bottom = 4.dp),
                style = AureaType.Base.merge(TextStyle(fontSize = 12.sp, color = AureaColors.Muted)))
            TRow(env, stringResource(R.string.terrain_displacement), f, TerrainField.DISPLACEMENT, 0f, 100f, "%", 0, 0f, scale = 100f, step = 1f)
            TRow(env, stringResource(R.string.terrain_anti_tiling), f, TerrainField.ANTI_TILING, 0f, 100f, "%", 0, 0f, scale = 100f)
            TRow(env, stringResource(R.string.terrain_detail_normal), f, TerrainField.DETAIL_NORMAL, 0f, 100f, "%", 0, 0f, scale = 100f)
        }
        // 1.2.0 (F6): pintar materiais em camadas.
        EnvSection(stringResource(R.string.terrain_paint), stringResource(R.string.terrain_paint_hint), startOpen = !com.aurea.aurea.ui.ds.LocalAmParams.current) { TerrainPaintSection(env, f) }
        EnvSection(stringResource(R.string.panel_material), null, startOpen = !com.aurea.aurea.ui.ds.LocalAmParams.current) {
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
            val textures = listOf(512f, 1024f, 2048f)
            KitChoice(stringResource(R.string.terrain_texture_size), listOf("512", "1K", "2K"), textures.indexOf(f[TerrainField.TEXTURE_SIZE]), "terrain.texture") { i ->
                terrain.set { it[TerrainField.TEXTURE_SIZE] = textures[i] }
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
    Text(stringResource(R.string.terrain_custom_maps), Modifier.padding(top = 4.dp, start = kitInset()),
        style = AureaType.Base.merge(TextStyle(fontSize = 12.sp, color = AureaColors.Muted)))
    Row(Modifier.fillMaxWidth().padding(horizontal = 8.dp - kitSide(8.dp)), horizontalArrangement = Arrangement.spacedBy(8.dp)) {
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
