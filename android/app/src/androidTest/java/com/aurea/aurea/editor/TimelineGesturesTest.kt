package com.aurea.aurea.editor

import android.app.Application
import androidx.compose.ui.geometry.Offset
import androidx.compose.ui.test.*
import androidx.compose.ui.test.junit4.createComposeRule
import androidx.lifecycle.ViewModelProvider
import androidx.lifecycle.viewmodel.compose.viewModel
import androidx.test.platform.app.InstrumentationRegistry
import com.aurea.aurea.R
import com.aurea.aurea.editor.timeline.KeyRef
import com.aurea.aurea.editor.timeline.LANE_HEIGHT_DP
import com.aurea.aurea.editor.panels.Ease
import com.aurea.aurea.editor.panels.applyEase
import com.aurea.aurea.editor.panels.effectTypeId
import com.aurea.aurea.editor.timeline.Zoom
import com.aurea.aurea.engine.TrackProperty
import com.aurea.aurea.state.EditorStore
import com.aurea.aurea.ui.theme.AureaTheme
import org.junit.Assert.*
import org.junit.Before
import org.junit.Rule
import org.junit.Test

/** Real pointer dispatch through the editor, using only the disposable test app. */
class TimelineGesturesTest {
    @get:Rule val compose = createComposeRule()
    private lateinit var store: EditorStore
    private val context get() = InstrumentationRegistry.getInstrumentation().targetContext
    private val density get() = context.resources.displayMetrics.density
    private fun timeline() = compose.onNodeWithTag("editor.timeline")
    private val metrics get() = com.aurea.aurea.editor.timeline.TimelineMetrics(
        density, context.resources.configuration.fontScale, EditorTimelineRefresh.enabled)
    private fun rowY(index: Int = 0) = metrics.rowsTop + index * metrics.row + metrics.bar / 2f

    @Before fun configureOrientation() { configureMobileWorkspaceOrientation(compose) }


    private fun launch(count: Int = 1, shape: Boolean = false) {
        assertTrue(context.packageName.endsWith(".uitest"))
        compose.setContent {
            store = viewModel(factory = ViewModelProvider.AndroidViewModelFactory.getInstance(context.applicationContext as Application))
            AureaTheme { EditorScreen(store) }
        }
        compose.waitUntil(30000) { ::store.isInitialized && store.engineReady }
        compose.runOnIdle { store.newProject(320, 240, 30f, "Timeline gestures") }
        compose.waitUntil(15000) { store.project.title == "Timeline gestures" }
        repeat(count) {
            compose.runOnIdle { if (shape) store.addShape(1) else store.addNull(false) }
            compose.waitUntil(5000) { store.layers.size == it + 1 }
        }
        compose.runOnIdle { store.clearSelection(); store.seek(0) }
        compose.waitForIdle()
    }


    @Test fun referenceSelectionControlsAndContentBoundary() {
        launch(shape = true)
        val id = store.layers.single().id
        val end = store.layers.single().endFrame
        compose.runOnIdle { store.select(id) }
        compose.onNodeWithTag("layer.menu.popup").assertDoesNotExist()
        val header = compose.onNodeWithTag("layer.back").fetchSemanticsNode().boundsInRoot
        for (tag in listOf("trial.layer.3d", "trial.layer.motionBlur")) {
            val control = compose.onNodeWithTag(tag).assertIsDisplayed().fetchSemanticsNode().boundsInRoot
            assertEquals(header.center.y, control.center.y, 2f)
        }
        stabilityScreenshot("composition-header-3d-motion-blur.png")
        compose.onNodeWithTag("trial.layer.3d").assertIsNotSelected().performClick()
        compose.waitUntil(5000) { (store.detail?.flags?.and(com.aurea.aurea.engine.PodLayout.FLAG_THREE_D) ?: 0) != 0 }
        compose.onNodeWithTag("trial.layer.3d").assertIsSelected()
        compose.runOnIdle { store.undo() }
        compose.waitUntil(5000) { store.detail?.flags?.and(com.aurea.aurea.engine.PodLayout.FLAG_THREE_D) == 0 }
        compose.onNodeWithTag("trial.layer.3d").assertIsNotSelected()
        val originalCompBlur = store.compMotionBlur
        compose.onNodeWithTag("trial.layer.motionBlur").assertIsNotSelected().performTouchInput { longClick(center) }
        compose.waitUntil(5000) { store.detail?.motionBlur == true && store.compMotionBlur }
        compose.onNodeWithTag("trial.layer.motionBlur").assertIsSelected()
        compose.runOnIdle { store.undo() }
        compose.waitUntil(5000) { store.detail?.motionBlur == false && store.compMotionBlur == originalCompBlur }
        compose.onNodeWithTag("trial.layer.motionBlur").assertIsNotSelected()
        // Omega painel: a máscara mora em Efeitos; o painel da camada mostra a grade da forma.
        compose.onNodeWithTag("layer.panel.effects").assertExists()
        // O toque no desfoque da barra abre o painel do desfoque (o resto do teste usa o store).
        compose.onNodeWithTag("trial.layer.motionBlur").performClick()
        compose.onNodeWithTag("motionblur.panel").assertExists()
        compose.runOnIdle { store.seek(end + 9000); assertEquals(end, store.playhead) }
        compose.waitUntil(5000) { store.playhead == end }
        compose.runOnIdle { store.scrubStart(end + 90); assertEquals(end, store.playhead); store.scrubTo(-10); assertEquals(0, store.playhead); store.scrubEnd() }
        compose.runOnIdle { assertTrue(store.trimEnd(id, 90)); store.seek(9999); assertEquals(90, store.playhead) }
        compose.waitUntil(5000) { store.playhead == 90 }
        compose.runOnIdle { store.step(100) }
        compose.waitUntil(5000) { store.playhead == 90 }
        compose.runOnIdle { store.undo(); store.seek(9999) }
        compose.waitUntil(5000) { store.playhead == end }
    }

