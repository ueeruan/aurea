package com.aurea.aurea.editor

import org.junit.Assert.assertEquals
import org.junit.Assert.assertNull
import org.junit.Assert.assertTrue
import org.junit.Test

/**
 * F11 (1.2.0): as contas puras das pastas de fontes importadas — criar,
 * renomear (e juntar), apagar (as fontes voltam para a lista geral), mover,
 * esquecer uma fonte apagada, a família de base e a sugestão de agrupar ao
 * importar. Gêmeo dos casos do `verify/check_content_editors.py` (iOS).
 */
class FontFoldersTest {
    private val montserrat = listOf("Montserrat|400|0", "Montserrat|700|0", "Montserrat|400|1")

    @Test fun createReusesTheSameNameAndIgnoresBlank() {
        val (a, id1) = FontFolders.create(FontFolderState(), "  Montserrat  ")
        assertEquals("f1", id1)
        assertEquals(listOf(FontFolder("f1", "Montserrat")), a.folders)
        val (b, id2) = FontFolders.create(a, "Inter")
        assertEquals("f2", id2)
        // Mesmo nome sem diferenciar maiúsculas: a pasta que já existe.
        val (c, again) = FontFolders.create(b, "montserrat")
        assertEquals("f1", again)
        assertEquals(2, c.folders.size)
        // Nome vazio não cria.
        val (d, none) = FontFolders.create(c, "   ")
        assertNull(none)
        assertEquals(c, d)
    }

    @Test fun moveRenameAndDeleteKeepTheFontsInTheGeneralList() {
        var s = FontFolders.create(FontFolderState(), "Montserrat").first
        s = FontFolders.move(s, montserrat, "f1")
        assertEquals("Montserrat", FontFolders.folderOf(s, "Montserrat|700|0")?.name)
        // Mover para a lista geral (id nulo) tira do mapa.
        s = FontFolders.move(s, listOf("Montserrat|400|1"), null)
        assertNull(FontFolders.folderOf(s, "Montserrat|400|1"))
        // Pasta desconhecida também vale como lista geral.
        assertNull(FontFolders.folderOf(FontFolders.move(s, listOf("X|400|0"), "f99"), "X|400|0"))
        s = FontFolders.rename(s, "f1", "Montserrat (Google)")
        assertEquals("Montserrat (Google)", s.folders.single().name)
        // Apagar: a pasta some e as faces voltam para a lista geral.
        s = FontFolders.delete(s, "f1")
        assertTrue(s.folders.isEmpty())
        assertTrue(s.map.isEmpty())
    }

    @Test fun renameToAnExistingNameMergesTheFolders() {
        var s = FontFolders.create(FontFolderState(), "Montserrat").first
        s = FontFolders.create(s, "Mont").first
        s = FontFolders.move(s, montserrat.take(1), "f1")
        s = FontFolders.move(s, montserrat.drop(1), "f2")
        s = FontFolders.rename(s, "f2", "MONTSERRAT")
        assertEquals(listOf(FontFolder("f1", "Montserrat")), s.folders)
        assertTrue(montserrat.all { s.map[it] == "f1" })
    }

    @Test fun forgetRemovesADeletedFont() {
        var s = FontFolders.create(FontFolderState(), "Montserrat").first
        s = FontFolders.move(s, montserrat, "f1")
        s = FontFolders.forget(s, "Montserrat|700|0")
        assertNull(s.map["Montserrat|700|0"])
        assertEquals(2, s.map.size)
    }

    @Test fun jsonRoundTripAndDropsBrokenEntries() {
        var s = FontFolders.create(FontFolderState(), "Montserrat").first
        s = FontFolders.create(s, "Inter").first
        s = FontFolders.move(s, montserrat, "f1")
        val json = FontFolders.encode(s)
        assertEquals(s, FontFolders.decode(json))
        // Mesmo JSON que o iOS grava.
        val ios = """{"v":1,"folders":[{"id":"f1","name":"Montserrat"},{"id":"f1","name":"Dup"},{"id":"f2","name":" "}],""" +
            """"map":{"Montserrat|400|0":"f1","Lost|400|0":"f9"}}"""
        val read = FontFolders.decode(ios)
        assertEquals(listOf(FontFolder("f1", "Montserrat")), read.folders)
        assertEquals(mapOf("Montserrat|400|0" to "f1"), read.map)
        assertEquals(FontFolderState(), FontFolders.decode("not json"))
        assertEquals(FontFolderState(), FontFolders.decode(null))
    }

