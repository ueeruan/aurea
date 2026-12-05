package com.aurea.aurea.editor

import android.app.Application
import android.graphics.Bitmap
import androidx.compose.ui.test.*
import androidx.compose.ui.test.junit4.createComposeRule
import androidx.lifecycle.ViewModelProvider
import androidx.lifecycle.viewmodel.compose.viewModel
import androidx.test.platform.app.InstrumentationRegistry
import com.aurea.aurea.R
import com.aurea.aurea.editor.panels.effectTypeId
import com.aurea.aurea.editor.panels.paramOf
import com.aurea.aurea.editor.panels.primaryKeys
import com.aurea.aurea.state.EditorStore
import com.aurea.aurea.ui.theme.AureaTheme
import org.junit.Assert.*
import org.junit.Rule
import org.junit.Test
import java.io.File
import java.nio.ByteBuffer

/** Captures the production editor layout; no replacement panels or preview overlays. */
class EditorUiCaptureTest {
    @get:Rule val compose = createComposeRule()
    private lateinit var store: EditorStore
    private val instrumentation get() = InstrumentationRegistry.getInstrumentation()
    private val context get() = instrumentation.targetContext
    private fun settle() {
        compose.waitForIdle()
        // UiAutomation captures SurfaceFlinger, which presents after Compose settles.
        Thread.sleep(650)
        instrumentation.waitForIdleSync()
    }
    private fun capture(name: String) {
        settle()
        val bitmap = checkNotNull(instrumentation.uiAutomation.takeScreenshot())
        File(context.filesDir, "ui-$name.png").outputStream().use { assertTrue(bitmap.compress(Bitmap.CompressFormat.PNG, 100, it)) }
        bitmap.recycle()
    }
    private fun seek(frame: Int) {
        compose.runOnIdle { store.seek(frame) }
        compose.waitUntil(15000) { store.detail?.localPlayhead == frame }
    }
    private fun back() {
        instrumentation.sendKeyDownUpSync(android.view.KeyEvent.KEYCODE_BACK)
        settle()
    }

    @Test fun cinematicDeepLightCreatesTheSceneAndOpensItsLightingControls() {
        assertTrue(context.packageName.endsWith(".uitest"))
        compose.setContent {
            store = viewModel(factory = ViewModelProvider.AndroidViewModelFactory.getInstance(context.applicationContext as Application))
            AureaTheme { EditorScreen(store) }
        }
        compose.waitUntil(30000) { ::store.isInitialized && store.engineReady }
        compose.runOnIdle { store.newProject(640, 360, 24f, "AUREA · Cena de luz") }
        compose.waitUntil(15000) { store.project.title == "AUREA · Cena de luz" && !store.projectOperationBusy }
        val video = File(context.filesDir, "deep-light-motion.mp4")
        instrumentation.context.assets.open("motion-fixture.mp4").use { input ->
            video.outputStream().use { input.copyTo(it) }
        }
        compose.runOnIdle { store.importVideo(android.net.Uri.fromFile(video)) }
        compose.waitUntil(20000) { store.layers.any { it.kind == 1 } }
        compose.runOnIdle { store.openAreaDeepLight(store.layers.first { it.kind == 1 }.id) }

        val background = compose.onNodeWithTag("deepLight.hideBackground")
        background.performScrollTo().assertIsOff()
        compose.onNodeWithTag("deepLight.mode.cinematic").performScrollTo().performClick()
        background.performScrollTo().assertIsOn()
        compose.onNodeWithTag("deepLight.mode.passes").performScrollTo().performClick()
        background.performScrollTo().assertIsOff()
        compose.onNodeWithTag("deepLight.mode.cinematic").performScrollTo().performClick()
        // The test clip consists of synthetic motion. Keep the plate for this flow.
        background.performScrollTo().assertIsOn().performClick()
        background.assertIsOff()
        capture("deep-light-cinematic-options")
        compose.onNodeWithTag("deepLight.start").performScrollTo().performClick()

        val light = effectTypeId("aurea.color.area_deep_light")
        val expected = setOf(light, effectTypeId("aurea.ai.fog_3d"), effectTypeId("aurea.ai.depth_field_reference"))
        compose.waitUntil(55000) {
            store.precompDepth == 1 && store.layers.size == 11 && store.effects.map { it.typeId }.toSet() == expected
        }
        val lightCard = "effects.settings.${com.aurea.aurea.effects.effectCardId(light)}"
        compose.onNodeWithTag(lightCard).assertIsDisplayed()
        val lightEffect = store.effects.single { it.typeId == light }.effectId
        compose.waitUntil(10000) { store.paramOf(lightEffect, 28) != null && store.paramOf(lightEffect, 33) != null }
        val inspector = compose.onNodeWithTag("effects.settings.body")
        for (index in listOf(28, 33)) {
            val control = requireNotNull(store.paramOf(lightEffect, index))
            if (!control.sectionOpen) {
                val section = "effects.section.$lightEffect.${control.section}"
                inspector.performScrollToNode(hasTestTag(section))
                compose.onNodeWithTag(section).performClick()
            }
            val row = "effects.param.$lightEffect.$index.0"
            inspector.performScrollToNode(hasTestTag(row))
            compose.onNodeWithTag(row).assertIsDisplayed()
        }
        capture("deep-light-cinematic-result")
    }

