package com.aurea.aurea.effects

import android.graphics.Bitmap
import android.net.Uri
import androidx.activity.compose.rememberLauncherForActivityResult
import androidx.activity.result.contract.ActivityResultContracts
import androidx.compose.foundation.Image
import androidx.compose.foundation.background
import androidx.compose.foundation.horizontalScroll
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.ExperimentalLayoutApi
import androidx.compose.foundation.layout.FlowRow
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.Spacer
import androidx.compose.foundation.layout.aspectRatio
import androidx.compose.foundation.layout.fillMaxHeight
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.height
import androidx.compose.foundation.layout.heightIn
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.size
import androidx.compose.foundation.layout.statusBarsPadding
import androidx.compose.foundation.layout.navigationBarsPadding
import androidx.compose.foundation.layout.imePadding
import androidx.compose.foundation.layout.width
import androidx.compose.foundation.lazy.LazyColumn
import androidx.compose.foundation.lazy.items
import androidx.compose.foundation.rememberScrollState
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.foundation.text.BasicTextField
import androidx.compose.foundation.text.KeyboardOptions
import androidx.compose.foundation.verticalScroll
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableIntStateOf
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.rememberCoroutineScope
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.clip
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.graphics.SolidColor
import androidx.compose.ui.graphics.asImageBitmap
import androidx.compose.ui.layout.ContentScale
import androidx.compose.ui.platform.LocalConfiguration
import androidx.compose.ui.platform.LocalContext
import androidx.compose.ui.platform.testTag
import androidx.compose.ui.res.stringResource
import androidx.compose.ui.semantics.Role
import androidx.compose.ui.semantics.clearAndSetSemantics
import androidx.compose.ui.semantics.contentDescription
import androidx.compose.ui.semantics.heading
import androidx.compose.ui.semantics.liveRegion
import androidx.compose.ui.semantics.LiveRegionMode
import androidx.compose.ui.semantics.role
import androidx.compose.ui.semantics.selected
import androidx.compose.ui.semantics.semantics
import androidx.compose.ui.text.TextRange
import androidx.compose.ui.text.TextStyle
import androidx.compose.ui.text.withStyle
import androidx.compose.ui.text.font.FontFamily
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.text.input.KeyboardCapitalization
import androidx.compose.ui.text.input.KeyboardType
import androidx.compose.ui.text.input.TextFieldValue
import androidx.compose.ui.text.style.TextAlign
import androidx.compose.ui.text.style.TextDirection
import androidx.compose.ui.text.style.TextOverflow
import androidx.compose.ui.unit.dp
import androidx.compose.ui.unit.sp
import androidx.compose.ui.window.Dialog
import androidx.compose.ui.window.DialogProperties
import com.aurea.aurea.R
import com.aurea.aurea.editor.panels.AmCard
import com.aurea.aurea.editor.panels.AmChoiceRow
import com.aurea.aurea.editor.panels.AmColorRow
import com.aurea.aurea.editor.panels.AmLabel
import com.aurea.aurea.editor.panels.AmNavRow
import com.aurea.aurea.editor.panels.AmParams
import com.aurea.aurea.editor.panels.AmToggleRow
import com.aurea.aurea.editor.panels.effectDisplayName
import com.aurea.aurea.engine.EffectParam
import com.aurea.aurea.engine.ParamType
import com.aurea.aurea.state.EditorStore
import com.aurea.aurea.ui.ds.AureaAlert
import com.aurea.aurea.ui.ds.AureaModalSheet
import com.aurea.aurea.ui.ds.ColorPickerSheet
import com.aurea.aurea.ui.ds.FxRow
import com.aurea.aurea.ui.ds.PropertyRow
import com.aurea.aurea.ui.theme.AureaColors
import com.aurea.aurea.ui.theme.AureaType
import com.aurea.aurea.ui.theme.CupertinoGlyph
import com.aurea.aurea.ui.theme.CupertinoIcon
import com.aurea.aurea.ui.theme.tocavel
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.delay
import kotlinx.coroutines.launch
import kotlinx.coroutines.sync.Mutex
import kotlinx.coroutines.sync.withLock
import kotlinx.coroutines.withContext
import org.json.JSONArray
import org.json.JSONObject
import java.io.File
import java.nio.ByteBuffer
import java.nio.ByteOrder
import java.util.Locale
import kotlin.math.abs
import kotlin.math.floor
import kotlin.math.log10
import kotlin.math.max
import kotlin.math.min
import kotlin.math.pow
import kotlin.math.roundToInt

// =============================================================================
// CRIAR PLUGIN DENTRO DO APP (1.2.5). Aberto de Efeitos › Plugins › "Criar plugin".
//
//   · início: modelos por tipo (vêm do motor) e "Meus rascunhos";
//   · editor no jeito do painel do Alight Motion: prévia em cima, cartões que
//     recolhem no meio e as abas em coluna de ícones à direita (Plugin,
//     Parâmetros, Código ou Pilha, Salvar);
//   · cada mudança grava o rascunho e pede ao motor a conferência e a prévia
//     (manifesto, glslang, GPU, quadro de teste): erro vem com arquivo e linha;
//   · Instalar usa a folha de consentimento e o instalador de sempre; Exportar
//     grava o .aureaplugin; Publicar deixa o pacote escolhido na loja da Comunidade.
//
// Par do iOS: PluginCreator.swift. Regras no motor: engine/plugins/PluginCreator.hpp.
// =============================================================================

/** Ponte entre o criador e a loja da Comunidade (StoreScreen pega o pacote uma vez). */
internal object PluginCreatorHandoff {
    var pendingPublish by mutableStateOf<File?>(null)
    fun take(): File? = pendingPublish.also { pendingPublish = null }
}

/** O que a tela sabe do motor: modelos, ícones e os embutidos que entram numa pilha. */
internal class CreatorInfo(json: JSONObject) {
    val templates: List<JSONObject> = json.optJSONArray("templates").objects()
    val icons: List<String> = json.optJSONArray("icons")?.let { a -> List(a.length()) { a.optString(it) } } ?: emptyList()
    /** chave → (typeId, [(índice, id, tipo)]) */
    val stackable: Map<String, StackableFx> = json.optJSONArray("stackable").objects().associate { o ->
        o.optString("key") to StackableFx(
            o.optString("key"), o.optLong("type").toInt(), o.optString("name"), o.optString("category"),
            o.optJSONArray("params").objects().map { p -> StackableParam(p.optInt("i"), p.optString("id"), p.optString("t")) },
        )
    }
}
internal data class StackableFx(val key: String, val typeId: Int, val name: String, val category: String, val params: List<StackableParam>)
internal data class StackableParam(val index: Int, val id: String, val type: String)

private fun JSONArray?.objects(): List<JSONObject> = if (this == null) emptyList() else List(length()) { optJSONObject(it) ?: JSONObject() }

