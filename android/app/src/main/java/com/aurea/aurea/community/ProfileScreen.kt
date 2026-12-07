package com.aurea.aurea.community

import android.content.Context
import android.graphics.Bitmap
import android.graphics.BitmapFactory
import android.graphics.ImageDecoder
import android.graphics.drawable.AnimatedImageDrawable
import android.net.Uri
import android.os.Build
import android.widget.ImageView
import androidx.activity.compose.rememberLauncherForActivityResult
import androidx.activity.result.PickVisualMediaRequest
import androidx.activity.result.contract.ActivityResultContracts
import androidx.compose.foundation.Image
import androidx.compose.foundation.background
import androidx.compose.foundation.clickable
import androidx.compose.foundation.layout.*
import androidx.compose.foundation.rememberScrollState
import androidx.compose.foundation.shape.CircleShape
import androidx.compose.foundation.verticalScroll
import androidx.compose.material3.*
import androidx.compose.runtime.*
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
import androidx.compose.ui.semantics.*
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.text.style.TextAlign
import androidx.compose.ui.text.style.TextDirection
import androidx.compose.ui.text.style.TextOverflow
import androidx.compose.ui.unit.dp
import androidx.compose.ui.viewinterop.AndroidView
import androidx.lifecycle.Lifecycle
import androidx.lifecycle.compose.LocalLifecycleOwner
import androidx.lifecycle.repeatOnLifecycle
import com.aurea.aurea.R
import com.aurea.aurea.effects.rememberReduceMotion
import com.aurea.aurea.engine.DeviceMemoryClass
import com.aurea.aurea.engine.ImageMemoryPolicy
import com.aurea.aurea.ui.theme.*
import kotlinx.coroutines.CancellationException
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.awaitCancellation
import kotlinx.coroutines.launch
import kotlinx.coroutines.withContext
import org.json.JSONObject
import java.io.File

// 1.1.5: o perfil da Comunidade (par de ProfileView.swift no iOS). Banner, foto
// sobreposta, bio, contadores, destaques e as publicações em grade ou lista.

internal const val ProfileColumns = 3
private const val BannerRatio = 3f
private const val BioLimit = 240
private const val NameLimit = 50
private val ProfileWidth = 620.dp
private val AvatarSize = 88.dp
private val AvatarRing = 4.dp

/** Corta contando como o servidor (pontos de código): um emoji nunca fica pela metade. */
internal fun String.clipCodePoints(max: Int): String =
    if (codePointCount(0, length) <= max) this else substring(0, offsetByCodePoints(0, max))

// -----------------------------------------------------------------------------
// Banner
// -----------------------------------------------------------------------------

private fun decodeBannerStill(file: File): Bitmap? = try {
    val side = if (DeviceMemoryClass.low) 720 else 1280
    val bounds = BitmapFactory.Options().apply { inJustDecodeBounds = true }
    BitmapFactory.decodeFile(file.path, bounds)
    ImageMemoryPolicy.sampleSize(bounds.outWidth, bounds.outHeight, side, side.toLong() * side)?.let { sample ->
        BitmapFactory.decodeFile(file.path, BitmapFactory.Options().apply { inSampleSize = sample })
    }
} catch (_: OutOfMemoryError) { null }

/**
 * O GIF num ImageView: o AnimatedImageDrawable decodifica um quadro por vez. Para
 * quando [playing] é falso, quando a tela sai de cena e quando o item sai da lista.
 */
@Composable
private fun AnimatedBanner(file: File, playing: Boolean, modifier: Modifier) {
    val context = LocalContext.current
    val drawable by produceState<AnimatedImageDrawable?>(null, file) {
        value = withContext(Dispatchers.IO) {
            try {
                if (Build.VERSION.SDK_INT < 28) null
                else (ImageDecoder.decodeDrawable(ImageDecoder.createSource(context.contentResolver, Uri.fromFile(file))) as? AnimatedImageDrawable)
                    ?.apply { repeatCount = AnimatedImageDrawable.REPEAT_INFINITE }
            } catch (_: Exception) { null } catch (_: OutOfMemoryError) { null }
        }
    }
    val animation = drawable ?: return
    if (Build.VERSION.SDK_INT < 28) return
    val lifecycle = LocalLifecycleOwner.current.lifecycle
    LaunchedEffect(animation, playing, lifecycle) {
        if (playing) lifecycle.repeatOnLifecycle(Lifecycle.State.RESUMED) {
            animation.start()
            try { awaitCancellation() } finally { animation.stop() }
        }
    }
    AndroidView(factory = { ImageView(it).apply { scaleType = ImageView.ScaleType.CENTER_CROP } }, modifier = modifier,
        onReset = null, onRelease = { it.setImageDrawable(null) }, update = { it.setImageDrawable(animation) })
}

