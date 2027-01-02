package com.aurea.aurea.state

import android.app.Application
import android.content.ContentValues
import android.content.Intent
import android.media.MediaCodecList
import android.media.MediaCodecInfo
import android.media.MediaFormat
import android.net.Uri
import android.os.Build
import android.os.Environment
import android.os.SystemClock
import android.provider.MediaStore
import androidx.annotation.StringRes
import androidx.core.content.FileProvider
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.setValue
import com.aurea.aurea.R
import com.aurea.aurea.diagnostics.ExitDiagnostics
import com.aurea.aurea.diagnostics.ExportDiagnosticReport
import com.aurea.aurea.diagnostics.ProjectGuard
import com.aurea.aurea.engine.AureaEngine
import com.aurea.aurea.engine.ExportProgress
import com.aurea.aurea.engine.ExportResumeCandidate
import com.aurea.aurea.engine.directBuffer
import com.aurea.aurea.ui.i18n.AppText
import com.aurea.aurea.ui.i18n.EngineText
import kotlinx.coroutines.CoroutineScope
import kotlinx.coroutines.CancellationException
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.Job
import kotlinx.coroutines.async
import kotlinx.coroutines.isActive
import kotlinx.coroutines.cancelAndJoin
import kotlinx.coroutines.NonCancellable
import kotlinx.coroutines.delay
import kotlinx.coroutines.launch
import kotlinx.coroutines.withContext
import kotlinx.coroutines.withTimeoutOrNull
import java.util.concurrent.atomic.AtomicBoolean
import java.io.File
import java.text.SimpleDateFormat
import java.util.Date
import java.util.Locale
import org.json.JSONObject
import kotlin.math.ceil
import kotlin.math.max
import kotlin.math.min
import kotlin.math.roundToLong

/**
 * Formatos da tela Exportar. `engineCode` = ImageExportFormat do motor
 * (export/ImageEncode.hpp); −1 = o vídeo de sempre (encoder da plataforma).
 */
enum class ExportFormat(val engineCode: Int, val extension: String, val mime: String) {
    Video(-1, "mp4", "video/mp4"),
    Frame(0, "png", "image/png"),
    Sequence(1, "zip", "application/zip"),
    Gif(2, "gif", "image/gif"),
    /** 1.2.5: WebP animado sem perda (alfa inteiro; motor export/WebpEncode.cpp). Mesmas medidas do GIF. */
    Webp(3, "webp", "image/webp"),
}

/** O plano do export como imagem: dimensões, quadros, alfa, bytes estimados, fps. */
data class ImagePlan(val width: Int, val height: Int, val frames: Int, val alpha: Boolean, val bytes: Long, val fps: Double)

/**
 * As regras do export como imagem — ESPELHO de plan_image_export e
 * estimate_image_export_bytes (ImageEncode.cpp). A tela usa o motor; isto vale
 * sem a biblioteca nativa (testes JVM) e é conferido contra os mesmos números.
 */
object ImageExportRules {
    val GifWidths = listOf(320, 480, 720)
    val GifFrameRates = listOf(10.0, 15.0, 24.0, 30.0)
    const val GIF_DEFAULT_WIDTH = 480
    const val GIF_DEFAULT_FPS = 15.0
    const val GIF_MAX_FRAMES = 1800
    const val SEQUENCE_MAX_FRAMES = 18000

    fun plan(format: ExportFormat, compW: Int, compH: Int, compFps: Double, durationFrames: Long, transparent: Boolean,
             shortSide: Int, gifWidth: Int, fps: Double): ImagePlan {
        if (compW <= 0 || compH <= 0 || format == ExportFormat.Video) return ImagePlan(0, 0, 0, false, 0, 0.0)
        val k = when {
            format == ExportFormat.Gif || format == ExportFormat.Webp -> min(1.0, (if (gifWidth > 0) gifWidth else GIF_DEFAULT_WIDTH).coerceIn(16, 1080).toDouble() / compW)
            shortSide > 0 -> shortSide.toDouble() / min(compW, compH)
            else -> 1.0
        }
        val w = max(1L, (compW * k).roundToLong()).toInt()
        val h = max(1L, (compH * k).roundToLong()).toInt()
        val cfps = if (compFps > 0) compFps else 30.0
        if (format == ExportFormat.Frame) return ImagePlan(w, h, 1, transparent, estimateBytes(format, w, h, 1, transparent), cfps)
        val outFps = if (format == ExportFormat.Gif || format == ExportFormat.Webp) {
            min((if (fps > 0) fps else GIF_DEFAULT_FPS).coerceIn(5.0, 50.0), max(5.0, cfps))
        } else if (fps > 0) fps else cfps
        val seconds = max(1L, durationFrames).toDouble() / cfps
        val frames = max(1, ceil(seconds * outFps - 1e-6).toInt())
        return ImagePlan(w, h, frames, transparent, estimateBytes(format, w, h, frames, transparent), outFps)
    }

    fun estimateBytes(format: ExportFormat, w: Int, h: Int, frames: Int, alpha: Boolean): Long {
        val px = w.toDouble() * h
        val n = max(1, frames)
        return when (format) {
            ExportFormat.Frame -> (px * (if (alpha) 2.0 else 1.6)).toLong() + 1024
            ExportFormat.Sequence -> (px * (if (alpha) 2.0 else 1.6) * n).toLong() + n * 120L + 1024
            ExportFormat.Gif -> (px * 0.55 * n).toLong() + n * 800L + 1024
            ExportFormat.Webp -> (px * (if (alpha) 1.2 else 1.0) * n).toLong() + n * 64L + 1024
            ExportFormat.Video -> 0L
        }
    }

    /** O motor recusa trechos acima disto (o arquivo não serviria a ninguém). */
    fun tooLong(format: ExportFormat, frames: Int): Boolean = when (format) {
        ExportFormat.Gif, ExportFormat.Webp -> frames > GIF_MAX_FRAMES
        ExportFormat.Sequence -> frames > SEQUENCE_MAX_FRAMES
        else -> false
    }

    /** Onde o arquivo vai parar: Imagens/Aurea (PNG, GIF), Downloads/Aurea (.zip), Filmes/Aurea (vídeo). */
    fun galleryFolder(format: ExportFormat): String = when (format) {
        ExportFormat.Video -> "Movies/Aurea"
        ExportFormat.Frame, ExportFormat.Gif, ExportFormat.Webp -> "Pictures/Aurea"
        ExportFormat.Sequence -> "Download/Aurea"
    }
}

/** Opções escolhidas na tela Exportar. */
data class ExportOptions(
    /** Lado menor: 720, 1080, 1440 ou 2160. */
    val shortSide: Int = 1080,
    /** 0 = o fps da composição. */
    val fps: Double = 0.0,
    val hevc: Boolean = false,
    /**
     * Omega adicionar (área 08, P1-9): qualidade em PORCENTAGEM, 20..100 (o
     * controle deslizante da página); 0, 1, 2 = as fichas antigas (Baixa,
     * Normal, Alta). O motor converte em fator (BitratePolicy.hpp).
     */
    val quality: Int = QUALITY_DEFAULT,
    /** Mbps escolhido à mão (Avançado). 0 = automático pela qualidade. */
    val customMbps: Int = 0,
    val aiUpscale: Int = 0,
    val trimToContent: Boolean = true,
    val format: ExportFormat = ExportFormat.Video,
    /** PNG e sequência: lado menor; 0 = a resolução da composição. */
    val imageShortSide: Int = 0,
    /** GIF: largura máxima (px) e quadros por segundo. A sequência usa `fps`. */
    val gifWidth: Int = ImageExportRules.GIF_DEFAULT_WIDTH,
    val gifFps: Double = ImageExportRules.GIF_DEFAULT_FPS,
    /**
     * Codificador (Avançado, 0.3.0): 0 Automático, 1 Compatível (H.264 Baseline
     * no encoder do aparelho), 2 Software (H.264 pela CPU). É o degrau da escada
     * (ExportAttempts.hpp) em que o export COMEÇA; se falhar, segue dali.
     */
    val encoder: Int = 0,
)

enum class ExportPhase { Idle, Running, Publishing, Done, Failed, Cancelled }

data class ExportUiState(
    val phase: ExportPhase = ExportPhase.Idle,
    val framesDone: Int = 0,
    val framesTotal: Int = 0,
    val fps: Float = 0f,
    val etaSeconds: Int = 0,
    val message: String = "",
    /** Resultado publicado (galeria), para abrir e compartilhar. */
    val outputUri: Uri? = null,
    val outputLabel: String = "",
    /** Aviso durante o export (encoder de software, aparelho quente). Vazio = nada. */
    val notice: String = "",
    val format: ExportFormat = ExportFormat.Video,
    val preparing: Boolean = false,
    /**
     * Omega adicionar (área 08, P0-11): o arquivo pronto foi para a galeria
     * (Filmes/Imagens/Download › Aurea). Falso = a galeria recusou e ele ficou
     * na pasta do app (o botão "Salvar" tenta de novo).
     */
    val savedToGallery: Boolean = true,
) {
    val fraction: Float get() = if (framesTotal > 0) (framesDone.toFloat() / framesTotal).coerceIn(0f, 1f) else 0f
}

/** Omega adicionar (área 08, P1-9): a faixa e o padrão do controle de qualidade. */
const val QUALITY_MIN = 20
const val QUALITY_MAX = 100
const val QUALITY_DEFAULT = 60

/** O fator da qualidade (espelho de export_quality_factor_code; só sem a biblioteca nativa). */
fun exportQualityFactor(code: Int): Double = when {
    code <= 0 -> 0.6
    code == 1 -> 1.0
    code == 2 -> 1.5
    else -> {
        val q = code.coerceIn(QUALITY_MIN, QUALITY_MAX).toDouble()
        if (q <= 60.0) 0.6 + (q - 20.0) * (0.4 / 40.0) else 1.0 + (q - 60.0) * (0.5 / 40.0)
    }
}

/**
 * Omega adicionar (área 08, P1-8): fps da exportação Baixo (0) | Reduzido (1) |
 * Cheio (2), em CENTÉSIMOS de fps — a regra do motor (export_fps_option); o
 * espelho daqui só vale sem a biblioteca nativa (testes JVM).
 */
