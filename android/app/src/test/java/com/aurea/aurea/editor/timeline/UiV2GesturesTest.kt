package com.aurea.aurea.editor.timeline

import org.junit.Assert.assertEquals
import org.junit.Test
import kotlin.math.exp

/**
 * UI v2 (teste): os números dos gestos medidos no Alight Motion (docs/rea/AM_behavior_spec.md).
 * O par do iOS fica em `engine/platform/ios/app/TimelineMath.swift` (`UiV2Gestures`).
 */
class UiV2GesturesTest {
    // 19/12/2026 (estudo novo do AM 5.0.273): o código do AM usa 95 % do toque longo e a medida
    // deu "250 ms não pega, 400 ms pega"; os ~220 ms do estudo de 10/12 saíram.
    @Test fun `segurar o clipe na visao geral leva 95 por cento do toque longo`() {
        assertEquals(380L, OmegaHold.millis(400, HitKind.BODY, compact = false, v2 = true))
        assertEquals(380L, OmegaHold.millis(400, HitKind.BODY, compact = false))
        // Os outros alvos não mudam na v2.
        assertEquals(380L, OmegaHold.millis(400, HitKind.HEADER, compact = false, v2 = true))
        assertEquals(100L, OmegaHold.millis(400, HitKind.TRIM_START, compact = true, v2 = true))
    }

    @Test fun `pinca mantem o instante sob os dedos`() {
        val centerX = 540f
        val focusX = 800f
        val ppfBefore = 4f
        val viewBefore = 30.0
        // O quadro sob os dedos antes da pinça.
        val focusFrame = TimeAxis.frameAt(focusX, viewBefore, ppfBefore, centerX)
        val ppfAfter = 9.6f
        val viewAfter = UiV2Gestures.anchoredView(focusFrame, focusX, centerX, ppfAfter)
        // Depois da pinça, o mesmo quadro continua sob os dedos.
        assertEquals(focusX, TimeAxis.xOf(focusFrame, viewAfter, ppfAfter, centerX), 0.01f)
    }

    @Test fun `inercia com tau de cerca de 156 ms`() {
        // O decaimento exponencial do Compose: v(t) = v0 · e^(−4,2 · fricção · t).
        val tauMs = 1000.0 / (4.2 * UiV2Gestures.FLING_FRICTION)
        assertEquals(156.0, tauMs, 2.0)
        assertEquals(exp(-1.0), exp(-156.0 / tauMs), 0.02)
    }
}
