package com.aurea.aurea.editor

import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertNotNull
import org.junit.Test

class AddBar033Test {
    @Test fun allDestinationsShareOneBarInOrder() {
        assertEquals(
            listOf(
                AddTab.Shape, AddTab.Media, AddTab.Audio, AddTab.Text, AddTab.Element,
                AddTab.Model3D,
            ),
            ADD_BAR_TABS,
        )
        // O que saiu da barra continua com lugar: dentro de Elemento.
        assertEquals(AddTab.entries.toSet(), ADD_BAR_TABS.toSet() + ADD_IN_ELEMENT)
    }

    @Test fun cameraAndNullAreInTheBarAndPresetsAreNot() {
        val bar = AppCustomization.ADD_BAR_DEFAULT
        assertEquals(ADD_BAR_TABS.map { it.name } + listOf(ADD_BAR_CAMERA, ADD_BAR_NULL, ADD_BAR_CAPTIONS), bar - ADD_BAR_MOCKUPS)
        // 01/2027: Modelos logo depois de Elemento.
        assertEquals(bar.indexOf(AddTab.Element.name) + 1, bar.indexOf(ADD_BAR_MOCKUPS))
        for (tab in ADD_IN_ELEMENT) assertFalse(tab.name in bar)
        for (id in bar) assertNotNull(id, addBarLabel(id))
    }
}
