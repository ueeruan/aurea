package com.aurea.aurea.effects

import androidx.annotation.StringRes
import androidx.compose.foundation.background
import androidx.compose.foundation.clickable
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.ColumnScope
import androidx.compose.foundation.layout.PaddingValues
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.heightIn
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.size
import androidx.compose.foundation.layout.widthIn
import androidx.compose.foundation.lazy.LazyColumn
import androidx.compose.foundation.lazy.LazyListState
import androidx.compose.foundation.lazy.items
import androidx.compose.foundation.lazy.itemsIndexed
import androidx.compose.foundation.selection.toggleable
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.material3.Text
import androidx.compose.material3.TextButton
import androidx.compose.runtime.Composable
import androidx.compose.runtime.CompositionLocalProvider
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.Stable
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.rememberCoroutineScope
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.clip
import androidx.compose.ui.platform.LocalConfiguration
import androidx.compose.ui.platform.testTag
import androidx.compose.ui.res.stringResource
import androidx.compose.ui.semantics.Role
import androidx.compose.ui.semantics.contentDescription
import androidx.compose.ui.semantics.semantics
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.text.style.TextOverflow
import androidx.compose.ui.unit.dp
import androidx.compose.ui.window.Dialog
import androidx.compose.ui.window.DialogProperties
import com.aurea.aurea.R
import com.aurea.aurea.editor.panels.effectSearchText
import com.aurea.aurea.editor.panels.normalizeSearch
import com.aurea.aurea.engine.EffectCatalogEntry
import com.aurea.aurea.state.EditorStore
import com.aurea.aurea.ui.ds.AnchoredMenu
import com.aurea.aurea.ui.ds.AureaDialog
import com.aurea.aurea.ui.ds.AureaDialogField
import com.aurea.aurea.ui.ds.AureaSurfaceTone
import com.aurea.aurea.ui.ds.DialogAction
import com.aurea.aurea.ui.ds.DialogRole
import com.aurea.aurea.ui.ds.MenuEntry
import com.aurea.aurea.ui.theme.AureaColors
import com.aurea.aurea.ui.theme.AureaType
import com.aurea.aurea.ui.theme.CupertinoGlyph
import com.aurea.aurea.ui.theme.CupertinoIcon
import kotlinx.coroutines.CoroutineScope
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.launch
import kotlinx.coroutines.withContext
import org.json.JSONArray
import org.json.JSONObject

internal data class CustomEffectCategory(val id: String, val name: String, val items: List<Int>)

@Stable
internal class EffectCategoriesState(private val store: EditorStore, private val scope: CoroutineScope) {
    var items by mutableStateOf<List<CustomEffectCategory>>(emptyList())
        private set
    var busy by mutableStateOf(false)
        private set
    var error by mutableStateOf<String?>(null)
        private set

    fun clearError() {
        error = null
    }

    fun request(
        op: String,
        id: String? = null,
        name: String? = null,
        itemIds: List<Int>? = null,
        onSuccess: (JSONObject) -> Unit = {},
    ) {
        if (busy) return
        busy = true
        clearError()
        val request = JSONObject().put("op", op)
        id?.let { request.put("id", it) }
        name?.let { request.put("name", it) }
        itemIds?.let { ids -> request.put("items", JSONArray(ids.map { it.toUInt().toLong() })) }
        scope.launch {
            try {
                val response = withContext(Dispatchers.IO) {
                    runCatching { JSONObject(store.effectCategories(request.toString())) }.getOrNull()
                }
                val categories = response?.optJSONArray("categories")
                if (response?.optBoolean("ok") == true && categories != null) {
                    items = categories.toEffectCategories()
                    onSuccess(response)
                } else {
                    error = response?.optString("error") ?: "storage"
                }
            } finally {
                busy = false
            }
        }
    }
}

