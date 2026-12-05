package com.aurea.aurea.editor

import android.app.Application
import android.graphics.Bitmap
import android.graphics.Color
import android.media.MediaMetadataRetriever
import android.net.Uri
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.height
import androidx.compose.runtime.remember
import androidx.compose.ui.Modifier
import androidx.compose.ui.test.*
import androidx.compose.ui.test.junit4.createComposeRule
import androidx.compose.ui.unit.dp
import androidx.lifecycle.ViewModelProvider
import androidx.lifecycle.viewmodel.compose.viewModel
import androidx.test.platform.app.InstrumentationRegistry
import com.aurea.aurea.editor.panels.PanelEnv
import com.aurea.aurea.editor.panels.TransformPanel
import com.aurea.aurea.editor.panels.TransformTab
import com.aurea.aurea.engine.ExportProgress
import com.aurea.aurea.engine.PodLayout
import com.aurea.aurea.engine.TrackProperty
import com.aurea.aurea.state.EditorStore
import com.aurea.aurea.ui.ds.KeypadRequest
import com.aurea.aurea.ui.theme.AureaTheme
import com.aurea.aurea.ui.theme.LayerType
import java.io.File
import java.nio.ByteBuffer
import java.nio.ByteOrder
import org.junit.Assert.*
import org.junit.Rule
import org.junit.Test

/** Exercise the production activation button and real Android renderer. */
class Camera3DActivationDeviceTest {
    @get:Rule val compose = createComposeRule()
    private lateinit var store: EditorStore

    @Test fun imageAtZeroTiltRespondsToCameraParentedToNull() = checkActivation(false)
    @Test fun videoAtZeroTiltRespondsToCameraParentedToNull() = checkActivation(true)

    @Test fun imageFollowsAnimatedDepthOfRegularParentNull() {
        var keypad: KeypadRequest? = null
        launch("Animated parent depth", TransformTab.Mover) { keypad = it }
        val media = importFixture(false)
        compose.runOnIdle {
            store.seek(0)
            store.addNull(false)
        }
        compose.waitUntil(10000) { store.detail?.kind == LayerType.Null.kind }
        val parent = store.detail!!.id
        assertEquals(0, store.detail!!.flags and PodLayout.FLAG_THREE_D)
        compose.runOnIdle {
            store.autoKeyTransforms = true
            store.setParent(media, parent)
            assertEquals(parent, checkNotNull(store.queryDetail(media)).parentId)
        }

        val zField = compose.onNodeWithTag("transform.position.z").assertIsDisplayed()
        zField.performClick()
        compose.onNodeWithTag("panel.rail.keyframe").performClick()
        compose.waitUntil(10000) { store.detail?.hasKeyAtPlayhead(TrackProperty.POSITION_Z) == true }
        assertEquals(0f, store.detail!!.position[2], 0f)
        val initialPreview = capture(preview = true)
        val initialFinal = capture()

        compose.runOnIdle { store.seek(15) }
        compose.waitUntil(10000) { store.playhead == 15 }
        zField.performClick()
        compose.runOnIdle { checkNotNull(keypad).onConfirm(-72f) }
        compose.waitUntil(10000) {
            store.detail?.let { it.hasKeyAtPlayhead(TrackProperty.POSITION_Z) && it.position[2] == -72f } == true
        }
        val movedPreview = capture(preview = true)
        val movedFinal = capture()
        assertTrue("The image must follow the null along Z in preview", difference(initialPreview, movedPreview) > 5)
        assertTrue("The image must follow the null along Z in final rendering", difference(initialFinal, movedFinal) > 5)
        assertTrue("The moved image must remain visible in preview", movedPreview.indices.any { it % 4 != 3 && movedPreview[it] != 0.toByte() })
        assertTrue("The moved image must remain visible", movedFinal.indices.any { it % 4 != 3 && movedFinal[it] != 0.toByte() })

        compose.runOnIdle { store.seek(0) }
        compose.waitUntil(10000) { store.playhead == 0 && store.detail?.position?.get(2) == 0f }
        assertTrue("Scrubbing back must restore the original preview", difference(initialPreview, capture(preview = true)) < 1)
        assertTrue("Scrubbing back must restore the original final frame", difference(initialFinal, capture()) < 1)
        verifyEncodedParentDepth()
    }

