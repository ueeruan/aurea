package com.aurea.aurea.editor

import android.content.Intent
import android.graphics.Bitmap
import android.graphics.BitmapFactory
import android.graphics.Color
import android.net.Uri
import android.os.Process
import androidx.compose.ui.test.assertIsDisplayed
import androidx.compose.ui.test.junit4.createEmptyComposeRule
import androidx.compose.ui.test.onNodeWithTag
import androidx.lifecycle.Lifecycle
import androidx.test.core.app.ActivityScenario
import androidx.test.platform.app.InstrumentationRegistry
import com.aurea.aurea.AureaApplication
import com.aurea.aurea.MainActivity
import com.aurea.aurea.engine.PerfStats
import com.aurea.aurea.engine.PodLayout
import com.aurea.aurea.state.EditorStore
import com.aurea.aurea.state.Screen
import com.aurea.aurea.ui.theme.LayerType
import org.json.JSONObject
import org.junit.Assert.assertEquals
import org.junit.Assert.assertNotEquals
import org.junit.Assert.assertTrue
import org.junit.Rule
import org.junit.Test
import java.io.File
import java.nio.ByteBuffer
import java.nio.ByteOrder
import kotlin.math.abs

/** Run the save and reopen methods in separate instrumentation invocations. */
class ModelReopenDeviceTest {
    @get:Rule val compose = createEmptyComposeRule()
    private val instrumentation get() = InstrumentationRegistry.getInstrumentation()
    private val context get() = instrumentation.targetContext
    private val folder get() = File(context.filesDir, "model-reopen-test").apply { mkdirs() }
    private val savedFixture get() = File(folder, "fixture.json")
    private val blankPicture get() = File(folder, "empty.png")

    private fun withEditor(action: (ActivityScenario<MainActivity>, EditorStore) -> Unit) {
        check(context.packageName.endsWith(".uitest"))
        val intent = Intent(context, MainActivity::class.java).putExtra("aureaDemo", "model-reopen-test")
        ActivityScenario.launch<MainActivity>(intent).use { activity ->
            lateinit var store: EditorStore
            activity.onActivity { store = (it.application as AureaApplication).editorStore() }
            compose.waitUntil(45_000) { store.engineReady }
            action(activity, store)
        }
    }

    @Test fun saveOnBackgroundWithVisibleModel() = withEditor { activity, store ->
        savedFixture.delete()
        val title = "Model reopen ${System.currentTimeMillis()}"
        compose.runOnIdle { store.newProject(320, 240, 30f, title) }
        compose.waitUntil(15_000) { store.project.title == title && store.screen == Screen.Editor && !store.projectOperationBusy }
        val project = File(requireNotNull(store.project.path))
        val emptyProject = project.readBytes()
        val savedFrame = 42
        compose.runOnIdle {
            store.addNull(threeD = false)
            store.clearSelection()
            assertTrue("The timeline must extend beyond the model start", store.navigationEnd > savedFrame)
            store.seek(savedFrame)
        }
        compose.waitUntil(10_000) { store.playhead == savedFrame }
        val blank = awaitFrame(store)
        try {
            writeFrame(blank, blankPicture)
            val source = File(folder, "reopen-model.gltf")
            instrumentation.context.assets.open("model-material-triangle.gltf").use { input ->
                source.outputStream().use { input.copyTo(it) }
            }
            compose.runOnIdle { store.importModel(Uri.fromFile(source)) }
            compose.waitUntil(25_000) { store.layers.any { it.kind == LayerType.Model3D.kind } && store.busyMessage == null }
            val model = store.layers.single { it.kind == LayerType.Model3D.kind }
            assertEquals("The model must begin after frame zero", savedFrame, model.startFrame)
            assertTrue(model.visible)
            compose.runOnIdle {
                store.setModelUnlitColors(model.id, true)
                store.clearSelection()
            }
            assertTrue("The app must own a durable copy of the imported fixture", source.delete())
            val pixels = assertVisibleModel(store, blank, "before-background", 100)

            // This drives MainActivity.onPause/onStop and the production save queue.
            activity.moveToState(Lifecycle.State.CREATED)
            val status = ByteBuffer.allocateDirect(PodLayout.STATUS_BYTES).order(ByteOrder.nativeOrder())
            compose.waitUntil(20_000) {
                store.engineForStress.readStatus(status) &&
                    status.getInt(PodLayout.ST_OFF_DIRTY) == 0 &&
                    !project.readBytes().contentEquals(emptyProject)
            }
            savedFixture.writeText(JSONObject().put("path", project.absolutePath).put("layer", model.id)
                .put("frame", savedFrame).put("pixels", pixels).put("processStart", Process.getStartElapsedRealtime()).toString())
        } finally { blank.recycle() }
    }

