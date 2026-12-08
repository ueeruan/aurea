package com.aurea.aurea.editor

import androidx.compose.foundation.ExperimentalFoundationApi
import androidx.compose.foundation.TooltipArea
import androidx.compose.foundation.background
import androidx.compose.foundation.border
import androidx.compose.foundation.gestures.awaitEachGesture
import androidx.compose.foundation.gestures.awaitFirstDown
import androidx.compose.foundation.gestures.awaitTouchSlopOrCancellation
import androidx.compose.foundation.gestures.drag
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.BoxScope
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.fillMaxHeight
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.height
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.size
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.foundation.window.WindowDraggableArea
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.runtime.CompositionLocalProvider
import androidx.compose.runtime.DisposableEffect
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateMapOf
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.rememberUpdatedState
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.ExperimentalComposeUiApi
import androidx.compose.ui.Modifier
import androidx.compose.ui.awt.ComposeDialog
import androidx.compose.ui.draw.clip
import androidx.compose.ui.geometry.Offset
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.input.key.Key
import androidx.compose.ui.input.key.KeyEventType
import androidx.compose.ui.input.key.key
import androidx.compose.ui.input.key.type
import androidx.compose.ui.input.pointer.PointerEventPass
import androidx.compose.ui.input.pointer.PointerEventType
import androidx.compose.ui.input.pointer.onPointerEvent
import androidx.compose.ui.input.pointer.pointerInput
import androidx.compose.ui.platform.LocalDensity
import androidx.compose.ui.res.stringResource
import androidx.compose.ui.semantics.contentDescription
import androidx.compose.ui.semantics.semantics
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.unit.Density
import androidx.compose.ui.unit.dp
import androidx.compose.ui.unit.sp
import androidx.compose.ui.window.DialogWindow
import com.aurea.aurea.R
import com.aurea.aurea.state.EditorStore
import com.aurea.aurea.ui.ds.LocalScrubHost
import com.aurea.aurea.ui.theme.AureaColors
import com.aurea.aurea.ui.theme.CupertinoGlyph
import com.aurea.aurea.ui.theme.CupertinoIcon
import com.aurea.aurea.ui.theme.tocavel
import com.aurea.pc.PcApp
import com.aurea.pc.PcScrub
import com.aurea.pc.PcTyping
import java.awt.GraphicsEnvironment
import java.awt.MouseInfo
import java.awt.Point
import java.awt.Rectangle
import java.awt.Window
import kotlin.math.hypot

/**
 * Os painéis da Edição fora da janela principal, para usar mais de um monitor:
 * a alça de cada painel ([PcGrip]) arrasta ele para uma janela própria; o ✕ da
 * janela devolve o painel ao lugar. Posição e tamanho ficam guardados.
 */
object PcDock {
    enum class Panel(val label: Int, val width: Int, val height: Int) {
        Library(R.string.pc_dock_library, 420, 640),
        Preview(R.string.pc_player, 960, 620),
        Controls(R.string.pc_dock_controls, 440, 640),
        Timeline(R.string.pc_dock_timeline, 1200, 420),
        Curves(R.string.pc_curves, 380, 600),
    }

    private val prefs by lazy { PcApp.context.getSharedPreferences("pc_dock", android.content.Context.MODE_PRIVATE) }
    private val test = com.aurea.aurea.BuildConfig.PC_TEST && System.getenv("AUREA_PC_DRIVER") != null
    private val out = mutableStateMapOf<Panel, Boolean>().also { m -> Panel.entries.forEach { m[it] = prefs.getBoolean("${it.name}.out", false) } }
    internal val windows = HashMap<Panel, ComposeDialog>()
    private val before = HashMap<Panel, Rectangle>()

    fun isOut(panel: Panel) = out[panel] == true

    /** Volta para a janela principal. */
    fun dock(panel: Panel) { out[panel] = false; prefs.edit().putBoolean("${panel.name}.out", false).apply() }

    /** Abre numa janela própria, com o título embaixo do ponteiro quando ela foi arrastada. */
    fun float(panel: Panel, at: Point? = null) {
        if (at != null) saved(panel).let { save(panel, Rectangle(at.x - it.width / 2, at.y - 14, it.width, it.height)) }
        out[panel] = true
        prefs.edit().putBoolean("${panel.name}.out", true).apply()
    }

