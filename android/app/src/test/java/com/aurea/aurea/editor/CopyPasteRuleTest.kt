package com.aurea.aurea.editor

import org.junit.Assert.assertFalse
import org.junit.Assert.assertTrue
import org.junit.Test

/** 1.2.4 (Discord, itens 4 e 5): quando o botão Copiar e colar da barra vale. */
class CopyPasteRuleTest {

    @Test fun emptyProjectWithNothingCopiedStaysOff() {
        assertFalse(CopyPasteRule.usable(selected = 0, clipboard = 0, layers = 0))
    }

    @Test fun copiedLayersOpenTheMenuWithoutSelection() {
        // Item 4: copiou num grupo ou noutro projeto e quer colar fora, sem nada escolhido.
        assertTrue(CopyPasteRule.usable(selected = 0, clipboard = 1, layers = 0))
        assertTrue(CopyPasteRule.usable(selected = 0, clipboard = 1 or 2 or 8, layers = 3))
    }

    @Test fun layersToPickOpenTheMenuWithoutSelection() {
        // Item 5: "Selecionar todas" / "Selecionar uma camada" sem camada escolhida antes.
        assertTrue(CopyPasteRule.usable(selected = 0, clipboard = 0, layers = 1))
    }

    @Test fun onlyLayerBitCountsFromClipboard() {
        // Estilo, efeitos ou keyframes copiados não colam camada: num projeto vazio, nada a fazer.
        assertFalse(CopyPasteRule.usable(selected = 0, clipboard = 2 or 4 or 8 or 16, layers = 0))
    }

    @Test fun selectionStillOpensTheMenu() {
        assertTrue(CopyPasteRule.usable(selected = 2, clipboard = 0, layers = 2))
    }
}
