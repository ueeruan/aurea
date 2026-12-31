package com.aurea.aurea.cut

import androidx.compose.animation.core.LinearEasing
import androidx.compose.animation.core.animateFloat
import androidx.compose.animation.core.infiniteRepeatable
import androidx.compose.animation.core.rememberInfiniteTransition
import androidx.compose.animation.core.tween
import androidx.compose.runtime.mutableIntStateOf
import androidx.compose.ui.geometry.Offset
import androidx.compose.foundation.Canvas
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.graphics.drawscope.withTransform
import kotlin.math.abs
import android.graphics.Bitmap
import androidx.annotation.StringRes
import androidx.compose.foundation.Image
import androidx.compose.foundation.background
import androidx.compose.foundation.horizontalScroll
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.ColumnScope
import androidx.compose.foundation.layout.PaddingValues
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.heightIn
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.lazy.grid.GridCells
import androidx.compose.foundation.lazy.grid.LazyVerticalGrid
import androidx.compose.foundation.lazy.grid.items
import androidx.compose.foundation.rememberScrollState
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.foundation.text.BasicTextField
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.runtime.DisposableEffect
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.produceState
import androidx.compose.runtime.remember
import androidx.compose.runtime.saveable.rememberSaveable
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.clip
import androidx.compose.ui.graphics.SolidColor
import androidx.compose.ui.graphics.asImageBitmap
import androidx.compose.ui.layout.ContentScale
import androidx.compose.ui.platform.LocalConfiguration
import androidx.compose.ui.platform.LocalContext
import androidx.compose.ui.platform.testTag
import androidx.compose.ui.res.stringResource
import androidx.compose.ui.semantics.contentDescription
import androidx.compose.ui.semantics.semantics
import androidx.compose.ui.unit.dp
import com.aurea.aurea.R
import com.aurea.aurea.editor.TransitionGridPreview
import com.aurea.aurea.editor.panels.Grade
import com.aurea.aurea.editor.panels.ParamSlot
import com.aurea.aurea.editor.panels.effectDisplayName
import com.aurea.aurea.editor.panels.effectSearchText
import com.aurea.aurea.editor.panels.effectTypeId
import com.aurea.aurea.editor.panels.label
import com.aurea.aurea.editor.panels.paramDisplay
import com.aurea.aurea.editor.rememberTransitionGridPlayback
import com.aurea.aurea.effects.HyperEffectGate
import com.aurea.aurea.effects.arrangeCatalog
import com.aurea.aurea.effects.effectCategories
import com.aurea.aurea.effects.effectCategoryLabel
import com.aurea.aurea.editor.panels.normalizeSearch
import com.aurea.aurea.engine.EffectParam
import com.aurea.aurea.engine.ParamType
import com.aurea.aurea.state.EditorStore
import com.aurea.aurea.ui.theme.AureaColors
import com.aurea.aurea.ui.ds.displayToEngine
import com.aurea.aurea.ui.ds.engineToDisplay
import com.aurea.aurea.ui.theme.AureaType
import com.aurea.aurea.ui.theme.LayerType
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.delay
import kotlinx.coroutines.withContext
import org.json.JSONArray
import kotlin.math.roundToInt

// =============================================================================
//  AUREACUT · efeitos, filtros, ajustes e transições. Sem clipe escolhido, o
//  efeito e o filtro viram uma faixa própria sobre o vídeo, com começo e fim.
// =============================================================================

@Composable
internal fun CutSearch(value: String, hint: String, tag: String, onChange: (String) -> Unit) {
    Row(Modifier.fillMaxWidth().padding(horizontal = 14.dp, vertical = 4.dp).heightIn(min = 40.dp).clip(RoundedCornerShape(10.dp)).background(AureaColors.Chip).padding(horizontal = 10.dp), verticalAlignment = Alignment.CenterVertically) {
        CutGlyph(CutIcon.Search, AureaColors.Muted, 17.dp)
        Box(Modifier.weight(1f).padding(horizontal = 8.dp), contentAlignment = Alignment.CenterStart) {
            if (value.isEmpty()) Text(hint, style = AureaType.of(13.5f, color = AureaColors.Subtle))
            BasicTextField(value, onChange, singleLine = true, textStyle = AureaType.of(14f), cursorBrush = SolidColor(AureaColors.Accent), modifier = Modifier.fillMaxWidth().semantics { contentDescription = hint }.testTag(tag))
        }
        if (value.isNotEmpty()) CutIconButton(CutIcon.Close, stringResource(R.string.ac_clear), "$tag.clear", size = 36.dp, glyph = 15.dp) { onChange("") }
    }
}