/** O relatório do motor (PluginCreator::report_json). */
private data class DraftReport(val ok: Boolean, val code: String, val message: String, val errors: List<Triple<String, Int, String>>, val ms: Float) {
    companion object {
        fun parse(raw: String): DraftReport {
            val o = runCatching { JSONObject(raw) }.getOrElse { JSONObject().put("ok", false).put("message", raw) }
            val errors = o.optJSONArray("errors").objects().map { Triple(it.optString("file"), it.optInt("line"), it.optString("text")) }
            return DraftReport(o.optBoolean("ok"), o.optString("code"), o.optString("message"), errors, o.optDouble("ms", -1.0).toFloat())
        }
    }
}

@Composable
private fun issueText(code: String): String = stringResource(
    when (code) {
        "name_empty" -> R.string.pcr_issue_name_empty
        "name_long" -> R.string.pcr_issue_name_long
        "id_invalid" -> R.string.pcr_issue_id_invalid
        "version_invalid" -> R.string.pcr_issue_version_invalid
        "params_many" -> R.string.pcr_issue_params_many
        "param_id_invalid" -> R.string.pcr_issue_param_id_invalid
        "param_id_duplicate" -> R.string.pcr_issue_param_id_duplicate
        "param_range" -> R.string.pcr_issue_param_range
        "param_default" -> R.string.pcr_issue_param_default
        "param_options" -> R.string.pcr_issue_param_options
        "shader_empty" -> R.string.pcr_issue_shader_empty
        "shader_main" -> R.string.pcr_issue_shader_main
        "margin_range" -> R.string.pcr_issue_margin_range
        "stack_many" -> R.string.pcr_issue_stack_many
        else -> R.string.pcr_issue_stack_empty
    },
)

private fun localeTag(context: android.content.Context): String = context.resources.configuration.locales[0].toLanguageTag()

/** A tela inteira, por cima do editor. */
@Composable
internal fun PluginCreatorDialog(store: EditorStore, onDismiss: () -> Unit) {
    var info by remember { mutableStateOf<CreatorInfo?>(null) }
    LaunchedEffect(Unit) {
        info = withContext(Dispatchers.Default) { runCatching { CreatorInfo(JSONObject(store.pluginEngine.pluginCreatorInfo())) }.getOrNull() }
    }
    var editing by remember { mutableStateOf<PluginDraft?>(null) }
    Dialog(onDismissRequest = { if (editing != null) editing = null else onDismiss() },
        properties = DialogProperties(usePlatformDefaultWidth = false, decorFitsSystemWindows = false)) {
        AmParams {
            Box(Modifier.fillMaxSize().background(AureaColors.Background).statusBarsPadding().navigationBarsPadding().imePadding()
                .testTag("pcr.screen")) {
                val current = editing
                if (current == null) {
                    CreatorHome(store, info, onClose = onDismiss, onOpen = { editing = it })
                } else {
                    androidx.compose.runtime.key(current.folder) {
                        DraftEditor(store, info, current, onBack = { editing = null })
                    }
                }
            }
        }
    }
}

@Composable
private fun CreatorTop(title: String, backLabel: String, onBack: () -> Unit, trailing: (@Composable () -> Unit)? = null) {
    Row(Modifier.fillMaxWidth().height(52.dp).padding(horizontal = 4.dp), verticalAlignment = Alignment.CenterVertically) {
        Box(Modifier.size(48.dp).semantics { contentDescription = backLabel; role = Role.Button }.tocavel(onClick = onBack).testTag("pcr.back"),
            contentAlignment = Alignment.Center) { CupertinoIcon(CupertinoGlyph.ChevronLeft, 20.dp, AureaColors.Text) }
        Text(title, Modifier.weight(1f).semantics { heading() }, maxLines = 1, overflow = TextOverflow.Ellipsis,
            style = AureaType.of(17f, FontWeight.SemiBold))
        trailing?.invoke()
    }
}

@Composable
private fun CreatorHome(store: EditorStore, info: CreatorInfo?, onClose: () -> Unit, onOpen: (PluginDraft) -> Unit) {
    val context = LocalContext.current
    val tag = localeTag(context)
    var drafts by remember { mutableStateOf<List<PluginDraft>>(emptyList()) }
    LaunchedEffect(Unit) { drafts = withContext(Dispatchers.IO) { PluginDraftStore.list(context.filesDir, tag) } }
    Column(Modifier.fillMaxSize()) {
        CreatorTop(stringResource(R.string.pcr_create), stringResource(R.string.common_cancel), onClose)
        Column(Modifier.fillMaxWidth().weight(1f).verticalScroll(rememberScrollState()).padding(horizontal = 10.dp)) {
            Text(stringResource(R.string.pcr_security), Modifier.padding(horizontal = 6.dp, vertical = 4.dp),
                style = AureaType.of(12.5f, color = AureaColors.FxTipText))
            AmCard(stringResource(R.string.pcr_templates), tag = "pcr.templates") {
                val list = info?.templates ?: emptyList()
                list.forEach { t ->
                    val name = PluginDraft.pickText(t.opt("name"), tag)
                    val kind = t.optString("kind")
                    AmNavRow(pluginGlyph(t.optJSONObject("manifest")?.optString("icon").orEmpty()), name, "pcr.template.${t.optString("id")}",
                        value = stringResource(if (kind == PluginDraft.KIND_STACK) R.string.pcr_kind_stack else R.string.pcr_kind_shader)) {
                        val now = System.currentTimeMillis()
                        val base = PluginDraft.fromManifest(t.optJSONObject("manifest") ?: JSONObject(), t.optString("shader"), "d$now", tag)
                        val draft = base.copy(id = PluginDraft.suggestId(base.name, now), author = "")
                        PluginDraftStore.save(context.filesDir, draft)
                        onOpen(draft)
                    }
                }
            }
            AmCard(stringResource(R.string.pcr_drafts), tag = "pcr.drafts") {
                if (drafts.isEmpty()) Text(stringResource(R.string.pcr_no_drafts), Modifier.padding(horizontal = 11.dp, vertical = 10.dp),
                    style = AureaType.of(13f, color = AureaColors.FxTipText))
                drafts.forEach { d ->
                    AmNavRow(pluginGlyph(d.icon), d.name.ifBlank { d.id }, "pcr.draft.${d.folder}", value = d.version) { onOpen(d) }
                }
            }
            Spacer(Modifier.height(24.dp))
        }
    }
}

private enum class CreatorTab(val glyph: Char, val label: Int, val tag: String) {
    PLUGIN(CupertinoGlyph.InfoCircle, R.string.pcr_tab_plugin, "plugin"),
    PARAMS(CupertinoGlyph.SliderHorizontal3, R.string.pcr_tab_params, "params"),
    CODE(CupertinoGlyph.DocText, R.string.pcr_tab_code, "code"),
    STACK(CupertinoGlyph.SquareStack3dUp, R.string.pcr_tab_stack, "stack"),
    SAVE(CupertinoGlyph.SquareArrowUp, R.string.pcr_tab_save, "save"),
}

