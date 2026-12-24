package com.aurea.aurea.editor

import android.app.ActivityManager
import android.content.Context
import android.graphics.Bitmap
import android.graphics.BitmapFactory
import android.os.SystemClock
import android.util.LruCache
import androidx.compose.foundation.Canvas
import androidx.compose.runtime.Composable
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableLongStateOf
import androidx.compose.runtime.produceState
import androidx.compose.runtime.remember
import androidx.compose.ui.Modifier
import androidx.compose.ui.graphics.BlendMode
import androidx.compose.ui.graphics.FilterQuality
import androidx.compose.ui.graphics.asImageBitmap
import androidx.compose.ui.platform.LocalContext
import androidx.compose.ui.platform.testTag
import androidx.compose.ui.unit.IntOffset
import androidx.compose.ui.unit.IntSize
import androidx.lifecycle.Lifecycle
import androidx.lifecycle.compose.LocalLifecycleOwner
import androidx.lifecycle.repeatOnLifecycle
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.delay
import kotlinx.coroutines.isActive
import kotlinx.coroutines.withContext
import org.json.JSONObject
import java.io.DataInputStream
import kotlin.math.min
import kotlin.math.roundToInt

/*
 * Prévia REAL dos presets de texto: quadros que o próprio motor desenhou
 * (tools/build_text_preset_previews.py → engine/assets/text_presets). Um atlas
 * JPEG por preset, fundo preto, desenhado em "tela" sobre o cartão escuro.
 * Mesmo arquivo e mesma regra no iOS (TextPresetPreview.swift).
 */
private const val Pack = "text_preset_previews.jpgpack"
private const val Index = "text_preset_preview_index.json"
private const val Frame = 144
private const val Columns = 6
/** O último quadro fica parado antes de recomeçar (o texto pronto, como na timeline). */
private const val HoldMs = 900L
/** Altura mínima do recorte (px do quadro): as duas linhas do texto de amostra cabem. */
private const val MinWindow = 116
private val Decode = Dispatchers.IO.limitedParallelism(2)

private data class Segment(val offset: Long, val length: Int, val frames: Int, val fps: Int)

private class TextPresetPreviewStore(context: Context) {
    private val assets = context.assets
    private val lowMemory = context.getSystemService(ActivityManager::class.java)?.isLowRamDevice == true
    private val cache = object : LruCache<Int, Bitmap>((if (lowMemory) 6 else 16) * 1024 * 1024) {
        override fun sizeOf(key: Int, value: Bitmap): Int = value.allocationByteCount
    }

    val index: Map<Int, Segment> by lazy {
        runCatching {
            val json = assets.open(Index).bufferedReader().use { JSONObject(it.readText()) }
            buildMap {
                for (key in json.keys()) {
                    val id = key.toIntOrNull() ?: continue
                    val f = json.optJSONArray(key) ?: continue
                    val s = Segment(f.optLong(0, -1), f.optInt(1, 0), f.optInt(2, 0), f.optInt(3, 0))
                    if (s.offset >= 0 && s.length in 1..1_048_576 && s.frames in 1..120 && s.fps in 1..30) put(id, s)
                }
            }
        }.getOrDefault(emptyMap())
    }

    fun load(id: Int, s: Segment): Bitmap? {
        cache.get(id)?.let { return it }
        return runCatching {
            val data = assets.openFd(Pack).use { fd ->
                check(s.length <= fd.length && s.offset <= fd.length - s.length)
                fd.createInputStream().use { input ->
                    input.channel.position(fd.startOffset + s.offset)
                    ByteArray(s.length).also { DataInputStream(input).readFully(it) }
                }
            }
            val options = BitmapFactory.Options().apply { inPreferredConfig = Bitmap.Config.RGB_565 }
            BitmapFactory.decodeByteArray(data, 0, data.size, options)?.takeIf {
                it.width == Frame * Columns && it.height == (s.frames + Columns - 1) / Columns * Frame
            }?.also { cache.put(id, it) }
        }.getOrNull()
    }

    companion object {
        @Volatile private var shared: TextPresetPreviewStore? = null
        fun of(context: Context) = shared ?: synchronized(this) { shared ?: TextPresetPreviewStore(context.applicationContext).also { shared = it } }
    }
}

/** Há prévia real para este preset? (Os salvos pela pessoa não têm: ficam com o desenho de antes.) */
@Composable
internal fun hasTextPresetPreview(preset: Int?): Boolean {
    val context = LocalContext.current
    return preset != null && remember(context) { TextPresetPreviewStore.of(context) }.index.containsKey(preset)
}

/** Os quadros reais do preset, em loop, cortados para caber no cartão (texto no meio). */
@Composable
internal fun TextPresetPreview(preset: Int, modifier: Modifier = Modifier) {
    val context = LocalContext.current
    val store = remember(context) { TextPresetPreviewStore.of(context) }
    val segment = store.index[preset] ?: return
    val atlas by produceState<Bitmap?>(null, preset) { value = withContext(Decode) { store.load(preset, segment) } }
    val bitmap = atlas ?: return
    val image = remember(bitmap) { bitmap.asImageBitmap() }
    val clock = remember { mutableLongStateOf(0L) }
    val lifecycle = LocalLifecycleOwner.current.lifecycle
    LaunchedEffect(preset, lifecycle) {
        val start = SystemClock.elapsedRealtime()
        // Fora da tela o relógio para: cada cartão seguia acordando a CPU 30 vezes por segundo.
        lifecycle.repeatOnLifecycle(Lifecycle.State.STARTED) {
            while (isActive) { clock.longValue = SystemClock.elapsedRealtime() - start; delay(33) }
        }
    }
    val playMs = segment.frames * 1000L / segment.fps
    Canvas(modifier.testTag("textPreset.preview.$preset")) {
        val t = clock.longValue % (playMs + HoldMs)
        val frame = min(segment.frames - 1, (t * segment.fps / 1000).toInt())
        // Recorte no meio, sem deformar: guarda ao menos as duas linhas do texto
        // (MinWindow); num cartão largo o resto fica preto (some no "tela").
        val aspect = size.width / size.height
        val srcH = min(Frame, maxOf(MinWindow, (Frame / aspect).roundToInt()))
        val srcW = min(Frame, (srcH * aspect).roundToInt())
        val scale = min(size.width / srcW, size.height / srcH)
        val dstW = (srcW * scale).roundToInt()
        val dstH = (srcH * scale).roundToInt()
        drawImage(
            image = image,
            srcOffset = IntOffset(frame % Columns * Frame + (Frame - srcW) / 2, frame / Columns * Frame + (Frame - srcH) / 2),
            srcSize = IntSize(srcW, srcH),
            dstOffset = IntOffset(((size.width - dstW) / 2f).roundToInt(), ((size.height - dstH) / 2f).roundToInt()),
            dstSize = IntSize(dstW, dstH),
            blendMode = BlendMode.Screen,
            filterQuality = FilterQuality.Medium,
        )
    }
}