    @Test fun precompositionHasAVisibleEntryAndCanReturnToItsParent() {
        launch(2, shape = true)
        compose.runOnIdle { store.precompose(store.layers.map { it.id }) }
        compose.waitUntil(5000) { store.layers.size == 1 && store.layers.single().kind == 12 }
        // Omega painel: "Editar grupo" na vaga de edição do painel da camada.
        compose.onNodeWithTag("layer.panel.edit").assertIsDisplayed().performClick()
        compose.waitUntil(5000) { store.precompDepth == 1 && store.layers.size == 2 }
        compose.runOnIdle { assertTrue(store.selection.isEmpty()); store.closePrecomp() }
        compose.waitUntil(5000) { store.precompDepth == 0 && store.layers.size == 1 }
        compose.runOnIdle { store.select(store.layers.single().id) }
        compose.onNodeWithTag("layer.panel.edit").assertIsDisplayed()
    }

    /** Omega (área 03, P1-1): segurar o CABEÇALHO (não mais o clipe) entra na seleção múltipla. */
    @Test fun holdingAHeaderEntersMultipleSelectionAndTappingAnotherAddsIt() {
        launch(2, shape = true)
        val first = store.layers[0].id
        val second = store.layers[1].id
        timeline().performTouchInput {
            down(Offset(48 * density, rowY()))
            advanceEventTime(650)
            up()
        }
        compose.waitUntil(5000) { store.layerSelectMode && store.selection.contains(first) }
        timeline().performTouchInput { click(Offset(width / 2f + 40 * density, rowY(1))) }
        compose.waitUntil(5000) { store.selection == setOf(first, second) }
        timeline().performTouchInput { click(Offset(width / 2f + 40 * density, rowY())) }
        compose.waitUntil(5000) { store.selection == setOf(second) }
    }

    @Test fun trimmedShapeKeysDisappearFromRowsAndReturnOnUndo() {
        launch(shape = true)
        val id = store.layers.single().id
        compose.runOnIdle {
            store.select(id)
            store.toggleTransformKeyframe(intArrayOf(0, 1))
            store.seek(90)
            store.toggleTransformKeyframe(intArrayOf(0, 1))
        }
        compose.waitUntil(5000) { store.keyframes[id].orEmpty().count { it.time == 90 } == 2 }
        compose.runOnIdle { assertTrue(store.trimEnd(id, 60)) }
        compose.waitUntil(5000) { store.keyframes[id].orEmpty().filter { it.time == 90 }.all { !it.timelineVisible } }
        compose.runOnIdle {
            val row = com.aurea.aurea.editor.timeline.buildRow(store.layers.single(), store.keyframes[id].orEmpty())
            assertFalse(row.instants.contains(90))
            assertTrue(row.instants.contains(0))
            store.undo()
        }
        compose.waitUntil(5000) { store.keyframes[id].orEmpty().filter { it.time == 90 }.all { it.timelineVisible } }
        compose.runOnIdle {
            assertTrue(com.aurea.aurea.editor.timeline.buildRow(store.layers.single(), store.keyframes[id].orEmpty()).instants.contains(90))
        }
    }

    @Test fun keyframeCanReachTheExactEndStayVisibleAndBeDraggedBackWithUndo() {
        launch(shape = true)
        val id = store.layers.single().id
        compose.runOnIdle {
            store.select(id, openOptions = false)
            store.showAllKeyframes = true
            store.snapping = true
            assertTrue(store.trimEnd(id, 90))
        }
        for (frame in listOf(0, 30)) {
            compose.runOnIdle { store.seek(frame) }
            compose.waitUntil(5000) { store.playhead == frame }
            compose.runOnIdle { store.toggleTransformKeyframe(intArrayOf(0)) }
            compose.waitUntil(5000) { store.keyframes[id].orEmpty().any { it.property == 0 && it.time == frame } }
        }
        val dpPerFrame = 80f / 30f
        // Omega (área 03): o losango anda depois do toque longo (o arrasto rápido é scrub).
        timeline().performTouchInput {
            val start = Offset(width / 2f, rowY())
            down(start)
            advanceEventTime(600)
            moveTo(start + Offset(12 * density, 0f))
            moveTo(start + Offset(60 * dpPerFrame * density, 0f))
            up()
        }
        compose.waitUntil(5000) { store.keyframes[id].orEmpty().any { it.property == 0 && it.time == 90 && it.timelineVisible } }
        compose.runOnIdle {
            assertEquals(90, store.layers.single().endFrame)
            assertTrue(com.aurea.aurea.editor.timeline.buildRow(store.layers.single(), store.keyframes[id].orEmpty()).instants.contains(90))
            store.seek(90)
        }
        compose.waitUntil(5000) { store.playhead == 90 }
        compose.waitForIdle()
        // A real second gesture proves the endpoint survives release/refresh
        // and remains hit-testable, rather than merely retained in the engine.
        val screenshot = InstrumentationRegistry.getInstrumentation().uiAutomation.takeScreenshot()
        try {
            assertMobileWorkspaceScreenshotOrientation(screenshot, "keyframe-end-2150")
            java.io.File(context.getExternalFilesDir(null), "keyframe-end-2150.png").outputStream().use {
                assertTrue(screenshot.compress(android.graphics.Bitmap.CompressFormat.PNG, 100, it))
            }
        } finally { screenshot.recycle() }
        timeline().performTouchInput {
            val start = Offset(width / 2f, rowY())
            down(start)
            advanceEventTime(600)
            moveTo(start - Offset(12 * density, 0f))
            moveTo(start - Offset(30 * dpPerFrame * density, 0f))
            up()
        }
        compose.waitUntil(5000) { store.keyframes[id].orEmpty().any { it.property == 0 && it.time == 60 && it.timelineVisible } }
        compose.runOnIdle { assertEquals(90, store.layers.single().endFrame); store.undo() }
        compose.waitUntil(5000) { store.keyframes[id].orEmpty().any { it.property == 0 && it.time == 90 && it.timelineVisible } }
        compose.runOnIdle { store.undo() }
        compose.waitUntil(5000) { store.keyframes[id].orEmpty().any { it.property == 0 && it.time == 30 && it.timelineVisible } }
    }

    @Test fun shapePositionAndScaleSurviveQueuedSeekAndRefresh() {
        launch(shape = true)
        val id = store.layers.single().id
        compose.runOnIdle {
            store.select(id)
            store.seek(45)
            store.setTransform2(0, 177f, 1, 93f)
            store.setTransform2(3, 1.7f, 4, .65f)
        }
        compose.waitUntil(5000) { store.detail?.position?.get(0) == 177f && store.detail?.scale?.get(0) == 1.7f }
        compose.runOnIdle { store.seek(0) }
        compose.waitUntil(5000) { store.detail?.localPlayhead == 0 }
        compose.runOnIdle {
            assertEquals(177f, store.detail!!.position[0], .001f)
            assertEquals(93f, store.detail!!.position[1], .001f)
            assertEquals(1.7f, store.detail!!.scale[0], .001f)
            assertEquals(.65f, store.detail!!.scale[1], .001f)
        }
    }

