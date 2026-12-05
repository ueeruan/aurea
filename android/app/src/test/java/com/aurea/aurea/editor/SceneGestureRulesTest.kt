package com.aurea.aurea.editor

import org.junit.Assert.assertEquals
import org.junit.Test

class SceneGestureRulesTest {
    @Test fun tappingTheSelectedObjectAgainReleasesIt() {
        assertEquals(SceneGestureRules.TAP_DESELECT, SceneGestureRules.tap(primary = 7L, selectionSize = 1, picked = 7L))
        assertEquals(SceneGestureRules.TAP_SELECT, SceneGestureRules.tap(primary = null, selectionSize = 0, picked = 7L))
        assertEquals(SceneGestureRules.TAP_SELECT, SceneGestureRules.tap(primary = 3L, selectionSize = 1, picked = 7L))
        // Vários escolhidos: o toque deixa só ele (não solta).
        assertEquals(SceneGestureRules.TAP_SELECT, SceneGestureRules.tap(primary = 7L, selectionSize = 2, picked = 7L))
        assertEquals(SceneGestureRules.TAP_EMPTY, SceneGestureRules.tap(primary = 7L, selectionSize = 1, picked = null))
    }
}
