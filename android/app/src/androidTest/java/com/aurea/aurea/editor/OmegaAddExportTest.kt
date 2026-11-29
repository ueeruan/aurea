package com.aurea.aurea.editor

import android.app.Application
import android.graphics.Bitmap
import android.net.Uri
import androidx.compose.ui.graphics.toArgb
import androidx.compose.ui.graphics.toPixelMap
import androidx.compose.ui.test.assertIsEnabled
import androidx.compose.ui.test.assertIsDisplayed
import androidx.compose.ui.test.assertIsSelected
import androidx.compose.ui.test.captureToImage
import androidx.compose.ui.test.getUnclippedBoundsInRoot
import androidx.compose.ui.test.hasTestTag
import androidx.compose.ui.test.junit4.createComposeRule
import androidx.compose.ui.test.onAllNodesWithTag
import androidx.compose.ui.test.onNodeWithTag
import androidx.compose.ui.test.onNodeWithText
import androidx.compose.ui.test.performClick
import androidx.compose.ui.test.performImeAction
import androidx.compose.ui.test.performScrollTo
import androidx.compose.ui.test.performScrollToNode
import androidx.compose.ui.test.performTextInput
import androidx.lifecycle.ViewModelProvider
import androidx.lifecycle.viewmodel.compose.viewModel
import androidx.test.platform.app.InstrumentationRegistry
import com.aurea.aurea.R
import com.aurea.aurea.captions.CaptionSettings
import com.aurea.aurea.state.EditorStore
import com.aurea.aurea.ui.theme.AureaTheme
import org.junit.Assert.assertEquals
import org.junit.Assert.assertTrue
import org.junit.Rule
import org.junit.Test
import java.io.File
import java.nio.ByteBuffer
import java.nio.ByteOrder

/**
 * Omega 0.3.2, área 08: as jornadas por id (as mesmas do iOS) — a barra de
 * adicionar abre o conteúdo embutido acima dela (`addBar.*` → `add.*`), o
 * Desenho age na hora, o Elemento cria o grupo vazio, e a página "Exportar e
 * compartilhar" (`editor.export` → `export.*`) abre a sub-página de ajustes.
 * Capturas em `files/ui-omega-*.png`.
 */
class OmegaAddExportTest {
    @get:Rule val compose = createComposeRule()
    private lateinit var store: EditorStore
    private val instrumentation get() = InstrumentationRegistry.getInstrumentation()
    private val context get() = instrumentation.targetContext

    private fun capture(name: String) {
        compose.waitForIdle()
        Thread.sleep(650)
        instrumentation.waitForIdleSync()
        val bitmap = checkNotNull(instrumentation.uiAutomation.takeScreenshot())
        File(context.filesDir, "ui-omega-$name.png").outputStream().use { assertTrue(bitmap.compress(Bitmap.CompressFormat.PNG, 100, it)) }
        bitmap.recycle()
    }

    private fun launch(title: String) {
        compose.setContent {
            store = viewModel(factory = ViewModelProvider.AndroidViewModelFactory.getInstance(context.applicationContext as Application))
            AureaTheme { EditorScreen(store) }
        }
        compose.waitUntil(30000) { ::store.isInitialized && store.engineReady }
        compose.runOnIdle { store.newProject(720, 1280, 30f, title) }
        compose.waitUntil(15000) { store.project.title == title }
    }

