package com.aurea.aurea.community

import android.graphics.Bitmap
import android.graphics.BitmapFactory
import android.media.MediaMetadataRetriever
import android.net.Uri
import android.os.Build
import android.util.LruCache
import org.json.JSONObject
import org.json.JSONArray
import java.io.File
import java.io.IOException
import java.io.InputStream
import java.io.ByteArrayOutputStream
import java.net.HttpURLConnection
import java.net.URI
import java.net.URL
import java.net.URLEncoder

internal data class CommunityProfile(val id: String, val username: String, val name: String, val bio: String = "",
    val avatar: String? = null, val verification: String = "", val followers: Int = 0, val following: Int = 0,
    val posts: Int = 0, val followed: Boolean = false, val blocked: Boolean = false, val banner: CommunityBanner? = null)
/** 1.1.5: banner do perfil. Imagem parada ou GIF; o servidor limita tamanho, duração e lados. */
internal data class CommunityBanner(val asset: CommunityAsset, val animated: Boolean)
internal data class CommunityAsset(val id: String, val kind: String, val name: String, val bytes: Long) {
    val isMedia: Boolean get() = kind == "image" || kind == "video"
}
internal data class CommunityPost(val id: String, val body: String, val createdAt: Long, val author: CommunityProfile,
    val asset: CommunityAsset?, val likes: Int, val comments: Int, val liked: Boolean, val category: String = "",
    val media: CommunityAsset? = null, val highlighted: Boolean = false)
internal data class CommunityComment(val id: String, val body: String, val createdAt: Long, val author: CommunityProfile,
    val replyName: String? = null)
internal data class CommunityNotice(val id: String, val post: String, val kind: String, val name: String, val createdAt: Long, val unread: Boolean)
internal class CommunityFailure(val code: String) : IOException(code)
internal fun JSONObject.profile() = CommunityProfile(getString("id"), optString("username"), optString("name"),
    optString("bio"), optString("avatar").takeIf { it.isNotBlank() && it != "null" }, optString("verification"),
    optInt("followers"), optInt("following"), optInt("posts"), optBoolean("followed"), optBoolean("blocked"),
    optJSONObject("banner")?.let { CommunityBanner(it.asset(), it.optBoolean("animated")) })
internal fun JSONObject.asset() = CommunityAsset(getString("id"), getString("kind"), getString("name"), getLong("bytes"))
internal fun JSONObject.post() = CommunityPost(getString("id"), optString("body"), getLong("createdAt"),
    getJSONObject("author").profile(), optJSONObject("asset")?.asset(), optInt("likes"), optInt("comments"),
    optBoolean("liked"), optString("category"), optJSONObject("media")?.asset(), optBoolean("highlighted"))
internal fun JSONObject.notice() = CommunityNotice(getString("id"), getString("post"), getString("kind"),
    optString("name"), getLong("createdAt"), optBoolean("unread"))
/** Item da Loja da Comunidade. `type`: plugin, effect ou preset; `format`: plugin ou preset. */
internal data class StoreItem(val id: String, val type: String, val format: String, val name: String, val description: String,
    val tutorialUrl: String, val photos: Int, val pluginId: String?, val version: String, val presetKind: String?,
    val network: List<String>, val clipboard: Boolean, val files: Boolean, val hasScript: Boolean,
    val downloads: Int, val likes: Int, val liked: Boolean, val bytes: Long, val status: String, val reviewNote: String,
    val mine: Boolean, val author: CommunityProfile, val createdAt: Long)
internal fun JSONObject.storeItem(): StoreItem {
    val perms = optJSONObject("permissions") ?: JSONObject()
    val network = perms.optJSONArray("network")?.let { a -> (0 until a.length()).map { a.optString(it) } } ?: emptyList()
    fun opt(key: String) = optString(key).takeIf { it.isNotEmpty() && it != "null" }
    return StoreItem(getString("id"), getString("type"), getString("format"), optString("name"), optString("description"),
        optString("tutorialUrl"), optInt("photos"), opt("pluginId"), optString("version"), opt("presetKind"),
        network, perms.optBoolean("clipboard"), perms.optBoolean("files"), optBoolean("hasScript"),
        optInt("downloads"), optInt("likes"), optBoolean("liked"), optLong("bytes"), optString("status"), optString("reviewNote"),
        optBoolean("mine"), getJSONObject("author").profile(), optLong("createdAt"))
}
internal fun JSONObject.comment() = CommunityComment(getString("id"), getString("body"), getLong("createdAt"), getJSONObject("author").profile(),
    optString("replyName").takeIf { it.isNotBlank() && it != "null" })
