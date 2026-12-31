package com.aurea.aurea.editor

import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertTrue
import org.junit.Test

/**
 * Omega fundação (F6): a geometria da referência no telefone em retrato — topo
 * 42, transporte 46, zona inferior em repouso e prévia no espaço restante.
 * O inspetor aberto amplia a zona sem encobrir a régua nem a camada em foco.
 */
class EditorLayoutTest {
    private val phones = listOf(640f, 700f, 760f, 780f, 844f, 900f, 960f)
    private val allContents = SheetContent.entries
    private fun defaultZone(height: Float, content: SheetContent): Float {
        val wanted = when (content) {
            SheetContent.Panel -> 452f
            SheetContent.Adding -> 458f
            else -> 284f
        }
        return minOf(wanted, height - 88f - 96f)
    }

    @Test fun barsHaveTheReferenceHeights() {
        assertEquals(42f, EditorLayout.TOP_BAR, 0f)
        assertEquals(46f, EditorLayout.TRANSPORT, 0f)
        assertEquals(284f, EditorLayout.bottomZone(), 0f)
        assertEquals(200f, EditorLayout.layerPanel(), 0f)
        // A faixa de foco é régua 42 + linha 32 + folga 10.
        assertEquals(EditorLayout.TIMELINE_FOCUS, EditorLayout.timelineFocus(), 0f)
        assertEquals(42f + 32f + 10f, EditorLayout.timelineFocus(), 0f)
    }

    @Test fun defaultPreviewReservesMoreSpaceForTheOpenInspectorAndLibrary() {
        for (h in phones) {
            for (content in allContents) {
                val m = EditorLayout.solve(h, content, false, 375f, 9f / 16f)
                val zone = defaultZone(h, content)
                assertEquals("$content preview at $h", h - 88f - zone, m.preview, 0.01f)
            }
            // O aspecto do projeto não mexe na prévia.
            assertEquals(h - 372f, EditorLayout.solve(h, SheetContent.None, false, 375f, 16f / 9f).preview, 0.01f)
        }
    }

    // 0.3.3 recursos: a divisa palco/timeline voltou (arrastar o transporte).
    @Test fun dividerRaisesTheTimelineAndThePanelFollowsItUp() {
        for (h in phones) {
            val p = h - 372f - 100f   // a timeline subiu 100
            val bar = EditorLayout.solve(h, SheetContent.AddBar, false, preferred = p)
            assertEquals(p, bar.preview, 0.01f)
            assertEquals(384f, bar.zone, 0.01f)
            assertEquals(314f, bar.timeline, 0.01f)
            assertEquals(EditorLayout.ADD_BAR, bar.sheet, 0.01f)
            assertEquals(h, bar.total, 0.01f)
            val dock = EditorLayout.solve(h, SheetContent.Dock, false, preferred = p)
            assertEquals(p, dock.preview, 0.01f)
            assertEquals(200f, dock.sheet, 0.01f)
            for (content in listOf(SheetContent.Panel, SheetContent.Curve)) {
                val m = EditorLayout.solve(h, content, false, preferred = p)
                val zone = maxOf(384f, defaultZone(h, content))
                assertEquals("$content preview", h - 88f - zone, m.preview, 0.01f)
                assertTrue(m.overlay)
                assertEquals("$content sheet", zone - 84f, m.sheet, 0.01f)
                assertEquals("$content visible", 84f, m.visibleTimeline, 0.01f)
                assertEquals(h, m.total, 0.01f)
            }
        }
    }

