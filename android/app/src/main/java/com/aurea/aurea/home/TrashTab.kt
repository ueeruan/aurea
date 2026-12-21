package com.aurea.aurea.home

import android.text.format.Formatter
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
import androidx.compose.foundation.layout.width
import androidx.compose.foundation.lazy.LazyColumn
import androidx.compose.foundation.lazy.items
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.clip
import androidx.compose.ui.platform.LocalConfiguration
import androidx.compose.ui.platform.LocalContext
import androidx.compose.ui.platform.testTag
import androidx.compose.ui.res.pluralStringResource
import androidx.compose.ui.res.stringResource
import androidx.compose.ui.semantics.contentDescription
import androidx.compose.ui.semantics.heading
import androidx.compose.ui.semantics.semantics
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.text.style.TextAlign
import androidx.compose.ui.text.style.TextOverflow
import androidx.compose.ui.unit.dp
import com.aurea.aurea.R
import com.aurea.aurea.state.EditorStore
import com.aurea.aurea.state.ProjectEntry
import com.aurea.aurea.state.TrashEntry
import com.aurea.aurea.ui.ds.AureaAlert
import com.aurea.aurea.ui.theme.AureaColors
import com.aurea.aurea.ui.theme.CupertinoGlyph
import com.aurea.aurea.ui.theme.CupertinoIcon
import com.aurea.aurea.ui.theme.tocavel
import java.time.Instant
import java.time.ZoneId
import java.time.format.DateTimeFormatter
import java.time.format.FormatStyle

/**
 * 1.2.5 Lixeira de projetos (par do OmegaTrashTab do iOS): a segunda pílula da
 * aba Projetos. Cada linha mostra quando foi apagado, quantos dias faltam para
 * sair sozinho e quanto ocupa; "Restaurar" volta para a lista e "Apagar de vez"
 * pergunta antes (aí, sim, não dá para desfazer). No topo, o total e "Esvaziar".
 */
@Composable
internal fun TrashTab(store: EditorStore, vm: HomeViewModel) {
    val context = LocalContext.current
    LaunchedEffect(Unit) { store.refreshTrash() }
    val entries = store.trashEntries
    var confirmOne by remember { mutableStateOf<TrashEntry?>(null) }
    var confirmAll by remember { mutableStateOf(false) }
    fun size(bytes: Long) = Formatter.formatShortFileSize(context, bytes)
    val total = entries.sumOf { it.bytes }

    Column(Modifier.fillMaxSize().testTag("home.trash.tab")) {
        Row(
            Modifier.fillMaxWidth().heightIn(min = 44.dp).padding(horizontal = OmegaHomeDims.Gutter).testTag("home.trash.header"),
            verticalAlignment = Alignment.CenterVertically,
        ) {
            Column(Modifier.weight(1f)) {
                Text(stringResource(R.string.trash_title), style = OmegaHomeType.ListTitle, modifier = Modifier.semantics { heading() })
                if (entries.isNotEmpty()) Text(
                    pluralStringResource(R.plurals.trash_summary, entries.size, entries.size, size(total)),
                    style = OmegaHomeType.Meta,
                    modifier = Modifier.testTag("home.trash.total"),
                )
            }
            if (entries.isNotEmpty()) {
                Text(
                    stringResource(R.string.trash_empty_action),
                    style = OmegaHomeType.Small.copy(color = AureaColors.LightDanger, fontWeight = FontWeight.W500),
                    modifier = Modifier.testTag("home.trash.emptyAll").tocavel { confirmAll = true }
                        .padding(horizontal = 8.dp, vertical = 12.dp),
                )
            }
        }
        Text(
            stringResource(R.string.trash_note),
            style = OmegaHomeType.Meta,
            modifier = Modifier.fillMaxWidth().padding(horizontal = OmegaHomeDims.Gutter, vertical = 4.dp).testTag("home.trash.note"),
        )
        Spacer(Modifier.height(8.dp))
        if (entries.isEmpty()) {
            Box(Modifier.weight(1f).fillMaxWidth(), contentAlignment = Alignment.Center) {
                Text(
                    stringResource(R.string.trash_empty_state),
                    style = OmegaHomeType.Body,
                    textAlign = TextAlign.Center,
                    modifier = Modifier.padding(horizontal = 35.dp).testTag("home.trash.emptyState"),
                )
            }
        } else {
            val locale = LocalConfiguration.current.locales[0]
            val dayFormat = remember(locale) { DateTimeFormatter.ofLocalizedDate(FormatStyle.MEDIUM).withLocale(locale) }
            val zone = remember { ZoneId.systemDefault() }
            val now = remember(entries) { System.currentTimeMillis() }
            LazyColumn(
                modifier = Modifier.weight(1f).fillMaxWidth().testTag("home.trash.list"),
                contentPadding = PaddingValues(start = OmegaHomeDims.Gutter, end = OmegaHomeDims.Gutter, top = 8.dp, bottom = 16.dp),
                verticalArrangement = Arrangement.spacedBy(12.dp),
            ) {
                items(entries, key = { it.id }) { e ->
                    TrashRow(
                        entry = e,
                        thumbs = vm.thumbnails,
                        deleted = Instant.ofEpochMilli(e.deletedAtMs).atZone(zone).toLocalDate().format(dayFormat),
                        daysLeft = e.daysLeft(now),
                        size = size(e.bytes),
                        onRestore = { store.restoreFromTrash(e) },
                        onDelete = { confirmOne = e },
                    )
                }
            }
        }
    }

    confirmOne?.let { e ->
        AureaAlert(
            title = e.title,
            message = stringResource(R.string.trash_delete_forever_message, size(e.bytes)),
            confirmLabel = stringResource(R.string.trash_delete_forever),
            destructive = true,
            onConfirm = { store.deleteFromTrash(listOf(e)) },
            onDismiss = { confirmOne = null },
        )
    }
    if (confirmAll) {
        AureaAlert(
            title = stringResource(R.string.trash_empty_title),
            message = pluralStringResource(R.plurals.trash_empty_message, entries.size, entries.size, size(total)),
            confirmLabel = stringResource(R.string.trash_empty_action),
            destructive = true,
            onConfirm = { store.deleteFromTrash(entries) },
            onDismiss = { confirmAll = false },
        )
    }
}

