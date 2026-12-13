package com.aurea.aurea.editor

import android.content.Context
import android.content.SharedPreferences
import android.graphics.Typeface
import android.net.Uri
import androidx.activity.compose.BackHandler
import androidx.activity.compose.rememberLauncherForActivityResult
import androidx.activity.result.contract.ActivityResultContracts
import androidx.compose.foundation.background
import androidx.compose.foundation.border
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.Spacer
import androidx.compose.foundation.layout.WindowInsets
import androidx.compose.foundation.layout.fillMaxHeight
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.height
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.safeDrawing
import androidx.compose.foundation.layout.size
import androidx.compose.foundation.layout.width
import androidx.compose.foundation.layout.windowInsetsPadding
import androidx.compose.foundation.lazy.grid.GridCells
import androidx.compose.foundation.lazy.grid.GridItemSpan
import androidx.compose.foundation.lazy.grid.LazyVerticalGrid
import androidx.compose.foundation.lazy.grid.items
import androidx.compose.foundation.rememberScrollState
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.foundation.text.BasicTextField
import androidx.compose.foundation.text.KeyboardActions
import androidx.compose.foundation.text.KeyboardOptions
import androidx.compose.foundation.verticalScroll
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.derivedStateOf
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.alpha
import androidx.compose.ui.draw.clip
import androidx.compose.ui.draw.drawBehind
import androidx.compose.ui.focus.FocusRequester
import androidx.compose.ui.focus.focusRequester
import androidx.compose.ui.geometry.Offset
import androidx.compose.ui.graphics.SolidColor
import androidx.compose.ui.platform.LocalContext
import androidx.compose.ui.platform.testTag
import androidx.compose.ui.res.stringResource
import androidx.compose.ui.semantics.CustomAccessibilityAction
import androidx.compose.ui.semantics.contentDescription
import androidx.compose.ui.semantics.customActions
import androidx.compose.ui.semantics.heading
import androidx.compose.ui.semantics.selected
import androidx.compose.ui.semantics.semantics
import androidx.compose.ui.semantics.stateDescription
import androidx.compose.ui.text.AnnotatedString
import androidx.compose.ui.text.SpanStyle
import androidx.compose.ui.text.TextStyle
import androidx.compose.ui.text.buildAnnotatedString
import androidx.compose.ui.text.font.FontFamily
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.text.input.ImeAction
import androidx.compose.ui.text.style.TextAlign
import androidx.compose.ui.text.style.TextOverflow
import androidx.compose.ui.text.withStyle
import androidx.compose.ui.unit.dp
import androidx.compose.ui.unit.sp
import androidx.compose.ui.window.Dialog
import androidx.compose.ui.window.DialogProperties
import com.aurea.aurea.R
import com.aurea.aurea.state.EditorStore
import com.aurea.aurea.ui.ds.AureaAlert
import com.aurea.aurea.ui.ds.uniqueListKeys
import com.aurea.aurea.ui.ds.AureaDialog
import com.aurea.aurea.ui.ds.AureaNamePrompt
import com.aurea.aurea.ui.ds.DialogAction
import com.aurea.aurea.ui.ds.DialogRole
import com.aurea.aurea.ui.theme.AureaColors
import com.aurea.aurea.ui.theme.AureaType
import com.aurea.aurea.ui.theme.CupertinoGlyph
import com.aurea.aurea.ui.theme.CupertinoIcon
import com.aurea.aurea.ui.theme.tocavel
import java.io.File
import java.text.DateFormat
import java.util.Date

// =============================================================================
// Omega conteúdo (área 06, P0-2 / P0-3 / P1-12): o NAVEGADOR DE FONTES em tela
// cheia e as preferências de fonte do aparelho (favoritas, recentes, uso,
// filtros). O mini navegador do modo de texto (TextMode.kt) usa as mesmas
// regras daqui. Par do FontBrowserView.swift (mesmos ids e chaves).
// =============================================================================

/** Bits de escrita do motor (FontEntry::scripts) e categorias (FontEntry::category). */
internal object FontScripts {
    const val LATIN = 1 shl 0
    const val GREEK = 1 shl 1
    const val CYRILLIC = 1 shl 2
    const val HEBREW = 1 shl 3
    const val ARABIC = 1 shl 4
    const val THAI = 1 shl 5
    const val KOREAN = 1 shl 6
    const val JAPANESE = 1 shl 7
    const val CHINESE = 1 shl 8
    const val DEVANAGARI = 1 shl 9
    /** A ordem do menu "Escrita" (bit, rótulo). */
    val menu = listOf(
        LATIN to R.string.om_fb_script_latin, GREEK to R.string.om_fb_script_greek, CYRILLIC to R.string.om_fb_script_cyrillic,
        HEBREW to R.string.om_fb_script_hebrew, ARABIC to R.string.om_fb_script_arabic, THAI to R.string.om_fb_script_thai,
        KOREAN to R.string.om_fb_script_korean, JAPANESE to R.string.om_fb_script_japanese, CHINESE to R.string.om_fb_script_chinese,
        DEVANAGARI to R.string.om_fb_script_devanagari,
    )
    /** Categorias (FontCategory do motor) e o filtro "Importadas" (bit 5). */
    val categories = listOf(
        0 to R.string.om_fb_cat_sans, 1 to R.string.om_fb_cat_serif, 2 to R.string.om_fb_cat_display,
        3 to R.string.om_fb_cat_handwriting, 4 to R.string.om_fb_cat_mono,
    )
    val categoryTags = listOf("sans", "serif", "display", "handwriting", "mono")
    const val FILTER_FAVORITE = 1 shl 5
    const val FILTER_IMPORTED = 1 shl 6

    /**
     * Amostra própria do AUREA: latim, ou — se a face cobre UMA só escrita não
     * latina — uma amostra curta dessa escrita (+ "Abcd" no navegador).
     * Ideogramas contam junto do japonês/coreano.
     */
    fun sample(scripts: Int, long: Boolean): String {
        var other = scripts and LATIN.inv()
        // Grego e cirílico vêm de brinde em fontes de outras escritas: não contam.
        val primary = JAPANESE or KOREAN or CHINESE or ARABIC or HEBREW or THAI or DEVANAGARI
        if (other and primary != 0) other = other and (GREEK or CYRILLIC).inv()
        if (other and (JAPANESE or KOREAN) != 0) other = other and CHINESE.inv()
        val own = when (other) {
            GREEK -> "Αβγ"
            CYRILLIC -> "Абв"
            HEBREW -> "אבג"
            ARABIC -> "أبج"
            THAI -> "กขค"
            KOREAN -> "가나다"
            JAPANESE -> "あいう"
            CHINESE -> "中文字"
            DEVANAGARI -> "कखग"
            else -> null
        }
        return when {
            own == null -> if (long) "Abcdefg" else "Abc"
            long -> "$own Abcd"
            else -> own
        }
    }
}

