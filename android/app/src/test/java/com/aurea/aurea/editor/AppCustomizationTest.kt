package com.aurea.aurea.editor

import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertTrue
import org.junit.Test

/** 1.1.5: Personalizar o app — conciliação do esquema, gravação e efeito nas barras. */
class AppCustomizationTest {

    private fun roundTrip(c: AppCustomization): AppCustomization {
        val saved = c.encode()
        return AppCustomization.decode { saved[it] }
    }

    @Test fun nothingSavedIsTodaysLayout() {
        val c = AppCustomization.decode { null }
        assertTrue(c.isDefault)
        assertEquals(AppCustomization.DEFAULT, c)
        // A barra de adicionar de hoje: ADD_BAR_TABS com Legendas depois de Elemento.
        val today = ADD_BAR_TABS.flatMap { if (it == AddTab.Element) listOf(it.name, ADD_BAR_CAPTIONS) else listOf(it.name) }
        assertEquals(today, c.addBar.visible)
        assertEquals(AppCustomization.TRANSPORT_DEFAULT, c.transport.visible)
    }

    @Test fun defaultToolOrderKeepsEveryLayerGrid() {
        // Ordenar pela ordem padrão não muda a grade de nenhum tipo de camada.
        val order = ButtonOrder(AppCustomization.LAYER_TOOLS_DEFAULT)
        val pc = com.aurea.aurea.ui.platform.PlatformFeatures.desktopAe
        try {
            for (desktop in listOf(false, true)) {
                com.aurea.aurea.ui.platform.PlatformFeatures.desktopAe = desktop
                for (kind in 0..15) {
                    for (flags in 0 until 4) {
                        val l = PanelLayer(1, kind, false, 0, 10, adjustment = flags and 1 != 0,
                            cutTransition = flags and 2 != 0, effectCount = 1)
                        val spec = layerPanelSpec(l)
                        val tools = (spec.row2 + spec.row3).filterNotNull()
                        assertEquals("tipo $kind", tools, order.arrange(tools) { it.tag })
                    }
                }
            }
        } finally {
            com.aurea.aurea.ui.platform.PlatformFeatures.desktopAe = pc
        }
        // Todo LayerSlot tem lugar na ordem.
        assertEquals(LayerSlot.entries.map { it.tag }.toSet(), AppCustomization.LAYER_TOOLS_DEFAULT.toSet())
    }

    @Test fun roundTripKeepsEverything() {
        val c = AppCustomization(
            addBar = ButtonOrder(AppCustomization.ADD_BAR_DEFAULT.reversed(), setOf("Audio", "Captions")),
            layerTools = ButtonOrder(AppCustomization.LAYER_TOOLS_DEFAULT).move("effects", -9),
            transport = ButtonOrder(AppCustomization.TRANSPORT_DEFAULT, setOf("marker")),
            buttonSize = ButtonSize.Large,
            showLabels = false,
        )
        assertEquals(c, roundTrip(c))
        assertFalse(c.isDefault)
        assertEquals("1", c.encode()[AppCustomization.KEY_SCHEMA])
    }

    @Test fun unknownIdsAreIgnoredAndMissingIdsReturnInDefaultPlace() {
        val defaults = listOf("a", "b", "c", "d", "e")
        // "x" saiu do app; "c" e "e" são botões novos desta versão.
        val merged = AppCustomization.mergeOrder(listOf("d", "x", "b", "a", "b"), defaults)
        // c entra depois de b (o vizinho que o precede na ordem padrão); e depois de d.
        assertEquals(listOf("d", "e", "b", "c", "a"), merged)
        // Nada salvo: a ordem padrão.
        assertEquals(defaults, AppCustomization.mergeOrder(emptyList(), defaults))
        // Primeiro da ordem padrão faltando: vai para o começo.
        assertEquals(listOf("a", "c", "b"), AppCustomization.mergeOrder(listOf("c", "b"), listOf("a", "b", "c")))
    }

