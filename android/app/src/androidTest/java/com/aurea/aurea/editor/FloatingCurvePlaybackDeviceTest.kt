package com.aurea.aurea.editor

import android.app.Application
import android.graphics.Bitmap
import android.os.SystemClock
import android.view.KeyEvent
import androidx.compose.runtime.mutableStateOf
import androidx.compose.ui.semantics.SemanticsActions
import androidx.compose.ui.test.*
import androidx.compose.ui.test.junit4.createComposeRule
import androidx.compose.ui.unit.DpSize
import androidx.compose.ui.unit.dp
import androidx.core.view.WindowInsetsCompat
import androidx.lifecycle.ViewModelProvider
import androidx.lifecycle.viewmodel.compose.viewModel
import androidx.test.platform.app.InstrumentationRegistry
import com.aurea.aurea.R
import com.aurea.aurea.editor.panels.Interp
import com.aurea.aurea.editor.panels.easeOf
import com.aurea.aurea.state.EditorStore
import com.aurea.aurea.state.UI_MODE_COMPOSITION
import com.aurea.aurea.state.UI_MODE_EDIT
import com.aurea.aurea.ui.theme.AureaTheme
import org.junit.Assert.assertEquals
import org.junit.Assert.assertTrue
import org.junit.Rule
import org.junit.Test
import java.io.File

class FloatingCurvePlaybackDeviceTest {
    @get:Rule val compose = createComposeRule()

