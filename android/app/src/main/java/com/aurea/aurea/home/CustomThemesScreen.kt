package com.aurea.aurea.home

import android.content.ClipData
import android.content.Context
import android.content.Intent
import android.graphics.BitmapFactory
import android.os.Build
import android.widget.Toast
import androidx.activity.compose.BackHandler
import androidx.activity.compose.rememberLauncherForActivityResult
import androidx.activity.result.PickVisualMediaRequest
import androidx.activity.result.contract.ActivityResultContracts
import androidx.compose.foundation.Image
import androidx.compose.foundation.background
import androidx.compose.foundation.border
import androidx.compose.foundation.clickable
import androidx.compose.foundation.horizontalScroll
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.BoxScope
import androidx.compose.foundation.layout.Column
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
import androidx.compose.foundation.layout.widthIn
import androidx.compose.foundation.rememberScrollState
import androidx.compose.foundation.shape.CircleShape
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.foundation.verticalScroll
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
import androidx.compose.ui.draw.BlurredEdgeTreatment
import androidx.compose.ui.draw.blur
import androidx.compose.ui.draw.clip
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.graphics.ImageBitmap
import androidx.compose.ui.graphics.asImageBitmap
import androidx.compose.ui.graphics.toArgb
import androidx.compose.ui.layout.ContentScale
import androidx.compose.ui.platform.LocalConfiguration
import androidx.compose.ui.platform.LocalContext
import androidx.compose.ui.platform.testTag
import androidx.compose.ui.res.stringResource
import androidx.compose.ui.semantics.Role
import androidx.compose.ui.semantics.clearAndSetSemantics
import androidx.compose.ui.semantics.contentDescription
import androidx.compose.ui.semantics.selected
import androidx.compose.ui.semantics.semantics
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.text.style.TextOverflow
import androidx.compose.ui.unit.Dp
import androidx.compose.ui.unit.dp
import androidx.compose.ui.window.Dialog
import androidx.compose.ui.window.DialogProperties
import androidx.core.content.FileProvider
import com.aurea.aurea.R
import com.aurea.aurea.state.EditorStore
import com.aurea.aurea.ui.ds.AnchoredMenu
import com.aurea.aurea.ui.ds.AureaAlert
import com.aurea.aurea.ui.ds.AureaDialogField
import com.aurea.aurea.ui.ds.AureaNamePrompt
import com.aurea.aurea.ui.ds.AureaSlider
import com.aurea.aurea.ui.ds.ColorPickerSheet
import com.aurea.aurea.ui.ds.MenuEntry
import com.aurea.aurea.ui.theme.AureaColors
import com.aurea.aurea.ui.theme.AureaPalette
import com.aurea.aurea.ui.theme.AureaType
import com.aurea.aurea.ui.theme.CupertinoGlyph
import com.aurea.aurea.ui.theme.CupertinoIcon
import com.aurea.aurea.ui.theme.CustomTheme
import com.aurea.aurea.ui.theme.CustomThemeCodec
import com.aurea.aurea.ui.theme.CustomThemeStore
import com.aurea.aurea.ui.theme.ThemeContrast
import com.aurea.aurea.ui.theme.tocavel
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.launch
import kotlinx.coroutines.withContext
import java.io.File

// =============================================================================
// F13 (1.2.0): Ajustes › Geral › Tema › Temas personalizados (par do
// CustomThemesView.swift). Criar, editar, renomear, apagar, trocar, exportar e
// importar temas próprios; o editor mostra a prévia ao vivo, confere o
// contraste (ThemeContrast) e oferece "Ajustar contraste". Temas para todos.
// =============================================================================

/** Bolinha do tema: o fundo da base, a primária no meio e a secundária no canto. */
@Composable
internal fun CustomThemeSwatch(theme: CustomTheme, size: Dp, selected: Boolean) {
    val base = AureaPalette.of(theme.base)
    Box(
        Modifier.size(size).clip(CircleShape).background(base.background)
            .border(if (selected) 3.dp else 1.dp, if (selected) AureaColors.LightAccentInk else AureaColors.LightDivider, CircleShape),
    ) {
        Box(Modifier.align(Alignment.Center).size(size * 0.41f).clip(CircleShape).background(Color(theme.primary)))
        Box(Modifier.align(Alignment.BottomEnd).padding(size * 0.12f).size(size * 0.23f).clip(CircleShape).background(Color(theme.secondary)))
    }
}