fun exportFpsOption(fps100: Int, option: Int): Int = runCatching { AureaEngine.nativeExportFpsOption(fps100, option) }.getOrElse {
    val v = fps100.toFloat()
    val slow = fps100 <= 1500
    when (option) {
        2 -> fps100
        1 -> if (slow) ((v / 3f) * 2f).toInt() else (v / 2f).toInt()
        else -> if (slow) (v / 3f).toInt() else (v / 4f).toInt()
    }
}

/**
 * O export do lado da UI: pede ao motor, acompanha o progresso e, no fim,
 * publica o MP4 na galeria (Filmes/Aurea). O motor escreve num arquivo
 * temporário do app; a cópia para o MediaStore é o único trabalho daqui.
 */
class Exporter internal constructor(
    private val app: Application,
    private val engine: AureaEngine,
    private val scope: CoroutineScope,
    private val releaseUiCaches: () -> Unit = {},
    /** O projeto aberto (marcador do ProjectGuard durante o export). */
    private val projectPath: () -> String? = { null },
    /** 0.3.2: a sessão de export acabou (o EditorStore suspende o motor se o app ficou em segundo plano). */
    private val onSessionEnded: () -> Unit = {},
) {
    var state by mutableStateOf(ExportUiState())
        private set

    private val progressBuffer = directBuffer(128)
    private val progress = ExportProgress()
    private var poll: Job? = null
    private var diagnosticTicket = 0L
    private var sessionActive by mutableStateOf(false)
    @Volatile private var cancelPending = false

    val busy: Boolean get() = sessionActive || state.phase == ExportPhase.Running || state.phase == ExportPhase.Publishing
    /** 0.5.3 (P1-4): há um export do EDITOR em curso (o job do AureaHyper tem a tela dele, na Home). */
    val editorExportBusy: Boolean get() = busy && !hyperJob

    /**
     * A taxa de vídeo (Mbps) que o motor vai usar — a MESMA regra do encoder
     * (BitratePolicy.hpp), nunca uma conta paralela: o tamanho estimado na
     * tela é o que sai. Sem a biblioteca nativa (testes JVM), uma aproximação.
     */
    fun estimatedMbps(width: Int, height: Int, fps: Double, options: ExportOptions): Double =
        runCatching {
            AureaEngine.nativeExportBitrateBps(width, height, fps, if (options.hevc) 1 else 0, options.quality, options.customMbps) / 1e6
        }.getOrElse {
            if (options.customMbps > 0) options.customMbps.toDouble().coerceAtMost(100.0)
            else (8.0 * (width.toDouble() * height / (1920.0 * 1080.0)) *
                Math.pow((if (fps > 0.0) fps else 30.0).coerceIn(1.0, 240.0) / 30.0, 0.6) *
                exportQualityFactor(options.quality) *
                if (options.hevc) 0.65 else 1.0).coerceIn(0.5, 60.0)
        }

    /** Tamanho estimado (bytes): vídeo + AAC 192 kbps + contêiner. */
    fun estimatedBytes(width: Int, height: Int, fps: Double, seconds: Double, options: ExportOptions): Long =
        if (seconds <= 0) 0L else ((estimatedMbps(width, height, fps, options) * 1e6 + AUDIO_BPS) * seconds / 8.0 * 1.015).toLong()

    /**
     * O plano do export como imagem pela regra do MOTOR (o que a tela mostra é
     * o que sai). Sem a biblioteca nativa, o espelho em Kotlin.
     */
    fun imagePlan(options: ExportOptions, compW: Int, compH: Int, compFps: Double, durationFrames: Long): ImagePlan =
        runCatching {
            engine.imageExportPlan(options.format.engineCode, options.imageShortSide, options.gifWidth, imageFps(options),
                options.trimToContent)?.let { ImagePlan(it[0].toInt(), it[1].toInt(), it[2].toInt(), it[3] != 0L, it[4], it[5] / 1000.0) }
        }.getOrNull() ?: ImageExportRules.plan(options.format, compW, compH, compFps, durationFrames, false,
            options.imageShortSide, options.gifWidth, imageFps(options))

    private fun imageFps(options: ExportOptions): Double = when (options.format) {
        ExportFormat.Gif, ExportFormat.Webp -> options.gifFps
        ExportFormat.Sequence -> options.fps
        else -> 0.0
    }

    /** Duração pedida (s), só para explicar a recusa acima de 3 h. 0 = desconhecida. */
    var plannedSeconds: Double = 0.0

    /**
     * AureaHyper (0.3.2): o job da Home roda PELO MESMO caminho do export — o
     * serviço em primeiro plano, o ProjectGuard, o vigia de travamento, o
     * progresso e o cancelamento do motor. Muda só o começo (start_hyper_job)
     * e o fim: o arquivo NÃO vai para a galeria; fica em [hyperOutput] para
     * virar projeto (hyper/HyperFlow.kt).
     */
    var hyperSteps by mutableStateOf(IntArray(0))
        private set
    /** O arquivo pronto do último job Hyper (null = nenhum ou não terminou). */
    var hyperOutput: File? = null
        private set
    private var hyperJob = false

    fun startHyper(sourcePath: String, recipe: com.aurea.aurea.hyper.HyperRecipe, output: File) {
        if (busy) return
        hyperJob = true
        hyperOutput = null
        hyperSteps = IntArray(0)
        val options = ExportOptions(shortSide = 0, aiUpscale = if (recipe.upscale > 1) recipe.upscale else 0, trimToContent = false)
        state = ExportUiState(ExportPhase.Running, outputLabel = output.nameWithoutExtension,
            notice = text(R.string.msg_preparando), preparing = true)
        sessionActive = true
        cancelPending = false
        poll?.cancel()
        releaseUiCaches()
        poll = scope.launch {
            guardedExport(null) {
                diagnosticTicket = withContext(Dispatchers.IO) { ExportDiagnosticReport.begin(app, engine.exportDiagnostics()) }
                lighterAfterClose = false
                exportedReducedSide = 0; exportedFpsCap = 0; exportedBlurCap = 0; exportedQualityFlags = 0
                val dir = output.parentFile ?: File(app.filesDir, "hyper")
                while (true) {
                    val again = runEngineJob(dir, output, options) {
                        engine.startHyperJob(sourcePath, recipe, output.absolutePath)
                    }
                    // Checkpoint do motor (o encoder caiu no meio): o MESMO job continua de lá.
                    if (again == RETRY_SAME_ATTEMPT && !cancelPending) {
                        state = state.copy(phase = ExportPhase.Running, framesDone = 0, fps = 0f, etaSeconds = 0, message = "",
                            notice = text(R.string.app_export_resumed), preparing = true)
                        continue
                    }
                    break
                }
            }
        }
    }

    fun start(title: String, compWidth: Int, compHeight: Int, compFps: Double, options: ExportOptions) {
        if (busy) return
        hyperJob = false
        val dir = File(app.cacheDir, "export")
        val stamp = SimpleDateFormat("yyyyMMdd-HHmmss-SSS", Locale.ROOT).format(Date())
        val base = title.ifBlank { "Aurea" }.replace(Regex("[^\\p{L}\\p{N} _-]"), "").trim().ifBlank { "Aurea" }
        val file = File(dir, "$base $stamp.${options.format.extension}")
        // Omega exportação (bug 1 da 0.3.4): o tipo pedido fica no log — o relato
        // "quadro/sequência saem como MP4" se confere no logcat do aparelho.
        android.util.Log.i("AureaExport", "Export start: format=${options.format} engineCode=${options.format.engineCode} file=${file.name}")
        if (options.format != ExportFormat.Video) {
            startImage(dir, file, options)
            return
        }

        // Taxa: o motor calcula pela qualidade (0 = automático); só o Mbps
        // manual do Avançado é passado como número.
        val mbps = options.customMbps.coerceAtLeast(0)
        // A taxa que sai de fato (0 = a do projeto): o aviso "até N qps" da
        // escada vale também para um projeto a 120 exportado "do projeto".
        requestedFps = if (options.fps > 0.0) options.fps else compFps

        state = ExportUiState(ExportPhase.Running, outputLabel = file.nameWithoutExtension,
            notice = text(R.string.msg_preparando), preparing = true)
        sessionActive = true
        cancelPending = false
        poll?.cancel()
        releaseUiCaches()
        val guarded = projectPath()
        poll = scope.launch {
            // Galaxy A32 "fecha em 70%": o marcador diz no próximo crash que foi
            // no export, e em que quadro (atualizado a cada 1% abaixo).
            guardedExport(guarded, video = true) {
                runExport(dir, file, options, mbps)
            }
        }
    }

    /** PNG, sequência .zip ou GIF: o motor renderiza e codifica; aqui, só publicar. */
    private fun startImage(dir: File, file: File, options: ExportOptions) {
        hyperJob = false
        state = ExportUiState(ExportPhase.Running, outputLabel = file.nameWithoutExtension, format = options.format,
            notice = text(R.string.msg_preparando), preparing = true)
        sessionActive = true
        cancelPending = false
        poll?.cancel()
        releaseUiCaches()
        val guarded = projectPath()
        poll = scope.launch {
            guardedExport(guarded) {
                withContext(Dispatchers.IO) { ExportDiagnosticReport.begin(app, "{}") }
                runEngineJob(dir, file, options) {
                    engine.startImageExport(file.absolutePath, options.format.engineCode, options.imageShortSide, options.gifWidth,
                        imageFps(options), options.trimToContent)
                }
            }
        }
    }

    /** A failed IO/JNI call is a recoverable export error, never an uncaught UI coroutine. */
    private suspend fun guardedExport(guarded: String?, video: Boolean = false, job: suspend () -> Unit) {
        var serviceSession: Long? = null
        try {
            // 0.3.2: o export continua fora do app (serviço em primeiro plano).
            serviceSession = ExportForegroundService.start(app)
            // 0.5.3 (P0-1): marca "export de vídeo em curso" no disco. Se o processo
            // morrer no meio ela fica, e o próximo export sabe — em qualquer Android,
            // seja qual for o motivo da morte. Só o vídeo do editor: o Hyper não marca.
            previousExportKilled = video && withContext(Dispatchers.IO) { ExportKillMemory.begin(app) }
            if (guarded != null) withContext(Dispatchers.IO) { ProjectGuard.begin(app, ProjectGuard.Stage.EXPORT_VIDEO, guarded) }
            job()
        } catch (cancelled: CancellationException) {
            withContext(NonCancellable + Dispatchers.IO) { runCatching { engine.cancelExport() } }
            state = state.copy(phase = ExportPhase.Cancelled, message = text(R.string.app_export_cancelled), preparing = false)
            throw cancelled
        } catch (error: Exception) {
            withContext(NonCancellable + Dispatchers.IO) { runCatching { engine.cancelExport() } }
            android.util.Log.e("AureaExport", "Export operation failed", error)
            state = state.copy(phase = ExportPhase.Failed, message = text(R.string.app_export_interrupted), preparing = false)
        } finally {
            serviceSession?.let { ExportForegroundService.stop(app, it) }
            onSessionEnded()
            try {
                // 0.5.3 (P0-1, R-12): o app viu o fim deste export — a marca "em curso"
                // sai; e o job SEM projeto (Hyper) desfaz a etapa de export que marcou
                // quadro a quadro (com projeto, é o ProjectGuard.end abaixo que desfaz).
                withContext(NonCancellable + Dispatchers.IO) {
                    if (video) ExportKillMemory.end(app)
                    if (guarded == null) runCatching { ProjectGuard.resetExitMark(app) }
                }
                if (guarded != null) withContext(NonCancellable + Dispatchers.IO) {
                    runCatching { ProjectGuard.end(app, ProjectGuard.Stage.EXPORT_VIDEO) }
                        .onFailure { android.util.Log.w("AureaExport", "Export marker cleanup failed", it) }
                }
            } finally {
                // A new job cannot cancel this coroutine while its old guard cleanup is still pending.
                sessionActive = false
            }
        }
    }

    /**
     * O vídeo, pela ESCADA DE TENTATIVAS do motor (export/ExportAttempts.hpp,
     * 0.2.6): se uma tentativa falha por algo que outro jeito de exportar
     * resolveria (encoder recusou ou travou, memória, GPU, resolução acima do
     * aparelho, a tela sem progresso), o motor diz o próximo degrau — H.264
     * compatível, encoder de software, 720p a 30 qps, 480p — e a exportação
     * recomeça do zero com o aviso na tela. Só aparece falha quando nada ajuda
     * (cancelado, sem espaço, mídia que sumiu, acima de 3 h) ou a escada acaba.
     */
    private suspend fun runExport(dir: File, file: File, options: ExportOptions, mbps: Int) {
        // 0.5.3 (P2-1): a memória da escada de encoders deste aparelho (o degrau que
        // falhou duas vezes é pulado, o encoder que descarta quadros vai em CBR).
        // Fica em noBackupFilesDir (não vai para backup nem é limpa com o cache);
        // aparelho, sistema ou versão do app diferentes começam do zero.
        withContext(Dispatchers.IO) {
            runCatching {
                AureaEngine.nativeConfigureExportRungMemory(File(app.noBackupFilesDir, RUNG_MEMORY_FILE).absolutePath,
                    "${Build.FINGERPRINT}|${com.aurea.aurea.BuildConfig.VERSION_CODE}")
            }.onFailure { android.util.Log.w("AureaExport", "Encoder ladder memory unavailable: ${it.javaClass.simpleName}") }
        }
        diagnosticTicket = withContext(Dispatchers.IO) {
            ExportDiagnosticReport.begin(app, engine.exportDiagnostics(), runCatching { engine.deviceSummary() }.getOrDefault(""))
        }
        // Codificador escolhido no Avançado: a escada começa nesse degrau.
        var attempt = options.encoder.coerceIn(0, ENCODER_SOFTWARE)
        lighterAfterClose = false
        // O sistema fechou o app no meio do export anterior (falta de memória,
        // crash): a escada nunca soube. 0.3.2: se o motor guardou um checkpoint
        // deste projeto com estas opções (e ainda houve progresso entre as
        // continuações), o export CONTINUA de onde parou, no mesmo degrau que o
        // gravou. Sem checkpoint, no Automático, começa no degrau que a escada
        // usaria para falta de memória, e a tela diz por quê.
        // 0.5.3 (P0-1): a morte vem da marca própria (qualquer Android, qualquer
        // motivo) OU do histórico de saídas do sistema (Android 11+, quatro motivos).
        // O histórico é sempre consumido: senão a mesma morte contaria de novo.
        val auto = attempt == 0
        val killed = withContext(Dispatchers.IO) {
            val seen = ExitDiagnostics.consumeExportDeath(app)
            previousExportKilled || seen
        }
        // Cada morte seguida aperta um degrau o orçamento de memória do motor
        // (até 3); o primeiro export que termina o devolve a zero.
        memoryStep = withContext(Dispatchers.IO) {
            ExportKillMemory.stepForStart(app, killed).also {
                ExportDiagnosticReport.note(diagnosticTicket, "step", it)
                if (killed) ExportDiagnosticReport.note(diagnosticTicket, "killed", true)
            }
        }
        val died = auto && killed
        // 1.0.8: crash NATIVO no export anterior (driver GLES do Mali caindo na
        // Surface do encoder, POCO X6 Pro): continuar no MESMO degrau caía de novo
        // poucos quadros depois. A escada do motor decide o próximo caminho do
        // encoder (mesma qualidade, sem a Surface GLES) e o export recomeça nele.
        val nativeCrash = died && withContext(Dispatchers.IO) { ExitDiagnostics.lastExportDeathWasNativeCrash(app) }
        // O checkpoint é procurado SEMPRE no Automático, não só quando a morte foi
        // vista: o motor só o devolve se for deste projeto com estas opções.
        val requestedRateMode = withContext(Dispatchers.IO) { rateModeFor(options.hevc) }
        val foundExport = if (auto) withContext(Dispatchers.IO) {
            resumeCandidate(options, mbps, requestedRateMode)
        } else null
        val found = foundExport?.first
        val crashedRung = if (nativeCrash) (found?.safeMode ?: 0).coerceIn(0, AureaEngine.EXPORT_ATTEMPT_MAX) else -1
        val afterCrash = if (crashedRung >= 0) AureaEngine.nativeExportNextAttempt(crashedRung, ENCODE_FAILED, ExportProgress.FAILURE_ENCODER,
            false, false, options.shortSide, options.fps, options.hevc, options.aiUpscale > 0) else 0
        val checkpoint = found.takeIf { afterCrash !in 1..AureaEngine.EXPORT_ATTEMPT_MAX }
        if (afterCrash in 1..AureaEngine.EXPORT_ATTEMPT_MAX) {
            android.util.Log.w("AureaExport", "Previous export died with a native crash at attempt $crashedRung; starting at attempt $afterCrash")
            ExportDiagnosticReport.note(diagnosticTicket, "native-crash-rung", afterCrash)
            attempt = afterCrash
            lighterAfterClose = true
            state = state.copy(notice = text(R.string.export_after_system_close))
        } else if (checkpoint != null) {
            android.util.Log.w("AureaExport", "Resumable checkpoint found (previous process died=$killed, memory step $memoryStep); " +
                "continuing attempt ${checkpoint.safeMode} from frame ${checkpoint.resumeFrame}/${checkpoint.totalFrames}")
            attempt = checkpoint.safeMode.coerceIn(0, AureaEngine.EXPORT_ATTEMPT_MAX)
            state = state.copy(notice = text(R.string.app_export_resumed))
        } else if (died && memoryStep >= 2) {
            // 18/11/2026: a 1a morte só aperta a memória (menos quadros em voo,
            // mesmo encoder, mesma qualidade); o caminho mais leve do encoder
            // só a partir da 2a morte seguida.
            val lighter = AureaEngine.nativeExportNextAttempt(0, OUT_OF_MEMORY, 0, false, false, options.shortSide, options.fps,
                options.hevc, options.aiUpscale > 0)
            if (lighter in 1..AureaEngine.EXPORT_ATTEMPT_MAX) {
                android.util.Log.w("AureaExport", "Previous process died while exporting; starting at attempt $lighter")
                attempt = lighter
                lighterAfterClose = true
                state = state.copy(notice = text(R.string.export_after_system_close))
            }
        }
        var busyLeft = AureaEngine.EXPORT_ATTEMPT_BUSY_RETRIES
        val usesBlur = withContext(Dispatchers.IO) { runCatching { engine.exportUsesMotionBlur() }.getOrDefault(false) }
        while (true) {
            val level = attempt
            exportedReducedSide = AureaEngine.nativeExportAttemptShortSide(level, options.shortSide)
                .takeIf { level > 0 && options.shortSide > 0 && it in 1 until options.shortSide } ?: 0
            exportedFpsCap = attemptFpsCap(level, requestedFps)
            exportedBlurCap = if (level > 0 && usesBlur) AureaEngine.nativeExportAttemptBlurCap(level) else 0
            exportedQualityFlags = 0
            val suggested = runEngineJob(dir, file, options, level) {
                // 0.5.3 (P0-1): o degrau de memória vale para toda partida do vídeo,
                // inclusive a que continua um checkpoint. Motor sem o símbolo = cheio.
                runCatching { engine.setExportMemoryStep(memoryStep) }
                    .onFailure { android.util.Log.w("AureaExport", "Export memory step unavailable: ${it.javaClass.simpleName}") }
                val rateMode = if (level == checkpoint?.safeMode) foundExport?.second ?: requestedRateMode else requestedRateMode
                engine.startExport(file.absolutePath, options.shortSide, options.fps, if (options.hevc) 1 else 0, mbps, options.aiUpscale,
                    options.trimToContent, options.quality.coerceIn(0, QUALITY_MAX), rateMode, level)
            }
            if (suggested == 0) {
                // 0.5.3: terminou com o arquivo pronto — o próximo volta ao orçamento cheio.
                if (state.phase == ExportPhase.Done) withContext(Dispatchers.IO) { ExportKillMemory.done(app) }
                return
            }
            if (suggested == RETRY_SAME_ATTEMPT) {
                // O motor guardou um checkpoint desta tentativa (o encoder caiu
                // no meio, sessão retomável): a MESMA tentativa continua de lá.
                // O motor limita as repetições; sem progresso, ele não pede mais.
                android.util.Log.w("AureaExport", "Export attempt $level stopped with a checkpoint; continuing the same attempt")
                state = state.copy(phase = ExportPhase.Running, framesDone = 0, fps = 0f, etaSeconds = 0, message = "",
                    notice = text(R.string.app_export_resumed), preparing = true)
                continue
            }
            var next = suggested
            if (next and AureaEngine.EXPORT_ATTEMPT_WAIT != 0) {
                // O motor ainda solta o export anterior / a GPU estava ocupada:
                // espera e refaz o MESMO degrau; ocupado demais, sobe um degrau.
                if (busyLeft-- > 0) {
                    state = state.copy(phase = ExportPhase.Running, framesDone = 0, fps = 0f, etaSeconds = 0, message = "", preparing = true)
                    delay(BUSY_WAIT_MS)
                    continue
                }
                next = AureaEngine.nativeExportNextAttempt(level, ENCODE_FAILED, 0, false, false, options.shortSide, options.fps,
                    options.hevc, options.aiUpscale > 0)
                if (next == 0 || next and AureaEngine.EXPORT_ATTEMPT_WAIT != 0) {
                    state = state.copy(phase = ExportPhase.Failed, message = text(R.string.app_export_busy), preparing = false)
                    return
                }
            }
            android.util.Log.w("AureaExport", "Export attempt $level failed; trying attempt $next")
            attempt = next
            val side = AureaEngine.nativeExportAttemptShortSide(next, options.shortSide)
            // 0.2.7: o aviso diz tudo o que o degrau muda — a taxa (até 30 qps)
            // e o motion blur também, não só o tamanho.
            val notice = buildList {
                add(if (options.shortSide > 0 && side in 1 until options.shortSide) text(R.string.export_retry_lower, side)
                    else text(R.string.export_retry_compatible))
                attemptFpsCap(next, requestedFps).takeIf { it > 0 }?.let { add(text(R.string.export_retry_fps, it)) }
                val blur = if (usesBlur) AureaEngine.nativeExportAttemptBlurCap(next) else 0
                if (blur == 1) add(text(R.string.export_retry_blur_off)) else if (blur > 1) add(text(R.string.export_retry_blur_less))
            }.joinToString(" ")
            state = state.copy(phase = ExportPhase.Running, framesDone = 0, fps = 0f, etaSeconds = 0, message = "",
                notice = notice, preparing = true)
        }
    }

    /** Lado menor do vídeo quando a escada exportou abaixo do pedido (0 = o pedido). */
    private var exportedReducedSide = 0
    /** Este export começou mais leve porque o app fechou no meio do anterior. */
    private var lighterAfterClose = false
    /** A taxa de saída pedida, já com a do projeto no lugar de "do projeto" (0). */
    private var requestedFps = 0.0
    /** Taxa do vídeo quando a escada a limitou abaixo do pedido (0 = a pedida). */
    private var exportedFpsCap = 0
    /** Teto de motion blur do degrau que exportou (0 = o do projeto; 1 = sem desfoque). */
    private var exportedBlurCap = 0
    /** 0.3.2: as reduções que o motor avisou nesta tentativa (ExportProgress.QUALITY_NOTICE_FLAGS). */
    private var exportedQualityFlags = 0
    /** 0.3.2: esta tentativa continuou um checkpoint a partir deste percentual (−1 = começou do zero). */
    private var resumedFromPercent = -1
    /** 0.5.3 (P0-1): a marca "em curso" do export de vídeo anterior ficou (o processo morreu no meio). */
    private var previousExportKilled = false
    /** 0.5.3 (P0-1): degrau de memória deste export, 0..3 (ExportKillMemory). */
    private var memoryStep = 0

    /**
     * O checkpoint que o motor guardou para este pedido (o processo morreu no
     * meio do export anterior). Retentativas usam o controle de taxa do codec
     * pedido. Checkpoints HEVC antigos podem ter usado a preferência do AVC.
     */
    private fun resumeCandidate(options: ExportOptions, mbps: Int, rateMode: Int): Pair<ExportResumeCandidate, Int>? = runCatching {
        val codec = if (options.hevc) 1 else 0
        val quality = options.quality.coerceIn(0, QUALITY_MAX)
        fun probe(rateMode: Int) = engine.exportResumeCandidate(options.shortSide, options.fps, codec, mbps, options.aiUpscale,
            options.trimToContent, quality, rateMode)
        probe(rateMode)?.let { return@runCatching it to rateMode }
        if (!options.hevc) return@runCatching null
        val legacyRateMode = rateModeFor(false)
        if (legacyRateMode == rateMode) return@runCatching null
        probe(legacyRateMode)?.takeIf { it.safeMode > 0 }?.let { it to legacyRateMode }
    }.getOrNull()

    /** O teto de fps do degrau, quando fica abaixo do pedido (0 = não limita). */
    private fun attemptFpsCap(attempt: Int, requested: Double): Int {
        if (attempt <= 0) return 0
        val cap = AureaEngine.nativeExportAttemptFpsCap(attempt)
        return if (cap > 0.0 && requested > cap + 0.01) kotlin.math.round(cap).toInt() else 0
    }

    /**
     * Roda um export do motor até o fim e publica. Devolve o modo de segurança
     * em que o motor manda refazer (só vídeo, só se o usuário não cancelou);
     * 0 = terminou (pronto, falhou ou cancelado — o estado já diz qual).
     */
    private suspend fun runEngineJob(dir: File, file: File, options: ExportOptions, safeMode: Int = 0,
                                     startJob: () -> Int): Int {
        val ticket = diagnosticTicket
        resumedFromPercent = -1
        val diagnostic = if (options.format == ExportFormat.Video) scope.launch(Dispatchers.IO) {
            while (isActive) {
                // 0.5.3 (P1-3): o estado do serviço em primeiro plano (aceito, recusado,
                // tempo esgotado) entra no relato local. (P2) A leitura segue a 1 Hz; o
                // arquivo só é regravado quando algo muda ou a cada 10 s (record).
                ExportDiagnosticReport.note(ticket, "fgs", ExportForegroundService.diagnosticState())
                ExportDiagnosticReport.record(app, ticket, engine.exportDiagnostics())
                delay(1000)
            }
        } else null
        // Temporário com dono (§52): o arquivo desta tentativa sai no fim dela em
        // QUALQUER desfecho (erro, cancelamento, exceção, partida recusada), não só
        // na limpeza da próxima abertura. Fica só o resultado do Hyper (vira projeto)
        // e o que o motor ainda pode estar gravando (a tela desistiu de esperar).
        var keepFile = false
        var engineMayWrite = false
        try {
        run {
            var previousProgress: ExportStartupFailure.Snapshot? = null
            var previousToken = ""
            // Abrir o encoder, o MP4 e os alvos de GPU leva segundos em aparelho
            // lento (e no emulador): na main thread isso dava "Aurea não está
            // respondendo" no toque de Exportar.
            withContext(Dispatchers.IO) {
                check(dir.isDirectory || dir.mkdirs()) { "Export directory unavailable" }
                if (options.format == ExportFormat.Video) {
                    if (engine.exportProgress(progressBuffer)) {
                        progress.readFrom(progressBuffer)
                        previousProgress = ExportStartupFailure.snapshot(progress)
                    }
                    previousToken = diagnosticSessionToken(engine.exportDiagnostics())
                }
            }
            // Native preflight reclaims owned orphan outputs only after
            // previous-session admission; in-process staging remains owned.
            val started = awaitStart(startJob)
            state = state.copy(preparing = false, notice = "")
            if (started.abandoned) {
                engineMayWrite = true
                // 0.5.2 (E4): a partida não voltou (a plataforma ou o driver não
                // devolveram a chamada). A tela se libera com o motivo; o motor
                // termina sozinho depois e um export que comece tarde é
                // cancelado (awaitStart). A etapa vai para o próximo relato.
                val stage = withContext(Dispatchers.IO) { diagnosticStage(engine.exportDiagnostics()) }
                android.util.Log.e("AureaExport", "Export start did not return ($stage); releasing the screen")
                noteAttempt(safeMode, started.code, "start-hung", started = false)
                if (cancelPending) {
                    state = state.copy(phase = ExportPhase.Cancelled, message = text(R.string.app_export_cancelled))
                } else {
                    state = state.copy(phase = ExportPhase.Failed,
                        message = text(R.string.app_export_failed, text(R.string.expfail_stuck)))
                    com.aurea.aurea.diagnostics.ProblemReport.noteExport(app,
                        "Android ${Build.VERSION.SDK_INT}: partida presa $stage seguranca=$safeMode formato=${options.format}")
                }
                return 0
            }
            val code = started.code
            if (code != 0) {
                var freshFailure = false
                if (code == CANCELLED && cancelPending) {
                    noteAttempt(safeMode, code, "start-user", started = false)
                    state = state.copy(phase = ExportPhase.Cancelled, message = text(R.string.app_export_cancelled))
                    return 0
                }
                if (code == CANCELLED && started.stalled) {
                    noteAttempt(safeMode, code, "start-stall", started = false)
                    // O vigia da partida cancelou (nada mudou por minutos): é falha, com o motivo.
                    val stage = withContext(Dispatchers.IO) { diagnosticStage(engine.exportDiagnostics()) }
                    state = state.copy(phase = ExportPhase.Failed,
                        message = text(R.string.app_export_failed, text(R.string.expfail_stuck)))
                    com.aurea.aurea.diagnostics.ProblemReport.noteExport(app,
                        "Android ${Build.VERSION.SDK_INT}: partida sem progresso cancelada $stage seguranca=$safeMode formato=${options.format}")
                    return 0
                }
                if (options.format == ExportFormat.Video && !cancelPending) {
                    if (engine.exportProgress(progressBuffer)) {
                        progress.readFrom(progressBuffer)
                        freshFailure = ExportStartupFailure.isFresh(previousProgress, progress, code,
                            previousToken, diagnosticSessionToken(engine.exportDiagnostics()))
                    }
                    noteAttempt(safeMode, code, "start", failure = if (freshFailure) progress.failure else 0, started = false)
                    val retry = if (hyperJob) 0 else AureaEngine.nativeExportNextAttempt(safeMode, code, if (freshFailure) progress.failure else 0, false,
                        code == NOT_SUPPORTED && plannedSeconds > com.aurea.aurea.editor.EXPORT_MAX_SECONDS,
                        options.shortSide, options.fps, options.hevc, options.aiUpscale > 0)
                    if (retry != 0) return retry
                }
                val nativeCause = if (freshFailure && progress.message.isNotBlank())
                    EngineText.reason(app, progress.message, code) else startError(code, options)
                state = state.copy(phase = ExportPhase.Failed,
                    message = afterLadder(nativeCause, safeMode, if (freshFailure) progress.failure else 0, code))
                android.util.Log.e("AureaExport", "Export did not start: code=$code safeMode=$safeMode format=${options.format}")
                // 0.5.2 (E4): a etapa da partida em que parou (diagnóstico do motor).
                val stage = withContext(Dispatchers.IO) { diagnosticStage(engine.exportDiagnostics()) }
                com.aurea.aurea.diagnostics.ProblemReport.noteExport(app,
                    "Android ${Build.VERSION.SDK_INT}: nao iniciou codigo=$code seguranca=$safeMode formato=${options.format} " +
                        "lado=${options.shortSide} hevc=${options.hevc} $stage motor=\"${if (freshFailure) progress.message else ""}\"")
                return 0
            }
            if (cancelPending) withContext(Dispatchers.IO) { runCatching { engine.cancelExport() } }
            var markedPercent = -1
            // 0.5.3 (P0-8): quando a tela viu o Cancelar da pessoa (−1 = ainda não).
            var userCancelAt = -1L
            // 0.5.3 (P0-3): o tempo em que ninguém leu o progresso não conta como travamento.
            val watchdog = ExportStallWatchdog(observeGapMs = ExportStallWatchdog.OBSERVE_GAP_MS)
            while (true) {
                delay(100)
                check(engine.exportProgress(progressBuffer)) { "Export engine unavailable" }
                progress.readFrom(progressBuffer)
                if (!progress.finished) {
                    // A última rede (ExportStallWatchdog): nada muda há minutos
                    // → cancela; nem assim conclui → a tela desiste e se libera.
                    val now = SystemClock.elapsedRealtime()
                    // 0.5.3 (P0-8): o Cancelar da pessoa tem prazo. Antes só a partida
                    // desistia; aqui a tela esperava o motor concluir e, se ele não
                    // concluísse, caía no vigia (180 s + 15 s) e terminava como "travou".
                    if (cancelPending) {
                        if (userCancelAt < 0L) userCancelAt = now
                        else if (ExportStallWatchdog.userCancelExpired(userCancelAt, now)) {
                            android.util.Log.e("AureaExport", "Export engine did not conclude after the user cancel; releasing the screen")
                            engineMayWrite = true
                            noteAttempt(safeMode, CANCELLED, "cancel-hung")
                            state = state.copy(phase = ExportPhase.Cancelled, message = text(R.string.app_export_cancelled))
                            return 0
                        }
                    }
                    when (watchdog.observe(now, progress.framesDone, progress.message)) {
                        ExportStallWatchdog.Verdict.Cancel -> {
                            android.util.Log.w("AureaExport", "No export progress for ${ExportStallWatchdog.STALL_MS / 1000} s " +
                                "at frame ${progress.framesDone}/${progress.framesTotal}; cancelling")
                            withContext(Dispatchers.IO) { runCatching { engine.cancelExport() } }
                        }
                        ExportStallWatchdog.Verdict.GiveUp -> {
                            android.util.Log.e("AureaExport", "Export engine did not conclude after the stall cancel; releasing the screen")
                            engineMayWrite = true
                            noteAttempt(safeMode, CANCELLED, "stuck")
                            val stage = withContext(Dispatchers.IO) { diagnosticStage(engine.exportDiagnostics()) }
                            com.aurea.aurea.diagnostics.ProblemReport.noteExport(app,
                                "Android ${Build.VERSION.SDK_INT}: vigia sem conclusao quadro=${progress.framesDone}/${progress.framesTotal} " +
                                    "seguranca=$safeMode formato=${options.format} $stage")
                            if (options.format == ExportFormat.Video && !cancelPending && !hyperJob) {
                                val retry = AureaEngine.nativeExportNextAttempt(safeMode, CANCELLED, 0, true, false,
                                    options.shortSide, options.fps, options.hevc, options.aiUpscale > 0)
                                if (retry != 0) return retry
                            }
                            state = state.copy(phase = ExportPhase.Failed,
                                message = text(R.string.app_export_failed, text(R.string.expfail_stuck)))
                            return 0
                        }
                        ExportStallWatchdog.Verdict.Running -> Unit
                    }
                }
                val percent = if (progress.framesTotal > 0) (progress.framesDone.toLong() * 100 / progress.framesTotal).toInt() else 0
                if (percent != markedPercent) {
                    markedPercent = percent
                    ExitDiagnostics.mark(app, ExitDiagnostics.Phase.PROJECT_EXPORT_VIDEO, "f=${progress.framesDone}/${progress.framesTotal}")
                }
                exportedQualityFlags = progress.flags and ExportProgress.QUALITY_NOTICE_FLAGS
                // 0.3.2: continuou de um checkpoint — o ponto de partida vem no
                // primeiro progresso (framesDone começa no quadro de onde continua).
                if (progress.resumed && resumedFromPercent < 0)
                    resumedFromPercent = if (progress.framesTotal > 0)
                        (progress.framesDone.toLong() * 100 / progress.framesTotal).toInt().coerceIn(0, 99) else 0
                ExportForegroundService.update(app, progress.framesDone, progress.framesTotal)
                if (hyperJob) hyperSteps = withContext(Dispatchers.IO) { engine.hyperJobSteps() }
                state = state.copy(
                    framesDone = progress.framesDone,
                    framesTotal = progress.framesTotal,
                    fps = progress.fps,
                    etaSeconds = progress.etaSeconds,
                    notice = if (options.aiUpscale > 0 && progress.message.startsWith("IA:")) EngineText.aiProgress(app, progress.message) else noticeFor(progress, options),
                )
                if (!progress.finished) continue
                val cancelledByWatchdog = progress.result == CANCELLED && watchdog.cancelled && !cancelPending
                // 0.5.3 (P1-3): como esta tentativa acabou, para o relato local.
                noteAttempt(safeMode, progress.result, when {
                    progress.result == 0 -> "done"
                    cancelledByWatchdog -> "stall"
                    cancelPending -> "user"
                    progress.resumable -> "resumable"
                    else -> "failed"
                })
                // Aurea PC: falta um arquivo do projeto no disco. Repetir não traz o arquivo de volta.
                if (progress.result != 0 && !cancelPending && !hyperJob &&
                    (progress.failure == ExportProgress.FAILURE_RENDER || progress.failure == ExportProgress.FAILURE_MEDIA) &&
                    com.aurea.aurea.ui.platform.PlatformFeatures.missingMedia?.invoke() == true) {
                    android.util.Log.w("AureaExport", "Export stopped: missing project media (reason ${progress.failure}) at frame ${progress.framesDone}")
                    state = state.copy(phase = ExportPhase.Failed, message = text(R.string.app_export_failed, text(R.string.expfail_media)))
                    return 0
                }
                // 0.3.2: parou com checkpoint (o encoder caiu no meio): a MESMA
                // tentativa continua do último GOP íntegro, sem descer a escada.
                if (options.format == ExportFormat.Video && progress.result != 0 && !cancelPending &&
                    !cancelledByWatchdog && progress.resumable) {
                    android.util.Log.w("AureaExport", "Export stopped (reason ${progress.failure}, ${progress.message}) " +
                        "at frame ${progress.framesDone}/${progress.framesTotal}; the engine kept a checkpoint")
                    withContext(Dispatchers.IO) { file.delete() }
                    return RETRY_SAME_ATTEMPT
                }
                // O encoder travou/recusou e o motor sugere o modo de segurança:
                // nada de "falhou" na tela — o vídeo é refeito (runExport).
                val retry = if (options.format == ExportFormat.Video && progress.result != 0 && !cancelPending && !hyperJob)
                    AureaEngine.nativeExportNextAttempt(safeMode, progress.result, progress.failure, cancelledByWatchdog, false,
                        options.shortSide, options.fps, options.hevc, options.aiUpscale > 0) else 0
                if (retry != 0) {
                    android.util.Log.w("AureaExport", "Export failed (reason ${progress.failure}, ${progress.message}); " +
                        "next attempt $retry")
                    withContext(Dispatchers.IO) { file.delete() }
                    return retry
                }
                when (progress.result) {
                    // 0.5.3 (P0-2): `publish` diz quando o temporário é a única cópia e fica.
                    0 -> if (hyperJob) { finishHyper(file); keepFile = hyperOutput == file } else keepFile = publish(file, options.format)
                    // Cancelado pela própria tela (sem progresso por minutos), não
                    // pelo usuário: é falha, com o motivo.
                    CANCELLED -> state = if (cancelledByWatchdog) {
                        state.copy(phase = ExportPhase.Failed, message = text(R.string.app_export_failed, text(R.string.expfail_stuck)))
                    } else {
                        state.copy(phase = ExportPhase.Cancelled, message = text(R.string.app_export_cancelled))
                    }
                    STORAGE_FULL -> state = state.copy(phase = ExportPhase.Failed, message = text(R.string.msg_sem_espaco_no_aparelho_libere_espaco))
                    else -> state = state.copy(
                        phase = ExportPhase.Failed,
                        // O MOTIVO (código estável do motor) manda; a frase crua
                        // do motor só é consultada quando o motor não deu motivo.
                        message = afterLadder(text(R.string.app_export_failed,
                            namedMedia(progress.failure, progress.message) ?: failureReason(progress.failure)
                                ?: EngineText.reason(app, progress.message, progress.result)),
                            safeMode, progress.failure, progress.result),
                    )
                }
                // Temporário com dono (Fase 8B §52): falhou ou cancelou, o
                // arquivo parcial sai agora — não espera o próximo export.
                // Sucesso: `publish` já apagou depois de copiar para a galeria.
                if (progress.result != 0) withContext(Dispatchers.IO) { file.delete() }
                if (progress.result != 0 && (progress.result != CANCELLED || cancelledByWatchdog) && !cancelPending) {
                    // A causa vai para o log e para o próximo "Relatar um problema".
                    val stage = withContext(Dispatchers.IO) { diagnosticStage(engine.exportDiagnostics()) }
                    val cause = "falhou: motivo=${progress.failure} codigo=${progress.result} " +
                        "quadro=${progress.framesDone}/${progress.framesTotal} seguranca=$safeMode " +
                        "travou=$cancelledByWatchdog formato=${options.format} $stage motor=\"${progress.message}\""
                    android.util.Log.e("AureaExport", "Export $cause")
                    com.aurea.aurea.diagnostics.ProblemReport.noteExport(app, "Android ${Build.VERSION.SDK_INT}: $cause")
                }
                break
            }
        }
        return 0
        } finally {
            withContext(NonCancellable + Dispatchers.IO) {
                if (!keepFile && !engineMayWrite) file.delete()
                diagnostic?.cancelAndJoin()
                if (options.format == ExportFormat.Video) {
                    // 0.5.3 (P1-3): o caminho de encoder que o motor tomou (e os que
                    // falharam antes) e o estado final do serviço; a última gravação
                    // de cada tentativa sai sempre.
                    ExportDiagnosticReport.note(ticket, "fgs", ExportForegroundService.diagnosticState())
                    runCatching { AureaEngine.nativeLastExportEncoderPath() }.getOrNull()?.takeIf { it.isNotBlank() }
                        ?.let { ExportDiagnosticReport.note(ticket, "enc", it) }
                    // 0.5.3 (P2-1): o que a escada já sabe deste aparelho (degraus pulados, CBR aprendido).
                    runCatching { AureaEngine.nativeExportRungMemory() }.getOrNull()?.takeIf { it.isNotBlank() }
                        ?.let { ExportDiagnosticReport.note(ticket, "rungs", it.trim().replace('\n', ';')) }
                    ExportDiagnosticReport.record(app, ticket, engine.exportDiagnostics(), force = true)
                }
            }
        }
    }

    /**
     * 0.5.3 (P1-3): o fim de uma tentativa no relato local — degrau, código,
     * motivo, o quadro em que parou e os bits do progresso; mais os avisos do
     * motor que não tinham leitor (verificação tolerante, decode compatível).
     * [started] falso = a sessão nem abriu (o progresso lido é de outra).
     */
    private suspend fun noteAttempt(level: Int, code: Int, why: String, failure: Int = progress.failure, started: Boolean = true) {
        val ticket = diagnosticTicket
        val done = if (started) progress.framesDone else 0
        val total = if (started) progress.framesTotal else 0
        val flags = if (started) progress.flags else 0
        val verify = started && progress.verifyWarnings
        val softwareDecode = started && progress.softwareDecode
        val retryDecode = started && progress.retrySoftwareDecode
        withContext(NonCancellable + Dispatchers.IO) {
            ExportDiagnosticReport.noteAttempt(ticket, level, code, failure, done, total, flags, why)
            if (verify) ExportDiagnosticReport.note(ticket, "vw", true)
            if (softwareDecode) ExportDiagnosticReport.note(ticket, "sd", true)
            if (retryDecode) ExportDiagnosticReport.note(ticket, "rsd", true)
        }
    }

    /** O resultado de [awaitStart]: o código da partida, ou que a tela desistiu dela. */
    private data class StartOutcome(val code: Int, val abandoned: Boolean, val stalled: Boolean)

    /**
     * 0.5.2 (E4): a partida do motor com vigia — a mesma regra do iOS
     * (AureaModel.startPreparingWatch). Antes a chamada rodava sem prazo e o
     * [ExportStallWatchdog] só nascia depois de ela voltar: o LG K61 ficou em
     * "Preparando" para sempre e o Cancelar não fazia nada. Agora: sem mudança
     * na mensagem do motor por [ExportStallWatchdog.STALL_MS], a tela cancela;
     * sem volta [ExportStallWatchdog.GIVE_UP_MS] depois (ou depois do Cancelar
     * da pessoa), desiste e se libera. O motor já tem prazo e cancelar em cada
     * espera da partida; isto cobre a chamada da plataforma/driver que não volta.
     * A chamada abandonada segue no IO até voltar; se ela abrir o export
     * mesmo assim, ele é cancelado na hora (ninguém mais o acompanha).
     */
    private suspend fun awaitStart(startJob: () -> Int): StartOutcome {
        val abandoned = AtomicBoolean(false)
        val start = scope.async(Dispatchers.IO) {
            val code = if (cancelPending) CANCELLED else startJob()
            if (abandoned.get() && code == 0) runCatching { engine.cancelExport() }
            code
        }
        val watchdog = ExportStallWatchdog(observeGapMs = ExportStallWatchdog.OBSERVE_GAP_MS)
        val watchBuffer = directBuffer(128)
        val watchProgress = ExportProgress()
        var cancelledAt = 0L
        // A tela saiu daqui sem o resultado (desistiu, ou a corrotina do export
        // foi cancelada): uma partida que ainda volte com sucesso é cancelada.
        try {
        while (true) {
            val done = withTimeoutOrNull(START_POLL_MS) { start.await() }
            if (done != null) return StartOutcome(done, false, watchdog.cancelled)
            val now = SystemClock.elapsedRealtime()
            val message = withContext(Dispatchers.IO) {
                runCatching { if (engine.exportProgress(watchBuffer)) { watchProgress.readFrom(watchBuffer); watchProgress.message } else "" }
                    .getOrDefault("")
            }
            when (watchdog.observe(now, 0, message)) {
                ExportStallWatchdog.Verdict.Cancel -> {
                    android.util.Log.w("AureaExport", "Export start without progress for ${ExportStallWatchdog.STALL_MS / 1000} s; cancelling")
                    withContext(Dispatchers.IO) { runCatching { engine.cancelExport() } }
                }
                ExportStallWatchdog.Verdict.GiveUp -> { abandoned.set(true); return StartOutcome(0, true, true) }
                ExportStallWatchdog.Verdict.Running -> Unit
            }
            if (cancelPending) {
                if (cancelledAt == 0L) cancelledAt = now
                else if (now - cancelledAt >= ExportStallWatchdog.GIVE_UP_MS) {
                    abandoned.set(true)
                    return StartOutcome(CANCELLED, true, false)
                }
            }
        }
        } finally {
            if (!start.isCompleted) abandoned.set(true)
        }
    }

    /**
     * 0.5.2 (E4): "etapa=<onde a sessão está ou parou> espera=<ms>" do
     * diagnóstico do motor (ExportDiagnostics.hpp: sessionStage; endedFrom
     * quando ela já acabou em failed/cancelled) e o ponto do quadro incompleto.
     */
    private fun diagnosticStage(raw: String): String = runCatching {
        val json = JSONObject(raw)
        val stage = json.optString("sessionStage")
        val ended = json.optString("endedFrom")
        val (name, waited) = if ((stage == "failed" || stage == "cancelled") && ended.isNotEmpty())
            ended to json.optLong("endedFromMs") else stage to json.optLong("sessionWaitMs")
        val site = json.optString("incompleteSite")
        "etapa=${name.ifEmpty { "?" }} espera=${waited}ms" + (if (site.isNotEmpty()) " ponto=$site" else "")
    }.getOrDefault("etapa=?")

    /** O job Hyper terminou: o arquivo fica no app (vira projeto), sem galeria. */
    private suspend fun finishHyper(file: File) {
        val ok = withContext(Dispatchers.IO) { file.isFile && file.length() > 0L }
        if (!ok) {
            state = state.copy(phase = ExportPhase.Failed, message = text(R.string.app_export_interrupted))
            return
        }
        hyperSteps = withContext(Dispatchers.IO) { engine.hyperJobSteps() }
        hyperOutput = file
        state = state.copy(phase = ExportPhase.Done, outputUri = Uri.fromFile(file), message = "")
    }

    fun cancel() {
        if (state.phase != ExportPhase.Running) return
        // Ainda abrindo: o motor ouve o cancelar também na partida (0.5.2) e,
        // se a chamada não voltar, awaitStart libera a tela.
        cancelPending = true
        // 0.5.3 (P0-8): fora da main — o cancelar do motor pode esperar um lock do
        // export, e o toque em Cancelar virava "Aurea não está respondendo".
        scope.launch(Dispatchers.IO) { runCatching { engine.cancelExport() } }
    }

    /** Volta ao estado inicial (tela reaberta ou fechada). */
    fun reset() {
        if (busy) return
        state = ExportUiState()
        hyperOutput = null
        hyperSteps = IntArray(0)
    }

    fun shareIntent(): Intent? {
        val uri = state.outputUri ?: return null
        return Intent(Intent.ACTION_SEND).apply {
            type = state.format.mime
            putExtra(Intent.EXTRA_STREAM, uri)
            addFlags(Intent.FLAG_GRANT_READ_URI_PERMISSION)
        }.let {
            val title = if (state.format == ExportFormat.Video) text(R.string.app_share_video) else text(R.string.exp2_share_file)
            Intent.createChooser(it, title).addFlags(Intent.FLAG_ACTIVITY_NEW_TASK)
        }
    }

    fun viewIntent(): Intent? {
        val uri = state.outputUri ?: return null
        return Intent(Intent.ACTION_VIEW).apply {
            setDataAndType(uri, state.format.mime)
            addFlags(Intent.FLAG_GRANT_READ_URI_PERMISSION or Intent.FLAG_ACTIVITY_NEW_TASK)
        }
    }

    /** Publica o arquivo pronto. true = o temporário NÃO pode ser apagado (é a única cópia que existe). */
    private suspend fun publish(file: File, format: ExportFormat): Boolean {
        state = state.copy(phase = ExportPhase.Publishing)
        // 0.5.3 (P0-12): a cópia cabe no armazenamento compartilhado? Sem espaço ela
        // morria no meio (depois de encher o aparelho) e a reserva também; o vídeo
        // vai direto para a pasta privada do app, sem cópia (o mesmo resultado de
        // "ficou na pasta do app" de sempre).
        val room = withContext(Dispatchers.IO) { GalleryPublish.sharedRoom(app) }
        val fits = GalleryPublish.copyFits(file.length(), room)
        if (!fits) android.util.Log.w("AureaExport", "Shared storage has $room bytes for a ${file.length()}-byte export; keeping it privately")
        // Complete or roll back the MediaStore transaction even if the view model is cleared.
        val result = if (!fits) Result.failure(java.io.IOException("no room for the gallery copy"))
        else withContext(NonCancellable + Dispatchers.IO) {
            runCatching { if (format == ExportFormat.Video) copyToGallery(file) else copyImageOut(file, format) }
        }
        // Omega adicionar (área 08, P0-11): a galeria recusou — guarda uma cópia na
        // pasta do app antes de apagar o temporário (o resultado continua abrível).
        fallbackCopy = if (result.isFailure && fits) withContext(NonCancellable + Dispatchers.IO) { keepInAppFolder(file, format) } else null
        // 0.5.3 (P0-2): o temporário só sai com uma cópia confirmada. Galeria E
        // reserva falharam (as duas escrevem no armazenamento compartilhado: disco
        // cheio derruba as duas): antes o vídeo renderizado era apagado aqui. Agora
        // ele é movido para a pasta privada do app (rename, sem copiar) e o
        // resultado é o mesmo "ficou na pasta do app" da reserva.
        var tempKept = false
        withContext(NonCancellable + Dispatchers.IO) {
            when (GalleryPublish.tempFate(galleryOk = result.isSuccess, fallbackOk = fallbackCopy != null)) {
                GalleryPublish.TempFate.Delete -> file.delete()
                GalleryPublish.TempFate.Rescue -> {
                    fallbackCopy = rescueTemp(file)
                    tempKept = fallbackCopy == null
                    android.util.Log.w("AureaExport", "Gallery and app-folder copies failed; rendered file " +
                        if (tempKept) "left in the export cache" else "moved to private storage")
                }
            }
        }
        result.fold(
            onSuccess = { (uri, label) ->
                val video = format == ExportFormat.Video
                val reduced = if (video) exportedReducedSide else 0
                val notes = buildList {
                    if (reduced > 0) add(text(R.string.export_done_reduced, reduced))
                    if (video && exportedFpsCap > 0) add(text(R.string.export_done_fps, exportedFpsCap))
                    if (video && exportedBlurCap == 1) add(text(R.string.export_done_blur_off))
                    else if (video && exportedBlurCap > 1) add(text(R.string.export_done_blur_less))
                    if (video) addAll(qualityNotes(exportedQualityFlags))
                }
                val pronto = state.copy(phase = ExportPhase.Done, outputUri = uri,
                    message = (listOf(label) + notes).joinToString("\n"))
                state = pronto
            },
            onFailure = {
                android.util.Log.e("AureaExport", "Gallery publish failed", it)
                com.aurea.aurea.diagnostics.ProblemReport.noteExport(app,
                    "Android ${Build.VERSION.SDK_INT}: galeria falhou formato=$format ${it.javaClass.simpleName}: ${it.message}")
                // Omega adicionar (área 08, P0-11): o arquivo fica na pasta do app
                // (compartilhável); o "Salvar" do resultado tenta a galeria de novo.
                val kept = fallbackCopy
                state = if (kept != null) state.copy(phase = ExportPhase.Done, outputUri = kept.second,
                        message = text(R.string.app_saved_to_path, kept.first.absolutePath), savedToGallery = false)
                    else state.copy(phase = ExportPhase.Failed, message = text(R.string.app_export_gallery_failed))
            },
        )
        return tempKept
    }

    /**
     * 0.5.3 (P0-2): o temporário vai para `filesDir/exports` (a pasta do export em
     * `cacheDir` é apagada na abertura do app) e fica compartilhável pelo mesmo
     * FileProvider (res/xml/export_paths.xml). null = não deu para mover.
     */
    private fun rescueTemp(file: File): Pair<File, Uri>? {
        val moved = GalleryPublish.rescue(file, File(app.filesDir, RESCUED_DIR)) ?: return null
        val uri = runCatching { FileProvider.getUriForFile(app, "${app.packageName}.exports", moved) }
            .getOrElse { Uri.fromFile(moved) }
        return moved to uri
    }

    // --- Omega adicionar (área 08, P0-11): "Salvar" e "Salvar em…" do resultado ---
    /** A cópia na pasta do app quando a galeria recusou (arquivo, uri compartilhável). */
    private var fallbackCopy: Pair<File, Uri>? = null

    /** Copia o arquivo pronto para o documento escolhido ("Salvar em…"). true = gravou. */
    suspend fun saveCopy(target: Uri): Boolean = withContext(Dispatchers.IO) {
        val source = state.outputUri ?: return@withContext false
        runCatching {
            val resolver = app.contentResolver
            checkNotNull(resolver.openInputStream(source)) { "export output unavailable" }.use { input ->
                checkNotNull(resolver.openOutputStream(target, "wt")) { "target unavailable" }.use { out -> input.copyTo(out, 1 shl 20) }
            }
        }.isSuccess
    }

    /** A galeria tinha recusado: tenta publicar de novo a cópia da pasta do app. */
    fun retryGallery() {
        val kept = fallbackCopy ?: return
        if (busy || state.phase != ExportPhase.Done || state.savedToGallery) return
        val format = state.format
        scope.launch {
            state = state.copy(phase = ExportPhase.Publishing)
            val result = withContext(NonCancellable + Dispatchers.IO) {
                runCatching { if (format == ExportFormat.Video) copyToGallery(kept.first) else copyImageOut(kept.first, format) }
            }
            // 0.5.2: a galeria aceitou — a cópia da pasta do app era só a reserva
            // e ficava para sempre. Sai, a não ser que o "salvo" seja ela mesma
            // (Android 8–9 sem permissão grava na mesma pasta do app).
            result.getOrNull()?.let { (uri, _) ->
                if (uri.authority != "${app.packageName}.exports") withContext(NonCancellable + Dispatchers.IO) {
                    runCatching { kept.first.delete() }
                }
            }
            state = result.fold(
                onSuccess = { (uri, label) ->
                    fallbackCopy = null
                    state.copy(phase = ExportPhase.Done, outputUri = uri, message = label, savedToGallery = true)
                },
                onFailure = { state.copy(phase = ExportPhase.Done) },
            )
        }
    }

    /** Nome sugerido para o "Salvar em…" (o do arquivo publicado). */
    fun suggestedName(): String = state.outputLabel.ifBlank { "Aurea" } + "." + state.format.extension

    /** Omega adicionar: a cópia na pasta do app (Filmes/Imagens/Download › Aurea do app), compartilhável. */
    private fun keepInAppFolder(file: File, format: ExportFormat): Pair<File, Uri>? = runCatching {
        val folder = when (format) {
            ExportFormat.Video -> Environment.DIRECTORY_MOVIES
            ExportFormat.Sequence -> Environment.DIRECTORY_DOWNLOADS
            else -> Environment.DIRECTORY_PICTURES
        }
        val dir = File(app.getExternalFilesDir(folder), "Aurea").apply { mkdirs() }
        val dst = File(dir, file.name)
        file.copyTo(dst, overwrite = true)
        dst to FileProvider.getUriForFile(app, "${app.packageName}.exports", dst)
    }.getOrNull()

    /** Copia para Filmes/Aurea. Devolve a Uri e o texto de onde ficou. */
    private fun copyToGallery(file: File): Pair<Uri, String> {
        check(file.isFile && file.length() > 0L) { "Export produced no file" }
        if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.Q) {
            val uri = insertIntoMediaStore(file, ExportFormat.Video,
                MediaStore.Video.Media.getContentUri(MediaStore.VOLUME_EXTERNAL_PRIMARY))
            return uri to text(R.string.app_saved_to_gallery)
        }
        return copyLegacy(file, ExportFormat.Video, Environment.DIRECTORY_MOVIES, R.string.app_saved_to_gallery)
    }

    /**
     * Android 10+: item PENDENTE (com as datas de agora, GalleryPublish), cópia,
     * publicado. Qualquer falha desfaz o item — nunca fica um pendente órfão
     * que a galeria esconde.
     */
    private fun insertIntoMediaStore(file: File, format: ExportFormat, collection: Uri): Uri {
        val resolver = app.contentResolver
        val now = System.currentTimeMillis()
        val values = ContentValues().apply {
            GalleryPublish.pendingColumns(file.name, format.mime, GalleryPublish.relativeFolder(format), now,
                dateTaken = format != ExportFormat.Sequence).forEach { (k, v) ->
                when (v) { is Int -> put(k, v); is Long -> put(k, v); else -> put(k, v.toString()) }
            }
        }
        val uri = resolver.insert(collection, values) ?: error("MediaStore refused the insert")
        try {
            // 0.5.3 (P2): cópia pelo kernel no Android 10+ (GalleryPublish.copyFile).
            checkNotNull(resolver.openOutputStream(uri)) { "MediaStore output unavailable" }
                .use { out -> GalleryPublish.copyFile(file, out) }
            val publish = ContentValues().apply {
                GalleryPublish.publishColumns(System.currentTimeMillis()).forEach { (k, v) ->
                    when (v) { is Int -> put(k, v); is Long -> put(k, v); else -> put(k, v.toString()) }
                }
            }
            check(resolver.update(uri, publish, null, null) > 0) { "MediaStore did not publish the item" }
        } catch (e: Exception) {
            runCatching { resolver.delete(uri, null, null) }
            throw e
        }
        return uri
    }

    /**
     * Android 8–9: com WRITE_EXTERNAL_STORAGE, a pasta PÚBLICA + MediaScanner
     * (a galeria vê); sem ela, a pasta do app, também passada ao scanner.
     */
    private fun copyLegacy(file: File, format: ExportFormat, publicDir: String, @StringRes savedPublic: Int): Pair<Uri, String> {
        if (GalleryPublish.canWritePublic(app)) {
            val ok = runCatching {
                @Suppress("DEPRECATION")
                val dir = File(Environment.getExternalStoragePublicDirectory(publicDir), "Aurea").apply { mkdirs() }
                val dst = File(dir, file.name)
                file.copyTo(dst, overwrite = true)
                val shared = GalleryPublish.scan(app, dst, format.mime)
                    ?: FileProvider.getUriForFile(app, "${app.packageName}.exports", dst)
                shared to text(savedPublic)
            }.onFailure { android.util.Log.w("AureaExport", "Public folder copy failed; keeping the app folder", it) }
            ok.getOrNull()?.let { return it }
        }
        val dir = File(app.getExternalFilesDir(publicDir), "Aurea").apply { mkdirs() }
        val dst = File(dir, file.name)
        // O "Salvar" de novo da cópia que JÁ está aqui: copyTo(overwrite) apagaria
        // o destino — a própria origem — antes de ler.
        if (dst.canonicalPath != file.canonicalPath) file.copyTo(dst, overwrite = true)
        runCatching { GalleryPublish.scan(app, dst, format.mime, 3_000) }
        return FileProvider.getUriForFile(app, "${app.packageName}.exports", dst) to text(R.string.app_saved_to_path, dst.absolutePath)
    }

    /**
     * PNG e GIF em Imagens/Aurea (aparecem na galeria); a sequência .zip em
     * Downloads/Aurea (o app Arquivos abre e descompacta).
     */
    private fun copyImageOut(file: File, format: ExportFormat): Pair<Uri, String> {
        check(file.isFile && file.length() > 0L) { "Export produced no file" }
        val zip = format == ExportFormat.Sequence
        if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.Q) {
            val collection = if (zip) MediaStore.Downloads.getContentUri(MediaStore.VOLUME_EXTERNAL_PRIMARY)
                else MediaStore.Images.Media.getContentUri(MediaStore.VOLUME_EXTERNAL_PRIMARY)
            val uri = insertIntoMediaStore(file, format, collection)
            return uri to text(if (zip) R.string.exp2_saved_downloads else R.string.exp2_saved_pictures)
        }
        return copyLegacy(file, format, if (zip) Environment.DIRECTORY_DOWNLOADS else Environment.DIRECTORY_PICTURES,
            if (zip) R.string.exp2_saved_downloads else R.string.exp2_saved_pictures)
    }

    /**
     * O que o motor avisou sobre ESTE export. Nenhum dos dois muda o vídeo:
     * resolução, fps e qualidade continuam os pedidos — muda só o tempo.
     */
    /**
     * Texto do motivo da falha (aurea::ExportFailure, ExportRules.hpp) no idioma
     * do app; null = sem motivo (cai na frase do motor). Encaixa em
     * app_export_failed.
     */
    /**
     * Relatório #2: o motor diz QUAL vídeo travou ("media=…;layer=…;at=…",
     * OfflineFrameRenderer.cpp). Com o nome, a frase não manda conferir se o vídeo
     * ainda está no aparelho (ele está). Par do iOS: AureaModel.namedMediaFailure.
     */
    private fun namedMedia(failure: Int, message: String?): String? {
        if (failure != ExportProgress.FAILURE_MEDIA || message == null || !message.startsWith("media=")) return null
        val parts = message.split(';').associate { p -> p.substringBefore('=') to p.substringAfter('=', "") }
        val media = parts["media"].orEmpty().ifBlank { return null }
        return text(R.string.expfail_media_named, media, parts["layer"].orEmpty(), parts["at"].orEmpty())
    }

    private fun failureReason(failure: Int): String? = when (failure) {
        ExportProgress.FAILURE_ENCODER -> text(R.string.expfail_encoder)
        ExportProgress.FAILURE_ENCODER_STALLED -> text(R.string.expfail_encoder_stalled)
        ExportProgress.FAILURE_RENDER -> text(R.string.expfail_render)
        ExportProgress.FAILURE_GPU_MEMORY -> text(R.string.expfail_memory)
        ExportProgress.FAILURE_MEDIA -> text(R.string.expfail_media)
        ExportProgress.FAILURE_FILE -> text(R.string.expfail_file)
        ExportProgress.FAILURE_STORAGE -> text(R.string.msg_sem_espaco_no_aparelho_libere_espaco).trimEnd('.', ' ')
        ExportProgress.FAILURE_UNSUPPORTED -> text(R.string.expfail_unsupported)
        ExportProgress.FAILURE_RENDER_HUNG -> text(R.string.expfail_render_hung)
        else -> null
    }

    /**
     * Anexa o código de suporte após uma nova tentativa. O nível identifica a
     * tentativa efetiva, cujas opções dependem da falha e do pedido original.
     * Formato E<motivo>-<código Errc>-<degrau>. O mesmo no iOS
     * (AureaModel.exportAfterLadder). Cancelado e sem espaço ficam como estão.
     */
    private fun afterLadder(message: String, attempt: Int, failure: Int, code: Int): String =
        if (attempt <= 0 || code == 0 || code == CANCELLED || code == STORAGE_FULL) message
        else message.trimEnd() + " " + text(R.string.expfail_after_ladder, failure, code, attempt)

    /** 0.3.2: o que o motor teve de reduzir (antes só ia para o log). */
    private fun qualityNotes(flags: Int): List<String> = buildList {
        if (flags and ExportProgress.FLAG_RESOLUTION_CAPPED != 0) add(text(R.string.export_note_resolution_capped))
        if (flags and ExportProgress.FLAG_BLUR_REDUCED != 0) add(text(R.string.export_note_blur_reduced))
        if (flags and ExportProgress.FLAG_ENVIRONMENT_FALLBACK != 0) add(text(R.string.export_note_environment_fallback))
        if (flags and ExportProgress.FLAG_MODEL_FALLBACK != 0) add(text(R.string.export_note_model_fallback))
        if (flags and ExportProgress.FLAG_ELEMENTS_OMITTED != 0) add(text(R.string.export_note_elements_omitted))
        if (flags and ExportProgress.FLAG_AUDIO_OMITTED != 0) add(text(R.string.export_note_audio_omitted))
    }

    private fun noticeFor(p: ExportProgress, options: ExportOptions): String {
        val lines = ArrayList<String>(4)
        if (p.flags and (1 shl 20) != 0) lines += text(R.string.motion_export_waiting_decode)
        if (lighterAfterClose) lines += text(R.string.export_after_system_close)
        // 0.3.6: o Android tirou o export do primeiro plano (limite de tempo, onTimeout).
        if (ExportForegroundService.timedOut) lines += text(R.string.export036_timeout_notice)
        if (p.resumed && resumedFromPercent >= 0) lines += text(R.string.export_resumed_from, resumedFromPercent)
        when ((p.flags ushr 8) and 15) {
            4 -> lines += text(R.string.export_v2_finalizing)
            5 -> lines += text(R.string.export_v2_validating)
        }
        if (p.safeMode && !p.softwareEncoder) {
            lines += text(R.string.export_retry_compatible)
        }
        if (p.softwareEncoder) {
            val codec = if (options.hevc) "HEVC" else "H.264"
            lines += text(R.string.app_export_software_encoder, codec)
        }
        if (p.thermalReduced) {
            lines += text(R.string.app_export_thermal)
        }
        if (p.frameFallback) {
            lines += text(R.string.app_export_frame_fallback)
        }
        lines += qualityNotes(p.flags)
        return lines.joinToString("\n")
    }

    /**
     * Consulta as capacidades publicadas sem abrir uma instância de codec.
     * A abertura e o fechamento nativos ficam no gate com prazo do motor.
     * VBR quando o primeiro candidato anuncia VBR; senão CBR. Nunca CQ: qualidade
     * constante ignora a taxa e um minuto vira 1 GB. 1 = VBR, 0 = CBR.
     */
    private fun rateModeFor(hevc: Boolean): Int = runCatching {
        val mime = if (hevc) MediaFormat.MIMETYPE_VIDEO_HEVC else MediaFormat.MIMETYPE_VIDEO_AVC
        val encoders = MediaCodecList(MediaCodecList.ALL_CODECS).codecInfos.filter {
            it.isEncoder && it.supportedTypes.any { type -> type.equals(mime, ignoreCase = true) }
        }
        // O motor prefere o encoder de hardware: a taxa tem de ser a que ele anuncia.
        val info = encoders.firstOrNull { Build.VERSION.SDK_INT >= 29 && it.isHardwareAccelerated } ?: encoders.firstOrNull()
        val enc = info?.getCapabilitiesForType(mime)?.encoderCapabilities
        when {
            enc?.isBitrateModeSupported(MediaCodecInfo.EncoderCapabilities.BITRATE_MODE_VBR) == true -> 1
            enc?.isBitrateModeSupported(MediaCodecInfo.EncoderCapabilities.BITRATE_MODE_CBR) == true -> 0
            else -> 1
        }
    }.getOrDefault(1)

    private fun startError(code: Int, options: ExportOptions): String = when (code) {
        OUT_OF_RANGE -> text(R.string.export_project_limit)
        NOT_SUPPORTED -> text(when {
            plannedSeconds > com.aurea.aurea.editor.EXPORT_MAX_SECONDS -> R.string.exp_too_long_3h
            options.format == ExportFormat.Gif || options.format == ExportFormat.Webp || options.format == ExportFormat.Sequence -> R.string.exp2_too_long
            options.format == ExportFormat.Frame -> R.string.app_export_unsupported_res
            options.hevc -> R.string.app_export_no_hevc
            else -> R.string.app_export_unsupported_res
        })
        INVALID_STATE -> text(R.string.app_export_busy)
        // Errc::Busy: a exportação anterior não soltou o aparelho nem depois da espera.
        ENGINE_BUSY -> text(R.string.expfail_render_hung)
        STORAGE_FULL -> text(R.string.msg_sem_espaco_no_aparelho_libere_espaco)
        // Qualquer Errc com texto próprio (mídia ausente=18, decode=14, mídia
        // danificada=29, projeto danificado=30, GPU=19/20, sem encoder=31,
        // codec travado=33...) diz o que fazer. O mesmo mapa do iOS
        // (AureaEngineText.errcKey): só sobra "erro N" para código sem frase.
        else ->
            if (humanErrorResource(code) != R.string.msg_erro_inesperado_codigo) EngineText.sentence(app, null, code)
            else text(R.string.app_export_start_failed, code)
    }

    /** Texto do catálogo no idioma do app (o `Application` sozinho resolveria no do sistema). */
    private fun text(@StringRes id: Int, vararg args: Any): String = AppText.get(app, id, *args)

    private fun diagnosticSessionToken(raw: String): String =
        runCatching { JSONObject(raw).optString("sessionToken") }.getOrDefault("")

    private companion object {
        // aurea::Errc (Result.hpp).
        const val OUT_OF_RANGE = 2
        const val INVALID_STATE = 5
        const val NOT_SUPPORTED = 6
        const val OUT_OF_MEMORY = 8
        const val ENCODE_FAILED = 15
        const val CANCELLED = 25
        /** Último codificador escolhível (ExportOptions.encoder): o degrau 2, software. */
        const val ENCODER_SOFTWARE = 2
        const val STORAGE_FULL = 28
        /**
         * runEngineJob: o motor guardou um checkpoint desta tentativa
         * (ExportProgress.resumable) — repetir o MESMO degrau, que continua de lá.
         * Fora da faixa dos degraus e do bit de espera (kExportAttemptWait).
         */
        const val RETRY_SAME_ATTEMPT = 1 shl 20
        /** Espera antes de refazer quando o motor ainda estava ocupado (kExportAttemptWait). */
        const val BUSY_WAIT_MS = 1500L
        /** Errc::Busy. */
        const val ENGINE_BUSY = 32
        /** awaitStart: de quanto em quanto a partida é vigiada. */
        const val START_POLL_MS = 500L
        /** 0.5.3 (P0-2): pasta privada (em filesDir) do vídeo que nem a galeria nem a reserva aceitaram. */
        const val RESCUED_DIR = "exports"
        /** 0.5.3 (P2-1): a memória da escada de encoders (em noBackupFilesDir). */
        const val RUNG_MEMORY_FILE = "export-rungs.txt"
        /** AAC do export (kExportAudioKbps no motor). */
        const val AUDIO_BPS = 256_000.0
    }
}
