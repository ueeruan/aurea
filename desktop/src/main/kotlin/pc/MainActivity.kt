package com.aurea.aurea

import android.content.Context
import android.content.Intent
import android.net.Uri
import androidx.activity.ComponentActivity
import androidx.activity.compose.BackHandler
import androidx.compose.foundation.background
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.ColumnScope
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.widthIn
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.ui.draw.clip
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.text.style.TextAlign
import androidx.compose.ui.unit.Dp
import com.aurea.aurea.home.PcButton
import com.aurea.aurea.home.PcText
import com.aurea.aurea.ui.theme.AureaColors
import com.aurea.aurea.ui.theme.AureaType
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.rememberScrollState
import androidx.compose.foundation.verticalScroll
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableIntStateOf
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.setValue
import androidx.compose.runtime.snapshotFlow
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.res.stringResource
import androidx.compose.ui.unit.dp
import androidx.lifecycle.ViewModel
import androidx.lifecycle.ViewModelProvider
import androidx.lifecycle.ViewModelStore
import androidx.lifecycle.ViewModelStoreOwner
import androidx.lifecycle.viewmodel.CreationExtras
import com.aurea.aurea.conta.ContaEstado
import com.aurea.aurea.conta.ContaViewModel
import com.aurea.aurea.diagnostics.CrashReporter
import com.aurea.aurea.state.EditorStore
import com.aurea.aurea.ui.AureaApp
import com.aurea.aurea.ui.i18n.AppLanguage
import com.aurea.aurea.ui.i18n.KeepAppLanguage
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.flow.first
import kotlinx.coroutines.launch
import kotlinx.coroutines.withContext
import kotlin.reflect.KClass

/**
 * A "Activity" do Aurea PC: a mesma abertura da MainActivity do Android
 * (idioma → privacidade/termos → criador → app), sem anúncios e sem as rotas
 * de depuração do emulador. O [EditorStore] e a conta vivem enquanto a janela.
 */
class MainActivity : ComponentActivity(), ViewModelStoreOwner, androidx.lifecycle.HasDefaultViewModelProviderFactory {

    override val viewModelStore = ViewModelStore()

    /** `viewModel()` do Compose cria os ViewModels do app com o Application, como no Android. */
    override val defaultViewModelProviderFactory: ViewModelProvider.Factory = object : ViewModelProvider.Factory {
        override fun <T : ViewModel> create(modelClass: KClass<T>, extras: CreationExtras): T {
            val cls = modelClass.java
            val ctor = cls.constructors.firstOrNull { it.parameterTypes.size == 1 && it.parameterTypes[0].isAssignableFrom(android.app.Application::class.java) }
            @Suppress("UNCHECKED_CAST")
            return (ctor?.newInstance(com.aurea.pc.PcApp.application) ?: cls.getDeclaredConstructor().newInstance()) as T
        }
    }

    private val provider by lazy { ViewModelProvider.create(viewModelStore, defaultViewModelProviderFactory) }
    val store: EditorStore by lazy { provider[EditorStore::class] }
    val conta: ContaViewModel by lazy { provider[ContaViewModel::class] }

    override val applicationContext: Context get() = com.aurea.pc.PcApp.context