/** Desfazer do editor de código: fotos do texto, juntando o que se digita em sequência. */
private class CodeHistory(initial: TextFieldValue) {
    private val undo = ArrayDeque<TextFieldValue>()
    private val redo = ArrayDeque<TextFieldValue>()
    private var lastAt = 0L
    var current: TextFieldValue = initial
        private set
    fun edit(next: TextFieldValue) {
        if (next.text == current.text) { current = next; return }
        val now = System.currentTimeMillis()
        // Uma pausa, uma quebra de linha ou um bloco colado abrem um passo novo.
        val burst = now - lastAt > 900 || next.text.count { it == '\n' } != current.text.count { it == '\n' } ||
            abs(next.text.length - current.text.length) > 8
        if (undo.isEmpty() || burst) { undo.addLast(current); if (undo.size > 200) undo.removeFirst() }
        redo.clear()
        lastAt = now
        current = next
    }
    val canUndo get() = undo.isNotEmpty()
    val canRedo get() = redo.isNotEmpty()
    fun undo() { undo.removeLastOrNull()?.let { redo.addLast(current); current = it; lastAt = 0 } }
    fun redo() { redo.removeLastOrNull()?.let { undo.addLast(current); current = it; lastAt = 0 } }
}

@Composable
private fun DraftEditor(store: EditorStore, info: CreatorInfo?, initial: PluginDraft, onBack: () -> Unit) {
    val context = LocalContext.current
    val scope = rememberCoroutineScope()
    var draft by remember { mutableStateOf(initial) }
    var revision by remember { mutableIntStateOf(0) }
    fun update(next: PluginDraft) { draft = next; revision++ }
    var tab by remember { mutableStateOf(CreatorTab.PLUGIN) }
    val issues = remember(draft) { draft.validate() }
    var report by remember { mutableStateOf<DraftReport?>(null) }
    var checking by remember { mutableStateOf(false) }
    var preview by remember { mutableStateOf<Bitmap?>(null) }
    var notice by remember { mutableStateOf<String?>(null) }
    var deleting by remember { mutableStateOf(false) }
    val gate = remember { Mutex() }
    val folder = remember(draft.folder) { File(PluginDraftStore.root(context.filesDir), draft.folder) }
    val history = remember { CodeHistory(TextFieldValue(initial.shader)) }
    var code by remember { mutableStateOf(history.current) }

    // Sair pelo voltar do sistema (ou fechar a tela) não perde a última edição.
    val latest by androidx.compose.runtime.rememberUpdatedState(draft)
    val removed = remember { java.util.concurrent.atomic.AtomicBoolean(false) }
    androidx.compose.runtime.DisposableEffect(Unit) {
        onDispose { if (!removed.get()) runCatching { PluginDraftStore.save(context.filesDir, latest) } }
    }

    // Conferência e prévia: meio segundo depois da última mudança.
    LaunchedEffect(revision) {
        delay(if (revision == 0) 0L else 500L)
        val snapshot = draft
        withContext(Dispatchers.IO) { PluginDraftStore.save(context.filesDir, snapshot) }
        if (snapshot.validate().isNotEmpty()) { report = null; return@LaunchedEffect }
        checking = true
        val (r, bmp) = withContext(Dispatchers.Default) {
            gate.withLock {
                val w = 480; val h = 270
                val buffer = ByteBuffer.allocateDirect(w * h * 4).order(ByteOrder.nativeOrder())
                val size = IntArray(2)
                val raw = store.pluginEngine.previewPluginDraft(folder.absolutePath, w, h, buffer, size)
                val parsed = DraftReport.parse(raw)
                val image = if (parsed.ok && size[0] > 0 && size[1] > 0) runCatching {
                    buffer.rewind()
                    Bitmap.createBitmap(size[0], size[1], Bitmap.Config.ARGB_8888).apply { copyPixelsFromBuffer(buffer) }
                }.getOrNull() else null
                parsed to image
            }
        }
        report = r
        if (bmp != null || !r.ok) preview = bmp ?: preview
        checking = false
    }

    // Pacote numa pasta temporária (o motor confere antes de gravar).
    suspend fun pack(target: File): DraftReport = withContext(Dispatchers.Default) {
        PluginDraftStore.save(context.filesDir, draft)
        target.parentFile?.mkdirs()
        gate.withLock { DraftReport.parse(store.pluginEngine.packPluginDraft(folder.absolutePath, target.absolutePath)) }
    }
    fun fileName() = draft.name.ifBlank { draft.id }.replace(Regex("[^A-Za-z0-9._ -]"), "_").trim().ifEmpty { "plugin" } + ".aureaplugin"

    val exporter = rememberLauncherForActivityResult(ActivityResultContracts.CreateDocument("application/octet-stream")) { uri: Uri? ->
        if (uri != null) scope.launch {
            val temp = File(context.cacheDir, "plugin-export/${fileName()}")
            val r = pack(temp)
            if (r.ok) {
                val copied = withContext(Dispatchers.IO) {
                    runCatching { context.contentResolver.openOutputStream(uri)?.use { out -> temp.inputStream().use { it.copyTo(out) } } != null }.getOrDefault(false)
                }
                temp.delete()
                if (copied) store.showToast(context.getString(R.string.pcr_exported))
            } else notice = context.getString(R.string.pcr_fix_first, r.errors.firstOrNull()?.third ?: r.message)
        }
    }

    val issueTexts = issues.map { issueText(it.code) }
    // O que impede salvar: o aviso do campo ou o erro do motor (com a linha).
    val blockedText = issueTexts.firstOrNull() ?: report?.takeIf { !it.ok }?.let { it.errors.firstOrNull()?.third ?: it.message }
    Column(Modifier.fillMaxSize()) {
        CreatorTop(draft.name.ifBlank { stringResource(R.string.pcr_create) }, stringResource(R.string.pcr_drafts), onBack = {
            scope.launch { withContext(Dispatchers.IO) { PluginDraftStore.save(context.filesDir, draft) }; onBack() }
        })
        PreviewBox(preview, report, checking, issueTexts.firstOrNull())
        Row(Modifier.fillMaxWidth().weight(1f)) {
            Column(Modifier.weight(1f).fillMaxHeight().verticalScroll(rememberScrollState()).padding(start = 8.dp, end = 4.dp, bottom = 24.dp)) {
                when (tab) {
                    CreatorTab.PLUGIN -> PluginTab(draft, info, issues, ::update)
                    CreatorTab.PARAMS -> ParamsTab(draft, issues, ::update)
                    CreatorTab.CODE -> CodeTab(code, report, history, onCode = { v ->
                        history.edit(v); code = history.current
                        if (draft.shader != code.text) update(draft.copy(shader = code.text))
                    }, onHistory = {
                        code = history.current
                        if (draft.shader != code.text) update(draft.copy(shader = code.text))
                    })
                    CreatorTab.STACK -> StackTab(store, draft, info, ::update)
                    CreatorTab.SAVE -> SaveTab(
                        onInstall = {
                            if (blockedText != null) notice = context.getString(R.string.pcr_fix_first, blockedText)
                            else scope.launch {
                                val target = File(context.cacheDir, "plugin-creator/${draft.id}.aureaplugin")
                                val r = pack(target)
                                if (r.ok) PluginRuntime.beginInstall(Uri.fromFile(target))
                                else notice = context.getString(R.string.pcr_fix_first, r.errors.firstOrNull()?.third ?: r.message)
                            }
                        },
                        onExport = { runCatching { exporter.launch(fileName()) } },
                        onPublish = {
                            scope.launch {
                                val target = File(context.cacheDir, "plugin-publish/${fileName()}")
                                val r = pack(target)
                                if (r.ok) { PluginCreatorHandoff.pendingPublish = target; notice = context.getString(R.string.pcr_publish_ready) }
                                else notice = context.getString(R.string.pcr_fix_first, r.errors.firstOrNull()?.third ?: r.message)
                            }
                        },
                        onDelete = { deleting = true },
                    )
                }
            }
            TabColumn(tab, draft.isShader) { tab = it }
        }
    }
    notice?.let { text ->
        AureaAlert(title = text, showCancel = false, confirmLabel = stringResource(R.string.pcr_ok_button), onConfirm = { notice = null }, onDismiss = { notice = null })
    }
    if (deleting) AureaAlert(
        title = stringResource(R.string.pcr_delete_title), message = stringResource(R.string.pcr_delete_body),
        confirmLabel = stringResource(R.string.pcr_delete), destructive = true,
        onConfirm = { deleting = false; removed.set(true); PluginDraftStore.delete(context.filesDir, draft.folder); onBack() },
        onDismiss = { deleting = false },
    )
}

