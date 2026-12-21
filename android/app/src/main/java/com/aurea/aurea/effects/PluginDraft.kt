package com.aurea.aurea.effects

import org.json.JSONArray
import org.json.JSONObject
import java.io.File
import java.util.Locale
import kotlin.math.max
import kotlin.math.min
import kotlin.math.pow

/**
 * CRIAR PLUGIN NO APP (1.2.5, pedido dos usuários aprovado pelo dono em 20/12/2026).
 *
 * O RASCUNHO é uma pasta comum de plugin (`plugin.json` + `main.frag`), a mesma
 * que o instalador lê: esta classe só monta o plugin.json a partir dos campos da
 * tela e o lê de volta. Quem confere de verdade é o motor (manifesto, glslang,
 * pilha contra os embutidos, quadro de teste: `AureaEngine.previewPluginDraft`);
 * [validate] só dá o aviso imediato do campo, antes de ir ao motor.
 *
 * Só os tipos que a tela cria: "shader" (GLSL, um passe) e "stack" (efeitos do
 * app com valores fixos). Nada de script, interface ou permissão no rascunho.
 * Par do iOS: `PluginDraft` em PluginCreator.swift.
 */
internal enum class DraftParamType(val json: String) {
    FLOAT("float"), INT("int"), BOOL("bool"), ENUM("enum"), COLOR("color"), ANGLE("angle"), POINT("point");

    val numeric: Boolean get() = this == FLOAT || this == INT || this == ANGLE

    companion object {
        fun of(json: String): DraftParamType = entries.firstOrNull { it.json == json } ?: FLOAT
    }
}

/** Um parâmetro do plugin: vira uma linha AmParams no painel do efeito. */
internal data class DraftParam(
    val id: String,
    val type: DraftParamType = DraftParamType.FLOAT,
    val label: String = "",
    val min: Float = 0f,
    val max: Float = 1f,
    /** float/int/ângulo = o valor; bool = 0/1; escolha = índice. */
    val def: Float = 0f,
    /** Cor: sRGB 0..1 (como no seletor de cor e no plugin.json). */
    val color: List<Float> = listOf(1f, 1f, 1f, 1f),
    /** Ponto: relativo à camada (0,5; 0,5 = centro). */
    val point: List<Float> = listOf(0.5f, 0.5f),
    val options: List<String> = emptyList(),
)

/** Um efeito da pilha: a chave do embutido e os valores fixos (id do parâmetro → componentes, na unidade do motor). */
internal data class DraftStep(val effect: String, val values: Map<String, List<Float>> = emptyMap())