/**
 * Preferências de fonte do aparelho (`aurea.fonts`): favoritas, recentes
 * (até 12), quantas vezes cada uma foi usada ("Mais usadas"), ordenação,
 * filtros e escrita. Chave da face = "família|peso|itálico".
 */
internal object FontPrefs {
    private const val FILE = "aurea.fonts"
    private var prefs: SharedPreferences? = null

    var favorites by mutableStateOf<Set<String>>(emptySet())
        private set
    var recents by mutableStateOf<List<String>>(emptyList())
        private set
    var useCount by mutableStateOf<Map<String, Int>>(emptyMap())
        private set
    /** 0 mais usadas, 1 A–Z. */
    var sort by mutableStateOf(0)
        private set
    /** Bits 0..4 categorias, 5 favoritas, 6 importadas. */
    var filters by mutableStateOf(0)
        private set
    /** Bit da escrita escolhida (0 = todas). */
    var script by mutableStateOf(0)
        private set
    /** F11: pastas das fontes importadas (chave "folders", JSON de [FontFolders]). */
    var folders by mutableStateOf(FontFolderState())
        private set
    /** F11: sugestões de agrupar feitas ao importar (a primeira é a que aparece). */
    var groupOffers by mutableStateOf<List<FontGroupOffer>>(emptyList())
        private set

    fun key(f: EditorStore.FontItem): String = "${f.family}|${f.weight}|${if (f.italic) 1 else 0}"

    fun load(context: Context) {
        if (prefs != null) return
        val p = context.applicationContext.getSharedPreferences(FILE, Context.MODE_PRIVATE)
        prefs = p
        favorites = p.getStringSet("favorites", emptySet())?.toSet() ?: emptySet()
        recents = p.getString("recents", "").orEmpty().split('\n').filter { it.isNotEmpty() }
        useCount = p.getString("useCount", "").orEmpty().split('\n').mapNotNull { line ->
            val t = line.lastIndexOf('\t')
            if (t <= 0) null else line.substring(0, t) to (line.substring(t + 1).toIntOrNull() ?: 0)
        }.toMap()
        sort = p.getInt("sort", 0).coerceIn(0, 1)
        filters = p.getInt("filters", 0)
        script = p.getInt("script", 0)
        folders = FontFolders.decode(p.getString("folders", null))
    }

    // --- F11: pastas das fontes importadas ----------------------------------------------
    private fun saveFolders(s: FontFolderState) {
        folders = s
        prefs?.edit()?.putString("folders", FontFolders.encode(s))?.apply()
    }

    /** Cria (ou acha pelo nome) a pasta; devolve o id, nulo para nome vazio. */
    fun createFolder(name: String): String? {
        val (s, id) = FontFolders.create(folders, name)
        saveFolders(s)
        return id
    }

    fun renameFolder(id: String, name: String) = saveFolders(FontFolders.rename(folders, id, name))

    /** As fontes da pasta voltam para a lista geral; nenhum arquivo é apagado. */
    fun deleteFolder(id: String) = saveFolders(FontFolders.delete(folders, id))

    /** [id] nulo = lista geral. */
    fun moveToFolder(keys: Collection<String>, id: String?) = saveFolders(FontFolders.move(folders, keys, id))

    /** A fonte importada foi apagada: sai do mapa das pastas. */
    fun forgetFont(key: String) = saveFolders(FontFolders.forget(folders, key))

    /** Depois de um lote importado: guarda as sugestões de agrupar por família. */
    fun offerGrouping(imported: List<EditorStore.FontItem>) {
        val pending = groupOffers.flatMap { it.keys }.toSet()
        val fresh = FontFolders.offers(folders, imported.filter { key(it) !in pending }.map { it.family to key(it) })
        if (fresh.isNotEmpty()) groupOffers = groupOffers + fresh
    }

    /** Resposta à primeira sugestão; "Agrupar" devolve o nome da pasta usada. */
    fun answerGroupOffer(accept: Boolean): String? {
        val offer = groupOffers.firstOrNull() ?: return null
        groupOffers = groupOffers.drop(1)
        if (!accept) return null
        val (s, id) = FontFolders.accept(folders, offer)
        saveFolders(s)
        return s.folders.firstOrNull { it.id == id }?.name
    }

    fun toggleFavorite(f: EditorStore.FontItem) {
        val k = key(f)
        favorites = if (k in favorites) favorites - k else favorites + k
        prefs?.edit()?.putStringSet("favorites", favorites)?.apply()
    }

    /** A face foi aplicada: vai para o topo das recentes e conta um uso. */
    fun recordUse(f: EditorStore.FontItem) {
        val k = key(f)
        recents = (listOf(k) + recents.filter { it != k }).take(12)
        useCount = useCount + (k to ((useCount[k] ?: 0) + 1))
        prefs?.edit()
            ?.putString("recents", recents.joinToString("\n"))
            ?.putString("useCount", useCount.entries.joinToString("\n") { "${it.key}\t${it.value}" })
            ?.apply()
    }

    @JvmName("saveSort") fun setSort(v: Int) { sort = v; prefs?.edit()?.putInt("sort", v)?.apply() }
    fun toggleFilter(bit: Int) { filters = filters xor bit; prefs?.edit()?.putInt("filters", filters)?.apply() }
    @JvmName("saveScript") fun setScript(bit: Int) { script = bit; prefs?.edit()?.putInt("script", bit)?.apply() }

    /**
     * O mini navegador (regra da referência): favoritas em A–Z; recentes sem as
     * 3 primeiras favoritas — todas sem favoritas, senão max(6 − favoritas, 3);
     * a fonte atual na frente se não estiver na lista. Devolve (face, cabeçalho)
     * com cabeçalho 1 = relógio (1ª recente), 2 = estrela (1ª favorita).
     */
    fun miniList(all: List<EditorStore.FontItem>, current: EditorStore.FontItem?): List<Pair<EditorStore.FontItem?, Int>> {
        val byKey = all.associateBy { key(it) }
        val favs = favorites.mapNotNull { byKey[it] }.sortedWith(compareBy(String.CASE_INSENSITIVE_ORDER) { "${it.family} ${it.style}" })
        val firstFavs = favs.take(3).map { key(it) }.toSet()
        val rec = recents.mapNotNull { byKey[it] }.filter { key(it) !in firstFavs }
        val n = if (favs.isEmpty()) rec.size else maxOf(6 - favs.size, 3)
        val recShown = rec.take(n)
        val out = ArrayList<Pair<EditorStore.FontItem?, Int>>()
        val listed = (recShown + favs).map { key(it) }.toSet()
        if (current == null || key(current) !in listed) out += current to 0
        recShown.forEachIndexed { i, f -> out += f to (if (i == 0) 1 else 0) }
        favs.forEachIndexed { i, f -> out += f to (if (i == 0) 2 else 0) }
        return out
    }
}

