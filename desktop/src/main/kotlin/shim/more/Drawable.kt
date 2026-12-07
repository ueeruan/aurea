@file:Suppress("unused")

package android.graphics.drawable

open class Drawable
class AnimatedImageDrawable : Drawable() {
    fun start() {}
    fun stop() {}
    val isRunning: Boolean get() = false
    var repeatCount: Int = 0
    companion object { const val REPEAT_INFINITE = -1 }
}
