package com.aurea.aurea.editor

import android.app.ActivityManager
import android.content.Context
import android.content.res.AssetManager
import android.graphics.Bitmap
import android.graphics.BitmapFactory
import android.os.SystemClock
import android.util.LruCache
import androidx.compose.foundation.Canvas
import androidx.compose.foundation.layout.Box
import androidx.compose.runtime.Composable
import androidx.compose.runtime.DisposableEffect
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.LongState
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableLongStateOf
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.produceState
import androidx.compose.runtime.remember
import androidx.compose.runtime.setValue
import androidx.compose.ui.Modifier
import androidx.compose.ui.graphics.FilterQuality
import androidx.compose.ui.graphics.asImageBitmap
import androidx.compose.ui.platform.LocalContext
import androidx.compose.ui.platform.testTag
import androidx.compose.ui.unit.IntOffset
import androidx.compose.ui.unit.IntSize
import androidx.lifecycle.Lifecycle
import androidx.lifecycle.LifecycleEventObserver
import androidx.lifecycle.compose.LocalLifecycleOwner
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.delay
import kotlinx.coroutines.isActive
import kotlinx.coroutines.withContext
import org.json.JSONObject
import java.io.DataInputStream
import kotlin.math.roundToInt

private const val PreviewPack = "transition_grid_previews.jpgpack"
private const val PreviewIndex = "transition_grid_preview_index.json"
private const val FrameWidth = 128
private const val FrameHeight = 72
private const val FrameColumns = 4
private val PreviewDecode = Dispatchers.IO.limitedParallelism(2)

internal data class GridPreviewSegment(val offset: Long, val length: Int, val frames: Int, val fps: Int)

internal class TransitionGridPreviewStore(context: Context) {
    private val assets: AssetManager = context.assets
    private val lowMemory = context.getSystemService(ActivityManager::class.java)?.isLowRamDevice == true
    private val cache = object : LruCache<Int, Bitmap>((if (lowMemory) 8 else 20) * 1024 * 1024) {
        override fun sizeOf(key: Int, value: Bitmap): Int = value.allocationByteCount
    }

    fun index(): Map<Int, GridPreviewSegment> = runCatching {
        val json = assets.open(PreviewIndex).bufferedReader().use { JSONObject(it.readText()) }
        buildMap {
            for (key in json.keys()) {
                val preset = key.toIntOrNull() ?: continue
                val fields = json.optJSONArray(key) ?: continue
                val offset = fields.optLong(0, -1)
                val bytes = fields.optInt(1, 0)
                val frames = fields.optInt(2, 0)
                val fps = fields.optInt(3, 0)
                if (offset >= 0 && bytes in 1..262144 && frames in 2..120 && fps in 1..30) {
                    put(preset, GridPreviewSegment(offset, bytes, frames, fps))
                }
            }
        }
    }.getOrDefault(emptyMap())

    fun load(id: Int, segment: GridPreviewSegment): Bitmap? {
        cache.get(id)?.let { return it }
        return runCatching {
            val data = assets.openFd(PreviewPack).use { asset ->
                check(segment.length <= asset.length && segment.offset <= asset.length - segment.length)
                asset.createInputStream().use { input ->
                    input.channel.position(asset.startOffset + segment.offset)
                    ByteArray(segment.length).also { DataInputStream(input).readFully(it) }
                }
            }
            val options = BitmapFactory.Options().apply {
                inPreferredConfig = if (lowMemory) Bitmap.Config.RGB_565 else Bitmap.Config.ARGB_8888
            }
            BitmapFactory.decodeByteArray(data, 0, data.size, options)?.takeIf { image ->
                val rows = (segment.frames + FrameColumns - 1) / FrameColumns
                image.width == FrameWidth * FrameColumns && image.height == rows * FrameHeight
            }?.also { cache.put(id, it) }
        }.getOrNull()
    }
}

internal class TransitionGridPlayback(
    val store: TransitionGridPreviewStore,
    val index: Map<Int, GridPreviewSegment>?,
    val foreground: Boolean,
    val timeMs: LongState,
)

@Composable
internal fun rememberTransitionGridPlayback(rate: Float): TransitionGridPlayback {
    val context = LocalContext.current.applicationContext
    val store = remember(context) { TransitionGridPreviewStore(context) }
    val index by produceState<Map<Int, GridPreviewSegment>?>(null, store) {
        value = withContext(PreviewDecode) { store.index() }
    }
    val lifecycle = LocalLifecycleOwner.current.lifecycle
    var foreground by remember(lifecycle) { mutableStateOf(lifecycle.currentState.isAtLeast(Lifecycle.State.RESUMED)) }
    DisposableEffect(lifecycle) {
        val observer = LifecycleEventObserver { _, _ ->
            foreground = lifecycle.currentState.isAtLeast(Lifecycle.State.RESUMED)
        }
        lifecycle.addObserver(observer)
        onDispose { lifecycle.removeObserver(observer) }
    }
    val timeMs = remember { mutableLongStateOf(0L) }
    LaunchedEffect(foreground, rate) {
        if (!foreground) return@LaunchedEffect
        val base = timeMs.longValue
        val start = SystemClock.elapsedRealtime()
        while (isActive) {
            timeMs.longValue = base + ((SystemClock.elapsedRealtime() - start) * rate).toLong()
            delay(42)
        }
    }
    return remember(store, index, foreground) { TransitionGridPlayback(store, index, foreground, timeMs) }
}

@Composable
internal fun TransitionGridPreview(
    presetId: Int,
    visible: Boolean,
    playback: TransitionGridPlayback,
    modifier: Modifier = Modifier,
) {
    val segment = playback.index?.get(presetId)
    val active = visible && playback.foreground
    val atlas by produceState<Bitmap?>(null, presetId, segment, active, playback.store) {
        value = if (active && segment != null) {
            withContext(PreviewDecode) { playback.store.load(presetId, segment) }
        } else null
    }
    val bitmap = atlas
    if (bitmap == null || segment == null) {
        Box(modifier)
        return
    }
    val image = remember(bitmap) { bitmap.asImageBitmap() }
    Canvas(modifier.testTag("transition.preview.$presetId")) {
        val frame = ((playback.timeMs.longValue * segment.fps / 1000 + presetId % 7) % segment.frames).toInt()
        drawImage(
            image = image,
            srcOffset = IntOffset(frame % FrameColumns * FrameWidth, frame / FrameColumns * FrameHeight),
            srcSize = IntSize(FrameWidth, FrameHeight),
            dstSize = IntSize(size.width.roundToInt(), size.height.roundToInt()),
            filterQuality = FilterQuality.Low,
        )
    }
}
