package com.aurea.aurea.editor

import android.app.Application
import android.graphics.Bitmap
import androidx.compose.ui.geometry.Offset
import androidx.compose.ui.test.assertIsDisplayed
import androidx.compose.ui.test.assertIsNotEnabled
import androidx.compose.ui.test.junit4.createComposeRule
import androidx.compose.ui.test.onAllNodesWithTag
import androidx.compose.ui.test.onNodeWithTag
import androidx.compose.ui.test.performClick
import androidx.compose.ui.test.performScrollTo
import androidx.compose.ui.test.performTouchInput
import androidx.compose.ui.test.swipe
import androidx.lifecycle.ViewModelProvider
import androidx.lifecycle.viewmodel.compose.viewModel
import androidx.test.platform.app.InstrumentationRegistry
import com.aurea.aurea.state.EditorStore
import com.aurea.aurea.state.UI_MODE_COMPOSITION
import com.aurea.aurea.ui.theme.AureaTheme
import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertTrue
import org.junit.Before
import org.junit.Rule
import org.junit.Test
import java.io.File

/** Exercise the mobile scene through the editor's normal entry point. */
class SceneWorkspaceUiTest {
    @get:Rule val compose = createComposeRule()
    private lateinit var store: EditorStore

    @Before fun configureOrientation() { configureMobileWorkspaceOrientation(compose) }

    private fun capture(name: String) {
        val instrumentation = InstrumentationRegistry.getInstrumentation()
        compose.waitForIdle()
        Thread.sleep(650)
        instrumentation.waitForIdleSync()
        val bitmap = checkNotNull(instrumentation.uiAutomation.takeScreenshot())
        assertMobileWorkspaceScreenshotOrientation(bitmap, name)
        File(instrumentation.targetContext.filesDir, "ui-$name.png").outputStream().use {
            assertTrue(bitmap.compress(Bitmap.CompressFormat.PNG, 100, it))
        }
        bitmap.recycle()
    }

    @Test fun compactScenePanClampsAtBoundsAndKeepsPlayheadCentered() {
        val context = InstrumentationRegistry.getInstrumentation().targetContext
        assertTrue(context.packageName.endsWith(".uitest"))
        compose.setContent {
            store = viewModel(factory = ViewModelProvider.AndroidViewModelFactory.getInstance(context.applicationContext as Application))
            AureaTheme { EditorScreen(store) }
        }
        compose.waitUntil(30000) { ::store.isInitialized && store.engineReady }
        compose.runOnIdle { store.newProject(320, 240, 30.0, "Compact scene navigation", null, UI_MODE_COMPOSITION) }
        compose.waitUntil(15000) { store.project.title == "Compact scene navigation" && !store.projectOperationBusy }
        compose.runOnIdle { store.setCompositionDuration(300); store.addNull(true); store.seek(0); store.enterSceneEditor() }
        compose.waitUntil(10000) {
            store.sceneEditor && store.project.durationFrames == 300 && store.layers.singleOrNull()?.endFrame == 300 &&
                compose.onAllNodesWithTag("scene.playhead").fetchSemanticsNodes().isNotEmpty()
        }
        val head = compose.onNodeWithTag("scene.playhead").fetchSemanticsNode().boundsInRoot
        val dock = compose.onNodeWithTag("scene.dock").fetchSemanticsNode().boundsInRoot
        assertEquals(dock.center.x, head.center.x, 2f)
        val density = context.resources.displayMetrics.density
        compose.onNodeWithTag("scene.timeline").performTouchInput {
            val x = width * .85f
            val y = 10f * density
            swipe(Offset(x, y), Offset(x - 72f * density, y), 300)
        }
        compose.waitUntil(5000) { store.playhead == 30 }
        assertEquals(head, compose.onNodeWithTag("scene.playhead").fetchSemanticsNode().boundsInRoot)
        repeat(12) {
            compose.onNodeWithTag("scene.timeline").performTouchInput {
                val y = 10f * density
                swipe(Offset(width * .85f, y), Offset(width * .15f, y), 200)
            }
        }
        compose.waitUntil(5000) { store.playhead == 299 }
        assertEquals(head, compose.onNodeWithTag("scene.playhead").fetchSemanticsNode().boundsInRoot)
        repeat(12) {
            compose.onNodeWithTag("scene.timeline").performTouchInput {
                val y = 10f * density
                swipe(Offset(width * .15f, y), Offset(width * .85f, y), 200)
            }
        }
        compose.waitUntil(5000) { store.playhead == 0 }
        assertEquals(head, compose.onNodeWithTag("scene.playhead").fetchSemanticsNode().boundsInRoot)
        compose.runOnIdle { assertEquals(1, store.layers.size) }
    }