    @Test fun futureVersionButtonAppearsAutomatically() {
        // Gravado por uma versão sem "Vector" e com um id que não existe mais.
        val saved = mapOf(
            AppCustomization.KEY_SCHEMA to "1",
            AppCustomization.KEY_ADD_ORDER to "Media,Shape,Audio,Text,Element,Captions,TextPresets,Model3D,Draw,Old",
            AppCustomization.KEY_ADD_HIDDEN to "Old,Draw",
        )
        val c = AppCustomization.decode { saved[it] }
        assertEquals(
            listOf("Media", "Shape", "Audio", "Text", "Element", "Captions", "TextPresets", "Model3D", "Draw", "Vector"),
            c.addBar.order,
        )
        assertEquals(setOf("Draw"), c.addBar.hidden)
        assertTrue(c.layerToolsDefault)
        assertTrue(c.transportDefault)
        assertEquals(ButtonSize.Normal, c.buttonSize)
        assertTrue(c.showLabels)
    }

    @Test fun playCannotBeHiddenEvenIfSaved() {
        val saved = mapOf(
            AppCustomization.KEY_SCHEMA to "1",
            AppCustomization.KEY_TRANSPORT_HIDDEN to "play,undo",
        )
        val c = AppCustomization.decode { saved[it] }
        assertEquals(setOf("undo"), c.transport.hidden)
        assertEquals(c.transport, c.transport.setVisible("play", false, AppCustomization.TRANSPORT_LOCKED))
    }

    @Test fun lastVisibleButtonStays() {
        var o = ButtonOrder(listOf("a", "b"))
        o = o.setVisible("a", false)
        assertEquals(listOf("b"), o.visible)
        assertEquals(o, o.setVisible("b", false))
        assertEquals(listOf("a", "b"), o.setVisible("a", true).visible)
        // Tudo escondido no que foi gravado: volta a mostrar.
        val saved = mapOf(AppCustomization.KEY_SCHEMA to "1",
            AppCustomization.KEY_ADD_HIDDEN to AppCustomization.ADD_BAR_DEFAULT.joinToString(","))
        assertTrue(AppCustomization.decode { saved[it] }.addBar.hidden.isEmpty())
    }

    @Test fun moveUpDownAndDrag() {
        val o = ButtonOrder(listOf("a", "b", "c"))
        assertEquals(listOf("b", "a", "c"), o.move("a", 1).order)
        assertEquals(o, o.move("a", -1))
        assertEquals(o, o.move("c", 1))
        assertEquals(listOf("c", "a", "b"), o.moveTo("c", "a").order)
        assertEquals(listOf("b", "c", "a"), o.moveIndex(0, 2).order)
    }

    @Test fun arrangeHidesAndReorders() {
        val o = ButtonOrder(listOf("effects", "colorFill", "mask", "edit"), setOf("mask"))
        val tools = listOf(LayerSlot.ColorFill, LayerSlot.Mask, LayerSlot.Edit, LayerSlot.Effects)
        assertEquals(listOf(LayerSlot.Effects, LayerSlot.ColorFill, LayerSlot.Edit), o.arrange(tools) { it.tag })
    }

    @Test fun transportGroupsMatchTodaysBar() {
        val (start, center, end) = AppCustomization.transportGroups(AppCustomization.TRANSPORT_DEFAULT)
        assertEquals(listOf("undo", "redo", "quality"), start)
        assertEquals(listOf("previous", "play", "next"), center)
        assertEquals(listOf("marker", "copyPaste", "viewModes"), end)
        // Play no começo: o resto vai para a direita; ⇤ escondido sai do centro.
        val (s2, c2, e2) = AppCustomization.transportGroups(listOf("play", "next", "undo", "marker"))
        assertEquals(emptyList<String>(), s2)
        assertEquals(listOf("play", "next"), c2)
        assertEquals(listOf("undo", "marker"), e2)
    }

    @Test fun badValuesFallBack() {
        val saved = mapOf(AppCustomization.KEY_SCHEMA to "7", AppCustomization.KEY_SIZE to "huge",
            AppCustomization.KEY_LABELS to "0", AppCustomization.KEY_TOOLS_ORDER to " ,,effects, ")
        val c = AppCustomization.decode { saved[it] }
        assertEquals(ButtonSize.Normal, c.buttonSize)
        assertFalse(c.showLabels)
        // Só "effects" salvo (com lixo em volta): os outros voltam cada um no lugar padrão.
        assertEquals(AppCustomization.LAYER_TOOLS_DEFAULT, c.layerTools.order)
    }
}