    @Test fun coldOpenKeepsModelAndVisiblePixels() = withEditor { _, store ->
        assertTrue("Run saveOnBackgroundWithVisibleModel first", savedFixture.isFile)
        val fixture = JSONObject(savedFixture.readText())
        assertNotEquals("Reopen must use a fresh app process", fixture.getLong("processStart"), Process.getStartElapsedRealtime())
        val path = fixture.getString("path")
        compose.runOnIdle { store.openProject(path) }
        compose.waitUntil(25_000) { store.project.path == path && store.screen == Screen.Editor && !store.projectOperationBusy }

        val frame = fixture.getInt("frame")
        val model = store.layers.single { it.kind == LayerType.Model3D.kind }
        assertEquals(fixture.getLong("layer"), model.id)
        assertEquals(frame, model.startFrame)
        assertTrue(model.visible)
        assertEquals("The model lives at the saved playhead. Reopen must not jump to frame zero.", frame, store.playhead)
        assertEquals("The reopened project reported missing assets", 0, store.engineForStress.loadNotice() ushr 16)

        val blank = requireNotNull(BitmapFactory.decodeFile(blankPicture.absolutePath))
        try { assertVisibleModel(store, blank, "after-reopen", fixture.getInt("pixels") * 3 / 4) }
        finally { blank.recycle() }
    }

    private fun awaitFrame(store: EditorStore): Bitmap {
        var frame: Bitmap? = null
        compose.waitUntil(10_000) {
            frame = store.captureBitmap(192, preview = true)
            frame != null
        }
        return requireNotNull(frame)
    }

    private fun assertVisibleModel(store: EditorStore, blank: Bitmap, label: String, minimumPixels: Int): Int {
        compose.onNodeWithTag("editor.stage").assertIsDisplayed()
        val buffer = ByteBuffer.allocateDirect(PerfStats.BYTES).order(ByteOrder.nativeOrder())
        var triangles = 0
        compose.runOnIdle { store.invalidatePreview() }
        compose.waitUntil(12_000) {
            if (store.engineForStress.readPerf(buffer)) triangles = PerfStats.read(buffer).triangles3D
            triangles > 0
        }
        val frame = awaitFrame(store)
        try {
            writeFrame(frame, File(folder, "$label.png"))
            assertEquals(blank.width, frame.width)
            assertEquals(blank.height, frame.height)
            var changed = 0
            for (y in 0 until frame.height) for (x in 0 until frame.width) {
                val a = frame.getPixel(x, y)
                val b = blank.getPixel(x, y)
                val delta = abs(Color.red(a) - Color.red(b)) + abs(Color.green(a) - Color.green(b)) + abs(Color.blue(a) - Color.blue(b))
                if (delta > 60) ++changed
            }
            assertTrue("$label: rendered triangles=$triangles, visible pixels=$changed, expected at least $minimumPixels", changed >= minimumPixels)
            return changed
        } finally { frame.recycle() }
    }

    private fun writeFrame(frame: Bitmap, path: File) {
        path.outputStream().use { assertTrue(frame.compress(Bitmap.CompressFormat.PNG, 100, it)) }
    }
}
