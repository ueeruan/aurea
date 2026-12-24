package com.aurea.aurea.home

import androidx.compose.animation.core.LinearEasing
import androidx.compose.animation.core.RepeatMode
import androidx.compose.animation.core.animateFloat
import androidx.compose.animation.core.infiniteRepeatable
import androidx.compose.animation.core.rememberInfiniteTransition
import androidx.compose.animation.core.tween
import androidx.compose.foundation.Image
import androidx.compose.foundation.background
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.Spacer
import androidx.compose.foundation.layout.aspectRatio
import androidx.compose.foundation.layout.fillMaxHeight
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.height
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.size
import androidx.compose.foundation.layout.width
import androidx.compose.foundation.pager.HorizontalPager
import androidx.compose.foundation.pager.rememberPagerState
import androidx.compose.foundation.shape.CircleShape
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.produceState
import androidx.compose.runtime.remember
import androidx.compose.runtime.rememberCoroutineScope
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.clip
import androidx.compose.ui.graphics.Brush
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.graphics.asImageBitmap
import androidx.compose.ui.graphics.graphicsLayer
import androidx.compose.ui.layout.ContentScale
import androidx.compose.ui.platform.testTag
import androidx.compose.ui.res.stringResource
import androidx.compose.ui.semantics.Role
import androidx.compose.ui.semantics.contentDescription
import androidx.compose.ui.semantics.heading
import androidx.compose.ui.semantics.role
import androidx.compose.ui.semantics.semantics
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.text.style.TextOverflow
import androidx.compose.ui.unit.dp
import androidx.lifecycle.repeatOnLifecycle
import com.aurea.aurea.R
import com.aurea.aurea.community.CommunityApi
import com.aurea.aurea.community.CommunityPost
import com.aurea.aurea.community.post
import com.aurea.aurea.community.rememberPostPreview
import com.aurea.aurea.effects.rememberReduceMotion
import com.aurea.aurea.ui.theme.AureaColors
import com.aurea.aurea.ui.theme.AureaType
import com.aurea.aurea.ui.theme.CupertinoGlyph
import com.aurea.aurea.ui.theme.CupertinoIcon
import com.aurea.aurea.ui.theme.tocavel
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.delay
import kotlinx.coroutines.launch
import kotlinx.coroutines.withContext
import kotlin.math.PI
import kotlin.math.sin

// =============================================================================
// 1.2.0 Home nova (rascunho do dono): no topo um destaque que passa sozinho —
// 1) a animação de boas-vindas, 2) os melhores do mês da comunidade (os posts
// mais populares dos últimos 30 dias) — com os pontinhos e a seta de avançar.
// Embaixo, os projetos. Par do iOS: HomeHero em HomeView.swift.
// =============================================================================

private const val HeroPages = 2
private const val WelcomeVideo = "home/boasvindas.mp4"
/** 1.2.0: os melhores do mês (os criadores em destaque), feito no AureaOS. */
private const val BestVideo = "home/melhores.mp4"
internal const val BestLoopMs = 12500L   // a duração do vídeo (12,5 s)
private const val DiscordUrl = "https://discord.gg/Q5Ax2W6nfK"
private const val HeroAutoMs = 7000L
private const val MonthMs = 30L * 24 * 60 * 60 * 1000