    private fun saved(panel: Panel): Rectangle {
        val v = prefs.getString("${panel.name}.at", null)?.split(',')?.mapNotNull { it.toIntOrNull() }
        if (v?.size == 4 && v[2] >= 200 && v[3] >= 120) return Rectangle(v[0], v[1], v[2], v[3])
        val main = PcApp.window?.bounds ?: Rectangle(0, 0, 1280, 720)
        return Rectangle(main.x + (main.width - panel.width) / 2, main.y + (main.height - panel.height) / 2, panel.width, panel.height)
    }

    internal fun save(panel: Panel, r: Rectangle) { prefs.edit().putString("${panel.name}.at", "${r.x},${r.y},${r.width},${r.height}").apply() }

    /** Onde abrir: o lugar guardado, se o monitor dele ainda está ligado. */
    internal fun place(panel: Panel): Rectangle {
        val r = saved(panel)
        if (test) return r
        val screens = GraphicsEnvironment.getLocalGraphicsEnvironment().screenDevices.map { it.defaultConfiguration }
        val title = Rectangle(r.x, r.y, r.width, 40)
        val screen = screens.maxByOrNull { it.bounds.intersection(title).let { i -> if (i.isEmpty) 0 else i.width * i.height } } ?: return r
        val seen = screen.bounds.intersection(title)
        val home = (if (seen.isEmpty) PcApp.window?.graphicsConfiguration ?: screen else screen).bounds
        val w = r.width.coerceAtMost(home.width); val h = r.height.coerceAtMost(home.height)
        return if (seen.isEmpty) Rectangle(home.x + (home.width - w) / 2, home.y + (home.height - h) / 2, w, h)
        else Rectangle(r.x.coerceIn(home.x - w + 160, home.x + home.width - 160), r.y.coerceIn(home.y, home.y + home.height - 60), w, h)
    }

    fun filled(panel: Panel) = before.containsKey(panel)

    /** Ocupa o monitor inteiro em que a janela está, e volta. */
    fun fill(panel: Panel) {
        val w = windows[panel] ?: return
        val old = before.remove(panel)
        if (old != null) { w.bounds = old; return }
        val was = w.bounds
        before[panel] = was
        val screen = w.graphicsConfiguration.bounds
        val edge = java.awt.Toolkit.getDefaultToolkit().getScreenInsets(w.graphicsConfiguration)
        w.bounds = if (panel == Panel.Preview) screen
        else Rectangle(screen.x + edge.left, screen.y + edge.top, screen.width - edge.left - edge.right, screen.height - edge.top - edge.bottom)
    }

    internal fun opened(panel: Panel, w: ComposeDialog) {
        windows[panel] = w
        before.remove(panel)
        if (test) { w.isAutoRequestFocus = false; w.focusableWindowState = false }
        w.addComponentListener(object : java.awt.event.ComponentAdapter() {
            override fun componentMoved(e: java.awt.event.ComponentEvent?) = keep()
            override fun componentResized(e: java.awt.event.ComponentEvent?) = keep()
            private fun keep() { if (w.isVisible && !filled(panel)) save(panel, w.bounds) }
        })
    }

    internal fun closed(panel: Panel, w: ComposeDialog) { if (windows[panel] === w) { windows.remove(panel); before.remove(panel) } }

    /** Uma janela do Aurea (a principal ou a de um painel). */
    fun owns(w: Window?) = w != null && (w === PcApp.window || windows.containsValue(w))

    private fun window(panel: Panel?): Window? = panel?.let { windows[it] } ?: PcApp.window
    internal fun scale(w: Window?): Float = w?.graphicsConfiguration?.defaultTransform?.scaleX?.toFloat()?.takeIf { it > 0f } ?: 1f
    private fun origin(w: Window) = (w as? javax.swing.RootPaneContainer)?.contentPane?.takeIf { it.isShowing }?.locationOnScreen ?: w.location

