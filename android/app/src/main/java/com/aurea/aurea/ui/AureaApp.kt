package com.aurea.aurea.ui

import androidx.compose.ui.unit.LayoutDirection
import androidx.compose.ui.platform.LocalLayoutDirection
import android.net.Uri
import androidx.activity.compose.rememberLauncherForActivityResult
import androidx.activity.result.contract.ActivityResultContracts
import androidx.compose.animation.AnimatedContent
import androidx.compose.animation.fadeOut
import androidx.compose.animation.fadeIn
import androidx.compose.animation.core.tween
import androidx.compose.animation.slideInHorizontally
import androidx.compose.animation.slideOutHorizontally
import androidx.compose.animation.togetherWith
import androidx.compose.foundation.background
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.navigationBarsPadding
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.statusBarsPadding
import androidx.compose.foundation.layout.width
import androidx.compose.ui.platform.testTag
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.clip
import androidx.compose.ui.res.stringResource
import androidx.compose.ui.unit.dp
import com.aurea.aurea.R
import com.aurea.aurea.config.AppConfigStore
import com.aurea.aurea.config.BetaMigrationBanner
import com.aurea.aurea.config.BetaMigrationPhase
import com.aurea.aurea.config.ForcedUpdateScreen
import com.aurea.aurea.config.UpdateGateScreen
import com.aurea.aurea.config.rememberBetaMigrationStatus
import com.aurea.aurea.config.rememberProjectBackupAction
import com.aurea.aurea.ui.theme.AureaType
import com.aurea.aurea.editor.EditorScreen
import com.aurea.aurea.home.HomeScreen
import com.aurea.aurea.ui.platform.PlatformFeatures
import com.aurea.aurea.hyper.HyperScreen
import com.aurea.aurea.state.EditorStore
import com.aurea.aurea.state.Screen
import com.aurea.aurea.ui.ds.AureaAlert
import com.aurea.aurea.ui.theme.AureaColors
import com.aurea.aurea.ui.theme.AureaTheme

/**
 * Raiz da UI. Duas telas (Home e Editor), trocadas com a transição de página
 * do app antigo (a nova entra da direita, a de baixo recua um terço, 500 ms).
 */