    @Test fun compactTimelineKeepsTheAddMenuAccessible() {
        assertTrue(context.packageName.endsWith(".uitest"))
        compose.setContent {
            store = viewModel(factory = ViewModelProvider.AndroidViewModelFactory.getInstance(context.applicationContext as Application))
            AureaTheme { EditorScreen(store) }
        }
        compose.waitUntil(30000) { ::store.isInitialized && store.engineReady }
        compose.runOnIdle { store.newProject(720, 720, 30f, "AUREA · Timeline") }
        compose.waitUntil(10000) { store.project.title == "AUREA · Timeline" }
        val video = File(context.filesDir, "timeline-reference.mp4")
        instrumentation.context.assets.open("motion-fixture.mp4").use { input -> video.outputStream().use { input.copyTo(it) } }
        compose.runOnIdle { store.importVideo(android.net.Uri.fromFile(video)) }
        compose.waitUntil(20000) { store.layers.any { it.kind == 1 } }
        compose.runOnIdle { store.clearSelection(); store.seek(0) }
        // A codec may need to fall back before its first frame is ready. Verify
        // the actual preview before capturing it, rather than saving a black frame.
        compose.waitUntil(20000) {
            val bounds = compose.onNodeWithTag("editor.stage").fetchSemanticsNode().boundsInRoot
            val bitmap = checkNotNull(instrumentation.uiAutomation.takeScreenshot())
            var colored = 0
            for (y in bounds.center.y.toInt()-80 until bounds.center.y.toInt()+80 step 8)
                for (x in bounds.center.x.toInt()-80 until bounds.center.x.toInt()+80 step 8) {
                    val p = bitmap.getPixel(x,y)
                    if (android.graphics.Color.red(p) + android.graphics.Color.green(p) + android.graphics.Color.blue(p) > 100) colored++
                }
            bitmap.recycle()
            colored > 200
        }
        compose.onNodeWithTag("timeline.add").assertDoesNotExist()
        compose.onNodeWithTag("editor.addBar").assertIsDisplayed()
        capture("timeline-reference")
        compose.onNodeWithTag("addBar.Media").performClick()
        compose.onNodeWithContentDescription(context.getString(R.string.editor_fechar_adicionar)).assertIsDisplayed()
        back()
        compose.onNodeWithTag("editor.addBar").assertIsDisplayed()
        compose.onNodeWithTag("timeline.add").assertDoesNotExist()
    }