private fun toast(context: Context, text: String) = Toast.makeText(context, text, Toast.LENGTH_SHORT).show()

@Composable
internal fun CustomThemesScreen(store: EditorStore, vm: HomeViewModel, onDismiss: () -> Unit) {
    val context = LocalContext.current
    val scope = rememberCoroutineScope()
    LaunchedEffect(Unit) { CustomThemeStore.load(context) }
    // A gaveta de Ajustes fica aberta enquanto esta tela existe (o seletor de imagem pausa o app).
    androidx.compose.runtime.DisposableEffect(Unit) {
        HomeDrawerHold.count += 1
        onDispose { HomeDrawerHold.count -= 1 }
    }
    val themes = CustomThemeStore.themes
    val current = AureaColors.palette.id
    var editing by remember { mutableStateOf<CustomTheme?>(null) }
    var creating by remember { mutableStateOf(false) }
    var renaming by remember { mutableStateOf<CustomTheme?>(null) }
    var deleting by remember { mutableStateOf<CustomTheme?>(null) }
    var menuFor by remember { mutableStateOf<String?>(null) }
    val defaultName = stringResource(R.string.theme_custom_default_name)
    val importedText = stringResource(R.string.theme_custom_imported, "%s")
    val importFailed = stringResource(R.string.theme_custom_import_failed)
    val importFixed = stringResource(R.string.theme_custom_fixed)
    val exportFailed = stringResource(R.string.theme_custom_export_failed)
    val shareTitle = stringResource(R.string.theme_custom_share_title)

    val importer = rememberLauncherForActivityResult(ActivityResultContracts.OpenDocument()) { uri ->
        if (uri != null) scope.launch {
            // Ler, decodificar e regravar a imagem fora da linha principal; guardar nela.
            val taken = CustomThemeStore.takenIds()
            val result = withContext(Dispatchers.IO) { CustomThemeStore.prepareImport(context, uri, taken, defaultName) }
            if (result == null) toast(context, importFailed)
            else {
                val saved = CustomThemeStore.save(context, result.theme)
                toast(context, importedText.replace("%s", saved.name) + if (result.adjusted) " $importFixed" else "")
            }
        }
    }

    fun export(theme: CustomTheme) = scope.launch {
        val file = withContext(Dispatchers.IO) {
            val json = CustomThemeStore.exportJson(context, theme) ?: return@withContext null
            runCatching {
                val dir = File(context.filesDir, "exports/themes").apply { mkdirs() }
                val safe = theme.name.replace(Regex("[^\\p{L}\\p{N} _-]"), "").trim().ifEmpty { "Aurea" }
                File(dir, "$safe.${CustomThemeCodec.EXTENSION}").apply { writeText(json, Charsets.UTF_8) }
            }.getOrNull()
        }
        if (file == null) { toast(context, exportFailed); return@launch }
        runCatching {
            val uri = FileProvider.getUriForFile(context, "${context.packageName}.exports", file)
            val send = Intent(Intent.ACTION_SEND).setType("application/json")
                .putExtra(Intent.EXTRA_STREAM, uri)
                .putExtra(Intent.EXTRA_TITLE, file.name)
                .addFlags(Intent.FLAG_GRANT_READ_URI_PERMISSION)
            send.clipData = ClipData.newRawUri(file.name, uri)
            context.startActivity(Intent.createChooser(send, shareTitle))
        }.onFailure { toast(context, exportFailed) }
    }

    Dialog(onDismissRequest = onDismiss, properties = DialogProperties(usePlatformDefaultWidth = false)) {
        BackHandler(onBack = onDismiss)
        Box(Modifier.fillMaxSize().background(AureaColors.HomeDrawer)) {
            Column(Modifier.fillMaxSize().safeDrawingPadding().testTag("settings.theme.custom.screen")) {
                SettingsHeader(stringResource(R.string.theme_custom_title), onDismiss, tag = "settings.theme.custom.header", back = true)
                Column(
                    Modifier.weight(1f).fillMaxWidth().verticalScroll(rememberScrollState()).padding(horizontal = 12.dp, vertical = 10.dp),
                    verticalArrangement = Arrangement.spacedBy(16.dp),
                ) {
                    GroupNote(stringResource(R.string.theme_custom_intro))
                    Column {
                        GroupHeader(stringResource(R.string.theme_custom_mine))
                        Group {
                            if (themes.isEmpty()) GroupNote(stringResource(R.string.theme_custom_empty))
                            themes.forEachIndexed { index, theme ->
                                if (index > 0) GroupDivider()
                                val on = theme.themeId == current
                                val inUse = stringResource(R.string.theme_custom_in_use)
                                val moreLabel = stringResource(R.string.theme_custom_more, theme.name)
                                Row(
                                    Modifier.fillMaxWidth().heightIn(min = 56.dp).testTag("settings.theme.item.${theme.id}")
                                        .semantics(mergeDescendants = true) { selected = on }
                                        .clickable(role = Role.Button) { vm.changeTheme(theme.themeId) }
                                        .padding(start = 15.dp, top = 6.dp, bottom = 6.dp),
                                    verticalAlignment = Alignment.CenterVertically,
                                ) {
                                    CustomThemeSwatch(theme, 38.dp, on)
                                    Spacer(Modifier.width(12.dp))
                                    Column(Modifier.weight(1f)) {
                                        Text(theme.name, style = OmegaHomeType.DrawerLabel, maxLines = 1, overflow = TextOverflow.Ellipsis)
                                        if (on) Text(inUse, style = OmegaHomeType.DrawerNote.copy(color = AureaColors.LightAccentInk))
                                    }
                                    Box {
                                        Box(
                                            Modifier.size(48.dp).testTag("settings.theme.item.${theme.id}.more")
                                                .semantics { contentDescription = moreLabel }
                                                .clickable(role = Role.Button) { menuFor = theme.id },
                                            contentAlignment = Alignment.Center,
                                        ) { CupertinoIcon(CupertinoGlyph.Ellipsis, 18.dp, AureaColors.LightTextMuted) }
                                        AnchoredMenu(
                                            expanded = menuFor == theme.id,
                                            onDismiss = { menuFor = null },
                                            alignEnd = true,
                                            tag = "settings.theme.item.${theme.id}.menu",
                                            entries = listOf(
                                                MenuEntry.Item(stringResource(R.string.theme_custom_edit), glyph = CupertinoGlyph.Paintbrush,
                                                    tag = "settings.theme.item.edit") { menuFor = null; creating = false; editing = theme },
                                                MenuEntry.Item(stringResource(R.string.common_rename), glyph = CupertinoGlyph.Pencil,
                                                    tag = "settings.theme.item.rename") { menuFor = null; renaming = theme },
                                                MenuEntry.Item(stringResource(R.string.theme_custom_export), glyph = CupertinoGlyph.SquareArrowUp,
                                                    tag = "settings.theme.item.export") { menuFor = null; export(theme) },
                                                MenuEntry.Item(stringResource(R.string.common_delete), glyph = CupertinoGlyph.Trash, destructive = true,
                                                    tag = "settings.theme.item.delete") { menuFor = null; deleting = theme },
                                            ),
                                        )
                                    }
                                }
                            }
                        }
                    }
                    Group {
                        TileRow(leading = { CupertinoIcon(CupertinoGlyph.Plus, 22.dp, AureaColors.LightText) },
                            title = stringResource(R.string.theme_custom_create), tag = "settings.theme.create",
                            onClick = {
                                val base = AureaPalette.all.firstOrNull { it.id == current } ?: CustomThemeStore.find(current)?.let { AureaPalette.of(it.base) } ?: AureaPalette.standard
                                creating = true
                                editing = CustomTheme(
                                    id = CustomThemeCodec.newId(CustomThemeStore.takenIds()), name = defaultName, base = base.id,
                                    primary = base.accent.toArgb(), secondary = base.brand.toArgb(),
                                )
                            })
                        GroupDivider()
                        TileRow(leading = { CupertinoIcon(CupertinoGlyph.ArrowDownToLine, 22.dp, AureaColors.LightText) },
                            title = stringResource(R.string.theme_custom_import), tag = "settings.theme.import",
                            onClick = { importer.launch(arrayOf("*/*")) })
                    }
                    Spacer(Modifier.height(12.dp))
                }
            }
        }
        renaming?.let { theme ->
            AureaNamePrompt(stringResource(R.string.common_rename), theme.name, onConfirm = { CustomThemeStore.rename(context, theme.id, it) },
                onDismiss = { renaming = null })
        }
        deleting?.let { theme ->
            AureaAlert(
                title = stringResource(R.string.theme_custom_delete_title),
                message = stringResource(R.string.theme_custom_delete_message),
                confirmLabel = stringResource(R.string.common_delete),
                destructive = true,
                onConfirm = {
                    deleting = null
                    CustomThemeStore.delete(context, theme.id)?.let { base -> vm.changeTheme(base) }
                },
                onDismiss = { deleting = null },
            )
        }
        editing?.let { theme ->
            CustomThemeEditor(theme, isNew = creating, vm = vm, onDone = { editing = null; creating = false })
        }
    }
}