/** A arte do banner a partir do arquivo; sem arquivo, o degradê do tema. */
@Composable
private fun BannerArtwork(file: File?, animated: Boolean, playing: Boolean, modifier: Modifier) {
    val still by produceState<Bitmap?>(null, file) {
        value = null
        value = file?.let { withContext(Dispatchers.IO) { decodeBannerStill(it) } }
    }
    Box(modifier.background(Brush.linearGradient(listOf(
        AureaColors.LightAccentInk.copy(alpha = 0.34f), AureaColors.LightAccentInk.copy(alpha = 0.10f))))) {
        still?.let { Image(it.asImageBitmap(), null, Modifier.fillMaxSize(), contentScale = ContentScale.Crop) }
        if (file != null && animated) AnimatedBanner(file, playing, Modifier.fillMaxSize())
    }
}

@Composable
private fun rememberBannerFile(banner: CommunityBanner?, api: CommunityApi): File? {
    val context = LocalContext.current
    return produceState<File?>(null, api, banner?.asset?.id) {
        value = null
        try { value = banner?.let { withContext(Dispatchers.IO) { api.bannerFile(it.asset, context.cacheDir) } } }
        catch (e: CancellationException) { throw e }
        catch (_: Exception) { }
    }.value
}

/** Aparelho fraco ou "Remover animações": o banner animado fica no primeiro quadro. */
@Composable
private fun bannerCanMove(): Boolean = Build.VERSION.SDK_INT >= 28 && !DeviceMemoryClass.low && !rememberReduceMotion()

@Composable
private fun ProfileBanner(banner: CommunityBanner?, api: CommunityApi, active: Boolean, modifier: Modifier) {
    val file = rememberBannerFile(banner, api)
    val moves = banner?.animated == true && bannerCanMove()
    var paused by remember(banner?.asset?.id) { mutableStateOf(false) }
    val label = stringResource(R.string.profile_banner_a11y)
    val action = stringResource(if (paused) R.string.profile_banner_play else R.string.profile_banner_pause)
    // Tocar pausa a animação (quem se incomoda com movimento não depende do ajuste do sistema).
    BannerArtwork(file, moves, moves && active && !paused, modifier.testTag("social.banner")
        .then(if (moves) Modifier.clickable(onClickLabel = action, role = Role.Button) { paused = !paused } else Modifier)
        .then(if (banner != null) Modifier.semantics { contentDescription = label } else Modifier))
}

// -----------------------------------------------------------------------------
// Cabeçalho
// -----------------------------------------------------------------------------