private fun JSONArray.toEffectCategories(): List<CustomEffectCategory> = (0 until length()).mapNotNull { index ->
    val category = optJSONObject(index) ?: return@mapNotNull null
    val items = category.optJSONArray("items") ?: return@mapNotNull null
    val ids = (0 until items.length()).mapNotNull { item ->
        items.optLong(item, -1L).takeIf { it in 0L..UInt.MAX_VALUE.toLong() }?.toInt()
    }
    CustomEffectCategory(category.optString("id"), category.optString("name"), ids)
}

@Composable
internal fun rememberEffectCategories(store: EditorStore): EffectCategoriesState {
    val scope = rememberCoroutineScope()
    val categories = remember(store, scope) { EffectCategoriesState(store, scope) }
    LaunchedEffect(categories) { categories.request("list") }
    return categories
}

@Composable
internal fun CategoryAction(@StringRes label: Int, tag: String, enabled: Boolean = true, onClick: () -> Unit) {
    TextButton(onClick, Modifier.heightIn(min = 48.dp).testTag(tag), enabled = enabled) {
        Text(stringResource(label), style = AureaType.of(14f, FontWeight.SemiBold,
            color = if (enabled) AureaColors.Accent else AureaColors.FxTextSecondary))
    }
}

@Composable
internal fun CategoryError(error: String?, modifier: Modifier = Modifier) {
    error ?: return
    Text(stringResource(when (error) {
        "duplicate_name" -> R.string.fx_category_duplicate_name
        "invalid_name" -> R.string.fx_category_invalid_name
        "limit" -> R.string.fx_category_limit
        else -> R.string.fx_category_error
    }), modifier = modifier, style = AureaType.of(13f, color = AureaColors.Danger))
}

@Composable
internal fun CreateEffectCategoryDialog(categories: EffectCategoriesState, onDismiss: () -> Unit, onCreated: (String) -> Unit) {
    var name by remember { mutableStateOf("") }
    fun dismiss() {
        if (categories.busy) return
        categories.clearError()
        onDismiss()
    }
    AureaDialog(
        title = stringResource(R.string.fx_category_create),
        actions = listOf(
            DialogAction(stringResource(R.string.common_cancel), role = DialogRole.Negative,
                enabled = !categories.busy, dismiss = false, onClick = ::dismiss),
            DialogAction(stringResource(R.string.fx_category_create), role = DialogRole.Positive,
                enabled = !categories.busy && name.isNotBlank(), dismiss = false, tag = "effects.category.create.confirm") {
                categories.request("create", name = name) { result -> onCreated(result.optString("id")) }
            },
        ),
        onDismiss = ::dismiss,
    ) {
        Column(verticalArrangement = Arrangement.spacedBy(8.dp)) {
            AureaDialogField(name, onValueChange = {
                if (!categories.busy) {
                    name = it
                    categories.clearError()
                }
            }, placeholder = stringResource(R.string.fx_category_name), tag = "effects.category.name")
            CategoryError(categories.error)
        }
    }
}

