package com.aurea.aurea.ui.theme

import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertTrue
import org.junit.Test

/**
 * F13 (1.2.0): a matemática de contraste dos temas personalizados
 * ([ThemeContrast]). Mesmos casos do `ThemeContrast` do iOS (CustomThemes.swift).
 */
class ThemeContrastTest {
    private val black = 0xFF000000.toInt()
    private val white = 0xFFFFFFFF.toInt()

    @Test fun ratioMatchesWcagReferenceValues() {
        assertEquals(21.0, ThemeContrast.ratio(white, black), 1e-9)
        assertEquals(1.0, ThemeContrast.ratio(0xFF336699.toInt(), 0xFF336699.toInt()), 1e-9)
        // #777777 sobre branco: 4,48:1 (o cinza clássico que reprova por pouco).
        assertEquals(4.48, ThemeContrast.ratio(0xFF777777.toInt(), white), 0.01)
        // A ordem não importa.
        assertEquals(ThemeContrast.ratio(0xFF0A84FF.toInt(), black), ThemeContrast.ratio(black, 0xFF0A84FF.toInt()), 1e-12)
    }

    @Test fun everyBuiltInThemeIsLegibleAsItShips() {
        // Um tema novo nasce com as cores da base: nenhum tema pronto pode avisar.
        val bases = listOf(
            intArrayOf(0xFF0A84FF.toInt(), 0xFF0A84FF.toInt(), black, 0xFF121214.toInt()),            // AMOLED
            intArrayOf(0xFF6FAED9.toInt(), 0xFF245D8C.toInt(), 0xFF0F141A.toInt(), 0xFF151C24.toInt()), // Aurea
            intArrayOf(0xFFB8FF3D.toInt(), 0xFFB8FF3D.toInt(), 0xFF12151A.toInt(), 0xFF171C23.toInt()), // Old Aurea
            intArrayOf(0xFF7DB8E6.toInt(), 0xFF2C66A0.toInt(), black, 0xFF0B0D10.toInt()),            // Midnight
            intArrayOf(0xFFB7C4D3.toInt(), 0xFF566273.toInt(), 0xFF16181C.toInt(), 0xFF1D2025.toInt()), // Graphite
            intArrayOf(0xFF5BD6A8.toInt(), 0xFF1C7A5E.toInt(), 0xFF0B1411.toInt(), 0xFF111D19.toInt()), // Emerald
            intArrayOf(0xFFB9A2FF.toInt(), 0xFF6246B8.toInt(), 0xFF110E19.toInt(), 0xFF181423.toInt()), // Amethyst
            intArrayOf(0xFFFFB060.toInt(), 0xFFB45A1E.toInt(), 0xFF15100C.toInt(), 0xFF1E1712.toInt()), // Sunset
        )
        bases.forEach { (p, s, bg, sf) ->
            val checks = ThemeContrast.evaluate(ThemeContrast.Input(p, s, bg, sf))
            assertTrue(checks.joinToString { "${it.id}=${it.ratio}" }, checks.all { it.ok })
        }
    }

    @Test fun darkPrimaryOnDarkThemeFailsAndFixKeepsTheHue() {
        val input = ThemeContrast.Input(primary = 0xFF1A2A6C.toInt(), secondary = 0xFF245D8C.toInt(), background = black, surface = 0xFF121214.toInt())
        val before = ThemeContrast.evaluate(input)
        assertFalse(before.first { it.id == ThemeContrast.PRIMARY_TEXT }.ok)
        val fixed = ThemeContrast.fix(input)
        assertTrue(ThemeContrast.legible(fixed))
        // Só a luminosidade mudou: a matiz da pessoa fica (±2° pelo arredondamento em 8 bits).
        val h0 = ThemeContrast.toHsl(input.primary)[0]
        val h1 = ThemeContrast.toHsl(fixed.primary)[0]
        assertEquals(h0, h1, 2.0)
        // Ficou mais clara (o fundo é escuro).
        assertTrue(ThemeContrast.luminance(fixed.primary) > ThemeContrast.luminance(input.primary))
        // A secundária já passava: não muda.
        assertEquals(input.secondary, fixed.secondary)
    }

    @Test fun fixDoesNothingWhenEverythingPasses() {
        val input = ThemeContrast.Input(0xFF6FAED9.toInt(), 0xFF245D8C.toInt(), 0xFF0F141A.toInt(), 0xFF151C24.toInt(), imageSample = 0xFF202020.toInt(), dimPercent = 40)
        assertTrue(ThemeContrast.legible(input))
        assertEquals(input, ThemeContrast.fix(input))
    }

