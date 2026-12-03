package com.aurea.aurea.diagnostics

import androidx.test.platform.app.InstrumentationRegistry
import kotlinx.coroutines.CompletableDeferred
import kotlinx.coroutines.awaitCancellation
import kotlinx.coroutines.cancelAndJoin
import kotlinx.coroutines.launch
import kotlinx.coroutines.runBlocking
import kotlinx.coroutines.withTimeout
import org.json.JSONObject
import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertTrue
import org.junit.Assume.assumeTrue
import org.junit.Before
import org.junit.Test
import java.io.File

class StressBatteryDeviceTest {
    private val context get() = InstrumentationRegistry.getInstrumentation().targetContext

    @Before
    fun isolatedApp() {
        assumeTrue(InstrumentationRegistry.getArguments().getString("aureaStress") == "true")
        check(context.packageName == "com.aurea.aurea.uitest")
    }

    @Test
    fun reportsAnInterruptedProbeEvenWithATornLastRecord() {
        val checkpoint = StressJournal.create(context)
        checkpoint.append("session_start", JSONObject().put("level", "balanced"))
        checkpoint.append("probe_start", JSONObject().put("probe_id", "export_video").put("stage", "setup"))
        checkpoint.append("probe_stage", JSONObject().put("probe_id", "export_video").put("stage", "encode"))
        val file = File(context.filesDir, "diagnostico/stress/stress-${checkpoint.id}.jsonl")
        file.appendText("{\"event\":\"probe_end\"")
        val report = checkpoint.report()
        assertEquals("interrupted", report.status)
        assertEquals("interrupted", report.probes[StressProbe.ExportVideo])
        assertEquals("encode", report.activeStage)
        assertEquals(5, report.jsonLines.lineSequence().filter { it.isNotBlank() }.map(::JSONObject).count())
    }

    @Test
    fun cancelsAndRecoversTheLatestResult() = runBlocking {
        val enteredProbe = CompletableDeferred<Unit>()
        val job = launch {
            StressBattery(context, "device-test" to 1L, StressLevel.Balanced) {
                enteredProbe.complete(Unit)
                awaitCancellation()
            }.run()
        }
        try {
            withTimeout(40_000) { enteredProbe.await() }
        } finally {
            job.cancelAndJoin()
        }
        val report = checkNotNull(StressJournal.latest(context))
        assertEquals("cancelled", report.status)
        assertEquals("cancelled", report.probes[StressProbe.Render2D])
        assertFalse(report.jsonLines.contains("fixture.mp4"))
    }

    @Test
    fun rendersCapturesAndReimportsAnExportedMp4() = runBlocking {
        val level = if (InstrumentationRegistry.getArguments().getString("aureaStressLevel") == "intense")
            StressLevel.Intense else StressLevel.Balanced
        val report = StressBattery(context, "device-test" to 1L, level) {}.run()
        val episodes = report.jsonLines.lineSequence().filter { it.isNotBlank() }.map(::JSONObject)
            .filter { it.optString("event") == "probe_end" }.toList()
        assertEquals(report.jsonLines, "completed", report.status)
        assertEquals(level.id, report.level)
        assertEquals(report.jsonLines, StressProbe.entries.size, episodes.size)
        for (probe in episodes) assertEquals(probe.toString(), "passed", probe.optString("status"))
        val exported = episodes.single { it.optString("probe_id") == "export_video" }.getJSONObject("metrics")
        assertTrue(exported.optLong("output_bytes") > 0)
        assertEquals(exported.optInt("frames_written"), exported.optInt("mp4_video_samples"))
        assertEquals(2, exported.optInt("audio_channels"))
    }
}
