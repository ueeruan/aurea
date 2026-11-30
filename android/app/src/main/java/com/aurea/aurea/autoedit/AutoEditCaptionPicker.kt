package com.aurea.aurea.autoedit

import androidx.compose.animation.core.Animatable
import androidx.compose.animation.core.LinearEasing
import androidx.compose.animation.core.tween
import androidx.compose.foundation.background
import androidx.compose.foundation.border
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.PaddingValues
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.fillMaxHeight
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.height
import androidx.compose.foundation.layout.offset
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.size
import androidx.compose.foundation.layout.width
import androidx.compose.foundation.lazy.LazyRow
import androidx.compose.foundation.lazy.items
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.getValue
import androidx.compose.runtime.key
import androidx.compose.runtime.mutableIntStateOf
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.blur
import androidx.compose.ui.draw.clip
import androidx.compose.ui.graphics.Brush
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.graphics.graphicsLayer
import androidx.compose.ui.platform.testTag
import androidx.compose.ui.res.stringResource
import androidx.compose.ui.semantics.Role
import androidx.compose.ui.semantics.clearAndSetSemantics
import androidx.compose.ui.semantics.contentDescription
import androidx.compose.ui.semantics.selected
import androidx.compose.ui.semantics.semantics
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.text.style.TextOverflow
import androidx.compose.ui.unit.TextUnit
import androidx.compose.ui.unit.dp
import androidx.compose.ui.unit.sp
import com.aurea.aurea.R
import com.aurea.aurea.captions.CaptionTemplateItem
import com.aurea.aurea.captions.CaptionTemplateMotion
import com.aurea.aurea.editor.MenuSection
import com.aurea.aurea.editor.TransportGlyph
import com.aurea.aurea.editor.TransportIcon
import com.aurea.aurea.editor.panels.CaptionSample
import com.aurea.aurea.editor.panels.captionTemplateName
import com.aurea.aurea.effects.rememberReduceMotion
import com.aurea.aurea.ui.theme.AureaColors
import com.aurea.aurea.ui.theme.tocavel
import kotlin.math.ceil
import kotlin.math.min

private const val PreviewMs = 2600
private const val PreviewFontSize = 22f
private val PreviewBackground = Brush.verticalGradient(listOf(Color(0xFF29344A), Color(0xFF161C28)))
private data class CaptionPlayback(val id: String, val replay: Int)

@Composable
internal fun AutoEditCaptionPicker(templates: List<CaptionTemplateItem>, selectedId: String, enabled: Boolean, onSelect: (String) -> Unit) {
    val styles = remember(templates) { templates.filter { it.motion != null } }
    if (styles.isEmpty()) return
    val current = styles.firstOrNull { it.id == selectedId } ?: styles.first()
    val words = stringResource(R.string.cap_auto_preview_words).split(' ')
    var group by remember { mutableIntStateOf(0) }
    var replay by remember { mutableIntStateOf(0) }
    var playback by remember { mutableStateOf<CaptionPlayback?>(CaptionPlayback(current.id, 0)) }
    val reduceMotion = rememberReduceMotion()
    val progress = remember { Animatable(0f) }
    val playing = playback?.id == current.id && enabled && !reduceMotion
    LaunchedEffect(playback, current.id, enabled, reduceMotion) {
        if (!playing) {
            playback = null
            return@LaunchedEffect
        }
        progress.snapTo(0f)
        progress.animateTo(1f, tween(PreviewMs, easing = LinearEasing))
        playback = null
    }
    fun play(id: String) {
        if (!reduceMotion) playback = CaptionPlayback(id, ++replay)
    }

    MenuSection(stringResource(R.string.cap046_templates))
    CaptionPreviewStage(
        current, words, playing, enabled && !reduceMotion, { progress.value },
        onPlayback = { if (playing) playback = null else play(current.id) },
    )
    val labels = listOf(R.string.common_all, R.string.cap_auto_one_word, R.string.cap_auto_two_words, R.string.cap_auto_many_words)
    LazyRow(
        modifier = Modifier.fillMaxWidth().testTag("autoedit.captionPreset.filters"),
        contentPadding = PaddingValues(horizontal = 16.dp, vertical = 2.dp),
        horizontalArrangement = Arrangement.spacedBy(6.dp),
    ) {
        items(labels.size) { index ->
            val active = index == group
            Box(
                Modifier.height(44.dp).padding(vertical = 4.dp).clip(RoundedCornerShape(9.dp))
                    .background(if (active) AureaColors.Accent else AureaColors.Chip)
                    .semantics { selected = active }
                    .testTag("autoedit.captionPreset.group.$index")
                    .tocavel(enabled = enabled, role = Role.Tab) { group = index }
                    .padding(horizontal = 10.dp),
                contentAlignment = Alignment.Center,
            ) {
                Text(stringResource(labels[index]), fontSize = 12.sp, maxLines = 1,
                    color = if (active) AureaColors.OnAccent else AureaColors.Text)
            }
        }
    }
    val visible = styles.filter { group == 0 || it.motion!!.groupSize.coerceAtMost(3) == group }
    key(group) {
        LazyRow(
            modifier = Modifier.fillMaxWidth().testTag("autoedit.captionPresets"),
            contentPadding = PaddingValues(horizontal = 16.dp, vertical = 4.dp),
            horizontalArrangement = Arrangement.spacedBy(8.dp),
        ) {
        items(visible, key = { it.id }) { template ->
            val name = captionTemplateName(template)
            val selected = template.id == selectedId
            val shape = RoundedCornerShape(12.dp)
            Column(
                Modifier.width(106.dp).clip(shape).background(AureaColors.SurfaceHigh)
                    .border(1.dp, if (selected) AureaColors.Accent else AureaColors.Border, shape)
                    .testTag("autoedit.captionPreset.${template.id}")
                    .semantics { this.selected = selected; contentDescription = name }
                    .tocavel(enabled = enabled, role = Role.RadioButton) { onSelect(template.id); play(template.id) },
                horizontalAlignment = Alignment.CenterHorizontally,
            ) {
                Box(
                    Modifier.fillMaxWidth().height(56.dp).background(PreviewBackground).clearAndSetSemantics {},
                    contentAlignment = Alignment.Center,
                ) {
                    PreviewCaptionText(template, words.take(template.motion!!.groupSize).joinToString(" "), 13.sp)
                }
                Text(name, Modifier.padding(horizontal = 6.dp, vertical = 7.dp), maxLines = 1,
                    overflow = TextOverflow.Ellipsis, fontWeight = FontWeight.SemiBold, fontSize = 12.sp,
                    color = if (selected) AureaColors.Accent else AureaColors.Text)
            }
        }
        }
    }
}