    // 0.3.4 painéis: em qualquer altura da divisa e da fonte, o painel aberto deixa à
    // vista só a régua, a linha em foco e a folga.
    @Test fun openPanelAlwaysEndsJustBelowTheFocusedRow() {
        for (h in phones) for (font in listOf(1f, 1.3f, 2f)) for (pref in listOf(0f, 120f, h - 368f - 200f, h - 368f + 60f)) {
            for (content in listOf(SheetContent.Panel, SheetContent.Curve)) {
                val m = EditorLayout.solve(h, content, false, preferred = pref, fontScale = font)
                val label = "$h $font $pref $content"
                assertTrue(label, m.overlay)
                // 0.3.6: até o teto do painel; passando dele, a timeline fica com o resto.
                assertEquals(label, maxOf(EditorLayout.timelineFocus(font), m.zone - EditorLayout.panelMax(font)), m.visibleTimeline, 0.01f)
                assertTrue(label, m.sheet > 0f)
                assertTrue(label, m.sheet <= EditorLayout.panelMax(font) + 0.01f)
                assertEquals(label, h, m.total, 0.01f)
            }
        }
    }

    // 0.3.6: com a divisa no alto o painel não passa do teto (era a zona inteira).
    @Test fun tallZonesCapThePanelAndGiveTheRestToTheTimeline() {
        val h = 960f
        val m = EditorLayout.solve(h, SheetContent.Panel, false, preferred = 120f)
        assertTrue(m.overlay)
        assertEquals(EditorLayout.panelMax(), m.sheet, 0.01f)
        assertEquals(m.zone - EditorLayout.panelMax(), m.visibleTimeline, 0.01f)
        assertTrue(m.visibleTimeline > EditorLayout.timelineFocus())
        assertEquals(h, m.total, 0.01f)
        assertEquals(368f, EditorLayout.solve(h, SheetContent.Panel, false).sheet, 0.01f)
    }

    @Test fun dividerLowersTheTimelineButPanelsGetTheWholeZone() {
        for (h in phones) {
            val p = h - 372f + 60f   // a timeline desceu 60
            val bar = EditorLayout.solve(h, SheetContent.AddBar, false, preferred = p)
            assertEquals(p, bar.preview, 0.01f)
            assertEquals(224f, bar.zone, 0.01f)
            assertEquals(154f, bar.timeline, 0.01f)
            assertEquals(EditorLayout.ADD_BAR, bar.sheet, 0.01f)
            assertEquals(h, bar.total, 0.01f)
            // Painel e adicionar abertos precisam da zona inteira (como na 0.3.2): a prévia
            // devolve o espaço enquanto estão abertos, inclusive a altura extra do inspetor.
            for (content in listOf(SheetContent.Dock, SheetContent.Panel, SheetContent.Curve, SheetContent.Adding)) {
                val m = EditorLayout.solve(h, content, false, preferred = p)
                val zone = defaultZone(h, content)
                assertEquals("$content preview", h - 88f - zone, m.preview, 0.01f)
                assertEquals("$content zone", zone, m.zone, 0.01f)
                assertEquals(h, m.total, 0.01f)
            }
            assertEquals(368f, EditorLayout.solve(h, SheetContent.Panel, false, preferred = p).sheet, 0.01f)
        }
    }

    @Test fun dividerIsClampedBetweenTheFloorsAndZeroMeansAutomatic() {
        for (h in phones) {
            val ws = h - EditorLayout.TOP_BAR - EditorLayout.TRANSPORT
            assertEquals(ws - EditorLayout.ZONE_MIN, EditorLayout.maxPreview(h), 0.01f)
            val tall = EditorLayout.solve(h, SheetContent.AddBar, false, preferred = 10_000f)
            assertEquals(EditorLayout.maxPreview(h), tall.preview, 0.01f)
            assertEquals(EditorLayout.TIMELINE_MIN, tall.timeline, 0.01f)
            val short = EditorLayout.solve(h, SheetContent.None, false, preferred = 1f)
            assertEquals(EditorLayout.PREVIEW_MIN, short.preview, 0.01f)
            assertEquals(h, short.total, 0.01f)
            assertEquals(h - 372f, EditorLayout.solve(h, SheetContent.AddBar, false, preferred = 0f).preview, 0.01f)
        }
        // Telas curtas com a divisa: as zonas continuam dentro da janela.
        for (height in listOf(240f, 320f, 480f, 568f)) for (content in allContents) for (pref in listOf(1f, 200f, 10_000f)) {
            val m = EditorLayout.solve(height, content, false, preferred = pref)
            assertTrue(m.preview > 0f && m.timeline >= 0f && m.sheet >= 0f)
            assertEquals(height, m.total, .01f)
            if (m.overlay) assertTrue(m.sheet <= m.timeline)
        }
    }