@Composable
internal fun CustomCategoryPage(
    store: EditorStore,
    categories: EffectCategoriesState,
    category: CustomEffectCategory,
    state: LazyListState,
    candidates: List<EffectCatalogEntry>,
    compatibleEntries: List<EffectCatalogEntry>,
    knownEntries: Map<Int, EffectCatalogEntry>,
    previewsOn: Boolean,
    onAdd: (EffectCatalogEntry, Int) -> Unit,
    onDetail: (List<EffectCatalogEntry>, Int) -> Unit,
) {
    val byId = remember(compatibleEntries) { compatibleEntries.associateBy { it.typeId } }
    val applicable = remember(category.items, byId) { category.items.mapNotNull(byId::get) }
    val indices = remember(applicable) { applicable.mapIndexed { index, entry -> entry.typeId to index }.toMap() }
    var showPicker by remember { mutableStateOf(false) }
    var showOrder by remember { mutableStateOf(false) }
    Column {
        Row(Modifier.fillMaxWidth().padding(horizontal = 4.dp), horizontalArrangement = Arrangement.SpaceBetween) {
            CategoryAction(R.string.fx_category_add, "effects.category.add", !categories.busy) {
                categories.clearError()
                showPicker = true
            }
            if (category.items.size > 1) {
                CategoryAction(R.string.fx_category_order, "effects.category.reorder", !categories.busy) {
                    categories.clearError()
                    showOrder = true
                }
            }
        }
        if (!showPicker && !showOrder) CategoryError(categories.error, Modifier.padding(horizontal = 16.dp, vertical = 8.dp))
        CompositionLocalProvider(LocalFxThumbnailWork provides !state.isScrollInProgress) {
            LazyColumn(Modifier.testTag("effects.category.custom.items"), state = state,
                contentPadding = PaddingValues(bottom = 12.dp)) {
                if (category.items.isEmpty()) item(key = "empty") {
                    Text(stringResource(R.string.fx_category_empty), Modifier.padding(16.dp),
                        style = AureaType.of(14f, color = AureaColors.FxTextSecondary))
                }
                items(category.items, key = { "shortcut:${effectCardId(it)}" }) { id ->
                    val entry = byId[id]
                    val remove: () -> Unit = { categories.request("remove", id = category.id, itemIds = listOf(id)) }
                    if (entry == null) {
                        val name = shortcutName(id, knownEntries)
                        ShortcutControlRow(name, stringResource(R.string.fx_category_missing)) {
                            CustomShortcutMenu(id, name, onRemoveShortcut = remove.takeUnless { categories.busy })
                        }
                    } else {
                        CatalogEffectRow(entry, store.effectPreviews, previewsOn, "effects.category.custom.effect.",
                            onDetails = { onDetail(applicable, indices.getValue(id)) },
                            onRemoveShortcut = remove.takeUnless { categories.busy }) { onAdd(entry, -1) }
                    }
                }
            }
        }
    }
    if (showPicker) AddCategoryShortcutsDialog(category, candidates, categories) { showPicker = false }
    if (showOrder) ReorderCategoryDialog(category, knownEntries, categories) { showOrder = false }
}

@Composable
internal fun CustomShortcutMenu(id: Int, name: String, onDetails: (() -> Unit)? = null, onRemoveShortcut: (() -> Unit)?) {
    var expanded by remember(id) { mutableStateOf(false) }
    val optionsLabel = stringResource(R.string.app_a11y_more_options, name)
    val removeLabel = stringResource(R.string.fx_category_remove)
    val detailsLabel = stringResource(R.string.om_fx_menu_details)
    val tag = effectCardId(id)
    Box(contentAlignment = Alignment.Center) {
        Box(
            Modifier.size(48.dp).testTag("effects.options.$tag")
                .semantics { contentDescription = optionsLabel }
                .clickable(enabled = onDetails != null || onRemoveShortcut != null, role = Role.Button) { expanded = true },
            contentAlignment = Alignment.Center,
        ) {
            CupertinoIcon(CupertinoGlyph.Ellipsis, 16.dp, AureaColors.FxTextSecondary)
        }
        if (expanded) {
            AnchoredMenu(expanded = true, onDismiss = { expanded = false }, tone = AureaSurfaceTone.Editor,
                alignEnd = true, entries = buildList {
                    if (onDetails != null) add(MenuEntry.Item(detailsLabel, onClick = onDetails))
                    add(MenuEntry.Item(removeLabel, enabled = onRemoveShortcut != null, tag = "effects.category.remove.$tag") {
                        onRemoveShortcut?.invoke()
                    })
                })
        }
    }
}