// --- Catálogo de efeitos -------------------------------------------------------------------

private const val SOUND_CLASS = "aurea.audio."
private const val POPULAR = "*"

/** O que mais se usa num corte rápido, na ordem em que aparece. */
private val popularEffects = listOf("light.glow", "distort.shake", "color.rgb_split", "blur.gaussian", "blur.zoom", "glitch.video_glitch", "stylize.strobe_light", "light.light_leak", "glitch.vhs", "light.rays",
    "color.chromatic_aberration", "stylize.vignette", "stylize.grain", "stylize.motion_tile", "distort.mirror", "blur.radial", "light.lens_flare", "stylize.film_damage", "time.echo", "blur.lens", "stylize.mosaic",
    "distort.wave_warp", "light.starglow", "stylize.halftone", "blur.directional", "blur.sharpen", "light.deep_glow", "glitch.datamosh", "stylize.pixel_sort", "motion.spin").map { "aurea.$it" }

@Composable
internal fun CutEffectsPanel(store: EditorStore, state: CutState, panel: CutPanel.Effects, done: () -> Unit) {
    val soundIds = remember { soundEffects.associateBy { effectTypeId(it) } }
    val kind = store.detail?.kind ?: 0
    val entries = remember(store.catalog, panel, kind) {
        store.catalog.filter { e ->
            (e.typeId in soundIds) == panel.sound && (panel.sound || e.supportsLayer(if (panel.clip) kind else LayerType.Adjustment.kind, null, null)) && e.typeId != effectTypeId(Grade.KEY)
        }
    }
    val categories = remember(entries) { effectCategories(entries) }
    val arranged = remember(entries, categories) { arrangeCatalog(entries, categories) }
    val popular = remember(entries) { popularEffects.mapNotNull { key -> val id = effectTypeId(key); entries.firstOrNull { it.typeId == id } } }
    var category by rememberSaveable(panel.sound) { mutableStateOf(if (panel.sound) "" else POPULAR) }
    var query by rememberSaveable { mutableStateOf("") }
    val wanted = normalizeSearch(query.trim())
    val labels = if (wanted.isEmpty()) emptyMap() else arranged.associate { it.typeId to effectSearchText(it.typeId, it.name, it.category) }
    val shown = when { wanted.isNotEmpty() -> arranged.filter { labels[it.typeId]?.contains(wanted) == true }; category.isEmpty() -> arranged; category == POPULAR -> popular; else -> arranged.filter { it.category == category } }
    CutPanelFrame(stringResource(if (panel.sound) R.string.ac_tool_sound_effects else R.string.ac_tool_effects), "effects", done) {
        if (panel.clip) CutAppliedEffects(store, state, soundIds.keys, panel.sound)
        if (!panel.sound) CutSearch(query, stringResource(R.string.ac_search_effects), "cut.effects.search") { query = it }
        if (wanted.isEmpty() && categories.size > 1) {
            val tabs = (if (panel.sound) listOf("") else listOf(POPULAR, "")) + categories
            CutTabs(tabs.map { when (it) { POPULAR -> stringResource(R.string.ac_popular); "" -> stringResource(R.string.ac_all); else -> effectCategoryLabel(it) } }, tabs.indexOf(category), "cut.effects.category") { category = tabs[it] }
        }
        if (shown.isEmpty()) CutEmpty(stringResource(R.string.ac_nothing_found))
        LazyVerticalGrid(GridCells.Adaptive(78.dp), Modifier.weight(1f).fillMaxWidth().testTag("cut.effects.grid"), contentPadding = PaddingValues(12.dp), horizontalArrangement = Arrangement.spacedBy(8.dp), verticalArrangement = Arrangement.spacedBy(4.dp)) {
            items(shown, key = { it.typeId }) { e ->
                val name = effectDisplayName(e.typeId, e.name)
                val locked = HyperEffectGate.locked(e.typeId)
                CutTile(name, false, "cut.effect.${e.typeId}", badge = if (locked) ({ Text("PRO", style = AureaType.of(9f, androidx.compose.ui.text.font.FontWeight.W700, color = AureaColors.OnAccent), modifier = Modifier.clip(RoundedCornerShape(4.dp)).background(AureaColors.Accent).padding(horizontal = 4.dp, vertical = 1.dp)) }) else null,
                    onClick = {
                        store.pause()
                        if (panel.clip || locked) store.addEffect(e.typeId, listOfNotNull(store.primary))
                        else store.cutCreate { (store.addAdjustmentLayer(name, announce = false) ?: -1L).also { if (it >= 0) store.addEffect(e.typeId, listOf(it)) } }
                        if (!locked) store.effects.lastOrNull { it.typeId == e.typeId }?.let { state.push(CutPanel.EffectControls(it.effectId)) }
                    }) { if (panel.sound) CutGlyph(CutIcon.Voice, AureaColors.Text, 26.dp) else CutEffectPicture(store, e.typeId) }
            }
        }
    }
}

