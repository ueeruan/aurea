package com.aurea.aurea.editor

import org.json.JSONArray
import org.json.JSONObject

// =============================================================================
// F11 (1.2.0): PASTAS PARA FONTES IMPORTADAS. Organização do app (como as
// favoritas): o motor não sabe delas. Uma pasta é {id, nome}; cada face entra em
// no máximo uma pasta pela chave "família|peso|itálico" (FontPrefs.key). Apagar
// uma pasta só tira o mapa: as fontes voltam para a lista geral e nenhum
// arquivo é apagado. Par do `FontFolders` do FontBrowserView.swift (mesmas
// regras e o MESMO JSON, guardado em "aurea.fonts" → "folders" no Android e em
// UserDefaults "aurea.fonts.folders" no iOS):
//
//   {"v":1,"folders":[{"id":"f1","name":"Montserrat"}],"map":{"Montserrat|400|0":"f1"}}
// =============================================================================

/** Uma pasta de fontes importadas. */
data class FontFolder(val id: String, val name: String)

/** As pastas em ordem e o mapa chave-da-face → id da pasta (imutável). */
data class FontFolderState(val folders: List<FontFolder> = emptyList(), val map: Map<String, String> = emptyMap())

/** Sugestão feita ao importar: guardar [keys] na pasta [name] (criada se não existir). */
data class FontGroupOffer(val name: String, val keys: List<String>)

/**
 * A grade do modo pastas: cada pasta (na ordem da lista) com os índices das suas
 * faces na lista visível, e os índices das faces sem pasta (a lista geral).
 */
data class FontFolderSections(val folders: List<Pair<FontFolder, List<Int>>>, val loose: List<Int>)

/** As contas puras das pastas (testadas em FontFoldersTest; gêmeas do Swift). */
internal object FontFolders {
    const val VERSION = 1
    /** Nome com no máximo 60 caracteres, sem espaços nas pontas. */
    const val NAME_MAX = 60

    /**
     * Palavras de peso/itálico que algumas fontes põem no FIM do nome da família
     * ("Montserrat SemiBold", "Inter Extra Light Italic"): saem para achar a
     * família de base ao sugerir a pasta.
     */
    private val STYLE_WORDS = setOf(
        "thin", "hairline", "extralight", "ultralight", "light", "book", "regular", "normal", "medium",
        "semibold", "demibold", "bold", "extrabold", "ultrabold", "black", "heavy", "italic", "oblique",
        "extra", "semi", "demi", "ultra",
    )

    fun cleanName(name: String): String = name.trim().replace(Regex("\\s+"), " ").take(NAME_MAX).trim()

    fun decode(json: String?): FontFolderState {
        if (json.isNullOrBlank()) return FontFolderState()
        return try {
            val o = JSONObject(json)
            val folders = ArrayList<FontFolder>()
            val ids = HashSet<String>()
            val arr = o.optJSONArray("folders") ?: JSONArray()
            for (i in 0 until arr.length()) {
                val f = arr.optJSONObject(i) ?: continue
                val id = f.optString("id")
                val name = cleanName(f.optString("name"))
                if (id.isEmpty() || name.isEmpty() || !ids.add(id)) continue
                folders += FontFolder(id, name)
            }
            val map = LinkedHashMap<String, String>()
            o.optJSONObject("map")?.let { m ->
                for (k in m.keys()) {
                    val id = m.optString(k)
                    if (id in ids) map[k] = id
                }
            }
            FontFolderState(folders, map)
        } catch (_: Exception) {
            FontFolderState()
        }
    }

    fun encode(s: FontFolderState): String {
        val arr = JSONArray()
        for (f in s.folders) arr.put(JSONObject().put("id", f.id).put("name", f.name))
        val map = JSONObject()
        for ((k, v) in s.map) map.put(k, v)
        return JSONObject().put("v", VERSION).put("folders", arr).put("map", map).toString()
    }

    fun folderOf(s: FontFolderState, key: String): FontFolder? = s.map[key]?.let { id -> s.folders.firstOrNull { it.id == id } }

    fun findByName(s: FontFolderState, name: String): FontFolder? {
        val n = cleanName(name)
        return s.folders.firstOrNull { it.name.equals(n, ignoreCase = true) }
    }

    /** Próximo id livre: "f1", "f2"… (o maior número + 1). */
    private fun nextId(s: FontFolderState): String =
        "f" + ((s.folders.maxOfOrNull { it.id.removePrefix("f").toIntOrNull() ?: 0 } ?: 0) + 1)

