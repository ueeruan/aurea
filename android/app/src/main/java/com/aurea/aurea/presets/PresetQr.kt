package com.aurea.aurea.presets

import android.content.Intent
import android.net.Uri
import androidx.activity.compose.rememberLauncherForActivityResult
import androidx.activity.result.PickVisualMediaRequest
import androidx.activity.result.contract.ActivityResultContracts
import androidx.compose.foundation.Canvas
import androidx.compose.foundation.background
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.aspectRatio
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.height
import androidx.compose.foundation.layout.heightIn
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.size
import androidx.compose.foundation.layout.width
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.foundation.text.BasicTextField
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.rememberCoroutineScope
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.clip
import androidx.compose.ui.geometry.Offset
import androidx.compose.ui.geometry.Size
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.graphics.SolidColor
import androidx.compose.ui.platform.LocalClipboardManager
import androidx.compose.ui.platform.LocalContext
import androidx.compose.ui.platform.testTag
import androidx.compose.ui.res.stringResource
import androidx.compose.ui.semantics.LiveRegionMode
import androidx.compose.ui.semantics.Role
import androidx.compose.ui.semantics.contentDescription
import androidx.compose.ui.semantics.heading
import androidx.compose.ui.semantics.liveRegion
import androidx.compose.ui.semantics.semantics
import androidx.compose.ui.text.AnnotatedString
import androidx.compose.ui.text.TextStyle
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.text.style.TextAlign
import androidx.compose.ui.text.style.TextOverflow
import androidx.compose.ui.unit.dp
import androidx.compose.ui.unit.sp
import com.aurea.aurea.R
import com.aurea.aurea.community.saveDownloadedPreset
import com.aurea.aurea.conta.ContaViewModel
import com.aurea.aurea.state.EditorStore
import com.aurea.aurea.ui.ds.AureaAlert
import com.aurea.aurea.ui.ds.AureaModalSheet
import com.aurea.aurea.ui.theme.AureaColors
import com.aurea.aurea.ui.theme.AureaType
import com.aurea.aurea.ui.theme.CupertinoGlyph
import com.aurea.aurea.ui.theme.CupertinoIcon
import com.aurea.aurea.ui.theme.tocavel
import com.google.zxing.BarcodeFormat
import com.google.zxing.EncodeHintType
import com.google.zxing.qrcode.QRCodeWriter
import com.google.zxing.qrcode.decoder.ErrorCorrectionLevel
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.launch
import kotlinx.coroutines.withContext
import kotlin.math.floor
import kotlin.math.min

/**
 * 1.1.5 — presets por QR, o estado que qualquer tela pede (par do
 * `PresetQrCenter` do iOS): mostrar o QR de um preset da pessoa, abrir o leitor
 * e o link `aurea://preset/<id>` (ou `https://…/p/<id>`) que chegou de fora.
 * [PresetQrHost] (AureaApp) desenha as folhas e o aviso de adicionar.
 */
object PresetQr {
    /** O preset da pessoa cujo QR está na tela. */
    var sharing by mutableStateOf<PresetEntry?>(null)
    /** A folha "Ler QR de preset" está aberta. */
    var receiving by mutableStateOf(false)
    /** Id lido/recebido: baixar e perguntar se entra em "Meus presets". */
    var pendingId by mutableStateOf<String?>(null)

    /** MainActivity: o link de fora (só os links do app; um código solto não é link). */
    fun openLink(link: String?): Boolean {
        val id = PresetShareLink.idFrom(link, allowBareId = false) ?: return false
        sharing = null
        receiving = false
        pendingId = id
        return true
    }
}

/** O tipo do Worker ("effects"…) no tipo da biblioteca. */
internal fun presetKindOf(kind: String): PresetKind? = when (kind) {
    "effects" -> PresetKind.Effects
    "text" -> PresetKind.Text
    "animation" -> PresetKind.Animation
    "caption" -> PresetKind.Caption
    "curve" -> PresetKind.Curve
    else -> null
}

