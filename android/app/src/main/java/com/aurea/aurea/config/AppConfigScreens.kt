package com.aurea.aurea.config

import android.content.Intent
import android.net.Uri
import androidx.activity.compose.rememberLauncherForActivityResult
import androidx.activity.result.contract.ActivityResultContracts
import androidx.compose.foundation.background
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.PaddingValues
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.Spacer
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.height
import androidx.compose.foundation.layout.heightIn
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.safeDrawingPadding
import androidx.compose.foundation.layout.size
import androidx.compose.foundation.layout.width
import androidx.compose.foundation.rememberScrollState
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.foundation.verticalScroll
import androidx.compose.material3.Text
import androidx.compose.material3.TextButton
import androidx.compose.runtime.Composable
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.clip
import androidx.compose.ui.platform.LocalConfiguration
import androidx.compose.ui.platform.LocalContext
import androidx.compose.ui.platform.testTag
import androidx.compose.ui.res.stringResource
import androidx.compose.ui.semantics.Role
import androidx.compose.ui.semantics.contentDescription
import androidx.compose.ui.semantics.heading
import androidx.compose.ui.semantics.role
import androidx.compose.ui.semantics.semantics
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.text.style.TextAlign
import androidx.compose.ui.unit.dp
import com.aurea.aurea.BuildConfig
import com.aurea.aurea.R
import com.aurea.aurea.editor.ActivityIndicator
import com.aurea.aurea.state.EditorStore
import com.aurea.aurea.state.ProjectFile
import com.aurea.aurea.ui.ds.AureaAlert
import com.aurea.aurea.ui.theme.AureaColors
import com.aurea.aurea.ui.theme.AureaType
import com.aurea.aurea.ui.theme.CupertinoGlyph
import com.aurea.aurea.ui.theme.CupertinoIcon
import com.aurea.aurea.ui.theme.tocavel

// =============================================================================
//  A tela de ATUALIZAÇÃO OBRIGATÓRIA e o aviso da Home (config/AppConfig.kt).
//  Tags: atualizacao.obrigatoria · atualizacao.abrir · aviso.config · aviso.config.fechar
//  O par do iOS: AppConfigViews.swift (mesmos accessibilityIdentifier).
// =============================================================================

/** Cobre o app inteiro: Home e editor não aparecem por trás. Os projetos ficam no aparelho. */
@Composable
fun ForcedUpdateScreen(config: AppConfig, store: EditorStore) {
    UpdateGateScreen(config, store, rememberProjectBackupAction(store))
}

@Composable
internal fun rememberProjectBackupAction(store: EditorStore): () -> Unit {
    val backupTarget = rememberLauncherForActivityResult(ActivityResultContracts.CreateDocument("application/octet-stream")) { uri ->
        if (uri != null) store.exportProjectBackup(uri)
    }
    return { backupTarget.launch("Aurea.${ProjectFile.BACKUP_EXTENSION}") }
}

@Composable
internal fun UpdateGateScreen(
    config: AppConfig?,
    store: EditorStore,
    onBackup: () -> Unit,
    migration: BetaMigrationPhase? = null,
    onStartMigration: (() -> Unit)? = null,
) {
    val context = LocalContext.current
    val migrating = migration != null
    val url = if (migrating) AppConfigKeys.PLAY_LISTING else
        config?.updateUrl?.takeIf { it.startsWith("https://") } ?: AppConfigKeys.PLAY_LISTING
    val language = LocalConfiguration.current.locales[0].language
    val starting = migration == BetaMigrationPhase.Ready && onStartMigration != null
    val action = stringResource(when {
        starting -> R.string.beta_migration_start
        migrating -> R.string.beta_migration_open_store
        else -> R.string.app_update_button
    })
    val title = stringResource(if (migrating) R.string.beta_migration_title else R.string.app_update_title)
    val body = stringResource(when (migration) {
        BetaMigrationPhase.Ready -> R.string.beta_migration_notice
        BetaMigrationPhase.Expired -> R.string.beta_migration_expired
        else -> R.string.app_update_body
    })
    val openStore = {
        runCatching { context.startActivity(Intent(Intent.ACTION_VIEW, Uri.parse(url)).addFlags(Intent.FLAG_ACTIVITY_NEW_TASK)) }
        Unit
    }
    Column(
        Modifier.fillMaxSize().background(AureaColors.Background).safeDrawingPadding()
            .verticalScroll(rememberScrollState()).padding(horizontal = 24.dp)
            .testTag(if (migrating) "betaMigration.screen" else "atualizacao.obrigatoria"),
        horizontalAlignment = Alignment.CenterHorizontally,
        verticalArrangement = Arrangement.Center,
    ) {
        Spacer(Modifier.height(48.dp))
        Box(Modifier.size(64.dp).clip(RoundedCornerShape(18.dp)).background(AureaColors.Accent.copy(alpha = 0.18f)),
            contentAlignment = Alignment.Center) { CupertinoIcon(CupertinoGlyph.ArrowDownCircleFill, 32.dp, AureaColors.Accent) }
        Spacer(Modifier.height(20.dp))
        Text(title, style = AureaType.TitleLarge, textAlign = TextAlign.Center,
            modifier = Modifier.semantics { heading() })
        Spacer(Modifier.height(12.dp))
        Text(body, style = AureaType.of(15f), textAlign = TextAlign.Center)
        config?.messageFor(language)?.let {
            Spacer(Modifier.height(12.dp))
            Text(it, style = AureaType.of(14f, color = AureaColors.Muted), textAlign = TextAlign.Center)
        }
        Spacer(Modifier.height(10.dp))
        Text(stringResource(if (migrating) R.string.beta_migration_restore_hint else R.string.app_update_projects_safe),
            style = AureaType.of(13f, color = AureaColors.Muted),
            textAlign = TextAlign.Center)
        Spacer(Modifier.height(28.dp))
        Box(
            Modifier.fillMaxWidth().heightIn(min = 52.dp).clip(RoundedCornerShape(12.dp)).background(AureaColors.Accent)
                .testTag(when {
                    starting -> "betaMigration.start"
                    migrating -> "betaMigration.store"
                    else -> "atualizacao.abrir"
                })
                .semantics { role = Role.Button; contentDescription = action }
                .tocavel(haptic = true) {
                    if (starting) onStartMigration?.invoke() else openStore()
                },
            contentAlignment = Alignment.Center,
        ) { Text(action, style = AureaType.of(16f, FontWeight.W600, color = AureaColors.OnAccent)) }
        Spacer(Modifier.height(8.dp))
        TextButton(
            onClick = onBackup,
            enabled = store.engineReady && store.busyMessage == null,
            modifier = Modifier.fillMaxWidth().heightIn(min = 52.dp)
                .testTag(if (migrating) "betaMigration.backup" else "atualizacao.backup"),
        ) { Text(stringResource(R.string.project_backup_save), style = AureaType.of(15f, FontWeight.SemiBold)) }
        if (starting) {
            TextButton(onClick = openStore, modifier = Modifier.fillMaxWidth().testTag("betaMigration.store")) {
                Text(stringResource(R.string.beta_migration_open_store), style = AureaType.of(15f))
            }
        }
        store.busyMessage?.let { status ->
            ActivityIndicator()
            Spacer(Modifier.height(8.dp))
            Text(status, style = AureaType.of(13f), textAlign = TextAlign.Center)
        } ?: store.toast?.let { status ->
            Text(status, style = AureaType.of(13f), textAlign = TextAlign.Center)
        }
        Spacer(Modifier.height(48.dp))
    }
    store.errorMessage?.let { message ->
        AureaAlert(
            title = stringResource(R.string.project_backup_save),
            message = message,
            confirmLabel = stringResource(R.string.common_ok),
            showCancel = false,
            onConfirm = {},
            onDismiss = store::dismissError,
        )
    }
}

