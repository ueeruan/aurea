package com.aurea.aurea.editor

import android.content.Context
import android.graphics.Bitmap
import android.graphics.BitmapFactory
import android.graphics.Paint
import android.graphics.Typeface
import android.net.Uri
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.setValue
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.drawBehind
import androidx.compose.ui.graphics.FilterQuality
import androidx.compose.ui.graphics.ImageBitmap
import androidx.compose.ui.graphics.asImageBitmap
import androidx.compose.ui.graphics.drawscope.DrawScope
import androidx.compose.ui.text.font.FontFamily
import androidx.compose.ui.unit.IntOffset
import androidx.compose.ui.unit.IntSize
import com.aurea.aurea.ui.theme.AppUiFont
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.MainScope
import kotlinx.coroutines.launch
import kotlinx.coroutines.withContext
import java.io.File
import kotlin.math.roundToInt

// =============================================================================
// 1.2.5 (pedido dos usuários, aprovado pelo dono em 20/12/2026): Ajustes ›
// Personalizar o app › Fonte e fundo. Par do AppCustomization.swift (seção
// "AppAppearance"), mesmas chaves e regras.
//
//  · FONTE DA INTERFACE: a padrão, uma das fontes que o app traz ou uma fonte que
//    o usuário importou no AUREA (as do editor de texto). Só entram fontes com
//    medidas parecidas com as da padrão ([AppFontRules]): a altura de linha dos
//    estilos é fixa (1,35 em) e a largura dos rótulos foi medida com a padrão.
//  · IMAGEM DE FUNDO: uma cópia reduzida (≤ 1280 px, JPEG) em `files/aparencia`,
//    nunca o original, desenhada ATRÁS da linha do tempo e do gráfico de curvas
//    com a opacidade escolhida. Só desenho: gestos, medidas e faixas não mudam.
//
// Fica no aparelho (SharedPreferences `aurea.appearance`; no iOS, UserDefaults
// "aurea.appearance.<chave>"). Arquivo próprio para o "Restaurar tudo" das
// barras (`AppCustomizationState`, que limpa `aurea.customize`) não apagar isto.
// =============================================================================

internal enum class UiFontKind(val key: String) {
    System("system"), Bundled("bundled"), Imported("imported");

    companion object {
        fun of(key: String?): UiFontKind = entries.firstOrNull { it.key == key } ?: System
    }
}

/** Uma fonte que o app traz, oferecida para a interface (arquivo em `engine/assets/fonts`). */
internal class BundledUiFont(val id: String, val name: String, val asset: String)

/** A fonte escolhida: o tipo, o id (embutida) ou a família (importada) e os arquivos dela (a principal primeiro). */
internal data class UiFontChoice(
    val kind: UiFontKind = UiFontKind.System,
    val id: String = "",
    val paths: List<String> = emptyList(),
) {
    val isDefault: Boolean get() = kind == UiFontKind.System
    /** Mesma escolha (o id basta: os arquivos são consequência). */
    fun same(other: UiFontChoice): Boolean = kind == other.kind && (kind == UiFontKind.System || id == other.id)
}

/** A imagem atrás da linha do tempo e do gráfico. [file] é o nome dentro de `files/aparencia`. */
internal data class AppBackdrop(
    val file: String? = null,
    val timeline: Boolean = true,
    val graph: Boolean = true,
    val opacity: Float = AppBackdropRules.DEFAULT_OPACITY,
) {
    val hasImage: Boolean get() = !file.isNullOrEmpty()
    fun shows(surface: AppBackdropSurface): Boolean =
        hasImage && when (surface) { AppBackdropSurface.Timeline -> timeline; AppBackdropSurface.Graph -> graph }
}

internal enum class AppBackdropSurface { Timeline, Graph }