/** A coluna de ícones da direita (as abas do painel). */
@Composable
private fun TabColumn(tab: CreatorTab, shader: Boolean, onPick: (CreatorTab) -> Unit) {
    val tabs = if (shader) listOf(CreatorTab.PLUGIN, CreatorTab.PARAMS, CreatorTab.CODE, CreatorTab.SAVE)
    else listOf(CreatorTab.PLUGIN, CreatorTab.STACK, CreatorTab.SAVE)
    Column(Modifier.width(56.dp).fillMaxHeight().background(AureaColors.FxListSurface).padding(top = 6.dp),
        horizontalAlignment = Alignment.CenterHorizontally, verticalArrangement = Arrangement.spacedBy(4.dp)) {
        tabs.forEach { t ->
            val label = stringResource(t.label)
            val on = t == tab
            Column(Modifier.size(52.dp, 54.dp).clip(RoundedCornerShape(6.dp)).background(if (on) AureaColors.FxLowSurface else Color.Transparent)
                .semantics(mergeDescendants = true) { contentDescription = label; role = Role.Tab; selected = on }
                .tocavel(shrink = 1f) { onPick(t) }.testTag("pcr.tab.${t.tag}"),
                horizontalAlignment = Alignment.CenterHorizontally, verticalArrangement = Arrangement.Center) {
                CupertinoIcon(t.glyph, 19.dp, if (on) AureaColors.Accent else AureaColors.FxListIcon)
                Text(label, maxLines = 1, overflow = TextOverflow.Ellipsis,
                    style = AureaType.of(9.5f, color = if (on) AureaColors.Accent else AureaColors.FxTipText))
            }
        }
    }
}

@Composable
private fun PreviewBox(bitmap: Bitmap?, report: DraftReport?, checking: Boolean, issue: String?) {
    val okText = report?.takeIf { it.ok }?.let {
        if (it.ms > 0f) stringResource(R.string.pcr_ok, String.format(Locale.ROOT, "%.1f", it.ms)) else stringResource(R.string.pcr_ok_plain)
    }
    val status = when {
        checking -> stringResource(R.string.pcr_checking)
        issue != null -> issue
        report == null -> ""
        report.ok -> okText.orEmpty() + if (bitmap == null) " · " + stringResource(R.string.pcr_preview_none) else ""
        else -> report.errors.firstOrNull()?.let { e -> if (e.second > 0) stringResource(R.string.pcr_a11y_error, e.second, e.third) else e.third } ?: report.message
    }
    val bad = !checking && (issue != null || report?.ok == false)
    val previewLabel = stringResource(R.string.pcr_preview)
    Column(Modifier.fillMaxWidth().padding(horizontal = 10.dp)) {
        Box(Modifier.fillMaxWidth().heightIn(max = 210.dp).aspectRatio(16f / 9f).clip(RoundedCornerShape(8.dp)).background(Color(0xFF0B0E12))
            .semantics { contentDescription = previewLabel }.testTag("pcr.preview"), contentAlignment = Alignment.Center) {
            if (bitmap != null) Image(bitmap.asImageBitmap(), null, Modifier.fillMaxSize(), contentScale = ContentScale.Fit)
            else CupertinoIcon(CupertinoGlyph.WandStars, 28.dp, AureaColors.FxListIcon)
        }
        Text(status, Modifier.fillMaxWidth().padding(vertical = 5.dp).semantics { liveRegion = LiveRegionMode.Polite }.testTag("pcr.status"),
            maxLines = 2, overflow = TextOverflow.Ellipsis,
            style = AureaType.of(12f, color = if (bad) AureaColors.Warning else if (report?.ok == true) AureaColors.Success else AureaColors.FxTipText))
    }
}

// --- Linhas comuns -------------------------------------------------------------

/** Linha de texto do AM: rótulo à esquerda, campo na caixa baixa. */
@Composable
private fun CreatorTextRow(label: String, value: String, tag: String, mono: Boolean = false, lines: Int = 1, onChange: (String) -> Unit) {
    Row(Modifier.fillMaxWidth().heightIn(min = FxRow.List).padding(end = 8.dp, top = 3.dp, bottom = 3.dp), verticalAlignment = Alignment.CenterVertically) {
        AmLabel(label)
        BasicTextField(
            value, onChange, singleLine = lines == 1, minLines = lines, maxLines = if (lines == 1) 1 else 6,
            textStyle = TextStyle(fontSize = 14.sp, color = AureaColors.Text, fontFamily = if (mono) FontFamily.Monospace else FontFamily.Default,
                textDirection = if (mono) TextDirection.Ltr else TextDirection.Content),
            cursorBrush = SolidColor(AureaColors.Accent),
            keyboardOptions = if (mono) KeyboardOptions(capitalization = KeyboardCapitalization.None, keyboardType = KeyboardType.Ascii, autoCorrectEnabled = false)
            else KeyboardOptions.Default,
            modifier = Modifier.weight(1f).clip(RoundedCornerShape(5.dp)).background(AureaColors.FxLowSurface).padding(horizontal = 10.dp, vertical = 9.dp)
                .semantics { contentDescription = label }.testTag(tag),
        )
    }
}

