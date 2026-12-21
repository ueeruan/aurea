package com.aurea.aurea.home

import android.app.Application
import android.content.Context
import android.content.res.Resources
import android.graphics.Bitmap
import android.graphics.BitmapFactory
import android.media.ExifInterface
import android.media.MediaMetadataRetriever
import android.net.Uri
import android.provider.OpenableColumns
import android.util.LruCache
import androidx.compose.runtime.Composable
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableIntStateOf
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.produceState
import androidx.compose.runtime.remember
import androidx.compose.runtime.setValue
import androidx.compose.runtime.snapshotFlow
import androidx.compose.ui.graphics.ImageBitmap
import androidx.compose.ui.graphics.asImageBitmap
import androidx.core.content.edit
import androidx.lifecycle.AndroidViewModel
import androidx.lifecycle.viewModelScope
import com.aurea.aurea.R
import com.aurea.aurea.state.EditorStore
import com.aurea.aurea.state.ProjectEntry
import com.aurea.aurea.state.Screen
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.flow.first
import kotlinx.coroutines.launch
import kotlinx.coroutines.withContext
import kotlinx.coroutines.withTimeoutOrNull
import kotlin.math.max

/**
 * Estado de APRESENTAÇÃO da Home — o que o motor não conhece e que precisa
 * sobreviver à ida ao editor (a Home sai da composição enquanto se edita):
 * aba atual, rolagem de cada aba, busca, ordem, seleção, padrões da folha
 * "Novo projeto", favoritos de efeito e o cache de miniaturas.
 *
 * Nada de projeto mora aqui: a lista, abrir, criar, duplicar, apagar e
 * renomear passam pelo [EditorStore].
 */
class HomeViewModel(app: Application) : AndroidViewModel(app) {

    private val prefs = app.getSharedPreferences(PREFS, Context.MODE_PRIVATE)

    // --- Abas ------------------------------------------------------------------
    // Omega home · P1-8 (D5): a primeira abertura é em Projetos (20/12: a aba
    // Início virou Projetos); depois, sempre a última aba usada (gravada),
    // inclusive na volta do editor.
    var tab by mutableIntStateOf(restoredTab(prefs.getInt(KEY_TAB, PROJECTS_TAB)))
        private set

    fun selectTab(i: Int) {
        if (i !in HOME_TABS) return
        tab = i
        prefs.edit { putInt(KEY_TAB, i) }
    }

    // --- Omega home · P1-6: o que a folha "Novo projeto" lembra entre aberturas.
    // Nulo = ainda não escolhido (vale o padrão dos Ajustes). Mudar um padrão nos
    // Ajustes esquece a última escolha daquele campo.
    internal var lastFree by mutableStateOf(prefs.getBoolean(KEY_NP_FREE, false))
        private set
    internal var lastFreeWidth by mutableIntStateOf(prefs.getInt(KEY_NP_FREE_W, 1080))
        private set
    internal var lastFreeHeight by mutableIntStateOf(prefs.getInt(KEY_NP_FREE_H, 1350))
        private set
    internal var lastKeepRatio by mutableStateOf(prefs.getBoolean(KEY_NP_KEEP, true))
        private set
    internal var lastFps by mutableStateOf(prefs.getFloat(KEY_NP_FPS, 0f).takeIf { it > 0f })
        private set
    /** Fundo: "r,g,b" (0–1) ou "t" (transparente). */
    internal var lastBackground by mutableStateOf(prefs.getString(KEY_NP_BG, null))
        private set

    internal fun rememberNewProject(
        aspectKey: String?, resolution: Int?, free: Boolean, freeWidth: Int, freeHeight: Int,
        keepRatio: Boolean, fps: Double, background: FloatArray, transparent: Boolean,
    ) {
        lastFree = free
        lastFreeWidth = freeWidth
        lastFreeHeight = freeHeight
        lastKeepRatio = keepRatio
        lastFps = fps.toFloat()
        lastBackground = if (transparent) "t" else background.take(3).joinToString(",")
        if (aspectKey != null) defaultAspectKey = aspectKey
        if (resolution != null) defaultResolution = resolution
        prefs.edit {
            putBoolean(KEY_NP_FREE, free)
            putInt(KEY_NP_FREE_W, freeWidth)
            putInt(KEY_NP_FREE_H, freeHeight)
            putBoolean(KEY_NP_KEEP, keepRatio)
            putFloat(KEY_NP_FPS, fps.toFloat())
            putString(KEY_NP_BG, lastBackground)
            if (aspectKey != null) putString(KEY_ASPECT, aspectKey)
            if (resolution != null) putInt(KEY_RESOLUTION, resolution)
        }
    }

