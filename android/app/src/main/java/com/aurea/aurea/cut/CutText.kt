package com.aurea.aurea.cut

import android.graphics.Paint
import android.graphics.Typeface
import androidx.activity.compose.rememberLauncherForActivityResult
import androidx.activity.result.contract.ActivityResultContracts
import androidx.annotation.StringRes
import androidx.compose.foundation.Canvas
import androidx.compose.foundation.background
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.ColumnScope
import androidx.compose.foundation.layout.PaddingValues
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.width
import androidx.compose.foundation.horizontalScroll
import androidx.compose.foundation.rememberScrollState
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.heightIn
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.lazy.grid.GridCells
import androidx.compose.foundation.lazy.grid.LazyVerticalGrid
import androidx.compose.foundation.lazy.grid.items
import androidx.compose.foundation.lazy.grid.itemsIndexed
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.foundation.text.BasicTextField
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableFloatStateOf
import androidx.compose.runtime.mutableIntStateOf
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.produceState
import androidx.compose.runtime.remember
import androidx.compose.runtime.saveable.rememberSaveable
import androidx.compose.runtime.setValue
import androidx.compose.runtime.withFrameNanos
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.clip
import androidx.compose.ui.focus.FocusRequester
import androidx.compose.ui.focus.focusRequester
import androidx.compose.ui.graphics.SolidColor
import androidx.compose.ui.graphics.toArgb
import androidx.compose.ui.platform.LocalFocusManager
import androidx.compose.ui.platform.testTag
import androidx.compose.ui.res.stringResource
import androidx.compose.ui.semantics.contentDescription
import androidx.compose.ui.semantics.semantics
import androidx.compose.ui.text.TextRange
import androidx.compose.ui.text.font.FontFamily
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.text.input.TextFieldValue
import androidx.compose.ui.text.style.TextOverflow
import androidx.compose.ui.unit.dp
import com.aurea.aurea.R
import com.aurea.aurea.editor.fontFamilyOf
import com.aurea.aurea.editor.panels.normalizeSearch
import com.aurea.aurea.state.EditorStore
import com.aurea.aurea.ui.platform.platformCanvas
import com.aurea.aurea.ui.theme.AureaColors
import com.aurea.aurea.ui.theme.AureaType
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.withContext
import kotlin.math.roundToInt

// =============================================================================
//  AUREACUT · texto: escrever, fonte, estilo e animação no mesmo painel.
// =============================================================================

@Composable
internal fun CutTextPanel(store: EditorStore, state: CutState, panel: CutPanel.Text, done: () -> Unit) {
    val focus = LocalFocusManager.current
    CutPanelFrame(stringResource(R.string.ac_tool_text), "text", { focus.clearFocus(); done() }) {
        CutTabs(listOf(R.string.ac_text_write, R.string.ac_text_font, R.string.ac_tool_style, R.string.ac_tool_animation).map { stringResource(it) }, panel.tab, "cut.text.tab") {
            if (it != 0) { focus.clearFocus(); store.closeTextEdit() }
            state.open(CutPanel.Text(it))
        }
        when (panel.tab) {
            0 -> CutTextField(store)
            1 -> CutFonts(store)
            2 -> CutTextStyle(store)
            else -> CutTextMotion(store)
        }
    }
}