private fun niceStep(range: Float): Float {
    val x = (abs(range) / 200f).toDouble().coerceAtLeast(1e-4)
    val e = floor(log10(x))
    val base = 10.0.pow(e)
    val m = x / base
    return ((if (m < 1.5) 1.0 else if (m < 3.5) 2.0 else if (m < 7.5) 5.0 else 10.0) * base).toFloat()
}

private fun fmt(v: Float, step: Float): String {
    val decimals = when { step >= 1f -> 0; step >= 0.1f -> 1; step >= 0.01f -> 2; else -> 3 }
    return String.format(Locale.getDefault(), "%.${decimals}f", v)
}

/** Linha de número do AM: rótulo · régua · caixa de valor (tocar abre o teclado). */
@Composable
private fun CreatorNumberRow(label: String, value: Float, lo: Float, hi: Float, tag: String, onChange: (Float) -> Unit) {
    val step = niceStep(hi - lo)
    var typing by remember { mutableStateOf(false) }
    Box(Modifier.fillMaxWidth().testTag(tag)) {
        PropertyRow(label, value, step, lo, hi, { fmt(it, step) }, false, {}, {}, { onChange(it) }, {}, onTapValue = { typing = true })
    }
    if (typing) NumberEntry(label, value) { v -> typing = false; if (v != null) onChange(v) }
}

@Composable
private fun NumberEntry(label: String, value: Float, onDone: (Float?) -> Unit) {
    var text by remember { mutableStateOf(TextFieldValue(String.format(Locale.ROOT, "%s", value.toString().removeSuffix(".0")), TextRange(0, 99))) }
    AureaAlert(
        title = label, confirmLabel = stringResource(R.string.pcr_ok_button),
        onConfirm = { onDone(text.text.replace(',', '.').trim().toFloatOrNull()?.takeIf { it.isFinite() }) },
        onDismiss = { onDone(null) },
        extra = {
            BasicTextField(text, { text = it }, singleLine = true,
                textStyle = TextStyle(fontSize = 17.sp, color = AureaColors.Text, textAlign = TextAlign.Center),
                cursorBrush = SolidColor(AureaColors.Accent),
                keyboardOptions = KeyboardOptions(keyboardType = KeyboardType.Decimal),
                modifier = Modifier.fillMaxWidth().clip(RoundedCornerShape(6.dp)).background(AureaColors.FxLowSurface).padding(10.dp)
                    .semantics { contentDescription = label }.testTag("pcr.keypad"))
        },
    )
}

@Composable
private fun IssueLine(text: String) {
    Text(text, Modifier.fillMaxWidth().padding(horizontal = 11.dp, vertical = 4.dp), style = AureaType.of(12f, color = AureaColors.Warning))
}

// --- Abas --------------------------------------------------------------------------

@OptIn(ExperimentalLayoutApi::class)
@Composable
private fun PluginTab(d: PluginDraft, info: CreatorInfo?, issues: List<DraftIssue>, update: (PluginDraft) -> Unit) {
    AmCard(stringResource(R.string.pcr_tab_plugin), tag = "pcr.card.plugin") {
        CreatorTextRow(stringResource(R.string.pcr_name), d.name, "pcr.name") { update(d.copy(name = it.take(64))) }
        CreatorTextRow(stringResource(R.string.pcr_id), d.id, "pcr.id", mono = true) { update(d.copy(id = it.lowercase(Locale.ROOT).filter { c -> c in 'a'..'z' || c in '0'..'9' || c in "._-" }.take(64))) }
        CreatorTextRow(stringResource(R.string.pcr_version), d.version, "pcr.version", mono = true) { update(d.copy(version = it.filter { c -> c.isDigit() || c == '.' }.take(17))) }
        CreatorTextRow(stringResource(R.string.pcr_author), d.author, "pcr.author") { update(d.copy(author = it.take(128))) }
        CreatorTextRow(stringResource(R.string.pcr_category), d.category, "pcr.category") { update(d.copy(category = it.take(32))) }
        CreatorTextRow(stringResource(R.string.pcr_description), d.description, "pcr.description", lines = 3) { update(d.copy(description = it.take(512))) }
        if (d.isShader) CreatorNumberRow(stringResource(R.string.pcr_margin), d.margin, 0f, 512f, "pcr.margin") { update(d.copy(margin = it.roundToInt().toFloat().coerceIn(0f, 4096f))) }
        Row(Modifier.fillMaxWidth().heightIn(min = FxRow.List), verticalAlignment = Alignment.CenterVertically) {
            AmLabel(stringResource(R.string.pcr_kind))
            Text(stringResource(if (d.isShader) R.string.pcr_kind_shader else R.string.pcr_kind_stack), Modifier.padding(horizontal = 8.dp),
                style = AureaType.of(13f, color = AureaColors.FxTipText))
        }
        issues.filter { it.index < 0 && it.field in setOf("name", "id", "version", "margin") }.forEach { IssueLine(issueText(it.code)) }
    }
    AmCard(stringResource(R.string.pcr_icon), tag = "pcr.card.icon") {
        FlowRow(Modifier.fillMaxWidth().padding(horizontal = 8.dp, vertical = 4.dp), horizontalArrangement = Arrangement.spacedBy(4.dp),
            verticalArrangement = Arrangement.spacedBy(4.dp)) {
            (info?.icons ?: listOf("wand")).forEach { name ->
                val on = d.icon == name
                Box(Modifier.size(44.dp).clip(RoundedCornerShape(6.dp)).background(if (on) AureaColors.FxLowSurface else Color.Transparent)
                    .semantics { contentDescription = name; role = Role.RadioButton; selected = on }
                    .tocavel(shrink = 1f) { update(d.copy(icon = name)) }.testTag("pcr.icon.$name"), contentAlignment = Alignment.Center) {
                    CupertinoIcon(pluginGlyph(name), 20.dp, if (on) AureaColors.Accent else AureaColors.Text)
                }
            }
        }
    }
}

private val TYPES = DraftParamType.entries

@Composable
private fun typeLabel(t: DraftParamType): String = stringResource(when (t) {
    DraftParamType.FLOAT -> R.string.pcr_type_float
    DraftParamType.INT -> R.string.pcr_type_int
    DraftParamType.BOOL -> R.string.pcr_type_bool
    DraftParamType.ENUM -> R.string.pcr_type_enum
    DraftParamType.COLOR -> R.string.pcr_type_color
    DraftParamType.ANGLE -> R.string.pcr_type_angle
    DraftParamType.POINT -> R.string.pcr_type_point
})