    @Test fun horizontalSwipeOnClipOnlyScrolls() {
        launch()
        val initial = store.layers.single()
        timeline().performTouchInput {
            swipe(Offset(width / 2f + 30 * density, rowY()),
                Offset(width / 2f - 50 * density, rowY()), 240)
        }
        compose.runOnIdle {
            assertEquals(initial.startFrame, store.layers.single().startFrame)
            assertTrue(store.selection.isEmpty())
        }
    }

    @Test fun draggingUnselectedClipMovesWithoutOpeningOptionsAndUndoRestoresIt() {
        launch()
        val initial = store.layers.single()
        val height = timeline().fetchSemanticsNode().size.height
        timeline().performTouchInput {
            down(Offset(width / 2f + 30 * density, rowY()))
            advanceEventTime(600)
            moveTo(Offset(width / 2f + 100 * density, rowY()), 240)
            up()
        }
        compose.waitUntil(5000) { store.layers.single().startFrame > initial.startFrame }
        compose.runOnIdle {
            assertEquals(setOf(initial.id), store.timelineOnlySelection)
            assertEquals(initial.endFrame - initial.startFrame, store.layers.single().endFrame - store.layers.single().startFrame)
        }
        assertEquals(height, timeline().fetchSemanticsNode().size.height)
        compose.runOnIdle { store.undo() }
        compose.waitUntil(5000) { store.layers.single().startFrame == initial.startFrame }
        compose.runOnIdle { assertEquals(initial.endFrame, store.layers.single().endFrame) }
        timeline().performTouchInput { click(Offset(width / 2f + 40 * density, rowY())) }
        compose.runOnIdle { assertTrue(store.timelineOnlySelection.isEmpty()) }
        assertTrue("A real tap should still open layer options", timeline().fetchSemanticsNode().size.height < height)
    }

    @Test fun snappingCanBeDisabledAndEnabledForTheSameClipGesture() {
        launch()
        compose.runOnIdle { store.snapping = false }
        fun drag() = timeline().performTouchInput {
            down(Offset(width / 2f + 30 * density, rowY()))
            advanceEventTime(600)
            moveTo(Offset(width / 2f + 100 * density, rowY()), 240)
            up()
        }
        drag()
        compose.waitUntil(5000) { store.layers.single().startFrame > 0 }
        val freeFrame = store.layers.single().startFrame
        compose.runOnIdle { store.undo() }
        compose.waitUntil(5000) { store.layers.single().startFrame == 0 }
        compose.runOnIdle { store.seek(freeFrame + 1) }
        compose.waitUntil(5000) { store.playhead == freeFrame + 1 }
        compose.runOnIdle { store.toggleMarker(); store.seek(0); store.clearSelection() }
        compose.waitUntil(5000) { store.playhead == 0 && store.markers.size > 0 }
        drag()
        compose.waitUntil(5000) { store.layers.single().startFrame > 0 }
        compose.runOnIdle { assertEquals(freeFrame, store.layers.single().startFrame); store.undo() }
        compose.waitUntil(5000) { store.layers.single().startFrame == 0 }
        compose.runOnIdle { store.snapping = true; store.clearSelection() }
        drag()
        compose.waitUntil(5000) { store.layers.single().startFrame > 0 }
        compose.runOnIdle { assertEquals(freeFrame + 1, store.layers.single().startFrame) }
    }

    @Test fun verticalSwipeScrollsManyLayersWithoutMovingOrOpeningAny() {
        launch(24)
        val before = store.layers.map { Triple(it.id, it.startFrame, it.endFrame) }
        val height = timeline().fetchSemanticsNode().size.height
        timeline().performTouchInput {
            val x = width * .72f
            down(Offset(x, height - 18 * density))
            advanceEventTime(80)
            // Scrolling begins before the deliberate hold used for reordering.
            moveTo(Offset(x, height - 45 * density), 50)
            moveTo(Offset(x, rowY()), 250)
            advanceEventTime(120)
            up()
        }
        compose.runOnIdle {
            assertTrue(store.selection.isEmpty())
            assertEquals(before, store.layers.map { Triple(it.id, it.startFrame, it.endFrame) })
        }
        assertEquals(height, timeline().fetchSemanticsNode().size.height)
        timeline().performTouchInput { click(Offset(width * .72f, rowY())) }
        compose.runOnIdle {
            val index = before.indexOfFirst { it.first == store.primary }
            assertTrue("Vertical scroll should reveal lower layers, index=$index", index >= 2)
        }
        // Reverse the same list back to the first layer.
        compose.runOnIdle { store.clearSelection() }
        timeline().performTouchInput {
            swipe(Offset(width * .72f, rowY()), Offset(width * .72f, height - 5 * density), 300)
        }
        compose.waitForIdle()
        timeline().performTouchInput { click(Offset(width * .72f, rowY())) }
        compose.runOnIdle { assertEquals(before.first().first, store.primary) }
    }

    /** Dedo torto (≈ 40°) subindo sobre os clipes: rola a pilha, não faz scrub nem move nada. */
    @Test fun slightlyDiagonalSwipeUpScrollsRowsInsteadOfScrubbing() {
        launch(24)
        val before = store.layers.map { Triple(it.id, it.startFrame, it.endFrame) }
        val playhead = store.playhead
        timeline().performTouchInput {
            val x = width * .72f
            val y = height - 18 * density
            down(Offset(x, y))
            advanceEventTime(60)
            moveTo(Offset(x - 11 * density, y - 9 * density), 40)
            moveTo(Offset(x - 60 * density, rowY()), 250)
            advanceEventTime(120)
            up()
        }
        compose.waitForIdle()
        compose.runOnIdle {
            assertEquals(playhead, store.playhead)
            assertTrue(store.selection.isEmpty())
            assertEquals(before, store.layers.map { Triple(it.id, it.startFrame, it.endFrame) })
        }
        stabilityScreenshot("timeline-diagonal-scrolled.png")
        // Inertia can leave the first row clipped or its inter-row gap at the
        // probe coordinate; stopping it and probing a neighboring row is valid.
        for (y in listOf(rowY(), rowY(1), rowY(2))) {
            timeline().performTouchInput { advanceEventTime(150); click(Offset(width * .72f, y)) }
            compose.waitForIdle()
            if (store.primary != null) break
        }
        compose.runOnIdle {
            val index = before.indexOfFirst { it.first == store.primary }
            assertTrue("A tilted swipe up should reveal lower layers, index=$index", index >= 2)
        }
    }

