package android.content

import android.database.Cursor
import android.database.MatrixCursor
import android.net.Uri
import android.os.ParcelFileDescriptor
import android.provider.OpenableColumns
import java.io.File
import java.io.FileInputStream
import java.io.FileOutputStream
import java.io.InputStream
import java.io.OutputStream

/**
 * No PC todo `Uri` é um arquivo (`file:`): o seletor de arquivos do Windows
 * devolve caminhos, não `content://`. Abrir, consultar nome/tamanho e o tipo
 * MIME saem do próprio arquivo.
 */
class ContentResolver private constructor() {

    fun openInputStream(uri: Uri): InputStream? = uri.toFile()?.takeIf { it.isFile }?.let { FileInputStream(it) }

    fun openOutputStream(uri: Uri): OutputStream? = openOutputStream(uri, "w")

    fun openOutputStream(uri: Uri, mode: String): OutputStream? =
        uri.toFile()?.let { f -> f.parentFile?.mkdirs(); FileOutputStream(f, mode.contains('a')) }

    fun openFileDescriptor(uri: Uri, mode: String): ParcelFileDescriptor? =
        uri.toFile()?.let { ParcelFileDescriptor.open(it, mode) }

    fun openAssetFileDescriptor(uri: Uri, mode: String): android.content.res.AssetFileDescriptor? =
        openFileDescriptor(uri, mode)?.let { android.content.res.AssetFileDescriptor(it) }

    fun getType(uri: Uri): String? = uri.toFile()?.let(::typeOf)

    fun query(uri: Uri, projection: Array<String>?, selection: String?, selectionArgs: Array<String>?, sortOrder: String?): Cursor? {
        val f = uri.toFile() ?: return null
        val cols = projection ?: arrayOf(OpenableColumns.DISPLAY_NAME, OpenableColumns.SIZE)
        val c = MatrixCursor(cols)
        if (!f.exists()) return c
        c.addRow(cols.map { col ->
            when (col) {
                OpenableColumns.DISPLAY_NAME, "_display_name", "title" -> f.name
                OpenableColumns.SIZE, "_size" -> f.length()
                "_data" -> f.absolutePath
                "mime_type" -> typeOf(f)
                "date_modified", "last_modified" -> f.lastModified() / 1000
                "duration" -> null
                else -> null
            }
        }.toTypedArray())
        return c
    }

    fun query(uri: Uri, projection: Array<String>?, queryArgs: android.os.Bundle?, cancellationSignal: Any?): Cursor? =
        query(uri, projection, null, null, null)

    fun insert(uri: Uri, values: ContentValues?): Uri? {
        // MediaStore: salvar na galeria vira salvar em Vídeos/Imagens do usuário.
        val name = values?.getAsString("_display_name") ?: return null
        val rel = values.getAsString("relative_path")
        val mime = values.getAsString("mime_type") ?: ""
        val base = when {
            mime.startsWith("image") -> com.aurea.pc.PcPaths.pictures
            mime.startsWith("audio") -> com.aurea.pc.PcPaths.music
            else -> com.aurea.pc.PcPaths.videos
        }
        // As pastas do PC já terminam em "Aurea": "Movies/Aurea" não vira uma segunda pasta dentro dela.
        val dir = if (rel != null) File(base, rel.substringAfter('/').trim('/').removePrefix("Aurea").trim('/')).apply { mkdirs() } else base
        return Uri.fromFile(File(dir, name))
    }

    fun update(uri: Uri, values: ContentValues?, where: String?, selectionArgs: Array<String>?): Int = 1
    fun delete(uri: Uri, where: String?, selectionArgs: Array<String>?): Int = if (uri.toFile()?.delete() == true) 1 else 0

    fun takePersistableUriPermission(uri: Uri, modeFlags: Int) {}
    fun releasePersistableUriPermission(uri: Uri, modeFlags: Int) {}
    val persistedUriPermissions: List<UriPermission> get() = emptyList()

    fun registerContentObserver(uri: Uri, notifyForDescendants: Boolean, observer: android.database.ContentObserver) {}
    fun unregisterContentObserver(observer: android.database.ContentObserver) {}
    fun notifyChange(uri: Uri, observer: android.database.ContentObserver?) {}

    fun loadThumbnail(uri: Uri, size: android.util.Size, signal: Any?): android.graphics.Bitmap =
        com.aurea.pc.PcMedia.thumbnail(uri.toFile() ?: throw java.io.FileNotFoundException(uri.toString()), size.width, size.height)
            ?: throw java.io.IOException("sem miniatura: $uri")