internal fun <T> JSONArray?.mapObjects(transform: (JSONObject) -> T): List<T> = if (this == null) emptyList() else (0 until length()).map { transform(getJSONObject(it)) }
internal fun JSONObject.nextCursor(): String? = optString("cursor").takeIf { it.isNotEmpty() && it != "null" }

// Denúncias (Google Play: conteúdo gerado pelo usuário). Os motivos e os
// alvos são os mesmos que o servidor aceita; o que não passa aqui ele recusa.
// 22/11/2026: sem "ai_video" (a geração de vídeo por IA saiu do app).
internal val reportReasons = listOf("spam", "nudity", "violence", "hate", "harassment", "illegal", "copyright", "other")
internal const val REPORT_DETAILS_MAX = 500
private val reportKinds = setOf("post", "comment", "user", "store", "mural")
/** Todos os alvos são UUID. */
internal fun isReportTarget(kind: String, id: String): Boolean =
    kind in reportKinds && id.matches(Regex("[0-9a-f-]{36}"))
/** Corta em [REPORT_DETAILS_MAX] sem partir um emoji (par substituto) ao meio. */
internal fun String.clipReportDetails(): String =
    if (length <= REPORT_DETAILS_MAX) this else take(if (this[REPORT_DETAILS_MAX - 1].isHighSurrogate()) REPORT_DETAILS_MAX - 1 else REPORT_DETAILS_MAX)
/** Corpo comum às denúncias da comunidade e dos presets de legenda; detalhe vazio não vai. */
internal fun reportBody(reason: String, details: String): JSONObject {
    require(reason in reportReasons) { "invalid_report" }
    return JSONObject().put("reason", reason).apply { details.trim().clipReportDetails().takeIf { it.isNotEmpty() }?.let { put("details", it) } }
}

private fun InputStream.readBounded(limit: Int): ByteArray {
    val out = ByteArrayOutputStream(); val buffer = ByteArray(8192)
    while (out.size() <= limit) { val n = read(buffer, 0, minOf(buffer.size, limit + 1 - out.size())); if (n < 0) break; out.write(buffer, 0, n) }
    return out.toByteArray()
}

