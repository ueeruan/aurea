package com.aurea.aurea.community

import com.aurea.aurea.home.assetExists
import com.aurea.aurea.home.LoopingAssetVideo
import androidx.compose.runtime.remember
import androidx.compose.foundation.layout.height
import androidx.compose.foundation.layout.width
import android.net.Uri
import androidx.activity.compose.rememberLauncherForActivityResult
import androidx.activity.result.PickVisualMediaRequest
import androidx.activity.result.contract.ActivityResultContracts
import androidx.compose.foundation.Image
import androidx.compose.foundation.background
import androidx.compose.foundation.layout.*
import androidx.compose.foundation.lazy.grid.GridCells
import androidx.compose.foundation.lazy.grid.GridItemSpan
import androidx.compose.foundation.lazy.grid.LazyVerticalGrid
import androidx.compose.foundation.lazy.grid.items
import androidx.compose.foundation.rememberScrollState
import androidx.compose.foundation.shape.CircleShape
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.foundation.verticalScroll
import androidx.compose.material3.CircularProgressIndicator
import androidx.compose.material3.ExperimentalMaterial3Api
import androidx.compose.material3.Text
import androidx.compose.material3.TextButton
import androidx.compose.material3.pulltorefresh.PullToRefreshBox
import androidx.compose.runtime.*
import androidx.compose.runtime.saveable.rememberSaveable
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.clip
import androidx.compose.ui.graphics.Brush
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.graphics.asImageBitmap
import androidx.compose.ui.layout.ContentScale
import androidx.compose.ui.platform.LocalContext
import androidx.compose.ui.platform.testTag
import androidx.compose.ui.res.stringResource
import androidx.compose.ui.semantics.Role
import androidx.compose.ui.semantics.clearAndSetSemantics
import androidx.compose.ui.semantics.contentDescription
import androidx.compose.ui.semantics.onClick
import androidx.compose.ui.semantics.role
import androidx.compose.ui.semantics.selected
import androidx.compose.ui.semantics.semantics
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.text.style.TextAlign
import androidx.compose.ui.text.style.TextOverflow
import androidx.compose.ui.unit.dp
import com.aurea.aurea.R
import com.aurea.aurea.conta.ContaViewModel
import com.aurea.aurea.home.HomeMaterial
import com.aurea.aurea.home.HomeSubtabs
import com.aurea.aurea.home.OmegaHomeDims
import com.aurea.aurea.home.OmegaHomeType
import com.aurea.aurea.home.homeShadow
import com.aurea.aurea.state.EditorStore
import com.aurea.aurea.ui.ds.AureaDialog
import com.aurea.aurea.ui.ds.DialogAction
import com.aurea.aurea.ui.ds.DialogRole
import com.aurea.aurea.ui.theme.AureaColors
import com.aurea.aurea.ui.theme.AureaType
import com.aurea.aurea.ui.theme.CupertinoGlyph
import com.aurea.aurea.ui.theme.CupertinoIcon
import com.aurea.aurea.ui.theme.tocavel
import kotlinx.coroutines.CancellationException
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.Job
import kotlinx.coroutines.launch
import kotlinx.coroutines.withContext

/**
 * Modelos (20/12/2026): edits e presets que a comunidade publicou, para baixar e usar
 * totalmente editáveis. Lê o feed que já existe (`GET /api/community/posts`) com os filtros
 * que o servidor indexa (category + popularity/created_at) e páginas pequenas (`compact=1`,
 * 12 por vez): o D1 está perto do limite de leituras, então nada de varrer.
 */
internal enum class TemplateKind(val wire: String, val title: Int, val tag: String) {
    Edits("project", R.string.models_edits, "models.kind.edits"),
    Effects("preset", R.string.models_effects, "models.kind.effects"),
}

internal enum class TemplateSort(val wire: String, val title: Int, val tag: String) {
    Trending("popular", R.string.models_trending, "models.sort.trending"),
    Recent("newest", R.string.models_recent, "models.sort.recent"),
}

