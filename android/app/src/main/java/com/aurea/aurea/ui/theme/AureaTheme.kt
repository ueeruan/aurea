package com.aurea.aurea.ui.theme

import androidx.compose.animation.core.animateFloatAsState
import androidx.compose.animation.core.tween
import androidx.compose.foundation.ExperimentalFoundationApi
import androidx.compose.foundation.LocalOverscrollFactory
import androidx.compose.foundation.combinedClickable
import androidx.compose.foundation.interaction.MutableInteractionSource
import androidx.compose.foundation.interaction.collectIsPressedAsState
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.darkColorScheme
import androidx.compose.material3.LocalTextStyle
import androidx.compose.runtime.Composable
import androidx.compose.runtime.CompositionLocalProvider
import androidx.compose.runtime.getValue
import androidx.compose.runtime.remember
import androidx.compose.ui.focus.onFocusChanged
import androidx.compose.ui.input.key.onPreviewKeyEvent
import androidx.compose.ui.Modifier
import androidx.compose.ui.composed
import androidx.compose.ui.graphics.graphicsLayer
import androidx.compose.ui.hapticfeedback.HapticFeedbackType
import androidx.compose.ui.platform.LocalHapticFeedback
import androidx.compose.ui.semantics.Role

/**
 * Tema da UI aprovada. Sem ripple em lugar nenhum (o app antigo desligava o
 * splash do Material): o feedback de toque é o `tocavel` — encolhe para
 * 0,965 e escurece para 0,82 enquanto o dedo está em cima.
 */
@Composable
fun AureaTheme(content: @Composable () -> Unit) {
    val scheme = darkColorScheme(
        primary = AureaColors.Accent,
        onPrimary = AureaColors.OnAccent,
        secondary = AureaColors.Keyframe,
        onSecondary = AureaColors.Text,
        error = AureaColors.Danger,
        onError = AureaColors.Text,
        background = AureaColors.Background,
        onBackground = AureaColors.Text,
        surface = AureaColors.Background,
        onSurface = AureaColors.Text,
        surfaceContainerHighest = AureaColors.SurfaceHigh,
        surfaceContainerHigh = AureaColors.SurfaceHigh,
        surfaceContainer = AureaColors.Surface,
        surfaceContainerLow = AureaColors.Surface,
        onSurfaceVariant = AureaColors.Muted,
        outline = AureaColors.Border,
        outlineVariant = AureaColors.Border,
    )
    // 1.2.5: a fonte da interface e a imagem de fundo escolhidas em Personalizar o app.
    val context = androidx.compose.ui.platform.LocalContext.current
    remember { com.aurea.aurea.editor.AppAppearanceState.ensureLoaded(context) }
    MaterialTheme(colorScheme = scheme) {
        // 1.0.8 ("desci até o fim e não consigo apertar nada"): o esticão do
        // overscroll no fim de uma lista conta como rolagem em curso, e o toque
        // seguinte só parava a animação (medido: ~0,3–0,6 s; puxando para baixo
        // de novo, sem fim). Subir "pesado" era o esticão voltando antes de rolar.
        // Sem overscroll em nenhuma lista do app: chega no fim e para, toque vale.
        CompositionLocalProvider(
            LocalTextStyle provides AureaType.Base,
            LocalOverscrollFactory provides null,
            content = content,
        )
    }
}

/**
 * O "átomo de fluidez" do app antigo (`Tocavel`): encolhe e escurece enquanto
 * pressionado, sem ripple. Não muda o layout — só a pintura.
 *
 * @param shrink escala enquanto pressionado (1 = só escurece).
 * @param haptic toque leve no clique.
 */
@OptIn(ExperimentalFoundationApi::class)
fun Modifier.tocavel(
    enabled: Boolean = true,
    shrink: Float = AureaMotion.PRESS_SCALE,
    haptic: Boolean = false,
    role: Role? = Role.Button,
    onLongClick: (() -> Unit)? = null,
    onClick: () -> Unit,
): Modifier = composed {
    val interaction = remember { MutableInteractionSource() }
    val pressed by interaction.collectIsPressedAsState()
    val hapticFeedback = LocalHapticFeedback.current
    val scale by animateFloatAsState(
        targetValue = if (pressed && enabled) shrink else 1f,
        animationSpec = tween(if (pressed) AureaMotion.PRESS_DOWN_MS else AureaMotion.PRESS_UP_MS),
        label = "tocavel-escala",
    )
    val alpha by animateFloatAsState(
        targetValue = if (pressed && enabled) AureaMotion.PRESS_ALPHA else 1f,
        animationSpec = tween(if (pressed) AureaMotion.PRESS_ALPHA_DOWN_MS else AureaMotion.PRESS_ALPHA_UP_MS),
        label = "tocavel-opacidade",
    )
    val keys = com.aurea.aurea.ui.platform.PlatformFeatures.buttonKeys
    val own = remember { booleanArrayOf(false) }
    (if (keys == null) this else onFocusChanged { own[0] = it.isFocused }.onPreviewKeyEvent { own[0] && keys(it) })
        .combinedClickable(
            interactionSource = interaction,
            indication = null,
            enabled = enabled,
            role = role,
            onLongClick = onLongClick?.let { cb ->
                {
                    hapticFeedback.performHapticFeedback(HapticFeedbackType.LongPress)
                    cb()
                }
            },
            onClick = {
                if (haptic) hapticFeedback.performHapticFeedback(HapticFeedbackType.TextHandleMove)
                onClick()
            },
        )
        // Animate only the visual content. Scaling the outer hit area cancels
        // presses near an edge as soon as the button shrinks under the finger.
        .graphicsLayer {
            scaleX = scale
            scaleY = scale
            this.alpha = alpha
        }
}