private val soundEffects = listOf("voice_changer", "gate", "leveler", "room_reverb", "delay", "parametric_eq", "bass_treble", "distortion", "flange_chorus", "high_low_pass", "stereo_mixer", "modulator", "tone", "backwards").map { SOUND_CLASS + it }

@Composable
private fun CutEffectPicture(store: EditorStore, typeId: Int) {
    val previews = store.effectPreviews
    val picture by produceState(previews?.peek(typeId, 160, 120), typeId, previews) { if (value == null) value = previews?.load(typeId, 160, 120) }
    val image = picture
    if (image != null) Image(image, null, Modifier.fillMaxSize(), contentScale = ContentScale.Crop) else CutGlyph(CutIcon.Effects, AureaColors.Subtle, 22.dp)
}

/** O que o clipe já tem: tocar abre os controles; o olho liga e desliga. */
@Composable
private fun CutAppliedEffects(store: EditorStore, state: CutState, soundIds: Set<Int>, sound: Boolean) {
    val list = store.effects.filter { !it.isDecoration && it.typeId != effectTypeId(Grade.KEY) && (it.typeId in soundIds) == sound }
    if (list.isEmpty()) return
    Row(Modifier.fillMaxWidth().horizontalScroll(rememberScrollState()).padding(horizontal = 14.dp, vertical = 4.dp), horizontalArrangement = Arrangement.spacedBy(8.dp)) {
        list.forEach { e ->
            Row(Modifier.clip(RoundedCornerShape(10.dp)).background(AureaColors.AccentDim), verticalAlignment = Alignment.CenterVertically) {
                CutIconButton(if (e.enabled) CutIcon.Eye else CutIcon.EyeOff, stringResource(if (e.enabled) R.string.ac_tool_hide else R.string.ac_tool_show), "cut.applied.eye.${e.effectId}", size = 38.dp, glyph = 17.dp) { store.setEffectEnabled(e.effectId, !e.enabled) }
                CutHeadAction(effectDisplayName(e.typeId, e.name), "cut.applied.${e.effectId}") { state.push(CutPanel.EffectControls(e.effectId)) }
            }
        }
    }
}

// --- Os controles de qualquer efeito -------------------------------------------------------------

