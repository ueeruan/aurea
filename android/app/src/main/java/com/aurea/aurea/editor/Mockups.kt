package com.aurea.aurea.editor

import android.app.Application
import android.content.Context
import android.graphics.Bitmap
import android.graphics.BitmapFactory
import android.media.MediaMetadataRetriever
import android.net.Uri
import android.os.SystemClock
import android.util.LruCache
import androidx.compose.foundation.Canvas
import androidx.compose.runtime.Composable
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableIntStateOf
import androidx.compose.runtime.mutableLongStateOf
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.produceState
import androidx.compose.runtime.remember
import androidx.compose.runtime.setValue
import androidx.compose.ui.Modifier
import androidx.compose.ui.graphics.FilterQuality
import androidx.compose.ui.graphics.asImageBitmap
import androidx.compose.ui.platform.LocalContext
import androidx.compose.ui.unit.IntOffset
import androidx.compose.ui.unit.IntSize
import androidx.lifecycle.Lifecycle
import androidx.lifecycle.compose.LocalLifecycleOwner
import androidx.lifecycle.repeatOnLifecycle
import com.aurea.aurea.R
import com.aurea.aurea.effects.rememberReduceMotion
import com.aurea.aurea.state.EditorStore
import com.aurea.aurea.ui.i18n.AppText
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.delay
import kotlinx.coroutines.isActive
import kotlinx.coroutines.withContext
import org.json.JSONArray
import org.json.JSONObject
import java.io.DataInputStream
import kotlin.math.max
import kotlin.math.min
import kotlin.math.roundToInt

// =============================================================================
// 01/2027 — MODELOS DO EDITOR: o estado (o que a tela pede ao motor) e a prévia
// da grade. Os 50 modelos, a montagem e a ficha são do motor (assets/mockups/
// modelos.txt, EngineMockups.cpp). Par do iOS: Mockups.swift.
// =============================================================================

internal data class MockupCategory(val id: String, val name: String)

internal data class MockupModel(val id: String, val name: String, val category: String, val words: String, val music: Boolean)

/** Uma camada com som da composição aberta. */
internal data class MockupSound(val layer: Long, val name: String, val here: Boolean)

/** Um campo da ficha. [type]: text, media, number ou lines. */
internal data class MockupField(val id: String, val type: String, val label: String, val value: String, val min: Float = 0f, val max: Float = 1f)

internal data class MockupSheet(
    val name: String,
    val fields: List<MockupField>,
    val accent: String,
    val themed: Boolean,
    val light: Boolean,
    val seconds: Float,
    val music: Boolean,
    val musicName: String,
    /** O relógio e a barra podem contar o trecho usado no vídeo ou a música inteira. */
    val musicTimed: Boolean = false,
    val musicWhole: Boolean = false,
)

internal class MockupState(private val app: Application, private val store: EditorStore, private val command: (String) -> String) {
    private val prefs = app.getSharedPreferences("aurea.mockups", Context.MODE_PRIVATE)
    var categories by mutableStateOf<List<MockupCategory>>(emptyList()); private set
    var models by mutableStateOf<List<MockupModel>>(emptyList()); private set
    var favorites by mutableStateOf(prefs.getString("favorites", "").orEmpty().split(',').filter { it.isNotBlank() }.toSet()); private set
    /** Sobe a cada mudança feita pela ficha (a ficha relê do motor). */
    var revision by mutableIntStateOf(0); private set
    private var loadedLanguage = ""
    private val known = HashMap<Long, Boolean>()
    private var knownProject = -1L

    private fun language() = app.resources.configuration.locales[0]?.language ?: "pt"

    private fun ask(request: JSONObject): JSONObject? {
        val answer = runCatching { JSONObject(command(request.toString())) }.getOrNull() ?: return null
        return answer.takeIf { it.optBoolean("ok") }
    }

    private fun failed(): Boolean { store.errorMessage = AppText.get(app, R.string.mock_failed); return false }

    /** A lista, no idioma do app. Barato: uma conta no motor, sem disco. */
    fun load() {
        val lang = language()
        if (models.isNotEmpty() && lang == loadedLanguage) return
        val r = ask(JSONObject().put("op", "list").put("lang", lang)) ?: return
        loadedLanguage = lang
        categories = r.optJSONArray("categories").items { MockupCategory(it.optString("id"), it.optString("name")) }
        models = r.optJSONArray("models").items {
            MockupModel(it.optString("id"), it.optString("name"), it.optString("category"), it.optString("tags"), it.optBoolean("music"))
        }
    }

    fun toggleFavorite(id: String) {
        favorites = if (id in favorites) favorites - id else favorites + id
        prefs.edit().putString("favorites", favorites.joinToString(",")).apply()
    }

    /** As camadas com som, a do cabeçote primeiro. */
    fun sounds(): List<MockupSound> = ask(JSONObject().put("op", "candidates"))?.optJSONArray("layers")
        .items { MockupSound(it.optLong("layer"), it.optString("name"), it.optBoolean("here")) }