    /** Um ponto em px da janela de [from] no lugar dele em px da janela de [to]; nulo = a principal. */
    fun translate(from: Panel?, to: Panel?, p: Offset): Offset {
        val a = window(from) ?: return p
        val b = window(to) ?: return p
        if (a === b) return p
        val oa = origin(a); val ob = origin(b)
        val sa = scale(a); val sb = scale(b)
        return Offset((oa.x + p.x / sa - ob.x) * sb, (oa.y + p.y / sa - ob.y) * sb)
    }

    /** O contorno que segue o mouse enquanto o painel é arrastado. */
    internal class Ghost(panel: Panel) {
        private val w = javax.swing.JWindow(PcApp.window).apply {
            focusableWindowState = false
            isAlwaysOnTop = true
            contentPane = javax.swing.JLabel(PcApp.context.getString(panel.label), javax.swing.SwingConstants.CENTER).apply {
                isOpaque = true
                background = java.awt.Color(0x1A, 0x1F, 0x28)
                foreground = java.awt.Color.WHITE
                border = javax.swing.BorderFactory.createLineBorder(java.awt.Color(0xB6, 0xFF, 0x3C), 2)
            }
            setSize(260, 150)
            runCatching { opacity = 0.8f }
        }
        fun follow() {
            val at = MouseInfo.getPointerInfo()?.location ?: return
            w.setLocation(at.x - 130, at.y - 14)
            if (!w.isVisible && !test) w.isVisible = true
        }
        fun close() = w.dispose()
    }
}

/** A alça do painel: arrastar solta ele numa janela própria; um clique faz o mesmo. */
@OptIn(ExperimentalFoundationApi::class, ExperimentalComposeUiApi::class)
@Composable
internal fun PcGrip(panel: PcDock.Panel, modifier: Modifier = Modifier) {
    if (PcDock.isOut(panel)) return
    var hot by remember { mutableStateOf(false) }
    val label = stringResource(R.string.pc_dock_hint)
    TooltipArea({
        Text(label, color = AureaColors.Text, fontSize = 12.sp,
            modifier = Modifier.background(AureaColors.SurfaceHigh, RoundedCornerShape(6.dp)).padding(horizontal = 8.dp, vertical = 4.dp))
    }, modifier, delayMillis = 400) {
        Box(
            Modifier.size(44.dp, 10.dp).semantics { contentDescription = label }
                .onPointerEvent(PointerEventType.Enter) { hot = true }.onPointerEvent(PointerEventType.Exit) { hot = false }
                .pointerInput(panel) {
                    awaitEachGesture {
                        val down = awaitFirstDown()
                        down.consume()
                        val moved = awaitTouchSlopOrCancellation(down.id) { c, _ -> c.consume() }
                        if (moved == null) { if (currentEvent.changes.none { it.pressed }) PcDock.float(panel); return@awaitEachGesture }
                        val ghost = PcDock.Ghost(panel)
                        var last = moved.position
                        val dropped = try { drag(down.id) { last = it.position; it.consume(); ghost.follow() } } finally { ghost.close() }
                        if (dropped && (last - down.position).let { hypot(it.x, it.y) } > 40f * density) PcDock.float(panel, MouseInfo.getPointerInfo()?.location)
                    }
                },
            contentAlignment = Alignment.Center,
        ) { Box(Modifier.size(28.dp, 4.dp).clip(RoundedCornerShape(2.dp)).background(if (hot) AureaColors.Accent else AureaColors.Muted.copy(alpha = .45f))) }
    }
}