/** O caminho de uma página de Modelos (relativo a /api/community). */
internal fun templatesPath(kind: TemplateKind, sort: TemplateSort, cursor: String?): String =
    "/posts?compact=1&sort=${sort.wire}&category=${kind.wire}" +
        (cursor?.let { "&cursor=" + CommunityApi.query(it) } ?: "")

/** O título do cartão: a primeira linha do texto do post ou, sem texto, o nome do arquivo. */
internal fun templateTitle(post: CommunityPost): String =
    post.body.lineSequence().map { it.trim() }.firstOrNull { it.isNotEmpty() }
        ?: post.asset?.name?.substringBeforeLast('.')?.takeIf { it.isNotBlank() }
        ?: ""

@Composable
internal fun TemplatesScreen(
    store: EditorStore,
    conta: ContaViewModel,
    onSignIn: () -> Unit,
    onOpenProject: (String) -> Unit,
    onProfile: (String) -> Unit,
    /** "Model Edit by Aurea": os clipes (1 a 8, na ordem) e a música opcional viram um projeto montado. */
    onModelEdit: (List<Uri>, Uri?) -> Unit = { _, _ -> },
) {
    HomeMaterial { TemplatesContent(store, conta, onSignIn, onOpenProject, onProfile, onModelEdit) }
}