    @Test fun inkPrefersTheLightTextAndFallsBackToDark() {
        assertEquals(ThemeContrast.LIGHT_INK, ThemeContrast.inkOn(0xFF245D8C.toInt()))
        // Amarelo: só a tinta escura lê.
        assertEquals(ThemeContrast.DARK_INK, ThemeContrast.inkOn(0xFFFFE14D.toInt()))
        // O laranja do Sunset com texto claro dá 4,4999:1 — passa pela folga.
        assertEquals(ThemeContrast.LIGHT_INK, ThemeContrast.inkOn(0xFFB45A1E.toInt()))
    }

    @Test fun midToneSecondaryIsNudgedUntilSomeInkReads() {
        // Na faixa do meio nenhuma das duas tintas chega a 4,5:1.
        val mid = 0xFF777777.toInt()
        val ink = ThemeContrast.inkOn(mid)
        assertFalse(ThemeContrast.passes(ThemeContrast.ratio(ink, mid), ThemeContrast.TEXT))
        val fixed = ThemeContrast.fix(ThemeContrast.Input(0xFF6FAED9.toInt(), mid, black, 0xFF121214.toInt()))
        assertTrue(ThemeContrast.passes(ThemeContrast.ratio(ThemeContrast.inkOn(fixed.secondary), fixed.secondary), ThemeContrast.TEXT))
    }

    @Test fun brightImageNeedsTheSmallestDimThatReads() {
        val need = ThemeContrast.minDimPercent(white, black, ThemeContrast.LIGHT_INK, ThemeContrast.TEXT)
        assertTrue(need in 1..ThemeContrast.MAX_DIM)
        assertTrue(ThemeContrast.passes(ThemeContrast.ratio(ThemeContrast.LIGHT_INK, ThemeContrast.dimmed(white, black, need)), ThemeContrast.TEXT))
        assertFalse(ThemeContrast.passes(ThemeContrast.ratio(ThemeContrast.LIGHT_INK, ThemeContrast.dimmed(white, black, need - 1)), ThemeContrast.TEXT))
        // Uma imagem preta já lê sem véu.
        assertEquals(0, ThemeContrast.minDimPercent(black, black, ThemeContrast.LIGHT_INK, ThemeContrast.TEXT))
        // Véu da cor do texto nunca resolve.
        assertEquals(-1, ThemeContrast.minDimPercent(white, ThemeContrast.LIGHT_INK, ThemeContrast.LIGHT_INK, ThemeContrast.TEXT))

        val input = ThemeContrast.Input(0xFF0A84FF.toInt(), 0xFF0A84FF.toInt(), black, 0xFF121214.toInt(), imageSample = white, dimPercent = 10)
        assertFalse(ThemeContrast.evaluate(input).first { it.id == ThemeContrast.IMAGE_TEXT }.ok)
        val fixed = ThemeContrast.fix(input)
        assertEquals(need, fixed.dimPercent)
        assertTrue(ThemeContrast.legible(fixed))
    }

    @Test fun imageChecksOnlyExistWithAnImage() {
        val ids = ThemeContrast.evaluate(ThemeContrast.Input(0xFF6FAED9.toInt(), 0xFF245D8C.toInt(), black, black)).map { it.id }
        assertEquals(listOf(ThemeContrast.PRIMARY_TEXT, ThemeContrast.ON_PRIMARY, ThemeContrast.ON_SECONDARY), ids)
        val withImage = ThemeContrast.evaluate(ThemeContrast.Input(0xFF6FAED9.toInt(), 0xFF245D8C.toInt(), black, black, white, 50)).map { it.id }
        assertEquals(listOf(ThemeContrast.PRIMARY_TEXT, ThemeContrast.PRIMARY_IMAGE, ThemeContrast.ON_PRIMARY,
            ThemeContrast.ON_SECONDARY, ThemeContrast.IMAGE_TEXT), withImage)
    }

    @Test fun brightSampleIsTheNinetiethPercentile() {
        // 10 pixels do preto ao branco: o percentil 90 (índice 8) é o penúltimo.
        val ramp = IntArray(10) { i -> val v = i * 255 / 9; (0xFF shl 24) or (v shl 16) or (v shl 8) or v }
        assertEquals(ramp[8], ThemeContrast.brightSample(ramp.reversedArray()))
    }

    @Test fun hslRoundTripsAndDisplayTruncates() {
        listOf(0xFF0A84FF.toInt(), 0xFFB45A1E.toInt(), 0xFF808080.toInt(), 0xFFB8FF3D.toInt()).forEach { c ->
            val hsl = ThemeContrast.toHsl(c)
            assertEquals(c, ThemeContrast.fromHsl(hsl[0], hsl[1], hsl[2]))
        }
        assertEquals(4.4, ThemeContrast.display(4.4999), 1e-9)
        assertEquals(21.0, ThemeContrast.display(21.0), 1e-9)
    }
}
