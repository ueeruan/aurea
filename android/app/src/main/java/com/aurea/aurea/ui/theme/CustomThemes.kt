package com.aurea.aurea.ui.theme

import androidx.compose.ui.graphics.Color
import androidx.compose.ui.graphics.toArgb
import org.json.JSONArray
import org.json.JSONObject
import java.util.Locale

// =============================================================================
// F13 (1.2.0) — TEMAS PERSONALIZADOS: o modelo e os formatos (par exato de
// CustomThemes.swift; mesmo JSON nas duas plataformas).
//
// Um tema próprio = um tema pronto de BASE (fundos, superfícies, textos) + a cor
// PRIMÁRIA (o `accent`: destaques, ícones acesos, o "+") + a SECUNDÁRIA (o
// `brand`: botão principal, segmento ativo, pílula escolhida) + uma imagem de
// fundo opcional (só Home e Ajustes) com desfoque e escurecimento. Temas para
// todos (sem paywall). Quem não cria tema vê exatamente o app de hoje: nada aqui
// roda sem um tema próprio escolhido.
//
// GUARDADO (SharedPreferences "aurea.home" / UserDefaults), chave
// "tema.custom" no Android e "aurea.theme.custom" no iOS, valor:
//   {"version":1,"themes":[{"id":"t1a2b3c","name":"Meu tema","base":"amoled",
//     "primary":"#0A84FF","secondary":"#0A84FF","image":"t1a2b3c-1702.jpg",
//     "imageTone":"#C8C8C8","blur":12,"dim":40}]}
// A escolha continua na chave do tema de sempre ("tema" / "aurea.theme"), com
// o valor "custom:<id>". Uma versão antiga lê "custom:…" como id desconhecido e
// cai no AMOLED, sem quebrar.
//
// ARQUIVO .aureatheme (exportar/importar; JSON UTF-8):
//   {"format":"aurea.theme","version":1,"name":"…","base":"amoled",
//    "primary":"#RRGGBB","secondary":"#RRGGBB","blur":12,"dim":40,
//    "image":"<JPEG em base64, lado maior ≤ 1600 px>"}   ← "image" opcional
// Na importação tudo é conferido (cores, base, faixas, tamanho) e o contraste
// é ajustado antes de guardar: um arquivo de fora nunca deixa o app ilegível.
// =============================================================================

/** Um tema próprio. [image] = nome do arquivo na pasta de temas do app (nulo = sem imagem). */
data class CustomTheme(
    val id: String,
    val name: String,
    val base: String,
    val primary: Int,
    val secondary: Int,
    val image: String? = null,
    /** Cor de risco da imagem (percentil 90 de luminância), para o contraste sem decodificar. */
    val imageTone: Int? = null,
    val blur: Int = CustomThemeCodec.DEFAULT_BLUR,
    val dim: Int = CustomThemeCodec.DEFAULT_DIM,
) {
    /** O id salvo na chave do tema ("custom:<id>"). */
    val themeId: String get() = CustomThemeCodec.PREFIX + id

    /** O que a verificação de contraste precisa (fundo e folha da base). */
    fun contrastInput(): ThemeContrast.Input {
        val b = AureaPalette.of(base)
        return ThemeContrast.Input(primary, secondary, b.background.toArgb(), b.surface.toArgb(), imageTone, dim)
    }

    /** As cores e o escurecimento ajustados pelo [ThemeContrast.fix] (o que já passa não muda). */
    fun legible(): CustomTheme {
        val fixed = ThemeContrast.fix(contrastInput())
        return copy(primary = fixed.primary, secondary = fixed.secondary, dim = fixed.dimPercent)
    }

    /**
     * A paleta do tema: a base com a primária no `accent` e a secundária no
     * `brand`; os tons "apagados" e a tinta sobre as cores saem delas (a tinta
     * pelo [ThemeContrast.inkOn], sempre legível). Os papéis da Home, dos
     * painéis e dos diálogos derivam sozinhos (o `copy` recalcula).
     */
    fun palette(): AureaPalette {
        val b = AureaPalette.of(base)
        val bg = b.background.toArgb()
        val keyframe = ThemeContrast.blend(0xFFFFFFFF.toInt(), primary, 0.4)
        return b.copy(
            id = themeId,
            accent = Color(ThemeContrast.opaque(primary)),
            brand = Color(ThemeContrast.opaque(secondary)),
            keyframe = Color(keyframe),
            brandDeep = Color(ThemeContrast.blend(secondary, 0xFF000000.toInt(), 0.5)),
            accentDim = Color(ThemeContrast.blend(primary, bg, 0.24)),
            keyframeDim = Color(ThemeContrast.blend(keyframe, bg, 0.24)),
            actionDim = Color(ThemeContrast.blend(secondary, bg, 0.28)),
            onAccent = Color(ThemeContrast.inkOn(primary)),
            onBrand = Color(ThemeContrast.inkOn(secondary)),
        )
    }
}

/** Um tema lido de um .aureatheme: o tema (id novo, sem imagem gravada) e a imagem em bytes. */
class ImportedTheme(val theme: CustomTheme, val imageBytes: ByteArray?)

/** Ler e escrever os dois formatos (preferências e .aureatheme). Puro: só org.json. */
object CustomThemeCodec {
    const val PREFIX = "custom:"
    const val VERSION = 1
    const val FORMAT = "aurea.theme"
    const val EXTENSION = "aureatheme"
    const val DEFAULT_BLUR = 12
    const val DEFAULT_DIM = 40
    const val MAX_BLUR = 40
    const val MAX_NAME = 40
    /** Lado maior da imagem guardada e exportada (JPEG). */
    const val MAX_IMAGE_SIDE = 1600
    /** Maior .aureatheme aceito na importação (a imagem de 1600 px cabe com folga). */
    const val MAX_FILE_BYTES = 8 * 1024 * 1024
    /** Ids dos temas prontos aceitos como base (os mesmos de [AureaPalette.all]). */
    val BASES = listOf("night", "amoled", "aurea", "old_aurea", "midnight", "graphite", "emerald", "amethyst", "sunset")

