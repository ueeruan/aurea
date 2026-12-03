package com.aurea.aurea.editor

import android.app.Application
import android.graphics.Bitmap
import androidx.compose.foundation.ScrollState
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.height
import androidx.compose.foundation.verticalScroll
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.setValue
import androidx.compose.ui.Modifier
import androidx.compose.ui.geometry.Offset
import androidx.compose.ui.platform.testTag
import androidx.compose.ui.unit.dp
import androidx.compose.ui.semantics.SemanticsProperties
import androidx.compose.ui.semantics.getOrNull
import androidx.compose.ui.test.*
import androidx.compose.ui.test.junit4.createComposeRule
import androidx.lifecycle.ViewModelProvider
import androidx.lifecycle.viewmodel.compose.viewModel
import androidx.test.platform.app.InstrumentationRegistry
import com.aurea.aurea.editor.panels.effectTypeId
import com.aurea.aurea.effects.EffectAddSheet
import com.aurea.aurea.effects.EffectDetailOverlay
import com.aurea.aurea.effects.EffectRef
import com.aurea.aurea.effects.EffectTool
import com.aurea.aurea.effects.effectCardId
import com.aurea.aurea.state.EditorStore
import com.aurea.aurea.ui.ds.FxRuler
import com.aurea.aurea.ui.ds.FxRulerFling
import com.aurea.aurea.ui.ds.FxRulerState
import com.aurea.aurea.ui.theme.AureaTheme
import org.json.JSONObject
import org.junit.Assert.assertEquals
import org.junit.Assert.assertTrue
import org.junit.Rule
import org.junit.Test
import java.io.File

/**
 * O navegador de efeitos da Omega (área 07, P0-6), com o editor de produção por
 * baixo: grade → DETALHE → a variação adiciona; a ferramenta-efeito (Legendas)
 * abre a ferramenta pelo detalhe; Recentes adiciona com um toque e o toque longo
 * abre o detalhe; a estrela do detalhe favorita; efeito + preset é UM passo de
 * desfazer; a busca tem etiquetas (fichas) e acha em qualquer idioma.
 *
 * O navegador é aberto direto (`EffectAddSheet`), sem passar pelo painel
 * Efeitos, que tem o próprio teste.
 */
class EffectsAddSheetTest {
    @get:Rule val compose = createComposeRule()
    private lateinit var store: EditorStore
    private val instrumentation get() = InstrumentationRegistry.getInstrumentation()
    private val context get() = instrumentation.targetContext

    private fun capture(name: String) {
        compose.waitForIdle()
        Thread.sleep(650)
        instrumentation.waitForIdleSync()
        val bitmap = checkNotNull(instrumentation.uiAutomation.takeScreenshot())
        File(context.filesDir, "ui-$name.png").outputStream().use { assertTrue(bitmap.compress(Bitmap.CompressFormat.PNG, 100, it)) }
        bitmap.recycle()
    }

    private fun exists(tag: String) = compose.onAllNodesWithTag(tag).fetchSemanticsNodes().isNotEmpty()

    private fun tagPrefix(prefix: String) = SemanticsMatcher("testTag começa com $prefix") {
        it.config.getOrNull(SemanticsProperties.TestTag)?.startsWith(prefix) == true
    }

