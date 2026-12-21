package com.aurea.aurea.effects

import org.json.JSONObject
import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertTrue
import org.junit.Test

/**
 * O rascunho do "Criar plugin" (1.2.5): o plugin.json que a tela monta tem o
 * formato que o instalador lê, volta igual ao ser relido e o validador local
 * avisa os campos antes do motor (o motor confere o resto: GLSL, pilha).
 */
class PluginDraftTest {

    private fun shader() = PluginDraft(
        folder = "d1", id = "app.brilho.ab12", name = "Brilho", icon = "sparkles", margin = 40f,
        params = listOf(
            DraftParam("amount", DraftParamType.FLOAT, "Intensidade", 0f, 1f, 0.6f),
            DraftParam("count", DraftParamType.INT, "Cópias", 1f, 10f, 3f),
            DraftParam("on", DraftParamType.BOOL, "Ligado", def = 1f),
            DraftParam("mode", DraftParamType.ENUM, "Modo", def = 1f, options = listOf("A", "B", "C")),
            DraftParam("tint", DraftParamType.COLOR, "Cor", color = listOf(1f, 0f, 0.2f, 1f)),
            DraftParam("center", DraftParamType.POINT, "Centro", point = listOf(0.25f, 0.75f)),
        ),
        shader = "vec4 aurea_main(vec2 uv) { return texture(aurea_source, uv) * amount; }\n",
    )

    @Test
    fun shaderManifestHasTheInstallerFormat() {
        val m = shader().toManifest()
        assertEquals(1, m.getInt("aureaPlugin"))
        assertEquals("app.brilho.ab12", m.getString("id"))
        assertEquals("shader", m.getString("kind"))
        assertEquals("sparkles", m.getString("icon"))
        assertEquals("main.frag", m.getJSONArray("passes").getJSONObject(0).getString("shader"))
        assertEquals(40, m.getInt("margin"))
        val p = m.getJSONArray("params")
        assertEquals(6, p.length())
        assertEquals(0.6, p.getJSONObject(0).getDouble("default"), 1e-9)   // 0.6, não 0.6000000238
        assertEquals(3, p.getJSONObject(1).getInt("default"))
        assertTrue(p.getJSONObject(2).getBoolean("default"))
        assertEquals(1, p.getJSONObject(3).getInt("default"))
        assertEquals("#FF0033", p.getJSONObject(4).getString("default"))
        assertEquals(0.25, p.getJSONObject(5).getJSONArray("default").getDouble(0), 1e-9)
        assertFalse(m.has("stack"))
        assertFalse("o rascunho nunca leva script", m.has("script"))
    }

    @Test
    fun manifestReadsBackTheSameDraft() {
        val d = shader()
        val again = PluginDraft.fromManifest(JSONObject(d.toManifest().toString()), d.shader, d.folder, "pt-BR")
        assertEquals(d, again)
    }

    @Test
    fun stackManifestKeepsFixedValuesAndNoPasses() {
        val d = PluginDraft(
            folder = "d2", kind = PluginDraft.KIND_STACK, id = "app.look.x1", name = "Look",
            stack = listOf(
                DraftStep("aurea.blur.gaussian", mapOf("blurriness" to listOf(4f))),
                DraftStep("aurea.light.glow", mapOf("color" to listOf(1f, 0.5f, 0.25f, 1f))),
            ),
        )
        val m = d.toManifest()
        assertFalse(m.has("passes"))
        val st = m.getJSONArray("stack")
        assertEquals("aurea.blur.gaussian", st.getJSONObject(0).getString("effect"))
        assertEquals(4, st.getJSONObject(0).getJSONObject("set").getInt("blurriness"))
        assertEquals(4, st.getJSONObject(1).getJSONObject("set").getJSONArray("color").length())
        assertEquals(d, PluginDraft.fromManifest(JSONObject(m.toString()), "", "d2", "en"))
        assertTrue(d.validate().isEmpty())
        assertEquals(listOf("stack_empty"), d.copy(stack = emptyList()).validate().map { it.code })
    }

    @Test
    fun validDraftHasNoIssues() {
        assertTrue(shader().validate().isEmpty())
    }

    @Test
    fun validatorNamesTheFieldAndTheParameter() {
        val bad = shader().copy(
            name = " ", id = "Meu Plugin", version = "1.0",
            params = listOf(
                DraftParam("mix", DraftParamType.FLOAT),                       // palavra do GLSL
                DraftParam("aureaX", DraftParamType.FLOAT),                    // prefixo do motor
                DraftParam("ok", DraftParamType.FLOAT, min = 1f, max = 0f),    // faixa invertida
                DraftParam("ok2", DraftParamType.FLOAT, min = 0f, max = 1f, def = 2f),
                DraftParam("ok2", DraftParamType.FLOAT),                       // repetido
                DraftParam("choice", DraftParamType.ENUM, options = emptyList()),
                DraftParam("9x", DraftParamType.FLOAT),
            ),
            shader = "void main() {}",
        )
        val codes = bad.validate().map { it.code to it.index }
        assertTrue(("name_empty" to -1) in codes)
        assertTrue(("id_invalid" to -1) in codes)
        assertTrue(("version_invalid" to -1) in codes)
        assertTrue(("param_id_invalid" to 0) in codes)
        assertTrue(("param_id_invalid" to 1) in codes)
        assertTrue(("param_range" to 2) in codes)
        assertTrue(("param_default" to 3) in codes)
        assertTrue(("param_id_duplicate" to 4) in codes)
        assertTrue(("param_options" to 5) in codes)
        assertTrue(("param_id_invalid" to 6) in codes)
        assertTrue(("shader_main" to -1) in codes)
        assertTrue(shader().copy(id = "a..b").validate().any { it.code == "id_invalid" })
        assertTrue(shader().copy(id = ".abc").validate().any { it.code == "id_invalid" })
        assertTrue(shader().copy(shader = "  ").validate().any { it.code == "shader_empty" })
    }

    @Test
    fun templateTextsPickTheDeviceLanguage() {
        val name = JSONObject().put("pt-BR", "Onda").put("en", "Wave").put("zh-Hans", "波浪")
        assertEquals("Onda", PluginDraft.pickText(name, "pt-BR"))
        assertEquals("Wave", PluginDraft.pickText(name, "en-US"))
        assertEquals("波浪", PluginDraft.pickText(name, "zh-CN"))
        assertEquals("Wave", PluginDraft.pickText(name, "ru"))
        assertEquals("texto", PluginDraft.pickText("texto", "ru"))
    }

    @Test
    fun suggestedIdIsAValidPluginId() {
        val id = PluginDraft.suggestId("Brilho Mágico ✨", 123456789L)
        assertTrue(id, PluginDraft.PLUGIN_ID.matches(id))
        assertTrue(id.startsWith("app.brilho-magico."))
        assertTrue(PluginDraft.PLUGIN_ID.matches(PluginDraft.suggestId("", 1L)))
    }

    @Test
    fun colorsRoundTrip() {
        assertEquals("#336699", PluginDraft.colorHex(listOf(0.2f, 0.4f, 0.6f, 1f)))
        assertEquals("#33669980", PluginDraft.colorHex(listOf(0.2f, 0.4f, 0.6f, 0.5f)))
        val c = PluginDraft.parseColor("#33669980")
        assertEquals(0.2f, c[0], 0.003f)
        assertEquals(0.5f, c[3], 0.003f)
        val x = 0.5f
        assertEquals(x, PluginDraft.linearToSrgb(PluginDraft.srgbToLinear(x)), 1e-4f)
    }
}