@OptIn(ExperimentalMaterial3Api::class)
@Composable
private fun TemplatesContent(
    store: EditorStore,
    conta: ContaViewModel,
    onSignIn: () -> Unit,
    onOpenProject: (String) -> Unit,
    onProfile: (String) -> Unit,
    onModelEdit: (List<Uri>, Uri?) -> Unit,
) {
    val context = LocalContext.current
    val token = conta.sessao()?.token.orEmpty()
    val api = remember(token) { CommunityApi(token) }
    val scope = rememberCoroutineScope()
    var kind by rememberSaveable { mutableStateOf(TemplateKind.Edits) }
    var sort by rememberSaveable { mutableStateOf(TemplateSort.Trending) }
    var items by remember(api) { mutableStateOf(emptyList<CommunityPost>()) }
    var cursor by remember(api) { mutableStateOf<String?>(null) }
    var loading by remember { mutableStateOf(false) }
    var refreshing by remember { mutableStateOf(false) }
    var error by remember { mutableStateOf<Int?>(null) }
    var reload by remember { mutableIntStateOf(0) }
    var moreJob by remember { mutableStateOf<Job?>(null) }
    var using by remember { mutableStateOf<String?>(null) }
    var detail by remember { mutableStateOf<CommunityPost?>(null) }
    var reporting by remember { mutableStateOf<Pair<String, String>?>(null) }
    var composing by remember { mutableStateOf(false) }
    // "Model Edit by Aurea": 1) os vídeos (1 a 8, na ordem escolhida); 2) a música, opcional.
    var modelClips by remember { mutableStateOf<List<Uri>>(emptyList()) }
    var askMusic by remember { mutableStateOf(false) }
    val musicPicker = rememberLauncherForActivityResult(ActivityResultContracts.OpenDocument()) { uri ->
        val clips = modelClips
        if (uri != null && clips.isNotEmpty()) { modelClips = emptyList(); onModelEdit(clips, uri) }
        else askMusic = clips.isNotEmpty()   // desistiu do arquivo: volta à pergunta
    }
    val clipPicker = rememberLauncherForActivityResult(ActivityResultContracts.PickMultipleVisualMedia(MODEL_EDIT_MAX_CLIPS)) { uris ->
        if (uris.isNotEmpty()) { modelClips = uris.take(MODEL_EDIT_MAX_CLIPS); askMusic = true }
    }

    fun failure(e: Exception): Int = when {
        (e as? CommunityFailure)?.code == "unauthorized" -> R.string.social_session_error
        e is java.io.IOException && e !is CommunityFailure -> R.string.conta_erro_rede
        else -> R.string.models_error
    }

    // A primeira página: troca de filtro, ordem, conta ou "tentar de novo". Cancela a anterior.
    LaunchedEffect(api, kind, sort, reload) {
        moreJob?.cancel(); moreJob = null
        if (token.isBlank()) { items = emptyList(); cursor = null; return@LaunchedEffect }
        loading = true; error = null
        try {
            val page = withContext(Dispatchers.IO) { api.request(templatesPath(kind, sort, null)) }
            items = page.optJSONArray("items").mapObjects { it.post() }
            cursor = page.nextCursor()
        } catch (e: CancellationException) { throw e }
        catch (e: Exception) { error = failure(e); if (!refreshing) { items = emptyList(); cursor = null } }
        finally { loading = false; refreshing = false }
    }

    fun loadMore() {
        val after = cursor ?: return
        if (loading || moreJob?.isActive == true || error != null) return
        val k = kind; val s = sort
        moreJob = scope.launch {
            try {
                val page = withContext(Dispatchers.IO) { api.request(templatesPath(k, s, after)) }
                if (k != kind || s != sort) return@launch
                items = (items + page.optJSONArray("items").mapObjects { it.post() }).distinctBy { it.id }
                cursor = page.nextCursor()
            } catch (e: CancellationException) { throw e }
            catch (e: Exception) { error = failure(e) }
        }
    }

    fun use(post: CommunityPost) {
        val asset = post.asset ?: return
        if (using != null) return
        using = post.id
        scope.launch {
            try {
                importCommunityAsset(context, store, api, asset, onProjectImported = onOpenProject)
            } catch (e: CancellationException) { throw e }
            catch (_: Exception) { store.showToast(context.getString(R.string.models_use_failed)) }
            finally { using = null }
        }
    }

    Column(Modifier.fillMaxSize().testTag("models.screen")) {
        Spacer(Modifier.height(18.dp))
        HomeSubtabs(TemplateKind.entries.map { stringResource(it.title) to it.tag }, kind.ordinal) {
            if (kind != TemplateKind.entries[it]) { kind = TemplateKind.entries[it]; items = emptyList(); cursor = null }
        }
        Row(
            Modifier.fillMaxWidth().padding(start = OmegaHomeDims.Gutter, end = 8.dp, top = 4.dp).heightIn(min = 48.dp),
            verticalAlignment = Alignment.CenterVertically,
            horizontalArrangement = Arrangement.spacedBy(8.dp),
        ) {
            for (option in TemplateSort.entries) {
                TemplateSortChip(stringResource(option.title), option == sort, option.tag) {
                    if (sort != option) { sort = option; items = emptyList(); cursor = null }
                }
            }
            Spacer(Modifier.weight(1f))
            if (token.isNotBlank()) TemplatePublishButton { composing = true }
        }
        // Fixo no topo das edits, embutido no app (não vem do servidor nem pede conta).
        if (kind == TemplateKind.Edits) ModelEditCard {
            clipPicker.launch(PickVisualMediaRequest(ActivityResultContracts.PickVisualMedia.VideoOnly))
        }
        Box(Modifier.weight(1f).fillMaxWidth()) {
            when {
                token.isBlank() -> TemplatesMessage(CupertinoGlyph.PersonCropCircle, stringResource(R.string.models_sign_in),
                    stringResource(R.string.conta_entrar), "models.signIn", onSignIn)
                loading && items.isEmpty() && !refreshing -> Box(Modifier.fillMaxSize(), contentAlignment = Alignment.Center) {
                    val label = stringResource(R.string.models_loading)
                    CircularProgressIndicator(color = AureaColors.LightAccentInk,
                        modifier = Modifier.testTag("models.loading").semantics { contentDescription = label })
                }
                error != null && items.isEmpty() -> TemplatesMessage(CupertinoGlyph.ExclamationmarkTriangle,
                    stringResource(error!!), stringResource(R.string.home_retry), "models.error") { reload++ }
                else -> PullToRefreshBox(
                    isRefreshing = refreshing,
                    onRefresh = { if (!loading) { refreshing = true; reload++ } },
                    modifier = Modifier.fillMaxSize(),
                ) {
                    if (items.isEmpty() && !loading) {
                        TemplatesMessage(CupertinoGlyph.SquareGrid2x2, stringResource(R.string.models_empty),
                            stringResource(R.string.models_publish), "models.empty") { composing = true }
                    } else LazyVerticalGrid(
                        columns = GridCells.Adaptive(minSize = 156.dp),
                        modifier = Modifier.fillMaxSize().testTag("models.grid"),
                        contentPadding = PaddingValues(start = OmegaHomeDims.Gutter, end = OmegaHomeDims.Gutter, top = 8.dp, bottom = 24.dp),
                        horizontalArrangement = Arrangement.spacedBy(12.dp),
                        verticalArrangement = Arrangement.spacedBy(12.dp),
                    ) {
                        items(items, key = { it.id }) { post ->
                            TemplateCard(post, api, using = using == post.id, enabled = using == null,
                                onOpen = { detail = post }, onUse = { use(post) })
                        }
                        if (cursor != null || error != null) item(key = "more", span = { GridItemSpan(maxLineSpan) }) {
                            // Só carrega a próxima página quando a pessoa chega ao fim da grade.
                            LaunchedEffect(cursor) { loadMore() }
                            Box(Modifier.fillMaxWidth().heightIn(min = 56.dp), contentAlignment = Alignment.Center) {
                                if (error != null) TextButton(onClick = { error = null; loadMore() }, modifier = Modifier.testTag("models.more.retry")) {
                                    Text(stringResource(R.string.home_retry), color = AureaColors.LightAccentInk)
                                } else CircularProgressIndicator(Modifier.size(24.dp), color = AureaColors.LightAccentInk, strokeWidth = 2.dp)
                            }
                        }
                    }
                }
            }
        }
    }

    detail?.let { post ->
        CommunityComments(post, own = null, canModerate = false, replies = true, api = api,
            onDismiss = { detail = null },
            onProfile = { id -> detail = null; onProfile(id) },
            menu = {
                CommunityPostMenu(post, busy = false, owned = false, canModerate = false, overlay = false,
                    onDownload = { detail = null; use(post) }, onReport = { reporting = "post" to post.id },
                    onDelete = {}, onHighlight = null)
            },
            onDownload = { detail = null; use(post) },
            onCommentDelta = { delta ->
                items = items.map { if (it.id == post.id) it.copy(comments = (it.comments + delta).coerceAtLeast(0)) else it }
            },
            onReport = { c -> reporting = "comment" to c.id })
    }
    if (composing) CommunityCompose(store, api, feedFilters = false, canAnnounce = false, mediaPosts = true,
        initialCategory = CommunityCategory.All, onDismiss = { composing = false },
        onPosted = { composing = false; sort = TemplateSort.Recent; reload++ },
        initialPicker = kind.wire, title = R.string.models_publish)
    if (askMusic) AureaDialog(
        title = stringResource(R.string.modeledit_music_title),
        message = stringResource(R.string.modeledit_music_message),
        tag = "models.modelEdit.music",
        actions = listOf(
            // dismiss = false: o onDismiss esqueceria os clipes antes do toque usá-los.
            DialogAction(stringResource(R.string.modeledit_music_pick), DialogRole.Positive, dismiss = false, tag = "models.modelEdit.music.pick") {
                askMusic = false
                musicPicker.launch(arrayOf("audio/*"))
            },
            DialogAction(stringResource(R.string.modeledit_music_skip), DialogRole.Neutral, dismiss = false, tag = "models.modelEdit.music.skip") {
                askMusic = false
                val clips = modelClips
                modelClips = emptyList()
                if (clips.isNotEmpty()) onModelEdit(clips, null)
            },
            DialogAction(stringResource(R.string.common_cancel), DialogRole.Negative, tag = "models.modelEdit.music.cancel") {
                askMusic = false; modelClips = emptyList()
            },
        ),
        onDismiss = { askMusic = false; modelClips = emptyList() },
    )
    reporting?.let { (k, id) ->
        key(k, id) {
            ReportDialog(onDismiss = { reporting = null },
                onSent = { reporting = null; store.showToast(context.getString(R.string.mod_report_thanks)) }) { reason, details ->
                api.report(k, id, reason, details)
            }
        }
    }
}

