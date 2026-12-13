package com.aurea.aurea.ui.theme

import android.content.Context
import android.graphics.Bitmap
import android.graphics.BitmapFactory
import android.graphics.ImageDecoder
import android.net.Uri
import android.os.Build
import android.os.Handler
import android.os.Looper
import android.util.Base64
import androidx.compose.foundation.Image
import androidx.compose.foundation.background
import androidx.compose.foundation.layout.Box
import androidx.compose.runtime.Composable
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableIntStateOf
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.setValue
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.BlurredEdgeTreatment
import androidx.compose.ui.draw.blur
import androidx.compose.ui.graphics.ImageBitmap
import androidx.compose.ui.graphics.asImageBitmap
import androidx.compose.ui.layout.ContentScale
import androidx.compose.ui.semantics.clearAndSetSemantics
import androidx.compose.ui.unit.dp
import androidx.core.content.edit
import java.io.ByteArrayOutputStream
import java.io.File
import kotlin.math.max
import kotlin.math.roundToInt

// =============================================================================
// F13 (1.2.0): onde os temas próprios moram no Android (par do
// `CustomThemeStore` do iOS). A lista fica nas preferências da Home
// ("aurea.home", chave "tema.custom", JSON do [CustomThemeCodec]); a imagem de
// cada tema, reduzida a ≤ 1600 px em JPEG, em `files/themes/`.
// =============================================================================
object CustomThemeStore {
    /** As preferências da Home, onde o tema escolhido já mora ("tema"). */
    private const val PREFS = "aurea.home"
    private const val KEY_THEMES = "tema.custom"
    private const val DIR = "themes"
    private const val JPEG_QUALITY = 85

    /** Os temas próprios (estado do Compose: a lista dos Ajustes redesenha sozinha). */
    var themes by mutableStateOf<List<CustomTheme>>(emptyList())
        private set
    private var loaded = false

    private fun prefs(context: Context) = context.applicationContext.getSharedPreferences(PREFS, Context.MODE_PRIVATE)

    fun load(context: Context) {
        if (loaded) return
        themes = CustomThemeCodec.decodeList(prefs(context).getString(KEY_THEMES, null))
        loaded = true
    }

    private fun persist(context: Context, list: List<CustomTheme>) {
        themes = list
        prefs(context).edit { putString(KEY_THEMES, CustomThemeCodec.encodeList(list)) }
    }

    /** O tema de um id salvo ("custom:<id>"), se existir. */
    fun find(themeId: String?): CustomTheme? =
        if (themeId == null || !themeId.startsWith(CustomThemeCodec.PREFIX)) null
        else themes.firstOrNull { it.themeId == themeId }

    /** O tema próprio em uso (nulo = um tema pronto). */
    val active: CustomTheme? get() = find(AureaColors.palette.id)

    fun takenIds(): List<String> = themes.map { it.id }

    /**
     * Grava (novo ou editado). O contraste é conferido aqui também: um tema
     * ilegível nunca é guardado. Devolve o tema como ficou.
     */
    fun save(context: Context, theme: CustomTheme): CustomTheme {
        load(context)
        val safe = theme.legible()
        val list = themes.toMutableList()
        val at = list.indexOfFirst { it.id == safe.id }
        if (at >= 0) list[at] = safe else list += safe
        persist(context, list)
        if (AureaColors.palette.id == safe.themeId) apply(context, safe.themeId)
        return safe
    }

    fun rename(context: Context, id: String, name: String) {
        val list = themes.map { if (it.id == id) it.copy(name = CustomThemeCodec.cleanName(name, it.name)) else it }
        persist(context, list)
    }

    /**
     * Apaga o tema e a imagem dele. Devolve o id do tema que deve entrar se o
     * apagado estava em uso (a base dele), ou nulo.
     */
    fun delete(context: Context, id: String): String? {
        val gone = themes.firstOrNull { it.id == id } ?: return null
        persist(context, themes.filterNot { it.id == id })
        gone.image?.let { deleteImage(context, it) }
        return if (AureaColors.palette.id == gone.themeId) gone.base else null
    }

    /**
     * Aplica o tema de um id salvo: "custom:<id>" (tema próprio) ou o id de um
     * tema pronto. Tema próprio sumido cai no AMOLED, como um id desconhecido.
     */
    fun apply(context: Context, themeId: String?) {
        load(context)
        val custom = find(themeId)
        if (custom == null) {
            AureaColors.palette = AureaPalette.of(themeId)
            AureaBackdrop.clear()
            return
        }
        AureaColors.palette = custom.palette()
        AureaBackdrop.show(context, custom)
    }

    // --- Imagens -----------------------------------------------------------------

    fun imageFile(context: Context, name: String): File = File(File(context.filesDir, DIR), name)