    // --- 1.1.1: Mostrar toques (bolinha onde o dedo encosta, para gravar a tela).
    internal var showTouches by mutableStateOf(prefs.getBoolean(KEY_SHOW_TOUCHES, false))
        private set

    internal fun changeShowTouches(on: Boolean) {
        showTouches = on
        com.aurea.aurea.ui.TouchIndicator.enabled = on
        prefs.edit { putBoolean(KEY_SHOW_TOUCHES, on) }
    }

    // --- Omega home · P2-1: "Prévia leve" (o editor abre com a prévia em 1/2).
    internal var lightPreview by mutableStateOf(prefs.getBoolean(KEY_LIGHT_PREVIEW, false))
        private set

    internal fun changeLightPreview(on: Boolean) {
        lightPreview = on
        prefs.edit { putBoolean(KEY_LIGHT_PREVIEW, on) }
    }

    private val scrollIndex = IntArray(TAB_COUNT)
    private val scrollOffset = IntArray(TAB_COUNT)

    internal fun scrollIndex(tab: Int) = scrollIndex[tab]
    internal fun scrollOffset(tab: Int) = scrollOffset[tab]

    internal fun saveScroll(tab: Int, index: Int, offset: Int) {
        scrollIndex[tab] = index
        scrollOffset[tab] = offset
    }

    // --- Lista de projetos -------------------------------------------------------
    internal var sort by mutableStateOf(ProjectSort.fromIndex(prefs.getInt(KEY_SORT, 0)))
        private set

    internal fun changeSort(s: ProjectSort) {
        sort = s
        prefs.edit { putInt(KEY_SORT, s.ordinal) }
    }

    var query by mutableStateOf("")
    /** 1.2.0 (F12): Todos, Favoritos ou uma tag (da sessão; a organização fica nos projetos). */
    internal var filter by mutableStateOf<ProjectFilter>(ProjectFilter.All)
    var searching by mutableStateOf(false)

    /** Projetos marcados (caminhos). Não vazio = modo de seleção. */
    var selection by mutableStateOf<Set<String>>(emptySet())
        private set

    /** Marca/desmarca; desmarcar o último sai do modo. */
    fun toggle(path: String) {
        selection = if (path in selection) selection - path else selection + path
    }

    /**
     * "Selecionar" no menu ⋯ do projeto: entra no modo de seleção já com ELE
     * marcado (se o modo já está ligado, só soma; nunca desmarca).
     */
    fun startSelection(path: String) {
        if (path !in selection) selection = selection + path
    }

    fun selectAll(paths: Collection<String>) {
        selection = paths.toSet()
    }

    fun clearSelection() {
        if (selection.isNotEmpty()) selection = emptySet()
    }

    /** Some com marcas de projetos que deixaram de existir (apagados por fora). */
    internal fun pruneSelection(alive: List<ProjectEntry>) {
        if (selection.isEmpty()) return
        val paths = alive.mapTo(HashSet()) { it.path }
        if (!paths.containsAll(selection)) selection = selection.filterTo(HashSet()) { it in paths }
    }

    // --- Padrões de novos projetos (Ajustes) --------------------------------------
    internal var defaultAspectKey by mutableStateOf(prefs.getString(KEY_ASPECT, null) ?: "16:9")
        private set
    internal var defaultResolution by mutableIntStateOf(prefs.getInt(KEY_RESOLUTION, 1080))
        private set
    internal var defaultFps by mutableIntStateOf(prefs.getInt(KEY_FPS, 30))
        private set

    internal fun changeDefaultAspect(key: String) {
        defaultAspectKey = key
        // Omega home: o formato padrão vale na próxima folha (sai do "Livre").
        lastFree = false
        prefs.edit {
            putString(KEY_ASPECT, key)
            putBoolean(KEY_NP_FREE, false)
        }
    }

    internal fun changeDefaultResolution(v: Int) {
        defaultResolution = v
        prefs.edit { putInt(KEY_RESOLUTION, v) }
    }

    internal fun changeDefaultFps(v: Int) {
        defaultFps = v
        // Omega home: o padrão novo vale na próxima folha (esquece a última taxa).
        lastFps = null
        prefs.edit {
            putInt(KEY_FPS, v)
            remove(KEY_NP_FPS)
        }
    }