/** As folhas e o aviso dos presets por QR (AureaApp: vale na Home e no editor). */
@Composable
fun PresetQrHost(store: EditorStore) {
    PresetQr.sharing?.let { entry -> PresetShareSheet(store, entry) { PresetQr.sharing = null } }
    if (PresetQr.receiving) PresetReceiveSheet(store, onDismiss = { PresetQr.receiving = false }) { id ->
        PresetQr.receiving = false
        PresetQr.pendingId = id
    }
    PresetQr.pendingId?.let { id -> PresetImportDialog(store, id) { PresetQr.pendingId = null } }
}

/** O QR desenhado módulo a módulo (nítido em qualquer tela; fundo branco com margem). */
@Composable
internal fun PresetQrCode(text: String, modifier: Modifier) {
    val matrix = remember(text) {
        runCatching {
            QRCodeWriter().encode(text, BarcodeFormat.QR_CODE, 0, 0, mapOf(
                EncodeHintType.ERROR_CORRECTION to ErrorCorrectionLevel.M,
                EncodeHintType.MARGIN to 0,
                EncodeHintType.CHARACTER_SET to "UTF-8",
            ))
        }.getOrNull()
    }
    Canvas(modifier.clip(RoundedCornerShape(12.dp)).background(Color.White).padding(14.dp)) {
        val m = matrix ?: return@Canvas
        val cell = floor(min(size.width / m.width, size.height / m.height))
        if (cell <= 0f) return@Canvas
        val ox = (size.width - cell * m.width) / 2f
        val oy = (size.height - cell * m.height) / 2f
        for (y in 0 until m.height) for (x in 0 until m.width) {
            if (m[x, y]) drawRect(Color.Black, Offset(ox + x * cell, oy + y * cell), Size(cell, cell))
        }
    }
}

@Composable
private fun PresetShareSheet(store: EditorStore, entry: PresetEntry, onDismiss: () -> Unit) {
    val context = LocalContext.current
    val clipboard = LocalClipboardManager.current
    var result by remember(entry.key) { mutableStateOf<PresetShareResult?>(null) }
    var copied by remember(entry.key) { mutableStateOf(false) }   // o toast sairia atrás da folha
    var failure by remember(entry.key) { mutableStateOf<String?>(null) }
    LaunchedEffect(entry.key) {
        val json = store.presets.jsonOf(entry)
        if (json == null || !PresetShareApi.shareable(json)) {
            failure = context.getString(R.string.pqr_invalid); return@LaunchedEffect
        }
        val token = ContaViewModel.tokenGuardado(context)
        if (token.isNullOrEmpty()) {
            failure = context.getString(R.string.pqr_login_needed); return@LaunchedEffect
        }
        runCatching { withContext(Dispatchers.IO) { PresetShareApi.publish(token, json) } }
            .onSuccess { result = it }
            .onFailure {
                failure = context.getString(when ((it as? PresetShareFailure)?.code) {
                    "rate_limited", "share_quota" -> R.string.pqr_too_many
                    "unauthorized" -> R.string.pqr_login_needed
                    "invalid_preset", "preset_too_large" -> R.string.pqr_invalid
                    else -> R.string.pqr_error
                })
            }
    }
    AureaModalSheet(onDismiss = onDismiss) {
        Column(
            Modifier.fillMaxWidth().padding(horizontal = 20.dp).padding(bottom = 20.dp).testTag("presetQr.share"),
            horizontalAlignment = Alignment.CenterHorizontally,
            verticalArrangement = Arrangement.spacedBy(12.dp),
        ) {
            Text(stringResource(R.string.pqr_share_title), modifier = Modifier.semantics { heading() },
                style = AureaType.TitleSmall.merge(TextStyle(color = AureaColors.Text)))
            Text(entry.name, maxLines = 1, overflow = TextOverflow.Ellipsis,
                style = AureaType.Base.merge(TextStyle(fontSize = 14.sp, color = AureaColors.Muted)))
            val ready = result
            when {
                ready != null -> {
                    val qrLabel = stringResource(R.string.pqr_qr_a11y, entry.name)
                    PresetQrCode(ready.url, Modifier.size(248.dp).semantics { contentDescription = qrLabel }.testTag("presetQr.code"))
                    Text(ready.url, maxLines = 2, textAlign = TextAlign.Center,
                        style = AureaType.Base.merge(TextStyle(fontSize = 12.sp, color = AureaColors.Muted)))
                    Row(horizontalArrangement = Arrangement.spacedBy(10.dp)) {
                        QrButton(CupertinoGlyph.DocOnDoc, stringResource(if (copied) R.string.pqr_link_copied else R.string.pqr_copy_link), "presetQr.copy") {
                            clipboard.setText(AnnotatedString(ready.url))
                            copied = true
                        }
                        QrButton(CupertinoGlyph.SquareArrowUp, stringResource(R.string.pqr_share_link), "presetQr.send") {
                            runCatching {
                                context.startActivity(Intent.createChooser(Intent(Intent.ACTION_SEND).setType("text/plain")
                                    .putExtra(Intent.EXTRA_TEXT, ready.url), context.getString(R.string.pqr_share_link)))
                            }.onFailure { store.showToast(context.getString(R.string.pqr_error)) }
                        }
                    }
                    Text(stringResource(R.string.pqr_share_hint), textAlign = TextAlign.Center,
                        style = AureaType.Base.merge(TextStyle(fontSize = 12.5.sp, lineHeight = 17.sp, color = AureaColors.Muted)))
                }
                failure != null -> Text(failure.orEmpty(), textAlign = TextAlign.Center, modifier = Modifier.padding(vertical = 24.dp),
                    style = AureaType.Base.merge(TextStyle(fontSize = 14.sp, color = AureaColors.Text)))
                else -> Text(stringResource(R.string.pqr_uploading), modifier = Modifier.padding(vertical = 40.dp),
                    style = AureaType.Base.merge(TextStyle(fontSize = 14.sp, color = AureaColors.Muted)))
            }
        }
    }
}