@Composable
private fun CutTextField(store: EditorStore) {
    val id = store.primary
    val hint = stringResource(R.string.ac_text_hint)
    val focus = remember { FocusRequester() }
    var value by remember(id) { mutableStateOf(TextFieldValue(store.textDetail?.content.orEmpty()).let { it.copy(selection = TextRange(0, it.text.length)) }) }
    // O detalhe do texto pode chegar depois do painel; e o desfazer troca o conteúdo por fora.
    val content = store.textDetail?.content
    LaunchedEffect(id, content) { if (content != null && content != value.text) value = TextFieldValue(content, TextRange(0, content.length)) }
    LaunchedEffect(id) { store.openTextEdit(selectAll = true); runCatching { focus.requestFocus() } }
    Box(Modifier.fillMaxWidth().padding(horizontal = 14.dp, vertical = 8.dp).heightIn(min = 48.dp, max = 76.dp).clip(RoundedCornerShape(12.dp)).background(AureaColors.Chip).padding(horizontal = 12.dp, vertical = 12.dp)) {
        if (value.text.isEmpty()) Text(hint, style = AureaType.of(15f, color = AureaColors.Subtle))
        BasicTextField(value, { next -> val changed = next.text != value.text; value = next; if (changed) store.typeText(next.text) }, textStyle = AureaType.of(15f), cursorBrush = SolidColor(AureaColors.Accent),
            modifier = Modifier.fillMaxWidth().focusRequester(focus).semantics { contentDescription = hint }.testTag("cut.text.field"))
    }
}

// --- Fonte -------------------------------------------------------------------------------

@Composable
private fun ColumnScope.CutFonts(store: EditorStore) {
    LaunchedEffect(Unit) { store.loadFonts() }
    var query by rememberSaveable { mutableStateOf("") }
    val pick = rememberLauncherForActivityResult(ActivityResultContracts.OpenMultipleDocuments()) { if (it.isNotEmpty()) store.importFonts(it) }
    val wanted = normalizeSearch(query.trim())
    // Uma linha por família, na face mais próxima do regular; as importadas primeiro.
    val families = remember(store.fonts, wanted) {
        store.fonts.groupBy { it.family }.values.map { faces -> faces.minBy { kotlin.math.abs(it.weight - 400) + if (it.italic) 1000 else 0 } }
            .filter { wanted.isEmpty() || normalizeSearch(it.family).contains(wanted) }.sortedWith(compareBy({ !it.imported }, { it.family.lowercase() }))
    }
    val current = store.textFont
    val faces = remember(store.fonts, current?.family) { store.fonts.filter { it.family == current?.family }.sortedWith(compareBy({ it.italic }, { it.weight })) }
    CutSearch(query, stringResource(R.string.ac_search_fonts), "cut.font.search") { query = it }
    if (faces.size > 1) CutChips(faces.map { it.style.ifBlank { it.weight.toString() } }, faces.indexOfFirst { it.path == current?.path && it.weight == current.weight && it.italic == current.italic }, "cut.font.face", Modifier.padding(horizontal = 14.dp)) { store.applyTextFont(faces[it]) }
    LazyVerticalGrid(GridCells.Adaptive(150.dp), Modifier.weight(1f).fillMaxWidth().testTag("cut.font.grid"), contentPadding = PaddingValues(12.dp), horizontalArrangement = Arrangement.spacedBy(8.dp), verticalArrangement = Arrangement.spacedBy(8.dp)) {
        item(key = "import") { CutButton(stringResource(R.string.ac_import_font), "cut.font.import", Modifier.fillMaxWidth(), strong = false, icon = CutIcon.Plus) { pick.launch(arrayOf("*/*")) } }
        item(key = "default") { CutFontCell(stringResource(R.string.ac_font_default), FontFamily.Default, current == null || current.family.isEmpty(), "cut.font.default") { store.applyTextFont(null) } }
        items(families, key = { it.family + it.path }) { font ->
            val face by produceState<FontFamily?>(null, font.path) { value = withContext(Dispatchers.IO) { fontFamilyOf(font.path) } }
            CutFontCell(font.family, face, font.family == current?.family, "cut.font.${font.family}") { store.applyTextFont(font) }
        }
    }
}

@Composable
private fun CutFontCell(name: String, face: FontFamily?, on: Boolean, tag: String, onClick: () -> Unit) {
    Box(Modifier.fillMaxWidth().heightIn(min = 44.dp).clip(RoundedCornerShape(10.dp)).background(if (on) AureaColors.AccentDim else AureaColors.Chip).testTag(tag)
        .cutChoice(on, onClick).padding(horizontal = 12.dp), contentAlignment = androidx.compose.ui.Alignment.CenterStart) {
        Text(name, style = AureaType.of(15f, color = if (on) AureaColors.Accent else AureaColors.Text).copy(fontFamily = face ?: FontFamily.Default), maxLines = 1, overflow = TextOverflow.Ellipsis)
    }
}