    // --- Tema do app (Ajustes) ----------------------------------------------------
    internal fun changeTheme(id: String) {
        // F13: "custom:<id>" é um tema próprio (CustomThemeStore); o resto, um tema pronto.
        com.aurea.aurea.ui.theme.CustomThemeStore.apply(getApplication<Application>(), id)
        prefs.edit { putString(KEY_THEME, com.aurea.aurea.ui.theme.AureaColors.palette.id) }
    }

    // --- Sobre: ferramentas de desenvolvedor (sete toques na versão) -------------
    var devTools by mutableStateOf(prefs.getBoolean(KEY_DEV, false))
        private set

    fun toggleDevTools(): Boolean {
        devTools = !devTools
        prefs.edit { putBoolean(KEY_DEV, devTools) }
        return devTools
    }

    // --- Miniaturas ------------------------------------------------------------------
    internal val thumbnails = HomeThumbnails(app.resources)
    internal val notices = LiveNotices(app)

    // --- Ações que esperam o motor -------------------------------------------------
    /**
     * Roda [block] quando o motor estiver pronto. Um toque logo na abertura
     * (motor ainda subindo) não pode virar "Não foi possível criar o
     * projeto". Se o motor não sobe, o store já mostrou o erro.
     */
    internal fun afterEngine(store: EditorStore, block: () -> Unit) {
        if (store.engineReady) {
            block()
            return
        }
        viewModelScope.launch {
            if (awaitEngine(store)) {
                block()
                return@launch
            }
            // Antes daqui o toque simplesmente DESAPARECIA: sem projeto, sem
            // aviso, sem nada. Num aparelho de verdade o motor frio passa dos
            // 15 s com facilidade, e era isso que os usuarios relatavam como
            // "tento criar e nao cria".
            store.showToast(com.aurea.aurea.ui.i18n.AppText.get(getApplication(), R.string.engine_not_ready))
        }
    }

    private suspend fun awaitEngine(store: EditorStore): Boolean =
        store.engineReady || withTimeoutOrNull(ENGINE_WAIT_MS) { snapshotFlow { store.engineReady }.first { it } } != null

    /**
     * Atalho "Mídia": como na A.01, o projeto nasce com a PROPORÇÃO da mídia
     * escolhida (fps 30, nome = arquivo sem extensão) e a mídia entra nele.
     *
     * A importação só pode ser pedida com o projeto já aberto — então este
     * fluxo mora aqui (sobrevive à Home saindo da tela) e espera o store
     * trocar para o editor antes de chamar `importVideo`/`importImage`.
     */
    private var mediaCreation = 0L
    internal fun createFromMedia(store: EditorStore, uri: Uri) {
        val request = ++mediaCreation
        val destination = store.projectGeneration
        viewModelScope.launch {
            val media = withContext(Dispatchers.IO) { probeMedia(uri) }
            if (media == null) {
                store.showToast(com.aurea.aurea.ui.i18n.AppText.get(getApplication(), R.string.import_failed))
                return@launch
            }
            val ratio = if (media.width > 0 && media.height > 0) media.width.toFloat() / media.height else 9f / 16f
            if (!openMediaProject(store, media.name, ratio, request, destination)) return@launch
            if (media.video) store.importVideo(uri) else store.importImage(uri)
        }
    }


    /** 1.2.0 Biblioteca de edits: a música vira um projeto 16:9 (o formato da referência) com ela importada. */
    internal fun createFromMusic(store: EditorStore, uri: Uri) {
        val request = ++mediaCreation
        val destination = store.projectGeneration
        viewModelScope.launch {
            val app = getApplication<Application>()
            val name = withContext(Dispatchers.IO) {
                runCatching {
                    app.contentResolver.query(uri, arrayOf(OpenableColumns.DISPLAY_NAME), null, null, null)
                        ?.use { c -> if (c.moveToFirst()) c.getString(0) else null }
                }.getOrNull()?.substringBeforeLast('.')?.takeIf { it.isNotBlank() }
            } ?: com.aurea.aurea.ui.i18n.AppText.get(app, R.string.edits_home)
            if (!openMediaProject(store, name, 16f / 9f, request, destination)) return@launch
            store.importAudio(uri)
        }
    }

