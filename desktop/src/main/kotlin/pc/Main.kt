package com.aurea.pc

import android.content.res.Configuration
import android.util.DisplayMetrics
import androidx.compose.animation.AnimatedVisibility
import androidx.compose.animation.fadeIn
import androidx.compose.animation.fadeOut
import androidx.compose.foundation.background
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.BoxWithConstraints
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.widthIn
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.runtime.CompositionLocalProvider
import androidx.compose.runtime.DisposableEffect
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.key
import androidx.compose.runtime.remember
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.graphics.painter.BitmapPainter
import androidx.compose.ui.input.key.Key
import androidx.compose.ui.input.key.KeyEventType
import androidx.compose.ui.input.key.isCtrlPressed
import androidx.compose.ui.input.key.key
import androidx.compose.ui.input.key.type
import androidx.compose.ui.input.pointer.PointerEventPass
import androidx.compose.ui.input.pointer.PointerEventType
import androidx.compose.ui.input.pointer.pointerInput
import androidx.compose.ui.input.pointer.isAltPressed
import androidx.compose.ui.platform.LocalConfiguration
import androidx.compose.ui.platform.LocalContext
import androidx.compose.ui.platform.LocalDensity
import androidx.compose.ui.unit.Density
import androidx.compose.ui.unit.DpSize
import androidx.compose.ui.unit.dp
import androidx.compose.ui.unit.sp
import androidx.compose.ui.window.Window
import androidx.compose.ui.window.WindowPlacement
import androidx.compose.ui.window.WindowPosition
import androidx.compose.ui.window.application
import androidx.compose.ui.window.rememberWindowState
import androidx.lifecycle.viewmodel.compose.LocalViewModelStoreOwner
import com.aurea.aurea.MainActivity
import java.io.File

/**
 * O tablet do Aurea PC: a UI enxerga uma tela de iPad Pro 12,9" DEITADO
 * (1366 x 1024 pt), na escala que a janela permitir (ver TabletScreen).
 */
object TabletFrame {
    const val WIDTH_DP = 1366
    const val HEIGHT_DP = 1024
}