@Composable
internal fun HomeHero(
    communityToken: String,
    onCommunity: () -> Unit,
    onWhatsNew: () -> Unit,
    modifier: Modifier = Modifier,
) {
    val pager = rememberPagerState { HeroPages }
    val heroContext = androidx.compose.ui.platform.LocalContext.current
    val bestVideo = remember { assetExists(heroContext, BestVideo) }
    val scope = rememberCoroutineScope()
    val reduceMotion = rememberReduceMotion()
    // Passa sozinho; parado com "reduzir movimento" ou enquanto o dedo arrasta.
    val lifecycle = androidx.lifecycle.compose.LocalLifecycleOwner.current.lifecycle
    LaunchedEffect(pager, reduceMotion, lifecycle) {
        if (reduceMotion) return@LaunchedEffect
        // Fora da tela não passa (o laço seguia acordando a CPU com o app em segundo plano).
        lifecycle.repeatOnLifecycle(androidx.lifecycle.Lifecycle.State.STARTED) { while (true) {
            // A boas-vindas fica um ciclo inteiro da animação (15 s); os melhores do mês, 7 s.
            delay(if (pager.currentPage == 0) WelcomeLoopMs.toLong() else if (bestVideo) BestLoopMs else HeroAutoMs)
            if (!pager.isScrollInProgress) pager.animateScrollToPage((pager.currentPage + 1) % HeroPages)
        } }
    }
    val shape = RoundedCornerShape(22.dp)
    val pageLabel = stringResource(R.string.home_hero_page, pager.currentPage + 1, HeroPages)
    Box(
        modifier.fillMaxWidth().height(196.dp).clip(shape).testTag("home.hero")
            .semantics { contentDescription = pageLabel },
    ) {
        HorizontalPager(pager, Modifier.fillMaxSize()) { page ->
            when (page) {
                0 -> WelcomePage(reduceMotion, onWhatsNew)
                else -> if (bestVideo) BestVideoPage(reduceMotion) else BestOfMonth(communityToken, onCommunity)
            }
        }
        // A seta de avançar (no alto, à direita) e os pontinhos (embaixo, à direita).
        val nextLabel = stringResource(R.string.home_hero_next)
        Box(
            Modifier.align(Alignment.TopEnd).padding(10.dp).size(36.dp).clip(CircleShape)
                .background(Color.Black.copy(alpha = 0.28f)).testTag("home.hero.next")
                .semantics { role = Role.Button; contentDescription = nextLabel }
                .tocavel { scope.launch { pager.animateScrollToPage((pager.currentPage + 1) % HeroPages) } },
            contentAlignment = Alignment.Center,
        ) { CupertinoIcon(CupertinoGlyph.ChevronRight, 16.dp, Color.White) }
        // Embaixo, no centro: o canto direito é do botão do Discord nos melhores do mês.
        Row(Modifier.align(Alignment.BottomCenter).padding(bottom = 14.dp), horizontalArrangement = Arrangement.spacedBy(6.dp)) {
            repeat(HeroPages) { i ->
                val on = pager.currentPage == i
                Box(Modifier.size(width = if (on) 18.dp else 7.dp, height = 7.dp).clip(CircleShape)
                    .background(Color.White.copy(alpha = if (on) 0.95f else 0.45f)))
            }
        }
    }
}

/** Página 1: a animação de boas-vindas (WelcomeMotion.kt) com o título e "Novidades" embaixo, à esquerda. */
@Composable
private fun WelcomePage(reduceMotion: Boolean, onWhatsNew: () -> Unit) {
    val context = androidx.compose.ui.platform.LocalContext.current
    // A animação feita no AureaOS (assets/home/boasvindas.mp4); sem ela, a desenhada no app.
    val video = remember { assetExists(context, WelcomeVideo) }
    Box(Modifier.fillMaxSize()) {
        if (video && !reduceMotion) LoopingAssetVideo(WelcomeVideo, Modifier.fillMaxSize()) else WelcomeMotion(reduceMotion)
        // O vídeo começa e termina no fundo claro: sombra suave embaixo para o título branco ler sempre.
        if (video && !reduceMotion) Box(Modifier.fillMaxSize().background(Brush.verticalGradient(
            0.45f to Color.Transparent, 1f to Color.Black.copy(alpha = 0.45f))))
        Column(Modifier.align(Alignment.BottomStart).padding(start = 16.dp, end = 90.dp, bottom = 12.dp)) {
            Text(stringResource(R.string.home_hero_welcome), Modifier.semantics { heading() },
                style = AureaType.of(18f, FontWeight.Bold, color = Color.White), maxLines = 1, overflow = TextOverflow.Ellipsis)
            Spacer(Modifier.height(6.dp))
            Row(
                Modifier.clip(RoundedCornerShape(50)).background(Color.Black.copy(alpha = 0.22f))
                    .testTag("home.releaseNotes").tocavel(onClick = onWhatsNew).padding(horizontal = 12.dp, vertical = 6.dp),
                verticalAlignment = Alignment.CenterVertically,
                horizontalArrangement = Arrangement.spacedBy(6.dp),
            ) {
                CupertinoIcon(CupertinoGlyph.Sparkles, 12.dp, Color.White)
                Text(stringResource(R.string.home_hero_news), style = AureaType.of(12f, FontWeight.SemiBold, color = Color.White))
            }
        }
    }
}