@Composable
internal fun CutEffectControls(store: EditorStore, state: CutState, panel: CutPanel.EffectControls, done: () -> Unit) {
    val effect = store.effects.firstOrNull { it.effectId == panel.effectId }
    // Desfazer pode tirar o efeito com o painel aberto.
    LaunchedEffect(effect == null) { if (effect == null) { delay(250); if (store.effects.none { it.effectId == panel.effectId }) state.close() } }
    if (effect == null) { CutPanelFrame("", "effect", done) {}; return }
    DisposableEffect(panel) { onDispose { if (panel.idle > 0 && store.mergeUndo() == panel.idle) store.undo() } }
    val params = store.effectParams[effect.effectId].orEmpty().filter { !it.hidden }
    val presets = remember(effect.typeId) { store.effectPresets(effect.typeId) }
    var chosen by remember(effect.effectId) { mutableStateOf(-1) }
    val title = if (panel.title != 0) stringResource(panel.title) else effectDisplayName(effect.typeId, effect.name)
    CutPanelFrame(title, "effect", done, leading = {
        CutHeadAction(stringResource(R.string.ac_remove), "cut.effect.remove") {
            // A faixa que só existe por causa deste efeito sai junto com ele.
            val alone = store.detail?.let { it.adjustment || it.kind == LayerType.Adjustment.kind } == true && store.effects.count { !it.isDecoration } == 1
            if (alone) { store.primary?.let { store.deleteLayers(listOf(it), ripple = false) }; state.closeAll() } else { store.removeEffect(effect.effectId); state.close() }
        }
    }) {
        CutPanelBody {
            if (presets.isNotEmpty()) CutChips(presets.map { it.second.ifBlank { it.first } }, chosen, "cut.effect.preset") { chosen = it; store.applyEffectPreset(effect.effectId, it) }
            if (params.isEmpty()) CutNote(stringResource(R.string.ac_effect_no_controls))
            var section = ""
            params.forEach { p ->
                if (p.sectionId != section) { section = p.sectionId; if (p.sectionLabel.isNotBlank()) CutSection(p.sectionLabel) }
                CutParam(store, effect.effectId, effect.typeId, p)
            }
        }
    }
}

@Composable
internal fun CutParam(store: EditorStore, effectId: Int, typeId: Int, p: EffectParam, @StringRes name: Int = 0) {
    val display = paramDisplay(typeId, ParamSlot.of(p))
    val label = if (name != 0) stringResource(name) else display.label()
    val tag = "cut.param.${p.index}"
    val canKey = p.flags and ParamType.FLAG_ANIMATABLE != 0
    val here = p.animated && store.primary?.let { id -> store.keyframes[id].orEmpty().any { it.effectIndex == effectId && it.paramIndex / 4 == p.index && it.time == store.detail?.localFrame(store.playhead) } } == true
    val onKey = if (canKey) ({ store.toggleEffectKeyframe(effectId, p) }) else null
    val start = { store.beginGesture("efeito") }
    val end = { store.endGesture() }
    fun text(v: Float) = "%.${display.decimals}f".format(java.util.Locale.ROOT, v) + display.suffix

    @Composable fun slide(component: Int, suffix: String) {
        val lo = display.toDisplay(p.min); val hi = display.toDisplay(p.max)
        val from = minOf(lo, hi); val to = if (lo == hi) from + 1f else maxOf(lo, hi)
        val origin = display.toDisplay(p.origin).coerceIn(from, to)
        CutSlider(label + suffix, display.toDisplay(p.value[component]), from..to, "$tag.$component", origin = origin, default = display.toDisplay(p.defaultValue[component]), enabled = p.enabled,
            typed = minOf(display.toDisplay(p.hardMin), display.toDisplay(p.hardMax))..maxOf(display.toDisplay(p.hardMin), display.toDisplay(p.hardMax)),
            format = ::text, key = if (canKey && component == 0) here else null, onKey = if (component == 0) onKey else null, onStart = start, onEnd = end) {
            val v = display.toEngine(it)
            store.setEffectParam(effectId, p, if (p.type == ParamType.INT) v.roundToInt().toFloat() else v, component)
        }
    }

    when (p.type) {
        ParamType.FLOAT, ParamType.INT, ParamType.ANGLE -> slide(0, "")
        ParamType.POINT2D -> { slide(0, " X"); slide(1, " Y") }
        ParamType.POINT3D -> { slide(0, " X"); slide(1, " Y"); slide(2, " Z") }
        ParamType.BOOL -> CutSwitchRow(label, p.value[0] > .5f, tag, enabled = p.enabled) { store.setEffectParam(effectId, p, if (it) 1f else 0f) }
        ParamType.ENUM -> {
            CutSection(label)
            CutChips(p.enumLabels, p.value[0].roundToInt(), tag) { store.setEffectParam(effectId, p, it.toFloat()) }
        }
        // O motor guarda cor de efeito em linear; a tela mostra em sRGB.
        ParamType.COLOR -> CutColorRow(label, engineToDisplay(p.value), tag) { store.setEffectValues(effectId, p, displayToEngine(it[0], it[1], it[2], p.value[3])) }
        ParamType.LAYER_REFERENCE -> Unit
        else -> Unit
    }
}