@Composable
private fun CaptionPreviewStage(
    template: CaptionTemplateItem, words: List<String>, playing: Boolean, canPlay: Boolean,
    progress: () -> Float, onPlayback: () -> Unit,
) {
    val shape = RoundedCornerShape(14.dp)
    val playbackLabel = stringResource(if (playing) R.string.cap_auto_stop else R.string.cap_auto_play)
    Column(
        Modifier.fillMaxWidth().padding(horizontal = 16.dp, vertical = 4.dp)
            .clip(shape).background(AureaColors.SurfaceHigh).border(1.dp, AureaColors.Border, shape)
            .testTag("autoedit.captionPreview"),
    ) {
        Row(
            Modifier.fillMaxWidth().height(44.dp).padding(start = 12.dp, end = 2.dp),
            verticalAlignment = Alignment.CenterVertically,
        ) {
            Text(captionTemplateName(template), Modifier.weight(1f), color = AureaColors.Text, fontWeight = FontWeight.SemiBold,
                fontSize = 13.sp, maxLines = 1, overflow = TextOverflow.Ellipsis)
            Box(
                Modifier.size(44.dp).clip(RoundedCornerShape(8.dp))
                    .testTag("autoedit.captionPreview.play")
                    .semantics { contentDescription = playbackLabel }
                    .tocavel(enabled = canPlay, role = Role.Button, onClick = onPlayback),
                contentAlignment = Alignment.Center,
            ) {
                val tint = if (canPlay) AureaColors.Accent else AureaColors.Muted
                if (playing) Box(Modifier.size(11.dp).background(tint, RoundedCornerShape(2.dp)))
                else TransportGlyph(TransportIcon.Play, 20.dp, tint)
            }
        }
        Box(
            Modifier.fillMaxWidth().height(if (template.motion?.layout == "cascade") 86.dp else 70.dp)
                .background(PreviewBackground).clearAndSetSemantics {},
            contentAlignment = Alignment.Center,
        ) {
            if (playing) {
                CaptionPreviewPlayback(template, words, progress)
                Box(Modifier.align(Alignment.BottomStart).fillMaxWidth().height(2.dp)) {
                    Box(Modifier.fillMaxWidth(progress().coerceIn(0f, 1f)).fillMaxHeight().background(AureaColors.Accent))
                }
            } else {
                PreviewCaptionText(template, words.take(template.motion!!.groupSize).joinToString(" "), PreviewFontSize.sp)
            }
        }
    }
}

