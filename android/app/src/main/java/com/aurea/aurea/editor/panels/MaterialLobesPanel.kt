package com.aurea.aurea.editor.panels

import androidx.compose.foundation.layout.Box
import androidx.compose.runtime.Composable
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableIntStateOf
import androidx.compose.runtime.mutableLongStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.setValue
import androidx.compose.ui.Modifier
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.platform.testTag
import androidx.compose.ui.res.stringResource
import com.aurea.aurea.R
import com.aurea.aurea.state.Shape3DInfo
import com.aurea.aurea.ui.ds.KeyframeLook
import com.aurea.aurea.ui.ds.LocalAmParams
import com.aurea.aurea.ui.ds.swatchColor

// =============================================================================
// MATERIAL AVANÇADO do painel 3D (22/12/2026): a biblioteca de materiais
// realistas (Visual) e os cartões Vidro e verniz, Tecido/pele/brilho e Marcas e
// desgaste (Cor). Cada linha é um canal do material no motor (scene3d::MaterialLobe),
// com ◆ e um passo de desfazer por arrasto; o padrão da linha é o valor que não
// muda nada. A regra mora no motor. Par do iOS: MaterialLobesView.swift.
// =============================================================================

/** A parte escolhida no modelo importado, a mesma nas abas Visual e Cor (−1 = o modelo inteiro). */
internal object ModelPartPick {
    private var layer by mutableLongStateOf(0L)
    private var part by mutableIntStateOf(-1)
    fun of(layer: Long) = if (this.layer == layer) part else -1
    fun choose(layer: Long, part: Int) { this.layer = layer; this.part = part }
}

/** O seletor "modelo inteiro ou uma parte" (some com um material só). */
@Composable
internal fun MaterialTargetPicker(env: PanelEnv, title: String, tag: String, shape: Shape3DInfo?, materials: List<FloatArray>, target: Int) {
    if (materials.size < 2) return
    val store = env.store
    val layer = store.primary ?: return
    val revision = store.curveRevision
    val first = materials.first()
    val options = buildList {
        add(MaterialOption(-1, stringResource(R.string.shape3d_whole),
            rememberMaterialThumb(store, layer, first[0].toInt(), revision to first.contentHashCode()),
            swatchColor(first[2], first[3], first[4]), "panel3d.adjust.all"))
        materials.forEach { m ->
            val id = m[0].toInt()
            val label = if (shape != null) shapePartLabel(shape, id) else stringResource(R.string.m3d_material_n, id + 1)
            add(MaterialOption(id, label, rememberMaterialThumb(store, layer, id, revision to m.contentHashCode()),
                swatchColor(m[2], m[3], m[4]), "panel3d.adjust.$id"))
        }
    }
    MaterialPicker(title, options, target, tag) { id ->
        if (shape != null) store.chooseShapePart(id) else ModelPartPick.choose(layer, id)
    }
}

/** O 1º visual da biblioteca em Engine::apply_model_material_preset; a ordem é a de scene3d::kMaterialLibrary. */
private const val FirstLibraryLook = 18
private val LibraryLooks = listOf(
    R.string.mat_lib_glass to Color(0xFFDCEFEA),
    R.string.mat_lib_frosted to Color(0xFFCFDCDD),
    R.string.mat_lib_crystal to Color(0xFFEFF4FF),
    R.string.mat_lib_water to Color(0xFF9AD6DE),
    R.string.mat_lib_ice to Color(0xFFC4E6F4),
    R.string.mat_lib_plastic to Color(0xFF3F82CE),
    R.string.mat_lib_rubber to Color(0xFF28282B),
    R.string.mat_lib_fabric to Color(0xFF959CAB),
    R.string.mat_lib_velvet to Color(0xFF7C1C35),
    R.string.mat_lib_leather to Color(0xFF82522F),
    R.string.mat_lib_wood to Color(0xFFB58A5B),
    R.string.mat_lib_marble to Color(0xFFEDECE9),
    R.string.mat_lib_concrete to Color(0xFFA9A8A4),
    R.string.mat_lib_skin to Color(0xFFCE9D86),
    R.string.mat_lib_wax to Color(0xFFEED4A2),
    R.string.mat_lib_porcelain to Color(0xFFEDEDE9),
    R.string.mat_lib_car_paint to Color(0xFFAC171C),
    R.string.mat_lib_pearl to Color(0xFFE9E3DC),
    R.string.mat_lib_old_gold to Color(0xFFDDB15A),
    R.string.mat_lib_tempered to Color(0xFF8C93B5),
)