/** O editor de um tema (novo ou existente). Nada muda no app até Salvar. */
@Composable
private fun CustomThemeEditor(initial: CustomTheme, isNew: Boolean, vm: HomeViewModel, onDone: () -> Unit) {
    val context = LocalContext.current
    val scope = rememberCoroutineScope()
    var draft by remember { mutableStateOf(initial) }
    // Tema novo com as cores da base: trocar a base leva as cores junto até a pessoa mexer nelas.
    var colorsTouched by remember { mutableStateOf(!isNew) }
    var picking by remember { mutableStateOf<Int?>(null) }
    val imageFailed = stringResource(R.string.theme_custom_image_failed)
    val fixedText = stringResource(R.string.theme_custom_fixed)
    val savedText = stringResource(R.string.theme_custom_saved)
    val defaultName = stringResource(R.string.theme_custom_default_name)

    /** Imagem escolhida nesta edição (ainda não salva): some se a pessoa cancelar ou trocar de novo. */
    fun dropPending(name: String?) {
        if (name != null && name != initial.image) CustomThemeStore.deleteImage(context, name)
    }
    val cancel = { dropPending(draft.image); onDone() }

    val imagePicker = rememberLauncherForActivityResult(ActivityResultContracts.PickVisualMedia()) { uri ->
        if (uri != null) scope.launch {
            val saved = withContext(Dispatchers.IO) {
                CustomThemeStore.decodeImage(context, uri)?.let { bitmap ->
                    CustomThemeStore.saveImage(context, bitmap, draft.id).also { bitmap.recycle() }
                }
            }
            if (saved == null) toast(context, imageFailed)
            else {
                dropPending(draft.image)
                draft = draft.copy(image = saved.name, imageTone = saved.tone)
            }
        }
    }

    // A imagem do rascunho, decodificada fora da linha principal para a prévia.
    var preview by remember { mutableStateOf<ImageBitmap?>(null) }
    LaunchedEffect(draft.image) {
        preview = draft.image?.let { name ->
            withContext(Dispatchers.IO) {
                runCatching {
                    val opts = BitmapFactory.Options().apply { inSampleSize = 2 }
                    BitmapFactory.decodeFile(CustomThemeStore.imageFile(context, name).path, opts)?.asImageBitmap()
                }.getOrNull()
            }
        }
    }

    val checks = remember(draft) { ThemeContrast.evaluate(draft.contrastInput()) }
    val legible = checks.all { it.ok }

    Dialog(onDismissRequest = cancel, properties = DialogProperties(usePlatformDefaultWidth = false)) {
        BackHandler(onBack = cancel)
        Column(Modifier.fillMaxSize().background(AureaColors.HomeDrawer).safeDrawingPadding().testTag("settings.theme.editor")) {
            SettingsHeader(stringResource(if (isNew) R.string.theme_custom_new else R.string.theme_custom_edit), cancel,
                tag = "settings.theme.editor.header", back = true)
            Column(
                Modifier.weight(1f).fillMaxWidth().verticalScroll(rememberScrollState()).padding(horizontal = 12.dp, vertical = 10.dp),
                verticalArrangement = Arrangement.spacedBy(16.dp),
            ) {
                ThemePreview(draft, preview)

                Column {
                    GroupHeader(stringResource(R.string.theme_custom_name))
                    AureaDialogField(
                        value = draft.name,
                        onValueChange = { draft = draft.copy(name = it.take(CustomThemeCodec.MAX_NAME)) },
                        placeholder = defaultName,
                        tag = "settings.theme.editor.name",
                    )
                }

                Column {
                    GroupHeader(stringResource(R.string.theme_custom_base))
                    Group {
                        Row(
                            Modifier.fillMaxWidth().horizontalScroll(rememberScrollState()).padding(12.dp),
                            horizontalArrangement = Arrangement.spacedBy(12.dp),
                        ) {
                            AureaPalette.all.forEach { palette ->
                                val on = palette.id == draft.base
                                val name = themeName(palette.id)
                                Column(
                                    Modifier.widthIn(min = 56.dp).testTag("settings.theme.editor.base.${palette.id}")
                                        .semantics { contentDescription = name; selected = on }
                                        .tocavel(haptic = true) {
                                            draft = if (colorsTouched) draft.copy(base = palette.id)
                                            else draft.copy(base = palette.id, primary = palette.accent.toArgb(), secondary = palette.brand.toArgb())
                                        },
                                    horizontalAlignment = Alignment.CenterHorizontally,
                                ) {
                                    Box(
                                        Modifier.size(40.dp).clip(CircleShape).background(palette.background)
                                            .border(if (on) 3.dp else 1.dp, if (on) AureaColors.LightAccentInk else AureaColors.LightDivider, CircleShape),
                                        contentAlignment = Alignment.Center,
                                    ) { Box(Modifier.size(16.dp).clip(CircleShape).background(palette.accent)) }
                                    Spacer(Modifier.height(4.dp))
                                    Text(name, style = AureaType.of(10f, if (on) FontWeight.W700 else FontWeight.Normal, 0f,
                                        if (on) AureaColors.LightText else AureaColors.LightTextMuted), maxLines = 1)
                                }
                            }
                        }
                    }
                }

                Column {
                    GroupHeader(stringResource(R.string.theme_custom_colors))
                    Group {
                        ColorRow(stringResource(R.string.theme_custom_primary), stringResource(R.string.theme_custom_primary_note),
                            draft.primary, "settings.theme.editor.primary") { picking = 0 }
                        GroupDivider()
                        ColorRow(stringResource(R.string.theme_custom_secondary), stringResource(R.string.theme_custom_secondary_note),
                            draft.secondary, "settings.theme.editor.secondary") { picking = 1 }
                    }
                }

                Column {
                    GroupHeader(stringResource(R.string.theme_custom_image))
                    Group {
                        TapRow(
                            stringResource(if (draft.image == null) R.string.theme_custom_image_pick else R.string.theme_custom_image_change),
                            null, tag = "settings.theme.editor.image",
                        ) { imagePicker.launch(PickVisualMediaRequest(ActivityResultContracts.PickVisualMedia.ImageOnly)) }
                        if (draft.image != null) {
                            GroupDivider()
                            Row(
                                Modifier.fillMaxWidth().heightIn(min = OmegaHomeDims.DrawerRow).testTag("settings.theme.editor.image.remove")
                                    .clickable(role = Role.Button) { dropPending(draft.image); draft = draft.copy(image = null, imageTone = null) }
                                    .padding(horizontal = 15.dp, vertical = 6.dp),
                                verticalAlignment = Alignment.CenterVertically,
                            ) {
                                Text(stringResource(R.string.theme_custom_image_remove), style = OmegaHomeType.DrawerLabel.copy(color = AureaColors.LightDanger))
                            }
                            GroupDivider()
                            SliderRow(stringResource(R.string.theme_custom_blur), draft.blur, 0, CustomThemeCodec.MAX_BLUR, "${draft.blur}",
                                "settings.theme.editor.blur") { draft = draft.copy(blur = it) }
                            GroupDivider()
                            SliderRow(stringResource(R.string.theme_custom_dim), draft.dim, 0, ThemeContrast.MAX_DIM, "${draft.dim}%",
                                "settings.theme.editor.dim") { draft = draft.copy(dim = it) }
                        }
                        GroupNote(stringResource(R.string.theme_custom_image_note))
                    }
                }

                Column {
                    GroupHeader(stringResource(R.string.theme_custom_contrast))
                    Group {
                        ContrastPanel(checks)
                        if (!legible) {
                            GroupDivider()
                            Row(
                                Modifier.fillMaxWidth().heightIn(min = OmegaHomeDims.DrawerRow).testTag("settings.theme.editor.fix")
                                    .clickable(role = Role.Button) { draft = draft.legible() }
                                    .padding(horizontal = 15.dp, vertical = 6.dp),
                                verticalAlignment = Alignment.CenterVertically,
                                horizontalArrangement = Arrangement.spacedBy(8.dp),
                            ) {
                                CupertinoIcon(CupertinoGlyph.Paintbrush, 15.dp, AureaColors.LightAccentInk)
                                Text(stringResource(R.string.theme_custom_fix), style = OmegaHomeType.DrawerLabel.copy(color = AureaColors.LightAccentInk))
                            }
                        }
                    }
                }
                Spacer(Modifier.height(4.dp))
            }

            // Salvar (aplica o tema) e Cancelar, sempre à vista.
            Row(
                Modifier.fillMaxWidth().padding(horizontal = 12.dp, vertical = 10.dp),
                horizontalArrangement = Arrangement.spacedBy(10.dp),
            ) {
                val cancelLabel = stringResource(R.string.common_cancel)
                Box(
                    Modifier.weight(1f).heightIn(min = 48.dp).clip(RoundedCornerShape(12.dp)).background(AureaColors.LightSurfaceAlt)
                        .testTag("settings.theme.editor.cancel").semantics { contentDescription = cancelLabel }
                        .clickable(role = Role.Button, onClick = cancel),
                    contentAlignment = Alignment.Center,
                ) { Text(cancelLabel, style = OmegaHomeType.DrawerLabel) }
                val saveLabel = stringResource(R.string.common_save)
                Box(
                    Modifier.weight(1f).heightIn(min = 48.dp).clip(RoundedCornerShape(12.dp)).background(AureaColors.LightInk)
                        .testTag("settings.theme.editor.save").semantics { contentDescription = saveLabel }
                        .clickable(role = Role.Button) {
                            // A regra do dono: nada ilegível é guardado — ajusta antes e avisa.
                            val named = draft.copy(name = CustomThemeCodec.cleanName(draft.name, defaultName))
                            val safe = named.legible()
                            val saved = CustomThemeStore.save(context, safe)
                            if (initial.image != null && initial.image != saved.image) CustomThemeStore.deleteImage(context, initial.image)
                            vm.changeTheme(saved.themeId)
                            toast(context, if (safe != named) fixedText else savedText)
                            onDone()
                        },
                    contentAlignment = Alignment.Center,
                ) { Text(saveLabel, style = OmegaHomeType.DrawerLabel.copy(color = AureaColors.LightOnInk)) }
            }
        }
        picking?.let { which ->
            val start = remember(which) { argbToRgb(if (which == 0) draft.primary else draft.secondary) }
            ColorPickerSheet(
                initial = start,
                withAlpha = false,
                onChange = { r, g, b, _ ->
                    val argb = Color(r, g, b).toArgb()
                    colorsTouched = true
                    draft = if (which == 0) draft.copy(primary = argb) else draft.copy(secondary = argb)
                },
                onDone = { picking = null },
            )
        }
    }
}

