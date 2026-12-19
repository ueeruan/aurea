package com.aurea.aurea.editor

import android.net.Uri
import androidx.annotation.StringRes
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableFloatStateOf
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.setValue
import com.aurea.aurea.R
import com.aurea.aurea.engine.AureaEngine
import kotlinx.coroutines.CoroutineScope
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.delay
import kotlinx.coroutines.launch
import kotlinx.coroutines.withContext

/** Os controles do personagem: a mesma ordem de `face_rig::Param` no motor. */
internal object CharacterParam {
    const val TURN = 0
    const val NOD = 1
    const val TILT = 2
    const val EYE_LEFT = 3
    const val EYE_RIGHT = 4
    const val MOUTH = 5
    const val SMILE = 6
    const val BROW_LEFT = 7
    const val BROW_RIGHT = 8
    const val SWAY = 9
    const val BREATH = 10
    const val BREATH_RATE = 11
    const val HAIR = 23
    const val GAZE_X = 25
    const val GAZE_Y = 26
    const val BLINK = 27
    const val IDLE = 28
    // Braços e pernas; esquerda = lado esquerdo da imagem, direita = o seguinte.
    const val ARM_LIFT = 29
    const val ELBOW = 31
    const val HAND = 33
    const val LEG_LIFT = 35
    const val KNEE = 37
    const val FOOT = 39
    const val LIMBS_FOUND = 59
    /** Cabelo puxado pela mão; com keyframes, fica onde a pessoa deixou. */
    const val HAIR_PULL_X = 60
    const val HAIR_PULL_Y = 61
    /** −1 redonda ("o") .. 1 esticada ("i"); só no personagem separado. */
    const val MOUTH_FORM = 62
    const val COUNT = 63

    /** O que "Gravar pose" grava (Engine::character_pose_key). */
    val POSE = intArrayOf(TURN, NOD, TILT, EYE_LEFT, EYE_RIGHT, MOUTH, SMILE, BROW_LEFT, BROW_RIGHT, SWAY, GAZE_X, GAZE_Y) +
        IntArray(12) { ARM_LIFT + it } + intArrayOf(HAIR_PULL_X, HAIR_PULL_Y, MOUTH_FORM)
}

/** Uma leitura de `Engine::query_character` (4 de cabeçalho + valores + keyframes). */
internal class CharacterInfo(private val v: FloatArray) {
    val exists get() = v[0] > 0.5f
    /** O personagem está separado em partes (o modo completo). */
    val split get() = v[0] > 1.5f
    val copied get() = v[2] > 0.5f
    val locked get() = v[3] > 0.5f
    operator fun get(param: Int): Float = v[HEADER + param]
    private fun limb(bit: Int) = (v[HEADER + CharacterParam.LIMBS_FOUND].toInt() shr bit) and 1 != 0
    /** O membro foi separado do tronco ([side] 0 = esquerda da imagem). */
    fun arm(side: Int) = limb(side)
    fun leg(side: Int) = limb(2 + side)
    /** A mão (ou o pé) aparece e gira sozinha. */
    fun hand(side: Int) = limb(side) && limb(8 + side)
    fun foot(side: Int) = limb(2 + side) && limb(10 + side)
    val arms get() = arm(0) || arm(1)
    val legs get() = leg(0) || leg(1)
    val poseHere get() = CharacterParam.POSE.any { v[HEADER + CharacterParam.COUNT + it] > 1.5f }
    val animated get() = CharacterParam.POSE.any { v[HEADER + CharacterParam.COUNT + it] > 0.5f }

    companion object {
        const val HEADER = 4
        const val FLOATS = HEADER + 2 * CharacterParam.COUNT
    }
}

/** "Copiar de um vídeo": a leitura em curso e os ajustes dela; a regra mora no motor. */
internal class CharacterCopyState(
    private val engine: AureaEngine,
    private val scope: CoroutineScope,
    private val onWritten: () -> Unit,
    private val onCopied: (frames: Int) -> Unit,
) {
    var running by mutableStateOf(false)
        private set
    var progress by mutableFloatStateOf(0f)
        private set
    @get:StringRes var error by mutableStateOf<Int?>(null)
        private set

    var strength by mutableFloatStateOf(100f)
    var smoothing by mutableFloatStateOf(40f)
    var mirror by mutableStateOf(false)
    var head by mutableStateOf(true)
    var eyes by mutableStateOf(true)
    var mouth by mutableStateOf(true)
    var brows by mutableStateOf(true)
    var body by mutableStateOf(true)

    private fun options(): FloatArray {
        fun f(on: Boolean) = if (on) 1f else 0f
        return floatArrayOf(strength / 100f, smoothing / 100f, f(mirror), f(head), f(eyes), f(mouth), f(brows), f(body))
    }

    /** [video] = camada de vídeo da timeline; 0 = um arquivo, achado por [path] já na thread de IO. */
    fun start(layer: Long, video: Long, path: suspend () -> String = { "" }) {
        if (running) return
        running = true
        progress = 0f
        error = null
        val chosen = options()
        scope.launch {
            val poll = launch {
                while (true) {
                    progress = engine.characterProgress().coerceIn(0f, 1f)
                    delay(120)
                }
            }
            val result = try {
                withContext(Dispatchers.IO) {
                    val file = if (video == 0L) path() else ""
                    if (video == 0L && file.isEmpty()) -IO_ERROR else engine.characterCopyVideo(layer, video, file, chosen)
                }
            } finally {
                poll.cancel()
                running = false
            }
            error = when {
                result > 0 || -result == CANCELLED -> null
                -result == NOT_FOUND -> R.string.l2d_video_no_face
                -result == INVALID_ARGUMENT -> R.string.l2d_video_no_overlap
                else -> R.string.l2d_video_failed
            }
            if (result > 0) { onWritten(); onCopied(result) }
        }
    }

    fun start(layer: Long, uri: Uri, resolve: (Uri) -> String) = start(layer, 0L) { resolve(uri) }

    fun cancel() { if (running) engine.characterCancel() }

    /** Refaz os keyframes do último vídeo com os ajustes de agora (não lê o vídeo de novo). */
    fun retune(layer: Long) { if (engine.characterRetune(layer, options(), false)) onWritten() }

    private companion object {
        // Errc do motor (core/Result.hpp).
        const val INVALID_ARGUMENT = 1
        const val NOT_FOUND = 3
        const val IO_ERROR = 10
        const val CANCELLED = 25
    }
}