    @Test fun baseFamilyDropsTrailingStyleWords() {
        assertEquals("Montserrat", FontFolders.baseFamily("Montserrat"))
        assertEquals("Montserrat", FontFolders.baseFamily("Montserrat SemiBold"))
        assertEquals("Inter", FontFolders.baseFamily("Inter Extra Light Italic"))
        assertEquals("Open Sans", FontFolders.baseFamily("Open Sans Bold"))
        assertEquals("Black Ops One", FontFolders.baseFamily("Black Ops One"))
        assertEquals("Bold", FontFolders.baseFamily("Bold"))
    }

    @Test fun offersGroupTwoOrMoreLooseVariantsOfTheSameFamily() {
        val batch = listOf(
            "Montserrat" to "Montserrat|400|0",
            "Montserrat SemiBold" to "Montserrat SemiBold|600|0",
            "Montserrat" to "Montserrat|700|0",
            "Lobster" to "Lobster|400|0",
        )
        val offers = FontFolders.offers(FontFolderState(), batch)
        assertEquals(1, offers.size)
        assertEquals("Montserrat", offers[0].name)
        assertEquals(listOf("Montserrat|400|0", "Montserrat SemiBold|600|0", "Montserrat|700|0"), offers[0].keys)
        // Uma face só: sem sugestão, a não ser que a pasta já exista.
        assertTrue(FontFolders.offers(FontFolderState(), listOf("Lobster" to "Lobster|400|0")).isEmpty())
        val withLobster = FontFolders.create(FontFolderState(), "lobster").first
        assertEquals(listOf("Lobster|400|0"), FontFolders.offers(withLobster, listOf("Lobster" to "Lobster|400|0")).single().keys)
        // Faces que já estão numa pasta não entram de novo.
        val filed = FontFolders.move(FontFolders.create(FontFolderState(), "Outra").first, listOf("Montserrat|400|0"), "f1")
        assertTrue(FontFolders.offers(filed, batch.take(1) + batch.drop(2).take(1)).isEmpty())
    }

    @Test fun acceptCreatesOrReusesTheFolderByName() {
        val offer = FontGroupOffer("Montserrat", montserrat)
        val (s, id) = FontFolders.accept(FontFolderState(), offer)
        assertEquals("f1", id)
        assertTrue(montserrat.all { FontFolders.folderOf(s, it)?.name == "Montserrat" })
        // A pasta "montserrat" já existe: as faces vão para ela.
        val existing = FontFolders.create(FontFolders.create(FontFolderState(), "Inter").first, "montserrat").first
        val (t, id2) = FontFolders.accept(existing, FontGroupOffer("Montserrat", listOf("Montserrat|900|0")))
        assertEquals("f2", id2)
        assertEquals(2, t.folders.size)
    }

    @Test fun sectionsSplitFoldersAndTheGeneralList() {
        var s = FontFolders.create(FontFolderState(), "Montserrat").first
        s = FontFolders.create(s, "Vazia").first
        s = FontFolders.move(s, montserrat, "f1")
        val keys = listOf("Lobster|400|0") + montserrat
        val all = FontFolders.sections(keys, s, searching = false)
        assertEquals(listOf("f1", "f2"), all.folders.map { it.first.id })
        assertEquals(listOf(1, 2, 3), all.folders[0].second)
        assertTrue(all.folders[1].second.isEmpty())
        assertEquals(listOf(0), all.loose)
        // Com busca, a pasta sem resultado some.
        val found = FontFolders.sections(keys, s, searching = true)
        assertEquals(listOf("f1"), found.folders.map { it.first.id })
    }

    @Test fun prefsOfferQueueAndAnswer() {
        val item = { family: String, weight: Int ->
            com.aurea.aurea.state.EditorStore.FontItem(family, "", weight, false, "/f/$family-$weight.ttf", true)
        }
        FontPrefs.offerGrouping(listOf(item("Zeta Sans", 400), item("Zeta Sans", 700)))
        // O mesmo lote de novo enquanto a sugestão espera: não repete.
        FontPrefs.offerGrouping(listOf(item("Zeta Sans", 400), item("Zeta Sans", 700)))
        assertEquals(1, FontPrefs.groupOffers.size)
        assertEquals("Zeta Sans", FontPrefs.answerGroupOffer(true))
        assertTrue(FontPrefs.groupOffers.isEmpty())
        val folder = FontPrefs.folders.folders.first { it.name == "Zeta Sans" }
        assertEquals(folder.id, FontPrefs.folders.map["Zeta Sans|700|0"])
        FontPrefs.deleteFolder(folder.id)
        assertNull(FontPrefs.folders.map["Zeta Sans|700|0"])
    }
}
