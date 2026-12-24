package com.aurea.pc

import androidx.compose.ui.window.WindowExceptionHandler
import androidx.compose.ui.window.WindowExceptionHandlerFactory
import com.aurea.aurea.MainActivity
import org.json.JSONObject
import java.io.File

/**
 * O que fazer quando algo quebra no Aurea PC. Antes, qualquer exceção num
 * clique abria um aviso do Java e fechava o programa; agora ela vai para o
 * relatório e a edição segue. Se quem quebrou foi a própria tela, o projeto é
 * gravado e o programa abre de novo.
 */
object PcCrash {
    private val started = System.currentTimeMillis()
    private val recent = ArrayDeque<Long>()
    private var leaving = false
    private const val REOPENED = "AUREA_REABERTO"

    fun handler(activity: MainActivity) = WindowExceptionHandlerFactory { WindowExceptionHandler { e -> handle(activity, e) } }

    private fun handle(activity: MainActivity, e: Throwable) {
        if (leaving) return
        val now = System.currentTimeMillis()
        recent.addLast(now)
        while (now - recent.first() > 4000) recent.removeFirst()
        // O mesmo erro a cada quadro: um relatório basta.
        if (recent.size == 1) Thread.getDefaultUncaughtExceptionHandler()?.uncaughtException(Thread.currentThread(), e)
        val screenBroken = e is VirtualMachineError || recent.size >= 6 ||
            generateSequence(e) { it.cause }.take(5).any { t -> t.stackTrace.any { "Recomposer" in it.className || "CompositionImpl" in it.className || "MeasurePolicy" in it.className } }
        if (!screenBroken) return
        leaving = true
        runCatching { activity.onStop(); activity.destroy() }
        // Quebrou logo ao abrir: tenta de novo uma vez só; se repetir, avisa em vez de ficar abrindo e fechando.
        val early = now - started <= 45_000
        val reopened = (!early || System.getenv(REOPENED) == null) && System.getProperty("jpackage.app-path")?.let { app ->
            runCatching {
                ProcessBuilder(app).apply { if (early) environment()[REOPENED] = "1" else environment().remove(REOPENED) }.start()
            }.isSuccess
        } == true
        if (!reopened) javax.swing.JOptionPane.showMessageDialog(null, PcApp.context.getString(com.aurea.aurea.R.string.pc_crashed), "Aurea", javax.swing.JOptionPane.ERROR_MESSAGE)
        kotlin.system.exitProcess(1)
    }

    private val skia = File(PcPaths.data, "janela.txt")

    /** Como a janela é desenhada: Direct3D, a não ser que o driver dele já tenha derrubado o programa neste PC. Antes da primeira janela. */
    fun pickWindowApi() {
        collect()
        runCatching { skia.readText().trim() }.getOrNull()?.takeIf { it == "OPENGL" || it == "SOFTWARE" }?.let { System.setProperty("skiko.renderApi", it) }
    }

    /** O driver de vídeo caiu desenhando a janela: a próxima abertura usa outro caminho (Direct3D, OpenGL, processador). */
    private fun healWindow(module: String) {
        val m = module.lowercase()
        val now = runCatching { skia.readText().trim() }.getOrDefault("")
        val direct = listOf("d3d12", "dxgi", "d3d11", "amdxc", "atidxx", "nvwgf2", "igd12", "igd10", "igd11", "igc", "skiko").any { m.startsWith(it) }
        val gl = now == "OPENGL" && listOf("opengl32", "atio6axx", "nvoglv", "ig", "skiko").any { m.startsWith(it) }
        if (now.isEmpty() && direct) skia.writeText("OPENGL") else if (gl) skia.writeText("SOFTWARE")
    }

    /**
     * Falha nativa da sessão anterior: o hs_err do Java vira um relatório igual
     * aos outros. Só a parte que diz ONDE quebrou (versão, linhas de execução da
     * falha); memória, variáveis de ambiente e lista de programas ficam de fora.
     */
    fun collect() {
        val dirs = listOfNotNull(System.getProperty("jpackage.app-path")?.let { File(it).resolveSibling("app") }, System.getProperty("java.io.tmpdir")?.let(::File))
        val out = File(PcPaths.files, "crash/java").apply { mkdirs() }
        dirs.distinct().flatMap { d -> d.listFiles { f -> f.name.startsWith("hs_err") && f.name.endsWith(".log") }.orEmpty().toList() }.forEach { f ->
            runCatching {
                val text = f.readText(Charsets.ISO_8859_1)
                // A pasta temporária é de todos os programas em Java.
                if (!text.contains("com.aurea.pc.MainKt")) return@forEach
                val where = text.lineSequence().takeWhile { !it.startsWith("Registers:") && "P R O C E S S" !in it }
                    .filterNot { it.startsWith("Command Line:") || it.startsWith("Host:") }.joinToString("\n")
                val pid = Regex("pid=(\\d+)").find(text)?.groupValues?.get(1)?.toIntOrNull() ?: 0
                val at = f.lastModified()
                File(out, "java-$at-$pid.json").writeText(JSONObject().put("pid", pid).put("ts", at).put("thread", "native").put("phase", "").put("stack", where).toString())
                PcLog.write('E', "AureaPC", "a sessão anterior fechou por uma falha nativa (${f.name})", null)
                healWindow(Regex("""# Problematic frame:\s*#\s*C\s*\[([^+\]]+)""").find(text)?.groupValues?.get(1).orEmpty())
                f.copyTo(File(PcPaths.logs, f.name), overwrite = true)
                f.delete()
            }
        }
        // As cópias ficam para o suporte; só as últimas.
        PcPaths.logs.listFiles { f -> f.name.startsWith("hs_err") }.orEmpty().sortedByDescending { it.lastModified() }.drop(5).forEach { it.delete() }
    }
}