@Composable
private fun ParamsTab(d: PluginDraft, issues: List<DraftIssue>, update: (PluginDraft) -> Unit) {
    var colorFor by remember { mutableStateOf(-1) }
    fun set(i: Int, p: DraftParam) = update(d.copy(params = d.params.toMutableList().also { it[i] = p }))
    val typeNames = TYPES.map { typeLabel(it) }
    d.params.forEachIndexed { i, p ->
        AmCard("${p.label.ifBlank { p.id }} · ${typeLabel(p.type)}", tag = "pcr.param.$i") {
            CreatorTextRow(stringResource(R.string.pcr_param_id), p.id, "pcr.param.$i.id", mono = true) { set(i, p.copy(id = it.filter { c -> c.isLetterOrDigit() || c == '_' }.take(32))) }
            CreatorTextRow(stringResource(R.string.pcr_param_label), p.label, "pcr.param.$i.label") { set(i, p.copy(label = it.take(48))) }
            AmChoiceRow(stringResource(R.string.pcr_param_type), typeNames, TYPES.indexOf(p.type), "pcr.param.$i.type") { k ->
                val t = TYPES[k]
                val (lo, hi, def) = when (t) {
                    DraftParamType.INT -> Triple(0f, 100f, 10f)
                    DraftParamType.ANGLE -> Triple(-360f, 360f, 0f)
                    else -> Triple(0f, 1f, 0.5f)
                }
                set(i, p.copy(type = t, min = if (t.numeric) lo else p.min, max = if (t.numeric) hi else p.max,
                    def = if (t.numeric) def else 0f, options = if (t == DraftParamType.ENUM && p.options.isEmpty()) listOf("A", "B") else p.options))
            }
            when (p.type) {
                DraftParamType.FLOAT, DraftParamType.INT, DraftParamType.ANGLE -> {
                    val span = max(1f, abs(p.max - p.min)) * 4f
                    CreatorNumberRow(stringResource(R.string.pcr_min), p.min, p.min - span, p.min + span, "pcr.param.$i.min") { v ->
                        set(i, p.copy(min = if (p.type == DraftParamType.FLOAT) v else v.roundToInt().toFloat()))
                    }
                    CreatorNumberRow(stringResource(R.string.pcr_max), p.max, p.max - span, p.max + span, "pcr.param.$i.max") { v ->
                        set(i, p.copy(max = if (p.type == DraftParamType.FLOAT) v else v.roundToInt().toFloat()))
                    }
                    if (p.min < p.max) CreatorNumberRow(stringResource(R.string.pcr_default), p.def.coerceIn(p.min, p.max), p.min, p.max, "pcr.param.$i.default") { v ->
                        set(i, p.copy(def = if (p.type == DraftParamType.FLOAT) v else v.roundToInt().toFloat()))
                    }
                }
                DraftParamType.BOOL -> AmToggleRow(stringResource(R.string.pcr_default), p.def >= 0.5f, Modifier.testTag("pcr.param.$i.default")) { set(i, p.copy(def = if (it) 1f else 0f)) }
                DraftParamType.ENUM -> {
                    CreatorTextRow(stringResource(R.string.pcr_options), p.options.joinToString(", "), "pcr.param.$i.options") { text ->
                        set(i, p.copy(options = text.split(',').map { it.trim() }.filterIndexed { k, s -> s.isNotEmpty() || k == text.split(',').lastIndex }.take(32)))
                    }
                    if (p.options.any { it.isNotBlank() }) AmChoiceRow(stringResource(R.string.pcr_default), p.options.map { it.ifBlank { "—" } },
                        p.def.toInt().coerceIn(0, max(0, p.options.size - 1)), "pcr.param.$i.default") { set(i, p.copy(def = it.toFloat())) }
                }
                DraftParamType.COLOR -> AmColorRow(stringResource(R.string.pcr_default), Color(p.color[0], p.color[1], p.color[2], p.color.getOrElse(3) { 1f }),
                    tag = "pcr.param.$i.default") { colorFor = i }
                DraftParamType.POINT -> {
                    CreatorNumberRow("${stringResource(R.string.pcr_default)} X", p.point[0], -1f, 2f, "pcr.param.$i.x") { set(i, p.copy(point = listOf(it, p.point[1]))) }
                    CreatorNumberRow("${stringResource(R.string.pcr_default)} Y", p.point[1], -1f, 2f, "pcr.param.$i.y") { set(i, p.copy(point = listOf(p.point[0], it))) }
                }
            }
            issues.filter { it.index == i }.forEach { IssueLine(issueText(it.code)) }
            if (i > 0) AmNavRow(CupertinoGlyph.ArrowUp, stringResource(R.string.pcr_move_up), "pcr.param.$i.up", chevron = false) {
                update(d.copy(params = d.params.toMutableList().also { l -> l.add(i - 1, l.removeAt(i)) }))
            }
            AmNavRow(CupertinoGlyph.Trash, stringResource(R.string.pcr_param_remove), "pcr.param.$i.remove", danger = true, chevron = false) {
                update(d.copy(params = d.params.toMutableList().also { it.removeAt(i) }))
            }
        }
    }
    val base = stringResource(R.string.pcr_new_param)
    AmNavRow(CupertinoGlyph.Plus, stringResource(R.string.pcr_param_add), "pcr.param.add", chevron = false, enabled = d.params.size < PluginDraft.MAX_PARAMS) {
        var n = d.params.size + 1
        while (d.params.any { it.id == "$base$n" }) n++
        update(d.copy(params = d.params + DraftParam(id = "$base$n", label = "${base.replaceFirstChar { it.uppercase() }} $n", def = 0.5f)))
    }
    issues.filter { it.field == "params" }.forEach { IssueLine(issueText(it.code)) }
    if (colorFor in d.params.indices) {
        val p = d.params[colorFor]
        val initial = remember(colorFor) { p.color.toFloatArray() }
        ColorPickerSheet(initial = initial, withAlpha = true, onChange = { r, g, b, a ->
            val idx = colorFor
            if (idx in d.params.indices) set(idx, d.params[idx].copy(color = listOf(r, g, b, a)))
        }, onDone = { colorFor = -1 })
    }
}