    /**
     * 20/12 Modelos › "Model Edit by Aurea": projeto novo 1080×1440 (3:4), 30 qps, com o
     * nome do modelo; a música (opcional) e os clipes (1 a 8, na ordem escolhida) entram nele
     * e o motor monta a edit (Engine::model_edit, via [EditorStore.modelEdit]).
     */
    internal fun createModelEdit(store: EditorStore, clips: List<Uri>, music: Uri?) {
        if (clips.isEmpty()) return
        val request = ++mediaCreation
        val destination = store.projectGeneration
        viewModelScope.launch {
            val name = com.aurea.aurea.ui.i18n.AppText.get(getApplication(), R.string.modeledit_title)
            if (!openMediaProject(store, name, 3f / 4f, request, destination)) return@launch
            store.modelEdit.runFromHome(clips.take(8), music)
        }
    }

    private suspend fun openMediaProject(store: EditorStore, name: String, ratio: Float, request: Long, destination: Long): Boolean {
        if (!awaitEngine(store) || request != mediaCreation || destination != store.projectGeneration) return false
        val previousPath = store.project.path
        val frame = frameFor(ratio, 1080)
        // Encoders de vídeo pedem medidas pares.
        store.newProject(frame.width and 1.inv(), frame.height and 1.inv(), 30f, name)
        val expectedGeneration = destination + 1
        if (store.projectGeneration != expectedGeneration) return false
        val opened = withTimeoutOrNull(ENGINE_WAIT_MS) {
            snapshotFlow { Triple(store.project.path, store.screen, store.projectOperationBusy) }.first {
                it.first != previousPath && it.second == Screen.Editor && !it.third
            }
        }
        return opened != null && request == mediaCreation && store.projectGeneration == expectedGeneration
    }

    private class Media(val name: String, val video: Boolean, val width: Int, val height: Int)

    private fun probeMedia(uri: Uri): Media? = try {
        val app = getApplication<Application>()
        val cr = app.contentResolver
        val video = cr.getType(uri)?.startsWith("video/") == true
        val display = cr.query(uri, arrayOf(OpenableColumns.DISPLAY_NAME), null, null, null)
            ?.use { c -> if (c.moveToFirst()) c.getString(0) else null }
        val name = display?.substringBeforeLast('.')?.takeIf { it.isNotBlank() } ?: com.aurea.aurea.ui.i18n.AppText.get(getApplication<Application>(), R.string.app_imported_media)
        if (video) {
            val r = MediaMetadataRetriever()
            try {
                r.setDataSource(app, uri)
                val w = r.extractMetadata(MediaMetadataRetriever.METADATA_KEY_VIDEO_WIDTH)?.toIntOrNull() ?: 0
                val h = r.extractMetadata(MediaMetadataRetriever.METADATA_KEY_VIDEO_HEIGHT)?.toIntOrNull() ?: 0
                val rot = r.extractMetadata(MediaMetadataRetriever.METADATA_KEY_VIDEO_ROTATION)?.toIntOrNull() ?: 0
                if (rot == 90 || rot == 270) Media(name, true, h, w) else Media(name, true, w, h)
            } finally {
                r.release()
            }
        } else {
            val bounds = BitmapFactory.Options().apply { inJustDecodeBounds = true }
            cr.openInputStream(uri)?.use { BitmapFactory.decodeStream(it, null, bounds) }
            if (bounds.outWidth <= 0 || bounds.outHeight <= 0) {
                null
            } else {
                val orientation = cr.openInputStream(uri)?.use {
                    ExifInterface(it).getAttributeInt(ExifInterface.TAG_ORIENTATION, ExifInterface.ORIENTATION_NORMAL)
                } ?: ExifInterface.ORIENTATION_NORMAL
                val turned = orientation == ExifInterface.ORIENTATION_ROTATE_90 ||
                    orientation == ExifInterface.ORIENTATION_ROTATE_270 ||
                    orientation == ExifInterface.ORIENTATION_TRANSPOSE ||
                    orientation == ExifInterface.ORIENTATION_TRANSVERSE
                if (turned) Media(name, false, bounds.outHeight, bounds.outWidth)
                else Media(name, false, bounds.outWidth, bounds.outHeight)
            }
        }
    } catch (_: Exception) {
        null
    }