private fun argbToRgb(argb: Int) = floatArrayOf((argb shr 16 and 0xFF) / 255f, (argb shr 8 and 0xFF) / 255f, (argb and 0xFF) / 255f, 1f)

/** Linha de cor: título, nota, a amostra e o código. A linha inteira abre o seletor. */
@Composable
private fun ColorRow(title: String, note: String, argb: Int, tag: String, onClick: () -> Unit) {
    val code = CustomThemeCodec.hex(argb)
    Row(
        Modifier.fillMaxWidth().heightIn(min = OmegaHomeDims.DrawerRow).testTag(tag)
            .semantics(mergeDescendants = true) { contentDescription = "$title, $code" }
            .clickable(role = Role.Button, onClick = onClick)
            .padding(horizontal = 15.dp, vertical = 8.dp),
        verticalAlignment = Alignment.CenterVertically,
    ) {
        Column(Modifier.weight(1f)) {
            Text(title, style = OmegaHomeType.DrawerLabel)
            Spacer(Modifier.height(1.dp))
            Text(note, style = OmegaHomeType.DrawerNote)
        }
        Text(code, style = OmegaHomeType.DrawerNote, modifier = Modifier.padding(horizontal = 8.dp))
        Box(Modifier.size(30.dp).clip(RoundedCornerShape(6.dp)).background(Color(argb)).border(1.dp, AureaColors.LightDivider, RoundedCornerShape(6.dp)))
    }
}