    /**
     * Cria a pasta [name] no fim da lista. Já existe uma com esse nome (sem
     * diferenciar maiúsculas)? Devolve a dela. Nome vazio: nada muda (id nulo).
     */
    fun create(s: FontFolderState, name: String): Pair<FontFolderState, String?> {
        val n = cleanName(name)
        if (n.isEmpty()) return s to null
        findByName(s, n)?.let { return s to it.id }
        val id = nextId(s)
        return s.copy(folders = s.folders + FontFolder(id, n)) to id
    }

    /**
     * Renomeia. Se OUTRA pasta já tem o nome novo, as duas viram uma só: as
     * fontes desta vão para aquela e esta some.
     */
    fun rename(s: FontFolderState, id: String, name: String): FontFolderState {
        val n = cleanName(name)
        if (n.isEmpty() || s.folders.none { it.id == id }) return s
        val other = s.folders.firstOrNull { it.id != id && it.name.equals(n, ignoreCase = true) }
        if (other != null) {
            return FontFolderState(s.folders.filter { it.id != id }, s.map.mapValues { (_, v) -> if (v == id) other.id else v })
        }
        return s.copy(folders = s.folders.map { if (it.id == id) it.copy(name = n) else it })
    }

    /** Apaga a pasta: as fontes dela voltam para a lista geral (nenhum arquivo sai). */
    fun delete(s: FontFolderState, id: String): FontFolderState =
        FontFolderState(s.folders.filter { it.id != id }, s.map.filterValues { it != id })

    /** Move as faces [keys] para a pasta [id]; id nulo (ou desconhecido) = lista geral. */
    fun move(s: FontFolderState, keys: Collection<String>, id: String?): FontFolderState {
        val target = id?.takeIf { want -> s.folders.any { it.id == want } }
        val map = LinkedHashMap(s.map)
        for (k in keys) if (target == null) map.remove(k) else map[k] = target
        return s.copy(map = map)
    }

    /** A face foi apagada do app: sai do mapa. */
    fun forget(s: FontFolderState, key: String): FontFolderState =
        if (key in s.map) s.copy(map = s.map - key) else s

    /** "Montserrat SemiBold" → "Montserrat"; "Inter Extra Light Italic" → "Inter". */
    fun baseFamily(family: String): String {
        val tokens = family.trim().split(Regex("[\\s_-]+")).filter { it.isNotEmpty() }.toMutableList()
        while (tokens.size > 1 && tokens.last().lowercase() in STYLE_WORDS) tokens.removeAt(tokens.size - 1)
        return tokens.joinToString(" ").ifEmpty { family.trim() }
    }

    /**
     * Sugestões ao importar: as faces do lote ([imported] = família, chave) são
     * juntadas pela família de base. Vira sugestão o grupo com 2+ faces que
     * ainda não estão em pasta — ou 1+ quando já existe uma pasta com esse nome.
     */
    fun offers(s: FontFolderState, imported: List<Pair<String, String>>): List<FontGroupOffer> {
        val groups = LinkedHashMap<String, Pair<String, LinkedHashSet<String>>>()
        for ((family, key) in imported) {
            val base = cleanName(baseFamily(family))
            if (base.isEmpty()) continue
            val g = groups.getOrPut(base.lowercase()) { base to LinkedHashSet() }
            g.second += key
        }
        return groups.values.mapNotNull { (name, keys) ->
            val loose = keys.filter { it !in s.map }
            val min = if (findByName(s, name) != null) 1 else 2
            if (loose.size >= min) FontGroupOffer(name, loose) else null
        }
    }

    /**
     * Separa a lista visível ([keys] na ordem da tela) em pastas e lista geral.
     * Com busca ([searching]), pastas sem nenhuma face encontrada somem.
     */
    fun sections(keys: List<String>, s: FontFolderState, searching: Boolean): FontFolderSections {
        val known = s.folders.map { it.id }.toSet()
        val byFolder = HashMap<String, MutableList<Int>>()
        val loose = ArrayList<Int>()
        keys.forEachIndexed { i, k ->
            val id = s.map[k]?.takeIf { it in known }
            if (id == null) loose += i else byFolder.getOrPut(id) { ArrayList() } += i
        }
        val folders = s.folders.map { it to (byFolder[it.id] ?: emptyList<Int>()) }.filter { !searching || it.second.isNotEmpty() }
        return FontFolderSections(folders, loose)
    }

    /** "Agrupar": a pasta com o nome da sugestão (criada ou a que já existe) recebe as faces. */
    fun accept(s: FontFolderState, offer: FontGroupOffer): Pair<FontFolderState, String?> {
        val (created, id) = create(s, offer.name)
        if (id == null) return s to null
        return move(created, offer.keys, id) to id
    }
}