    @Test fun customEffectsCategoryKeepsItsOrderAfterReopening() {
        check(context.packageName == "com.aurea.aurea.uitest")
        var show by mutableStateOf(false)
        val preview = InstrumentationRegistry.getArguments().getString("aureaCategoryPreview")
        val name = preview ?: "Catalog test ${System.nanoTime()}"
        val invert = effectTypeId("aurea.color.invert")
        val blur = effectTypeId("aurea.blur.gaussian")
        compose.setContent {
            store = viewModel(factory = ViewModelProvider.AndroidViewModelFactory.getInstance(context.applicationContext as Application))
            AureaTheme {
                if (show) EffectAddSheet(
                    store = store, layerHasAudio = false, onPick = {}, onTool = {}, onDismiss = { show = false },
                )
            }
        }
        compose.waitUntil(30000) {
            ::store.isInitialized && store.engineReady && store.catalog.any { it.typeId == invert } &&
                store.catalog.any { it.typeId == blur }
        }
        compose.runOnIdle { store.newProject(640, 360, 30f, "Categories acceptance") }
        compose.waitUntil(15000) { store.project.title == "Categories acceptance" && !store.projectOperationBusy }
        compose.runOnIdle { show = true }

        fun category(): JSONObject? {
            val categories = JSONObject(store.effectCategories("""{"op":"list"}""")).getJSONArray("categories")
            return (0 until categories.length()).map(categories::getJSONObject).firstOrNull { it.getString("name") == name }
        }
        fun order(): List<Int> {
            val items = category()?.getJSONArray("items") ?: return emptyList()
            return (0 until items.length()).map { items.getLong(it).toInt() }
        }
        val home = compose.onNodeWithTag("effects.home")
        home.performScrollToNode(hasTestTag("effects.category.create"))
        compose.onNodeWithTag("effects.category.create").performClick()
        compose.onNodeWithTag("effects.category.name").performTextInput(name)
        compose.onNodeWithTag("effects.category.create.confirm").performClick()
        compose.waitUntil(10000) { category() != null }
        val categoryTag = "effects.category.custom.${checkNotNull(category()).getString("id")}"
        compose.waitUntil(10000) { exists("effects.category.add") || exists(categoryTag) }
        if (!exists("effects.category.add")) {
            home.performScrollToNode(hasTestTag(categoryTag))
            compose.onNodeWithTag(categoryTag).performClick()
        }
        compose.onNodeWithTag("effects.category.add").performClick()
        val search = compose.onNodeWithTag("effects.category.pick.search")
        search.performTextInput("invert")
        compose.onNodeWithTag("effects.category.pick.${invert.toUInt()}").performClick()
        search.performTextReplacement("gauss")
        compose.onNodeWithTag("effects.category.pick.${blur.toUInt()}").performClick()
        compose.onNodeWithTag("effects.category.pick.confirm").performClick()
        compose.waitUntil(10000) { order().toSet() == setOf(invert, blur) }
        val before = order()
        compose.onNodeWithTag("effects.category.reorder").performClick()
        compose.onNodeWithTag("effects.category.move.up.${before.last().toUInt()}").performClick()
        compose.onNodeWithTag("effects.category.reorder.done").performClick()
        compose.waitUntil(10000) { order() == before.reversed() }

        compose.runOnIdle { show = false }
        compose.waitForIdle()
        compose.runOnIdle { show = true }
        compose.waitUntil(10000) { exists(categoryTag) }
        home.performScrollToNode(hasTestTag(categoryTag))
        if (preview != null) capture("catalog-categories")
        compose.onNodeWithTag(categoryTag).performClick()
        val first = compose.onNodeWithTag("effects.category.custom.effect.${before.last().toUInt()}").fetchSemanticsNode()
        val second = compose.onNodeWithTag("effects.category.custom.effect.${before.first().toUInt()}").fetchSemanticsNode()
        assertTrue(first.boundsInRoot.top < second.boundsInRoot.top)
        if (preview != null) capture("catalog-custom-category")

        compose.onNodeWithTag("effects.options.${invert.toUInt()}").performClick()
        compose.onNodeWithTag("effects.category.remove.${invert.toUInt()}").performClick()
        compose.waitUntil(10000) { order() == listOf(blur) }
        compose.waitUntil(10000) { !exists("effects.category.custom.effect.${invert.toUInt()}") }
        assertTrue(store.catalog.any { it.typeId == invert })
    }