/** Pedido de abrir o navegador de fontes fora do modo de texto (o Dock da UI Edição). */
internal object FontBrowserRequest {
    var open by mutableStateOf(false)
}

/** Prévia de cada face na PRÓPRIA fonte (um Typeface por arquivo, guardado). */
private val faceCache = HashMap<String, FontFamily?>()

/** 0.5.3: quantas faces à frente da última célula visível são abertas em segundo plano. */
private const val FONT_FACE_AHEAD = 16

// 0.5.3: o mapa passa a ser usado também pela thread de IO que abre as faces das
// próximas linhas (FontBrowserDialog). A leitura do arquivo fica FORA do lock: a
// thread principal nunca espera a de IO, no máximo abre a mesma face duas vezes.
internal fun fontFamilyOf(path: String?): FontFamily? {
    if (path.isNullOrEmpty()) return null
    synchronized(faceCache) { if (faceCache.containsKey(path)) return faceCache[path] }
    val face = try {
        if (File(path).exists()) FontFamily(Typeface.createFromFile(path)) else null
    } catch (_: Exception) {
        null
    }
    return synchronized(faceCache) {
        if (faceCache.containsKey(path)) faceCache[path] else face.also { faceCache[path] = it }
    }
}

/** Busca da referência: o início do nome ou o início de uma palavra dele. */
internal fun fontMatches(name: String, query: String): Int {
    if (query.isBlank()) return 0
    val n = name.lowercase()
    val q = query.trim().lowercase()
    if (n.startsWith(q)) return 0
    val at = n.indexOf(" $q")
    return if (at >= 0) at + 1 else -1
}

/** Nome com o trecho buscado em destaque e o resto em texto secundário. */
private fun highlighted(name: String, query: String): AnnotatedString {
    val at = fontMatches(name, query)
    if (query.isBlank() || at < 0) return AnnotatedString(name)
    val end = (at + query.trim().length).coerceAtMost(name.length)
    return buildAnnotatedString {
        withStyle(SpanStyle(color = AureaColors.Muted)) { append(name.substring(0, at)) }
        withStyle(SpanStyle(color = AureaColors.Accent)) { append(name.substring(at, end)) }
        withStyle(SpanStyle(color = AureaColors.Muted)) { append(name.substring(end)) }
    }
}

/**
 * O navegador de fontes em tela cheia: barra ☰ · título · 🔍, grade de 2
 * colunas com uma célula de 100 dp por face, ★ para favoritar, ícone das
 * importadas (detalhes e "Apagar fonte") e a gaveta de filtros. Tocar na
 * célula aplica a face ([onPick]) e fecha.
 *
 * F11: só com a categoria "Importadas" ligada (sem outra categoria nem
 * favoritas), a grade mostra as PASTAS (linhas que abrem e fecham, com
 * renomear/apagar) e depois a lista geral; o "+" da barra cria uma pasta.
 * Toque longo numa fonte importada (em qualquer modo) começa a seleção
 * múltipla, com "Mover para pasta…".
 */
