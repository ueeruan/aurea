package com.aurea.aurea.editor.panels

import com.aurea.aurea.editor.ProjectSettingsTab
import org.junit.Assert.assertEquals
import org.junit.Assert.assertTrue
import org.junit.Test

/**
 * F11 (13/11/2026): o contrato das telas de função (FUNCTIONS_IA.md, regras R2 e R7) em
 * conta pura — as telas por assunto devem continuar compactas mesmo que o trilho
 * permita rolar por todas as abas no inspetor completo.
 */
class FunctionPanelContractTest {
    private val subjectTabLimit = 4

    @Test fun projectSettingsHasAtMostFourTabs() {
        assertTrue(ProjectSettingsTab.entries.size <= subjectTabLimit)
    }

    @Test fun every3DSubjectFitsTheFrameAndNoTabIsLost() {
        val subjects = Face3D.entries.filter { it != Face3D.All }
        for (face in subjects) {
            val tabs = checkNotNull(face.tabs) { "$face sem abas" }
            // O Ambiente 3D tem cinco (Prontos · Luz · Chão · Efeitos · Qualidade): cabem na largura do celular.
            assertTrue("$face tem ${tabs.size} abas", tabs.size in 1..(if (face == Face3D.Scene) 5 else subjectTabLimit))
        }
        // Cor 3D · Objeto 3D · Rig · Cena 3D juntos cobrem todas as abas.
        assertEquals(Tab3D.entries.toSet(), subjects.flatMap { it.tabs.orEmpty() }.toSet())
        // E nenhuma aba está em dois assuntos (um endereço por função, regra R1).
        assertEquals(Tab3D.entries.size, subjects.sumOf { it.tabs.orEmpty().size })
    }

    /** 16/12/2026: Cor 3D tem as mesmas quatro abas em todo objeto e o Ambiente 3D, as cinco dele. */
    @Test fun colorAndEnvironmentHaveTheirOwnTabs() {
        assertEquals(setOf(Tab3D.Look, Tab3D.Material, Tab3D.Texture, Tab3D.Shadow), Face3D.Material.tabs)
        assertEquals(listOf(Tab3D.Mood, Tab3D.Light, Tab3D.Floor, Tab3D.Fx, Tab3D.Render), SceneTabs3D)
        assertEquals(SceneTabs3D.toSet(), Face3D.Scene.tabs)
        for (tab in Tab3D.entries) assertTrue("$tab", tab in Face3D.of(tab).tabs.orEmpty())
        assertEquals(Face3D.Rig, Face3D.of(Tab3D.Rig))
    }

    @Test fun vectorPanelIsSplitInThreeSubjects() {
        assertEquals(listOf(VectorFace.Fill, VectorFace.Stroke, VectorFace.Paths), VectorFace.entries.toList())
    }
}