internal open class CommunityApi(private val token: String,
    private val root: String = "https://aurea-ai-discovery.aureaapp.workers.dev/api/community") {
    companion object : com.aurea.aurea.engine.TrimmableImageCache {
        init { com.aurea.aurea.engine.UiImageCaches.register(this) }
        override fun releaseImages() {
            avatars.evictAll()
            mediaImages.evictAll()
        }
        private const val BANNER_FILES = 12
        fun query(value: String): String = URLEncoder.encode(value, "UTF-8")
        private val avatars = object : LruCache<String, Bitmap>(4 * 1024 * 1024) {
            override fun sizeOf(key: String, value: Bitmap) = value.allocationByteCount
        }
        private val mediaImages = object : LruCache<String, Bitmap>(16 * 1024 * 1024) {
            override fun sizeOf(key: String, value: Bitmap) = value.allocationByteCount
        }
    }
    private fun open(path: String, method: String): HttpURLConnection = (URI(root + path).toURL().openConnection() as HttpURLConnection).apply {
        requestMethod = method; connectTimeout = 15_000; readTimeout = 60_000; instanceFollowRedirects = false
        setRequestProperty("Authorization", "Bearer $token"); setRequestProperty("Accept", "application/json")
    }
    private fun response(c: HttpURLConnection): JSONObject {
        val status = c.responseCode
        val stream = if (status in 200..299) c.inputStream else c.errorStream
        val data = stream?.use { it.readBounded(1024 * 1024) } ?: byteArrayOf()
        if (data.size > 1024 * 1024) throw CommunityFailure("invalid_response")
        val value = runCatching { JSONObject(data.toString(Charsets.UTF_8)) }.getOrElse { throw CommunityFailure("community_unavailable") }
        if (status !in 200..299) throw CommunityFailure(value.optString("error", "community_unavailable"))
        return value
    }
    open fun request(path: String, method: String = "GET", body: JSONObject? = null): JSONObject {
        val c = open(path, method)
        try {
            if (body != null) {
                val data = body.toString().toByteArray(Charsets.UTF_8)
                c.doOutput = true; c.setFixedLengthStreamingMode(data.size); c.setRequestProperty("Content-Type", "application/json")
                c.outputStream.use { it.write(data) }
            }
            return response(c)
        } finally { c.disconnect() }
    }
    /** 201 (nova) e 200 (já denunciado por esta conta) são sucesso para quem denuncia. */
    fun report(kind: String, id: String, reason: String, details: String = "") {
        if (!isReportTarget(kind, id)) throw CommunityFailure("invalid_report")
        request("/reports", "POST", reportBody(reason, details).put("kind", kind).put("id", id))
    }
    /** Bloquear também desfaz o seguir nos dois sentidos; o servidor esconde o resto. */
    fun block(id: String, blocked: Boolean): CommunityProfile =
        request("/profiles/$id/block", if (blocked) "PUT" else "DELETE").getJSONObject("profile").profile()
    fun upload(file: File, kind: String, name: String = file.name): CommunityAsset {
        val max = if (kind == "avatar") 512L * 1024 else if (kind == "preset") 1024L * 1024 else 50L * 1024 * 1024
        return uploadFile("/assets", file, kind, name, max)
    }
    fun uploadMedia(file: File, kind: String): CommunityAsset =
        uploadFile("/media", file, kind, file.name, if (kind == "image") CommunityImageLimit else CommunityVideoLimit)

    /** Banner do perfil: só fica público quando o PUT /me aponta para ele. */
    fun uploadBanner(file: File): CommunityAsset =
        uploadFile("/media", file, "image", file.name, CommunityGifLimit, "&purpose=banner")

    /** O arquivo do banner, do disco quando já foi baixado (um id nunca muda de conteúdo). */
    fun bannerFile(asset: CommunityAsset, cacheDir: File): File {
        if (!asset.id.matches(Regex("[a-f0-9-]{36}"))) throw CommunityFailure("invalid_file")
        val dir = File(cacheDir, "community-banners").apply { mkdirs() }
        val file = File(dir, asset.id)
        if (file.length() == asset.bytes) { file.setLastModified(System.currentTimeMillis()); return file }
        val temp = File.createTempFile("banner-", ".tmp", dir)
        try {
            download(asset, temp)
            if (!temp.renameTo(file)) throw CommunityFailure("invalid_file")
        } finally { temp.delete() }
        dir.listFiles()?.sortedByDescending { it.lastModified() }?.drop(BANNER_FILES)?.forEach { it.delete() }
        return file
    }

    private fun uploadFile(path: String, file: File, kind: String, name: String, max: Long, options: String = ""): CommunityAsset {
        if (file.length() !in 1..max) throw CommunityFailure("file_too_large")
        val c = open("$path?kind=$kind&name=${query(name)}$options", "POST")
        try {
            c.doOutput = true; c.setFixedLengthStreamingMode(file.length()); c.setRequestProperty("Content-Type", "application/octet-stream")
            file.inputStream().use { input -> c.outputStream.use { input.copyTo(it) } }
            return response(c).asset()
        } finally { c.disconnect() }
    }

    open fun mediaUrl(asset: CommunityAsset): String? =
        if (asset.id.matches(Regex("[a-f0-9-]{36}"))) "$root/media/${asset.id}" else null

    fun shareText(post: CommunityPost): String {
        val author = post.author.username.takeIf { it.isNotBlank() }?.let { "@$it" } ?: post.author.name
        val link = post.media?.let(::mediaUrl) ?: post.asset
            ?.takeIf { it.id.matches(Regex("[a-f0-9-]{36}")) }?.let { "$root/assets/${it.id}" }
        return listOfNotNull(author.takeIf { it.isNotBlank() }, post.body.takeIf { it.isNotBlank() }, link)
            .joinToString("\n\n")
    }

    private fun openMedia(asset: CommunityAsset): HttpURLConnection {
        val url = mediaUrl(asset) ?: throw CommunityFailure("invalid_file")
        fun request(url: URL) = (url.openConnection() as HttpURLConnection).apply {
            connectTimeout = 8_000; readTimeout = 30_000; instanceFollowRedirects = false
        }
        val initial = request(URI(url).toURL())
        try {
            if (initial.responseCode !in 300..399) return initial
            val location = initial.getHeaderField("Location") ?: throw CommunityFailure("invalid_file")
            val cdn = URI(location)
            if (cdn.scheme != "https" || cdn.host != "media.aureaeditor.com" || cdn.userInfo != null ||
                (cdn.port != -1 && cdn.port != 443)) throw CommunityFailure("invalid_file")
            initial.disconnect()
            return request(cdn.toURL())
        } catch (e: Exception) {
            initial.disconnect()
            throw e
        }
    }

    fun postImage(asset: CommunityAsset, maxSide: Int): Bitmap? {
        if (asset.bytes !in 1..CommunityImageLimit) return null
        val key = "${asset.id}:$maxSide"
        mediaImages.get(key)?.let { return it }
        val c = openMedia(asset)
        return try {
            if (c.responseCode != 200) return null
            val data = c.inputStream.use { it.readBounded(CommunityImageLimit.toInt()) }
            if (data.size.toLong() != asset.bytes) return null
            val bounds = BitmapFactory.Options().apply { inJustDecodeBounds = true }
            BitmapFactory.decodeByteArray(data, 0, data.size, bounds)
            val sample = com.aurea.aurea.engine.ImageMemoryPolicy.sampleSize(
                bounds.outWidth, bounds.outHeight, maxSide, maxSide.toLong() * maxSide,
            ) ?: return null
            BitmapFactory.decodeByteArray(data, 0, data.size, BitmapFactory.Options().apply { inSampleSize = sample })
                ?.also { mediaImages.put(key, it) }
        } catch (_: OutOfMemoryError) {
            mediaImages.evictAll(); null
        } finally { c.disconnect() }
    }

    fun videoPoster(asset: CommunityAsset, maxSide: Int): Bitmap? {
        if (Build.VERSION.SDK_INT < 27 || asset.kind != "video" || asset.bytes !in 1..CommunityVideoLimit) return null
        val url = mediaUrl(asset) ?: return null
        val key = "video:${asset.id}:$maxSide"
        mediaImages.get(key)?.let { return it }
        val retriever = MediaMetadataRetriever()
        return try {
            if (url.startsWith("file://")) retriever.setDataSource(Uri.parse(url).path ?: return null)
            else retriever.setDataSource(url, emptyMap())
            retriever.getScaledFrameAtTime(0, MediaMetadataRetriever.OPTION_CLOSEST_SYNC, maxSide, maxSide)
                ?.also { mediaImages.put(key, it) }
        } catch (_: OutOfMemoryError) {
            mediaImages.evictAll()
            null
        } finally {
            retriever.release()
        }
    }
    fun download(asset: CommunityAsset, target: File): String {
        val max = when (asset.kind) {
            "image" -> CommunityImageLimit
            "video" -> CommunityVideoLimit
            else -> 50L * 1024 * 1024
        }
        if (asset.bytes !in 1..max || !asset.id.matches(Regex("[a-f0-9-]{36}"))) throw CommunityFailure("invalid_file")
        val c = if (asset.isMedia) openMedia(asset) else open("/assets/${asset.id}", "GET")
        try {
            if (c.responseCode != 200) throw CommunityFailure("community_unavailable")
            val mime = c.contentType.orEmpty().substringBefore(';').lowercase()
            if (asset.isMedia && !mime.startsWith(asset.kind + "/")) throw CommunityFailure("invalid_file")
            c.inputStream.use { input -> target.outputStream().use { out ->
                val buf = ByteArray(64 * 1024); var total = 0L
                while (true) { val n = input.read(buf); if (n < 0) break; total += n
                    if (total > asset.bytes) throw CommunityFailure("invalid_file"); out.write(buf, 0, n) }
                if (total != asset.bytes) throw CommunityFailure("invalid_file")
            } }
            return mime
        } catch (e: Exception) { target.delete(); throw e } finally { c.disconnect() }
    }
    // ------------------------------------------------------------------
    // Loja da Comunidade (0.4.6): plugins, efeitos e presets.
    // ------------------------------------------------------------------
    /**
     * A Loja aceita envios? O servidor responde pelo bucket R2 (aurea-community-files):
     * sem ele o botão fica "Em breve". Servidor antigo sem a rota = não.
     */
    fun storeReady(): Boolean = try { request("/store/config").optBoolean("uploads") } catch (_: Exception) { false }

    /** Pacote (.aureaplugin / preset .json) ou foto de exemplo; o servidor confere o conteúdo. */
    fun storeUpload(file: File, role: String, name: String): JSONObject {
        val max = when { role == "photo" -> 3L * 1024 * 1024; name.endsWith(".json", true) -> 1024L * 1024; else -> 20L * 1024 * 1024 }
        if (file.length() !in 1..max) throw CommunityFailure("file_too_large")
        val c = open("/store/files?role=$role&name=${query(name)}", "POST")
        try {
            c.doOutput = true; c.setFixedLengthStreamingMode(file.length()); c.setRequestProperty("Content-Type", "application/octet-stream")
            file.inputStream().use { input -> c.outputStream.use { input.copyTo(it) } }
            return response(c)
        } finally { c.disconnect() }
    }
    /** Baixa o pacote do item (conta um download por pessoa por dia no servidor). */
    fun storeDownload(item: StoreItem, target: File) {
        if (item.bytes !in 1..20L * 1024 * 1024 || !item.id.matches(Regex("[a-f0-9-]{36}"))) throw CommunityFailure("invalid_file")
        val c = open("/store/${item.id}/package", "GET")
        try {
            if (c.responseCode != 200) throw CommunityFailure("community_unavailable")
            c.inputStream.use { input -> target.outputStream().use { out ->
                val buf = ByteArray(64 * 1024); var total = 0L
                while (true) { val n = input.read(buf); if (n < 0) break; total += n
                    if (total > item.bytes) throw CommunityFailure("invalid_file"); out.write(buf, 0, n) }
                if (total != item.bytes) throw CommunityFailure("invalid_file")
            } }
        } catch (e: Exception) { target.delete(); throw e } finally { c.disconnect() }
    }
    /** Foto de exemplo do item (cache em memória, decodificada no tamanho da tela). */
    fun storePhoto(id: String, index: Int, maxSide: Int = 1080): Bitmap? {
        val key = "store:$id:$index:$maxSide"
        avatars.get(key)?.let { return it }
        if (!id.matches(Regex("[a-f0-9-]{36}")) || index !in 0..3) return null
        val c = open("/store/$id/photos/$index", "GET")
        return try {
            if (c.responseCode != 200) return null
            val data = c.inputStream.use { it.readBounded(3 * 1024 * 1024) }
            if (data.size > 3 * 1024 * 1024) return null
            val bounds = BitmapFactory.Options().apply { inJustDecodeBounds = true }
            BitmapFactory.decodeByteArray(data, 0, data.size, bounds)
            if (bounds.outWidth <= 0 || bounds.outHeight <= 0) return null
            val sample = com.aurea.aurea.engine.ImageMemoryPolicy.sampleSize(bounds.outWidth, bounds.outHeight, maxSide, maxSide.toLong() * maxSide) ?: return null
            BitmapFactory.decodeByteArray(data, 0, data.size, BitmapFactory.Options().apply { inSampleSize = sample })?.also { avatars.put(key, it) }
        } catch (_: OutOfMemoryError) {
            avatars.evictAll(); null
        } finally { c.disconnect() }
    }
    fun avatar(id: String): Bitmap? {
        avatars.get(id)?.let { return it }
        if (!id.matches(Regex("[a-f0-9-]{36}"))) return null
        val c = open("/assets/$id", "GET")
        return try {
            if (c.responseCode != 200) return null
            val data = c.inputStream.use { it.readBounded(512 * 1024) }
            if (data.size > 512 * 1024) return null
            val bounds = BitmapFactory.Options().apply { inJustDecodeBounds = true }
            BitmapFactory.decodeByteArray(data, 0, data.size, bounds)
            if (bounds.outWidth <= 0 || bounds.outHeight <= 0) return null
            val sample = com.aurea.aurea.engine.ImageMemoryPolicy.sampleSize(bounds.outWidth, bounds.outHeight, 384, 384L * 384) ?: return null
            val opts = BitmapFactory.Options().apply { inSampleSize = sample }
            BitmapFactory.decodeByteArray(data, 0, data.size, opts)?.also { avatars.put(id, it) }
        } catch (_: OutOfMemoryError) {
            avatars.evictAll(); null
        } finally { c.disconnect() }
    }
}