internal data class AppAppearance(
    val font: UiFontChoice = UiFontChoice(),
    val backdrop: AppBackdrop = AppBackdrop(),
) {
    val isDefault: Boolean get() = this == AppAppearance()

    /** As chaves gravadas (todas texto, iguais às do iOS). */
    fun encode(): Map<String, String> = buildMap {
        put(KEY_SCHEMA, SCHEMA_VERSION.toString())
        put(KEY_FONT_KIND, font.kind.key)
        if (!font.isDefault) {
            put(KEY_FONT_ID, font.id)
            put(KEY_FONT_PATHS, font.paths.joinToString("\n"))
        }
        backdrop.file?.let { put(KEY_BG_FILE, it) }
        put(KEY_BG_TIMELINE, if (backdrop.timeline) "1" else "0")
        put(KEY_BG_GRAPH, if (backdrop.graph) "1" else "0")
        put(KEY_BG_OPACITY, AppBackdropRules.clampOpacity(backdrop.opacity).toString())
    }

    companion object {
        const val SCHEMA_VERSION = 1
        const val PREFS = "aurea.appearance"
        const val KEY_SCHEMA = "schema"
        const val KEY_FONT_KIND = "uiFont.kind"
        const val KEY_FONT_ID = "uiFont.id"
        const val KEY_FONT_PATHS = "uiFont.paths"
        const val KEY_BG_FILE = "backdrop.file"
        const val KEY_BG_TIMELINE = "backdrop.timeline"
        const val KEY_BG_GRAPH = "backdrop.graph"
        const val KEY_BG_OPACITY = "backdrop.opacity"
        val KEYS = listOf(KEY_SCHEMA, KEY_FONT_KIND, KEY_FONT_ID, KEY_FONT_PATHS, KEY_BG_FILE, KEY_BG_TIMELINE, KEY_BG_GRAPH, KEY_BG_OPACITY)

        /** As fontes do app que servem à interface (as outras são de título, manuscritas ou reserva de escrita). */
        val BUNDLED = listOf(
            BundledUiFont("montserrat", "Montserrat", "Montserrat-SemiBold.ttf"),
            BundledUiFont("nunito", "Nunito", "Nunito-SemiBold.ttf"),
            BundledUiFont("barlow", "Barlow Semi Condensed", "BarlowSemiCondensed-Regular.ttf"),
        )

        fun decode(get: (String) -> String?): AppAppearance {
            if (get(KEY_SCHEMA) == null) return AppAppearance()
            val kind = UiFontKind.of(get(KEY_FONT_KIND))
            val id = get(KEY_FONT_ID).orEmpty()
            val paths = get(KEY_FONT_PATHS).orEmpty().split('\n').map { it.trim() }.filter { it.isNotEmpty() }
            val font = when {
                kind == UiFontKind.Bundled && BUNDLED.any { it.id == id } -> UiFontChoice(kind, id)
                kind == UiFontKind.Imported && id.isNotBlank() && paths.isNotEmpty() -> UiFontChoice(kind, id, paths)
                else -> UiFontChoice()
            }
            // Só o nome do arquivo: nada de caminho de fora da pasta do app.
            val file = get(KEY_BG_FILE)?.takeIf { AppBackdropRules.validName(it) }
            return AppAppearance(
                font = font,
                backdrop = AppBackdrop(
                    file = file,
                    timeline = get(KEY_BG_TIMELINE) != "0",
                    graph = get(KEY_BG_GRAPH) != "0",
                    opacity = AppBackdropRules.clampOpacity(get(KEY_BG_OPACITY)?.toFloatOrNull() ?: AppBackdropRules.DEFAULT_OPACITY),
                ),
            )
        }

        /**
         * As importadas por família: os arquivos de cada uma, a face principal (a de peso mais
         * perto do regular, sem itálico) primeiro. [faces] = (família, peso, itálico, caminho).
         */
        fun importedFamilies(faces: List<ImportedFace>): List<UiFontChoice> =
            faces.filter { it.family.isNotBlank() && it.path.isNotBlank() }
                .groupBy { it.family.trim() }
                .toSortedMap(String.CASE_INSENSITIVE_ORDER)
                .map { (family, list) ->
                    val ordered = list.sortedWith(compareBy({ it.italic }, { kotlin.math.abs(it.weight - 400) }, { it.weight }))
                    UiFontChoice(UiFontKind.Imported, family, ordered.map { it.path }.distinct())
                }
    }
}

