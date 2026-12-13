package com.aurea.aurea.state

import org.json.JSONObject

/**
 * A ficha da Home (`<projeto>.aurea.meta.json`) lida SEM confiar nela.
 *
 * Galaxy A32, build 2125: "importei o arquivo do projeto e o app fechou; limpei
 * o cache e ele não abre mais". O import grava um sidecar só com o título, e
 * `JSONObject.optDouble("fps")` de chave ausente é **NaN**, não o padrão. O NaN
 * ia para `formatFps` → `roundToInt()` → IllegalArgumentException na composição
 * do cartão da Home — a cada abertura, porque o sidecar mora em `files/` (limpar
 * o cache não o apaga). Aqui todo número sai finito e dentro de uma faixa útil;
 * o que não serve vira o padrão.
 */
internal object ProjectMeta {
    const val DEFAULT_FPS = 30f
    private const val MAX_FPS = 1000f
    private const val MAX_SIDE = 65_536
    private const val MAX_TITLE = 200

    /** fps finito em (0, 1000]; o resto é 30. */
    fun sanitizeFps(value: Double?): Float {
        val v = value ?: return DEFAULT_FPS
        if (v.isNaN() || v.isInfinite() || v <= 0.0 || v > MAX_FPS) return DEFAULT_FPS
        return v.toFloat()
    }

    fun sanitizeSide(value: Int): Int = if (value in 1..MAX_SIDE) value else 0

    /**
     * O cartão de um projeto. `json` = conteúdo do sidecar (null = não há ou
     * ilegível); `thumbExists` confere a miniatura sem tocar em disco nos testes.
     */
    fun entry(
        path: String,
        fileName: String,
        modifiedMs: Long,
        json: String?,
        thumbExists: (String) -> Boolean,
    ): ProjectEntry {
        val j = json?.let { runCatching { JSONObject(it) }.getOrNull() }
        val thumb = j?.optString("thumbnail")?.takeIf { it.isNotEmpty() && thumbExists(it) }
        val title = j?.optString("title")?.trim()?.takeIf { it.isNotEmpty() }?.take(MAX_TITLE) ?: fileName
        val fps = if (j != null && j.has("fps")) sanitizeFps(j.optDouble("fps", Double.NaN)) else DEFAULT_FPS
        val duration = j?.optInt("durationFrames", 0)?.takeIf { it >= 0 } ?: 0
        return ProjectEntry(
            path = path,
            title = title,
            modifiedMs = modifiedMs,
            width = sanitizeSide(j?.optInt("width", 0) ?: 0),
            height = sanitizeSide(j?.optInt("height", 0) ?: 0),
            fps = fps,
            durationFrames = duration,
            thumbnailPath = thumb,
            pinned = j?.optBoolean(ProjectLibrary.KEY_PINNED, false) == true,
            favorite = j?.optBoolean(ProjectLibrary.KEY_FAVORITE, false) == true,
            tags = j?.let { ProjectLibrary.tagsOf(it) }.orEmpty(),
        )
    }
}

/** 1.2.0 (F12): fixado, favorito e tags de um projeto. */
data class LibraryInfo(val pinned: Boolean = false, val favorite: Boolean = false, val tags: List<String> = emptyList()) {
    /** Para a ponte (AureaEngine.exportProjectPackage). */
    fun toBridge(): Array<String> = arrayOf(if (pinned) "1" else "0", if (favorite) "1" else "0") + tags.toTypedArray()
}

/**
 * 1.2.0 (F12): a organização da biblioteca mora na ficha `.meta.json` do projeto
 * (sobrevive a atualizações do app) e viaja no `.aureaproj` (manifesto do motor).
 * Quem reescreve a ficha (autosave, duplicar, importar) passa por [carry]/[put].
 */
internal object ProjectLibrary {
    const val KEY_PINNED = "pinned"
    const val KEY_FAVORITE = "favorite"
    const val KEY_TAGS = "tags"
    const val MAX_TAG = 40
    const val MAX_TAGS = 32

    fun clean(tag: String): String = tag.replace('\n', ' ').trim().take(MAX_TAG)

    fun tagsOf(j: JSONObject): List<String> {
        val a = j.optJSONArray(KEY_TAGS) ?: return emptyList()
        val out = LinkedHashSet<String>()
        for (i in 0 until a.length()) {
            val t = clean(a.optString(i, ""))
            if (t.isNotEmpty() && out.size < MAX_TAGS) out += t
        }
        return out.toList()
    }

    fun of(j: JSONObject): LibraryInfo =
        LibraryInfo(j.optBoolean(KEY_PINNED, false), j.optBoolean(KEY_FAVORITE, false), tagsOf(j))

    /** Grava a organização em `j` (só o que não é o padrão: ficha antiga fica igual). */
    fun put(j: JSONObject, info: LibraryInfo) {
        j.remove(KEY_PINNED); j.remove(KEY_FAVORITE); j.remove(KEY_TAGS)
        if (info.pinned) j.put(KEY_PINNED, true)
        if (info.favorite) j.put(KEY_FAVORITE, true)
        val tags = info.tags.map(::clean).filter { it.isNotEmpty() }.distinct().take(MAX_TAGS)
        if (tags.isNotEmpty()) j.put(KEY_TAGS, org.json.JSONArray(tags))
    }

    fun read(projectPath: String): LibraryInfo {
        val f = java.io.File("$projectPath.meta.json")
        val j = runCatching { JSONObject(f.readText()) }.getOrNull() ?: return LibraryInfo()
        return of(j)
    }

    /** A ficha nova `into` herda a organização da ficha `old` (se houver). */
    fun carry(old: java.io.File, into: JSONObject) {
        val j = runCatching { JSONObject(old.readText()) }.getOrNull() ?: return
        put(into, of(j))
    }

    /** Pacote importado: [código, título, versão, religadas, ausentes, fixado, favorito, tags]. */
    fun fromImport(r: Array<String>): LibraryInfo =
        LibraryInfo(
            pinned = r.getOrNull(5) == "1",
            favorite = r.getOrNull(6) == "1",
            tags = r.getOrNull(7).orEmpty().split('\n').map(::clean).filter { it.isNotEmpty() }.distinct().take(MAX_TAGS),
        )
}
