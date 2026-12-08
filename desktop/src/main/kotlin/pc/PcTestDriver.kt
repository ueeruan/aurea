package com.aurea.pc

import java.awt.Component
import java.awt.Container
import java.awt.EventQueue
import java.awt.event.InputEvent
import java.awt.event.KeyEvent
import java.awt.event.MouseEvent
import java.awt.event.MouseWheelEvent
import java.io.File

/**
 * Roteiro de teste da janela, sem usar o mouse nem o teclado de quem está no
 * computador: só liga com AUREA_PC_DRIVER=<pasta>. Cada linha de `cmd.txt` vira
 * eventos entregues à própria janela (px da área de conteúdo); `done.txt` diz
 * que terminou.
 *
 *   click x y [mods] · dbl x y · drag x1 y1 x2 y2 [mods] · move x y
 *   wheel x y voltas [mods] · key CÓDIGO [mods] · type texto · wait ms · size l a
 *   mods: ctrl+shift+alt+right+middle
 */
object PcTestDriver {
    fun start(window: java.awt.Window) {
        val dir = System.getenv("AUREA_PC_DRIVER")?.let(::File)?.takeIf { it.isDirectory } ?: return
        Thread({
            val cmd = File(dir, "cmd.txt")
            while (true) {
                Thread.sleep(100)
                if (!cmd.isFile) continue
                val lines = runCatching { cmd.readLines() }.getOrNull() ?: continue
                if (!cmd.delete()) continue
                val error = runCatching { lines.filter { it.isNotBlank() }.forEach { run(window, it.trim()) } }.exceptionOrNull()
                File(dir, "done.txt").writeText(error?.toString() ?: "ok")
            }
        }, "aurea-test-driver").apply { isDaemon = true }.start()
    }

    private fun surface(c: Component): Component? {
        if (c.mouseListeners.isNotEmpty() && c.keyListeners.isNotEmpty()) return c
        return (c as? Container)?.components?.firstNotNullOfOrNull { surface(it) }
    }

    private fun mods(text: String?): Int {
        var m = 0
        text?.split('+')?.forEach {
            m = m or when (it) {
                "ctrl" -> InputEvent.CTRL_DOWN_MASK
                "shift" -> InputEvent.SHIFT_DOWN_MASK
                "alt" -> InputEvent.ALT_DOWN_MASK
                else -> 0
            }
        }
        return m
    }

    private fun run(window: java.awt.Window, line: String) {
        val a = line.split(' ')
        fun n(i: Int) = a[i].toInt()
        val c = checkNotNull(surface((window as javax.swing.JFrame).contentPane) ?: surface(window)) { "sem superfície" }
        fun ui(block: () -> Unit) { EventQueue.invokeAndWait(block); Thread.sleep(16) }
        fun mouse(id: Int, x: Int, y: Int, extra: String?, down: Boolean) {
            val which = if (extra?.contains("right") == true) 3 else if (extra?.contains("middle") == true) 2 else 1
            val held = if (down) InputEvent.getMaskForButton(which) else 0
            val button = if (id == MouseEvent.MOUSE_PRESSED || id == MouseEvent.MOUSE_RELEASED) which else 0
            ui { c.dispatchEvent(MouseEvent(c, id, System.currentTimeMillis(), mods(extra) or held, x, y, 1, false, button)) }
        }
        fun click(x: Int, y: Int, extra: String?) {
            mouse(MouseEvent.MOUSE_MOVED, x, y, extra, false)
            mouse(MouseEvent.MOUSE_PRESSED, x, y, extra, true)
            mouse(MouseEvent.MOUSE_RELEASED, x, y, extra, false)
        }
        fun key(code: Int, char: Char, m: Int) = ui {
            val typed = char != KeyEvent.CHAR_UNDEFINED && m and (InputEvent.CTRL_DOWN_MASK or InputEvent.ALT_DOWN_MASK) == 0
            c.keyListeners.forEach { it.keyPressed(KeyEvent(c, KeyEvent.KEY_PRESSED, System.currentTimeMillis(), m, code, char)) }
            if (typed) c.keyListeners.forEach { it.keyTyped(KeyEvent(c, KeyEvent.KEY_TYPED, System.currentTimeMillis(), m, KeyEvent.VK_UNDEFINED, char)) }
            c.keyListeners.forEach { it.keyReleased(KeyEvent(c, KeyEvent.KEY_RELEASED, System.currentTimeMillis(), m, code, char)) }
        }
        when (a[0]) {
            "click" -> click(n(1), n(2), a.getOrNull(3))
            "dbl" -> { click(n(1), n(2), null); click(n(1), n(2), null) }
            "move" -> mouse(MouseEvent.MOUSE_MOVED, n(1), n(2), null, false)
            "drag" -> {
                val extra = a.getOrNull(5)
                mouse(MouseEvent.MOUSE_MOVED, n(1), n(2), extra, false)
                mouse(MouseEvent.MOUSE_PRESSED, n(1), n(2), extra, true)
                for (i in 1..12) mouse(MouseEvent.MOUSE_DRAGGED, n(1) + (n(3) - n(1)) * i / 12, n(2) + (n(4) - n(2)) * i / 12, extra, true)
                mouse(MouseEvent.MOUSE_RELEASED, n(3), n(4), extra, false)
            }
            "wheel" -> ui {
                c.dispatchEvent(MouseWheelEvent(c, MouseEvent.MOUSE_WHEEL, System.currentTimeMillis(), mods(a.getOrNull(4)), n(1), n(2), 0, false,
                    MouseWheelEvent.WHEEL_UNIT_SCROLL, 3, n(3)))
            }
            "key" -> {
                val code = KeyEvent::class.java.getField("VK_" + a[1]).getInt(null)
                val char = when { a[1].length == 1 -> a[1].lowercase()[0]; a[1] == "SPACE" -> ' '; else -> KeyEvent.CHAR_UNDEFINED }
                key(code, char, mods(a.getOrNull(2)))
            }
            "type" -> line.substringAfter(' ').forEach { key(KeyEvent.getExtendedKeyCodeForChar(it.code), it, 0) }
            "wait" -> Thread.sleep(a[1].toLong())
            "size" -> ui { window.setSize(n(1), n(2)) }
            else -> error("comando: $line")
        }
    }
}