internal data class PluginDraft(
    /** Nome da pasta do rascunho (fica fora do plugin.json). */
    val folder: String,
    val kind: String = KIND_SHADER,
    val id: String = "",
    val version: String = "1.0.0",
    val name: String = "",
    val author: String = "",
    val description: String = "",
    val category: String = "",
    val icon: String = "wand",
    /** Px da camada que o efeito lê/desenha além da caixa (0..4096). */
    val margin: Float = 0f,
    val params: List<DraftParam> = emptyList(),
    val shader: String = "",
    val stack: List<DraftStep> = emptyList(),
) {
    val isShader: Boolean get() = kind == KIND_SHADER

    /** O plugin.json do rascunho (formato 1, o que o instalador e a loja leem). */
    fun toManifest(): JSONObject {
        val o = JSONObject()
        o.put("aureaPlugin", 1)
        o.put("id", id)
        o.put("version", version)
        if (author.isNotBlank()) o.put("author", author.trim())
        o.put("name", name.trim())
        if (description.isNotBlank()) o.put("description", description.trim())
        if (category.isNotBlank()) o.put("category", category.trim())
        o.put("kind", kind)
        o.put("icon", icon)
        val ps = JSONArray()
        for (p in params) ps.put(paramJson(p))
        o.put("params", ps)
        if (isShader) {
            o.put("passes", JSONArray().put(JSONObject().put("shader", SHADER_FILE)))
            if (margin > 0f) o.put("margin", num(margin.coerceIn(0f, 4096f)))
        } else {
            val st = JSONArray()
            for (s in stack) {
                val set = JSONObject()
                for ((k, v) in s.values) {
                    if (v.size == 1) set.put(k, num(v[0])) else set.put(k, JSONArray().apply { v.forEach { put(num(it)) } })
                }
                st.put(JSONObject().put("effect", s.effect).put("set", set))
            }
            o.put("stack", st)
        }
        return o
    }

    companion object {
        const val KIND_SHADER = "shader"
        const val KIND_STACK = "stack"
        const val SHADER_FILE = "main.frag"
        const val MAX_PARAMS = 64
        const val MAX_STACK = 64
        internal val PLUGIN_ID = Regex("^[a-z0-9._-]{3,64}$")
        internal val VERSION = Regex("^(\\d{1,5})\\.(\\d{1,5})\\.(\\d{1,5})$")
        internal val PARAM_ID = Regex("^[A-Za-z_][A-Za-z0-9_]{0,31}$")
        internal val RESERVED_PREFIX = listOf("gl_", "aurea", "isf_", "IMG_", "vv_")
        /** Nomes que o GLSL ou o cabeçalho do motor já usam (o motor confere a lista inteira). */
        internal val RESERVED = setOf(
            "uv", "main", "time", "source", "texture", "mix", "float", "int", "bool", "vec2", "vec3", "vec4",
            "sin", "cos", "if", "else", "for", "while", "return", "in", "out", "uniform", "const", "true", "false",
        )

        /** Inteiro sai sem ".0"; o resto com o texto curto do Float (0.6, não 0.6000000238). */
        private fun num(v: Float): Any = if (v == v.toLong().toFloat() && kotlin.math.abs(v) < 1e9f) v.toLong() else v.toString().toDouble()

        private fun paramJson(p: DraftParam): JSONObject {
            val o = JSONObject().put("id", p.id).put("type", p.type.json)
            if (p.label.isNotBlank()) o.put("label", p.label.trim())
            when (p.type) {
                DraftParamType.FLOAT, DraftParamType.INT, DraftParamType.ANGLE -> {
                    o.put("min", num(p.min)).put("max", num(p.max)).put("default", num(p.def.coerceIn(min(p.min, p.max), max(p.min, p.max))))
                }
                DraftParamType.BOOL -> o.put("default", p.def >= 0.5f)
                DraftParamType.ENUM -> {
                    o.put("options", JSONArray().apply { p.options.forEach { put(it) } })
                    o.put("default", p.def.toInt().coerceIn(0, max(0, p.options.size - 1)))
                }
                DraftParamType.COLOR -> o.put("default", colorHex(p.color))
                DraftParamType.POINT -> o.put("default", JSONArray().put(num(p.point[0])).put(num(p.point[1])))
            }
            return o
        }

        /** "#RRGGBB" (ou "#RRGGBBAA" com alfa) de uma cor sRGB 0..1. */
        fun colorHex(c: List<Float>): String {
            fun b(v: Float) = (v.coerceIn(0f, 1f) * 255f + 0.5f).toInt()
            val rgb = String.format(Locale.ROOT, "#%02X%02X%02X", b(c[0]), b(c[1]), b(c[2]))
            return if (b(c.getOrElse(3) { 1f }) < 255) rgb + String.format(Locale.ROOT, "%02X", b(c[3])) else rgb
        }

        fun parseColor(v: Any?): List<Float> {
            if (v is String && v.startsWith("#") && (v.length == 7 || v.length == 9)) {
                val n = v.substring(1).toLongOrNull(16) ?: return listOf(1f, 1f, 1f, 1f)
                return if (v.length == 7) listOf(((n shr 16) and 255) / 255f, ((n shr 8) and 255) / 255f, (n and 255) / 255f, 1f)
                else listOf(((n shr 24) and 255) / 255f, ((n shr 16) and 255) / 255f, ((n shr 8) and 255) / 255f, (n and 255) / 255f)
            }
            if (v is JSONArray && v.length() >= 3) return List(4) { (if (it < v.length()) v.optDouble(it, 1.0) else 1.0).toFloat() }
            return listOf(1f, 1f, 1f, 1f)
        }

        /** Texto simples ou objeto idioma → texto: o do aparelho, a língua, "en", "pt-BR", "*", o primeiro. */
        fun pickText(v: Any?, locale: String): String {
            if (v is String) return v
            if (v !is JSONObject) return ""
            val lang = locale.substringBefore('-')
            for (k in listOf(locale, lang, if (lang == "zh") "zh-Hans" else "", "en", "pt-BR", "*")) {
                if (k.isNotEmpty() && v.has(k)) return v.optString(k)
            }
            val keys = v.keys()
            return if (keys.hasNext()) v.optString(keys.next()) else ""
        }

        /** Lê o plugin.json de um rascunho (ou o manifesto de um modelo). */
        fun fromManifest(m: JSONObject, shader: String, folder: String, locale: String): PluginDraft {
            val params = ArrayList<DraftParam>()
            val ps = m.optJSONArray("params") ?: JSONArray()
            for (i in 0 until ps.length()) {
                val p = ps.optJSONObject(i) ?: continue
                val type = DraftParamType.of(p.optString("type", "float"))
                val (dMin, dMax) = when (type) {
                    DraftParamType.INT -> 0f to 100f
                    DraftParamType.ANGLE -> -360f to 360f
                    else -> 0f to 1f
                }
                val options = p.optJSONArray("options")?.let { a -> List(a.length()) { pickText(a.opt(it), locale) } } ?: emptyList()
                val rawDef = p.opt("default")
                params += DraftParam(
                    id = p.optString("id"),
                    type = type,
                    label = pickText(p.opt("label"), locale),
                    min = p.optDouble("min", dMin.toDouble()).toFloat(),
                    max = p.optDouble("max", dMax.toDouble()).toFloat(),
                    def = when (rawDef) {
                        is Boolean -> if (rawDef) 1f else 0f
                        is Number -> rawDef.toFloat()
                        else -> 0f
                    },
                    color = if (type == DraftParamType.COLOR) parseColor(rawDef) else listOf(1f, 1f, 1f, 1f),
                    point = if (type == DraftParamType.POINT && rawDef is JSONArray && rawDef.length() >= 2)
                        listOf(rawDef.optDouble(0, 0.5).toFloat(), rawDef.optDouble(1, 0.5).toFloat()) else listOf(0.5f, 0.5f),
                    options = options,
                )
            }
            val steps = ArrayList<DraftStep>()
            val st = m.optJSONArray("stack") ?: JSONArray()
            for (i in 0 until st.length()) {
                val s = st.optJSONObject(i) ?: continue
                val set = s.optJSONObject("set") ?: JSONObject()
                val values = LinkedHashMap<String, List<Float>>()
                for (k in set.keys()) {
                    when (val v = set.opt(k)) {
                        is Number -> values[k] = listOf(v.toFloat())
                        is Boolean -> values[k] = listOf(if (v) 1f else 0f)
                        is JSONArray -> values[k] = List(v.length()) { v.optDouble(it, 0.0).toFloat() }
                        // Expressões ficam de fora: a tela da pilha só tem valores fixos.
                    }
                }
                steps += DraftStep(s.optString("effect"), values)
            }
            return PluginDraft(
                folder = folder,
                kind = if (m.optString("kind") == KIND_STACK) KIND_STACK else KIND_SHADER,
                id = m.optString("id"),
                version = m.optString("version", "1.0.0").ifEmpty { "1.0.0" },
                name = pickText(m.opt("name"), locale),
                author = pickText(m.opt("author"), locale),
                description = pickText(m.opt("description"), locale),
                category = m.optString("category"),
                icon = m.optString("icon", "wand").ifEmpty { "wand" },
                margin = m.optDouble("margin", 0.0).toFloat(),
                params = params,
                shader = shader,
                stack = steps,
            )
        }

        /** Um id estável e único para o plugin novo: "app.<nome>.<sufixo>". */
        fun suggestId(name: String, seed: Long): String {
            val folded = java.text.Normalizer.normalize(name.lowercase(Locale.ROOT), java.text.Normalizer.Form.NFD)
                .replace(Regex("\\p{M}+"), "")
            val slug = folded.replace(Regex("[^a-z0-9]+"), "-").trim('-').take(24).ifEmpty { "efeito" }
            val suffix = java.lang.Long.toString((seed and 0xFFFFFF) or 0x1000000, 36).takeLast(4)
            return "app.$slug.$suffix"
        }

        /** sRGB → linear (as cores da pilha vão lineares, como os embutidos guardam). */
        fun srgbToLinear(c: Float): Float = if (c <= 0.04045f) c / 12.92f else ((c + 0.055f) / 1.055f).pow(2.4f)
        fun linearToSrgb(c: Float): Float = if (c <= 0.0031308f) c * 12.92f else 1.055f * c.pow(1f / 2.4f) - 0.055f
    }
}

