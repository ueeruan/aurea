package com.aurea.aurea.editor

import android.app.Application
import android.graphics.Bitmap
import androidx.compose.ui.test.assertIsDisplayed
import androidx.compose.ui.test.hasTestTag
import androidx.compose.ui.test.performScrollToNode
import androidx.compose.ui.test.junit4.createComposeRule
import androidx.compose.ui.test.onAllNodesWithTag
import androidx.compose.ui.test.onNodeWithTag
import androidx.compose.ui.test.performClick
import androidx.lifecycle.ViewModelProvider
import androidx.lifecycle.viewmodel.compose.viewModel
import androidx.test.platform.app.InstrumentationRegistry
import com.aurea.aurea.state.EditorStore
import com.aurea.aurea.state.UI_MODE_COMPOSITION
import com.aurea.aurea.state.UI_MODE_EDIT
import com.aurea.aurea.ui.theme.AureaTheme
import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertTrue
import org.junit.Before
import org.junit.Rule
import org.junit.Test
import java.io.File
import java.nio.ByteBuffer
import java.nio.ByteOrder

/** As interfaces do projeto: a Edição (faixas e ferramentas por camada) e os grupos abertos na Composição. */
class EditModeUiTest {
    @get:Rule val compose = createComposeRule()
    private lateinit var store: EditorStore
    private val instrumentation get() = InstrumentationRegistry.getInstrumentation()
    private val context get() = instrumentation.targetContext

    @Before fun configureOrientation() { configureMobileWorkspaceOrientation(compose) }

    private fun capture(name: String) {
        compose.waitForIdle()
        Thread.sleep(650)
        instrumentation.waitForIdleSync()
        val bitmap = checkNotNull(instrumentation.uiAutomation.takeScreenshot())
        assertMobileWorkspaceScreenshotOrientation(bitmap, name)
        File(context.filesDir, "ui-$name.png").outputStream().use { assertTrue(bitmap.compress(Bitmap.CompressFormat.PNG, 100, it)) }
        bitmap.recycle()
    }

    /** Uma imagem sólida de 64 × 36 direto no motor (o seletor do sistema não entra no teste). */
    private fun importSolid(name: String, r: Int, g: Int, b: Int): Long {
        val w = 64; val h = 36
        val buf = ByteBuffer.allocateDirect(w * h * 4).order(ByteOrder.nativeOrder())
        repeat(w * h) { buf.put(r.toByte()); buf.put(g.toByte()); buf.put(b.toByte()); buf.put(255.toByte()) }
        buf.rewind()
        return store.engineForStress.importImage(buf, w, h, name, "test://$name")
    }

    @Test fun expandedGroupChildUsesInspectorAndKeepsOuterComposition() {
        compose.setContent {
            store = viewModel(factory = ViewModelProvider.AndroidViewModelFactory.getInstance(context.applicationContext as Application))
            AureaTheme { EditorScreen(store) }
        }
        compose.waitUntil(30000) { ::store.isInitialized && store.engineReady }
        compose.runOnIdle { store.newProject(720, 1280, 30.0, "Inline inspector", null, UI_MODE_COMPOSITION) }
        compose.waitUntil(15000) { store.project.title == "Inline inspector" && !store.projectOperationBusy }
        var group = 0L
        compose.runOnIdle {
            val image = importSolid("Child", 120, 180, 90)
            assertTrue(image > 0)
            group = store.engineForStress.precompose(longArrayOf(image))
            assertTrue(group > 0)
        }
        compose.waitUntil(10000) { store.layers.size == 1 && store.layers.first().id == group }
        compose.runOnIdle { store.toggleInlineGroup(group) }
        compose.waitUntil(10000) { store.groupInnerRows[group]?.size == 1 }
        var child = 0L
        compose.runOnIdle {
            child = store.groupInnerRows.getValue(group).first().row.id
            store.selectGroupInner(group, child)
        }
        compose.waitUntil(10000) { store.primary == child && store.detail?.id == child }
        compose.onNodeWithTag("layer.panel").assertIsDisplayed()
        compose.onNodeWithTag("layer.panel.moveTransform").performClick()
        compose.runOnIdle { store.setTransform(0, 123f) }
        compose.waitUntil(10000) { store.detail?.position?.firstOrNull() == 123f }
        compose.runOnIdle {
            assertEquals(0, store.engineForStress.precompDepth())
            assertEquals(group to child, store.groupInnerSelection)
            store.duplicateLayers()
        }
        compose.waitUntil(10000) { store.groupInnerRows[group]?.size == 2 && store.primary != child }
        compose.runOnIdle {
            assertEquals(1, store.layers.size)
            assertEquals(0, store.engineForStress.precompDepth())
        }
        capture("inline-group-inspector")
        compose.runOnIdle {
            store.copyLayersWithStyle()
            store.pasteLayers()
        }
        compose.waitUntil(10000) { store.groupInnerRows[group]?.size == 3 }
        compose.runOnIdle {
            assertEquals(1, store.layers.size)
            assertEquals(0, store.engineForStress.precompDepth())
            store.deleteLayers()
        }
        compose.waitUntil(10000) { store.groupInnerRows[group]?.size == 2 }
        compose.runOnIdle { store.selectGroupInner(group, store.groupInnerRows.getValue(group).first { it.row.id != child }.row.id) }
        compose.runOnIdle { store.deleteLayers() }
        compose.waitUntil(10000) { store.groupInnerRows[group]?.size == 1 }
        compose.runOnIdle {
            assertEquals(group, store.layers.single().id)
            assertEquals(0, store.engineForStress.precompDepth())
        }
    }