@Composable
internal fun ProfileHeader(p: CommunityProfile, api: CommunityApi, own: Boolean, busy: Boolean, canVerify: Boolean, animateBanner: Boolean,
    onPeople: (String) -> Unit, onEdit: () -> Unit, onCompose: () -> Unit, onFollow: () -> Unit,
    onBlock: () -> Unit, onReport: () -> Unit, onVerify: () -> Unit) {
    val name = p.name.ifBlank { p.username.ifBlank { stringResource(R.string.social_profile) } }
    val photo = stringResource(R.string.profile_photo_a11y, name)
    Column(Modifier.widthIn(max = ProfileWidth).fillMaxWidth().background(AureaColors.LightSurface).testTag("social.profile")) {
        Box(Modifier.fillMaxWidth()) {
            ProfileBanner(p.banner, api, animateBanner, Modifier.fillMaxWidth().padding(bottom = AvatarSize / 2).aspectRatio(BannerRatio))
            Box(Modifier.align(Alignment.BottomStart).padding(start = AureaDims.S4).clip(CircleShape)
                .background(AureaColors.LightSurface).padding(AvatarRing).semantics { contentDescription = photo }) {
                CommunityAvatar(p, api, AvatarSize.value.toInt())
            }
            if (!own || canVerify) ProfileMenu(p, own, busy, canVerify, onBlock, onReport, onVerify,
                Modifier.align(Alignment.BottomEnd).padding(end = AureaDims.S1))
        }
        Column(Modifier.fillMaxWidth().padding(horizontal = AureaDims.S4), verticalArrangement = Arrangement.spacedBy(AureaDims.S3)) {
            Column(Modifier.padding(top = AureaDims.S2)) {
                Row(verticalAlignment = Alignment.CenterVertically, horizontalArrangement = Arrangement.spacedBy(AureaDims.S1)) {
                    Text(name, style = LTitle, maxLines = 2, overflow = TextOverflow.Ellipsis,
                        modifier = Modifier.weight(1f, fill = false).semantics { heading() })
                    CommunityBadge(p.verification)
                }
                if (p.username.isEmpty()) Text(stringResource(R.string.social_profile_required), style = LSmall)
                // "@nome" é sempre da esquerda para a direita, também em árabe.
                else Text("@${p.username}", style = LSmall.copy(textDirection = TextDirection.Ltr), maxLines = 1, overflow = TextOverflow.Ellipsis)
            }
            if (p.bio.isNotBlank()) Text(p.bio, style = LBody.copy(textDirection = TextDirection.Content), modifier = Modifier.testTag("social.bio"))
            Row(Modifier.fillMaxWidth(), horizontalArrangement = Arrangement.spacedBy(AureaDims.S2)) {
                ProfileCount(p.posts, stringResource(R.string.profile_posts), Modifier.weight(1f))
                ProfileCount(p.followers, stringResource(R.string.social_followers), Modifier.weight(1f), !busy) { onPeople("followers") }
                ProfileCount(p.following, stringResource(R.string.social_following), Modifier.weight(1f), !busy) { onPeople("following") }
            }
            if (own) Row(Modifier.fillMaxWidth().height(IntrinsicSize.Min), horizontalArrangement = Arrangement.spacedBy(AureaDims.S2)) {
                OutlinedButton(onClick = onEdit, enabled = !busy, modifier = Modifier.weight(1f).fillMaxHeight().heightIn(min = 48.dp).testTag("social.edit")) {
                    Text(stringResource(R.string.social_edit_profile), textAlign = TextAlign.Center) }
                Button(onClick = onCompose, enabled = !busy, modifier = Modifier.weight(1f).fillMaxHeight().heightIn(min = 48.dp).testTag("social.compose")) {
                    Text(stringResource(R.string.social_create_post), textAlign = TextAlign.Center) }
            }
            // Bloqueado: o servidor já desfez o seguir e esconde o conteúdo dos dois lados.
            else if (p.blocked) {
                Text(stringResource(R.string.mod_blocked_note), style = LSmall, modifier = Modifier.testTag("social.blocked"))
                OutlinedButton(enabled = !busy, onClick = onBlock, modifier = Modifier.fillMaxWidth().heightIn(min = 48.dp).testTag("social.unblock")) {
                    Text(stringResource(R.string.mod_unblock)) }
            }
            else if (p.followed) OutlinedButton(enabled = !busy, onClick = onFollow, modifier = Modifier.fillMaxWidth().heightIn(min = 48.dp).testTag("social.follow")) {
                Text(stringResource(R.string.social_unfollow)) }
            else Button(enabled = !busy, onClick = onFollow, modifier = Modifier.fillMaxWidth().heightIn(min = 48.dp).testTag("social.follow")) {
                Text(stringResource(R.string.social_follow)) }
        }
        Spacer(Modifier.height(AureaDims.S4))
    }
}

@Composable
private fun ProfileMenu(p: CommunityProfile, own: Boolean, busy: Boolean, canVerify: Boolean,
    onBlock: () -> Unit, onReport: () -> Unit, onVerify: () -> Unit, modifier: Modifier) {
    Box(modifier) {
        var open by remember { mutableStateOf(false) }
        CommunityIconButton(CupertinoGlyph.Ellipsis, stringResource(R.string.mod_more_actions), "social.profile.more", enabled = !busy,
            modifier = Modifier.offset(y = AureaDims.S1)) { open = true }
        DropdownMenu(open, onDismissRequest = { open = false }) {
            if (canVerify) DropdownMenuItem(text = { Text(stringResource(R.string.social_verification)) }, onClick = { open = false; onVerify() },
                leadingIcon = { CupertinoIcon(CupertinoGlyph.CheckmarkSeal, 17.dp, AureaColors.LightAccentInk) })
            if (!own) {
                DropdownMenuItem(text = { Text(stringResource(R.string.mod_report_profile)) }, onClick = { open = false; onReport() },
                    leadingIcon = { CupertinoIcon(CupertinoGlyph.Flag, 17.dp, AureaColors.LightTextMuted) }, modifier = Modifier.testTag("social.report.profile"))
                DropdownMenuItem(text = { Text(stringResource(if (p.blocked) R.string.mod_unblock else R.string.mod_block), color = AureaColors.LightDanger) },
                    onClick = { open = false; onBlock() }, leadingIcon = { CupertinoIcon(CupertinoGlyph.HandRaised, 17.dp, AureaColors.LightDanger) },
                    modifier = Modifier.testTag("social.block"))
            }
        }
    }
}