    @Test fun elementsTransitionLibraryFiltersAndAppliesExtendedId() {
        launch("AUREA · Transition library")
        val source = File(context.filesDir, "transition-library-test.mp4")
        instrumentation.context.assets.open("video-with-tone.mp4").use { input ->
            source.outputStream().use { output -> input.copyTo(output) }
        }
        compose.runOnIdle { store.importVideo(Uri.fromFile(source)) }
        compose.waitUntil(15000) { store.layers.size == 1 }
        val outgoing = compose.runOnIdle { store.layers.single().id }
        compose.runOnIdle { store.importVideo(Uri.fromFile(source)) }
        compose.waitUntil(15000) { store.layers.size == 2 }
        val incoming = compose.runOnIdle { store.layers.single { it.id != outgoing }.id }
        compose.runOnIdle {
            store.setLayerRanges(longArrayOf(outgoing, incoming), intArrayOf(0, 24), intArrayOf(24, 48))
            store.clearSelection()
            store.seek(24)
        }
        compose.waitUntil(5000) {
            store.playhead == 24 && store.layers.any { it.id == outgoing && it.endFrame == 24 } &&
                store.layers.any { it.id == incoming && it.startFrame == 24 }
        }

        compose.onNodeWithTag("addBar.Element").performClick()
        compose.onNodeWithTag("add.element.transitions").performScrollTo().performClick()
        val library = compose.onNodeWithTag("transition.library").assertIsDisplayed()
        val bounds = library.getUnclippedBoundsInRoot()
        val screen = context.resources.configuration
        assertTrue("The transition library fills the screen width",
            (bounds.right - bounds.left).value >= screen.screenWidthDp * 0.95f)
        assertTrue("The transition library fills the screen height",
            (bounds.bottom - bounds.top).value >= screen.screenHeightDp * 0.85f)
        compose.waitUntil(10000) {
            compose.onAllNodesWithTag("transition.library.results").fetchSemanticsNodes().isNotEmpty()
        }

        fun previewTag(id: Int) = "transition.preview.$id"
        fun waitForTilePreview(id: Int) {
            compose.waitUntil(10000) {
                compose.onAllNodesWithTag(previewTag(id), useUnmergedTree = true).fetchSemanticsNodes().isNotEmpty()
            }
            compose.onNodeWithTag(previewTag(id), useUnmergedTree = true).assertIsDisplayed()
        }

        fun previewColors(id: Int): List<Int> {
            val pixels = compose.onNodeWithTag(previewTag(id), useUnmergedTree = true)
                .captureToImage().toPixelMap()
            // Sample the image, away from any corner badge or the card border.
            return (1..5).flatMap { row ->
                (1..7).map { column ->
                    pixels[(pixels.width - 1) * column / 8, (pixels.height - 1) * row / 6].toArgb()
                }
            }
        }

        compose.onNodeWithTag("transition.family.1").performClick().assertIsSelected()
        val visiblePresets = listOf(678, 681)
        visiblePresets.forEach(::waitForTilePreview)
        val firstFrames = visiblePresets.associateWith(::previewColors)
        val awaitingMotion = visiblePresets.toMutableSet()
        compose.waitUntil(6000) {
            Thread.sleep(100)
            awaitingMotion.removeAll { id ->
                firstFrames.getValue(id).zip(previewColors(id)).count { (before, after) -> before != after } >= 5
            }
            awaitingMotion.isEmpty()
        }
        compose.runOnIdle { assertEquals(0, store.cutTransition(incoming)) }
        capture("transition-library")

        val search = compose.onNodeWithTag("transition.library.search")
        search.performTextInput("TV Satellite 5")
        search.performImeAction()
        compose.onNodeWithTag("transition.library.empty").assertIsDisplayed()

        val glitch = "transition.family.3"
        compose.onNodeWithTag("transition.library.families").performScrollToNode(hasTestTag(glitch))
        compose.onNodeWithTag(glitch).performClick().assertIsSelected()
        val preset = "transition.preset.677"
        compose.onNodeWithTag("transition.library.results").performScrollToNode(hasTestTag(preset))
        waitForTilePreview(677)
        compose.onNodeWithTag(preset).assertIsEnabled().performClick().assertIsSelected()
        library.assertIsDisplayed()
        compose.runOnIdle { assertEquals(0, store.cutTransition(incoming)) }
        compose.onNodeWithTag("transition.library.apply").assertIsEnabled().performClick()
        library.assertDoesNotExist()
        val adjustment = compose.runOnIdle {
            assertEquals(677, store.cutTransition(incoming))
            val layer = store.layers.single { it.cutAdjustment }
            assertTrue(layer.adjustment && layer.startFrame < 24 && layer.endFrame > 24)
            assertEquals(layer.id, store.primary)
            assertEquals(layer.id, store.cutTransitionLayer(incoming))
            val info = checkNotNull(store.cutTransitionLayerInfo(layer.id))
            assertEquals(outgoing, info.outgoing)
            assertEquals(incoming, info.incoming)
            layer.id
        }

        val results = "transition.library.results"
        fun selectOpticalPreset(id: Int) {
            compose.onNodeWithTag("transition.family.1").performClick().assertIsSelected()
            val opticalZoom = "transition.preset.$id"
            compose.waitUntil(10000) { compose.onAllNodesWithTag(results).fetchSemanticsNodes().isNotEmpty() }
            compose.onNodeWithTag(results).performScrollToNode(hasTestTag(opticalZoom))
            waitForTilePreview(id)
            compose.onNodeWithTag(opticalZoom).assertIsEnabled().performClick().assertIsSelected()
        }

        val editTransition = compose.onNodeWithTag("layer.panel.cutTransition")
        editTransition.assertIsDisplayed().performClick()
        selectOpticalPreset(678)
        compose.onNodeWithTag("transition.duration.0").performClick().assertIsSelected()
        compose.onNodeWithTag("transition.duration.2").performClick().assertIsSelected()
        compose.runOnIdle { assertEquals(677, store.cutTransition(incoming)) }
        compose.onNodeWithTag("transition.library.back").performClick()
        library.assertDoesNotExist()
        compose.runOnIdle { assertEquals(677, store.cutTransition(incoming)) }

        editTransition.assertIsDisplayed().performClick()
        selectOpticalPreset(678)
        compose.onNodeWithTag("transition.duration.2").performClick().assertIsSelected()
        compose.onNodeWithTag("transition.library.apply").assertIsEnabled().performClick()
        library.assertDoesNotExist()
        compose.runOnIdle {
            assertEquals(678, store.cutTransition(incoming))
            assertEquals(adjustment, store.layers.single { it.cutAdjustment }.id)
            // Power Zoom 2 - In has a catalog duration of 1.36 s at 30 fps.
            assertEquals(20, checkNotNull(store.cutTransitionLayerInfo(adjustment)).frames)
        }

        editTransition.assertIsDisplayed().performClick()
        waitForTilePreview(678)
        compose.onNodeWithTag("transition.duration.2").assertIsSelected()
        selectOpticalPreset(771)
        compose.runOnIdle { assertEquals(678, store.cutTransition(incoming)) }
        compose.onNodeWithTag("transition.library.apply").assertIsEnabled().performClick()
        library.assertDoesNotExist()
        compose.runOnIdle {
            assertEquals(771, store.cutTransition(incoming))
            assertEquals(adjustment, store.layers.single { it.cutAdjustment }.id)
        }
        capture("transition-adjustment")
        compose.runOnIdle { store.deleteLayers(listOf(adjustment)) }
        compose.waitUntil(5000) { store.layers.none { it.id == adjustment } }
        compose.runOnIdle { assertEquals(0, store.cutTransition(incoming)) }
        compose.runOnIdle { store.undo() }
        compose.waitUntil(5000) { store.layers.any { it.cutAdjustment } }
        compose.runOnIdle { assertEquals(771, store.cutTransition(incoming)) }
    }