@Composable
private fun TemplateSortChip(label: String, selected: Boolean, tag: String, onClick: () -> Unit) {
    val shape = RoundedCornerShape(10.dp)
    Box(
        Modifier
            .heightIn(min = 48.dp)
            .testTag(tag)
            .semantics { this.selected = selected }
            .tocavel(shrink = 1f, role = Role.Tab, onClick = onClick),
        contentAlignment = Alignment.Center,
    ) {
        Text(
            label,
            style = AureaType.of(14f, if (selected) FontWeight.W700 else FontWeight.W500, 0f,
                if (selected) AureaColors.LightAccentInk else AureaColors.LightTextMuted),
            maxLines = 1,
            modifier = Modifier.clip(shape)
                .background(if (selected) AureaColors.AccentDim else Color.Transparent)
                .padding(horizontal = 12.dp, vertical = 6.dp),
        )
    }
}

@Composable
private fun TemplatePublishButton(onClick: () -> Unit) {
    val label = stringResource(R.string.models_publish)
    Row(
        Modifier
            .heightIn(min = 44.dp)
            .clip(RoundedCornerShape(11.dp))
            .background(AureaColors.LightSurface)
            .testTag("models.publish")
            .semantics(mergeDescendants = true) { role = Role.Button; contentDescription = label }
            .tocavel(onClick = onClick)
            .padding(horizontal = 10.dp),
        horizontalArrangement = Arrangement.spacedBy(6.dp),
        verticalAlignment = Alignment.CenterVertically,
    ) {
        CupertinoIcon(CupertinoGlyph.PlusSquare, 16.dp, AureaColors.LightAccentInk)
        Text(label, maxLines = 1, overflow = TextOverflow.Ellipsis,
            style = AureaType.of(13f, FontWeight.SemiBold, color = AureaColors.LightText),
            modifier = Modifier.widthIn(max = 140.dp))
    }
}