@Composable
internal fun FontBrowserDialog(store: EditorStore, onPick: (EditorStore.FontItem) -> Unit, onDismiss: () -> Unit) {
    val context = LocalContext.current
    LaunchedEffect(Unit) { FontPrefs.load(context); store.loadFonts() }
    val fonts by remember(store) { derivedStateOf { store.fonts } }
    var query by remember { mutableStateOf("") }
    var searching by remember { mutableStateOf(false) }
    var drawer by remember { mutableStateOf(false) }
    var details by remember { mutableStateOf<EditorStore.FontItem?>(null) }
    // F11: seleção (chaves das faces), pastas abertas e os diálogos das pastas.
    var selected by remember { mutableStateOf<Set<String>>(emptySet()) }
    var expanded by remember { mutableStateOf<Set<String>>(emptySet()) }
    var folderPrompt by remember { mutableStateOf<FolderPrompt?>(null) }
    var folderToDelete by remember { mutableStateOf<FontFolder?>(null) }
    var moving by remember { mutableStateOf(false) }
    val selecting = selected.isNotEmpty()
    val pick = rememberLauncherForActivityResult(ActivityResultContracts.OpenMultipleDocuments()) { uris: List<Uri> ->
        if (uris.isNotEmpty()) store.importFonts(uris)
    }
    val filters = FontPrefs.filters
    val script = FontPrefs.script
    val sort = FontPrefs.sort
    val favorites = FontPrefs.favorites
    val folderState = FontPrefs.folders
    val visible = remember(fonts, query, filters, script, sort, favorites, FontPrefs.useCount) {
        val cats = (0..4).filter { filters and (1 shl it) != 0 }.toSet()
        val importedOn = filters and FontScripts.FILTER_IMPORTED != 0
        val favOn = filters and FontScripts.FILTER_FAVORITE != 0
        val noCategory = cats.isEmpty() && !importedOn
        fonts.filter { f ->
            val fav = FontPrefs.key(f) in favorites
            val catOk = noCategory || f.category in cats || (importedOn && f.imported)
            val scriptOk = script == 0 || (f.scripts and script) != 0
            ((favOn && fav) || (catOk && scriptOk && (!favOn || !noCategory || fav))) &&
                fontMatches("${f.family} ${f.style}", query) >= 0
        }.let { list ->
            if (sort == 0) list.sortedWith(compareByDescending<EditorStore.FontItem> { FontPrefs.useCount[FontPrefs.key(it)] ?: 0 }
                .thenBy(String.CASE_INSENSITIVE_ORDER) { it.family }.thenBy { it.italic }.thenBy { it.weight })
            else list.sortedWith(compareBy<EditorStore.FontItem, String>(String.CASE_INSENSITIVE_ORDER) { it.family }.thenBy { it.italic }.thenBy { it.weight })
        }
    }
    // F11: modo pastas = só "Importadas" (a lista visível tem só fontes importadas).
    val folderMode = filters and FontScripts.FILTER_IMPORTED != 0 && filters and FontScripts.FILTER_FAVORITE == 0 &&
        (0..4).none { filters and (1 shl it) != 0 }
    val sections = remember(visible, folderState, folderMode, query) {
        if (!folderMode) null else FontFolders.sections(visible.map { FontPrefs.key(it) }, folderState, searching = query.isNotBlank())
    }
    // A ordem na tela (pastas abertas + lista geral): para abrir as faces adiante.
    val shown = remember(visible, sections, expanded, query) {
        if (sections == null) visible
        else sections.folders.filter { it.first.id in expanded || query.isNotBlank() }.flatMap { it.second }.map { visible[it] } +
            sections.loose.map { visible[it] }
    }
    val title = browserTitle(filters, script)
    /** Move a seleção para a pasta (nulo = lista geral), avisa e sai da seleção. */
    val moveSelection = { id: String? ->
        FontPrefs.moveToFolder(selected, id)
        val name = id?.let { want -> FontPrefs.folders.folders.firstOrNull { it.id == want }?.name }
        store.showToast(if (name != null) context.getString(R.string.fonts_moved, name) else context.getString(R.string.fonts_moved_general))
        if (id != null) expanded = expanded + id
        selected = emptySet()
    }
    Dialog(onDismissRequest = onDismiss, properties = DialogProperties(usePlatformDefaultWidth = false, decorFitsSystemWindows = false)) {
        // Dentro da janela do diálogo: o Voltar fecha a gaveta, a seleção e a busca antes do navegador.
        BackHandler(enabled = drawer || searching || selecting) {
            when {
                drawer -> drawer = false
                selecting -> selected = emptySet()
                else -> { searching = false; query = "" }
            }
        }
        Box(Modifier.fillMaxSize().background(AureaColors.ContentBrowser).windowInsetsPadding(WindowInsets.safeDrawing).testTag("font.browser")) {
            Column(Modifier.fillMaxSize()) {
                if (selecting) {
                    SelectionBar(selected.size, onCancel = { selected = emptySet() }, onMove = { moving = true })
                } else {
                    BrowserBar(title, query, searching,
                        onMenu = { drawer = true },
                        onSearch = { searching = true },
                        onQuery = { query = it },
                        onCancel = { searching = false; query = "" },
                        onClose = onDismiss,
                        onNewFolder = if (folderMode) ({ folderPrompt = FolderPrompt(null, "", moveSelected = false) }) else null)
                }
                if (visible.isEmpty() && sections?.folders.isNullOrEmpty()) {
                    Box(Modifier.fillMaxSize(), contentAlignment = Alignment.Center) {
                        Text(stringResource(R.string.om_fb_empty), style = AureaType.of(13f, color = AureaColors.Muted))
                    }
                } else {
                    // 0.5.3: as faces das próximas células são abertas em IO antes de
                    // entrarem na tela. Antes, cada célula que aparecia abria o arquivo
                    // da fonte (File.exists + Typeface.createFromFile) na composição, na
                    // thread principal: engasgo ao rolar. Quem chega antes do
                    // adiantamento abre na hora, como antes: nada muda na tela.
                    val gridState = androidx.compose.foundation.lazy.grid.rememberLazyGridState()
                    LaunchedEffect(shown) {
                        androidx.compose.runtime.snapshotFlow { gridState.layoutInfo.visibleItemsInfo.lastOrNull()?.index ?: -1 }
                            .collect { last ->
                                val from = (last + 1).coerceAtMost(shown.size)
                                val to = (from + FONT_FACE_AHEAD).coerceAtMost(shown.size)
                                if (from < to) {
                                    val paths = shown.subList(from, to).map { it.path }
                                    kotlinx.coroutines.withContext(kotlinx.coroutines.Dispatchers.IO) { paths.forEach { fontFamilyOf(it) } }
                                }
                            }
                    }
                    // 1.0.6: a lista do motor pode repetir uma face (chave "1#|0|0" repetida fechava o app).
                    val keys = remember(visible) { uniqueListKeys(visible) { it.path + "#" + FontPrefs.key(it) } }
                    val cell: @Composable (Int) -> Unit = { i ->
                        val f = visible[i]
                        val k = FontPrefs.key(f)
                        FontCell(f, query, k in favorites,
                            selecting = selecting,
                            isSelected = k in selected,
                            onPick = {
                                if (!selecting) onPick(f)
                                else if (f.imported) selected = if (k in selected) selected - k else selected + k
                            },
                            onLongPress = if (f.imported) ({ selected = selected + k }) else null,
                            onFavorite = { FontPrefs.toggleFavorite(f) },
                            onImported = { details = f })
                    }
                    val full: androidx.compose.foundation.lazy.grid.LazyGridItemSpanScope.() -> GridItemSpan = { GridItemSpan(maxLineSpan) }
                    LazyVerticalGrid(
                        columns = GridCells.Fixed(2),
                        state = gridState,
                        modifier = Modifier.fillMaxSize().testTag("font.browser.grid"),
                        horizontalArrangement = Arrangement.spacedBy(6.dp),
                        verticalArrangement = Arrangement.spacedBy(6.dp),
                        contentPadding = androidx.compose.foundation.layout.PaddingValues(8.dp),
                    ) {
                        if (sections == null) {
                            items(visible.size, key = { keys[it] }) { i -> cell(i) }
                        } else {
                            if (!selecting && visible.isNotEmpty()) item(key = "hint:folders", span = full) {
                                Text(stringResource(R.string.fonts_select_hint), Modifier.padding(horizontal = 2.dp).testTag("fonts.folder.hint"),
                                    style = AureaType.of(12f, color = AureaColors.Muted))
                            }
                            sections.folders.forEach { (folder, members) ->
                                val open = folder.id in expanded || query.isNotBlank()
                                item(key = "folder:${folder.id}", span = full) {
                                    FolderRow(folder, members.size, open,
                                        onToggle = { expanded = if (folder.id in expanded) expanded - folder.id else expanded + folder.id },
                                        onRename = { folderPrompt = FolderPrompt(folder.id, folder.name, moveSelected = false) },
                                        onDelete = { folderToDelete = folder })
                                }
                                if (open && members.isEmpty()) item(key = "empty:${folder.id}", span = full) {
                                    Text(stringResource(R.string.fonts_folder_empty), Modifier.padding(start = 12.dp, top = 2.dp, bottom = 4.dp).testTag("fonts.folder.empty"),
                                        style = AureaType.of(12f, color = AureaColors.Muted))
                                }
                                if (open) items(members.size, key = { keys[members[it]] }) { j -> cell(members[j]) }
                            }
                            if (sections.loose.isNotEmpty()) {
                                if (sections.folders.isNotEmpty()) item(key = "general:folders", span = full) {
                                    Text(stringResource(R.string.fonts_general_list), Modifier.padding(start = 2.dp, top = 6.dp).testTag("fonts.folder.general")
                                        .semantics { heading() }, style = AureaType.of(12f, FontWeight.W600, color = AureaColors.Muted))
                                }
                                items(sections.loose.size, key = { keys[sections.loose[it]] }) { j -> cell(sections.loose[j]) }
                            }
                        }
                    }
                }
            }
            if (drawer) {
                Row(Modifier.fillMaxSize()) {
                    FilterDrawer(fonts, onImport = {
                        drawer = false
                        pick.launch(arrayOf("font/ttf", "font/otf", "font/collection", "font/woff", "application/font-woff", "application/x-font-ttf", "application/octet-stream", "*/*"))
                    })
                    Box(Modifier.weight(1f).fillMaxHeight().background(AureaColors.FxScrim).tocavel(shrink = 1f) { drawer = false })
                }
            }
        }
    }
    details?.let { f -> ImportedFontDetails(store, f, onDismiss = { details = null }) }
    // F11: nova pasta / renomear (o nome vazio não confirma).
    folderPrompt?.let { prompt ->
        AureaNamePrompt(
            title = stringResource(if (prompt.folderId == null) R.string.fonts_folder_new else R.string.fonts_folder_rename),
            initial = prompt.initial,
            onConfirm = { name ->
                if (prompt.folderId != null) FontPrefs.renameFolder(prompt.folderId, name)
                else {
                    val id = FontPrefs.createFolder(name)
                    if (id != null) { expanded = expanded + id; if (prompt.moveSelected) moveSelection(id) }
                }
            },
            onDismiss = { folderPrompt = null },
        )
    }
    folderToDelete?.let { folder ->
        AureaAlert(
            title = stringResource(R.string.fonts_folder_delete_q, folder.name),
            message = stringResource(R.string.fonts_folder_delete_msg),
            confirmLabel = stringResource(R.string.fonts_folder_delete),
            destructive = true,
            onConfirm = { FontPrefs.deleteFolder(folder.id); expanded = expanded - folder.id },
            onDismiss = { folderToDelete = null },
        )
    }
    if (moving) {
        val inFolder = selected.any { it in folderState.map }
        FontMoveDialog(folderState.folders, showGeneral = inFolder,
            onPick = { id -> moving = false; moveSelection(id) },
            onNew = { moving = false; folderPrompt = FolderPrompt(null, "", moveSelected = true) },
            onDismiss = { moving = false })
    }
}

