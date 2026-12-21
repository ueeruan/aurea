package com.aurea.aurea.state

import android.util.Log
import com.aurea.aurea.engine.AureaEngine
import org.json.JSONObject
import java.io.File

// =============================================================================
//  LIXEIRA DE PROJETOS (1.2.5) — par do ProjectTrash.swift do iOS.
//
//  "Apagar" na Home move o projeto para `projetos/lixeira/<id>/` (motor:
//  project/ProjectTrash.hpp — o que anda com ele, o prazo de 30 dias e o nome
//  livre ao restaurar). Na lixeira a mídia continua contando como usada; só
//  "Apagar de vez" (ou o prazo) libera a mídia, pela mesma porta do motor do
//  apagar antigo (AppStorage.planRelease/release).
// =============================================================================

/** Uma entrada da lixeira, como o motor devolve (9 campos por entrada). */
data class TrashEntry(
    val id: String,
    val directory: String,
    /** O `.aurea` dentro da lixeira (é ele que o plano de mídia lê ao apagar de vez). */
    val projectFile: String,
    val originalPath: String,
    val thumbnailPath: String?,
    val title: String,
    val deletedAtMs: Long,
    val expiresAtMs: Long,
    val bytes: Long,
) {
    /** Dias inteiros que faltam até sair sozinho (0 = sai hoje). */
    fun daysLeft(nowMs: Long): Int = (((expiresAtMs - nowMs).coerceAtLeast(0L) + DAY_MS - 1) / DAY_MS).toInt()

    companion object {
        private const val DAY_MS = 24L * 3600 * 1000
    }
}

object ProjectTrash {
    private const val TAG = "AureaTrash"
    /** O mesmo nome de `trash::kFolder` (ProjectTrash.hpp). */
    const val FOLDER = "lixeira"
    private const val FIELDS = 9

    fun folder(projectsDir: File): File = File(projectsDir, FOLDER)

    /** Move para a lixeira. false = o motor não conseguiu (o projeto fica onde está). */
    fun move(project: String, thumbs: File, projectsDir: File): Boolean {
        val r = runCatching {
            AureaEngine.nativeTrashMove(project, thumbs.absolutePath, folder(projectsDir).absolutePath, System.currentTimeMillis() / 1000)
        }.getOrNull()
        if (r == null) Log.w(TAG, "nao foi para a lixeira: ${File(project).name}")
        return r != null
    }

    fun list(projectsDir: File): List<TrashEntry> {
        val flat = runCatching { AureaEngine.nativeTrashList(folder(projectsDir).absolutePath) }.getOrNull() ?: return emptyList()
        return (0 until flat.size / FIELDS).map { i ->
            val f = flat.copyOfRange(i * FIELDS, i * FIELDS + FIELDS)
            TrashEntry(
                id = f[0], directory = f[1], projectFile = f[2], originalPath = f[3],
                thumbnailPath = f[4].ifEmpty { null },
                title = titleOf(f[5], f[2]),
                deletedAtMs = (f[6].toLongOrNull() ?: 0L) * 1000,
                expiresAtMs = (f[7].toLongOrNull() ?: 0L) * 1000,
                bytes = f[8].toLongOrNull() ?: 0L,
            )
        }
    }

    /**
     * Volta o projeto. O sidecar do Android guarda o caminho absoluto da miniatura:
     * com o nome livre (" (2)") ele aponta para a miniatura de OUTRO projeto, então
     * é regravado para a do nome restaurado. null = falhou.
     */
    fun restore(entry: TrashEntry, thumbs: File, projectsDir: File): String? {
        val back = runCatching {
            AureaEngine.nativeTrashRestore(folder(projectsDir).absolutePath, entry.id, thumbs.absolutePath)
        }.getOrNull() ?: return null
        val meta = File(back + EditorStore.META_SUFFIX)
        if (meta.exists()) runCatching {
            val j = JSONObject(meta.readText())
            val thumb = File(thumbs, File(back).nameWithoutExtension + ".jpg")
            if (thumb.exists()) j.put("thumbnail", thumb.absolutePath) else j.remove("thumbnail")
            meta.writeText(j.toString())
        }.onFailure { Log.w(TAG, "sidecar restaurado sem ajuste: ${it.message}") }
        return back
    }

    /** Apaga a entrada de vez: bytes liberados (-1 = não era entrada). */
    fun remove(entry: TrashEntry, projectsDir: File): Long =
        runCatching { AureaEngine.nativeTrashRemove(folder(projectsDir).absolutePath, entry.id) }.getOrDefault(-1L)

    private fun titleOf(metaPath: String, projectFile: String): String {
        val fallback = File(projectFile).nameWithoutExtension
        if (metaPath.isEmpty()) return fallback
        return runCatching {
            val f = File(metaPath)
            if (f.length() > 256 * 1024) null else JSONObject(f.readText()).optString("title").takeIf { it.isNotBlank() }
        }.getOrNull() ?: fallback
    }
}
