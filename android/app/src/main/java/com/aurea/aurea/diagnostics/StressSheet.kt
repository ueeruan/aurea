package com.aurea.aurea.diagnostics

import android.content.ClipData
import android.content.ClipboardManager
import android.content.Intent
import androidx.activity.compose.rememberLauncherForActivityResult
import androidx.activity.result.contract.ActivityResultContracts
import androidx.annotation.StringRes
import androidx.compose.foundation.background
import androidx.compose.foundation.clickable
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.Spacer
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.height
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.rememberScrollState
import androidx.compose.foundation.text.selection.SelectionContainer
import androidx.compose.foundation.verticalScroll
import androidx.compose.material3.LinearProgressIndicator
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.runtime.DisposableEffect
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.rememberCoroutineScope
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.clip
import androidx.compose.ui.platform.LocalContext
import androidx.compose.ui.platform.testTag
import androidx.compose.ui.res.stringResource
import androidx.compose.ui.semantics.Role
import androidx.compose.ui.text.font.FontFamily
import androidx.compose.ui.unit.dp
import androidx.lifecycle.Lifecycle
import androidx.lifecycle.LifecycleEventObserver
import androidx.lifecycle.compose.LocalLifecycleOwner
import com.aurea.aurea.R
import com.aurea.aurea.state.EditorStore
import com.aurea.aurea.ui.ds.AureaModalSheet
import com.aurea.aurea.ui.theme.AureaColors
import com.aurea.aurea.ui.theme.AureaDims
import com.aurea.aurea.ui.theme.AureaShape
import com.aurea.aurea.ui.theme.AureaType
import kotlinx.coroutines.CancellationException
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.Job
import kotlinx.coroutines.NonCancellable
import kotlinx.coroutines.launch
import kotlinx.coroutines.withContext
import org.json.JSONObject

