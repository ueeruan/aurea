package com.aurea.aurea.ui

import android.view.MotionEvent
import androidx.compose.foundation.Canvas
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.runtime.Composable
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableLongStateOf
import androidx.compose.runtime.mutableStateListOf
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.setValue
import androidx.compose.runtime.withFrameNanos
import androidx.compose.ui.Modifier
import androidx.compose.ui.geometry.Offset
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.graphics.drawscope.Stroke
import androidx.compose.ui.platform.LocalDensity

/**
 * 1.1.1 (pedido do dono, 29/11/2026): MOSTRAR TOQUES. Uma bolinha aparece onde
 * o dedo encosta (cada dedo a sua), acompanha o arrasto e some suave ao
 * soltar — para gravar a tela e fazer tutoriais. Liga e desliga em
 * Configurações › Geral (HomeViewModel.changeShowTouches); vem desligado.
 * A Activity passa todo toque por [onTouch] antes de entregar ao app, então
 * nada é consumido. Gêmeo iOS: TouchIndicator.swift.
 */
object TouchIndicator {
    var enabled by mutableStateOf(false)

    internal class Dot(val id: Int, x: Float, y: Float) {
        var x by mutableStateOf(x)
        var y by mutableStateOf(y)
        /** Quando soltou (ns do relógio de quadros); 0 = o dedo ainda está na tela. */
        var releasedAt = 0L
        var released by mutableStateOf(false)
    }

    internal val dots = mutableStateListOf<Dot>()

    /** Chamado pela Activity com cada evento de toque da janela (não consome). */
    fun onTouch(ev: MotionEvent) {
        if (!enabled) {
            if (dots.isNotEmpty()) dots.clear()
            return
        }
        when (ev.actionMasked) {
            MotionEvent.ACTION_DOWN, MotionEvent.ACTION_POINTER_DOWN -> {
                val i = ev.actionIndex
                val id = ev.getPointerId(i)
                dots.removeAll { it.id == id && !it.released }
                dots.add(Dot(id, ev.getX(i), ev.getY(i)))
            }
            MotionEvent.ACTION_MOVE -> for (i in 0 until ev.pointerCount) {
                val id = ev.getPointerId(i)
                dots.lastOrNull { it.id == id && !it.released }?.let { it.x = ev.getX(i); it.y = ev.getY(i) }
            }
            MotionEvent.ACTION_POINTER_UP -> release(ev.getPointerId(ev.actionIndex))
            MotionEvent.ACTION_UP, MotionEvent.ACTION_CANCEL -> dots.filter { !it.released }.forEach { release(it.id) }
        }
    }

    private fun release(id: Int) {
        dots.lastOrNull { it.id == id && !it.released }?.released = true
    }
}

private const val FADE_NS = 280_000_000L

/** A camada das bolinhas, por cima de tudo e sem pegar toque nenhum. */
@Composable
fun TouchIndicatorOverlay() {
    if (!TouchIndicator.enabled && TouchIndicator.dots.isEmpty()) return
    var now by remember0()
    // Só anima enquanto há bolinha na tela (o fade de quem soltou).
    LaunchedEffect(TouchIndicator.dots.size) {
        while (TouchIndicator.dots.isNotEmpty()) {
            withFrameNanos { t ->
                now = t
                for (d in TouchIndicator.dots) if (d.released && d.releasedAt == 0L) d.releasedAt = t
                TouchIndicator.dots.removeAll { it.released && it.releasedAt != 0L && t - it.releasedAt > FADE_NS }
            }
        }
    }
    val density = LocalDensity.current
    val radius = with(density) { 22f * this.density }
    val ring = with(density) { 2f * this.density }
    Canvas(Modifier.fillMaxSize()) {
        for (d in TouchIndicator.dots) {
            val fade = if (d.released && d.releasedAt != 0L) ((now - d.releasedAt).toFloat() / FADE_NS).coerceIn(0f, 1f) else 0f
            val alpha = 1f - fade
            val r = radius * (1f + 0.35f * fade)
            val c = Offset(d.x, d.y)
            drawCircle(Color.White.copy(alpha = 0.30f * alpha), r, c)
            drawCircle(Color.Black.copy(alpha = 0.35f * alpha), r + ring, c, style = Stroke(ring))
            drawCircle(Color.White.copy(alpha = 0.90f * alpha), r, c, style = Stroke(ring))
        }
    }
}

@Composable
private fun remember0() = androidx.compose.runtime.remember { mutableLongStateOf(0L) }