    @Test fun withoutLayerTheTimelineAndTheAddBarShareTheZone() {
        for (h in phones) {
            val bar = EditorLayout.solve(h, SheetContent.AddBar, false)
            assertFalse(bar.overlay)
            assertEquals(214f, bar.timeline, 0.01f)
            assertEquals(EditorLayout.ADD_BAR, bar.sheet, 0.01f)
            assertEquals(284f, bar.zone, 0.01f)
            assertEquals(h, bar.total, 0.01f)
            val none = EditorLayout.solve(h, SheetContent.None, false)
            assertEquals(284f, none.timeline, 0.01f)
            assertEquals(0f, none.sheet, 0.01f)
        }
    }

    @Test fun withLayerThePanelLeavesTheFocusedTimelineRowVisible() {
        for (h in phones) for (content in listOf(SheetContent.Dock, SheetContent.Panel, SheetContent.Curve)) {
            val m = EditorLayout.solve(h, content, false)
            assertTrue("$content overlay", m.overlay)
            val height = defaultZone(h, content) - 84f
            assertEquals("$content timeline", height + 84f, m.timeline, 0.01f)
            assertEquals("$content sheet", height, m.sheet, 0.01f)
            assertEquals("$content visible", 84f, m.visibleTimeline, 0.01f)
            assertEquals("$content obscured", height, m.obscuredTimeline, 0.01f)
            assertEquals(h, m.total, 0.01f)
        }
    }

    @Test fun stackedSheetsStayInsideTheZone() {
        for (h in phones) {
            val batch = EditorLayout.solve(h, SheetContent.Batch, false)
            assertEquals(12f + 120f, batch.sheet, 0.01f)
            assertEquals(284f - 132f, batch.timeline, 0.01f)
            val adding = EditorLayout.solve(h, SheetContent.Adding, false)
            assertEquals(defaultZone(h, SheetContent.Adding), adding.zone, 0.01f)
            assertTrue(adding.timeline >= 0f)
        }
    }

    @Test fun addingKeepsTheBarAndLeavesATimelineStripAboveTheLibrary() {
        for (h in phones) {
            val adding = EditorLayout.solve(h, SheetContent.Adding, false)
            assertFalse(adding.overlay)
            assertEquals(EditorLayout.ADD_BAR, adding.sheet, 0.01f)
            assertEquals(minOf(340f, adding.timeline - 48f), EditorLayout.addContent(adding), 0.01f)
            assertTrue(adding.timeline - EditorLayout.addContent(adding) >= 48f)
        }
    }

    @Test fun largerFontsGrowThePanelAndTheZone() {
        val m = EditorLayout.solve(900f, SheetContent.Panel, false, fontScale = 1.5f)
        assertEquals(103f, EditorLayout.timelineFocus(1.5f), 0.01f)
        assertEquals(388f, m.sheet, 0.01f)
        assertEquals(491f, m.timeline, 0.01f)
        assertEquals(103f, m.visibleTimeline, 0.01f)
        assertEquals(900f - 42f - 46f - 491f, m.preview, 0.01f)
        assertTrue(EditorLayout.layerPanel(2f) > EditorLayout.layerPanel())
    }

    @Test fun shortScreensAndLargeFontsKeepEveryZoneInsideTheWindow() {
        for (height in listOf(240f, 320f, 480f, 568f, 720f, 960f)) {
            for (content in allContents) for (font in listOf(1f, 1.3f, 2f)) {
                val m = EditorLayout.solve(height, content, false, 320f, 9f / 16f, fontScale = font)
                assertTrue(m.preview > 0f && m.timeline >= 0f && m.sheet >= 0f)
                assertEquals(height, m.total, .01f)
                if (m.overlay) assertTrue(m.sheet <= m.timeline)
            }
        }
    }