/** Rótulo, valor e a régua do Aurea (0..max, passo 1). */
@Composable
private fun SliderRow(label: String, value: Int, min: Int, max: Int, valueText: String, tag: String, onValue: (Int) -> Unit) {
    Column(Modifier.fillMaxWidth().padding(horizontal = 15.dp, vertical = 8.dp)) {
        Row(verticalAlignment = Alignment.CenterVertically) {
            Text(label, style = OmegaHomeType.DrawerLabel, modifier = Modifier.weight(1f))
            Text(valueText, style = OmegaHomeType.DrawerNote)
        }
        AureaSlider(
            value = value.toFloat(), min = min.toFloat(), max = max.toFloat(), step = 1f, origin = min.toFloat(), snap = null,
            onStart = {}, onValue = { onValue(it.toInt().coerceIn(min, max)) }, onEnd = {},
            modifier = Modifier.fillMaxWidth().testTag(tag), a11yLabel = label, a11yValue = valueText,
        )
    }
}

/** O resultado do contraste: tudo certo, ou cada verificação que falha com a razão medida. */
@Composable
private fun ContrastPanel(checks: List<ThemeContrast.Check>) {
    val locale = LocalConfiguration.current.locales[0]
    val failing = checks.filterNot { it.ok }
    Column(Modifier.fillMaxWidth().testTag("settings.theme.editor.contrast").padding(horizontal = 15.dp, vertical = 10.dp),
        verticalArrangement = Arrangement.spacedBy(6.dp)) {
        if (failing.isEmpty()) {
            Row(verticalAlignment = Alignment.CenterVertically, horizontalArrangement = Arrangement.spacedBy(8.dp)) {
                CupertinoIcon(CupertinoGlyph.CheckmarkCircleFill, 16.dp, AureaColors.Success)
                Text(stringResource(R.string.theme_custom_contrast_ok), style = OmegaHomeType.DrawerLabel)
            }
        } else {
            Row(verticalAlignment = Alignment.Top, horizontalArrangement = Arrangement.spacedBy(8.dp)) {
                CupertinoIcon(CupertinoGlyph.ExclamationmarkTriangle, 16.dp, AureaColors.Warning)
                Text(stringResource(R.string.theme_custom_contrast_warn), style = OmegaHomeType.DrawerLabel)
            }
            failing.forEach { check ->
                val ratio = String.format(locale, "%.1f", ThemeContrast.display(check.ratio))
                val target = String.format(locale, "%.1f", check.target)
                Column(Modifier.padding(start = 24.dp).semantics(mergeDescendants = true) { }) {
                    Text(stringResource(checkLabel(check.id)), style = OmegaHomeType.DrawerLabel)
                    Text(stringResource(R.string.theme_custom_ratio, ratio, target), style = OmegaHomeType.DrawerNote)
                }
            }
        }
    }
}

