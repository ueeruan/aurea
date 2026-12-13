package com.aurea.aurea.home

import com.aurea.aurea.state.LibraryInfo
import com.aurea.aurea.state.ProjectEntry
import com.aurea.aurea.state.ProjectLibrary
import org.json.JSONObject
import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertTrue
import org.junit.Test

/** 1.2.0 (F12): fixar, favoritar e tags na lista de projetos e na ficha `.meta.json`. */
class ProjectLibraryTest {
    private fun p(title: String, modified: Long, pinned: Boolean = false, favorite: Boolean = false, tags: List<String> = emptyList()) =
        ProjectEntry("/p/$title.aurea", title, modified, 1920, 1080, 30f, 300, null, pinned = pinned, favorite = favorite, tags = tags)

    private val all = listOf(
        p("Novo", 400),
        p("Fixado antigo", 100, pinned = true),
        p("Favorito", 300, favorite = true, tags = listOf("Cliente")),
        p("Reels", 200, tags = listOf("Reels", "Cliente")),
    )

    @Test fun pinnedComeFirstKeepingTheChosenOrder() {
        assertEquals(listOf("Fixado antigo", "Novo", "Favorito", "Reels"), arrangeProjects(all, ProjectSort.Recent, "").map { it.title })
        assertEquals(listOf("Fixado antigo", "Favorito", "Novo", "Reels"), arrangeProjects(all, ProjectSort.Name, "").map { it.title })
    }

    @Test fun favoritesAndTagFilters() {
        assertEquals(listOf("Favorito"), arrangeProjects(all, ProjectSort.Recent, "", ProjectFilter.Favorites).map { it.title })
        assertEquals(listOf("Favorito", "Reels"), arrangeProjects(all, ProjectSort.Recent, "", ProjectFilter.Tag("Cliente")).map { it.title })
        assertEquals(listOf("Cliente", "Reels"), projectTags(all))
    }

    @Test fun pinnedGetTheirOwnHeaderBeforeTheDates() {
        val items = projectListItems(arrangeProjects(all, ProjectSort.Recent, ""), ProjectSort.Recent, 1)
        assertEquals(ProjectListItem.PinnedHeader, items.first())
        assertTrue(items[1] is ProjectListItem.Cards)
        assertTrue(items[2] is ProjectListItem.DateHeader)
    }

    @Test fun sidecarKeepsOnlyNonDefaultsAndSurvivesRewrite() {
        val j = JSONObject().put("title", "A")
        ProjectLibrary.put(j, LibraryInfo())
        assertFalse(j.has(ProjectLibrary.KEY_PINNED) || j.has(ProjectLibrary.KEY_FAVORITE) || j.has(ProjectLibrary.KEY_TAGS))
        ProjectLibrary.put(j, LibraryInfo(pinned = true, favorite = true, tags = listOf(" X ", "X", "Y\nZ", "")))
        val back = ProjectLibrary.of(j)
        assertTrue(back.pinned && back.favorite)
        assertEquals(listOf("X", "Y Z"), back.tags)
        // Ponte: [fixado, favorito, tags...]; importação: [.., 5 fixado, 6 favorito, 7 tags "\n"].
        assertEquals(listOf("1", "1", "X", "Y Z"), back.toBridge().toList())
        val imported = ProjectLibrary.fromImport(arrayOf("0", "T", "1.2.0", "0", "0", "1", "0", "a\nb\na"))
        assertEquals(LibraryInfo(pinned = true, favorite = false, tags = listOf("a", "b")), imported)
    }
}
