package com.aurea.pc

import com.aurea.aurea.editor.MediaItem
import com.aurea.aurea.mcp.AureaMcp
import com.aurea.aurea.mcp.McpDeviceGallery
import java.io.File
import java.io.RandomAccessFile
import java.nio.channels.FileLock
import java.util.concurrent.ConcurrentHashMap
import kotlinx.coroutines.delay
import kotlinx.coroutines.launch

/**
 * O que o AureaMCP precisa do PC: a "galeria do aparelho" (as pastas Vídeos e
 * Imagens da pessoa) e o link `aurea://mcp/pair?code=…`. O resto é o código do celular.
 */
object PcMcp {
    private const val FILES = 2000
    private val link get() = File(PcPaths.files, "link.txt")
    private var lock: FileLock? = null
    private val meta = ConcurrentHashMap<String, Map<Int, String>>()

    /** Segunda janela aberta por um link: entrega o link à primeira e sai. */
    fun handOver(args: Array<String>): Boolean {
        lock = runCatching { RandomAccessFile(File(PcPaths.files, "aberto.lock"), "rw").channel.tryLock() }.getOrNull()
        val url = args.firstOrNull { it.startsWith("aurea:", true) } ?: return false
        if (lock != null) { AureaMcp.openPairLink(url); return false }
        return runCatching { link.writeText(url) }.isSuccess
    }

    fun install() { McpDeviceGallery.source = ::gallery }

    fun watchLinks(window: java.awt.Window) {
        if (lock == null) return
        link.delete()
        PcApp.scope.launch {
            while (true) {
                delay(700)
                if (!link.isFile) continue
                val url = runCatching { link.readText() }.getOrDefault("")
                if (url.isEmpty()) continue
                link.delete()
                if (AureaMcp.openPairLink(url)) { (window as? java.awt.Frame)?.run { if (extendedState and java.awt.Frame.ICONIFIED != 0) extendedState = extendedState and java.awt.Frame.ICONIFIED.inv() }; window.toFront() }
            }
        }
    }

    private fun gallery(): List<MediaItem> {
        val roots = listOfNotNull(PcPaths.videos.parentFile, PcPaths.pictures.parentFile)
        val found = roots.flatMap { r -> r.walkTopDown().maxDepth(5).onEnter { !it.name.startsWith(".") }.filter { it.isFile }.take(20_000).toList() }
            .mapNotNull { f ->
                val type = android.content.ContentResolver.mimeOf(f.name)
                if (type.startsWith("video/") || type.startsWith("image/")) Triple(f, type.startsWith("video/"), f.lastModified()) else null
            }.sortedByDescending { it.third }.take(FILES)
        return found.mapIndexed { i, (f, video, at) ->
            // Medida e duração saem do arquivo: só dos mais novos, para a lista não demorar.
            val m = if (i < 60) meta.getOrPut("${f.path}|$at") { runCatching { PcMedia.probe(f) }.getOrDefault(emptyMap()) } else emptyMap()
            val dir = f.parentFile
            MediaItem(
                uri = android.net.Uri.fromFile(f), name = f.name, video = video,
                durationMs = m[android.media.MediaMetadataRetriever.METADATA_KEY_DURATION]?.toLongOrNull() ?: 0L,
                dateAdded = at / 1000, bucketId = dir.path.hashCode().toLong(), bucketName = dir.name,
                width = m[android.media.MediaMetadataRetriever.METADATA_KEY_VIDEO_WIDTH]?.toIntOrNull() ?: 0,
                height = m[android.media.MediaMetadataRetriever.METADATA_KEY_VIDEO_HEIGHT]?.toIntOrNull() ?: 0,
                sizeBytes = f.length(),
            )
        }
    }
}