// --- Estilo ------------------------------------------------------------------------------

/** Preenchimento, contorno, fundo e sombra de cada estilo pronto (0xRRGGBB; −1 = sem). */
private class CutTextLook(@StringRes val name: Int, val fill: Int, val stroke: Int = -1, val box: Int = -1, val shadow: Int = -1)

private val textLooks = listOf(
    CutTextLook(R.string.ac_look_plain, 0xFFFFFF), CutTextLook(R.string.ac_look_outline, 0xFFFFFF, stroke = 0x000000), CutTextLook(R.string.ac_look_dark, 0x111111, stroke = 0xFFFFFF),
    CutTextLook(R.string.ac_look_label, 0xFFFFFF, box = 0x000000), CutTextLook(R.string.ac_look_paper, 0x111111, box = 0xFFFFFF), CutTextLook(R.string.ac_look_yellow, 0xFFD60A, stroke = 0x000000),
    CutTextLook(R.string.ac_look_red, 0xFFFFFF, box = 0xE5252A), CutTextLook(R.string.ac_look_neon, 0x7CFFF2, shadow = 0x00C2FF), CutTextLook(R.string.ac_look_pink, 0xFFFFFF, stroke = 0xFF3D7F, shadow = 0xFF3D7F),
    CutTextLook(R.string.ac_look_shadow, 0xFFFFFF, shadow = 0x000000),
)

private fun rgb(hex: Int) = floatArrayOf((hex shr 16 and 255) / 255f, (hex shr 8 and 255) / 255f, (hex and 255) / 255f)

/** Cada estilo aparece como ele fica, em "Aa". */
@Composable
private fun CutLookRow(onPick: (CutTextLook) -> Unit) {
    val paint = remember { Paint(Paint.ANTI_ALIAS_FLAG).apply { typeface = Typeface.DEFAULT_BOLD; textAlign = Paint.Align.CENTER; strokeJoin = Paint.Join.ROUND } }
    Row(Modifier.fillMaxWidth().horizontalScroll(rememberScrollState()).padding(vertical = 8.dp), horizontalArrangement = Arrangement.spacedBy(8.dp)) {
        textLooks.forEachIndexed { i, look ->
            CutTile(stringResource(look.name), false, "cut.text.look.$i", Modifier.width(66.dp), onClick = { onPick(look) }) {
                Canvas(Modifier.fillMaxSize()) {
                    fun ink(hex: Int) = 0xFF000000.toInt() or hex
                    val em = size.height * .46f
                    paint.textSize = em
                    val x = size.width / 2; val y = size.height / 2 - (paint.ascent() + paint.descent()) / 2
                    if (look.box >= 0) drawRoundRect(androidx.compose.ui.graphics.Color(ink(look.box)), androidx.compose.ui.geometry.Offset(x - em * .95f, size.height / 2 - em * .75f),
                        androidx.compose.ui.geometry.Size(em * 1.9f, em * 1.5f), androidx.compose.ui.geometry.CornerRadius(em * .2f))
                    platformCanvas.let {
                        if (look.shadow >= 0) paint.setShadowLayer(em * .25f, 0f, if (look.shadow == 0) em * .08f else 0f, ink(look.shadow))
                        if (look.stroke >= 0) {
                            paint.style = Paint.Style.STROKE; paint.strokeWidth = em * .18f; paint.color = ink(look.stroke)
                            it.drawText("Aa", x, y, paint)
                            paint.clearShadowLayer()
                        }
                        paint.style = Paint.Style.FILL; paint.color = ink(look.fill)
                        it.drawText("Aa", x, y, paint)
                        paint.clearShadowLayer()
                    }
                }
            }
        }
    }
}