    /** O equivalente do onCreate: serviços opcionais e o motor. */
    fun create() {
        // O EditorStore copia as fontes embarcadas para o cache com renameTo, que
        // no Windows não substitui um arquivo existente: as cópias da sessão
        // anterior saem antes (no Android o rename já substitui).
        for (f in listOf("Roboto-Regular.ttf", "NotoNaskhArabic-Regular.ttf", "NotoSansJP-Regular.otf", "NotoSansKR-Hangul.otf", "Montserrat-SemiBold.ttf", "Montserrat-Bold.ttf",
                       "GreatVibes-Regular.ttf", "BarlowSemiCondensed-Regular.ttf", "Nunito-SemiBold.ttf", "Anton-Regular.ttf", "Cinzel-Regular.ttf", "LibreCaslonText-Italic.ttf"))
            java.io.File(java.io.File(cacheDir, "motor"), f).delete()
        CrashReporter.instalar(this)
        opcional("tema") { com.aurea.aurea.home.HomeViewModel.loadTheme(this) }
        opcional("config") { com.aurea.aurea.config.AppConfigStore.init(this) }
        opcional("hyper") { com.aurea.aurea.hyper.HyperEntitlements.init(this) }
        // Premium pela conta Aurea (pedido do dono, 07/12/2026): compra no celular, entra aqui e libera.
        opcional("config") { com.aurea.aurea.config.AppConfigStore.refresh(force = true) }
        com.aurea.pc.PcEngine.bind(store.engineForStress)
        com.aurea.aurea.ui.platform.PlatformFeatures.missingMedia = {
            runCatching { store.layers.any { store.layerPanelBits(it.id) and com.aurea.aurea.editor.LayerPanelBits.MISSING_MEDIA != 0 } }.getOrDefault(false)
        }
        conta.entrando = true
        opcional("conta") { conta.aoAbrir() }
        com.aurea.pc.PcApp.scope.launch {
            kotlinx.coroutines.delay(3000)
            withContext(Dispatchers.IO) { runCatching { CrashReporter.coletar(applicationContext) } }
            snapshotFlow { conta.estado }.collect { estado ->
                if (estado is ContaEstado.Dentro) {
                    withContext(Dispatchers.IO) { runCatching { CrashReporter.enviar(applicationContext, conta.sessao()) } }
                }
            }
        }
        store.syncDefaultNames()
        // "Abrir com" um projeto (argumento da linha de comando).
        com.aurea.pc.PcApp.launchIntent.data?.let { uri -> importProject(uri) }
    }

    fun importProject(uri: Uri) {
        com.aurea.pc.PcApp.scope.launch {
            snapshotFlow { store.engineReady }.first { it }
            store.importProjectFile(uri)
        }
    }

    fun onStart() {
        opcional("conta") { conta.revalidarSeVencido() }
        opcional("config") { com.aurea.aurea.config.AppConfigStore.refresh() }
        opcional("hyper") { com.aurea.aurea.hyper.HyperEntitlements.recheck() }
        store.onEnterForeground()
        // AureaMCP: no PC o app aberto atende o agente sempre, mesmo minimizado.
        com.aurea.aurea.mcp.McpAgentHub.markForeground(true)
    }

    /** Minimizar ou perder o foco não suspende nada no PC; só grava. */
    fun onLeaving() = store.onLeaving()

    fun onStop() {
        com.aurea.aurea.mcp.McpAgentHub.markForeground(false)
        store.onLeaving()
        store.onEnterBackground()
    }

    fun destroy() {
        com.aurea.pc.PcEngine.handle = 0L
        viewModelStore.clear()
    }

    @Composable
    fun Content() {
        KeepAppLanguage { LanguageWelcome { CreatorWelcome { AureaApp(store, if (CONTA_OBRIGATORIA && !BuildConfig.PC_TEST) conta else null) } } }
    }

    private inline fun opcional(nome: String, bloco: () -> Unit) {
        try { bloco() } catch (e: Exception) { android.util.Log.w("AureaStart", "serviço opcional falhou ($nome)", e) }
    }
}

@Composable
private fun MainActivity.LanguageWelcome(content: @Composable () -> Unit) {
    if (!AppLanguage.needsChoice(this)) { content(); return }
    PcWelcome(460.dp) {
        PcText("Choose your language · Escolha seu idioma", 14f, AureaColors.Muted, modifier = Modifier.padding(bottom = 20.dp))
        val pick = { language: AppLanguage -> AppLanguage.select(this@LanguageWelcome, language); recreate() }
        PcButton(stringResource(R.string.settings_language_system), Modifier.fillMaxWidth(), primary = true, height = 44.dp) { pick(AppLanguage.SYSTEM) }
        AppLanguage.entries.filter { it != AppLanguage.SYSTEM }.chunked(2).forEach { pair ->
            Row(Modifier.fillMaxWidth().padding(top = 8.dp), horizontalArrangement = Arrangement.spacedBy(8.dp)) {
                pair.forEach { PcButton(it.display, Modifier.weight(1f), height = 44.dp) { pick(it) } }
            }
        }
    }
}