@Composable
fun AureaApp(store: EditorStore, conta: com.aurea.aurea.conta.ContaViewModel? = null) {
    AureaTheme {
        val config = AppConfigStore.config
        val migrationSession = AppConfigStore.betaMigrationSession
        val migration = rememberBetaMigrationStatus(migrationSession, config?.betaMigration)
        // The picker remains registered when the editing window ends during document selection.
        val backup = if (migrationSession != null) rememberProjectBackupAction(store) else null
        if (migration != null && migrationSession != null && backup != null && migration.phase != BetaMigrationPhase.Active) {
            LaunchedEffect(migration.phase) {
                if (migration.phase == BetaMigrationPhase.Expired && !migrationSession.expired) {
                    migrationSession.finish()
                    store.pause()
                    // The store stays alive so its autosave and any backup can finish.
                }
            }
            val startFailure = stringResource(R.string.beta_migration_start_failed)
            UpdateGateScreen(config, store, backup, migration.phase, onStartMigration = {
                if (!migrationSession.begin(AppConfigStore.config?.betaMigration) && migrationSession.start == null) {
                    store.showToast(startFailure)
                }
            })
            return@AureaTheme
        }

        // 0.3.2: versão abaixo da mínima da config remota assinada = só a tela de atualizar.
        val forced = config?.takeIf { !AppConfigStore.betaMigrationBuild && AppConfigStore.updateRequired }
        if (forced != null) {
            ForcedUpdateScreen(forced, store)
            return@AureaTheme
        }
        Column(Modifier.fillMaxSize().then(if (migration != null) Modifier.statusBarsPadding() else Modifier)) {
        if (migration != null && backup != null) BetaMigrationBanner(migration, store, backup)
        Box(Modifier.fillMaxSize().background(AureaColors.Background)) {
            // A página nova entra pelo lado do fim da leitura: direita em LTR,
            // esquerda em árabe (slideInHorizontally usa x absoluto).
            val sign = if (LocalLayoutDirection.current == LayoutDirection.Rtl) -1 else 1
            // 0.4.1: conta obrigatória de novo (como até a 0.1.4) — sem sessão guardada, o app
            // inteiro é a tela de conta.
            if (!AppConfigStore.betaMigrationBuild && conta != null && !conta.logado) com.aurea.aurea.conta.ContaScreen(conta) else AnimatedContent(
                targetState = store.screen,
                transitionSpec = {
                    if (PlatformFeatures.homeScreen != null) {
                        fadeIn(tween(90)) togetherWith fadeOut(tween(90))
                    } else if (targetState == Screen.Editor) {
                        slideInHorizontally(tween(500)) { it * sign } togetherWith slideOutHorizontally(tween(500)) { -it / 3 * sign }
                    } else {
                        slideInHorizontally(tween(500)) { -it / 3 * sign } togetherWith slideOutHorizontally(tween(500)) { it * sign }
                    }
                },
                label = "tela",
            ) { screen ->
                when (screen) {
                    Screen.Home -> PlatformFeatures.homeScreen?.invoke(store) ?: HomeScreen(store)
                    Screen.Editor -> EditorScreen(store)
                    Screen.Hyper -> HyperScreen(store)
                }
            }
            store.toast?.let { msg ->
                Box(
                    Modifier
                        .align(Alignment.BottomCenter)
                        .navigationBarsPadding()
                        .padding(bottom = 96.dp, start = 24.dp, end = 24.dp)
                        .clip(RoundedCornerShape(12.dp))
                        .background(AureaColors.SurfaceHigh)
                        .padding(horizontal = 16.dp, vertical = if (store.toastAction != null) 2.dp else 10.dp),
                ) {
                    val action = store.toastAction
                    if (action == null) {
                        Text(msg, style = AureaType.Body)
                    } else {
                        // Aviso com ação ("Efeito apagado · Desfazer"): o botão é um toque só.
                        androidx.compose.foundation.layout.Row(verticalAlignment = Alignment.CenterVertically) {
                            Text(msg, style = AureaType.Body)
                            androidx.compose.foundation.layout.Spacer(Modifier.width(12.dp))
                            androidx.compose.material3.TextButton(
                                onClick = store::runToastAction,
                                modifier = Modifier.testTag("toast.action"),
                            ) { Text(action.label, style = AureaType.Body, color = AureaColors.Accent) }
                        }
                    }
                }
            }
            // "Importar texturas": o modelo procura arquivos que não vieram junto.
            // O seletor fica fora do diálogo: o diálogo fecha antes do retorno.
            val pickTextures = rememberLauncherForActivityResult(ActivityResultContracts.OpenMultipleDocuments()) { uris: List<Uri> ->
                if (uris.isNotEmpty()) store.importModelTextures(uris)
            }
            store.missingModelTextures?.let { req ->
                AureaAlert(
                    title = stringResource(R.string.model_textures_title),
                    message = stringResource(R.string.model_textures_message, req.names.take(8).joinToString("\n") + if (req.names.size > 8) "\n…" else ""),
                    confirmLabel = stringResource(R.string.model_textures_choose),
                    onConfirm = { pickTextures.launch(arrayOf("image/*", "model/mtl", "text/plain", "application/octet-stream", "*/*")) },
                    onDismiss = { store.dismissModelTextures() },
                )
            }
            // "Otimizar modelo": o modelo pesado demais para o aparelho como está.
            store.modelOptimize?.let { req -> ModelOptimizeDialog(store, req) }
            // 1.1.5 "Desfazer pré-composição": o grupo tem efeitos — levar para uma camada de ajuste?
            store.ungroupEffectsConfirm?.let { groups ->
                AureaAlert(
                    title = stringResource(R.string.ungroup_fx_title),
                    message = stringResource(R.string.ungroup_fx_message),
                    confirmLabel = stringResource(R.string.ungroup_fx_confirm),
                    onConfirm = {
                        store.ungroupEffectsConfirm = null
                        store.ungroupPrecomps(groups, effectsToAdjustment = true)
                    },
                    onDismiss = { store.ungroupEffectsConfirm = null },
                )
            }
            // 1.1.5: presets por QR — mostrar o QR, ler um QR/link e o link aurea://preset/<id>.
            com.aurea.aurea.presets.PresetQrHost(store)
            // AureaMCP: conexão com os agentes de IA e as confirmações que eles pedem (Home e editor).
            com.aurea.aurea.mcp.AureaMcpRoot(store)
            // O link aurea://mcp/pair?code=… (página de autorização do Claude.ai/ChatGPT) abre o AureaMCP com o código.
            com.aurea.aurea.mcp.AureaMcpDeepLinkHost(store)
            // 0.3.0: o que a sondagem da sequência de imagens achou, antes de entrar na timeline.
            store.sequenceDraft?.let { draft -> com.aurea.aurea.editor.ImageSequenceSheet(store, draft) }
            // O seletor do After Effects fica aqui, fora das folhas: os
            // menus (projeto, camada, Edição) fecham na hora e o retorno ainda importa.
            val pickAe = rememberLauncherForActivityResult(ActivityResultContracts.OpenDocument()) { uri: Uri? ->
                store.finishAePick(uri)
            }
            androidx.compose.runtime.LaunchedEffect(store.aePickRequested) {
                if (store.aePickRequested) {
                    store.consumeAePickRequest()
                    pickAe.launch(arrayOf("*/*"))
                }
            }
            // 0.3.0: o relatório da importação do After Effects (o que entrou e o que ficou de fora).
            store.aeImportResult?.let { result -> com.aurea.aurea.editor.AeImportSheet(store, result) }
            // F11: "Agrupar em uma pasta?" depois de importar variantes da mesma família.
            com.aurea.aurea.editor.FontGroupOfferHost(store)
            store.errorMessage?.let { msg ->
                AureaAlert(
                    title = "Aurea",
                    message = msg,
                    confirmLabel = stringResource(R.string.common_ok),
                    showCancel = false,
                    onConfirm = {},
                    onDismiss = { store.dismissError() },
                )
            }
        }
        }
    }
}
