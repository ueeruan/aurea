package com.aurea.aurea.community

import android.content.Context
import android.net.Uri
import com.aurea.aurea.R
import com.aurea.aurea.presets.PresetKind
import com.aurea.aurea.state.EditorStore
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.withContext
import org.json.JSONObject
import java.io.File
import java.util.UUID

/**
 * Baixa o anexo de um post (projeto ou preset) e o põe no app: o projeto entra na lista
 * pelo mesmo importador do "Importar arquivo do projeto" (totalmente editável) e o preset
 * vai para a biblioteca de presets. Usado pelo download da Comunidade e pelo "Usar" de
 * Modelos (20/12/2026). [onProjectImported] recebe o caminho do projeto que entrou.
 *
 * Falhas sobem como exceção ([CommunityFailure] para arquivo inválido); quem chama mostra o aviso.
 */
internal suspend fun importCommunityAsset(
    context: Context,
    store: EditorStore,
    api: CommunityApi,
    asset: CommunityAsset,
    onProjectImported: ((String) -> Unit)? = null,
) {
    if (asset.isMedia) throw CommunityFailure("invalid_file")
    val project = asset.kind == "project"
    val target = File(context.cacheDir, "community-${UUID.randomUUID()}.${if (project) "aureaproj" else "json"}")
    withContext(Dispatchers.IO) { api.download(asset, target) }
    if (project) {
        // O importador lê o arquivo depois; ele sai do cache quando a importação termina.
        store.importProjectFile(Uri.fromFile(target)) { path ->
            target.delete()
            if (path != null) onProjectImported?.invoke(path)
        }
        return
    }
    try {
        val source = withContext(Dispatchers.IO) { target.readText() }
        val obj = JSONObject(source)
        val kind = when (obj.getString("kind")) {
            "effects" -> PresetKind.Effects
            "text" -> PresetKind.Text
            "animation" -> PresetKind.Animation
            "caption" -> PresetKind.Caption
            "curve" -> PresetKind.Curve
            else -> throw CommunityFailure("invalid_preset")
        }
        val name = obj.optString("name").ifBlank { asset.name.removeSuffix(".json") }
        var free = name
        var n = 2
        while (store.presets.exists(kind, free)) { free = "$name ($n)"; n++ }
        if (store.presets.save(kind, free, source) == null) throw CommunityFailure("invalid_file")
        store.showToast(context.getString(R.string.social_saved))
    } finally {
        target.delete()
    }
}
