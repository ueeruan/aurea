package com.aurea.aurea.editor

import org.junit.Assert.assertArrayEquals
import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertNull
import org.junit.Assert.assertTrue
import org.junit.Test

/** 1.2.5: Personalizar o app › Fonte e fundo — gravação, regras das medidas e recorte do fundo. */
class AppAppearanceTest {

    private fun roundTrip(a: AppAppearance): AppAppearance {
        val saved = a.encode()
        return AppAppearance.decode { saved[it] }
    }

    @Test fun nothingSavedIsTheDefault() {
        val a = AppAppearance.decode { null }
        assertTrue(a.isDefault)
        assertTrue(a.font.isDefault)
        assertFalse(a.backdrop.hasImage)
        assertFalse(a.backdrop.shows(AppBackdropSurface.Timeline))
    }

    @Test fun choicesSurviveTheRoundTrip() {
        val bundled = AppAppearance(font = UiFontChoice(UiFontKind.Bundled, "nunito"))
        assertEquals(bundled, roundTrip(bundled))
        val imported = AppAppearance(
            font = UiFontChoice(UiFontKind.Imported, "Minha Fonte", listOf("/a/Minha-Regular.ttf", "/a/Minha-Bold.ttf")),
            backdrop = AppBackdrop(file = "fundo-123.jpg", timeline = true, graph = false, opacity = 0.42f),
        )
        assertEquals(imported, roundTrip(imported))
        assertTrue(imported.backdrop.shows(AppBackdropSurface.Timeline))
        assertFalse(imported.backdrop.shows(AppBackdropSurface.Graph))
    }

    @Test fun unknownOrBrokenValuesFallBackToTheDefault() {
        val saved = mapOf(
            AppAppearance.KEY_SCHEMA to "1",
            AppAppearance.KEY_FONT_KIND to "bundled",
            AppAppearance.KEY_FONT_ID to "nao-existe",
            AppAppearance.KEY_BG_FILE to "../../etc/passwd",
            AppAppearance.KEY_BG_OPACITY to "7",
        )
        val a = AppAppearance.decode { saved[it] }
        assertTrue(a.font.isDefault)
        assertNull(a.backdrop.file)
        assertEquals(AppBackdropRules.MAX_OPACITY, a.backdrop.opacity, 0f)
        // Importada sem arquivo: volta à padrão.
        val noFile = mapOf(AppAppearance.KEY_SCHEMA to "1", AppAppearance.KEY_FONT_KIND to "imported", AppAppearance.KEY_FONT_ID to "X")
        assertTrue(AppAppearance.decode { noFile[it] }.font.isDefault)
    }

    @Test fun fontRulesKeepReasonableMetrics() {
        // Medidas das fontes do app (fontTools, relativas à Roboto).
        assertTrue(AppFontRules.fits(1.000f, 1.172f))   // Roboto
        assertTrue(AppFontRules.fits(0.847f, 1.200f))   // Barlow Semi Condensed
        assertTrue(AppFontRules.fits(1.141f, 1.219f))   // Montserrat SemiBold
        assertTrue(AppFontRules.fits(1.039f, 1.364f))   // Nunito SemiBold
        assertFalse(AppFontRules.fits(0.667f, 1.252f))  // manuscrita fina
        assertFalse(AppFontRules.fits(0.893f, 1.505f))  // título alto
        assertFalse(AppFontRules.fits(Float.NaN, 1.2f))
    }

    @Test fun importedFacesGroupByFamilyRegularFirst() {
        val faces = listOf(
            ImportedFace("Beta", 700, false, "/f/beta-bold.ttf"),
            ImportedFace("Beta", 400, true, "/f/beta-italic.ttf"),
            ImportedFace("Beta", 400, false, "/f/beta-regular.ttf"),
            ImportedFace("alfa", 300, false, "/f/alfa-light.ttf"),
            ImportedFace("", 400, false, "/f/sem-nome.ttf"),
        )
        val out = AppAppearance.importedFamilies(faces)
        assertEquals(listOf("alfa", "Beta"), out.map { it.id })
        assertEquals(listOf("/f/beta-regular.ttf", "/f/beta-bold.ttf", "/f/beta-italic.ttf"), out[1].paths)
        assertTrue(out.all { it.kind == UiFontKind.Imported })
    }

    @Test fun cropFillsWithoutDistortion() {
        // Imagem larga num destino quadrado: corta as laterais.
        assertArrayEquals(intArrayOf(280, 0, 720, 720), AppBackdropRules.cropRect(1280, 720, 300f, 300f))
        // Imagem alta num destino largo: corta em cima e embaixo.
        assertArrayEquals(intArrayOf(0, 320, 720, 640), AppBackdropRules.cropRect(720, 1280, 900f, 800f))
        assertTrue(AppBackdropRules.validName("fundo-1734700000000.jpg"))
        assertFalse(AppBackdropRules.validName("fundo-1.png"))
    }
}
