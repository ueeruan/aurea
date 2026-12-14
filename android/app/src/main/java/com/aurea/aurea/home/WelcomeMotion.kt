package com.aurea.aurea.home

import androidx.compose.animation.core.LinearEasing
import androidx.compose.animation.core.RepeatMode
import androidx.compose.animation.core.animateFloat
import androidx.compose.animation.core.infiniteRepeatable
import androidx.compose.animation.core.rememberInfiniteTransition
import androidx.compose.animation.core.tween
import androidx.compose.foundation.Canvas
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.runtime.Composable
import androidx.compose.runtime.getValue
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.blur
import androidx.compose.ui.geometry.Offset
import androidx.compose.ui.graphics.Brush
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.graphics.Path
import androidx.compose.ui.graphics.drawscope.DrawScope
import androidx.compose.ui.graphics.drawscope.Stroke
import androidx.compose.ui.graphics.lerp
import androidx.compose.ui.unit.dp
import com.aurea.aurea.ui.theme.AureaColors
import kotlin.math.PI
import kotlin.math.cos
import kotlin.math.max
import kotlin.math.min
import kotlin.math.sin

// =============================================================================
// 1.2.0: a animação de boas-vindas do card da Home, recriada de uma referência
// (build/reference/home-boasvindas, 15 s em laço) com a marca e as cores do
// Aurea: fundo do app com a marca pequena no centro → uma onda de cor sobe →
// formas grandes e desfocadas passam em cenas de ~2,4 s (azul da marca, ciano,
// violeta, vermelho do app, azul) → a cor escorre para baixo e volta o fundo.
// Sobre a cor a marca fica branca. Tudo desenhado (sem vídeo). Par do iOS:
// HomeWelcomeMotion em HomeView.swift (mesmos tempos e cores).
// =============================================================================

internal const val WelcomeLoopMs = 15000

private const val Intro = 0.6f        // só o fundo com a marca colorida
private const val Rise = 1.2f         // a onda sobe (s)
private const val SceneSec = 2.4f
private const val Scenes = 5
private const val Fall = 0.8f         // a cor escorre para baixo
private const val Sweep = 0.45f       // a cena seguinte entra varrendo

private class WelcomeScene(val bgA: Color, val bgB: Color, val light: Color, val dark: Color, val ring: Boolean, val seed: Float)

private val WelcomeScenes = listOf(
    WelcomeScene(Color(0xFF1F63C8), Color(0xFF3E8BF0), Color(0xFF7FC0FF), Color(0xFF001A63), false, 0.3f),   // azul da marca
    WelcomeScene(Color(0xFF0B7FB3), Color(0xFF3FB4EA), Color(0xFF9ED8F7), Color(0xFF0B4F7A), true, 1.7f),     // ciano
    WelcomeScene(Color(0xFF3D3BD6), Color(0xFF7A1FD6), Color(0xFFB9A2FF), Color(0xFF1B1060), false, 2.9f),   // violeta
    WelcomeScene(Color(0xFFE0263A), Color(0xFFFF6A88), Color(0xFFFFC2CF), Color(0xFF8C0A1E), false, 4.1f),   // vermelho do app
    WelcomeScene(Color(0xFF2F78DB), Color(0xFF6FB8F5), Color(0xFFB4DBFB), Color(0xFF1B4C8A), true, 5.3f),     // azul claro
)

private fun smooth(x: Float): Float { val t = x.coerceIn(0f, 1f); return t * t * (3f - 2f * t) }

/** Quanto da tela a cor cobre (0 = só o fundo, 1 = tudo), pela onda que sobe e desce. */
private fun coverage(t: Float): Float {
    val end = Intro + Rise + SceneSec * Scenes
    return when {
        t < Intro -> 0f
        t < Intro + Rise -> smooth((t - Intro) / Rise)
        t < end -> 1f
        t < end + Fall -> 1f - smooth((t - end) / Fall)
        else -> 0f
    }
}

/** A marca: colorida no fundo, branca sobre a cor (0..1 = quanto já é branca). */
internal fun welcomeLogoWhite(t: Float): Float = smooth((coverage(t) - 0.35f) / 0.3f)

@Composable
internal fun WelcomeMotion(reduceMotion: Boolean, modifier: Modifier = Modifier) {
    val loop = rememberInfiniteTransition(label = "boasVindas")
    val ms by loop.animateFloat(0f, WelcomeLoopMs.toFloat(),
        infiniteRepeatable(tween(WelcomeLoopMs, easing = LinearEasing), RepeatMode.Restart), label = "t")
    // Parado (reduzir movimento): a 1ª cena cheia.
    val t = if (reduceMotion) Intro + Rise + SceneSec * 0.5f else ms / 1000f
    val base = AureaColors.Background
    // Camada da cor, desfocada como na referência (formas fora de foco).
    Canvas(modifier.fillMaxSize().blur(14.dp)) { drawWelcomeColor(t, base) }
    // Sombra leve embaixo: o título branco continua legível nas cenas claras.
    Canvas(modifier.fillMaxSize()) {
        drawRect(Brush.verticalGradient(listOf(Color.Transparent, Color.Black.copy(alpha = 0.32f * coverage(t))),
            startY = size.height * 0.45f, endY = size.height))
    }
    // A marca no centro, nítida.
    Canvas(modifier.fillMaxSize()) {
        val side = size.height * 0.24f
        val c = Offset(size.width / 2f, size.height * 0.42f)
        val white = welcomeLogoWhite(t)
        drawAureaLogo(c, side, 1f - white)
        drawAureaLogoMono(c, side, Color.White, white)
    }
}