// --- Filtros --------------------------------------------------------------------------------

internal val lookNames = intArrayOf(R.string.look_cinema, R.string.look_warm, R.string.look_cool, R.string.look_vintage, R.string.look_mono, R.string.look_noir, R.string.look_vivid,
    R.string.look_faded, R.string.look_sunset, R.string.look_teal, R.string.look_film, R.string.look_anime, R.string.look_matte)

/** O efeito de cor deste papel no clipe escolhido, sem criar nada. */
internal fun gradeOf(store: EditorStore, role: Int): Int? = store.effects.firstOrNull { e ->
    e.typeId == effectTypeId(Grade.KEY) && store.effectParams[e.effectId]?.firstOrNull { it.index == Grade.ROLE }?.value?.get(0)?.roundToInt() == role
}?.effectId

/** O papel do efeito fica num parâmetro escondido; se ele não vier na lista, o motor responde quem é. */
@Composable
private fun rememberGrade(store: EditorStore, role: Int, active: Boolean): Int? {
    val layer = store.primary
    var id by remember(layer, role) { mutableStateOf<Int?>(null) }
    val gone = id != null && store.effects.none { it.effectId == id }
    LaunchedEffect(layer, role, active, gone) { if (active && (id == null || gone)) id = gradeOf(store, role) }
    return id.takeIf { active && !gone }
}

@Composable
internal fun CutFiltersPanel(store: EditorStore, clip: Boolean, done: () -> Unit) {
    // Sem clipe: a primeira escolha cria a faixa do filtro, e as seguintes trocam o filtro dela.
    var made by rememberSaveable { mutableStateOf(-1L) }
    val active = clip || (made >= 0 && store.primary == made)
    val found = rememberGrade(store, Grade.ROLE_FILTER, active)
    var own by remember(store.primary) { mutableStateOf<Int?>(null) }
    val effectId = found ?: own?.takeIf { id -> active && store.effects.any { it.effectId == id } }
    val params = effectId?.let { store.effectParams[it] }.orEmpty()
    val look = params.firstOrNull { it.index == Grade.LOOK }?.value?.get(0)?.roundToInt() ?: -1
    val pictures by produceState<List<Bitmap>?>(null, store.playhead / 30) { delay(120); value = store.colorLookThumbnails(120) ?: value }
    val names = lookNames.map { stringResource(it) }
    fun choose(i: Int) {
        store.pause()
        val mark = store.mergeUndo()
        if (!active && i >= 0) made = store.cutCreate { store.addAdjustmentLayer(names[i], announce = false) ?: -1L }
        if (!clip && made >= 0 && i >= 0) store.renameLayer(made, names[i])
        val id = effectId ?: if (i >= 0) store.colorGradeFor(Grade.ROLE_FILTER) else null
        own = id
        if (id != null) store.applyColorLook(id, i)
        store.mergeUndo(mark)
    }
    CutPanelFrame(stringResource(R.string.ac_tool_filters), "filters", done, leading = {
        if (look >= 0) CutHeadAction(stringResource(R.string.ac_remove), "cut.filters.remove") {
            if (!clip && made >= 0) { store.deleteLayers(listOf(made), ripple = false); made = -1L } else effectId?.let { store.removeEffect(it) }
        }
    }) {
        val mix = params.firstOrNull { it.index == Grade.MIX }
        if (effectId != null && look >= 0 && mix != null) Box(Modifier.padding(horizontal = 16.dp)) { CutParam(store, effectId, effectTypeId(Grade.KEY), mix, R.string.grade_intensity) }
        LazyVerticalGrid(GridCells.Adaptive(78.dp), Modifier.weight(1f).fillMaxWidth().testTag("cut.filters.grid"), contentPadding = PaddingValues(12.dp), horizontalArrangement = Arrangement.spacedBy(8.dp), verticalArrangement = Arrangement.spacedBy(4.dp)) {
            items((-1 until names.size).toList(), key = { it }) { i ->
                CutTile(if (i < 0) stringResource(R.string.ac_none) else names[i], i == look, "cut.filter.$i", onClick = { choose(i) }) {
                    val picture = pictures?.getOrNull(i + 1)
                    if (i < 0) CutGlyph(CutIcon.Close, AureaColors.Muted, 22.dp)
                    else if (picture != null) Image(picture.asImageBitmap(), null, Modifier.fillMaxSize(), contentScale = ContentScale.Crop)
                    else CutGlyph(CutIcon.Filter, AureaColors.Subtle, 22.dp)
                }
            }
        }
    }
}

