package com.aurea.pc

import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.setValue
import com.aurea.aurea.engine.DeviceProfile

/**
 * O quanto o Aurea PC pode gastar. O motor já escolhe prévia, sombras,
 * partículas, cópias leves e caches pela memória que a plataforma informa
 * (DeviceCapabilities.cpp): no modo leve ele recebe no máximo 4 GB e monta o
 * plano de entrada. A exportação não perde qualidade em nenhum modo.
 */
object PcPerf {
    enum class Mode { Auto, Light, Full }

    private val prefs by lazy { PcApp.context.getSharedPreferences("pc_perf", android.content.Context.MODE_PRIVATE) }
    private const val LIGHT_BYTES = 4L shl 30

    val cores: Int = Runtime.getRuntime().availableProcessors()
    val ramBytes: Long by lazy {
        (java.lang.management.ManagementFactory.getOperatingSystemMXBean() as? com.sun.management.OperatingSystemMXBean)?.totalMemorySize ?: (16L shl 30)
    }

    /** A placa de vídeo da última abertura (o motor só a conhece depois de subir). */
    var gpu by mutableStateOf("")
        private set
    var mode by mutableStateOf(Mode.Auto)
        private set
    /** Esta abertura está no modo leve: trocar vale na próxima. */
    var active = false
        private set

    private val integrated get() = Regex("intel(?!.*\\barc\\b)|radeon\\(tm\\) graphics|vega \\d+ graphics|radeon graphics|basic render|llvmpipe|swiftshader", RegexOption.IGNORE_CASE).containsMatchIn(gpu)

    /** PC fraco: até 6 GB, até 4 núcleos lógicos, ou vídeo integrado com até 8 núcleos ou 8 GB. */
    val weak: Boolean get() = ramBytes < 6500L shl 20 || cores <= 4 || integrated && (cores <= 8 || ramBytes < 8600L shl 20)
    val light: Boolean get() = when (mode) { Mode.Auto -> weak; Mode.Light -> true; Mode.Full -> false }

    fun reported(total: Long): Long = if (active) minOf(total, LIGHT_BYTES) else total

    /** O orçamento do motor é um quarto do livre: no modo leve, até 2 GB contam como livres. */
    fun reportedFree(free: Long): Long = if (active) minOf(free, 2L shl 30) else free

    /** Antes do motor subir. */
    fun install() {
        mode = runCatching { Mode.valueOf(prefs.getString("mode", null) ?: "Auto") }.getOrDefault(Mode.Auto)
        gpu = prefs.getString("gpu", null).orEmpty()
        uiScale = prefs.getFloat("uiScale", 1f).coerceIn(0.8f, 1.5f)
        active = light
        // A sondagem guardada traz a memória do modo anterior: mede de novo.
        if (prefs.getString("applied", null) != "$active") {
            DeviceProfile.forget(PcApp.context)
            prefs.edit().putString("applied", "$active").apply()
        }
        PcLog.write('I', "PcPerf", "modo=$mode leve=$active nucleos=$cores ram=${ramBytes shr 20} MB gpu=$gpu", null)
    }

    fun change(next: Mode) {
        mode = next
        prefs.edit().putString("mode", next.name).apply()
    }

    fun engineReady(name: String) {
        if (name.isBlank() || name == gpu) return
        gpu = name
        prefs.edit().putString("gpu", name).apply()
    }

    /** O tamanho da interface, escolhido nas Configurações. */
    var uiScale by mutableStateOf(1f)
        private set
    fun changeScale(v: Float) { uiScale = v; prefs.edit().putFloat("uiScale", v).apply() }
}