@Composable
internal fun BetaMigrationBanner(status: BetaMigrationStatus, store: EditorStore, onBackup: () -> Unit) {
    val seconds = (status.remainingMillis + 999L) / 1000L
    val remaining = String.format(java.util.Locale.ROOT, "%02d:%02d", seconds / 60L, seconds % 60L)
    Row(
        Modifier.fillMaxWidth().background(AureaColors.SurfaceHigh)
            .padding(start = 16.dp, end = 8.dp),
        horizontalArrangement = Arrangement.spacedBy(8.dp),
        verticalAlignment = Alignment.CenterVertically,
    ) {
        Text(stringResource(R.string.beta_migration_time_left, remaining), style = AureaType.of(14f, FontWeight.SemiBold),
            modifier = Modifier.weight(1f).padding(vertical = 8.dp).testTag("betaMigration.timer"))
        TextButton(onClick = onBackup, enabled = store.engineReady && store.busyMessage == null,
            modifier = Modifier.testTag("betaMigration.backup")) {
            Text(stringResource(R.string.project_backup_save), style = AureaType.of(14f))
        }
    }
}

/** O aviso opcional da config na Home; fechar vale até o texto mudar. */
@Composable
fun AppConfigBanner() {
    val config = AppConfigStore.config ?: return
    val language = LocalConfiguration.current.locales[0].language
    val text = config.messageFor(language) ?: return
    if (AppConfigStore.dismissedMessage == text) return
    val close = stringResource(R.string.app_notice_dismiss)
    Row(
        Modifier.fillMaxWidth().padding(horizontal = 16.dp, vertical = 6.dp).clip(RoundedCornerShape(12.dp))
            .background(AureaColors.Surface).padding(start = 14.dp, top = 10.dp, bottom = 10.dp).testTag("aviso.config"),
        verticalAlignment = Alignment.CenterVertically,
    ) {
        CupertinoIcon(CupertinoGlyph.InfoCircleFill, 18.dp, AureaColors.Accent)
        Spacer(Modifier.width(10.dp))
        Column(Modifier.weight(1f)) {
            Text(text, style = AureaType.of(14f))
            // Só quem está atrás da versão da loja ganha o botão (o aviso em si vem do servidor).
            if (AppConfigPolicy.updateAvailable(config, BuildConfig.VERSION_CODE.toLong())) {
                val context = LocalContext.current
                val url = config.updateUrl.takeIf { it.startsWith("https://") } ?: AppConfigKeys.PLAY_LISTING
                TextButton(
                    onClick = {
                        runCatching { context.startActivity(Intent(Intent.ACTION_VIEW, Uri.parse(url)).addFlags(Intent.FLAG_ACTIVITY_NEW_TASK)) }
                    },
                    modifier = Modifier.heightIn(min = 44.dp).testTag("aviso.config.atualizar"),
                    contentPadding = PaddingValues(0.dp),
                ) { Text(stringResource(R.string.app_update_button), style = AureaType.of(14f, FontWeight.SemiBold, color = AureaColors.Accent)) }
            }
        }
        Box(Modifier.size(44.dp).testTag("aviso.config.fechar").semantics { role = Role.Button; contentDescription = close }
            .tocavel { AppConfigStore.dismissMessage(text) }, contentAlignment = Alignment.Center) {
            CupertinoIcon(CupertinoGlyph.Xmark, 16.dp, AureaColors.Muted)
        }
    }
}
