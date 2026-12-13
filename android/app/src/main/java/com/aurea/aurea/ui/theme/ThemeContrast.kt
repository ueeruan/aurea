package com.aurea.aurea.ui.theme

import kotlin.math.abs
import kotlin.math.max
import kotlin.math.min
import kotlin.math.pow
import kotlin.math.roundToInt

// =============================================================================
// F13 (1.2.0) — temas personalizados: a matemática do CONTRASTE.
//
// Funções puras sobre ARGB (Int), sem Compose nem Android: o teste JVM
// (`ThemeContrastTest`) e o par do iOS (`ThemeContrast` em CustomThemes.swift)
// usam os mesmos números, os mesmos limites e os mesmos ids de verificação.
//
// Regra do dono: "todo tema precisa manter contraste legível em textos e ícones;
// se as cores escolhidas ficarem ilegíveis, o app avisa ou ajusta o contraste".
// Limites da WCAG 2.x: 4,5:1 para texto (1.4.3) e 3:1 para ícones e gráficos
// grandes (1.4.11). As verificações (ids iguais nas duas plataformas):
//
//   primary_text   cor primária sobre o fundo e a folha do tema      ≥ 4,5
//   primary_image  cor primária sobre a imagem escurecida (ícones)   ≥ 3,0
//   on_primary     tinta (clara/escura) sobre a cor primária         ≥ 4,5
//   on_secondary   tinta (clara/escura) sobre a cor secundária       ≥ 4,5
//   image_text     texto claro da interface sobre a imagem           ≥ 4,5
//
// A folha "elevada" (cartões, #1C1C1E no AMOLED) fica de fora de primary_text:
// o próprio azul do AMOLED dá 4,45:1 nela, e um tema novo nasce com as cores da
// base — avisar sobre o tema pronto do app confundiria. Fundo e folha passam.
// =============================================================================
object ThemeContrast {
    /** Texto normal (WCAG AA 1.4.3). */
    const val TEXT = 4.5
    /** Ícones e gráficos grandes (WCAG AA 1.4.11). */
    const val GRAPHIC = 3.0
    /** O texto claro da interface (`AureaColors.Text`). */
    const val LIGHT_INK: Int = 0xFFF7F9FB.toInt()
    /** A tinta escura sobre cores claras (o `onBrand` do Old Aurea). */
    const val DARK_INK: Int = 0xFF0B0E12.toInt()
    /** Escurecimento máximo da imagem de fundo (o controle vai de 0 a 90 %). */
    const val MAX_DIM = 90
    /**
     * Folga de arredondamento: 4,4999:1 conta como 4,5:1 (o laranja do Sunset
     * com texto claro dá exatamente isso). A tela mostra a razão com 1 casa,
     * truncada, então nada que falhe aparece como "4,5".
     */
    const val EPS = 0.005

    /** A razão [ratio] passa no mínimo [target] (com a folga [EPS]). */
    fun passes(ratio: Double, target: Double): Boolean = ratio + EPS >= target

    /** A razão para mostrar: 1 casa, truncada (4,46 → 4,4; nunca arredonda para cima). */
    fun display(ratio: Double): Double = kotlin.math.floor(ratio * 10 + 1e-9) / 10

    // --- Ids das verificações (iguais no iOS e nas chaves de texto) -------------
    const val PRIMARY_TEXT = "primary_text"
    const val PRIMARY_IMAGE = "primary_image"
    const val ON_PRIMARY = "on_primary"
    const val ON_SECONDARY = "on_secondary"
    const val IMAGE_TEXT = "image_text"

    private fun channel(c: Int): Double {
        val s = c / 255.0
        return if (s <= 0.04045) s / 12.92 else ((s + 0.055) / 1.055).pow(2.4)
    }

    /** Luminância relativa (WCAG) de uma cor sRGB; o alfa é ignorado. */
    fun luminance(argb: Int): Double =
        0.2126 * channel(argb shr 16 and 0xFF) + 0.7152 * channel(argb shr 8 and 0xFF) + 0.0722 * channel(argb and 0xFF)

    /** Razão de contraste (1..21) entre duas cores opacas. */
    fun ratio(a: Int, b: Int): Double {
        val la = luminance(a)
        val lb = luminance(b)
        return (max(la, lb) + 0.05) / (min(la, lb) + 0.05)
    }