@Composable
private fun TemplatesMessage(glyph: Char, text: String, action: String, tag: String, onAction: () -> Unit) {
    Column(
        Modifier.fillMaxSize().verticalScroll(rememberScrollState()).padding(24.dp).testTag(tag),
        horizontalAlignment = Alignment.CenterHorizontally,
        verticalArrangement = Arrangement.Center,
    ) {
        CupertinoIcon(glyph, 44.dp, AureaColors.LightTextMuted)
        Spacer(Modifier.height(14.dp))
        Text(text, style = OmegaHomeType.Body, textAlign = TextAlign.Center, modifier = Modifier.widthIn(max = 320.dp))
        Spacer(Modifier.height(12.dp))
        TextButton(onClick = onAction, modifier = Modifier.heightIn(min = 48.dp).testTag("$tag.action")) {
            Text(action, color = AureaColors.LightAccentInk, style = AureaType.of(15f, FontWeight.SemiBold, 0f, AureaColors.LightAccentInk))
        }
    }
}

/**
 * Cartão de um modelo: a mídia do post (vídeo ou imagem; sem mídia, o ícone do tipo),
 * título, autor, curtidas e "Usar". Tocar no cartão abre o post (detalhes e comentários).
 */
@Composable
private fun TemplateCard(post: CommunityPost, api: CommunityApi, using: Boolean, enabled: Boolean,
    onOpen: () -> Unit, onUse: () -> Unit) {
    val shape = RoundedCornerShape(16.dp)
    val title = templateTitle(post)
    val author = post.author.username.takeIf { it.isNotBlank() }?.let { "@$it" } ?: post.author.name
    val likes = "${post.likes} " + stringResource(R.string.social_likes)
    val openLabel = stringResource(R.string.social_open_post)
    Column(
        Modifier
            .fillMaxWidth()
            .homeShadow(12.dp, shape, AureaColors.HomeShadowSoft)
            .clip(shape)
            .background(AureaColors.LightSurface)
            .testTag("models.card.${post.id}"),
    ) {
        Box(
            Modifier
                .fillMaxWidth()
                .aspectRatio(1f)
                .background(AureaColors.LightAccentInk.copy(alpha = 0.10f))
                .semantics(mergeDescendants = true) {
                    role = Role.Button
                    contentDescription = listOf(title, author, likes).filter { it.isNotBlank() }.joinToString(", ")
                    onClick(openLabel) { onOpen(); true }
                }
                .tocavel(shrink = 1f, onClick = onOpen),
            contentAlignment = Alignment.Center,
        ) {
            val media = post.media
            if (media != null) {
                val bitmap by rememberPostPreview(media, api, if (media.kind == "video") 720 else 840)
                val preview = bitmap
                if (preview != null) Image(preview.asImageBitmap(), null, Modifier.fillMaxSize(), contentScale = ContentScale.Crop)
                else if (media.kind == "image") CupertinoIcon(CupertinoGlyph.Photo, 24.dp, AureaColors.LightTextMuted)
                if (media.kind == "video") Box(
                    Modifier.align(Alignment.TopEnd).padding(8.dp).size(28.dp).background(Color.Black.copy(alpha = 0.55f), CircleShape),
                    contentAlignment = Alignment.Center,
                ) { CupertinoIcon(CupertinoGlyph.PlayFill, 12.dp, Color.White) }
            } else {
                Column(horizontalAlignment = Alignment.CenterHorizontally, verticalArrangement = Arrangement.spacedBy(8.dp),
                    modifier = Modifier.padding(12.dp)) {
                    CupertinoIcon(if (post.category == "preset") CupertinoGlyph.Sparkles else CupertinoGlyph.RectangleStack,
                        32.dp, AureaColors.LightAccentInk)
                    post.asset?.let {
                        Text(it.name, style = OmegaHomeType.Meta, maxLines = 2, overflow = TextOverflow.Ellipsis, textAlign = TextAlign.Center)
                    }
                }
            }
        }
        Column(Modifier.padding(start = 10.dp, end = 10.dp, top = 8.dp, bottom = 10.dp), verticalArrangement = Arrangement.spacedBy(4.dp)) {
            if (title.isNotBlank()) Text(title, style = AureaType.of(14f, FontWeight.W700, 0f, AureaColors.LightText),
                maxLines = 2, overflow = TextOverflow.Ellipsis, modifier = Modifier.clearAndSetSemantics {})
            Row(verticalAlignment = Alignment.CenterVertically, horizontalArrangement = Arrangement.spacedBy(6.dp),
                modifier = Modifier.clearAndSetSemantics {}) {
                CommunityAvatar(post.author, api, 20)
                Text(author, style = OmegaHomeType.Meta, maxLines = 1, overflow = TextOverflow.Ellipsis, modifier = Modifier.weight(1f))
            }
            Row(verticalAlignment = Alignment.CenterVertically) {
                Row(verticalAlignment = Alignment.CenterVertically, horizontalArrangement = Arrangement.spacedBy(4.dp),
                    modifier = Modifier.weight(1f).clearAndSetSemantics {}) {
                    CupertinoIcon(if (post.liked) CupertinoGlyph.HeartFill else CupertinoGlyph.Heart, 15.dp,
                        if (post.liked) AureaColors.LightAccentInk else AureaColors.LightTextMuted)
                    Text("${post.likes}", style = OmegaHomeType.Meta)
                }
                if (post.asset != null) TemplateUseButton(title.ifBlank { post.asset.name }, using, enabled, post.id, onUse)
            }
        }
    }
}

