package com.aurea.aurea.i18n

import com.aurea.aurea.ui.i18n.AppLanguage
import java.util.Locale
import org.junit.Assert.assertFalse
import org.junit.Assert.assertTrue
import org.junit.Test

class AppLanguageTest {
    @Test fun followsSimplifiedChineseSystemLocales() {
        for (tag in listOf("zh", "zh-Hans", "zh-CN", "zh-SG", "zh-Hans-HK", "zh-CN-u-nu-latn")) {
            assertTrue(tag, AppLanguage.usesSimplifiedChinese(Locale.forLanguageTag(tag)))
        }
    }

    @Test fun keepsTraditionalChineseAndOtherScriptsDistinct() {
        for (tag in listOf("zh-Hant", "zh-HK", "zh-TW", "zh-MO", "zh-Hant-CN", "zh-Latn", "en-CN")) {
            assertFalse(tag, AppLanguage.usesSimplifiedChinese(Locale.forLanguageTag(tag)))
        }
    }
}