/** Materiais realistas: vidro, tecido, madeira, pele… no objeto inteiro ou na parte [target]. */
@Composable
private fun LibraryBox(content: @Composable () -> Unit) {
    if (com.aurea.aurea.ui.ds.LocalInMinStrip.current) content() else Box(Modifier.testTag("panel3d.library")) { content() }
}

@Composable
internal fun LibraryLookGrid(env: PanelEnv, look: Int, target: Int) {
    val store = env.store
    val layer = store.primary ?: return
    val locked = store.detail?.locked == true
    LibraryBox {
        LookGrid {
            LibraryLooks.forEachIndexed { offset, (label, swatch) ->
                val preset = FirstLibraryLook + offset
                LookBall(stringResource(label), rememberModelLookThumb(store, layer, preset), swatch, look == preset,
                    Modifier.testTag("panel3d.look.$preset"), wide = true, enabled = !locked) {
                    if (look != preset) store.applyModelMaterialPreset(layer, preset, target)
                }
            }
        }
    }
}

private const val FirstLobe = 10
private const val LobeCount = 20

/** Uma linha: canal, nome, valor na régua = valor do motor × [scale]. */
private class Lobe(
    val param: Int, val label: Int, val tag: String, val neutral: Float = 0f, val min: Float = 0f, val max: Float = 100f,
    val scale: Float = 100f, val unit: String = "%", val decimals: Int = 0, val step: Float = 0.5f,
)

private val Transmission = Lobe(12, R.string.mat_transmission, "transmission")
private val GlassLobes = listOf(
    Lobe(13, R.string.mat_ior, "ior", 1.5f, 1f, 2.5f, 1f, "", 2, 0.01f),
    Lobe(22, R.string.mat_thickness, "thickness"),
    Lobe(21, R.string.mat_dispersion, "dispersion"),
)
private val Coat = Lobe(10, R.string.mat_coat, "coat")
private val CoatRough = Lobe(11, R.string.mat_coat_rough, "coatRough", 5f)
private val Sheen = Lobe(14, R.string.mat_sheen, "sheen")
private val SheenRough = Lobe(15, R.string.mat_sheen_rough, "sheenRough", 50f, 30f)
private val Subsurface = Lobe(20, R.string.mat_subsurface, "subsurface")
private val Film = Lobe(18, R.string.mat_film, "film")
private val FilmNm = Lobe(19, R.string.mat_film_nm, "filmNm", 400f, 0f, 1200f, 1f, "nm", 0, 5f)
private val Brushed = Lobe(16, R.string.mat_brushed, "brushed")
private val BrushedAngle = Lobe(17, R.string.mat_brushed_angle, "brushedAngle", 0f, 0f, 180f, 180f, "°", 0, 1f)
private val Pattern = Lobe(23, R.string.mat_pattern, "pattern")
private val PatternScale = Lobe(24, R.string.mat_pattern_scale, "patternScale", 1f, 0.1f, 8f, 1f, "×", 2, 0.03f)
private val MarkLobes = listOf(
    Lobe(25, R.string.mat_scratches, "scratches"),
    Lobe(26, R.string.mat_dust, "dust"),
    Lobe(27, R.string.mat_prints, "prints"),
    Lobe(28, R.string.mat_wear, "wear"),
)
private val WearScale = Lobe(29, R.string.mat_wear_scale, "wearScale", 1f, 0.1f, 8f, 1f, "×", 2, 0.03f)