@Composable
private fun AddCategoryShortcutsDialog(
    category: CustomEffectCategory,
    candidates: List<EffectCatalogEntry>,
    categories: EffectCategoriesState,
    onDismiss: () -> Unit,
) {
    val available = remember(category.items, candidates) {
        val existing = category.items.toHashSet()
        candidates.filter { it.typeId !in existing }
    }
    val locale = LocalConfiguration.current.locales[0]
    val labels = available.associate { it.typeId to pickerEntryName(it) }
    val searchText = available.associate { entry ->
        entry.typeId to effectSearchText(entry.typeId, entry.name, entry.category)
    }
    val sorted = remember(available, labels, locale) { sortedByName(available, locale) { labels.getValue(it.typeId) } }
    val lookup = remember(available, labels, searchText) {
        available.associate { entry ->
            entry.typeId to normalizeSearch("${labels.getValue(entry.typeId)} ${searchText.getValue(entry.typeId)} ${entry.name}")
        }
    }
    var query by remember { mutableStateOf("") }
    var selected by remember { mutableStateOf<Set<Int>>(emptySet()) }
    fun dismiss() {
        if (categories.busy) return
        categories.clearError()
        onDismiss()
    }
    ShortcutEditorDialog(R.string.fx_category_add, ::dismiss) {
        val matches = remember(sorted, lookup, query) {
            val terms = normalizeSearch(query).split(' ').filter { it.isNotBlank() }
            sorted.filter { entry -> terms.all { it in lookup.getValue(entry.typeId) } }
        }
        AureaDialogField(query, onValueChange = { query = it }, placeholder = stringResource(R.string.fxui_search_effects),
            modifier = Modifier.padding(horizontal = 16.dp), tag = "effects.category.pick.search")
        LazyColumn(Modifier.weight(1f), contentPadding = PaddingValues(top = 8.dp, bottom = 8.dp)) {
            if (matches.isEmpty()) item(key = "empty") {
                Text(stringResource(R.string.fx_category_no_results), Modifier.padding(16.dp),
                    style = AureaType.of(14f, color = AureaColors.FxTextSecondary))
            }
            items(matches, key = { "pick:${effectCardId(it.typeId)}" }) { entry ->
                val id = entry.typeId
                val checked = id in selected
                Row(
                    Modifier.fillMaxWidth().testTag("effects.category.pick.${effectCardId(id)}")
                        .toggleable(checked, enabled = !categories.busy, role = Role.Checkbox) { value ->
                            selected = if (value) selected + id else selected - id
                        }.heightIn(min = 48.dp).padding(horizontal = 16.dp),
                    horizontalArrangement = Arrangement.spacedBy(12.dp),
                    verticalAlignment = Alignment.CenterVertically,
                ) {
                    val glyph = if (checked) CupertinoGlyph.CheckmarkCircleFill else CupertinoGlyph.Circle
                    CupertinoIcon(glyph, 22.dp, if (checked) AureaColors.Accent else AureaColors.FxTextSecondary)
                    Text(labels.getValue(id), style = AureaType.of(14f, color = AureaColors.Text))
                }
            }
        }
        CategoryError(categories.error, Modifier.padding(horizontal = 16.dp))
        ShortcutDialogActions(R.string.fxo_add, "effects.category.pick.confirm", !categories.busy,
            selected.isNotEmpty(), ::dismiss) {
            categories.request("add", id = category.id, itemIds = selected.toList()) { onDismiss() }
        }
    }
}

@Composable
private fun ReorderCategoryDialog(
    category: CustomEffectCategory,
    knownEntries: Map<Int, EffectCatalogEntry>,
    categories: EffectCategoriesState,
    onDismiss: () -> Unit,
) {
    var order by remember { mutableStateOf(category.items) }
    fun dismiss() {
        if (categories.busy) return
        categories.clearError()
        onDismiss()
    }
    fun move(index: Int, destination: Int) {
        if (categories.busy || destination !in order.indices) return
        order = order.toMutableList().apply { add(destination, removeAt(index)) }
    }
    ShortcutEditorDialog(R.string.fx_category_order, ::dismiss) {
        LazyColumn(Modifier.weight(1f), contentPadding = PaddingValues(vertical = 4.dp)) {
            itemsIndexed(order, key = { _, id -> "order:${effectCardId(id)}" }) { index, id ->
                val name = shortcutName(id, knownEntries)
                ShortcutControlRow(name) {
                    ShortcutMoveButton(R.string.fx_category_up, name, CupertinoGlyph.ChevronUp,
                        "effects.category.move.up.${effectCardId(id)}", !categories.busy && index > 0) { move(index, index - 1) }
                    ShortcutMoveButton(R.string.fx_category_down, name, CupertinoGlyph.ChevronDown,
                        "effects.category.move.down.${effectCardId(id)}", !categories.busy && index < order.lastIndex) { move(index, index + 1) }
                }
            }
        }
        CategoryError(categories.error, Modifier.padding(horizontal = 16.dp))
        ShortcutDialogActions(R.string.editor_concluir, "effects.category.reorder.done", !categories.busy,
            order != category.items, ::dismiss) {
            categories.request("reorder", id = category.id, itemIds = order) { onDismiss() }
        }
    }
}