    @Test fun nullLayerShowsAllEffectsWithoutApplyingIncompatibleOnes() {
        var show by mutableStateOf(false)
        var picked: Int? = null
        val invert = effectTypeId("aurea.color.invert")
        val motionTile = effectTypeId("aurea.stylize.motion_tile")
        compose.setContent {
            store = viewModel(factory = ViewModelProvider.AndroidViewModelFactory.getInstance(context.applicationContext as Application))
            AureaTheme {
                if (show) EffectAddSheet(
                    store = store, layerHasAudio = false, onPick = { picked = it.typeId; show = false },
                    onTool = {}, onDismiss = { show = false },
                )
            }
        }
        compose.waitUntil(30000) { ::store.isInitialized && store.engineReady && store.catalog.any { it.typeId == invert } }
        compose.runOnIdle { store.newProject(640, 360, 30f, "Null effect catalog") }
        compose.waitUntil(15000) { store.project.title == "Null effect catalog" && !store.projectOperationBusy }
        compose.runOnIdle { store.addNull(threeD = false) }
        compose.waitUntil(10000) { store.editingLayers.any { it.id == store.primary && it.kind == 6 } }
        compose.runOnIdle { show = true }

        compose.onNodeWithTag("effects.scope.null").assertIsDisplayed()
        val home = compose.onNodeWithTag("effects.home")
        val colors = "effects.category.color_light"
        home.performScrollToNode(hasTestTag(colors))
        compose.onNodeWithTag(colors).performClick()
        val invertCard = effectCardId(invert)
        val invertTag = "effects.card.$invertCard"
        compose.onNodeWithTag("effects.grid").performScrollToNode(hasTestTag(invertTag))
        compose.onNodeWithTag(invertTag).assertIsNotEnabled().performTouchInput { click(center) }
        compose.onNodeWithTag("effects.options.$invertCard").performClick()
        compose.onNodeWithTag("effects.detail").assertIsDisplayed()
        compose.onNodeWithTag("effects.detail.variant.$invertCard").assertDoesNotExist()
        compose.runOnIdle { assertEquals(null, picked) }
        compose.onNodeWithTag("effects.detail.close").performClick()
        compose.onNodeWithTag("effects.back").performClick()

        compose.onNodeWithTag("effects.scope.toggle").performClick()
        compose.onNodeWithTag(colors).assertDoesNotExist()
        val repeat = "effects.category.repeat"
        home.performScrollToNode(hasTestTag(repeat))
        compose.onNodeWithTag(repeat).performClick()
        val tileTag = "effects.card.${effectCardId(motionTile)}"
        compose.onNodeWithTag("effects.grid").performScrollToNode(hasTestTag(tileTag))
        compose.onNodeWithTag(tileTag).assertIsEnabled().performClick()
        compose.runOnIdle { assertEquals(motionTile, picked) }
    }

    @Test fun browserAcceptsPointerTapsOnPluginsAndEffectsAfterScrolling() {
        var show by mutableStateOf(false)
        var picked: Int? = null
        val invertId = effectTypeId("aurea.color.invert")
        val invertCard = effectCardId(invertId)
        compose.setContent {
            store = viewModel(factory = ViewModelProvider.AndroidViewModelFactory.getInstance(context.applicationContext as Application))
            AureaTheme {
                if (show) EffectAddSheet(
                    store = store,
                    layerHasAudio = false,
                    onPick = { picked = it.typeId; show = false },
                    onTool = {},
                    onDismiss = { show = false },
                )
            }
        }
        compose.waitUntil(30000) { ::store.isInitialized && store.engineReady && store.catalog.any { it.typeId == invertId } }
        compose.runOnIdle { show = true }
        val home = compose.onNodeWithTag("effects.home")
        val last = "effects.category.other"
        home.performScrollToNode(hasTestTag(last))
        home.performTouchInput { swipeUp(durationMillis = 160) }
        compose.onNodeWithTag(last).performTouchInput { click(Offset(right - 3f, centerY)) }
        compose.onNodeWithTag("effects.grid").assertIsDisplayed()
        compose.onNodeWithTag("effects.back").performTouchInput { click() }

        compose.onNodeWithTag("effects.plugins").performTouchInput { click(Offset(right - 3f, centerY)) }
        compose.onNodeWithTag("plugins.install").assertIsDisplayed()
        compose.onNodeWithTag("plugins.downloadKit").assertIsDisplayed().assertHasClickAction()
        compose.onNodeWithTag("effects.tab.catalog").performTouchInput { click(Offset(left + 3f, centerY)) }

        val colors = "effects.category.color_light"
        home.performScrollToNode(hasTestTag(colors))
        compose.onNodeWithTag(colors).performTouchInput { click() }
        val card = "effects.card.$invertCard"
        compose.onNodeWithTag("effects.grid").performScrollToNode(hasTestTag(card))
        compose.onNodeWithTag(card).performTouchInput { click(Offset(right - 3f, centerY)) }
        compose.onNodeWithTag("effects.detail").assertDoesNotExist()
        compose.onNodeWithTag("effects.close").assertDoesNotExist()
        compose.runOnIdle { assertEquals(invertId, picked) }
    }