@Composable
private fun ProfileCount(value: Int, label: String, modifier: Modifier, enabled: Boolean = true, onClick: (() -> Unit)? = null) {
    Column(modifier.clip(AureaShape.Chip).then(if (onClick != null) Modifier.clickable(enabled, role = Role.Button, onClick = onClick) else Modifier)
        .heightIn(min = 48.dp).semantics(mergeDescendants = true) { }, verticalArrangement = Arrangement.Center) {
        Text(java.text.NumberFormat.getIntegerInstance().format(value), style = AureaType.TitleSmall.copy(color = AureaColors.LightText), maxLines = 1)
        Text(label, style = LNote, maxLines = 2, overflow = TextOverflow.Ellipsis)
    }
}

// -----------------------------------------------------------------------------
// Destaques e publicações
// -----------------------------------------------------------------------------

@Composable
internal fun ProfileHighlights(posts: List<CommunityPost>, api: CommunityApi, onOpen: (CommunityPost) -> Unit) {
    Column(Modifier.widthIn(max = ProfileWidth).fillMaxWidth().padding(horizontal = AureaDims.S4, vertical = AureaDims.S2).testTag("social.highlights"),
        verticalArrangement = Arrangement.spacedBy(AureaDims.S2)) {
        Row(verticalAlignment = Alignment.CenterVertically, horizontalArrangement = Arrangement.spacedBy(AureaDims.S1)) {
            CupertinoIcon(CupertinoGlyph.StarFill, AureaDims.IconXs, AureaColors.LightAccentInk)
            Text(stringResource(R.string.profile_highlights), style = AureaType.FeatureTitle.copy(color = AureaColors.LightText), modifier = Modifier.semantics { heading() })
        }
        if (posts.isEmpty()) Text(stringResource(R.string.profile_highlights_hint), style = LSmall)
        else Row(Modifier.fillMaxWidth(), horizontalArrangement = Arrangement.spacedBy(AureaDims.S2)) {
            posts.take(ProfileColumns).forEach { post -> Column(Modifier.weight(1f), verticalArrangement = Arrangement.spacedBy(AureaDims.S1)) {
                ProfilePostTile(post, api, Modifier.clip(AureaShape.Md).testTag("social.highlighted.${post.id}")) { onOpen(post) }
                // A legenda já é lida na miniatura.
                if (post.media != null && post.body.isNotBlank()) Text(post.body, style = LNote, maxLines = 2, overflow = TextOverflow.Ellipsis,
                    modifier = Modifier.clearAndSetSemantics { })
            } }
            repeat(ProfileColumns - posts.size) { Spacer(Modifier.weight(1f)) }
        }
    }
}

@Composable
internal fun ProfilePostsTitle(grid: Boolean, onGrid: (Boolean) -> Unit) {
    Row(Modifier.widthIn(max = ProfileWidth).fillMaxWidth().padding(start = AureaDims.S4, end = AureaDims.S1), verticalAlignment = Alignment.CenterVertically) {
        Text(stringResource(R.string.profile_posts), style = AureaType.FeatureTitle.copy(color = AureaColors.LightText), modifier = Modifier.weight(1f).semantics { heading() })
        for (option in listOf(true, false)) CommunityIconButton(if (option) CupertinoGlyph.SquareGrid2x2 else CupertinoGlyph.LineHorizontal3,
            stringResource(if (option) R.string.profile_view_grid else R.string.profile_view_list), if (option) "social.view.grid" else "social.view.list",
            tint = if (grid == option) AureaColors.LightAccentInk else AureaColors.LightTextMuted,
            modifier = Modifier.semantics { selected = grid == option }) { onGrid(option) }
    }
}