@Composable
private fun PresetReceiveSheet(store: EditorStore, onDismiss: () -> Unit, onId: (String) -> Unit) {
    val context = LocalContext.current
    val scope = rememberCoroutineScope()
    var typed by remember { mutableStateOf("") }
    // O aviso fica dentro da folha: um toast sairia atrás dela.
    var notPreset by remember { mutableStateOf(false) }
    val accept = { text: String ->
        val id = PresetShareLink.idFrom(text)
        if (id != null) { notPreset = false; onId(id) } else notPreset = true
    }
    val pickImage = rememberLauncherForActivityResult(ActivityResultContracts.PickVisualMedia()) { uri: Uri? ->
        if (uri != null) scope.launch {
            val text = withContext(Dispatchers.IO) { decodeQrFromImage(context, uri) }
            if (text == null) notPreset = true else accept(text)
        }
    }
    AureaModalSheet(onDismiss = onDismiss) {
        Column(
            Modifier.fillMaxWidth().padding(horizontal = 20.dp).padding(bottom = 20.dp).testTag("presetQr.scan"),
            horizontalAlignment = Alignment.CenterHorizontally,
            verticalArrangement = Arrangement.spacedBy(12.dp),
        ) {
            Text(stringResource(R.string.pqr_scan_title), modifier = Modifier.semantics { heading() },
                style = AureaType.TitleSmall.merge(TextStyle(color = AureaColors.Text)))
            if (presetQrCameraAvailable) {
                Text(stringResource(R.string.pqr_scan_hint), textAlign = TextAlign.Center,
                    style = AureaType.Base.merge(TextStyle(fontSize = 13.sp, color = AureaColors.Muted)))
                PresetQrCameraView(
                    Modifier.fillMaxWidth().aspectRatio(1f).heightIn(max = 320.dp).clip(RoundedCornerShape(16.dp))
                        .background(Color.Black).testTag("presetQr.camera"),
                ) { accept(it) }
            }
            QrButton(CupertinoGlyph.Photo, stringResource(R.string.pqr_from_image), "presetQr.image") {
                pickImage.launch(PickVisualMediaRequest(ActivityResultContracts.PickVisualMedia.ImageOnly))
            }
            Row(Modifier.fillMaxWidth(), verticalAlignment = Alignment.CenterVertically, horizontalArrangement = Arrangement.spacedBy(8.dp)) {
                val pasteLabel = stringResource(R.string.pqr_paste_hint)
                Box(
                    Modifier.weight(1f).height(44.dp).clip(RoundedCornerShape(10.dp)).background(AureaColors.Chip).padding(horizontal = 12.dp),
                    contentAlignment = Alignment.CenterStart,
                ) {
                    if (typed.isEmpty()) Text(pasteLabel, maxLines = 1,
                        style = AureaType.Base.merge(TextStyle(fontSize = 13.5.sp, color = AureaColors.Muted)))
                    BasicTextField(
                        typed, onValueChange = { typed = it.take(512); notPreset = false }, singleLine = true,
                        cursorBrush = SolidColor(AureaColors.Accent),
                        textStyle = AureaType.Base.merge(TextStyle(fontSize = 13.5.sp, color = AureaColors.Text)),
                        modifier = Modifier.fillMaxWidth().semantics { contentDescription = pasteLabel }.testTag("presetQr.paste"),
                    )
                }
                QrButton(null, stringResource(R.string.pqr_open), "presetQr.open", enabled = typed.isNotBlank()) { accept(typed) }
            }
            if (notPreset) Text(stringResource(R.string.pqr_not_preset), textAlign = TextAlign.Center,
                style = AureaType.Base.merge(TextStyle(fontSize = 13.sp, color = AureaColors.LightDanger)),
                modifier = Modifier.semantics { liveRegion = LiveRegionMode.Polite }.testTag("presetQr.warning"))
        }
    }
}