    class UriPermission(val uri: Uri, val isReadPermission: Boolean, val isWritePermission: Boolean, val persistedTime: Long)

    companion object {
        val app = ContentResolver()
        const val SCHEME_CONTENT = "content"
        const val SCHEME_FILE = "file"
        const val SCHEME_ANDROID_RESOURCE = "android.resource"
        const val QUERY_ARG_SQL_SELECTION = "android:query-arg-sql-selection"

        /**
         * O tipo pelo nome; sem extensão conhecida (mídia de projeto do iPhone, .wmv, .ts…), pelo começo
         * do arquivo. Antes um vídeo assim entrava como foto: clipe cinza, e a exportação parava nele.
         */
        fun typeOf(f: File): String {
            val byName = mimeOf(f.name)
            if (byName != "application/octet-stream") return byName
            val h = runCatching { f.inputStream().use { it.readNBytes(400) } }.getOrNull() ?: return byName
            if (h.size < 16) return byName
            fun at(i: Int, s: String) = s.indices.all { h[i + it] == s[it].code.toByte() }
            fun hex(vararg v: Int) = v.indices.all { h[it] == v[it].toByte() }
            fun sync(i: Int, step: Int) = h.size > i + step && h[i] == 0x47.toByte() && h[i + step] == 0x47.toByte()
            return when {
                hex(0x89, 'P'.code, 'N'.code, 'G'.code) -> "image/png"
                hex(0xFF, 0xD8, 0xFF) -> "image/jpeg"
                at(0, "GIF8") -> "image/gif"
                at(0, "RIFF") && at(8, "WEBP") -> "image/webp"
                at(0, "RIFF") && at(8, "WAVE") -> "audio/wav"
                at(0, "RIFF") && at(8, "AVI ") -> "video/x-msvideo"
                at(0, "ID3") -> "audio/mpeg"
                at(0, "fLaC") -> "audio/flac"
                at(0, "FLV") -> "video/x-flv"
                at(4, "ftyphei") || at(4, "ftypmif1") || at(4, "ftypmsf1") -> "image/heif"
                at(4, "ftypavif") -> "image/avif"
                sync(0, 188) || sync(4, 192) -> "video/mp2t"
                hex(0, 0, 1, 0xBA) || hex(0, 0, 1, 0xB3) -> "video/mpeg"
                at(4, "ftyp") || at(4, "moov") || at(4, "mdat") || at(4, "wide") || at(4, "free") || at(0, "OggS") ||
                    hex(0x1A, 0x45, 0xDF, 0xA3) || hex(0x30, 0x26, 0xB2, 0x75) -> {
                    val probe = com.aurea.pc.PcMedia.probe(f)
                    when {
                        probe[android.media.MediaMetadataRetriever.METADATA_KEY_HAS_VIDEO] == "yes" -> "video/mp4"
                        probe[android.media.MediaMetadataRetriever.METADATA_KEY_HAS_AUDIO] == "yes" -> "audio/mp4"
                        else -> byName
                    }
                }
                else -> byName
            }
        }

        fun mimeOf(name: String): String = when (name.substringAfterLast('.', "").lowercase()) {
            "mp4", "m4v" -> "video/mp4"
            "mov" -> "video/quicktime"
            "mkv" -> "video/x-matroska"
            "webm" -> "video/webm"
            "avi" -> "video/x-msvideo"
            "3gp" -> "video/3gpp"
            "png" -> "image/png"
            "jpg", "jpeg" -> "image/jpeg"
            "webp" -> "image/webp"
            "gif" -> "image/gif"
            "bmp" -> "image/bmp"
            "heic", "heif" -> "image/heif"
            "svg" -> "image/svg+xml"
            "psd" -> "image/vnd.adobe.photoshop"
            "mp3" -> "audio/mpeg"
            "wav" -> "audio/wav"
            "m4a", "aac" -> "audio/mp4"
            "ogg", "opus" -> "audio/ogg"
            "flac" -> "audio/flac"
            "json", "lottie" -> "application/json"
            "zip", "aureapkg" -> "application/zip"
            "ttf" -> "font/ttf"
            "otf" -> "font/otf"
            "glb" -> "model/gltf-binary"
            "gltf" -> "model/gltf+json"
            "obj" -> "model/obj"
            "fbx" -> "application/octet-stream"
            "srt" -> "application/x-subrip"
            "txt" -> "text/plain"
            else -> "application/octet-stream"
        }
    }
}

/** `file:` → arquivo. Qualquer outro esquema não existe no PC. */
fun Uri.toFile(): File? = when (scheme) {
    "file", null -> path?.let { File(it) }
    else -> null
}