@Composable
internal fun ProfilePostRow(posts: List<CommunityPost>, api: CommunityApi, onOpen: (CommunityPost) -> Unit, menu: @Composable (CommunityPost) -> Unit) {
    Row(Modifier.widthIn(max = ProfileWidth).fillMaxWidth().padding(horizontal = AureaDims.S1), horizontalArrangement = Arrangement.spacedBy(AureaDims.S1)) {
        posts.forEach { post -> Box(Modifier.weight(1f)) {
            ProfilePostTile(post, api, Modifier.clip(AureaShape.Sm).testTag("social.post.${post.id}")) { onOpen(post) }
            Box(Modifier.align(Alignment.TopEnd)) { menu(post) }
        } }
        repeat(ProfileColumns - posts.size) { Spacer(Modifier.weight(1f)) }
    }
}

@Composable
private fun ProfilePostTile(post: CommunityPost, api: CommunityApi, modifier: Modifier, onOpen: () -> Unit) {
    val open = stringResource(R.string.social_open_post)
    val media = post.media
    val label = media?.let { post.body.ifBlank { it.name } }
    Box(modifier.fillMaxWidth().aspectRatio(1f).background(AureaColors.LightAccentInk.copy(alpha = 0.10f))
        .clickable(onClickLabel = open, role = Role.Button, onClick = onOpen)
        .then(if (label != null) Modifier.semantics { contentDescription = label } else Modifier), contentAlignment = Alignment.Center) {
        if (media != null) {
            val preview by rememberPostPreview(media, api, if (DeviceMemoryClass.low) 240 else 360)
            preview?.let { Image(it.asImageBitmap(), null, Modifier.fillMaxSize(), contentScale = ContentScale.Crop) }
                ?: CupertinoIcon(CupertinoGlyph.Photo, AureaDims.IconLg, AureaColors.LightTextMuted)
            if (media.kind == "video") Box(Modifier.align(Alignment.BottomStart).padding(AureaDims.S2).size(24.dp)
                .background(Color.Black.copy(alpha = 0.62f), CircleShape), contentAlignment = Alignment.Center) {
                CupertinoIcon(CupertinoGlyph.PlayFill, 11.dp, Color.White)
            }
        } else Column(Modifier.fillMaxSize().padding(AureaDims.S2), verticalArrangement = Arrangement.spacedBy(AureaDims.S1, Alignment.CenterVertically)) {
            post.asset?.let { CupertinoIcon(if (it.kind == "project") CupertinoGlyph.RectangleStack else CupertinoGlyph.Sparkles, AureaDims.IconMd, AureaColors.LightAccentInk) }
            Text(post.body.ifBlank { post.asset?.name.orEmpty() }, style = LNote.copy(color = AureaColors.LightText, textDirection = TextDirection.Content),
                maxLines = if (post.asset == null) 5 else 3, overflow = TextOverflow.Ellipsis)
        }
    }
}

// -----------------------------------------------------------------------------
// Editar perfil
// -----------------------------------------------------------------------------

private class PickedBanner(val file: File, val animated: Boolean)

/** GIF vai como está (o servidor confere a duração); o resto vira JPEG de até 1600 px, sem EXIF. */
private fun prepareBanner(context: Context, uri: Uri): PickedBanner {
    val resolver = context.contentResolver
    val head = ByteArray(4)
    val gif = resolver.openInputStream(uri)?.use { java.io.DataInputStream(it).readFully(head); String(head, Charsets.US_ASCII) == "GIF8" }
        ?: throw CommunityFailure("invalid_image")
    val file = File.createTempFile("aurea-banner-", if (gif) ".gif" else ".jpg", context.cacheDir)
    try {
        if (gif) {
            resolver.openInputStream(uri)?.use { input -> file.outputStream().use { out ->
                val buffer = ByteArray(64 * 1024); var total = 0L
                while (true) {
                    val n = input.read(buffer); if (n < 0) break
                    total += n
                    if (total > CommunityGifLimit) throw CommunityFailure("file_too_large")
                    out.write(buffer, 0, n)
                }
            } } ?: throw CommunityFailure("invalid_image")
        } else writeJpeg(decodeCommunityImage(context, uri, 1600), file)
        return PickedBanner(file, gif)
    } catch (e: Throwable) { file.delete(); throw e }
}