    @Test fun hierarchySelectsRealLayersAndTransformPanelsKeepTheSceneContext() {
        val context = InstrumentationRegistry.getInstrumentation().targetContext
        assertTrue(context.packageName.endsWith(".uitest"))
        compose.setContent {
            store = viewModel(factory = ViewModelProvider.AndroidViewModelFactory.getInstance(context.applicationContext as Application))
            AureaTheme { EditorScreen(store) }
        }
        compose.waitUntil(30000) { ::store.isInitialized && store.engineReady }
        compose.runOnIdle {
            store.newProject(320, 240, 30.0, "Mobile scene workspace", null, UI_MODE_COMPOSITION)
        }
        compose.waitUntil(15000) { store.project.title == "Mobile scene workspace" && !store.projectOperationBusy }
        compose.runOnIdle { store.addNull(true) }
        compose.waitUntil(10000) { store.layers.size == 1 && store.detail != null }
        val first = store.layers.single().id
        compose.runOnIdle { store.addNull(true) }
        compose.waitUntil(10000) { store.layers.size == 2 && store.primary != first }
        compose.runOnIdle { store.enterSceneEditor() }
        compose.waitUntil(10000) {
            store.sceneEditor && compose.onAllNodesWithTag("scene.hierarchy").fetchSemanticsNodes().isNotEmpty()
        }
        compose.onNodeWithTag("scene.header.title").assertIsDisplayed()
        compose.onNodeWithTag("scene.transport.play").assertIsDisplayed()
        compose.onNodeWithTag("scene.viewport.camera").assertIsDisplayed().performClick()
        compose.waitUntil(5000) { store.sceneCameraView }
        compose.onNodeWithTag("scene.viewport.views").assertIsDisplayed().performClick()
        compose.onNodeWithTag("scene.viewport.frame").assertIsDisplayed().performClick()
        compose.waitUntil(5000) { !store.sceneCameraView }
        // Com objeto escolhido o painel é o dele; solto, o painel oferece o que adicionar.
        compose.onNodeWithTag("scene.add").assertDoesNotExist()
        compose.onNodeWithTag("scene.dock.back").assertIsDisplayed().performClick()
        compose.waitUntil(5000) { store.primary == null }
        compose.onNodeWithTag("scene.add").assertIsDisplayed().performClick()
        compose.onNodeWithTag("scene.add.panel").assertIsDisplayed()
        compose.onNodeWithTag("scene.add.close").performClick()
        compose.onNodeWithTag("scene.add.panel").assertDoesNotExist()
        compose.runOnIdle { assertEquals(2, store.layers.size) }
        compose.onNodeWithTag("scene.hierarchy.panel").assertDoesNotExist()
        compose.onNodeWithTag("scene.hierarchy").performClick()
        compose.onNodeWithTag("scene.hierarchy.panel").assertIsDisplayed()
        capture("scene-hierarchy-open")
        compose.onNodeWithTag("scene.hierarchy.row.$first").performScrollTo().assertIsDisplayed().performClick()
        compose.waitUntil(5000) { store.primary == first && store.detail?.id == first }
        val visible = store.layers.first { it.id == first }.visible
        compose.onNodeWithTag("scene.hierarchy.visible.$first").performScrollTo().assertIsDisplayed().performClick()
        compose.waitUntil(5000) { store.layers.first { it.id == first }.visible != visible }
        compose.onNodeWithTag("scene.hierarchy.visible.$first").performScrollTo().assertIsDisplayed().performClick()
        compose.waitUntil(5000) { store.layers.first { it.id == first }.visible == visible }
        compose.onNodeWithTag("scene.hierarchy").performClick()
        compose.onNodeWithTag("scene.hierarchy.panel").assertDoesNotExist()
        compose.onNodeWithTag("scene.tool.move").performClick()
        compose.onNodeWithTag("scene.transform.panel").assertIsDisplayed()
        compose.runOnIdle { assertEquals(first, checkNotNull(store.primary)) }
        compose.onNodeWithTag("scene.dock.back").performClick()
        compose.onNodeWithTag("scene.transform.panel").assertDoesNotExist()
        compose.onNodeWithTag("scene.timeline.expand").performClick()
        compose.onNodeWithTag("scene.timeline").assertIsDisplayed()
        compose.runOnIdle {
            assertTrue(store.sceneEditor)
            assertEquals(2, store.layers.size)
            assertEquals(0, store.engineForStress.precompDepth())
        }
        var cube = 0L
        compose.runOnIdle { cube = store.addShape3D(0); assertTrue(cube > 0) }
        compose.waitUntil(10000) { store.primary == cube && store.detail?.id == cube && store.shape3d != null }
        compose.runOnIdle {
            store.select(cube, openOptions = false)
            sceneFrameAll(store)
        }
        compose.onNodeWithTag("scene.timeline.expand").performClick()
        compose.onNodeWithTag("scene.tool.move").assertIsDisplayed()
        capture("scene-mobile")
    }