@Composable
private fun CodeTab(code: TextFieldValue, report: DraftReport?, history: CodeHistory, onCode: (TextFieldValue) -> Unit, onHistory: () -> Unit) {
    val errors = report?.takeIf { !it.ok }?.errors.orEmpty()
    val errorLines = errors.filter { it.first == PluginDraft.SHADER_FILE && it.second > 0 }.map { it.second }.toSet()
    Row(Modifier.fillMaxWidth().padding(top = 6.dp), horizontalArrangement = Arrangement.spacedBy(6.dp)) {
        Box(Modifier.weight(1f)) {
            AmNavRow(CupertinoGlyph.ArrowUturnLeft, stringResource(R.string.pcr_undo), "pcr.code.undo", enabled = history.canUndo, chevron = false) { history.undo(); onHistory() }
        }
        Box(Modifier.weight(1f)) {
            AmNavRow(CupertinoGlyph.ArrowUturnRight, stringResource(R.string.pcr_redo), "pcr.code.redo", enabled = history.canRedo, chevron = false) { history.redo(); onHistory() }
        }
    }
    Text(stringResource(R.string.pcr_code_hint), Modifier.padding(horizontal = 8.dp, vertical = 4.dp), style = AureaType.of(12f, color = AureaColors.FxTipText))
    CodeEditor(code, errorLines, onCode)
    if (errors.isNotEmpty()) {
        Text(stringResource(R.string.pcr_errors), Modifier.padding(horizontal = 8.dp, vertical = 6.dp).semantics { heading() },
            style = AureaType.of(13f, FontWeight.SemiBold, color = AureaColors.Warning))
        errors.forEach { (file, line, text) ->
            val label = if (line > 0) stringResource(R.string.pcr_a11y_error, line, text) else text
            Text((if (file.isNotEmpty()) "$file · " else "") + label,
                Modifier.fillMaxWidth().clip(RoundedCornerShape(5.dp)).tocavel(enabled = line > 0, shrink = 1f) {
                    // Leva o cursor ao começo da linha do erro.
                    var at = 0
                    repeat(line - 1) { at = code.text.indexOf('\n', at).let { n -> if (n < 0) code.text.length else n + 1 } }
                    onCode(code.copy(selection = TextRange(at.coerceIn(0, code.text.length))))
                }.padding(horizontal = 8.dp, vertical = 6.dp).testTag("pcr.code.error.$line"),
                style = AureaType.of(12.5f, color = AureaColors.Text).merge(TextStyle(fontFamily = FontFamily.Monospace)))
        }
    }
}

private const val NEWLINE = '\n'

/** Editor de texto simples: monoespaçado, números de linha à esquerda e a linha do erro marcada. */
@Composable
private fun CodeEditor(value: TextFieldValue, errorLines: Set<Int>, onChange: (TextFieldValue) -> Unit) {
    val style = TextStyle(fontFamily = FontFamily.Monospace, fontSize = 13.sp, lineHeight = 19.sp, color = AureaColors.Text, textDirection = TextDirection.Ltr)
    val lines = value.text.count { it == '\n' } + 1
    val digits = lines.toString().length
    val a11y = stringResource(R.string.pcr_a11y_code)
    Row(Modifier.fillMaxWidth().heightIn(min = 260.dp).clip(RoundedCornerShape(6.dp)).background(Color(0xFF0B0E12)).padding(vertical = 8.dp)) {
        // Um texto só com as linhas "1", "2", "3"…: o mesmo espaço entre linhas do campo de código (textos
        // soltos de uma linha perdem o respiro de cima e de baixo e descolam das linhas).
        val numbers = androidx.compose.ui.text.buildAnnotatedString {
            for (n in 1..lines) {
                if (n > 1) append(NEWLINE)
                if (n in errorLines) withStyle(androidx.compose.ui.text.SpanStyle(color = AureaColors.Danger, background = AureaColors.Danger.copy(alpha = 0.22f))) { append(n.toString()) }
                else append(n.toString())
            }
        }
        Text(numbers, Modifier.width((14 + digits * 8).dp).padding(end = 6.dp).clearAndSetSemantics {},
            style = style.copy(color = AureaColors.FxTipText, textAlign = TextAlign.End))
        BasicTextField(
            value, onChange, textStyle = style, cursorBrush = SolidColor(AureaColors.Accent),
            keyboardOptions = KeyboardOptions(capitalization = KeyboardCapitalization.None, keyboardType = KeyboardType.Ascii, autoCorrectEnabled = false),
            modifier = Modifier.weight(1f).horizontalScroll(rememberScrollState()).padding(end = 8.dp)
                .semantics { contentDescription = a11y }.testTag("pcr.code"),
        )
    }
}

@Composable
private fun StackTab(store: EditorStore, d: PluginDraft, info: CreatorInfo?, update: (PluginDraft) -> Unit) {
    var adding by remember { mutableStateOf(false) }
    var colorFor by remember { mutableStateOf<Pair<Int, String>?>(null) }
    fun setStep(i: Int, s: DraftStep) = update(d.copy(stack = d.stack.toMutableList().also { it[i] = s }))
    Text(stringResource(R.string.pcr_stack_hint), Modifier.padding(horizontal = 8.dp, vertical = 4.dp), style = AureaType.of(12f, color = AureaColors.FxTipText))
    d.stack.forEachIndexed { i, step ->
        val fx = info?.stackable?.get(step.effect)
        val title = if (fx != null) effectDisplayName(fx.typeId, fx.name) else step.effect
        AmCard(title, tag = "pcr.step.$i") {
            if (fx != null) {
                val specs = remember(fx.typeId) { store.effectSpecs(fx.typeId) }
                fx.params.forEach { sp ->
                    val spec: EffectParam? = specs.firstOrNull { it.index == sp.index }
                    if (spec != null && !spec.hidden) StackParamRow(i, step, sp, spec, onSet = { values -> setStep(i, step.copy(values = step.values + (sp.id to values))) },
                        onColor = { colorFor = i to sp.id })
                }
            }
            if (i > 0) AmNavRow(CupertinoGlyph.ArrowUp, stringResource(R.string.pcr_move_up), "pcr.step.$i.up", chevron = false) {
                update(d.copy(stack = d.stack.toMutableList().also { l -> l.add(i - 1, l.removeAt(i)) }))
            }
            AmNavRow(CupertinoGlyph.Trash, stringResource(R.string.pcr_stack_remove), "pcr.step.$i.remove", danger = true, chevron = false) {
                update(d.copy(stack = d.stack.toMutableList().also { it.removeAt(i) }))
            }
        }
    }
    AmNavRow(CupertinoGlyph.Plus, stringResource(R.string.pcr_stack_add), "pcr.step.add", chevron = false, enabled = d.stack.size < PluginDraft.MAX_STACK) { adding = true }
    if (adding && info != null) StackPicker(store, info, onDismiss = { adding = false }) { key ->
        adding = false
        update(d.copy(stack = d.stack + DraftStep(key)))
    }
    colorFor?.let { (i, id) ->
        val step = d.stack.getOrNull(i)
        val fx = step?.let { info?.stackable?.get(it.effect) }
        if (step == null || fx == null) { colorFor = null; return@let }
        val spec = store.effectSpecs(fx.typeId).firstOrNull { s -> fx.params.firstOrNull { it.id == id }?.index == s.index }
        val linear = step.values[id] ?: spec?.defaultValue?.toList() ?: listOf(1f, 1f, 1f, 1f)
        val initial = remember(i, id) { FloatArray(4) { k -> if (k < 3) PluginDraft.linearToSrgb(linear.getOrElse(k) { 1f }) else linear.getOrElse(3) { 1f } } }
        ColorPickerSheet(initial = initial, withAlpha = true, onChange = { r, g, b, a ->
            val cur = d.stack.getOrNull(i) ?: return@ColorPickerSheet
            setStep(i, cur.copy(values = cur.values + (id to listOf(PluginDraft.srgbToLinear(r), PluginDraft.srgbToLinear(g), PluginDraft.srgbToLinear(b), a))))
        }, onDone = { colorFor = null })
    }
}

