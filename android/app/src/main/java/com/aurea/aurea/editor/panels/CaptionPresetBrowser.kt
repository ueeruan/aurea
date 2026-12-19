package com.aurea.aurea.editor.panels
import androidx.compose.ui.unit.sp
import androidx.compose.ui.Alignment
import com.aurea.aurea.R
import androidx.compose.ui.res.stringResource
import androidx.compose.foundation.layout.*
import androidx.compose.material3.*
import androidx.compose.runtime.*
import androidx.compose.ui.Modifier
import androidx.compose.ui.platform.LocalContext
import androidx.compose.ui.platform.testTag
import androidx.compose.ui.unit.dp
import com.aurea.aurea.captions.CaptionPresetStore
import com.aurea.aurea.captions.CaptionsState
import com.aurea.aurea.community.CaptionPresetReportAction
import com.aurea.aurea.ui.theme.AureaColors
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.launch
import kotlinx.coroutines.withContext
import org.json.JSONObject

@Composable
internal fun CaptionSavePresetButton(captions: CaptionsState, onSaved: () -> Unit) {
    val context = LocalContext.current
    val library = remember(context) { CaptionPresetStore(context) }
    val scope = rememberCoroutineScope()
    var open by remember { mutableStateOf(false) }
    var name by remember { mutableStateOf("") }
    var saving by remember { mutableStateOf(false) }
    var failed by remember { mutableStateOf(false) }
    val label = stringResource(R.string.caption_star_save)
    CapAction(label, enabled = captions.track != null && captions.lookEnabled) {
        name = ""
        failed = false
        open = true
    }
    if (open) AlertDialog(
        onDismissRequest = { if (!saving) open = false },
        containerColor = AureaColors.Surface,
        title = { Text(label) },
        text = {
            Column {
                OutlinedTextField(name, { name = it.take(80); failed = false },
                    Modifier.fillMaxWidth().testTag("captions.preset.name"),
                    label = { Text(stringResource(R.string.edt_cp_name)) }, singleLine = true,
                    isError = failed, enabled = !saving)
                if (failed) CapNote(stringResource(R.string.caption_star_save_failed), AureaColors.Danger)
            }
        },
        confirmButton = {
            TextButton(enabled = name.isNotBlank() && !saving, onClick = {
                val bundle = captions.capturePreset(name.trim(), includeLayout = true)
                saving = true
                scope.launch {
                    val saved = withContext(Dispatchers.IO) { runCatching { library.save(bundle) }.isSuccess }
                    saving = false
                    failed = !saved
                    if (saved) { open = false; onSaved() }
                }
            }) { Text(stringResource(R.string.edt_cp_save_private)) }
        },
        dismissButton = {
            TextButton(onClick = { open = false }, enabled = !saving) { Text(stringResource(R.string.common_cancel)) }
        },
    )
}