private fun checkLabel(id: String) = when (id) {
    ThemeContrast.PRIMARY_TEXT -> R.string.theme_custom_check_primary_text
    ThemeContrast.PRIMARY_IMAGE -> R.string.theme_custom_check_primary_image
    ThemeContrast.ON_PRIMARY -> R.string.theme_custom_check_on_primary
    ThemeContrast.ON_SECONDARY -> R.string.theme_custom_check_on_secondary
    else -> R.string.theme_custom_check_image_text
}

/**
 * A prévia ao vivo: o fundo (a imagem do rascunho, desfocada e escurecida, ou
 * o fundo da base), um título, um link na primária, um cartão com o botão na
 * secundária e o "+" na primária — com as tintas que o tema vai usar.
 */
@Composable
private fun ThemePreview(theme: CustomTheme, image: ImageBitmap?) {
    val palette = theme.palette()
    val description = stringResource(R.string.theme_custom_preview)
    Column {
        GroupHeader(description)
        Box(
            Modifier.fillMaxWidth().height(184.dp).clip(RoundedCornerShape(14.dp)).background(palette.background)
                .border(1.dp, AureaColors.LightDivider, RoundedCornerShape(14.dp))
                .testTag("settings.theme.editor.preview").semantics { contentDescription = description },
        ) {
            if (image != null && theme.image != null) {
                Image(image, contentDescription = null, contentScale = ContentScale.Crop,
                    modifier = Modifier.matchParentSize().then(
                        if (theme.blur > 0 && Build.VERSION.SDK_INT >= Build.VERSION_CODES.S) Modifier.blur(theme.blur.dp, BlurredEdgeTreatment.Rectangle) else Modifier))
                Box(Modifier.matchParentSize().background(palette.background.copy(alpha = theme.dim / 100f)))
            }
            PreviewContent(theme)
        }
    }
}