    @Test fun captionStarOpensFromTheBottomBarAndShowsItsFourTabs() {
        launch("AUREA · Auto Caption Star")
        val samples = 48000 * 2
        val audio = File(context.cacheDir, "caption-star.wav")
        audio.writeBytes(ByteBuffer.allocate(44 + samples * 2).order(ByteOrder.LITTLE_ENDIAN).apply {
            put("RIFF".toByteArray()); putInt(capacity() - 8); put("WAVEfmt ".toByteArray())
            putInt(16); putShort(1); putShort(1); putInt(48000); putInt(96000); putShort(2); putShort(16)
            put("data".toByteArray()); putInt(samples * 2)
        }.array())
        compose.runOnIdle { store.importAudioSource(audio.absolutePath, "Caption Star source") }
        compose.waitUntil(10000) { store.detail?.kind == 3 }
        compose.runOnIdle {
            val words = arrayOf("Sua", "história", "ganha", "ritmo", "com", "legendas")
            val times = doubleArrayOf(0.0, 0.24, 0.25, 0.55, 0.56, 0.85, 0.86, 1.15, 1.16, 1.37, 1.38, 1.8)
            val look = CaptionSettings(maxWords = 2, style = 5, uppercase = true)
            assertTrue(store.engineForStress.createCaptionsJson(checkNotNull(store.primary), words, times, look.toJson()) >= 0)
        }
        compose.waitUntil(10000) { store.captionTracks.isNotEmpty() }
        compose.runOnIdle { store.clearSelection() }
        compose.onNodeWithTag("addBar.Captions").assertIsDisplayed().performClick()
        compose.onNodeWithText("Caption Star source").performClick()
        for (tab in listOf("list", "style", "setup", "presets")) {
            compose.onNodeWithTag("captions.tab.$tab").assertIsDisplayed().performClick()
        }
        val saved = java.util.concurrent.atomic.AtomicBoolean(false)
        compose.runOnIdle { store.saveProject { saved.set(true) } }
        compose.waitUntil(15000) { saved.get() }
        compose.onNodeWithTag("captions.tab.list").performClick()
        val count = store.captionTracks.single().segments.size
        compose.onNodeWithText(context.getString(R.string.caption_star_to_layers)).assertIsDisplayed().performClick()
        compose.waitUntil(5000) { store.captionTracks.isEmpty() && store.layers.size == count + 1 }
        assertTrue(store.layers.any { it.name.contains("Sua", ignoreCase = true) })
    }

