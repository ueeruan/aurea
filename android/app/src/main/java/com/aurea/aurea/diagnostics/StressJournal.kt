package com.aurea.aurea.diagnostics

import android.content.Context
import org.json.JSONObject
import java.io.File
import java.io.FileOutputStream
import java.util.UUID

internal enum class StressLevel(val id: String) { Balanced("balanced"), Intense("intense") }

internal enum class StressProbe(val id: String) {
    Render2D("render_2d"),
    Render3D("render_3d"),
    MotionBlur("render_motion_blur"),
    ExportVideo("export_video"),
    MemoryPressure("memory_pressure"),
}

internal data class StressReport(
    val jsonLines: String,
    val level: String,
    val status: String,
    val probes: Map<StressProbe, String>,
    val activeStage: String?,
)

/** Each checkpoint is durable before the next native call. A torn final line can be ignored. */
internal class StressJournal private constructor(private val file: File, val id: String) {
    fun append(event: String, details: JSONObject = JSONObject()) {
        val record = record(id, event, details).toString() + "\n"
        FileOutputStream(file, true).use { stream ->
            stream.write(record.toByteArray(Charsets.UTF_8))
            stream.fd.sync()
        }
    }

    fun report(): StressReport = requireNotNull(read(file))

    companion object {
        private const val SCHEMA = 1
        private const val MAX_REPORT_BYTES = 96 * 1024
        private val name = Regex("stress-[0-9a-f-]{36}\\.jsonl")

        fun create(context: Context): StressJournal {
            val dir = directory(context).apply { mkdirs() }
            files(dir).drop(3).forEach { it.delete() }
            val id = UUID.randomUUID().toString()
            return StressJournal(File(dir, "stress-$id.jsonl"), id)
        }

        fun latest(context: Context): StressReport? = files(directory(context)).firstNotNullOfOrNull(::read)

        private fun directory(context: Context) = File(context.filesDir, "diagnostico/stress")

        private fun files(dir: File): List<File> = dir.listFiles()
            ?.filter { it.isFile && name.matches(it.name) }
            ?.sortedByDescending(File::lastModified).orEmpty()

        internal fun read(file: File): StressReport? {
            if (file.length() !in 1..MAX_REPORT_BYTES.toLong()) return null
            val raw = runCatching { file.readText(Charsets.UTF_8) }.getOrNull() ?: return null
            val records = raw.lineSequence().filter(String::isNotBlank)
                .mapNotNull { runCatching { JSONObject(it) }.getOrNull() }.toList()
            val first = records.firstOrNull() ?: return null
            val id = first.optString("session_id")
            if (first.optString("event") != "session_start" || id.isBlank() || first.optInt("schema") != SCHEMA) return null
            val valid = records.filter { it.optString("session_id") == id && it.optInt("schema") == SCHEMA }
            val results = linkedMapOf<StressProbe, String>()
            var active: StressProbe? = null
            var activeRecord: JSONObject? = null
            var stage: String? = null
            var terminal: String? = null
            valid.forEach { event ->
                val probe = StressProbe.entries.firstOrNull { it.id == event.optString("probe_id") }
                when (event.optString("event")) {
                    "probe_start" -> {
                        active = probe
                        activeRecord = event
                        stage = event.optString("stage").ifBlank { null }
                    }
                    "probe_stage" -> if (probe != null && probe == active) {
                        stage = event.optString("stage").ifBlank { stage }
                    }
                    "probe_end" -> {
                        if (probe != null) results[probe] = event.optString("status")
                        if (active == probe) {
                            active = null
                            activeRecord = null
                            stage = null
                        }
                    }
                    "session_end" -> terminal = event.optString("status").ifBlank { null }
                }
            }
            val text = buildString {
                valid.forEach { appendLine(it.toString()) }
                if (terminal == null) {
                    active?.let { probe ->
                        results[probe] = "interrupted"
                        val details = activeRecord?.let { JSONObject(it.toString()) } ?: JSONObject()
                        appendLine(record(id, "probe_end", details
                            .put("probe_id", probe.id).put("stage", stage ?: "setup")
                            .put("status", "interrupted")))
                    }
                    appendLine(record(id, "session_end", JSONObject().put("status", "interrupted")))
                }
            }
            return StressReport(text, first.optString("level"), terminal ?: "interrupted", results, stage)
        }

        private fun record(id: String, event: String, details: JSONObject) = details
            .put("schema", SCHEMA)
            .put("event", event)
            .put("session_id", id)
            .put("timestamp_ms", System.currentTimeMillis())
    }
}