// --- Ajustes de cor ----------------------------------------------------------------------------

private val adjustments = listOf(
    Grade.BRIGHTNESS to R.string.grade_brightness, Grade.CONTRAST to R.string.grade_contrast, Grade.SATURATION to R.string.grade_saturation, Grade.EXPOSURE to R.string.grade_exposure,
    Grade.TEMPERATURE to R.string.grade_temperature, Grade.TINT to R.string.grade_tint, Grade.HIGHLIGHTS to R.string.grade_highlights, Grade.SHADOWS to R.string.grade_shadows,
    Grade.WHITES to R.string.grade_whites, Grade.BLACKS to R.string.grade_blacks, Grade.VIBRANCE to R.string.grade_vibrance, Grade.FADE to R.string.grade_fade,
    Grade.SHARPEN to R.string.grade_sharpen, Grade.VIGNETTE to R.string.grade_vignette, Grade.GRAIN to R.string.grade_grain,
)

@Composable
internal fun CutAdjustPanel(store: EditorStore, clip: Boolean, done: () -> Unit) {
    val name = stringResource(R.string.ac_tool_adjust)
    var made by rememberSaveable { mutableStateOf(-1L) }
    val active = clip || (made >= 0 && store.primary == made)
    val found = rememberGrade(store, Grade.ROLE_ADJUST, active)
    var own by remember(store.primary) { mutableStateOf<Int?>(null) }
    val effectId = found ?: own?.takeIf { id -> active && store.effects.any { it.effectId == id } }
    // As réguas já abrem prontas; quem sai sem mexer em nada não deixa rastro.
    DisposableEffect(store.primary.takeIf { clip }) {
        var fresh = -1L
        if (if (clip) gradeOf(store, Grade.ROLE_ADJUST) == null else !active) {
            store.pause()
            val mark = store.mergeUndo()
            if (!clip) made = store.cutCreate { store.addAdjustmentLayer(name, announce = false) ?: -1L }
            own = store.colorGradeFor(Grade.ROLE_ADJUST)
            fresh = store.mergeUndo(mark)
        }
        onDispose { if (fresh > 0 && store.mergeUndo() == fresh) store.undo() }
    }
    CutPanelFrame(name, "adjust", done, leading = {
        if (effectId != null) CutHeadAction(stringResource(R.string.ac_reset), "cut.adjust.reset") { store.resetColorGrade(effectId) }
    }) {
        if (effectId != null) CutPanelBody {
            if (!clip) CutNote(stringResource(R.string.ac_adjust_hint))
            val params = store.effectParams[effectId].orEmpty()
            adjustments.forEach { (index, label) -> params.firstOrNull { it.index == index }?.let { CutParam(store, effectId, effectTypeId(Grade.KEY), it, label) } }
        }
    }
}

// --- Transições ------------------------------------------------------------------------------