@Composable
private fun browserTitle(filters: Int, script: Int): String {
    val cats = FontScripts.categories.filter { filters and (1 shl it.first) != 0 }
    val favOn = filters and FontScripts.FILTER_FAVORITE != 0
    val importedOn = filters and FontScripts.FILTER_IMPORTED != 0
    val count = cats.size + (if (favOn) 1 else 0) + (if (importedOn) 1 else 0)
    val scriptLabel = FontScripts.menu.firstOrNull { it.first == script }?.second
    return when {
        count == 0 && scriptLabel == null -> stringResource(R.string.om_fb_title_all)
        count == 0 && scriptLabel != null -> stringResource(R.string.om_fb_title_of, stringResource(scriptLabel))
        count == 1 && scriptLabel == null -> stringResource(R.string.om_fb_title_of, stringResource(
            cats.firstOrNull()?.second ?: if (favOn) R.string.om_fb_cat_favorite else R.string.om_fb_cat_imported))
        else -> stringResource(R.string.om_fb_title_filtered)
    }
}

@Composable
private fun BrowserBar(
    title: String,
    query: String,
    searching: Boolean,
    onMenu: () -> Unit,
    onSearch: () -> Unit,
    onQuery: (String) -> Unit,
    onCancel: () -> Unit,
    onClose: () -> Unit,
    /** F11: "+" da nova pasta (só no modo pastas, fora da busca). */
    onNewFolder: (() -> Unit)? = null,
) {
    val line = AureaColors.ContentBrowserLine
    val focus = remember { FocusRequester() }
    Row(
        Modifier.fillMaxWidth().height(42.dp).drawBehind {
            val h = 0.5.dp.toPx()
            drawRect(line, Offset(0f, size.height - h), androidx.compose.ui.geometry.Size(size.width, h))
        },
        verticalAlignment = Alignment.CenterVertically,
    ) {
        BarIcon(stringResource(R.string.common_close), "font.browser.close", onClose) { CupertinoIcon(CupertinoGlyph.ChevronLeft, 22.dp, AureaColors.Text) }
        if (!searching) BarIcon(stringResource(R.string.om_fb_menu_cd), "font.browser.menu", onMenu) { CupertinoIcon(CupertinoGlyph.LineHorizontal3, 22.dp, AureaColors.Text) }
        Box(Modifier.weight(1f), contentAlignment = Alignment.Center) {
            if (searching) {
                LaunchedEffect(Unit) { focus.requestFocus() }
                BasicTextField(
                    value = query,
                    onValueChange = onQuery,
                    singleLine = true,
                    textStyle = AureaType.of(14f, color = AureaColors.Accent),
                    cursorBrush = SolidColor(AureaColors.Accent),
                    keyboardOptions = KeyboardOptions(imeAction = ImeAction.Done),
                    keyboardActions = KeyboardActions(onDone = {}),
                    modifier = Modifier.fillMaxWidth().focusRequester(focus).testTag("font.browser.search.field"),
                )
                if (query.isEmpty()) Text(stringResource(R.string.panel_buscar_fonte), modifier = Modifier.fillMaxWidth(),
                    style = AureaType.of(14f, color = AureaColors.Muted))
            } else {
                Text(title, maxLines = 1, overflow = TextOverflow.Ellipsis, textAlign = TextAlign.Center,
                    modifier = Modifier.semantics { heading() }, style = AureaType.of(14f, FontWeight.W600))
            }
        }
        if (!searching && onNewFolder != null) {
            BarIcon(stringResource(R.string.fonts_folder_new), "fonts.folder.new", onNewFolder) { CupertinoIcon(CupertinoGlyph.Plus, 20.dp, AureaColors.Text) }
        }
        if (searching) BarIcon(stringResource(R.string.common_cancel), "font.browser.search.cancel", onCancel) { CupertinoIcon(CupertinoGlyph.Xmark, 20.dp, AureaColors.Text) }
        else BarIcon(stringResource(R.string.om_fb_search_cd), "font.browser.search", onSearch) { CupertinoIcon(CupertinoGlyph.Search, 20.dp, AureaColors.Text) }
    }
}