    @Test fun anotherRulerFlingDoesNotBlockScrollOrTheNextControl() {
        val scroll = ScrollState(0)
        val owner = FxRulerState()
        var edits = 0
        var interruptions = 0
        var changes = 0
        compose.setContent {
            AureaTheme {
                Column(Modifier.fillMaxWidth().height(168.dp).testTag("test.rulers").verticalScroll(scroll)) {
                    repeat(5) { index ->
                        FxRuler(
                            value = 0f, step = 1f, min = -1000f, max = 1000f,
                            onStart = { edits++ }, onValue = { changes++ }, onEnd = {},
                            modifier = Modifier.fillMaxWidth().height(42.dp).testTag("test.ruler.$index"),
                        )
                    }
                }
            }
        }
        compose.runOnIdle { FxRulerFling.start(owner) { interruptions++ } }
        try {
            val list = compose.onNodeWithTag("test.rulers")
            list.performTouchInput { swipeUp(durationMillis = 450) }
            compose.runOnIdle { assertEquals(scroll.maxValue, scroll.value) }
            list.performTouchInput { swipeDown(durationMillis = 450) }
            compose.runOnIdle {
                assertEquals(0, scroll.value)
                assertEquals(0, edits)
                assertEquals(0, interruptions)
            }
            compose.onNodeWithTag("test.ruler.0").performTouchInput { swipeLeft(durationMillis = 550) }
            compose.runOnIdle {
                assertEquals(1, interruptions)
                assertEquals(1, edits)
                assertTrue(changes > 0)
            }
        } finally {
            compose.runOnIdle { FxRulerFling.interrupt() }
        }
    }

    @Test fun effectDetailsScrollToBothEndsAndAcceptAnActualTap() {
        var show by mutableStateOf(false)
        var added = false
        val vhsId = effectTypeId("aurea.glitch.vhs")
        val vhs = effectCardId(vhsId)
        compose.setContent {
            store = viewModel(factory = ViewModelProvider.AndroidViewModelFactory.getInstance(context.applicationContext as Application))
            AureaTheme {
                // Uma ficha que precisa rolar também em emuladores muito altos.
                Box(Modifier.fillMaxWidth().height(412.dp)) {
                    val entry = store.catalog.firstOrNull { it.typeId == vhsId }
                    if (show && entry != null) {
                        EffectDetailOverlay(
                            store = store, entries = listOf(entry), startIndex = 0, closeSignal = 0,
                            onClosed = { show = false }, variants = true,
                            onAdd = { _, _ -> added = true }, previews = null,
                        )
                    }
                }
            }
        }
        compose.waitUntil(30000) { ::store.isInitialized && store.engineReady && store.catalog.any { it.typeId == vhsId } }
        compose.runOnIdle { show = true }
        compose.waitUntil(5000) { exists("effects.detail.scroll") }

        // Use real drags at both scroll limits, then tap the header with a pointer.
        val detailScroll = compose.onNodeWithTag("effects.detail.scroll")
        fun scrollPosition(): Pair<Float, Float> {
            val axis = detailScroll.fetchSemanticsNode().config[SemanticsProperties.VerticalScrollAxisRange]
            return compose.runOnIdle { axis.value() to axis.maxValue() }
        }
        repeat(5) {
            val (offset, end) = scrollPosition()
            if (offset < end) detailScroll.performTouchInput { swipeUp(durationMillis = 450) }
        }
        val (offset, end) = scrollPosition()
        assertTrue(end > 0f)
        assertEquals(end, offset, 1f)
        detailScroll.performTouchInput { swipeUp(durationMillis = 350) }
        repeat(5) {
            if (scrollPosition().first > 0f) detailScroll.performTouchInput { swipeDown(durationMillis = 450) }
        }
        assertEquals(0f, scrollPosition().first, 1f)

        detailScroll.performTouchInput { swipeDown(durationMillis = 350) }
        compose.onNodeWithTag("effects.detail.variant.$vhs").performScrollTo().performTouchInput { click() }
        compose.runOnIdle { assertTrue(added) }
        compose.onNodeWithTag("effects.detail.close").performTouchInput { click() }
        compose.waitUntil(5000) { !exists("effects.detail.scroll") }
    }