/** Dois cartões trocando de lugar como a transição simples faz. */
@Composable
private fun CutBasicTransition(type: Int) {
    val phase by rememberInfiniteTransition(label = "transição").animateFloat(0f, 1f, infiniteRepeatable(tween(1800, easing = LinearEasing)), label = "fase")
    Canvas(Modifier.fillMaxSize()) {
        // Parado, sai, entra, parado.
        val leaving = phase < .5f
        val u = (abs(phase - .5f) / .32f).coerceIn(0f, 1f).let { it * it * (3f - 2f * it) }
        val side = if (leaving) -1f else 1f
        val card = androidx.compose.ui.geometry.Size(size.width * .52f, size.height * .56f)
        val scale = when (type) { 4 -> .6f + .4f * u; 5 -> .5f + .5f * u; else -> 1f }
        withTransform({
            if (type == 2) translate(0f, (1f - u) * size.height * .25f * side)
            if (type == 3) translate(-(1f - u) * size.width * .25f * side, 0f)
            if (type == 5) rotate((1f - u) * 90f * side)
            scale(scale, scale)
        }) {
            drawRoundRect(if (leaving) AureaColors.Accent else Color.White, Offset((size.width - card.width) / 2f, (size.height - card.height) / 2f), card,
                androidx.compose.ui.geometry.CornerRadius(5.dp.toPx()), alpha = u)
        }
    }
}

private class CutTransitionItem(val id: Int, val category: String, val name: String, val seconds: Double)

private fun readTransitions(json: String, portuguese: Boolean): List<CutTransitionItem> = JSONArray(json).let { a ->
    List(a.length()) { i ->
        val o = a.getJSONObject(i)
        CutTransitionItem(o.getInt("id"), o.getString("category"), if (portuguese) o.optString("namePt", o.getString("name")) else o.getString("name"), o.optDouble("duration", .5).takeIf { it.isFinite() && it > 0 } ?: .5)
    }
}

/** As transições simples do motor (tipos 1 a 5), que mexem na ponta dos próprios clipes. */
private val basicTransitions = listOf(1 to R.string.ac_transition_fade, 4 to R.string.ae_transition_zoom, 3 to R.string.ae_transition_slide_left, 2 to R.string.ae_transition_slide_up, 5 to R.string.ae_transition_spin)

private val transitionTabs = listOf("basic" to R.string.ac_transition_basic, "" to R.string.ac_all, "camera" to R.string.ac_transition_camera, "pan" to R.string.ac_transition_pan, "glitch" to R.string.ac_transition_glitch)

@Composable
private fun ColumnScope.CutTransitionGrid(items: List<CutTransitionItem>, chosen: Int, onChoose: (CutTransitionItem) -> Unit) {
    val playback = rememberTransitionGridPlayback(1f)
    LazyVerticalGrid(GridCells.Adaptive(78.dp), Modifier.weight(1f).fillMaxWidth().testTag("cut.transition.grid"), contentPadding = PaddingValues(12.dp), horizontalArrangement = Arrangement.spacedBy(8.dp), verticalArrangement = Arrangement.spacedBy(4.dp)) {
        items(items, key = { it.id }) { t ->
            CutTile(if (t.id == 0) stringResource(R.string.ac_none) else t.name, chosen == t.id, "cut.transition.${t.id}", onClick = { onChoose(t) }) {
                if (t.id == 0) CutGlyph(CutIcon.Close, AureaColors.Muted, 22.dp) else if (t.category == "basic") CutBasicTransition(t.id) else TransitionGridPreview(t.id, true, playback, Modifier.fillMaxSize())
            }
        }
    }
}