    companion object {
        // IDs persistidos. 2 era a aba de Presets; 0 era o Início (até 20/12/2026).
        // 6 foi a biblioteca de modelos antiga e agora é a aba Modelos da comunidade.
        private const val TAB_COUNT = 7
        /** O Início antigo: quem o tinha gravado volta em Projetos. */
        private const val LEGACY_START_TAB = 0
        /** 20/12/2026: a primeira aba do dock (todos os projetos, com a Lixeira). */
        const val PROJECTS_TAB = 1
        const val PROFILE_TAB = 3
        /** O Mural abre pelas opções do feed da Comunidade, não pelo dock. */
        const val MURAL_TAB = 4
        /** Home nova: o feed da comunidade tem aba própria. */
        const val COMMUNITY_TAB = 5
        /** 20/12/2026: Modelos (edits e presets da comunidade para usar). */
        const val MODELS_TAB = 6
        private val HOME_TABS = setOf(PROJECTS_TAB, PROFILE_TAB, MURAL_TAB, COMMUNITY_TAB, MODELS_TAB)

        /** A aba gravada em [KEY_TAB] na versão atual: o Início (0) e valores estranhos caem em Projetos. */
        internal fun restoredTab(saved: Int): Int = if (saved != LEGACY_START_TAB && saved in HOME_TABS) saved else PROJECTS_TAB

        private const val PREFS = "aurea.home"
        // Omega home.
        internal const val KEY_TAB = "home.tab"
        private const val KEY_NP_FREE = "newProject.free"
        private const val KEY_NP_FREE_W = "newProject.freeWidth"
        private const val KEY_NP_FREE_H = "newProject.freeHeight"
        private const val KEY_NP_KEEP = "newProject.keepRatio"
        private const val KEY_NP_FPS = "newProject.fps"
        private const val KEY_NP_BG = "newProject.background"
        internal const val KEY_LIGHT_PREVIEW = "settings.lightPreview"
        internal const val KEY_SHOW_TOUCHES = "settings.showTouches"

        /** "Mostrar toques" ligado (lido pela Activity ao abrir). */
        fun showTouchesEnabled(context: Context): Boolean =
            context.getSharedPreferences(PREFS, Context.MODE_PRIVATE).getBoolean(KEY_SHOW_TOUCHES, false)

        /** "Prévia leve" ligada (lida pelo editor ao abrir um projeto). */
        fun lightPreviewEnabled(context: Context): Boolean =
            context.getSharedPreferences(PREFS, Context.MODE_PRIVATE).getBoolean(KEY_LIGHT_PREVIEW, false)
        private const val KEY_SORT = "projetos.ordem"
        private const val KEY_ASPECT = "settings.defaultAspect"
        private const val KEY_RESOLUTION = "settings.defaultResolution"
        private const val KEY_FPS = "settings.defaultFps"
        private const val KEY_DEV = "dev.escondido"
        internal const val KEY_THEME = "tema"

        /** O tema salvo, aplicado antes da primeira tela (sem piscar o padrão). */
        fun loadTheme(context: Context) {
            val id = context.getSharedPreferences(PREFS, Context.MODE_PRIVATE).getString(KEY_THEME, null)
            // F13: tema próprio ("custom:<id>") ou pronto; sem tema próprio, igual a antes.
            com.aurea.aurea.ui.theme.CustomThemeStore.apply(context, id)
        }
        // 15 s nao bastavam no aparelho frio (compilar shader e abrir o cache
        // levam mais que isso na primeira vez). 90 s cobre a primeira abertura
        // sem transformar uma falha real em espera eterna.
        private const val ENGINE_WAIT_MS = 90_000L
    }
}

/**
 * Miniaturas da Home (projetos e modelos): decodificadas UMA vez, fora da
 * thread principal, no tamanho de exibição, e guardadas num LruCache por bytes.
 *
 * A chave leva o `modifiedMs` do projeto: salvar reescreve a miniatura no
 * MESMO caminho, e sem o carimbo o cache mostraria a imagem velha.
 *
 * A chave leva TAMBÉM a largura pedida (Fase 7.3 §74): o hero decodifica em
 * 1280 px e a grade em 512 px, e cada um tem a sua entrada. Antes os dois
 * dividiam uma imagem de 1280 px só — numa grade de 40 projetos isso eram
 * 40 bitmaps de 1280 px na RAM sem nenhum motivo.
 */
internal class HomeThumbnails(private val resources: Resources) : com.aurea.aurea.engine.TrimmableImageCache {
    init { com.aurea.aurea.engine.UiImageCaches.register(this) }
    @Volatile private var trimEpoch = 0L
    override fun releaseImages() { trimEpoch++; cache.evictAll() }
    private val cache = object : LruCache<String, ImageBitmap>(MAX_BYTES) {
        override fun sizeOf(key: String, value: ImageBitmap) = value.width * value.height * 4
    }