@Composable
private fun CaptionPreviewPlayback(template: CaptionTemplateItem, words: List<String>, progress: () -> Float) {
    val motion = requireNotNull(template.motion)
    val phrases = remember(words, motion.groupSize) { words.chunked(motion.groupSize) }
    val time = progress() * phrases.size
    val index = time.toInt().coerceIn(0, phrases.lastIndex)
    val partDuration = PreviewMs.toFloat() / phrases.size
    val elapsed = ((time - index) * partDuration).coerceIn(0f, partDuration)
    val spokenWords = phrases[index]
    val wordTime = ((elapsed / partDuration) * spokenWords.size).coerceAtLeast(0f)
    val active = wordTime.toInt().coerceAtMost(spokenWords.lastIndex)
    val fullLine = spokenWords.joinToString(" ")
    val enterDuration = min(partDuration * 0.4f, motion.enterMs.toFloat())
    val exitDuration = min(partDuration * 0.25f, motion.exitMs.toFloat())
    val entry = (elapsed / enterDuration.coerceAtLeast(1f)).coerceIn(0f, 1f)
    val exit = (1f - (partDuration - elapsed) / exitDuration.coerceAtLeast(1f)).coerceIn(0f, 1f)
    val pose = when {
        enterDuration > 0f && entry < 1f -> PreviewPose.sample(motion.enterPoses, entry)
        exitDuration > 0f && exit > 0f -> PreviewPose.sample(motion.exitPoses, exit)
        else -> PreviewPose()
    }
    val visibleChars = when {
        motion.entry == "type" -> {
            val points = fullLine.codePointCount(0, fullLine.length)
            fullLine.offsetByCodePoints(0, ceil(points * entry).toInt().coerceIn(1, points))
        }
        motion.words == "progressive" -> spokenWords.take(active + 1).joinToString(" ").length
        else -> null
    }
    val blur = if (motion.entry == "focus") PreviewFontSize * maxOf(0.15f * (1f - entry), 0.12f * exit) else 0f
    val wordAge = elapsed - active * partDuration / spokenWords.size
    val wordScale = if (motion.words == "pulse") 1f + 0.10f * (1f - wordAge / 100f).coerceIn(0f, 1f) else 1f
    PreviewCaptionText(template, fullLine, PreviewFontSize.sp,
        Modifier.padding(horizontal = 24.dp).graphicsLayer {
            scaleX = pose.scaleX
            scaleY = pose.scaleY
            alpha = pose.alpha
            translationX = (pose.xEm * PreviewFontSize).sp.toPx()
            translationY = (pose.yEm * PreviewFontSize).sp.toPx()
        }.blur(blur.dp),
        activeWord = if (motion.words == "none") -1 else active,
        cumulative = motion.words == "karaoke", visibleCharacters = visibleChars, wordScale = wordScale,
    )
}

@Composable
private fun PreviewCaptionText(
    template: CaptionTemplateItem, line: String, size: TextUnit,
    modifier: Modifier = Modifier, activeWord: Int? = null,
    cumulative: Boolean = false, visibleCharacters: Int? = null, wordScale: Float = 1f,
) {
    val layout = template.motion?.layout
    val split = line.lastIndexOf(' ')
    if ((layout != "stack" && layout != "cascade") || split < 0) {
        CaptionSample(template.preview, line, size, modifier, activeWord, cumulative, visibleCharacters, wordScale)
        return
    }
    val rows = if (layout == "cascade") line.split(' ', limit = 3) else listOf(line.substring(0, split), line.substring(split + 1))
    val emphasis = activeWord ?: line.count { it == ' ' }
    Column(modifier, horizontalAlignment = Alignment.CenterHorizontally) {
        var characters = 0
        var words = 0
        rows.forEachIndexed { index, row ->
            val indent = if (layout == "cascade") ((index - rows.lastIndex / 2f) * 8).dp else 0.dp
            CaptionSample(template.preview, row, if (index == rows.lastIndex) size else (size.value * 0.65f).sp,
                Modifier.offset(x = indent), activeWord = emphasis - words, cumulative = cumulative,
                visibleCharacters = visibleCharacters?.minus(characters), wordScale = wordScale)
            characters += row.length + 1
            words += row.count { it == ' ' } + 1
        }
    }
}

private data class PreviewPose(
    val scaleX: Float = 1f, val scaleY: Float = 1f, val xEm: Float = 0f,
    val yEm: Float = 0f, val alpha: Float = 1f,
) {
    companion object {
        /** Interpola a curva de entrada ou saída que o motor publicou no catálogo. */
        fun sample(samples: FloatArray, progress: Float): PreviewPose {
            if (samples.isEmpty()) return PreviewPose()
            val last = samples.size / 5 - 1
            val position = progress * last
            val index = position.toInt()
            val next = (index + 1).coerceAtMost(last)
            val mix = position - index
            fun blend(field: Int): Float {
                val a = samples[index * 5 + field]
                return a + (samples[next * 5 + field] - a) * mix
            }
            return PreviewPose(blend(0), blend(1), blend(2), blend(3), blend(4))
        }
    }
}