/** A janela de um painel solto: a barra do Aurea (arrasta, preenche o monitor, devolve) e o painel. */
@OptIn(ExperimentalComposeUiApi::class)
@Composable
internal fun PcFloating(store: EditorStore, panel: PcDock.Panel, content: @Composable BoxScope.() -> Unit) {
    val mainDensity by rememberUpdatedState(LocalDensity.current)
    val title = stringResource(panel.label)
    DialogWindow(
        visible = true,
        onPreviewKeyEvent = { e ->
            when {
                PcTyping.keypad(e) -> true
                e.type == KeyEventType.KeyDown && e.key == Key.F11 -> { PcDock.fill(panel); true }
                e.type == KeyEventType.KeyDown && e.key == Key.Escape && PcDock.filled(panel) -> { PcDock.fill(panel); true }
                else -> com.aurea.pc.PcShortcuts.preview(e, store)
            }
        },
        onKeyEvent = { com.aurea.pc.PcShortcuts.handle(it, store) },
        create = {
            ComposeDialog(PcApp.window, java.awt.Dialog.ModalityType.MODELESS).apply {
                isUndecorated = true
                isResizable = true
                defaultCloseOperation = javax.swing.WindowConstants.DO_NOTHING_ON_CLOSE
                minimumSize = java.awt.Dimension(240, 160)
                addWindowListener(object : java.awt.event.WindowAdapter() { override fun windowClosing(e: java.awt.event.WindowEvent?) = PcDock.dock(panel) })
                bounds = PcDock.place(panel)
                PcDock.opened(panel, this)
            }
        },
        dispose = { PcDock.closed(panel, it); it.dispose() },
        update = { it.title = "Aurea · $title" },
    ) {
        // A mesma escala da janela principal, acertada para os pontos por polegada deste monitor.
        val own = LocalDensity.current.density
        val scale = mainDensity.density * own / PcDock.scale(PcApp.window)
        CompositionLocalProvider(LocalDensity provides Density(scale, 1f), LocalScrubHost provides panel) {
            PcTyping.Watch {
                Column(with(PcScrub) { Modifier.fillMaxSize().scrubsNumbers(panel) }.background(AureaColors.EditorPanel).border(1.dp, AureaColors.Hairline)
                    .pointerInput(Unit) {
                        awaitPointerEventScope { while (true) if (awaitPointerEvent(PointerEventPass.Initial).type == PointerEventType.Press) PcCurvePopup.hot = panel == PcDock.Panel.Curves }
                    }) {
                    Row(Modifier.fillMaxWidth().height(30.dp).background(AureaColors.EditorBar), verticalAlignment = Alignment.CenterVertically) {
                        WindowDraggableArea(Modifier.weight(1f).fillMaxHeight().pointerInput(Unit) {
                            var last = 0L
                            awaitPointerEventScope {
                                while (true) if (awaitPointerEvent(PointerEventPass.Initial).type == PointerEventType.Press) {
                                    val now = System.nanoTime() / 1_000_000
                                    if (now - last < 400) { last = 0; PcDock.fill(panel) } else last = now
                                }
                            }
                        }) {
                            Box(Modifier.fillMaxSize().padding(start = 12.dp), contentAlignment = Alignment.CenterStart) {
                                Text(title, color = AureaColors.Muted, fontSize = 12.sp, fontWeight = FontWeight.Medium, maxLines = 1)
                            }
                        }
                        HeadButton(stringResource(R.string.pc_dock_fill) + "  (F11)", { PcDock.fill(panel) }) { EditToolIcon(EditIcon.Fullscreen, AureaColors.Muted, 14.dp) }
                        HeadButton(stringResource(R.string.pc_dock_back), { PcDock.dock(panel) }) { CupertinoIcon(CupertinoGlyph.Xmark, 12.dp, AureaColors.Muted) }
                    }
                    Box(Modifier.fillMaxWidth().weight(1f), content = content)
                }
                PcBinGhost(panel)
            }
        }
        DisposableEffect(Unit) { onDispose { if (PcBin.dragged != null && panel == PcDock.Panel.Library) PcBin.dragged = null } }
    }
}

@OptIn(ExperimentalFoundationApi::class)
@Composable
private fun HeadButton(label: String, onClick: () -> Unit, icon: @Composable () -> Unit) = TooltipArea({
    Text(label, color = AureaColors.Text, fontSize = 12.sp, modifier = Modifier.background(AureaColors.SurfaceHigh, RoundedCornerShape(6.dp)).padding(horizontal = 8.dp, vertical = 4.dp))
}, delayMillis = 400) {
    Box(Modifier.size(34.dp, 30.dp).background(Color.Transparent).semantics { contentDescription = label }.tocavel(shrink = 1f, onClick = onClick), contentAlignment = Alignment.Center) { icon() }
}