    fun hex(argb: Int): String = String.format(Locale.ROOT, "#%06X", argb and 0xFFFFFF)

    /** "#RRGGBB" (ou "RRGGBB") → ARGB opaco; qualquer outra coisa → nulo. */
    fun parseHex(text: String?): Int? {
        val t = text?.trim()?.removePrefix("#") ?: return null
        if (t.length != 6 || !t.all { it in '0'..'9' || it in 'a'..'f' || it in 'A'..'F' }) return null
        return (0xFF shl 24) or t.toInt(16)
    }

    /** Nome limpo: sem quebras de linha, aparado, no máximo [MAX_NAME] letras; vazio = [fallback]. */
    fun cleanName(name: String?, fallback: String): String {
        val t = name.orEmpty().replace(Regex("[\\p{Cntrl}]"), " ").trim().take(MAX_NAME).trim()
        return t.ifEmpty { fallback }
    }

    fun cleanBase(base: String?): String = base?.takeIf { it in BASES } ?: "amoled"

    /** Nome de arquivo seguro (a imagem fica na pasta de temas; nada de "../"). */
    fun cleanImageName(name: String?): String? =
        name?.takeIf { it.matches(Regex("[A-Za-z0-9._-]{1,80}")) && !it.startsWith(".") }

    private fun JSONObject.write(t: CustomTheme): JSONObject = apply {
        put("name", t.name)
        put("base", t.base)
        put("primary", hex(t.primary))
        put("secondary", hex(t.secondary))
        put("blur", t.blur)
        put("dim", t.dim)
    }

    private fun read(o: JSONObject, id: String, fallbackName: String): CustomTheme? {
        val primary = parseHex(o.optString("primary", "")) ?: return null
        val secondary = parseHex(o.optString("secondary", "")) ?: primary
        return CustomTheme(
            id = id,
            name = cleanName(o.optString("name", ""), fallbackName),
            base = cleanBase(o.optString("base", "")),
            primary = primary,
            secondary = secondary,
            blur = o.optInt("blur", DEFAULT_BLUR).coerceIn(0, MAX_BLUR),
            dim = o.optInt("dim", DEFAULT_DIM).coerceIn(0, ThemeContrast.MAX_DIM),
        )
    }

    /** A lista guardada nas preferências. */
    fun encodeList(themes: List<CustomTheme>): String {
        val list = JSONArray()
        themes.forEach { t ->
            list.put(JSONObject().apply {
                put("id", t.id)
                write(t)
                t.image?.let { put("image", it) }
                t.imageTone?.let { put("imageTone", hex(it)) }
            })
        }
        return JSONObject().put("version", VERSION).put("themes", list).toString()
    }

    /** Lê a lista guardada; entrada quebrada ou desconhecida é pulada (nunca derruba a abertura). */
    fun decodeList(json: String?, fallbackName: String = "Aurea"): List<CustomTheme> {
        if (json.isNullOrBlank()) return emptyList()
        val list = runCatching { JSONObject(json).optJSONArray("themes") }.getOrNull() ?: return emptyList()
        val seen = HashSet<String>()
        return (0 until list.length()).mapNotNull { i ->
            val o = list.optJSONObject(i) ?: return@mapNotNull null
            val id = o.optString("id", "").takeIf { it.matches(Regex("[A-Za-z0-9_-]{1,40}")) && seen.add(it) } ?: return@mapNotNull null
            read(o, id, fallbackName)?.copy(
                image = cleanImageName(o.optString("image", "").ifEmpty { null }),
                imageTone = parseHex(o.optString("imageTone", "")),
            )
        }
    }

    /** O .aureatheme de [theme], com a imagem já em base64 (ou sem imagem). */
    fun encodeFile(theme: CustomTheme, imageBase64: String?): String {
        val o = JSONObject().put("format", FORMAT).put("version", VERSION).write(theme)
        if (!imageBase64.isNullOrEmpty()) o.put("image", imageBase64)
        return o.toString()
    }

    /**
     * Lê um .aureatheme. Nulo = não é um tema do Aurea (formato, versão futura
     * incompatível ou cor inválida). [decodeBase64] fica de fora (Android e JVM
     * usam bibliotecas diferentes); imagem que não decodifica = tema sem imagem.
     */
    fun decodeFile(json: String, newId: String, fallbackName: String, decodeBase64: (String) -> ByteArray?): ImportedTheme? {
        val o = runCatching { JSONObject(json) }.getOrNull() ?: return null
        if (o.optString("format") != FORMAT) return null
        if (o.optInt("version", 0) !in 1..VERSION) return null
        val theme = read(o, newId, fallbackName) ?: return null
        val bytes = o.optString("image", "").takeIf { it.isNotEmpty() }?.let { runCatching { decodeBase64(it) }.getOrNull() }
        return ImportedTheme(theme, bytes?.takeIf { it.isNotEmpty() })
    }

    /** Um id curto e único entre os [taken] (letras e números). */
    fun newId(taken: Collection<String>, seed: Long = System.currentTimeMillis()): String {
        var n = seed
        while (true) {
            val id = "t" + java.lang.Long.toString(n and 0xFFFFFFFFFFL, 36)
            if (id !in taken) return id
            n++
        }
    }
}