    /**
     * "Às vezes a camada é escolhida e vai junto": (1) o dedo rasteja abaixo do
     * slop enquanto o prazo do toque longo corre e então rola — o prazo vencia e
     * o movimento seguinte levantava a camada (reordenar); (2) uma rolagem um
     * pouco torta (dx > dy por pouco) sobre um clipe não escolhido era "mover".
     * Nenhuma das duas escolhe, move ou reordena: a 1ª rola, a 2ª (bem deitada) faz scrub.
     */
    @Test fun creepingOrSlightlyDiagonalSwipesOnClipsNeverSelectMoveOrReorder() {
        launch(24)
        val before = store.layers.map { Triple(it.id, it.startFrame, it.endFrame) }
        val order = store.layers.map { it.id }
        val height = timeline().fetchSemanticsNode().size.height
        // (1) 1,2 dp a cada 100 ms: 6 dp em 500 ms, abaixo do slop de 8 — e só então rola.
        timeline().performTouchInput {
            val x = width * .72f
            val y0 = height - 18 * density
            down(Offset(x, y0))
            for (i in 1..5) moveTo(Offset(x, y0 - 1.2f * i * density), 100)
            moveTo(Offset(x, y0 - 40 * density), 60)
            moveTo(Offset(x, rowY()), 250)
            advanceEventTime(120)
            up()
        }
        compose.runOnIdle {
            assertTrue("A creeping start must not select", store.selection.isEmpty())
            assertEquals("A creeping start must not reorder", order, store.layers.map { it.id })
            assertEquals(before, store.layers.map { Triple(it.id, it.startFrame, it.endFrame) })
        }
        assertEquals(height, timeline().fetchSemanticsNode().size.height)
        timeline().performTouchInput { click(Offset(width * .72f, rowY())) }
        compose.runOnIdle {
            val index = order.indexOf(store.primary)
            assertTrue("A creeping start must still scroll, index=$index", index >= 2)
            store.clearSelection()
        }
        timeline().performTouchInput {
            swipe(Offset(width * .72f, rowY()), Offset(width * .72f, height - 5 * density), 300)
        }
        compose.waitForIdle()
        // (2) Scrub um pouco torto sobre o corpo da 1ª camada (≈ 23°, abaixo do
        // limiar de rolagem Press.SCROLL_RATIO): scrub, sem escolher nem mover.
        timeline().performTouchInput {
            val x = width / 2f + 30 * density
            val y = rowY()
            down(Offset(x, y))
            advanceEventTime(60)
            moveTo(Offset(x - 14 * density, y + 6 * density), 40)
            moveTo(Offset(x - 60 * density, y + 25 * density), 200)
            advanceEventTime(60)
            up()
        }
        compose.waitUntil(5000) { store.playhead > 0 }
        compose.runOnIdle {
            assertTrue("A slightly diagonal swipe must scrub, not select", store.selection.isEmpty())
            assertEquals(before, store.layers.map { Triple(it.id, it.startFrame, it.endFrame) })
        }
        assertEquals(height, timeline().fetchSemanticsNode().size.height)
    }

    /** Omega (área 03, P1-6): segurar a alça ≡ (ou o fundo da linha) reordena; a seleção não muda. */
    @Test fun holdingLayerGripReordersWithoutChangingTimingAndOneUndoRestoresOrder() {
        launch(5)
        val before = store.layers.map { it.id }
        val ranges = store.layers.associate { it.id to Triple(it.startFrame, it.endFrame, it.offsetFrames) }
        val duration = store.project.durationFrames
        val height = timeline().fetchSemanticsNode().size.height
        timeline().performTouchInput {
            val x = width - 15 * density
            down(Offset(x, rowY()))
            advanceEventTime(650)
            moveTo(Offset(x, rowY(1)), 50)
            moveTo(Offset(x, rowY(3)), 300)
            up()
        }
        compose.waitUntil(5000) { store.layers.map { it.id } != before }
        compose.runOnIdle {
            assertEquals(before.toSet(), store.layers.map { it.id }.toSet())
            assertEquals(ranges, store.layers.associate { it.id to Triple(it.startFrame, it.endFrame, it.offsetFrames) })
            assertEquals(duration, store.project.durationFrames)
            assertTrue(store.selection.isEmpty())
        }
        assertEquals(height, timeline().fetchSemanticsNode().size.height)
        compose.runOnIdle { store.undo() }
        compose.waitUntil(5000) { store.layers.map { it.id } == before }
        compose.runOnIdle { store.redo() }
        compose.waitUntil(5000) { store.layers.map { it.id } != before }
    }