    private fun verifyEncodedParentDepth() {
        val context = InstrumentationRegistry.getInstrumentation().targetContext
        val folder = File(checkNotNull(context.getExternalFilesDir(null)), "camera-3d-activation/animated-parent-depth")
        assertTrue(folder.isDirectory || folder.mkdirs())
        val movie = File(folder, "parent-depth.mp4")
        val frameCount = 18
        val engine = store.engineForStress
        val progress = ExportProgress()
        val buffer = ByteBuffer.allocateDirect(128).order(ByteOrder.nativeOrder())
        assertTrue(engine.setWorkArea(0, frameCount.toLong()))
        engine.setExportWorkAreaOnly(true)
        try {
            assertEquals(0, engine.startExport(movie.absolutePath, 180, 30.0, 0, 4))
            compose.waitUntil(120000) {
                engine.exportProgress(buffer) && run { progress.readFrom(buffer); progress.finished }
            }
            assertEquals(progress.message, 0, progress.result)
            assertEquals(frameCount, progress.framesDone)
            assertFalse(progress.frameFallback)
            assertTrue(movie.length() > 1000)
        } finally {
            if (!progress.finished) engine.cancelExport()
            engine.setExportWorkAreaOnly(false)
        }

        val decoder = MediaMetadataRetriever()
        try {
            decoder.setDataSource(movie.absolutePath)
            val initial = decodeColorBars(decoder, 0)
            val moved = decodeColorBars(decoder, 500_000)
            assertTrue("The encoded image must change as Z animates", difference(initial, moved) > 5)
        } finally {
            decoder.release()
        }
    }

    private fun decodeColorBars(decoder: MediaMetadataRetriever, timeUs: Long): ByteArray {
        val frame = checkNotNull(decoder.getFrameAtTime(timeUs, MediaMetadataRetriever.OPTION_CLOSEST))
        try {
            assertEquals(320, frame.width)
            assertEquals(180, frame.height)
            val pixels = IntArray(frame.width * frame.height)
            frame.getPixels(pixels, 0, frame.width, 0, 0, frame.width, frame.height)
            var colored = 0
            val rgba = ByteArray(pixels.size * 4)
            pixels.forEachIndexed { index, pixel ->
                val red = Color.red(pixel)
                val green = Color.green(pixel)
                val blue = Color.blue(pixel)
                if (maxOf(red, green, blue) - minOf(red, green, blue) > 48) colored++
                rgba[index * 4] = red.toByte()
                rgba[index * 4 + 1] = green.toByte()
                rgba[index * 4 + 2] = blue.toByte()
            }
            assertTrue("The PNG's color bars must be visible at $timeUs microseconds", colored > pixels.size / 4)
            return rgba
        } finally {
            frame.recycle()
        }
    }

    private fun capture(preview: Boolean = false): ByteArray {
        val pixels = ByteBuffer.allocateDirect(320 * 180 * 4)
        val dims = IntArray(2)
        val engine = store.engineForStress
        val bytes = if (preview) engine.capturePreviewFrame(320, pixels, dims) else engine.captureFrame(320, pixels, dims)
        assertEquals(320 * 180 * 4, bytes)
        return ByteArray(pixels.capacity()).also { pixels.rewind(); pixels.get(it) }
    }

    private fun difference(a: ByteArray, b: ByteArray): Double = a.indices
        .filter { it % 4 != 3 }.sumOf { kotlin.math.abs((a[it].toInt() and 255) - (b[it].toInt() and 255)).toDouble() } / (320 * 180 * 3)

    private fun saveCapture(name: String, pixels: ByteArray) {
        val context = InstrumentationRegistry.getInstrumentation().targetContext
        val folder = File(context.getExternalFilesDir(null), "camera-3d-activation").apply { mkdirs() }
        val bitmap = Bitmap.createBitmap(320, 180, Bitmap.Config.ARGB_8888)
        try {
            val colors = IntArray(320 * 180) { index ->
                val i = index * 4
                Color.argb(pixels[i + 3].toInt() and 255, pixels[i].toInt() and 255,
                    pixels[i + 1].toInt() and 255, pixels[i + 2].toInt() and 255)
            }
            bitmap.setPixels(colors, 0, 320, 0, 0, 320, 180)
            File(folder, name).outputStream().use { assertTrue(bitmap.compress(Bitmap.CompressFormat.PNG, 100, it)) }
        } finally { bitmap.recycle() }
    }

