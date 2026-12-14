package com.aurea.aurea.home

import android.graphics.Matrix
import android.graphics.SurfaceTexture
import android.media.MediaPlayer
import android.view.Surface
import android.view.TextureView
import androidx.compose.runtime.Composable
import androidx.compose.runtime.DisposableEffect
import androidx.compose.runtime.remember
import androidx.compose.ui.Modifier
import androidx.compose.ui.platform.LocalContext
import androidx.compose.ui.viewinterop.AndroidView

/**
 * 1.2.0: um vídeo do app (assets) em laço, mudo, preenchendo o espaço (corta as
 * bordas, como `ContentScale.Crop`). TextureView: respeita o canto arredondado
 * do card (a SurfaceView do VideoView não recorta). A animação de boas-vindas da
 * Home (feita no AureaOS) toca aqui. `null` = o asset não existe (quem chama mostra outra coisa).
 */
internal fun assetExists(context: android.content.Context, path: String): Boolean =
    runCatching { context.assets.openFd(path).close(); true }.getOrDefault(false)

@Composable
internal fun LoopingAssetVideo(path: String, modifier: Modifier = Modifier) {
    val context = LocalContext.current
    val player = remember(path) { MediaPlayer() }
    DisposableEffect(player) { onDispose { runCatching { player.stop() }; player.release() } }
    AndroidView(
        modifier = modifier,
        factory = { ctx ->
            TextureView(ctx).apply {
                surfaceTextureListener = object : TextureView.SurfaceTextureListener {
                    override fun onSurfaceTextureAvailable(st: SurfaceTexture, w: Int, h: Int) {
                        runCatching {
                            context.assets.openFd(path).use { fd -> player.setDataSource(fd.fileDescriptor, fd.startOffset, fd.length) }
                            player.setSurface(Surface(st))
                            player.isLooping = true
                            player.setVolume(0f, 0f)
                            player.setOnVideoSizeChangedListener { _, vw, vh -> crop(this@apply, vw, vh) }
                            player.setOnPreparedListener { it.start() }
                            player.prepareAsync()
                        }
                    }
                    override fun onSurfaceTextureSizeChanged(st: SurfaceTexture, w: Int, h: Int) {
                        crop(this@apply, player.videoWidth, player.videoHeight)
                    }
                    override fun onSurfaceTextureDestroyed(st: SurfaceTexture): Boolean { runCatching { player.pause() }; return true }
                    override fun onSurfaceTextureUpdated(st: SurfaceTexture) = Unit
                }
            }
        },
    )
}

/** Preenche a view mantendo a proporção do vídeo (o que sobra é cortado no centro). */
private fun crop(view: TextureView, vw: Int, vh: Int) {
    if (vw <= 0 || vh <= 0 || view.width <= 0 || view.height <= 0) return
    val viewW = view.width.toFloat(); val viewH = view.height.toFloat()
    val scale = maxOf(viewW / vw, viewH / vh)
    val sx = vw * scale / viewW; val sy = vh * scale / viewH
    view.setTransform(Matrix().apply { setScale(sx, sy, viewW / 2f, viewH / 2f) })
}