fun main(args: Array<String>) {
    // Link do AureaMCP com o Aurea já aberto: quem atende é a janela que está aberta.
    if (PcMcp.handOver(args)) return
    // Antes de qualquer janela: a thread da UI e as DLLs do FFmpeg que a aurea.dll usa.
    runCatching { PcCrash.pickWindowApi() }
    preloadNativeLibraries()
    PcKeyStore.install()
    PcKeys.install()
    // Interface do iPad (PcVariant): nenhuma troca de computador, só o teclado do After Effects.
    val ipad = PcVariant.ipad
    // Mouse na timeline: arrastar o clipe move na hora (no toque continua segurar e arrastar).
    com.aurea.aurea.editor.timeline.TimelinePlatform.mouseDragMovesClips = true
    com.aurea.aurea.ui.platform.PlatformFeatures.desktopAe = !ipad
    // Fonte da interface mais grossa no PC (a padrão do Skia sai fina no Windows).
    com.aurea.aurea.ui.platform.PlatformFeatures.uiFontFamily = PcFonts.uiFamily()
    // Cena 3D na organização do Blender (replace/PcScene3D*.kt): só no PC.
    com.aurea.aurea.ui.platform.PlatformFeatures.desktopScene3d = !ipad
    com.aurea.aurea.editor.installPcScene3D()
    // A Edição do celular no arranjo de computador (replace/PcStudio.kt): a tela principal do PC.
    if (!ipad) com.aurea.aurea.editor.PcStudio.install()
    com.aurea.aurea.ui.platform.PlatformFeatures.linkMedia = true
    com.aurea.aurea.ui.platform.PlatformFeatures.modelCompanions = PcMedia::modelCompanions
    com.aurea.aurea.ui.platform.PlatformFeatures.storePurchases = false
    if (!ipad) com.aurea.aurea.home.PcHome.install()
    PcMcp.install()
    PcScrub.install()
    if (ipad) {
        // A casca do editor aberta: os atalhos do After abrem os painéis e folhas dela.
        com.aurea.aurea.editor.PanelRouting.onEditorUi = { PcAeKeymap.ui = it }
    } else {
        // Timeline do Aurea com o tempo ancorado no início, como no After Effects.
        com.aurea.aurea.editor.timeline.TimelinePlatform.anchorAtStart = true
        // O editor de curva abre na janelinha de Curvas (o painel antigo não aparece no PC).
        com.aurea.aurea.editor.PanelRouting.curveHost = { com.aurea.aurea.editor.PcCurvePopup.open = true }
        // Como no AE: Efeitos ficam no cartão da direita (Controles de efeitos); os outros painéis
        // abrem na janela flutuante do editor (PcPanelWindow).
        com.aurea.aurea.editor.PanelRouting.panelHost = { com.aurea.aurea.editor.PcPanelWindow.route(it) }
    }
    // AUREA_SELFTEST=vault: confere o cofre de chaves (o token da conta) e sai.
    // AUREA_SELFTEST=probe:<arquivo>: o que o MediaMetadataRetriever do PC lê do arquivo.
    System.getenv("AUREA_SELFTEST")?.takeIf { it.startsWith("probe:") }?.let { arg ->
        val f = File(arg.removePrefix("probe:"))
        println("SELFTEST probe exists=${f.isFile} meta=" + PcMedia.probe(f))
        kotlin.system.exitProcess(0)
    }
    // AUREA_SELFTEST=crash: quebra de propósito, para conferir o relatório de falha nativa.
    if (System.getenv("AUREA_SELFTEST") == "crash") {
        val u = Class.forName("sun.misc.Unsafe").getDeclaredField("theUnsafe").apply { isAccessible = true }.get(null) as sun.misc.Unsafe
        u.putAddress(8L, 1L)
    }
    if (System.getenv("AUREA_SELFTEST") == "vault") {
        val v = com.aurea.aurea.captions.KeyVault(PcApp.context)
        v.put("selftest", "ok-123")
        val back = v.get("selftest")
        v.remove("selftest")
        println("SELFTEST vault=" + back)
        kotlin.system.exitProcess(if (back == "ok-123") 0 else 1)
    }
    Thread.setDefaultUncaughtExceptionHandler { t, e -> PcLog.write('E', "AureaPC", "exceção em ${t.name}", e) }
    args.firstOrNull { File(it).isFile }?.let { path ->
        PcApp.launchIntent = android.content.Intent(android.content.Intent.ACTION_VIEW, android.net.Uri.fromFile(File(path)))
    }
    // O idioma do app (Ajustes) manda no Configuration desde o início, como no attachBaseContext.
    Configuration.current = Configuration().also { base ->
        com.aurea.aurea.ui.i18n.AppLanguage.override(PcApp.context, base)?.let { base.setTo(it) }
        java.util.Locale.setDefault(base.locales[0])
    }
    PcPerf.install()
    PcApp.application.onCreate()
    // Estados do Compose criados fora de uma composição (UiV2.carregar, no AureaApplication.onCreate) ficam
    // visíveis para os snapshots da janela; sem isso a Home caía às vezes na abertura
    // ("Reading a state that was created after the snapshot was taken", UiV2.ligada).
    androidx.compose.runtime.snapshots.Snapshot.notifyObjectsInitialized()
    androidx.compose.runtime.snapshots.Snapshot.sendApplyNotifications()

    application(exitProcessOnExit = true) {
        val screen = java.awt.GraphicsEnvironment.getLocalGraphicsEnvironment().maximumWindowBounds
        val state = rememberWindowState(
            // Abre maximizada; fora disso, 85 % da tela.
            placement = WindowPlacement.Maximized,
            size = DpSize((screen.width * 0.85f).dp, (screen.height * 0.85f).dp),
            position = WindowPosition(Alignment.Center),
        )
        val activity = remember {
            MainActivity().also { a ->
                a.create()
                // Um botão clicado fica com o foco: no editor o Espaço continua sendo tocar/pausar, não "clicar de novo".
                com.aurea.aurea.ui.platform.PlatformFeatures.buttonKeys = { e ->
                    e.key == Key.Spacebar && a.store.screen == com.aurea.aurea.state.Screen.Editor && a.store.textEditLayer == null &&
                        (e.type != KeyEventType.KeyDown || PcShortcuts.handle(e, a.store))
                }
            }
        }

        CompositionLocalProvider(androidx.compose.ui.window.LocalWindowExceptionHandlerFactory provides PcCrash.handler(activity)) { Window(
            onCloseRequest = {
                // Fechar em poucos segundos não é queda: não conta contra a interface nova.
                com.aurea.aurea.config.UiV2.marcarEstavel(PcApp.context)
                activity.onStop()
                activity.destroy()
                PcApp.closing = true
                exitApplication()
            },
            state = state,
            title = if (PcVariant.ipad) "Aurea · iPad" else "Aurea",
            icon = remember { runCatching { BitmapPainter(PcDrawables.bitmap(com.aurea.aurea.R.mipmap.ic_launcher)) }.getOrNull() },
            // Atalhos AE/Premiere: depois de quem tem o foco (um campo de texto digita primeiro).
            onKeyEvent = { e -> PcShortcuts.handle(e, activity.store) },
            onPreviewKeyEvent = { e ->
                when {
                    // Teclado numérico do Aurea aberto: o teclado do PC digita nele, nada vira atalho.
                    PcTyping.keypad(e) -> true
                    e.type == KeyEventType.KeyDown && (e.key == Key.F11 ||
                        // AE: Ctrl+\\ = janela na tela toda.
                        PcVariant.ipad && e.isCtrlPressed && e.key == Key.Backslash) -> {
                        state.placement = if (state.placement == WindowPlacement.Fullscreen) WindowPlacement.Floating else WindowPlacement.Fullscreen
                        true
                    }
                    else -> PcShortcuts.preview(e, activity.store)
                }
            },
        ) {
            LaunchedEffect(Unit) {
                PcApp.window = window
                PcApp.refreshRate = window.graphicsConfiguration?.device?.displayMode?.refreshRate?.takeIf { it > 0 }?.toFloat() ?: 60f
                PcUiThread.mark()
                PcTestDriver.start(window, activity)
                PcMcp.watchLinks(window)
                activity.onStart()
                // O nome da placa só existe com o motor de pé; serve para a próxima abertura.
                repeat(60) {
                    val name = PcEngine.handle.takeIf { it != 0L && activity.store.deviceReport != null }?.let { com.aurea.aurea.desktop.DesktopFrames.nativeGpuName(it) }
                    if (!name.isNullOrBlank()) { PcPerf.engineReady(name); return@LaunchedEffect }
                    kotlinx.coroutines.delay(1000)
                }
            }
            LaunchedEffect(PcApp.closeRequested) { if (PcApp.closeRequested) { com.aurea.aurea.config.UiV2.marcarEstavel(PcApp.context); activity.onStop(); activity.destroy(); exitApplication() } }
            LaunchedEffect(PcApp.minimizeRequested) { if (PcApp.minimizeRequested > 0) state.isMinimized = true }
            DisposableEffect(window) {
                val focus = object : java.awt.event.WindowAdapter() {
                    override fun windowIconified(e: java.awt.event.WindowEvent?) = activity.onLeaving()
                    override fun windowDeactivated(e: java.awt.event.WindowEvent?) { if (!com.aurea.aurea.editor.PcDock.owns(e?.oppositeWindow)) activity.onLeaving() }
                }
                window.addWindowListener(focus)
                // Botão "voltar" do mouse (4) = voltar do Android.
                val mouse = java.awt.event.AWTEventListener { ev ->
                    if (ev is java.awt.event.MouseEvent && ev.id == java.awt.event.MouseEvent.MOUSE_RELEASED && ev.button == 4) PcBack.dispatch()
                }
                java.awt.Toolkit.getDefaultToolkit().addAWTEventListener(mouse, java.awt.AWTEvent.MOUSE_EVENT_MASK)
                onDispose { window.removeWindowListener(focus); java.awt.Toolkit.getDefaultToolkit().removeAWTEventListener(mouse) }
            }

            PcTyping.Watch { TabletScreen({ com.aurea.aurea.editor.PcStudio.active(activity.store) }) {
                key(PcApp.generation) {
                    // Interface do iPad: a galeria e as folhas de efeito do tablet, como vêm.
                    val pcOnly = if (PcVariant.ipad) emptyArray<androidx.compose.runtime.ProvidedValue<*>>() else arrayOf<androidx.compose.runtime.ProvidedValue<*>>(
                        // Galeria de efeitos: na biblioteca; quando aberta de outro lugar, um cartão (não a tela inteira).
                        com.aurea.aurea.editor.panels.LocalEffectsBrowserHost provides { com.aurea.aurea.editor.PcLibraryState.effects = true },
                        com.aurea.aurea.effects.LocalEffectSheetMaxSize provides DpSize(560.dp, 760.dp),
                        com.aurea.aurea.effects.LocalEffectTapOpensDetail provides true,
                    )
                    CompositionLocalProvider(
                        LocalContext provides activity,
                        LocalViewModelStoreOwner provides activity,
                        *pcOnly,
                    ) {
                        // O Esc do Compose fecha primeiro menus e diálogos (registrados depois); sobrando, é o "voltar" da tela.
                        androidx.compose.ui.backhandler.BackHandler { PcBack.dispatch() }
                        activity.Content()
                        if (!PcVariant.ipad) {
                            com.aurea.aurea.editor.PcStudioAdopt(activity.store)
                            // A janelinha de Curvas flutua por cima do editor.
                            com.aurea.aurea.editor.PcCurvePopupHost(activity.store)
                        }
                        com.aurea.aurea.home.PcSettingsHost(activity.store)
                    }
                }
            } }
        } }
    }
}

