package com.aurea.aurea.presets

import org.json.JSONObject
import java.io.IOException
import java.io.InputStream
import java.net.HttpURLConnection
import java.net.URI
import java.net.URL

/**
 * 1.1.5 — presets por QR (par do `PresetShare.swift`). O preset da pessoa vai
 * para o Worker (`discovery/preset_share.js`), que devolve um id curto e o link
 * público `<origem>/p/<id>`; o QR leva esse link. Quem lê no Aurea baixa o
 * preset e ele entra em "Meus presets" depois de confirmar. Só o JSON do
 * preset viaja (nada do projeto nem de mídia).
 */
object PresetShareLink {
    /** O Worker (o endereço fixo do app) e o domínio do site, quando a rota /p/ estiver ligada lá. */
    val HOSTS = setOf("aurea-ai-discovery.aureaapp.workers.dev", "aureaeditor.com", "www.aureaeditor.com")
    /** O alfabeto do id (sem 0/o, 1/l/i), igual ao `PRESET_SHARE_ID` do Worker. */
    private val ID = Regex("^[23456789abcdefghjkmnpqrstuvwxyz]{10}$")

    /**
     * O id do preset em [text]: `aurea://preset/<id>`, `https://<host conhecido>/p/<id>`
     * ou — digitado no campo, com [allowBareId] — o código de 10 símbolos sozinho.
     * Qualquer outra coisa (outro site, outro caminho, id fora do alfabeto) = null.
     */
    fun idFrom(text: String?, allowBareId: Boolean = true): String? {
        val raw = text?.trim().orEmpty()
        if (raw.isEmpty() || raw.length > 512) return null
        if (allowBareId && ID.matches(raw.lowercase())) return raw.lowercase()
        val uri = runCatching { URI(raw) }.getOrNull() ?: return null
        val path = uri.path.orEmpty()
        val candidate = when (uri.scheme?.lowercase()) {
            "aurea" -> if (uri.host.equals("preset", ignoreCase = true)) path.trim('/') else null
            "https" -> if (uri.host?.lowercase() in HOSTS && uri.userInfo == null && path.startsWith("/p/"))
                path.removePrefix("/p/").trimEnd('/') else null
            else -> null
        }?.lowercase()
        return candidate?.takeIf { ID.matches(it) }
    }

    /** O link do app para um id (o mesmo da página pública). */
    fun appLink(id: String): String = "aurea://preset/$id"
}

/** Falha com o código do Worker (`invalid_preset`, `rate_limited`, `not_found`…) ou `network`. */
class PresetShareFailure(val code: String) : IOException(code)

/** Um preset baixado: o tipo e o nome que o Worker conferiu e o JSON como chegou. */
data class SharedPreset(val id: String, val kind: String, val name: String, val json: String)

/** O link pronto para o QR. */
data class PresetShareResult(val id: String, val url: String)

object PresetShareApi {
    private const val BASE = com.aurea.aurea.conta.ContaApi.BASE
    private const val MAX_RESPONSE = 300 * 1024
    /** Igual ao `PRESET_SHARE_MAX_BYTES` do Worker. */
    const val MAX_PRESET_BYTES = 256 * 1024

    /** O preset que dá para compartilhar (o formato do motor, um dos cinco tipos). */
    fun shareable(json: String?): Boolean {
        if (json == null || json.toByteArray(Charsets.UTF_8).size > MAX_PRESET_BYTES) return false
        val obj = runCatching { JSONObject(json) }.getOrNull() ?: return false
        return obj.optInt("aurea_preset", 0) == 1 && obj.optString("kind") in KINDS
    }

    /** Publica (ou acha o mesmo já publicado pela conta). Bloqueia: chame fora da thread da UI. */
    fun publish(token: String, json: String): PresetShareResult {
        val body = json.toByteArray(Charsets.UTF_8)
        val c = open("/api/presets/share", "POST").apply {
            setRequestProperty("Authorization", "Bearer $token")
            setRequestProperty("Content-Type", "application/json")
            doOutput = true
            setFixedLengthStreamingMode(body.size)
        }
        try {
            c.outputStream.use { it.write(body) }
            val r = response(c)
            val id = r.optString("id")
            val url = r.optString("url")
            if (PresetShareLink.idFrom(id) == null || !url.startsWith("https://")) throw PresetShareFailure("invalid_response")
            return PresetShareResult(id, url)
        } catch (e: PresetShareFailure) {
            throw e
        } catch (_: IOException) {
            throw PresetShareFailure("network")
        } finally {
            c.disconnect()
        }
    }

    /** Baixa o preset do id. Bloqueia: chame fora da thread da UI. */
    fun fetch(id: String): SharedPreset {
        val clean = PresetShareLink.idFrom(id) ?: throw PresetShareFailure("not_found")
        val c = open("/api/presets/share/$clean", "GET")
        try {
            val r = response(c)
            val preset = r.optJSONObject("preset") ?: throw PresetShareFailure("invalid_preset")
            val json = preset.toString()
            if (!shareable(json)) throw PresetShareFailure("invalid_preset")
            return SharedPreset(clean, preset.optString("kind"), r.optString("name").ifBlank { preset.optString("name") }, json)
        } catch (e: PresetShareFailure) {
            throw e
        } catch (_: IOException) {
            throw PresetShareFailure("network")
        } finally {
            c.disconnect()
        }
    }

    private val KINDS = setOf("effects", "text", "animation", "caption", "curve")

    private fun open(path: String, method: String): HttpURLConnection =
        (URL(BASE + path).openConnection() as HttpURLConnection).apply {
            requestMethod = method
            connectTimeout = 15_000
            readTimeout = 30_000
            instanceFollowRedirects = false
            setRequestProperty("Accept", "application/json")
        }

    private fun response(c: HttpURLConnection): JSONObject {
        val code = c.responseCode
        val text = (if (code in 200..299) c.inputStream else c.errorStream)?.use { it.readBounded(MAX_RESPONSE) }.orEmpty()
        val obj = runCatching { JSONObject(text) }.getOrNull()
        if (code !in 200..299) throw PresetShareFailure(obj?.optString("error")?.takeIf { it.isNotEmpty() } ?: "http_$code")
        return obj ?: throw PresetShareFailure("invalid_response")
    }

    private fun InputStream.readBounded(limit: Int): String {
        val out = java.io.ByteArrayOutputStream()
        val buf = ByteArray(8192)
        while (true) {
            val n = read(buf)
            if (n < 0) break
            if (out.size() + n > limit) throw PresetShareFailure("invalid_response")
            out.write(buf, 0, n)
        }
        return out.toString(Charsets.UTF_8.name())
    }
}