private fun DrawScope.drawWelcomeColor(t: Float, base: Color) {
    val w = size.width; val h = size.height
    drawRect(base)
    val cover = coverage(t)
    if (cover <= 0f) return
    // Cena atual e a seguinte (a seguinte entra varrendo de um canto).
    val sceneT = ((t - Intro - Rise) / SceneSec).coerceIn(0f, Scenes - 0.001f)
    val index = sceneT.toInt().coerceIn(0, Scenes - 1)
    val local = sceneT - index
    drawScene(WelcomeScenes[index], local, w, h)
    val sweepStart = 1f - Sweep / SceneSec
    if (index + 1 < Scenes && local > sweepStart) {
        val k = smooth((local - sweepStart) / (1f - sweepStart))
        val fromRight = index % 2 == 0
        val origin = Offset(if (fromRight) w * 1.1f else -w * 0.1f, h * 1.1f)
        val radius = k * (w + h) * 1.15f
        val clip = Path().apply { addOval(androidx.compose.ui.geometry.Rect(origin, radius)) }
        drawContext.canvas.save()
        drawContext.canvas.clipPath(clip)
        drawScene(WelcomeScenes[index + 1], 0f, w, h)
        drawContext.canvas.restore()
    }
    // Fundo por cima da onda: a borda é uma senoide larga que anda.
    if (cover < 1f) {
        val top = h * (1.15f - 1.3f * cover)
        val wave = Path().apply {
            moveTo(0f, 0f); lineTo(w, 0f)
            var x = w
            while (x >= 0f) {
                val y = top + h * 0.10f * sin((x / w) * 2f * PI.toFloat() * 0.9f + t * 2.2f)
                lineTo(x, y); x -= w / 24f
            }
            close()
        }
        drawPath(wave, base)
    }
}

/** Uma cena: fundo em degradê de duas cores e formas grandes (claras e escuras) que derivam e crescem devagar. */
private fun DrawScope.drawScene(s: WelcomeScene, p: Float, w: Float, h: Float) {
    drawRect(Brush.linearGradient(listOf(s.bgA, s.bgB), start = Offset(0f, h), end = Offset(w, 0f)))
    val zoom = 1f + 0.16f * p                        // a câmera chega perto, como na referência
    val drift = (p - 0.5f) * w * 0.10f
    blob(Offset(w * 0.30f + drift, h * 0.62f), w * 0.34f * zoom, h * 0.62f * zoom, s.seed, p, lerp(s.light, s.bgB, 0.25f))
    blob(Offset(w * 0.86f - drift * 0.6f, h * 0.28f), w * 0.22f * zoom, h * 0.55f * zoom, s.seed + 1.3f, p, s.dark.copy(alpha = 0.85f))
    blob(Offset(w * 0.66f + drift * 0.4f, h * 0.95f), w * 0.30f * zoom, h * 0.32f * zoom, s.seed + 2.6f, p, s.light.copy(alpha = 0.7f))
    if (s.ring) {
        // A alça clara (a caneca/garrafa desfocada da referência).
        val c = Offset(w * 0.74f - drift * 0.5f, h * 0.42f)
        drawOval(s.light.copy(alpha = 0.5f), topLeft = Offset(c.x - w * 0.07f * zoom, c.y - h * 0.32f * zoom),
            size = androidx.compose.ui.geometry.Size(w * 0.14f * zoom, h * 0.64f * zoom), style = Stroke(width = h * 0.06f))
    }
}

/** Forma orgânica: elipse com o raio ondulado (3 e 5 lóbulos) que gira devagar. */
private fun DrawScope.blob(c: Offset, rx: Float, ry: Float, seed: Float, p: Float, color: Color) {
    val path = Path()
    val steps = 48
    val phase = seed + p * 0.9f
    for (i in 0..steps) {
        val a = i / steps.toFloat() * 2f * PI.toFloat()
        val k = 1f + 0.16f * sin(3f * a + phase) + 0.08f * sin(5f * a - phase * 1.3f)
        val x = c.x + cos(a) * rx * k
        val y = c.y + sin(a) * ry * k
        if (i == 0) path.moveTo(x, y) else path.lineTo(x, y)
    }
    path.close()
    drawPath(path, color)
}

/** Duração de cada fase (s) para quem precisa saber quando a cor cobre o card (o texto por cima). */
internal fun welcomeCoverage(tMs: Float): Float = coverage(tMs / 1000f)

@Suppress("unused") private fun clamp01(x: Float) = max(0f, min(1f, x))