/**
 * A tela do tablet deitado: a janela inteira, medida como um iPad Pro 12,9"
 * na horizontal. A escala faz 1366 x 1024 pt caberem; o que a janela tiver a
 * mais vira largura (ou altura) a mais, como num tablet maior — diálogos e
 * painéis usam a mesma escala.
 */
@Composable
private fun TabletScreen(ownWheel: () -> Boolean, content: @Composable () -> Unit) {
    BoxWithConstraints(Modifier.fillMaxSize().background(Color.Black)) {
        val outer = LocalDensity.current
        val wPx = with(outer) { maxWidth.toPx() }
        val hPx = with(outer) { maxHeight.toPx() }
        val scale = (minOf(wPx / TabletFrame.WIDTH_DP, hPx / TabletFrame.HEIGHT_DP) * PcPerf.uiScale).coerceAtLeast(0.25f)
        val wDp = (wPx / scale).toInt()
        val hDp = (hPx / scale).toInt()
        val config = remember(wDp, hDp, scale, PcApp.generation) {
            Configuration(Configuration.current).apply {
                screenWidthDp = wDp
                screenHeightDp = hDp
                smallestScreenWidthDp = minOf(wDp, hDp)
                orientation = if (wDp >= hDp) Configuration.ORIENTATION_LANDSCAPE else Configuration.ORIENTATION_PORTRAIT
                densityDpi = (160 * scale).toInt()
            }.also { c ->
                Configuration.current = c
                DisplayMetrics.current = DisplayMetrics().apply {
                    this.density = scale; scaledDensity = scale; densityDpi = c.densityDpi
                    widthPixels = wPx.toInt(); heightPixels = hPx.toInt()
                    xdpi = 160f * scale; ydpi = 160f * scale
                }
            }
        }
        CompositionLocalProvider(LocalDensity provides Density(scale, 1f), LocalConfiguration provides config) {
            Box(with(PcScrub) { Modifier.fillMaxSize().scrubsNumbers() }.pointerInput(Unit) {
                // Alt + roda do mouse = zoom da timeline (AE e Premiere), antes de quem está embaixo.
                awaitPointerEventScope {
                    while (true) {
                        val ev = awaitPointerEvent(PointerEventPass.Initial)
                        // Clique fora da janelinha de Curvas: Ctrl+C/V voltam a ser de camadas e keyframes
                        // (a janelinha religa no mesmo clique quando é nela; ver PcCurvePopup.hot).
                        if (ev.type == PointerEventType.Press) com.aurea.aurea.editor.PcCurvePopup.hot = false
                        // (Na Edição a própria timeline dá o zoom, no ponteiro.)
                        if (ev.type == PointerEventType.Scroll && ev.keyboardModifiers.isAltPressed && !ownWheel()) {
                            val dy = ev.changes.firstOrNull()?.scrollDelta?.y ?: 0f
                            if (dy != 0f) com.aurea.aurea.editor.timeline.TimelineZoomRequests.request(if (dy < 0f) 1.2f else 1f / 1.2f)
                            ev.changes.forEach { it.consume() }
                        }
                    }
                }
            }) {
                content()
                Toasts(Modifier.align(Alignment.BottomCenter))
                PcShortcuts.HelpOverlay()
                PcAeKeymap.Snapshot()
            }
        }
    }
}