    @Test fun browserDetailVariationsRecentsFavoritesAndSearch() {
        assertTrue(context.packageName.endsWith(".uitest"))
        var showBrowser by mutableStateOf(false)
        var opened by mutableStateOf<EffectTool?>(null)
        compose.setContent {
            store = viewModel(factory = ViewModelProvider.AndroidViewModelFactory.getInstance(context.applicationContext as Application))
            AureaTheme {
                // O editor de produção roda por baixo (é ele que faz o motor aplicar os comandos).
                Box(Modifier.fillMaxSize()) {
                    EditorScreen(store)
                    if (showBrowser) EffectAddSheet(
                        store = store,
                        layerHasAudio = false,
                        onPick = { e -> showBrowser = false; store.addEffect(e.typeId) },
                        onTool = { tool -> showBrowser = false; opened = tool },
                        onDismiss = { showBrowser = false },
                    )
                }
            }
        }
        compose.waitUntil(30000) { ::store.isInitialized && store.engineReady }
        compose.runOnIdle { store.newProject(720, 900, 30f, "AUREA · Efeitos") }
        compose.waitUntil(15000) { store.project.title == "AUREA · Efeitos" && !store.projectOperationBusy }
        compose.runOnIdle { store.select(store.engineForStress.addText("AUREA")) }
        compose.waitUntil(10000) { store.textDetail != null && store.layers.size == 1 }
        compose.runOnIdle {
            store.effectPrefs.clearRecents()
            store.effectPrefs.favoriteRefs.toList().forEach { store.effectPrefs.toggleFavorite(it) }
            store.effectPrefs.updateQuickPage(0)
        }
        val captions = effectCardId(EffectTool.Captions.typeId)
        val mask = effectCardId(EffectTool.Mask.typeId)
        val vhsId = effectTypeId("aurea.glitch.vhs")
        val vhs = effectCardId(vhsId)

        // Início: ✕ · título · 🔍, Recomendados e categorias; sem recentes nem favoritos a faixa some.
        compose.runOnIdle { showBrowser = true }
        compose.waitUntil(5000) { exists("effects.close") }
        compose.onNodeWithTag("effects.search").assertIsDisplayed()

        compose.onNodeWithTag("effects.quick").assertDoesNotExist()
        capture("fx-add-home")

        // Legendas abre pela barra inferior. As ferramentas que continuam no catálogo ainda abrem em um toque.
        compose.onNodeWithTag("effects.card.$captions").assertDoesNotExist()
        compose.onNodeWithTag("effects.home").performScrollToNode(hasTestTag("effects.category.matte"))
        compose.onNodeWithTag("effects.category.matte").performClick()
        compose.onNodeWithTag("effects.back").assertIsDisplayed()
        compose.onNodeWithTag("effects.search").assertIsDisplayed()
        compose.onNodeWithTag("effects.grid").performScrollToNode(hasTestTag("effects.card.$mask"))
        compose.onNodeWithTag("effects.card.$mask").performClick()
        compose.waitUntil(5000) { opened == EffectTool.Mask }
        compose.onNodeWithTag("effects.close").assertDoesNotExist()

        // Reaberto: a ferramenta está em Recentes.
        compose.runOnIdle { showBrowser = true }
        compose.waitUntil(5000) { exists("effects.close") }
        compose.onNodeWithTag("effects.recent.$mask").assertIsDisplayed()

        // Glitch → VHS → detalhe → a estrela favorita o efeito base; ✕ fecha o detalhe.
        compose.onNodeWithTag("effects.home").performScrollToNode(hasTestTag("effects.category.glitch"))
        compose.onNodeWithTag("effects.category.glitch").performClick()
        compose.onNodeWithTag("effects.grid").performScrollToNode(hasTestTag("effects.card.$vhs"))
        compose.onNodeWithTag("effects.options.$vhs").performClick()
        compose.waitUntil(5000) { exists("effects.detail.favorite.$vhs") }
        compose.onNodeWithTag("effects.detail.favorite.$vhs").performScrollTo().performTouchInput { click() }
        compose.runOnIdle { assertTrue(store.effectPrefs.isFavorite(vhsId)) }
        capture("fx-detail-vhs")
        compose.onNodeWithTag("effects.detail.close").performTouchInput { click() }
        compose.waitUntil(5000) { !exists("effects.detail") }
        compose.onNodeWithTag("effects.back").performClick()

        // Favoritos: a página depois de Recentes. Toque longo abre o detalhe; toque adiciona e fecha.
        compose.onNodeWithTag("effects.home").performScrollToNode(hasTestTag("effects.quick"))
        if (!exists("effects.favorite.$vhs")) compose.onNodeWithTag("effects.quick").performTouchInput { swipeLeft() }
        compose.waitUntil(5000) { exists("effects.favorite.$vhs") }
        compose.onNodeWithTag("effects.quick.page.1").assertIsSelected()
        compose.onNodeWithTag("effects.favorite.$vhs").performTouchInput { longClick() }
        compose.waitUntil(5000) { exists("effects.detail") }
        compose.onNodeWithTag("effects.detail.close").performClick()
        compose.waitUntil(5000) { !exists("effects.detail") }
        capture("fx-add-favorites")
        compose.onNodeWithTag("effects.favorite.$vhs").performClick()
        compose.waitUntil(5000) { store.effects.any { it.typeId == vhsId } }
        compose.onNodeWithTag("effects.close").assertDoesNotExist()

        // Variação: Cor e luz → Correção de cor → detalhe → 1º preset. Adiciona com o
        // preset, grava "efeito/preset" nos recentes e desfaz num passo só.
        val colorGradeId = effectTypeId("aurea.color.grade")
        val colorGrade = effectCardId(colorGradeId)
        compose.runOnIdle { showBrowser = true }
        compose.waitUntil(5000) { exists("effects.close") }
        // O VHS já está na camada: sai dos Recomendados.
        compose.onNodeWithTag("effects.featured.$vhs").assertDoesNotExist()
        compose.onNodeWithTag("effects.home").performScrollToNode(hasTestTag("effects.category.color_light"))
        compose.onNodeWithTag("effects.category.color_light").performClick()
        compose.onNodeWithTag("effects.grid").performScrollToNode(hasTestTag("effects.card.$colorGrade"))
        compose.onNodeWithTag("effects.options.$colorGrade").performClick()
        compose.waitUntil(5000) { exists("effects.detail.variant.$colorGrade.0") }
        capture("fx-detail-variations")
        val before = store.effects.size
        compose.onNodeWithTag("effects.detail.variant.$colorGrade.0").performScrollTo().performTouchInput { click() }
        compose.waitUntil(8000) { store.effects.any { it.typeId == colorGradeId } }
        compose.runOnIdle { assertEquals(EffectRef(colorGradeId, 0), store.effectPrefs.recentRefs.first()) }
        compose.waitForIdle()
        Thread.sleep(1500)   // o preset entra no quadro seguinte do motor e o grupo de desfazer fecha
        compose.runOnIdle { store.undo() }
        compose.waitUntil(8000) { store.effects.none { it.typeId == colorGradeId } && store.effects.size == before }

        // Busca: vazia mostra as etiquetas; a etiqueta vira ficha e filtra; ✕ limpa tudo.
        compose.runOnIdle { showBrowser = true }
        compose.waitUntil(5000) { exists("effects.close") }
        compose.onNodeWithTag("effects.search").performClick()
        compose.waitUntil(5000) { exists("effects.search.tag.glitch") }
        capture("fx-search-tags")
        compose.onNodeWithTag("effects.search.tag.glitch").performScrollTo().performClick()
        compose.waitUntil(5000) { exists("effects.search.chip.glitch") }
        compose.onNodeWithTag("effects.search.results").performScrollToNode(hasTestTag("effects.result.$vhs"))
        compose.onNodeWithTag("effects.search.clear").performClick()
        compose.waitUntil(5000) { !exists("effects.search.chip.glitch") && exists("effects.search.tag.glitch") }
        // Em qualquer idioma: "subtitles" acha as Legendas automáticas.
        compose.onNodeWithTag("effects.search.field").performTextInput("subtitles")
        compose.waitUntil(5000) { exists("effects.result.$captions") }
        compose.onNodeWithTag("effects.search.field").performTextReplacement("zzzz-no-such-effect")
        compose.waitUntil(5000) { !exists("effects.result.$captions") }
        capture("fx-search")
        compose.onNodeWithTag("effects.search.back").performClick()

        // Recomendado → detalhe; a etiqueta do detalhe abre a busca com a ficha.
        compose.onNodeWithTag("effects.home").performScrollToNode(tagPrefix("effects.featured."))
        val recommendedTag = checkNotNull(compose.onAllNodes(tagPrefix("effects.featured.")).onFirst()
            .fetchSemanticsNode().config.getOrNull(SemanticsProperties.TestTag))
        compose.onNodeWithTag(recommendedTag.replace("effects.featured.", "effects.options.")).performClick()
        compose.waitUntil(5000) { exists("effects.detail") }
        compose.onAllNodes(tagPrefix("effects.detail.tag.")).onFirst().performClick()
        compose.waitUntil(5000) { compose.onAllNodes(tagPrefix("effects.search.chip.")).fetchSemanticsNodes().isNotEmpty() }
        compose.onNodeWithTag("effects.detail").assertDoesNotExist()
        compose.onNodeWithTag("effects.search.back").performClick()
        compose.onNodeWithTag("effects.close").performClick()
        compose.waitUntil(5000) { !exists("effects.close") }
        compose.runOnIdle { assertEquals(1, store.effects.count { it.typeId == vhsId }) }
    }
}