    @Test fun addBarOpensEmbeddedContentAndAddsFromEachCategory() {
        launch("AUREA · Omega add")
        // Forma em páginas: o painel encosta na barra, que continua à vista.
        compose.onNodeWithTag("addBar.Shape").performClick()
        compose.onNodeWithTag("add.panel").assertIsDisplayed()
        compose.onNodeWithTag("add.shape.pager").assertIsDisplayed()
        compose.onNodeWithTag("add.shape.dots").assertIsDisplayed()
        compose.onNodeWithTag("editor.addBar").assertIsDisplayed()
        capture("shapes")
        compose.onNodeWithTag("add.shape.0").performClick()
        compose.waitUntil(5000) { store.layers.size == 1 }
        compose.onAllNodesWithTag("add.panel").fetchSemanticsNodes().let { assertTrue("adding closes the panel", it.isEmpty()) }
        compose.runOnIdle { store.clearSelection() }

        // Tocar no botão aceso fecha; trocar de botão troca o conteúdo.
        compose.onNodeWithTag("addBar.Element").performClick()
        compose.onNodeWithTag("add.element.camera").assertIsDisplayed()
        compose.onNodeWithTag("add.element.emptyGroup").assertIsDisplayed()
        capture("element")
        // 0.3.3 barra: o Vetor abre pelo Elemento; a vaga do Elemento continua acesa
        // (com o nome do Vetor) e tocar nela fecha.
        compose.onNodeWithTag("add.element.vector").performScrollTo().performClick()
        compose.onNodeWithTag("add.vector.points").assertIsDisplayed()
        compose.onNodeWithTag("addBar.Element").performClick()
        compose.waitUntil(3000) { compose.onAllNodesWithTag("add.panel").fetchSemanticsNodes().isEmpty() }

        // Grupo vazio: uma camada de grupo (kind 7 = composição) no cabeçote.
        compose.onNodeWithTag("addBar.Element").performClick()
        compose.onNodeWithTag("add.element.emptyGroup").performClick()
        compose.waitUntil(5000) { store.layers.size == 2 }
        compose.runOnIdle { store.clearSelection() }

        // Áudio: a faixa com "Ver tudo" e "Gravar voz"; presets: a faixa de modelos.
        compose.onNodeWithTag("addBar.Audio").performClick()
        compose.onNodeWithTag("add.audio.viewAll").assertIsDisplayed()
        compose.onNodeWithTag("add.voice").assertIsDisplayed()
        capture("audio")
        // 0.3.3 barra: os Presets vêm pela grade do "+" (que fecha o conteúdo aberto).
        compose.onNodeWithTag("addBar.more").performClick()
        compose.onNodeWithTag("addBar.grid").assertIsDisplayed()
        compose.onAllNodesWithTag("add.panel").fetchSemanticsNodes().let { assertTrue("the grid closes the open content", it.isEmpty()) }
        compose.onNodeWithTag("addBar.grid.TextPresets").performClick()
        compose.waitUntil(3000) { compose.onAllNodesWithTag("addBar.grid").fetchSemanticsNodes().isEmpty() }
        compose.onNodeWithTag("add.presets.viewAll").assertIsDisplayed()
        compose.onNodeWithTag("add.presets.discover").assertIsDisplayed()
        capture("presets")
        compose.onNodeWithTag("add.close").performClick()
        compose.waitUntil(3000) { compose.onAllNodesWithTag("add.panel").fetchSemanticsNodes().isEmpty() }

        // Desenho age na hora: nenhum painel abre.
        compose.onNodeWithTag("addBar.more").performClick()
        compose.onNodeWithTag("addBar.grid.Draw").performClick()
        compose.waitForIdle()
        assertEquals(0, compose.onAllNodesWithTag("add.panel").fetchSemanticsNodes().size)
    }

