package com.aurea.aurea.home

import androidx.compose.foundation.background
import androidx.compose.foundation.horizontalScroll
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.PaddingValues
import androidx.compose.foundation.layout.WindowInsets
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.safeDrawing
import androidx.compose.foundation.layout.windowInsetsPadding
import androidx.compose.foundation.lazy.LazyColumn
import androidx.compose.foundation.lazy.items
import androidx.compose.foundation.rememberScrollState
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.foundation.text.selection.SelectionContainer
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.runtime.getValue
import androidx.compose.runtime.key
import androidx.compose.runtime.mutableIntStateOf
import androidx.compose.runtime.produceState
import androidx.compose.runtime.remember
import androidx.compose.runtime.saveable.rememberSaveable
import androidx.compose.runtime.setValue
import androidx.compose.ui.Modifier
import androidx.compose.ui.platform.LocalConfiguration
import androidx.compose.ui.platform.LocalContext
import androidx.compose.ui.platform.testTag
import androidx.compose.ui.res.stringResource
import androidx.compose.ui.semantics.heading
import androidx.compose.ui.semantics.semantics
import androidx.compose.ui.text.font.FontFamily
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.unit.dp
import androidx.compose.ui.unit.sp
import androidx.compose.ui.window.Dialog
import androidx.compose.ui.window.DialogProperties
import com.aurea.aurea.R
import com.aurea.aurea.effects.PluginGuideDownloadButton
import com.aurea.aurea.effects.rememberPluginGuideDownload
import com.aurea.aurea.ui.theme.AureaColors
import com.aurea.aurea.ui.theme.AureaType
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.withContext

private data class GuidePage(val title: String, val text: String)

private fun guidePages(text: String): List<GuidePage> = buildList {
    var title = ""
    var fenced = false
    val content = StringBuilder()
    fun appendPage() {
        if (title.isNotEmpty()) add(GuidePage(title, content.toString().trim()))
        content.clear()
    }
    text.lineSequence().forEach { line ->
        if (!fenced && (line.startsWith("# ") || line.startsWith("## "))) {
            appendPage()
            title = line.substringAfter(' ').replace("`", "")
        } else content.appendLine(line)
        if (line.startsWith("```")) fenced = !fenced
    }
    appendPage()
}

@Composable
internal fun PluginGuideDialog(onDismiss: () -> Unit) {
    val assets = LocalContext.current.assets
    val download = rememberPluginGuideDownload()
    val portuguese = LocalConfiguration.current.locales[0].language == "pt"
    val pages by produceState<List<GuidePage>?>(null, portuguese) {
        val file = if (portuguese) "Pluginv3.1.md" else "README.en.md"
        value = withContext(Dispatchers.IO) {
            runCatching { assets.open("plugin-guide/$file").bufferedReader().use { guidePages(it.readText()) } }.getOrDefault(emptyList())
        }
    }
    var selected by rememberSaveable { mutableIntStateOf(-1) }
    val page = pages?.getOrNull(selected)
    val back = { if (selected >= 0) selected = -1 else onDismiss() }
    val blocks = remember(page) { page?.text?.split(Regex("(?m)^```[^\\r\\n]*(?:\\r?\\n|$)")).orEmpty() }
    Dialog(onDismissRequest = back, properties = DialogProperties(usePlatformDefaultWidth = false, decorFitsSystemWindows = false)) {
        Column(Modifier.fillMaxSize().background(AureaColors.LightBackground)
            .windowInsetsPadding(WindowInsets.safeDrawing).testTag("settings.pluginGuide")) {
            SettingsHeader(stringResource(R.string.settings_plugin_guide), onClose = back, back = page != null)
            if (page == null) {
                PluginGuideDownloadButton(download, "settings.pluginGuide.download", Modifier.padding(horizontal = 16.dp))
            }
            key(selected) {
                val contents = pages
                LazyColumn(Modifier.fillMaxWidth(), contentPadding = PaddingValues(horizontal = 16.dp, vertical = 12.dp)) {
                    when {
                        contents == null -> item { androidx.compose.material3.LinearProgressIndicator(Modifier.fillMaxWidth()) }
                        contents.isEmpty() -> item { GroupHeader(stringResource(R.string.msg_nao_consegui_ler_esse_arquivo)) }
                        page == null -> items(contents.indices.toList()) { index ->
                            TapRow(contents[index].title, null, tag = "settings.pluginGuide.chapter.$index") { selected = index }
                        }
                        else -> {
                            item { Text(page.title, style = AureaType.of(22f, weight = FontWeight.Bold, color = AureaColors.LightText),
                                modifier = Modifier.padding(bottom = 16.dp).semantics { heading() }) }
                            items(blocks.withIndex().toList()) { (i, block) ->
                                if (block.isNotBlank()) {
                                    val code = i % 2 == 1
                                    SelectionContainer {
                                        Text(block.trim(), modifier = Modifier.fillMaxWidth().padding(bottom = 12.dp)
                                            .then(if (code) Modifier.background(AureaColors.LightSurface, RoundedCornerShape(10.dp))
                                                .horizontalScroll(rememberScrollState()).padding(12.dp) else Modifier),
                                            style = AureaType.of(if (code) 13f else 15f, color = AureaColors.LightText).copy(
                                                fontFamily = if (code) FontFamily.Monospace else AureaType.Base.fontFamily, lineHeight = 22.sp))
                                    }
                                }
                            }
                        }
                    }
                }
            }
        }
    }
}