    /** O menor contraste de [color] contra cada um dos [backgrounds]. */
    fun minRatio(color: Int, backgrounds: IntArray): Double =
        if (backgrounds.isEmpty()) 21.0 else backgrounds.minOf { ratio(color, it) }

    /** [top] por cima de [bottom] com opacidade [alpha] (0..1), em sRGB, resultado opaco. */
    fun blend(top: Int, bottom: Int, alpha: Double): Int {
        val a = alpha.coerceIn(0.0, 1.0)
        fun mix(shift: Int): Int {
            val t = top shr shift and 0xFF
            val b = bottom shr shift and 0xFF
            return (t * a + b * (1 - a)).roundToInt().coerceIn(0, 255)
        }
        return (0xFF shl 24) or (mix(16) shl 16) or (mix(8) shl 8) or mix(0)
    }

    /** A cor sem alfa (opaca). */
    fun opaque(argb: Int): Int = argb or (0xFF shl 24)

    /**
     * A tinta do texto e do ícone sobre [fill]: a clara quando ela já passa de
     * 4,5:1 (o app é escuro e o branco é a voz dele), senão a de maior contraste.
     */
    fun inkOn(fill: Int): Int {
        val light = ratio(LIGHT_INK, fill)
        if (passes(light, TEXT)) return LIGHT_INK
        return if (light >= ratio(DARK_INK, fill)) LIGHT_INK else DARK_INK
    }

    /** O véu da imagem: [overlay] (o fundo do tema) a [dimPercent] % sobre a cor da imagem. */
    fun dimmed(image: Int, overlay: Int, dimPercent: Int): Int = blend(overlay, image, dimPercent / 100.0)

    /**
     * O menor escurecimento (em %, 0..[MAX_DIM]) que deixa [text] com [target]
     * sobre a imagem. −1 quando nem o máximo basta.
     */
    fun minDimPercent(image: Int, overlay: Int, text: Int, target: Double): Int {
        for (p in 0..MAX_DIM) if (passes(ratio(text, dimmed(image, overlay, p)), target)) return p
        return -1
    }

    /**
     * A cor "de risco" de uma imagem: o pixel no percentil 90 de luminância. O
     * texto do app é claro, então o perigo são as partes claras; o percentil
     * ignora um reflexo pequeno, a média esconderia um céu inteiro claro.
     */
    fun brightSample(pixels: IntArray): Int {
        if (pixels.isEmpty()) return 0xFF000000.toInt()
        val sorted = pixels.sortedBy { luminance(it) }
        return opaque(sorted[((sorted.size - 1) * 0.9).roundToInt()])
    }

    // --- HSL (só a luminosidade muda ao ajustar: a matiz da pessoa fica) --------

    /** ARGB → [matiz 0..360, saturação 0..1, luminosidade 0..1]. */
    fun toHsl(argb: Int): DoubleArray {
        val r = (argb shr 16 and 0xFF) / 255.0
        val g = (argb shr 8 and 0xFF) / 255.0
        val b = (argb and 0xFF) / 255.0
        val hi = max(r, max(g, b))
        val lo = min(r, min(g, b))
        val l = (hi + lo) / 2
        if (hi == lo) return doubleArrayOf(0.0, 0.0, l)
        val d = hi - lo
        val s = if (l > 0.5) d / (2 - hi - lo) else d / (hi + lo)
        val h = when (hi) {
            r -> ((g - b) / d + (if (g < b) 6 else 0))
            g -> ((b - r) / d + 2)
            else -> ((r - g) / d + 4)
        } * 60
        return doubleArrayOf(h, s, l)
    }

    /** [matiz, saturação, luminosidade] → ARGB opaco. */
    fun fromHsl(h: Double, s: Double, l: Double): Int {
        val ll = l.coerceIn(0.0, 1.0)
        val ss = s.coerceIn(0.0, 1.0)
        val c = (1 - abs(2 * ll - 1)) * ss
        val hh = ((h % 360) + 360) % 360 / 60
        val x = c * (1 - abs(hh % 2 - 1))
        val (r1, g1, b1) = when {
            hh < 1 -> Triple(c, x, 0.0)
            hh < 2 -> Triple(x, c, 0.0)
            hh < 3 -> Triple(0.0, c, x)
            hh < 4 -> Triple(0.0, x, c)
            hh < 5 -> Triple(x, 0.0, c)
            else -> Triple(c, 0.0, x)
        }
        val m = ll - c / 2
        fun byte(v: Double) = ((v + m) * 255).roundToInt().coerceIn(0, 255)
        return (0xFF shl 24) or (byte(r1) shl 16) or (byte(g1) shl 8) or byte(b1)
    }

