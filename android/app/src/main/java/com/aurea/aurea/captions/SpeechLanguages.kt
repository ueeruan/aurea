package com.aurea.aurea.captions

import android.content.Context
import android.content.res.Resources
import com.aurea.aurea.ui.i18n.AppLanguage
import java.text.Normalizer
import java.util.Locale

/**
 * Idiomas dos modelos Whisper multilíngues Tiny, Base e Small.
 * Os identificadores do modelo são iguais aos de CaptionLanguages no iOS.
 */
object SpeechLanguages {
    val codes = listOf(
        "pt", "en", "es", "ru", "hi", "ar", "id", "fr", "de", "it", "ja", "ko", "zh", "tr",
        "af", "am", "as", "az", "ba", "be", "bg", "bn", "bo", "br", "bs", "ca", "cs", "cy", "da", "el", "et", "eu",
        "fa", "fi", "fo", "gl", "gu", "ha", "haw", "he", "hr", "ht", "hu", "hy", "is", "jw", "ka", "kk", "km", "kn",
        "la", "lb", "ln", "lo", "lt", "lv", "mg", "mi", "mk", "ml", "mn", "mr", "ms", "mt", "my", "ne", "nl", "nn",
        "no", "oc", "pa", "pl", "ps", "ro", "sa", "sd", "si", "sk", "sl", "sn", "so", "sq", "sr", "su", "sv", "sw",
        "ta", "te", "tg", "th", "tk", "tl", "tt", "uk", "ur", "uz", "vi", "yi", "yo",
    )

    private val names = mapOf(
        "pt" to "Português", "en" to "English", "es" to "Español", "ru" to "Русский", "hi" to "हिन्दी",
        "ar" to "العربية", "id" to "Bahasa Indonesia", "fr" to "Français", "de" to "Deutsch", "it" to "Italiano",
        "ja" to "日本語", "ko" to "한국어", "zh" to "中文", "tr" to "Türkçe",
    )

    private val localeAliases = mapOf("fil" to "tl", "in" to "id", "iw" to "he", "ji" to "yi", "jv" to "jw", "nb" to "no")
    private val marks = "\\p{M}+".toRegex()

    private fun locale(code: String): Locale = Locale.forLanguageTag(if (code == "jw") "jv" else code)

    fun canonicalCode(tag: String?): String? {
        val language = tag?.substringBefore('-')?.substringBefore('_')?.lowercase(Locale.ROOT) ?: return null
        return (localeAliases[language] ?: language).takeIf { it in codes }
    }

    fun endonym(code: String): String {
        val locale = locale(code)
        return names[code] ?: locale.getDisplayLanguage(locale).replaceFirstChar { it.titlecase(locale) }
    }

    fun searchKey(value: String): String = Normalizer.normalize(value.trim(), Normalizer.Form.NFD)
        .replace(marks, "").lowercase(Locale.ROOT)

    /** Nome no idioma do app, para o leitor de tela ("Japonês"), junto do nome nativo. */
    fun spoken(app: Locale, code: String): String {
        val local = locale(code).getDisplayLanguage(app).replaceFirstChar { it.titlecase(app) }
        val name = endonym(code)
        return if (local.isBlank() || local.equals(name, ignoreCase = true)) name else "$local ($name)"
    }

    /**
     * Padrão: o idioma escolhido no app ou, seguindo o sistema, o do aparelho —
     * quando o Whisper o tem. Nulo = detectar automaticamente.
     */
    fun preferred(context: Context): String? {
        val device = Resources.getSystem().configuration.locales[0]
        return canonicalCode(AppLanguage.current(context).tag) ?: canonicalCode(device?.language)
    }
}
