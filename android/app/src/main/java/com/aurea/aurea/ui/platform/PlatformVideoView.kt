package com.aurea.aurea.ui.platform

import android.app.AlertDialog
import android.content.Context
import android.media.AudioAttributes
import android.media.AudioManager
import android.media.MediaPlayer
import android.net.Uri
import android.view.KeyEvent
import android.view.MotionEvent
import android.view.SurfaceHolder
import android.view.SurfaceView
import android.view.View
import android.widget.MediaController
import android.widget.VideoView
import java.io.IOException

/**
 * O vídeo na tela com o comportamento do `VideoView` da plataforma (proporção, controles, foco de
 * áudio, aviso de erro, abre e solta com a superfície), mas que solta o player fora da thread da
 * tela ([PlayerRelease]). No `VideoView` o `reset` roda em `surfaceDestroyed`, dentro da main, e
 * não há como trocar isso de fora. No PC é o próprio `VideoView` do shim (replace/PlatformVideoView.kt).
 */
internal class PlatformVideoView(context: Context) : SurfaceView(context), MediaController.MediaPlayerControl {
    private enum class State { Error, Idle, Preparing, Prepared, Playing, Paused, Completed }

    private var uri: Uri? = null
    private var player: MediaPlayer? = null
    private var surfaceHolder: SurfaceHolder? = null
    private var state = State.Idle
    /** O que foi pedido; vale quando o vídeo preparar. */
    private var target = State.Idle
    private var seekWhenPrepared = 0
    private var videoWidth = 0
    private var videoHeight = 0
    private var surfaceWidth = 0
    private var surfaceHeight = 0
    private var buffered = 0
    private var controller: MediaController? = null
    private var onPrepared: MediaPlayer.OnPreparedListener? = null
    private var onCompletion: MediaPlayer.OnCompletionListener? = null
    private var onError: MediaPlayer.OnErrorListener? = null
    private val audio = context.getSystemService(Context.AUDIO_SERVICE) as AudioManager
    private val openTask = Runnable { openNow() }

    init {
        holder.addCallback(object : SurfaceHolder.Callback {
            override fun surfaceCreated(holder: SurfaceHolder) { surfaceHolder = holder; open() }
            override fun surfaceChanged(holder: SurfaceHolder, format: Int, width: Int, height: Int) {
                surfaceWidth = width
                surfaceHeight = height
                if (player != null && target == State.Playing && videoWidth == width && videoHeight == height) {
                    if (seekWhenPrepared != 0) seekTo(seekWhenPrepared)
                    start()
                }
            }
            override fun surfaceDestroyed(holder: SurfaceHolder) {
                surfaceHolder = null
                controller?.hide()
                letGo(clearTarget = true)
            }
        })
        isFocusable = true
        isFocusableInTouchMode = true
        requestFocus()
    }

    fun setVideoURI(value: Uri?) {
        uri = value
        seekWhenPrepared = 0
        open()
        requestLayout()
        invalidate()
    }

    fun setMediaController(value: MediaController?) {
        controller?.hide()
        controller = value
        attachController()
    }

    fun setOnPreparedListener(listener: MediaPlayer.OnPreparedListener?) { onPrepared = listener }
    fun setOnCompletionListener(listener: MediaPlayer.OnCompletionListener?) { onCompletion = listener }
    fun setOnErrorListener(listener: MediaPlayer.OnErrorListener?) { onError = listener }

    fun stopPlayback() = letGo(clearTarget = true)

    private fun open() {
        if (uri == null || surfaceHolder == null) return
        letGo(clearTarget = false)
        PlayerRelease.whenFree(openTask)
    }

