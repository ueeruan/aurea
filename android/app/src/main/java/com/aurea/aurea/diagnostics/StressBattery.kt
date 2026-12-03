package com.aurea.aurea.diagnostics

import android.app.ActivityManager
import android.content.ComponentCallbacks2
import android.content.Context
import android.media.MediaExtractor
import android.media.MediaFormat
import android.os.Build
import android.os.Debug
import android.os.PowerManager
import android.os.SystemClock
import com.aurea.aurea.editor.panels.effectTypeId
import com.aurea.aurea.engine.AureaEngine
import com.aurea.aurea.engine.CommandBatch
import com.aurea.aurea.engine.DeviceProfile
import com.aurea.aurea.engine.EngineStatus
import com.aurea.aurea.engine.ExportProgress
import com.aurea.aurea.engine.MotionBlurSettings
import com.aurea.aurea.engine.PodLayout
import com.aurea.aurea.engine.TrackProperty
import kotlinx.coroutines.CancellationException
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.currentCoroutineContext
import kotlinx.coroutines.delay
import kotlinx.coroutines.ensureActive
import kotlinx.coroutines.sync.Mutex
import kotlinx.coroutines.withContext
import org.json.JSONObject
import java.io.File
import java.nio.ByteBuffer
import java.nio.ByteOrder
import kotlin.math.PI
import kotlin.math.ceil
import kotlin.math.sin