    @Test fun octagonalPrismAndCloudOpenFromTheProduction3DTab() {
        assertTrue(context.packageName.endsWith(".uitest"))
        compose.setContent {
            store = viewModel(factory = ViewModelProvider.AndroidViewModelFactory.getInstance(context.applicationContext as Application))
            AureaTheme { EditorScreen(store) }
        }
        compose.waitUntil(30000) { ::store.isInitialized && store.engineReady }
        compose.runOnIdle { store.newProject(480, 480, 30f, "AUREA · Formas 3D") }
        compose.waitUntil(10000) { store.project.title == "AUREA · Formas 3D" }
        compose.onNodeWithTag("addBar.Model3D").performScrollTo().performClick()
        compose.onNodeWithTag("add.model3d.shapes").performClick()
        compose.onNodeWithTag("shape3d.add.13").performScrollTo().assertIsDisplayed().performClick()
        compose.waitUntil(10000) { store.shape3d?.kind == 13 && store.shape3d?.partCount == 3 }
        compose.runOnIdle { store.clearSelection() }
        compose.onNodeWithTag("addBar.Model3D").performScrollTo().performClick()
        compose.onNodeWithTag("add.objects.grid").performScrollToNode(hasTestTag("add.model3d.cloud"))
        val cloud = compose.onNodeWithTag("add.model3d.cloud").assertIsDisplayed()
        compose.onNodeWithTag("add.model3d.null").assertIsDisplayed()
        capture("cloud-3d-menu")
        cloud.performClick()
        compose.waitUntil(10000) { store.shape3d?.kind == com.aurea.aurea.state.Shape3DCatalog.CLOUD }
    }

    @Test fun tubularSpiralOpensAndEditsThroughThe3DTextPanel() {
        assertTrue(context.packageName.endsWith(".uitest"))
        compose.setContent {
            store = viewModel(factory = ViewModelProvider.AndroidViewModelFactory.getInstance(context.applicationContext as Application))
            AureaTheme { EditorScreen(store) }
        }
        compose.waitUntil(30000) { ::store.isInitialized && store.engineReady }
        val title = "AUREA · Espiral tubular"
        compose.runOnIdle { store.newProject(640, 360, 25f, title) }
        compose.waitUntil(15000) { store.project.title == title && !store.projectOperationBusy }
        compose.onNodeWithTag("addBar.Model3D").performScrollTo().performClick()
        compose.onNodeWithTag("add.objects.grid").performScrollToNode(hasTestTag("add.model3d.helicalText"))
        compose.onNodeWithTag("add.model3d.helicalText").performClick()
        compose.waitUntil(20000) { store.text3d?.let { it.helix && it.tubular } == true }
        compose.runOnIdle { store.closeTextEdit() }
        compose.onNodeWithTag("layer.panel.colorFill").performClick()
        compose.onNodeWithTag("panel3d.tab.shape").performClick()

        val switchState = SemanticsMatcher.keyIsDefined(androidx.compose.ui.semantics.SemanticsProperties.ToggleableState)
        val helix = compose.onNode(hasAnyAncestor(hasTestTag("text3d.helix")) and switchState, useUnmergedTree = true)
        val tube = compose.onNode(hasAnyAncestor(hasTestTag("text3d.tube")) and switchState, useUnmergedTree = true)
        helix.performScrollTo().assertIsOn()
        tube.performScrollTo().assertIsOn().performClick()
        compose.waitUntil(15000) { store.text3d?.let { it.helix && !it.tubular } == true }
        tube.performScrollTo().assertIsOff().performClick()
        compose.waitUntil(15000) { store.text3d?.let { it.helix && it.tubular } == true }
        helix.performScrollTo().assertIsOn()
        capture("text3d-helix-controls")

        val layer = requireNotNull(store.primary)
        val changed = requireNotNull(store.text3d).copy(helixTurns = 2.25f, helixPitch = -.75f)
        compose.runOnIdle { store.setText3D(changed) }
        val fields = FloatArray(com.aurea.aurea.state.Text3DInfo.FIELDS)
        val content = requireNotNull(store.engineForStress.queryText3d(layer, fields))
        val readback = com.aurea.aurea.state.Text3DInfo.of(content, fields, store.engineForStress.queryText3dFont(layer))
        assertEquals(changed.content, readback.content)
        assertTrue(readback.helix && readback.tubular)
        assertEquals(changed.helixTurns, readback.helixTurns, .001f)
        assertEquals(changed.helixPitch, readback.helixPitch, .001f)
        val image = ByteBuffer.allocateDirect(640 * 360 * 4)
        val size = IntArray(2)
        assertEquals(image.capacity(), store.engineForStress.captureFrame(640, image, size))
        assertArrayEquals(intArrayOf(640, 360), size)
        assertTrue("The edited 3D text should render bright glyph pixels",
            (0 until image.capacity() step 4).count { index ->
                (image[index].toInt() and 255) + (image[index + 1].toInt() and 255) + (image[index + 2].toInt() and 255) > 192
            } > 200)
    }