/** A linha da lixeira: miniatura, nome, "Apagado em …", "Sai em N dias · tamanho" e as duas ações. */
@Composable
private fun TrashRow(
    entry: TrashEntry,
    thumbs: HomeThumbnails,
    deleted: String,
    daysLeft: Int,
    size: String,
    onRestore: () -> Unit,
    onDelete: () -> Unit,
) {
    val shape = RoundedCornerShape(12.dp)
    // A miniatura usa o mesmo carregador da Home (o caminho é o da lixeira).
    val asProject = remember(entry) {
        ProjectEntry(entry.projectFile, entry.title, entry.deletedAtMs, 0, 0, 30f, 0, entry.thumbnailPath, entry.bytes)
    }
    val left = pluralStringResource(R.plurals.trash_days_left, daysLeft, daysLeft)
    val deletedText = stringResource(R.string.trash_deleted_on, deleted)
    val rowLabel = "${entry.title}. $deletedText. $left. $size"
    Row(
        Modifier
            .fillMaxWidth()
            .homeShadow(12.dp, shape, AureaColors.HomeShadowSoft)
            .clip(shape)
            .background(AureaColors.LightSurface)
            .padding(8.dp)
            .testTag("home.trash.row"),
        verticalAlignment = Alignment.CenterVertically,
    ) {
        ProjectThumb(asProject, thumbs)
        Spacer(Modifier.width(16.dp))
        Column(Modifier.weight(1f).semantics(mergeDescendants = true) { contentDescription = rowLabel }) {
            Text(entry.title.ifBlank { stringResource(R.string.new_project_untitled) }, style = OmegaHomeType.RowTitle,
                maxLines = 1, overflow = TextOverflow.Ellipsis)
            Text(deletedText, style = OmegaHomeType.Meta, maxLines = 1)
            Text("$left · $size", style = OmegaHomeType.Meta, maxLines = 1,
                color = if (daysLeft <= 3) AureaColors.LightDanger else AureaColors.LightTextMuted)
            Spacer(Modifier.height(2.dp))
            Row(horizontalArrangement = Arrangement.spacedBy(4.dp)) {
                TrashAction(CupertinoGlyph.ArrowUturnLeft, stringResource(R.string.trash_restore), AureaColors.LightAccentInk,
                    stringResource(R.string.trash_restore_a11y, entry.title), "home.trash.restore", onRestore)
                TrashAction(CupertinoGlyph.Trash, stringResource(R.string.trash_delete_forever), AureaColors.LightDanger,
                    stringResource(R.string.trash_delete_forever_a11y, entry.title), "home.trash.delete", onDelete)
            }
        }
    }
}

@Composable
private fun TrashAction(glyph: Char, label: String, color: androidx.compose.ui.graphics.Color, a11y: String, tag: String, onClick: () -> Unit) {
    Row(
        Modifier
            .heightIn(min = 44.dp)
            .testTag(tag)
            .semantics(mergeDescendants = true) { contentDescription = a11y }
            .tocavel(onClick = onClick)
            .padding(horizontal = 4.dp),
        verticalAlignment = Alignment.CenterVertically,
    ) {
        CupertinoIcon(glyph, 16.dp, color)
        Spacer(Modifier.width(6.dp))
        Text(label, style = OmegaHomeType.Small.copy(color = color, fontWeight = FontWeight.W500), maxLines = 1)
    }
}