/** Runs the production renderer and export engine in a separate session with only synthetic media. */
internal class StressBattery(
    context: Context,
    private val version: Pair<String, Long>,
    private val level: StressLevel,
    private val onProgress: suspend (StressProbe) -> Unit,
) {
    private val app = context.applicationContext
    private val activity = app.getSystemService(ActivityManager::class.java)
    private val power = app.getSystemService(PowerManager::class.java)
    private lateinit var engine: AureaEngine
    private lateinit var journal: StressJournal
    private lateinit var scratch: File
    private lateinit var workload: Workload
    private lateinit var frameBuffer: ByteBuffer
    private var backend = "unknown"
    private var stage = "setup"

    suspend fun run(): StressReport = withContext(Dispatchers.Default) {
        check(sessionLock.tryLock()) { "diagnostic_already_running" }
        try {
            execute()
        } finally {
            sessionLock.unlock()
        }
    }

    private suspend fun execute(): StressReport {
        journal = StressJournal.create(app)
        val started = SystemClock.elapsedRealtime()
        journal.append("session_start", JSONObject()
            .put("platform", "android").put("level", level.id)
            .put("app_version", version.first).put("app_build", version.second)
            .put("device", "${Build.MANUFACTURER} ${Build.MODEL}").put("os", Build.VERSION.RELEASE)
            .put("sdk", Build.VERSION.SDK_INT)
            .put("start_memory", memory()))
        var status = "completed"
        var error: String? = null
        try {
            checkTemperature()
            val parent = File(app.cacheDir, "stress-work")
            // Any prior work here belongs to a terminated diagnostic. Never traverse project folders.
            parent.listFiles()?.filter { scratchName.matches(it.name) }?.forEach { folder ->
                if (folder.canonicalFile.parentFile == parent.canonicalFile) folder.deleteRecursively()
            }
            scratch = File(parent, journal.id)
            val cache = File(scratch, "cache").apply { mkdirs() }
            val documents = File(scratch, "documents").apply { mkdirs() }
            val plugins = File(scratch, "plugins").apply { mkdirs() }
            for (font in listOf("Roboto-Regular.ttf", "NotoSansJP-Regular.otf")) {
                app.assets.open(font).use { input -> File(cache, font).outputStream().use { input.copyTo(it) } }
            }
            val profile = DeviceProfile.probe(app)
            engine = AureaEngine.create(app)
            check(engine.initialize(60f, cache.absolutePath, documents.absolutePath, false,
                profile.memory, profile.codecs, plugins.absolutePath)) { engine.startupError() }
            val gpu = engine.deviceSummary()
            backend = when {
                gpu.substringAfterLast(" · ").startsWith("driver 0x") -> "vulkan"
                gpu.substringAfterLast(" · ").startsWith("OpenGL ES") -> "gles"
                else -> "unknown"
            }
            workload = chooseWorkload(gpu)
            frameBuffer = directBuffer(workload.width * workload.height * 4)
            engine.setOffscreenTimers(true)
            for (probe in StressProbe.entries) {
                currentCoroutineContext().ensureActive()
                checkTemperature()
                runProbe(probe, gpu)
            }
        } catch (cancelled: CancellationException) {
            status = "cancelled"
            throw cancelled
        } catch (failure: Exception) {
            status = "failed"
            error = failureReason(failure)
        } finally {
            try {
                if (::engine.isInitialized) engine.destroy()
            } finally {
                if (::scratch.isInitialized && scratch.canonicalFile.parentFile == scratch.parentFile?.canonicalFile) {
                    scratch.deleteRecursively()
                }
                val end = JSONObject().put("status", status).put("elapsed_ms", SystemClock.elapsedRealtime() - started)
                error?.let { end.put("error", it) }
                journal.append("session_end", end)
            }
        }
        return journal.report()
    }

    private suspend fun runProbe(probe: StressProbe, gpu: String) {
        stage = "setup"
        val start = SystemClock.elapsedRealtime()
        val details = JSONObject().put("probe_id", probe.id).put("backend", backend)
            .put("device_summary", gpu)
            .put("width", workload.width).put("height", workload.height).put("fps", FPS)
            .put("effective_level", workload.level.id)
        journal.append("probe_start", JSONObject(details.toString()).put("stage", stage))
        val metrics = JSONObject().put("memory_before", memory())
        var status = "passed"
        var error: String? = null
        try {
            onProgress(probe)
            when (probe) {
                StressProbe.Render2D -> {
                    scene("Diagnostic 2D")
                    create2D(withEffect = true)
                    checkpoint(probe, "capture")
                    renderSamples(metrics)
                }
                StressProbe.Render3D -> {
                    scene("Diagnostic 3D")
                    create3D()
                    checkpoint(probe, "warmup_3d")
                    val warmupStarted = SystemClock.elapsedRealtime()
                    try {
                        capture(sampleFrames().first(), 320, 180)
                        metrics.put("warmup_3d_status", "passed")
                    } catch (unavailable: CaptureUnavailable) {
                        metrics.put("warmup_3d_status", "unavailable")
                        delay(1_000)
                    }
                    metrics.put("warmup_3d_width", 320).put("warmup_3d_height", 180)
                        .put("warmup_3d_ms", SystemClock.elapsedRealtime() - warmupStarted)
                    checkpoint(probe, "capture")
                    renderSamples(metrics)
                    check(metrics.optInt("draws_3d_peak") > 0) { "missing_draws_3d" }
                }
                StressProbe.MotionBlur -> motionBlur(probe, metrics)
                StressProbe.ExportVideo -> exportVideo(probe, metrics)
                StressProbe.MemoryPressure -> memoryPressure(probe, metrics)
            }
        } catch (cancelled: CancellationException) {
            status = "cancelled"
            throw cancelled
        } catch (failure: Exception) {
            status = "failed"
            error = failureReason(failure)
        } finally {
            val stateBuffer = directBuffer(PodLayout.STATUS_BYTES)
            val state = EngineStatus()
            if (engine.readStatus(stateBuffer)) {
                state.readFrom(stateBuffer)
                metrics.put("engine_state", state.state).put("engine_status_code", state.lastError)
            }
            metrics.put("memory_after", memory())
            error?.let { details.put("error", it) }
            journal.append("probe_end", details.put("stage", stage).put("status", status)
                .put("elapsed_ms", SystemClock.elapsedRealtime() - start).put("metrics", metrics))
        }
    }

    private fun checkpoint(probe: StressProbe, next: String) {
        stage = next
        journal.append("probe_stage", JSONObject().put("probe_id", probe.id).put("stage", next))
    }

    private fun scene(title: String) {
        check(engine.newProject(workload.width, workload.height, FPS, title, floatArrayOf(0f, 0f, 0f, 1f))) {
            "new_project"
        }
        val composition = engine.queryComposition(DoubleArray(8))
        check(composition > 0) { "missing_composition" }
        commands { check(setCompositionDuration(composition, workload.frames)) }
        // Settings has no preview render to drain the project command queue.
        check(engine.saveProject(File(scratch, "fixture.aurea").absolutePath) == 0) { "prepare_fixture" }
        val values = DoubleArray(8)
        check(engine.queryComposition(values) == composition && values[3].toInt() == workload.frames) {
            "fixture_duration:${values[3]}"
        }
    }

    private fun create2D(withEffect: Boolean) {
        val shapes = List(workload.layers2D) { engine.addShape(1).also { check(it > 0) { "add_shape" } } }
        commands {
            shapes.forEachIndexed { index, layer ->
                val x = workload.width * (0.12f + 0.15f * (index % 3))
                val y = workload.height * (0.25f + 0.15f * (index % 4))
                check(setLayerTimeRange(layer, 0, workload.frames))
                check(setScale(layer, .44f, .44f, 1f))
                check(setPosition(layer, x, y, 0f))
                check(setShapeFill(layer, .95f, .17f + .10f * (index % 5), .07f + .11f * (index % 3), 1f))
                check(insertKeyframe(layer, TrackProperty.POSITION_X, -1, 0, 0, x))
                check(insertKeyframe(layer, TrackProperty.POSITION_X, -1, 0, workload.frames - 1,
                    workload.width * .36f + x))
                if (withEffect) check(addEffect(layer, effectTypeId("aurea.blur.gaussian")))
            }
        }
    }

    private fun create3D(): List<Long> {
        val models = List(workload.models) { index ->
            engine.addShape3d(index % 3, "Diagnostic mesh").also { check(it > 0) { "add_mesh" } }
        }
        val light = engine.addLight(0)
        check(light > 0) { "add_light" }
        commands {
            check(setLayerTimeRange(light, 0, workload.frames))
            models.forEachIndexed { index, model ->
                val x = workload.width * (.22f + (index % 5) * .12f)
                val y = workload.height * (.24f + (index / 5) * .19f)
                check(setLayerTimeRange(model, 0, workload.frames))
                check(setScale(model, .28f, .28f, .28f))
                check(setPosition(model, x, y, 0f))
                check(insertKeyframe(model, TrackProperty.POSITION_X, -1, 0, 0, x))
                check(insertKeyframe(model, TrackProperty.POSITION_X, -1, 0, workload.frames - 1,
                    x + workload.width * .18f))
                check(insertKeyframe(model, TrackProperty.ROTATION_Y, -1, 0, 0, 0f))
                check(insertKeyframe(model, TrackProperty.ROTATION_Y, -1, 0, workload.frames - 1, 120f))
            }
        }
        return models
    }

    private suspend fun motionBlur(probe: StressProbe, metrics: JSONObject) {
        scene("Diagnostic Motion Blur")
        create2D(withEffect = false)
        val models = create3D()
        val sampleFrames = sampleFrames()
        checkpoint(probe, "without_motion_blur")
        val reference = renderSamples(JSONObject().also { metrics.put("sharp", it) }, sampleFrames)
        val samples = workload.shutterSamples
        check(engine.setMotionBlurSettings(MotionBlurSettings(true, 270f, -135f, samples, samples, 4))) {
            "motion_blur_settings"
        }
        for (model in models) check(engine.setMotionBlur(model, true)) { "motion_blur_layer" }
        metrics.put("shutter_samples", samples).put("shutter_degrees", 270)
        checkpoint(probe, "with_motion_blur")
        val blurred = renderSamples(metrics, sampleFrames)
        val different = blurred.zip(reference).count { (a, b) -> a != b }
        metrics.put("changed_from_sharp", different)
        check(different > 0) { "motion_blur_matches_sharp" }
    }

    private suspend fun memoryPressure(probe: StressProbe, metrics: JSONObject) {
        scene("Diagnostic Memory")
        create2D(withEffect = true)
        create3D()
        val frames = sampleFrames()
        checkpoint(probe, "before_trim")
        val baseline = renderSamples(JSONObject().also { metrics.put("before_trim", it) }, frames)
        checkpoint(probe, "trim")
        @Suppress("DEPRECATION")
        val released = engine.trimMemory(ComponentCallbacks2.TRIM_MEMORY_COMPLETE)
        metrics.put("trim_released_bytes", released)
        checkpoint(probe, "after_trim")
        val recovered = renderSamples(metrics, frames)
        metrics.put("changed_after_trim", recovered.zip(baseline).count { (a, b) -> a != b })
    }

    private suspend fun exportVideo(probe: StressProbe, metrics: JSONObject) {
        scene("Diagnostic Export")
        create2D(withEffect = true)
        val tone = File(scratch, "tone.wav")
        generateStereoTone(tone)
        val audio = engine.importAudio(tone.absolutePath, "Diagnostic tone")
        check(audio > 0) { "import_synthetic_audio" }
        commands { check(setLayerTimeRange(audio, 0, workload.frames)) }
        check(engine.setWorkArea(0, workload.frames.toLong())) { "export_work_area" }
        engine.setExportWorkAreaOnly(true)
        val mp4 = File(scratch, "fixture.mp4")
        val progress = ExportProgress()
        val progressBuffer = directBuffer(256)
        checkpoint(probe, "start_export")
        val started = SystemClock.elapsedRealtime()
        var startedExport = false
        try {
            val startCode = engine.startExport(mp4.absolutePath, workload.height, FPS, 0, 4)
            metrics.put("start_code", startCode)
            check(startCode == 0) { "export_start:$startCode" }
            startedExport = true
            checkpoint(probe, "encode")
            var lastFrame = -1
            var lastAdvance = started
            while (!progress.finished) {
                delay(100)
                checkTemperature()
                val now = SystemClock.elapsedRealtime()
                if (engine.exportProgress(progressBuffer)) {
                    progress.readFrom(progressBuffer)
                    if (lastFrame != progress.framesDone) {
                        lastFrame = progress.framesDone
                        lastAdvance = now
                    }
                }
                check(now - lastAdvance < 45_000 && now - started < 150_000) { "export_timeout" }
            }
            check(progress.result == 0 && progress.framesDone == workload.frames && mp4.length() > 0) {
                "export_result:${progress.result}/${progress.failure}"
            }
        } finally {
            if (startedExport && !progress.finished) engine.cancelExport()
            engine.setExportWorkAreaOnly(false)
            metrics.put("result_code", progress.result).put("failure_code", progress.failure)
                .put("export_flags", progress.flags).put("frames_written", progress.framesDone)
                .put("frames_expected", workload.frames)
                .put("encoder", when {
                    progress.hardwareEncoder -> "hardware"
                    progress.softwareEncoder -> "software"
                    else -> "unknown"
                })
                .put("export_ms", SystemClock.elapsedRealtime() - started)
        }
        val details = JSONObject(engine.exportDiagnostics())
        metrics.put("encoder_name", details.optString("encoder")).put("encoder_backend", details.optString("backend"))
        checkpoint(probe, "verify_mp4")
        verifyContainer(mp4, metrics)
        checkpoint(probe, "decode_mp4")
        scene("Diagnostic Decode")
        val layer = engine.importVideo(mp4.absolutePath, "Diagnostic MP4")
        check(layer > 0) { "reimport_synthetic_video" }
        commands { check(setLayerTimeRange(layer, 0, workload.frames)) }
        renderSamples(metrics)
    }

    private fun verifyContainer(file: File, metrics: JSONObject) {
        val extractor = MediaExtractor()
        try {
            extractor.setDataSource(file.absolutePath)
            val tracks = (0 until extractor.trackCount).associateWith { extractor.getTrackFormat(it) }
            val video = tracks.entries.singleOrNull { it.value.getString(MediaFormat.KEY_MIME) == "video/avc" }
            checkNotNull(video) { "missing_h264_track" }
            val width = video.value.getInteger(MediaFormat.KEY_WIDTH)
            val height = video.value.getInteger(MediaFormat.KEY_HEIGHT)
            val audio = tracks.values.singleOrNull { it.getString(MediaFormat.KEY_MIME) == "audio/mp4a-latm" }
            val audioChannels = audio?.getInteger(MediaFormat.KEY_CHANNEL_COUNT) ?: 0
            metrics.put("written_width", width).put("written_height", height)
                .put("audio_channels", audioChannels).put("output_bytes", file.length())
            check(width == workload.width && height == workload.height && audioChannels == 2) {
                "export_format_mismatch"
            }
            extractor.selectTrack(video.key)
            var samples = 0
            while (extractor.sampleTime >= 0 && samples <= workload.frames) {
                samples++
                if (!extractor.advance()) break
            }
            metrics.put("mp4_video_samples", samples)
            check(samples == workload.frames) { "mp4_video_sample_count" }
        } finally {
            extractor.release()
        }
    }

    private fun generateStereoTone(file: File) {
        val rate = 48_000
        val samples = (rate * workload.frames / FPS).toInt()
        val bytes = samples * 4
        val header = ByteBuffer.allocate(44).order(ByteOrder.LITTLE_ENDIAN)
        header.put("RIFF".toByteArray()).putInt(36 + bytes).put("WAVEfmt ".toByteArray())
            .putInt(16).putShort(1).putShort(2).putInt(rate).putInt(rate * 4).putShort(4).putShort(16)
            .put("data".toByteArray()).putInt(bytes)
        val audio = ByteBuffer.allocate(bytes).order(ByteOrder.LITTLE_ENDIAN)
        repeat(samples) { i ->
            audio.putShort((sin(2 * PI * i * 440 / rate) * 4096).toInt().toShort())
            audio.putShort((sin(2 * PI * i * 660 / rate) * 4096).toInt().toShort())
        }
        file.outputStream().buffered().use { it.write(header.array()); it.write(audio.array()) }
    }

    private suspend fun renderSamples(metrics: JSONObject, frames: List<Int> = sampleFrames()): List<Int> {
        val coldStarted = SystemClock.elapsedRealtime()
        val setup = try {
            capture(frames.first())
        } catch (unavailable: CaptureUnavailable) {
            // A cold software GPU can finish compiling after the native capture deadline.
            // Keep the failed attempt in the report and retry this exact frame once.
            metrics.put("cold_capture_error", unavailable.message)
                .put("cold_capture_failed_ms", SystemClock.elapsedRealtime() - coldStarted)
            currentCoroutineContext().ensureActive()
            capture(frames.first())
        }
        val captures = mutableListOf<Capture>()
        metrics.put("cold_capture_ms", setup.elapsedMs).put("frames_requested", frames.size)
        val started = SystemClock.elapsedRealtime()
        for (frame in frames) {
            currentCoroutineContext().ensureActive()
            checkTemperature()
            check(SystemClock.elapsedRealtime() - started < 75_000) { "capture_timeout" }
            captures += capture(frame)
            metrics.put("frames_measured", captures.size).put("last_frame", frame)
        }
        metrics.put("distinct_frames", captures.map(Capture::signature).toSet().size)
            .put("blank_frames", captures.count { !it.hasDetail })
            .put("capture_p50_ms", percentile(captures.map(Capture::elapsedMs), .50))
            .put("capture_p95_ms", percentile(captures.map(Capture::elapsedMs), .95))
            .put("capture_p99_ms", percentile(captures.map(Capture::elapsedMs), .99))
        val timed = captures.mapNotNull(Capture::measure)
        if (timed.isNotEmpty()) {
            val gpuTimed = timed.filter { it[7] > .5 }.map { it[6] }
            metrics.put("prepare_p95_ms", percentile(timed.map { it[0] }, .95))
                .put("decode_wait_p95_ms", percentile(timed.map { it[1] }, .95))
                .put("record_p95_ms", percentile(timed.map { it[3] }, .95))
                .put("submit_p95_ms", percentile(timed.map { it[4] }, .95))
                .put("gpu_wait_p95_ms", percentile(timed.map { it[5] }, .95))
                .put("gpu_timed_frames", gpuTimed.size)
                .put("passes_peak", timed.maxOf { it[9].toInt() })
                .put("draws_peak", timed.maxOf { it[11].toInt() })
                .put("draws_3d_peak", timed.maxOf { it[13].toInt() })
                .put("triangles_peak", timed.maxOf { it[14].toInt() })
                .put("active_effects_peak", timed.maxOf { it[17].toInt() })
                .put("transient_bytes_peak", timed.maxOf { it[18].toLong() })
                .put("gpu_bytes_peak", timed.maxOf { it[19].toLong() })
            if (gpuTimed.isNotEmpty()) metrics.put("gpu_p95_ms", percentile(gpuTimed, .95))
        }
        check(metrics.optInt("blank_frames") == 0) { "blank_frames" }
        check(metrics.optInt("distinct_frames") > 1) { "repeated_frames" }
        return captures.map(Capture::signature)
    }

    private fun capture(frame: Int, width: Int = workload.width, height: Int = workload.height): Capture {
        commands { check(seek(engine.frameTimeNs(frame.toLong()))) }
        val size = IntArray(2)
        frameBuffer.clear()
        val time = SystemClock.elapsedRealtimeNanos()
        val bytes = engine.captureFrame(width, frameBuffer, size)
        val elapsed = (SystemClock.elapsedRealtimeNanos() - time) / 1_000_000.0
        if (bytes == 0) throw CaptureUnavailable()
        check(size[0] == width && size[1] == height && bytes == width * height * 4) {
            "capture_dimensions:${size[0]}x${size[1]}/$bytes"
        }
        var lo = 255
        var hi = 0
        var signature = 1
        for (y in 0 until size[1] step maxOf(1, size[1] / 96)) {
            for (x in 0 until size[0] step maxOf(1, size[0] / 96)) {
                val index = (y * size[0] + x) * 4
                val r = frameBuffer.get(index).toInt() and 255
                val g = frameBuffer.get(index + 1).toInt() and 255
                val b = frameBuffer.get(index + 2).toInt() and 255
                val lightness = maxOf(r, g, b)
                lo = minOf(lo, lightness)
                hi = maxOf(hi, lightness)
                signature = 31 * signature + ((r shl 16) or (g shl 8) or b)
            }
        }
        val timings = DoubleArray(20).takeIf { engine.readOffscreenMeasure(it) }
        return Capture(elapsed, signature, hi - lo > 8, timings)
    }

    private fun commands(block: CommandBatch.() -> Unit) {
        engine.beginCommandBatch()
        CommandBatch(engine).block()
        check(engine.submitCommands() > 0) { "submit_commands" }
    }

    private fun sampleFrames() = List(workload.samples) { index ->
        1 + (workload.frames - 3) * index / (workload.samples - 1)
    }

    private fun chooseWorkload(gpu: String): Workload {
        val mem = ActivityManager.MemoryInfo().also(activity::getMemoryInfo)
        val report = engine.deviceReport()
        val thermal = thermalStatus()
        val restricted = mem.lowMemory || activity.isLowRamDevice || mem.availMem < 650 * MIB ||
            thermal >= PowerManager.THERMAL_STATUS_SEVERE
        val maxShort = report?.maxExportHeight?.takeIf { it > 0 } ?: 1080
        val maxLong = report?.maxExportWidth?.takeIf { it > 0 } ?: 1920
        val intense = level == StressLevel.Intense && !restricted
        val softwareGpu = listOf("SwiftShader", "llvmpipe", "lavapipe", "softpipe").any {
            gpu.contains(it, ignoreCase = true)
        }
        val desired = when {
            restricted -> 540
            softwareGpu -> if (intense) 720 else 540
            intense && mem.availMem >= 1_500 * MIB -> 1080
            else -> 720
        }
        val height = listOf(1080, 720, 540, 360, 180).firstOrNull {
            it <= minOf(desired, maxShort) && it * 16 / 9 <= maxLong
        } ?: 180
        return Workload(height * 16 / 9, height, if (intense && !softwareGpu) 48 else if (intense) 36 else 24,
            if (intense && !softwareGpu) 20 else if (intense) 12 else 8,
            if (intense) 12 else 4, if (intense && !softwareGpu) 20 else if (intense) 12 else 6,
            if (intense && !softwareGpu) 12 else if (intense) 8 else 6,
            if (intense) StressLevel.Intense else StressLevel.Balanced)
    }

    private fun memory(): JSONObject {
        val info = ActivityManager.MemoryInfo().also(activity::getMemoryInfo)
        return JSONObject()
            .put("available_bytes", info.availMem).put("total_bytes", info.totalMem)
            .put("low_memory", info.lowMemory).put("pss_kib", Debug.getPss())
            .put("thermal_status", thermalStatus())
    }

    private fun thermalStatus(): Int = if (Build.VERSION.SDK_INT >= 29) power.currentThermalStatus else -1

    private fun checkTemperature() {
        check(thermalStatus() < PowerManager.THERMAL_STATUS_CRITICAL) { "thermal_critical" }
    }

    private fun failureReason(error: Exception): String {
        val message = error.message ?: return error.javaClass.simpleName
        return if (::scratch.isInitialized) message.replace(scratch.absolutePath, "<scratch>").take(320)
        else message.take(320)
    }

    private fun percentile(values: List<Double>, p: Double): Double? {
        val sorted = values.filter(Double::isFinite).sorted()
        if (sorted.isEmpty()) return null
        return sorted[(ceil(sorted.size * p).toInt() - 1).coerceIn(sorted.indices)]
    }

    private data class Workload(
        val width: Int, val height: Int, val frames: Int, val samples: Int,
        val layers2D: Int, val models: Int, val shutterSamples: Int, val level: StressLevel,
    )

    private data class Capture(val elapsedMs: Double, val signature: Int, val hasDetail: Boolean, val measure: DoubleArray?)
    private class CaptureUnavailable : IllegalStateException("capture_unavailable")

    private companion object {
        const val FPS = 30.0
        const val MIB = 1024L * 1024L
        val scratchName = Regex("[0-9a-f-]{36}")
        val sessionLock = Mutex()

        fun directBuffer(bytes: Int): ByteBuffer = ByteBuffer.allocateDirect(bytes).order(ByteOrder.nativeOrder())
    }
}