    private fun openNow() {
        val source = uri ?: return
        val screen = surfaceHolder ?: return
        requestAudioFocus()
        val next = MediaPlayer()
        player = next
        buffered = 0
        next.setOnPreparedListener { if (it === player) prepared(it) }
        next.setOnVideoSizeChangedListener { mp, _, _ ->
            if (mp === player) {
                videoWidth = mp.videoWidth
                videoHeight = mp.videoHeight
                if (videoWidth != 0 && videoHeight != 0) { holder.setFixedSize(videoWidth, videoHeight); requestLayout() }
            }
        }
        next.setOnCompletionListener { if (it === player) completed(it) }
        next.setOnErrorListener { mp, what, extra -> if (mp === player) failed(mp, what, extra); true }
        next.setOnBufferingUpdateListener { mp, percent -> if (mp === player) buffered = percent }
        try {
            next.setDataSource(context, source)
            // A Surface, não o holder: com o holder o player velho, solto mais tarde noutra thread,
            // apagaria o "manter a tela acesa" do novo. Aqui quem cuida disso é a view.
            next.setSurface(screen.surface)
            next.setAudioAttributes(AudioAttributes.Builder().setUsage(AudioAttributes.USAGE_MEDIA)
                .setContentType(AudioAttributes.CONTENT_TYPE_MOVIE).build())
            next.prepareAsync()
            state = State.Preparing
            attachController()
        } catch (e: IOException) {
            openFailed(next, e)
        } catch (e: IllegalArgumentException) {
            openFailed(next, e)
        }
    }

    private fun openFailed(mp: MediaPlayer, cause: Exception) {
        android.util.Log.w("Aurea", "vídeo não abriu", cause)
        failed(mp, MediaPlayer.MEDIA_ERROR_UNKNOWN, 0)
    }

    private fun prepared(mp: MediaPlayer) {
        state = State.Prepared
        onPrepared?.onPrepared(mp)
        controller?.isEnabled = true
        videoWidth = mp.videoWidth
        videoHeight = mp.videoHeight
        val seek = seekWhenPrepared   // o seekTo abaixo zera
        if (seek != 0) seekTo(seek)
        if (videoWidth == 0 || videoHeight == 0) {
            if (target == State.Playing) start()
            return
        }
        holder.setFixedSize(videoWidth, videoHeight)
        // Superfície ainda noutro tamanho: quem começa é o surfaceChanged.
        if (surfaceWidth != videoWidth || surfaceHeight != videoHeight) return
        if (target == State.Playing) {
            start()
            controller?.show()
        } else if (!isPlaying() && (seek != 0 || getCurrentPosition() > 0)) {
            controller?.show(0)   // parado no meio: os controles ficam
        }
    }

    private fun completed(mp: MediaPlayer) {
        state = State.Completed
        target = State.Completed
        keepScreenOn = false
        controller?.hide()
        onCompletion?.onCompletion(mp)
        abandonAudioFocus()
    }

    private fun failed(mp: MediaPlayer, what: Int, extra: Int) {
        state = State.Error
        target = State.Error
        keepScreenOn = false
        controller?.hide()
        if (onError?.onError(mp, what, extra) == true || windowToken == null) return
        AlertDialog.Builder(context)
            .setMessage(if (what == MediaPlayer.MEDIA_ERROR_NOT_VALID_FOR_PROGRESSIVE_PLAYBACK)
                android.R.string.VideoView_error_text_invalid_progressive_playback else android.R.string.VideoView_error_text_unknown)
            .setPositiveButton(android.R.string.VideoView_error_button) { _, _ -> onCompletion?.onCompletion(mp) }
            .setCancelable(false)
            .show()
    }

    /** Larga o player: a tela segue na hora e a soltura termina noutra thread. */
    private fun letGo(clearTarget: Boolean) {
        PlayerRelease.cancel(openTask)
        state = State.Idle
        if (clearTarget) target = State.Idle
        keepScreenOn = false
        val old = player ?: return
        player = null
        PlayerRelease.release(old)
        abandonAudioFocus()
    }

    // Sem ouvinte, como o VideoView: só avisa os outros apps.
    @Suppress("DEPRECATION")
    private fun requestAudioFocus() { audio.requestAudioFocus(null, AudioManager.STREAM_MUSIC, AudioManager.AUDIOFOCUS_GAIN) }

    @Suppress("DEPRECATION")
    private fun abandonAudioFocus() { audio.abandonAudioFocus(null) }

    private fun attachController() {
        val bar = controller ?: return
        if (player == null) return
        bar.setMediaPlayer(this)
        bar.setAnchorView(parent as? View ?: this)
        bar.isEnabled = playable() != null
    }

    private fun playable(): MediaPlayer? =
        player.takeIf { state != State.Error && state != State.Idle && state != State.Preparing }

    override fun start() {
        playable()?.let { it.start(); state = State.Playing; keepScreenOn = true }
        target = State.Playing
    }