@Composable
private fun ColumnScope.CutTextStyle(store: EditorStore) {
    val text = store.textDetail
    val style = store.textStyle
    if (text == null) { CutEmpty(stringResource(R.string.ac_text_none)); return }
    val big = store.project.height.coerceAtLeast(1) * .35f
    fun group(name: String, run: () -> Unit) { store.beginGesture(name); run(); store.endGesture() }
    CutPanelBody {
        CutLookRow { look ->
            group("estilo do texto") {
                rgb(look.fill).let { store.setTextColor(it[0], it[1], it[2], 1f) }
                if (look.stroke >= 0) { rgb(look.stroke).let { store.setTextStrokeColor(it[0], it[1], it[2], 1f) }; store.setTextStrokeWidth(text.size * .09f) } else store.setTextStrokeWidth(0f)
                val v = HashMap<Int, Float>()
                v[3] = if (look.box >= 0) 1f else 0f
                if (look.box >= 0) { rgb(look.box).forEachIndexed { k, c -> v[4 + k] = c }; v[7] = 1f; v[8] = text.size * .28f; v[9] = text.size * .18f }
                v[10] = if (look.shadow >= 0) 1f else 0f
                if (look.shadow >= 0) { rgb(look.shadow).forEachIndexed { k, c -> v[11 + k] = c }; v[14] = .9f; v[15] = 0f; v[16] = if (look.shadow == 0) text.size * .06f else 0f; v[17] = text.size * .22f }
                store.setTextStyleValues(v)
            }
        }
        CutSlider(stringResource(R.string.ac_size), text.size, 8f..big, "cut.text.size", typed = 1f..2000f, onStart = { store.beginGesture("tamanho") }, onEnd = { store.endGesture() }) { store.setTextSize(it) }
        CutColorRow(stringResource(R.string.ac_color), text.color, "cut.text.color") { store.setTextColor(it[0], it[1], it[2], it[3]) }
        CutChips(listOf(R.string.ac_align_left, R.string.ac_align_center, R.string.ac_align_right).map { stringResource(it) }, text.alignment, "cut.text.align") { store.setTextAlignment(it) }
        CutSection(stringResource(R.string.ac_outline))
        CutColorRow(stringResource(R.string.ac_color), text.strokeColor.copyOf().also { if (text.strokeWidth <= 0f) it[3] = 0f }, "cut.text.stroke", allowNone = true) {
            group("contorno") { if (it[3] <= 0f) store.setTextStrokeWidth(0f) else { store.setTextStrokeColor(it[0], it[1], it[2], 1f); if (text.strokeWidth <= 0f) store.setTextStrokeWidth(text.size * .08f) } }
        }
        if (text.strokeWidth > 0f) CutSlider(stringResource(R.string.ac_thickness), text.strokeWidth, 0f..(text.size * .4f).coerceAtLeast(4f), "cut.text.strokeWidth", format = { "%.1f".format(java.util.Locale.ROOT, it) }, onStart = { store.beginGesture("contorno") }, onEnd = { store.endGesture() }) { store.setTextStrokeWidth(it) }
        if (style != null && style.size > 19) {
            fun slide(@StringRes label: Int, i: Int, range: ClosedFloatingPointRange<Float>, origin: Float = range.start): @Composable () -> Unit = {
                CutSlider(stringResource(label), style[i], range, "cut.text.style.$i", origin = origin, format = { if (i == 18) "%.2f".format(java.util.Locale.ROOT, it) else it.roundToInt().toString() }, onStart = { store.beginGesture("estilo") }, onEnd = { store.endGesture() }) { store.setTextStyleValue(i, it) }
            }
            CutSwitchRow(stringResource(R.string.ac_text_box), style[3] > .5f, "cut.text.box") { store.setTextStyleValue(3, if (it) 1f else 0f) }
            if (style[3] > .5f) {
                CutColorRow(stringResource(R.string.ac_color), style.copyOfRange(4, 8), "cut.text.boxColor") { store.setTextStyleValues(mapOf(4 to it[0], 5 to it[1], 6 to it[2], 7 to 1f)) }
                slide(R.string.ac_margin, 8, 0f..text.size.coerceAtLeast(10f))(); slide(R.string.ac_radius, 9, 0f..text.size.coerceAtLeast(10f))()
            }
            CutSwitchRow(stringResource(R.string.ac_shadow), style[10] > .5f, "cut.text.shadow") { on ->
                // A sombra liga já visível, mesmo num texto que nunca teve uma.
                store.setTextStyleValues(if (on && style[14] <= .01f || on && style[17] == 0f && style[15] == 0f && style[16] == 0f) mapOf(10 to 1f, 14 to .8f, 16 to text.size * .06f, 17 to text.size * .15f) else mapOf(10 to if (on) 1f else 0f))
            }
            if (style[10] > .5f) {
                CutColorRow(stringResource(R.string.ac_color), style.copyOfRange(11, 15), "cut.text.shadowColor") { store.setTextStyleValues(mapOf(11 to it[0], 12 to it[1], 13 to it[2])) }
                slide(R.string.ac_position_x, 15, -text.size..text.size, 0f)(); slide(R.string.ac_position_y, 16, -text.size..text.size, 0f)(); slide(R.string.ac_blur, 17, 0f..text.size.coerceAtLeast(10f))()
            }
            CutSection(stringResource(R.string.ac_spacing))
            slide(R.string.ac_line_spacing, 18, .5f..3f, 1f)(); slide(R.string.ac_letter_spacing, 19, -300f..1000f, 0f)()
        }
    }
}

