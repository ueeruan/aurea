package com.aurea.aurea.editor

import android.app.Application
import android.graphics.Bitmap
import android.net.Uri
import androidx.compose.ui.graphics.toPixelMap
import androidx.compose.ui.test.*
import androidx.compose.ui.test.junit4.createComposeRule
import androidx.lifecycle.ViewModelProvider
import androidx.lifecycle.viewmodel.compose.viewModel
import androidx.test.platform.app.InstrumentationRegistry
import com.aurea.aurea.R
import com.aurea.aurea.effects.EffectTool
import com.aurea.aurea.effects.effectCardId
import com.aurea.aurea.state.EditorStore
import com.aurea.aurea.ui.theme.AureaTheme
import org.junit.Assert.*
import org.junit.Rule
import org.junit.Test
import java.io.File
import kotlin.math.roundToInt

/** Exercises the real MediaCodec decoder, native worker, UI and undo together. */
class MotionTrackingTest {
    @get:Rule val compose = createComposeRule()
    private lateinit var store: EditorStore
    private val instrumentation get() = InstrumentationRegistry.getInstrumentation()
    private val context get() = instrumentation.targetContext

    private fun addTracker(tool: EffectTool, label: Int) {
        compose.onNodeWithTag("layer.panel.effects").performClick()
        compose.onNodeWithTag("aurea.effects.add").performScrollTo().performClick()
        compose.onNodeWithTag("effects.search").performClick()
        compose.onNodeWithTag("effects.search.field").performTextInput(context.getString(label))
        val tracker = "effects.result.${effectCardId(tool.typeId)}"
        compose.onNodeWithTag("effects.search.results").performScrollToNode(hasTestTag(tracker))
        compose.onNodeWithTag(tracker).performClick()
        compose.waitUntil(10000) { store.effects.any { it.typeId == tool.typeId } }
    }

    private fun openFixture(title: String) {
        assertTrue(context.packageName.endsWith(".uitest"))
        val file = File(context.filesDir, "motion-fixture.mp4")
        instrumentation.context.assets.open("motion-fixture.mp4").use { input -> file.outputStream().use { input.copyTo(it) } }
        compose.setContent {
            store = viewModel(factory = ViewModelProvider.AndroidViewModelFactory.getInstance(context.applicationContext as Application))
            AureaTheme { EditorScreen(store) }
        }
        compose.waitUntil(30000) { ::store.isInitialized && store.engineReady }
        compose.runOnIdle { store.newProject(480, 320, 30f, title) }
        compose.waitUntil(15000) { store.project.title == title && !store.projectOperationBusy }
        compose.runOnIdle { store.importVideo(Uri.fromFile(file)) }
        compose.waitUntil(30000) { store.busyMessage == null }
        compose.runOnIdle { assertNull(store.errorMessage) }
        compose.waitUntil(10000) { store.detail != null && store.layers.isNotEmpty() }
        compose.runOnIdle { ViewModes.hideOverlay = false }
    }

