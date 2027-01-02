package com.aurea.aurea.state

import org.junit.Assert.assertArrayEquals
import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertTrue
import org.junit.Test

/**
 * Texto 3D: a ponte JNI guarda Cartoon em 35..44 e hélice e tubo em 45..51.
 * As versões anteriores do array mantêm os valores padrão dos campos novos.
 */
class Text3DCartoonInfoTest {
    private fun base() = Text3DInfo(content = "Pop", depth = 0.32f, alignment = 1, color = floatArrayOf(0.96f, 0.45f, 0.55f, 1f))

    @Test fun fieldsMatchTheBridgeContract() {
        val info = base().copy(
            helix = true, helixRadius = 2f, helixTurns = 3f, helixPitch = 4f, helixPhase = 0.25f,
            tubular = true, tubeRadius = 0.125f,
        )
        val fields = info.toFields()
        assertEquals(62, Text3DInfo.FIELDS)
        assertEquals(Text3DInfo.FIELDS, fields.size)
        assertArrayEquals(floatArrayOf(1f, 2f, 3f, 4f, 0.25f, 1f, 0.125f), fields.copyOfRange(45, 52), 0f)
        assertTrue(Text3DInfo.of(info.content, fields).sameAs(info))
        assertTrue(Text3DInfo.of(info.content, fields.copyOf(45)).sameAs(base()))
    }

    @Test fun cartoonFieldsRoundTripThroughTheBridgeArray() {
        val info = base().copy(
            style = Text3DInfo.STYLE_CARTOON, toonSideAuto = false, toonSideColor = floatArrayOf(0.2f, 0.4f, 0.6f, 1f),
            toonHighlight = 0.7f, outlineColor = floatArrayOf(0f, 0.5f, 1f, 1f), outlineWidth = 12.5f,
        )
        val f = info.toFields()
        assertEquals(1f, f[35])
        assertEquals(0f, f[36])
        assertEquals(12.5f, f[44])
        val back = Text3DInfo.of("Pop", f)
        assertTrue(back.cartoon)
        assertFalse(back.toonSideAuto)
        assertEquals(0.7f, back.toonHighlight)
        assertEquals(12.5f, back.outlineWidth)
        assertArrayEquals(floatArrayOf(0.2f, 0.4f, 0.6f, 1f), back.toonSideColor, 0f)
        assertArrayEquals(floatArrayOf(0f, 0.5f, 1f, 1f), back.outlineColor, 0f)
        assertTrue(back.sameAs(info))
        assertFalse(back.sameAs(info.copy(outlineWidth = 4f)))
    }

    @Test fun anOldThirtyFiveFieldArrayReadsAsStandard() {
        val old = base().toFields().copyOf(35)
        val info = Text3DInfo.of("Pop", old)
        assertFalse(info.cartoon)
        assertTrue(info.toonSideAuto)
        assertEquals(8f, info.outlineWidth)
    }

    @Test fun theGlowFieldsRoundTripAndAnOlderArrayKeepsTheDefaults() {
        val info = base().copy(
            style = Text3DInfo.STYLE_GLOW, glowColor = floatArrayOf(.1f, .2f, .3f, 1f), glowEdgeColor = floatArrayOf(.4f, .5f, .6f, 1f),
            glowSize = 1.5f, glowStrength = .25f, dropLength = 9f, dropAngle = -40f,
        )
        val f = info.toFields()
        assertArrayEquals(floatArrayOf(.1f, .2f, .3f, .4f, .5f, .6f, 1.5f, .25f, 9f, -40f), f.copyOfRange(52, 62), 0f)
        val back = Text3DInfo.of("Pop", f)
        assertTrue(back.glow && back.flat && !back.cartoon)
        assertTrue(back.sameAs(info))
        assertFalse(back.sameAs(info.copy(dropLength = 0f)))
        assertEquals(.75f, Text3DInfo.of("Pop", f.copyOf(52)).glowSize)
    }

    @Test fun theRowShowsTheNewStylesFirstAndOnlyOnText() {
        assertEquals(listOf(Text3DPreset.Glow, Text3DPreset.GlowBlock), Text3DPreset.shown(true).take(2))
        assertEquals(Text3DPreset.entries.toSet(), Text3DPreset.shown(true).toSet())
        assertTrue(Text3DPreset.shown(false).none { it.textOnly })
        assertEquals(16, Text3DPreset.Glow.ordinal)
        assertEquals(17, Text3DPreset.GlowBlock.ordinal)
    }

    @Test fun theCartoonPresetHasTheEngineIndex() {
        assertEquals(Text3DInfo.PRESET_CARTOON, Text3DPreset.Cartoon.ordinal)
    }
}