/** Os três cartões. [values] = Engine::query_material_lobes: 20 valores, 20 estados de ◆ e o desenho em uso. */
@Composable
internal fun MaterialLobeCards(env: PanelEnv, values: FloatArray, target: Int) {
    if (values.size < 2 * LobeCount + 1) return
    fun value(l: Lobe) = values[l.param - FirstLobe]
    fun look(l: Lobe) = when {
        values[LobeCount + l.param - FirstLobe] >= 1.5f -> KeyframeLook.KeyHere
        values[LobeCount + l.param - FirstLobe] >= 0.5f -> KeyframeLook.Animated
        else -> KeyframeLook.None
    }
    // As linhas que dependem de outra só aparecem com ela ligada (ou animada).
    fun on(l: Lobe) = value(l) > 0f || look(l) != KeyframeLook.None
    @Composable
    fun row(l: Lobe) = LobeSlider(env, l, value(l), target, look(l))

    AmCard(stringResource(R.string.mat_card_glass), tag = "panel3d.glass", startOpen = false) {
        row(Transmission)
        if (on(Transmission)) GlassLobes.forEach { row(it) }
        row(Coat)
        if (on(Coat)) row(CoatRough)
    }
    AmCard(stringResource(R.string.mat_card_surface), tag = "panel3d.surface", startOpen = false) {
        row(Subsurface)
        row(Sheen)
        if (on(Sheen)) row(SheenRough)
        row(Film)
        if (on(Film)) row(FilmNm)
        row(Brushed)
        if (on(Brushed)) row(BrushedAngle)
    }
    AmCard(stringResource(R.string.mat_card_wear), tag = "panel3d.wear", startOpen = false) {
        if (values[2 * LobeCount] > 0.5f) { row(Pattern); if (on(Pattern)) row(PatternScale) }
        MarkLobes.forEach { row(it) }
        if (MarkLobes.any { on(it) }) row(WearScale)
    }
}

/** Os mesmos cartões no texto e na imagem 3D: valem para o objeto inteiro. */
@Composable
internal fun WholeObjectLobes(env: PanelEnv) {
    if (!LocalAmParams.current) return
    val store = env.store
    val layer = store.primary ?: return
    val lobes = remember(layer, store.curveRevision, store.modelClipRevision, store.panelPlayhead, store.detail) { store.modelMaterialLobes(layer, -1) }
    if (lobes != null) MaterialLobeCards(env, lobes, -1)
}

@Composable
private fun LobeSlider(env: PanelEnv, lobe: Lobe, value: Float, target: Int, look: KeyframeLook) {
    val store = env.store
    val tag = "panel3d.mat.${lobe.tag}"
    val gesture = "material do modelo 3D"
    val toggle = { if (store.detail?.locked != true) store.toggleModelMaterialKeys(target, 1 shl lobe.param) }
    fun write(shown: Float) { if (store.detail?.locked != true) store.setMaterialParameter(target, lobe.param, shown / lobe.scale) }
    KeyRowSync(tag, look, toggle)
    Box(Modifier.testTag(tag)) {
        HumanRow(
            env, stringResource(lobe.label), value * lobe.scale, lobe.step, lobe.min, lobe.max, lobe.unit, lobe.decimals, lobe.neutral,
            onStart = { Model3DKeys.claim(tag, look, toggle); store.beginGesture(gesture) },
            onValue = { write(it) },
            onEnd = { store.endGesture() },
            onCommit = { v -> store.beginGesture(gesture); write(v); store.endGesture() },
            selected = Model3DKeys.target == tag,
            onSelect = { Model3DKeys.claim(tag, look, toggle) },
            keyframe = look,
            onKeyframe = toggle.takeIf { com.aurea.aurea.ui.ds.LocalAureaMin.current }, keyTag = "$tag.key",
        )
    }
}