@Composable
private fun PresetImportDialog(store: EditorStore, id: String, onDone: () -> Unit) {
    val context = LocalContext.current
    var preset by remember(id) { mutableStateOf<SharedPreset?>(null) }
    var failure by remember(id) { mutableStateOf<String?>(null) }
    LaunchedEffect(id) {
        runCatching { withContext(Dispatchers.IO) { PresetShareApi.fetch(id) } }
            .onSuccess { preset = it }
            .onFailure {
                failure = context.getString(when ((it as? PresetShareFailure)?.code) {
                    "not_found" -> R.string.pqr_not_found
                    "invalid_preset" -> R.string.pqr_invalid
                    "rate_limited" -> R.string.pqr_too_many
                    else -> R.string.pqr_fetch_error
                })
            }
    }
    val ready = preset
    when {
        ready != null -> {
            val kind = presetKindOf(ready.kind)
            val name = ready.name.ifBlank { context.getString(R.string.panel_presets) }
            AureaAlert(
                title = stringResource(R.string.pqr_add_title),
                message = stringResource(R.string.pqr_add_message, name, kind?.let { stringResource(it.label) } ?: ready.kind),
                confirmLabel = stringResource(R.string.pqr_add_confirm),
                onConfirm = {
                    val ok = runCatching { saveDownloadedPreset(store, ready.json, name) }.getOrDefault(false)
                    store.showToast(if (ok) context.getString(R.string.pqr_added, name) else context.getString(R.string.pqr_invalid))
                },
                onDismiss = onDone,
            )
        }
        failure != null -> AureaAlert(title = failure.orEmpty(), showCancel = false, onConfirm = {}, onDismiss = onDone)
        else -> AureaAlert(
            title = stringResource(R.string.pqr_loading),
            showCancel = false,
            confirmLabel = stringResource(R.string.common_cancel),
            onConfirm = {},
            onDismiss = onDone,
        )
    }
}

/** Botão de pílula das folhas do QR (alvo de 44 dp, rótulo = acessibilidade). */
@Composable
private fun QrButton(glyph: Char?, label: String, tag: String, enabled: Boolean = true, onClick: () -> Unit) {
    Row(
        Modifier.height(44.dp).clip(RoundedCornerShape(12.dp))
            .background(if (enabled) AureaColors.AccentDim else AureaColors.Chip)
            .semantics { contentDescription = label }
            .testTag(tag)
            .tocavel(enabled = enabled, role = Role.Button, onClick = onClick)
            .padding(horizontal = 14.dp),
        verticalAlignment = Alignment.CenterVertically,
    ) {
        if (glyph != null) {
            CupertinoIcon(glyph, 17.dp, if (enabled) AureaColors.Accent else AureaColors.Muted)
            Box(Modifier.width(8.dp))
        }
        Text(label, maxLines = 1, style = AureaType.Base.merge(TextStyle(fontSize = 13.5.sp, fontWeight = FontWeight.W600,
            color = if (enabled) AureaColors.Accent else AureaColors.Muted)))
    }
}