    @Test fun cameraSculptStaysInSceneAndShowsTheBakedRouteWhileNavigating() {
        val context = InstrumentationRegistry.getInstrumentation().targetContext
        assertTrue(context.packageName.endsWith(".uitest"))
        compose.setContent {
            store = viewModel(factory = ViewModelProvider.AndroidViewModelFactory.getInstance(context.applicationContext as Application))
            AureaTheme { EditorScreen(store) }
        }
        compose.waitUntil(30000) { ::store.isInitialized && store.engineReady }
        compose.runOnIdle { store.newProject(320, 240, 30.0, "Scene camera sculpt", null, UI_MODE_COMPOSITION) }
        compose.waitUntil(15000) { store.project.title == "Scene camera sculpt" && !store.projectOperationBusy }
        var cube = 0L
        compose.runOnIdle { cube = store.addShape3D(0) }
        compose.waitUntil(10000) { cube > 0 && store.primary == cube }
        compose.runOnIdle { store.addCamera() }
        compose.waitUntil(10000) { store.layers.size == 2 && store.primary != null && store.primary != cube }
        val camera = checkNotNull(store.primary)
        compose.runOnIdle {
            assertFalse("Camera sculpt belongs to the 3D workspace", store.sculptOpen(camera))
            store.enterSceneEditor()
        }

        compose.onNodeWithTag("scene.viewport.camera").performClick()
        compose.waitUntil(5000) { store.sceneCameraView }
        compose.onNodeWithTag("scene.camera.sculpt").performClick()
        compose.waitUntil(5000) { store.sculpt?.spatialCamera == true && !store.sceneCameraView }
        compose.onNodeWithTag("scene.viewport.camera").assertIsNotEnabled()
        compose.runOnIdle { store.sculptSetSeconds(1f) }
        compose.onNodeWithTag("sculpt.gravar").performScrollTo().performClick()
        compose.waitUntil(5000) { store.sculpt?.phase == EditorStore.SculptPhase.Ready }

        val stage = compose.onNodeWithTag("editor.stage")
        val before = compose.runOnIdle { checkNotNull(store.querySceneView()) }
        stage.performTouchInput {
            val first = Offset(width * .32f, height * .55f)
            val second = Offset(width * .62f, height * .55f)
            val pan = Offset(width * .04f, height * .05f)
            down(0, first)
            down(1, second)
            updatePointerTo(0, first + pan)
            updatePointerTo(1, second + pan)
            move()
            up(1)
            up(0)
        }
        compose.runOnIdle {
            val view = checkNotNull(store.querySceneView())
            assertFalse(before.copyOfRange(4, 7).contentEquals(view.copyOfRange(4, 7)))
            assertEquals(EditorStore.SculptPhase.Ready, store.sculpt?.phase)
            assertFalse(store.sceneCameraView)
        }

        stage.performTouchInput {
            swipe(Offset(width * .37f, height * .58f), Offset(width * .72f, height * .39f), 650)
        }
        try {
            compose.waitUntil(10000) {
                store.sculpt?.phase == EditorStore.SculptPhase.Review && !store.playing && store.keyframes[camera].orEmpty().isNotEmpty()
            }
        } catch (error: Throwable) {
            val state = compose.runOnIdle {
                val s = store.sculpt
                "phase=${s?.phase}, elapsed=${s?.elapsed}, samples=${s?.samples?.size}, keys=${store.keyframes[camera].orEmpty().size}"
            }
            throw AssertionError("Camera Sculpt did not finish the stroke ($state)", error)
        }
        val route = compose.runOnIdle {
            val sculpt = checkNotNull(store.sculpt)
            val written = store.projectCameraSculpt(sculpt)
            assertTrue("Camera and path should both be projected", written >= 9)
            assertTrue(sculpt.cameraOverlay[1].isFinite() && sculpt.cameraOverlay[2].isFinite())
            val first = Offset(sculpt.cameraOverlay[5], sculpt.cameraOverlay[6])
            val last = Offset(sculpt.cameraOverlay[written - 2], sculpt.cameraOverlay[written - 1])
            assertTrue("The stroke should move the camera along the baked path", (last - first).getDistance() > 3f)
            sculpt.cameraOverlay.copyOfRange(5, written)
        }
        val yaw = store.sceneYaw
        stage.performTouchInput {
            swipe(Offset(width * .40f, height * .62f), Offset(width * .64f, height * .64f), 320)
        }
        compose.waitUntil(5000) { store.sceneYaw != yaw }
        compose.runOnIdle {
            val sculpt = checkNotNull(store.sculpt)
            val written = store.projectCameraSculpt(sculpt)
            assertTrue(written >= 9)
            assertFalse("The same baked path must reproject with the view", route.contentEquals(sculpt.cameraOverlay.copyOfRange(5, written)))
            assertFalse(store.sceneCameraView)
        }
        capture("scene-camera-sculpt")

        compose.onNodeWithTag("scene.header.more").assertIsDisplayed().performClick()
        compose.onNodeWithTag("scene.delete").assertIsDisplayed().performClick()
        compose.waitUntil(5000) { store.layers.none { it.id == camera } && store.layers.any { it.id == cube } }
    }
}
