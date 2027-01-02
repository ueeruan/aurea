package com.aurea.aurea.editor

import org.junit.Assert.assertEquals
import org.junit.Test

/** A busca e as categorias da biblioteca de modelos. */
class MockupFilterTest {
    private val models = listOf(
        MockupModel("a", "Cronômetro", "tempo", "relógio tempo", false),
        MockupModel("b", "Tocador em cartão", "musica", "player música", true),
        MockupModel("c", "Conversa", "social", "chat mensagens", false),
    )
    private fun ids(category: String, query: String, favorites: Set<String> = emptySet()) =
        mockupFilter(models, category, query, favorites).map { it.id }

    @Test fun searchIgnoresAccentsAndCase() {
        assertEquals(listOf("a"), ids("", "CRONOMETRO"))
        assertEquals(listOf("b"), ids("", "musica cartao"))
        assertEquals(emptyList<String>(), ids("", "nada disso"))
    }

    @Test fun searchLooksAtEveryCategoryButFavoritesStay() {
        assertEquals(listOf("c"), ids("tempo", "chat"))
        assertEquals(emptyList<String>(), ids("\u2665", "chat", setOf("a")))
        assertEquals(listOf("a"), ids("\u2665", "", setOf("a")))
        assertEquals(listOf("b"), ids("musica", ""))
    }
}