    /** O nome e o artista gravados num arquivo que só o Android abre (`content://`); o resto o motor lê. */
    private fun tags(request: JSONObject, music: Long) {
        val source = store.layerSourcePath(music)?.takeIf { it.startsWith("content:") } ?: return
        runCatching {
            val reader = MediaMetadataRetriever()
            try {
                reader.setDataSource(app, Uri.parse(source))
                reader.extractMetadata(MediaMetadataRetriever.METADATA_KEY_TITLE)?.takeIf { it.isNotBlank() }?.let { request.put("title", it.trim()) }
                reader.extractMetadata(MediaMetadataRetriever.METADATA_KEY_ARTIST)?.takeIf { it.isNotBlank() }?.let { request.put("artist", it.trim()) }
            } finally { reader.release() }
        }
    }

    /** Põe o modelo no cabeçote: um desfazer só ([mark] junta a música que acabou de ser importada). */
    fun add(model: MockupModel, music: Long, mark: Long = -1L): Boolean {
        if (store.playing) store.pause()
        val request = JSONObject().put("op", "insert").put("id", model.id).put("lang", language())
        if (music > 0) { request.put("music", music); tags(request, music) }
        val layer = ask(request)?.optLong("layer") ?: return failed()
        if (mark >= 0) store.mergeUndo(mark)
        store.refreshNow()
        store.select(layer, openOptions = false)
        revision++
        return true
    }

    /** A marca do desfazer: o começo de um gesto, de uma digitação ou de uma importação. */
    fun begin(): JSONObject? = ask(JSONObject().put("op", "begin"))

    fun isModel(layer: Long): Boolean {
        if (knownProject != store.projectGeneration) { known.clear(); knownProject = store.projectGeneration }
        return known.getOrPut(layer) { sheet(layer) != null }
    }

    fun sheet(layer: Long): MockupSheet? {
        val r = ask(JSONObject().put("op", "fields").put("layer", layer).put("lang", language())) ?: return null
        return MockupSheet(
            r.optString("name"),
            r.optJSONArray("fields").items {
                MockupField(it.optString("id"), it.optString("type"), it.optString("label"), it.optString("value"),
                    it.optDouble("min", 0.0).toFloat(), it.optDouble("max", 1.0).toFloat())
            },
            r.optString("accent", "#FFFFFF"), r.optBoolean("themed"), r.optBoolean("light"),
            r.optDouble("seconds", 1.0).toFloat(), r.optBoolean("music"), r.optString("musicName"), r.optBoolean("musicTimed"), r.optBoolean("musicWhole"),
        )
    }

    /** Desfazer e refazer mudam a ficha por fora (e podem tirar o modelo). */
    fun reread() { known.clear(); revision++ }

    private fun changed(r: JSONObject?): Boolean {
        if (r == null) return failed()
        store.refreshNow()
        revision++
        return true
    }

    fun set(layer: Long, field: String, value: String, mark: Long = -1L): Boolean =
        changed(ask(JSONObject().put("op", "set").put("layer", layer).put("field", field).put("value", value).apply { if (mark >= 0) put("mark", mark) }))

    fun duration(layer: Long, seconds: Float, mark: Long = -1L): Boolean =
        changed(ask(JSONObject().put("op", "duration").put("layer", layer).put("seconds", seconds.toDouble()).apply { if (mark >= 0) put("mark", mark) }))

    /** Liga outra música (0 = nenhuma); [mark] junta a importação no mesmo desfazer. */
    fun music(layer: Long, sound: Long, mark: Long = -1L): Boolean {
        val request = JSONObject().put("op", "music").put("layer", layer).put("music", sound)
        if (mark >= 0) request.put("mark", mark)
        if (sound > 0) tags(request, sound)
        return changed(ask(request)).also { store.select(layer, openOptions = false) }
    }

    fun importMusic(layer: Long, uri: Uri) {
        val mark = begin()?.optLong("mark", -1L) ?: return
        store.importForMockup(uri, sound = true) { music(layer, it, mark) }
    }

    fun importMedia(layer: Long, field: String, uri: Uri) {
        val start = begin() ?: return
        store.importForMockup(uri, sound = false) { from ->
            val ok = changed(ask(JSONObject().put("op", "media").put("layer", layer).put("field", field).put("from", from)
                .put("mark", start.optLong("mark", -1L)).put("frames", start.optLong("frames"))))
            store.select(if (ok) layer else from, openOptions = false)
        }
    }

    fun clearMedia(layer: Long, field: String): Boolean =
        changed(ask(JSONObject().put("op", "media_clear").put("layer", layer).put("field", field)))
}

private inline fun <T> JSONArray?.items(read: (JSONObject) -> T): List<T> {
    val list = this ?: return emptyList()
    return List(list.length()) { read(list.getJSONObject(it)) }
}