// --- Animação -------------------------------------------------------------------------------

/** Na ordem do catálogo do motor (text_motion_catalog). */
private val motionTitles = intArrayOf(
    R.string.tm_fly_top_in, R.string.tm_fly_bottom_in, R.string.tm_fly_left_in, R.string.tm_fly_right_in, R.string.tm_bounce_in,
    R.string.tm_fly_top_out, R.string.tm_fly_bottom_out, R.string.tm_fly_left_out, R.string.tm_fly_right_out, R.string.tm_bounce_out,
    R.string.tm_fade_fall, R.string.tm_spin_in, R.string.tm_far_in, R.string.tm_letter_rain, R.string.tm_scatter_in, R.string.tm_jitter,
    R.string.tm_yoyo, R.string.tm_far_out, R.string.tm_spring_in,
    R.string.tm_type_plain, R.string.tm_type_bar, R.string.tm_type_underscore, R.string.tm_type_block, R.string.tm_type_pop, R.string.tm_type_random,
    R.string.tm_type_blanks, R.string.tm_cipher, R.string.tm_type_words, R.string.tm_type_hop, R.string.tm_fade_middle, R.string.tm_random_code,
    R.string.tm_fade_in, R.string.tm_random_in, R.string.tm_random_out, R.string.tm_erase_end, R.string.tm_erase_start, R.string.tm_fade_out, R.string.tm_erase_random,
    R.string.tm_flicker_sequence, R.string.tm_flicker_in, R.string.tm_flicker, R.string.tm_color_flow, R.string.tm_flicker_out,
    R.string.tm_grow, R.string.tm_grow_sequence, R.string.tm_grow_fade, R.string.tm_grow_random, R.string.tm_grow_spin, R.string.tm_shrink,
    R.string.tm_shrink_sequence, R.string.tm_shrink_fade, R.string.tm_shrink_random, R.string.tm_bulge, R.string.tm_fall_open,
    R.string.tm_squeeze, R.string.tm_squeeze_fade, R.string.tm_unfold, R.string.tm_unfold_fade,
    R.string.tm_free_motion, R.string.tm_free_spacing, R.string.tm_free_character, R.string.tm_free_all,
)
private val motionGroups = intArrayOf(R.string.ac_all, R.string.tm_cat_fly, R.string.tm_cat_type, R.string.tm_cat_flicker, R.string.tm_cat_stretch, R.string.tm_cat_spacing)
private const val MOTION_ROW = 37
private const val MOTION_ID = 13