    override fun pause() {
        playable()?.let { if (it.isPlaying) { it.pause(); state = State.Paused; keepScreenOn = false } }
        target = State.Paused
    }

    override fun seekTo(ms: Int) {
        val mp = playable()
        if (mp != null) mp.seekTo(ms)
        seekWhenPrepared = if (mp != null) 0 else ms
    }

    override fun getDuration(): Int = playable()?.duration ?: -1
    override fun getCurrentPosition(): Int = playable()?.currentPosition ?: 0
    override fun isPlaying(): Boolean = playable()?.isPlaying == true
    override fun getBufferPercentage(): Int = if (player != null) buffered else 0
    override fun canPause(): Boolean = true
    override fun canSeekBackward(): Boolean = true
    override fun canSeekForward(): Boolean = true
    override fun getAudioSessionId(): Int = player?.audioSessionId ?: 0

    private fun toggleController() {
        val bar = controller ?: return
        if (bar.isShowing) bar.hide() else bar.show()
    }

    override fun onTouchEvent(event: MotionEvent): Boolean {
        if (event.action == MotionEvent.ACTION_DOWN && playable() != null) toggleController()
        return super.onTouchEvent(event)
    }

    override fun onKeyDown(keyCode: Int, event: KeyEvent): Boolean {
        val bar = controller
        if (bar == null || playable() == null) return super.onKeyDown(keyCode, event)
        val play = when (keyCode) {
            KeyEvent.KEYCODE_HEADSETHOOK, KeyEvent.KEYCODE_MEDIA_PLAY_PAUSE -> !isPlaying()
            KeyEvent.KEYCODE_MEDIA_PLAY -> true
            KeyEvent.KEYCODE_MEDIA_STOP, KeyEvent.KEYCODE_MEDIA_PAUSE -> false
            KeyEvent.KEYCODE_BACK, KeyEvent.KEYCODE_VOLUME_UP, KeyEvent.KEYCODE_VOLUME_DOWN, KeyEvent.KEYCODE_VOLUME_MUTE,
            KeyEvent.KEYCODE_MENU, KeyEvent.KEYCODE_CALL, KeyEvent.KEYCODE_ENDCALL -> return super.onKeyDown(keyCode, event)
            else -> { toggleController(); return super.onKeyDown(keyCode, event) }
        }
        if (play != isPlaying()) { if (play) { start(); bar.hide() } else { pause(); bar.show() } }
        return true
    }

    override fun getAccessibilityClassName(): CharSequence = VideoView::class.java.name

    /** Cabe no espaço dado sem esticar o vídeo. */
    override fun onMeasure(widthMeasureSpec: Int, heightMeasureSpec: Int) {
        var width = View.getDefaultSize(videoWidth, widthMeasureSpec)
        var height = View.getDefaultSize(videoHeight, heightMeasureSpec)
        if (videoWidth > 0 && videoHeight > 0) {
            val wMode = MeasureSpec.getMode(widthMeasureSpec); val wSize = MeasureSpec.getSize(widthMeasureSpec)
            val hMode = MeasureSpec.getMode(heightMeasureSpec); val hSize = MeasureSpec.getSize(heightMeasureSpec)
            if (wMode == MeasureSpec.EXACTLY && hMode == MeasureSpec.EXACTLY) {
                width = wSize
                height = hSize
                if (videoWidth * height < width * videoHeight) width = height * videoWidth / videoHeight
                else if (videoWidth * height > width * videoHeight) height = width * videoHeight / videoWidth
            } else if (wMode == MeasureSpec.EXACTLY) {
                width = wSize
                height = width * videoHeight / videoWidth
                if (hMode == MeasureSpec.AT_MOST && height > hSize) height = hSize
            } else if (hMode == MeasureSpec.EXACTLY) {
                height = hSize
                width = height * videoWidth / videoHeight
                if (wMode == MeasureSpec.AT_MOST && width > wSize) width = wSize
            } else {
                width = videoWidth
                height = videoHeight
                if (hMode == MeasureSpec.AT_MOST && height > hSize) { height = hSize; width = height * videoWidth / videoHeight }
                if (wMode == MeasureSpec.AT_MOST && width > wSize) { width = wSize; height = width * videoHeight / videoWidth }
            }
        }
        setMeasuredDimension(width, height)
    }
}