/** F11: a barra da seleção múltipla: ✕ · "Selecionadas: N" · "Mover para pasta…". */
@Composable
private fun SelectionBar(count: Int, onCancel: () -> Unit, onMove: () -> Unit) {
    val line = AureaColors.ContentBrowserLine
    Row(
        Modifier.fillMaxWidth().height(42.dp).testTag("fonts.select.bar").drawBehind {
            val h = 0.5.dp.toPx()
            drawRect(line, Offset(0f, size.height - h), androidx.compose.ui.geometry.Size(size.width, h))
        },
        verticalAlignment = Alignment.CenterVertically,
    ) {
        BarIcon(stringResource(R.string.common_cancel), "fonts.select.cancel", onCancel) { CupertinoIcon(CupertinoGlyph.Xmark, 20.dp, AureaColors.Text) }
        Text(stringResource(R.string.fonts_selected_count, count), Modifier.weight(1f).semantics { heading() }, maxLines = 1,
            overflow = TextOverflow.Ellipsis, style = AureaType.of(14f, FontWeight.W600))
        Box(Modifier.height(42.dp).testTag("fonts.select.move").tocavel(shrink = 1f, onClick = onMove).padding(horizontal = 12.dp),
            contentAlignment = Alignment.Center) {
            Text(stringResource(R.string.fonts_move_to_folder), maxLines = 1, style = AureaType.of(14f, FontWeight.W600, color = AureaColors.Accent))
        }
    }
}

/** F11: o que o pedido de nome faz: renomear [folderId] ou criar (nulo); [moveSelected] = mover a seleção para a nova. */
private data class FolderPrompt(val folderId: String?, val initial: String, val moveSelected: Boolean)

/** F11: a linha de uma pasta: ícone, nome, quantas fontes, seta e o menu ⋯ (renomear, apagar). */
@Composable
private fun FolderRow(folder: FontFolder, count: Int, open: Boolean, onToggle: () -> Unit, onRename: () -> Unit, onDelete: () -> Unit) {
    var menu by remember { mutableStateOf(false) }
    val label = stringResource(R.string.fonts_folder_cd, folder.name)
    val state = stringResource(if (open) R.string.fonts_folder_open else R.string.fonts_folder_closed)
    val options = stringResource(R.string.fonts_folder_options_cd, folder.name)
    Row(
        Modifier.fillMaxWidth().height(48.dp).clip(RoundedCornerShape(6.dp)).background(AureaColors.ContentStrongLine)
            .testTag("fonts.folder.${folder.id}")
            .semantics { contentDescription = label; stateDescription = state }
            .tocavel(shrink = 1f, onClick = onToggle)
            .padding(start = 12.dp),
        verticalAlignment = Alignment.CenterVertically,
    ) {
        CupertinoIcon(if (open) CupertinoGlyph.FolderFill else CupertinoGlyph.Folder, 18.dp, AureaColors.Text)
        Spacer(Modifier.width(10.dp))
        Text(folder.name, Modifier.weight(1f, fill = false), maxLines = 1, overflow = TextOverflow.Ellipsis, style = AureaType.of(14f, FontWeight.W600))
        Spacer(Modifier.width(8.dp))
        Text("$count", style = AureaType.of(12f, color = AureaColors.Muted))
        Spacer(Modifier.weight(1f))
        CupertinoIcon(if (open) CupertinoGlyph.ChevronDown else CupertinoGlyph.ChevronRight, 14.dp, AureaColors.Muted)
        Box(Modifier.size(44.dp, 48.dp).testTag("fonts.folder.${folder.id}.menu").semantics { contentDescription = options }
            .tocavel(shrink = 1f) { menu = true }, contentAlignment = Alignment.Center) {
            CupertinoIcon(CupertinoGlyph.Ellipsis, 18.dp, AureaColors.Text)
            com.aurea.aurea.ui.ds.AnchoredMenu(
                expanded = menu, onDismiss = { menu = false }, alignEnd = true, tag = "fonts.folder.menu",
                entries = listOf(
                    com.aurea.aurea.ui.ds.MenuEntry.Item(stringResource(R.string.common_rename), tag = "fonts.folder.rename") { onRename() },
                    com.aurea.aurea.ui.ds.MenuEntry.Item(stringResource(R.string.fonts_folder_delete), destructive = true, tag = "fonts.folder.delete") { onDelete() },
                ),
            )
        }
    }
}

/**
 * F11: "Mover para qual pasta?": a lista geral (se alguma escolhida está numa
 * pasta), as pastas e "Nova pasta" (cria e move).
 */
@Composable
private fun FontMoveDialog(folders: List<FontFolder>, showGeneral: Boolean, onPick: (String?) -> Unit, onNew: () -> Unit, onDismiss: () -> Unit) {
    AureaDialog(
        title = stringResource(R.string.fonts_move_title),
        onDismiss = onDismiss,
        tag = "fonts.move.dialog",
        actions = listOf(
            DialogAction(stringResource(R.string.common_cancel), DialogRole.Negative, tag = "fonts.move.cancel"),
            DialogAction(stringResource(R.string.fonts_folder_new), DialogRole.Neutral, dismiss = false, tag = "fonts.move.new") { onNew() },
        ),
        content = {
            if (showGeneral) MoveRow(stringResource(R.string.fonts_general_list), CupertinoGlyph.ArrowUturnLeft, "fonts.move.general") { onPick(null) }
            folders.forEach { folder ->
                MoveRow(folder.name, CupertinoGlyph.Folder, "fonts.move.folder.${folder.id}") { onPick(folder.id) }
            }
        },
    )
}

@Composable
private fun MoveRow(label: String, glyph: Char, tag: String, onClick: () -> Unit) {
    Row(
        Modifier.fillMaxWidth().height(44.dp).testTag(tag).semantics { contentDescription = label }.tocavel(shrink = 1f, onClick = onClick),
        verticalAlignment = Alignment.CenterVertically,
    ) {
        CupertinoIcon(glyph, 18.dp, AureaColors.LightAccentInk)
        Spacer(Modifier.width(10.dp))
        Text(label, maxLines = 1, overflow = TextOverflow.Ellipsis, style = com.aurea.aurea.ui.ds.AureaDialogDefaults.bodyStyle)
    }
}

/**
 * F11: "Agrupar em uma pasta?" depois de importar 2+ variantes da mesma família
 * (FontPrefs.groupOffers). Fica na raiz do app (AureaApp): vale para todo lugar
 * que importa fontes (navegador, painel de fonte, Texto 3D, Estúdio).
 */
