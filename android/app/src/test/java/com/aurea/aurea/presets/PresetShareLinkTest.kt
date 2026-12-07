package com.aurea.aurea.presets

import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertNull
import org.junit.Assert.assertTrue
import org.junit.Test

/** 1.1.5: o que o leitor de QR e o link de fora aceitam como preset (par do teste do Worker). */
class PresetShareLinkTest {
    private val id = "ab23cd45ef"

    @Test fun acceptsTheAppLinkThePublicPageAndTheBareCode() {
        assertEquals(id, PresetShareLink.idFrom("aurea://preset/$id"))
        assertEquals(id, PresetShareLink.idFrom("https://aurea-ai-discovery.aureaapp.workers.dev/p/$id"))
        assertEquals(id, PresetShareLink.idFrom("https://aureaeditor.com/p/$id/"))
        assertEquals(id, PresetShareLink.idFrom("  ${id.uppercase()}  "))
        assertEquals(id, PresetShareLink.idFrom(PresetShareLink.appLink(id)))
    }

    @Test fun refusesOtherSitesPathsAndAlphabets() {
        assertNull(PresetShareLink.idFrom("https://evil.example/p/$id"))
        assertNull(PresetShareLink.idFrom("http://aureaeditor.com/p/$id"))
        assertNull(PresetShareLink.idFrom("https://user@aureaeditor.com/p/$id"))
        assertNull(PresetShareLink.idFrom("https://aureaeditor.com/x/$id"))
        assertNull(PresetShareLink.idFrom("aurea://mcp/pair?code=ABCD-2345"))
        assertNull(PresetShareLink.idFrom("aurea://preset/ab0dcd45ef"))   // 0 não existe no alfabeto
        assertNull(PresetShareLink.idFrom("aurea://preset/$id/extra"))
        assertNull(PresetShareLink.idFrom(""))
        assertNull(PresetShareLink.idFrom(null))
    }

    @Test fun deepLinksNeverTakeABareCode() {
        assertNull(PresetShareLink.idFrom(id, allowBareId = false))
        assertEquals(id, PresetShareLink.idFrom("aurea://preset/$id", allowBareId = false))
    }

    @Test fun onlyEnginePresetsOfTheFiveKindsAreShareable() {
        assertTrue(PresetShareApi.shareable("""{"aurea_preset":1,"kind":"effects","name":"A","effects":[]}"""))
        assertTrue(PresetShareApi.shareable("""{"aurea_preset":1,"kind":"curve","name":"B"}"""))
        assertFalse(PresetShareApi.shareable("""{"aurea_preset":2,"kind":"effects"}"""))
        assertFalse(PresetShareApi.shareable("""{"aurea_preset":1,"kind":"project"}"""))
        assertFalse(PresetShareApi.shareable("""[1,2]"""))
        assertFalse(PresetShareApi.shareable(null))
        val big = """{"aurea_preset":1,"kind":"text","blob":"${"x".repeat(PresetShareApi.MAX_PRESET_BYTES)}"}"""
        assertFalse(PresetShareApi.shareable(big))
    }
}