    @Test fun shakeFromTheEffectsBrowserAnimatesANullsChild() {
        assertTrue(context.packageName.endsWith(".uitest"))
        compose.setContent {
            store = viewModel(factory = ViewModelProvider.AndroidViewModelFactory.getInstance(context.applicationContext as Application))
            AureaTheme { EditorScreen(store) }
        }
        compose.waitUntil(30000) { ::store.isInitialized && store.engineReady }
        val title = "AUREA · Tremor no nulo"
        compose.runOnIdle { store.newProject(640, 360, 25f, title) }
        compose.waitUntil(15000) { store.project.title == title && !store.projectOperationBusy }
        compose.runOnIdle {
            store.addNull(threeD = false)
            val parent = requireNotNull(store.primary)
            store.addShape(0)
            store.setParent(requireNotNull(store.primary), parent)
            store.select(parent)
        }
        seek(14)
        fun frame(): ByteArray {
            val out = ByteBuffer.allocateDirect(640 * 360 * 4)
            val size = IntArray(2)
            assertEquals(out.capacity(), store.engineForStress.captureFrame(640, out, size))
            assertArrayEquals(intArrayOf(640, 360), size)
            return ByteArray(out.capacity()).also { out.get(it) }
        }
        val before = frame()
        val shake = effectTypeId("aurea.distort.shake")
        val result = "effects.result.${com.aurea.aurea.effects.effectCardId(shake)}"
        compose.onNodeWithTag("layer.panel.effects").performClick()
        compose.onNodeWithTag("aurea.effects.add").performScrollTo().performClick()
        compose.onNodeWithTag("effects.search").performClick()
        compose.onNodeWithTag("effects.search.field").performTextInput(context.getString(R.string.fx_name_shake))
        compose.onNodeWithTag("effects.search.results").performScrollToNode(hasTestTag(result))
        compose.onNodeWithTag(result).performClick()
        compose.waitUntil(15000) { store.effects.any { it.typeId == shake } }
        val applied = store.effects.single { it.typeId == shake }.effectId
        assertFalse("The child should move at the same frame when Shake is enabled", before.contentEquals(frame()))
        compose.runOnIdle { store.setEffectEnabled(applied, false) }
        assertArrayEquals("Disabling Shake restores the child's base transform", before, frame())
        capture("null-shake-controls")
    }

