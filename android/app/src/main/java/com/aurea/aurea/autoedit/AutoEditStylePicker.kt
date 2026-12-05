package com.aurea.aurea.autoedit

import android.graphics.Typeface
import androidx.compose.animation.core.Animatable
import androidx.compose.animation.core.CubicBezierEasing
import androidx.compose.animation.core.LinearEasing
import androidx.compose.animation.core.tween
import androidx.compose.foundation.background
import androidx.compose.foundation.border
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.PaddingValues
import androidx.compose.foundation.layout.Spacer
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.height
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.size
import androidx.compose.foundation.lazy.LazyRow
import androidx.compose.foundation.lazy.items
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.remember
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.BlurredEdgeTreatment
import androidx.compose.ui.draw.blur
import androidx.compose.ui.draw.clip
import androidx.compose.ui.graphics.Brush
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.graphics.graphicsLayer
import androidx.compose.ui.platform.LocalContext
import androidx.compose.ui.platform.testTag
import androidx.compose.ui.res.stringResource
import androidx.compose.ui.semantics.Role
import androidx.compose.ui.semantics.clearAndSetSemantics
import androidx.compose.ui.semantics.contentDescription
import androidx.compose.ui.semantics.role
import androidx.compose.ui.semantics.selected
import androidx.compose.ui.semantics.semantics
import androidx.compose.ui.text.TextStyle
import androidx.compose.ui.text.font.FontFamily
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.unit.dp
import androidx.compose.ui.unit.sp
import com.aurea.aurea.R
import com.aurea.aurea.editor.MenuSection
import com.aurea.aurea.effects.rememberReduceMotion
import com.aurea.aurea.ui.theme.AureaColors
import com.aurea.aurea.ui.theme.AureaType
import com.aurea.aurea.ui.theme.tocavel

// =============================================================================
//  1.1.4: estilos da edição automática. Os presets de legenda da 1.0.8 saíram;
//  a lista recomeça com o Estilo 1 (as regras moram em
//  engine/src/autoedit/AutoEditStyle.cpp). Par do iOS: AutoEditStylePicker em
//  AutoEditView.swift.
// =============================================================================

/** Ids do motor (aurea::autoedit::style::style_ids), na ordem da tela. */
internal val AutoEditStyles = listOf("estilo1" to R.string.autoedit_style_1)

/** Curvas do Estilo 1 (as mesmas do motor, aurea::autoedit::style): subida, escala e
 *  desfoque em easeOutQuint (1,2 s; o desfoque em 0,8 s), opacidade em easeOutQuart (0,36 s). */
private val Ramp = CubicBezierEasing(0.22f, 1f, 0.36f, 1f)
private val FadeRamp = CubicBezierEasing(0.25f, 1f, 0.5f, 1f)

/** Estado de uma palavra `e` segundos depois de entrar. */
private class WordPose(e: Float, hero: Boolean) {
    val opacity: Float
    val rise: Float
    val blur: Float
    val scale: Float
    init {
        if (e <= 0f) {
            opacity = 0f; rise = 1f; blur = 1f; scale = if (hero) 1.08f else 1f
        } else {
            val move = Ramp.transform((e / 1.2f).coerceIn(0f, 1f))
            opacity = FadeRamp.transform((e / 0.36f).coerceIn(0f, 1f))
            rise = 1f - move
            blur = 1f - Ramp.transform((e / 0.8f).coerceIn(0f, 1f))
            scale = if (hero) 1.08f - 0.08f * move else 1f
        }
    }
}

