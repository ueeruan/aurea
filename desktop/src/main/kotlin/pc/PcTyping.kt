package com.aurea.pc

import androidx.compose.runtime.Composable
import androidx.compose.ui.ExperimentalComposeUiApi
import androidx.compose.ui.input.key.Key
import androidx.compose.ui.input.key.KeyEvent
import androidx.compose.ui.input.key.KeyEventType
import androidx.compose.ui.input.key.isCtrlPressed
import androidx.compose.ui.input.key.key
import androidx.compose.ui.input.key.type
import androidx.compose.ui.input.key.utf16CodePoint
import androidx.compose.ui.platform.InterceptPlatformTextInput
import com.aurea.aurea.ui.ds.PhysicalKeypad

/** Sabe quando a pessoa está escrevendo: aí o teclado é do campo, nunca dos atalhos. */
object PcTyping {
    private var sessions = 0
    /**
     * Um campo de texto está com o cursor (qualquer tela, painel ou menu).
     * Feedback 10/12 ("escrevendo na busca de efeitos/transições, o F põe o vídeo em tela
     * cheia"): além da contagem do [Watch], vale o que a própria janela diz — o componente
     * com o foco do AWT (ou um pai dele) tem um método de entrada aberto enquanto há uma
     * sessão de texto do Compose, mesmo num campo que o [Watch] não alcançou.
     */
    val active: Boolean get() = sessions > 0 || awtTextInput()

    private fun awtTextInput(): Boolean {
        var c: java.awt.Component? = java.awt.KeyboardFocusManager.getCurrentKeyboardFocusManager().focusOwner
        while (c != null) {
            if (runCatching { c.inputMethodRequests }.getOrNull() != null) return true
            c = c.parent
        }
        return false
    }
    internal val always = setOf(Key.F1, Key.F2, Key.F3, Key.F4, Key.F9, Key.F11)

    @OptIn(ExperimentalComposeUiApi::class)
    @Composable
    fun Watch(content: @Composable () -> Unit) = InterceptPlatformTextInput(
        interceptor = { request, next -> sessions++; try { next.startInputMethod(request) } finally { sessions-- } },
        content = content,
    )

    /** As teclas do PC no teclado numérico do Aurea ([com.aurea.aurea.ui.ds.NumericKeypadSheet]). */
    fun keypad(e: KeyEvent): Boolean {
        val send = PhysicalKeypad.handler ?: return false
        if (e.type != KeyEventType.KeyDown) return true
        when (e.key) {
            Key.Enter, Key.NumPadEnter -> send("ok")
            Key.Escape -> send("cancel")
            Key.Tab -> send("next")
            Key.DirectionUp, Key.DirectionDown -> send("step:" + (if (e.key == Key.DirectionUp) 1f else -1f) * (if (PcKeys.shift) 10f else if (PcKeys.ctrl) 0.1f else 1f))
            Key.Backspace, Key.Delete -> send("⌫")
            else -> if (!e.isCtrlPressed) when (val c = e.utf16CodePoint.toChar()) {
                in '0'..'9', '%', ':', '=', '+' -> send(c.toString())
                ',', '.' -> send(",")
                '-' -> send("−")
                '*', 'x', 'X' -> send("×")
                '/' -> send("÷")
                else -> Unit
            }
        }
        return true
    }
}