    @Test fun globalStabilizerImportsAnalysesAppliesAndUndoes() {
        openFixture("Motion UI")
        addTracker(EffectTool.CameraTrack, R.string.fxui_tool_camera_track)
        compose.onNodeWithTag("tracker.camera.panel").assertExists()
        compose.onNodeWithTag("tracker.motion.panel").assertDoesNotExist()
        compose.onNodeWithTag("cam.shot").assertDoesNotExist()
        compose.onNodeWithTag("cam.analyze.options").performScrollTo().performClick()
        compose.onNodeWithTag("cam.shot").assertExists()
        compose.onNodeWithTag("cam.analyze.options").performScrollTo().performClick()
        compose.onNodeWithTag("tracker.camera.analyze").performScrollTo().performClick()
        compose.waitUntil(10000) { store.cameraTrack != null }
        compose.waitUntil(90000) { store.cameraTrack?.state != 1 }
        compose.onNodeWithTag("panel.bar.back").performClick()

        addTracker(EffectTool.Tracking, R.string.trk_motion_title)
        compose.onNodeWithTag("tracker.motion.panel").assertExists()
        compose.onNodeWithTag("tracker.camera.panel").assertDoesNotExist()
        val trackerTypes = listOf(EffectTool.CameraTrack.typeId, EffectTool.Tracking.typeId)
        compose.runOnIdle { assertEquals(trackerTypes, store.effects.map { it.typeId }) }

        compose.onNodeWithText(context.getString(R.string.trk_tool_stabilizer)).performScrollTo().performClick()
        compose.onNodeWithTag("tracker.motion.start").performScrollTo().performClick()
        compose.waitUntil(90000) { store.motionStatus[0].toInt() != 1 }
        val pin = compose.runOnIdle {
            assertEquals(store.motionMessage, 2, store.motionStatus[0].toInt())
            assertEquals(60, store.motionStatus[3].toInt())
            assertEquals(0, store.motionStatus[5].toInt())
            store.seek(20)
            requireNotNull(store.motionPointSamples()).also {
                assertEquals("The stabilizer exposes one reference point for the preview pin", 3, it.size)
                assertTrue(it[0].isFinite() && it[1].isFinite() && it[2] > 0f)
            }
        }
        compose.onNodeWithTag("tracking.review").assertDoesNotExist()
        assertStagePin(pin[0], pin[1], "stabilizer-pin")
        compose.onNodeWithText(context.getString(R.string.trk_apply_stabilization)).performScrollTo().performClick()
        compose.waitUntil(10000) { store.effects.size == 3 }
        val stabilized = compose.runOnIdle { requireNotNull(store.motionPointSamples()) }
        assertStagePin(stabilized[0], stabilized[1], "stabilizer-applied")
        compose.runOnIdle { assertTrue(store.effects.any { it.typeId == EffectTool.Tracking.typeId }); store.undo() }
        compose.waitUntil(10000) { store.effects.map { it.typeId } == trackerTypes }
        compose.runOnIdle { store.restoreMotion(); assertEquals(2, store.motionStatus[0].toInt()) }
    }

    @Test fun singlePointPickShowsPinInPreview() {
        openFixture("Point tracking UI")
        addTracker(EffectTool.Tracking, R.string.trk_motion_title)
        compose.onNodeWithTag("tracking.face").assertDoesNotExist()
        compose.onNodeWithTag("tracker.motion.start").performScrollTo().performClick()
        compose.onNodeWithTag("editor.stage").performTouchInput { click(center) }
        compose.waitUntil(5000) { store.motionPointsReady }
        val point = compose.runOnIdle { store.pickedMotionPoints().single() }
        assertStagePin(point.first, point.second, "motion-point-pin")
    }

    private fun assertStagePin(x: Float, y: Float, captureName: String) {
        val image = compose.onNodeWithTag("editor.stage").captureToImage()
        val density = context.resources.displayMetrics.density
        val mapping = compose.runOnIdle {
            StageMapper().apply {
                update(image.width.toFloat(), image.height.toFloat(), 0f, store.project.width, store.project.height,
                    false, StageView.zoom, StageView.panX, StageView.panY)
            }
        }
        val pixels = image.toPixelMap()
        val headX = mapping.sx(x).roundToInt()
        val headY = (mapping.sy(y) - 12 * density).roundToInt()
        val radius = (6 * density).roundToInt()
        var coloredPixels = 0
        for (py in (headY - radius).coerceAtLeast(0)..(headY + radius).coerceAtMost(image.height - 1)) {
            for (px in (headX - radius).coerceAtLeast(0)..(headX + radius).coerceAtMost(image.width - 1)) {
                val color = pixels[px, py]
                if (color.red > color.blue + .28f && color.green > color.blue + .20f) coloredPixels++
            }
        }
        val directory = File(context.filesDir, "tracking-ui-results").apply { mkdirs() }
        val screenshot = checkNotNull(instrumentation.uiAutomation.takeScreenshot())
        try {
            File(directory, "$captureName.png").outputStream().use { screenshot.compress(Bitmap.CompressFormat.PNG, 100, it) }
        } finally { screenshot.recycle() }
        assertTrue("Expected the yellow pin around ($headX, $headY); found $coloredPixels pixels", coloredPixels > 5)
    }
}