@Composable
private fun shortcutName(id: Int, knownEntries: Map<Int, EffectCatalogEntry>): String =
    knownEntries[id]?.let { pickerEntryName(it) }
        ?: PluginTexts.name(id, LocalConfiguration.current.locales[0].toLanguageTag())
        ?: stringResource(R.string.fx_category_missing)

@Composable
private fun ShortcutControlRow(title: String, subtitle: String? = null, actions: @Composable () -> Unit) {
    Row(
        Modifier.fillMaxWidth().padding(horizontal = 16.dp, vertical = 3.dp)
            .clip(RoundedCornerShape(10.dp)).background(AureaColors.Surface)
            .heightIn(min = 52.dp).padding(start = 12.dp),
        verticalAlignment = Alignment.CenterVertically,
    ) {
        Column(Modifier.weight(1f).padding(vertical = 6.dp)) {
            Text(title, maxLines = 2, overflow = TextOverflow.Ellipsis,
                style = AureaType.of(14f, FontWeight.SemiBold, color = AureaColors.Text))
            if (subtitle != null && subtitle != title) Text(subtitle, style = AureaType.of(12f, color = AureaColors.FxTextSecondary))
        }
        actions()
    }
}

@Composable
private fun ShortcutMoveButton(@StringRes label: Int, name: String, icon: Char, tag: String, enabled: Boolean, onClick: () -> Unit) {
    val description = "${stringResource(label)}, $name"
    Box(
        Modifier.size(48.dp).testTag(tag).semantics { contentDescription = description }
            .clickable(enabled = enabled, role = Role.Button, onClick = onClick),
        contentAlignment = Alignment.Center,
    ) {
        CupertinoIcon(icon, 18.dp, if (enabled) AureaColors.Accent else AureaColors.FxTextSecondary)
    }
}

@Composable
private fun ShortcutEditorDialog(@StringRes title: Int, onDismiss: () -> Unit, content: @Composable ColumnScope.() -> Unit) {
    Dialog(onDismissRequest = onDismiss, properties = DialogProperties(usePlatformDefaultWidth = false)) {
        Column(
            Modifier.padding(16.dp).widthIn(max = 520.dp).fillMaxWidth().heightIn(max = 580.dp)
                .clip(RoundedCornerShape(16.dp)).background(AureaColors.FxListSurface),
        ) {
            Text(stringResource(title), Modifier.padding(16.dp), style = AureaType.of(17f, FontWeight.SemiBold, color = AureaColors.Text))
            content()
        }
    }
}

@Composable
private fun ShortcutDialogActions(
    @StringRes primaryLabel: Int,
    tag: String,
    enabled: Boolean,
    canConfirm: Boolean,
    onDismiss: () -> Unit,
    onConfirm: () -> Unit,
) {
    Row(Modifier.fillMaxWidth().padding(horizontal = 8.dp, vertical = 4.dp), horizontalArrangement = Arrangement.End) {
        CategoryAction(R.string.common_cancel, "effects.category.dialog.cancel", enabled, onDismiss)
        CategoryAction(primaryLabel, tag, enabled && canConfirm, onConfirm)
    }
}