@Composable
internal fun AutoEditStylePicker(selectedId: String, enabled: Boolean, onSelect: (String) -> Unit) {
    MenuSection(stringResource(R.string.autoedit_style))
    LazyRow(
        modifier = Modifier.fillMaxWidth().testTag("autoedit.styles"),
        contentPadding = PaddingValues(horizontal = 16.dp, vertical = 6.dp),
        horizontalArrangement = Arrangement.spacedBy(10.dp),
    ) {
        items(AutoEditStyles, key = { it.first }) { (id, label) ->
            val active = id == selectedId
            val name = stringResource(label)
            Column(
                Modifier.semantics(mergeDescendants = true) { selected = active; role = Role.RadioButton; contentDescription = name }
                    .testTag("autoedit.style.$id")
                    .tocavel(enabled = enabled, shrink = 0.97f) { onSelect(id) },
                horizontalAlignment = Alignment.CenterHorizontally,
            ) {
                Style1Preview(active, enabled)
                Spacer(Modifier.height(6.dp))
                Text(name, style = AureaType.Base.merge(TextStyle(fontSize = 12.sp, fontWeight = FontWeight.W600,
                    color = if (active) AureaColors.Text else AureaColors.Muted)))
            }
        }
    }
}

private fun pose(e: Float, hero: Boolean) = WordPose(e, hero)

/** Miniatura viva do Estilo 1: em cima, destaque e embaixo entram no tempo, em laço. */
@Composable
private fun Style1Preview(active: Boolean, enabled: Boolean) {
    val context = LocalContext.current
    val fonts = remember {
        fun load(name: String) = runCatching { FontFamily(Typeface.createFromAsset(context.assets, name)) }.getOrDefault(FontFamily.SansSerif)
        load("Montserrat-SemiBold.ttf") to load("Montserrat-Bold.ttf")
    }
    val top = stringResource(R.string.autoedit_style1_top)
    val hero = stringResource(R.string.autoedit_style1_hero)
    val bottom = stringResource(R.string.autoedit_style1_bottom)
    val reduceMotion = rememberReduceMotion()
    // Relógio do laço (s). Parado (sem movimento ou desligado) = tudo no lugar.
    val clock = remember { Animatable(3f) }
    LaunchedEffect(reduceMotion, enabled) {
        if (reduceMotion || !enabled) { clock.snapTo(3f); return@LaunchedEffect }
        while (true) {
            clock.snapTo(0f)
            clock.animateTo(3f, tween(3000, easing = LinearEasing))
        }
    }
    val border = if (active) AureaColors.Accent else Color.Transparent
    Box(
        Modifier.size(width = 96.dp, height = 140.dp).clip(RoundedCornerShape(12.dp))
            .background(Brush.verticalGradient(listOf(Color(0xFF39434F), Color(0xFF14181D))))
            .border(2.dp, border, RoundedCornerShape(12.dp))
            .clearAndSetSemantics { },
        contentAlignment = Alignment.Center,
    ) {
        Column(Modifier.padding(horizontal = 8.dp)) {
            // No tempo da fala da referência: em cima, destaque 0,45 s depois, embaixo 0,7 s.
            val t = clock.value
            Text(top, modifier = Modifier.blur((pose(t - 0.25f, false).blur * 1.2f).dp, BlurredEdgeTreatment.Unbounded)
                    .graphicsLayer { val p = pose(clock.value - 0.25f, false); alpha = p.opacity; translationY = p.rise * 6.dp.toPx() },
                style = TextStyle(fontFamily = fonts.first, fontSize = 8.sp, lineHeight = 9.sp, color = Color.White, letterSpacing = (-0.1).sp))
            Text(hero, maxLines = 1, modifier = Modifier.blur((pose(t - 0.70f, true).blur * 3f).dp, BlurredEdgeTreatment.Unbounded)
                    .graphicsLayer { val p = pose(clock.value - 0.70f, true); alpha = p.opacity; scaleX = p.scale; scaleY = p.scale
                        translationY = p.rise * 6.dp.toPx() },
                style = TextStyle(fontFamily = fonts.second, fontSize = 15.sp, lineHeight = 16.sp, color = Color.White, letterSpacing = (-0.3).sp))
            Text(bottom, modifier = Modifier.align(Alignment.End).blur((pose(t - 0.95f, false).blur * 1.2f).dp, BlurredEdgeTreatment.Unbounded)
                    .graphicsLayer { val p = pose(clock.value - 0.95f, false); alpha = p.opacity; translationY = p.rise * 6.dp.toPx() },
                style = TextStyle(fontFamily = fonts.first, fontSize = 8.sp, lineHeight = 9.sp, color = Color.White, letterSpacing = (-0.1).sp))
        }
    }
}