    fun deleteImage(context: Context, name: String) {
        CustomThemeCodec.cleanImageName(name)?.let { runCatching { imageFile(context, it).delete() } }
    }

    /** Uma imagem pronta para o tema: o arquivo gravado e a cor de risco dela. */
    class SavedImage(val name: String, val tone: Int)

    /**
     * Reduz [bitmap] a ≤ 1600 px, grava em JPEG na pasta de temas e mede a cor
     * de risco ([ThemeContrast.brightSample] numa amostra de 32 × 32).
     */
    fun saveImage(context: Context, bitmap: Bitmap, id: String): SavedImage? = runCatching {
        val scaled = scaleDown(bitmap, CustomThemeCodec.MAX_IMAGE_SIDE)
        val name = "$id-${System.currentTimeMillis()}.jpg"
        val file = imageFile(context, name)
        file.parentFile?.mkdirs()
        file.outputStream().use { scaled.compress(Bitmap.CompressFormat.JPEG, JPEG_QUALITY, it) }
        val tone = tone(scaled)
        if (scaled !== bitmap) scaled.recycle()
        SavedImage(name, tone)
    }.getOrNull()

    private fun tone(bitmap: Bitmap): Int {
        val small = Bitmap.createScaledBitmap(bitmap, 32, 32, true)
        val pixels = IntArray(32 * 32)
        small.getPixels(pixels, 0, 32, 0, 0, 32, 32)
        if (small !== bitmap) small.recycle()
        return ThemeContrast.brightSample(pixels)
    }

    private fun scaleDown(bitmap: Bitmap, maxSide: Int): Bitmap {
        val side = max(bitmap.width, bitmap.height)
        if (side <= maxSide) return bitmap
        val k = maxSide.toFloat() / side
        return Bitmap.createScaledBitmap(bitmap, (bitmap.width * k).roundToInt().coerceAtLeast(1), (bitmap.height * k).roundToInt().coerceAtLeast(1), true)
    }

    /**
     * Abre uma imagem da galeria já no tamanho do tema (gira pelo EXIF a partir
     * do Android 9, pelo ImageDecoder). Nulo = não é imagem.
     */
    fun decodeImage(context: Context, uri: Uri): Bitmap? = runCatching {
        val limit = CustomThemeCodec.MAX_IMAGE_SIDE
        if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.P) {
            val source = ImageDecoder.createSource(context.contentResolver, uri)
            ImageDecoder.decodeBitmap(source) { decoder, info, _ ->
                decoder.allocator = ImageDecoder.ALLOCATOR_SOFTWARE
                val side = max(info.size.width, info.size.height)
                if (side > limit) {
                    val k = limit.toFloat() / side
                    decoder.setTargetSize((info.size.width * k).roundToInt().coerceAtLeast(1), (info.size.height * k).roundToInt().coerceAtLeast(1))
                }
            }
        } else {
            val bounds = BitmapFactory.Options().apply { inJustDecodeBounds = true }
            context.contentResolver.openInputStream(uri)?.use { BitmapFactory.decodeStream(it, null, bounds) }
            decodeSampled(bounds.outWidth, bounds.outHeight) { opts -> context.contentResolver.openInputStream(uri)?.use { BitmapFactory.decodeStream(it, null, opts) } }
        }
    }.getOrNull()

    /** A imagem que veio num .aureatheme (bytes do JPEG): confere o tamanho e decodifica. */
    fun decodeImage(bytes: ByteArray): Bitmap? = runCatching {
        val bounds = BitmapFactory.Options().apply { inJustDecodeBounds = true }
        BitmapFactory.decodeByteArray(bytes, 0, bytes.size, bounds)
        decodeSampled(bounds.outWidth, bounds.outHeight) { opts -> BitmapFactory.decodeByteArray(bytes, 0, bytes.size, opts) }
    }.getOrNull()

    private fun decodeSampled(width: Int, height: Int, decode: (BitmapFactory.Options) -> Bitmap?): Bitmap? {
        if (width <= 0 || height <= 0) return null
        var sample = 1
        while (max(width, height) / (sample * 2) >= CustomThemeCodec.MAX_IMAGE_SIDE) sample *= 2
        return decode(BitmapFactory.Options().apply { inSampleSize = sample })
    }

    // --- Exportar e importar (.aureatheme) ---------------------------------------

    /** O conteúdo do .aureatheme de [theme] (a imagem em base64, se houver). */
    fun exportJson(context: Context, theme: CustomTheme): String? = runCatching {
        val image = theme.image?.let { name ->
            imageFile(context, name).takeIf { it.isFile }?.readBytes()?.let { Base64.encodeToString(it, Base64.NO_WRAP) }
        }
        CustomThemeCodec.encodeFile(theme, image)
    }.getOrNull()

    /** Resultado da importação: o tema guardado e se o contraste precisou de ajuste. */
    class ImportResult(val theme: CustomTheme, val adjusted: Boolean)

    /**
     * Lê um .aureatheme (≤ 8 MB), regrava a imagem (sanitiza: só pixels) e
     * ajusta o contraste. Não guarda: roda fora da linha principal e quem chama
     * faz o [save] nela. Nulo = arquivo inválido.
     */
    fun prepareImport(context: Context, uri: Uri, taken: List<String>, fallbackName: String): ImportResult? = runCatching {
        val bytes = context.contentResolver.openInputStream(uri)?.use { input ->
            val out = ByteArrayOutputStream()
            val buffer = ByteArray(64 * 1024)
            var total = 0
            while (true) {
                val n = input.read(buffer)
                if (n < 0) break
                total += n
                if (total > CustomThemeCodec.MAX_FILE_BYTES) return@runCatching null
                out.write(buffer, 0, n)
            }
            out.toByteArray()
        } ?: return@runCatching null
        val id = CustomThemeCodec.newId(taken)
        val imported = CustomThemeCodec.decodeFile(String(bytes, Charsets.UTF_8), id, fallbackName) {
            Base64.decode(it, Base64.DEFAULT)
        } ?: return@runCatching null
        var theme = imported.theme
        imported.imageBytes?.let { decodeImage(it) }?.let { bitmap ->
            saveImage(context, bitmap, id)?.let { theme = theme.copy(image = it.name, imageTone = it.tone) }
            bitmap.recycle()
        }
        val safe = theme.legible()
        ImportResult(safe, safe != theme)
    }.getOrNull()
}