/** As telas de antes do app (idioma, termos, criador): uma coluna no meio da janela, com a marca. */
@Composable
private fun PcWelcome(width: Dp, content: @Composable ColumnScope.() -> Unit) = com.aurea.aurea.ui.theme.AureaTheme {
    Box(Modifier.fillMaxSize().background(AureaColors.Background), contentAlignment = Alignment.Center) {
        Column(Modifier.widthIn(max = width).padding(24.dp), horizontalAlignment = Alignment.CenterHorizontally) {
            com.aurea.aurea.home.AureaLogo(64.dp)
            Text("aurea", style = AureaType.HeadlineLarge, modifier = Modifier.padding(top = 10.dp, bottom = 6.dp))
            content()
        }
    }
}

/** A conta Aurea é obrigatória, como no celular (pedido do dono, 07/12/2026). */
private const val CONTA_OBRIGATORIA = true

/** Versão do texto de privacidade/termos aceito (o mesmo número do Android). */
private const val CONSENT_VERSION = 2181

@Composable
private fun MainActivity.CreatorWelcome(content: @Composable () -> Unit) {
    val prefs = remember { getSharedPreferences("creator_welcome", Context.MODE_PRIVATE) }
    var consent by remember { mutableIntStateOf(prefs.getInt("consent_version", 0)) }
    var opened by remember { mutableIntStateOf(prefs.getInt("opened", 0)) }
    if (consent < CONSENT_VERSION) {
        PcWelcome(720.dp) {
            Column(Modifier.padding(top = 14.dp).weight(1f, fill = false).clip(RoundedCornerShape(14.dp)).background(AureaColors.EditorRowPill)
                .verticalScroll(rememberScrollState()).padding(24.dp)) {
                val block = @Composable { title: Int?, bodies: List<Int> ->
                    if (title != null) PcText(stringResource(title), 17f, weight = FontWeight.SemiBold, modifier = Modifier.padding(bottom = 8.dp), maxLines = 3)
                    bodies.forEach { PcText(stringResource(it), 13.5f, AureaColors.Muted, modifier = Modifier.padding(bottom = 18.dp), maxLines = Int.MAX_VALUE) }
                }
                block(R.string.privacy_title, listOf(R.string.privacy_body))
                block(R.string.consent_title, listOf(R.string.consent_body, R.string.terms_liability))
            }
            PcButton(stringResource(R.string.consent_accept), Modifier.padding(top = 18.dp).fillMaxWidth(), primary = true, height = 46.dp) {
                prefs.edit().putInt("consent_version", CONSENT_VERSION).apply()
                consent = CONSENT_VERSION
            }
        }
        return
    }
    // Igual ao APK de sideload: os perfis do criador antes da primeira abertura.
    if (opened == 3) { content(); return }
    PcWelcome(460.dp) {
        PcText(stringResource(R.string.social_title), 18f, weight = FontWeight.SemiBold, modifier = Modifier.padding(top = 8.dp))
        Text(stringResource(R.string.social_body), style = AureaType.of(13.5f, color = AureaColors.Muted), textAlign = TextAlign.Center, modifier = Modifier.padding(top = 8.dp, bottom = 12.dp))
        listOf("TikTok @ruanzitwo" to "https://www.tiktok.com/@ruanzitwo", "Instagram @ofruanzitwo" to "https://www.instagram.com/ofruanzitwo/").forEachIndexed { i, profile ->
            val bit = 1 shl i
            PcButton(profile.first, Modifier.padding(top = 8.dp).fillMaxWidth(), primary = true, enabled = opened and bit == 0, height = 46.dp) {
                // Sem navegador padrão o link não abre: a pessoa não pode ficar presa aqui.
                runCatching { startActivity(Intent(Intent.ACTION_VIEW, Uri.parse(profile.second))) }
                opened = opened or bit
                prefs.edit().putInt("opened", opened).apply()
            }
        }
    }
}
