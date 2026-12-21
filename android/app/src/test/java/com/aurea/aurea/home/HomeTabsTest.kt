package com.aurea.aurea.home

import com.aurea.aurea.community.CommunityAsset
import com.aurea.aurea.community.CommunityPost
import com.aurea.aurea.community.CommunityProfile
import com.aurea.aurea.community.TemplateKind
import com.aurea.aurea.community.TemplateSort
import com.aurea.aurea.community.templateTitle
import com.aurea.aurea.community.templatesPath
import org.junit.Assert.assertEquals
import org.junit.Test

/** 20/12/2026: o Início virou Projetos e a aba Projetos virou Modelos. */
class HomeTabsTest {
    @Test fun savedStartOrProjectsOpensProjectsAndOtherTabsSurvive() {
        assertEquals(HomeViewModel.PROJECTS_TAB, HomeViewModel.restoredTab(0))   // o Início antigo
        assertEquals(HomeViewModel.PROJECTS_TAB, HomeViewModel.restoredTab(1))
        assertEquals(HomeViewModel.PROJECTS_TAB, HomeViewModel.restoredTab(2))   // Presets (antigo)
        assertEquals(HomeViewModel.PROJECTS_TAB, HomeViewModel.restoredTab(-1))
        assertEquals(HomeViewModel.PROJECTS_TAB, HomeViewModel.restoredTab(77))
        assertEquals(HomeViewModel.PROFILE_TAB, HomeViewModel.restoredTab(HomeViewModel.PROFILE_TAB))
        assertEquals(HomeViewModel.COMMUNITY_TAB, HomeViewModel.restoredTab(HomeViewModel.COMMUNITY_TAB))
        assertEquals(HomeViewModel.MURAL_TAB, HomeViewModel.restoredTab(HomeViewModel.MURAL_TAB))
        assertEquals(HomeViewModel.MODELS_TAB, HomeViewModel.restoredTab(HomeViewModel.MODELS_TAB))
    }

    @Test fun templatesAskOnlyTheIndexedFiltersInSmallPages() {
        assertEquals("/posts?compact=1&sort=popular&category=project", templatesPath(TemplateKind.Edits, TemplateSort.Trending, null))
        assertEquals("/posts?compact=1&sort=newest&category=preset", templatesPath(TemplateKind.Effects, TemplateSort.Recent, null))
        // O cursor de "Em alta" tem dois-pontos: vai codificado.
        assertEquals("/posts?compact=1&sort=popular&category=project&cursor=12%3A1700000000000%3Aabc",
            templatesPath(TemplateKind.Edits, TemplateSort.Trending, "12:1700000000000:abc"))
    }

    @Test fun cardTitleIsTheFirstLineOrTheFileName() {
        val author = CommunityProfile("u", "ana", "Ana")
        val file = CommunityAsset("a", "project", "Edit neon.aureaproj", 10)
        fun post(body: String, asset: CommunityAsset?) = CommunityPost("p", body, 0, author, asset, 0, 0, false, "project")
        assertEquals("Edit de verão", templateTitle(post("\n  Edit de verão \nsegunda linha", file)))
        assertEquals("Edit neon", templateTitle(post("   ", file)))
        assertEquals("", templateTitle(post("", null)))
    }
}