// -----------------------------------------------------------------------------
// A prévia da grade: quadros que o próprio motor desenhou (test MockupPreviews →
// tools/build_mockup_previews.py → engine/assets/mockups). Um atlas WebP por
// modelo; fora da tela nada é lido, e com "remover animações" fica o quadro do meio.
// -----------------------------------------------------------------------------

private const val Pack = "mockup_previews.webppack"
private const val Index = "mockup_preview_index.json"
/** O quadro na arte e quantos cabem por linha do atlas. */
internal const val MOCKUP_FRAME_W = 288
internal const val MOCKUP_FRAME_H = 360
private const val Columns = 5
private val Decode = Dispatchers.IO.limitedParallelism(2)

private class MockupSegment(val offset: Long, val length: Int, val frames: Int, val fps: Int)

private class MockupPreviewStore(context: Context) {
    private val assets = context.assets
    private val cache = object : LruCache<String, Bitmap>(if (com.aurea.aurea.engine.DeviceMemoryClass.low) 8 shl 20 else 24 shl 20) {
        override fun sizeOf(key: String, value: Bitmap): Int = value.allocationByteCount
    }

    val index: Map<String, MockupSegment> by lazy {
        runCatching {
            val json = assets.open(Index).bufferedReader().use { JSONObject(it.readText()) }
            buildMap {
                for (key in json.keys()) {
                    val f = json.optJSONArray(key) ?: continue
                    val s = MockupSegment(f.optLong(0, -1), f.optInt(1), f.optInt(2), f.optInt(3))
                    if (s.offset >= 0 && s.length in 1..1_048_576 && s.frames in 1..60 && s.fps in 1..30) put(key, s)
                }
            }
        }.getOrDefault(emptyMap())
    }

    /** [full]: o atlas inteiro (a prévia grande); na grade, metade da arte no aparelho com pouca memória. */
    fun load(id: String, full: Boolean): Bitmap? {
        val s = index[id] ?: return null
        val half = !full && com.aurea.aurea.engine.DeviceMemoryClass.low
        val key = if (half) "$id/2" else id
        cache.get(key)?.let { return it }
        return runCatching {
            val data = assets.openFd(Pack).use { fd ->
                check(s.length <= fd.length && s.offset <= fd.length - s.length)
                fd.createInputStream().use { input ->
                    input.channel.position(fd.startOffset + s.offset)
                    ByteArray(s.length).also { DataInputStream(input).readFully(it) }
                }
            }
            val options = BitmapFactory.Options().apply {
                inPreferredConfig = Bitmap.Config.RGB_565
                if (half) inSampleSize = 2
            }
            BitmapFactory.decodeByteArray(data, 0, data.size, options)?.also { cache.put(key, it) }
        }.getOrNull()
    }

    companion object {
        @Volatile private var shared: MockupPreviewStore? = null
        fun of(context: Context) = shared ?: synchronized(this) { shared ?: MockupPreviewStore(context.applicationContext).also { shared = it } }
    }
}

/** Os quadros do modelo em laço; [playing] falso = o quadro do meio, parado. */
@Composable
internal fun MockupPreview(id: String, playing: Boolean, full: Boolean, modifier: Modifier = Modifier) {
    val context = LocalContext.current
    val store = remember(context) { MockupPreviewStore.of(context) }
    val segment = store.index[id]
    val atlas by produceState<Bitmap?>(null, id, full) { value = withContext(Decode) { store.load(id, full) } }
    val still = rememberReduceMotion()
    val clock = remember(id) { mutableLongStateOf(0L) }
    val lifecycle = LocalLifecycleOwner.current.lifecycle
    val moving = playing && !still && atlas != null
    LaunchedEffect(id, moving, lifecycle) {
        if (!moving) return@LaunchedEffect
        val start = SystemClock.elapsedRealtime()
        lifecycle.repeatOnLifecycle(Lifecycle.State.STARTED) {
            while (isActive) { clock.longValue = SystemClock.elapsedRealtime() - start; delay(1000L / (segment?.fps ?: 10)) }
        }
    }
    val image = remember(atlas) { atlas?.asImageBitmap() }
    Canvas(modifier) {
        val s = segment ?: return@Canvas
        val art = image ?: return@Canvas
        val w = art.width / Columns
        val h = art.height / max(1, (s.frames + Columns - 1) / Columns)
        val frame = if (moving) (clock.longValue * s.fps / 1000 % s.frames).toInt() else min(s.frames - 1, s.frames * 3 / 5)
        // Enche o cartão sem deformar.
        val scale = max(size.width / w, size.height / h)
        val dw = (w * scale).roundToInt(); val dh = (h * scale).roundToInt()
        drawImage(art, IntOffset(frame % Columns * w, frame / Columns * h), IntSize(w, h),
            IntOffset(((size.width - dw) / 2f).roundToInt(), ((size.height - dh) / 2f).roundToInt()), IntSize(dw, dh),
            filterQuality = FilterQuality.Medium)
    }
}