    private fun launch(title: String, tab: TransformTab, openKeypad: (KeypadRequest) -> Unit = {}) {
        val context = InstrumentationRegistry.getInstrumentation().targetContext
        check(context.packageName.endsWith(".uitest"))
        var ready = false
        compose.setContent {
            store = viewModel(factory = ViewModelProvider.AndroidViewModelFactory.getInstance(context.applicationContext as Application))
            ready = true
            val env = remember(store) { PanelEnv(store, {}, {}, {}, openKeypad, {}, { null }) }
            val ui = remember { EditorUi() }
            AureaTheme {
                Column {
                    PreviewStage(store, ui, Modifier.fillMaxWidth().height(220.dp))
                    Box(Modifier.fillMaxWidth().height(360.dp)) {
                        TransformPanel(env, tab, onTab = {})
                    }
                }
            }
        }
        compose.waitUntil(30000) { ready && store.engineReady }
        compose.runOnIdle { store.newProject(320, 180, 30f, title) }
        compose.waitUntil(15000) { store.project.title == title }
    }

    private fun importFixture(video: Boolean): Long {
        val instrumentation = InstrumentationRegistry.getInstrumentation()
        val context = instrumentation.targetContext
        val fixture = File(context.filesDir, if (video) "camera-activation.mp4" else "camera-activation.png")
        val assets = if (video) instrumentation.context.assets else context.assets
        assets.open(if (video) "motion-fixture.mp4" else "review-bars.png").use { input ->
            fixture.outputStream().use { input.copyTo(it) }
        }
        compose.runOnIdle { if (video) store.importVideo(Uri.fromFile(fixture)) else store.importImage(Uri.fromFile(fixture)) }
        compose.waitUntil(20000) { store.layers.any { it.kind == if (video) 1 else 2 } }
        return store.layers.first { it.kind == if (video) 1 else 2 }.id
    }

    private fun checkActivation(video: Boolean) {
        val context = InstrumentationRegistry.getInstrumentation().targetContext
        launch("Camera 3D activation ${if (video) "video" else "image"}", TransformTab.Girar)
        val media = importFixture(video)
        compose.runOnIdle { store.seek(0); store.addNull(true) }
        compose.waitUntil(10000) { store.layers.any { it.kind == 6 } }
        val nullId = store.layers.first { it.kind == 6 }.id
        compose.runOnIdle { store.addCamera() }
        compose.waitUntil(10000) { store.layers.any { it.kind == 8 } }
        val camera = store.layers.first { it.kind == 8 }.id
        compose.runOnIdle { store.setParent(camera, nullId); store.select(media) }
        compose.waitUntil(10000) { store.detail?.id == media }
        assertEquals(0, store.detail!!.flags and PodLayout.FLAG_THREE_D)
        assertTrue(store.detail!!.rotation.all { it == 0f })
        assertEquals(0f, store.detail!!.position[2], 0f)
        val rest = capture()
        compose.runOnIdle { store.setTransform(7, 25f, nullId) }
        val bypass = capture()
        assertTrue("2D media must remain independent of the scene camera", difference(rest, bypass) < 1)
        compose.onNodeWithTag("transform.enable3d").assertIsDisplayed().performClick()
        compose.waitUntil(10000) { store.detail!!.flags and PodLayout.FLAG_THREE_D != 0 }
        assertTrue(store.detail!!.rotation.all { it == 0f })
        assertEquals(0f, store.detail!!.position[2], 0f)
        val orbit = capture()
        assertTrue("Zero-tilt 3D media must follow the null-driven camera", difference(bypass, orbit) > 5)
        compose.onNodeWithTag("transform.enable3d").assertDoesNotExist()
        compose.runOnIdle { store.undo() }
        compose.waitUntil(10000) { store.detail!!.flags and PodLayout.FLAG_THREE_D == 0 }
        assertTrue(difference(bypass, capture()) < 1)
        compose.onNodeWithTag("transform.enable3d").assertIsDisplayed()
        compose.runOnIdle { store.redo() }
        compose.waitUntil(10000) { store.detail!!.flags and PodLayout.FLAG_THREE_D != 0 }
        assertTrue(difference(orbit, capture()) < 1)
        val path = File(context.filesDir, "camera-activation-${if (video) "video" else "image"}.aurea")
        compose.runOnIdle {
            assertEquals(0, store.engineForStress.saveProject(path.absolutePath))
            assertEquals(0, store.engineForStress.loadProject(path.absolutePath))
            store.select(media)
        }
        compose.waitUntil(10000) { store.detail?.id == media && store.detail!!.flags and PodLayout.FLAG_THREE_D != 0 }
        assertTrue(difference(orbit, capture()) < 1)
        val prefix = if (video) "video" else "image"
        saveCapture("${prefix}-2d.png", bypass)
        saveCapture("${prefix}-3d.png", orbit)
    }
}