    // 20/12/2026 (pedido dos usuários): o painel de baixo ajustável, só no fluxo novo (fixedPreview).
    private val overlays = listOf(SheetContent.Dock, SheetContent.Panel, SheetContent.Curve)

    @Test fun openingTheAdjustablePanelKeepsThePreview() {
        assertTrue(EditorLayout.PANEL_DEFAULT in EditorLayout.PANEL_MIN..EditorLayout.PANEL_MAX)
        for (h in phones) {
            val rest = EditorLayout.solve(h, SheetContent.AddBar, false, fixedPreview = true)
            assertEquals(EditorLayout.PANEL_DEFAULT + 84f, rest.zone, 0.01f)
            assertEquals(h, rest.total, 0.01f)
            for (content in overlays) {
                val m = EditorLayout.solve(h, content, false, fixedPreview = true)
                assertEquals("$content preview at $h", rest.preview, m.preview, 0.01f)
                assertEquals("$content sheet at $h", EditorLayout.PANEL_DEFAULT, m.sheet, 0.01f)
                assertEquals("$content visible at $h", 84f, m.visibleTimeline, 0.01f)
                assertEquals(h, m.total, 0.01f)
            }
        }
    }

    @Test fun chosenPanelHeightGivesThePreviewWhatItLetsGo() {
        for (h in phones) for (p in listOf(150f, 200f, 260f)) {
            val rest = EditorLayout.solve(h, SheetContent.None, false, fixedPreview = true, panelPreferred = p)
            assertEquals("$h $p", h - 88f - p - 84f, rest.preview, 0.01f)
            for (content in overlays) {
                val m = EditorLayout.solve(h, content, false, fixedPreview = true, panelPreferred = p)
                assertEquals("$content $h $p", p, m.sheet, 0.01f)
                assertEquals("$content $h $p", rest.preview, m.preview, 0.01f)
            }
        }
    }

    @Test fun panelHeightIsClampedBetweenOneRowAndAVisiblePreview() {
        for (h in phones) for (font in listOf(1f, 1.5f)) {
            val low = EditorLayout.solve(h, SheetContent.Panel, false, fixedPreview = true, panelPreferred = 10f, fontScale = font)
            assertEquals("$h $font", EditorLayout.panelMin(font), low.sheet, 0.01f)
            val high = EditorLayout.solve(h, SheetContent.Panel, false, fixedPreview = true, panelPreferred = 10_000f, fontScale = font)
            assertEquals("$h $font", EditorLayout.panelCeiling(h, font), high.sheet, 0.01f)
            val ws = h - 88f
            assertTrue("$h $font preview ${high.preview}", high.preview >= minOf(EditorLayout.PREVIEW_MIN, ws * 0.25f) - 0.01f)
            assertTrue(high.sheet <= EditorLayout.panelMax(font) + 0.01f)
            assertEquals(h, high.total, 0.01f)
        }
        // Telas curtas: tudo continua dentro da janela.
        for (height in listOf(240f, 320f, 480f, 568f)) for (content in allContents) for (p in listOf(0f, 1f, 300f, 10_000f)) {
            val m = EditorLayout.solve(height, content, false, fixedPreview = true, panelPreferred = p)
            assertTrue(m.preview > 0f && m.timeline >= 0f && m.sheet >= 0f)
            assertEquals(height, m.total, .01f)
            if (m.overlay) assertTrue(m.sheet <= m.timeline)
        }
    }

    @Test fun dividerStillWorksNextToTheAdjustablePanel() {
        for (h in phones) {
            val automatic = h - 88f - EditorLayout.PANEL_DEFAULT - 84f
            // Divisa para cima (mais timeline): com o painel aberto ele sobe até a linha em foco.
            val up = automatic - 80f
            val m = EditorLayout.solve(h, SheetContent.Panel, false, preferred = up, fixedPreview = true)
            assertEquals(up, m.preview, 0.01f)
            assertEquals(minOf(m.zone - 84f, EditorLayout.panelMax()), m.sheet, 0.01f)
            // Divisa para baixo (prévia maior): sem painel fica; com painel a prévia devolve o espaço.
            val down = automatic + 40f
            assertEquals(down, EditorLayout.solve(h, SheetContent.AddBar, false, preferred = down, fixedPreview = true).preview, 0.01f)
            assertEquals(automatic, EditorLayout.solve(h, SheetContent.Dock, false, preferred = down, fixedPreview = true).preview, 0.01f)
        }
    }