    /**
     * Segundo dedo DEPOIS do toque longo aceito (o primeiro pousou 600 ms
     * antes, quieto, sobre um clipe não escolhido): é pinça, como antes do
     * prazo. O movimento do primeiro dedo não escolhe nem levanta a camada, e o
     * zoom acontece — a 80 dp/s, 40 dp da régua valem 15 quadros; com a pinça
     * (dedos de 80 para 140 dp) valem menos.
     */
    @Test fun secondFingerAfterAcceptedHoldPinchesInsteadOfSelectingOrLiftingTheLayer() {
        launch(5)
        val zoomAnchor = 45
        compose.runOnIdle { store.seek(zoomAnchor) }
        compose.waitUntil(5000) { store.playhead == zoomAnchor }
        val before = store.layers.map { Triple(it.id, it.startFrame, it.endFrame) }
        val order = store.layers.map { it.id }
        val height = timeline().fetchSemanticsNode().size.height
        timeline().performTouchInput {
            val x = width / 2f + 40 * density
            val y = rowY()
            down(0, Offset(x, y))
            advanceEventTime(600)
            down(1, Offset(x + 80 * density, y))
            for (i in 1..3) {
                updatePointerTo(0, Offset(x - 10 * i * density, y))
                updatePointerTo(1, Offset(x + (80 + 10 * i) * density, y))
                move(50)
            }
            advanceEventTime(60)
            up(0)
            up(1)
        }
        compose.waitForIdle()
        compose.runOnIdle {
            assertEquals("A pinça longe do cabeçote deve manter o instante atual", zoomAnchor, store.playhead)
            assertTrue("A pinça depois do toque longo não escolhe", store.selection.isEmpty())
            assertEquals("A pinça depois do toque longo não reordena", order, store.layers.map { it.id })
            assertEquals(before, store.layers.map { Triple(it.id, it.startFrame, it.endFrame) })
        }
        assertEquals(height, timeline().fetchSemanticsNode().size.height)
        val playhead = compose.runOnIdle { store.playhead }
        // Omega (área 03, P1-2): tocar na régua navega entre marcadores; o zoom se
        // mede com um scrub lento de 40 dp (sem inércia). A 100 dp/s seriam 12
        // quadros; ampliada pela pinça, menos.
        timeline().performTouchInput {
            val y = height - 12 * density
            down(Offset(width / 2f + 50 * density, y))
            moveTo(Offset(width / 2f + 40 * density, y), 200)
            moveTo(Offset(width / 2f, y), 600)
            advanceEventTime(300)
            up()
        }
        compose.waitUntil(5000) { store.playhead != playhead }
        compose.runOnIdle {
            val frames = store.playhead - playhead
            assertTrue("A pinça deveria ter ampliado a timeline: 40 dp = $frames quadros", frames in 1..10)
        }
    }

    @Test fun deletingWithMagneticTimelineOffKeepsTheNextClipAtItsTime() {
        launch(4, shape = true)
        val ids = compose.runOnIdle { store.layers.map { it.id } }
        val (first, middle, loose, last) = ids
        compose.runOnIdle {
            store.setLayerRanges(ids.toLongArray(), intArrayOf(0, 30, 60, 90), intArrayOf(30, 60, 90, 120))
        }
        compose.waitUntil(5000) { store.layers.firstOrNull { it.id == last }?.startFrame == 90 }
        compose.runOnIdle {
            assertTrue(store.moveLayerToRow(middle, first, 1))
            assertTrue(store.moveLayerToRow(loose, first, 1))
            assertTrue(store.moveLayerToRow(last, first, 1))
            store.setLayerMagneticTrack(middle, true)
            store.toggleEditMode()
            assertTrue(store.editMode)
            store.toggleEditMode()
            assertFalse(store.editMode)
        }
        compose.waitUntil(5000) { store.layers.firstOrNull { it.id == middle }?.magnetic == true }
        compose.runOnIdle { store.deleteLayers(listOf(middle)) }
        compose.waitUntil(5000) { store.layers.none { it.id == middle } }
        compose.runOnIdle {
            assertEquals(90, store.layers.single { it.id == last }.startFrame)
            store.toggleEditMode()
            assertTrue(store.editMode)
            assertFalse(store.layers.single { it.id == loose }.magnetic)
            store.deleteLayers(listOf(loose))
        }
        compose.waitUntil(5000) { store.layers.none { it.id == loose } }
        compose.runOnIdle { assertEquals(90, store.layers.single { it.id == last }.startFrame) }
    }

    /**
     * Beta "o Y não acompanha o X": a curva do painel é da PROPRIEDADE — os eixos
     * com keyframe no mesmo instante ganham a mesma curva (também numa camada
     * 2D); os trechos seguintes, valores e tempos não mudam; um desfazer volta tudo.
     */
    @Test fun editingOneCurveEasesCoincidentAxisKeysButLeavesLaterSegmentsUnchanged() {
        launch()
        val id = store.layers.single().id
        compose.runOnIdle { store.select(id, openOptions = false) }
        for (frame in listOf(0, 30, 60)) {
            compose.runOnIdle { store.seek(frame) }
            compose.waitUntil(5000) { store.playhead == frame }
            compose.runOnIdle { store.toggleTransformKeyframe(intArrayOf(0, 1, 2)) }
            compose.waitUntil(5000) { store.keyframes[id].orEmpty().count { it.time == frame } == 3 }
        }
        val before = store.keyframes[id].orEmpty()
        val key = before.single { it.property == 0 && it.time == 0 }
        compose.runOnIdle {
            store.beginGesture("Independent curve")
            applyEase(store, id, key, Ease(6, 0.2f, -0.5f, 0.8f, 1.5f))
            store.endGesture()
        }
        compose.waitUntil(5000) { store.keyframes[id].orEmpty().filter { it.time == 0 && it.property in 0..2 }.all { it.interpolation == 6 } }
        compose.runOnIdle {
            val after = store.keyframes[id].orEmpty()
            assertEquals(before.filterNot { it.time == 0 && it.property in 0..2 },
                after.filterNot { it.time == 0 && it.property in 0..2 })
            assertEquals(before.map { Triple(it.property, it.time, it.value) }, after.map { Triple(it.property, it.time, it.value) })
            store.undo()
        }
        compose.waitUntil(5000) { store.keyframes[id] == before }
    }