    fun peek(key: String): ImageBitmap? = cache.get(key)

    suspend fun load(key: String, decode: () -> Bitmap?): ImageBitmap? {
        cache.get(key)?.let { return it }
        val epoch = trimEpoch
        val bmp = withContext(Dispatchers.IO) { decode()?.asImageBitmap() } ?: return null
        if (epoch == trimEpoch) cache.put(key, bmp)
        return bmp
    }

    fun decodeFile(path: String, widthPx: Int): Bitmap? = try {
        val bounds = BitmapFactory.Options().apply { inJustDecodeBounds = true }
        BitmapFactory.decodeFile(path, bounds)
        val sample = com.aurea.aurea.engine.ImageMemoryPolicy.sampleSize(bounds.outWidth, bounds.outHeight,
            widthPx.coerceIn(1, 1080) * 2,
            minOf(widthPx.coerceIn(1, 1080).toLong() * widthPx.coerceIn(1, 1080) * 2,
                com.aurea.aurea.engine.ImageMemoryPolicy.availablePixels()))
        if (sample == null) null else BitmapFactory.decodeFile(path, BitmapFactory.Options().apply { inSampleSize = sample })
    } catch (_: Exception) {
        null
    } catch (_: OutOfMemoryError) {
        // Capa enorme/corrompida num aparelho de 4 GB: sem capa, nunca a Home fechando.
        null
    }

    private companion object {
        const val MAX_BYTES = 24 * 1024 * 1024
    }
}

/** Largura de decodificação das miniaturas de projeto, por onde ela aparece. */
internal const val HERO_DECODE_PX = 1080
internal const val CARD_DECODE_PX = 512
/** Largura de decodificação das imagens dos modelos (o `cacheWidth` da A.01). */
internal const val MODEL_DECODE_PX = 464

/**
 * Miniatura de um projeto no tamanho em que ela vai aparecer.
 *
 * O hero e a grade NÃO dividem mais a mesma imagem: o hero lê em
 * [HERO_DECODE_PX] e a grade em [CARD_DECODE_PX], com entradas separadas no
 * cache. O projeto que sai do hero para a grade decodifica de novo — mais
 * barato que carregar 1080 px por cartão de grade.
 */
@Composable
internal fun rememberProjectThumbnail(
    thumbs: HomeThumbnails,
    entry: ProjectEntry,
    widthPx: Int = CARD_DECODE_PX,
): ImageBitmap? {
    val path = entry.thumbnailPath
    val key = remember(path, entry.modifiedMs, widthPx) {
        path?.let { "$it|${entry.modifiedMs}|$widthPx" }
    }
    val state = produceState(key?.let { thumbs.peek(it) }, key) {
        if (key == null || path == null) {
            value = null
            return@produceState
        }
        value = thumbs.peek(key) ?: thumbs.load(key) { thumbs.decodeFile(path, widthPx) }
    }
    return state.value
}

// Omega 0.3.4 (rolagem da aba Projetos): a capa E se a leitura já terminou.
/** [finished] verdadeiro com [image] nulo = o projeto não tem capa (não está carregando). */
internal class ProjectThumbLoad(val image: ImageBitmap?, val finished: Boolean)

/**
 * Como [rememberProjectThumbnail], mas diz quando a leitura acabou: o brilho
 * animado é só para "carregando". Sem capa ele rodava para sempre em cada linha
 * visível (par do `missing` do `HomeThumbnail` no iOS).
 */
@Composable
internal fun rememberProjectThumbnailLoad(
    thumbs: HomeThumbnails,
    entry: ProjectEntry,
    widthPx: Int = CARD_DECODE_PX,
): ProjectThumbLoad {
    val path = entry.thumbnailPath
    val key = remember(path, entry.modifiedMs, widthPx) {
        path?.let { "$it|${entry.modifiedMs}|$widthPx" }
    }
    val cached = key?.let { thumbs.peek(it) }
    val state = produceState(ProjectThumbLoad(cached, cached != null || key == null), key) {
        if (key == null || path == null) {
            value = ProjectThumbLoad(null, true)
            return@produceState
        }
        value = ProjectThumbLoad(thumbs.peek(key) ?: thumbs.load(key) { thumbs.decodeFile(path, widthPx) }, true)
    }
    return state.value
}