@Composable
private fun Toasts(modifier: Modifier) {
    Column(modifier.padding(bottom = 64.dp), verticalArrangement = Arrangement.spacedBy(8.dp), horizontalAlignment = Alignment.CenterHorizontally) {
        PcToasts.visible.forEach { t ->
            key(t.id) {
                AnimatedVisibility(true, enter = fadeIn(), exit = fadeOut()) {
                    Text(
                        t.text, color = Color.White, fontSize = 14.sp,
                        modifier = Modifier.widthIn(max = 560.dp)
                            .background(Color(0xE6202830), RoundedCornerShape(20.dp))
                            .padding(horizontal = 18.dp, vertical = 10.dp),
                    )
                }
            }
        }
    }
}

private object PcUiThread {
    fun mark() { android.os.PcUi.uiThread = Thread.currentThread() }
}

/**
 * A aurea.dll importa as DLLs do FFmpeg; o Windows procura importações na
 * pasta do executável (java.exe), não na da DLL. Carregá-las antes, pelo
 * caminho completo, resolve as importações por nome.
 */
private fun preloadNativeLibraries() {
    // Num PC sem o Visual C++ instalado, as DLLs dele vêm na pasta do Java (build.gradle.kts).
    for (name in listOf("vcruntime140", "vcruntime140_1", "msvcp140", "msvcp140_1")) {
        val f = File(System.getProperty("java.home"), "bin/$name.dll")
        if (f.isFile) runCatching { System.load(f.absolutePath) }
    }
    val dirs = (System.getProperty("java.library.path") ?: "").split(File.pathSeparatorChar).map { File(it) }
    val dir = dirs.firstOrNull { File(it, "aurea.dll").isFile } ?: return
    for (prefix in listOf("avutil-", "swresample-", "swscale-", "avcodec-", "avformat-")) {
        dir.listFiles { f -> f.name.startsWith(prefix) && f.name.endsWith(".dll") }?.firstOrNull()?.let { f ->
            runCatching { System.load(f.absolutePath) }.onFailure { PcLog.write('W', "AureaPC", "não carregou ${f.name}", it) }
        }
    }
}
