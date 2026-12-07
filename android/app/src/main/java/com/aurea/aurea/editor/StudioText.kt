package com.aurea.aurea.editor

import android.animation.ValueAnimator
import android.graphics.Paint
import android.graphics.Typeface
import android.net.Uri
import androidx.activity.compose.BackHandler
import androidx.activity.compose.rememberLauncherForActivityResult
import androidx.activity.result.contract.ActivityResultContracts
import androidx.compose.foundation.Canvas
import androidx.compose.foundation.background
import androidx.compose.foundation.border
import androidx.compose.foundation.horizontalScroll
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.PaddingValues
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.Spacer
import androidx.compose.foundation.layout.aspectRatio
import androidx.compose.foundation.layout.fillMaxHeight
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.height
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.size
import androidx.compose.foundation.layout.width
import androidx.compose.foundation.lazy.grid.GridCells
import androidx.compose.foundation.lazy.grid.LazyVerticalGrid
import androidx.compose.foundation.lazy.grid.items
import androidx.compose.foundation.rememberScrollState
import androidx.compose.foundation.shape.CircleShape
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.foundation.verticalScroll
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.runtime.CompositionLocalProvider
import androidx.compose.runtime.DisposableEffect
import androidx.compose.runtime.FloatState
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableFloatStateOf
import androidx.compose.runtime.mutableIntStateOf
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.saveable.rememberSaveable
import androidx.compose.runtime.setValue
import androidx.compose.runtime.withFrameNanos
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.alpha
import androidx.compose.ui.draw.clip
import androidx.compose.ui.graphics.Brush
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.graphics.drawscope.drawIntoCanvas
import androidx.compose.ui.graphics.lerp
import androidx.compose.ui.graphics.nativeCanvas
import androidx.compose.ui.graphics.toArgb
import androidx.compose.ui.platform.testTag
import androidx.compose.ui.res.stringResource
import androidx.compose.ui.semantics.Role
import androidx.compose.ui.semantics.contentDescription
import androidx.compose.ui.semantics.selected
import androidx.compose.ui.semantics.semantics
import androidx.compose.ui.text.font.FontFamily
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.text.style.TextAlign
import androidx.compose.ui.text.style.TextOverflow
import androidx.compose.ui.unit.dp
import com.aurea.aurea.R
import com.aurea.aurea.editor.panels.AnimChip
import com.aurea.aurea.editor.panels.ChipRow
import com.aurea.aurea.editor.panels.ColorRequest
import com.aurea.aurea.editor.panels.EditorPanel
import com.aurea.aurea.editor.panels.HumanRow
import com.aurea.aurea.editor.panels.PanelEnv
import com.aurea.aurea.editor.panels.ToggleLine
import com.aurea.aurea.editor.panels.curveStart
import com.aurea.aurea.editor.panels.previewFamily
import com.aurea.aurea.editor.panels.primaryKeys
import com.aurea.aurea.engine.TrackKey
import com.aurea.aurea.engine.TrackProperty
import com.aurea.aurea.state.EditorStore
import com.aurea.aurea.ui.ds.AnchoredMenu
import com.aurea.aurea.ui.ds.KeyframeDiamondIcon
import com.aurea.aurea.ui.ds.KeyframeLook
import com.aurea.aurea.ui.ds.LocalToggleOffTrack
import com.aurea.aurea.ui.ds.MenuEntry
import com.aurea.aurea.ui.ds.swatchColor
import com.aurea.aurea.ui.theme.AureaColors
import com.aurea.aurea.ui.theme.AureaType
import com.aurea.aurea.ui.theme.tocavel
import kotlin.math.abs

// =============================================================================
//  TEXTO NO ESTÚDIO (1.1.5): Fonte, Estilo, Tipografia e Animação. As animações
//  são dados do motor (text/TextMotion.hpp); a miniatura pergunta ao motor onde
//  cada letra está, então mostra o mesmo movimento que vai para o vídeo.
// =============================================================================

/** Chaves das trilhas e campos do animador (TextMotion.hpp / textAnimatorFields). */
private const val MOTION_PROGRESS = 512
private const val MOTION_PARAM = 513
private const val FIELD_MOTION = 13
private const val FIELD_BASED_ON = 18
private const val FIELD_RANDOM = 22
private const val FIELD_SEED = 23
private const val CATALOG_ROW = 37