    @OptIn(ExperimentalTestApi::class)
    @Test fun compactAndExpandedCurvesKeepRealPlaybackAvailable() {
        val instrumentation = InstrumentationRegistry.getInstrumentation()
        val context = instrumentation.targetContext
        check(context.packageName.endsWith(".uitest"))
        val screenSize = mutableStateOf(DpSize(960.dp, 620.dp))
        lateinit var store: EditorStore
        var initialized = false
        compose.setContent {
            store = viewModel(factory = ViewModelProvider.AndroidViewModelFactory.getInstance(context.applicationContext as Application))
            initialized = true
            DeviceConfigurationOverride(
                DeviceConfigurationOverride.ForcedSize(screenSize.value) then
                    DeviceConfigurationOverride.WindowInsets(WindowInsetsCompat.CONSUMED),
            ) {
                AureaTheme { EditorScreen(store) }
            }
        }
        compose.waitUntil(30_000) { initialized && store.engineReady }
        compose.runOnIdle { store.newProject(320, 240, 30f, "Curve playback") }
        compose.waitUntil(15_000) { store.project.title == "Curve playback" && !store.projectOperationBusy }
        compose.runOnIdle { store.addShape(0) }
        compose.waitUntil(10_000) { store.layers.size == 1 && store.primary != null }
        val layer = checkNotNull(store.primary)
        compose.runOnIdle { store.toggleTransformKeyframe(intArrayOf(0)) }
        compose.waitUntil(5_000) { store.keysForLayer(layer).orEmpty().count { it.property == 0 } == 1 }
        compose.runOnIdle { store.seek(30) }
        compose.waitUntil(5_000) { store.playhead == 30 }
        compose.runOnIdle { store.setTransform(0, 180f) }
        compose.waitUntil(5_000) { store.keysForLayer(layer).orEmpty().count { it.property == 0 } == 2 }
        compose.runOnIdle {
            store.seek(0)
            store.select(layer)
            store.curveGraphMode = 0
        }
        compose.waitUntil(5_000) { store.playhead == 0 }

        fun openCurve() {
            compose.runOnIdle { store.seek(0) }
            compose.waitUntil(5_000) { store.playhead == 0 }
            compose.onNodeWithTag("panel.rail.curve", useUnmergedTree = true).assertIsDisplayed()
                .performSemanticsAction(SemanticsActions.OnClick) { assertTrue(it()) }
            compose.waitUntil(5_000) {
                compose.onAllNodesWithTag("curve.easingGraph", useUnmergedTree = true).fetchSemanticsNodes().isNotEmpty()
            }
            compose.onNodeWithTag("curve.easingGraph", useUnmergedTree = true).assertIsDisplayed()
        }

        fun playAndPause(tag: String) {
            compose.runOnIdle { store.seek(0) }
            compose.waitUntil(5_000) { store.playhead == 0 }
            val play = compose.onNodeWithTag(tag, useUnmergedTree = true).assertIsDisplayed().assertHasClickAction()
            play.performTouchInput { click() }
            compose.waitUntil(8_000) { store.playing && store.playhead > 0 }
            play.performTouchInput { click() }
            compose.waitUntil(5_000) { !store.playing && !store.preview.buffering }
        }

        fun assertCompactPlacement(playTag: String, aboveTransport: Boolean) {
            val card = compose.onNodeWithTag("curve.floating", useUnmergedTree = true).assertIsDisplayed().fetchSemanticsNode().boundsInRoot
            val play = compose.onNodeWithTag(playTag, useUnmergedTree = true).assertIsDisplayed().fetchSemanticsNode().boundsInRoot
            assertTrue("Curve bounds $card, Play bounds $play", if (aboveTransport) card.bottom <= play.top else play.bottom <= card.top)
        }

        fun screenshot(name: String) {
            compose.waitForIdle()
            instrumentation.waitForIdleSync()
            SystemClock.sleep(350)
            val bitmap = checkNotNull(instrumentation.uiAutomation.takeScreenshot())
            try {
                val destination = File(context.getExternalFilesDir(null), name)
                destination.outputStream().use { assertTrue(bitmap.compress(Bitmap.CompressFormat.PNG, 100, it)) }
            } finally {
                bitmap.recycle()
            }
        }

        compose.onNodeWithTag("layer.panel.moveTransform", useUnmergedTree = true).performClick()
        openCurve()
        assertCompactPlacement("transport.play", aboveTransport = true)
        playAndPause("transport.play")

        compose.runOnIdle { store.seek(0) }
        compose.waitUntil(5_000) { store.playhead == 0 }
        compose.onNodeWithTag("curve.category.steps", useUnmergedTree = true)
            .performSemanticsAction(SemanticsActions.OnClick) { assertTrue(it()) }
        compose.onNodeWithContentDescription(context.getString(R.string.curve_type_repeat), useUnmergedTree = true)
            .performSemanticsAction(SemanticsActions.OnClick) { assertTrue(it()) }
        compose.waitUntil(5_000) {
            store.keysForLayer(layer).orEmpty().any { it.property == 0 && it.time == 0 && it.interpolation == Interp.REPEAT }
        }
        val repeatKey = store.keysForLayer(layer).orEmpty().single { it.property == 0 && it.time == 0 }
        val originalRepeat = compose.runOnIdle { easeOf(store, layer, repeatKey) }
        assertEquals(Interp.REPEAT, originalRepeat.interp)
        compose.onNodeWithTag("curve.repeat.easing", useUnmergedTree = true).performClick()
        compose.onNodeWithTag("curve.repeat.preview", useUnmergedTree = true).assertIsDisplayed()
        compose.onNodeWithTag("curve.repeat.easeIn", useUnmergedTree = true)
            .performSemanticsAction(SemanticsActions.SetProgress) { assertTrue(it(.72f)) }
        compose.onNodeWithTag("curve.repeat.easeOut", useUnmergedTree = true)
            .performSemanticsAction(SemanticsActions.SetProgress) { assertTrue(it(.45f)) }
        compose.runOnIdle { assertEquals(originalRepeat, easeOf(store, layer, repeatKey)) }
        screenshot("curve-repeat-controls.png")
        compose.onNodeWithTag("curve.repeat.apply", useUnmergedTree = true).performClick()
        compose.onNodeWithTag("curve.repeat.easing", useUnmergedTree = true).assertIsDisplayed()
        compose.runOnIdle {
            val applied = easeOf(store, layer, repeatKey)
            assertEquals(originalRepeat.repeatCount, applied.repeatCount)
            assertEquals(.72f, applied.repeatEaseIn, .001f)
            assertEquals(.45f, applied.repeatEaseOut, .001f)
        }
        screenshot("curve-repeat-play-tablet.png")

        compose.runOnIdle { screenSize.value = DpSize(1080.dp, 860.dp) }
        assertCompactPlacement("transport.play", aboveTransport = false)
        playAndPause("transport.play")

        compose.runOnIdle { screenSize.value = DpSize(768.dp, 900.dp) }
        assertCompactPlacement("transport.play", aboveTransport = false)
        playAndPause("transport.play")

        compose.onNodeWithTag("curve.menu", useUnmergedTree = true).performClick()
        compose.onNodeWithTag("curve.fullscreen", useUnmergedTree = true).performScrollTo().performClick()
        compose.onNodeWithTag("curve.expanded.play", useUnmergedTree = true).assertIsDisplayed()
        playAndPause("curve.expanded.play")
        screenshot("curve-repeat-play-expanded.png")
        instrumentation.sendKeyDownUpSync(KeyEvent.KEYCODE_BACK)
        compose.onNodeWithTag("curve.expanded.play", useUnmergedTree = true).assertDoesNotExist()
        assertCompactPlacement("transport.play", aboveTransport = false)

        compose.runOnIdle {
            store.setUiMode(UI_MODE_EDIT, announce = false)
            screenSize.value = DpSize(960.dp, 620.dp)
        }
        compose.waitUntil(5_000) { store.uiMode == UI_MODE_EDIT && store.primary == null }
        compose.runOnIdle { store.select(layer) }
        compose.onNodeWithTag("edit.dock.items").performScrollToNode(hasTestTag("edit.dock.transform"))
        compose.onNodeWithTag("edit.dock.transform").performClick()
        openCurve()
        assertCompactPlacement("edit.play", aboveTransport = true)
        playAndPause("edit.play")

        compose.runOnIdle { screenSize.value = DpSize(768.dp, 900.dp) }
        assertCompactPlacement("edit.play", aboveTransport = false)
        playAndPause("edit.play")

        compose.runOnIdle {
            store.setUiMode(UI_MODE_COMPOSITION, announce = false)
            screenSize.value = DpSize(393.dp, 820.dp)
        }
        compose.waitUntil(5_000) { store.uiMode == UI_MODE_COMPOSITION && store.primary == null }
        compose.runOnIdle {
            store.select(layer)
            store.enableLayer3D()
            store.enterSceneEditor()
            store.seek(0)
        }
        compose.waitUntil(5_000) { store.sceneEditor && store.primary == layer && store.playhead == 0 }
        compose.onNodeWithTag("scene.header.more").assertIsDisplayed().performClick()
        compose.onNodeWithText(context.getString(R.string.s3d_curve)).performScrollTo()
            .performSemanticsAction(SemanticsActions.OnClick) { assertTrue(it()) }
        val scenePlay = compose.onNodeWithTag("curve.scene.play", useUnmergedTree = true)
        try {
            compose.waitUntil(8_000) { scenePlay.isDisplayed() }
        } catch (failure: ComposeTimeoutException) {
            screenshot("curve-scene-diagnostic.png")
            throw failure
        }
        playAndPause("curve.scene.play")
        screenshot("curve-repeat-play-scene.png")
    }
}