/** Página 2 (com o vídeo do AureaOS): os criadores em destaque e o botão do Discord do app no canto inferior direito. */
@Composable
private fun BestVideoPage(reduceMotion: Boolean) {
    val uriHandler = androidx.compose.ui.platform.LocalUriHandler.current
    val label = stringResource(R.string.home_hero_discord)
    val hint = stringResource(R.string.home_hero_discord_hint)
    Box(Modifier.fillMaxSize().background(Color(0xFF14121C))) {
        if (!reduceMotion) LoopingAssetVideo(BestVideo, Modifier.fillMaxSize())
        Row(
            Modifier.align(Alignment.BottomEnd).padding(end = 12.dp, bottom = 10.dp).clip(RoundedCornerShape(50))
                .background(Color(0xFF5865F2)).testTag("home.hero.discord")
                .semantics { role = Role.Button; contentDescription = "$label. $hint" }
                .tocavel { runCatching { uriHandler.openUri(DiscordUrl) } }
                .padding(horizontal = 12.dp, vertical = 7.dp),
            verticalAlignment = Alignment.CenterVertically,
            horizontalArrangement = Arrangement.spacedBy(6.dp),
        ) {
            CupertinoIcon(CupertinoGlyph.CaptionsBubble, 13.dp, Color.White)
            Text(label, style = AureaType.of(12f, FontWeight.SemiBold, color = Color.White))
        }
    }
}

/** Página 2: os posts mais populares da comunidade nos últimos 30 dias (a ordenação "popular" do servidor). */
@Composable
private fun BestOfMonth(token: String, onCommunity: () -> Unit) {
    val api = remember(token) { if (token.isBlank()) null else CommunityApi(token) }
    val best by produceState<List<CommunityPost>?>(null, api) {
        value = if (api == null) emptyList() else runCatching {
            withContext(Dispatchers.IO) {
                val r = api.request("/posts?following=0&compact=1&sort=popular")
                val list = r.optJSONArray("items") ?: return@withContext emptyList()
                val since = System.currentTimeMillis() - MonthMs
                (0 until list.length()).mapNotNull { list.optJSONObject(it)?.let { o -> runCatching { o.post() }.getOrNull() } }
                    .filter { it.createdAt >= since && (it.media ?: it.asset) != null }
                    .sortedByDescending { it.likes }
                    .take(4)
            }
        }.getOrDefault(emptyList())
    }
    Box(
        Modifier.fillMaxSize().background(Brush.linearGradient(listOf(Color(0xFF1C1C24), Color(0xFF2A1630))))
            .testTag("home.hero.best").tocavel(shrink = 1f, onClick = onCommunity),
    ) {
        Column(Modifier.fillMaxSize().padding(start = 16.dp, top = 14.dp, end = 56.dp, bottom = 12.dp)) {
            Text(stringResource(R.string.home_hero_best), Modifier.semantics { heading() },
                style = AureaType.of(20f, FontWeight.Bold, color = Color.White))
            Text(stringResource(R.string.home_hero_best_sub), style = AureaType.of(12f, color = Color.White.copy(alpha = 0.7f)), maxLines = 1,
                overflow = TextOverflow.Ellipsis)
            Spacer(Modifier.height(10.dp))
            val posts = best
            if (posts != null && posts.isNotEmpty() && api != null) {
                Row(Modifier.fillMaxWidth().weight(1f), horizontalArrangement = Arrangement.spacedBy(8.dp)) {
                    posts.forEach { post -> BestTile(post, api, Modifier.weight(1f).fillMaxHeight()) }
                    repeat(4 - posts.size) { Spacer(Modifier.weight(1f)) }
                }
            } else if (posts != null) {
                Spacer(Modifier.weight(1f))
                Text(stringResource(R.string.home_hero_best_empty), style = AureaType.of(13f, color = Color.White.copy(alpha = 0.85f)))
                Spacer(Modifier.height(8.dp))
                Text(stringResource(R.string.home_hero_best_open), style = AureaType.of(13f, FontWeight.SemiBold, color = AureaColors.Accent))
                Spacer(Modifier.weight(1f))
            }
        }
    }
}

@Composable
private fun BestTile(post: CommunityPost, api: CommunityApi, modifier: Modifier) {
    val asset = post.media ?: post.asset ?: return
    val preview by rememberPostPreview(asset, api, 360)
    Box(modifier.clip(RoundedCornerShape(12.dp)).background(AureaColors.HomeThumb)) {
        preview?.let { Image(it.asImageBitmap(), null, Modifier.fillMaxSize(), contentScale = ContentScale.Crop) }
        Row(
            Modifier.align(Alignment.BottomStart).padding(6.dp).clip(RoundedCornerShape(50))
                .background(Color.Black.copy(alpha = 0.45f)).padding(horizontal = 6.dp, vertical = 2.dp),
            verticalAlignment = Alignment.CenterVertically,
            horizontalArrangement = Arrangement.spacedBy(3.dp),
        ) {
            CupertinoIcon(CupertinoGlyph.HeartFill, 10.dp, Color.White)
            Text(post.likes.toString(), style = AureaType.of(10f, FontWeight.SemiBold, color = Color.White))
        }
    }
}