@Composable
fun StressSheet(store: EditorStore, version: Pair<String, Long>, onDismiss: () -> Unit) {
    val context = LocalContext.current
    val scope = rememberCoroutineScope()
    val lifecycle = LocalLifecycleOwner.current.lifecycle
    var job by remember { mutableStateOf<Job?>(null) }
    var probe by remember { mutableStateOf<StressProbe?>(null) }
    var report by remember { mutableStateOf<StressReport?>(null) }
    var projectExportReport by remember { mutableStateOf<String?>(null) }
    var showExportDetails by remember { mutableStateOf(false) }
    var loading by remember { mutableStateOf(true) }
    var saving by remember { mutableStateOf(false) }
    var cancelling by remember { mutableStateOf(false) }
    val running = job != null
    val busy = running || loading || saving

    LaunchedEffect(Unit) {
        try {
            val (latestTest, latestExport) = withContext(Dispatchers.IO) {
                val shareableExport = ExportDiagnosticReport.last(context)?.let { text ->
                    JSONObject(text).apply {
                        // Encoder narratives can carry raw backend error text.
                        optJSONObject("run")?.apply {
                            remove("enc")
                            remove("rungs")
                        }
                    }.toString(2)
                }
                StressJournal.latest(context) to shareableExport
            }
            report = latestTest
            projectExportReport = latestExport
        } finally {
            loading = false
        }
    }

    fun shareReport(subject: String, text: String) {
        val intent = Intent(Intent.ACTION_SEND).apply {
            type = "text/plain"
            putExtra(Intent.EXTRA_SUBJECT, subject)
            putExtra(Intent.EXTRA_TEXT, text)
        }
        runCatching { context.startActivity(Intent.createChooser(intent, null)) }
            .onFailure { store.showToast(context.getString(R.string.stress_diagnostico_falhou)) }
    }

    fun cancel() {
        job?.let {
            cancelling = true
            it.cancel()
        }
    }

    DisposableEffect(lifecycle) {
        val observer = LifecycleEventObserver { _, event -> if (event == Lifecycle.Event.ON_STOP) cancel() }
        lifecycle.addObserver(observer)
        onDispose { lifecycle.removeObserver(observer) }
    }

    fun start(level: StressLevel) {
        if (job != null) return
        probe = null
        cancelling = false
        job = scope.launch {
            try {
                report = StressBattery(context, version, level) { active ->
                    withContext(Dispatchers.Main.immediate) { probe = active }
                }.run()
            } catch (cancelled: CancellationException) {
                throw cancelled
            } catch (_: Exception) {
                store.showToast(context.getString(R.string.stress_run_failed))
            } finally {
                withContext(NonCancellable) {
                    report = withContext(Dispatchers.IO) { StressJournal.latest(context) }
                    job = null
                    cancelling = false
                }
            }
        }
    }

    val saveReport = rememberLauncherForActivityResult(ActivityResultContracts.CreateDocument("application/x-ndjson")) { uri ->
        val text = report?.jsonLines
        if (uri == null || text == null) {
            saving = false
        } else scope.launch {
            try {
                withContext(Dispatchers.IO) {
                    checkNotNull(context.contentResolver.openOutputStream(uri)).use { it.write(text.toByteArray(Charsets.UTF_8)) }
                }
                store.showToast(context.getString(R.string.stress_diagnostico_salvo))
            } catch (cancelled: CancellationException) {
                throw cancelled
            } catch (_: Exception) {
                store.showToast(context.getString(R.string.stress_diagnostico_falhou))
            } finally {
                saving = false
            }
        }
    }

    val saveExitDiagnostics = rememberLauncherForActivityResult(ActivityResultContracts.CreateDocument("application/zip")) { uri ->
        if (uri == null) {
            saving = false
        } else scope.launch {
            try {
                withContext(Dispatchers.IO) {
                    checkNotNull(context.contentResolver.openOutputStream(uri)).use { ExitDiagnostics.writeArchive(context, it) }
                }
                store.showToast(context.getString(R.string.stress_diagnostico_salvo))
            } catch (cancelled: CancellationException) {
                throw cancelled
            } catch (_: Exception) {
                store.showToast(context.getString(R.string.stress_diagnostico_falhou))
            } finally {
                saving = false
            }
        }
    }

    AureaModalSheet(onDismiss = {
        cancel()
        onDismiss()
    }) {
        Column(
            Modifier.fillMaxWidth().verticalScroll(rememberScrollState()).padding(AureaDims.S4),
            verticalArrangement = Arrangement.spacedBy(AureaDims.S3),
        ) {
            Text(stringResource(R.string.stress_titulo), style = AureaType.HeadlineLarge)
            projectExportReport?.let { evidence ->
                StressButton(
                    stringResource(R.string.stress_last_export_report),
                    Modifier.fillMaxWidth().testTag("stress.details.projectExport"),
                    secondary = true,
                ) { showExportDetails = !showExportDetails }
                if (showExportDetails) {
                    val summary = remember(evidence) { exportEvidenceSummary(evidence) }
                    SelectionContainer {
                        Column(verticalArrangement = Arrangement.spacedBy(AureaDims.S2)) {
                            if (summary.isNotEmpty()) Text(summary, style = AureaType.BodySmall.copy(fontFamily = FontFamily.Monospace))
                            Text(evidence, style = AureaType.BodySmall.copy(fontFamily = FontFamily.Monospace))
                        }
                    }
                }
                Text(stringResource(R.string.stress_last_export_hint), style = AureaType.BodySmall)
                StressButton(
                    stringResource(R.string.stress_compartilhar),
                    Modifier.fillMaxWidth().testTag("stress.share.projectExport"),
                    enabled = !busy, secondary = true,
                ) {
                    shareReport(context.getString(R.string.stress_last_export_report), evidence)
                }
            }
            Text(stringResource(R.string.stress_corpo), style = AureaType.Body)
            if (running) {
                val active = probe
                Text(
                    when {
                        cancelling -> stringResource(R.string.stress_cancelling)
                        active == null -> stringResource(R.string.stress_preparando)
                        else -> stringResource(R.string.stress_current_probe, active.ordinal + 1,
                            StressProbe.entries.size, stringResource(active.label()))
                    },
                    style = AureaType.Body,
                )
                LinearProgressIndicator(
                    progress = { (active?.ordinal ?: 0).toFloat() / StressProbe.entries.size },
                    modifier = Modifier.fillMaxWidth(),
                )
                StressButton(
                    stringResource(R.string.stress_cancel), Modifier.fillMaxWidth(),
                    enabled = !cancelling, secondary = true, onClick = ::cancel,
                )
            } else {
                Row(horizontalArrangement = Arrangement.spacedBy(AureaDims.S2)) {
                    StressButton(stringResource(R.string.stress_level_balanced), Modifier.weight(1f), !busy) {
                        start(StressLevel.Balanced)
                    }
                    StressButton(stringResource(R.string.stress_level_intense), Modifier.weight(1f), !busy, secondary = true) {
                        start(StressLevel.Intense)
                    }
                }
                report?.let { latest ->
                    Text(stringResource(R.string.stress_last_report), style = AureaType.TitleMedium)
                    val levelLabel = if (latest.level == StressLevel.Intense.id) R.string.stress_level_intense
                        else R.string.stress_level_balanced
                    Text(
                        "${stringResource(levelLabel)} · ${stringResource(statusLabel(latest.status))}",
                        style = AureaType.Body,
                    )
                    if (latest.status == "interrupted") latest.activeStage?.let { stage ->
                        Text("stage=$stage", style = AureaType.BodySmall.copy(fontFamily = FontFamily.Monospace))
                    }
                    latest.probes.forEach { (item, status) ->
                        Row(Modifier.fillMaxWidth(), horizontalArrangement = Arrangement.SpaceBetween) {
                            Text(stringResource(item.label()), style = AureaType.BodySmall, modifier = Modifier.weight(1f))
                            Text(stringResource(statusLabel(status)), style = AureaType.BodySmall)
                        }
                    }
                    Row(horizontalArrangement = Arrangement.spacedBy(AureaDims.S2)) {
                        StressButton(stringResource(R.string.stress_copiar), Modifier.weight(1f), !busy, secondary = true) {
                            context.getSystemService(ClipboardManager::class.java)
                                .setPrimaryClip(ClipData.newPlainText("Aurea", latest.jsonLines))
                            store.showToast(context.getString(R.string.stress_copiado))
                        }
                        StressButton(stringResource(R.string.stress_compartilhar), Modifier.weight(1f), !busy, secondary = true) {
                            shareReport(context.getString(R.string.app_stress_share_subject), latest.jsonLines)
                        }
                    }
                    StressButton(stringResource(R.string.stress_save_report), Modifier.fillMaxWidth(), !busy, secondary = true) {
                        saving = true
                        saveReport.launch("Aurea-teste-de-carga.jsonl")
                    }
                }
            }
            Spacer(Modifier.height(2.dp))
            Text(stringResource(R.string.stress_diagnostico_nota), style = AureaType.BodySmall)
            StressButton(
                stringResource(R.string.stress_salvar_diagnostico), Modifier.fillMaxWidth(),
                enabled = !busy, secondary = true,
            ) {
                saving = true
                saveExitDiagnostics.launch("Aurea-diagnostico.zip")
            }
        }
    }
}