    @Test fun expandedNestedGroupOpensTheSelectedCompositionAndReturnsThroughBothLevels() {
        compose.setContent {
            store = viewModel(factory = ViewModelProvider.AndroidViewModelFactory.getInstance(context.applicationContext as Application))
            AureaTheme { EditorScreen(store) }
        }
        compose.waitUntil(30000) { ::store.isInitialized && store.engineReady }
        compose.runOnIdle { store.newProject(720, 1280, 30.0, "Nested inline navigation", null, UI_MODE_COMPOSITION) }
        compose.waitUntil(15000) { store.project.title == "Nested inline navigation" && !store.projectOperationBusy }
        var outer = 0L
        compose.runOnIdle {
            val image = importSolid("Nested child", 90, 140, 200)
            val nested = store.engineForStress.precompose(longArrayOf(image))
            assertTrue(nested > 0)
            outer = store.engineForStress.precompose(longArrayOf(nested))
            assertTrue(outer > 0)
        }
        compose.waitUntil(10000) { store.layers.singleOrNull()?.id == outer }
        compose.runOnIdle { store.toggleInlineGroup(outer) }
        compose.waitUntil(10000) { store.groupInnerRows[outer]?.size == 1 }
        compose.runOnIdle {
            val nested = store.groupInnerRows.getValue(outer).single().row
            store.selectGroupInner(outer, nested.id)
            store.openPrecomp(nested.id)
        }
        compose.waitUntil(10000) { store.engineForStress.precompDepth() == 2 && store.layers.singleOrNull()?.kind == 2 }
        compose.runOnIdle { store.closePrecomp() }
        compose.waitUntil(10000) { store.engineForStress.precompDepth() == 1 && store.layers.singleOrNull()?.kind == 12 }
        compose.runOnIdle { store.closePrecomp() }
        compose.waitUntil(10000) { store.engineForStress.precompDepth() == 0 && store.layers.singleOrNull()?.id == outer }
    }

    @Test fun newEditProjectShowsTheToolsOfTheChosenLayerAndGoesBackToComposition() {
        compose.setContent {
            store = viewModel(factory = ViewModelProvider.AndroidViewModelFactory.getInstance(context.applicationContext as Application))
            AureaTheme { EditorScreen(store) }
        }
        compose.waitUntil(30000) { ::store.isInitialized && store.engineReady }
        compose.runOnIdle { store.newProject(720, 1280, 30.0, "AUREA · Edição", null, UI_MODE_EDIT) }
        compose.waitUntil(15000) { store.project.title == "AUREA · Edição" && !store.projectOperationBusy }
        compose.onNodeWithTag("studio.timeline").assertIsDisplayed()
        compose.runOnIdle { assertTrue(importSolid("A", 220, 60, 60) >= 0) }
        compose.waitUntil(10000) { store.layers.size == 1 }
        compose.runOnIdle {
            assertFalse(store.editMode)
            store.select(store.layers.single().id)
        }
        for (tool in listOf("filters", "adjust", "transitions")) {
            compose.onNodeWithTag("studio.footer").performScrollToNode(hasTestTag("studio.tool.$tool"))
            compose.onNodeWithTag("studio.tool.$tool").assertIsDisplayed()
        }
        compose.onNodeWithTag("studio.footer").performScrollToNode(hasTestTag("studio.tool.filters"))
        compose.onNodeWithTag("studio.tool.filters").performClick()
        compose.waitUntil(8000) { compose.onAllNodesWithTag("grade.filters").fetchSemanticsNodes().isNotEmpty() }
        capture("edit-filters")
        compose.runOnIdle { store.setUiMode(UI_MODE_COMPOSITION) }
        compose.waitUntil(8000) { compose.onAllNodesWithTag("studio.timeline").fetchSemanticsNodes().isEmpty() }
    }
}