    /**
     * Beta "é difícil mover o keyframe": o dedo pousa 18 dp ao lado do losango
     * (fora do antigo alvo de 28, dentro do novo de 48) com o cabeçote parado
     * NO keyframe e o ímã ligado; o arrasto pega na hora e um passo de 2 frames
     * fica (o cabeçote da origem não puxa de volta). Um desfazer devolve.
     */
    /**
     * Pedido do dono (12/10/2026), como na referência: o losango de uma camada
     * NÃO selecionada é só referência — o arrasto que passa por ele rola/faz
     * scrub e não move o keyframe. Tocar na camada a seleciona e o mesmo arrasto
     * passa a mover o losango.
     */
    @Test fun unselectedLayerKeyframesAreReferenceOnlyUntilTheLayerIsTapped() {
        launch(shape = true)
        val id = store.layers.single().id
        compose.runOnIdle {
            store.select(id, openOptions = false)
            store.showAllKeyframes = true
            store.snapping = true
            assertTrue(store.trimEnd(id, 90))
        }
        for (frame in listOf(0, 30)) {
            compose.runOnIdle { store.seek(frame) }
            compose.waitUntil(5000) { store.playhead == frame }
            compose.runOnIdle { store.toggleTransformKeyframe(intArrayOf(0)) }
            compose.waitUntil(5000) { store.keyframes[id].orEmpty().any { it.property == 0 && it.time == frame } }
        }
        compose.runOnIdle { store.clearSelection() }
        compose.waitForIdle()
        val before = store.keyframes[id].orEmpty().map { "${it.property}:${it.time}" }.sorted()
        val dpPerFrame = 80f / 30f
        fun dragFromCenter(hold: Boolean = false) = timeline().performTouchInput {
            val start = Offset(width / 2f, rowY())
            down(start)
            // Omega (área 03): editar o losango pede o toque longo; o arrasto rápido é scrub.
            if (hold) advanceEventTime(600)
            moveTo(start + Offset(12 * density, 0f))
            moveTo(start + Offset(60 * dpPerFrame * density, 0f))
            up()
        }
        // Camada não selecionada: o losango no centro (quadro 30) não pega o dedo.
        dragFromCenter()
        compose.waitForIdle()
        compose.runOnIdle {
            assertTrue("A camada nao deveria ser selecionada pelo arrasto", store.selection.isEmpty())
            assertEquals(before, store.keyframes[id].orEmpty().map { "${it.property}:${it.time}" }.sorted())
            store.seek(30)
        }
        compose.waitUntil(5000) { store.playhead == 30 }
        // Selecionada (o toque na camada faz o mesmo), a edição dos losangos volta.
        compose.runOnIdle { store.select(id, openOptions = false) }
        compose.waitUntil(5000) { store.selection.contains(id) }
        compose.runOnIdle { store.seek(30) }
        compose.waitUntil(5000) { store.playhead == 30 }
        dragFromCenter(hold = true)
        compose.waitUntil(5000) { store.keyframes[id].orEmpty().any { it.property == 0 && it.time == 90 } }
        compose.runOnIdle { store.undo() }
        compose.waitUntil(5000) { store.keyframes[id].orEmpty().map { "${it.property}:${it.time}" }.sorted() == before }
    }

    @Test fun keyframeDragGrabsFromTheWideTargetAndThePlayheadAtItsOriginDoesNotHoldIt() {
        launch()
        val id = store.layers.single().id
        compose.runOnIdle { store.select(id, openOptions = false); store.snapping = true }
        for (frame in listOf(0, 30)) {
            compose.runOnIdle { store.seek(frame) }
            compose.waitUntil(5000) { store.playhead == frame }
            compose.runOnIdle { store.toggleTransformKeyframe(intArrayOf(0)) }
            compose.waitUntil(5000) { store.keyframes[id].orEmpty().any { it.property == 0 && it.time == frame } }
        }
        compose.runOnIdle { store.clearSelection(); store.seek(30) }
        compose.waitUntil(5000) { store.playhead == 30 }
        val before = store.keyframes[id].orEmpty()
        // Régua 44, camada 32 (44..76), trilhas de 16: Transform (76..92), Posição X (92..108).
        val metrics = com.aurea.aurea.editor.timeline.TimelineMetrics(density, context.resources.configuration.fontScale, EditorTimelineRefresh.enabled)
        val laneY = metrics.rowsTop + metrics.row + 24 * density
        val dpPerFrame = 80f / 30f
        fun keyX(width: Int, frame: Int) = width / 2f + (frame - 30) * dpPerFrame * density
        // Omega (área 03, D-1): as trilhas abrem pelo ⋮ da camada (o mesmo estado do store).
        compose.runOnIdle { store.toggleTimelineTracks(id) }
        compose.waitForIdle()
        timeline().performTouchInput {
            val start = Offset(keyX(width, 30) + 18 * density, laneY)
            down(start)
            moveTo(start + Offset(12 * density, 0f))                 // passa do slop: o arrasto começa
            moveTo(start + Offset(2 * dpPerFrame * density, 0f))     // volta para +2 frames (dentro do antigo ímã de 8 dp)
            up()
        }
        compose.waitUntil(5000) { store.keyframes[id].orEmpty().none { it.property == 0 && it.time == 30 } }
        compose.runOnIdle {
            val keys = store.keyframes[id].orEmpty()
            assertTrue("The key should rest 2 frames later: $keys", keys.any { it.property == 0 && it.time == 32 })
            assertTrue(keys.any { it.property == 0 && it.time == 0 })
            assertEquals(before.size, keys.size)
            store.undo()
        }
        compose.waitUntil(5000) { store.keyframes[id] == before }
    }

    @Test fun adjustmentSummaryMovesPickedEffectKeysWithoutOpeningEffects() {
        launch(shape = true)
        val type = effectTypeId("aurea.blur.gaussian")
        val adjustment = compose.runOnIdle {
            val id = requireNotNull(store.addAdjustmentLayer())
            store.addEffect(type)
            store.snapping = false
            id
        }
        compose.waitUntil(5000) {
            store.detail != null && store.effects.singleOrNull()?.let { store.effectParams[it.effectId]?.isNotEmpty() } == true
        }
        val effect = store.effects.single().effectId
        val radius = store.effectParams.getValue(effect).first { it.index == 0 }
        fun times() = store.keyframes[adjustment].orEmpty().filter {
            it.property == TrackProperty.EFFECT_PARAM && it.effectIndex == effect
        }.map { it.time }.sorted()
        for (frame in listOf(12, 36, 60)) {
            compose.runOnIdle { store.seek(frame); store.toggleEffectKeyframe(effect, radius) }
            compose.waitUntil(5000) { frame in times() }
        }
        compose.runOnIdle { store.seek(36) }
        compose.waitUntil(5000) { store.playhead == 36 }
        val before = store.layers.first { it.id == adjustment }
        val y = metrics.rowsTop + metrics.barTop + metrics.diamondCyNormal
        fun keyX(width: Int, frame: Int) = width / 2f + (frame - 36) * Zoom.DEFAULT_PPS * density / 30f

        // A plain tap between keys leaves the layer tools open.
        timeline().performTouchInput { click(Offset(keyX(width, 48), y)) }
        compose.onNodeWithTag("layer.panel.effects").assertIsDisplayed()
        compose.onNodeWithTag("aurea.effects.add").assertDoesNotExist()

        // A drag on just one closed effect key picks it and keeps both the
        // key times and the clip boundaries where they were.
        timeline().performTouchInput {
            swipe(Offset(keyX(width, 12), y), Offset(keyX(width, 22), y), 360)
        }
        compose.waitUntil(5000) { store.keySelection?.keys?.singleOrNull()?.time == 12 }
        assertEquals(listOf(12, 36, 60), times())
        compose.onNodeWithTag("aurea.effects.add").assertDoesNotExist()

        // Pick a second diamond with the effect closed, and move the batch.
        compose.onNodeWithTag("timeline.keys.select").performClick()
        compose.waitUntil(5000) { store.keySelectMode }
        timeline().performTouchInput { click(Offset(keyX(width, 36), y)) }
        compose.waitUntil(5000) { store.keySelection?.size == 2 }
        assertEquals(setOf(12, 36), store.keySelection?.keys?.map { it.time }?.toSet())
        timeline().performTouchInput {
            swipe(Offset(keyX(width, 12), y), Offset(keyX(width, 22), y), 400)
        }
        compose.waitUntil(5000) { 12 !in times() }
        compose.runOnIdle {
            val after = store.layers.first { it.id == adjustment }
            assertEquals(before.startFrame, after.startFrame)
            assertEquals(before.endFrame, after.endFrame)
            val moved = times()
            val delta = moved.first() - 12
            assertTrue("Selected effect keys should move by about ten frames", delta in 8..12)
            assertEquals(listOf(12 + delta, 36 + delta, 60), moved)
            assertFalse(store.canEditTimelineKeyframe(adjustment, TrackProperty.EFFECT_PARAM, effect))
            store.undo()
        }
        compose.waitUntil(5000) { times() == listOf(12, 36, 60) }
        compose.onNodeWithTag("aurea.effects.add").assertDoesNotExist()
    }