/** Uma face importada, do jeito que a lista de fontes do editor a descreve. */
internal data class ImportedFace(val family: String, val weight: Int, val italic: Boolean, val path: String)

/**
 * Medidas aceitas para a fonte da interface, relativas à padrão: largura de uma frase de amostra
 * (a padrão = 1) e altura de linha natural (ascendente + descendente, em em). Medidas na fonte da
 * padrão (Roboto): 1,00 · 1,17 em; Barlow Semi Condensed 0,85 · 1,20; Montserrat 1,14 · 1,22;
 * Nunito 1,04 · 1,36. Ficam de fora, por exemplo, uma manuscrita fina (0,67) e uma de título alta (1,51 em).
 */
internal object AppFontRules {
    const val SAMPLE = "The quick brown fox jumps over 0123456789 Ajustes"
    const val MIN_WIDTH = 0.82f
    const val MAX_WIDTH = 1.18f
    const val MIN_HEIGHT = 0.95f
    const val MAX_HEIGHT = 1.45f

    fun fits(widthRatio: Float, heightEm: Float): Boolean =
        widthRatio.isFinite() && heightEm.isFinite() &&
            widthRatio in MIN_WIDTH..MAX_WIDTH && heightEm in MIN_HEIGHT..MAX_HEIGHT
}

internal object AppBackdropRules {
    /** Lado maior da cópia guardada. */
    const val MAX_SIDE = 1280
    /** Teto do arquivo guardado; acima disso a cópia é refeita com qualidade menor. */
    const val MAX_BYTES = 900_000L
    const val MIN_OPACITY = 0.05f
    const val MAX_OPACITY = 0.8f
    const val DEFAULT_OPACITY = 0.3f
    const val DIR = "aparencia"

    fun clampOpacity(value: Float): Float =
        if (value.isFinite()) value.coerceIn(MIN_OPACITY, MAX_OPACITY) else DEFAULT_OPACITY

    /** Só "fundo-<n>.jpg": o nome gravado nunca aponta para fora da pasta. */
    fun validName(name: String): Boolean = Regex("fundo-[0-9]{1,20}\\.jpg").matches(name)

    /**
     * O recorte da imagem que cobre [dstW]×[dstH] sem distorcer (como "preencher"): o pedaço do
     * meio com a proporção do destino. Devolve (x, y, largura, altura) na imagem.
     */
    fun cropRect(imgW: Int, imgH: Int, dstW: Float, dstH: Float): IntArray {
        if (imgW <= 0 || imgH <= 0 || dstW <= 0f || dstH <= 0f) return intArrayOf(0, 0, imgW.coerceAtLeast(0), imgH.coerceAtLeast(0))
        val dstRatio = dstW / dstH
        val imgRatio = imgW.toFloat() / imgH
        return if (imgRatio > dstRatio) {
            val w = (imgH * dstRatio).roundToInt().coerceIn(1, imgW)
            intArrayOf((imgW - w) / 2, 0, w, imgH)
        } else {
            val h = (imgW / dstRatio).roundToInt().coerceIn(1, imgH)
            intArrayOf(0, (imgH - h) / 2, imgW, h)
        }
    }
}

/** O estado do aparelho, observável (a linha do tempo e o gráfico redesenham quando muda nos Ajustes). */
internal object AppAppearanceState {
    var value by mutableStateOf(AppAppearance())
        private set
    /** A cópia reduzida já aberta (nula = sem imagem, ou ainda abrindo). */
    var image by mutableStateOf<ImageBitmap?>(null)
        private set
    private var imageFile: String? = null
    private var loaded = false
    private val scope = MainScope()
    /** Medidas já tiradas por arquivo (abrir uma fonte não é de graça). */
    private val fitCache = HashMap<String, Boolean>()

    private fun prefs(context: Context) =
        context.applicationContext.getSharedPreferences(AppAppearance.PREFS, Context.MODE_PRIVATE)

    private fun dir(context: Context) = File(context.applicationContext.filesDir, AppBackdropRules.DIR)