    /** A barra e o "+" oferecem conjuntos distintos de categorias. */
    @Test fun addBarPillAndPlusGridOpenEachDestination() {
        launch("AUREA · 0.3.3 barra")
        for (tab in listOf("Shape", "Media", "Audio", "Text", "Element")) compose.onNodeWithTag("addBar.$tab").assertIsDisplayed()
        for (tab in listOf("TextPresets", "Model3D", "Draw", "Vector")) {
            assertEquals("$tab is only in the grid", 0, compose.onAllNodesWithTag("addBar.$tab").fetchSemanticsNodes().size)
        }
        // Categoria escolhida: a pílula acesa mostra o conteúdo dela acima da barra.
        compose.onNodeWithTag("addBar.Media").performClick()
        compose.onNodeWithTag("add.panel").assertIsDisplayed()
        capture("bar-media")
        // O "+" fecha o conteúdo e abre a grade; o "X" fecha.
        compose.onNodeWithTag("addBar.more").performClick()
        compose.onNodeWithTag("addBar.grid").assertIsDisplayed()
        for (tab in listOf("TextPresets", "Model3D", "Draw", "Vector")) {
            compose.onNodeWithTag("addBar.grid.$tab").assertIsDisplayed()
        }
        for (tab in listOf("Shape", "Media", "Audio", "Text", "Element")) {
            compose.onNodeWithTag("addBar.grid.$tab").assertDoesNotExist()
        }
        compose.onNodeWithTag("addBar.close").assertIsDisplayed()
        capture("bar-grid")
        compose.onNodeWithTag("addBar.close").performClick()
        compose.waitUntil(3000) { compose.onAllNodesWithTag("addBar.grid").fetchSemanticsNodes().isEmpty() }
        // 3D pela grade: abre a grade de objetos 3D.
        compose.onNodeWithTag("addBar.more").performClick()
        compose.onNodeWithTag("addBar.grid.Model3D").performClick()
        compose.onNodeWithTag("add.model3d.shapes").assertIsDisplayed()
        compose.onNodeWithTag("add.close").performClick()
        compose.waitUntil(3000) { compose.onAllNodesWithTag("add.panel").fetchSemanticsNodes().isEmpty() }
        compose.onNodeWithTag("addBar.more").performClick()
        compose.onNodeWithTag("addBar.grid.Vector").performClick()
        compose.onNodeWithTag("add.vector.rect").assertIsDisplayed()
        compose.onNodeWithTag("add.close").performClick()
        compose.waitUntil(3000) { compose.onAllNodesWithTag("add.panel").fetchSemanticsNodes().isEmpty() }
        compose.onNodeWithTag("addBar.Shape").performClick()
        compose.onNodeWithTag("add.shape.0").performClick()
        compose.waitUntil(5000) { store.layers.size == 1 }
    }