@Composable
internal fun FontGroupOfferHost(store: EditorStore) {
    val offer = FontPrefs.groupOffers.firstOrNull() ?: return
    val context = LocalContext.current
    AureaDialog(
        title = stringResource(R.string.fonts_group_title),
        message = stringResource(R.string.fonts_group_msg, offer.name),
        onDismiss = { FontPrefs.answerGroupOffer(false) },
        tag = "fonts.group.dialog",
        actions = listOf(
            DialogAction(stringResource(R.string.fonts_group_no), DialogRole.Negative, dismiss = false, tag = "fonts.group.no") {
                FontPrefs.answerGroupOffer(false)
            },
            DialogAction(stringResource(R.string.fonts_group_yes), DialogRole.Positive, dismiss = false, tag = "fonts.group.yes") {
                FontPrefs.answerGroupOffer(true)?.let { store.showToast(context.getString(R.string.fonts_moved, it)) }
            },
        ),
    )
}

@Composable
private fun BarIcon(label: String, tag: String, onClick: () -> Unit, content: @Composable () -> Unit) {
    Box(Modifier.size(44.dp, 42.dp).testTag(tag).semantics { contentDescription = label }.tocavel(onClick = onClick),
        contentAlignment = Alignment.Center) { content() }
}

@Composable
private fun FontCell(
    f: EditorStore.FontItem,
    query: String,
    favorite: Boolean,
    onPick: () -> Unit,
    onFavorite: () -> Unit,
    onImported: () -> Unit,
    /** F11: seleção múltipla (só as importadas entram). */
    selecting: Boolean = false,
    isSelected: Boolean = false,
    onLongPress: (() -> Unit)? = null,
) {
    val name = "${f.family} ${f.style}".trim()
    val family = fontFamilyOf(f.path)
    val tag = "font.item.${FontPrefs.key(f)}"
    val selectable = selecting && f.imported
    val selectLabel = stringResource(R.string.fonts_select)
    Box(
        Modifier
            .fillMaxWidth()
            .height(100.dp)
            .clip(RoundedCornerShape(6.dp))
            .border(if (isSelected) 2.dp else 1.dp, if (isSelected) AureaColors.Accent else AureaColors.ContentBrowserLine, RoundedCornerShape(6.dp))
            .alpha(if (selecting && !f.imported) 0.4f else 1f)
            .testTag(tag)
            .semantics {
                contentDescription = name
                if (selectable) selected = isSelected
                // F11: o toque longo (começar a seleção) também como ação do leitor de tela.
                if (!selecting && onLongPress != null) customActions = listOf(CustomAccessibilityAction(selectLabel) { onLongPress(); true })
            }
            .tocavel(shrink = 1f, onLongClick = if (selecting) null else onLongPress, onClick = onPick),
    ) {
        Column(Modifier.fillMaxSize().padding(horizontal = 10.dp), verticalArrangement = Arrangement.Center) {
            Box(Modifier.fillMaxWidth().height(46.dp), contentAlignment = Alignment.CenterStart) {
                Text(
                    FontScripts.sample(f.scripts, long = true),
                    maxLines = 1,
                    overflow = TextOverflow.Clip,
                    // Sem a face carregada, o nome em texto secundário (P2-13).
                    style = TextStyle(fontSize = 20.sp, fontFamily = family ?: FontFamily.Default,
                        color = if (family != null) AureaColors.Text else AureaColors.Muted),
                )
            }
            Text(highlighted(name, query), maxLines = 1, overflow = TextOverflow.Ellipsis,
                modifier = Modifier.padding(end = 30.dp),
                style = AureaType.of(12f, color = if (query.isBlank()) AureaColors.Text else AureaColors.Muted))
        }
        if (f.imported) {
            Box(Modifier.align(Alignment.TopStart).size(36.dp).testTag("$tag.imported")
                .semantics { contentDescription = name }
                .tocavel(shrink = 1f, onClick = onImported), contentAlignment = Alignment.Center) {
                CupertinoIcon(CupertinoGlyph.ArrowDownCircleFill, 18.dp, AureaColors.Text, Modifier.alpha(0.38f))
            }
        }
        val favLabel = stringResource(if (favorite) R.string.om_fb_fav_remove_cd else R.string.om_fb_fav_add_cd)
        Box(Modifier.align(Alignment.BottomEnd).size(40.dp).testTag("$tag.fav")
            .semantics { contentDescription = favLabel; selected = favorite }
            .tocavel(shrink = 1f, onClick = onFavorite), contentAlignment = Alignment.Center) {
            CupertinoIcon(if (favorite) CupertinoGlyph.StarFill else CupertinoGlyph.Star, 18.dp, if (favorite) AureaColors.Accent else AureaColors.Text)
        }
        // F11: o círculo da seleção (✓ quando escolhida).
        if (selectable) {
            Box(Modifier.align(Alignment.TopEnd).size(36.dp), contentAlignment = Alignment.Center) {
                CupertinoIcon(if (isSelected) CupertinoGlyph.CheckmarkCircleFill else CupertinoGlyph.Circle, 20.dp,
                    if (isSelected) AureaColors.Accent else AureaColors.Muted)
            }
        }
    }
}

