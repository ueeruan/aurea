package com.aurea.aurea.home

import androidx.compose.foundation.Canvas
import androidx.compose.runtime.Composable
import androidx.compose.runtime.DisposableEffect
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.setValue
import androidx.compose.ui.Modifier
import androidx.compose.ui.graphics.ImageBitmap
import androidx.compose.ui.graphics.asComposeImageBitmap
import androidx.compose.ui.graphics.asSkiaBitmap
import androidx.compose.ui.graphics.drawscope.clipRect
import androidx.compose.ui.layout.onSizeChanged
import androidx.compose.ui.unit.IntOffset
import androidx.compose.ui.unit.IntSize
import java.io.File

/**
 * Aurea PC (troca de home/LoopingAssetVideo.kt): o mesmo vídeo do app em laço, mudo,
 * preenchendo o espaço (corta as bordas). Sem TextureView/MediaPlayer no Windows: o
 * ffmpeg que o PC já leva decodifica em laço, no ritmo do vídeo, quadros RGBA no
 * tamanho do cartão, e o Compose desenha o mais recente. Sai da tela = processo fechado.
 */
internal fun assetExists(context: android.content.Context, path: String): Boolean =
    com.aurea.pc.PcPaths.asset(path) != null

@Composable
internal fun LoopingAssetVideo(path: String, modifier: Modifier = Modifier) {
    var size by remember { mutableStateOf(IntSize.Zero) }
    var frame by remember(path) { mutableStateOf<ImageBitmap?>(null) }
    val file = remember(path) { com.aurea.pc.PcPaths.asset(path) }
    // O tamanho de decodificação acompanha o cartão (arredondado, para não reabrir a cada pixel).
    val target = remember(size) {
        if (size.width <= 0 || size.height <= 0) IntSize.Zero
        else IntSize(((size.width + 63) / 64 * 64).coerceAtMost(1280), ((size.height + 63) / 64 * 64).coerceAtMost(1280))
    }
    DisposableEffect(file, target) {
        if (file == null || target == IntSize.Zero) return@DisposableEffect onDispose { }
        val loop = VideoLoop(file, target.width, target.height) {
            // Cada quadro tem os próprios pixels nativos (até 6,5 MB): o anterior sai já, sem esperar o GC.
            val old = frame
            frame = it
            old?.asSkiaBitmap()?.close()
        }
        loop.start()
        onDispose { loop.stop() }
    }
    Canvas(modifier.onSizeChanged { size = it }) {
        val img = frame ?: return@Canvas
        clipRect {
            drawImage(img, dstOffset = IntOffset.Zero, dstSize = IntSize(this.size.width.toInt(), this.size.height.toInt()))
        }
    }
}

/** ffmpeg em laço no ritmo do vídeo; cada quadro vira um ImageBitmap. */
private class VideoLoop(private val file: File, private val w: Int, private val h: Int, private val onFrame: (ImageBitmap) -> Unit) {
    @Volatile private var process: Process? = null
    @Volatile private var running = true

    fun start() {
        Thread({ run() }, "aurea-home-video").apply { isDaemon = true; priority = Thread.MIN_PRIORITY }.start()
    }

    fun stop() {
        running = false
        process?.destroyForcibly()
    }

    private fun run() {
        // Cortar no centro como ContentScale.Crop: aumenta até cobrir e recorta o excesso.
        val vf = "scale=$w:$h:force_original_aspect_ratio=increase,crop=$w:$h"
        val cmd = listOf(com.aurea.pc.PcMedia.ffmpeg, "-v", "error", "-nostdin", "-re", "-stream_loop", "-1", "-i", file.absolutePath,
            "-an", "-vf", vf, "-pix_fmt", "rgba", "-f", "rawvideo", "-")
        val p = runCatching { ProcessBuilder(cmd).redirectError(ProcessBuilder.Redirect.DISCARD).start() }.getOrNull() ?: return
        process = p
        if (!running) { p.destroyForcibly(); return }
        val bytes = ByteArray(w * h * 4)
        val info = org.jetbrains.skia.ImageInfo(w, h, org.jetbrains.skia.ColorType.RGBA_8888, org.jetbrains.skia.ColorAlphaType.UNPREMUL)
        runCatching {
            p.inputStream.buffered(bytes.size).use { input ->
                while (running) {
                    var read = 0
                    while (read < bytes.size) {
                        val n = input.read(bytes, read, bytes.size - read)
                        if (n < 0) return@use
                        read += n
                    }
                    val bmp = org.jetbrains.skia.Bitmap()
                    bmp.installPixels(info, bytes, w * 4)
                    bmp.setImmutable()
                    val img = bmp.asComposeImageBitmap()
                    com.aurea.pc.PcApp.runOnUi { if (running) onFrame(img) else bmp.close() }
                }
            }
        }
        p.destroyForcibly()
    }
}