    @Test fun exportPageListsTheOptionsAndSlidesToTheSettings() {
        launch("AUREA · Omega export")
        compose.runOnIdle { store.addShape(0) }
        compose.waitUntil(5000) { store.layers.size == 1 }
        compose.runOnIdle { store.clearSelection() }
        compose.onNodeWithTag("editor.export").performClick()
        compose.onNodeWithTag("export.page").assertIsDisplayed()
        for (tag in listOf("export.close", "export.estimate.space", "export.estimate.size", "export.option.video",
                "export.option.package", "export.option.frame", "export.option.sequence", "export.option.gif",
                "export.option.video.resolution", "export.go")) {
            compose.onNodeWithTag(tag).assertIsDisplayed()
        }
        capture("export-list")
        compose.onNodeWithTag("export.option.video.settings").performClick()
        compose.onNodeWithTag("export.back").assertIsDisplayed()
        compose.onNodeWithTag("export.settings.fps.low").assertIsDisplayed()
        compose.onNodeWithTag("export.settings.quality").assertIsDisplayed()
        capture("export-video-settings")
        compose.onNodeWithTag("export.settings.fps.low").performClick()
        compose.onNodeWithTag("export.back").performClick()
        compose.onNodeWithTag("export.option.gif").performClick()
        compose.onNodeWithTag("export.option.gif.settings").performClick()
        compose.onNodeWithTag("export.settings.gifWidth.480").assertIsDisplayed()
        compose.onNodeWithTag("export.settings.background").assertIsDisplayed()
        capture("export-gif-settings")
    }

    /**
     * Omega exportação (bug 1 da 0.3.4: "quadro, sequência e ZIP saem como MP4"):
     * cada item da lista, escolhido pelo toque e exportado pelo botão da página,
     * termina no formato dele (o do exportador e a extensão do arquivo).
     */
    @Test fun eachExportOptionProducesItsOwnFileType() {
        launch("AUREA · Omega export kinds")
        compose.runOnIdle { store.addShape(0) }
        compose.waitUntil(5000) { store.layers.size == 1 }
        compose.runOnIdle { store.clearSelection() }
        for ((tag, format) in listOf("frame" to com.aurea.aurea.state.ExportFormat.Frame,
                "sequence" to com.aurea.aurea.state.ExportFormat.Sequence, "gif" to com.aurea.aurea.state.ExportFormat.Gif)) {
            compose.onNodeWithTag("editor.export").performClick()
            compose.onNodeWithTag("export.option.$tag").performScrollTo().performClick()
            compose.onNodeWithTag("export.go").performClick()
            compose.waitUntil(180_000) {
                store.exporter.state.phase.let { it == com.aurea.aurea.state.ExportPhase.Done || it == com.aurea.aurea.state.ExportPhase.Failed }
            }
            val state = store.exporter.state
            assertEquals("$tag: ${state.message}", com.aurea.aurea.state.ExportPhase.Done, state.phase)
            assertEquals(tag, format, state.format)
            assertTrue(tag, store.exporter.suggestedName().endsWith("." + format.extension))
            val mime = state.outputUri?.let { context.contentResolver.getType(it) }
            assertTrue("$tag: $mime", mime == null || mime == format.mime)
            capture("export-done-$tag")
            compose.onNodeWithTag("export.result.close").performClick()
            compose.waitUntil(5000) { compose.onAllNodesWithTag("export.result").fetchSemanticsNodes().isEmpty() }
        }
    }
}