@Composable
private fun ColumnScope.CutTextMotion(store: EditorStore) {
    val catalog = remember(store) { store.textMotionCatalog() }
    var group by rememberSaveable { mutableIntStateOf(0) }
    val applied = store.textAnimators.indices.associateBy { store.textAnimatorFields(it)?.getOrNull(MOTION_ID)?.toInt() ?: 0 }.filterKeys { it > 0 }
    // As "livres" precisam de ajuste fino e ficam com a Composição.
    val shown = remember(catalog, group) { (0 until minOf(catalog.size / MOTION_ROW, motionTitles.size)).filter { val c = catalog[it * MOTION_ROW].toInt(); c < 5 && (group == 0 || c == group - 1) } }
    var clock by remember { mutableFloatStateOf(.55f) }
    LaunchedEffect(Unit) {
        if (!android.animation.ValueAnimator.areAnimatorsEnabled()) return@LaunchedEffect
        var from = 0L
        while (true) withFrameNanos { now -> if (from == 0L) from = now; clock = (((now - from) / 1_000_000L) % 2000L / 1500f).coerceAtMost(1f) }
    }
    CutTabs(motionGroups.map { stringResource(it) }, group, "cut.motion.group") { group = it }
    LazyVerticalGrid(GridCells.Adaptive(84.dp), Modifier.weight(1f).fillMaxWidth().testTag("cut.motion.grid"), contentPadding = PaddingValues(12.dp), horizontalArrangement = Arrangement.spacedBy(8.dp), verticalArrangement = Arrangement.spacedBy(4.dp)) {
        item(key = -1) {
            CutTile(stringResource(R.string.ac_none), applied.isEmpty(), "cut.motion.none", onClick = {
                val mark = store.mergeUndo()
                applied.values.sortedDescending().forEach { store.removeTextAnimator(it) }
                store.mergeUndo(mark)
            }) { CutGlyph(CutIcon.Close, AureaColors.Muted, 22.dp) }
        }
        itemsIndexed(shown, key = { _, m -> m }) { _, m ->
            val id = m + 1
            CutTile(stringResource(motionTitles[m]), id in applied, "cut.motion.$id", onClick = {
                val at = applied[id]
                if (at != null) store.removeTextAnimator(at)
                else if (store.applyTextMotion(id, applied.values.firstOrNull() ?: -1) >= 0) store.detail?.let { store.seek(it.startFrame); store.play() }
            }) { CutMotionLetters(store, id) { clock } }
        }
    }
}

/** As letras onde o motor as põe em cada instante da animação. */
@Composable
private fun CutMotionLetters(store: EditorStore, motion: Int, clock: () -> Float) {
    val sample = remember { FloatArray(72) }
    val paint = remember { Paint(Paint.ANTI_ALIAS_FLAG).apply { typeface = Typeface.DEFAULT_BOLD; textAlign = Paint.Align.CENTER } }
    Canvas(Modifier.fillMaxSize().padding(horizontal = 6.dp)) {
        if (!store.textMotionSample(motion, clock(), sample)) return@Canvas
        val em = size.width / 4.6f
        paint.textSize = em
        val drop = -(paint.ascent() + paint.descent()) / 2f
        platformCanvas.let { canvas ->
            for (i in 0 until 6) {
                val o = i * 12
                val alpha = sample[o + 5]
                val code = sample[o + 11].toInt()
                if (!(alpha > .01f) || !Character.isValidCodePoint(code)) continue
                val mix = sample[o + 10].coerceIn(0f, 1f)
                val ink = androidx.compose.ui.graphics.lerp(AureaColors.Text, cutColor(floatArrayOf(sample[o + 7], sample[o + 8], sample[o + 9])), mix)
                paint.color = ink.copy(alpha = alpha.coerceIn(0f, 1f)).toArgb()
                with(canvas) {
                    save()
                    translate(size.width / 2 + (i - 2.5f) * em * .72f + sample[o] * em, size.height / 2 + sample[o + 1] * em)
                    rotate(sample[o + 4]); scale(sample[o + 2], sample[o + 3])
                    drawText(String(Character.toChars(code)), 0f, drop, paint)
                    restore()
                }
            }
        }
    }
}