/** A gaveta de filtros: categorias, ordenação, escrita e "Importar fontes". */
@Composable
private fun FilterDrawer(fonts: List<EditorStore.FontItem>, onImport: () -> Unit) {
    val hasImported = fonts.any { it.imported }
    val scripts = remember(fonts) { fonts.fold(0) { acc, f -> acc or f.scripts } }
    var sortOpen by remember { mutableStateOf(false) }
    var scriptOpen by remember { mutableStateOf(false) }
    Column(
        Modifier
            .width(280.dp)
            .fillMaxHeight()
            .background(AureaColors.ContentDrawer)
            .verticalScroll(rememberScrollState()),
    ) {
        Box(Modifier.fillMaxWidth().height(42.dp).background(AureaColors.ContentDrawerHeader).padding(horizontal = 16.dp), contentAlignment = Alignment.CenterStart) {
            Text(stringResource(R.string.om_fb_menu_cd), style = AureaType.of(14f, FontWeight.W600))
        }
        Spacer(Modifier.height(12.dp))
        FontScripts.categories.forEachIndexed { i, (bit, label) ->
            FilterBox(stringResource(label), "font.filter.${FontScripts.categoryTags[i]}", FontPrefs.filters and (1 shl bit) != 0) {
                FontPrefs.toggleFilter(1 shl bit)
            }
        }
        FilterBox(stringResource(R.string.om_fb_cat_favorite), "font.filter.favorite", FontPrefs.filters and FontScripts.FILTER_FAVORITE != 0) {
            FontPrefs.toggleFilter(FontScripts.FILTER_FAVORITE)
        }
        if (hasImported) {
            FilterBox(stringResource(R.string.om_fb_cat_imported), "font.filter.imported", FontPrefs.filters and FontScripts.FILTER_IMPORTED != 0) {
                FontPrefs.toggleFilter(FontScripts.FILTER_IMPORTED)
            }
        }
        DrawerDivider()
        Text(stringResource(R.string.om_fb_sort), Modifier.padding(start = 16.dp, top = 6.dp), style = AureaType.of(12f, color = AureaColors.Muted))
        Box(Modifier.padding(horizontal = 16.dp, vertical = 6.dp)) {
            DrawerMenuBox(stringResource(if (FontPrefs.sort == 0) R.string.om_fb_sort_used else R.string.om_fb_sort_alpha), "font.sort") { sortOpen = true }
            com.aurea.aurea.ui.ds.AnchoredMenu(
                expanded = sortOpen, onDismiss = { sortOpen = false }, matchAnchorWidth = true, tag = "font.sort.menu",
                entries = listOf(
                    com.aurea.aurea.ui.ds.MenuEntry.Item(stringResource(R.string.om_fb_sort_used), selected = FontPrefs.sort == 0) { FontPrefs.setSort(0) },
                    com.aurea.aurea.ui.ds.MenuEntry.Item(stringResource(R.string.om_fb_sort_alpha), selected = FontPrefs.sort == 1) { FontPrefs.setSort(1) },
                ),
            )
        }
        Text(stringResource(R.string.om_fb_script), Modifier.padding(start = 16.dp, top = 6.dp), style = AureaType.of(12f, color = AureaColors.Muted))
        Box(Modifier.padding(horizontal = 16.dp, vertical = 6.dp)) {
            val current = FontScripts.menu.firstOrNull { it.first == FontPrefs.script }?.second ?: R.string.om_fb_script_all
            DrawerMenuBox(stringResource(current), "font.script") { scriptOpen = true }
            val items = buildList {
                add(com.aurea.aurea.ui.ds.MenuEntry.Item(stringResource(R.string.om_fb_script_all), selected = FontPrefs.script == 0) { FontPrefs.setScript(0) })
                FontScripts.menu.filter { scripts and it.first != 0 }.forEach { (bit, label) ->
                    add(com.aurea.aurea.ui.ds.MenuEntry.Item(stringResource(label), selected = FontPrefs.script == bit) { FontPrefs.setScript(bit) })
                }
            }
            com.aurea.aurea.ui.ds.AnchoredMenu(expanded = scriptOpen, onDismiss = { scriptOpen = false }, matchAnchorWidth = true,
                tag = "font.script.menu", entries = items)
        }
        DrawerDivider()
        Row(
            Modifier.fillMaxWidth().height(48.dp).testTag("font.import").tocavel(onClick = onImport).padding(horizontal = 16.dp),
            verticalAlignment = Alignment.CenterVertically,
        ) {
            CupertinoIcon(CupertinoGlyph.ArrowDownCircleFill, 18.dp, AureaColors.Text)
            Spacer(Modifier.width(10.dp))
            Text(stringResource(R.string.om_fb_import), style = AureaType.of(14f))
        }
    }
}

@Composable
private fun FilterBox(label: String, tag: String, on: Boolean, onClick: () -> Unit) {
    Row(
        Modifier.fillMaxWidth().height(40.dp).testTag(tag).semantics { selected = on }.tocavel(shrink = 1f, onClick = onClick).padding(horizontal = 16.dp),
        verticalAlignment = Alignment.CenterVertically,
    ) {
        Box(
            Modifier.size(20.dp).clip(RoundedCornerShape(4.dp))
                .background(if (on) AureaColors.Accent else AureaColors.ContentDrawer)
                .border(1.5.dp, if (on) AureaColors.Accent else AureaColors.Muted, RoundedCornerShape(4.dp)),
            contentAlignment = Alignment.Center,
        ) { if (on) CupertinoIcon(CupertinoGlyph.CheckmarkAlt, 14.dp, AureaColors.OnAccent) }
        Spacer(Modifier.width(12.dp))
        Text(label, style = AureaType.of(14f))
    }
}

@Composable
private fun DrawerDivider() {
    Box(Modifier.padding(10.dp).fillMaxWidth().height(1.dp).background(AureaColors.ContentBrowserLine))
}

@Composable
private fun DrawerMenuBox(value: String, tag: String, onClick: () -> Unit) {
    Row(
        Modifier.fillMaxWidth().height(40.dp).clip(RoundedCornerShape(6.dp)).background(AureaColors.ContentStrongLine)
            .testTag(tag).tocavel(shrink = 1f, onClick = onClick).padding(horizontal = 12.dp),
        verticalAlignment = Alignment.CenterVertically,
    ) {
        Text(value, Modifier.weight(1f), maxLines = 1, overflow = TextOverflow.Ellipsis, style = AureaType.of(14f))
        CupertinoIcon(CupertinoGlyph.ChevronDown, 14.dp, AureaColors.Muted)
    }
}

/** Detalhes da fonte importada (P1-12): o nome, a data e "Apagar fonte" com confirmação. */
@Composable
private fun ImportedFontDetails(store: EditorStore, f: EditorStore.FontItem, onDismiss: () -> Unit) {
    var confirm by remember { mutableStateOf(false) }
    val date = remember(f.path) {
        val t = File(f.path).lastModified()
        if (t > 0L) DateFormat.getDateInstance(DateFormat.MEDIUM).format(Date(t)) else ""
    }
    val deleted = stringResource(R.string.om_fb_deleted)
    if (!confirm) {
        AureaDialog(
            title = "${f.family} ${f.style}".trim(),
            message = if (date.isNotEmpty()) stringResource(R.string.om_fb_imported_on, date) else null,
            onDismiss = onDismiss,
            tag = "font.details",
            actions = listOf(
                DialogAction(stringResource(R.string.common_close), DialogRole.Negative),
                DialogAction(stringResource(R.string.om_fb_delete_font), DialogRole.Neutral, destructive = true,
                    dismiss = false, tag = "font.item.${FontPrefs.key(f)}.delete") { confirm = true },
            ),
        )
    } else {
        AureaAlert(
            title = stringResource(R.string.om_fb_delete_confirm),
            confirmLabel = stringResource(R.string.om_fb_delete_font),
            destructive = true,
            onConfirm = { if (store.removeImportedFont(f)) store.showToast(deleted) },
            onDismiss = onDismiss,
        )
    }
}