    /**
     * Seleção de keyframes entre PROPRIEDADES na timeline: Posição X e Escala X
     * em frames diferentes, trilhas abertas, modo "Selecionar", um keyframe de
     * cada trilha; arrastar um move os dois (e só eles) num passo de desfazer.
     * Excluir e Duplicar agem na seleção inteira.
     */
    @Test fun multiSelectedKeysAcrossPropertiesMoveDeleteAndDuplicateTogether() {
        launch()
        val id = store.layers.single().id
        compose.runOnIdle { store.select(id, openOptions = false); store.snapping = false }
        // Posição X em 0 e 30; Escala X em 15 e 45.
        for ((frame, property) in listOf(0 to 0, 30 to 0, 15 to 3, 45 to 3)) {
            compose.runOnIdle { store.seek(frame) }
            compose.waitUntil(5000) { store.playhead == frame }
            compose.runOnIdle { store.toggleTransformKeyframe(intArrayOf(property)) }
            compose.waitUntil(5000) { store.keyframes[id].orEmpty().any { it.property == property && it.time == frame } }
        }
        compose.runOnIdle { store.clearSelection(); store.seek(30) }
        compose.waitUntil(5000) { store.playhead == 30 }
        val before = store.keyframes[id].orEmpty()
        assertEquals(4, before.size)
        // As trilhas abertas são Transform, Position X e Scale X, nessa ordem.
        val metrics = com.aurea.aurea.editor.timeline.TimelineMetrics(density, context.resources.configuration.fontScale, EditorTimelineRefresh.enabled)
        val laneHeight = LANE_HEIGHT_DP * density
        val positionY = metrics.rowsTop + metrics.row + 1.5f * laneHeight
        val scaleY = positionY + laneHeight
        fun keyX(width: Int, frame: Int) = width / 2f + (frame - 30) * Zoom.DEFAULT_PPS / 30f * density

        // Abrir as trilhas pelo glifo do tipo na pílula da camada (x 38..58; o olho fica em x < 28).
        // Omega (área 03, D-1): as trilhas abrem pelo ⋮ da camada (o mesmo estado do store).
        compose.runOnIdle { store.toggleTimelineTracks(id) }
        compose.waitForIdle()

        fun selectPositionAndScale() {
            // Toque simples: só a Posição X @30 (abre a curva; timeline compacta).
            timeline().performTouchInput { click(Offset(keyX(width, 30), positionY)) }
            compose.waitUntil(5000) { store.keySelection?.size == 1 }
            compose.onNodeWithTag("timeline.keys.select").performClick()
            compose.waitUntil(5000) { store.keySelectMode }
            compose.waitForIdle()
            // O modo fecha o painel: a timeline volta alta com as trilhas abertas.
            timeline().performTouchInput { click(Offset(keyX(width, 45), scaleY)) }
            compose.waitUntil(5000) { store.keySelection?.size == 2 }
            compose.runOnIdle {
                assertEquals(setOf(KeyRef(0, -1, 0, 30), KeyRef(3, -1, 0, 45)), store.keySelection?.keys)
            }
        }

        // --- Arrastar um move os dois -----------------------------------------------------
        selectPositionAndScale()
        timeline().performTouchInput {
            swipe(Offset(keyX(width, 30), positionY), Offset(keyX(width, 40), positionY), 400)
        }
        compose.waitUntil(5000) { store.keyframes[id].orEmpty().none { it.property == 0 && it.time == 30 } }
        compose.runOnIdle {
            val keys = store.keyframes[id].orEmpty()
            val moved = keys.single { it.property == 0 && it.time != 0 }.time - 30
            assertTrue("Selection should move about 10 frames, moved=$moved", moved in 8..12)
            assertTrue("Scale key moves by the same delta", keys.any { it.property == 3 && it.time == 45 + moved })
            // Os NÃO escolhidos ficam.
            assertTrue(keys.any { it.property == 0 && it.time == 0 })
            assertTrue(keys.any { it.property == 3 && it.time == 15 })
            assertEquals(before.size, keys.size)
            // A seleção acompanhou o motor.
            assertEquals(setOf(KeyRef(0, -1, 0, 30 + moved), KeyRef(3, -1, 0, 45 + moved)), store.keySelection?.keys)
            store.undo()
        }
        try { compose.waitUntil(5000) { store.keyframes[id] == before } }
        catch (error: Throwable) { throw AssertionError("One undo must restore both properties. Before=$before After=${store.keyframes[id]}", error) }
        compose.runOnIdle { assertNull("Undo clears the key selection", store.keySelection) }

        // --- Excluir -----------------------------------------------------------------------
        selectPositionAndScale()
        compose.onNodeWithTag("timeline.keys.delete").performScrollTo().performClick()
        try { compose.waitUntil(5000) { store.keyframes[id].orEmpty().size == 2 } }
        catch (error: Throwable) {
            stabilityScreenshot("timeline-delete-failure.png")
            throw AssertionError("Delete must remove both chosen keys. Keys=${store.keyframes[id]} Selection=${store.keySelection}", error)
        }
        compose.runOnIdle {
            val keys = store.keyframes[id].orEmpty()
            assertTrue(keys.any { it.property == 0 && it.time == 0 })
            assertTrue(keys.any { it.property == 3 && it.time == 15 })
            assertNull(store.keySelection)
            store.undo()
        }
        compose.waitUntil(5000) { store.keyframes[id] == before }

        // --- Duplicar: cópia 1 frame depois do último (anc. 30 → 46) ------------------------
        selectPositionAndScale()
        compose.onNodeWithTag("timeline.keys.duplicate").performScrollTo().performClick()
        compose.waitUntil(5000) { store.keyframes[id].orEmpty().size == 6 }
        compose.runOnIdle {
            val keys = store.keyframes[id].orEmpty()
            assertTrue(keys.any { it.property == 0 && it.time == 46 })
            assertTrue(keys.any { it.property == 3 && it.time == 61 })
            assertEquals(before, keys.filterNot { (it.property == 0 && it.time == 46) || (it.property == 3 && it.time == 61) })
            // As cópias viram a seleção.
            assertEquals(setOf(KeyRef(0, -1, 0, 46), KeyRef(3, -1, 0, 61)), store.keySelection?.keys)
            store.undo()
        }
        compose.waitUntil(5000) { store.keyframes[id] == before }
    }

