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
import androidx.lifecycle.Lifecycle
import androidx.lifecycle.LifecycleEventObserver
import androidx.lifecycle.compose.LocalLifecycleOwner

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
    val surface = remember(path) { arrayOfNulls<Surface>(1) }
    val lifecycle = LocalLifecycleOwner.current.lifecycle
    // [0] = o vídeo já foi preparado.
    val prepared = remember(path) { booleanArrayOf(false) }
    // Fora da tela para: a TextureView guarda a textura quando a Activity sai da frente, então o
    // vídeo da Home seguia decodificando em laço com o app em segundo plano (o Android encerrava
    // o app por uso de CPU). Volta a tocar com a tela.
    DisposableEffect(player, lifecycle) {
        val observer = LifecycleEventObserver { _, event ->
            if (prepared[0] && surface[0] != null) when (event) {
                Lifecycle.Event.ON_START -> runCatching { player.start() }
                Lifecycle.Event.ON_STOP -> runCatching { player.pause() }
                else -> Unit
            }
        }
        lifecycle.addObserver(observer)
        onDispose { lifecycle.removeObserver(observer) }
    }
    DisposableEffect(player) {
        onDispose {
            val last = surface[0]
            surface[0] = null
            // 1.2.2: stop/release esperam o decodificador; na thread da tela isso
            // travava a saída da Home por segundos em alguns aparelhos (ANR).
            kotlin.concurrent.thread(name = "aurea-video-solta") {
                runCatching { player.reset() }
                runCatching { player.release() }
                runCatching { last?.release() }
            }
        }
    }
    AndroidView(
        modifier = modifier,
        factory = { ctx ->
            TextureView(ctx).apply {
                surfaceTextureListener = object : TextureView.SurfaceTextureListener {
                    override fun onSurfaceTextureAvailable(st: SurfaceTexture, w: Int, h: Int) {
                        val next = Surface(st)
                        val old = surface[0]
                        surface[0] = next
                        // A textura voltou (a Home saiu e entrou na tela): o player já tem
                        // o vídeo, só falta a superfície nova. Preparar de novo lançava e
                        // o vídeo ficava parado.
                        if (old != null) {
                            runCatching { player.setSurface(next) }
                            if (prepared[0] && lifecycle.currentState.isAtLeast(Lifecycle.State.STARTED)) runCatching { player.start() }
                            old.release()
                            return
                        }
                        runCatching {
                            context.assets.openFd(path).use { fd -> player.setDataSource(fd.fileDescriptor, fd.startOffset, fd.length) }
                            player.setSurface(next)
                            player.isLooping = true
                            player.setVolume(0f, 0f)
                            player.setOnVideoSizeChangedListener { _, vw, vh -> crop(this@apply, vw, vh) }
                            // Saiu da tela com o "pronto" já na fila: o player está sendo solto noutra
                            // thread e start() lançava IllegalStateException (crash da 1.2.3).
                            player.setOnPreparedListener {
                                prepared[0] = true
                                if (surface[0] != null && lifecycle.currentState.isAtLeast(Lifecycle.State.STARTED)) runCatching { it.start() }
                            }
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
