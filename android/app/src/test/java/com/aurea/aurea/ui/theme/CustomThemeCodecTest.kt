package com.aurea.aurea.ui.theme

import org.json.JSONObject
import org.junit.Assert.assertEquals
import org.junit.Assert.assertNull
import org.junit.Assert.assertTrue
import org.junit.Test
import java.util.Base64

/**
 * F13 (1.2.0): os formatos dos temas personalizados ([CustomThemeCodec]). O
 * mesmo JSON é lido e escrito pelo `CustomThemeCodec` do iOS (CustomThemes.swift).
 */
class CustomThemeCodecTest {
    private val sample = CustomTheme(
        id = "tabc123", name = "Meu tema", base = "midnight",
        primary = 0xFF0A84FF.toInt(), secondary = 0xFFB45A1E.toInt(),
        image = "tabc123-1.jpg", imageTone = 0xFFC8C8C8.toInt(), blur = 20, dim = 55,
    )

    @Test fun listRoundTrips() {
        val json = CustomThemeCodec.encodeList(listOf(sample))
        assertEquals(listOf(sample), CustomThemeCodec.decodeList(json))
        val o = JSONObject(json)
        assertEquals(1, o.getInt("version"))
        val t = o.getJSONArray("themes").getJSONObject(0)
        assertEquals("#0A84FF", t.getString("primary"))
        assertEquals("#B45A1E", t.getString("secondary"))
        assertEquals("#C8C8C8", t.getString("imageTone"))
    }

    @Test fun brokenEntriesAreSkippedNotFatal() {
        assertTrue(CustomThemeCodec.decodeList(null).isEmpty())
        assertTrue(CustomThemeCodec.decodeList("{oops").isEmpty())
        val json = """{"version":1,"themes":[
            {"id":"a","name":"Ok","base":"aurea","primary":"#112233","secondary":"#445566"},
            {"id":"b","name":"Sem cor","base":"aurea"},
            {"id":"a","name":"Repetido","base":"aurea","primary":"#112233"},
            {"id":"../x","name":"Id ruim","primary":"#112233"},
            {"id":"c","name":"Fora da faixa","base":"nada","primary":"abcdef","blur":999,"dim":-4,"image":"../../etc"}
        ]}"""
        val list = CustomThemeCodec.decodeList(json)
        assertEquals(listOf("a", "c"), list.map { it.id })
        val c = list[1]
        assertEquals("amoled", c.base)
        assertEquals(0xFFABCDEF.toInt(), c.primary)
        assertEquals(c.primary, c.secondary)
        assertEquals(CustomThemeCodec.MAX_BLUR, c.blur)
        assertEquals(0, c.dim)
        assertNull(c.image)
    }

    @Test fun fileRoundTripsWithImage() {
        val bytes = byteArrayOf(-1, -40, -1, 1, 2, 3)
        val json = CustomThemeCodec.encodeFile(sample, Base64.getEncoder().encodeToString(bytes))
        val o = JSONObject(json)
        assertEquals("aurea.theme", o.getString("format"))
        assertTrue(!o.has("id") && !o.has("imageTone"))
        val imported = CustomThemeCodec.decodeFile(json, "tnew", "Aurea") { Base64.getDecoder().decode(it) }!!
        assertEquals(sample.copy(id = "tnew", image = null, imageTone = null), imported.theme)
        assertTrue(bytes.contentEquals(imported.imageBytes))
    }

    @Test fun foreignOrFutureFilesAreRejected() {
        val decode: (String) -> ByteArray? = { Base64.getDecoder().decode(it) }
        assertNull(CustomThemeCodec.decodeFile("not json", "t", "A", decode))
        assertNull(CustomThemeCodec.decodeFile("""{"format":"other","version":1,"primary":"#112233"}""", "t", "A", decode))
        assertNull(CustomThemeCodec.decodeFile("""{"format":"aurea.theme","version":99,"primary":"#112233"}""", "t", "A", decode))
        assertNull(CustomThemeCodec.decodeFile("""{"format":"aurea.theme","version":1,"primary":"red"}""", "t", "A", decode))
        // Imagem ilegível: o tema entra sem imagem.
        val noImage = CustomThemeCodec.decodeFile("""{"format":"aurea.theme","version":1,"primary":"#112233","image":"@@@"}""", "t", "A", decode)!!
        assertNull(noImage.imageBytes)
        assertEquals("A", noImage.theme.name)
    }

    @Test fun namesAreCleaned() {
        assertEquals("Fallback", CustomThemeCodec.cleanName("   ", "Fallback"))
        assertEquals("a b", CustomThemeCodec.cleanName(" a\nb ", "F"))
        assertEquals(CustomThemeCodec.MAX_NAME, CustomThemeCodec.cleanName("x".repeat(100), "F").length)
    }

    @Test fun newIdAvoidsTakenIds() {
        val first = CustomThemeCodec.newId(emptyList(), seed = 42)
        val second = CustomThemeCodec.newId(listOf(first), seed = 42)
        assertTrue(first != second && first.matches(Regex("t[0-9a-z]+")))
    }
}