    @Test fun classicLayoutIgnoresThePanelPreference() {
        for (h in phones) for (content in allContents) {
            assertEquals(EditorLayout.solve(h, content, false), EditorLayout.solve(h, content, false, panelPreferred = 150f))
        }
    }

    @Test fun fullscreenIsPreviewAndTransportOnly() {
        val m = EditorLayout.solve(780f, SheetContent.Panel, true)
        assertEquals(780f - EditorLayout.TRANSPORT, m.preview, 0.01f)
        assertEquals(0f, m.timeline + m.sheet + m.topBar, 0.01f)
    }

    @Test fun moreToolsScrollWithoutAddingAnotherRow() {
        assertEquals(listOf(4), dockRows(4))
        assertEquals(listOf(5), dockRows(5))
        assertEquals(listOf(6), dockRows(6))
        assertEquals(listOf(7), dockRows(7))
        assertEquals(listOf(8), dockRows(8))
    }

    // "A UI inteira sumiu" no tablet: em pé (iPad 11"/13", tablets Android de
    // 800–1032 dp) o editor usa o layout do celular; o largo é só paisagem.
    private val portraitTablets = listOf(744f to 1089f, 820f to 1136f, 834f to 1150f, 800f to 1208f,
        1024f to 1322f, 1032f to 1332f, 1280f to 1700f)

    @Test fun portraitTabletsUseThePhoneLayoutAndLandscapeUsesTheWideOne() {
        for ((w, h) in portraitTablets) {
            assertTrue("$w x $h is portrait: phone layout", !EditorLayout.isWide(w, h))
            assertTrue("$h x $w is landscape: wide layout", EditorLayout.isWide(h, w))
        }
        // Celular em pé nunca é largo; deitado (≥ 600) é.
        assertTrue(!EditorLayout.isWide(390f, 780f))
        assertTrue(EditorLayout.isWide(844f, 390f))
        assertTrue(EditorLayout.isWide(560f, 320f))
        // Janela quadrada (Stage Manager / multitarefa): empilhado.
        assertTrue(!EditorLayout.isWide(1000f, 1000f))
    }

    @Test fun portraitTabletZonesAreAllVisibleAndFillTheScreen() {
        for ((w, h) in portraitTablets) for (content in allContents) for (aspect in listOf(0f, 9f / 16f, 16f / 9f, 1f)) {
            val m = EditorLayout.solve(h, content, false, w - 16f, aspect)
            val label = "$w x $h $content aspect $aspect"
            assertEquals(label, EditorLayout.TOP_BAR, m.topBar, 0.01f)
            assertEquals(label, EditorLayout.TRANSPORT, m.transport, 0.01f)
            val zone = defaultZone(h, content)
            assertEquals(label, h - 88f - zone, m.preview, 0.01f)
            assertEquals(label, zone, m.zone, 0.01f)
            assertEquals(label, h, m.total, 0.01f)
        }
    }

    @Test fun landscapeTabletWideZonesStayPositive() {
        for ((w, h) in portraitTablets) {
            // Deitado: largura = h, altura = w.
            val timeline = EditorLayout.wideTimeline(w)
            val preview = w - EditorLayout.TOP_BAR - EditorLayout.TRANSPORT - EditorLayout.STRIP - timeline - EditorLayout.ADD_BAR
            assertTrue("timeline $timeline", timeline in 88f..280f)
            assertTrue("preview $preview at $h x $w", preview >= EditorLayout.PREVIEW_MIN)
            val sheet = EditorLayout.wideSheetWidth(h)
            assertTrue("sheet $sheet", sheet in 240f..460f && h - sheet > 400f)
        }
    }
}