    @Test fun captureOscillateAndEditableBounceInTheProductionEditor() {
        assertTrue(context.packageName.endsWith(".uitest"))
        compose.setContent {
            store = viewModel(factory = ViewModelProvider.AndroidViewModelFactory.getInstance(context.applicationContext as Application))
            AureaTheme { EditorScreen(store) }
        }
        compose.waitUntil(30000) { ::store.isInitialized && store.engineReady }
        compose.runOnIdle { store.newProject(720,900,30f,"AUREA · Oscillate") }
        compose.waitUntil(15000) { store.project.title == "AUREA · Oscillate" }
        compose.runOnIdle { store.select(store.engineForStress.addText("AUREA")) }
        compose.waitUntil(10000) { store.textDetail != null && store.layers.size == 1 }
        compose.runOnIdle { store.setTextSize(100f); store.addEffect(effectTypeId("aurea.motion.oscillate.cycles")) }
        compose.waitUntil(5000) { store.effects.size == 1 }
        val effect = store.effects.single().effectId
        compose.onNodeWithTag("layer.panel.effects").performClick()
        // Omega (área 07): a lista nasce fechada; a linha abre os controles do efeito.
        compose.onNodeWithTag("effects.expand.${com.aurea.aurea.effects.effectCardId(effectTypeId("aurea.motion.oscillate.cycles"))}").performClick()
        compose.waitUntil(5000) { store.paramOf(effect,2) != null }
        capture("oscillate")
        compose.onNodeWithText(context.getString(R.string.fx_frequencia),useUnmergedTree=true).performScrollTo().performClick()
        seek(0)
        compose.onNodeWithContentDescription(context.getString(R.string.panel_marcar_keyframe_aqui)).performClick()
        seek(30)
        compose.runOnIdle { store.setEffectParam(effect,store.paramOf(effect,2)!!,4f) }
        compose.waitUntil(5000) { store.primaryKeys().count { it.property == 31 && it.effectIndex == effect && it.paramIndex == 8 } == 2 }
        compose.onNodeWithContentDescription(context.getString(R.string.panel_editar_curva_propriedade)).performClick()
        compose.onNodeWithTag("curve.category.bounces").performClick()
        compose.onNodeWithTag("curve.bounce.count").performClick()
        compose.onNodeWithTag("curve.bounce.strength").performTouchInput {
            down(center); moveTo(androidx.compose.ui.geometry.Offset(width*.65f,center.y)); up()
        }
        compose.onNodeWithTag("curve.power").assertTextEquals(context.getString(R.string.pn_textpreset_bounce).uppercase())
        capture("bounce")
    }

    @Test fun captureCurrentEditorPanels() {
        assertTrue(context.packageName.endsWith(".uitest"))
        compose.setContent {
            store = viewModel(factory = ViewModelProvider.AndroidViewModelFactory.getInstance(context.applicationContext as Application))
            AureaTheme { EditorScreen(store) }
        }
        compose.waitUntil(30000) { ::store.isInitialized && store.engineReady }
        compose.runOnIdle { store.newProject(720, 900, 30f, "AUREA · Motion") }
        compose.waitUntil(15000) { store.project.title == "AUREA · Motion" }
        var mask = -1
        compose.runOnIdle {
            val id = store.engineForStress.addText("AUREA")
            assertTrue(id >= 0); store.select(id); store.renameLayer(id, "Título")
        }
        compose.waitUntil(15000) { store.primary != null && store.textDetail != null && store.layers.size == 1 }
        compose.runOnIdle {
            store.setTextSize(100f)
            store.addTextAnimator(1 shl 9)
            store.setTextAnimParam(0, 6, 0.1f); store.setTextAnimParam(0, 7, 0.9f); store.setTextAnimParam(0, 8, 0.75f)
            store.toggleTextAnimKey(0, 6)
            store.addMaskPreset(0)
            mask = checkNotNull(store.maskEdit)
            store.toggleMaskParamKey(mask, 0); store.toggleMaskParamKey(mask, 2)
            store.setCompositionDuration(90)
        }
        seek(60)
        compose.runOnIdle { store.setTextAnimParam(0, 6, 0.8f); store.setMaskParam(mask, 0, 40f); store.setMaskParam(mask, 2, 0.6f) }
        seek(0)
        capture("editor")
        // Funções (F4): os animadores de texto moram em Animadores (atalho no Editar texto).
        compose.onNodeWithTag("layer.panel.edit").performClick()
        settle()
        compose.onNodeWithTag("text.layer.animators").performScrollTo().performClick()
        compose.onNodeWithTag("text.transform.add").performScrollTo().performClick()
        capture("text-stack")
        back()
        // A máscara não tem mais ficha na doca (virou efeito): sem a captura dela aqui.
        repeat(2) { n ->
            compose.runOnIdle { store.addShape(1) }
            compose.waitUntil(5000) { store.layers.size == n + 2 }
        }
        compose.runOnIdle {
            val ids = store.layers.map { it.id }.toLongArray()
            store.setLayerRanges(ids, intArrayOf(0, 35, 60), intArrayOf(90, 60, 90))
            store.selectAll(); store.seek(10)
        }
        // Omega chrome (área 02, P0-4): a barra inferior flutuante da seleção múltipla.
        compose.onNodeWithTag("batch.bottom").assertIsDisplayed()
        capture("layers")
    }
}
