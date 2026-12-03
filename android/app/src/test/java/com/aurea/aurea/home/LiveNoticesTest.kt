package com.aurea.aurea.home

import org.junit.Assert.assertEquals
import org.junit.Assert.assertTrue
import org.junit.Test
import java.time.Instant

class LiveNoticesTest {
    @Test fun legacyPortugueseBannerIsOnlyShownInPortuguese() {
        val json = """[{"id":"home","texto":"Siga o Aurea"}]"""

        assertEquals("Siga o Aurea", LiveNotices.parse(json, "pt-BR").single().text)
        assertTrue(listOf("en-US", "hi", "id", "zh-Hans").all { LiveNotices.parse(json, it).isEmpty() })
    }

    @Test fun usesSimplifiedChineseAliasAndKeepsScriptDistinct() {
        val json = """
            [{"id":"home","texto":"Siga o Aurea","traducoes":{"zh-CN":"关注 Aurea","zh-Hant":"追蹤 Aurea"}},
             {"id":"traditional","texto":"Siga o Aurea","traducoes":{"zh-TW":"追蹤 Aurea"}}]
        """.trimIndent()

        assertEquals("关注 Aurea", LiveNotices.parse(json, "zh-Hans").single().text)
    }

    @Test fun prefersSelectedLocaleAndFallsBackToEnglish() {
        val json = """
            [{"id":"home","texto":"Siga o Aurea","traducoes":{
                "en-US":"Follow Aurea","hi":"Aurea को फ़ॉलो करें","id":"Ikuti Aurea","pt":"Acompanhe o Aurea"
            }}]
        """.trimIndent()

        assertEquals("Aurea को फ़ॉलो करें", LiveNotices.parse(json, "hi-IN").single().text)
        assertEquals("Ikuti Aurea", LiveNotices.parse(json, "in-ID").single().text)
        assertEquals("Follow Aurea", LiveNotices.parse(json, "en-GB").single().text)
        assertEquals("Follow Aurea", LiveNotices.parse(json, "es").single().text)
        assertEquals("Siga o Aurea", LiveNotices.parse(json, "pt-BR").single().text)
    }

    @Test fun respectsDeclaredSourceAndPreservesUrgentLegacyNotice() {
        val json = """
            [{"id":"english","idioma":"en","texto":"Update available"},
             {"id":"incident","texto":"Manutenção","nivel":"problema","popup":true,
              "link":"https://example.com/status","ate":"2030-01-02T03:04:05Z"}]
        """.trimIndent()

        val notices = LiveNotices.parse(json, "hi")
        assertEquals("Update available", notices.first().text)
        val incident = notices.last()
        assertEquals("Manutenção", incident.text)
        assertEquals("https://example.com/status", incident.link)
        assertEquals(Instant.parse("2030-01-02T03:04:05Z"), incident.expires)
        assertTrue(incident.popup)
    }
}
