package com.aurea.aurea.editor

import org.junit.Assert.assertEquals
import org.junit.Test

class AddBar033Test {
    @Test fun allDestinationsShareOneBarInOrder() {
        assertEquals(
            listOf(
                AddTab.Shape, AddTab.Media, AddTab.Audio, AddTab.Text, AddTab.Element,
                AddTab.TextPresets, AddTab.Model3D, AddTab.Draw, AddTab.Vector,
            ),
            ADD_BAR_TABS,
        )
        assertEquals(AddTab.entries.toSet(), ADD_BAR_TABS.toSet())
    }
}
