package com.aurea.aurea.ui.platform

import android.media.MediaPlayer
import android.os.Handler
import android.os.Looper
import kotlin.concurrent.thread

/**
 * Solta um [MediaPlayer] fora da thread da tela: `reset`/`release` esperam o decodificador e, em
 * aparelho lento, prendiam a tela por segundos (ANR em `MediaPlayer.reset`). Chamado só na main.
 */
internal object PlayerRelease {
    /** Decodificador preso no driver: o vídeo novo não fica esperando por ele para sempre. */
    private const val OPEN_LIMIT_MS = 3_000L
    private val main by lazy { Handler(Looper.getMainLooper()) }
    private var releasing = 0
    private val waiting = ArrayList<Runnable>()

    /** Quem chama já largou a referência: ninguém mais usa [player]. */
    fun release(player: MediaPlayer) {
        releasing++
        thread(name = "aurea-video-solta") {
            runCatching { player.pause() }   // o som para já; o resto pode demorar
            runCatching { player.reset() }
            runCatching { player.release() }
            main.post {
                releasing--
                if (releasing == 0) { val ready = waiting.toList(); waiting.clear(); ready.forEach { it.run() } }
            }
        }
    }

    /**
     * Abre um player com o anterior já solto, como era quando a soltura prendia a tela: aparelho
     * que só tem um decodificador livre recusa o segundo vídeo. Sem soltura em curso, roda na hora.
     */
    fun whenFree(open: Runnable) {
        if (releasing == 0) { open.run(); return }
        waiting += open
        main.postDelayed({ if (waiting.remove(open)) open.run() }, OPEN_LIMIT_MS)
    }

    fun cancel(open: Runnable) { waiting.remove(open) }
}