private fun writeJpeg(bitmap: Bitmap, file: File) {
    try { if (!file.outputStream().use { bitmap.compress(Bitmap.CompressFormat.JPEG, 86, it) }) throw CommunityFailure("invalid_image") }
    finally { bitmap.recycle() }
}

@OptIn(ExperimentalMaterial3Api::class)
@Composable
internal fun ProfileEditor(profile: CommunityProfile, api: CommunityApi, profileMedia: Boolean, onDismiss: () -> Unit, onSaved: (CommunityProfile) -> Unit) {
    val scope = rememberCoroutineScope(); val context = LocalContext.current
    var username by remember { mutableStateOf(profile.username) }
    var name by remember { mutableStateOf(profile.name) }
    var bio by remember { mutableStateOf(profile.bio) }
    // O que vai no PUT: o id atual, nulo quando foi removido; o arquivo novo só sobe ao salvar.
    var avatar by remember { mutableStateOf(profile.avatar) }
    var banner by remember { mutableStateOf(profile.banner) }
    var photo by remember { mutableStateOf<File?>(null) }
    var art by remember { mutableStateOf<PickedBanner?>(null) }
    var sent by remember { mutableStateOf<PickedBanner?>(null) }
    var busy by remember { mutableStateOf(false) }
    var error by remember { mutableStateOf<String?>(null) }
    val temporary = remember { mutableListOf<File>() }
    DisposableEffect(Unit) { onDispose { temporary.forEach { it.delete() } } }
    fun fail(e: Throwable) {
        error = context.getString(when ((e as? CommunityFailure)?.code) {
            "username_taken" -> R.string.social_username_taken
            "invalid_profile" -> R.string.social_profile_hint
            "file_too_large", "invalid_image", "invalid_banner" -> R.string.profile_banner_error
            "rate_limited" -> R.string.app_community_limit
            else -> R.string.social_error
        })
    }
    fun work(action: suspend () -> Unit) { if (!busy) scope.launch {
        busy = true; error = null
        try { action() } catch (e: CancellationException) { throw e } catch (e: Exception) { fail(e) } catch (e: OutOfMemoryError) { fail(e) }
        finally { busy = false }
    } }
    val pickPhoto = rememberLauncherForActivityResult(ActivityResultContracts.PickVisualMedia()) { uri -> if (uri != null) work {
        photo = withContext(Dispatchers.IO) {
            val bitmap = try { decodeCommunityImage(context, uri, 512) } catch (_: Exception) { throw CommunityFailure("unreadable") }
            File.createTempFile("avatar-", ".jpg", context.cacheDir).also { temporary.add(it); writeJpeg(bitmap, it) }
        }
    } }
    val pickBanner = rememberLauncherForActivityResult(ActivityResultContracts.PickVisualMedia()) { uri -> if (uri != null) work {
        art = withContext(Dispatchers.IO) {
            try { prepareBanner(context, uri) } catch (e: CommunityFailure) { throw e } catch (_: Exception) { throw CommunityFailure("invalid_image") }
        }.also { temporary.add(it.file) }
    } }
    val images = PickVisualMediaRequest(ActivityResultContracts.PickVisualMedia.ImageOnly)
    ModalBottomSheet(onDismissRequest = { if (!busy) onDismiss() }, containerColor = AureaColors.LightBackground,
        sheetState = rememberModalBottomSheetState(skipPartiallyExpanded = true)) {
        Column(Modifier.fillMaxWidth().verticalScroll(rememberScrollState()).imePadding().padding(AureaDims.Gutter), verticalArrangement = Arrangement.spacedBy(AureaDims.S3)) {
            Text(stringResource(R.string.social_edit_profile), style = LTitle, modifier = Modifier.semantics { heading() })
            // A prévia: banner e foto como vão aparecer no perfil.
            Box(Modifier.fillMaxWidth().clearAndSetSemantics { }) {
                val saved = rememberBannerFile(banner, api)
                val moves = (art?.animated ?: (banner?.animated == true)) && bannerCanMove()
                if (profileMedia) BannerArtwork(art?.file ?: saved, moves, moves,
                    Modifier.fillMaxWidth().padding(bottom = AvatarSize / 2).aspectRatio(BannerRatio).clip(AureaShape.Md))
                Box(Modifier.align(Alignment.BottomStart).padding(start = AureaDims.S3).clip(CircleShape).background(AureaColors.LightBackground).padding(AvatarRing)) {
                    val picked by produceState<Bitmap?>(null, photo) { value = photo?.let { withContext(Dispatchers.IO) { BitmapFactory.decodeFile(it.path) } } }
                    picked?.let { Image(it.asImageBitmap(), null, Modifier.size(AvatarSize).clip(CircleShape), contentScale = ContentScale.Crop) }
                        ?: CommunityAvatar(profile.copy(avatar = avatar, name = name), api, AvatarSize.value.toInt())
                }
            }
            if (profileMedia) ProfileEditorActions(!busy, R.string.profile_change_banner, "social.banner.change", { pickBanner.launch(images) },
                R.string.profile_remove_banner, "social.banner.remove", if (art != null || banner != null) ({ art = null; banner = null }) else null)
            ProfileEditorActions(!busy, R.string.social_photo, "social.photo.change", { pickPhoto.launch(images) },
                R.string.profile_remove_photo, "social.photo.remove", if (photo != null || avatar != null) ({ photo = null; avatar = null }) else null)
            if (profileMedia) Text(stringResource(R.string.profile_banner_hint), style = LNote)
            OutlinedTextField(name, { name = it.clipCodePoints(NameLimit) }, singleLine = true, label = { Text(stringResource(R.string.social_name)) }, modifier = Modifier.fillMaxWidth().testTag("social.name"))
            OutlinedTextField(username, { username = it.take(24) }, singleLine = true, label = { Text(stringResource(R.string.social_username)) },
                supportingText = { Text(stringResource(R.string.social_profile_hint)) }, modifier = Modifier.fillMaxWidth().testTag("social.username"))
            val count = bio.codePointCount(0, bio.length)
            val countLabel = stringResource(R.string.profile_bio_count, count, BioLimit)
            OutlinedTextField(bio, { bio = it.clipCodePoints(BioLimit) }, label = { Text(stringResource(R.string.social_bio)) }, minLines = 3, maxLines = 6,
                supportingText = { Text(com.aurea.aurea.ui.i18n.ltr("$count/$BioLimit"), Modifier.semantics { contentDescription = countLabel }) },
                modifier = Modifier.fillMaxWidth().testTag("social.bio.field"))
            error?.let { Text(it, color = AureaColors.LightDanger, modifier = Modifier.testTag("social.edit.error").semantics { liveRegion = LiveRegionMode.Polite }) }
            Button(enabled = !busy && username.matches(Regex("[a-zA-Z0-9_]{3,24}")) && name.isNotBlank(),
                modifier = Modifier.fillMaxWidth().heightIn(min = 48.dp).testTag("social.save"), onClick = { work {
                    val value = withContext(Dispatchers.IO) {
                        // Um envio que deu certo não se repete se o salvar falhar (username em uso, por exemplo).
                        photo?.let { avatar = api.upload(it, "avatar").id; photo = null }
                        art?.takeIf { it !== sent }?.let { banner = CommunityBanner(api.uploadBanner(it.file), it.animated); sent = it }
                        val body = JSONObject().put("username", username).put("name", name).put("bio", bio).put("avatar", avatar ?: JSONObject.NULL)
                        if (profileMedia && banner?.asset?.id != profile.banner?.asset?.id) body.put("banner", banner?.asset?.id ?: JSONObject.NULL)
                        api.request("/me", "PUT", body)
                    }
                    onSaved(value.getJSONObject("profile").profile())
                } }) { if (busy) CircularProgressIndicator(Modifier.size(20.dp)) else Text(stringResource(R.string.social_save)) }
        }
    }
}

@Composable
private fun ProfileEditorActions(enabled: Boolean, change: Int, changeTag: String, onChange: () -> Unit, remove: Int, removeTag: String, onRemove: (() -> Unit)?) {
    Row(Modifier.fillMaxWidth(), horizontalArrangement = Arrangement.spacedBy(AureaDims.S2), verticalAlignment = Alignment.CenterVertically) {
        OutlinedButton(enabled = enabled, onClick = onChange, modifier = Modifier.weight(1f).heightIn(min = 48.dp).testTag(changeTag)) {
            Text(stringResource(change), textAlign = TextAlign.Center) }
        if (onRemove != null) TextButton(enabled = enabled, onClick = onRemove, modifier = Modifier.weight(1f).heightIn(min = 48.dp).testTag(removeTag)) {
            Text(stringResource(remove), textAlign = TextAlign.Center, color = AureaColors.LightDanger) }
    }
}
