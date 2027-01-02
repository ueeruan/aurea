package com.aurea.aurea.state

import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableFloatStateOf
import androidx.compose.runtime.setValue

/** O que está aplicado no som da camada (0..1). [stale]: a camada saiu do trecho limpo e toca o original. */
data class AudioCleanApplied(val denoise: Float = 0f, val voice: Float = 0f, val stale: Boolean = false)

/** Uma limpeza em andamento em [layer]; [split] = separar voz e música. */
class AudioCleanJob(val layer: Long, val split: Boolean, val denoise: Float, val voice: Float) {
    var progress by mutableFloatStateOf(0f)
}