/** Uma linha de valor fixo de um embutido da pilha, pelo tipo do parâmetro dele. */
@Composable
private fun StackParamRow(i: Int, step: DraftStep, sp: StackableParam, spec: EffectParam, onSet: (List<Float>) -> Unit, onColor: () -> Unit) {
    val current = step.values[sp.id] ?: spec.defaultValue.toList()
    val tag = "pcr.step.$i.${sp.id}"
    when (spec.type) {
        ParamType.FLOAT, ParamType.INT, ParamType.ANGLE -> {
            val lo = min(spec.min, spec.max); val hi = max(spec.min, spec.max)
            CreatorNumberRow(spec.label, current.getOrElse(0) { 0f }.coerceIn(lo, hi), lo, hi, tag) { v ->
                onSet(listOf(if (spec.type == ParamType.FLOAT) v else v.roundToInt().toFloat()))
            }
        }
        ParamType.BOOL -> AmToggleRow(spec.label, current.getOrElse(0) { 0f } >= 0.5f, Modifier.testTag(tag)) { onSet(listOf(if (it) 1f else 0f)) }
        ParamType.ENUM -> if (spec.enumLabels.isNotEmpty()) AmChoiceRow(spec.label, spec.enumLabels,
            current.getOrElse(0) { 0f }.toInt().coerceIn(0, spec.enumLabels.size - 1), tag) { onSet(listOf(it.toFloat())) }
        ParamType.COLOR -> {
            val c = current
            AmColorRow(spec.label, Color(PluginDraft.linearToSrgb(c.getOrElse(0) { 1f }).coerceIn(0f, 1f),
                PluginDraft.linearToSrgb(c.getOrElse(1) { 1f }).coerceIn(0f, 1f), PluginDraft.linearToSrgb(c.getOrElse(2) { 1f }).coerceIn(0f, 1f),
                c.getOrElse(3) { 1f }.coerceIn(0f, 1f)), tag = tag, onClick = onColor)
        }
        ParamType.POINT2D -> {
            CreatorNumberRow("${spec.label} X", current.getOrElse(0) { 0f }, spec.min, spec.max, "$tag.x") { onSet(listOf(it, current.getOrElse(1) { 0f })) }
            CreatorNumberRow("${spec.label} Y", current.getOrElse(1) { 0f }, spec.min, spec.max, "$tag.y") { onSet(listOf(current.getOrElse(0) { 0f }, it)) }
        }
        else -> Unit
    }
}

/** Escolher um efeito do app para a pilha: busca e lista (só os que o motor aceita numa pilha). */
@Composable
private fun StackPicker(store: EditorStore, info: CreatorInfo, onDismiss: () -> Unit, onPick: (String) -> Unit) {
    var query by remember { mutableStateOf("") }
    val catalog = store.catalog
    AureaModalSheet(onDismiss = onDismiss) {
        Column(Modifier.fillMaxWidth().heightIn(max = 560.dp).padding(horizontal = 14.dp, vertical = 6.dp)) {
            val hint = stringResource(R.string.pcr_stack_search)
            BasicTextField(query, { query = it }, singleLine = true, textStyle = TextStyle(fontSize = 15.sp, color = AureaColors.Text),
                cursorBrush = SolidColor(AureaColors.Accent),
                modifier = Modifier.fillMaxWidth().clip(RoundedCornerShape(8.dp)).background(AureaColors.FxLowSurface).padding(12.dp)
                    .semantics { contentDescription = hint }.testTag("pcr.picker.search"),
                decorationBox = { inner -> Box { if (query.isEmpty()) Text(hint, style = AureaType.of(15f, color = AureaColors.FxTipText)); inner() } })
            // Os nomes dos efeitos ficam em inglês em todo idioma (como no navegador de efeitos);
            // a busca também acha pelo nome do motor e pela chave.
            val context = LocalContext.current
            val english = remember(context) {
                context.createConfigurationContext(android.content.res.Configuration(context.resources.configuration).apply { setLocale(Locale.ENGLISH) }).resources
            }
            val all = remember(info, catalog) {
                info.stackable.values.map { fx ->
                    val engineName = catalog.firstOrNull { it.typeId == fx.typeId }?.name ?: fx.name
                    Triple(fx, com.aurea.aurea.editor.panels.englishEffectName(fx.typeId, engineName, english), engineName)
                }.sortedBy { it.second.lowercase(Locale.ROOT) }
            }
            val rows = remember(query, all) {
                val q = query.trim().lowercase(Locale.ROOT)
                all.filter { (fx, shown, engineName) -> q.isEmpty() || shown.lowercase(Locale.ROOT).contains(q) || engineName.lowercase(Locale.ROOT).contains(q) || fx.key.contains(q) }
                    .map { it.first to it.second }
            }
            LazyColumn(Modifier.fillMaxWidth().padding(top = 6.dp).testTag("pcr.picker")) {
                items(rows, key = { it.first.key }) { (fx, shown) ->
                    Row(Modifier.fillMaxWidth().heightIn(min = 48.dp).semantics(mergeDescendants = true) { role = Role.Button }
                        .tocavel(shrink = 1f) { onPick(fx.key) }.padding(horizontal = 6.dp).testTag("pcr.picker.${fx.key}"),
                        verticalAlignment = Alignment.CenterVertically) {
                        Text(shown, Modifier.weight(1f), maxLines = 1, overflow = TextOverflow.Ellipsis, style = AureaType.of(15f))
                    }
                }
            }
        }
    }
}

@Composable
private fun SaveTab(onInstall: () -> Unit, onExport: () -> Unit, onPublish: () -> Unit, onDelete: () -> Unit) {
    AmCard(stringResource(R.string.pcr_tab_save), tag = "pcr.card.save") {
        AmNavRow(CupertinoGlyph.ArrowDownToLine, stringResource(R.string.pcr_install), "pcr.install", onClick = onInstall)
        AmNavRow(CupertinoGlyph.SquareArrowUp, stringResource(R.string.pcr_export), "pcr.export", onClick = onExport)
        AmNavRow(CupertinoGlyph.Person3, stringResource(R.string.pcr_publish), "pcr.publish", onClick = onPublish)
        AmNavRow(CupertinoGlyph.Trash, stringResource(R.string.pcr_delete), "pcr.delete", danger = true, chevron = false, onClick = onDelete)
        Text(stringResource(R.string.pcr_security), Modifier.padding(horizontal = 11.dp, vertical = 8.dp), style = AureaType.of(12f, color = AureaColors.FxTipText))
    }
}