    fun ensureLoaded(context: Context) {
        if (loaded) return
        loaded = true
        val app = context.applicationContext
        val p = prefs(app)
        value = runCatching { AppAppearance.decode { key -> p.getString(key, null) } }.getOrDefault(AppAppearance())
        // A fonte gravada sumiu ou deixou de servir: volta à padrão, sem aviso (nada quebra).
        if (!applyFont(app, value.font)) save(app, value.copy(font = UiFontChoice()))
        loadImage(app)
    }

    private fun save(context: Context, next: AppAppearance) {
        value = next
        prefs(context).edit().apply {
            if (next.isDefault) clear() else {
                AppAppearance.KEYS.forEach { remove(it) }
                next.encode().forEach { (k, v) -> putString(k, v) }
            }
        }.apply()
    }

    // --- Fonte -----------------------------------------------------------------------------

    private fun typefaceOf(context: Context, choice: UiFontChoice): Typeface? = runCatching {
        when (choice.kind) {
            UiFontKind.System -> null
            UiFontKind.Bundled -> AppAppearance.BUNDLED.firstOrNull { it.id == choice.id }
                ?.let { Typeface.createFromAsset(context.assets, it.asset) }
            UiFontKind.Imported -> choice.paths.firstOrNull { File(it).isFile }?.let { Typeface.createFromFile(it) }
        }
    }.getOrNull()

    /** A fonte cabe na interface? (largura e altura perto das da padrão, [AppFontRules]). */
    fun fits(typeface: Typeface): Boolean {
        val probe = Paint().apply { textSize = 100f; this.typeface = typeface }
        val base = Paint().apply { textSize = 100f; this.typeface = Typeface.DEFAULT }
        val baseWidth = base.measureText(AppFontRules.SAMPLE)
        if (baseWidth <= 0f) return false
        val metrics = probe.fontMetrics
        return AppFontRules.fits(probe.measureText(AppFontRules.SAMPLE) / baseWidth, (metrics.descent - metrics.ascent) / 100f)
    }

    /** Mede (e guarda) se a escolha serve; fora da thread de UI quando a lista é grande. */
    fun choiceFits(context: Context, choice: UiFontChoice): Boolean {
        if (choice.isDefault) return true
        val key = "${choice.kind.key}:${choice.id}:${choice.paths.firstOrNull().orEmpty()}"
        synchronized(fitCache) { fitCache[key]?.let { return it } }
        val ok = typefaceOf(context, choice)?.let { runCatching { fits(it) }.getOrDefault(false) } ?: false
        synchronized(fitCache) { fitCache[key] = ok }
        return ok
    }

    /** Aplica a fonte em todo o app; falso (e a padrão de volta) quando não abre ou não cabe. */
    private fun applyFont(context: Context, choice: UiFontChoice): Boolean {
        if (choice.isDefault) { AppUiFont.apply(null); return true }
        val typeface = typefaceOf(context, choice)
        if (typeface == null || !runCatching { fits(typeface) }.getOrDefault(false)) {
            AppUiFont.apply(null)
            return false
        }
        AppUiFont.apply(FontFamily(typeface))
        return true
    }

    /** Escolhe a fonte da interface. Falso quando ela não abre ou tem medidas fora do padrão (nada muda). */
    fun setFont(context: Context, choice: UiFontChoice): Boolean {
        ensureLoaded(context)
        if (choice.same(value.font)) return true
        val previous = value.font
        if (!applyFont(context, choice)) {
            applyFont(context, previous)
            return false
        }
        save(context.applicationContext, value.copy(font = choice))
        return true
    }

    // --- Imagem de fundo ---------------------------------------------------------------------

    private fun loadImage(context: Context) {
        val name = value.backdrop.file
        if (name == null) { image = null; imageFile = null; return }
        if (name == imageFile && image != null) return
        val file = File(dir(context), name)
        scope.launch {
            val bitmap = withContext(Dispatchers.IO) {
                runCatching { if (file.isFile) BitmapFactory.decodeFile(file.path) else null }.getOrNull()
            }
            if (value.backdrop.file != name) return@launch
            if (bitmap == null) {
                // A cópia sumiu (limpeza do sistema, restauração): tira a imagem em vez de deixar um fundo vazio.
                save(context.applicationContext, value.copy(backdrop = value.backdrop.copy(file = null)))
                image = null; imageFile = null
            } else {
                image = bitmap.asImageBitmap(); imageFile = name
            }
        }
    }