    @Test fun trimmingBeyondProjectEndGrowsDurationAndUndoRestoresIt() {
        trimPastEnd(openTransform = false)
    }

    /** The official dock retains all rows: scrolling must preserve selection. */
    @Test fun verticalSwipeWithTheDockOpenScrollsRowsWithoutChangingSelection() {
        launch(24)
        val before = store.layers.map { Triple(it.id, it.startFrame, it.endFrame) }
        compose.runOnIdle { store.select(before[2].first) }
        compose.waitForIdle()
        timeline().performTouchInput {
            val x = width * .72f
            swipe(Offset(x, height - 4 * density), Offset(x, rowY()), 300)
        }
        compose.runOnIdle {
            assertEquals(before[2].first, store.primary)
            assertEquals(before, store.layers.map { Triple(it.id, it.startFrame, it.endFrame) })
        }
        timeline().performTouchInput { click(Offset(width * .72f, rowY())) }
        compose.runOnIdle {
            val index = before.indexOfFirst { it.first == store.primary }
            assertTrue("Scrolling with the dock open reveals later rows, index=$index", index > 2)
        }
    }

    @Test fun compactTimelineKeepsTrimHandlesUsableWithTransformPanelOpen() {
        trimPastEnd(openTransform = true)
    }

    @Test fun draggingTheEndpointKeyframeDoesNotResizeTheClipAndOptionsCanClose() {
        launch(shape = true)
        val id = store.layers.single().id
        compose.runOnIdle {
            assertTrue(store.trimEnd(id, 90))
            store.select(id)
            store.showAllKeyframes = true
            store.snapping = false
        }
        for (frame in listOf(30, 90)) {
            compose.runOnIdle { store.seek(frame) }
            compose.waitUntil(5000) { store.playhead == frame }
            compose.runOnIdle { store.toggleTransformKeyframe(intArrayOf(0)) }
            compose.waitUntil(5000) { store.keyframes[id].orEmpty().any { it.property == 0 && it.time == frame } }
        }
        val keyY = metrics.rowsTop + metrics.barTop + metrics.diamondCyCompact
        timeline().performTouchInput {
            // This point is in both the keyframe's wider touch target and the end handle.
            val start = Offset(width / 2f + 18 * density, keyY)
            down(start)
            moveTo(start - Offset(26 * density, 0f))
            moveTo(start - Offset(82 * density, 0f))
            up()
        }
        compose.waitUntil(5000) { store.keyframes[id].orEmpty().any { it.property == 0 && it.time in 31..89 } }
        compose.runOnIdle { assertEquals(90, store.layers.single().endFrame) }
        compose.onNodeWithTag("layer.panel.close").assertIsDisplayed().performClick()
        compose.onNodeWithTag("layer.panel.close").assertDoesNotExist()
        compose.runOnIdle { assertEquals(id, store.primary) }
    }

    private fun trimPastEnd(openTransform: Boolean) {
        launch()
        val id = store.layers.single().id
        val end = store.project.durationFrames
        compose.runOnIdle {
            store.setLayerRanges(longArrayOf(id), intArrayOf(0), intArrayOf(end))
            // Omega (área 03, P1-7): as alças só existem no foco (camada escolhida com a doca).
            store.select(id)
            store.seek(end - 10)
        }
        compose.waitUntil(5000) { store.playhead == end - 10 }
        if (openTransform) {
            compose.onNodeWithContentDescription(context.getString(R.string.sh_dock_transform)).performClick()
        }
        val height = timeline().fetchSemanticsNode().size.height
        timeline().performTouchInput {
            // At 80 dp/s, ten frames are 26.67 dp from the playhead.
            // Omega: zoom inicial de 100 dp/s (10 quadros = 33,3 dp); 12 dp por fora da
            // ponta cai na alça de fim (pílula de 26 dp por fora do clipe).
            val edge = width / 2f + (com.aurea.aurea.editor.timeline.Zoom.DEFAULT_PPS / 3f + 12f) * density
            // Omega (área 03, P1-7): segurar a alça (25 % do toque longo) e então arrastar.
            down(Offset(edge, rowY()))
            advanceEventTime(250)
            moveTo(Offset(width - 36 * density, rowY()), 350)
            up()
        }
        compose.waitUntil(5000) { store.layers.single().endFrame > end }
        compose.runOnIdle { assertTrue(store.project.durationFrames >= store.layers.single().endFrame) }
        assertEquals(height, timeline().fetchSemanticsNode().size.height)
        compose.runOnIdle { store.undo() }
        compose.waitUntil(5000) { store.layers.single().endFrame == end }
        compose.runOnIdle { assertEquals(end, store.project.durationFrames) }
    }
}
