package com.aurea.aurea.effects

import android.content.ActivityNotFoundException
import android.content.Context
import android.net.Uri
import android.provider.DocumentsContract
import androidx.activity.compose.rememberLauncherForActivityResult
import androidx.activity.result.contract.ActivityResultContracts
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.material3.ButtonDefaults
import androidx.compose.material3.LocalContentColor
import androidx.compose.material3.OutlinedButton
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.rememberCoroutineScope
import androidx.compose.runtime.setValue
import androidx.compose.ui.Modifier
import androidx.compose.ui.platform.LocalContext
import androidx.compose.ui.platform.testTag
import androidx.compose.ui.res.stringResource
import androidx.compose.ui.semantics.LiveRegionMode
import androidx.compose.ui.semantics.liveRegion
import androidx.compose.ui.semantics.semantics
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.unit.dp
import com.aurea.aurea.R
import com.aurea.aurea.ui.theme.AureaColors
import com.aurea.aurea.ui.theme.AureaType
import java.io.IOException
import kotlinx.coroutines.CoroutineStart
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.NonCancellable
import kotlinx.coroutines.launch
import kotlinx.coroutines.withContext

private const val KIT_NAME = "Aurea-Plugin-3.1.zip"

internal enum class PluginGuideDownloadPhase(val message: Int?) {
    Idle(null),
    Choosing(null),
    Saving(R.string.plugin_guide_download_saving),
    Saved(R.string.plugin_guide_download_saved),
    Failed(R.string.plugin_guide_download_failed),
}

internal data class PluginGuideDownload(
    val phase: PluginGuideDownloadPhase,
    val chooseDestination: () -> Unit,
)

@Composable
internal fun rememberPluginGuideDownload(): PluginGuideDownload {
    val context = LocalContext.current.applicationContext
    val scope = rememberCoroutineScope()
    var phase by remember { mutableStateOf(PluginGuideDownloadPhase.Idle) }
    val picker = rememberLauncherForActivityResult(ActivityResultContracts.CreateDocument("application/zip")) { uri ->
        if (uri == null) {
            phase = PluginGuideDownloadPhase.Idle
        } else {
            phase = PluginGuideDownloadPhase.Saving
            scope.launch(start = CoroutineStart.UNDISPATCHED) {
                // The picker has already created the destination. Finish writing or clean it up
                // even if the guide closes before the provider finishes the copy.
                val saved = withContext(Dispatchers.IO + NonCancellable) { saveArchive(context, uri) }
                phase = if (saved) PluginGuideDownloadPhase.Saved else PluginGuideDownloadPhase.Failed
            }
        }
    }
    return PluginGuideDownload(phase) {
        if (phase != PluginGuideDownloadPhase.Choosing && phase != PluginGuideDownloadPhase.Saving) {
            phase = PluginGuideDownloadPhase.Choosing
            try {
                picker.launch(KIT_NAME)
            } catch (_: ActivityNotFoundException) {
                phase = PluginGuideDownloadPhase.Failed
            }
        }
    }
}

private fun saveArchive(context: Context, destination: Uri): Boolean {
    val resolver = context.contentResolver
    return try {
        context.assets.open("plugin-guide/$KIT_NAME").use { input ->
            val output = resolver.openOutputStream(destination) ?: throw IOException("Document destination unavailable")
            output.use { input.copyTo(it) }
        }
        true
    } catch (_: Exception) {
        runCatching { DocumentsContract.deleteDocument(resolver, destination) }
        false
    }
}

@Composable
internal fun PluginGuideDownloadButton(
    download: PluginGuideDownload,
    tag: String,
    modifier: Modifier = Modifier,
) {
    val phase = download.phase
    Column(modifier.fillMaxWidth()) {
        OutlinedButton(
            onClick = download.chooseDestination,
            enabled = phase != PluginGuideDownloadPhase.Choosing && phase != PluginGuideDownloadPhase.Saving,
            modifier = Modifier.fillMaxWidth().testTag(tag),
            shape = RoundedCornerShape(12.dp),
            colors = ButtonDefaults.outlinedButtonColors(contentColor = AureaColors.Accent),
        ) {
            Text(
                stringResource(R.string.plugin_guide_download_zip),
                style = AureaType.of(15f, FontWeight.SemiBold, color = LocalContentColor.current),
            )
        }
        Text(stringResource(R.string.plugin_guide_download_detail), style = AureaType.of(12f, color = AureaColors.Muted))
        phase.message?.let { message ->
            val color = if (phase == PluginGuideDownloadPhase.Failed) AureaColors.Danger else AureaColors.Muted
            Text(
                stringResource(message),
                modifier = Modifier.padding(top = 4.dp).semantics { liveRegion = LiveRegionMode.Polite },
                style = AureaType.of(13f, color = color),
            )
        }
    }
}