@OptIn(ExperimentalLayoutApi::class)
@Composable
internal fun CaptionPresetBrowser(captions: CaptionsState) {
    val context=LocalContext.current; val library=remember(context){CaptionPresetStore(context)};val scope=rememberCoroutineScope()
    var tab by remember { mutableStateOf(0) }
    var publishing by remember { mutableStateOf(false) }
    var name by remember { mutableStateOf("") };var author by remember { mutableStateOf("") };var search by remember { mutableStateOf("") }
    var items by remember { mutableStateOf<List<JSONObject>>(emptyList()) };var message by remember { mutableStateOf<String?>(null) };var busy by remember { mutableStateOf(false) }
    val publishedMsg=stringResource(R.string.edt_cp_published);val appliedMsg=stringResource(R.string.edt_cp_applied)
    val offlineMsg=stringResource(R.string.edt_cp_offline);val likedMsg=stringResource(R.string.edt_cp_liked);val onDevice=stringResource(R.string.edt_cp_on_device)
    val reportedMsg=stringResource(R.string.mod_report_thanks)
    fun load(){scope.launch{busy=true;runCatching{withContext(Dispatchers.IO){when(tab){0->library.local(true,search);4->library.local(false,search);else->library.community(search,tab==2)}}}.onSuccess{items=it;message=null}.onFailure{message=it.message};busy=false}}
    LaunchedEffect(Unit) { load() }
    val am = com.aurea.aurea.ui.ds.LocalAmParams.current
    if (!am) CapSection(stringResource(R.string.edt_cp_title))
    if (am) {
        CapChips(listOf(R.string.edt_cp_tab_mine, R.string.home_community_title, R.string.edt_cp_tab_popular, R.string.effect_recentes, R.string.home_downloaded).map { stringResource(it) }, tab) { tab = it; load() }
        Row(Modifier.padding(vertical = 4.dp), horizontalArrangement = Arrangement.spacedBy(6.dp), verticalAlignment = Alignment.CenterVertically) {
            androidx.compose.foundation.layout.Box(Modifier.weight(1f)) { CapTextField(search, stringResource(R.string.home_search_presets)) { search = it } }
            CapAction(stringResource(R.string.common_search), enabled = !busy) { load() }
        }
    }
    if (!am) FlowRow { listOf(R.string.edt_cp_tab_mine,R.string.home_community_title,R.string.edt_cp_tab_popular,R.string.effect_recentes,R.string.home_downloaded).forEachIndexed { i,t -> FilterChip(selected=tab==i,onClick={tab=i;load()},label={Text(stringResource(t))}) } }
    if (!am) Row { OutlinedTextField(search,{search=it},label={Text(stringResource(R.string.home_search_presets))},modifier=Modifier.weight(1f));TextButton(onClick={load()},enabled=!busy){Text(stringResource(R.string.common_search))} }
    if (tab == 0) {
        CaptionSavePresetButton(captions) { load() }
        if (items.isEmpty() && !busy) CapNote(stringResource(R.string.caption_star_empty_presets), AureaColors.Muted)
    } else if (captions.track != null) {
        CapAction(stringResource(R.string.edt_cp_publish)) { publishing = !publishing }
    }
    if(publishing && tab != 0 && captions.track!=null){
        if (am) { CapTextField(name, stringResource(R.string.edt_cp_name)) { name = it.take(80) }; androidx.compose.foundation.layout.Spacer(Modifier.padding(top = 6.dp)); CapTextField(author, stringResource(R.string.edt_cp_author)) { author = it.take(60) } }
        else OutlinedTextField(name,{name=it.take(80)},label={Text(stringResource(R.string.edt_cp_name))},modifier=Modifier.fillMaxWidth())
        if (!am) OutlinedTextField(author,{author=it.take(60)},label={Text(stringResource(R.string.edt_cp_author))},modifier=Modifier.fillMaxWidth())
        Row {
            PresetButton(stringResource(R.string.edt_cp_publish),name.isNotBlank()&&author.isNotBlank()&&!busy){val data=captions.capturePreset(name.trim());scope.launch{busy=true;runCatching{withContext(Dispatchers.IO){library.publish(library.save(data),author.trim())}}.onSuccess{message=publishedMsg;tab=1;load()}.onFailure{message=it.message};busy=false}}
        }
    }
    if(busy)LinearProgressIndicator(modifier=Modifier.fillMaxWidth())
    message?.let{ if (am) CapNote(it, AureaColors.Muted) else Text(it) }
    items.forEach { entry ->
        Column(Modifier.fillMaxWidth().padding(vertical=8.dp)) {
            Text(entry.optString("name"),style=if (am) com.aurea.aurea.ui.theme.AureaType.BodySmall else MaterialTheme.typography.titleMedium)
            Text(style = if (am) com.aurea.aurea.ui.theme.AureaType.BodySmall.copy(color = AureaColors.FxTipText, fontSize = 11.5.sp) else androidx.compose.material3.LocalTextStyle.current, text = stringResource(R.string.edt_cp_meta,entry.optString("author",onDevice),entry.optInt("version",1),entry.optInt("likes"),entry.optInt("downloads")))
            FlowRow(horizontalArrangement = Arrangement.spacedBy(if (am) 6.dp else 0.dp), verticalArrangement = Arrangement.spacedBy(if (am) 6.dp else 0.dp)) {
                PresetButton(stringResource(R.string.edt_cp_use),captions.track!=null&&!busy){scope.launch{busy=true;runCatching{withContext(Dispatchers.IO){library.download(entry)}}.onSuccess{captions.applyPreset(it.getJSONObject("preset").toString());message=appliedMsg}.onFailure{message=it.message};busy=false}}
                PresetButton(stringResource(R.string.edt_cp_download),!busy){scope.launch{busy=true;runCatching{withContext(Dispatchers.IO){library.download(entry)}}.onSuccess{message=offlineMsg}.onFailure{message=it.message};busy=false}}
                if(tab in 1..3)PresetButton(stringResource(R.string.edt_cp_like),!busy){scope.launch{busy=true;runCatching{withContext(Dispatchers.IO){library.like(entry)}}.onSuccess{message=likedMsg}.onFailure{message=it.message};busy=false}}
                // Comunidade e baixados vieram de outra pessoa: dá para denunciar ("Meus" não).
                if(tab!=0)CaptionPresetReportAction(entry,library,enabled=!busy){message=reportedMsg}
            }
        }
    }
}

/** Ação de um modelo: no jeito do AM é o botão baixo do painel; fora dele, o botão de texto de antes. */
@Composable
private fun PresetButton(label: String, enabled: Boolean, onClick: () -> Unit) {
    if (com.aurea.aurea.ui.ds.LocalAmParams.current) CapAction(label, enabled = enabled, onClick = onClick)
    else TextButton(enabled = enabled, onClick = onClick) { Text(label) }
}