private fun exportEvidenceSummary(text: String): String {
    val report = JSONObject(text)
    val attempt = report.optJSONArray("attempts")?.let { it.optJSONObject(it.length() - 1) }
    val retry = report.optJSONArray("ladder")?.let { it.optJSONObject(it.length() - 1) }
    val stage = attempt?.optString("endedFrom").orEmpty().ifBlank { attempt?.optString("sessionStage").orEmpty() }
    return buildList {
        if (stage.isNotBlank()) add("stage=$stage")
        val result = if (attempt != null && attempt.optBoolean("hasResult", true) && attempt.has("result"))
            attempt.optInt("result") else retry?.takeIf { it.has("c") }?.optInt("c")
        if (result != null) add("result=$result")
    }.joinToString(" · ")
}

@StringRes
private fun StressProbe.label() = when (this) {
    StressProbe.Render2D -> R.string.stress_probe_render_2d
    StressProbe.Render3D -> R.string.stress_probe_render_3d
    StressProbe.MotionBlur -> R.string.stress_probe_motion_blur
    StressProbe.ExportVideo -> R.string.stress_probe_export_video
    StressProbe.MemoryPressure -> R.string.stress_probe_memory
}

@StringRes
private fun statusLabel(status: String) = when (status) {
    "completed" -> R.string.stress_status_completed
    "passed" -> R.string.stress_status_passed
    "cancelled" -> R.string.stress_status_cancelled
    "interrupted" -> R.string.stress_status_interrupted
    else -> R.string.stress_status_failed
}

@Composable
private fun StressButton(
    text: String,
    modifier: Modifier = Modifier,
    enabled: Boolean = true,
    secondary: Boolean = false,
    onClick: () -> Unit,
) {
    Row(
        modifier.clip(AureaShape.Md)
            .background(when {
                !enabled -> AureaColors.SurfaceHigh
                secondary -> AureaColors.Chip
                else -> AureaColors.Accent
            })
            .clickable(enabled = enabled, role = Role.Button, onClick = onClick)
            .padding(horizontal = 8.dp, vertical = 12.dp),
        horizontalArrangement = Arrangement.Center,
        verticalAlignment = Alignment.CenterVertically,
    ) {
        Text(text, style = AureaType.Button, color = when {
            !enabled -> AureaColors.Muted
            secondary -> AureaColors.Text
            else -> AureaColors.OnAccent
        })
    }
}