/** Um aviso do campo, antes do motor: [code] vira o texto na tela (PluginCreatorScreen). */
internal data class DraftIssue(val field: String, val code: String, val index: Int = -1)

/** O que dá para avisar na hora; o resto (GLSL, palavras reservadas, pilha) o motor diz com arquivo e linha. */
internal fun PluginDraft.validate(): List<DraftIssue> {
    val out = ArrayList<DraftIssue>()
    if (name.isBlank()) out += DraftIssue("name", "name_empty")
    val trimmed = name.trim()
    if (trimmed.codePointCount(0, trimmed.length) > 64) out += DraftIssue("name", "name_long")
    if (!PluginDraft.PLUGIN_ID.matches(id) || id.startsWith('.') || id.endsWith('.') || ".." in id) out += DraftIssue("id", "id_invalid")
    if (!PluginDraft.VERSION.matches(version)) out += DraftIssue("version", "version_invalid")
    if (params.size > PluginDraft.MAX_PARAMS) out += DraftIssue("params", "params_many")
    val seen = HashSet<String>()
    params.forEachIndexed { i, p ->
        val reservedPrefix = PluginDraft.RESERVED_PREFIX.any { p.id.startsWith(it) }
        if (!PluginDraft.PARAM_ID.matches(p.id) || reservedPrefix || "__" in p.id || p.id in PluginDraft.RESERVED)
            out += DraftIssue("param.id", "param_id_invalid", i)
        else if (!seen.add(p.id)) out += DraftIssue("param.id", "param_id_duplicate", i)
        if (p.type.numeric) {
            if (!(p.min < p.max)) out += DraftIssue("param.range", "param_range", i)
            else if (p.def < p.min || p.def > p.max) out += DraftIssue("param.default", "param_default", i)
        }
        if (p.type == DraftParamType.ENUM && (p.options.isEmpty() || p.options.size > 32 || p.options.any { it.isBlank() }))
            out += DraftIssue("param.options", "param_options", i)
    }
    if (isShader) {
        if (shader.isBlank()) out += DraftIssue("shader", "shader_empty")
        else if (!shader.contains("aurea_main")) out += DraftIssue("shader", "shader_main")
        if (margin < 0f || margin > 4096f) out += DraftIssue("margin", "margin_range")
    } else {
        if (stack.isEmpty()) out += DraftIssue("stack", "stack_empty")
        if (stack.size > PluginDraft.MAX_STACK) out += DraftIssue("stack", "stack_many")
    }
    return out
}