    /**
     * A cor mais parecida com [color] que passa em [ok]: mesma matiz e
     * saturação, luminosidade HSL andando 1 % por vez para cima e para baixo
     * (fica a primeira que passar; empate = a mais clara, o app é escuro).
     * Já passando, volta a mesma cor. Se nada passar, a tinta clara ou a escura.
     */
    fun adjust(color: Int, ok: (Int) -> Boolean): Int {
        val start = opaque(color)
        if (ok(start)) return start
        val hsl = toHsl(start)
        for (step in 1..100) {
            val d = step / 100.0
            val up = fromHsl(hsl[0], hsl[1], hsl[2] + d)
            if (hsl[2] + d <= 1.0 + 1e-9 && ok(up)) return up
            val down = fromHsl(hsl[0], hsl[1], hsl[2] - d)
            if (hsl[2] - d >= -1e-9 && ok(down)) return down
        }
        return if (ok(LIGHT_INK)) LIGHT_INK else DARK_INK
    }

    // --- O tema inteiro ---------------------------------------------------------

    /**
     * O que a verificação precisa saber de um tema: as duas cores escolhidas,
     * o fundo e a folha da base, a cor de risco da imagem (nula = sem imagem)
     * e o escurecimento em %.
     */
    data class Input(
        val primary: Int,
        val secondary: Int,
        val background: Int,
        val surface: Int,
        val imageSample: Int? = null,
        val dimPercent: Int = 0,
    )

    /** Uma verificação: o id (ver o topo do arquivo), a razão medida e o mínimo. */
    data class Check(val id: String, val ratio: Double, val target: Double) {
        val ok: Boolean get() = passes(ratio, target)
    }

    private fun imageBackdrop(input: Input): Int? =
        input.imageSample?.let { dimmed(it, input.background, input.dimPercent) }

    private fun primaryOk(c: Int, input: Input, image: Int?): Boolean =
        passes(minRatio(c, intArrayOf(input.background, input.surface)), TEXT) &&
            (image == null || passes(ratio(c, image), GRAPHIC)) &&
            passes(ratio(inkOn(c), c), TEXT)

    private fun secondaryOk(c: Int): Boolean = passes(ratio(inkOn(c), c), TEXT)

    /** Todas as verificações do tema, na ordem em que a tela mostra. */
    fun evaluate(input: Input): List<Check> {
        val image = imageBackdrop(input)
        val p = opaque(input.primary)
        val s = opaque(input.secondary)
        return buildList {
            add(Check(PRIMARY_TEXT, minRatio(p, intArrayOf(input.background, input.surface)), TEXT))
            if (image != null) add(Check(PRIMARY_IMAGE, ratio(p, image), GRAPHIC))
            add(Check(ON_PRIMARY, ratio(inkOn(p), p), TEXT))
            add(Check(ON_SECONDARY, ratio(inkOn(s), s), TEXT))
            if (image != null) add(Check(IMAGE_TEXT, ratio(LIGHT_INK, image), TEXT))
        }
    }

    /** Verdadeiro quando todas as verificações passam. */
    fun legible(input: Input): Boolean = evaluate(input).all { it.ok }

    /**
     * "Ajustar contraste": primeiro escurece a imagem o mínimo que o texto
     * pede; depois clareia/escurece cada cor o mínimo que a regra pede. O que
     * já passa não muda. Devolve o tema ajustado.
     */
    fun fix(input: Input): Input {
        var dim = input.dimPercent.coerceIn(0, MAX_DIM)
        input.imageSample?.let { sample ->
            if (!passes(ratio(LIGHT_INK, dimmed(sample, input.background, dim)), TEXT)) {
                val need = minDimPercent(sample, input.background, LIGHT_INK, TEXT)
                dim = if (need < 0) MAX_DIM else max(dim, need)
            }
        }
        val next = input.copy(dimPercent = dim)
        val image = imageBackdrop(next)
        return next.copy(
            primary = adjust(input.primary) { primaryOk(it, next, image) },
            secondary = adjust(input.secondary) { secondaryOk(it) },
        )
    }
}