/**
 * A imagem de fundo do tema em uso (só Home e Ajustes; o editor e a prévia
 * mantêm o fundo sólido do tema). [active] vale assim que o tema tem imagem —
 * as barras da Home ficam transparentes na hora; o bitmap chega logo depois
 * (decodificado fora da linha principal).
 */
object AureaBackdrop {
    var image by mutableStateOf<ImageBitmap?>(null)
        private set
    /** Desfoque em dp (0..40) e escurecimento em % (0..90). */
    var blur by mutableIntStateOf(0)
        private set
    var dim by mutableIntStateOf(0)
        private set
    /** O tema em uso tem imagem (as páginas da Home ficam transparentes sobre ela). */
    var active by mutableStateOf(false)
        private set
    private var key: String? = null
    private val main by lazy { Handler(Looper.getMainLooper()) }

    fun clear() {
        key = null
        active = false
        image = null
    }

    fun show(context: Context, theme: CustomTheme) {
        val imageName = theme.image ?: return clear()
        blur = theme.blur
        dim = theme.dim
        active = true
        // Sem RenderEffect (Android < 12) o desfoque é a própria redução da imagem.
        val softBlur = Build.VERSION.SDK_INT < Build.VERSION_CODES.S
        val wanted = if (softBlur) "$imageName@${theme.blur}" else imageName
        if (wanted == key && image != null) return
        key = wanted
        val file = CustomThemeStore.imageFile(context.applicationContext, imageName)
        Thread {
            val bitmap = runCatching {
                val decoded = BitmapFactory.decodeFile(file.path) ?: return@runCatching null
                if (softBlur && theme.blur > 0) {
                    // Reduzir e deixar o desenho ampliar com filtro dá um borrão barato.
                    val k = 1f / (1f + theme.blur / 4f)
                    Bitmap.createScaledBitmap(decoded, (decoded.width * k).roundToInt().coerceAtLeast(1),
                        (decoded.height * k).roundToInt().coerceAtLeast(1), true)
                } else decoded
            }.getOrNull()?.asImageBitmap()
            main.post { if (key == wanted) image = bitmap }
        }.apply { name = "aurea-theme-image"; isDaemon = true }.start()
    }
}

/**
 * Desenha a imagem do tema (preenchendo, desfocada e com o véu do fundo do tema
 * por cima). Sem imagem não desenha nada: quem chama já pinta o fundo sólido.
 */
@Composable
fun AureaBackdropLayer(modifier: Modifier = Modifier) {
    val image = AureaBackdrop.image ?: return
    val blur = AureaBackdrop.blur
    Box(modifier.clearAndSetSemantics { }) {
        Image(
            image, contentDescription = null, contentScale = ContentScale.Crop,
            modifier = Modifier.matchParentSize().then(
                if (blur > 0 && Build.VERSION.SDK_INT >= Build.VERSION_CODES.S) Modifier.blur(blur.dp, BlurredEdgeTreatment.Rectangle)
                else Modifier
            ),
        )
        Box(Modifier.matchParentSize().background(AureaColors.Background.copy(alpha = AureaBackdrop.dim / 100f)))
    }
}