/** Os rascunhos ficam em `files/plugin-drafts/<pasta>/` (plugin.json + main.frag). */
internal object PluginDraftStore {
    fun root(filesDir: File): File = File(filesDir, "plugin-drafts")

    fun save(filesDir: File, d: PluginDraft): File {
        val dir = File(root(filesDir), d.folder).apply { mkdirs() }
        File(dir, "plugin.json").writeText(d.toManifest().toString(2))
        val shader = File(dir, PluginDraft.SHADER_FILE)
        if (d.isShader) shader.writeText(d.shader) else shader.delete()
        return dir
    }

    fun load(dir: File, locale: String): PluginDraft? = runCatching {
        val m = JSONObject(File(dir, "plugin.json").readText())
        val shader = File(dir, PluginDraft.SHADER_FILE).takeIf { it.isFile }?.readText().orEmpty()
        PluginDraft.fromManifest(m, shader, dir.name, locale)
    }.getOrNull()

    fun list(filesDir: File, locale: String): List<PluginDraft> =
        (root(filesDir).listFiles()?.filter { it.isDirectory } ?: emptyList())
            .sortedByDescending { File(it, "plugin.json").lastModified() }
            .mapNotNull { load(it, locale) }

    fun delete(filesDir: File, folder: String) {
        if (folder.isNotEmpty() && !folder.contains('/') && !folder.contains("..")) File(root(filesDir), folder).deleteRecursively()
    }
}