/** Na ordem do catálogo do motor. */
private val TextMotionNames = intArrayOf(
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
private val MotionCategories = intArrayOf(R.string.tm_cat_fly, R.string.tm_cat_type, R.string.tm_cat_flicker, R.string.tm_cat_stretch, R.string.tm_cat_spacing, R.string.tm_cat_advanced)

/** MotionLabel do motor: nome e unidade. */
private val MotionLabels = arrayOf(
    0 to "", R.string.tm_distance to "%", R.string.tm_rotation to "°", R.string.tm_scale to "%", R.string.tm_together to "%", R.string.tm_blur to "%",
    R.string.tm_strength to "%", R.string.tm_spacing to "%", R.string.tm_position_x to "%", R.string.tm_position_y to "%", R.string.tm_opacity to "%",
    R.string.tm_hue to "°", R.string.tm_character to "", R.string.tm_bounce to "%",
)

private class TextMotionParam(val label: Int, val min: Float, val max: Float, val default: Float)
private class TextMotionInfo(val id: Int, val category: Int, val params: List<TextMotionParam>)

private fun readTextMotions(v: FloatArray): List<TextMotionInfo> = List(minOf(v.size / CATALOG_ROW, TextMotionNames.size)) { m ->
    val at = m * CATALOG_ROW
    TextMotionInfo(m + 1, v[at].toInt(), List(8) { p -> TextMotionParam(v[at + 5 + p * 4].toInt(), v[at + 6 + p * 4], v[at + 7 + p * 4], v[at + 8 + p * 4]) })
}

/** A animação pronta que o animador usa (0 = um animador comum). */
internal fun textMotionOf(store: EditorStore, index: Int): Int =
    store.textAnimatorFields(index)?.getOrNull(FIELD_MOTION)?.toInt()?.takeIf { it in 1..TextMotionNames.size } ?: 0

@Composable
internal fun textAnimatorName(store: EditorStore, index: Int): String {
    val motion = textMotionOf(store, index)
    return if (motion > 0) stringResource(TextMotionNames[motion - 1]) else stringResource(R.string.edt_animation_n, index + 1)
}

/** Editar texto na Edição. O texto 3D só tem a aba Animação. */
@Composable
internal fun StudioTextPanel(env: PanelEnv) {
    val store = env.store
    val plain = store.textDetail != null && store.text3d == null
    val tab = if (plain) StudioRequests.textTab.coerceIn(0, 3) else 3
    val keyboard = stringResource(R.string.studio_text_keyboard)
    var gallery by remember(store.primary) { mutableStateOf(false) }
    Box(Modifier.fillMaxSize().testTag("studio.text")) {
        Column(Modifier.fillMaxSize()) {
            if (plain) Row(Modifier.fillMaxWidth().background(AureaColors.EditorBar), verticalAlignment = Alignment.CenterVertically) {
                Box(Modifier.weight(1f)) {
                    StudioTabs(listOf(R.string.studio_text_font, R.string.panel_estilo, R.string.studio_text_type, R.string.studio_text_animation).map { stringResource(it) },
                        tab, "studio.text.tab") { StudioRequests.textTab = it }
                }
                Box(Modifier.size(48.dp, 40.dp).testTag("studio.text.keyboard").semantics { contentDescription = keyboard }
                    .tocavel { if (store.playing) store.pause(); store.openTextEdit() }, contentAlignment = Alignment.Center) {
                    EditToolIcon(EditIcon.Keyboard, AureaColors.Text, 21.dp)
                }
            }
            if (plain && tab < 3) com.aurea.aurea.editor.panels.CaptionPanelLink(env)
            Box(Modifier.fillMaxWidth().weight(1f)) {
                when (tab) {
                    0 -> StudioFonts(env)
                    1 -> StudioTextStyle(env)
                    2 -> StudioTypography(env)
                    else -> StudioTextMotions(env) { gallery = true }
                }
            }
        }
        if (gallery && tab == 3) StudioMotionGallery(env) { gallery = false }
    }
}

// -----------------------------------------------------------------------------
// Fonte, Estilo e Tipografia
// -----------------------------------------------------------------------------

@Composable
private fun StudioFonts(env: PanelEnv) {
    val store = env.store
    LaunchedEffect(Unit) { store.loadFonts() }
    val fonts = store.fonts
    val current = store.textFont?.family.orEmpty()
    val families = remember(fonts) {
        fonts.groupBy { it.family }.toSortedMap(String.CASE_INSENSITIVE_ORDER)
            .map { (_, list) -> list.minByOrNull { abs(it.weight - 400) + if (it.italic) 1000 else 0 } ?: list.first() }
            .sortedByDescending { it.imported }
    }
    val pick = rememberLauncherForActivityResult(ActivityResultContracts.OpenMultipleDocuments()) { uris: List<Uri> -> store.importFonts(uris) }
    val styles = fonts.filter { it.family == current }
    Column(Modifier.fillMaxSize()) {
        // Peso e itálico da família escolhida.
        if (styles.size > 1) Row(Modifier.fillMaxWidth().horizontalScroll(rememberScrollState()).padding(horizontal = 10.dp, vertical = 6.dp), horizontalArrangement = Arrangement.spacedBy(6.dp)) {
            styles.forEach { st ->
                val on = st.weight == store.textFont?.weight && st.italic == store.textFont?.italic
                Text(st.style.ifEmpty { "${st.weight}" }, maxLines = 1, style = AureaType.of(12f, color = if (on) AureaColors.Accent else AureaColors.Text).copy(fontFamily = previewFamily(st.path)),
                    modifier = Modifier.clip(RoundedCornerShape(8.dp)).background(if (on) AureaColors.AccentDim else AureaColors.Chip).semantics { selected = on }
                        .tocavel { store.applyTextFont(st) }.padding(horizontal = 10.dp, vertical = 8.dp))
            }
        }
        LazyVerticalGrid(GridCells.Fixed(3), Modifier.fillMaxWidth().weight(1f).testTag("studio.text.fonts"), contentPadding = PaddingValues(10.dp),
            horizontalArrangement = Arrangement.spacedBy(8.dp), verticalArrangement = Arrangement.spacedBy(8.dp)) {
            item {
                FontTile(stringResource(R.string.panel_importar), null, false, "import", EditIcon.Plus) {
                    pick.launch(arrayOf("font/ttf", "font/otf", "font/collection", "application/x-font-ttf", "application/octet-stream", "*/*"))
                }
            }
            item { FontTile(stringResource(R.string.panel_padrao_aparelho), null, current.isEmpty(), "default") { store.applyTextFont(null) } }
            items(families, key = { it.family }) { font ->
                FontTile(font.family, remember(font.path) { previewFamily(font.path) }, font.family == current, font.family) { store.applyTextFont(font) }
            }
        }
    }
}

@Composable
private fun FontTile(name: String, family: FontFamily?, on: Boolean, tag: String, icon: EditIcon? = null, onClick: () -> Unit) {
    val shape = RoundedCornerShape(10.dp)
    val color = if (on) AureaColors.Accent else AureaColors.Text
    Row(
        Modifier.fillMaxWidth().height(46.dp).clip(shape).background(AureaColors.Chip).border(1.5.dp, if (on) AureaColors.Accent else Color.Transparent, shape)
            .testTag("studio.font.$tag").semantics { selected = on }.tocavel(onClick = onClick).padding(horizontal = 6.dp),
        horizontalArrangement = Arrangement.Center, verticalAlignment = Alignment.CenterVertically,
    ) {
        if (icon != null) { EditToolIcon(icon, AureaColors.Text, 15.dp); Spacer(Modifier.width(5.dp)) }
        Text(name, maxLines = 1, overflow = TextOverflow.Ellipsis,
            style = if (family != null) AureaType.of(14f, color = color).copy(fontFamily = family, fontWeight = FontWeight.Normal) else AureaType.of(13f, color = color))
    }
}

private val TextSwatches = longArrayOf(0xFFFFFFFF, 0xFF000000, 0xFF8E8E93, 0xFFFF3B30, 0xFFFF9500, 0xFFFFD60A, 0xFF34C759, 0xFF00C7BE, 0xFF0A84FF, 0xFF5E5CE6, 0xFFBF5AF2, 0xFFFF2D87)

@Composable
private fun StudioSwatches(env: PanelEnv, label: String, color: FloatArray, tag: String, onColor: (Float, Float, Float, Float) -> Unit) {
    val more = stringResource(R.string.studio_text_more_colors)
    Text(label, style = AureaType.of(12f, color = AureaColors.Muted), modifier = Modifier.padding(top = 8.dp, bottom = 6.dp))
    Row(Modifier.fillMaxWidth().horizontalScroll(rememberScrollState()), horizontalArrangement = Arrangement.spacedBy(8.dp), verticalAlignment = Alignment.CenterVertically) {
        Box(Modifier.size(34.dp).clip(CircleShape).background(Brush.sweepGradient(listOf(Color.Red, Color.Yellow, Color.Green, Color.Cyan, Color.Blue, Color.Magenta, Color.Red)))
            .border(2.dp, AureaColors.Text, CircleShape).testTag("$tag.more").semantics { contentDescription = "$label: $more" }
            .tocavel { env.openColor(ColorRequest(color.copyOf(), onChange = onColor, onDone = {})) })
        TextSwatches.forEach { argb ->
            val c = Color(argb)
            val on = abs(c.red - color[0]) + abs(c.green - color[1]) + abs(c.blue - color[2]) < 0.02f
            Box(Modifier.size(34.dp).clip(CircleShape).background(c).border(if (on) 3.dp else 1.dp, if (on) AureaColors.Accent else AureaColors.Muted, CircleShape)
                .semantics { contentDescription = "$label #%06X".format(argb and 0xFFFFFF); selected = on }
                .tocavel { onColor(c.red, c.green, c.blue, if (color[3] < 0.02f) 1f else color[3]) })
        }
    }
}

@Composable
private fun StudioTextStyle(env: PanelEnv) {
    val store = env.store
    val d = store.textDetail ?: return
    Column(Modifier.fillMaxSize().verticalScroll(rememberScrollState()).padding(horizontal = 10.dp, vertical = 6.dp).testTag("studio.text.style")) {
        HumanRow(env, stringResource(R.string.studio_text_size), d.size, 0.5f, 1f, 2000f, "", 0, null,
            onStart = { store.beginGesture("tamanho do texto") }, onValue = { store.setTextSize(it) }, onEnd = { store.endGesture() }, onCommit = { store.setTextSize(it) }, keyTag = "studio.text.size")
        StudioSwatches(env, stringResource(R.string.studio_text_fill), d.color, "studio.text.fill") { r, g, b, a -> store.setTextColor(r, g, b, a) }
        HumanRow(env, stringResource(R.string.studio_text_stroke), d.strokeWidth, 0.1f, 0f, 200f, "", 1, 0f,
            onStart = { store.beginGesture("contorno do texto") }, onValue = { store.setTextStrokeWidth(it) }, onEnd = { store.endGesture() }, onCommit = { store.setTextStrokeWidth(it) }, keyTag = "studio.text.stroke")
        StudioSwatches(env, stringResource(R.string.studio_text_stroke_color), d.strokeColor, "studio.text.strokeColor") { r, g, b, a -> store.setTextStrokeColor(r, g, b, a) }
        Spacer(Modifier.height(16.dp))
    }
}

@Composable
private fun StudioTypography(env: PanelEnv) {
    val store = env.store
    val d = store.textDetail ?: return
    val style = store.textStyle
    Column(Modifier.fillMaxSize().verticalScroll(rememberScrollState()).padding(horizontal = 10.dp, vertical = 6.dp).testTag("studio.text.type")) {
        if (style != null && style.size > 19) {
            // 18: entre linhas (×), 19: entre letras (‰ do corpo).
            val letters = { v: Float -> store.setTextStyleValue(19, v) }
            val lines = { v: Float -> store.setTextStyleValue(18, v / 100f) }
            HumanRow(env, stringResource(R.string.studio_text_letters), style[19], 1f, -500f, 2000f, "", 0, 0f,
                onStart = { store.beginGesture("entre letras") }, onValue = letters, onEnd = { store.endGesture() }, onCommit = letters, keyTag = "studio.text.letters")
            HumanRow(env, stringResource(R.string.studio_text_lines), style[18] * 100f, 0.5f, 10f, 500f, "%", 0, null,
                onStart = { store.beginGesture("entre linhas") }, onValue = lines, onEnd = { store.endGesture() }, onCommit = lines, keyTag = "studio.text.lines")
        }
        ChipRow(stringResource(R.string.panel_alinhamento), listOf(R.string.panel_esquerda, R.string.panel_centro, R.string.panel_direita).map { stringResource(it) }, d.alignment) { store.setTextAlignment(it) }
        Row(Modifier.fillMaxWidth().padding(top = 10.dp).height(46.dp).clip(RoundedCornerShape(10.dp)).background(AureaColors.Chip).testTag("studio.text.layout")
            .tocavel { env.onOpenPanel(EditorPanel.TextLayout) }.padding(horizontal = 12.dp), verticalAlignment = Alignment.CenterVertically) {
            Text(stringResource(R.string.fn_text_layout), style = AureaType.of(13f), modifier = Modifier.weight(1f))
            EditToolIcon(EditIcon.ChevronEnd, AureaColors.Muted, 16.dp)
        }
    }
}

// -----------------------------------------------------------------------------
// Animação: o que está aplicado
// -----------------------------------------------------------------------------

@Composable
private fun StudioTextMotions(env: PanelEnv, onAdd: () -> Unit) {
    val store = env.store
    val list = store.textAnimators
    val catalog = remember(store) { readTextMotions(store.textMotionCatalog()) }
    val add = stringResource(R.string.studio_text_motion_add)
    val copied = stringResource(R.string.studio_text_motion_copied)
    Box(Modifier.fillMaxSize().testTag("studio.text.motions")) {
        if (list.isEmpty()) Column(Modifier.align(Alignment.Center).tocavel(shrink = 1f, onClick = onAdd).padding(16.dp), horizontalAlignment = Alignment.CenterHorizontally) {
            EditToolIcon(EditIcon.TextMotion, AureaColors.Muted, 46.dp)
            Text(stringResource(R.string.studio_text_motion_empty), style = AureaType.of(13f, color = AureaColors.Muted), textAlign = TextAlign.Center, modifier = Modifier.padding(top = 10.dp))
        } else Column(Modifier.fillMaxSize().verticalScroll(rememberScrollState()).padding(start = 8.dp, end = 8.dp, top = 8.dp, bottom = 68.dp), verticalArrangement = Arrangement.spacedBy(8.dp)) {
            list.forEachIndexed { index, v ->
                androidx.compose.runtime.key(store.primary, index) { MotionCard(env, catalog, index, v[0] > 0.5f) }
            }
        }
        val canCopy = list.indices.any { textMotionOf(store, it) > 0 }
        val canPaste = store.textMotionClipboard
        if (canCopy || canPaste) Row(Modifier.align(Alignment.BottomStart).padding(12.dp).height(44.dp).clip(RoundedCornerShape(22.dp)).background(AureaColors.Chip)) {
            PillButton(EditIcon.Duplicate, stringResource(R.string.studio_text_motion_copy), canCopy, "studio.text.copy") { if (store.copyTextMotions() > 0) store.showToast(copied) }
            PillButton(EditIcon.Paste, stringResource(R.string.studio_text_motion_paste), canPaste, "studio.text.paste") { store.pasteTextMotions() }
        }
        Box(Modifier.align(Alignment.BottomEnd).padding(12.dp).size(48.dp).clip(CircleShape).background(AureaColors.Accent).testTag("studio.text.add")
            .semantics { contentDescription = add }.tocavel(onClick = onAdd), contentAlignment = Alignment.Center) { EditToolIcon(EditIcon.Plus, AureaColors.OnAccent, 24.dp) }
    }
}

@Composable
private fun PillButton(icon: EditIcon, label: String, enabled: Boolean, tag: String, onClick: () -> Unit) {
    Box(Modifier.size(50.dp, 44.dp).testTag(tag).semantics { contentDescription = label }.tocavel(enabled = enabled, onClick = onClick), contentAlignment = Alignment.Center) {
        EditToolIcon(icon, if (enabled) AureaColors.Text else AureaColors.Disabled, 20.dp)
    }
}

private fun TrackKey.ofAnimator(index: Int) = property == TrackProperty.TEXT_ANIM_PARAM && effectIndex == index

/** A trilha que a curva e o losango do cartão controlam: a linha escolhida, ou o Progresso. */
private fun motionFocus(store: EditorStore, index: Int): TrackKey =
    store.timelineFocus?.singleOrNull()?.takeIf { it.ofAnimator(index) } ?: TrackKey(TrackProperty.TEXT_ANIM_PARAM, index, MOTION_PROGRESS)

@Composable
private fun MotionCard(env: PanelEnv, catalog: List<TextMotionInfo>, index: Int, enabled: Boolean) {
    val store = env.store
    val motion = textMotionOf(store, index)
    val info = catalog.getOrNull(motion - 1)
    val open = info != null && StudioRequests.textMotion == index
    var menu by remember { mutableStateOf(false) }
    val name = textAnimatorName(store, index)
    val copied = stringResource(R.string.studio_text_motion_copied)
    DisposableEffect(store, store.primary, index, open) {
        if (open) store.timelineFocus = listOf(TrackKey(TrackProperty.TEXT_ANIM_PARAM, index, MOTION_PROGRESS))
        onDispose { if (open && store.timelineFocus?.singleOrNull()?.ofAnimator(index) == true) store.timelineFocus = null }
    }
    Column(Modifier.fillMaxWidth().clip(RoundedCornerShape(12.dp)).background(AureaColors.SurfaceHigh).testTag("studio.motion.$index")) {
        Row(Modifier.fillMaxWidth().height(50.dp).padding(start = 6.dp), verticalAlignment = Alignment.CenterVertically) {
            Row(Modifier.weight(1f).fillMaxHeight().testTag("studio.motion.$index.open").semantics { selected = open }.tocavel(shrink = 1f) {
                if (info == null) env.onOpenPanel(EditorPanel.Animation) else StudioRequests.textMotion = if (open) -1 else index
            }, verticalAlignment = Alignment.CenterVertically) {
                EditToolIcon(if (open) EditIcon.ChevronDown else EditIcon.ChevronEnd, AureaColors.Muted, 16.dp)
                Spacer(Modifier.width(6.dp))
                if (info != null) MotionThumb(store, motion, null, Modifier.size(54.dp, 30.dp).clip(RoundedCornerShape(6.dp)).background(AureaColors.Chip))
                else EditToolIcon(EditIcon.TextMotion, AureaColors.Text, 20.dp)
                Spacer(Modifier.width(8.dp))
                Text(name, maxLines = 1, overflow = TextOverflow.Ellipsis, style = AureaType.of(13f, FontWeight.W600, color = if (enabled) AureaColors.Text else AureaColors.Disabled))
            }
            if (open) MotionTrackButtons(env, index)
            Box {
                val more = stringResource(R.string.studio_text_motion_adjust, name)
                Box(Modifier.size(40.dp, 44.dp).testTag("studio.motion.$index.more").semantics { contentDescription = more }.tocavel { menu = true }, contentAlignment = Alignment.Center) {
                    EditToolIcon(EditIcon.More, AureaColors.Text, 19.dp)
                }
                AnchoredMenu(menu, { menu = false }, listOfNotNull(
                    MenuEntry.Item(stringResource(R.string.common_duplicate), tag = "studio.motion.duplicate") { store.duplicateTextAnimator(index); StudioRequests.textMotion = index + 1 },
                    if (info != null) MenuEntry.Item(stringResource(R.string.common_copy), tag = "studio.motion.copy") { if (store.copyTextMotions(index) > 0) store.showToast(copied) } else null,
                    MenuEntry.Item(stringResource(if (enabled) R.string.conta_ocultar else R.string.studio_text_motion_show), tag = "studio.motion.hide") { store.setTextAnimatorValues(index, mapOf(0 to if (enabled) 0f else 1f)) },
                    MenuEntry.Item(stringResource(R.string.common_delete), tag = "studio.motion.delete") { store.removeTextAnimator(index); StudioRequests.textMotion = -1 },
                ), width = 180.dp)
            }
        }
        if (open) Column(Modifier.padding(start = 10.dp, end = 10.dp, bottom = 8.dp)) { TextMotionControls(env, index) }
    }
}

/** Restaurar, curva e losango da linha escolhida. */
@Composable
private fun MotionTrackButtons(env: PanelEnv, index: Int) {
    val store = env.store
    val focus = motionFocus(store, index)
    val keys = store.primaryKeys().filter { it.property == focus.property && it.effectIndex == index && it.paramIndex == focus.paramIndex }.sortedBy { it.time }
    val start = store.curveStart(keys)
    val look = when {
        keys.any { it.time == store.detail?.localPlayhead } -> KeyframeLook.KeyHere
        keys.isNotEmpty() -> KeyframeLook.Animated
        else -> KeyframeLook.None
    }
    val live = !store.playing
    val reset = stringResource(R.string.studio_reset)
    val curve = stringResource(R.string.panel_curva)
    val key = stringResource(if (look == KeyframeLook.KeyHere) R.string.panel_tirar_keyframe_daqui else R.string.panel_marcar_keyframe_aqui)
    Row(Modifier.alpha(if (live) 1f else 0.35f)) {
        Box(Modifier.size(38.dp, 44.dp).testTag("studio.motion.reset").semantics { contentDescription = reset }.tocavel(enabled = live) { store.resetTextMotion(index) },
            contentAlignment = Alignment.Center) { EditToolIcon(EditIcon.Reset, AureaColors.Text, 18.dp) }
        Box(Modifier.size(38.dp, 44.dp).testTag("studio.motion.curve").semantics { contentDescription = curve }.tocavel(enabled = live && start != null) {
            val layer = store.primary
            if (layer != null && start != null) { store.selectKeyframe(layer, start); env.onOpenPanel(EditorPanel.Curve) }
        }, contentAlignment = Alignment.Center) { EditToolIcon(EditIcon.Curve, if (start != null) AureaColors.Text else AureaColors.Disabled, 19.dp) }
        Box(Modifier.size(38.dp, 44.dp).testTag("studio.motion.key").semantics { contentDescription = key }.tocavel(enabled = live, haptic = true) { store.toggleTextAnimKey(index, focus.paramIndex) },
            contentAlignment = Alignment.Center) { KeyframeDiamondIcon(look, enabled = live) }
    }
}

@Composable
private fun MotionLine(env: PanelEnv, index: Int, label: String, key: Int, min: Float, max: Float, default: Float?, unit: String) {
    val store = env.store
    val span = max - min
    // O valor é o do cabeçote: ler o estado aqui redesenha a linha ao mover. Tocando, ela fica parada.
    if (!store.playing) store.playhead
    store.textAnimatorFields(index)
    val value = store.textAnimValue(index, key)[0]
    fun select() { store.timelineFocus = listOf(TrackKey(TrackProperty.TEXT_ANIM_PARAM, index, key)) }
    HumanRow(env, label, value, if (span <= 20f) 0.05f else if (span <= 400f) 0.5f else 1f, min, max, unit, if (span <= 400f) 1 else 0, default,
        onStart = { select(); if (store.playing) store.pause(); store.beginGesture(label) }, onValue = { store.setTextAnimParam(index, key, it) }, onEnd = { store.endGesture() },
        onCommit = { select(); store.setTextAnimParam(index, key, it) }, selected = motionFocus(store, index).paramIndex == key, onSelect = { select() }, keyTag = "studio.motion.param.$key")
}

/** Progresso, Baseado em, Aleatório e os ajustes próprios. Também no Animador da Composição. */
@Composable
internal fun TextMotionControls(env: PanelEnv, index: Int) {
    val store = env.store
    val fields = store.textAnimatorFields(index) ?: return
    val catalog = remember(store) { readTextMotions(store.textMotionCatalog()) }
    val info = catalog.getOrNull(textMotionOf(store, index) - 1) ?: return
    val live = !store.playing
    Column(Modifier.fillMaxWidth().alpha(if (live) 1f else 0.45f)) {
        MotionLine(env, index, stringResource(R.string.fx_progresso), MOTION_PROGRESS, 0f, 100f, null, "%")
        // Na ordem em que se escolhe; o motor guarda 0 letra, 1 palavra, 2 linha, 3 letra sem espaços.
        val order = intArrayOf(0, 3, 1, 2)
        ChipRow(stringResource(R.string.fxl_based_on), listOf(R.string.panel_letra, R.string.ui_char_no_spaces, R.string.panel_palavra, R.string.panel_linha).map { stringResource(it) },
            order.indexOf(fields[FIELD_BASED_ON].toInt())) { store.setTextAnimatorField(index, FIELD_BASED_ON, order[it].toFloat()) }
        val random = fields[FIELD_RANDOM] > 0.5f
        CompositionLocalProvider(LocalToggleOffTrack provides AureaColors.FxLowSurface) {
            ToggleLine(stringResource(R.string.studio_text_random), random, Modifier.testTag("studio.motion.random")) { store.setTextAnimatorField(index, FIELD_RANDOM, if (it) 1f else 0f) }
        }
        if (random) AnimChip(stringResource(R.string.studio_text_shuffle), false, Modifier.testTag("studio.motion.shuffle")) {
            store.setTextAnimatorField(index, FIELD_SEED, (1..999_999).random().toFloat())
        }
        info.params.forEachIndexed { i, p ->
            val row = MotionLabels.getOrNull(p.label)
            if (row != null && row.first != 0) MotionLine(env, index, stringResource(row.first), MOTION_PARAM + i, p.min, p.max, p.default, row.second)
        }
    }
}

// -----------------------------------------------------------------------------
// Galeria
// -----------------------------------------------------------------------------

/** Um relógio só para a galeria inteira: 0..1 em 1,5 s, com uma pausa no fim. */
@Composable
private fun rememberMotionClock(): FloatState {
    val clock = remember { mutableFloatStateOf(0.5f) }
    LaunchedEffect(Unit) {
        if (!ValueAnimator.areAnimatorsEnabled()) return@LaunchedEffect
        var from = 0L
        while (true) withFrameNanos { now ->
            if (from == 0L) from = now
            clock.floatValue = (((now - from) / 1_000_000L) % 2000L / 1500f).coerceAtMost(1f)
        }
    }
    return clock
}

/** As letras "ABC123" onde o motor as põe. Sem relógio, parada no meio. */
@Composable
private fun MotionThumb(store: EditorStore, motion: Int, clock: FloatState?, modifier: Modifier) {
    val sample = remember { FloatArray(72) }
    val paint = remember { Paint(Paint.ANTI_ALIAS_FLAG).apply { typeface = Typeface.DEFAULT_BOLD; textAlign = Paint.Align.CENTER } }
    val ink = AureaColors.Text
    Canvas(modifier) {
        if (!store.textMotionSample(motion, clock?.floatValue ?: 0.55f, sample)) return@Canvas
        val em = size.width / 5.2f
        val advance = em * 0.72f
        paint.textSize = em
        val drop = -(paint.ascent() + paint.descent()) / 2f
        drawIntoCanvas { canvas ->
            val c = canvas.nativeCanvas
            for (i in 0 until 6) {
                val at = i * 12
                val alpha = sample[at + 5]
                val code = sample[at + 11].toInt()
                if (!(alpha > 0.01f) || !Character.isValidCodePoint(code)) continue
                val mix = sample[at + 10].coerceIn(0f, 1f)
                val color = if (mix > 0f) lerp(ink, swatchColor(sample[at + 7], sample[at + 8], sample[at + 9]), mix) else ink
                val blur = sample[at + 6] * em
                val copies = if (blur > 0.5f) 3 else 1
                paint.color = color.copy(alpha = (alpha / copies).coerceIn(0f, 1f)).toArgb()
                val letter = String(Character.toChars(code))
                c.save()
                c.translate(size.width / 2f + (i - 2.5f) * advance + sample[at] * em, size.height / 2f + sample[at + 1] * em)
                c.rotate(sample[at + 4])
                c.scale(sample[at + 2], sample[at + 3])
                for (k in 0 until copies) c.drawText(letter, if (copies == 1) 0f else (k - 1) * blur, drop, paint)
                c.restore()
            }
        }
    }
}

@Composable
private fun StudioMotionGallery(env: PanelEnv, onClose: () -> Unit) {
    val store = env.store
    val catalog = remember(store) { readTextMotions(store.textMotionCatalog()) }
    var category by rememberSaveable { mutableIntStateOf(0) }
    val clock = rememberMotionClock()
    // O que esta visita aplicou. O desfazer da barra pode tirar no meio: sempre conferido na camada.
    val before = remember { store.textAnimators.size }
    var applied by remember { mutableIntStateOf(0) }
    fun current(): Int = if (applied > 0 && store.textAnimators.size == before + 1 && textMotionOf(store, before) == applied) applied else 0
    fun cancel() { if (current() > 0) store.undo(); onClose() }
    BackHandler { cancel() }
    val cancelLabel = stringResource(R.string.common_cancel)
    val done = stringResource(R.string.editor_concluir)
    val shown = current()
    Column(Modifier.fillMaxSize().background(AureaColors.EditorBar).testTag("studio.gallery")) {
        Row(Modifier.fillMaxWidth().height(44.dp), verticalAlignment = Alignment.CenterVertically) {
            Box(Modifier.size(46.dp, 44.dp).testTag("studio.gallery.cancel").semantics { contentDescription = cancelLabel }.tocavel { cancel() }, contentAlignment = Alignment.Center) {
                EditToolIcon(EditIcon.Close, AureaColors.Text, 19.dp)
            }
            Row(Modifier.weight(1f).fillMaxHeight().horizontalScroll(rememberScrollState())) {
                MotionCategories.forEachIndexed { i, label ->
                    val on = i == category
                    Box(Modifier.fillMaxHeight().testTag("studio.gallery.tab.$i").semantics { selected = on }.tocavel(shrink = 1f, role = Role.Tab) { category = i }.padding(horizontal = 12.dp), contentAlignment = Alignment.Center) {
                        Text(stringResource(label), style = AureaType.of(13f, if (on) FontWeight.W700 else FontWeight.W500, color = if (on) AureaColors.Accent else AureaColors.Text), maxLines = 1)
                        if (on) Box(Modifier.align(Alignment.BottomCenter).width(22.dp).height(2.dp).background(AureaColors.Accent))
                    }
                }
            }
            Box(Modifier.size(46.dp, 44.dp).testTag("studio.gallery.done").semantics { contentDescription = done }.tocavel {
                if (current() > 0) StudioRequests.textMotion = before
                onClose()
            }, contentAlignment = Alignment.Center) { EditToolIcon(EditIcon.Check, AureaColors.Accent, 21.dp) }
        }
        LazyVerticalGrid(GridCells.Adaptive(66.dp), Modifier.fillMaxWidth().weight(1f), contentPadding = PaddingValues(8.dp),
            horizontalArrangement = Arrangement.spacedBy(8.dp), verticalArrangement = Arrangement.spacedBy(8.dp)) {
            items(catalog.filter { it.category == category }, key = { it.id }) { info ->
                val on = shown == info.id
                val name = stringResource(TextMotionNames[info.id - 1])
                val adjust = stringResource(R.string.studio_text_motion_adjust, name)
                Column(Modifier.testTag("studio.gallery.${info.id}").semantics { selected = on; contentDescription = if (on) adjust else name }.tocavel {
                    if (current() == info.id) { StudioRequests.textMotion = before; onClose() }
                    else if (store.applyTextMotion(info.id, if (current() > 0) before else -1) >= 0) applied = info.id
                }, horizontalAlignment = Alignment.CenterHorizontally) {
                    Box(Modifier.fillMaxWidth().aspectRatio(1.18f).clip(RoundedCornerShape(10.dp)).background(if (on) AureaColors.AccentDim else AureaColors.Chip)
                        .border(1.5.dp, if (on) AureaColors.Accent else Color.Transparent, RoundedCornerShape(10.dp)), contentAlignment = Alignment.Center) {
                        if (on) EditToolIcon(EditIcon.Adjust, AureaColors.Accent, 22.dp) else MotionThumb(store, info.id, clock, Modifier.fillMaxSize())
                    }
                    Text(name, maxLines = 2, minLines = 2, overflow = TextOverflow.Ellipsis, textAlign = TextAlign.Center,
                        style = AureaType.of(10.5f, color = if (on) AureaColors.Accent else AureaColors.Text), modifier = Modifier.padding(top = 4.dp))
                }
            }
        }
    }
}