/** Até quantos vídeos o "Model Edit by Aurea" aceita (o seletor do sistema limita). */
private const val MODEL_EDIT_MAX_CLIPS = 8

/**
 * 20/12 O cartão fixo do "Model Edit by Aurea": embutido no app (não vem do servidor), no
 * mesmo material dos cartões dos modelos, com a varinha num gradiente do acento e "Usar".
 */
/** O preview do Model Edit by Aurea, embutido no app (assets/models). */
private const val MODEL_EDIT_PREVIEW = "models/model_edit_aurea.mp4"

@Composable
private fun ModelEditCard(onUse: () -> Unit) {
    val shape = RoundedCornerShape(16.dp)
    val title = stringResource(R.string.modeledit_title)
    val subtitle = stringResource(R.string.modeledit_subtitle)
    Row(
        Modifier
            .fillMaxWidth()
            .padding(start = OmegaHomeDims.Gutter, end = OmegaHomeDims.Gutter, top = 4.dp, bottom = 8.dp)
            .homeShadow(12.dp, shape, AureaColors.HomeShadowSoft)
            .clip(shape)
            .background(AureaColors.LightSurface)
            .testTag("models.modelEdit")
            .padding(10.dp),
        verticalAlignment = Alignment.CenterVertically,
        horizontalArrangement = Arrangement.spacedBy(12.dp),
    ) {
        // O preview da edit (3:4, mudo, em laço); sem o asset, a varinha no gradiente.
        val context = LocalContext.current
        val hasPreview = remember { assetExists(context, MODEL_EDIT_PREVIEW) }
        Box(
            Modifier.width(96.dp).height(128.dp).clip(RoundedCornerShape(12.dp))
                .background(Brush.linearGradient(listOf(AureaColors.LightAccentInk, AureaColors.Accent)))
                .testTag("models.modelEdit.preview")
                .clearAndSetSemantics {},
            contentAlignment = Alignment.Center,
        ) {
            if (hasPreview) LoopingAssetVideo(MODEL_EDIT_PREVIEW, Modifier.fillMaxSize())
            else CupertinoIcon(CupertinoGlyph.WandStars, 28.dp, AureaColors.OnAccent)
        }
        Column(
            Modifier.weight(1f).semantics(mergeDescendants = true) { contentDescription = "$title. $subtitle" },
            verticalArrangement = Arrangement.spacedBy(3.dp),
        ) {
            Text(title, style = AureaType.of(14f, FontWeight.W700, 0f, AureaColors.LightText), maxLines = 1, overflow = TextOverflow.Ellipsis)
            Text(subtitle, style = OmegaHomeType.Meta, maxLines = 3, overflow = TextOverflow.Ellipsis)
        }
        TemplateUseButton(title, using = false, enabled = true, id = "modelEdit", onClick = onUse)
    }
}

@Composable
private fun TemplateUseButton(name: String, using: Boolean, enabled: Boolean, id: String, onClick: () -> Unit) {
    val label = stringResource(R.string.models_use_a11y, name)
    Box(
        Modifier
            .heightIn(min = 44.dp)
            .testTag("models.use.$id")
            .semantics(mergeDescendants = true) { role = Role.Button; contentDescription = label }
            .then(if (enabled) Modifier.tocavel(onClick = onClick) else Modifier),
        contentAlignment = Alignment.Center,
    ) {
        Box(
            Modifier.clip(RoundedCornerShape(10.dp)).background(if (enabled || using) AureaColors.Accent else AureaColors.AccentDim)
                .padding(horizontal = 14.dp, vertical = 7.dp),
            contentAlignment = Alignment.Center,
        ) {
            if (using) CircularProgressIndicator(Modifier.size(16.dp), color = AureaColors.OnAccent, strokeWidth = 2.dp)
            else Text(stringResource(R.string.models_use), maxLines = 1,
                style = AureaType.of(13f, FontWeight.W700, 0f, AureaColors.OnAccent))
        }
    }
}