@Composable
private fun BoxScope.PreviewContent(theme: CustomTheme) {
    val palette = theme.palette()
    val light = palette.light
    Column(Modifier.matchParentSize().padding(14.dp).clearAndSetSemantics { }, verticalArrangement = Arrangement.spacedBy(10.dp)) {
        Row(verticalAlignment = Alignment.CenterVertically) {
            Text(stringResource(R.string.theme_custom_preview_title), style = AureaType.of(17f, FontWeight.Bold, 0f, light.text), modifier = Modifier.weight(1f))
            Text(stringResource(R.string.theme_custom_preview_link), style = AureaType.of(13f, FontWeight.W600, 0f, palette.accent))
        }
        Row(
            Modifier.fillMaxWidth().clip(RoundedCornerShape(12.dp)).background(light.surface).padding(10.dp),
            verticalAlignment = Alignment.CenterVertically,
            horizontalArrangement = Arrangement.spacedBy(10.dp),
        ) {
            Box(Modifier.size(34.dp).clip(RoundedCornerShape(8.dp)).background(palette.chip), contentAlignment = Alignment.Center) {
                CupertinoIcon(CupertinoGlyph.Photo, 16.dp, palette.accent)
            }
            Box(Modifier.weight(1f).clip(RoundedCornerShape(6.dp)).background(palette.accentDim).padding(horizontal = 8.dp, vertical = 4.dp)) {
                Text(stringResource(R.string.theme_custom_preview_chip), style = AureaType.of(11f, FontWeight.W600, 0f, palette.accent), maxLines = 1)
            }
            Box(Modifier.clip(RoundedCornerShape(8.dp)).background(light.ink).padding(horizontal = 12.dp, vertical = 7.dp)) {
                Text(stringResource(R.string.theme_custom_preview_button), style = AureaType.of(12f, FontWeight.W600, 0f, light.onInk), maxLines = 1)
            }
        }
        Spacer(Modifier.weight(1f))
        Box(Modifier.align(Alignment.CenterHorizontally).size(40.dp).clip(RoundedCornerShape(12.dp)).background(palette.accent),
            contentAlignment = Alignment.Center) {
            CupertinoIcon(CupertinoGlyph.Plus, 24.dp, palette.onAccent)
        }
    }
}