    /**
     * Guarda uma cópia reduzida da imagem escolhida (≤ [AppBackdropRules.MAX_SIDE] px, JPEG até
     * [AppBackdropRules.MAX_BYTES]) e passa a usá-la. A cópia anterior sai. Falso se não abrir.
     */
    suspend fun setImage(context: Context, uri: Uri): Boolean {
        val app = context.applicationContext
        ensureLoaded(app)
        val saved = withContext(Dispatchers.IO) {
            runCatching {
                val bitmap = com.aurea.aurea.community.decodeCommunityImage(app, uri, AppBackdropRules.MAX_SIDE)
                val folder = dir(app).apply { mkdirs() }
                val name = "fundo-${System.currentTimeMillis()}.jpg"
                val target = File(folder, name)
                val tmp = File(folder, "$name.tmp")
                var ok = false
                for (quality in intArrayOf(82, 68, 55)) {
                    ok = tmp.outputStream().use { bitmap.compress(Bitmap.CompressFormat.JPEG, quality, it) }
                    if (ok && tmp.length() <= AppBackdropRules.MAX_BYTES) break
                }
                if (!ok || tmp.length() == 0L || !tmp.renameTo(target)) { tmp.delete(); bitmap.recycle(); null }
                else {
                    folder.listFiles()?.forEach { if (it.name != name) it.delete() }
                    name to bitmap
                }
            }.getOrNull()
        } ?: return false
        save(app, value.copy(backdrop = value.backdrop.copy(file = saved.first)))
        image = saved.second.asImageBitmap()
        imageFile = saved.first
        return true
    }

    fun clearImage(context: Context) {
        val app = context.applicationContext
        ensureLoaded(app)
        save(app, value.copy(backdrop = value.backdrop.copy(file = null)))
        image = null
        imageFile = null
        runCatching { dir(app).listFiles()?.forEach { it.delete() } }
    }

    /** Opacidade e onde aparece (a imagem não muda). */
    fun setBackdrop(context: Context, next: AppBackdrop) {
        ensureLoaded(context)
        save(context.applicationContext, value.copy(backdrop = next.copy(file = value.backdrop.file, opacity = AppBackdropRules.clampOpacity(next.opacity))))
    }

    /** Durante o arrasto da régua: só o estado, sem gravar (o fim do gesto grava). */
    fun previewOpacity(opacity: Float) {
        value = value.copy(backdrop = value.backdrop.copy(opacity = AppBackdropRules.clampOpacity(opacity)))
    }

    /** "Restaurar padrão" da fonte. */
    fun resetFont(context: Context) { setFont(context, UiFontChoice()) }

    /**
     * Desenha a imagem (preenchendo, centrada) com a opacidade escolhida; nada sem imagem ou
     * desligada em [surface]. Sem [surface] (a prévia dos Ajustes), desenha sempre que há imagem.
     */
    fun draw(scope: DrawScope, surface: AppBackdropSurface?) = with(scope) {
        val b = value.backdrop
        if (!b.hasImage || (surface != null && !b.shows(surface))) return@with
        val img = image ?: return@with
        if (size.width <= 0f || size.height <= 0f) return@with
        val r = AppBackdropRules.cropRect(img.width, img.height, size.width, size.height)
        drawImage(
            img, srcOffset = IntOffset(r[0], r[1]), srcSize = IntSize(r[2], r[3]),
            dstOffset = IntOffset.Zero, dstSize = IntSize(size.width.roundToInt(), size.height.roundToInt()),
            alpha = b.opacity, filterQuality = FilterQuality.Low,
        )
    }
}

/**
 * A imagem de fundo dos Ajustes ATRÁS do conteúdo deste nó (linha do tempo, gráfico). Só desenho:
 * não mede, não toca e não muda a ordem de nada. Lê o estado no desenho: muda nos Ajustes, redesenha.
 */
internal fun Modifier.appBackdrop(surface: AppBackdropSurface): Modifier =
    drawBehind { AppAppearanceState.draw(this, surface) }