@Composable
internal fun CutTransitionPanel(store: EditorStore, board: CutBoard, panel: CutPanel.Transition, done: () -> Unit) {
    val context = LocalContext.current
    val portuguese = LocalConfiguration.current.locales[0].language == "pt"
    val all by produceState(emptyList<CutTransitionItem>(), portuguese) {
        value = withContext(Dispatchers.IO) { runCatching { context.assets.open("transition_catalog.json").bufferedReader().use { readTransitions(it.readText(), portuguese) } }.getOrDefault(emptyList()) }
    }
    val fps = store.project.fps.takeIf { it > 0f } ?: 30f
    // Relido a cada mudança do projeto (o quadro da emenda e a transição dela vêm do motor).
    val current = remember(store.modelRevision, store.layers, panel) { store.cutTransition(panel.incoming) }
    val info = remember(store.modelRevision, store.layers, panel) { store.cutTransitionLayer(panel.incoming)?.let { store.cutTransitionLayerInfo(it) } }
    var tab by rememberSaveable { mutableStateOf(0) }
    var query by rememberSaveable { mutableStateOf("") }
    val seam = board.seams.firstOrNull { it.incoming == panel.incoming && it.outgoing == panel.outgoing }
    LaunchedEffect(seam == null) { if (seam == null) { delay(250); done() } }
    val wanted = normalizeSearch(query.trim())
    val basics = basicTransitions.map { (id, name) -> CutTransitionItem(id, "basic", stringResource(name), .4) }
    val shown = remember(all, basics.map { it.name }, tab, wanted) {
        listOf(CutTransitionItem(0, "", "", .5)) + (basics + all).filter { (wanted.isNotEmpty() || transitionTabs[tab].first.isEmpty() || it.category == transitionTabs[tab].first) && (wanted.isEmpty() || normalizeSearch(it.name).contains(wanted)) }
    }
    val longest = seam?.let { s -> val a = board.find(s.outgoing); val b = board.find(s.incoming); if (a != null && b != null) minOf(a.length, b.length) / 2f / fps else 1f } ?: 1f
    val seconds = info?.let { it.frames / fps } ?: remember(store.modelRevision, store.layers, panel, current) { if (current in 1..5) (store.layerDetailOf(panel.incoming)?.transitionInFrames ?: 0) / fps else 0f }
    // A prévia toca só a emenda e para.
    var until by remember { mutableIntStateOf(-1) }
    // Só arma depois de ver o cabeçote antes do fim: o quadro da prévia anterior ainda pode aparecer.
    var armed by remember { mutableStateOf(false) }
    LaunchedEffect(store.playing, store.playhead) {
        if (until < 0) return@LaunchedEffect
        if (store.playhead < until) armed = true else if (armed && store.playing) { until = -1; store.pause() }
    }
    fun show(perSide: Float) {
        val at = seam?.frame ?: return; val side = (perSide * fps).roundToInt()
        store.seek((at - side - 4).coerceAtLeast(0)); until = at + side + 6; armed = false; store.play()
    }
    fun set(type: Int, perSide: Double, name: String?) {
        store.setCutTransition(panel.outgoing, panel.incoming, type, perSide.coerceAtMost(longest.toDouble().coerceAtLeast(.04)), name)
    }
    CutPanelFrame(stringResource(R.string.ac_transition), "transition", done, leading = {
        val seams = board.seams
        if (current != 0 && seams.size > 1) CutHeadAction(stringResource(R.string.ac_apply_all), "cut.transition.all") {
            val mark = store.mergeUndo()
            val name = all.firstOrNull { it.id == current }?.name
            seams.forEach { s -> if (s.incoming != panel.incoming) store.setCutTransition(s.outgoing, s.incoming, current, seconds.toDouble().coerceAtLeast(.04), name) }
            store.mergeUndo(mark)
        }
    }) {
        if (current != 0) Box(Modifier.padding(horizontal = 16.dp)) {
            CutSlider(stringResource(R.string.ac_duration), seconds * 2f, .1f..(longest * 2f).coerceIn(.2f, 5f), "cut.transition.length", format = { "%.1fs".format(java.util.Locale.ROOT, it) },
                onStart = { store.beginGesture("duração da transição") }, onEnd = { store.endGesture(); show(seconds) }) { set(current, it / 2.0, all.firstOrNull { t -> t.id == current }?.name) }
        }
        CutSearch(query, stringResource(R.string.ac_search_transitions), "cut.transition.search") { query = it }
        CutTabs(transitionTabs.map { stringResource(it.second) }, tab, "cut.transition.tab") { tab = it }
        CutTransitionGrid(shown, current) { t ->
            store.pause()
            set(t.id, if (seconds > 0f && current != 0) seconds.toDouble() else t.seconds, t.name.ifBlank { null })
            if (t.id != 0) show(if (seconds > 0f) seconds else t.seconds.toFloat())
        }
    }
}
