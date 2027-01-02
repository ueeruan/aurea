package com.aurea.aurea.state

import com.aurea.aurea.effects.localizeEffectParams
import android.app.Application
import com.aurea.aurea.ui.i18n.AppText
import com.aurea.aurea.ui.i18n.EngineText
import com.aurea.aurea.R
import androidx.annotation.StringRes
import android.content.Intent
import android.content.pm.ApplicationInfo
import android.graphics.Bitmap
import android.graphics.BitmapFactory
import android.hardware.display.DisplayManager
import android.net.Uri
import android.os.Handler
import android.os.Looper
import android.provider.OpenableColumns
import android.media.MediaMetadataRetriever
import androidx.compose.runtime.snapshotFlow
import kotlinx.coroutines.flow.first
import kotlinx.coroutines.withTimeoutOrNull
import android.util.Log
import android.view.Display
import android.view.Surface
import androidx.compose.runtime.derivedStateOf
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableFloatStateOf
import androidx.compose.runtime.mutableIntStateOf
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.setValue
import androidx.compose.ui.graphics.ImageBitmap
import androidx.compose.ui.graphics.asImageBitmap
import androidx.lifecycle.AndroidViewModel
import androidx.lifecycle.viewModelScope
import com.aurea.aurea.diagnostics.ExitDiagnostics
import com.aurea.aurea.diagnostics.ExitDiagnostics.Phase
import com.aurea.aurea.diagnostics.ProblemReport
import com.aurea.aurea.diagnostics.ProjectGuard
import com.aurea.aurea.effects.EffectPreviewStore
import com.aurea.aurea.effects.EffectPrefs
import com.aurea.aurea.editor.BONE_FLOATS
import com.aurea.aurea.editor.BONE_GIZMO_FLOATS
import com.aurea.aurea.editor.timeline.KeyRef
import com.aurea.aurea.editor.timeline.KeySelection
import com.aurea.aurea.engine.AureaEngine
import com.aurea.aurea.engine.CommandBatch
import com.aurea.aurea.engine.EffectCatalogEntry
import com.aurea.aurea.engine.EffectParam
import com.aurea.aurea.engine.EngineStatus
import com.aurea.aurea.engine.ExpressionDiag
import com.aurea.aurea.engine.ExpressionInfo
import com.aurea.aurea.engine.ExpressionLook
import com.aurea.aurea.engine.ExpressionRow
import com.aurea.aurea.engine.KeyframeRow
import com.aurea.aurea.engine.LayerDetail
import com.aurea.aurea.engine.LayerEffect
import com.aurea.aurea.engine.LayerRow
import com.aurea.aurea.engine.ParamType
import com.aurea.aurea.engine.PerfStats
import com.aurea.aurea.engine.PodLayout
import com.aurea.aurea.engine.PreviewBufferRange
import com.aurea.aurea.engine.PreRenderProgress
import com.aurea.aurea.engine.PreExportStatus
import com.aurea.aurea.engine.PreRenderFit
import com.aurea.aurea.engine.PreRenderRange
import com.aurea.aurea.engine.TrackKey
import com.aurea.aurea.engine.TrackProperty
import com.aurea.aurea.engine.directBuffer
import com.aurea.aurea.ui.theme.LayerType
import kotlinx.coroutines.CoroutineScope
import kotlinx.coroutines.CancellationException
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.ensureActive
import kotlinx.coroutines.launch
import kotlinx.coroutines.withContext
import org.json.JSONObject
import java.io.File
import java.io.FileOutputStream
import java.nio.ByteBuffer
import java.util.concurrent.Executors
import java.util.concurrent.atomic.AtomicBoolean
import kotlin.math.max
import kotlin.math.min
import kotlin.math.roundToInt

/** Destino da tela. É estado, não pilha: o Aurea edita UM projeto por vez. */
enum class Screen { Home, Editor, Hyper }

/** Um projeto na Home (lido do sidecar `.meta.json`, sem abrir o projeto). */
data class ProjectEntry(
    val path: String,
    val title: String,
    val modifiedMs: Long,
    val width: Int,
    val height: Int,
    val fps: Float,
    val durationFrames: Int,
    val thumbnailPath: String?,
    // Omega home: tamanho do arquivo `.aurea` em bytes (ficha da linha da Home).
    val sizeBytes: Long = 0L,
    /** 1.2.0 (F12): organização da biblioteca (sidecar e pacote `.aureaproj`). */
    val pinned: Boolean = false,
    val favorite: Boolean = false,
    val tags: List<String> = emptyList(),
)

/** Estado da composição aberta (espelho do status do motor). */
data class ProjectState(
    val title: String = "",
    val path: String? = null,
    val width: Int = 0,
    val height: Int = 0,
    val fps: Float = 30f,
    val durationFrames: Int = 0,
    val dirty: Boolean = false,
    val canUndo: Boolean = false,
    val canRedo: Boolean = false,
)

/** Ajustes da composição atual (fonte: motor). Fundo em RGBA sRGB (o valor exibido). */
data class CompositionSettings(
    val id: Long,
    val width: Int,
    val height: Int,
    val fps: Double,
    val durationFrames: Int,
    val background: List<Float>,
    /** Teto do aparelho (lado maior × lado menor); 0 = desconhecido. */
    val capLong: Int = 0,
    val capShort: Int = 0,
) {
    /** Cabe no teto com que o motor recusa CompositionSetSize. */
    fun fits(w: Int, h: Int): Boolean =
        capLong <= 0 || (max(w, h) <= capLong && min(w, h) <= capShort)
}

data class PreviewState(
    val width: Int = 0,
    val height: Int = 0,
    val scaleLabel: String = "AUTO",
    val fps: Float = 0f,
    /** Packed render-cache status from the shared engine; no independent UI buffering policy. */
    val bufferStatus: Int = 0,
) {
    val buffering: Boolean get() = bufferStatus and Int.MIN_VALUE != 0
    val bufferLimited: Boolean get() = bufferStatus and (1 shl 30) != 0
    val bufferedFrames: Int get() = bufferStatus and 0xff
    val bufferTarget: Int get() = (bufferStatus ushr 8) and 0xff
}

/**
 * O dono do motor do lado da UI — a ÚNICA fonte de estado das telas.
 *
 * REGRA: a verdade é o motor C++. Este store não guarda cópia editável de
 * nada do projeto: ele LÊ (camadas, detalhe da camada, keyframes, efeitos,
 * parâmetros) quando o motor avisa que o modelo mudou (`modelRevision`) ou o
 * playhead andou, e ESCREVE só por comandos. Uma tela nunca mostra "escala
 * 120" enquanto o motor tem 115.
 *
 * A exceção é estado de APRESENTAÇÃO que o motor não conhece: tela atual,
 * painel aberto, efeito expandido, zoom/rolagem da timeline (esses ficam nas
 * próprias telas).
 *
 * Ordem das camadas: [layers] vem da FRENTE para o FUNDO (`zIndex` 0 = frente),
 * que é a ordem da timeline.
 */

/** `aurea::Errc::UnsupportedFormat` (core/Result.hpp). */
private const val ERRC_UNSUPPORTED_FORMAT = 17L
/** Errc::BudgetExceeded: o espaço de imagens/modelos do projeto acabou (Engine::import_image). */
private const val ERRC_BUDGET_EXCEEDED = 9L
/** Linhas de parâmetro lidas por efeito (o iOS dobra o buffer quando enche; aqui cabe o maior efeito). */
private const val MAX_EFFECT_PARAM_ROWS = 1024
/** UI v2: duração da camada nova, medida no Alight Motion 5.0.273 (texto, forma e nulo = 2 s). Par: AureaModel.swift. */
private const val NEW_LAYER_SECONDS_V2 = 2f
private const val MAX_LAYER_NAME_BUFFER = 8 * 1024 * 1024
/** Quadros que o leitor de sequência do motor abre (media/ImageSequence.hpp). */
private val SEQUENCE_FRAME_EXTENSIONS = setOf("png", "exr", "tga", "jpg", "jpeg", "bmp")
/** `aurea::Errc::IoError` / `StorageFull` (TEMP_STORAGE_FULL). */
private const val ERRC_IO = 10
private const val ERRC_STORAGE_FULL = 28

private const val TAG = "AureaStore"
/** Chave de um estúdio pronto no lugar do HDRI do objeto (motor: scene3d::studio_environment_key). */
internal const val OBJECT_STUDIO_KEY = 0x5354554400000000L

/** O Application, para o texto do catálogo fora do Compose (mensagens do motor). */
private lateinit var storeApp: Application

/** Texto do catálogo no idioma do app (AppText respeita a escolha em Ajustes). */
/** Lote M: vetor vazio compartilhado (máscara sem pontos de feather). */
private val NO_FLOATS = FloatArray(0)

/** Linha de fonte do motor (`font_line` do JNI): 8 campos, 7 TABs. */
private const val FONT_LINE_TABS = 7

private fun appText(@StringRes id: Int, vararg args: Any): String =
    if (args.isEmpty()) AppText.get(storeApp, id) else AppText.get(storeApp, id, *args)

/**
 * Mensagem para humanos de um `aurea::Errc` (core/Result.hpp; os números têm
 * static_assert lá). Os códigos padronizados da Fase 8 (§115) — GPU sem
 * memória, decoder, encoder, mídia/projeto corrompido, armazenamento cheio —
 * dizem o que aconteceu e o que fazer; nenhum mostra só "erro 28".
 */
@StringRes
internal fun humanErrorResource(code: Int): Int = when (code) {
    0 -> R.string.msg_concluido
    3 -> R.string.msg_arquivo_nao_encontrado
    6, 24 -> R.string.msg_recurso_nao_suportado_neste_aparelho
    8, 9 -> R.string.msg_memoria_insuficiente_feche_outros_apps_e
    10 -> R.string.msg_erro_ao_ler_ou_gravar_o
    11, 13 -> R.string.msg_o_arquivo_esta_danificado
    12 -> R.string.msg_este_projeto_foi_salvo_por_uma
    14 -> R.string.msg_nao_foi_possivel_decodificar_a_midia
    15 -> R.string.msg_falha_ao_codificar_o_video
    16 -> R.string.msg_codec_de_video_nao_suportado_por
    17 -> R.string.msg_formato_de_arquivo_nao_suportado
    18 -> R.string.msg_a_midia_original_nao_esta_mais
    19 -> R.string.msg_a_gpu_foi_reiniciada_tente_de
    20 -> R.string.msg_memoria_de_video_gpu_insuficiente_baixe
    25 -> R.string.msg_cancelado
    28 -> R.string.msg_sem_espaco_no_aparelho_libere_espaco
    29 -> R.string.msg_o_arquivo_de_midia_esta_danificado
    30 -> R.string.msg_o_projeto_esta_danificado_e_nao
    31 -> R.string.msg_este_aparelho_nao_tem_codificador_para
    // CodecHung: o codec do aparelho travou (antes saía como 9 = "memória").
    33 -> R.string.msg_codec_do_aparelho_travou
    else -> R.string.msg_erro_inesperado_codigo
}

fun humanError(code: Int): String {
    val resource = humanErrorResource(code)
    return if (resource == R.string.msg_erro_inesperado_codigo) appText(resource, code) else appText(resource)
}

/** Grava texto atomicamente: temporário → sync → rename (o sidecar nunca fica pela metade). */
internal fun writeTextAtomic(target: File, text: String) {
    val tmp = File(target.path + ".tmp")
    try {
        FileOutputStream(tmp).use { out ->
            out.write(text.toByteArray(Charsets.UTF_8))
            out.fd.sync()
        }
        // Files.move atômico (API 26+): substitui o existente numa operação só.
        java.nio.file.Files.move(
            tmp.toPath(), target.toPath(),
            java.nio.file.StandardCopyOption.ATOMIC_MOVE, java.nio.file.StandardCopyOption.REPLACE_EXISTING,
        )
    } finally {
        tmp.delete()
    }
}
/** Floats do cabeçalho de cada máscara em Engine::query_masks (kMaskHeaderFloats). */
private const val MASK_HEADER = 12

/** shapeType da camada vetorial no motor (`kShapeVector`, vector/VectorData.hpp). */
const val VECTOR_SHAPE_TYPE = 11

class EditorStore(app: Application) : AndroidViewModel(app) {
    init { storeApp = app }

    /**
     * Caminhos em quarentena, para o `readMeta` (roda em IO, e a primeira vez
     * ainda durante o construtor — por isso declarado ANTES do init que lista
     * os projetos). O estado da UI é [quarantined].
     */
    @Volatile private var quarantinedPaths: Set<String> = emptySet()

    private val engine = AureaEngine.create(app)

    fun effectCategories(request: String): String = engine.effectCategories(request)

    /**
     * Legendas automáticas (transcrição + camadas); ver `CaptionsState`.
     * Criadas no primeiro uso (8I): a abertura não lê o cofre da chave.
     */
    val captions by lazy { com.aurea.aurea.captions.CaptionsState(app, engine, viewModelScope) { captionsStale = true; refreshNow() } }
    /** 1.1.5 Terreno 3D da camada escolhida (TerrainState.kt; motor: scene3d/Terrain.hpp). */
    val terrain by lazy {
        TerrainState(app, engine, viewModelScope, { primary }, { id -> select(id) }, { refreshNow() }, { message -> showToast(message) })
    }
    /**
     * 1.0.8 Edição automática (folha + transcrição; as regras e a montagem são do
     * motor, Engine::auto_edit). Ao concluir, abre a montagem no modo Edição.
     */
    val autoEdit by lazy {
        com.aurea.aurea.autoedit.AutoEditState(app, engine, viewModelScope,
            whisperQuality = { captions.quality },
            onDone = { id, message ->
                if (playing) pause()
                if (id != 0L && openPrecomp(id)) {
                    setUiMode(UI_MODE_EDIT, announce = false)
                    seek(0)
                } else {
                    refreshNow()
                    if (id != 0L) select(id, openOptions = false)
                }
                showToast(message)
            })
    }
    /**
     * 1.2.0 Biblioteca de edits: o edit de letra sobre a música (a letra vem do
     * Whisper do aparelho; a montagem é do motor, Engine::lyric_edit).
     */
    val lyricEdits by lazy {
        com.aurea.aurea.autoedit.LyricEditState(app, engine, viewModelScope,
            whisperQuality = { captions.quality },
            onDone = { id, message ->
                if (playing) pause()
                refreshNow()
                if (id != 0L) select(id, openOptions = false)
                showToast(message)
            })
    }
    /** 01/2027: a biblioteca de modelos do editor (editor/Mockups.kt; regras em EngineMockups.cpp). */
    internal val mockups by lazy { com.aurea.aurea.editor.MockupState(app, this) { engine.mockup(it) } }
    internal val areaDeepLight by lazy {
        com.aurea.aurea.editor.AreaDeepLightState(app, engine, viewModelScope) { target ->
            screen == Screen.Editor && projectGeneration == target.project && composition?.id == target.composition
        }
    }

    /** 1.1.6 Cena 3D (IA): relevo + sujeito + câmera + luz volumétrica em um toque. */
    internal val depthScene by lazy {
        com.aurea.aurea.editor.DepthSceneState(app, engine, viewModelScope) { target ->
            screen == Screen.Editor && projectGeneration == target.project && composition?.id == target.composition &&
                layers.any { it.id == target.layer && (it.kind == 1 || it.kind == 2) && !it.locked }
        }
    }

    /** AureaEnchance Image 1.0 (editor/ImageEnhance.kt): a foto da camada, 2x ou 4x. */
    internal val imageEnhance by lazy {
        com.aurea.aurea.editor.ImageEnhanceState(engine, viewModelScope) { target ->
            screen == Screen.Editor && projectGeneration == target.project && composition?.id == target.composition &&
                layers.any { it.id == target.layer && it.kind == 2 && !it.locked }
        }
    }

    internal fun openImageEnhance(layer: Long) {
        val comp = composition ?: return
        if (!engineReady || projectOperationBusy) return
        val row = layers.firstOrNull { it.id == layer }
        if (row == null || row.kind != 2 || row.locked || !engine.imageEnhanceAvailable()) {
            showToast(appText(R.string.image_enhance_error))
            return
        }
        if (playing) pause()
        imageEnhance.open(com.aurea.aurea.editor.ImageEnhanceTarget(layer, projectGeneration, comp.id))
    }

    internal fun imageEnhanceApplied() {
        refreshNow()
        refreshDetail()
        showToast(appText(R.string.image_enhance_done), ToastAction(appText(R.string.common_undo)) { undo() })
    }

    internal fun openDepthScene(layer: Long) {
        val comp = composition ?: return
        if (!engineReady || projectOperationBusy) return
        val row = layers.firstOrNull { it.id == layer }
        if (row == null || (row.kind != 1 && row.kind != 2) || row.locked) {
            showToast(appText(R.string.depth_scene_error_source))
            return
        }
        if (playing) pause()
        depthScene.open(com.aurea.aurea.editor.DepthSceneTarget(layer, row.name, row.kind == 1, projectGeneration, comp.id))
    }

    /** A cena pronta: mostra a camada do fundo com o Relevo 3D aberto em Efeitos. */
    internal fun openDepthSceneResult(layer: Long, subject: Long, cameraKept: Boolean): Boolean {
        refreshNow()
        showToast(appText(if (cameraKept) R.string.depth_scene_camera_kept else R.string.depth_scene_done))
        if (layers.none { it.id == layer }) return false
        select(layer, openOptions = false)
        focusExistingEffect(com.aurea.aurea.editor.panels.effectTypeId("aurea.ai.depth_relief"))
        refreshDetail()
        return true
    }

    /** 1.1.1: o Area Deep Light é pago (AureaHyper); travado = a tela de assinatura. */
    val areaDeepLightLocked: Boolean
        get() = com.aurea.aurea.effects.HyperEffectGate.locked(com.aurea.aurea.editor.panels.areaDeepLightEffectType)

    /** O efeito pago pedido sem o acesso (0 = nenhum): o editor mostra o PaywallDialog dele. */
    var hyperEffectPrompt by mutableStateOf(0)

    internal fun openAreaDeepLight(layer: Long? = null) {
        val comp = composition ?: return
        if (!engineReady || projectOperationBusy) return
        // Pago: toda entrada (barra do topo, modo de edição, catálogo) passa por aqui.
        if (areaDeepLightLocked) {
            hyperEffectPrompt = com.aurea.aurea.editor.panels.areaDeepLightEffectType
            return
        }
        val row = layer?.let { id -> layers.firstOrNull { it.id == id } }
        val source = row?.takeIf { it.kind == 1 || it.kind == 2 }
        if (layer != null && (row == null || (source == null && row.kind != 12) || source?.locked == true)) {
            showToast(appText(R.string.deep_light_error_source))
            return
        }
        if (playing) pause()
        areaDeepLight.open(com.aurea.aurea.editor.AreaDeepLightTarget(
            source?.id, source?.name, projectGeneration, comp.id,
        ))
    }

    internal fun openAreaDeepLightResult(
        group: Long, foreground: Long, contentFrame: Long, mode: com.aurea.aurea.editor.AreaDeepLightMode,
    ): Boolean {
        val passes = mode == com.aurea.aurea.editor.AreaDeepLightMode.Passes
        val message = appText(when (mode) {
            com.aurea.aurea.editor.AreaDeepLightMode.Cinematic -> R.string.deep_light_cinematic_done
            com.aurea.aurea.editor.AreaDeepLightMode.Passes -> R.string.deep_light_passes_done
            else -> R.string.deep_light_done
        })
        if (!openPrecomp(group)) {
            refreshNow()
            if (layers.any { it.id == group }) select(group, openOptions = false)
            showToast(message)
            return false
        }
        seek(contentFrame.coerceIn(0, Int.MAX_VALUE.toLong()).toInt())
        showToast(message)
        if (passes || layers.none { it.id == foreground }) return false
        select(foreground)
        focusExistingEffect(com.aurea.aurea.editor.panels.effectTypeId("aurea.color.area_deep_light"))
        return true
    }

    internal fun applyAreaDeepLightMaps(layer: Long): Boolean {
        if (!ready || destroyed || layers.none { it.id == layer && it.kind in 1..2 && !it.locked }) return false
        val type = com.aurea.aurea.editor.panels.areaDeepLightEffectType
        val mode = com.aurea.aurea.editor.AREA_DEEP_LIGHT_MAP_OUTPUT.toFloat()
        val before = omegaEffectIdsOfType(layer, type)
        val existing = before.lastOrNull { id ->
            readEffectParams(layer, id).firstOrNull { it.index == 12 }?.value?.firstOrNull() == mode
        }
        val effect = existing ?: run {
            beginGesture(appText(R.string.deep_light_maps_action))
            try {
                send { addEffect(layer, type) }
                val added = (omegaEffectIdsOfType(layer, type) - before).lastOrNull() ?: return false
                send { setEffectParam(layer, added, 12, mode) }
                added
            } finally {
                endGesture()
            }
        }
        select(layer)
        pendingEffectFocus = EffectFocusRequest(layer, type, before - effect)
        return true
    }
    /** 0.4.6: o painel que o assistente de IA pediu para abrir (o editor consome e zera). */
    var assistantPanel by mutableStateOf<String?>(null)
    /** 0.4.6: o assistente de IA (a conversa sobrevive a fechar e abrir o chat). */
    val assistant by lazy {
        com.aurea.aurea.assistant.AssistantChat(app, engine, viewModelScope,
            onUi = { assistantPanel = it }, onModelChanged = { refreshNow() })
    }
    /**
     * AureaMCP (docs/aureamcp/DESIGN.md): agentes de IA da pessoa controlam o app pelo relay do Worker.
     * 18/11/2026: a conexão vive no escopo do PROCESSO ([McpAgentHub.scope]), não no do
     * ViewModel — com o serviço do agente ligado ela continua com o app fora da tela.
     * Antes de cada chamada o motor acorda ([agentWake]); parado, volta a dormir ([agentTouch]).
     */
    private val mcpLazy = lazy {
        com.aurea.aurea.mcp.AureaMcp(app, com.aurea.aurea.mcp.McpAgentHub.scope,
            engineTools = { engine.assistantTools() },
            engineCall = { name, args ->
                engine.assistantCall(name, args).also { r -> if (name == "install_plugin" || name == "remove_plugin") main.post { agentPluginChanged(name, r) } }
            },
            host = com.aurea.aurea.mcp.McpStoreHost(this, app.cacheDir),
            onUi = { assistantPanel = it }, onModelChanged = { refreshNow() },
            wakeEngine = { agentWake() }, onCallEnded = { agentTouch() })
    }
    val mcp by mcpLazy

    /**
     * "Otimizar vídeos pesados" (0.2.5): modo gravado, fila do proxy de edição
     * e cache (ver `ProxyState`). A decisão e a geração são do motor.
     */
    // 1.0.6: criado já na construção (main), não no primeiro uso. Preguiçoso, ele
    // nascia na thread do motor (`pushModeToEngine` no initialize) DEPOIS de a
    // composição dos Ajustes tirar o snapshot dela, e ler `mode` ali fechava o
    // app ("Reading a state that was created after the snapshot was taken",
    // SettingsTab ProxyGroup, 2219/2222).
    val proxies =
        ProxyState(
            app, engine, viewModelScope,
            onOptimized = { showToast(appText(R.string.proxy_ready)) },
            onFailed = { showToast(appText(R.string.proxy_failed)) },
        )

    /** Export (tela Exportar). O motor renderiza; aqui só acompanha e publica. */
    val exporter = Exporter(app, engine, viewModelScope, releaseUiCaches = { releaseExportUiCaches() },
        projectPath = { project.path }, onSessionEnded = { suspendIfLeftDuringExport() })

    /**
     * 0.3.2: o app foi para o segundo plano com um export rodando. O motor não
     * é suspenso (suspender cancela o export); ele é suspenso quando o export
     * termina, se o app ainda estiver fora. Voltar antes disso só cancela a pendência.
     */
    @Volatile private var suspendAfterExport = false

    private fun suspendIfLeftDuringExport() {
        if (!suspendAfterExport) return
        suspendAfterExport = false
        // O agente continua fora do app: o motor dorme só depois de ficar parado (agentTouch).
        if (com.aurea.aurea.mcp.McpAgentHub.keepEngine) { agentTouch(); return }
        enqueueLifecycle { if (ready) { engine.suspend(); engineSuspended = true } }
    }

    // --- AureaMCP fora do app (18/11/2026) ---------------------------------------------
    /** O motor foi suspenso por nós (segundo plano ou ocioso) e ainda não voltou. */
    @Volatile private var engineSuspended = false
    /** A Activity está fora da tela (onStop sem onStart). */
    @Volatile private var inBackground = !com.aurea.aurea.mcp.McpAgentHub.foreground
    private val agentIdleSuspend = Runnable { agentIdle() }

    /**
     * Antes de cada chamada de um agente: com o app fora da tela e o motor suspenso,
     * acorda o motor (sem superfície: render_frame e export usam a captura offscreen).
     * Espera a fila de ciclo de vida (onde suspend/resume rodam, na ordem).
     */
    suspend fun agentWake() {
        main.removeCallbacks(agentIdleSuspend)
        // Acordado por um push com o app fechado: o motor ainda está iniciando.
        if (!ready) kotlinx.coroutines.withTimeoutOrNull(15_000) { while (!ready && !destroyed) kotlinx.coroutines.delay(50) }
        if (!engineSuspended || destroyed) return
        val done = kotlinx.coroutines.CompletableDeferred<Unit>()
        enqueueLifecycle {
            try { synchronized(lifecycleLock) { if (ready && engineSuspended) { engine.resume(); engineSuspended = false } } }
            finally { done.complete(Unit) }
        }
        if (destroyed) return
        kotlinx.coroutines.withTimeoutOrNull(15_000) { done.await() }
    }

    /** Uma chamada terminou (ou o app saiu com o agente ligado): o motor dorme depois de [AGENT_IDLE_MS] parado. */
    fun agentTouch() {
        main.removeCallbacks(agentIdleSuspend)
        if (!inBackground || destroyed) return
        main.postDelayed(agentIdleSuspend, AGENT_IDLE_MS)
        // O laço de estado (e o autosave dele) para fora da tela: o que o agente editou é
        // gravado aqui, senão morria com o processo.
        if (!agentSavePending) { agentSavePending = true; main.postDelayed(agentSave, AGENT_SAVE_MS) }
    }

    private var agentSavePending = false
    private val agentSave = Runnable {
        agentSavePending = false
        if (inBackground && !destroyed) enqueueLifecycle { agentSaveNow() }
    }

    /** Na thread de ciclo de vida. O motor decide se há o que gravar; a capa sai na próxima saída do app. */
    private fun agentSaveNow() {
        if (!ready || !inBackground || screen != Screen.Editor || project.path == null) return
        val code = engine.saveProjectIfDirty()
        if (code == 0) homeCardStale = true
        else if (code != AureaEngine.SAVE_CLEAN) Log.w(TAG, "gravar a edicao do agente falhou: codigo $code")
    }

    /** O agente instalou ou tirou um plugin: o navegador de efeitos e os painéis releem. */
    private fun agentPluginChanged(tool: String, result: String) {
        if (destroyed) return
        val json = runCatching { org.json.JSONObject(result) }.getOrNull()?.takeIf { it.optBoolean("ok") } ?: return
        afterPluginCatalogChange()
        if (tool != "install_plugin") return
        val id = json.optString("id")
        com.aurea.aurea.effects.PluginRuntime.forget(id)
        val tag = AppText.resources(getApplication<Application>()).configuration.locales[0].toLanguageTag()
        val name = plugins.firstOrNull { it.id == id }?.let { com.aurea.aurea.effects.PluginTexts.pick(it.names, tag) } ?: id
        showToast(appText(R.string.plug_installed, name))
    }

    /** Ocioso fora do app: suspende como o onStop faria (export em curso segura o motor de pé). */
    private fun agentIdle() {
        if (!inBackground || destroyed) return
        if (exporter.busy) { suspendAfterExport = true; return }
        enqueueLifecycle { if (ready && inBackground && !engineSuspended) { agentSaveNow(); engine.suspend(); engineSuspended = true } }
    }

    /**
     * O motor cru, só para o teste de estresse. Ele captura quadro por quadro e
     * exporta o próprio vídeo de amostra — coisas que o resto do app não faz por
     * aqui. Fora da bateria de diagnóstico ninguém deve usar isto.
     */
    internal val engineForStress get() = engine

    /** O aparelho nas mensagens de erro do motor; no PC o modelo já diz o Windows. */
    private fun deviceLine() = "${android.os.Build.MANUFACTURER} ${android.os.Build.MODEL}" +
        if (com.aurea.aurea.ui.platform.PlatformFeatures.desktopAe) "" else " · Android ${android.os.Build.VERSION.RELEASE}"

    /**
     * Cria projeto SEM levar a UI para o editor.
     *
     * `newProject` termina em `enterEditor()`. Chamado de dentro da folha de
     * Ajustes — que foi onde o teste de estresse ficou — ele trocava de tela,
     * destruía a folha e, com ela, o `launch` que estava rodando a bateria. O
     * tester via o app pular para um projeto vazio e o teste "não rodar".
     */
    internal fun newProjectHeadless(width: Int, height: Int, fps: Float, title: String): Boolean {
        if (!engine.newProject(width, height, fps, title)) return false
        val path = File(directories().projects, "${uniqueName(title)}.aurea").absolutePath
        main.post { project = ProjectState(title = title, path = path, width = width, height = height, fps = fps) }
        return true
    }

    /** Reabre sem navegar; par do [newProjectHeadless] para devolver o estado. */
    internal fun openProjectHeadless(path: String): Boolean {
        if (engine.loadProject(path) != 0) return false
        main.post { project = ProjectState(title = File(path).nameWithoutExtension, path = path) }
        return true
    }
    private val batch = CommandBatch(engine)
    private val main = Handler(Looper.getMainLooper())

    // =========================================================================
    // Estado observável (Compose)
    // =========================================================================
    var screen by mutableStateOf(Screen.Home)
        private set

    // =========================================================================
    // AureaHyper (hyper/HyperScreen.kt, 0.3.2): substitui o "Upscale com IA".
    // O fluxo vive em HyperFlow; daqui saem só o motor, o Exporter (o job usa
    // o caminho do export: serviço em primeiro plano, vigia, cancelamento) e
    // o projeto que o resultado vira.
    // =========================================================================
    val hyper: com.aurea.aurea.hyper.HyperFlow by lazy {
        com.aurea.aurea.hyper.HyperFlow(getApplication(), engine, exporter, viewModelScope, HyperHost())
    }

    private inner class HyperHost : com.aurea.aurea.hyper.HyperFlow.Host {
        override suspend fun createProjectFromVideo(video: File, title: String, width: Int, height: Int, fps: Float): String? {
            if (!acceptsProjectChange()) return null
            val created = withContext(Dispatchers.Default) { newProjectHeadless(width, height, fps, title) }
            if (!created) return null
            withTimeoutOrNull(5_000) { snapshotFlow { project.title }.first { it == title } }
            errorMessage = null
            importVideo(Uri.fromFile(video))   // seta busyMessage já; some quando a importação acaba
            withTimeoutOrNull(300_000) { snapshotFlow { busyMessage }.first { it == null } }
            if (errorMessage != null || busyMessage != null) return null
            val path = project.path ?: return null
            withContext(Dispatchers.IO) { engine.saveProject(path) }
            return path
        }
        override fun openProject(path: String) {
            screen = Screen.Home
            this@EditorStore.openProject(path)
        }
        override fun close() = closeHyper()
        override fun toast(message: String) = showToast(message)
        override fun text(id: Int, vararg args: Any): String = appText(id, *args)
    }

    /** 0.5.4: um recurso pago (texto 3D) pedido sem o acesso: o editor mostra HyperLockedDialog. */
    var hyperLockedPrompt by mutableStateOf(false)

    /**
     * 1.0.2 (pedido do dono, 18/11/2026): uma OPÇÃO paga de um efeito grátis
     * (Retime óptico › Qualidade do rastreio › Neural (IA)) pedida sem o AureaHyper:
     * o valor não muda e o editor abre o paywall do AureaHyper. Quem já tem a
     * opção no projeto segue igual (regra de [com.aurea.aurea.effects.PaidGate]).
     */
    var hyperOptionPrompt by mutableStateOf(false)
    var hyperOptionSubscriptionOnly by mutableStateOf(false)
        private set

    internal fun requireHyperSubscription(): Boolean {
        val entitlements = com.aurea.aurea.hyper.HyperEntitlements
        if (entitlements.accessFor(null, subscriptionOnly = true) == com.aurea.aurea.hyper.HyperAccess.Unlocked) return true
        hyperOptionSubscriptionOnly = true
        hyperOptionPrompt = true
        return false
    }

    /** A opção [value] do parâmetro [paramIndex] do efeito [effectId] da camada principal é paga e está bloqueada? */
    fun optionLocked(effectId: Int, paramIndex: Int, value: Float): Boolean {
        val typeId = effects.firstOrNull { it.effectId == effectId }?.typeId ?: return false
        return com.aurea.aurea.effects.HyperEffectGate.optionLocked(typeId, paramIndex, value)
    }

    fun openHyper() {
        if (screen != Screen.Home || exporter.busy) return
        hyper.reset()
        screen = Screen.Hyper
    }

    fun closeHyper() {
        if (screen != Screen.Hyper || hyper.busy) return
        hyper.reset()
        screen = Screen.Home
        refreshProjects()
    }

    var engineReady by mutableStateOf(false)
        private set
    var errorMessage by mutableStateOf<String?>(null)
        internal set
    var busyMessage by mutableStateOf<String?>(null)
        private set
    var projects by mutableStateOf<List<ProjectEntry>>(emptyList())
        private set
    var projectsLoaded by mutableStateOf(false)
        private set

    var project by mutableStateOf(ProjectState())
        private set
    /** Playhead em frames da composição. */
    var playhead by mutableIntStateOf(0)
        private set
    private var heldPlayhead by mutableIntStateOf(0)
    /**
     * O cabeçote dos painéis que perguntam valores ao motor (material, ossos, luz…):
     * parado ou arrastando a agulha é o próprio [playhead]; tocando, anda no ritmo do
     * detalhe (10 Hz). Com o [playhead] como chave, cada quadro tocado era uma consulta
     * na main thread, na mesma trava do render.
     */
    val panelPlayhead: Int get() = if (playing) heldPlayhead else playhead
    /** Tocando: o cabeçote fracionário (a timeline desliza a cada vsync). NaN parado. */
    var playheadSmooth by androidx.compose.runtime.mutableDoubleStateOf(Double.NaN)
        private set
    var playing by mutableStateOf(false)
    var preRenderPreparing by mutableStateOf(false)
        private set
    var preRenderProgress by mutableStateOf(PreRenderProgress())
        private set
    private var preRenderRequest: AtomicBoolean? = null
    private var preRenderCancelled = false
        private set
    var preview by mutableStateOf(PreviewState())
        private set
    var previewBufferRanges by mutableStateOf<List<PreviewBufferRange>>(emptyList())
        private set
    var localAiActivity by mutableIntStateOf(0)
        private set

    /** Camadas da frente para o fundo. */
    var layers by mutableStateOf<List<LayerRow>>(emptyList())
        private set
    var selection by mutableStateOf<Set<Long>>(emptySet())
        private set
    var timelineOnlySelection by mutableStateOf<Set<Long>>(emptySet())
        private set
    var captionTracks by mutableStateOf<List<com.aurea.aurea.captions.CaptionTrack>>(emptyList())
        private set
    /** Detalhe da camada principal da seleção (a primeira escolhida). */
    var detail by mutableStateOf<LayerDetail?>(null)
        private set
    /**
     * 1.1.4: o detalhe das OUTRAS camadas escolhidas (o contorno do lote no palco),
     * lido junto com o da principal. O palco lia uma por uma a cada desenho — a
     * cada quadro do arrasto e do playback, no lock que o render segura.
     */
    var selectionDetails by mutableStateOf<Map<Long, LayerDetail>>(emptyMap(), androidx.compose.runtime.referentialEqualityPolicy())
        private set
    /** Keyframes de TODAS as camadas (losangos da timeline), tempo local. */
    var keyframes by mutableStateOf<Map<Long, List<KeyframeRow>>>(emptyMap())
        private set

    var catalog by mutableStateOf<List<EffectCatalogEntry>>(emptyList())
        private set

    /**
     * Favoritos e recentes do catálogo de efeitos: preferência do APARELHO, não
     * do projeto. Vive aqui porque sobrevive à saída do editor — quem favorita
     * um efeito o encontra marcado na próxima vez que abrir o navegador.
     */
    val effectPrefs = EffectPrefs(getApplication())
    /**
     * As prévias dos efeitos (§13–§15). Nulo até o motor subir — o navegador
     * desenha a cartela genérica enquanto isso, em vez de esperar.
     */
    var effectPreviews by mutableStateOf<EffectPreviewStore?>(null)
        private set

    /** A miniatura do efeito que já vem no app (tools/bake_effect_previews.py); null = plugin. */
    private fun bakedEffectPreview(typeId: Int): ImageBitmap? = runCatching {
        getApplication<Application>().assets.open("effect-previews/${typeId.toUInt()}.webp").use { android.graphics.BitmapFactory.decodeStream(it) }
    }.getOrNull()?.asImageBitmap()

    /**
     * A prévia de UM efeito: o efeito de verdade rodando sobre a cartela de
     * demonstração do motor, em RGBA8. Devolve nulo quando não dá para
     * pré-visualizar — e aí o cartão mostra a cartela genérica.
     *
     * Cada chamada traz o SEU buffer. Hoje as prévias passam por uma fila de
     * um só (EffectPreviewStore), mas um buffer compartilhado aqui voltaria a
     * ser corrida silenciosa no dia em que a fila crescer — a prévia de um
     * efeito apareceria no cartão de outro.
     */
    private fun renderEffectPreview(typeId: Int, width: Int, height: Int): ImageBitmap? {
        ensureEffectPreviewPhoto()
        val pixels = directBuffer(width * height * 4)
        val dims = IntArray(2)
        if (!engine.renderEffectPreview(typeId, width, height, pixels, dims)) return null
        if (dims[0] <= 0 || dims[1] <= 0) return null
        pixels.rewind()
        val bmp = Bitmap.createBitmap(dims[0], dims[1], Bitmap.Config.ARGB_8888)
        bmp.copyPixelsFromBuffer(pixels)
        return bmp.asImageBitmap()
    }

    /**
     * A prévia ANIMADA de um efeito (a ficha): o motor devolve os quadros
     * antes/depois concatenados; aqui viram bitmaps. O código de erro passa
     * adiante cru — Busy (o preview do editor está com a GPU) faz a ficha
     * tentar de novo com recuo, qualquer outro cai na prévia parada.
     */
    private fun renderEffectPreviewSequence(typeId: Int, width: Int, height: Int, frames: Int, scene: Int):
        com.aurea.aurea.effects.EffectSequenceResult {
        ensureEffectPreviewPhoto()
        val pixels = directBuffer(width * height * 4 * frames)
        val dims = IntArray(3)
        val code = engine.renderEffectPreviewSequence(typeId, width, height, frames, scene, pixels, dims)
        if (code != 0) return com.aurea.aurea.effects.EffectSequenceResult(code)
        val w = dims[0]
        val h = dims[1]
        val n = dims[2]
        if (w <= 0 || h <= 0 || n <= 0) return com.aurea.aurea.effects.EffectSequenceResult(-1)
        val list = ArrayList<ImageBitmap>(n)
        val frameBytes = w * h * 4
        for (i in 0 until n) {
            pixels.limit((i + 1) * frameBytes)
            pixels.position(i * frameBytes)
            val bmp = Bitmap.createBitmap(w, h, Bitmap.Config.ARGB_8888)
            bmp.copyPixelsFromBuffer(pixels.slice())
            list.add(bmp.asImageBitmap())
        }
        return com.aurea.aurea.effects.EffectSequenceResult(0, list)
    }
    /** Efeitos da camada principal, na ordem da pilha. */
    var effects by mutableStateOf<List<LayerEffect>>(emptyList())
        private set
    /** Omega aparência: decorações de Borda e sombra da camada principal (bordas na ordem, depois a sombra). */
    var decorations by mutableStateOf<List<LayerEffect>>(emptyList())
        private set
    data class EffectFocusRequest(
        val layer: Long, val type: Int, val previous: Set<Int>,
        val curveEffect: Int? = null, val curveParam: Int? = null,
    )
    var pendingEffectFocus by mutableStateOf<EffectFocusRequest?>(null)
        private set
    private var effectCurveReturnFocus: EffectFocusRequest? = null

    internal fun rememberEffectCurveReturn(fromEffects: Boolean) {
        effectCurveReturnFocus = null
        if (!fromEffects) return
        val (layer, key) = selectedKeyframe ?: return
        if (key.property != TrackProperty.EFFECT_PARAM && key.property != TrackProperty.TIME_REMAP) return
        val editor = timelineEffectEditor?.takeIf { canEditTimelineKeyframe(layer, key.property, key.effectIndex) } ?: return
        val effect = effects.firstOrNull { it.effectId == editor.effect } ?: return
        effectCurveReturnFocus = EffectFocusRequest(layer, effect.typeId, emptySet(), editor.effect,
            key.paramIndex.takeIf { key.property == TrackProperty.EFFECT_PARAM })
    }

    internal fun finishEffectCurveReturn(toEffects: Boolean) {
        val request = effectCurveReturnFocus
        effectCurveReturnFocus = null
        if (toEffects && request != null && request.layer == primary &&
            effects.any { it.effectId == request.curveEffect && it.typeId == request.type }) pendingEffectFocus = request
    }

    fun addEffectAndFocus(type: Int) {
        val layer = primary ?: return
        typingHandler.removeCallbacks(applyText3d); text3dLazyPosted = false
        if (text3dPending) text3d?.let { pushText3D(layer, it) }
        pendingEffectFocus = EffectFocusRequest(layer, type, effects.map { it.effectId }.toSet())
        addEffect(type, listOf(layer))
    }

    fun consumeEffectFocus() { pendingEffectFocus = null }
    /** Abre o cartão do efeito `type` que a camada já tem (o último dele). */
    fun focusExistingEffect(type: Int) {
        val layer = primary ?: return
        pendingEffectFocus = EffectFocusRequest(layer, type, emptySet())
    }
    /** Parâmetros de cada efeito da camada principal (por effectId). */
    var effectParams by mutableStateOf<Map<Int, List<EffectParam>>>(emptyMap())
        private set

    var perf by mutableStateOf(PerfStats())
        private set
    var uiFps by mutableStateOf(0f)
        private set
    var hudVisible by mutableStateOf(false)
        private set
    /** Memória do processo e do sistema, lida pela HUD (só com ela aberta). */
    var appMemory by mutableStateOf(AppMemory())
        private set

    /**
     * RAM vista pelo app (Fase 8A, HUD). Tudo leitura barata: heap nativo e
     * Java do processo, e o MemoryInfo do sistema (uma chamada ao
     * ActivityManager por segundo). PSS/RSS não entram: getProcessMemoryInfo é
     * limitado pelo sistema e Debug.getPss custa milissegundos.
     */
    data class AppMemory(
        val nativeHeapBytes: Long = 0,
        val javaHeapBytes: Long = 0,
        val systemAvailBytes: Long = 0,
        val systemTotalBytes: Long = 0,
        val lowMemory: Boolean = false,
        /** Quadros da UI (Choreographer) com intervalo > 1,5 vsync na janela. */
        val uiSlowFrames: Int = 0,
        val uiWorstFrameMs: Float = 0f,
    )

    /** Muda quando o motor terminou uma miniatura nova (a timeline redesenha). */
    var thumbnailGeneration by mutableIntStateOf(0)
        private set
    val thumbnails = ThumbnailCache(engine)

    /** Arquivos regeneráveis do app (Ajustes › Armazenamento, Fase 8B §49–52). */
    val storage = CacheStorage(getApplication())

    /** Mídia dos projetos, a órfã e as exportações guardadas (0.5.2; a regra é do motor). */
    val appStorage by lazy { AppStorage(getApplication(), engine) { quarantinedPaths } }

    /** Camada principal da seleção. */
    val primary: Long? get() = groupInnerSelection?.second ?: selection.firstOrNull()
    val editingSelection: Set<Long> get() = groupInnerSelection?.second?.let { setOf(it) } ?: selection
    val editingLayers: List<LayerRow> get() = groupInnerSelection?.let { groupInnerRows[it.first]?.map { child -> child.row } } ?: layers
    val effectLayerKind: Int
        get() = editingLayers.firstOrNull { it.id == primary }?.let { layer ->
            if (layer.adjustment) com.aurea.aurea.ui.theme.LayerType.Adjustment.kind else layer.kind
        } ?: 0


    /**
     * Keyframe escolhido (losango tocado na timeline). Estado de APRESENTAÇÃO
     * compartilhado entre a timeline e o editor de curva — o keyframe em si
     * continua no motor; aqui só fica QUAL está escolhido.
     */
    var selectedKeyframe by mutableStateOf<Pair<Long, KeyframeRow>?>(null)
        private set

    var curveGraphMode by mutableIntStateOf(0)
    var scaleAxesLinked by mutableStateOf(true)
    var timelineKeyDragActive by mutableStateOf(false)
    fun exportDuration(trimToContent: Boolean): Long {
        // Lidos para o Compose remedir quando "só a área de trabalho" (timeline do AE) muda.
        exportWorkAreaOnly; workArea
        return engine.exportDuration(trimToContent)
    }

    var timelineFocus by mutableStateOf<List<com.aurea.aurea.engine.TrackKey>?>(null)
    private data class TimelineEffectEditor(val layer: Long, val effect: Int, val remap: Boolean, val owner: Any)
    private var timelineEffectEditor by mutableStateOf<TimelineEffectEditor?>(null)
    val hasOpenTimelineEffectEditor: Boolean
        get() = timelineEffectEditor?.let { it.layer == primary && editingSelection.size == 1 } == true

    internal fun showTimelineEffectEditor(layer: Long, effect: Int, remap: Boolean, owner: Any) {
        timelineEffectEditor = TimelineEffectEditor(layer, effect, remap, owner)
    }

    internal fun hideTimelineEffectEditor(layer: Long, effect: Int, owner: Any) {
        if (timelineEffectEditor?.let { it.owner === owner && it.layer == layer && it.effect == effect } == true) {
            timelineEffectEditor = null
        }
    }

    fun canEditTimelineKeyframe(layer: Long, property: Int, effectId: Int): Boolean {
        if (property != TrackProperty.EFFECT_PARAM && property != TrackProperty.MESH_WARP &&
            property != TrackProperty.TIME_REMAP) return true
        val editor = timelineEffectEditor ?: return false
        return primary == layer && editingSelection.size == 1 && editor.layer == layer &&
            if (property == TrackProperty.TIME_REMAP) editor.remap else editor.effect == effectId
    }

    private val selectedTimelineAdjustment by derivedStateOf {
        if (groupInnerSelection != null) null
        else selection.singleOrNull()?.let { id ->
            layers.firstOrNull { it.id == id }?.takeIf {
                (it.adjustment || it.kind == LayerType.Adjustment.kind) && !it.cutAdjustment
            }?.id
        }
    }

    internal fun isSelectedTimelineAdjustment(layer: Long): Boolean = selectedTimelineAdjustment == layer

    internal fun canSelectAdjustmentTimelineKeys(layer: Long): Boolean =
        isSelectedTimelineAdjustment(layer) && !hasOpenTimelineEffectEditor

    /**
     * Feedback 10/12 ("mover vários keyframes funciona na camada de ajuste e não na
     * normal"): o losango do RESUMO da camada escolhida (texto, imagem, vídeo, ajuste...)
     * leva TODOS os keyframes do instante — transformação e efeitos —, com ou sem o
     * painel do efeito aberto. O par do iOS: `canDragTimelineSummaryKeys` (AureaModel.swift).
     */
    private val selectedTimelineSummary by derivedStateOf {
        if (groupInnerSelection != null) null
        else selection.singleOrNull()?.let { id ->
            layers.firstOrNull { it.id == id }?.takeIf { !it.locked && !it.cutAdjustment }?.id
        }
    }

    internal fun canDragTimelineSummaryKeys(layer: Long): Boolean = selectedTimelineSummary == layer

    /** [summaryDrag]: arrasto do lote do resumo — a camada [adjustmentLayer] leva todas as trilhas. */
    private fun editableTimelineKeys(selection: KeySelection, adjustmentLayer: Long? = null, summaryDrag: Boolean = false): KeySelection {
        fun forLayer(layer: Long, refs: Set<KeyRef>): Set<KeyRef> =
            if (layer == adjustmentLayer &&
                (canSelectAdjustmentTimelineKeys(layer) || summaryDrag && canDragTimelineSummaryKeys(layer))) refs
            else refs.filterTo(LinkedHashSet()) { canEditTimelineKeyframe(layer, it.property, it.effect) }
        return selection.copy(
            keys = forLayer(selection.layer, selection.keys),
            others = selection.others.mapValues { (layer, refs) -> forLayer(layer, refs) }.filterValues { it.isNotEmpty() },
        )
    }
    var transformAnimatorFocus by mutableStateOf<Pair<Long, TrackKey>?>(null)
    fun focusLayerAnimator(track: TrackKey) {
        primary?.let { transformAnimatorFocus = it to track }
        timelineFocus = listOf(track)
    }

    /** Aviso curto e não bloqueante (ex.: "Salvo na galeria"). A UI some com ele em ~2 s. */
    var toast by mutableStateOf<String?>(null)
        private set
    /** Ação do aviso ("Desfazer"), quando há; some junto com ele. */
    var toastAction by mutableStateOf<ToastAction?>(null)
        private set
    private var toastSerial = 0

    /** Botão de um aviso: o rótulo e o que ele faz (uma vez). */
    class ToastAction(val label: String, val run: () -> Unit)

    fun showToast(message: String) {
        toast = message
        toastAction = null
        val serial = ++toastSerial
        main.postDelayed({ if (serial == toastSerial) toast = null }, 2200)
    }

    /** Aviso com UMA ação (ex.: "Desfazer"); fica 4 s para dar tempo do toque. */
    fun showToast(message: String, action: ToastAction) {
        toast = message
        toastAction = action
        val serial = ++toastSerial
        main.postDelayed({ if (serial == toastSerial) { toast = null; toastAction = null } }, 4000)
    }

    /** Toque na ação do aviso: roda uma vez e fecha o aviso. */
    fun runToastAction() {
        val action = toastAction ?: return
        toastAction = null
        toast = null
        ++toastSerial
        action.run()
    }

    fun selectKeyframe(layer: Long, key: KeyframeRow) {
        selectedKeyframe = layer to key
        // Fora do modo de escolha, a seleção da timeline (se a barra está aberta)
        // acompanha o keyframe principal — o gráfico move/escolhe o mesmo.
        if (!keySelectMode && keySelection != null) keySelection = KeySelection.single(layer, key)
    }

    fun clearSelectedKeyframe() {
        selectedKeyframe = null
        clearKeySelection()
    }

    /** Revisão do modelo quando o Desfazer/Refazer foi pedido; nula = nada a conferir. */
    private var historyRevision: Int? = null
    /** Editores de curva abertos: eles mesmos trocam um keyframe que sumiu por outro trecho. */
    private var openCurveEditors = 0

    internal fun curveEditorOpened() { openCurveEditors++ }

    internal fun curveEditorClosed() {
        openCurveEditors--
        revalidateSelectedKeyframe()
    }

    /**
     * Depois de Desfazer/Refazer: se o keyframe escolhido (ou a camada dele) não existe
     * mais, ninguém fica escolhido. O comando só vale no quadro seguinte do motor, então
     * confere a cada releitura até a revisão do modelo andar.
     */
    private fun revalidateSelectedKeyframe() {
        val asked = historyRevision ?: return
        if (openCurveEditors > 0) return
        val (layer, key) = selectedKeyframe ?: run { historyRevision = null; return }
        val exists = if (groupInnerSelection?.second == layer || layers.any { it.id == layer }) {
            val ref = KeyRef.of(key)
            keysForLayer(layer).orEmpty().any(ref::matches)
        } else detailOf(layer) != null   // de dentro de um grupo recolhido: só sai se a camada sumiu
        if (!exists) selectedKeyframe = null
        if (!exists || status.modelRevision != asked) historyRevision = null
    }

    // --- Seleção de keyframes da timeline (várias trilhas, UMA camada) ------
    /**
     * Keyframes escolhidos na timeline, de qualquer trilha da camada. Nula =
     * barra de ações fechada. O principal continua em [selectedKeyframe]
     * (curva, inspetor); esta é a seleção sobre a qual Copiar, Duplicar,
     * Excluir e o arrasto em grupo agem.
     */
    var keySelection by mutableStateOf<KeySelection?>(null)
        private set
    internal val timelineKeySelectionEditable: Boolean
        get() = keySelection?.let { selected ->
            selected.layers().all { layer ->
                selected.on(layer).all { canEditTimelineKeyframe(layer, it.property, it.effect) }
            }
        } == true
    /** Modo "Selecionar": tocar num losango soma/tira em vez de trocar. */
    var keySelectMode by mutableStateOf(false)
        private set

    fun clearKeySelection() {
        keySelection = null
        keySelectMode = false
    }

    /** Toque simples num losango da timeline: só ele fica escolhido (e é o principal). */
    fun tapTimelineKey(layer: Long, key: KeyframeRow, group: List<KeyframeRow> = listOf(key)) {
        if (!canEditTimelineKeyframe(layer, key.property, key.effectIndex)) return
        selectedKeyframe = layer to key
        // Trilha de GRUPO (Posição X/Y/Z...): todos os eixos do instante ficam escolhidos.
        keySelection = if (group.size <= 1) KeySelection.single(layer, key)
            else editableTimelineKeys(KeySelection.all(layer, group))
        keySelectMode = false
    }

    /** The adjustment overview can pick timestamps with the effect inspector closed. */
    internal fun tapAdjustmentTimelineKeys(layer: Long, group: List<KeyframeRow>) {
        if (group.isEmpty() || !(canSelectAdjustmentTimelineKeys(layer) || canDragTimelineSummaryKeys(layer))) return
        if (keySelectMode) {
            val base = keySelection?.takeIf { it.layer == layer } ?: KeySelection(layer)
            keySelection = base.toggleGroupOn(layer, group)
        } else {
            keySelection = KeySelection.all(layer, group)
        }
        selectedKeyframe = null
    }

    /** Seleção por retângulo da timeline (só no modo "Selecionar"): a seleção inteira já somada. */
    fun boxSelectTimelineKeys(next: KeySelection, adjustmentLayer: Long? = null) {
        if (keySelectMode) {
            val editable = editableTimelineKeys(next, adjustmentLayer)
            if (editable != keySelection) keySelection = editable
        }
    }

    /**
     * Liga/desliga o modo de escolha. Ligar deixa a camada escolhida "só na
     * timeline" (sem doca: a timeline fica alta e as trilhas abertas cabem);
     * a casca fecha o painel aberto ao ver o modo ligado.
     */
    fun changeKeySelectMode(on: Boolean) {
        if (!on) {
            keySelectMode = false
            return
        }
        layerSelectMode = false
        val sel = keySelection
            ?: selectedKeyframe?.let { KeySelection.single(it.first, it.second) }
            ?: primary?.let { KeySelection(it) }
            ?: return
        keySelection = sel
        keySelectMode = true
        if (primary == sel.layer && editingSelection.size == 1) {
            if (groupInnerSelection == null) {
                timelineOnlySelection = if (hasOpenTimelineEffectEditor) emptySet() else selection.toSet()
            }
        }
        else select(sel.layer, openOptions = false)
    }

    /**
     * Modo de escolha: alterna o grupo do losango tocado (1 keyframe numa
     * trilha; todos do instante no resumo). No modo "Selecionar", losangos de
     * OUTRA camada somam à seleção (várias camadas, como no app antigo) sem
     * trocar a camada escolhida; fora dele, outra camada começa outra seleção.
     */
    fun toggleTimelineKeys(layer: Long, keys: List<KeyframeRow>) {
        val group = keys.filter { canEditTimelineKeyframe(layer, it.property, it.effectIndex) }
        if (group.isEmpty()) return
        val mode = keySelectMode
        val sel = keySelection
        if (mode && sel != null && sel.layer != layer) {
            val next = sel.toggleGroupOn(layer, group)
            keySelection = next
            return
        }
        // Outra camada: ela vira a escolhida (só na timeline, sem doca) e a seleção recomeça nela.
        if (primary != layer || editingSelection.size != 1) select(layer, openOptions = false)
        keySelectMode = mode
        val base = keySelection?.takeIf { it.layer == layer } ?: KeySelection(layer)
        val next = base.toggleGroupOn(layer, group)
        keySelection = next
        val first = group.first()
        val current = selectedKeyframe
        if (KeyRef.of(first) in next.keys) {
            selectedKeyframe = layer to first
        } else if (current != null && (current.first != layer || KeyRef.of(current.second) !in next.keys)) {
            // O principal saiu da seleção: fica sem principal (nenhum losango âmbar).
            selectedKeyframe = null
        }
    }

    /** "Todos": todos os keyframes que a timeline mostra da camada da seleção. */
    fun selectAllTimelineKeys() {
        val layer = keySelection?.layer ?: selectedKeyframe?.first ?: primary ?: return
        // As outras camadas já escolhidas continuam na seleção.
        keySelection = editableTimelineKeys(KeySelection.all(layer, keysForLayer(layer).orEmpty(), timelineFocus)
            .copy(others = keySelection?.takeIf { it.layer == layer }?.others.orEmpty()), layer)
    }

    /**
     * Move a seleção inteira `delta` frames (atômico no motor: recusa colisão
     * com keyframe não escolhido). Só atualiza as referências se o motor
     * aceitou — recusado, nada muda e a seleção continua coerente.
     */
    fun prepareTimelineKeyDrag(adjustmentBatch: Long? = null): KeySelection? {
        val original = keySelection ?: return null
        val adjustmentLayer = adjustmentBatch?.takeIf { original.on(it).isNotEmpty() }
        val expanded = editableTimelineKeys(original.plusAll(original.layers().associateWith { layer ->
            val refs = original.on(layer)
            keysForLayer(layer).orEmpty().filter { KeyRef.of(it) in refs }
                .flatMap { graphKeyGroup(layer, it) }
        }), adjustmentLayer, summaryDrag = adjustmentLayer != null)
        if (expanded.isEmpty()) return null
        keySelection = expanded
        return expanded
    }

    fun shiftTimelineKeys(delta: Int, adjustmentBatch: Long? = null): Boolean {
        val current = keySelection ?: return false
        val batch = adjustmentBatch?.takeIf { current.on(it).isNotEmpty() }
        val sel = editableTimelineKeys(current, batch, summaryDrag = batch != null)
        if (sel.isEmpty() || delta == 0) return false
        // Várias camadas: cada uma é atômica no motor; se uma recusa (colisão),
        // as que já andaram voltam — tudo ou nada, no mesmo passo de desfazer.
        val moved = ArrayList<Long>()
        for (id in sel.layers()) {
            if (engine.editKeyframeSelection(id, sel.references(id), delta, false) > 0) {
                moved.add(id)
                continue
            }
            val back = sel.shifted(delta)
            for (m in moved) engine.editKeyframeSelection(m, back.references(m), -delta, false)
            if (moved.isNotEmpty()) refreshNow()
            return false
        }
        keySelection = sel.shifted(delta)
        selectedKeyframe?.let { (l, k) ->
            if (l == sel.layer && k in sel) selectedKeyframe = l to k.copy(time = k.time + delta)
        }
        refreshNow()
        return true
    }

    fun copyTimelineKeys(): Boolean {
        val sel = keySelection ?: return false
        if (sel.isEmpty()) return false
        val n = engine.copyKeyframeSelection(sel.layer, sel.references())
        afterClipboard()
        if (n > 0) showToast(appText(R.string.msg_keyframe_s_copiado_s, n))
        return n > 0
    }

    /** Colar no cabeçote (o caminho de sempre), na camada da seleção. */
    fun pasteTimelineKeys() {
        val layer = keySelection?.layer ?: return
        pasteKeyframes(listOf(layer))
    }

    /**
     * Duplicar = copiar + colar 1 frame depois do último escolhido. As cópias
     * viram a seleção (mesmas trilhas, deslocadas pelo mesmo delta).
     */
    fun duplicateTimelineKeys(): Boolean {
        val sel = keySelection?.takeIf { timelineKeySelectionEditable } ?: return false
        val delta = sel.duplicateDelta() ?: return false
        val row = layers.firstOrNull { it.id == sel.layer } ?: return false
        val target = sel.maxTime().toLong() + 1L + row.startFrame - row.offsetFrames
        if (target !in Int.MIN_VALUE.toLong()..Int.MAX_VALUE.toLong()) return false
        if (engine.copyKeyframeSelection(sel.layer, sel.references()) <= 0) return false
        afterClipboard()
        if (playing) pause()
        if (engine.pasteKeyframes(longArrayOf(sel.layer), target) <= 0) return false
        keySelection = sel.shifted(delta)
        selectedKeyframe?.let { (l, k) ->
            if (l == sel.layer && k in sel) selectedKeyframe = l to k.copy(time = k.time + delta)
        }
        refreshNow()
        return true
    }

    /** Excluir a seleção inteira (um passo de desfazer); a barra fecha. */
    fun deleteTimelineKeys(): Boolean {
        val sel = keySelection?.takeIf { timelineKeySelectionEditable } ?: return false
        if (sel.isEmpty()) return false
        var removed = 0
        val many = sel.crossLayer
        if (many) beginGesture("excluir keyframes")
        for (id in sel.layers()) removed += maxOf(0, engine.editKeyframeSelection(id, sel.references(id), 0, true))
        if (many) endGesture()
        if (removed <= 0) return false
        selectedKeyframe?.let { (l, k) -> if (l == sel.layer && k in sel) selectedKeyframe = null }
        clearKeySelection()
        refreshNow()
        return true
    }

    /** A seleção some se a camada sumiu ou algum keyframe referido deixou de existir. */
    private fun validateKeySelection() {
        val sel = keySelection ?: return
        if (layers.none { it.id == sel.layer } || sel.validatedAll { id -> if (layers.any { it.id == id }) keysForLayer(id).orEmpty() else null } == null) clearKeySelection()
    }

    // =========================================================================
    // Buffers (diretos, reutilizados)
    // =========================================================================
    // Camadas e keyframes CRESCEM com o projeto (fase 8D): o teto fixo de 512
    // camadas e 4096 keyframes por camada cortava a timeline em silêncio — 5000
    // palavras de legenda dão ~1400 camadas.
    private var layerCapacity = 256
    private var layerBuffer = directBuffer(layerCapacity * PodLayout.LAYER_ROW_BYTES)
    private var nameBlob = directBuffer(32 * 1024)
    private var layerNameSnapshot = ByteBuffer.allocate(0)
    private var keyIndexCapacity = 256
    private var keyIndex = directBuffer(keyIndexCapacity * KeyframeSnapshot.INDEX_BYTES)
    private var allKeysCapacity = 4096
    private var allKeys = directBuffer(allKeysCapacity * PodLayout.KEYFRAME_ROW_BYTES)
    private val keySnapshot = KeyframeSnapshot()
    private val statusBuffer = directBuffer(PodLayout.STATUS_BYTES)
    private val perfBuffer = directBuffer(PerfStats.BYTES)
    private val detailBuffer = directBuffer(LayerDetail.BYTES)
    // 0.3.0: a Correção de cor tem 79 parâmetros e a Constelação 65; com 64 linhas
    // o papel, o look e a intensidade (77, 78, 76) não chegavam à interface.
    private val rowBuffer = directBuffer(MAX_EFFECT_PARAM_ROWS * EffectParam.ROW_BYTES)
    private var textBlob = directBuffer(64 * 1024)
    private val status = EngineStatus()

    // =========================================================================
    // Ciclo de vida do motor
    // =========================================================================
    /**
     * Guarda ready/pendingSurface/surfaceOwner e a ordem init × attach/detach.
     * A main entra aqui nos callbacks do SurfaceHolder: NUNCA segure este lock
     * durante trabalho nativo longo (trim, suspend, PreRender, rastreio, export).
     */
    private val lifecycleLock = Any()
    private val lifecycleThread = Executors.newSingleThreadExecutor { r -> Thread(r, "aurea-ciclo") }
    @Volatile private var ready = false
    /** 1.0.8: o motor recusou iniciar (a mensagem já está na tela). */
    @Volatile private var engineStartFailed = false
    /**
     * 1.0.8 ("criar projeto não abre", Infinix Smart 9): num aparelho lento a
     * primeira abertura depois de atualizar leva dezenas de segundos até o motor
     * ficar pronto, e criar/abrir/importar era recusado em SILÊNCIO. Agora o
     * pedido espera e roda sozinho quando o motor fica pronto (o último vale).
     */
    private var pendingWhenReady: (() -> Unit)? = null
    private var slowStartupMessage: String? = null

    /** true = pode seguir agora; false = guardado para quando o motor ficar pronto (ou o motor falhou). */
    internal fun whenEngineReady(action: () -> Unit): Boolean {
        if (ready) return true
        if (destroyed) return false
        if (engineStartFailed) {
            showToast(appText(R.string.msg_nao_foi_possivel_iniciar_o_motor))
            return false
        }
        pendingWhenReady = action
        showToast(appText(R.string.engine_preparing_queued))
        return false
    }
    @Volatile private var destroyed = false
    private var pendingSurface: Triple<Surface, Int, Int>? = null
    private var surfaceOwner: Surface? = null
    private var statusLoop: RenderLoop? = null
    var sceneSettingsRevision by mutableIntStateOf(0)
        private set
    private var lastRevision = -1
    private var lastDetailPlayhead = -1
    private var lastThumbGen = -1
    private var lastPerfNs = 0L
    private var uiFrames = 0
    private var lastUiFrameNs = 0L
    private var uiSlowFrames = 0
    private var uiWorstFrameNs = 0L
    private var lastSystemMemNs = 0L
    private var systemMem: android.app.ActivityManager.MemoryInfo? = null
    private val vsyncNs: Long by lazy { (1e9f / displayRefreshRate().coerceAtLeast(30f)).toLong() }
    private var scrubbing = false
    /** Último passo do dedo no scrub (nanoTime). Scrub parado se fecha sozinho. */
    private var lastScrubStepNs = 0L
    private var pendingPlayhead: Int? = null
    private var pendingPlayheadUntil = 0L

    private fun holdPlayhead(frame: Int) {
        pendingPlayhead = frame
        pendingPlayheadUntil = android.os.SystemClock.uptimeMillis() + 2000L
        playhead = frame
    }

    init {
        enqueueLifecycle {
            synchronized(lifecycleLock) {
                if (destroyed) return@synchronized
                val dirs = directories()
                // Runs on the lifecycle worker, before native text setup.
                // A bundled face makes fallback independent of OEM font paths.
                // 0.5.3: só copia quando falta ou a instalação mudou (installBundledFont).
                val fontStamp = installStamp()
                runCatching {
                    installBundledFont(dirs.cache, "Roboto-Regular.ttf", fontStamp)
                }.onFailure { android.util.Log.w("AureaFonts", "Bundled fallback unavailable; using system fonts", it) }
                // Reserva árabe embarcada (Noto Naskh Arabic, OFL): o motor a
                // procura ao lado da fonte padrão. Sem ela, um título em árabe
                // dependeria da fonte árabe que cada fabricante põe no sistema.
                runCatching {
                    installBundledFont(dirs.cache, "NotoNaskhArabic-Regular.ttf", fontStamp)
                }.onFailure { android.util.Log.w("AureaFonts", "Bundled Arabic fallback unavailable; using system fonts", it) }
                // Mesma fonte de reserva japonesa do bundle iOS; carga de glifos
                // continua sob demanda no motor, sem depender das fontes do OEM.
                runCatching {
                    installBundledFont(dirs.cache, "NotoSansJP-Regular.otf", fontStamp)
                }.onFailure { android.util.Log.w("AureaFonts", "Bundled Japanese fallback unavailable; using system fonts", it) }
                // 1.1.4: Montserrat (OFL), a fonte do Estilo 1 da edição automática.
                // O motor a registra ao lado da fonte padrão (Engine::initialize).
                // 1.2.0: as fontes (OFL) do edit Tipografia da biblioteca de edits.
                for (name in listOf("Montserrat-SemiBold.ttf", "Montserrat-Bold.ttf", "GreatVibes-Regular.ttf", "BarlowSemiCondensed-Regular.ttf",
                        "Nunito-SemiBold.ttf", "Anton-Regular.ttf", "Cinzel-Regular.ttf", "LibreCaslonText-Italic.ttf")) {
                    runCatching { installBundledFont(dirs.cache, name, fontStamp) }
                        .onFailure { android.util.Log.w("AureaFonts", "Bundled $name unavailable", it) }
                }
                // Hangul: a fonte CJK do Android 15 é CFF2, que o motor não lê.
                runCatching {
                    installBundledFont(dirs.cache, "NotoSansKR-Hangul.otf", fontStamp)
                }.onFailure { android.util.Log.w("AureaFonts", "Bundled Korean fallback unavailable; using system fonts", it) }
                val debug = (app.applicationInfo.flags and ApplicationInfo.FLAG_DEBUGGABLE) != 0
                // Sondagem do aparelho: medida UMA vez (primeira abertura ou SO
                // novo) e guardada; o motor decide orçamento, workers, teto de
                // textura/preview/export a partir dela e da GPU real.
                val probe = runCatching { com.aurea.aurea.engine.DeviceProfile.probe(app) }.getOrNull()
                ExitDiagnostics.mark(app, Phase.ENGINE_START)
                val initializeStarted = android.os.SystemClock.elapsedRealtime()
                // 1.0.8: motor que não fica pronto não pode virar silêncio na Home.
                val showSlowStartup = Runnable {
                    if (!destroyed && !ready && !engineStartFailed && errorMessage == null) {
                        val message = appText(R.string.engine_slow_start) +
                            "\n\n${deviceLine()}"
                        slowStartupMessage = message
                        errorMessage = message
                        ProblemReport.noteSlowEngineStart(app, android.os.SystemClock.elapsedRealtime() - initializeStarted, null)
                    }
                }
                main.postDelayed(showSlowStartup, ENGINE_SLOW_START_MS)
                val ok = engine.initialize(
                    displayRefreshRate(), dirs.cache.absolutePath, dirs.projects.absolutePath, debug,
                    probe?.memory, probe?.codecs,
                )
                ready = ok && !destroyed
                engineStartFailed = !ok
                val initializeMs = android.os.SystemClock.elapsedRealtime() - initializeStarted
                android.util.Log.i("AureaEngine", "Engine startup completed: ready=$ok, elapsedMs=$initializeMs")
                // Fechou por crash nativo com vídeo aberto na sessão anterior:
                // sem zero-copy daqui em diante neste aparelho (qualquer marca).
                if (ok && ExitDiagnostics.safeVideoMode(app)) engine.useReadableVideoPlanes()
                // O modo de "Otimizar vídeos pesados" vale antes do primeiro projeto abrir.
                if (ok) proxies.pushModeToEngine()
                // UI v2 (teste): a qualidade cheia volta mais cedo depois do gesto.
                if (ok) engine.setQuickRefine(com.aurea.aurea.config.UiV2.ligada)
                // UI v2 (fluxo do Alight Motion, 19/12/2026): a camada nova entra com 2 s no cabeçote.
                // Só no toque: o Aurea PC segue o After Effects e nem chama o nativo novo.
                if (ok && com.aurea.aurea.config.UiV2.ligada && !com.aurea.aurea.ui.platform.PlatformFeatures.desktopAe) {
                    engine.setNewLayerSeconds(NEW_LAYER_SECONDS_V2)
                    engine.setSplitToTop(true)
                }
                if (ok) ExitDiagnostics.mark(app, Phase.ENGINE_READY, "init_ms=$initializeMs")
                if (ok) pendingSurface?.let { (s, w, h) -> engine.attachSurface(s, w, h) }
                pendingSurface = null
                main.post {
                    main.removeCallbacks(showSlowStartup)
                    if (destroyed) return@post
                    if (initializeMs >= ENGINE_SLOW_START_MS || slowStartupMessage != null) {
                        ProblemReport.noteSlowEngineStart(app, initializeMs, ok)
                    }
                    if (slowStartupMessage != null && errorMessage == slowStartupMessage) errorMessage = null
                    slowStartupMessage = null
                    if (ok) {
                        deviceReport = engine.deviceReport()
                        deviceName = engine.deviceSummary()
                        startThermalWatch()
                        engineReady = true
                        engine.setDetailGpuTimers(hudVisible)
                        syncDefaultNames()
                        // Plugins (0.3.0): o motor já os carregou da pasta; os textos por idioma vêm antes do catálogo.
                        refreshPlugins()
                        catalog = readCatalog()
                        // Abertura (Fase 8I §59–63): a foto das prévias NÃO é
                        // decodificada aqui (era JPEG + cópia de 1,6 MB no main
                        // thread em toda abertura); sobe na primeira prévia.
                        // Rebuild thumbnails and animated demos after the reference-effect renderer changes.
                        effectPreviews = EffectPreviewStore(dirs.cache, installStamp() + "-effect-v6", ::bakedEffectPreview,
                            ::renderEffectPreview, ::renderEffectPreviewSequence)
                        // Quem saiu do app enquanto o motor iniciava: o laço começava em segundo plano e
                        // só parava na saída seguinte. A volta (onEnterForeground) liga. Com o agente
                        // trabalhando sem tela ele continua, como antes.
                        if (!inBackground || com.aurea.aurea.mcp.McpAgentHub.keepEngine) startStatusLoop()
                        proxies.startTracking()
                        // 1.0.8: o pedido que esperou o motor (criar, abrir, importar AE).
                        pendingWhenReady?.let { action -> pendingWhenReady = null; action() }
                    } else {
                        pendingWhenReady = null
                        errorMessage = appText(R.string.msg_nao_foi_possivel_iniciar_o_motor) +
                            "\n\n${deviceLine()}" +
                            "\n${engine.startupError()}"
                    }
                }
            }
        }
        refreshProjects()
        // O app morreu com o motor num projeto na sessão anterior? Quarentena
        // antes de qualquer toque nele (ver ProjectGuard).
        checkQuarantineOnLaunch()
        // Limpeza automática (§51): tipo acima do teto perde os mais antigos;
        // sobra de export/legenda de uma sessão que morreu (crash, force kill)
        // sai aqui. Fora da main thread; nunca toca em projeto.
        viewModelScope.launch(Dispatchers.IO) { runCatching { storage.enforceLimits(exporting = false) } }
    }

    /**
     * A foto das prévias de efeito (assets/previa_efeitos.jpg): cada efeito é
     * mostrado aplicado sobre ela, não sobre uma cartela de teste. Carregada
     * UMA vez, na primeira prévia pedida (fila de render das prévias, fora do
     * main thread) — quem nunca abre o navegador de efeitos não paga nada.
     */
    @Volatile private var previewPhotoLoaded = false

    private fun ensureEffectPreviewPhoto() {
        if (previewPhotoLoaded) return
        previewPhotoLoaded = true
        runCatching {
            getApplication<Application>().assets.open("previa_efeitos.jpg").use { input ->
                val bmp = android.graphics.BitmapFactory.decodeStream(input, null,
                    android.graphics.BitmapFactory.Options().apply { inPreferredConfig = android.graphics.Bitmap.Config.ARGB_8888 })
                    ?: return
                try {
                    val buf = java.nio.ByteBuffer.allocate(bmp.byteCount)
                    bmp.copyPixelsToBuffer(buf)   // ARGB_8888 na memória = R, G, B, A
                    previewPhotoLoaded = engine.setEffectPreviewSource(buf.array(), bmp.width, bmp.height)
                } finally { bmp.recycle() }
            }
        }
    }

    /**
     * Carimbo desta instalação (muda a cada atualização do app): versão das
     * prévias de efeito guardadas em disco. Efeito ou foto novos → prévias
     * refeitas, nunca a imagem velha de um efeito que mudou.
     */
    private fun installStamp(): String {
        val app = getApplication<Application>()
        return runCatching { app.packageManager.getPackageInfo(app.packageName, 0).lastUpdateTime.toString(16) }
            .getOrDefault("0")
    }

    /**
     * 0.5.3: copia a fonte embarcada dos assets para o cache só quando precisa. Antes
     * os quatro arquivos (~8,8 MB) eram reescritos a cada abertura fria, antes de o
     * motor iniciar. O carimbo ao lado guarda a instalação (muda a cada atualização
     * do app) e o tamanho gravado: arquivo ausente (o sistema limpou o cache), de
     * outro tamanho ou de outra instalação é copiado de novo. Carimbo "0"
     * (instalação desconhecida; no PC é sempre) copia sempre, como antes.
     */
    private fun installBundledFont(cacheDir: File, name: String, stamp: String) {
        val font = File(cacheDir, name)
        val mark = File(cacheDir, "$name.stamp")
        if (stamp != "0" && font.isFile && font.length() > 0L &&
            runCatching { mark.readText() }.getOrNull() == "$stamp:${font.length()}") {
            // A limpeza automática do cache (CacheStorage.enforceLimits) apaga os
            // arquivos MAIS ANTIGOS de `motor/` primeiro. A cópia a cada abertura
            // renovava a data; sem ela a fonte viraria a primeira a sair. Só a data.
            val now = System.currentTimeMillis()
            font.setLastModified(now)
            mark.setLastModified(now)
            return
        }
        val pending = File(cacheDir, "$name.tmp")
        getApplication<Application>().assets.open(name).use { input ->
            pending.outputStream().use { output -> input.copyTo(output) }
        }
        // Windows: o arquivo em uso não é trocado; se já é o mesmo, serve.
        check(pending.renameTo(font) || font.length() == pending.length()) { "Could not install $name" }
        pending.delete()
        runCatching { mark.writeText("$stamp:${font.length()}") }
    }

    /** O que o motor decidiu para ESTE aparelho (mostrado nos Ajustes). */
    var deviceReport by mutableStateOf<com.aurea.aurea.engine.DeviceReport?>(null)
        private set
    var deviceName by mutableStateOf("")
        private set

    /** Relê o que o motor decidiu (a faixa térmica e o que ela muda são de agora). */
    fun refreshDeviceReport() {
        if (!ready) return
        engine.deviceReport()?.let { deviceReport = it }
    }

    /** Esquece a sondagem guardada: a próxima abertura mede o aparelho de novo. */
    fun remeasureDevice() {
        com.aurea.aurea.engine.DeviceProfile.forget(getApplication())
        showToast(appText(R.string.msg_o_aparelho_sera_medido_de_novo))
    }

    private data class Dirs(val cache: File, val projects: File, val thumbs: File)

    private fun directories(): Dirs {
        val app = getApplication<Application>()
        val cache = File(app.cacheDir, "motor").apply { mkdirs() }
        val projects = File(app.filesDir, "projetos").apply { mkdirs() }
        val thumbs = File(projects, ".miniaturas").apply { mkdirs() }
        return Dirs(cache, projects, thumbs)
    }

    private fun displayRefreshRate(): Float {
        val dm = getApplication<Application>().getSystemService(DisplayManager::class.java)
        return dm?.getDisplay(Display.DEFAULT_DISPLAY)?.refreshRate ?: 60f
    }

    /** SurfaceHolder.surfaceCreated. */
    fun attachSurface(surface: Surface, width: Int, height: Int) {
        synchronized(lifecycleLock) {
            surfaceOwner = surface
            if (!ready) {
                pendingSurface = Triple(surface, width, height)
                return
            }
            if (!engine.attachSurface(surface, width, height)) {
                errorMessage = appText(R.string.msg_o_preview_nao_conseguiu_usar_a)
            }
        }
    }

    /** SurfaceHolder.surfaceChanged. */
    fun resizeSurface(surface: Surface, width: Int, height: Int) {
        synchronized(lifecycleLock) {
            if (surfaceOwner !== surface) return
            val pending = pendingSurface
            if (!ready && pending != null) {
                pendingSurface = Triple(pending.first, width, height)
                return
            }
            if (ready) engine.resizeSurface(width, height)
        }
    }

    /** SurfaceHolder.surfaceDestroyed. Bloqueia até a GPU largar a janela. */
    fun detachSurface(surface: Surface) {
        synchronized(lifecycleLock) {
            if (surfaceOwner !== surface) return
            surfaceOwner = null
            pendingSurface = null
            if (ready) engine.detachSurface()
        }
    }

    fun onEnterForeground() {
        suspendAfterExport = false
        inBackground = false
        main.removeCallbacks(agentIdleSuspend)
        enqueueLifecycle { synchronized(lifecycleLock) { if (ready) engine.resume(); engineSuspended = false } }
        if (ready) startStatusLoop()
        proxies.setVisible(true)
        // Um export que a suspensão parou continua do trecho salvo.
    }

    /**
     * `onPause`: a primeira notícia de que a pessoa pode estar saindo (HOME,
     * app recentes, tela apagando). Grava já — quem arrasta o app para fora
     * dos recentes mata o processo logo depois, e esperar o `onStop` perdia a
     * edição. Sem suspender (um diálogo por cima também pausa).
     */
    fun onLeaving() = flushOnLeave(suspendAfter = false)

    fun onEnterBackground() {
        inBackground = true
        stopStatusLoop()
        proxies.setVisible(false)
        flushOnLeave(suspendAfter = true)
    }

    /**
     * A gravação sai da main (antes travava a UI no onStop pelo tempo do
     * encode + fsync + miniatura) e vai para a thread de ciclo de vida, ANTES
     * do suspend na mesma fila: o motor ainda está de pé quando grava.
     *
     * Quem decide se há o que gravar é o MOTOR (drena a fila de comandos e olha
     * o "sujo" dele), não o `project.dirty` da UI: esse é uma cópia publicada
     * pelo laço de estado e chegava atrasada — a última edição antes do HOME
     * ficava de fora e morria com o processo.
     */
    private fun flushOnLeave(suspendAfter: Boolean) {
        val path = if (screen == Screen.Editor) project.path else null
        // 0.3.2: com export rodando, o motor fica de pé (o serviço em primeiro
        // plano segura o processo); a suspensão vem quando ele terminar.
        val keepForExport = suspendAfter && exporter.busy
        if (keepForExport) suspendAfterExport = true
        // 18/11/2026: o serviço do agente segura o processo; o motor fica de pé para as
        // chamadas e só dorme depois de AGENT_IDLE_MS sem nenhuma (agentTouch).
        val keepForAgent = suspendAfter && !keepForExport && com.aurea.aurea.mcp.McpAgentHub.keepEngine
        if (keepForAgent) agentTouch()
        enqueueLifecycle {
            if (path != null && ready) {
                val t0 = System.nanoTime()
                val code = saveOnLeave(path, forceCard = false)
                Log.i(TAG, "gravacao ao sair (suspende=$suspendAfter): codigo $code, ${(System.nanoTime() - t0) / 1_000_000} ms fora da main")
                if (code != 0) main.post { if (!destroyed) errorMessage = appText(R.string.msg_salvamento_automatico_falhou, humanError(code)) }
            }
            // suspend junta a thread do export: fora do lifecycleLock, senão o
            // surfaceDestroyed do onStop espera o export terminar na main.
            if (suspendAfter && ready && !keepForExport && !keepForAgent) { engine.suspend(); engineSuspended = true }
        }
    }

    /**
     * Capa e sidecar da Home atrasados em relação ao `.aurea`: o autosave não os
     * grava (a miniatura é a parte cara) e renomear só muda o título na memória.
     * Sair do editor / ir para segundo plano os refaz.
     */
    @Volatile private var homeCardStale = false

    /**
     * Grava o que mudou (sem reescrever um projeto limpo — o `.bak` continua
     * sendo a gravação anterior de verdade) e refaz a capa/sidecar quando o
     * projeto foi gravado agora, quando estavam atrasados ou com [forceCard].
     * 0 = tudo certo; senão o código Errc (o arquivo anterior segue intacto).
     */
    private fun saveOnLeave(path: String, forceCard: Boolean): Int {
        if (project.path != path) return 0
        val code = engine.saveProjectIfDirty()
        if (code != 0 && code != AureaEngine.SAVE_CLEAN) {
            Log.w(TAG, "gravar ao sair falhou: codigo $code (o arquivo anterior segue intacto)")
            return code
        }
        if (code == AureaEngine.SAVE_CLEAN && !homeCardStale && !forceCard) return 0
        // 0.5.3 (P1-11): com export em curso a capa (um render na GPU) não disputa
        // com ele; o projeto já foi gravado acima e a capa sai na próxima saída.
        if (exporter.busy) { homeCardStale = true; return 0 }
        return writeHomeCard(path, withThumbnail = true)
    }

    /** Release only recreatable UI bitmaps before native export preparation. */
    private fun releaseExportUiCaches() {
        com.aurea.aurea.engine.UiImageCaches.trim()
        thumbnails.clear()
        effectPreviews?.trimMemory()
    }

    /**
     * Pressão de memória do SISTEMA (ComponentCallbacks2.onTrimMemory, Fase 8B
     * §13). A UI solta os bitmaps dela (miniaturas e prévias fora da tela) e o
     * motor segue a ordem do spec. O projeto, as alterações não salvas e o
     * histórico nunca entram — só cache que se refaz.
     */
    fun onTrimMemory(level: Int) {
        if (destroyed) return
        if (level >= TRIM_RUNNING_LOW) {
            // O LMKD pode matar a seguir: a etapa no relatório tem de ser a
            // nossa, não o resumo que um WebView gravou.
            com.aurea.aurea.diagnostics.ExitDiagnostics.reassert(getApplication<Application>())
            com.aurea.aurea.engine.UiImageCaches.trim()
        }
        when {
            level >= TRIM_UI_HIDDEN || level == TRIM_RUNNING_CRITICAL -> {
                thumbnails.clear()
                effectPreviews?.trimMemory()
            }
            level >= TRIM_RUNNING_LOW -> thumbnails.trimTo(0.5f)
        }
        enqueueLifecycle {
            // Sem lifecycleLock: o trim espera a GPU (e o export) e a main
            // trava nesse lock em surfaceDestroyed/surfaceChanged (ANR vivo 1938,
            // build 2185). A fila serial e o NativeWorkGate já mantêm o motor vivo.
            if (!ready) return@enqueueLifecycle
            val freed = engine.trimMemory(level)
            if (freed > 0) android.util.Log.i("Aurea", "onTrimMemory($level): motor liberou ${freed / 1024} KB")
        }
    }

    private val memoryPressurePolicy = com.aurea.aurea.engine.MemoryPressurePolicy(
        com.aurea.aurea.engine.DeviceMemoryClass.low)
    private val pressureInfo = android.app.ActivityManager.MemoryInfo()
    private var pressureCheckInFlight = false
    private var lastPressureCheckMs = 0L

    /** Check outside the UI thread, at most once a second, even with the HUD closed. */
    private fun checkMemoryPressure() {
        val now = android.os.SystemClock.uptimeMillis()
        if (destroyed || !ready || pressureCheckInFlight || now - lastPressureCheckMs < 1_000) return
        lastPressureCheckMs = now
        pressureCheckInFlight = true
        viewModelScope.launch {
            try {
                val level = withContext(Dispatchers.Default) {
                    val am = getApplication<Application>().getSystemService(android.content.Context.ACTIVITY_SERVICE) as? android.app.ActivityManager
                    am?.getMemoryInfo(pressureInfo)
                    if (am != null) engine.reportMemoryHeadroom(
                        pressureInfo.availMem, pressureInfo.threshold, pressureInfo.lowMemory)
                    val runtime = Runtime.getRuntime()
                    // No PC o lixo do Java ainda não recolhido não é falta de memória: só a do Windows conta.
                    val heapRoom = if (com.aurea.aurea.ui.platform.PlatformFeatures.linkMedia) runtime.maxMemory()
                        else runtime.maxMemory() - (runtime.totalMemory() - runtime.freeMemory())
                    memoryPressurePolicy.nextTrim(now, pressureInfo.lowMemory, heapRoom, runtime.maxMemory(),
                        if (am != null) pressureInfo.availMem else Long.MAX_VALUE, pressureInfo.threshold).also {
                        if (it != 0 && com.aurea.aurea.ui.platform.PlatformFeatures.linkMedia) android.util.Log.i("Aurea",
                            "pouca memoria: livre ${pressureInfo.availMem shr 20} MB, java ${(runtime.totalMemory() - runtime.freeMemory()) shr 20} MB")
                    }
                }
                if (!destroyed && level != 0) onTrimMemory(level)
            } catch (cancelled: CancellationException) { throw cancelled }
            catch (_: Exception) { /* Some vendor services can be temporarily unavailable. */ }
            finally { pressureCheckInFlight = false }
        }
    }

    private fun enqueueLifecycle(work: () -> Unit) {
        if (destroyed) return
        try {
            lifecycleThread.execute {
                if (!destroyed) try { work() } catch (failure: Exception) {
                    Log.w(TAG, "lifecycle operation failed", failure)
                }
            }
        } catch (_: java.util.concurrent.RejectedExecutionException) {
            // An OS callback can race with ViewModel teardown.
        }
    }

    fun shutdown() {
        if (destroyed) return
        val path = project.path.takeIf { screen == Screen.Editor && ready }
        destroyed = true
        preRenderRequest?.set(true)
        preRenderRequest = null
        preRenderPreparing = false
        ready = false
        engineReady = false
        stopStatusLoop()
        stopThermalWatch()
        main.removeCallbacksAndMessages(null)
        typingHandler.removeCallbacksAndMessages(null)
        trackHandler.removeCallbacksAndMessages(null)
        beatHandler.removeCallbacksAndMessages(null)
        // The activity must never wait for disk, codecs, model parsing or GPU teardown.
        // This job follows pending lifecycle work; the native leases keep IO calls alive.
        lifecycleThread.execute {
            try {
                if (path != null) runCatching { saveOnLeave(path, forceCard = false) }
                    .onFailure { Log.w(TAG, "final project save failed", it) }
            } finally {
                try { engine.shutdown() } finally { engine.destroy() }
            }
        }
        lifecycleThread.shutdown()
    }

    // --- Temperatura do aparelho -----------------------------------------------------------
    /** PowerManager (Android 10+): sob calor o preview reduz o que é caro; o export não muda. */
    private var thermalListener: Any? = null

    private fun startThermalWatch() {
        if (android.os.Build.VERSION.SDK_INT < android.os.Build.VERSION_CODES.Q) return
        val pm = getApplication<Application>().getSystemService(android.content.Context.POWER_SERVICE) as? android.os.PowerManager ?: return
        engine.setThermal(pm.currentThermalStatus)
        val l = android.os.PowerManager.OnThermalStatusChangedListener { status -> if (!destroyed) engine.setThermal(status) }
        pm.addThermalStatusListener(l)
        thermalListener = l
    }

    private fun stopThermalWatch() {
        if (android.os.Build.VERSION.SDK_INT < android.os.Build.VERSION_CODES.Q) return
        val l = thermalListener as? android.os.PowerManager.OnThermalStatusChangedListener ?: return
        val pm = getApplication<Application>().getSystemService(android.content.Context.POWER_SERVICE) as? android.os.PowerManager ?: return
        pm.removeThermalStatusListener(l)
        thermalListener = null
    }

    override fun onCleared() {
        // A folha da sequência aberta quando o editor some: nada entrou na timeline.
        sequenceDraft?.let { draft ->
            sequenceDraft = null
            runCatching { draft.tempZip?.delete(); draft.copied?.deleteRecursively() }
        }
        // O AureaMCP vive no escopo do processo: sai junto com o motor que ele comanda.
        if (mcpLazy.isInitialized()) mcp.release()
        main.removeCallbacks(agentIdleSuspend)
        shutdown()
        super.onCleared()
    }

    // =========================================================================
    // Laço de estado (vsync da UI)
    //
    //  Fase 8 §38 (bateria): o laço rodava a CADA vsync enquanto o app estava
    //  aberto — 60 a 120 acordadas por segundo da thread da UI, cada uma com uma
    //  leitura JNI do status, com o app parado na Home ou o editor pausado.
    //  Agora: no ritmo do vsync enquanto algo muda (tocando, scrub, gesto, HUD,
    //  status diferente do anterior); depois de [STATUS_IDLE_FRAMES] quadros
    //  iguais, cai para uma leitura a cada [STATUS_IDLE_POLL_MS] ms (4/s). Um
    //  comando local (`send`, `group`, `refreshNow`) volta ao vsync na hora; o
    //  que muda sozinho no motor (miniatura pronta, fim do play) aparece em até
    //  250 ms e também devolve o vsync.
    // =========================================================================
    private var statusIdleFrames = 0
    private var statusSlow = false
    /** Última assinatura do status (o que a UI mostra); igual = nada a fazer. */
    private val statusSig = LongArray(16)
    private val statusSigNow = LongArray(16)

    /** Acordadas do laço de estado desde que o app subiu (HUD / medição §38). */
    var statusWakeups = 0L
        private set

    /** Lê o status do motor e publica. Devolve se algo que a UI mostra mudou. */
    private fun pollStatus(): Boolean {
        if (exporter.state.preparing || preRenderPreparing || preExportPreparing) return false
        engine.readStatus(statusBuffer)
        status.readFrom(statusBuffer)
        val n = statusSigNow
        n[0] = status.playhead; n[1] = if (status.playing) 1 else 0; n[2] = status.modelRevision.toLong()
        n[3] = status.thumbnailGeneration.toLong(); n[4] = if (status.dirty) 1 else 0
        n[5] = (if (status.canUndo) 1L else 0L) or (if (status.canRedo) 2L else 0L)
        n[6] = status.previewWidth.toLong(); n[7] = status.previewHeight.toLong()
        n[8] = status.previewDenominator.toLong() * 2 + (if (status.previewAuto) 1 else 0)
        n[9] = status.duration; n[10] = status.compWidth.toLong() * 65536 + status.compHeight
        n[11] = status.layerCount.toLong(); n[12] = status.selectedCount.toLong()
        n[13] = status.state.toLong() * 65536 + status.lastError; n[14] = status.assetCount.toLong()
        n[15] = if (status.recoveryAvailable) 1 else 0
        val changed = !n.contentEquals(statusSig)
        if (changed) n.copyInto(statusSig)
        publish()
        return changed
    }

    /** Algo em curso que precisa do ritmo do vsync mesmo sem mudança no status. */
    private fun statusBusy(): Boolean = playing || scrubbing || gestureDepth > 0 || hudVisible || autosaving

    private fun startStatusLoop() {
        if (destroyed || !ready || statusLoop != null) return
        statusSlow = false
        statusIdleFrames = 0
        statusLoop = RenderLoop { frameTimeNanos ->
            if (!ready || exporter.state.preparing || preRenderPreparing || preExportPreparing) return@RenderLoop
            checkMemoryPressure()
            engine.readStatus(statusBuffer)
            status.readFrom(statusBuffer)
            val smooth = if (status.playing) engine.playheadPrecise() else Double.NaN
            if (!(smooth.isNaN() && playheadSmooth.isNaN()) && smooth != playheadSmooth) playheadSmooth = smooth
            updateIdle()
            publish()
            uiFrames++
            if (hudVisible) {
                // Quadro lento da UI: o Choreographer chamou mais de 1,5 vsync
                // depois do anterior (a thread principal ficou presa).
                if (lastUiFrameNs != 0L) {
                    val dt = frameTimeNanos - lastUiFrameNs
                    if (dt * 2 > vsyncNs * 3) uiSlowFrames++
                    if (dt > uiWorstFrameNs) uiWorstFrameNs = dt
                }
                lastUiFrameNs = frameTimeNanos
            } else {
                lastUiFrameNs = 0L
            }
            if (hudVisible && frameTimeNanos - lastPerfNs > 250_000_000L) {
                if (lastPerfNs != 0L) uiFps = uiFrames * 1e9f / (frameTimeNanos - lastPerfNs)
                uiFrames = 0
                lastPerfNs = frameTimeNanos
                engine.readPerf(perfBuffer)
                perf = PerfStats.read(perfBuffer)
                readAppMemory(frameTimeNanos)
            }
        }.also { it.start() }
    }

    /** HUD: memória do app a 4 Hz; a do sistema e os quadros lentos por janela de 1 s. */
    private fun readAppMemory(nowNs: Long) {
        val rt = Runtime.getRuntime()
        if (nowNs - lastSystemMemNs >= 1_000_000_000L) {
            val am = getApplication<Application>().getSystemService(android.content.Context.ACTIVITY_SERVICE) as? android.app.ActivityManager
            val mi = systemMem ?: android.app.ActivityManager.MemoryInfo().also { systemMem = it }
            am?.getMemoryInfo(mi)
            appMemory = appMemory.copy(
                systemAvailBytes = mi.availMem,
                systemTotalBytes = mi.totalMem,
                lowMemory = mi.lowMemory,
                uiSlowFrames = uiSlowFrames,
                uiWorstFrameMs = uiWorstFrameNs / 1e6f,
            )
            uiSlowFrames = 0
            uiWorstFrameNs = 0L
            lastSystemMemNs = nowNs
        }
        appMemory = appMemory.copy(
            nativeHeapBytes = android.os.Debug.getNativeHeapAllocatedSize(),
            javaHeapBytes = rt.totalMemory() - rt.freeMemory(),
        )
    }

    // --- Laço ocioso (fase 8D) ---------------------------------------------------
    //  Parado (sem tocar, sem scrub, sem gesto, nada mudando no motor), o laço
    //  deixa o vsync e lê o status 4×/s: o que o motor termina sozinho (miniatura,
    //  waveform, import) aparece em até 250 ms; qualquer comando acorda na hora.
    private var quietFrames = 0
    private var lastSignature = 0L

    private fun statusSignature(): Long {
        var h = status.modelRevision.toLong()
        h = h * 31 + status.playhead
        h = h * 31 + status.thumbnailGeneration
        h = h * 31 + status.duration
        h = h * 31 + status.previewWidth * 7919 + status.previewHeight
        h = h * 31 + (if (status.dirty) 1 else 0) + (if (status.canUndo) 2 else 0) + (if (status.canRedo) 4 else 0)
        h = h * 31 + status.state + status.lastError * 17
        h = h * 31 + status.previewBufferStatus
        return h
    }

    private fun updateIdle() {
        val loop = statusLoop ?: return
        // Scrub abandonado (gesto cancelado, tela trocada): o motor fecha o
        // dele sozinho, mas a flag daqui prendia a releitura do estado e o
        // cabeçote da timeline ("a timeline congela o preview"). Fecha PARADO,
        // como o motor: o dedo pode só estar parado na régua.
        if (scrubbing && System.nanoTime() - lastScrubStepNs > 1_500_000_000L) { scrubEnd(); pause() }
        val sig = statusSignature()
        val busy = status.playing || status.previewBufferStatus and Int.MIN_VALUE != 0 || scrubbing || gestureDepth > 0 || hudVisible || sig != lastSignature
        lastSignature = sig
        quietFrames = if (busy) 0 else quietFrames + 1
        if (busy) loop.wake() else if (quietFrames >= QUIET_FRAMES) loop.idleDelayMs = IDLE_POLL_MS
    }

    /** Volta ao vsync (um comando saiu: o resultado tem de aparecer no próximo quadro). */
    private fun wakeStatusLoop() {
        quietFrames = 0
        statusLoop?.wake()
    }

    private fun stopStatusLoop() {
        statusLoop?.stop()
        statusLoop = null
        statusSlow = false
    }

    // Até 300 quadros guardados (kPreviewCacheMaxFrames) = no máximo 300 trechos.
    private val previewBufferPairs = LongArray(600)
    private var lastPreviewAuxNs = 0L
    private var lastPreviewAuxRevision = -1
    private fun readPreviewBufferRanges(): List<PreviewBufferRange> {
        val count = engine.previewBufferRanges(previewBufferPairs).coerceIn(0, previewBufferPairs.size / 2)
        val previous = previewBufferRanges
        if (previous.size == count && previous.indices.all {
                previous[it].startFrame == previewBufferPairs[it * 2] && previous[it].endFrame == previewBufferPairs[it * 2 + 1]
            }) return previous
        return List(count) { PreviewBufferRange(previewBufferPairs[it * 2], previewBufferPairs[it * 2 + 1]) }
    }

    /** Muda a cada alteração do projeto, também nas que não aparecem na lista de camadas (transição de um corte). */
    var modelRevision by mutableIntStateOf(0)
        private set

    private fun publish() {
        val p = ProjectState(
            title = project.title,
            path = project.path,
            width = status.compWidth,
            height = status.compHeight,
            fps = if (status.compFps > 0f) status.compFps else project.fps,
            durationFrames = status.duration.toInt(),
            dirty = status.dirty,
            canUndo = status.canUndo,
            canRedo = status.canRedo,
        )
        if (p != project) project = p
        if (status.modelRevision != modelRevision) modelRevision = status.modelRevision
        if (pendingPlayhead == status.playhead.toInt() || android.os.SystemClock.uptimeMillis() >= pendingPlayheadUntil) pendingPlayhead = null
        if (!scrubbing && pendingPlayhead == null && status.playhead.toInt() != playhead) playhead = status.playhead.toInt()
        if (!playing || scrubbing) heldPlayhead = playhead   // o play começa do quadro certo
        if (status.playing != playing) playing = status.playing
        val scale = when {
            status.previewAuto -> "AUTO"
            status.previewDenominator <= 1 -> "FULL"
            else -> "1/${status.previewDenominator}"
        }
        // FPS diagnostics belong to PerfSnapshot. Updating this geometry state
        // for every floating-point FPS change invalidated the stage needlessly.
        // Keep the changing cache ranges separate from stage geometry, so eviction only redraws the timeline.
        // Cache ranges and AI activity are indicators, not frame geometry.
        // Poll at 5 Hz on both platforms instead of taking native locks at
        // every display vsync; edits still invalidate the indicators at once.
        val auxNow = System.nanoTime()
        if (status.modelRevision != lastPreviewAuxRevision || auxNow - lastPreviewAuxNs >= 200_000_000L) {
            previewBufferRanges = readPreviewBufferRanges()
            localAiActivity = engine.localAiStatus()
            updatePreRenderProgress()
            if (preRenderPanelOpen || preExport.running || preRenderProgress.complete || preExport.complete) refreshPreRenderPanel()
            lastPreviewAuxNs = auxNow
            lastPreviewAuxRevision = status.modelRevision
        }
        val pv = PreviewState(status.previewWidth, status.previewHeight, scale, bufferStatus = status.previewBufferStatus)
        if (pv != preview) preview = pv
        if (status.thumbnailGeneration != lastThumbGen) {
            lastThumbGen = status.thumbnailGeneration
            thumbnailGeneration = lastThumbGen
        }
        if (screen != Screen.Editor) return
        if (status.modelRevision != lastRevision) {
            lastRevision = status.modelRevision
            sceneSettingsRevision++
            lastDetailPlayhead = status.playhead.toInt()
            lastModelChangeNs = System.nanoTime()
            heldPlayhead = playhead
            refreshModel()
        } else if (status.playhead.toInt() != lastDetailPlayhead) {
            // Só o detalhe depende do playhead (valor animado, keyframe aqui).
            // Tocando, 10 leituras por segundo bastam para o inspetor: a cada
            // quadro eram ~15 consultas ao motor na main thread, cada uma no
            // mesmo lock que o render usa — era trepidação no preview. Parado
            // (scrub, passo, pausa), lê na hora.
            val now = System.nanoTime()
            if ((!playing && !scrubbing) || now - lastDetailNs >= DETAIL_PLAYBACK_NS) {
                // Optimistic UI seeking can already show the target before the
                // engine applies it. Track the native frame or the inspector
                // can remain at the previous frame indefinitely after seeking.
                lastDetailPlayhead = status.playhead.toInt()
                lastDetailNs = now
                detailPending = false
                heldPlayhead = playhead
                refreshDetail()
                // 1.1.4: tocando, os parâmetros dos efeitos (uma consulta por efeito e
                // a tradução de cada linha) saem a 5 Hz, como no iOS; o contorno do
                // palco segue o detalhe a 10 Hz. Parado, na hora.
                if ((!playing && !scrubbing) || now - lastEffectParamsNs >= EFFECT_PARAMS_PLAYBACK_NS) refreshEffectParams()
            } else if (detailPending) {
                detailPending = false
                refreshDetail()
            }
        } else if (detailPending) {
            // 0.5.3: um setter de controle contínuo pediu o detalhe (refreshDetailSoon).
            detailPending = false
            refreshDetail()
        }
        // Pausou entre duas leituras a 5 Hz: os parâmetros alcançam o quadro do detalhe.
        if (!playing && !scrubbing && effectParamsPlayhead != lastDetailPlayhead) refreshEffectParams()
        autosaveIfIdle()
    }
    private var lastDetailNs = 0L
    private var lastEffectParamsNs = 0L
    /** O quadro do detalhe quando os parâmetros dos efeitos foram lidos (-2 = nunca). */
    private var effectParamsPlayhead = -2

    /**
     * 0.5.3: releitura do detalhe pedida por um setter de controle contínuo (slider,
     * cor, digitação). Com o laço de status rodando, sai UMA vez no próximo quadro
     * do laço em vez de a cada evento de toque: eram ~20 consultas ao motor na
     * thread principal por evento, cada uma no lock que o render segura no preparo
     * do quadro, e o comando recém-enviado só é aplicado no quadro do motor, então
     * a leitura imediata devolvia o valor antigo. Sem laço, lê na hora como antes.
     */
    private var detailPending = false
    private fun refreshDetailSoon() {
        if (statusLoop?.isRunning == true) {
            detailPending = true
            wakeStatusLoop()
            return
        }
        refreshDetail()
    }

    // --- Autosave -------------------------------------------------------------
    //
    //  A A.01 só gravava ao ir para segundo plano; um processo morto em
    //  primeiro plano (queda, reinstalação, o sistema matando) perdia tudo
    //  desde a última gravação. O journal do motor ainda não está ligado, então
    //  o store grava o projeto quando ele está SUJO e PARADO: nenhum gesto
    //  aberto, sem tocar, sem scrub, [AUTOSAVE_IDLE_NS] depois da última
    //  mudança. Sem miniatura (é a parte cara); ela sai ao fechar e ao ir
    //  para segundo plano.
    private var lastModelChangeNs = 0L
    private var autosaving = false
    /** Última falha do autosave (código Errc); a mesma não é avisada de novo a cada tentativa. */
    private var lastAutosaveError = 0
    /** Depois de uma falha, espera mais antes de tentar de novo (disco cheio não some em 3 s). */
    private var autosaveRetryAfterNs = 0L
    private var unsavedSinceNs = 0L

    private fun autosaveIfIdle() {
        val now = System.nanoTime()
        if (!status.dirty) { unsavedSinceNs = 0L; return }
        if (unsavedSinceNs == 0L) unsavedSinceNs = now
        // Um gesto aberto há muito tempo sem mudar nada é um begin/end
        // desemparelhado (painel fechado no meio do arrasto): não pode
        // bloquear o autosave para sempre — a reinstalação/queda perdia tudo.
        val staleGesture = gestureDepth > 0 && now - lastModelChangeNs > STALE_GESTURE_NS
        if (autosaving || playing || scrubbing || (gestureDepth > 0 && !staleGesture) || exporter.busy) return
        // Small repeated edits should still get a checkpoint between gestures.
        if ((now - lastModelChangeNs < AUTOSAVE_IDLE_NS && now - unsavedSinceNs < 30_000_000_000L) ||
            now < autosaveRetryAfterNs) return
        val path = project.path ?: return
        autosaving = true
        viewModelScope.launch {
            // Tudo fora da main: o motor copia o modelo sob o lock (encode, ms) e
            // grava sem ele (fsync). A main só dispara e recebe o código.
            val code = withContext(Dispatchers.IO) { engine.autosaveProject() }
            autosaving = false
            if (project.path != path) return@launch
            if (code != 0) {
                autosaveRetryAfterNs = System.nanoTime() + AUTOSAVE_RETRY_NS
                if (code != lastAutosaveError) errorMessage = appText(R.string.msg_salvamento_automatico_falhou, humanError(code))
            } else {
                autosaveRetryAfterNs = 0L
                unsavedSinceNs = System.nanoTime()
                homeCardStale = true   // o autosave não refaz capa/sidecar; sair do editor refaz
                // Projeto novo ainda sem ficha: o app morto antes de sair do editor
                // deixava o cartão da Home sem medida nem capa ("16:9 · 30 fps").
                // O `exists` também fora da main (disco lento em aparelho de entrada).
                val missingCard = withContext(Dispatchers.IO) { !File(path + META_SUFFIX).exists() }
                if (missingCard) withContext(Dispatchers.IO) { writeHomeCard(path, withThumbnail = false) }
                homeCardStale = true
            }
            lastAutosaveError = code
        }
    }

    /** 1.1.4: quando rodou o último [refreshModel] completo (fora do modo leve do gesto). */
    private var lastFullModelNs = 0L
    /** Comando de legenda (aba Legendas, borda do bloco na timeline): relê a faixa mesmo no meio de um gesto. */
    private var captionsStale = true
    /** O JSON das faixas já lido; igual = nada a interpretar de novo. */
    private var captionTracksRaw: String? = null
    private var captionTracksGeneration = 0

    /** Algum gesto contínuo (arrasto, slider) aberto agora. */
    internal val gestureActive: Boolean get() = gestureDepth > 0

    /** 18/12/2026: ids de [layers] (refeito só quando a lista troca). */
    private var aliveOf: List<LayerRow>? = null
    private var aliveIds: Set<Long> = emptySet()
    /** `Engine::content_revision` da última releitura do modelo. */
    private var lastContentRevision = -2L

    /**
     * Relê tudo o que depende do modelo. Barato: dezenas de linhas POD.
     *
     * 1.1.4 ("lento demais" no Moto g52): dentro de um gesto o laço chama isto a
     * cada quadro em que a revisão anda (todo passo do arrasto), e cada consulta
     * espera o lock do modelo que o render segura no preparo do quadro. No modo
     * leve o que um gesto não muda fica de fora: modo da interface, modo de
     * edição, tímidas, âncora da faixa principal, profundidade/nome da
     * composição, o JSON das legendas (salvo um comando de legenda no próprio
     * gesto) e os nomes das marcas (só se as marcas mudaram de lugar). Camadas,
     * timeline, keyframes, grupos abertos, ambiente, composição, detalhe e
     * efeitos seguem a cada quadro, como antes. Uma releitura completa ainda sai
     * a cada [GESTURE_FULL_REFRESH_NS] (gesto desemparelhado não prende nada) e
     * no fim do gesto (`endGesture` → `refreshNow`). O iOS faz o mesmo.
     */
    private fun refreshModel() {
        val now = System.nanoTime()
        // A rajada de digitação (`textEditing`) também abre um gesto, mas não é arrasto: lê tudo.
        val light = gestureDepth > 0 && !textEditing && now - lastFullModelNs < GESTURE_FULL_REFRESH_NS
        if (!light) lastFullModelNs = now
        detailPending = false   // o refreshDetail() do fim desta função já cobre o pedido
        if (!light) {
            val mode = engine.projectUiMode()
            if (mode != uiMode) syncNewLayerSeconds(mode)
            uiMode = mode
            // AUREACUT: a trilha principal existe e os cortes estão em ordem antes de a tela ler (EngineCut.cpp).
            // No meio de uma importação não: o primeiro arquivo viraria a trilha antes de o lote entrar em ordem.
            if (mode == UI_MODE_CUT && activeImports == 0) engine.cutPrepare()
        }
        val fresh = readLayers()
        if (!LayerRow.sameRows(layers, fresh)) layers = fresh
        if (!light || captionsStale) refreshCaptionTracks()
        refreshMarkers(labels = !light)
        refreshAeTimeline()   // timeline do AE: marcas de camada e área de trabalho
        if (!light) {
            editMode = engine.editMode()
            hideShy = engine.hideShy()
            // Bug #6: a composição mudou por fora do abrir/fechar (desfazer com o grupo
            // aberto, "Tirar do grupo"): os ids de camada da outra composição não
            // valem aqui — a seleção, as trilhas abertas e as miniaturas recomeçam.
            val depth = engine.precompDepth()
            if (depth != precompDepth) onCompositionSwitched()
            precompDepth = depth
        }
        run {
            val out = FloatArray(6)
            if (engine.queryEnvironment(out)) environment = out.toList()
        }
        if (!light) compositionName = if (precompDepth > 0) engine.compositionName() else ""
        engine.queryMotionBlurSettings()?.let { settings ->
            compMotionBlur = settings.enabled
            shutterAngle = settings.angle
            shutterPhase = settings.phase
            motionBlurSamples = settings.samples
            motionBlurAdaptiveLimit = settings.adaptiveLimit
            motionBlurPreviewSamples = settings.previewSamples
            motionBlurVector = settings.vectorBlur
        }
        selectCreatedAfter?.let { before ->
            val created = layers.map { it.id }.filter { it !in before }
            if (created.isNotEmpty()) {
                selectCreatedAfter = null
                selection = LinkedHashSet(created)
                engine.setSelection(selection.toLongArray())
            }
        }
        resolvePendingSplit()
        // 18/12/2026: o conjunto de ids só é refeito quando a lista de camadas muda.
        if (selection.isNotEmpty()) {
            if (aliveOf !== layers) {
                aliveIds = layers.mapTo(HashSet(layers.size * 2)) { it.id }
                aliveOf = layers
            }
            val alive = aliveIds
            if (!alive.containsAll(selection)) {
                selection = selection.filter { it in alive }.toCollection(LinkedHashSet())
                engine.setSelection(selection.toLongArray())
            }
        }
        // Só as camadas cujos keyframes mudaram vêm do motor; o mapa só troca se algum mudou.
        val keysChanged = readAllKeyframes()
        if (keysChanged) keyframes = keySnapshot.map
        // 18/12/2026: `curveRevision` refaz os painéis que consultam o motor (material,
        // partes do 3D, pinos, curvas). Fora de um gesto sobe sempre, como antes; no
        // meio de um, só quando o conteúdo mudou (o arrasto do transform não muda) ou
        // algum keyframe mudou. O fim do gesto e a releitura completa de 1 s sobem.
        val content = engine.contentRevision()
        if (!light || keysChanged || content < 0L || content != lastContentRevision) curveRevision++
        lastContentRevision = content
        validateKeySelection()
        refreshGroupRows()
        refreshComposition()
        refreshDetail()
        revalidateSelectedKeyframe()
        // 18/12/2026: no gesto de UM slider de efeito, só esse efeito é relido; a
        // pilha inteira (e os outros efeitos) volta a ser lida no fim do gesto.
        val touched = gestureEffect
        if (light && touched >= 0 && gestureEffectLayer == primary && refreshTouchedEffect(touched)) return
        refreshEffects()
    }

    /** Efeito que o gesto aberto mexe (−1 = nenhum; −2 = mais de um). */
    private var gestureEffect = -1
    private var gestureEffectLayer = 0L

    private fun noteGestureEffect(layer: Long, effect: Int) {
        if (gestureDepth <= 0) return
        gestureEffect = when (gestureEffect) {
            -1 -> effect.also { gestureEffectLayer = layer }
            effect -> if (gestureEffectLayer == layer) effect else -2
            else -> -2
        }
    }

    /** Relê só os parâmetros de [effectId]; false = não dá (o chamador relê a pilha). */
    private fun refreshTouchedEffect(effectId: Int): Boolean {
        val id = primary ?: return false
        val current = effectParams
        val row = effects.firstOrNull { it.effectId == effectId } ?: decorations.firstOrNull { it.effectId == effectId } ?: return false
        if (!current.containsKey(effectId)) return false
        lastEffectParamsNs = System.nanoTime()
        effectParamsPlayhead = lastDetailPlayhead
        val res = AppText.resources(getApplication())
        val fresh = localizeEffectParams(res, row.typeId, readEffectParams(id, effectId))
        if (fresh == current[effectId]) return true
        effectParams = LinkedHashMap(current).apply { put(effectId, fresh) }
        return true
    }

    /**
     * 1.1.4: o JSON das faixas traz todos os blocos e todas as palavras; ler e
     * interpretar a cada revisão (org.json na main thread) travava o arrasto em
     * projeto legendado. Mesmo texto = nada a fazer; texto grande é interpretado
     * fora da main e só a leitura mais nova é publicada.
     */
    private fun refreshCaptionTracks() {
        captionsStale = false
        val raw = engine.captionTracks()
        if (raw == captionTracksRaw) return
        captionTracksRaw = raw
        val generation = ++captionTracksGeneration
        if (raw.length < CAPTION_PARSE_INLINE_CHARS) {
            captionTracks = com.aurea.aurea.captions.parseCaptionTracks(raw)
            return
        }
        viewModelScope.launch {
            val parsed = withContext(Dispatchers.Default) { com.aurea.aurea.captions.parseCaptionTracks(raw) }
            if (generation == captionTracksGeneration && !destroyed) captionTracks = parsed
        }
    }

    private fun readLayers(): List<LayerRow> {
        while (true) {
            val n = max(0, engine.queryLayers(layerBuffer, layerCapacity, nameBlob))
            // Cheio = pode haver mais: dobra e pergunta de novo. Nomes perto do fim
            // do blob (o motor pula o que não cabe) também dobram o blob.
            var used = 0
            var namesFull = false
            for (i in 0 until n) {
                val b = i * PodLayout.LAYER_ROW_BYTES
                used = max(used, layerBuffer.getInt(b + PodLayout.LAYER_OFF_NAME_OFFSET) + layerBuffer.getInt(b + PodLayout.LAYER_OFF_NAME_LENGTH))
                namesFull = namesFull || layerBuffer.getInt(b + PodLayout.LAYER_OFF_RESERVED0) and PodLayout.LAYER_NAME_BUFFER_FULL != 0
            }
            val full = n >= layerCapacity
            if (!full && (!namesFull || nameBlob.capacity() >= MAX_LAYER_NAME_BUFFER)) {
                layerNameSnapshot = snapshotLayerNames(nameBlob, used, layerNameSnapshot)
                return List(n) { LayerRow.read(layerBuffer, it, layerNameSnapshot) }
            }
            if (full) {
                layerCapacity *= 2
                layerBuffer = directBuffer(layerCapacity * PodLayout.LAYER_ROW_BYTES)
            }
            if (namesFull && nameBlob.capacity() < MAX_LAYER_NAME_BUFFER) nameBlob = directBuffer(nameBlob.capacity() * 2)
        }
    }

    private fun snapshotLayerNames(blob: ByteBuffer, used: Int, previous: ByteBuffer? = null): ByteBuffer {
        if (previous != null && previous.capacity() == used && (0 until used).all { previous.get(it) == blob.get(it) }) return previous
        val bytes = ByteArray(used)
        blob.duplicate().get(bytes)
        return ByteBuffer.wrap(bytes).asReadOnlyBuffer()
    }

    private val keyInfo = LongArray(2)

    /**
     * 18/12/2026 (otimização geral): o motor guarda uma revisão por camada e só
     * manda as linhas das que mudaram desde a última leitura. Arrastar o que não
     * tem keyframe não lê nada (a revisão é a mesma); arrastar uma camada animada
     * lê só ela. Devolve se o mapa mudou.
     */
    private fun readAllKeyframes(): Boolean {
        var since = keySnapshot.revision
        while (true) {
            val total = engine.queryKeyframesSince(since, keyIndex, keyIndexCapacity, allKeys, allKeysCapacity, keyInfo)
            if (total < 0) return readAllKeyframesFull()   // biblioteca nativa sem a função nova
            val revision = keyInfo[0]
            val count = keyInfo[1].toInt()
            if (since != 0L && revision == since) return false
            if (count <= keyIndexCapacity && total <= allKeysCapacity) {
                val changed = keySnapshot.updateDelta(keyIndex, count, allKeys, revision)
                if (changed != null) return changed
                since = 0L   // faltou a lista de antes de alguma camada: relê todas
                continue
            }
            if (count > keyIndexCapacity) {
                while (keyIndexCapacity < count) keyIndexCapacity *= 2
                keyIndex = directBuffer(keyIndexCapacity * KeyframeSnapshot.INDEX_BYTES)
            }
            if (total > allKeysCapacity) {
                while (allKeysCapacity < total) allKeysCapacity *= 2
                allKeys = directBuffer(allKeysCapacity * PodLayout.KEYFRAME_ROW_BYTES)
            }
        }
    }

    /** Keyframes de todas as camadas numa consulta; devolve se o mapa mudou. */
    private fun readAllKeyframesFull(): Boolean {
        while (true) {
            val r = engine.queryAllKeyframes(keyIndex, keyIndexCapacity, allKeys, allKeysCapacity)
            val count = (r ushr 32).toInt()
            val total = (r and 0xFFFFFFFFL).toInt()
            if (count <= keyIndexCapacity && total <= allKeysCapacity) return keySnapshot.update(keyIndex, count, allKeys)
            if (count > keyIndexCapacity) {
                while (keyIndexCapacity < count) keyIndexCapacity *= 2
                keyIndex = directBuffer(keyIndexCapacity * KeyframeSnapshot.INDEX_BYTES)
            }
            if (total > allKeysCapacity) {
                while (allKeysCapacity < total) allKeysCapacity *= 2
                allKeys = directBuffer(allKeysCapacity * PodLayout.KEYFRAME_ROW_BYTES)
            }
        }
    }

    private var inlineKeys by mutableStateOf<List<KeyframeRow>>(emptyList())
    fun keysForLayer(layer: Long?): List<KeyframeRow>? = when {
        layer == null -> null
        groupInnerSelection?.second == layer -> inlineKeys
        else -> keyframes[layer]
    }

    private fun refreshInlineKeys() {
        val target = groupInnerSelection
        if (target == null) { if (inlineKeys.isNotEmpty()) inlineKeys = emptyList(); return }
        val count = groupInnerRows[target.first]?.firstOrNull { it.row.id == target.second }?.row?.keyframeCount ?: 0
        val capacity = maxOf(1, count)
        val buffer = directBuffer(capacity * PodLayout.KEYFRAME_ROW_BYTES)
        val written = engine.queryKeyframes(target.second, buffer, capacity)
        val fresh = List(written) { KeyframeRow.read(buffer, it) }
        if (fresh != inlineKeys) inlineKeys = fresh
    }

    private fun refreshSceneGizmo(id: Long?) {
        gizmo = same(gizmo, if (id != null && groupInnerSelection == null) {
            val out = FloatArray(8)
            // Girar/escala editam os eixos da PRÓPRIA camada: o gizmo mostra os locais.
            val localAxes = gizmoLocalSpace || gizmoTool != GIZMO_MOVE
            // Forma 3D com uma parte escolhida: o gizmo é o DELA (origem no centro da parte).
            val part = shapePartOf(id)
            if (part >= 0 && engine.queryShape3dPartGizmo(id, part, GIZMO_LENGTH, out, localAxes)) out
            else if (engine.queryGizmo(id, GIZMO_LENGTH, out, localAxes)) out else null
        } else {
            null
        })
    }

    private fun refreshDetail() {
        val id = primary
        refreshInlineKeys()
        detail = if (id != null && engine.queryLayerDetail(id, detailBuffer)) readDetailIfChanged() else null
        expressions = if (id != null) engine.queryExpressions(id) else emptyList()
        refreshSceneGizmo(id)
        particles = if (id != null && detail?.kind == com.aurea.aurea.ui.theme.LayerType.Particles.kind) {
            // Um valor por ParticleParam (o JNI recusa array menor que o contrato).
            val out = FloatArray(PARTICLE_PARAM_COUNT)
            if (engine.queryParticles(id, out)) out.toList() else null
        } else {
            null
        }
        refreshObjectEnvironment()
        refreshParticleLinks(id)
        cameraLens = if (id != null && detail?.kind == com.aurea.aurea.ui.theme.LayerType.Camera.kind) {
            engine.cameraLens(id)?.let { novo -> if (cameraLens?.contentEquals(novo) == true) cameraLens else novo }
        } else {
            null
        }
        timeRemap = if (id != null && detail?.timeRemap == true) {
            val out = FloatArray(5 + 7 * 64)
            val n = engine.queryTimeRemap(id, out)
            same(timeRemap, if (n >= 5) out.copyOf(n) else null)
        } else {
            null
        }
        speedCurve = if (id != null && (detail?.kind == com.aurea.aurea.ui.theme.LayerType.Video.kind || detail?.kind == com.aurea.aurea.ui.theme.LayerType.Audio.kind)) {
            val out = FloatArray(8 + SPEED_GRAPH_SAMPLES + 3 * 128)
            val n = engine.querySpeedCurve(id, SPEED_GRAPH_SAMPLES, out)
            same(speedCurve, if (n >= 8) out.copyOf(n) else null)
        } else {
            null
        }
        // Receita pendente de OUTRA camada (a seleção mudou no meio do arrasto):
        // vai para a dona agora, antes de `text3d` passar a ser a da nova.
        if (text3dPending && text3dPendingLayer != 0L && text3dPendingLayer != id) {
            typingHandler.removeCallbacks(applyText3d); text3dLazyPosted = false
            text3dPending = false
            text3d?.takeIf { it.content.isNotBlank() }?.let { reportText3D(engine.setText3d(text3dPendingLayer, it.content, it.toFields(), it.fontPath)) }
        }
        text3d = text3dAfterRefresh(text3dPending, text3dPendingLayer, id, text3d) {
            if (id != null && detail?.kind == com.aurea.aurea.ui.theme.LayerType.Model3D.kind) {
                val f = FloatArray(Text3DInfo.FIELDS)
                engine.queryText3d(id, f)?.let { novo -> Text3DInfo.of(novo, f, engine.queryText3dFont(id)).takeIf { !it.sameAs(text3d) } ?: text3d }
            } else {
                null
            }
        }
        if (image3dPending && image3dPendingLayer != 0L && image3dPendingLayer != id) {
            typingHandler.removeCallbacks(applyImage3d)
            image3dPending = false
            image3d?.let { reportText3D(engine.setImage3d(image3dPendingLayer, it)) }
        }
        image3d = text3dAfterRefresh(image3dPending, image3dPendingLayer, id, image3d) {
            if (id != null && detail?.kind == com.aurea.aurea.ui.theme.LayerType.Model3D.kind) {
                val f = FloatArray(Image3DField.COUNT)
                if (engine.queryImage3d(id, f)) (f.takeIf { !it.contentEquals(image3d) } ?: image3d) else null
            } else {
                null
            }
        }
        terrain.refresh(id, detail?.kind == com.aurea.aurea.ui.theme.LayerType.Model3D.kind)
        refreshShape3d(id)
        refreshRigPose(id)
        modelShadows = if (id != null && detail?.kind == com.aurea.aurea.ui.theme.LayerType.Model3D.kind) {
            val sh = FloatArray(2)
            if (engine.queryModelShadows(id, sh)) (sh[0] >= 0.5f) to (sh[1] >= 0.5f) else null
        } else {
            null
        }
        modelInterior = if (id != null && detail?.kind == com.aurea.aurea.ui.theme.LayerType.Model3D.kind) {
            engine.queryModelInterior(id).takeIf { it >= 0 }?.let { it == 1 }
        } else {
            null
        }
        if (id != null && detail?.kind == com.aurea.aurea.ui.theme.LayerType.Text.kind) {
            refreshTextFont()
            // 21: ordem preenchimento/contorno (v70); 22: mistura entre caracteres ("Mais opções" do animador).
            val st = FloatArray(22)
            textStyle = same(textStyle, if (engine.queryTextStyle(id, st)) st else null)
            val dyn = engine.queryTextDynamic(id)
            if (dyn == null || textDynamic == null || !dyn.contentEquals(textDynamic)) textDynamic = dyn
            val tex = engine.queryTextTexture(id)
            if (tex == null || textTexture == null || !tex.contentEquals(textTexture)) textTexture = tex
        } else {
            textFont = null
            textStyle = null
            textDynamic = null
            textTexture = null
        }
        val anim = if (id != null && (detail?.kind == com.aurea.aurea.ui.theme.LayerType.Text.kind || text3d != null)) {
            engine.queryTextAnimators(id)?.let { a -> List(a.size / 40) { i -> a.copyOfRange(i * 40, i * 40 + 40) } } ?: emptyList()
        } else emptyList()
        val oldAnimators = textAnimators
        if (anim.size != oldAnimators.size || anim.indices.any { !anim[it].contentEquals(oldAnimators[it]) }) textAnimators = anim
        // Animadores de camada (qualquer tipo), comprimento do desfoque e escopo.
        if (id != null) {
            val la = engine.queryLayerAnimators(id)?.let { a -> val n = AureaEngine.LAYER_ANIM_FLOATS; List(a.size / n) { i -> a.copyOfRange(i * n, i * n + n) } } ?: emptyList()
            val oldLa = layerAnimators
            if (la.size != oldLa.size || la.indices.any { !la[it].contentEquals(oldLa[it]) }) layerAnimators = la
            layerMotionBlurLength = engine.queryLayerMotionBlurLength(id)
            adjustmentScope = engine.queryAdjustmentScope(id)
            adjustmentTargets = if (adjustmentScope == 2) engine.queryAdjustmentTargets(id).toSet() else emptySet()
            groupCameraPassThrough = engine.queryGroupCameraPassThrough(id)
            layerAcceptsLights = engine.queryLayerAcceptsLights(id)
        } else {
            layerAnimators = emptyList()
            groupCameraPassThrough = -1
            layerAcceptsLights = -1
        }
        shapeParams = same(shapeParams, if (id != null && detail?.kind == com.aurea.aurea.ui.theme.LayerType.Shape.kind && !isVectorLayer) engine.queryShapeParams(id) else null)
        // Omega aparência: o preenchimento (cor animável/degradê) no cabeçote.
        shapeFill = same(shapeFill, if (id != null && detail?.kind == com.aurea.aurea.ui.theme.LayerType.Shape.kind && !isVectorLayer) engine.queryShapeFill(id) else null)
        textDetail = if (id != null && detail?.kind == com.aurea.aurea.ui.theme.LayerType.Text.kind) {
            engine.queryText(id, textFloats)?.let { com.aurea.aurea.engine.TextDetail.of(it, textFloats) }
        } else {
            null
        }
        refreshMasks()
        val tp = if (id != null && detail?.kind == com.aurea.aurea.ui.theme.LayerType.Text.kind) engine.queryTextPath(id) else null
        if (!(tp === textPath || (tp != null && textPath?.contentEquals(tp) == true))) textPath = tp
        refreshVector()
        refreshSelectionDetails(id)
    }

    private fun refreshSelectionDetails(primaryId: Long?) {
        val chosen = selection
        if (chosen.size <= 1) {
            if (selectionDetails.isNotEmpty()) selectionDetails = emptyMap()
            return
        }
        // 18/12/2026: as outras escolhidas numa consulta só (um lock); quem não mudou
        // byte a byte fica com o MESMO objeto, e o mapa só troca se algo mudou.
        val ids = LongArray(chosen.size - (if (primaryId != null && primaryId in chosen) 1 else 0))
        var k = 0
        for (layer in chosen) if (layer != primaryId && k < ids.size) ids[k++] = layer
        val old = selectionDetails
        val next = HashMap<Long, LayerDetail>(ids.size * 2)
        var changed = old.size != ids.size
        if (!readDetails(ids) { _, layer, buffer, offset ->
                val prev = old[layer]
                val raw = selectionRaw[layer]
                val same = prev != null && raw != null && sameBytes(buffer, offset, raw)
                val d = if (same && prev != null) prev else {
                    val bytes = raw ?: ByteArray(LayerDetail.BYTES).also { selectionRaw[layer] = it }
                    copyBytes(buffer, offset, bytes)
                    LayerDetail.read(sliceAt(buffer, offset))
                }
                if (d !== prev) changed = true
                next[layer] = d
            }) {
            for (layer in ids) detailOf(layer)?.let { next[layer] = it }
            changed = true
        }
        if (selectionRaw.size > next.size * 2 + 8) selectionRaw.keys.retainAll(next.keys)
        if (changed || next.size != old.size) selectionDetails = next
    }

    /** Bytes crus do último detalhe de cada camada do lote (para não refazer o objeto). */
    private val selectionRaw = HashMap<Long, ByteArray>()
    private var detailsBuffer = directBuffer(LayerDetail.BYTES * 8)

    /**
     * `queryLayerDetails`: um lock e uma travessia para várias camadas. [each]
     * recebe (posição, id, buffer, offset) das que existem. false = a função
     * nativa não existe (o chamador lê uma por uma).
     */
    private inline fun readDetails(ids: LongArray, each: (Int, Long, ByteBuffer, Int) -> Unit): Boolean {
        if (ids.isEmpty()) return true
        val need = ids.size * LayerDetail.BYTES
        if (detailsBuffer.capacity() < need) detailsBuffer = directBuffer(maxOf(need, detailsBuffer.capacity() * 2))
        if (engine.queryLayerDetails(ids, detailsBuffer) < 0) return false
        for (i in ids.indices) {
            val offset = i * LayerDetail.BYTES
            if (detailsBuffer.getLong(offset) == 0L) continue   // não existe
            each(i, ids[i], detailsBuffer, offset)
        }
        return true
    }

    private fun sliceAt(buffer: ByteBuffer, offset: Int): ByteBuffer =
        buffer.duplicate().apply { position(offset); limit(offset + LayerDetail.BYTES) }.slice().order(buffer.order())

    private fun sameBytes(buffer: ByteBuffer, offset: Int, raw: ByteArray): Boolean {
        for (j in raw.indices) if (buffer.get(offset + j) != raw[j]) return false
        return true
    }

    private fun copyBytes(buffer: ByteBuffer, offset: Int, out: ByteArray) {
        for (j in out.indices) out[j] = buffer.get(offset + j)
    }

    /**
     * Detalhe de várias camadas numa consulta (o mover em grupo do palco). Só
     * as que existem entram no mapa.
     */
    internal fun queryDetails(ids: Collection<Long>): Map<Long, LayerDetail> {
        val array = ids.toLongArray()
        val out = HashMap<Long, LayerDetail>(array.size * 2)
        if (!readDetails(array) { _, layer, buffer, offset -> out[layer] = LayerDetail.read(sliceAt(buffer, offset)) }) {
            for (layer in array) detailOf(layer)?.let { out[layer] = it }
        }
        return out
    }

    /**
     * Toque no palco (`Engine::hit_test_layers`): a camada de cima no ponto (px
     * da composição) com a regra de sempre — visível, não é áudio, no tempo do
     * cabeçote, opacidade > 1 % — numa consulta só. Sem acerto com [slack] e
     * [fallbackSlack] ≥ 0, tenta de novo com ela. `only` restringe às camadas
     * dadas. Devolve 0 quando nada foi tocado e null quando a função nativa
     * não existe (o palco usa a conta antiga).
     */
    internal fun hitTestStage(
        x: Float, y: Float, slack: Float, fallbackSlack: Float,
        includeLocked: Boolean, ignoreOpacity: Boolean, only: Collection<Long>?,
    ): Long? {
        val flags = (if (includeLocked) 1 else 0) or (if (ignoreOpacity) 2 else 0)
        return engine.hitTestLayers(x, y, slack, fallbackSlack, playhead, flags, only?.toLongArray())
    }

    // --- Releitura sem escrita à toa (fase 8D) ----------------------------------
    //  Arrays e o detalhe (que tem arrays dentro) nunca comparam iguais no
    //  estado do Compose: cada releitura — a cada quadro tocando, a cada
    //  revisão do modelo — invalidava quem os lê mesmo sem mudar nada. Aqui o
    //  valor velho volta quando o conteúdo é o mesmo.
    private val detailRaw = ByteArray(LayerDetail.BYTES)
    private var detailRawOf: LayerDetail? = null

    private fun readDetailIfChanged(): LayerDetail {
        val cur = detail
        var same = cur != null && cur === detailRawOf
        for (i in detailRaw.indices) {
            val b = detailBuffer.get(i)
            if (b != detailRaw[i]) {
                same = false
                detailRaw[i] = b
            }
        }
        if (same) return cur!!
        return LayerDetail.read(detailBuffer).also { detailRawOf = it }
    }

    private fun same(old: FloatArray?, new: FloatArray?): FloatArray? =
        if (old != null && new != null && old.contentEquals(new)) old else new

    // --- Camada vetorial (Fase 7D) -----------------------------------------------
    /** Ferramenta do palco: 0 normal, 1 pontos (editar caminho), 2 mão livre. */
    var vectorTool by mutableIntStateOf(0)
        private set
    /** Documento da camada vetorial principal (nulo = não é vetorial). */
    var vectorDoc by mutableStateOf<com.aurea.aurea.engine.VectorDoc?>(null)
        private set
    var vectorGroup by mutableIntStateOf(0)
        private set
    var vectorPath by mutableIntStateOf(0)
        private set
    /** Caminho escolhido no cabeçote (com a afim para a composição). */
    var vectorPathAt by mutableStateOf<com.aurea.aurea.engine.VPathAt?>(null)
        private set
    /** Valores animáveis do grupo no cabeçote + bits animados + bits com keyframe. */
    var vectorParams by mutableStateOf<FloatArray?>(null)
        private set
    /** Operadores de caminho do grupo no cabeçote (VParam.MOD_FLOATS por operador). */
    var vectorModifiers by mutableStateOf<FloatArray?>(null)
        private set
    /** Ponto escolhido no modo de pontos (−1 = nenhum). */
    var vectorPoint by mutableIntStateOf(-1)
    /** Texto no caminho da camada de texto: [guia, bits da margem, perpendicular, invertido]. */
    var textPath by mutableStateOf<LongArray?>(null)
        private set
    /** Camada que recebe os traços seguintes da mão livre (0 = cria uma). */
    private var freehandLayer = 0L

    val isVectorLayer: Boolean
        get() = detail?.let { it.kind == com.aurea.aurea.ui.theme.LayerType.Shape.kind && (it.shapeTypePoints and 0xFFFF) == VECTOR_SHAPE_TYPE } == true

    private fun refreshVector() {
        val id = primary
        if (id == null || !isVectorLayer) {
            vectorDoc = null
            vectorPathAt = null
            vectorParams = null
            vectorModifiers = null
            if (vectorTool == 1) vectorTool = 0
            return
        }
        val doc = com.aurea.aurea.engine.VectorDoc.decode(engine.vectorDocument(id), engine.vectorGroupNames(id))
        vectorDoc = doc
        val groups = doc?.groups?.size ?: 0
        if (vectorGroup >= groups) vectorGroup = max(0, groups - 1)
        val paths = doc?.groups?.getOrNull(vectorGroup)?.paths?.size ?: 0
        if (vectorPath >= paths) vectorPath = max(0, paths - 1)
        vectorPathAt = if (paths > 0) com.aurea.aurea.engine.VPathAt.of(engine.vectorPathAt(id, vectorGroup, vectorPath)) else null
        val n = vectorPathAt?.path?.v?.size ?: 0
        if (vectorPoint >= n) vectorPoint = -1
        vectorParams = if (groups > 0) engine.queryVectorParams(id, vectorGroup) else null
        vectorModifiers = if (groups > 0) engine.queryVectorModifiers(id, vectorGroup) else null
    }

    /** "Desenho vetorial" (preset 0, entra no modo de pontos) e formas paramétricas (1..4). */
    fun addVectorLayer(preset: Int): Long {
        val id = engine.addVectorLayer(preset)
        if (id < 0) {
            errorMessage = appText(R.string.msg_nao_foi_possivel_criar_a_camada, -id)
            return -1
        }
        refreshNow()
        vectorGroup = 0
        vectorPath = 0
        vectorPoint = -1
        select(id)
        // Omega conteúdo (área 06, P0-7): vetor sem pontos abre o Editar pontos.
        if (preset == 0) contentEditorRequest = ContentEditorRequest.EditPoints
        return id
    }

    fun chooseVectorTool(tool: Int) {
        // Omega conteúdo (área 06): "Mão livre" cria a camada de desenho e abre o
        // editor de desenho (caneta, pincel, preencher, borracha).
        if (tool == 2) { startDrawing(); return }
        vectorTool = if (tool == 1 && !isVectorLayer) 0 else tool
        vectorPoint = -1
    }

    fun selectVectorPath(group: Int, path: Int) {
        vectorGroup = max(0, group)
        vectorPath = max(0, path)
        vectorPoint = -1
        refreshVector()
    }

    /** Muda uma cópia do documento e devolve ao motor. `continuing` = meio de um arrasto (mesmo passo de desfazer). */
    fun editVectorDoc(continuing: Boolean = false, change: (com.aurea.aurea.engine.VectorDoc) -> Unit) {
        val id = primary ?: return
        val doc = vectorDoc?.copyDeep() ?: return
        change(doc)
        engine.setVectorDocument(id, doc.encode(), doc.names(), continuing)
        refreshVector()
    }

    // --- Lote X do AE: árvore de formas (só o painel do Aurea PC chama) -----------
    /** Muda a cada edição da árvore: o painel do PC relê as linhas. */
    var vectorTreeRevision by mutableStateOf(0)
        private set

    /** As linhas da árvore da camada escolhida (Engine::vector_tree) e os nomes dos grupos, na ordem das linhas de grupo. */
    fun vectorTreeRows(): Pair<FloatArray, List<String>>? {
        val id = primary ?: return null
        val rows = engine.vectorTree(id) ?: return null
        return rows to (engine.vectorTreeNames(id)?.split('\n') ?: emptyList())
    }

    fun editPrecompControl(group: Long, target: Long, kind: Int, operation: Int, text: String, rgba: FloatArray): Boolean {
        if (!engine.editPrecompControl(group, target, kind, operation, text, rgba)) return false
        refreshNow()
        return true
    }
    fun precompControls(group: Long): Array<String> = engine.precompControls(group)
    fun exportSourceIssues(): Array<String> = engine.exportSourceIssues()

    /** Edita a árvore (Engine::vector_tree_edit). `path` = o grupo dono, do primeiro nível até ele. */
    fun editVectorTree(path: IntArray, op: Int, a: Int = 0, b: Int = 0, c: Int = 0, values: FloatArray? = null,
        name: String? = null, continuing: Boolean = false): Boolean {
        val id = primary ?: return false
        val ok = engine.vectorTreeEdit(id, path, op, a, b, c, values, name, continuing)
        refreshVector()
        vectorTreeRevision++
        return ok
    }

    /** Edita o grupo escolhido. */
    fun editVectorGroup(continuing: Boolean = false, change: (com.aurea.aurea.engine.VGroup) -> Unit) {
        val g = vectorGroup
        editVectorDoc(continuing) { d -> d.groups.getOrNull(g)?.let(change) }
    }

    /** Forma do caminho escolhido (com keyframes de forma: grava no cabeçote). */
    fun setVectorPathShape(path: com.aurea.aurea.engine.VBezier, continuing: Boolean) {
        val id = primary ?: return
        engine.setVectorPath(id, vectorGroup, vectorPath, path.toArray(), continuing)
        refreshVector()
    }

    /** 0.5.0: ◆ da máscara com pontos escolhidos no laço. */
    fun toggleMaskPointsKey(mask: Int, points: Collection<Int>) {
        val id = primary ?: return
        if (engine.toggleMaskPathPointsKey(id, mask, points.toIntArray())) refreshNow()
    }

    /** 0.5.0: ◆ com pontos escolhidos no laço: keyframe só deles. */
    fun toggleVectorPathPointsKey(points: Collection<Int>) {
        val id = primary ?: return
        engine.toggleVectorPathPointsKey(id, vectorGroup, vectorPath, points.toIntArray())
        refreshNow()
    }

    fun toggleVectorPathKey() {
        val id = primary ?: return
        engine.toggleVectorPathKey(id, vectorGroup, vectorPath)
        refreshNow()
    }

    fun setVectorParam(param: Int, value: Float, continuing: Boolean) {
        val id = primary ?: return
        engine.setVectorParam(id, vectorGroup, param, value, continuing)
        refreshVector()
    }

    fun toggleVectorParamKey(param: Int) {
        val id = primary ?: return
        engine.toggleVectorParamKey(id, vectorGroup, param)
        refreshNow()
    }

    /** Operador de caminho novo (VModType) no fim da lista do grupo. Índice ou −1. */
    fun addVectorModifier(type: Int): Int {
        val id = primary ?: return -1
        val m = engine.addVectorModifier(id, vectorGroup, type)
        refreshNow()
        return m
    }

    fun removeVectorModifier(index: Int) {
        val id = primary ?: return
        engine.removeVectorModifier(id, vectorGroup, index)
        refreshNow()
    }

    fun moveVectorModifier(from: Int, to: Int) {
        val id = primary ?: return
        engine.moveVectorModifier(id, vectorGroup, from, to)
        refreshNow()
    }

    fun setVectorModifierEnabled(index: Int, enabled: Boolean) {
        val id = primary ?: return
        engine.setVectorModifierEnabled(id, vectorGroup, index, enabled)
        refreshNow()
    }

    fun addVectorGroup(kind: Int) {
        val id = primary ?: return
        val g = engine.addVectorGroup(id, kind)
        if (g >= 0) {
            vectorGroup = g
            vectorPath = 0
            vectorPoint = -1
            if (kind == 0) contentEditorRequest = ContentEditorRequest.EditPoints   // Omega conteúdo
        }
        refreshNow()
    }

    fun removeVectorGroup(group: Int) {
        val id = primary ?: return
        engine.removeVectorGroup(id, group)
        refreshNow()
    }

    fun addVectorPath(kind: Int) {
        val id = primary ?: return
        val p = engine.addVectorPath(id, vectorGroup, kind, null)
        if (p >= 0) {
            vectorPath = p
            vectorPoint = -1
            if (kind == 0) contentEditorRequest = ContentEditorRequest.EditPoints   // Omega conteúdo
        }
        refreshNow()
    }

    fun removeVectorPath(path: Int) {
        val id = primary ?: return
        engine.removeVectorPath(id, vectorGroup, path)
        refreshNow()
    }

    fun makeVectorPathEditable() {
        val id = primary ?: return
        engine.makeVectorPathEditable(id, vectorGroup, vectorPath)
        refreshNow()
    }

    // Bugs 0.3.4 (bug 11): "Converter em contorno" do ⋮ da camada.
    /** A camada é uma forma VIVA (SDF, não vetorial) que pode virar contorno? */
    fun canConvertToOutline(layer: Long): Boolean {
        val d = queryDetail(layer) ?: return false
        return d.kind == com.aurea.aurea.ui.theme.LayerType.Shape.kind && (d.shapeTypePoints and 0xFFFF) != VECTOR_SHAPE_TYPE
    }
    /** Forma viva → camada vetorial com a mesma silhueta (um desfazer). Verdadeiro = converteu. */
    fun convertShapeToOutline(layer: Long): Boolean {
        if (!canConvertToOutline(layer) || queryDetail(layer)?.locked != false) return false
        if (playing) pause()
        val ok = engine.convertShapeToOutline(layer)
        if (ok) {
            vectorGroup = 0
            vectorPath = 0
        }
        refreshNow()
        return ok
    }

    // --- Rig 2D (camada de imagem) — o palco em editor/RigStage.kt ------------
    /** Muda a cada edição do rig: o overlay do palco lê para redesenhar. */
    var rigRevision by mutableIntStateOf(0)
        private set

    /** O Rig de rosto relê os pontos enquanto o motor mede o rosto num worker. */
    fun refreshFaceRig() { rigRevision++ }
    private var rigBuf = FloatArray(5 * 16)

    /** Juntas do rig da camada (5 floats cada: id, pai ou −1, x, y na composição, key no cabeçote). */
    fun rigJoints(layer: Long, bind: Boolean): FloatArray {
        var need = engine.queryRig(layer, bind, rigBuf)
        if (need > rigBuf.size) {
            rigBuf = FloatArray(need)
            need = engine.queryRig(layer, bind, rigBuf)
        }
        return if (need <= 0) FloatArray(0) else rigBuf.copyOf(need)
    }
    fun rigAddJoint(layer: Long, parent: Int, x: Float, y: Float): Int {
        val j = engine.rigAddJoint(layer, parent, x, y)
        rigRevision++
        refreshNow()
        return j
    }
    /** Arrasto: [continuing] = o mesmo passo de desfazer; [rigGestureEnd] fecha. */
    fun rigMoveJoint(layer: Long, joint: Int, x: Float, y: Float, continuing: Boolean) {
        if (engine.rigMoveJoint(layer, joint, x, y, continuing)) rigRevision++
    }
    fun rigPoseJoint(layer: Long, joint: Int, x: Float, y: Float, continuing: Boolean) {
        if (playing) pause()
        if (engine.rigPoseJoint(layer, joint, x, y, continuing)) rigRevision++
    }
    fun rigGestureEnd() {
        rigRevision++
        refreshNow()
    }

    // --- 20/12/2026: criador de Ossos (painel BonesPanel.kt, palco RigStage.kt) ---
    private var rigBonesBuf = FloatArray(8 + 11 * 16)

    /** Cabeçalho (8) + 11 floats por junta (Engine::query_rig_bones). Vazio = a camada não aceita ossos. */
    fun rigBones(layer: Long): FloatArray {
        var need = engine.queryRigBones(layer, rigBonesBuf)
        if (need > rigBonesBuf.size) {
            rigBonesBuf = FloatArray(need)
            need = engine.queryRigBones(layer, rigBonesBuf)
        }
        return if (need <= 0) FloatArray(0) else rigBonesBuf.copyOf(need)
    }
    fun rigJointNames(layer: Long): Array<String> = engine.rigJointNames(layer)
    fun rigRenameJoint(layer: Long, joint: Int, name: String) {
        if (engine.rigRenameJoint(layer, joint, name)) { rigRevision++; refreshNow() }
    }
    /** Junta nova (raiz com [parent] −1); [continuing] = o mesmo arrasto (um desfazer). */
    fun rigAddJoint(layer: Long, parent: Int, x: Float, y: Float, continuing: Boolean): Int {
        val j = engine.rigBoneEdit(layer, 0, parent, x, y, continuing)
        if (j >= 0) rigRevision++
        return j
    }
    /** Montar: a ponta gira e estica o osso; as juntas de baixo vão junto. */
    fun rigMoveJointTree(layer: Long, joint: Int, x: Float, y: Float, continuing: Boolean) {
        if (engine.rigBoneEdit(layer, 1, joint, x, y, continuing) >= 0) rigRevision++
    }
    /** Régua do ângulo (°); com chave grava no cabeçote, sem chave é o valor parado. */
    fun rigSetJointAngle(layer: Long, joint: Int, degrees: Float, continuing: Boolean) {
        if (playing) pause()
        if (engine.rigBoneEdit(layer, 2, joint, degrees, 0f, continuing) >= 0) rigRevision++
    }
    fun rigSetRootMove(layer: Long, joint: Int, dx: Float, dy: Float, continuing: Boolean) {
        if (playing) pause()
        if (engine.rigBoneEdit(layer, 3, joint, dx, dy, continuing) >= 0) rigRevision++
    }
    fun rigToggleJointKey(layer: Long, joint: Int) {
        if (engine.rigBoneEdit(layer, 4, joint, 0f, 0f, false) >= 0) { rigRevision++; refreshNow() }
    }
    fun rigSetInfluence(layer: Long, radius: Float, continuing: Boolean) {
        if (engine.rigBoneEdit(layer, 5, -1, radius, 0f, continuing) >= 0) rigRevision++
    }
    fun rigClear(layer: Long) {
        if (engine.rigClear(layer)) { rigRevision++; refreshNow() }
    }
    fun rigAttachedLayers(layer: Long, joint: Int): LongArray = engine.rigAttachedLayers(layer, joint)
    // Malha de deformação no palco (editor/MeshWarpStage.kt). `rigRevision`
    // serve de relógio do desenho também (sobe a cada edição).
    fun meshWarp(layer: Long, effect: Int): FloatArray {
        var buf = FloatArray(4 + 32 * 32 * 10)
        val need = engine.queryMeshWarp(layer, effect, buf)
        if (need > buf.size) { buf = FloatArray(need); engine.queryMeshWarp(layer, effect, buf) }
        return if (need <= 0) FloatArray(0) else buf.copyOf(need)
    }
    fun meshWarpDrag(layer: Long, effect: Int, vertex: Int, grip: Int, u: Float, v: Float, continuing: Boolean) {
        if (playing) pause()
        if (engine.meshWarpDrag(layer, effect, vertex, grip, u, v, autoKeyTransforms, continuing)) rigRevision++
    }
    fun meshWarpToggleKey(layer: Long, effect: Int) {
        if (detail?.locked == true) return
        if (playing) pause()
        if (engine.meshWarpToggleKey(layer, effect)) { rigRevision++; refreshNow() }
    }
    fun meshWarpReset(layer: Long, effect: Int) {
        if (engine.meshWarpReset(layer, effect)) { rigRevision++; refreshNow() }
    }
    // Fantoche no palco (editor/PuppetStage.kt): pinos e malha em fração da camada.
    private fun puppetQuery(layer: Long, effect: Int, mesh: Boolean): FloatArray {
        var buf = FloatArray(if (mesh) 4096 else 64)
        var need = if (mesh) engine.queryPuppetMesh(layer, effect, buf) else engine.queryPuppet(layer, effect, buf)
        if (need > buf.size) {
            buf = FloatArray(need)
            need = if (mesh) engine.queryPuppetMesh(layer, effect, buf) else engine.queryPuppet(layer, effect, buf)
        }
        return if (need <= 0) FloatArray(0) else buf.copyOf(need)
    }
    fun puppetAutoRigImage(layer: Long, effect: Int, pose: FloatArray, onApplied: () -> Unit = {}): Int {
        val pins = engine.puppetAutoRigImage(layer, effect, pose)
        if (pins > 0) {
            onApplied()
            rigRevision++
            refreshNow()
        }
        return pins
    }

    suspend fun puppetAutoRigParts(layer: Long, effect: Int, pose: FloatArray): Int {
        val generation = projectGeneration
        val parts = withContext(Dispatchers.Default) { engine.puppetAutoRigImage(layer, effect, pose, parts = true) }
        if (parts > 0 && projectGeneration == generation) {
            rigRevision++
            refreshNow()
        }
        return parts
    }

    fun puppetPins(layer: Long, effect: Int): FloatArray = puppetQuery(layer, effect, false)
    fun puppetMesh(layer: Long, effect: Int): FloatArray = puppetQuery(layer, effect, true)
    // Rig 2D de rosto no palco (editor/FaceRigStage.kt): 10 alças (u, v) + estado dos pontos.
    fun faceRigHandles(layer: Long, effect: Int): FloatArray {
        val buf = FloatArray(32)
        val need = engine.queryFaceRig(layer, effect, buf)
        return if (need <= 0 || need > buf.size) FloatArray(0) else buf.copyOf(need)
    }
    /**
     * Acha os pontos de novo nos pixels (um passo de desfazer): 2 olhos e boca, 1 só olhos, 0 proporções.
     * 18/12/2026 (vitals da 1.2.2): a rede de rosto leva segundos no celular fraco; chamada
     * na main, dava ANR. Roda fora da main; o palco atualiza quando termina.
     */
    private var faceRigDetecting = false
    fun faceRigAutoPlace(layer: Long, effect: Int) {
        if (faceRigDetecting) return
        if (playing) pause()
        faceRigDetecting = true
        viewModelScope.launch {
            val quality = try {
                withContext(Dispatchers.Default) { engine.faceRigAutoPlace(layer, effect) }
            } finally {
                faceRigDetecting = false
            }
            if (quality >= 0) { rigRevision++; refreshNow() }
        }
    }
    /**
     * Rig 2D v2 "Separar em partes": a imagem vira uma pré-composição com uma
     * camada por parte e o nulo "Controle do rig". O motor trabalha na thread de
     * IO; o véu mostra o andamento. No fim, abre a pré-composição com o Controle
     * escolhido e o cartão do rig dele aberto (os mesmos controles + física do cabelo).
     */
    fun faceRigSplitParts(layer: Long, effect: Int) {
        if (busyMessage != null || effect < 0) return
        if (playing) pause()
        val label = appText(R.string.face_rig_splitting)
        busyMessage = label
        viewModelScope.launch {
            val poll = launch {
                while (true) {
                    val done = engine.faceRigSplitProgress()
                    busyMessage = "$label ${(done.coerceIn(0f, 1f) * 100).toInt()}%"
                    kotlinx.coroutines.delay(150)
                }
            }
            val result = withContext(Dispatchers.IO) { engine.faceRigSplitParts(layer, effect) }
            poll.cancel()
            busyMessage = null
            if (result[0] <= 0L) { errorMessage = appText(R.string.face_rig_split_failed); return@launch }
            rigRevision++
            refreshNow()
            openPrecomp(result[0])
            if (result[1] != 0L) {
                select(result[1])
                focusExistingEffect(com.aurea.aurea.editor.FaceRigStage.TYPE)
            }
            showToast(appText(R.string.face_rig_split_done))
        }
    }
    // --- Aurea Live2D (editor/panels/CharacterPanel.kt; regras em EngineCharacter.cpp) ---
    internal val characterCopy by lazy {
        com.aurea.aurea.editor.CharacterCopyState(engine, viewModelScope, onWritten = { rigGestureEnd() },
            onCopied = { showToast(appText(R.string.l2d_video_done, it)) })
    }

    /** Nulo sem motor; [com.aurea.aurea.editor.CharacterInfo.exists] falso = a camada ainda não é personagem. */
    internal fun characterInfo(layer: Long): com.aurea.aurea.editor.CharacterInfo? {
        val v = FloatArray(com.aurea.aurea.editor.CharacterInfo.FLOATS)
        return if (engine.queryCharacter(layer, v)) com.aurea.aurea.editor.CharacterInfo(v) else null
    }

    /** "Corrigir partes" (editor/CharacterParts.kt). */
    internal val characterParts by lazy {
        com.aurea.aurea.editor.CharacterPartsState(engine, viewModelScope, busy = { busyMessage = it?.let(::appText) },
            onFixed = { rigGestureEnd(); showToast(appText(R.string.l2d_fix_done)) },
            onFailed = { errorMessage = appText(R.string.l2d_fix_failed) })
    }

    private val live2dPrefs get() = getApplication<Application>().getSharedPreferences("aurea.live2d", android.content.Context.MODE_PRIVATE)
    private var aliveChoice by mutableStateOf<Boolean?>(null)

    /** "Animar sozinho" ao criar: ligado, o personagem nasce piscando e respirando; desligado, parado. Fica lembrado. */
    internal var characterAlive: Boolean
        get() = aliveChoice ?: live2dPrefs.getBoolean("animar_sozinho", true)
        set(value) {
            aliveChoice = value
            live2dPrefs.edit().putBoolean("animar_sozinho", value).apply()
        }

    /** Um toque: rosto achado e partes separadas; piscando e respirando ou parado ([characterAlive]). Fica na mesma timeline. */
    internal fun characterCreate(layer: Long) {
        if (busyMessage != null) return
        val alive = characterAlive
        if (playing) pause()
        val label = appText(R.string.l2d_creating)
        busyMessage = label
        val generation = projectGeneration
        viewModelScope.launch {
            val poll = launch {
                while (true) {
                    busyMessage = "$label ${(engine.faceRigSplitProgress().coerceIn(0f, 1f) * 100).toInt()}%"
                    kotlinx.coroutines.delay(150)
                }
            }
            val made = try {
                withContext(Dispatchers.IO) { engine.characterCreate(layer, alive) }
            } finally {
                poll.cancel()
                busyMessage = null
            }
            if (projectGeneration != generation) return@launch
            if (made <= 0L) {
                // Errc (core/Result.hpp): cada motivo com o aviso dele.
                errorMessage = appText(when (-made) {
                    3L -> R.string.l2d_create_failed
                    5L -> R.string.sh_layers_locked_unlock_to_edit
                    8L, ERRC_BUDGET_EXCEEDED -> R.string.msg_import_image_space_full
                    else -> R.string.l2d_create_error
                })
                return@launch
            }
            rigRevision++
            refreshNow()
            select(made, openOptions = false)
            showToast(appText(if (alive) R.string.l2d_created else R.string.l2d_created_still))
        }
    }

    internal fun characterSet(layer: Long, params: IntArray, values: FloatArray, continuing: Boolean): Boolean {
        if (playing) pause()
        return engine.characterSet(layer, params, values, continuing).also { if (it) rigRevision++ }
    }

    internal fun characterPads(layer: Long, out: FloatArray): Boolean = engine.characterPads(layer, out)

    /** Um quadradinho do palco; [phase] 0 = começou, 1 = continua, 2 = soltou. Puxar o cabelo não para a reprodução. */
    internal fun characterPad(layer: Long, pad: Int, x: Float, y: Float, phase: Int) {
        if (playing && pad != com.aurea.aurea.editor.CharacterPads.HAIR) pause()
        if (!engine.characterPadMove(layer, pad, x, y, phase)) return
        if (phase == 2) rigGestureEnd() else rigRevision++
    }

    internal fun characterExpression(layer: Long, index: Int) {
        if (playing) pause()
        if (engine.characterExpression(layer, index)) rigGestureEnd()
    }

    internal fun characterBodyPose(layer: Long, index: Int) {
        if (playing) pause()
        if (engine.characterBodyPose(layer, index)) rigGestureEnd()
    }

    internal fun characterMotion(layer: Long, index: Int, seconds: Float) {
        if (playing) pause()
        if (engine.characterMotion(layer, index, seconds)) { rigGestureEnd(); showToast(appText(R.string.l2d_motion_done)) }
    }

    internal fun characterPoseKey(layer: Long) {
        if (playing) pause()
        if (engine.characterPoseKey(layer) != 0) rigGestureEnd()
    }

    internal fun characterClearKeys(layer: Long) {
        if (playing) pause()
        if (engine.characterClearKeys(layer)) rigGestureEnd()
    }

    internal fun characterCopyLayer(layer: Long, video: Long) {
        if (playing) pause()
        characterCopy.start(layer, video)
    }

    /** Vídeo do seletor do sistema: cópia do app primeiro (na thread de IO), depois o motor lê. */
    internal fun characterCopyFile(layer: Long, uri: Uri) {
        if (playing) pause()
        characterCopy.start(layer, uri) { durableSource(it) }
    }

    /** Arrasto de uma alça; `continuing` = mesmo gesto (um passo de desfazer). */
    fun faceRigMoveHandle(layer: Long, effect: Int, handle: Int, u: Float, v: Float, continuing: Boolean) {
        if (playing) pause()
        if (engine.faceRigMoveHandle(layer, effect, handle, u, v, continuing)) rigRevision++
    }
    fun puppetAddPin(layer: Long, effect: Int, u: Float, v: Float): Int {
        if (playing) pause()
        val pin = engine.puppetAddPin(layer, effect, u, v)
        if (pin >= 0) { rigRevision++; refreshNow() }
        return pin
    }
    /** Arrasto ao vivo; `continuing` = mesmo gesto (um passo de desfazer); auto-key do palco. */
    fun puppetMovePin(layer: Long, effect: Int, pin: Int, u: Float, v: Float, continuing: Boolean) {
        if (playing) pause()
        if (engine.puppetMovePin(layer, effect, pin, u, v, autoKeyTransforms, continuing)) rigRevision++
    }
    /** 0.4.5: gira os pinos de [mask] em volta do pino [pivot] (o dedo de (u0, v0) a (u1, v1)); um passo por gesto. */
    fun puppetRotatePins(layer: Long, effect: Int, pivot: Int, mask: Int, u0: Float, v0: Float, u1: Float, v1: Float,
                         continuing: Boolean): Boolean {
        if (playing) pause()
        val ok = engine.puppetRotatePins(layer, effect, pivot, mask, u0, v0, u1, v1, autoKeyTransforms, continuing)
        if (ok) rigRevision++
        return ok
    }
    fun puppetRemovePin(layer: Long, effect: Int, pin: Int) {
        if (engine.puppetRemovePin(layer, effect, pin)) { rigRevision++; refreshNow() }
    }
    // 1.1.6 — rig do Fantoche: tipos de pino, balanço e parâmetros (layout no Engine.hpp).
    fun puppetRig(layer: Long, effect: Int): FloatArray {
        var buf = FloatArray(1024)
        var need = engine.queryPuppetRig(layer, effect, buf)
        if (need > buf.size) {
            buf = FloatArray(need)
            need = engine.queryPuppetRig(layer, effect, buf)
        }
        return if (need <= 0 || need > buf.size) FloatArray(0) else buf.copyOf(need)
    }
    /** Uma edição do rig; `continuing` = mesmo gesto de régua (um passo de desfazer). Devolve o código do motor. */
    fun puppetRigEdit(layer: Long, effect: Int, op: Int, a: Int, b: Int = 0, values: FloatArray? = null,
                      continuing: Boolean = false): Int {
        if (playing) pause()
        val result = engine.puppetRigEdit(layer, effect, op, a, b, values, autoKeyTransforms, continuing)
        if (result >= 0) {
            rigRevision++
            if (!continuing) refreshNow()
        }
        return result
    }
    fun puppetRigNames(layer: Long, effect: Int): Array<String> = engine.puppetRigNames(layer, effect)
    fun puppetRigRename(layer: Long, effect: Int, param: Int, name: String) {
        if (engine.puppetRigRename(layer, effect, param, name)) { rigRevision++; refreshNow() }
    }
    // 1.2.0 (F9) — Deformadores: árvore, keyforms, parâmetros e pêndulos (layout no Engine.hpp).
    fun deformers(layer: Long, effect: Int): FloatArray {
        var buf = FloatArray(2048)
        var need = engine.queryDeformers(layer, effect, buf)
        if (need > buf.size) {
            buf = FloatArray(need)
            need = engine.queryDeformers(layer, effect, buf)
        }
        return if (need <= 0 || need > buf.size) FloatArray(0) else buf.copyOf(need)
    }
    /** Uma edição dos deformadores; `continuing` = mesmo gesto (um passo de desfazer). Devolve o código do motor. */
    fun deformerEdit(layer: Long, effect: Int, op: Int, a: Int, b: Int = 0, values: FloatArray? = null,
                     continuing: Boolean = false, autoKey: Boolean = autoKeyTransforms): Int {
        if (playing) pause()
        val result = engine.deformerEdit(layer, effect, op, a, b, values, autoKey, continuing)
        if (result >= 0) {
            rigRevision++
            if (!continuing) refreshNow()
        }
        return result
    }
    /** kind 0 = deformadores, 1 = parâmetros. */
    fun deformerNames(layer: Long, effect: Int, kind: Int): Array<String> = engine.deformerNames(layer, effect, kind)
    fun deformerRename(layer: Long, effect: Int, kind: Int, index: Int, name: String) {
        if (engine.deformerRename(layer, effect, kind, index, name)) { rigRevision++; refreshNow() }
    }
    /** Esqueleto automático (troca o rig que houver); quantas juntas saíram. */
    fun rigAutoHumanoid(layer: Long): Int {
        val n = engine.rigAutoHumanoid(layer)
        rigRevision++
        refreshNow()
        return n
    }
    fun rigRemoveJoint(layer: Long, joint: Int) {
        if (engine.rigRemoveJoint(layer, joint)) { rigRevision++; refreshNow() }
    }
    /** Montagem aberta nesta camada: a prévia mostra o desenho sem deformação (0 = nenhuma). */
    fun setRigSetupLayer(layer: Long) {
        engine.setRigSetupLayer(layer)
        rigRevision++
    }

    /** Traço do dedo (px da composição) → caminho suave; os traços seguintes entram na mesma camada. */
    fun commitFreehand(xy: FloatArray) {
        if (xy.size < 8) return
        val target = if (freehandLayer != 0L && layers.any { it.id == freehandLayer }) freehandLayer else 0L
        val id = engine.addFreehandPath(target, xy, 1.5f)
        if (id < 0) {
            errorMessage = appText(R.string.msg_nao_foi_possivel_criar_o_desenho, -id)
            return
        }
        freehandLayer = id
        refreshNow()
        select(id)
    }

    fun createGrid() {
        val id = engine.createGrid(selection.toLongArray())
        if (id < 0) { showToast(appText(R.string.grid_pick_layers)); return }
        refreshNow(); select(id)
    }

    // Omega grid (0.3.5): a grade "controlada por" um nulo. A regra (vínculo,
    // compensação, ciclo) é do motor; aqui só o pedido e o aviso.
    /** A camada é a controladora de uma grade (leva o efeito da grade)? */
    fun isGridController(layer: Long): Boolean = engine.isGridController(layer)

    /** "Controlado por": vincula a grade ao nulo (0 = Nenhum). Um passo de desfazer. */
    fun setGridControlNull(grid: Long, nullId: Long) {
        val code = engine.setGridControlNull(grid, nullId)
        refreshNow()
        val message = when (code) {
            GridLink.OK -> if (nullId != 0L) R.string.om_grid_linked else R.string.om_grid_unlinked
            GridLink.CYCLE -> R.string.om_grid_link_cycle
            GridLink.LOCKED -> R.string.om_grid_link_locked
            else -> R.string.om_grid_link_failed
        }
        showToast(appText(message))
    }

    /** "Criar nulo de controle": nulo 3D no centro da grade, já vinculado; a grade continua escolhida. */
    fun createGridControlNull(grid: Long) {
        val id = engine.createGridControlNull(grid, appText(R.string.om_grid_control_null_name))
        refreshNow()
        showToast(appText(if (id < 0) R.string.om_grid_link_failed else R.string.om_grid_control_null_created))
    }

    fun importPsd(uri: Uri) = importLayeredFile(uri, gif = false)

    /** GIF animado (0.2.7): os quadros numa pré-composição, em loop. */
    fun importGif(uri: Uri) = importLayeredFile(uri, gif = true)

    /**
     * 1.2.5: WebP ANIMADO vira a mesma pré-composição em loop do GIF (o sistema
     * decodifica: Android 12+). null = não é WebP, é parado, o Android não anima ou
     * a cópia do app falhou (URI): quem chama importa como imagem comum, como antes.
     */
    private fun importAnimatedWebp(source: String, name: String, mime: String?, ext: String): Long? {
        if (mime != "image/webp" && ext != "webp") return null
        if (source.startsWith("content:")) return null
        val id = engine.importAnimatedImage(source, name)
        return if (id == -NOT_ANIMATED) null else id
    }

    private fun importLayeredFile(uri: Uri, gif: Boolean) {
        if (!acceptsImport()) return
        if (busyMessage != null) return
        busyMessage = appText(if (gif) R.string.gif_importing else R.string.psd_importing)
        launchImport launch@{
            val id = withContext(Dispatchers.IO) { importLayeredNow(uri, gif) }
            busyMessage = null
            if (id < 0) { errorMessage = layeredImportError(gif, -id); return@launch }
            refreshNow(); select(id); showToast(appText(if (gif) R.string.gif_imported else R.string.psd_imported))
        }
    }

    /**
     * Copia a URI para um temporário (o motor lê caminho de arquivo) e importa
     * o PSD (camadas) ou o GIF (quadros). Na thread de IO; devolve o id ou −código.
     */
    private fun importLayeredNow(uri: Uri, gif: Boolean): Long {
        val app = getApplication<Application>()
        val limit = if (gif) 64L * 1024 * 1024 else 128L * 1024 * 1024
        var temp: java.io.File? = null
        return try {
            temp = java.io.File.createTempFile("import-", if (gif) ".gif" else ".psd", app.cacheDir)
            app.contentResolver.openInputStream(uri)?.use { input -> temp.outputStream().use { output ->
                val buffer = ByteArray(65536); var total = 0L
                while (true) { val n = input.read(buffer); if (n < 0) break; total += n
                    if (total > limit) return -9L
                    output.write(buffer, 0, n)
                }
            } } ?: return -10L
            val name = displayName(uri)?.substringBeforeLast('.') ?: if (gif) "GIF" else "PSD"
            if (gif) engine.importGif(temp.absolutePath, name) else engine.importPsd(temp.absolutePath, name)
        } catch (_: Exception) { -10L } finally { temp?.delete() }
    }

    // =========================================================================
    // Sequência de imagens (0.3.0): quadros numerados (PNG, EXR, TGA, JPG, BMP),
    // como os renders do Blender, entram como um clipe de vídeo com transparência.
    // O motor lê CAMINHOS: os quadros são copiados para projetos/Media/sequences/
    // (guardado relativo, sobrevive a reabrir e ao pacote do projeto); um .zip vai
    // para o cache e o motor o extrai na mesma pasta de Documentos.
    // 0.5.2: a pasta dos quadros soltos tem o nome da chave do CONTEÚDO (o motor
    // decide, MediaStorage::plan_frame_folder): a mesma seleção importada de novo
    // acha a pasta pronta e nada é copiado. A cópia vai para uma `.parcial` que só
    // vira a pasta final depois do último quadro conferido.
    // =========================================================================

    /** O que a sondagem achou, à espera de "Importar" (ImageSequenceSheet). */
    class ImageSequenceDraft(
        val paths: Array<String>,
        val info: org.json.JSONObject,
        internal val copied: File?,
        internal val tempZip: File?,
        val asOverlay: Boolean,
    )
    var sequenceDraft by mutableStateOf<ImageSequenceDraft?>(null)
        private set

    /**
     * [tree] = pasta escolhida (OpenDocumentTree) ou [uris] = quadros soltos / um .zip.
     * Copia, sonda e abre a folha de opções; nada entra na timeline ainda.
     */
    fun prepareImageSequence(uris: List<Uri>, tree: Uri? = null, asOverlay: Boolean = false) {
        if ((uris.isEmpty() && tree == null) || !acceptsImport()) return
        if (busyMessage != null) return
        val app = getApplication<Application>()
        busyMessage = appText(R.string.seq_reading)
        launchImport launch@{
            val sources: List<Pair<Uri, String>> = withContext(Dispatchers.IO) {
                if (tree != null) sequenceTreeFiles(tree) else uris.map { it to (displayName(it) ?: it.lastPathSegment.orEmpty()) }
            }
            val zip = sources.singleOrNull()?.takeIf { it.second.lowercase(java.util.Locale.ROOT).endsWith(".zip") }
            val frames = if (zip != null) emptyList() else sources.filter { sequenceFrameName(it.second) }
            if (zip == null && frames.isEmpty()) { busyMessage = null; errorMessage = appText(R.string.seq_none_found); return@launch }
            val bytes = withContext(Dispatchers.IO) { (zip?.let { listOf(it) } ?: frames).sumOf { sizeOf(app, it.first) } }
            // O .zip ocupa duas vezes (a cópia e o que o motor extrai).
            val needed = bytes * (if (zip != null) 2 else 1) + 64L * 1024 * 1024
            fun noSpace(): Boolean {
                if (bytes <= 0 || needed <= android.os.StatFs(app.filesDir.absolutePath).availableBytes) return false
                busyMessage = null
                errorMessage = appText(R.string.seq_no_space, android.text.format.Formatter.formatShortFileSize(app, needed))
                return true
            }
            if (zip != null && noSpace()) return@launch
            var copied: File? = null
            var tempZip: File? = null
            var staging: File? = null
            val paths: Array<String>
            try {
                if (zip != null) {
                    tempZip = withContext(Dispatchers.IO) {
                        val f = File(File(app.cacheDir, "sequences").apply { mkdirs() }, "seq-${System.currentTimeMillis()}.zip")
                        copyUri(app, zip.first, f); f
                    }
                    paths = arrayOf(tempZip.absolutePath)
                } else {
                    // Um nome por quadro (o seletor pode repetir a mesma URI).
                    val unique = frames.distinctBy { File(it.second).name }
                    val names = unique.map { File(it.second).name }.toTypedArray()
                    val hashes = LongArray(unique.size)
                    val sizes = LongArray(unique.size)
                    withContext(Dispatchers.IO) {
                        unique.forEachIndexed { i, (uri, _) ->
                            // A chave é lida da URI: nada é gravado para saber se já existe.
                            val key = app.contentResolver.openFileDescriptor(uri, "r")?.use { AureaEngine.nativeContentKeyFd(it.fd) }
                                ?: throw java.io.IOException("sem leitura: $uri")
                            hashes[i] = key[0]
                            sizes[i] = key[1]
                        }
                    }
                    val plan = withContext(Dispatchers.IO) { engine.planSequenceFrames(names, hashes, sizes) }
                    if (plan == null || plan.size < 4 || plan[0] != "0") throw java.io.IOException("plano da sequencia: ${plan?.firstOrNull()}")
                    val dir = if (plan[1] == "1") {
                        // A mesma seleção já está no app (outro projeto, outra vez): nada a copiar,
                        // e a pasta não é desta importação (não sai no cancelar).
                        File(plan[2])
                    } else {
                        if (noSpace()) { withContext(Dispatchers.IO) { engine.discardSequenceFrames(plan[3]) }; return@launch }
                        val target = File(plan[3]).also { staging = it }
                        unique.forEachIndexed { i, (uri, _) ->
                            if (i % 8 == 0) busyMessage = appText(R.string.seq_copying, i + 1, unique.size)
                            withContext(Dispatchers.IO) { copyUri(app, uri, File(target, names[i])) }
                        }
                        val done = withContext(Dispatchers.IO) { engine.commitSequenceFrames(target.absolutePath) }
                        staging = null   // virou a pasta final, ou o motor já a apagou no erro
                        if (done == null || done.size < 3 || done[0] != "0") throw java.io.IOException("copia da sequencia: ${done?.firstOrNull()}")
                        File(done[2]).also { if (done[1] != "1") copied = it }
                    }
                    paths = arrayOf(dir.absolutePath)
                }
                busyMessage = appText(R.string.seq_reading)
                val json = withContext(Dispatchers.IO) { engine.probeImageSequence(paths) }
                val info = json?.let { runCatching { org.json.JSONObject(it) }.getOrNull() }
                if (info == null || !info.optBoolean("ok")) {
                    val detail = info?.optString("detail").orEmpty().ifEmpty { appText(R.string.msg_nao_consegui_ler_esse_arquivo) }
                    errorMessage = appText(R.string.seq_failed, detail)
                    withContext(Dispatchers.IO) { copied?.deleteRecursively(); tempZip?.delete() }
                    return@launch
                }
                sequenceDraft = ImageSequenceDraft(paths, info, copied, tempZip, asOverlay)
            } catch (failure: Exception) {
                // Erro ou cancelamento no meio: a cópia desta operação sai agora (a
                // pasta pronta reaproveitada nunca é dela).
                withContext(Dispatchers.IO + kotlinx.coroutines.NonCancellable) {
                    staging?.let { engine.discardSequenceFrames(it.absolutePath) }
                    copied?.deleteRecursively(); tempZip?.delete()
                }
                throw failure
            } finally { busyMessage = null }
        }
    }

    /** "Importar" da folha: [fps] 0 = o sugerido; modos na ordem do motor (0 = automático). */
    fun importImageSequence(fps: Double, alphaMode: Int, colorMode: Int) {
        val draft = sequenceDraft ?: return
        if (!acceptsImport()) return
        sequenceDraft = null
        val overlayFrame = playhead.toLong()
        busyMessage = appText(R.string.seq_importing)
        launchImport launch@{
            var id = -1L
            try {
                id = withContext(Dispatchers.IO) { engine.importImageSequence(draft.paths, fps, alphaMode, colorMode) }
            } finally {
                // O .zip copiado é só desta operação: sai com sucesso, erro ou cancelamento.
                withContext(Dispatchers.IO + kotlinx.coroutines.NonCancellable) {
                    draft.tempZip?.delete()
                    if (id < 0) draft.copied?.deleteRecursively()
                }
            }
            busyMessage = null
            if (id < 0) {
                errorMessage = appText(R.string.seq_failed, humanError(-id.toInt()))
                return@launch
            }
            if (draft.asOverlay) engine.moveClipToOverlay(id, overlayFrame)
            refreshNow(); select(id)
            showToast(appText(R.string.seq_imported, draft.info.optInt("frameCount")))
        }
    }

    /** "Cancelar": apaga a cópia (nada entrou na timeline). */
    fun cancelImageSequence() {
        val draft = sequenceDraft ?: return
        sequenceDraft = null
        viewModelScope.launch(Dispatchers.IO) { draft.copied?.deleteRecursively(); draft.tempZip?.delete() }
    }

    /** Os arquivos da pasta escolhida (só o primeiro nível, como o Blender grava). */
    private fun sequenceTreeFiles(tree: Uri): List<Pair<Uri, String>> {
        val resolver = getApplication<Application>().contentResolver
        val parent = android.provider.DocumentsContract.getTreeDocumentId(tree)
        val children = android.provider.DocumentsContract.buildChildDocumentsUriUsingTree(tree, parent)
        val out = ArrayList<Pair<Uri, String>>()
        resolver.query(children, arrayOf(
            android.provider.DocumentsContract.Document.COLUMN_DOCUMENT_ID,
            android.provider.DocumentsContract.Document.COLUMN_DISPLAY_NAME,
            android.provider.DocumentsContract.Document.COLUMN_MIME_TYPE,
        ), null, null, null)?.use { c ->
            while (c.moveToNext()) {
                if (c.getString(2) == android.provider.DocumentsContract.Document.MIME_TYPE_DIR) continue
                val name = c.getString(1) ?: continue
                out.add(android.provider.DocumentsContract.buildDocumentUriUsingTree(tree, c.getString(0)) to name)
            }
        }
        return out
    }

    private fun sequenceFrameName(name: String): Boolean =
        name.substringAfterLast('.', "").lowercase(java.util.Locale.ROOT) in SEQUENCE_FRAME_EXTENSIONS

    private fun sizeOf(app: Application, uri: Uri): Long = try {
        app.contentResolver.query(uri, arrayOf(android.provider.OpenableColumns.SIZE), null, null, null)?.use { c ->
            if (c.moveToFirst() && !c.isNull(0)) c.getLong(0) else 0L
        } ?: 0L
    } catch (_: Exception) { 0L }

    private fun copyUri(app: Application, uri: Uri, target: File) {
        val input = app.contentResolver.openInputStream(uri) ?: throw java.io.IOException("sem leitura: $uri")
        input.use { i -> target.outputStream().use { o -> i.copyTo(o, 256 * 1024) } }
    }

    // =========================================================================
    // Importar do After Effects (0.3.0): preset .ffx (efeitos, keyframes com
    // easing, animadores de texto, expressões) na camada escolhida, ou script
    // .jsx num interpretador fechado (sem arquivos, rede nem sistema). Um passo
    // de desfazer; o que ficou de fora vem listado, com a linha do script.
    // =========================================================================

    /** 1.0.8: `reasonKey`/`messageKey` = código do motor para traduzir (o texto em pt-BR fica de reserva). */
    class AeImportItem(
        val kind: String, val name: String, val reason: String, val line: Int,
        val reasonKey: String = "", val reasonArgs: List<String> = emptyList(),
        val composition: Long = 0, val layer: Long = 0, val layerName: String = "",
    )
    class AeImportResult(
        val ok: Boolean, val fileName: String, val kind: String, val message: String,
        val effects: Int, val keyframes: Int, val layers: Int, val expressions: Int, val animators: Int,
        val skipped: List<AeImportItem>, val notes: List<AeImportItem>,
        /** Escritas no projeto: com `ok` falso e > 0, o script parou com erro depois de mudar algo. */
        val changes: Int = 0,
        val messageKey: String = "", val messageArgs: List<String> = emptyList(),
    ) {
        val hasCounts: Boolean get() = effects + keyframes + layers + expressions + animators > 0
    }
    var aeImportResult by mutableStateOf<AeImportResult?>(null)
        private set
    fun dismissAeImport() { aeImportResult = null }
    fun focusReportedLayer(comp: Long, layer: Long): Boolean {
        val route = engine.reportedLayerRoute(comp, layer)
        if (route.isEmpty()) { showToast(appText(R.string.motion_control_unavailable)); return false }
        for (index in 0 until route.lastIndex) openPrecomp(route[index])
        if (composition?.id != comp || layers.none { it.id == layer }) return false
        select(layer)
        return true
    }

    /** O lançador fica no AureaApp para sobreviver ao fechamento dos menus. */
    var aePickRequested by mutableStateOf(false)
        private set
    private data class AePick(val project: Long, val composition: Long?, val projectFile: Boolean, val textPro: Boolean)
    private var pendingAePick: AePick? = null
    internal var aeImportExecuting = false
        private set

    private fun requestAePicker(projectFile: Boolean, textPro: Boolean) {
        if (pendingAePick != null || screen != Screen.Editor || !acceptsImport()) return
        if (playing) pause()
        pendingAePick = AePick(projectGeneration, composition?.id, projectFile, textPro)
        aePickRequested = true
    }
    fun requestAeProjectImport() = requestAePicker(projectFile = true, textPro = false)
    fun requestAeImport(textAnimatorPro: Boolean = false) = requestAePicker(projectFile = false, textPro = textAnimatorPro)
    fun consumeAePickRequest() { aePickRequested = false }

    fun finishAePick(uri: Uri?) {
        val pick = pendingAePick ?: return
        pendingAePick = null
        if (uri != null) importAeFile(uri, pick)
    }

    fun importAeFile(uri: Uri) = importAeFile(uri, AePick(projectGeneration, composition?.id, projectFile = false, textPro = false))

    private fun importAeFile(uri: Uri, pick: AePick) {
        fun stillCurrent() = screen == Screen.Editor && pick.project == projectGeneration && pick.composition == composition?.id
        if (!stillCurrent() || !acceptsImport()) return
        // Outra importação em curso: diz o porquê em vez de calar.
        if (busyMessage != null) { showToast(appText(R.string.ios_importing_media)); return }
        val app = getApplication<Application>()
        val target = if (pick.projectFile) 0L else primary ?: 0L
        busyMessage = appText(R.string.ae_importing)
        launchImport launch@{
            val name = withContext(Dispatchers.IO) { displayName(uri) ?: uri.lastPathSegment.orEmpty() }
            val ext = name.substringAfterLast('.', "")
            // 1.0.8: o tipo pelo nome, pelo MIME e pelos primeiros bytes ("msf:123" não
            // tem extensão). Projeto escolhido no seletor de preset (ou o contrário)
            // segue pelo caminho certo em vez de ser recusado.
            val sourceKind = withContext(Dispatchers.IO) { aeSourceKind(uri, name) }
            if (ext.equals("aepx", ignoreCase = true)) {
                errorMessage = appText(R.string.ae_err_aepx)
                return@launch
            }
            if (sourceKind != null) {
                aeImportExecuting = true
                val json = try {
                    withContext(Dispatchers.IO) {
                        withStagedAeProject(uri, name, sourceKind) { engine.importAeFile(it.absolutePath, 0L) }
                    }
                } catch (_: AeProjectTooLarge) {
                    errorMessage = appText(R.string.ae_project_too_big)
                    return@launch
                } finally {
                    aeImportExecuting = false
                }
                if (!stillCurrent()) return@launch
                aeImportResult = json?.let { parseAeImportResult(it, name) }
                if (aeImportResult == null) errorMessage = appText(R.string.ae_failed_read)
                refreshNow(); refreshDetail()
                return@launch
            }
            val presetTarget = if (pick.projectFile) primary ?: 0L else target
            var tooBig = false
            val bytes = withContext(Dispatchers.IO) {
                app.contentResolver.openInputStream(uri)?.use { input ->
                    val out = java.io.ByteArrayOutputStream()
                    val buf = ByteArray(65536)
                    while (true) {
                        val n = input.read(buf)
                        if (n < 0) break
                        if (n == 0) return@withContext null
                        // Preset e script: 64 MB em memória (o .aep vai por arquivo, até 256 MB).
                        if (n > 64 * 1024 * 1024 - out.size()) { tooBig = true; return@withContext null }
                        out.write(buf, 0, n)
                    }
                    out.toByteArray()
                }
            }
            if (!stillCurrent()) return@launch
            if (bytes == null) { errorMessage = appText(if (tooBig) R.string.ae_too_big else R.string.ae_failed_read); return@launch }
            // O Voltar do sistema ignora o véu de progresso. Mantém o destino
            // estável enquanto a chamada nativa já não pode ser cancelada.
            aeImportExecuting = true
            val json = try {
                withContext(Dispatchers.IO) { engine.importAeData(bytes, name, presetTarget, pick.textPro) }
            } finally {
                aeImportExecuting = false
            }
            if (!stillCurrent()) return@launch
            val result = parseAeImportResult(json, name)
            if (result == null) { errorMessage = appText(R.string.ae_failed_read); return@launch }
            aeImportResult = result
            refreshNow(); refreshDetail()
        }
    }

    private fun parseAeImportResult(json: String, fileName: String): AeImportResult? {
        val report = runCatching { JSONObject(json) }.getOrNull() ?: return null
        fun strings(array: org.json.JSONArray?) = array?.let { a -> (0 until a.length()).map { a.optString(it) } }.orEmpty()
        fun items(key: String) = report.optJSONArray(key)?.let { array ->
            (0 until array.length()).mapNotNull { index ->
                array.optJSONObject(index)?.let {
                    AeImportItem(it.optString("kind"), it.optString("name"), it.optString("reason"), it.optInt("line"),
                        it.optString("reasonKey"), strings(it.optJSONArray("reasonArgs")),
                        it.optString("composition").toULongOrNull()?.toLong() ?: 0L,
                        it.optString("layer").toULongOrNull()?.toLong() ?: 0L, it.optString("layerName"))
                }
            }
        }.orEmpty()
        return AeImportResult(
            report.optBoolean("ok"), fileName, report.optString("kind"), report.optString("message"),
            report.optInt("effects"), report.optInt("keyframes"), report.optInt("layers"),
            report.optInt("expressions"), report.optInt("animators"),
            items("skipped"), items("notes"), report.optInt("changes"),
            report.optString("messageKey"), strings(report.optJSONArray("messageArgs")),
        )
    }

    /**
     * 1.0.8: o arquivo do AE pelo nome, pelos primeiros bytes e pelo MIME (o
     * seletor e o "Abrir com" mandam nomes como "msf:1000123", sem extensão).
     * "aep" (RIFX + Egg!, também o modelo .aet), "zip" (PK), "rar" (Rar!) ou nulo.
     */
    private fun aeSourceKind(uri: Uri, name: String): String? {
        when (name.substringAfterLast('.', "").lowercase()) {
            "aep", "aet" -> return "aep"
            "zip" -> return "zip"
            "rar" -> return "rar"
        }
        val resolver = getApplication<Application>().contentResolver
        val header = ByteArray(12)
        val count = runCatching {
            resolver.openInputStream(uri)?.use { input ->
                var read = 0
                while (read < header.size) {
                    val n = input.read(header, read, header.size - read)
                    if (n <= 0) break
                    read += n
                }
                read
            } ?: 0
        }.getOrDefault(0)
        fun at(offset: Int, text: String) = count >= offset + text.length &&
            text.indices.all { header[offset + it] == text[it].code.toByte() }
        if (at(0, "RIFX") && at(8, "Egg!")) return "aep"
        if (at(0, "PK") && count >= 4 && ((header[2] == 3.toByte() && header[3] == 4.toByte()) ||
                (header[2] == 5.toByte() && header[3] == 6.toByte()))) return "zip"
        if (at(0, "Rar!") && count >= 6 && header[4] == 0x1A.toByte() && header[5] == 7.toByte()) return "rar"
        // .ffx também é RIFX (FaFX): não é projeto. Sem cabeçalho legível, o MIME decide.
        if (at(0, "RIFX")) return null
        val mime = runCatching { resolver.getType(uri) }.getOrNull().orEmpty().lowercase()
        return when {
            mime.contains("zip") -> "zip"
            mime.contains("rar") -> "rar"
            mime.contains("aftereffects") || mime.contains("after-effects") -> "aep"
            else -> null
        }
    }

    /** 1.2.7: preset (.ffx, RIFX + FaFX) ou script (.jsx) do After Effects? */
    private fun isAePresetSource(uri: Uri, name: String): Boolean {
        if (name.substringAfterLast('.', "").lowercase() in setOf("ffx", "jsx")) return true
        val header = ByteArray(12)
        val count = runCatching {
            getApplication<Application>().contentResolver.openInputStream(uri)?.use { input ->
                var read = 0
                while (read < header.size) {
                    val n = input.read(header, read, header.size - read)
                    if (n <= 0) break
                    read += n
                }
                read
            } ?: 0
        }.getOrDefault(0)
        return count >= 12 && String(header, 0, 4, Charsets.US_ASCII) == "RIFX" && String(header, 8, 4, Charsets.US_ASCII) == "FaFX"
    }

    /**
     * 1.0.8: o ZIP traz um .aep/.aet (pacote do AE)? Lê só o diretório central
     * (fim do arquivo), sem descompactar nada. Nulo = não deu para ler (fluxo
     * sem posição, ZIP quebrado): quem chama decide pelo resto.
     */
    private fun zipHasAeProject(uri: Uri): Boolean? = runCatching {
        getApplication<Application>().contentResolver.openFileDescriptor(uri, "r")?.use { descriptor ->
            java.io.FileInputStream(descriptor.fileDescriptor).channel.use { channel ->
                val le = java.nio.ByteOrder.LITTLE_ENDIAN
                fun readAt(position: Long, length: Int): java.nio.ByteBuffer {
                    val buffer = java.nio.ByteBuffer.allocate(length).order(le)
                    var at = position
                    while (buffer.hasRemaining()) {
                        val n = channel.read(buffer, at)
                        if (n <= 0) break
                        at += n
                    }
                    buffer.flip()
                    return buffer
                }
                val size = channel.size()
                if (size < 22) return@use null
                val tailLength = minOf(size, 65_557L).toInt()
                val tail = readAt(size - tailLength, tailLength)
                var eocd = -1
                for (i in tail.limit() - 22 downTo 0) if (tail.getInt(i) == 0x06054b50) { eocd = i; break }
                if (eocd < 0) return@use null
                var cdSize = tail.getInt(eocd + 12).toLong() and 0xffffffffL
                var cdOffset = tail.getInt(eocd + 16).toLong() and 0xffffffffL
                if (cdSize == 0xffffffffL || cdOffset == 0xffffffffL) {
                    // ZIP64: o localizador fica logo antes do fim do diretório.
                    val locator = eocd - 20
                    if (locator < 0 || tail.getInt(locator) != 0x07064b50) return@use null
                    val record = readAt(tail.getLong(locator + 8), 56)
                    if (record.limit() < 56 || record.getInt(0) != 0x06064b50) return@use null
                    cdSize = record.getLong(40)
                    cdOffset = record.getLong(48)
                }
                if (cdSize <= 0 || cdSize > (64L shl 20) || cdOffset < 0 || cdOffset + cdSize > size) return@use null
                val directory = readAt(cdOffset, cdSize.toInt())
                var p = 0
                while (p + 46 <= directory.limit() && directory.getInt(p) == 0x02014b50) {
                    val nameLength = directory.getShort(p + 28).toInt() and 0xffff
                    val extra = directory.getShort(p + 30).toInt() and 0xffff
                    val comment = directory.getShort(p + 32).toInt() and 0xffff
                    if (p + 46 + nameLength > directory.limit()) break
                    val bytes = ByteArray(nameLength)
                    directory.position(p + 46)
                    directory.get(bytes)
                    val entry = String(bytes, Charsets.UTF_8).replace('\\', '/').lowercase()
                    if ((entry.endsWith(".aep") || entry.endsWith(".aet")) && !entry.startsWith("__macosx/") &&
                        !entry.substringAfterLast('/').startsWith("._")) return@use true
                    p += 46 + nameLength + extra + comment
                }
                false
            }
        }
    }.getOrNull()

    /**
     * 1.0.8: "Abrir com" / "Compartilhar" (MainActivity). Projeto do AE
     * (.aep/.aet, .rar, ou .zip com um .aep dentro) vai para a importação do
     * AE; o resto segue como arquivo do projeto do Aurea (.aureaproj etc.).
     */
    fun openExternalFile(uri: Uri) {
        viewModelScope.launch {
            val afterEffects = withContext(Dispatchers.IO) {
                val name = displayName(uri) ?: uri.lastPathSegment.orEmpty()
                when (aeSourceKind(uri, name)) {
                    "aep", "rar" -> true
                    "zip" -> zipHasAeProject(uri) == true
                    else -> false
                }
            }
            if (afterEffects) importHomeAeProject(uri, fromOutside = true) else importProjectFile(uri)
        }
    }

    private class AeProjectTooLarge : java.io.IOException()

    private suspend fun <T> withStagedAeProject(uri: Uri, fileName: String, kind: String, convert: (File) -> T): T? {
        val app = getApplication<Application>()
        val name = fileName.substringAfterLast('/').substringAfterLast('\\')
        // A cópia leva a extensão do tipo detectado (o motor também confere os bytes).
        val nameExt = name.substringAfterLast('.', "").lowercase()
        val ext = if (nameExt in setOf("aep", "aet", "zip", "rar")) nameExt else kind
        val base = (if (nameExt == ext) name.substringBeforeLast('.') else name).replace(':', '_').ifBlank { "project" }
            .let { if (it.toByteArray(Charsets.UTF_8).size <= 230) it else it.take(48) }
        val directory = java.nio.file.Files.createTempDirectory(app.cacheDir.toPath(), "aurea-ae-").toFile()
        val file = File(directory, "$base.$ext")
        try {
            val input = app.contentResolver.openInputStream(uri) ?: return null
            var remaining = if (ext == "aep" || ext == "aet") 256L shl 20 else 8L shl 30
            input.use { source ->
                file.outputStream().use { destination ->
                    val buffer = ByteArray(65_536)
                    while (true) {
                        kotlin.coroutines.coroutineContext.ensureActive()
                        val count = source.read(buffer)
                        if (count < 0) break
                        if (count == 0) return null
                        if (count > remaining) throw AeProjectTooLarge()
                        destination.write(buffer, 0, count)
                        remaining -= count
                    }
                }
            }
            kotlin.coroutines.coroutineContext.ensureActive()
            return convert(file)
        } finally {
            file.delete()
            directory.delete()
        }
    }

    /**
     * Importa um projeto independente na biblioteca, sem trocar o projeto do
     * editor. `fromOutside` ("Abrir com"): vale em qualquer tela, porque a
     * importação não mexe no projeto aberto.
     */
    fun importHomeAeProject(uri: Uri, fromOutside: Boolean = false) {
        if (!whenEngineReady { importHomeAeProject(uri, fromOutside) }) return
        // 1.0.8: a recusa calada parecia "não importa nada"; agora diz o porquê.
        if (screen != Screen.Home && !fromOutside) { showToast(appText(R.string.ae_project_go_home)); return }
        if (!acceptsImport()) return
        busyMessage = appText(R.string.ae_importing)
        launchImport launch@{
            val fileName = withContext(Dispatchers.IO) { displayName(uri) ?: uri.lastPathSegment.orEmpty() }
            val sourceKind = withContext(Dispatchers.IO) { aeSourceKind(uri, fileName) }
            if (sourceKind == null) {
                // 1.2.7: um preset não vira projeto; a mensagem diz onde ele entra.
                errorMessage = if (withContext(Dispatchers.IO) { isAePresetSource(uri, fileName) }) {
                    appText(R.string.ae_err_preset_in_editor, appText(R.string.om_settings_import), appText(R.string.ae_import_menu))
                } else appText(R.string.ae_err_choose_project)
                return@launch
            }
            val fallback = fileName.substringAfterLast('/').let { if (it.contains('.')) it.substringBeforeLast('.') else it }
                .replace(':', ' ').trim().take(60).ifBlank { appText(R.string.project_file_imported_title) }
            val result = try {
                withContext(Dispatchers.IO) {
                    withStagedAeProject(uri, fileName, sourceKind) { inputFile ->
                        val title = uniqueName(fallback)
                        val project = File(directories().projects, "$title.aurea")
                        val json = engine.importAeProjectFile(inputFile.absolutePath, project.absolutePath, title)
                        val report = parseAeImportResult(json, fileName) ?: return@withStagedAeProject null
                        if (report.ok) {
                            if (!project.isFile) return@withStagedAeProject null
                            runCatching {
                                writeTextAtomic(File(project.path + META_SUFFIX), JSONObject().put("title", title).toString())
                            }
                        }
                        report
                    }
                }
            } catch (_: AeProjectTooLarge) {
                errorMessage = appText(R.string.ae_project_too_big)
                return@launch
            }
            busyMessage = null
            if (result == null) {
                errorMessage = appText(R.string.ae_failed_read)
                return@launch
            }
            if (result.ok) refreshProjects()
            aeImportResult = result
        }
    }

    // =========================================================================
    // Plugins de efeito (0.3.0, docs/plugins/README.md): pacotes .aureaplugin ou
    // shaders ISF (.fs) que acrescentam efeitos à categoria "Plugins". O motor
    // valida, compila no aparelho e faz um quadro de teste antes de aceitar.
    // =========================================================================

    private val effectPresetCache = HashMap<Int, List<Pair<String, String>>>()
    var plugins by mutableStateOf<List<com.aurea.aurea.effects.PluginTexts.Plugin>>(emptyList())
        private set

    /** Relê a lista do motor (nomes por idioma para o navegador e os cartões). */
    fun refreshPlugins() {
        if (!engineReady) return
        applyPlugins(engine.pluginsJson())
    }

    /**
     * 1.0.6: o mesmo, lendo o motor fora da main. Abrir o gerenciador de
     * plugins enquanto um plugin compila (a instalação segura o motor) travava
     * a main no `nativeListPlugins` (ANR VER-N49, build 2225).
     */
    suspend fun refreshPluginsOffMain() {
        if (!engineReady) return
        val json = withContext(Dispatchers.Default) { engine.pluginsJson() }
        if (engineReady) applyPlugins(json)
    }

    private fun applyPlugins(json: String) {
        effectPresetCache.clear()
        com.aurea.aurea.effects.PluginTexts.update(json)
        plugins = com.aurea.aurea.effects.PluginTexts.plugins
        com.aurea.aurea.effects.PluginRuntime.attach(this)   // 0.3.4 plugins: rede/seletor e painéis
    }

    /** Instala o arquivo escolhido (cópia temporária: o motor lê caminho). Compila e testa: fora da thread da interface. */
    fun installPlugin(uri: Uri) {
        if (!acceptsImport() || busyMessage != null) return
        val app = getApplication<Application>()
        busyMessage = appText(R.string.plug_installing)
        launchImport launch@{
            val display = displayName(uri) ?: uri.lastPathSegment.orEmpty()
            val result = withContext(Dispatchers.IO) {
                val dir = File(app.cacheDir, "plugin-install").apply { mkdirs() }
                // O id de um ISF sai do nome do arquivo: o nome original fica (só os caracteres seguros).
                val base = File(display).name.replace(Regex("[^A-Za-z0-9._-]"), "_").ifEmpty { "plugin.aureaplugin" }
                val ext = base.substringAfterLast('.', "").lowercase(java.util.Locale.ROOT)
                val temp = File(dir, if (ext == "fs" || ext == "aureaplugin" || ext == "zip") base else "$base.aureaplugin")
                try { copyUri(app, uri, temp); engine.installPlugin(temp.absolutePath) } finally { temp.delete() }
            }
            busyMessage = null
            refreshPlugins()
            catalog = readCatalog()
            specCache.clear()
            if (result.ok) {
                val tag = AppText.resources(app).configuration.locales[0].toLanguageTag()
                val name = plugins.firstOrNull { it.id == result.id }?.let { com.aurea.aurea.effects.PluginTexts.pick(it.names, tag) } ?: result.id
                showToast(appText(R.string.plug_installed, name))
            } else {
                errorMessage = appText(R.string.plug_failed, result.error.ifEmpty { appText(R.string.msg_nao_consegui_ler_esse_arquivo) })
            }
        }
    }

    // 0.3.4 plugins: painéis, scripts e consentimento (effects/PluginRuntime.kt)
    // usam o mesmo motor. Depois de um script mexer no projeto, relê já.
    internal val pluginEngine: AureaEngine get() = engine
    // 0.3.6 Motion Capture (mocap/MocapFlow.kt): o mesmo motor; depois de gravar
    // as keys ou ligar a prévia, relê já.
    internal val mocapEngine: AureaEngine get() = engine
    internal fun afterMocap() = refreshNow()
    internal fun afterPluginScript() = refreshNow()
    internal fun afterPluginCatalogChange() {
        refreshPlugins()
        catalog = readCatalog()
        specCache.clear()
        refreshNow()
    }
    internal fun pluginBusy(message: String?) { busyMessage = message }
    internal fun pluginError(message: String) { errorMessage = message }
    internal fun selectFromPlugin(ids: List<Long>) {
        selection = LinkedHashSet(ids)
        engine.setSelection(selection.toLongArray())
        refreshNow()
    }

    /** Projetos que usam o efeito guardam os valores; reinstalar o plugin devolve o efeito. */
    fun removePlugin(id: String) {
        if (!engineReady) return
        if (engine.removePlugin(id)) {
            refreshPlugins()
            catalog = readCatalog()
            specCache.clear()
            refreshNow()
        }
    }

    /** O motivo da falha (0.2.7): antes toda falha de PSD dizia a mesma coisa. */
    private fun layeredImportError(gif: Boolean, code: Long): String = when {
        gif -> appText(R.string.gif_failed)
        code == 8L || code == 9L -> appText(R.string.psd_failed_too_big)
        code == ERRC_UNSUPPORTED_FORMAT -> appText(R.string.psd_failed_format)
        code == 11L -> appText(R.string.psd_failed_corrupt)
        else -> appText(R.string.psd_failed)
    }

    /** SVG pelo seletor de documentos do sistema. */
    fun importSvg(uri: Uri) {
        if (!acceptsImport()) return
        launchImport launch@{
            val bytes = withContext(Dispatchers.IO) {
                runCatching { getApplication<Application>().contentResolver.openInputStream(uri)?.use { it.readBounded(32 * 1024 * 1024) } }.getOrNull()
            }
            if (bytes == null || bytes.isEmpty()) {
                errorMessage = appText(R.string.msg_nao_foi_possivel_ler_o_svg)
                return@launch
            }
            val name = displayName(uri)?.substringBeforeLast('.') ?: "SVG"
            val id = withContext(Dispatchers.IO) { engine.importSvg(bytes, name) }
            if (id < 0) {
                errorMessage = if (-id == ERRC_UNSUPPORTED_FORMAT) appText(R.string.msg_svg_sem_formas_suportadas) else appText(R.string.msg_nao_foi_possivel_importar_o_svg, -id)
                return@launch
            }
            refreshNow()
            select(id)
        }
    }

    /** Texto no caminho: camada-guia vetorial (0 = desliga). */
    fun setTextPath(pathLayer: Long, offset: Float, perpendicular: Boolean, reverse: Boolean) {
        val id = primary ?: return
        if (!engine.setTextPath(id, pathLayer, offset, perpendicular, reverse)) {
            showToast(appText(R.string.msg_a_guia_precisa_ser_uma_camada))
        }
        refreshNow()
    }

    /** Texto no caminho lido do motor (0.2.7): guia OU máscara da camada, margens no cabeçote. */
    data class TextPathState(
        val guide: Long,
        val mask: Int,
        val firstMargin: Float,
        val lastMargin: Float,
        val perpendicular: Boolean,
        val reverse: Boolean,
        val forceAlign: Boolean,
    ) {
        val onPath get() = guide != 0L || mask >= 0
        companion object {
            fun of(v: LongArray?): TextPathState? {
                if (v == null || v.size < 4) return null
                return TextPathState(
                    guide = v[0],
                    mask = v.getOrElse(4) { -1L }.toInt(),
                    firstMargin = java.lang.Float.intBitsToFloat(v[1].toInt()),
                    lastMargin = java.lang.Float.intBitsToFloat(v.getOrElse(5) { 0L }.toInt()),
                    perpendicular = v[2] != 0L,
                    reverse = v[3] != 0L,
                    forceAlign = v.getOrElse(6) { 0L } != 0L,
                )
            }
        }
    }

    val textPathState: TextPathState? get() = TextPathState.of(textPath)

    /** Texto no caminho completo: margens animáveis, máscara como caminho, forçar alinhamento. */
    fun setTextPathOptions(state: TextPathState) {
        val id = primary ?: return
        val ok = engine.setTextPathOptions(id, if (state.mask >= 0) 0L else state.guide, state.mask, state.firstMargin, state.lastMargin,
            state.perpendicular, state.reverse, state.forceAlign)
        if (!ok) showToast(appText(R.string.msg_a_guia_precisa_ser_uma_camada))
        refreshNow()
    }

    /** Receita do texto 3D da camada principal (nulo = não é texto 3D). */
    /** Receita da Imagem 3D escolhida (campos de [Image3DField]); nulo = não é Imagem 3D. */
    var image3d by mutableStateOf<FloatArray?>(null)
    var text3d by mutableStateOf<Text3DInfo?>(null)
        private set

    // --- Formas 3D (motor: EngineShape3D.cpp; painel: Shape3DSection; palco: ShapePartStage) --
    /** Receita da forma 3D da camada principal (nulo = não é forma 3D). */
    var shape3d by mutableStateOf<Shape3DInfo?>(null)
        private set
    /** Partes no cabeçote ([Shape3DCatalog.PART_FLOATS] cada), relidas com o detalhe. */
    var shapeParts by mutableStateOf<FloatArray?>(null)
        private set
    /** Parte escolhida (−1 = a forma inteira): o gizmo e o dedo no palco passam a mexer nela. */
    var shapePart by mutableIntStateOf(-1)
        private set
    private var shapePartLayer by androidx.compose.runtime.mutableLongStateOf(0L)
    /** O arrasto de parte em curso já abriu o passo de desfazer (o resto vai junto). */
    private var shapeGestureSent = false
    private var shapeGizmoStart: FloatArray? = null

    private fun refreshShape3d(id: Long?) {
        val info = if (id != null && detail?.kind == com.aurea.aurea.ui.theme.LayerType.Model3D.kind) {
            val f = FloatArray(Shape3DInfo.FIELDS)
            Shape3DInfo.of(engine.queryShape3d(id, f), f)
        } else null
        shape3d = if (info != null && info.sameAs(shape3d)) shape3d else info
        shapeParts = if (id != null && info != null) {
            val out = FloatArray(Shape3DCatalog.PART_FLOATS * 8)
            val n = engine.queryShape3dParts(id, out)
            val novo = if (n > 0 && n <= out.size) out.copyOf(n) else null
            if (novo != null && shapeParts?.contentEquals(novo) == true) shapeParts else novo
        } else null
        if (info == null || id != shapePartLayer || shapePart >= info.partCount) shapePart = -1
    }

    // --- Pose do rig 3D (0.1.8): só na Cena 3D, como o modo de pose do Blender --------
    /** Ossos do modelo principal (`query_model_bones`, BONE_FLOATS por osso); nulo = sem rig. */
    var poseBones by mutableStateOf<FloatArray?>(null)
        private set
    /** Modo de pose ligado (a Cena 3D desenha as juntas e o dedo gira o osso). */
    var rigPoseMode by mutableStateOf(false)
        private set
    /** Nó do osso escolhido (−1 = nenhum: o dedo orbita a cena). */
    var poseBone by mutableIntStateOf(-1)
        private set
    private var poseGestureSent = false

    private fun refreshRigPose(id: Long?) {
        val model = id != null && detail?.kind == com.aurea.aurea.ui.theme.LayerType.Model3D.kind
        poseBones = if (model && id != null) {
            val need = engine.queryModelBones(id, null)
            if (need <= 0) null else {
                val out = FloatArray(need)
                val n = engine.queryModelBones(id, out)
                val novo = if (n == need) out else null
                if (novo != null && poseBones?.contentEquals(novo) == true) poseBones else novo
            }
        } else null
        if (poseBones == null) { rigPoseMode = false; poseBone = -1 }
        refreshPoseGizmo(id)
        refreshHumanoid(id)
    }

    fun setRigPose(on: Boolean) {
        rigPoseMode = on && poseBones != null
        if (!rigPoseMode) { poseBone = -1; skeletonPanel = false }
        refreshPoseGizmo(primary)
    }

    fun choosePoseBone(node: Int) {
        poseBone = node
        refreshPoseGizmo(primary)
    }

    // --- Esqueleto 3D (0.4.5): anéis na articulação e painel "Esqueleto" --------------
    // Par do iOS: AureaModel.swift (bloco "Esqueleto 3D"). O motor gira, espelha e
    // grava (EngineRigSkeleton.cpp); aqui só o estado da tela.
    /** Anéis do osso escolhido com raio 1 (`query_bone_gizmo`): o palco escala pelo raio dele. */
    var poseGizmo by mutableStateOf<FloatArray?>(null)
        private set
    /** Esqueleto escondido no palco (o osso escolhido continua com os anéis). */
    var skeletonHidden by mutableStateOf(false)
        private set
    /** IK simples: arrastar a junta escolhida leva os dois ossos acima. */
    var poseIk by mutableStateOf(false)
        private set
    /** Painel "Esqueleto" aberto embaixo da Cena 3D. */
    var skeletonPanel by mutableStateOf(false)
        private set
    /** Pose copiada ({nó, X, Y, Z} por osso) — vale para o mesmo modelo. */
    var poseClipboard by mutableStateOf<FloatArray?>(null)
        private set

    private fun refreshPoseGizmo(id: Long?) {
        val g = if (id != null && rigPoseMode && poseBone >= 0) {
            val out = FloatArray(BONE_GIZMO_FLOATS)
            if (engine.queryBoneGizmo(id, poseBone, 1f, out) == BONE_GIZMO_FLOATS) out else null
        } else null
        if (g == null || poseGizmo?.contentEquals(g) != true) poseGizmo = g
    }

    fun showSkeleton(on: Boolean) { skeletonHidden = !on }
    fun enablePoseIk(on: Boolean) { poseIk = on; if (on) poseMove = false }
    fun openSkeletonPanel(on: Boolean) {
        if (on && !rigPoseMode) animateBones(poseBone)
        skeletonPanel = on && rigPoseMode
    }

    /** Dedo no anel [axis] (0..2 eixo local, 3 = em volta do olhar); px da composição. */
    fun dragPoseRing(axis: Int, x0: Float, y0: Float, x1: Float, y1: Float, radius: Float) {
        val id = primary ?: return
        if (poseBone < 0) return
        val continuing = gestureDepth > 0 && poseGestureSent
        if (engine.dragBoneRing(id, poseBone, axis, x0, y0, x1, y1, radius, continuing) && gestureDepth > 0) poseGestureSent = true
        refreshDetail()
    }

    /** IK simples: a junta escolhida anda (dx, dy) px da composição. */
    fun dragPoseIk(dx: Float, dy: Float) {
        val id = primary ?: return
        if (poseBone < 0) return
        val continuing = gestureDepth > 0 && poseGestureSent
        if (engine.dragBoneIk(id, poseBone, dx, dy, continuing) && gestureDepth > 0) poseGestureSent = true
        refreshDetail()
    }

    /** Rotação do osso nos campos numéricos (graus, Euler da camada). Um passo de desfazer. */
    fun setBoneRotation(node: Int, x: Float, y: Float, z: Float) {
        val id = primary ?: return
        if (!engine.setBoneRotations(id, floatArrayOf(node.toFloat(), x, y, z), false)) showToast(appText(R.string.shape3d_key_outside))
        refreshNow()
    }

    /** Zera a rotação do osso escolhido (ou de todos) no cabeçote; key se o osso anima. */
    fun zeroPose(all: Boolean) {
        val id = primary ?: return
        val b = poseBones ?: return
        val rows = ArrayList<Float>()
        for (i in 0 until b.size / BONE_FLOATS) {
            val o = i * BONE_FLOATS
            val node = b[o].toInt()
            if (!all && node != poseBone) continue
            if (b[o + 2] == 0f && b[o + 3] == 0f && b[o + 4] == 0f) continue
            rows += node.toFloat(); rows += 0f; rows += 0f; rows += 0f
        }
        if (rows.isEmpty()) return
        if (!engine.setBoneRotations(id, rows.toFloatArray(), false)) showToast(appText(R.string.shape3d_key_outside))
        thumbnails.unalias(id)
        refreshNow()
    }

    fun copyPose() {
        val b = poseBones ?: return
        val rows = FloatArray(b.size / BONE_FLOATS * 4)
        for (i in 0 until b.size / BONE_FLOATS) {
            val o = i * BONE_FLOATS
            rows[i * 4] = b[o]; rows[i * 4 + 1] = b[o + 2]; rows[i * 4 + 2] = b[o + 3]; rows[i * 4 + 3] = b[o + 4]
        }
        poseClipboard = rows
        showToast(appText(R.string.skeleton_pose_copied))
    }

    /** Cola a pose copiada nos ossos que este modelo tem (um passo de desfazer). */
    fun pastePose() {
        val id = primary ?: return
        val clip = poseClipboard ?: return
        val b = poseBones ?: return
        val nodes = HashSet<Int>()
        for (i in 0 until b.size / BONE_FLOATS) nodes += b[i * BONE_FLOATS].toInt()
        val rows = ArrayList<Float>()
        for (i in 0 until clip.size / 4) if (clip[i * 4].toInt() in nodes) for (k in 0 until 4) rows += clip[i * 4 + k]
        if (rows.isEmpty() || !engine.setBoneRotations(id, rows.toFloatArray(), false)) {
            showToast(appText(R.string.skeleton_paste_failed)); return
        }
        thumbnails.unalias(id)
        refreshNow()
    }

    /** Espelhar: o osso escolhido no par dele, ou a pose inteira ([all]). */
    fun mirrorPose(all: Boolean) {
        val id = primary ?: return
        if (!all && poseBone < 0) return
        if (!engine.mirrorBonePose(id, if (all) -1 else poseBone)) {
            showToast(appText(if (all) R.string.skeleton_mirror_nothing else R.string.skeleton_no_partner)); return
        }
        thumbnails.unalias(id)
        refreshNow()
    }

    fun bonePartner(node: Int): Int = primary?.let { engine.boneMirrorPartner(it, node) } ?: -1

    /** Dedo na cena: gira o osso escolhido (px da composição; twist em graus). */
    fun dragPoseBone(dx: Float, dy: Float, twist: Float) {
        val id = primary ?: return
        if (poseBone < 0) return
        val continuing = gestureDepth > 0 && poseGestureSent
        // 0.3.6: "Mover" desloca o osso (o quadril) no plano da vista em vez de girar.
        val sent = if (poseMove && twist == 0f) engine.dragBoneTranslate(id, poseBone, dx, dy, continuing)
                   else engine.dragBone(id, poseBone, dx, dy, twist, continuing)
        if (sent && gestureDepth > 0) poseGestureSent = true
        refreshDetail()
    }

    fun endPoseGesture() { poseGestureSent = false }

    /** Keyframe da pose no cabeçote: o osso escolhido, ou todos ([all]). */
    fun togglePoseKey(all: Boolean) {
        val id = primary ?: return
        val node = if (all) -1 else poseBone
        if (!all && node < 0) return
        if (engine.toggleBoneKey(id, node) < 0) showToast(appText(R.string.shape3d_key_outside))
        refreshNow()
    }

    fun resetPose(all: Boolean) {
        val id = primary ?: return
        engine.resetBonePose(id, if (all) -1 else poseBone)
        thumbnails.unalias(id)
        refreshNow()
    }

    // --- AutoRig 3D (0.3.6 BETA) — Engine::humanoid_* / autorig_* (rig/AutoRig.hpp) -------
    // Par do iOS: AureaModel.swift (bloco "AutoRig 3D"). O motor faz a detecção, os pesos,
    // o IK e as keys; aqui só o estado da tela e o acompanhamento do trabalho assíncrono.
    /** 0 sem esqueleto, 1 esqueleto não humanoide, 2 rig compatível, 3 AutoRig. */
    var humanoidStatus by mutableIntStateOf(0)
        private set
    /** Trabalho do AutoRig: 0 parado, 1 processando, 2 pronto, 3 falhou, 4 cancelado. */
    var autoRigState by mutableIntStateOf(0)
        private set
    var autoRigProgress by mutableFloatStateOf(0f)
        private set
    /** "Corrigir esqueleto": a Cena 3D mostra as 17 juntas canônicas. */
    var rigFixMode by mutableStateOf(false)
        private set
    /** Juntas canônicas (`query_humanoid_joints`, HUMANOID_JOINT_FLOATS por osso). */
    var humanoidJoints by mutableStateOf<FloatArray?>(null)
        private set
    /** Controladores IK (`query_humanoid_ik`, HUMANOID_IK_FLOATS por membro). */
    var humanoidIk by mutableStateOf<FloatArray?>(null)
        private set
    /** Osso escolhido no modo de pose desloca em vez de girar (o quadril). */
    var poseMove by mutableStateOf(false)
        private set
    private var autoRigJob: kotlinx.coroutines.Job? = null

    private fun refreshHumanoid(id: Long?) {
        val model = id != null && detail?.kind == com.aurea.aurea.ui.theme.LayerType.Model3D.kind
        humanoidStatus = if (model && id != null) engine.humanoidStatus(id).coerceAtLeast(0) else 0
        fun query(f: (FloatArray?) -> Int): FloatArray? {
            val need = f(null)
            if (need <= 0) return null
            val out = FloatArray(need)
            return if (f(out) == need) out else null
        }
        val joints = if (model && id != null && humanoidStatus >= 1) query { engine.queryHumanoidJoints(id, it) } else null
        if (joints == null || humanoidJoints?.contentEquals(joints) != true) humanoidJoints = joints
        val ik = if (model && id != null && humanoidStatus >= 2) query { engine.queryHumanoidIk(id, it) } else null
        if (ik == null || humanoidIk?.contentEquals(ik) != true) humanoidIk = ik
        if (humanoidJoints == null) rigFixMode = false
    }

    private fun autoRigError(code: Int): String = appText(when (code) {
        1 -> R.string.rig3d_err_1; 2 -> R.string.rig3d_err_2; 3 -> R.string.rig3d_err_3; 4 -> R.string.rig3d_err_4
        5 -> R.string.rig3d_err_5; 6 -> R.string.rig3d_err_6; 7 -> R.string.rig3d_err_7; 8 -> R.string.rig3d_err_8
        else -> R.string.rig3d_err_9
    })

    /** Acompanha o trabalho do motor até acabar (progresso real; cancelar no meio). */
    private fun watchAutoRig() {
        autoRigJob?.cancel()
        autoRigState = 1
        autoRigProgress = 0f
        autoRigJob = viewModelScope.launch {
            while (true) {
                val p = engine.autoRigProgress()
                autoRigProgress = p[1].coerceIn(0f, 1f)
                val state = p[0].toInt()
                if (state != 1) {
                    autoRigState = state
                    when (state) {
                        2 -> showToast(appText(R.string.rig3d_done))
                        3 -> errorMessage = autoRigError(p[2].toInt())
                        4 -> showToast(appText(R.string.rig3d_err_5))
                    }
                    primary?.let { thumbnails.unalias(it) }
                    refreshNow()
                    break
                }
                kotlinx.coroutines.delay(120)
            }
        }
    }

    /** "AutoRig 3D" nas opções da camada 3D. */
    fun startAutoRig() {
        val id = primary ?: return
        if (autoRigState == 1) return
        if (engine.autoRigStart(id)) watchAutoRig() else {
            val p = engine.autoRigProgress()
            errorMessage = autoRigError(p[2].toInt())
        }
    }

    fun cancelAutoRig() {
        engine.autoRigCancel()
    }

    /** Liga "Corrigir esqueleto" (sai do modo de pose). */
    fun setRigFix(on: Boolean) {
        rigFixMode = on && humanoidJoints != null
        if (rigFixMode) { setRigPose(false); if (!sceneEditor) enterSceneEditor() }
    }

    /** AutoRig: a junta solta no ponto (px da composição) — recalcula os pesos. */
    fun moveHumanoidJoint(bone: Int, x: Float, y: Float) {
        val id = primary ?: return
        if (autoRigState == 1) return
        if (engine.humanoidMoveJoint(id, bone, x, y)) watchAutoRig()
    }

    /** Rig importado: o osso canônico passa a ser o nó [node] (−1 = nenhum). */
    fun assignHumanoidBone(bone: Int, node: Int) {
        val id = primary ?: return
        if (engine.humanoidAssignBone(id, bone, node)) { thumbnails.unalias(id); refreshNow() }
    }

    fun modelNodeName(node: Int): String = primary?.let { engine.modelNodeName(it, node) } ?: ""

    /** "Animar ossos": abre a Cena 3D no modo de pose, com o osso escolhido. */
    fun animateBones(node: Int = -1) {
        if (!sceneEditor) enterSceneEditor()
        rigFixMode = false
        setRigPose(true)
        if (node >= 0 && rigPoseMode) choosePoseBone(node)
    }

    fun choosePoseMove(on: Boolean) { poseMove = on; if (on) poseIk = false }

    fun setHumanoidIk(limb: Int, on: Boolean) {
        val id = primary ?: return
        if (engine.humanoidSetIk(id, limb, on)) { thumbnails.unalias(id); refreshNow() }
    }

    fun dragHumanoidIk(limb: Int, pole: Boolean, dx: Float, dy: Float) {
        val id = primary ?: return
        val continuing = gestureDepth > 0 && poseGestureSent
        if (engine.dragHumanoidIk(id, limb, pole, dx, dy, continuing) && gestureDepth > 0) poseGestureSent = true
        refreshDetail()
    }

    fun toggleHumanoidIkKey(limb: Int) {
        val id = primary ?: return
        if (engine.toggleHumanoidIkKey(id, limb) < 0) showToast(appText(R.string.shape3d_key_outside))
        refreshNow()
    }

    /** A parte escolhida vale só para ESTA camada (outra camada = a forma inteira). */
    fun shapePartOf(id: Long?): Int {
        // Lê os três estados SEMPRE (sem curto-circuito): quem desenha fica inscrito em todos.
        val part = shapePart
        val layer = shapePartLayer
        val info = shape3d
        return if (id != null && id == layer && info != null) part else -1
    }

    /** Escolhe a parte (−1 = a forma inteira). */
    fun chooseShapePart(part: Int) {
        val id = primary ?: return
        shapePartLayer = id
        shapePart = part.coerceIn(-1, (shape3d?.partCount ?: 0) - 1)
        refreshNow()
    }

    fun addShape3D(kind: Int): Long {
        val name = appText(Shape3DCatalog.names.getOrElse(kind) { R.string.shape3d_title })
        val id = engine.addShape3d(kind, name)
        if (id < 0) {
            errorMessage = appText(R.string.shape3d_add_failed)
            return -1
        }
        refreshNow()
        select(id)
        return id
    }

    /**
     * Divide o cubo da camada principal em [count] fatias no eixo [axis] (0 X, 1 Y, 2 Z).
     * O motor transforma a camada num nulo 3D (mesmo id, mesmo movimento) com as fatias
     * filhas; cada fatia vira uma camada normal (timeline, toque no palco, apagar).
     * A seleção fica no grupo, para mover tudo junto logo depois. Um passo de desfazer.
     */
    fun splitShape3D(axis: Int, count: Int): Boolean {
        val id = primary ?: return false
        val group = engine.splitShape3d(id, axis.coerceIn(0, 2), count)
        if (group < 0) {
            errorMessage = appText(R.string.shape3d_split_failed)
            return false
        }
        shapePart = -1
        refreshNow()
        select(group)
        showToast(appText(R.string.shape3d_split_done, count))
        return true
    }

    /** Os 9 canais da parte no cabeçote (posição, rotação °, escala). */
    fun shapePartValues(part: Int): FloatArray? {
        val p = shapeParts ?: return null
        val o = part * Shape3DCatalog.PART_FLOATS
        return if (part >= 0 && o + Shape3DCatalog.PART_FLOATS <= p.size) p.copyOfRange(o, o + 9) else null
    }

    /** Bits (canal) com keyframe e com key no cabeçote. */
    fun shapePartKeyBits(part: Int): Pair<Int, Int> {
        val p = shapeParts ?: return 0 to 0
        val o = part * Shape3DCatalog.PART_FLOATS
        return if (part >= 0 && o + Shape3DCatalog.PART_FLOATS <= p.size) p[o + 9].toInt() to p[o + 10].toInt() else 0 to 0
    }

    /** Grava os canais [mask] da parte (canal animado = keyframe no cabeçote). */
    fun setShapePartTransform(part: Int, values: FloatArray, mask: Int) {
        val id = primary ?: return
        val continuing = gestureDepth > 0 && shapeGestureSent
        if (engine.setShape3dPart(id, part, values, mask, continuing) && gestureDepth > 0) shapeGestureSent = true
        refreshNow()
    }

    /** Base do gizmo na parte (rotação ou escala XYZ), congelada no começo do gesto. */
    fun shapeGizmoBase(rotate: Boolean): FloatArray? {
        val part = shapePartOf(primary)
        if (part < 0) return null
        val v = shapePartValues(part) ?: return null
        shapeGizmoStart = v
        val first = if (rotate) 3 else 6
        return v.copyOfRange(first, first + 3)
    }

    private fun shapeGizmoComponents(base: Int, values: FloatArray) {
        val part = shapePartOf(primary)
        val start = shapeGizmoStart ?: shapePartValues(part) ?: return
        if (part < 0 || values.size < 3 || values.any { !it.isFinite() }) return
        val first = when (base) {
            TrackProperty.ROTATION_X -> 3
            TrackProperty.SCALE_X -> 6
            else -> return
        }
        val out = start.copyOf()
        for (i in 0..2) {
            // O modelo tem Y para cima e Z para fora da tela; o gizmo fala em eixos
            // da composição (Y para baixo, Z para dentro): giro em Y e Z troca o sinal.
            out[first + i] = if (first == 3 && i > 0) start[first + i] - (values[i] - start[first + i]) else values[i]
        }
        setShapePartTransform(part, out, 0b111 shl first)
    }

    /** Dedo no palco: a parte anda [dx], [dy] px da composição no plano que a câmera vê de frente. */
    fun shapePartDragScreen(dx: Float, dy: Float) {
        val id = primary ?: return
        val part = shapePartOf(id)
        if (part < 0) return
        val g = FloatArray(8)
        if (!engine.queryShape3dPartGizmo(id, part, GIZMO_LENGTH, g, false)) return
        val ax = FloatArray(3) { g[(it + 1) * 2] - g[0] }
        val ay = FloatArray(3) { g[(it + 1) * 2 + 1] - g[1] }
        var u = 0; var v = 1; var area = -1f
        for ((i, j) in arrayOf(0 to 1, 0 to 2, 1 to 2)) {
            val a = kotlin.math.abs(ax[i] * ay[j] - ay[i] * ax[j])
            if (a > area) { area = a; u = i; v = j }
        }
        if (area < 1f) return
        val det = ax[u] * ay[v] - ay[u] * ax[v]
        val a = (dx * ay[v] - dy * ax[v]) / det
        val b = (ax[u] * dy - ay[u] * dx) / det
        val base = FloatArray(3); val pu = FloatArray(3); val pv = FloatArray(3)
        if (!engine.shape3dPartMove(id, part, u, 0f, base) || !engine.shape3dPartMove(id, part, u, a * GIZMO_LENGTH, pu) ||
            !engine.shape3dPartMove(id, part, v, b * GIZMO_LENGTH, pv)) return
        setShapePartTransform(part, FloatArray(9) { if (it < 3) pu[it] + pv[it] - base[it] else 0f }, 0b111)
    }

    /** Pinça no palco: escala uniforme × [factor] e giro na tela [twistDeg] (horário), sobre a base do começo. */
    fun shapePartPinch(start: FloatArray, factor: Float, twistDeg: Float) {
        val part = shapePartOf(primary)
        if (part < 0 || start.size < 9 || !factor.isFinite() || !twistDeg.isFinite()) return
        val out = start.copyOf()
        for (i in 6..8) out[i] = (start[i] * factor).let { if (kotlin.math.abs(it) < 0.01f) 0.01f else it.coerceIn(-100f, 100f) }
        // Horário na tela = giro negativo em Z do modelo (Z aponta para quem olha).
        out[5] = start[5] - twistDeg
        setShapePartTransform(part, out, 0b111 shl 6 or (1 shl 5))
    }

    fun toggleShapePartKey(part: Int) {
        val id = primary ?: return
        if (engine.toggleShape3dPartKey(id, part) < 0) showToast(appText(R.string.shape3d_key_outside))
        refreshNow()
    }

    fun resetShapePart(part: Int) {
        val id = primary ?: return
        engine.resetShape3dPart(id, part)
        refreshNow()
    }

    private var pendingShapeColor: Pair<Int, FloatArray>? = null
    private val applyShapeColor = Runnable {
        val id = primary ?: return@Runnable
        val (part, rgba) = pendingShapeColor ?: return@Runnable
        pendingShapeColor = null
        engine.setShape3dPartStyle(id, part, rgba, null)
        refreshNow()
    }

    /** Cor da parte (−1 = todas). Arrasto na roda de cor: a malha acompanha em passos curtos. */
    fun setShapePartColor(part: Int, rgba: FloatArray) {
        val info = shape3d ?: return
        shape3d = info.copy(colors = info.colors.mapIndexed { i, c -> if (part < 0 || i == part) rgba.copyOf() else c })
        pendingShapeColor = part to rgba.copyOf()
        typingHandler.removeCallbacks(applyShapeColor)
        typingHandler.postDelayed(applyShapeColor, 90)
    }

    /**
     * Imagem da galeria na parte (−1 = na forma inteira): decodificada aqui
     * (qualquer formato que o Android lê, já girada pelo EXIF), reduzida a
     * 2048 px e gravada em `projetos/formas3d/` — o projeto guarda o caminho
     * relativo e a imagem viaja com ele.
     */
    fun setShapePartImage(part: Int, uri: Uri, textTexture: Boolean = false) {
        if (!acceptsImport()) return
        val id = primary ?: return
        busyMessage = appText(R.string.app_importing_image)
        launchImport launch@{
            val ok = withContext(Dispatchers.IO) {
                val before = System.currentTimeMillis()
                val file = saveShapeImage(uri) ?: return@withContext false
                val applied = if (textTexture) engine.setText3dTexture(id, file.absolutePath)
                    else engine.setShape3dPartStyle(id, part, null, file.absolutePath)
                // O nome é o conteúdo: a mesma imagem já usada em outra forma é o mesmo arquivo.
                if (!applied && file.lastModified() >= before - 2_000) file.delete()
                applied
            }
            busyMessage = null
            if (!ok) errorMessage = appText(R.string.msg_nao_foi_possivel_importar_a_imagem)
            refreshNow()
        }
    }

    fun shapePbrOptions(layer: Long, options: FloatArray): Int = engine.queryShapePbr(layer, options)

    /** 1.2.0 (F7): material PBR em ZIP → materiais reconhecidos pelo motor (extraídos em projetos/materiais/). */
    suspend fun importPbrArchive(uri: Uri): Pair<Int, List<PbrArchiveMaterial>> =
        withContext(Dispatchers.IO) { PbrArchiveMaterial.import(getApplication(), engine, uri) }

    fun applyShapePbr(layer: Long, edits: Map<Int, Uri?>, options: FloatArray, done: (Int) -> Unit) {
        if (!acceptsImport() || primary != layer) { done(32); return }
        busyMessage = appText(R.string.pbr_applying)
        launchImport {
            val code = try {
                withContext(Dispatchers.IO) {
                    val paths = arrayOfNulls<String>(13)
                    for ((slot, uri) in edits) {
                        paths[slot] = if (uri == null) "" else
                            saveShapeImage(uri, lossless = true)?.absolutePath ?: return@withContext 14
                    }
                    engine.setShapePbr(layer, paths, options)
                }
            } catch (cancelled: CancellationException) {
                throw cancelled
            } catch (error: OutOfMemoryError) {
                Log.w(TAG, "PBR import exceeded available memory", error)
                8
            } catch (error: Exception) {
                Log.w(TAG, "PBR import failed", error)
                10
            }
            busyMessage = null
            refreshNow()
            done(code)
        }
    }

    // --- Efeitos de parte 3D (beta 12/10/2026; Object3DEffects.cpp) -------------
    /** Nome de cada parte da camada 3D escolhida (vazio = o arquivo não deu nome). */
    fun modelPartNames(includeJoints: Boolean = false): List<String> = primary?.let { engine.modelPartNames(it, includeJoints).toList() } ?: emptyList()

    /**
     * Põe "Animar parte 3D", "Esconder partes 3D" ou "Trocar textura 3D" já
     * apontando para a parte `part` (0 = a 1ª). O motor faz tudo num passo de
     * desfazer; os ajustes e keyframes ficam no painel de Efeitos.
     */
    fun addPartEffect(key: String, part: Int): Boolean {
        val id = primary ?: return false
        val fx = engine.addPartEffect(id, com.aurea.aurea.editor.panels.effectTypeId(key), part.coerceAtLeast(0))
        refreshNow()
        if (fx < 0) { showToast(appText(R.string.fx3d_add_failed)); return false }
        return true
    }

    /** A imagem do "Trocar textura 3D" (cópia reduzida em projetos/formas3d, como a imagem das partes). */
    fun setEffectImage(uri: Uri, effect: Int) {
        if (!acceptsImport()) return
        val id = primary ?: return
        busyMessage = appText(R.string.app_importing_image)
        launchImport launch@{
            val ok = withContext(Dispatchers.IO) {
                val file = saveShapeImage(uri) ?: return@withContext false
                engine.setEffectImage(id, effect, file.absolutePath)
            }
            busyMessage = null
            if (!ok) errorMessage = appText(R.string.msg_nao_foi_possivel_importar_a_imagem)
            refreshNow()
        }
    }

    fun effectImageName(effect: Int): String = primary?.let { engine.effectImageName(it, effect) } ?: ""

    fun clearShapePartImage(part: Int) {
        val id = primary ?: return
        engine.setShape3dPartStyle(id, part, null, "")
        refreshNow()
    }

    fun clearText3DTexture() {
        primary?.let { engine.setText3dTexture(it, "") }
        refreshNow()
    }

    fun hasText3DTexture(): Boolean = primary?.let { engine.queryText3dTexture(it).isNotEmpty() } ?: false

    // --- 0.3.6 Textura do material (Engine::set_material_texture_*) -----------------------
    /** O que cobre o material [material] do objeto 3D escolhido: tipo (0 nada, 1 imagem, 2 camada) e nome. */
    fun materialTexture(material: Int): Pair<Int, String> {
        val id = primary ?: return 0 to ""
        val out = LongArray(2)
        val name = engine.queryMaterialTexture(id, material, out)
        return out[0].toInt() to name
    }

    /** As camadas que podem virar textura deste objeto (id, nome), de cima para baixo. */
    fun materialTextureLayers(): List<Pair<Long, String>> {
        val id = primary ?: return emptyList()
        val names = layers.associate { it.id to it.name }
        return engine.materialTextureLayers(id).map { it to (names[it] ?: "") }
    }

    /** Cobre o material com uma imagem do aparelho (um passo de desfazer). */
    fun setMaterialTextureImage(material: Int, uri: Uri) {
        if (!acceptsImport()) return
        val id = primary ?: return
        busyMessage = appText(R.string.app_importing_image)
        launchImport launch@{
            val ok = withContext(Dispatchers.IO) {
                val file = saveShapeImage(uri) ?: return@withContext false
                engine.setMaterialTextureImage(id, material, file.absolutePath)
            }
            busyMessage = null
            if (!ok) errorMessage = appText(R.string.env3d_texture_error)
            refreshNow()
        }
    }

    /** Cobre o material com a camada [source] da composição (renderizada a cada quadro). */
    fun setMaterialTextureLayer(material: Int, source: Long) {
        val id = primary ?: return
        if (!engine.setMaterialTextureLayer(id, material, source)) errorMessage = appText(R.string.env3d_texture_error)
        refreshNow()
    }

    /** Volta à textura do arquivo. */
    fun clearMaterialTexture(material: Int) {
        val id = primary ?: return
        engine.clearMaterialTexture(id, material)
        refreshNow()
    }

    private fun saveShapeImage(uri: Uri, lossless: Boolean = false): File? = try {
        val app = getApplication<Application>()
        var bmp = AureaEngine.decodeBitmapRgba(app, uri, 2048) ?: throw IllegalStateException("imagem ilegivel")
        var temporary: File? = null
        try {
            val longest = maxOf(bmp.width, bmp.height)
            if (longest > 2048) {
                val k = 2048f / longest
                val scaled = Bitmap.createScaledBitmap(bmp, maxOf(1, (bmp.width * k).toInt()), maxOf(1, (bmp.height * k).toInt()), true)
                if (scaled !== bmp) bmp.recycle()
                bmp = scaled
            }
            val png = lossless || bmp.hasAlpha()
            val dir = File(File(app.filesDir, "projetos"), "formas3d").apply { mkdirs() }
            val temp = File.createTempFile("imagem-", ".tmp", dir).also { temporary = it }
            val digest = java.security.MessageDigest.getInstance("SHA-1")
            java.security.DigestOutputStream(FileOutputStream(temp), digest).use { out ->
                if (!bmp.compress(if (png) Bitmap.CompressFormat.PNG else Bitmap.CompressFormat.JPEG, 92, out))
                    throw java.io.IOException("image encoding failed")
            }
            val hash = digest.digest().joinToString("") { "%02x".format(it) }
            val dst = File(dir, "$hash.${if (png) "png" else "jpg"}")
            if (!dst.exists() && !temp.renameTo(dst)) throw java.io.IOException("image write failed")
            dst
        } finally { bmp.recycle(); temporary?.delete() }
    } catch (e: Exception) {
        Log.w(TAG, "imagem da forma 3D falhou: ${e.javaClass.simpleName}: ${e.message}")
        null
    }

    /**
     * 0.5.4: o texto 3D é pago (AureaHyper). Toda entrada que CRIA texto 3D passa
     * por aqui; sem o acesso ([com.aurea.aurea.effects.Text3DGate]) nada é criado e
     * o editor abre a tela bloqueada do Hyper ([hyperLockedPrompt]). `gate = false`
     * só para a bateria de estresse (diagnóstico de render, projeto descartável).
     */
    fun addText3D(openEditor: Boolean = true, gate: Boolean = true, helical: Boolean = false): Long {
        if (gate && com.aurea.aurea.effects.Text3DGate.locked()) {
            showToast(appText(R.string.text3d_locked))
            hyperLockedPrompt = true
            return -1
        }
        val label = if (helical) "AUREA AUREA AUREA" else appText(R.string.target_text)
        val recipe = Text3DInfo(
            label, 0.25f, 1, floatArrayOf(1f, 1f, 1f, 1f),
            helix = helical,
            tubular = helical,
            tubeRadius = if (helical) .027f else .045f,
        )
        val id = engine.addText3d(label, recipe.toFields())
        if (id < 0) {
            errorMessage = appText(R.string.msg_nao_foi_possivel_criar_o_texto, -id)
            return -1
        }
        refreshNow()
        select(id)
        if (openEditor) openTextEdit(selectAll = true)   // Omega conteúdo: o modo de texto
        return id
    }

    /**
     * + › 3D › PNG para 3D. A transparência da imagem dá a silhueta do objeto; a
     * imagem vai em `projetos/formas3d/`, como as das formas 3D, e viaja com o projeto.
     */
    fun addImage3D(uri: Uri) {
        if (!acceptsImport()) return
        busyMessage = appText(R.string.image3d_creating)
        launchImport launch@{
            var opaque = false
            val id = withContext(Dispatchers.IO) {
                val file = saveShapeImage(uri) ?: return@withContext -17L   // Errc::UnsupportedFormat
                opaque = file.extension == "jpg"
                engine.addImage3d(file.absolutePath, appText(R.string.image3d_layer))
            }
            busyMessage = null
            refreshNow()
            if (id < 0) {
                errorMessage = appText(if (id == -2L) R.string.image3d_err_empty else text3dErrorMessage((-id).toInt()) ?: R.string.msg_nao_foi_possivel_importar_a_imagem)
                return@launch
            }
            select(id)
            if (opaque) showToast(appText(R.string.image3d_no_alpha))
        }
    }

    /**
     * + › 3D › Terreno 3D. O motor gera e assa fora da main thread (TerrainState);
     * `onMade` roda com a camada já escolhida (a tela abre o painel do terreno).
     */
    fun addTerrain(preset: Int, onMade: () -> Unit = {}) {
        if (!acceptsImport()) return
        busyMessage = appText(R.string.terrain_creating)
        terrain.add(preset, appText(R.string.terrain_layer)) { id ->
            busyMessage = null
            if (id >= 0) onMade()
        }
    }

    private var image3dPending = false
    private var image3dPendingLayer = 0L
    private val applyImage3d = Runnable {
        val id = image3dPendingLayer.takeIf { image3dPending && it != 0L } ?: primary
        if (id != null) image3d?.let { pushImage3D(id, it) }
    }

    /** Muda a receita. `lazy`: arrasto, a malha acompanha em passos de 90 ms. */
    fun setImage3D(lazy: Boolean = false, change: (FloatArray) -> Unit) {
        val id = primary ?: return
        val next = image3d?.copyOf()?.also(change) ?: return
        image3d = next
        typingHandler.removeCallbacks(applyImage3d)
        if (lazy) {
            image3dPending = true
            image3dPendingLayer = id
            typingHandler.postDelayed(applyImage3d, 90)
            return
        }
        pushImage3D(id, next)
    }

    /** O fim do gesto manda a receita pendente dentro do mesmo desfazer (ver flushText3D). */
    private fun flushImage3D() {
        if (destroyed || !ready || !image3dPending) return
        typingHandler.removeCallbacks(applyImage3d)
        val id = image3dPendingLayer.takeIf { it != 0L } ?: primary
        val values = image3d
        if (id != null && values != null) pushImage3D(id, values) else image3dPending = false
    }

    fun applyImage3DPreset(preset: Text3DPreset) {
        val id = primary ?: return
        flushImage3D()
        rebuildMesh({ engine.applyImage3dPreset(id, preset.ordinal) }) {
            reportText3D(it)
            refreshNow()
        }
    }

    /**
     * Refaz a malha inteira (material do texto 3D ou da imagem 3D) fora da thread da tela. A malha
     * leve fica pronta dentro de [MESH_WAIT_MS] e segue como antes, no mesmo toque. Num texto
     * longo em aparelho lento ela passa de segundos (ANR da 1.2.5 em nativeApplyText3dPreset): aí
     * entra o véu de ocupado, que segura os toques, e nenhuma edição passa na frente desta.
     */
    private fun rebuildMesh(work: () -> Boolean, done: (Boolean) -> Unit) {
        val task = java.util.concurrent.FutureTask { work() }
        val running = viewModelScope.launch(Dispatchers.IO) { task.run() }
        try {
            done(task.get(MESH_WAIT_MS, java.util.concurrent.TimeUnit.MILLISECONDS))
            return
        } catch (_: java.util.concurrent.TimeoutException) {
            // segue abaixo, sem prender a tela
        }
        val message = appText(R.string.msg_preparando)
        busyMessage = message
        viewModelScope.launch {
            running.join()
            if (busyMessage == message) busyMessage = null
            if (!destroyed) done(task.get())
        }
    }

    private fun pushImage3D(id: Long, values: FloatArray) {
        image3dPending = false
        reportText3D(engine.setImage3d(id, values))
        refreshNow()
    }

    /** Aplica a receita (a malha é gerada de novo). Digitação agrupada como no texto 2D. */
    fun setText3D(info: Text3DInfo, typing: Boolean = false, lazy: Boolean = false) {
        val id = primary ?: return
        text3d = info
        if (lazy || typing) text3dPendingLayer = id
        if (lazy) {
            text3dPending = true
            // Arrasto (cor, profundidade): a malha acompanha em passos curtos. Relatório #27:
            // limite de frequência — antes cada movimento cancelava e reagendava, e com o
            // dedo andando a malha só mudava ao soltar.
            if (!text3dLazyPosted) {
                text3dLazyPosted = true
                typingHandler.postDelayed(applyText3d, 90)
            }
            return
        }
        if (typing) {
            text3dPending = true
            if (!textEditing) {
                textEditing = true
                beginGesture("editar texto 3D")
            }
            typingHandler.removeCallbacks(closeTyping)
            typingHandler.postDelayed(closeTyping, 1000)
            // A malha segue a digitação com um respiro (não uma malha por tecla).
            typingHandler.removeCallbacks(applyText3d); text3dLazyPosted = false
            typingHandler.postDelayed(applyText3d, 250)
            return
        }
        typingHandler.removeCallbacks(applyText3d); text3dLazyPosted = false
        text3dPending = false
        if (info.content.isBlank()) return
        // Troca de uma vez (fonte, hélice, chanfro): a mesma malha inteira do preset (ver rebuildMesh).
        rebuildMesh({ engine.setText3d(id, info.content, info.toFields(), info.fontPath) }) {
            reportText3D(it)
            refreshNow()
        }
    }

    private var text3dPending = false
    /** Camada dona da receita pendente (a seleção pode mudar antes dos 90/250 ms). */
    private var text3dPendingLayer = 0L
    private var text3dLazyPosted = false
    private val applyText3d = Runnable {
        text3dLazyPosted = false
        val id = text3dPendingLayer.takeIf { text3dPending && it != 0L } ?: primary
        if (id != null) text3d?.let { pushText3D(id, it) }
    }

    /**
     * Beta 2026-10-03 ("profundidade e chanfro do texto 3D não mudam"): o fim do
     * arrasto chamava refreshNow() ANTES de a receita pendente (90 ms) ir ao
     * motor; o refresh relia a receita antiga para `text3d` e o envio atrasado
     * mandava de volta o valor velho. Agora o fim do gesto envia a pendente
     * primeiro (dentro do mesmo desfazer) e o refresh não a sobrescreve.
     */
    private fun flushText3D() {
        if (destroyed || !ready) return
        if (!text3dPending) return
        typingHandler.removeCallbacks(applyText3d); text3dLazyPosted = false
        val id = text3dPendingLayer.takeIf { it != 0L } ?: primary
        val info = text3d
        if (id != null && info != null) pushText3D(id, info) else text3dPending = false
    }

    fun applyText3DPreset(preset: Text3DPreset) {
        val id = primary ?: return
        if (preset == Text3DPreset.InkPoster && !requireHyperSubscription()) return
        typingHandler.removeCallbacks(applyText3d); text3dLazyPosted = false
        if (text3dPending) text3d?.let { pushText3D(id, it) }
        typingHandler.removeCallbacks(closeTyping)
        closeTyping.run()
        rebuildMesh({ engine.applyText3dPreset(id, preset.ordinal) }) {
            reportText3D(it)
            refreshNow()
        }
    }

    /**
     * 0.5.4 Cartoon: o contorno no cabeçote — [largura px, R, G, B, ◆ largura, ◆ cor]
     * (◆: 0 não, 1 animada, 2 keyframe aqui). Nulo = a camada não é texto Cartoon.
     */
    fun queryText3DOutline(): FloatArray? = primary?.let { engine.queryText3dOutline(it) }

    /**
     * Largura do contorno: com ◆ na trilha, o keyframe no cabeçote (motor); sem,
     * a receita (o mesmo caminho atrasado das outras réguas do texto 3D).
     */
    fun setText3DOutlineWidth(px: Float, keyed: Boolean, lazy: Boolean = false) {
        val id = primary ?: return
        if (keyed) {
            flushText3D()
            reportText3D(engine.setText3dOutline(id, 0, px))
            refreshNow()
        } else text3d?.let { setText3D(it.copy(outlineWidth = px), lazy = lazy) }
    }

    /** Cor do contorno (sRGB): com ◆, os três keyframes no cabeçote; sem, a receita. */
    fun setText3DOutlineColor(r: Float, g: Float, b: Float, keyed: Boolean) {
        val id = primary ?: return
        if (keyed) {
            flushText3D()
            engine.setText3dOutline(id, 1, r); engine.setText3dOutline(id, 2, g); engine.setText3dOutline(id, 3, b)
            refreshNow()
        } else text3d?.let { setText3D(it.copy(outlineColor = floatArrayOf(r, g, b, 1f)), lazy = true) }
    }

    /** ◆ da largura (0) ou da cor (1) do contorno. Um desfazer. */
    fun toggleText3DOutlineKey(group: Int) {
        val id = primary ?: return
        flushText3D()
        engine.toggleText3dOutlineKey(id, group)
        refreshNow()
        refreshDetail()
    }

    /**
     * Material do texto 3D com keyframe: [0..5] ◆ das linhas (cor, metal, rugosidade, rugosidade
     * da lateral, cor do chanfro, metal do chanfro — 0 não, 1 animada, 2 aqui) e os valores no
     * cabeçote ([6..8] cor sRGB, [9] metal, [10] rugosidade, [11] lateral, [12..14] cor do chanfro,
     * [15] metal do chanfro). Nulo = não é texto 3D (ou é Cartoon). A regra mora no motor.
     */
    fun queryText3DMaterialKeys(): FloatArray? = primary?.let { engine.queryText3dMaterialKeys(it) }

    /** ◆ de uma linha do material do texto 3D (Text3DKeyRow). Um desfazer. */
    fun toggleText3DMaterialKey(row: Int) {
        val id = primary ?: return
        flushText3D()
        engine.toggleText3dMaterialKey(id, row)
        refreshNow()
        refreshDetail()
    }

    /** Animação de texto 3D: 3 modos (entrada, saída, loop) × 5 floats — preset (−1 nenhum), unidade, duração s, atraso ms, unidades. */
    fun queryText3DAnim(): FloatArray? = primary?.let { engine.queryText3dAnim(it) }

    /** Um toque aplica o preset no modo (−1 remove); as letras viram nós próprios. Um desfazer. */
    fun applyText3DAnim(preset: Int, mode: Int, unit: Int, durationSec: Float, staggerMs: Float) {
        val id = primary ?: return
        typingHandler.removeCallbacks(applyText3d); text3dLazyPosted = false
        if (text3dPending) text3d?.let { pushText3D(id, it) }
        engine.applyText3dAnim(id, preset, mode, unit, durationSec, staggerMs)
        refreshNow()
        refreshDetail()
    }

    private fun pushText3D(id: Long, info: Text3DInfo) {
        text3dPending = false
        if (info.content.isBlank()) return
        reportText3D(engine.setText3d(id, info.content, info.toFields(), info.fontPath))
        refreshNow()
    }

    /** Já avisou desta sequência de recusas (o arrasto manda uma a cada 90 ms). */
    private var text3dFailureShown = false

    /**
     * Bug 0.3.6: a edição recusada pelo motor só fazia o painel voltar ao valor
     * antigo. Agora diz o motivo (camada bloqueada, memória, fonte, letras) uma
     * vez por sequência; a próxima edição aceita libera o aviso de novo.
     */
    private fun reportText3D(applied: Boolean) {
        if (applied) { text3dFailureShown = false; return }
        if (text3dFailureShown) return
        text3dErrorMessage(engine.lastText3dStatus())?.let { errorMessage = appText(it); text3dFailureShown = true }
    }

    /** Sombras do objeto 3D selecionado: projeta / recebe. */
    var modelShadows by mutableStateOf<Pair<Boolean, Boolean>?>(null)
        private set

    fun setModelShadows(cast: Boolean, receive: Boolean) {
        val id = primary ?: return
        modelShadows = cast to receive
        engine.setModelShadows(id, cast, receive)
        refreshNow()
    }

    /** Mostrar interior (dupla face) do objeto 3D selecionado; nulo = não é objeto 3D. */
    var modelInterior by mutableStateOf<Boolean?>(null)
        private set

    fun setModelInterior(on: Boolean) {
        val id = primary ?: return
        modelInterior = on
        engine.setModelInterior(id, on)
        refreshNow()
    }

    /**
     * Miniatura do material [material] da camada 3D [layer] (bola de estúdio do
     * motor) — modelo importado, parte da forma 3D ou região do texto 3D. Chamar
     * FORA da thread principal (MaterialThumbs faz isso).
     */
    fun renderMaterialThumb(layer: Long, material: Int, size: Int): ImageBitmap? =
        engine.materialPreview(layer, material, size)?.let { argb -> argbBitmap(argb, size) }

    /** A bola de um material pronto do texto 3D (0..6). Fora da thread principal. */
    fun renderText3DPresetThumb(preset: Int, size: Int): ImageBitmap? =
        engine.text3dPresetPreview(preset, size)?.let { argb -> argbBitmap(argb, size) }

    /** Cartão do painel Ambiente 3D (0 pronto, 1 luz, 2 chão). Fora da thread principal. */
    fun renderSceneCard(kind: Int, index: Int, width: Int, height: Int): ImageBitmap? =
        engine.sceneCardPreview(kind, index, width, height)?.takeIf { it.size >= width * height }
            ?.let { Bitmap.createBitmap(it, width, height, Bitmap.Config.ARGB_8888).asImageBitmap() }

    private fun argbBitmap(argb: IntArray, size: Int): ImageBitmap? =
        if (size <= 0 || argb.size < size * size) null
        else Bitmap.createBitmap(argb, size, size, Bitmap.Config.ARGB_8888).asImageBitmap()

    /** Texto da camada principal (quando é texto). */
    var textDetail by mutableStateOf<com.aurea.aurea.engine.TextDetail?>(null)
        private set
    private val textFloats = FloatArray(13)

    // 1.1.5: tamanho dado pelo motor (o teto de 1024 linhas/64 KiB cortava os plugins).
    private fun readCatalog(): List<EffectCatalogEntry> =
        EffectCatalogEntry.readAll(engine::effectCatalogSize, engine::queryEffectCatalog)

    // Buffers próprios da ficha do catálogo: `effectSpecs` é chamado do
    // navegador, que pode estar compondo enquanto o laço de frame usa o
    // `rowBuffer`. Compartilhar os dois seria uma corrida silenciosa.
    private val specRows = directBuffer(MAX_EFFECT_PARAM_ROWS * EffectParam.ROW_BYTES)
    private val specBlob = directBuffer(64 * 1024)
    private val specCache = HashMap<Int, List<EffectParam>>()

    /**
     * A DECLARAÇÃO dos parâmetros de um tipo de efeito, sem precisar de uma
     * camada aberta: é o que o navegador mostra na ficha (§68). Fica em cache
     * porque a declaração de um tipo nunca muda enquanto o motor está de pé.
     */
    fun effectSpecs(typeId: Int): List<EffectParam> {
        // O cache guarda o texto já traduzido: trocar o idioma do app o invalida.
        val res = AppText.resources(getApplication())
        val locale = res.configuration.locales[0]
        if (locale != specLocale) {
            specCache.clear()
            specLocale = locale
        }
        return specCache.getOrPut(typeId) {
            val n = engine.queryEffectSpecs(typeId, specRows, MAX_EFFECT_PARAM_ROWS, specBlob)
            localizeEffectParams(res, typeId, List(max(0, n)) { EffectParam.read(specRows, it, specBlob) })
        }
    }
    private var specLocale: java.util.Locale? = null

    /** Read-only timeline expansion snapshot; does not select the layer or open its dock. */
    private val englishEffectResources by lazy {
        val context = getApplication<Application>()
        context.createConfigurationContext(android.content.res.Configuration(context.resources.configuration).apply {
            setLocale(java.util.Locale.ENGLISH)
        }).resources
    }

    fun timelineEffects(layerId: Long): List<Pair<Int, String>> {
        val n = engine.queryLayerEffects(layerId, rowBuffer, 64, textBlob)
        return List(max(0, n)) { LayerEffect.read(rowBuffer, it, textBlob).let { e ->
            e.effectId to com.aurea.aurea.editor.panels.englishEffectName(e.typeId, e.name, englishEffectResources)
        } }
    }

    private fun refreshEffects() {
        val id = primary
        if (id == null) {
            effects = emptyList()
            effectParams = emptyMap()
            return
        }
        val n = engine.queryLayerEffects(id, rowBuffer, 64, textBlob)
        // Omega aparência: as decorações de Borda e sombra (role ≠ 0) não entram
        // na lista de Efeitos; o painel Borda e sombra lê `decorations`.
        val all = List(max(0, n)) { LayerEffect.read(rowBuffer, it, textBlob) }
        effects = all.filter { !it.isDecoration }
        decorations = all.filter { it.isDecoration }
        refreshEffectParams()
    }

    private fun refreshEffectParams() {
        lastEffectParamsNs = System.nanoTime()
        effectParamsPlayhead = lastDetailPlayhead
        val id = primary ?: return
        val res = AppText.resources(getApplication())
        effectParams = (effects + decorations).associate { e ->
            e.effectId to localizeEffectParams(res, e.typeId, readEffectParams(id, e.effectId))
        }
    }

    private fun readEffectParams(layer: Long, effect: Int): List<EffectParam> {
        while (true) {
            val count = engine.queryEffectParams(layer, effect, rowBuffer, MAX_EFFECT_PARAM_ROWS, textBlob).coerceAtLeast(0)
            val params = List(count) { EffectParam.read(rowBuffer, it, textBlob) }
            val truncated = params.indices.any { index ->
                val offset = index * EffectParam.ROW_BYTES
                rowBuffer.getInt(offset + 88) == 0 || rowBuffer.getInt(offset + 12) > params[index].enumLabels.size
            }
            if (!truncated || textBlob.capacity() >= 4 * 1024 * 1024) return params
            textBlob = directBuffer(textBlob.capacity() * 2)
        }
    }

    /** Força a releitura na mesma volta (depois de um comando local). */
    internal fun refreshNow() {
        if (destroyed || !ready || exporter.state.preparing || preRenderPreparing || preExportPreparing) return
        lastRevision = -1
        wakeStatusLoop()
        // Fase 8D: DENTRO de um gesto (arrasto, slider) a releitura fica para o
        // próximo quadro do laço. Ler agora era refazer o modelo inteiro a cada
        // evento de toque (vários por quadro; um por trilha no losango) e ainda
        // esperar o motor largar o modelo — e o comando recém-enviado só é
        // aplicado no quadro do motor, então a leitura imediata era a velha.
        if (gestureDepth > 0 && statusLoop?.isRunning == true) return
        rereadLayers()
        wakeStatusLoop()
    }

    /** Lê o projeto agora, mesmo no meio de um gesto (o passo seguinte depende das faixas novas). */
    internal fun rereadLayers() {
        if (destroyed || !ready) return
        engine.readStatus(statusBuffer)
        status.readFrom(statusBuffer)
        publish()
    }

    // =========================================================================
    // Comandos
    // =========================================================================
    private inline fun send(block: CommandBatch.() -> Unit) {
        val effectSlider = notingEffect
        notingEffect = false
        if (destroyed || !ready) return
        // "Desfazer" do aviso vale só para o último passo: comando novo o invalida.
        if (toastAction != null) toastAction = null
        // Qualquer comando no gesto que não seja o do slider de efeito: a releitura
        // volta a ser a da pilha inteira (ver noteGestureEffect).
        if (gestureDepth > 0 && !effectSlider) gestureEffect = -2
        engine.beginCommandBatch()
        batch.block()
        engine.submitCommands()
        wakeStatusLoop()
    }
    private var notingEffect = false

    /**
     * Um gesto contínuo (arrasto, slider) = UM passo de desfazer. Abra no
     * começo do gesto e feche no fim; tudo que for enviado no meio desfaz junto.
     */
    fun beginGesture(label: String) {
        if (destroyed || !ready) return
        if (gestureDepth == 0) sceneDragSnapshot = null
        val opening = gestureDepth == 0
        gestureDepth++
        send { beginUndoGroup(label) }
        if (opening) gestureEffect = -1
    }
    fun endGesture() {
        if (destroyed || !ready) return
        flushText3D()
        flushImage3D()
        gestureDepth = max(0, gestureDepth - 1)
        if (gestureDepth == 0) { shapeGestureSent = false; sceneDragSnapshot = null; gestureEffect = -1 }
        send { endUndoGroup() }
        refreshNow()
    }

    /** Gestos abertos (arrasto, slider, folha de cor): o autosave espera fechar. */
    private var gestureDepth = 0

    /** Várias ações como UM passo de desfazer (ex.: apagar 3 camadas). */
    private inline fun group(label: String, block: CommandBatch.() -> Unit) {
        if (destroyed || !ready) return
        if (gestureDepth > 0) gestureEffect = -2
        engine.beginCommandBatch()
        batch.beginUndoGroup(label)
        batch.block()
        batch.endUndoGroup()
        engine.submitCommands()
        refreshNow()
    }

    /** Quantos passos o Desfazer tem agora (a folha de efeitos confere se o último ainda é o dela). */
    fun undoSteps(): Int = engine.undoSteps()

    fun undo() {
        // Desfazer/refazer podem mover ou apagar os keyframes escolhidos: a seleção da timeline some.
        clearKeySelection()
        // A receita 3D ainda na espera (90/250 ms) vai antes: chegando depois, ela refazia o que o Desfazer tirou.
        flushText3D()
        flushImage3D()
        historyRevision = status.modelRevision
        send { undo() }
        refreshNow()
        textAnimatorFieldsRevision++
        mockups.reread()
        restoreTrackingAfterHistory()
    }

    fun redo() {
        clearKeySelection()
        flushText3D()
        flushImage3D()
        historyRevision = status.modelRevision
        send { redo() }
        refreshNow()
        textAnimatorFieldsRevision++
        mockups.reread()
        restoreTrackingAfterHistory()
    }

    private fun restoreTrackingAfterHistory() {
        val id = primary ?: return
        if (cameraTrack?.state == 2 && cameraTrackLayer == id) {
            cameraTrack = if (engine.restoreCameraTrack(id)) readCameraTrack() else null
            cameraSelectedCount = 0
            refreshCameraFeatures(true)
        }
        if (motionStatus[0].toInt() == 2) restoreMotion()
    }

    // --- Seleção -------------------------------------------------------------
    fun select(layer: Long, additive: Boolean = false, openOptions: Boolean = true) {
        val previous = primary
        // A seleção de keyframes é de UMA camada: trocar a principal a descarta.
        if (keySelection != null && (additive || keySelection?.layer != layer)) clearKeySelection()
        groupInnerSelection = null   // 0.5.3: camada de fora escolhida = a de dentro sai
        selection = if (additive) {
            if (layer in selection) selection - layer else LinkedHashSet(selection).apply { add(layer) }
        } else {
            linkedSetOf(layer)
        }
        if (primary != previous || editingSelection.size != 1) {
            timelineEffectEditor = null
            effectCurveReturnFocus = null
            if (pendingEffectFocus?.layer == previous) pendingEffectFocus = null
            if (selectedKeyframe?.first != primary) selectedKeyframe = null
        }
        engine.setSelection(selection.toLongArray())
        timelineOnlySelection = if (openOptions) emptySet() else selection.toSet()
        refreshDetail()
        refreshEffects()
    }

    /**
     * Modo "Selecionar várias camadas" (do app antigo): enquanto ligado, o
     * toque num clipe da timeline soma/tira ele da seleção em vez de trocar,
     * e a timeline fica inteira (nunca a fileira compacta). Desligar
     * ("Concluir") mantém o que foi escolhido. Liga fora da escolha de keyframes.
     */
    var layerSelectMode by mutableStateOf(false)
        private set

    fun changeLayerSelectMode(on: Boolean) {
        if (on) clearKeySelection()
        layerSelectMode = on
    }

    /** Toque num clipe no modo de escolha: soma/tira, com a doca/lote da seleção. */
    fun toggleLayerPick(layer: Long) {
        select(layer, additive = true)
    }

    fun selectAll() {
        groupInnerSelection = null
        timelineOnlySelection = emptySet()
        clearKeySelection()
        selection = layers.map { it.id }.toCollection(LinkedHashSet())
        engine.setSelection(selection.toLongArray())
        refreshDetail()
        refreshEffects()
    }

    fun clearSelection() {
        timelineEffectEditor = null
        effectCurveReturnFocus = null
        pendingEffectFocus = null
        val hadInlineSelection = groupInnerSelection != null
        groupInnerSelection = null
        timelineOnlySelection = emptySet()
        clearKeySelection()
        if (selection.isEmpty()) {
            if (hadInlineSelection) { detail = null; gizmo = null; effects = emptyList(); effectParams = emptyMap() }
            return
        }
        selection = emptySet()
        engine.clearSelection()
        detail = null
        gizmo = null   // sem isso as setas do objeto solto ficavam na Cena 3D
        effects = emptyList()
        effectParams = emptyMap()
    }

    /** Seleção vizinha na timeline (setas ‹ › do clipe no modo compacto). */
    fun selectNeighbor(delta: Int) {
        val current = primary ?: return
        val i = layers.indexOfFirst { it.id == current }
        if (i < 0) return
        layers.getOrNull(i + delta)?.let { select(it.id) }
    }

    // --- Camadas ------------------------------------------------------------
    fun deleteLayers(ids: Collection<Long> = editingSelection, ripple: Boolean? = null) {
        val targets = editingLayers.filter { it.id in ids && !it.locked }
        if (targets.isEmpty()) return
        if (playing) pause()
        // Só linhas magnéticas participam do ripple automático, e apenas enquanto o ímã geral está ligado.
        val closes = ripple ?: (engine.editMode() && targets.any { it.magnetic })
        if (closes) {
            // Modo Edição: some e o buraco fecha (um passo de desfazer).
            engine.rippleDelete(targets.map { it.id }.toLongArray())
            refreshNow()
        } else {
            group("apagar") { targets.forEach { deleteLayer(it.id) } }
        }
        clearSelection()
    }

    fun duplicateLayers(ids: Collection<Long> = editingSelection) {
        if (ids.isEmpty()) return
        if (groupInnerSelection != null) {
            val groupId = groupInnerSelection!!.first
            inlineCreatedAfter = groupId to groupInnerRows[groupId].orEmpty().map { it.row.id }.toSet()
        } else selectCreatedAfter = layers.map { it.id }.toSet()
        group("duplicar") { ids.forEach { duplicateLayer(it) } }
    }

    /**
     * Ids que existiam antes de um comando que CRIA camadas (duplicar). O
     * comando é assíncrono; quando o modelo novo chega, as camadas que
     * surgiram viram a seleção — a cópia fica escolhida, como na A.01
     * (`duplicateLayer` selecionava a cópia). Sem isto a lixeira logo depois
     * apagava o ORIGINAL.
     */
    private var selectCreatedAfter: Set<Long>? = null
    private var inlineCreatedAfter: Pair<Long, Set<Long>>? = null

    fun renameLayer(layer: Long, name: String) {
        send { setLayerName(layer, name) }
        refreshNow()
    }

    fun setLayerVisible(layer: Long, visible: Boolean) {
        send { setLayerVisible(layer, visible) }
        refreshNow()
    }

    fun setLayerLocked(layer: Long, locked: Boolean) {
        send { setLayerLocked(layer, locked) }
        refreshNow()
    }

    /**
     * LINHA MAGNÉTICA da camada: ligada, os cortes dela andam como uma faixa de
     * montagem de vídeo (aparar e apagar puxam os vizinhos DA MESMA linha;
     * texto e overlay em outras linhas ficam parados). Um passo de desfazer.
     */
    fun setLayerMagneticTrack(layer: Long, on: Boolean) {
        if (!engine.setLayerMagneticTrack(layer, on)) return
        refreshNow()
        showToast(appText(if (on) R.string.msg_linha_magnetica_ligada else R.string.msg_linha_magnetica_desligada))
    }

    /**
     * Arrasta um trecho para outro ponto DA MESMA linha, com os vizinhos
     * abrindo espaço e a fita voltando a ficar encostada — reordenar os cortes.
     * Só vale em linha magnética; false = o motor recusou (nada mudou).
     */
    fun reorderClip(layer: Long, targetFrame: Long): Boolean {
        val ok = engine.reorderClip(layer, targetFrame)
        if (ok) refreshNow()
        return ok
    }

    /** Aurea PC: grava no projeto as faixas que a Edição já mostra ([com.aurea.aurea.editor.studioRows]). */
    fun arrangeTracks() { if (!destroyed && ready && engine.arrangeTracks()) refreshNow() }

    /** Aurea PC: solta clipes numa faixa, por cima ([insert]: empurrando) do que houver; 0 = recusado. */
    fun dropClips(ids: Collection<Long>, delta: Int, anchor: Long = 0L, insert: Boolean = false, copy: Boolean = false): Long {
        val first = engine.dropClips(ids.toLongArray(), delta.toLong(), anchor, insert, copy)
        if (first != 0L) refreshNow()
        return first
    }

    /**
     * Arrasto vertical de UM trecho na timeline (como na referência: só ele
     * anda, nunca a linha inteira). [mode] 0 = fileira própria logo acima da
     * fileira de [anchor] (0 = no fundo); 1 = entrar na linha de [anchor] se
     * couber. Um passo de desfazer; false = o motor recusou (nada mudou).
     */
    fun moveLayerToRow(layer: Long, anchor: Long, mode: Int): Boolean {
        val ok = engine.moveLayerToRow(layer, anchor, mode)
        if (ok) refreshNow()
        return ok
    }

    /**
     * Modo de mesclagem da camada principal (`aurea::BlendMode`: 0 Normal,
     * 1 Add…). Um comando = um passo de desfazer. O painel Mesclagem só oferece
     * os modos que o renderer já desenha.
     */
    fun setBlendMode(mode: Int, layer: Long? = primary) {
        val id = layer ?: return
        send { setLayerBlendMode(id, mode) }
        refreshNow()
    }

    // --- Papel e organização da camada (ajuste, guia, etiqueta, solo, busca) ------------

    /** Camada de ajuste nova (no topo): um nulo marcado como ajuste — os efeitos que entrarem nela valem para tudo abaixo. */
    fun addAdjustmentLayer(name: String? = null, announce: Boolean = true): Long? {
        // Criar, marcar e dar nome desfazem num passo só (como no iPhone).
        send { beginUndoGroup("ajuste") }
        val id = engine.addNull(false)
        if (id >= 0) {
            engine.setLayerAdjustment(id, true)
            renameLayer(id, name ?: appText(R.string.target_adjust))
        }
        send { endUndoGroup() }
        if (id < 0) {
            errorMessage = appText(R.string.msg_nao_foi_possivel_criar_a_camada_2, -id)
            return null
        }
        refreshNow()
        select(id)
        if (announce) showToast(appText(R.string.msg_camada_de_ajuste_adicione_efeitos_nela))
        return id
    }

    /** Camada de ajuste: os efeitos dela passam a valer para tudo o que está abaixo. */
    fun setLayerAdjustment(layer: Long, on: Boolean) {
        if (!engine.setLayerAdjustment(layer, on)) return
        refreshNow()
        showToast(if (on) appText(R.string.msg_camada_de_ajuste_os_efeitos_valem) else appText(R.string.msg_camada_de_ajuste_desligada))
    }

    /** Guia: aparece aqui no editor e fica fora do vídeo exportado. */
    fun setLayerGuide(layer: Long, on: Boolean) {
        if (!engine.setLayerGuide(layer, on)) return
        refreshNow()
        showToast(if (on) appText(R.string.msg_guia_aparece_no_editor_nao_sai) else appText(R.string.msg_guia_desligada_a_camada_volta_ao))
    }

    /** Etiqueta de cor (0 = nenhuma, 1..12 = paleta da casca). */
    fun setLayerLabel(layer: Long, label: Int) {
        if (engine.setLayerLabel(layer, label)) refreshNow()
    }

    // AE compositing: a regra mora no motor (EngineAeCompositing.cpp); aqui só pede e relê.
    /** Preservar transparência (o T do AE): a camada só pinta onde a pilha abaixo tem alfa. */
    fun setLayerPreserveTransparency(layer: Long, on: Boolean) {
        if (engine.setLayerPreserveTransparency(layer, on)) refreshNow()
    }

    /** Tímida (o Shy do AE): com "Ocultar camadas tímidas" ligado, some da timeline. */
    fun setLayerShy(layer: Long, on: Boolean) {
        if (engine.setLayerShy(layer, on)) refreshNow()
    }

    /** "Ocultar camadas tímidas" da composição atual. */
    fun changeHideShy(on: Boolean) {
        if (engine.setHideShy(on)) refreshNow()
    }

    // --- AE layers (EngineAeLayers.cpp): a regra mora no motor; aqui só pede e relê ---
    /** Qualidade (o Quality do AE): 0 Melhor, 1 Rascunho, 2 Arame (só a prévia); sampling 0 bilinear, 1 bicúbica. */
    fun setLayerQuality(layer: Long, quality: Int, sampling: Int) {
        if (engine.setLayerQuality(layer, quality, sampling)) refreshNow()
    }

    /** Muda a cada troca de clipe: o seletor do modelo 3D relê o motor. */
    var modelClipRevision by mutableIntStateOf(0)
        private set

    /** Nomes dos clipes de animação do modelo (nome vazio = a UI numera). */
    fun modelAnimationClips(layer: Long): List<String> = engine.modelAnimationClips(layer).toList()

    /** Clipe tocando no modelo: -1 = pose parada. */
    fun modelAnimationClip(layer: Long): Int = engine.modelAnimationClip(layer)

    fun setModelAnimationClip(layer: Long, clip: Int) {
        if (engine.setModelAnimationClip(layer, clip)) {
            modelClipRevision++
            refreshNow()
        }
    }

    // --- Painel do modelo 3D (EngineModelPanel.cpp): a regra mora no motor ---------
    /**
     * Animação do modelo no cabeçote: [clipe (−1 parado), duração s, evolução parada (−1 =
     * toca sozinho), evolução no cabeçote 0..1, repetir, velocidade, tem keyframe, keyframe aqui].
     */
    fun modelAnimation(layer: Long): FloatArray? = engine.queryModelAnimation(layer)

    /** 0 Evolução (0..1; negativo = volta a tocar sozinho), 1 Repetir, 2 Velocidade. */
    fun setModelAnimationParam(layer: Long, param: Int, value: Float) {
        if (detail?.locked == true) return
        if (engine.setModelAnimationParam(layer, param, value)) {
            modelClipRevision++
            refreshNow()
        }
    }

    /** ◆ da Evolução no cabeçote. */
    fun toggleModelAnimationKey(layer: Long) {
        if (detail?.locked == true) return
        if (engine.toggleModelAnimationKey(layer)) {
            modelClipRevision++
            refreshNow()
        }
    }

    /** Visual do modelo inteiro (0 Original … 6 Vidro) ou de uma parte ([material]), um passo de desfazer. */
    fun applyModelMaterialPreset(layer: Long, preset: Int, material: Int = -1) {
        if (detail?.locked == true) return
        if (if (material < 0) engine.applyModelMaterialPreset(layer, preset) else engine.applyModelMaterialPreset(layer, preset, material)) {
            modelClipRevision++
            refreshNow()
        }
    }

    /** O visual que o modelo mostra (−1 = ajustado à mão). */
    fun modelMaterialPreset(layer: Long, material: Int = -1): Int =
        if (material < 0) engine.modelMaterialPreset(layer) else engine.modelMaterialPreset(layer, material)
    /** Material avançado no cabeçote (vidro, verniz, tecido, desgaste); nulo = o objeto não tem. */
    fun modelMaterialLobes(layer: Long, material: Int): FloatArray? = engine.queryMaterialLobes(layer, material)
    fun modelUnlitColors(layer: Long): Boolean = engineReady && engine.modelUnlitColors(layer)
    fun setModelUnlitColors(layer: Long, enabled: Boolean) {
        if (engineReady && engine.setModelUnlitColors(layer, enabled)) {
            modelClipRevision++
            refreshNow()
        }
    }

    /** A bola do visual [preset] neste modelo. Fora da thread principal. */
    fun renderModelLookThumb(layer: Long, preset: Int, size: Int): ImageBitmap? =
        engine.modelMaterialPresetPreview(layer, preset, size)?.let { argb -> argbBitmap(argb, size) }

    /** ◆ dos canais [paramMask] do material [material] (−1 = o modelo inteiro), num passo. */
    fun toggleModelMaterialKeys(material: Int, paramMask: Int) {
        val id = primary ?: return
        if (detail?.locked == true) return
        if (engine.toggleMaterialKeys(id, material, paramMask)) {
            modelClipRevision++
            refreshNow()
        }
    }

    /** v76: ◆ de um parâmetro da Animação no cabeçote (0 Evolução, 2 Velocidade). */
    fun toggleModelAnimationParamKey(layer: Long, param: Int) {
        if (detail?.locked == true) return
        if (engine.toggleModelAnimationParamKey(layer, param)) {
            modelClipRevision++
            refreshNow()
        }
    }

    /** v76: emissão do material no cabeçote {R, G, B lineares, força}; −1 = o modelo inteiro. */
    fun modelMaterialEmission(layer: Long, material: Int): FloatArray? = engine.queryMaterialEmission(layer, material)

    /** v76: posição do modelo — 0 assentar no chão, 1 centralizar, 2 ajustar à tela (um passo de desfazer). */
    fun placeModel(layer: Long, mode: Int) {
        if (detail?.locked == true) return
        if (engine.placeModelLayer(layer, mode)) {
            modelClipRevision++
            refreshNow()
        }
    }

    /**
     * Transição de entrada (`out` falso) ou saída da camada: tipo 0 nenhuma, 1 dissolver,
     * 2 deslizar para cima, 3 deslizar da esquerda, 4 zoom, 5 girar. O motor prende os
     * quadros em [1, metade do trecho]. O estado atual vem em `LayerDetail.transitions`.
     */
    fun setLayerTransition(layer: Long, out: Boolean, type: Int, frames: Int) {
        if (engine.setTransition(layer, out, type, frames)) refreshNow()
    }

    /** Guias da prévia (só na tela, nunca no projeto): bit 0 grade, bit 1 margens seguras, bit 2 réguas, bits 3-4 área livre da rede (1 TikTok, 2 Reels, 3 Shorts). */
    var previewGuides by mutableIntStateOf(0)
        private set

    fun setPreviewGuides(flags: Int, gridSpacing: Float, rgb: Int, blend: Int) {
        if (!ready) return
        previewGuides = flags and 31
        engine.setPreviewGuides(flags and 31, gridSpacing, rgb, blend)
    }

    // --- AE animation (EngineAeAnimation.cpp): texto-fonte, auto-orientar, dois nós ---
    /** Muda a cada edição daqui: os painéis releem o auto-orientar e o POI do motor. */
    var aeAnimRevision by mutableIntStateOf(0)
        private set

    /** Quadros LOCAIS dos keys do texto-fonte da camada escolhida. */
    fun textSourceKeyFrames(): LongArray = primary?.let { engine.textSourceKeys(it) } ?: LongArray(0)

    /** "Keyframe do texto aqui": cria o key no cabeçote com o texto que aparece; havendo um ali, apaga. */
    fun toggleTextSourceKey() {
        val id = primary ?: return
        val local = detail?.localPlayhead ?: return
        val here = engine.textSourceKeys(id).any { it == local.toLong() }
        val ok = if (here) engine.deleteTextSourceKey(id, local.toLong()) else engine.addTextSourceKey(id) >= 0
        if (ok) { aeAnimRevision++; refreshNow() }
    }

    /** Auto-orientar da camada escolhida: 0 desligado, 1 ao longo do caminho, 2 para a câmera. */
    fun layerAutoOrient(): Int = primary?.let { engine.layerAutoOrient(it) }?.coerceAtLeast(0) ?: 0

    fun setLayerAutoOrient(mode: Int) {
        val id = primary ?: return
        if (engine.setLayerAutoOrient(id, mode)) { aeAnimRevision++; refreshNow() }
    }

    /** {dois nós (0/1), x, y, z} da câmera escolhida no cabeçote; nulo = não é câmera. */
    fun cameraPoi(): FloatArray? = primary?.let { engine.cameraPoi(it) }

    fun cameraTarget(camera: Long): Long? = engine.cameraTarget(camera).takeIf { it != 0L }

    fun setCameraTarget(camera: Long, target: Long?): Boolean {
        if (!engine.setCameraTarget(camera, target ?: 0L)) {
            showToast(appText(R.string.camera_target_error))
            return false
        }
        aeAnimRevision++
        refreshNow()
        return true
    }

    fun setCameraTwoNode(on: Boolean) {
        val id = primary ?: return
        if (engine.setCameraTwoNode(id, on)) { aeAnimRevision++; refreshNow() }
    }

    /** Ponto de Interesse; [undo] falso = continuação de um arrasto (o 1º passo abriu o desfazer). */
    fun setCameraPoi(x: Float, y: Float, z: Float, undo: Boolean = true) {
        val id = primary ?: return
        if (engine.setCameraPoi(id, x, y, z, undo)) { aeAnimRevision++; refreshNow() }
    }

    /**
     * Máscara de recorte ("Criar/Liberar máscara de recorte"): a regra mora no
     * motor (elegibilidade e cadeias); aqui só pede e relê.
     */
    /** 0.4.6: espelhar a camada (a escala do eixo troca de sinal; um passo de desfazer). */
    fun flipLayer(layer: Long, vertical: Boolean) {
        val d = detailOf(layer) ?: return
        if (d.locked) { showToast(appText(R.string.editor_camada_bloqueada)); return }
        val axis = if (vertical) 1 else 0
        val current = d.scale.getOrNull(axis) ?: return
        beginGesture(if (vertical) "espelhar vertical" else "espelhar horizontal")
        setTransform(if (vertical) TrackProperty.SCALE_Y else TrackProperty.SCALE_X, -current, layer)
        endGesture()
    }

    fun setLayerClipToBelow(layer: Long, on: Boolean) {
        if (engine.setLayerClipToBelow(layer, on)) refreshNow()
    }

    /** Solo: com alguma camada em solo, a prévia e o som só tocam as que estão. */
    /** Aurea PC: o S das faixas de som (da sessão; não é salvo nem entra no desfazer). */
    fun mergeUndo(mark: Long = -1L): Long = if (destroyed || !ready) 0L else engine.mergeUndo(mark)
    fun setSoundSolo(layers: LongArray) { if (!destroyed && ready && engine.setSoundSolo(layers)) refreshNow() }

    fun setLayerSolo(layer: Long, on: Boolean) {
        if (!engine.setLayerSolo(layer, on)) return
        refreshNow()
    }

    /** Busca de camadas (nome ou texto, sem maiúscula nem acento), da frente para o fundo. */
    fun searchLayers(query: String): List<Long> =
        if (query.isBlank()) emptyList() else engine.searchLayers(query.trim()).toList()

    /** Divide as camadas escolhidas no playhead (as que o cobrem). */
    fun splitAtPlayhead(ids: Collection<Long> = editingSelection, at: Int? = null) {
        val t = at ?: playhead
        // 0.3.6 (keys, item 4): TOCANDO, `playhead` vem quadros atrás do motor: o
        // corte caía à esquerda de onde o cabeçote parava e, logo depois do começo
        // do clipe, nem acontecia (o filtro abaixo o descartava). Aí o lote pausa
        // e divide no quadro em que a prévia parou (`splitLayerAtPlayhead`, lido
        // pelo motor); a folga deixa o motor decidir quem o cabeçote cobre.
        // Parado, segue o quadro explícito de sempre.
        val live = playing && at == null
        val slack = if (live) LIVE_SPLIT_SLACK else 0
        val targets = editingLayers.filter { it.id in ids && t + slack > it.startFrame && t < it.endFrame + slack }
        if (targets.isEmpty() || destroyed || !ready) return
        groupInnerSelection?.first?.let { group ->
            inlineCreatedAfter = group to groupInnerRows[group].orEmpty().map { it.row.id }.toSet()
        }
        pendingSplit = if (groupInnerSelection == null) PendingSplit(layers.mapTo(HashSet()) { it.id }, targets, t) else null
        // Sem a releitura imediata do `group`: o corte só vale no próximo quadro do
        // motor, e ela relia o modelo VELHO (dezenas de consultas JNI no lock que o
        // preview segura, logo quando o corte invalida o cache dele) — e relia de
        // novo quando a revisão mudava. O laço de estado volta ao vsync e relê uma
        // vez, quando a revisão do modelo mudar.
        engine.beginCommandBatch()
        if (live) batch.pause()
        batch.beginUndoGroup("dividir")
        // Do fundo para a frente: com a metade direita indo ao topo (UI v2), a ordem entre elas se mantém.
        targets.asReversed().forEach { if (live) batch.splitLayerAtPlayhead(it.id) else batch.splitLayer(it.id, t) }
        batch.endUndoGroup()
        engine.submitCommands()
        wakeStatusLoop()
    }

    /** Corte enviado e ainda não lido: os pedaços novos herdam as miniaturas do original. */
    private class PendingSplit(val before: Set<Long>, val targets: List<LayerRow>, val at: Int)
    private var pendingSplit: PendingSplit? = null

    /** Pedaço novo de um corte → [ThumbnailCache.alias] do original (mesma mídia, mesma origem). */
    private fun resolvePendingSplit() {
        val p = pendingSplit ?: return
        val created = layers.filter { it.id !in p.before }
        if (created.isEmpty()) return
        pendingSplit = null
        for (piece in created) {
            if (piece.startFrame != p.at) continue
            val from = p.targets.firstOrNull { o ->
                o.kind == piece.kind && o.trackId == piece.trackId && o.endFrame == piece.endFrame &&
                    o.startFrame - o.offsetFrames == piece.startFrame - piece.offsetFrames
            } ?: continue
            thumbnails.alias(piece.id, from.id)
        }
    }

    /**
     * Move camadas no tempo (arrasto do corpo do clipe). O conteúdo anda junto:
     * o deslocamento interno não muda. Use dentro de [beginGesture]/[endGesture].
     */
    fun moveLayers(ids: Collection<Long>, deltaFrames: Int) {
        if (deltaFrames == 0) return
        val rows = layers.filter { it.id in ids }
        val minStart = rows.minOfOrNull { it.startFrame } ?: return
        val d = max(deltaFrames, -minStart)   // nada antes do instante 0
        if (d == 0) return
        send { rows.forEach { setLayerTimeRange(it.id, it.startFrame + d, it.endFrame + d) } }
        refreshNow()
    }

    /**
     * Puxa a camada INTEIRA para o cabeçote: o clipe anda, a duração não muda
     * e o conteúdo anda junto (o deslocamento interno fica, como no arrasto do
     * corpo do clipe). É o "trazer para o cabeçote" que faltava na fileira
     * rápida — aparar come a borda, dividir corta em dois, isto só move.
     */
    fun moveToPlayhead(layer: Long) {
        engine.editClipTime(layer, 6, playhead.toLong())
        refreshNow()
    }

    /**
     * Arrasto de clipes na timeline: início/fim ABSOLUTOS de cada camada (o
     * gesto os calcula do estado no começo dele). Idempotente — não depende de
     * a releitura do modelo já ter chegado (fase 8D).
     */
    fun setLayerRanges(ids: LongArray, starts: IntArray, ends: IntArray) {
        if (ids.isEmpty()) return
        send { for (i in ids.indices) setLayerTimeRange(ids[i], max(0, starts[i]), max(1, ends[i])) }
        refreshNow()
    }

    /**
     * Trim do INÍCIO para `newStart`: o conteúdo fica parado no tempo e só a
     * borda anda (o deslocamento interno compensa). Vídeo não passa do começo
     * da mídia; nenhuma camada fica com menos de 1 frame.
     */
    fun trimStart(layer: Long, newStart: Int): Boolean {
        val changed = engine.editClipTime(layer, 0, newStart.toLong())
        refreshNow()
        return changed
    }

    /**
     * Aparar início/fim no cabeçote (trio do painel da camada). [live] = estava
     * tocando: o motor usa o quadro em que a prévia parou (`kEditAtPlayhead`),
     * não o `playhead` daqui, que vem quadros atrás durante a reprodução.
     */
    fun trimToPlayhead(layer: Long, start: Boolean, live: Boolean): Boolean {
        val amount = if (live) com.aurea.aurea.engine.EDIT_AT_PLAYHEAD else playhead.toLong()
        // Início: op 10 — a borda vai até o cabeçote mesmo com o ímã (o op 0 da
        // alça faz ripple ali: a borda ficava e só o keyframe antes dela sumia).
        val changed = engine.editClipTime(layer, if (start) 10 else 1, amount)
        refreshNow()
        return changed
    }

    fun clipTimeActions(layer: Long): Int = engine.queryClipTimeActions(layer, playhead.toLong())

    // Omega painel: (área 04) painel da camada — as regras moram no motor
    // (EngineOmegaLayer.cpp); aqui só chama e relê.
    /** Bits do painel da camada com o cabeçote atual (`LayerPanelBits`). */
    fun layerPanelBits(layer: Long): Int = engine.queryLayerPanel(layer, playhead.toLong())

    /** Move a camada inteira para começar (ou, com [alignEnd], terminar) no cabeçote. */
    fun moveLayerToPlayhead(layer: Long, alignEnd: Boolean): Boolean {
        val changed = engine.moveLayerToPlayhead(layer, playhead.toLong(), alignEnd)
        refreshNow()
        return changed
    }

    /** Retempo: 0 esticar início, 1 encurtar início, 2 encurtar fim, 3 esticar fim (muda a velocidade). */
    fun retimeLayerToPlayhead(layer: Long, edge: Int): Boolean {
        val changed = engine.retimeLayerToPlayhead(layer, edge, playhead.toLong())
        if (changed) thumbnails.unalias(layer)
        refreshNow()
        return changed
    }

    /**
     * Velocidade constante nas camadas sem fonte (forma, texto, nulo, câmera…):
     * a duração acompanha e a animação da camada é reescalada no motor. Os passos
     * de um arrasto partem da mesma camada de partida (sem acumular arredondamento).
     */
    fun setLayerSpeedBaked(speed: Float): Boolean {
        val id = primary ?: return false
        val changed = engine.setLayerSpeedBaked(id, speed.coerceIn(0.05f, 16f))
        refreshNow()
        return changed
    }

    /**
     * ◆± do editor de curva (P1-11): marca a chave da trilha [track] no cabeçote
     * com [value] (o valor que a curva dá ali) ou, se já há chave ali, tira.
     */
    fun toggleTrackKeyAtPlayhead(layer: Long, track: com.aurea.aurea.engine.TrackKey, value: Float) {
        val d = detail?.takeIf { it.id == layer } ?: return
        val t = d.localFrame(playhead)
        val here = keysForLayer(layer).orEmpty().any {
            it.property == track.property && it.effectIndex == track.effectIndex && it.paramIndex == track.paramIndex && it.time == t
        }
        if (here) send { deleteKeyframe(layer, track.property, track.effectIndex, track.paramIndex, t) }
        else send { insertKeyframe(layer, track.property, track.effectIndex, track.paramIndex, t, value) }
        refreshNow()
    }

    /** ◆ segurado (P1-9): apaga TODAS as chaves das trilhas, num passo de desfazer. */
    fun deleteAllKeyframes(layer: Long, tracks: List<com.aurea.aurea.engine.TrackKey>) {
        val keys = keysForLayer(layer).orEmpty().filter { k ->
            // Trilha da camada (sem efeito): basta a propriedade; de efeito/animador, o TrackRef inteiro.
            tracks.any {
                it.property == k.property && if (it.effectIndex < 0) k.effectIndex < 0
                else it.effectIndex == k.effectIndex && it.paramIndex == k.paramIndex
            }
        }
        if (keys.isEmpty()) return
        beginGesture("apagar keyframes")
        send { keys.forEach { deleteKeyframe(layer, it.property, it.effectIndex, it.paramIndex, it.time) } }
        endGesture()
    }

    fun extendToPlayhead(layer: Long, start: Boolean): Boolean {
        val changed = engine.editClipTime(layer, if (start) 8 else 9, playhead.toLong())
        refreshNow()
        return changed
    }

    fun trimEnd(layer: Long, newEnd: Int): Boolean {
        val changed = engine.editClipTime(layer, 1, newEnd.toLong())
        refreshNow()
        return changed
    }

    fun editClipTime(operation: Int, amount: Int, previous: Long = 0, next: Long = 0) {
        val id = primary ?: return
        if (playing) pause()
        if (!engine.editClipTime(id, operation, amount.toLong(), previous, next))
            showToast(appText(R.string.app_slip_blocked))
        refreshNow()
    }

    /** Slip (2), roll (3 começo, 4 fim) e slide (5) pelo mouse: [amount] em quadros; falso = o motor recusou. */
    fun shiftClipTime(layer: Long, operation: Int, amount: Int, previous: Long = 0, next: Long = 0): Boolean =
        engine.editClipTime(layer, operation, amount.toLong(), previous, next).also { if (it) refreshNow() }

    private fun detailOf(layer: Long): LayerDetail? =
        if (engine.queryLayerDetail(layer, detailBuffer)) LayerDetail.read(detailBuffer) else null

    /** O detalhe de qualquer camada no playhead (a timeline estilo AE do Aurea PC mostra o Transformar de cada uma). */
    internal fun layerDetailOf(layer: Long): LayerDetail? = if (layer == primary) detail ?: detailOf(layer) else detailOf(layer)

    /**
     * Detalhe de QUALQUER camada no playhead (transform avaliado, tamanho da
     * mídia). Para o hit-test do palco e afins; leitura síncrona e barata.
     */
    fun queryDetail(layer: Long): LayerDetail? = detailOf(layer)

    /**
     * Reordena na vertical. `displayIndex` é a posição na timeline (0 = topo,
     * a camada da frente).
     */
    fun reorderLayer(layer: Long, displayIndex: Int) {
        val n = layers.size
        if (n == 0) return
        val clamped = displayIndex.coerceIn(0, n - 1)
        send { reorderLayer(layer, n - 1 - clamped) }
        refreshNow()
    }

    // --- Transform (com semântica de keyframe) -------------------------------
    /**
     * Muda uma propriedade de transform da camada principal. Se a propriedade
     * está ANIMADA, cria/atualiza o keyframe no playhead (como no After
     * Effects); senão muda o valor fixo. Rotação em graus; escala em fração
     * (1 = 100 %); opacidade 0..1; posição/âncora em px da composição.
     */
    private fun keyTransformGroup(id: Long, d: LayerDetail, changes: Map<Int, Float>): Boolean {
        if (!autoKeyTransforms || changes.isEmpty()) return false
        val threeD = com.aurea.aurea.editor.panels.uses3D(d)
        val properties = transformKeyGroup(changes.keys.first(), threeD, d.animatedMask)
        if (properties.isEmpty() || changes.keys.any { it !in properties }) return false
        val values = properties.map { changes[it] ?: transformValue(d, it) }
        // O quadro é o que a prévia mostra (o motor resolve; ver `gestureKeyFlags`).
        group("keyframe XYZ") { properties.forEachIndexed { axis, property ->
            gestureKeyframe(id, property, values[axis], gestureKeyFlags(wholeGroup = true))
        } }
        return true
    }

    fun setScale3(values: FloatArray, layer: Long? = primary) {
        val id = layer ?: return
        if (values.size != 3 || values.any { !it.isFinite() }) return
        val d = (if (id == primary) detail else detailOf(id)) ?: return
        group("scale XYZ") {
            when (transformWrite(sceneEditor, autoKeyTransforms, (3..5).any { d.isAnimated(it) },
                keyHere = (3..5).any { d.hasKeyAtPlayhead(it) })) {
                TransformWrite.Keyframe -> (0..2).forEach { gestureKeyframe(id, 3 + it, values[it], gestureKeyFlags(wholeGroup = true)) }
                TransformWrite.Layout -> (0..2).forEach { layoutTransform(id, 3 + it, values[it]) }
                TransformWrite.Static -> setScale(id, values[0], values[1], values[2])
            }
        }
    }

    /**
     * Mover o pivô: âncora XYZ e posição XYZ de uma vez (a posição compensa a
     * âncora e a imagem não pula; ver `PivotMath`). Valores ABSOLUTOS, vindos
     * do começo do gesto — dentro dele o `detail` só relê no próximo quadro.
     */
    fun setPivot(anchor: FloatArray, position: FloatArray, layer: Long? = primary) {
        val id = layer ?: return
        if (anchor.size != 3 || position.size != 3 || anchor.any { !it.isFinite() } || position.any { !it.isFinite() }) return
        val d = (if (id == primary) detail else detailOf(id)) ?: return
        send {
            for ((base, values) in listOf(TrackProperty.ANCHOR_X to anchor, TrackProperty.POSITION_X to position)) {
                val animated = (0..2).any { d.isAnimated(base + it) }
                val keyHere = (0..2).any { d.hasKeyAtPlayhead(base + it) }
                when (transformWrite(sceneEditor, autoKeyTransforms, animated, keyHere)) {
                    // Como `setScale3`: o vetor inteiro no cabeçote (Z incluso).
                    TransformWrite.Keyframe -> (0..2).forEach { gestureKeyframe(id, base + it, values[it], gestureKeyFlags(wholeGroup = true)) }
                    TransformWrite.Layout -> (0..2).forEach { layoutTransform(id, base + it, values[it]) }
                    TransformWrite.Static ->
                        if (base == TrackProperty.ANCHOR_X) setAnchor(id, values[0], values[1], values[2])
                        else setPosition(id, values[0], values[1], values[2])
                }
            }
        }
        refreshNow()
    }

    fun resetLayerPosition() {
        val id = primary ?: return
        if (engine.resetLayerPosition(id)) refreshNow()
    }

    fun setTransform(property: Int, value: Float, layer: Long? = primary) {
        val id = layer ?: return
        if (!value.isFinite()) return
        val d = if (id == primary) detail else detailOf(id)
        if (d != null && keyTransformGroup(id, d, mapOf(property to value))) return
        // Trilha animada com Auto-Key marca keyframe TAMBÉM na cena 3D (ver `transformWrite`).
        if (property in 0..14 && transformWrite(sceneEditor, autoKeyTransforms, d?.isAnimated(property) == true,
                d?.hasKeyAtPlayhead(property) == true) == TransformWrite.Layout) {
            send { layoutTransform(id, property, value) }; refreshNow(); return
        }
        d ?: return
        if (property in 0..14) {
            // Auto-Key ligado: animada ganha chave no quadro da prévia, parada
            // muda o valor — quem decide é o MOTOR, com as trilhas vivas.
            send { gestureKeyframe(id, property, value, gestureKeyFlags(wholeGroup = false)) }
        } else if (d.isAnimated(property)) {
            send { autoKeyframe(id, property, NO_EFFECT, 0, d.localFrame(playhead), value) }
        } else {
            send {
                when (property) {
                    TrackProperty.POSITION_X -> setPosition(id, value, d.position[1], d.position[2])
                    TrackProperty.POSITION_Y -> setPosition(id, d.position[0], value, d.position[2])
                    TrackProperty.POSITION_Z -> setPosition(id, d.position[0], d.position[1], value)
                    TrackProperty.SCALE_X -> setScale(id, value, d.scale[1], d.scale[2])
                    TrackProperty.SCALE_Y -> setScale(id, d.scale[0], value, d.scale[2])
                    TrackProperty.SCALE_Z -> setScale(id, d.scale[0], d.scale[1], value)
                    TrackProperty.ROTATION_X -> setRotation(id, value, d.rotation[1], d.rotation[2])
                    TrackProperty.ROTATION_Y -> setRotation(id, d.rotation[0], value, d.rotation[2])
                    TrackProperty.ROTATION_Z -> setRotation(id, d.rotation[0], d.rotation[1], value)
                    TrackProperty.ANCHOR_X -> setAnchor(id, value, d.anchor[1], d.anchor[2])
                    TrackProperty.ANCHOR_Y -> setAnchor(id, d.anchor[0], value, d.anchor[2])
                    TrackProperty.ANCHOR_Z -> setAnchor(id, d.anchor[0], d.anchor[1], value)
                    TrackProperty.OPACITY -> setOpacity(id, value)
                    else -> {}
                }
            }
        }
        refreshNow()
    }

    /** Duas propriedades de uma vez (arrastar a camada no palco: X e Y). */
    fun setTransform2(pa: Int, va: Float, pb: Int, vb: Float, layer: Long? = primary) {
        val id = layer ?: return
        if (!va.isFinite() || !vb.isFinite()) return
        val d = if (id == primary) detail else detailOf(id)
        if (d != null && keyTransformGroup(id, d, mapOf(pa to va, pb to vb))) return
        val animated = d?.isAnimated(pa) == true || d?.isAnimated(pb) == true
        val keyHere = d?.hasKeyAtPlayhead(pa) == true || d?.hasKeyAtPlayhead(pb) == true
        if (pa in 0..14 && pb in 0..14 && transformWrite(sceneEditor, autoKeyTransforms, animated, keyHere) == TransformWrite.Layout) {
            send { layoutTransform(id, pa, va); layoutTransform(id, pb, vb) }
            refreshNow(); return
        }
        d ?: return
        if (pa in 0..14 && pb in 0..14) {
            // Arrastar no palco/almofada com Auto-Key: o MOTOR decide por trilha
            // (chave no quadro que a prévia mostra ou valor parado). Um passo de
            // desfazer, mesmo fora de um gesto aberto.
            group("transform") {
                gestureKeyframe(id, pa, va, gestureKeyFlags(wholeGroup = false))
                gestureKeyframe(id, pb, vb, gestureKeyFlags(wholeGroup = false))
            }
            return
        }
        send {
            if (animated) {
                autoKeyframe(id, pa, NO_EFFECT, 0, d.localFrame(playhead), va)
                autoKeyframe(id, pb, NO_EFFECT, 0, d.localFrame(playhead), vb)
            } else if (pa == TrackProperty.POSITION_X && pb == TrackProperty.POSITION_Y) {
                setPosition(id, va, vb, d.position[2])
            } else if (pa == TrackProperty.SCALE_X && pb == TrackProperty.SCALE_Y) {
                setScale(id, va, vb, d.scale[2])
            } else if (pa == TrackProperty.ANCHOR_X && pb == TrackProperty.ANCHOR_Y) {
                setAnchor(id, va, vb, d.anchor[2])
            }
        }
        refreshNow()
    }

    /**
     * Losango de keyframe de um grupo de propriedades (ex.: posição = X+Y).
     * Any key in the focused group at the playhead is removable, including partial XYZ groups.
     */
    fun toggleTransformKeyframe(properties: IntArray, layer: Long? = primary) {
        val id = layer ?: return
        val d = (if (id == primary) detail else detailOf(id)) ?: return
        val row = layers.firstOrNull { it.id == id } ?: return
        val local = playhead - row.startFrame + row.offsetFrames
        val keyedHere = properties.count { p -> keysForLayer(id).orEmpty().any {
            it.property == p && it.effectIndex == NO_EFFECT && it.time == local
        } }
        val anyHere = if (properties.size == 3) keyedHere == 3 else keyedHere > 0
        group(if (anyHere) "remover keyframe" else "adicionar keyframe") {
            properties.forEach { p ->
                if (anyHere) deleteKeyframe(id, p, NO_EFFECT, 0, local)
                else insertKeyframe(id, p, NO_EFFECT, 0, local, transformValue(d, p))
            }
        }
    }

    private fun transformValue(d: LayerDetail, p: Int): Float = when (p) {
        TrackProperty.POSITION_X -> d.position[0]
        TrackProperty.POSITION_Y -> d.position[1]
        TrackProperty.POSITION_Z -> d.position[2]
        TrackProperty.SCALE_X -> d.scale[0]
        TrackProperty.SCALE_Y -> d.scale[1]
        TrackProperty.SCALE_Z -> d.scale[2]
        TrackProperty.ROTATION_X -> d.rotation[0]
        TrackProperty.ROTATION_Y -> d.rotation[1]
        TrackProperty.ROTATION_Z -> d.rotation[2]
        TrackProperty.ANCHOR_X -> d.anchor[0]
        TrackProperty.ANCHOR_Y -> d.anchor[1]
        TrackProperty.ANCHOR_Z -> d.anchor[2]
        TrackProperty.OPACITY -> d.opacity
        TrackProperty.SKEW_X -> d.skew[0]
        TrackProperty.SKEW_Y -> d.skew[1]
        TrackProperty.TEXT_TRACKING -> textStyle?.getOrNull(19) ?: 0f
        TrackProperty.TEXT_PATH_FIRST_MARGIN -> textPathState?.firstMargin ?: 0f
        TrackProperty.TEXT_PATH_LAST_MARGIN -> textPathState?.lastMargin ?: 0f
        // AE animation: o Ponto de Interesse da câmera de dois nós ({dois nós, x, y, z}).
        TrackProperty.CAMERA_POI_X -> cameraPoi()?.getOrNull(1) ?: 0f
        TrackProperty.CAMERA_POI_Y -> cameraPoi()?.getOrNull(2) ?: 0f
        TrackProperty.CAMERA_POI_Z -> cameraPoi()?.getOrNull(3) ?: 0f
        else -> 0f
    }

    // --- Keyframes (qualquer trilha) ------------------------------------------
    /** Move um keyframe (tempo LOCAL da camada). */
    /** As chaves de um instante (os eixos de um osso) andam juntas: um passo de desfazer. */
    fun moveKeyframesTogether(layer: Long, keys: List<KeyframeRow>, delta: Int) {
        if (keys.isEmpty() || delta == 0) return
        group("mover keyframes") { keys.forEach { moveKeyframe(layer, it.property, it.effectIndex, it.paramIndex, it.time, it.time + delta) } }
        refreshNow()
    }

    fun deleteKeyframesTogether(layer: Long, keys: List<KeyframeRow>) {
        if (keys.isEmpty()) return
        group("apagar keyframes") { keys.forEach { deleteKeyframe(layer, it.property, it.effectIndex, it.paramIndex, it.time) } }
        refreshNow()
    }

    fun moveKeyframe(layer: Long, key: KeyframeRow, toLocalFrame: Int) {
        if (toLocalFrame == key.time) return
        send { moveKeyframe(layer, key.property, key.effectIndex, key.paramIndex, key.time, toLocalFrame) }
        refreshNow()
    }

    fun deleteKeyframe(layer: Long, key: KeyframeRow) {
        send { deleteKeyframe(layer, key.property, key.effectIndex, key.paramIndex, key.time) }
        refreshNow()
    }

    // KeyframeRow omits Bezier handles, so equal timeline rows can still have
    // changed curves after undo, imports or another editing surface.
    var curveRevision by mutableIntStateOf(0)
        private set

    private fun keyReferences(keys: List<KeyframeRow>) = keys.flatMap {
        listOf(it.property.toLong(), it.effectIndex.toLong(), it.paramIndex.toLong(), it.time.toLong())
    }.toLongArray()

    fun copySelectedKeys(layer: Long, keys: List<KeyframeRow>): Boolean =
        engine.copyKeyframeSelection(layer, keyReferences(keys)) > 0

    fun pasteSelectedKeysAt(layer: Long, compositionFrame: Int) {
        engine.pasteKeyframes(longArrayOf(layer), compositionFrame.toLong())
        refreshNow()
    }

    fun editSelectedKeys(layer: Long, keys: List<KeyframeRow>, delta: Int, remove: Boolean = false): Boolean {
        val changed = engine.editKeyframeSelection(layer, keyReferences(keys), delta, remove) > 0
        if (changed) refreshNow()
        return changed
    }

    fun queryTrackCurve(layer: Long, key: KeyframeRow, from: Int, to: Int): FloatArray =
        engine.queryTrackCurve(layer, key.property, key.effectIndex, key.paramIndex, from, to)

    fun editGraphKeyframe(layer: Long, key: KeyframeRow, time: Int, value: Float, originalGroup: List<KeyframeRow> = graphKeyGroup(layer, key)): Int {
        if (!value.isFinite()) return key.time
        val peers = originalGroup
        val target = time
        val current = peers.firstOrNull { it.property == key.property }?.value ?: key.value
        selectKeyframe(layer, key.copy(time = target, value = value))
        send {
            peers.forEach { peer ->
                if (key.time != target) moveKeyframe(layer, peer.property, peer.effectIndex, peer.paramIndex, key.time, target)
                if (peer.property == key.property || (scaleAxesLinked && key.property in 3..5)) {
                    val amount = if (peer.property == key.property || current == 0f) value else peer.value * (value / current)
                    setKeyframeValue(layer, peer.property, peer.effectIndex, peer.paramIndex, target, amount)
                }
            }
        }
        refreshNow()
        return target
    }

    fun setGraphKeyframeValue(layer: Long, key: KeyframeRow, value: Float) {
        if (!value.isFinite()) return
        send { setKeyframeValue(layer, key.property, key.effectIndex, key.paramIndex, key.time, value) }
        refreshNow()
    }

    fun queryKeyframeEasing(layer: Long, key: KeyframeRow): FloatArray? =
        engine.queryKeyframeEasing(layer, key.property, key.effectIndex, key.paramIndex, key.time)

    /** Pontos da curva LIVRE do trecho (6 floats por ponto); nulo se o trecho não é livre. */
    fun queryFreeEase(layer: Long, key: KeyframeRow): FloatArray? =
        engine.queryKeyframeFreeEase(layer, key.property, key.effectIndex, key.paramIndex, key.time)

    /**
     * Grava a curva LIVRE de um trecho (interpolação 16 no motor). Dentro de um
     * gesto ([beginGesture]/[endGesture]) os arrastos juntam num passo de desfazer.
     */
    fun setKeyframeFreeEase(layer: Long, key: KeyframeRow, points: FloatArray, linkAxes: Boolean = true): Boolean {
        if (destroyed || !ready || points.size < 12) return false
        val peers = if (linkAxes) listOf(key) else graphKeyGroup(layer, key)
        var ok = false
        peers.forEach { ok = engine.setKeyframeFreeEase(layer, it.property, it.effectIndex, it.paramIndex, it.time, points, linkAxes) || ok }
        refreshNow()
        return ok
    }

    /** A MESMA curva livre em vários trechos: UM passo de desfazer. */
    fun setKeyframesFreeEase(layer: Long, starts: List<KeyframeRow>, points: FloatArray, linkAxes: Boolean = true) {
        if (starts.isEmpty() || destroyed || !ready) return
        beginGesture("curva livre na propriedade")
        starts.forEach { engine.setKeyframeFreeEase(layer, it.property, it.effectIndex, it.paramIndex, it.time, points, linkAxes) }
        endGesture()
    }

    /** Interpolação/easing de um keyframe (`interp` = `aurea::Interpolation`). */
    fun graphKeyGroup(layer: Long, key: KeyframeRow): List<KeyframeRow> {
        val row = layers.firstOrNull { it.id == layer }
        val threeD = row?.let { it.kind in 8..10 || it.flags and com.aurea.aurea.engine.PodLayout.FLAG_THREE_D != 0 } == true
        val linked2DScale = scaleAxesLinked && key.property in 3..4
        if ((!threeD && !linked2DScale) || key.effectIndex != NO_EFFECT || key.property !in 0..11) return listOf(key)
        val base = key.property / 3 * 3
        return keysForLayer(layer).orEmpty().filter { it.effectIndex == NO_EFFECT && it.property in base..base + (if (threeD) 2 else 1) && it.time == key.time }.ifEmpty { listOf(key) }
    }

    /**
     * [power]: força da bézier 1..3; 0 = cada keyframe mantém a sua.
     * [linkAxes]: a curva é da PROPRIEDADE (painel de curva, presets): o motor
     * aplica a mesma curva aos eixos irmãos (Posição X/Y/Z, Escala...) com
     * keyframe no mesmo instante, também numa camada 2D. Falso = o gráfico
     * editando a trilha mostrada (só o grupo 3D/escala ligada acompanha).
     */
    fun setKeyframeEasing(layer: Long, key: KeyframeRow, interp: Int, bx1: Float, by1: Float, bx2: Float, by2: Float, power: Int = 0, linkAxes: Boolean = false) {
        val peers = if (linkAxes) listOf(key) else graphKeyGroup(layer, key)
        group("curve XYZ") { peers.forEach { setKeyframeInterpolation(layer, it.property, it.effectIndex, it.paramIndex, it.time, interp, bx1, by1, bx2, by2, power, linkAxes) } }
        refreshNow()
    }

    /**
     * A MESMA curva em vários trechos (todos os keyframes de uma propriedade,
     * com os eixos do grupo): os comandos de [setKeyframeEasing] num lote só —
     * UM passo de desfazer.
     */
    fun setKeyframesEasing(layer: Long, starts: List<KeyframeRow>, interp: Int, bx1: Float, by1: Float, bx2: Float, by2: Float, power: Int = 0, linkAxes: Boolean = false) {
        if (starts.isEmpty()) return
        val peers = (if (linkAxes) starts else starts.flatMap { graphKeyGroup(layer, it) })
            .distinctBy { listOf(it.property, it.effectIndex, it.paramIndex, it.time) }
        group("curva na propriedade") { peers.forEach { setKeyframeInterpolation(layer, it.property, it.effectIndex, it.paramIndex, it.time, interp, bx1, by1, bx2, by2, power, linkAxes) } }
    }

    // --- Efeitos -------------------------------------------------------------
    /** Adiciona o efeito em TODAS as camadas escolhidas. */
    fun addEffect(typeId: Int, ids: Collection<Long> = editingSelection) {
        if (ids.isEmpty()) return
        // 0.3.2: efeito Hyper só com o acesso (a folha de efeitos já abre a tela bloqueada).
        if (com.aurea.aurea.effects.HyperEffectGate.locked(typeId)) { showToast(appText(R.string.hyper_effect_locked)); return }
        // Efeito que será pago numa versão futura: grátis agora, só o aviso (nada é bloqueado).
        if (com.aurea.aurea.editor.panels.effectFuturePaid(typeId)) showToast(appText(R.string.effect_future_paid_notice))
        if (typeId == com.aurea.aurea.editor.panels.effectTypeId("aurea.key.rotobrush")) {
            if (busyMessage != null) return
            val targets = ids.toList()
            if (targets.any { id -> editingLayers.none { it.id == id && it.kind in 1..2 } }) {
                showToast(appText(R.string.roto_select_media)); return
            }
            group("Rotobrush IA") { targets.forEach { addEffect(it, typeId) } }
            return
        }
        group("adicionar efeito") { ids.forEach { addEffect(it, typeId) } }
    }

    fun removeEffect(effectId: Int) {
        val id = primary ?: return
        send { removeEffect(id, effectId) }
        refreshNow()
    }

    /**
     * 1.2.2: efeito AUSENTE da camada principal (um preset ou projeto o trouxe e
     * este aparelho não o tem): [AureaEngine.MISSING_BUILTIN] só Remover,
     * [AureaEngine.MISSING_PLUGIN] Remover ou Instalar. Regra do motor.
     */
    fun missingEffectSource(effectId: Int): Int {
        val id = primary ?: return AureaEngine.MISSING_NONE
        return engine.missingEffectSource(id, effectId)
    }

    /**
     * Deslizar o cartão para a esquerda: apaga o efeito (um passo) e oferece
     * "Desfazer" no aviso. Qualquer comando novo depois disso tira a ação do
     * aviso (`send`): o passo desfeito tem de ser o do apagar.
     */
    fun removeEffectWithUndo(effectId: Int) {
        val id = primary ?: return
        // 1.1.6: o Camera Tracker / Motion Tracker sai com a análise guardada (regra
        // do motor no EffectRemove); a câmera, os nulos e o que já foi aplicado ficam.
        val type = effects.firstOrNull { it.effectId == effectId }?.typeId
        val camera = type == com.aurea.aurea.effects.EffectTool.CameraTrack.typeId
        val tracker = camera || type == com.aurea.aurea.effects.EffectTool.Tracking.typeId
        removeEffect(effectId)
        if (tracker) {
            if (pointPick != null) cancelMotionPick()
            if (camera) {
                // Nulo = o painel/estágio tenta restaurar de novo (depois de um desfazer, volta).
                cameraTrack = null
                cameraFeatures = null
                cameraSelectedCount = 0
            }
            refreshMotionStatus()
        }
        showToast(appText(if (tracker) R.string.trk_tracker_deleted else R.string.fxui_effect_deleted), ToastAction(appText(R.string.common_undo)) {
            if (primary == id) undo()
        })
    }

    /** Abre/recolhe uma seção do cartão de efeito (apresentação: sem desfazer). */
    fun setEffectSectionOpen(effectId: Int, section: Int, open: Boolean) {
        val id = primary ?: return
        if (engine.setEffectSectionOpen(id, effectId, section, open)) refreshNow()
    }

    fun setEffectEnabled(effectId: Int, enabled: Boolean) {
        val id = primary ?: return
        send { setEffectEnabled(id, effectId, enabled) }
        refreshNow()
    }

    fun reorderEffect(effectId: Int, newIndex: Int) {
        val id = primary ?: return
        send { reorderEffect(id, effectId, newIndex) }
        refreshNow()
    }

    /**
     * Parâmetro escalar de efeito. Animado → keyframe no playhead.
     * `component` só importa para tipos de vários componentes.
     */
    fun setEffectParam(effectId: Int, param: EffectParam, value: Float, component: Int = 0) {
        val id = primary ?: return
        val d = detail ?: return
        if (component == 0 && optionLocked(effectId, param.index, value)) {
            showToast(appText(R.string.hyper_option_locked))
            hyperOptionSubscriptionOnly = false
            hyperOptionPrompt = true
            return
        }
        val local = d.localFrame(playhead)
        noteGestureEffect(id, effectId)
        notingEffect = true
        send {
            if (param.animated) {
                insertKeyframe(id, TrackProperty.EFFECT_PARAM, effectId, param.index * 4 + component, local, value)
            } else if (ParamType.componentCount(param.type) > 1) {
                val v = param.value.copyOf()
                v[component] = value
                setEffectVector(id, effectId, param.index, v[0], v[1], v[2], v[3])
            } else {
                setEffectParam(id, effectId, param.index, value)
            }
        }
        notingEffect = false
        refreshNow()
    }

    /** Todos os componentes de uma vez (cor, ponto): um comando, um keyframe por componente. */
    fun setEffectValues(effectId: Int, param: EffectParam, values: FloatArray) {
        val id = primary ?: return
        val d = detail ?: return
        val count = ParamType.componentCount(param.type)
        val v = FloatArray(4) { values.getOrElse(it) { _ -> param.value.getOrElse(it) { 0f } } }
        val local = d.localFrame(playhead)
        noteGestureEffect(id, effectId)
        notingEffect = true
        send {
            if (param.animated) for (c in 0 until count) insertKeyframe(id, TrackProperty.EFFECT_PARAM, effectId, param.index * 4 + c, local, v[c])
            else setEffectVector(id, effectId, param.index, v[0], v[1], v[2], v[3])
        }
        notingEffect = false
        refreshNow()
    }

    /**
     * Ponto (X e Y) de efeito num comando só — o arrasto no palco (pontos do
     * Saber). Dois `setEffectParam` seguidos releriam o vetor velho entre um e
     * outro. Animado → um keyframe por eixo no playhead.
     */
    fun setEffectPoint(effectId: Int, param: EffectParam, x: Float, y: Float) {
        if (!x.isFinite() || !y.isFinite()) return
        val id = primary ?: return
        val d = detail ?: return
        val local = d.localFrame(playhead)
        noteGestureEffect(id, effectId)
        notingEffect = true
        send {
            if (param.animated) {
                insertKeyframe(id, TrackProperty.EFFECT_PARAM, effectId, param.index * 4, local, x)
                insertKeyframe(id, TrackProperty.EFFECT_PARAM, effectId, param.index * 4 + 1, local, y)
            } else {
                val v = param.value
                setEffectVector(id, effectId, param.index, x, y, v.getOrElse(2) { 0f }, v.getOrElse(3) { 0f })
            }
        }
        notingEffect = false
        refreshNow()
    }

    fun effectCurve(effect: Int, param: Int, channel: Int, samples: Boolean = false): FloatArray =
        primary?.let { engine.effectCurve(it, effect, param, channel, samples) } ?: FloatArray(0)

    fun editEffectCurve(effect: Int, param: Int, channel: Int, action: Int, point: Int, x: Float, y: Float): Int {
        val layer = primary ?: return -1
        noteGestureEffect(layer, effect)
        val result = engine.editEffectCurve(layer, effect, param, channel, action, point, x, y)
        if (result >= 0) { if (gestureDepth == 0) refreshNow() else wakeStatusLoop() }
        return result
    }

    fun effectGradient(effect: Int, param: Int): FloatArray =
        primary?.let { engine.effectGradient(it, effect, param) } ?: FloatArray(0)

    fun setEffectGradient(effect: Int, param: Int, stops: FloatArray): Boolean {
        val layer = primary ?: return false
        val ok = engine.setEffectGradient(layer, effect, param, stops)
        if (ok) refreshNow()
        return ok
    }

    /** Losango de keyframe de um parâmetro de efeito (todos os componentes). */
    fun toggleEffectKeyframe(effectId: Int, param: EffectParam) {
        val id = primary ?: return
        val d = detail ?: return
        // The visible playhead moves before the asynchronous detail query catches up.
        val local = d.localFrame(playhead)
        val comps = max(1, ParamType.componentCount(param.type))
        val here = (keysForLayer(id) ?: emptyList()).filter {
            it.property == TrackProperty.EFFECT_PARAM && it.effectIndex == effectId &&
                it.paramIndex / 4 == param.index && it.time == local
        }
        group(if (here.isNotEmpty()) "remover keyframe" else "adicionar keyframe") {
            if (here.isNotEmpty()) {
                here.forEach { deleteKeyframe(id, it.property, it.effectIndex, it.paramIndex, it.time) }
            } else {
                for (c in 0 until comps) {
                    insertKeyframe(id, TrackProperty.EFFECT_PARAM, effectId, param.index * 4 + c, local, param.value[c])
                }
            }
        }
    }

    // --- Reprodução ------------------------------------------------------------
    // Native composition FPS stays double; tick_at guarantees the same frame on return.
    private fun frameToNs(frame: Int): Long = engine.frameTimeNs(frame.toLong())

    /**
     * O cursor só tem PISO. Ele pode ficar depois do fim da composição: a
     * duração diz até onde o conteúdo roda, não até onde a timeline existe.
     * Prender ao último quadro travava a timeline inteira no fim do projeto
     * (scrub, passo e zoom usam este clamp) — era o "trava em 09 segundo".
     */
    fun setContentBoundedPlayback(on: Boolean) { if (ready) engine.setContentBoundedPlayback(on) }
    val navigationEnd: Int get() = if (com.aurea.aurea.editor.EditorTimelineRefresh.enabled && ready)
        engine.queryNavigationEnd().coerceIn(0, Int.MAX_VALUE.toLong()).toInt() else Int.MAX_VALUE
    private fun clampFrame(frame: Int) = frame.coerceIn(0, navigationEnd)

    fun play() { pendingPlayhead = null; send { play() } }
    fun pause() = send { pause() }
    fun togglePlayback() { pendingPlayhead = null; send { togglePlayback() } }

    /** Pause immediately; the native snapshot/startup stays off the UI thread. */
    fun startPreRender(direction: Int, groupLayer: Long = 0) {
        if (destroyed || !ready || screen != Screen.Editor || projectWork || exporter.busy || preRenderPreparing || preRenderProgress.running) return
        pause()
        playing = false
        val request = AtomicBoolean(false)
        val session = projectGeneration
        val compositionId = composition?.id
        val normalized = if (direction < 0) -1 else 1
        preRenderRequest = request
        preRenderCancelled = false
        preRenderPreparing = true
        preRenderProgress = PreRenderProgress(direction = normalized)
        enqueueLifecycle {
            var code = 5
            try {
                // Fora do lifecycleLock: preparar o PreRender espera o render e
                // a main não pode ficar presa atrás disso (ANR vivo 1938).
                if (ready && !request.get()) {
                    code = engine.startPreRender(normalized, groupLayer)
                    if (request.get()) engine.cancelPreRender()
                }
            } catch (failure: Exception) {
                Log.w(TAG, "PreRender startup failed", failure)
                code = 10
            } catch (failure: OutOfMemoryError) { code = 8 }
            finally {
                val result = code
                main.post {
                    if (destroyed || preRenderRequest !== request) return@post
                    preRenderRequest = null
                    preRenderPreparing = false
                    if (!ready || projectGeneration != session || composition?.id != compositionId) return@post
                    if (!request.get()) {
                        updatePreRenderProgress()
                        if (result != 0 && preRenderProgress.error != result) showToast(appText(R.string.prerender_failed, humanError(result)))
                    }
                    wakeStatusLoop()
                }
            }
        }
    }

    fun cancelPreRender() {
        preRenderCancelled = true
        preRenderRequest?.set(true)
        viewModelScope.launch(Dispatchers.Default) { engine.cancelPreRender() }
    }

    private fun updatePreRenderProgress() {
        val progress = engine.preRenderProgress()
        if (progress.error != 0 && progress.error != preRenderProgress.error && !preRenderCancelled && progress.error != 25)
            showToast(appText(R.string.prerender_failed, humanError(progress.error)))
        if (progress != preRenderProgress) preRenderProgress = progress
    }

    // =========================================================================
    // Pre Render & Pre Export (1.0.2). O trecho, a qualidade, o "cabe ~Xs" e os
    // trechos desatualizados moram no motor (EnginePreRenderRange.cpp); aqui só
    // o espelho para o painel (PreRenderPanel.kt) e a régua da timeline.
    // =========================================================================
    /** O painel está aberto: o laço de status lê o trecho e o "cabe" a 5 Hz. */
    var preRenderPanelOpen by mutableStateOf(false)
    var preRenderRange by mutableStateOf(PreRenderRange())
        private set
    /** Qualidade escolhida: 1 Inteira, 2, 4, 8 (divisor da composição). */
    var preRenderQuality by mutableIntStateOf(2)
        private set
    /** Modo do painel: 0 PreRender, 1 pré-export (muda a conta do "cabe"). */
    var preRenderMode by mutableIntStateOf(0)
    /** "Cabe ~Xs" de cada qualidade no modo do painel. */
    var preRenderFits by mutableStateOf<Map<Int, PreRenderFit>>(emptyMap())
        private set
    var preExport by mutableStateOf(PreExportStatus())
        private set
    var preExportPreparing by mutableStateOf(false)
        private set
    /** Trechos que edições desatualizaram ([de, até) em quadros): PreRender + pré-export. */
    var preRenderStale by mutableStateOf<List<LongRange>>(emptyList())
        private set
    /** O pré-export tocando no player (caminho do MP4), ou null. */
    var preExportWatching by mutableStateOf<String?>(null)
    private val preRenderPanelBusy = AtomicBoolean(false)
    private var preExportFailedShown = 0

    fun openPreRenderPanel() {
        preRenderPanelOpen = true
        refreshPreRenderPanel()
    }

    fun closePreRenderPanel() { preRenderPanelOpen = false }

    /** Lê o motor fora da main (fs::space no "cabe") e publica na main. */
    fun refreshPreRenderPanel() {
        if (destroyed || !ready) return
        if (!preRenderPanelBusy.compareAndSet(false, true)) return
        val mode = preRenderMode
        val withFits = preRenderPanelOpen
        viewModelScope.launch(Dispatchers.Default) {
            try {
                val range = engine.preRenderRange()
                val fits = if (withFits) listOf(1, 2, 4, 8).associateWith { engine.preRenderFit(it, mode) } else null
                val export = engine.preExportStatus()
                val stale = engine.preRenderDirty(0) + engine.preRenderDirty(1)
                withContext(Dispatchers.Main) {
                    if (destroyed) return@withContext
                    if (range != preRenderRange) preRenderRange = range
                    if (fits != null && fits != preRenderFits) preRenderFits = fits
                    if (export.error != 0 && export.error != 25 && !export.running && preExportFailedShown != export.error
                        && preExport.running) {
                        preExportFailedShown = export.error
                        showToast(appText(R.string.prx_preexport_failed, humanError(export.error)))
                    }
                    if (export != preExport) preExport = export
                    if (stale != preRenderStale) preRenderStale = stale
                    if (preExportWatching != null && !export.playable) preExportWatching = null
                }
            } finally { preRenderPanelBusy.set(false) }
        }
    }

    /** 0 Início, 1 Fim, 2 Inteiro, 3 Limpar (motor: o trecho é da sessão). */
    fun preRenderRangeAction(action: Int) {
        if (destroyed || !ready) return
        pause()
        playing = false
        viewModelScope.launch(Dispatchers.Default) {
            engine.preRenderRangeAction(action)
            withContext(Dispatchers.Main) { refreshPreRenderPanel() }
        }
    }

    fun changePreRenderQuality(divisor: Int) {
        val d = divisor.takeIf { it in setOf(1, 2, 4, 8) } ?: 2
        preRenderQuality = d
        viewModelScope.launch(Dispatchers.Default) { engine.setPreRenderQuality(d) }
    }

    fun changePreRenderMode(mode: Int) {
        preRenderMode = if (mode > 0) 1 else 0
        refreshPreRenderPanel()
    }

    fun preRenderGoStart() = seek(preRenderRange.effectiveIn.toInt())
    fun preRenderGoEnd() = seek((preRenderRange.effectiveOut - 1).coerceAtLeast(preRenderRange.effectiveIn).toInt())

    /** Loop do trecho: a reprodução fica presa nele e repete; ligar começa a tocar do início dele. */
    fun setPreRenderLoop(on: Boolean) {
        if (destroyed || !ready) return
        val from = preRenderRange.effectiveIn.toInt()
        viewModelScope.launch(Dispatchers.Default) {
            engine.setPreRenderLoop(on)
            withContext(Dispatchers.Main) {
                setLoop(on)
                if (on) { seek(from); play() } else pause()
                refreshPreRenderPanel()
            }
        }
    }

    /** PreRender do trecho na qualidade escolhida (mesmo ciclo do gesto: partida fora da main). */
    fun startPreRenderRange() {
        if (destroyed || !ready || screen != Screen.Editor || projectWork || exporter.busy || preRenderPreparing || preRenderProgress.running) return
        if (preExport.running || preExportPreparing) { showToast(appText(R.string.prx_busy)); return }
        pause()
        playing = false
        val request = AtomicBoolean(false)
        val session = projectGeneration
        val divisor = preRenderQuality
        preRenderRequest = request
        preRenderCancelled = false
        preRenderPreparing = true
        preRenderProgress = PreRenderProgress(divisor = divisor)
        enqueueLifecycle {
            var code = 5
            try {
                if (ready && !request.get()) {
                    code = engine.startPreRenderRange(divisor)
                    if (request.get()) engine.cancelPreRender()
                }
            } catch (failure: Exception) {
                Log.w(TAG, "Range PreRender startup failed", failure)
                code = 10
            } catch (failure: OutOfMemoryError) { code = 8 }
            finally {
                val result = code
                main.post {
                    if (destroyed || preRenderRequest !== request) return@post
                    preRenderRequest = null
                    preRenderPreparing = false
                    if (!ready || projectGeneration != session) return@post
                    if (!request.get()) {
                        updatePreRenderProgress()
                        if (result != 0 && preRenderProgress.error != result) showToast(appText(R.string.prerender_failed, humanError(result)))
                    }
                    refreshPreRenderPanel()
                    wakeStatusLoop()
                }
            }
        }
    }

    /** Pré-export do trecho: um MP4 pelo encoder do aparelho, guardado no cache do motor. */
    fun startPreExport() {
        if (destroyed || !ready || screen != Screen.Editor || projectWork || exporter.busy || preExportPreparing || preExport.running) return
        if (preRenderPreparing || preRenderProgress.running) { showToast(appText(R.string.prx_busy)); return }
        pause()
        playing = false
        preExportWatching = null
        preExportPreparing = true
        preExportFailedShown = 0
        val session = projectGeneration
        val divisor = preRenderQuality
        enqueueLifecycle {
            var code = 5
            try {
                if (ready) code = engine.startPreExport(divisor)
            } catch (failure: Exception) {
                Log.w(TAG, "Pre-export startup failed", failure)
                code = 10
            } catch (failure: OutOfMemoryError) { code = 8 }
            finally {
                val result = code
                main.post {
                    if (destroyed) return@post
                    preExportPreparing = false
                    if (!ready || projectGeneration != session) return@post
                    if (result != 0 && result != 25) showToast(appText(R.string.prx_preexport_failed, humanError(result)))
                    refreshPreRenderPanel()
                    wakeStatusLoop()
                }
            }
        }
    }

    fun cancelPreExport() {
        viewModelScope.launch(Dispatchers.Default) {
            engine.cancelPreExport()
            withContext(Dispatchers.Main) { refreshPreRenderPanel() }
        }
    }

    /** Toca o pré-export pronto (vídeo decodificado em vez do render ao vivo). */
    fun watchPreExport() {
        val status = preExport
        if (!status.playable) return
        pause()
        playing = false
        preExportWatching = status.path
    }

    /** O player do pré-export parou em [seconds] do vídeo: o cabeçote vai ao quadro correspondente. */
    fun closePreExportPlayer(seconds: Double) {
        val status = preExport
        preExportWatching = null
        if (seconds >= 0.0 && status.outFrame > status.inFrame) {
            val frame = status.inFrame + (seconds * status.fps).toLong()
            seek(frame.coerceIn(status.inFrame, status.outFrame - 1).toInt())
        }
    }

    fun seek(frame: Int) {
        val f = clampFrame(frame)
        send { seek(frameToNs(f)) }
        holdPlayhead(f)
    }

    /** Scrub: o playhead da UI segue o dedo; o decoder coalesce os pedidos. */
    fun scrubStart(frame: Int) {
        scrubbing = true
        lastScrubStepNs = System.nanoTime()
        val f = clampFrame(frame)
        send { scrubBegin(); scrub(frameToNs(f)) }
        playhead = f
    }

    fun scrubTo(frame: Int) {
        val f = clampFrame(frame)
        lastScrubStepNs = System.nanoTime()
        if (f == playhead) return
        send { scrub(frameToNs(f)) }
        playhead = f
    }

    fun scrubEnd() {
        holdPlayhead(playhead)
        send { scrubEnd() }
        scrubbing = false
        refreshDetail()
        refreshEffectParams()
    }

    fun step(frames: Int) { pendingPlayhead = null; send { step(frames) } }

    /** The shared engine merges markers with visible keys of the active layer. */
    fun stepTransport(direction: Int) {
        if (!ready) return
        val target = engine.queryTimelineNavigation(primary, playhead, direction) ?: return
        if (engine.seekTimelineEvent(target)) holdPlayhead(target)
    }


    /** Vai ao keyframe anterior/seguinte da camada principal (A.01: |◀ ▶|). */
    fun stepToKeyframe(direction: Int): Boolean {
        val id = primary ?: return false
        val d = detail ?: return false
        val times = (keysForLayer(id) ?: emptyList()).filter { it.timelineVisible }
            .map { d.timelineFrame(it.time) }.distinct().sorted()
        val target = if (direction > 0) times.firstOrNull { it > playhead } else times.lastOrNull { it < playhead }
        target ?: return false
        seek(target)
        return true
    }

    /**
     * Reprodução em loop. O status do motor não traz esse flag, então o store
     * guarda o último pedido (o motor nasce desligado) — é o que a casca pinta
     * no play e marca no menu da linha do tempo.
     */
    var looping by mutableStateOf(false)
        private set

    fun setLoop(loop: Boolean) {
        looping = loop
        send { setLoop(loop) }
        // 1.0.2: desligar a repetição no transporte também solta o trecho do Pre Render.
        if (!loop && preRenderRange.loop) viewModelScope.launch(Dispatchers.Default) {
            engine.setPreRenderLoop(false)
            withContext(Dispatchers.Main) { refreshPreRenderPanel() }
        }
    }

    fun setPreviewScale(automatic: Boolean, numerator: Int = 1, denominator: Int = 1) =
        send { setPreviewScale(automatic, numerator, denominator) }

    /** Zoom/pan da VISTA da prévia (px da superfície): só o passe de saída, sem desfazer, nunca no export. */
    fun setViewport(zoom: Float, panX: Float, panY: Float) =
        send { setViewportZoom(zoom); setViewportPan(panX, panY) }

    var rawPlayback by mutableStateOf(false)
        private set
    fun toggleRawPlayback() {
        val next = !rawPlayback
        if (engine.setRawPlayback(next)) { rawPlayback = next; hudVisible = true }
    }
    fun toggleHud() {
        hudVisible = !hudVisible
        engine.setDetailGpuTimers(hudVisible)
        wakeStatusLoop()   // o HUD mede o FPS da UI: precisa do vsync
    }

    // --- Composição (⚙ Projeto) ---------------------------------------------
    /** Ajustes da composição atual, relidos do motor a cada mudança do modelo. */
    var composition by mutableStateOf<CompositionSettings?>(null)
        private set
    private val compBuffer = DoubleArray(10)

    private fun refreshComposition() {
        val id = engine.queryComposition(compBuffer)
        composition = if (id == 0L) null else CompositionSettings(
            id = id,
            width = compBuffer[0].toInt(),
            height = compBuffer[1].toInt(),
            fps = compBuffer[2],
            durationFrames = compBuffer[3].toInt(),
            background = listOf(compBuffer[4].toFloat(), compBuffer[5].toFloat(), compBuffer[6].toFloat(), compBuffer[7].toFloat()),
            capLong = compBuffer[8].toInt(),
            capShort = compBuffer[9].toInt(),
        )
    }

    /** Tamanho da composição (px). O motor recusa acima do teto do aparelho. */
    fun setCompositionSize(width: Int, height: Int) {
        val c = composition ?: return
        send { setCompositionSize(c.id, width and 1.inv(), height and 1.inv()) }
        refreshNow()
    }

    fun setCompositionFps(fps: Double) {
        val c = composition ?: return
        send { setCompositionFps(c.id, fps) }
        refreshNow()
    }

    fun setCompositionDuration(frames: Int) {
        val c = composition ?: return
        send { setCompositionDuration(c.id, max(1, frames)) }
        refreshNow()
    }

    /** Fundo em RGBA sRGB — o motor guarda a cor como exibida e lineariza ao compor. */
    fun setCompositionBackground(r: Float, g: Float, b: Float, a: Float = 1f) {
        val c = composition ?: return
        send { setCompositionBackground(c.id, r, g, b, a) }
        refreshNow()
    }

    // =========================================================================
    // Importação
    // =========================================================================
    private var activeImports = 0
    private var projectWork by mutableStateOf(false)
    internal val projectOperationBusy: Boolean get() = projectWork
    internal var projectGeneration by androidx.compose.runtime.mutableLongStateOf(0L)
        private set

    private fun acceptsImport(): Boolean {
        if (!ready && !destroyed) { showToast(appText(R.string.engine_not_ready)); return false }
        val ok = !destroyed && ready && !projectWork && activeImports == 0 && !exporter.busy
        // A recusa calada parecia "o arquivo não entra" (beta: "não importa nada"):
        // o seletor fechava e nada acontecia. Agora diz o porquê.
        if (!ok && !destroyed && ready) showToast(appText(
            if (exporter.busy) R.string.msg_aguarde_a_exportacao_terminar else R.string.ios_importing_media))
        return ok
    }

    private fun launchImport(work: suspend CoroutineScope.() -> Unit) {
        checkMemoryPressure()
        activeImports++
        viewModelScope.launch {
            try { work() }
            catch (cancelled: CancellationException) { throw cancelled }
            catch (failure: Exception) {
                Log.w(TAG, "media import failed", failure)
                if (!destroyed) errorMessage = appText(R.string.msg_nao_consegui_ler_esse_arquivo)
            } catch (failure: OutOfMemoryError) {
                Log.w(TAG, "media import exceeded available memory", failure)
                if (!destroyed) errorMessage = appText(R.string.msg_memoria_insuficiente_feche_outros_apps_e)
            } finally {
                activeImports--
                if (activeImports == 0) busyMessage = null
                // Relatório #7 (clipes pretos e áudio sumido ao voltar): a importação
                // que terminou — às vezes já com o app no fundo, depois da gravação do
                // onStop — vai para o arquivo agora. Antes só o autosave a gravava, e ele
                // para no fundo: se o sistema matasse o processo, o áudio se perdia.
                val path = project.path.takeIf { screen == Screen.Editor && ready }
                if (path != null && !destroyed) enqueueLifecycle {
                    val code = saveOnLeave(path, forceCard = false)
                    if (code != 0) Log.w(TAG, "gravacao depois da importacao: codigo $code")
                }
            }
        }
    }

    private fun acceptsProjectChange(): Boolean {
        if (preRenderPreparing) { showToast(appText(R.string.prerender_preparing)); return false }
        if (preExportPreparing || preExport.running) { showToast(appText(R.string.prx_busy)); return false }
        if (!ready && !destroyed) { showToast(appText(R.string.engine_not_ready)); return false }
        if (destroyed || !ready || projectWork) return false
        if (exporter.busy) { showToast(appText(R.string.msg_aguarde_a_exportacao_terminar)); return false }
        if (activeImports > 0 || busyMessage != null || captions.busy != null || tracking || maskTracking || detectingBeats) return false
        return true
    }

    private fun launchProjectWork(work: suspend CoroutineScope.() -> Unit) {
        projectWork = true
        viewModelScope.launch {
            try { work() }
            catch (cancelled: CancellationException) { throw cancelled }
            catch (failure: Exception) {
                Log.w(TAG, "project operation failed", failure)
                if (!destroyed) errorMessage = appText(R.string.msg_nao_foi_possivel_abrir_o_projeto, humanError(ERRC_IO))
            } finally { projectWork = false }
        }
    }

    /**
     * One bounded import job, retaining selection order without parallel decoders.
     * [trimUs] (1.0.2, AureaMCP `import_device_media`): o corte [in, out] em µs de
     * cada VÍDEO — entra só o trecho (com folga) e a camada já sai cortada.
     */
    /** 1.1.6: o último lote de [importMediaBatch] (entraram, pedidas); lido pelo AureaMCP. */
    var lastImportCounts: Pair<Int, Int> = 0 to 0
    /** 1.1.6: alguma imagem do último lote recusada por espaço de imagens cheio (BudgetExceeded). */
    var lastImportSpaceFull = false

    /** 1.1.6: o AureaMCP liga/desliga o recorte das bordas transparentes do PNG (motor). */
    fun setImportTrimTransparent(on: Boolean) = engine.setImportTrimTransparent(on)
    fun importsTrimmed(): Int = engine.importsTrimmed()

    fun importMediaBatch(uris: List<Uri>, asOverlay: Boolean = false, trimUs: LongRange? = null, blendMode: Int? = null) {
        if (uris.isEmpty() || !acceptsImport()) return
        // Aurea PC: modelo 3D solto junto com a mídia entra como modelo (antes virava "foto" ilegível).
        if (com.aurea.aurea.ui.platform.PlatformFeatures.linkMedia) {
            val models = uris.filter { it.path.orEmpty().substringAfterLast('.', "").lowercase() in MODEL_EXTS }
            if (models.isNotEmpty()) {
                val rest = uris - models.toSet()
                if (rest.isNotEmpty()) importMediaBatch(rest, asOverlay, trimUs, blendMode)
                viewModelScope.launch {
                    for (model in models) {
                        while (activeImports > 0 || modelOptimize != null || busyMessage != null) kotlinx.coroutines.delay(60)
                        importModel(model)
                    }
                }
                return
            }
        }
        val overlayFrame = playhead.toLong()
        val app = getApplication<Application>()
        val requested = uris.distinct()
        val imported = mutableListOf<Long>()
        // Omega bugs-034 mídia: áudio escolhido na seleção de mídia vira camada de áudio (fora da "Camada" da Edição).
        val audioIds = mutableSetOf<Long>()
        busyMessage = appText(R.string.ios_importing_media)
        pause()
        val cut = uiMode == UI_MODE_CUT
        val cutMark = if (cut) mergeUndo() else 0L
        launchImport {
            try {
                for ((index, uri) in requested.withIndex()) {
                    busyMessage = "${appText(R.string.ios_importing_media)} ${index + 1}/${requested.size}"
                    var audio = false
                    try {
                        val id = withContext(Dispatchers.IO) {
                            val display = displayName(uri) ?: uri.lastPathSegment.orEmpty()
                            val mime = app.contentResolver.getType(uri) ?: android.webkit.MimeTypeMap.getSingleton()
                                .getMimeTypeFromExtension(display.substringAfterLast('.', "").lowercase(java.util.Locale.ROOT))
                            val kind = com.aurea.aurea.editor.PickedMedia.kind(mime, display)
                            audio = kind == com.aurea.aurea.editor.PickedMedia.Kind.Audio
                            val video = kind == com.aurea.aurea.editor.PickedMedia.Kind.Video
                            val trim = trimUs?.takeIf { video && it.last > it.first }
                            val media = if (trim != null) durableTrimmedSource(uri, trim.first, trim.last) else DurableMedia(durableSource(uri))
                            val source = media.path
                            val name = display.ifEmpty { appText(if (video) R.string.target_video else R.string.target_image) }
                            val ext = display.substringAfterLast('.', "").lowercase(java.util.Locale.ROOT)
                            // 0.2.7: GIF toca (quadros numa pré-composição) e PSD
                            // chega com as camadas — antes os dois viravam uma imagem parada.
                            val gif = mime == "image/gif" || ext == "gif"
                            val psd = ext == "psd" || mime == "image/vnd.adobe.photoshop"
                            if (audio) engine.importAudio(source, display.substringBeforeLast('.').ifEmpty { appText(R.string.target_audio) })
                            else if (gif || psd) importLayeredNow(uri, gif)
                            else if (video) engine.importVideoWindow(source, name, media.windowStartUs, media.originRef).also { created ->
                                // Corte do agente: a camada já sai cortada (o mesmo passo de desfazer da importação).
                                if (created >= 0 && trim != null) engine.applyImportTiming(created, 0, trim.first, trim.last)
                            }
                            else importAnimatedWebp(source, name, mime, ext) ?: run {
                                val orientation = AureaEngine.exifOrientation(app, uri)
                                val bmp = AureaEngine.decodeBitmapRgba(app, uri) ?: return@withContext -1L
                                try {
                                    val buf = directBuffer(bmp.width * bmp.height * 4)
                                    bmp.copyPixelsToBuffer(buf); buf.rewind()
                                    engine.importImage(buf, bmp.width, bmp.height, name, source, orientation)
                                } finally { bmp.recycle() }
                            }
                        }
                        if (id >= 0) { imported.add(id); if (audio) audioIds.add(id) }
                        else errorMessage = when {
                            // Omega bugs-034 mídia: a mesma frase do "Música ou som".
                            audio && -id == ERRC_UNSUPPORTED_FORMAT -> appText(R.string.app_audio_unreadable)
                            // 1.1.6: espaço de imagens do projeto cheio não é "arquivo ilegível"
                            // (relato AureaMCP: rig gacha recusado a partir da 34ª PNG).
                            !audio && -id == ERRC_BUDGET_EXCEEDED -> appText(R.string.msg_import_image_space_full).also { lastImportSpaceFull = true }
                            audio -> appText(R.string.app_audio_import_failed, humanError((-id).toInt()))
                            // Aurea PC: vários arquivos de uma vez — diz qual e por quê.
                            com.aurea.aurea.ui.platform.PlatformFeatures.linkMedia -> appText(R.string.msg_nao_consegui_ler_esse_arquivo) + "\n\n" +
                                uri.lastPathSegment.orEmpty().substringAfterLast('/') + (if (id < -1L) "\n" + humanError((-id).toInt()) else "")
                            else -> appText(R.string.msg_nao_consegui_ler_esse_arquivo)
                        }
                        if (id < 0) Log.w(TAG, "midia nao importada: codigo ${-id}")
                    } catch (cancelled: CancellationException) { throw cancelled }
                    catch (failure: Exception) {
                        Log.w(TAG, "batch media item failed", failure)
                        errorMessage = appText(R.string.msg_nao_consegui_ler_esse_arquivo)
                    } catch (failure: OutOfMemoryError) {
                        // 0.5.3: a foto que não coube não derruba o lote; as que já
                        // entraram continuam no lugar e escolhidas.
                        Log.w(TAG, "batch media item exceeded memory", failure)
                        errorMessage = appText(R.string.msg_memoria_insuficiente_feche_outros_apps_e)
                    }
                }
                // 1.1.6: o AureaMCP diz quantas entraram (par do lastImportResult do iOS).
                lastImportCounts = imported.size to requested.size
                // "Camada" da Edição: cada mídia numa linha própria, no cabeçote.
                if (cut) landCutImports(imported, audioIds, asOverlay, overlayFrame, cutMark)
                else if (asOverlay) imported.forEach { if (it !in audioIds) engine.moveClipToOverlay(it, overlayFrame) }
                // 1.1.5: "Sobreposições" da Edição já entra com o modo de mesclagem (Tela).
                if (blendMode != null) send { imported.forEach { if (it !in audioIds) setLayerBlendMode(it, blendMode) } }
                refreshNow()
                if (imported.isNotEmpty() && cut && !asOverlay && imported.any { it !in audioIds }) {
                    // Na trilha principal ninguém fica escolhido; o cabeçote vai ao começo do que entrou.
                    clearSelection()
                    layers.firstOrNull { it.id == imported.first { id -> id !in audioIds } }?.let { seek(it.startFrame) }
                } else if (imported.isNotEmpty()) {
                    selection = imported.toCollection(LinkedHashSet())
                    engine.setSelection(imported.toLongArray())
                    refreshNow()
                }
            } finally { busyMessage = null }
        }
    }

    // =========================================================================
    // Omega adicionar (área 08): navegador de mídia (lote com duração e corte),
    // áudio da biblioteca do app, grupo vazio e projeto como camada. As regras
    // são do motor (EngineOmegaAdd.cpp); aqui só a cópia e a decodificação.
    // =========================================================================
    /** Uma mídia escolhida no navegador, com a duração (imagem) ou o corte (vídeo). */
    data class OmegaMediaPick(
        val uri: Uri,
        val video: Boolean,
        val durationFrames: Long = 0,
        val trimInUs: Long = 0,
        val trimOutUs: Long = 0,
    )

    /**
     * O "Adicionar" do navegador de mídia (P1-2): uma mídia por vez (memória
     * limitada) dentro de UM lote do motor — duração, corte e arranjo
     * (`placement` 0 = mesmo início, 1 = em sequência, na ordem de [picks])
     * num passo de desfazer só.
     */
    fun importMediaPicks(picks: List<OmegaMediaPick>, placement: Int) {
        if (picks.isEmpty() || !acceptsImport()) return
        val app = getApplication<Application>()
        val imported = mutableListOf<Long>()
        busyMessage = appText(R.string.ios_importing_media)
        pause()
        launchImport {
            withContext(Dispatchers.IO) { engine.beginImportBatch() }
            try {
                for ((index, pick) in picks.withIndex()) {
                    if (picks.size > 1) busyMessage = "${appText(R.string.ios_importing_media)} ${index + 1}/${picks.size}"
                    var audio = false
                    try {
                        val id = withContext(Dispatchers.IO) {
                            val uri = pick.uri
                            // 1.0.2: vídeo cortado no navegador entra só com o trecho (e folga).
                            val trimmed = pick.video && pick.trimOutUs > pick.trimInUs
                            val media = if (trimmed) durableTrimmedSource(uri, pick.trimInUs, pick.trimOutUs)
                                        else DurableMedia(durableSource(uri))
                            val source = media.path
                            val display = displayName(uri) ?: uri.lastPathSegment.orEmpty()
                            val name = display.ifEmpty { appText(if (pick.video) R.string.target_video else R.string.target_image) }
                            val ext = display.substringAfterLast('.', "").lowercase(java.util.Locale.ROOT)
                            val mime = app.contentResolver.getType(uri)
                            audio = !pick.video && com.aurea.aurea.editor.PickedMedia.kind(mime, display) == com.aurea.aurea.editor.PickedMedia.Kind.Audio
                            val layered = !pick.video && (mime == "image/gif" || ext == "gif" || ext == "psd" || mime == "image/vnd.adobe.photoshop")
                            val created = when {
                                audio -> engine.importAudio(source, display.substringBeforeLast('.').ifEmpty { appText(R.string.target_audio) })
                                layered -> importLayeredNow(uri, mime == "image/gif" || ext == "gif")
                                pick.video -> engine.importVideoWindow(source, name, media.windowStartUs, media.originRef)
                                else -> importAnimatedWebp(source, name, mime, ext) ?: run {
                                    val orientation = AureaEngine.exifOrientation(app, uri)
                                    val bmp = AureaEngine.decodeBitmapRgba(app, uri) ?: return@withContext -1L
                                    try {
                                        val buf = directBuffer(bmp.width * bmp.height * 4)
                                        bmp.copyPixelsToBuffer(buf); buf.rewind()
                                        engine.importImage(buf, bmp.width, bmp.height, name, source, orientation)
                                    } finally { bmp.recycle() }
                                }
                            }
                            // Duração e corte entram no MESMO passo (o lote está aberto).
                            if (created >= 0 && !audio && !layered && (pick.durationFrames > 0 || pick.trimOutUs > pick.trimInUs))
                                engine.applyImportTiming(created, if (pick.video) 0 else pick.durationFrames,
                                    if (pick.video) pick.trimInUs else 0, if (pick.video) pick.trimOutUs else 0)
                            created
                        }
                        if (id >= 0) imported.add(id)
                        else errorMessage = when {
                            audio && -id == ERRC_UNSUPPORTED_FORMAT -> appText(R.string.app_audio_unreadable)
                            audio -> appText(R.string.app_audio_import_failed, humanError((-id).toInt()))
                            // 1.1.6: espaço de imagens do projeto cheio (par do importMediaPicks do iOS).
                            -id == ERRC_BUDGET_EXCEEDED -> appText(R.string.msg_import_image_space_full)
                            else -> appText(R.string.msg_nao_consegui_ler_esse_arquivo)
                        }
                    } catch (cancelled: CancellationException) { throw cancelled }
                    catch (failure: Exception) {
                        Log.w(TAG, "omega media item failed", failure)
                        errorMessage = appText(R.string.msg_nao_consegui_ler_esse_arquivo)
                    } catch (failure: OutOfMemoryError) {
                        Log.w(TAG, "omega media item exceeded memory", failure)
                        errorMessage = appText(R.string.msg_memoria_insuficiente_feche_outros_apps_e)
                    }
                }
            } finally {
                // Fecha o passo de desfazer mesmo se algo falhou no meio.
                withContext(kotlinx.coroutines.NonCancellable + Dispatchers.IO) {
                    engine.endImportBatch(imported.toLongArray(), placement)
                }
                busyMessage = null
            }
            refreshNow()
            if (imported.isNotEmpty()) {
                selection = imported.toCollection(LinkedHashSet())
                engine.setSelection(imported.toLongArray())
                refreshNow()
            }
        }
    }

    /**
     * Áudio da biblioteca do app (navegador de áudio, faixa rápida): URI com
     * permissão vai pelo [importAudio] de sempre; arquivo já no app (voz
     * gravada, cópia importada) vai direto pelo caminho, como a voz.
     */
    fun importAudioSource(source: String, name: String) {
        if (source.startsWith("content:")) { importAudio(Uri.parse(source)); return }
        if (!acceptsImport()) return
        if (!File(source).isFile) { errorMessage = appText(R.string.msg_nao_consegui_ler_esse_arquivo); return }
        busyMessage = appText(R.string.app_importing_audio)
        val cutMark = if (uiMode == UI_MODE_CUT) mergeUndo() else 0L
        launchImport launch@{
            val id = withContext(Dispatchers.IO) { engine.importAudio(source, name) }
            busyMessage = null
            if (id < 0) {
                errorMessage = if (-id == ERRC_UNSUPPORTED_FORMAT) appText(R.string.app_audio_unreadable)
                    else appText(R.string.app_audio_import_failed, humanError((-id).toInt()))
                return@launch
            }
            landCutSound(id, cutMark)
            refreshNow()
            select(id)
        }
    }

    /**
     * As mídias de um `.aurea` (4 textos por mídia: gravado, legível agora, nome,
     * AssetKind). É a base da estimativa "Tamanho do pacote" (P1-10). Ler fora
     * da thread principal.
     */
    internal fun projectMediaRefs(path: String): Array<String>? = engine.projectFileMedia(path)

    /** "Grupo vazio" (P1-5): uma composição vazia como camada, no cabeçote. Id ou −Errc. */
    fun addEmptyGroup(name: String): Long {
        if (playing) pause()
        val id = engine.addEmptyGroup(name)
        if (id < 0) {
            errorMessage = humanError((-id).toInt())
            return id
        }
        refreshNow()
        select(id)
        return id
    }

    /** "Elemento/Projeto" (P1-6): outro projeto como camada de grupo, no cabeçote. */
    fun insertProjectAsLayer(path: String, title: String) {
        if (project.path == path) { showToast(appText(R.string.om_add_project_self)); return }
        if (!acceptsImport()) return
        busyMessage = appText(R.string.ios_importing_media)
        pause()
        launchImport launch@{
            val id = withContext(Dispatchers.IO) { engine.insertProjectAsLayer(path, title) }
            busyMessage = null
            if (id < 0) {
                errorMessage = appText(R.string.om_add_project_failed, humanError((-id).toInt()))
                return@launch
            }
            refreshNow()
            select(id)
        }
    }

    /** Vídeo do seletor do sistema. O motor guarda a URI e abre descritores por ela. */
    fun importVideo(uri: Uri) {
        if (!acceptsImport()) return
        val app = getApplication<Application>()
        busyMessage = appText(R.string.app_importing_video)
        launchImport launch@{
            try {
                val id = withContext(Dispatchers.IO) {
                    ExitDiagnostics.mark(app, Phase.VIDEO_PERMISSION)
                    val source = durableSource(uri)
                    val name = displayName(uri) ?: appText(R.string.target_video)
                    ExitDiagnostics.mark(app, Phase.VIDEO_NATIVE)
                    engine.importVideo(source, name).also { imported ->
                        ExitDiagnostics.mark(app, if (imported < 0) Phase.VIDEO_FAILED else Phase.VIDEO_READY)
                    }
                }
                if (id < 0) {
                    errorMessage = appText(R.string.msg_nao_foi_possivel_importar_o_video, humanError((-id).toInt()))
                    return@launch
                }
                refreshNow()
                select(id)
            } catch (cancelled: kotlinx.coroutines.CancellationException) {
                ExitDiagnostics.mark(app, Phase.VIDEO_CANCELLED)
                throw cancelled
            } catch (failure: Exception) {
                ExitDiagnostics.mark(app, Phase.VIDEO_FAILED)
                Log.w(TAG, "importacao de video interrompida: ${failure.javaClass.simpleName}")
                errorMessage = appText(R.string.msg_nao_foi_possivel_importar_o_video, humanError(ERRC_UNSUPPORTED_FORMAT.toInt()))
            } finally {
                busyMessage = null
            }
        }
    }

    /**
     * Arquivo de áudio (ou o som de um vídeo, pelo mesmo caminho): o motor
     * sonda a trilha e cria a camada de áudio no topo. Sem trilha legível, o
     * erro diz isso — nada de camada muda fingindo que importou.
     */
    fun importAudio(uri: Uri) {
        if (!acceptsImport()) return
        takePermission(uri)
        val name = displayName(uri)?.substringBeforeLast('.') ?: appText(R.string.target_audio)
        busyMessage = appText(R.string.app_importing_audio)
        val cutMark = if (uiMode == UI_MODE_CUT) mergeUndo() else 0L
        launchImport launch@{
            val id = withContext(Dispatchers.IO) { engine.importAudio(durableSource(uri), name) }
            busyMessage = null
            if (id < 0) {
                errorMessage = if (-id == ERRC_UNSUPPORTED_FORMAT) {
                    appText(R.string.app_audio_unreadable)
                } else {
                    appText(R.string.app_audio_import_failed, humanError((-id).toInt()))
                }
                return@launch
            }
            landCutSound(id, cutMark)
            refreshNow()
            select(id)
        }
    }

    // --- Gravar voz ---------------------------------------------------------------
    /**
     * Arquivo novo para uma narração. Fica com os projetos
     * (`filesDir/projetos/voz`), fora da limpeza de cache: é mídia do usuário,
     * como o vídeo gerado pela IA, e o motor lê pelo caminho absoluto.
     */
    fun newVoiceRecordingFile(): File {
        val dir = File(File(getApplication<Application>().filesDir, "projetos"), "voz").apply { mkdirs() }
        return File(dir, "voz-${System.currentTimeMillis()}.m4a")
    }

    /**
     * "Gravar voz": a narração vira camada de áudio pelo MESMO `importAudio`
     * (desfazer, waveform e export de sempre), com o nome "Voz N". O motor põe
     * a camada no cabeçote; como a timeline pode ter tocado junto durante a
     * gravação, o cabeçote volta antes ao quadro onde ela começou — e a camada
     * entra ali, num passo de desfazer só. Falhou: o arquivo sai (sem mídia órfã).
     * `interrupted`: a gravação parou sozinha (ligação, app fora da tela) — o
     * aviso final diz isso em vez do "adicionada".
     */
    fun importVoiceRecording(file: File, startFrame: Int, interrupted: Boolean = false) {
        if (!file.isFile || file.length() == 0L) {
            file.delete()
            errorMessage = appText(R.string.voice_save_failed)
            return
        }
        if (!acceptsImport()) {
            file.delete()
            return
        }
        if (playing) pause()
        seek(startFrame)
        val name = com.aurea.aurea.editor.VoiceTake.nextName(appText(R.string.voice_layer_prefix), layers.map { it.name })
        busyMessage = appText(R.string.voice_saving)
        val cutMark = if (uiMode == UI_MODE_CUT) mergeUndo() else 0L
        launchImport launch@{
            // A fila de comandos (pausa + seek) é drenada pelo `import_audio` antes de ler o cabeçote.
            val id = withContext(Dispatchers.IO) { engine.importAudio(file.absolutePath, name) }
            busyMessage = null
            if (id < 0) {
                file.delete()
                errorMessage = appText(R.string.app_audio_import_failed, humanError((-id).toInt()))
                return@launch
            }
            landCutSound(id, cutMark, whole = true)
            refreshNow()
            select(id)
            showToast(appText(if (interrupted) R.string.voice_interrupted else R.string.voice_saved))
        }
    }

    /** "Extrair o áudio": o som vira camada própria e o vídeo fica mudo (um passo de desfazer). */
    fun extractAudio(layer: Long? = primary) {
        val id = layer ?: return
        val cutMark = if (uiMode == UI_MODE_CUT) mergeUndo() else 0L
        val created = engine.extractAudio(id)
        if (created < 0) {
            errorMessage = appText(R.string.msg_este_video_nao_tem_som_para)
            return
        }
        landCutSound(created, cutMark, whole = true)
        refreshNow()
        select(created)
        showToast(appText(R.string.msg_audio_extraido_o_video_ficou_mudo))
    }

    /** Waveform de uma camada (ver `Engine::query_waveform`). 0 = sem som / motor não pronto. */
    fun queryWaveform(layer: Long, startFrame: Double, framesPerBucket: Double, count: Int, out: java.nio.ByteBuffer): Int =
        if (engineReady) engine.queryWaveform(layer, startFrame, framesPerBucket, count, out) else 0

    /** A janela do editor voltou a aparecer: o preview é reapresentado. */
    fun invalidatePreview() {
        if (engineReady) engine.invalidate()
    }

    // --- Texto ------------------------------------------------------------------
    /** Botão "Texto": camada nova no centro, já escolhida (e o teclado aberto, salvo `openEditor = false`). */
    fun addText(openEditor: Boolean = true): Long {
        val id = engine.addText(appText(R.string.target_text))
        if (id < 0) {
            errorMessage = appText(R.string.msg_nao_foi_possivel_criar_o_texto_2, -id)
            return -1
        }
        refreshNow()
        select(id)
        if (openEditor) openTextEdit(selectAll = true)   // Omega conteúdo: o modo de texto
        return id
    }

    /**
     * "Presets de texto" da barra de adicionar: texto novo (2D ou 3D) já com o
     * preset aplicado pelo caminho de sempre ([applyPreset] → motor). Sem
     * teclado: a pessoa escolheu um estilo e quer vê-lo andar, então a prévia
     * toca a partir do começo da camada.
     */
    fun addTextWithPreset(e: com.aurea.aurea.presets.PresetEntry, threeD: Boolean): Long {
        if (e.kind != com.aurea.aurea.presets.PresetKind.Text) return -1
        if (playing) pause()
        val id = if (threeD) addText3D(openEditor = false) else addText(openEditor = false)
        if (id < 0) return id
        if (!applyPreset(e)) return id
        play()
        return id
    }

    // Omega conteúdo (área 06, P0-1): o diálogo "Editar texto" virou o MODO DE
    // TEXTO (faixa de entrada no painel grande + barra de estilo no topo; cada
    // letra vai na hora, uma rajada de 1 s por passo de desfazer). Os nomes
    // antigos continuam como atalhos do modo.
    data class TextContentRequest(val layerId: Long, val content: String, val is3D: Boolean, val selectAll: Boolean, val alignment: Int = 0)

    /** Camada no modo de texto (nulo = fora do modo). */
    var textEditLayer by mutableStateOf<Long?>(null)
        private set
    /** O modo abriu com o texto todo escolhido (texto recém-criado). */
    var textEditSelectAll by mutableStateOf(false)
        private set

    /** O modo visto como o pedido antigo do diálogo (compatibilidade). */
    val textContentRequest: TextContentRequest?
        get() {
            val id = textEditLayer ?: return null
            val t3 = text3d
            val content = t3?.content ?: textDetail?.content ?: return null
            return TextContentRequest(id, content, t3 != null, textEditSelectAll, t3?.alignment ?: textDetail?.alignment ?: 0)
        }

    fun openTextContentEditor(selectAll: Boolean = false) { openTextEdit(selectAll) }

    fun dismissTextContentEditor() = closeTextEdit()

    /** Entra no modo de texto na camada escolhida (texto 2D ou 3D). */
    fun openTextEdit(selectAll: Boolean = false): Boolean {
        val id = primary ?: return false
        if (detail?.locked == true) { showToast(appText(R.string.editor_camada_bloqueada)); return false }
        if (text3d == null && detail?.kind != com.aurea.aurea.ui.theme.LayerType.Text.kind) return false
        if (playing) pause()
        typingHandler.removeCallbacks(applyText3d); text3dLazyPosted = false
        if (text3dPending) text3d?.let { pushText3D(id, it) }
        typingHandler.removeCallbacks(closeTyping)
        closeTyping.run()
        textEditSelectAll = selectAll
        textEditLayer = id
        return true
    }

    /** Sai do modo de texto: a rajada de digitação fecha (o texto já está no motor). */
    fun closeTextEdit() {
        if (textEditLayer == null) return
        flushText3D()
        typingHandler.removeCallbacks(closeTyping)
        closeTyping.run()
        textEditLayer = null
        textEditSelectAll = false
        refreshNow()
    }

    /** Uma letra a mais (ou a menos) no modo de texto: vai direto para a camada. */
    fun typeText(content: String) {
        val id = textEditLayer ?: return
        if (primary != id) return
        val t3 = text3d
        if (t3 != null) {
            // Texto 3D vazio continua proibido: o último conteúdo válido fica.
            if (content.isNotBlank()) setText3D(t3.copy(content = content), typing = true)
        } else {
            setTextContent(content)
        }
    }

    /**
     * Digitação: um passo de desfazer por "rajada" (fecha depois de 1 s sem
     * tecla), não um por letra.
     */
    var textEditing = false
        private set
    private val typingHandler = android.os.Handler(android.os.Looper.getMainLooper())
    private val closeTyping = Runnable {
        if (textEditing) {
            textEditing = false
            endGesture()
        }
    }

    fun setTextContent(content: String) {
        val id = primary ?: return
        if (!textEditing) {
            textEditing = true
            beginGesture("editar texto")
        }
        typingHandler.removeCallbacks(closeTyping)
        typingHandler.postDelayed(closeTyping, 1000)
        send { setTextContent(id, content) }
        refreshDetailSoon()
    }

    fun setTextSize(size: Float) {
        val id = primary ?: return
        send { setTextSize(id, size.coerceIn(1f, 2000f)) }
        refreshDetailSoon()
    }

    fun setTextColor(r: Float, g: Float, b: Float, a: Float) {
        val id = primary ?: return
        send { setTextColor(id, r, g, b, a) }
        refreshDetailSoon()
    }

    fun setTextAlignment(alignment: Int) {
        val id = primary ?: return
        send { setTextAlignment(id, alignment) }
        refreshNow()
    }

    fun setTextStrokeWidth(width: Float) {
        val id = primary ?: return
        send { setTextStrokeWidth(id, width.coerceIn(0f, 200f)) }
        refreshDetailSoon()
    }

    fun setTextStrokeColor(r: Float, g: Float, b: Float, a: Float) {
        val id = primary ?: return
        send { setTextStrokeColor(id, r, g, b, a) }
        refreshDetailSoon()
    }

    var sceneEditor by mutableStateOf(false)
        private set
    /** Só testes: as setas X/Y/Z no palco comum. Desde a 1.2.0 elas aparecem
     *  ali para a pessoa também (camada 3D); o nome ficou pelos testes antigos. */
    @androidx.annotation.VisibleForTesting
    var gizmoAxesForTests by mutableStateOf(false)
    var sceneYaw by mutableFloatStateOf(-30f)
        private set
    var scenePitch by mutableFloatStateOf(20f)
        private set
    var sceneDistance by mutableFloatStateOf(3f)
        private set
    fun enterSceneEditor() {
        pause()
        vectorTool = 0
        sceneEditor = true
        updateSceneView(sceneYaw, scenePitch, sceneDistance)
    }
    fun exitSceneEditor() {
        sceneEditor = false
        sceneCameraView = false
        engine.resetScenePan()
        engine.setSceneEditor(false, sceneYaw, scenePitch, sceneDistance)
        refreshNow()
    }
    fun updateSceneView(yaw: Float, pitch: Float, distance: Float) {
        setSceneView(yaw, pitch, distance)
        refreshNow()
    }

    private fun setSceneView(yaw: Float, pitch: Float, distance: Float) {
        // Os mesmos limites do motor: a vista nunca "vira" nem atravessa o centro.
        sceneYaw = ((yaw + 180f).mod(360f)) - 180f
        scenePitch = pitch.coerceIn(-scenePitchLimit, scenePitchLimit)
        sceneDistance = distance.coerceIn(0.25f, sceneDistanceLimit)
        sceneCameraView = false     // orbitar sai da vista da câmera, como no Blender
        engine.setSceneEditor(sceneEditor, sceneYaw, scenePitch, sceneDistance)
    }

    // --- Aurea PC: Cena 3D no jeito do Blender (desktop/.../replace/PcScene3D*.kt). ---------
    // O celular e o tablet não chamam nada daqui: os limites ficam em 80° e 10×, como sempre.
    /** Limite do pitch da órbita (80 no celular; o PC sobe para 89,5 nas vistas Topo/Base). */
    var scenePitchLimit = 80f
        private set
    /** Limite do afastamento da órbita (10 no celular; o PC usa o do motor, 30). */
    var sceneDistanceLimit = 10f
        private set
    /** Órbita sem perspectiva (Numpad 5 do Blender). */
    var sceneOrtho by mutableStateOf(false)
        private set

    /**
     * Projeção e limites da vista de navegação (só a prévia). Falso = a biblioteca do motor
     * carregada ainda não tem a função (DLL antiga): a vista continua em perspectiva e ±80°.
     */
    fun setSceneViewOptions(orthographic: Boolean, pitchLimit: Float): Boolean {
        val limit = pitchLimit.coerceIn(10f, 89.5f)
        val ok = try { engine.setSceneViewOptions(orthographic, limit); true } catch (e: UnsatisfiedLinkError) { false }
        if (ok) { sceneOrtho = orthographic; scenePitchLimit = limit; sceneDistanceLimit = 30f }
        scenePanTick++
        refreshNow()
        return ok
    }

    /** Numpad . do Blender: a órbita passa a girar em volta destas camadas. Falso = sem a função ou nada 3D. */
    fun focusSceneView(ids: Collection<Long>): Boolean {
        if (ids.isEmpty()) return false
        val ok = try { engine.focusSceneView(ids.toLongArray()) } catch (e: UnsatisfiedLinkError) { false }
        scenePanTick++
        refreshNow()
        return ok
    }

    /** {yaw, pitch, distância, ortográfica, alvoX, alvoY, alvoZ, limite do pitch} ou nulo (DLL antiga). */
    fun querySceneView(): FloatArray? = try { engine.querySceneView() } catch (e: UnsatisfiedLinkError) { null }

    /**
     * Porta das consultas da Cena 3D do PC (Engine: caixa da camada/cena, enquadrar, origem no mundo,
     * mundo → pai, girar em volta de um pivô, ponto sob o ponteiro, projetar, alinhar a câmera).
     * Falso = recusado ou a biblioteca do motor carregada ainda não tem a função.
     */
    fun sceneOp(op: Int, layer: Long = 0L, layers: LongArray? = null, input: FloatArray? = null, output: FloatArray? = null): Boolean {
        if (sceneOpMissing) return false
        return try { engine.sceneOp(op, layer, layers, input, output) } catch (e: UnsatisfiedLinkError) { sceneOpMissing = true; false }
    }
    /** A biblioteca carregada não tem `nativeSceneOp`: não tenta de novo a cada quadro. */
    private var sceneOpMissing = false

    /** O motor mudou a vista de navegação por conta própria (enquadrar): a órbita daqui acompanha. */
    fun syncSceneViewFromEngine() {
        querySceneView()?.let { v -> sceneYaw = v[0]; scenePitch = v[1]; sceneDistance = v[2] }
        scenePanTick++
        refreshNow()
    }

    /** Muda quando a vista de navegação anda (órbita, mãozinha, enquadrar): quem desenha por cima relê. */
    val sceneViewTick: Int get() = scenePanTick + sceneYaw.toRawBits() + scenePitch.toRawBits() + sceneDistance.toRawBits() + (if (sceneOrtho) 1 else 0)

    /** O projeto mudou por um comando direto do motor (alinhar a câmera à vista): relê tudo. */
    fun sceneProjectChanged() {
        aeAnimRevision++
        refreshNow()
    }

    /** Setas (origem + pontas X, Y, Z em px da composição) de QUALQUER camada 3D, não só da principal. */
    fun sceneGizmoOf(id: Long, local: Boolean = gizmoLocalSpace): FloatArray? =
        FloatArray(8).takeIf { engine.queryGizmo(id, GIZMO_LENGTH, it, local) && it.all { v -> v.isFinite() } }

    /** Posição (espaço do pai) da camada depois de andar [amount] unidades no eixo (0..2 mundo, 3..5 local). Só conta. */
    fun sceneAxisMove(id: Long, axis: Int, amount: Float): FloatArray? =
        FloatArray(3).takeIf { engine.gizmoMoveLocal(id, axis, amount, it) && it.all { v -> v.isFinite() } }

    /**
     * Posição, Escala ou Rotação XYZ ([base]) de QUALQUER camada pelo caminho do gizmo (chave
     * automática inclusa), com valores absolutos desde o começo do gesto. [previous] = o que o
     * chamador gravou por último (o detalhe pode estar um quadro atrasado).
     */
    fun sceneSetComponents(id: Long, base: Int, values: FloatArray, previous: FloatArray? = null) {
        val d = (if (id == primary) detail else detailOf(id)) ?: return
        if (d.locked) return
        val current = previous?.toList() ?: when (base) {
            TrackProperty.POSITION_X -> d.position
            TrackProperty.SCALE_X -> d.scale
            TrackProperty.ROTATION_X -> d.rotation
            else -> return
        }
        applyGizmoComponents(id, d, base, current, values)
    }

    /** Toque duplo no vazio da cena: a vista volta ao ângulo inicial. */
    fun resetSceneView() {
        engine.resetScenePan()
        scenePanTick++
        updateSceneView(-30f, 20f, 3f)
    }

    /** Mãozinha: leva a vista para os lados, para cima e para baixo (pixels da composição). */
    fun panSceneView(dx: Float, dy: Float) {
        if (sceneCameraView) updateSceneView(sceneYaw, scenePitch, sceneDistance)
        engine.panSceneView(dx, dy)
        scenePanTick++
        refreshNow()
    }

    /** Navegação por toque. O pan usa a projeção na nova distância. */
    internal fun navigateSceneViewport(dx: Float, dy: Float, zoomFactor: Float) {
        if (destroyed || !ready || !sceneEditor || !dx.isFinite() || !dy.isFinite() || !zoomFactor.isFinite() || zoomFactor <= 0f) return
        val distance = (sceneDistance * zoomFactor).coerceIn(0.25f, sceneDistanceLimit)
        val panning = dx != 0f || dy != 0f
        val zooming = distance != sceneDistance
        if (!panning && !zooming) return
        if (zooming || sceneCameraView) setSceneView(sceneYaw, scenePitch, distance)
        if (panning) {
            engine.panSceneView(dx, dy)
            scenePanTick++
        }
        refreshSceneViewport()
    }

    internal fun orbitSceneViewport(yawDelta: Float, pitchDelta: Float) {
        if (destroyed || !ready || !sceneEditor || !yawDelta.isFinite() || !pitchDelta.isFinite()) return
        if (yawDelta == 0f && pitchDelta == 0f) return
        setSceneView(sceneYaw + yawDelta, scenePitch + pitchDelta, sceneDistance)
        refreshSceneViewport()
    }

    // O motor já solicita um novo quadro. Só as sobreposições precisam ser reprojetadas.
    private fun refreshSceneViewport() {
        val id = primary
        refreshSceneGizmo(id)
        if (detail?.kind == com.aurea.aurea.ui.theme.LayerType.Model3D.kind) refreshRigPose(id)
        wakeStatusLoop()
    }

    // --- Cena 3D: ferramentas e vista (par do AureaModel.swift) ---------------------------
    /** Ferramenta Selecionar: sem gizmo; 1 dedo só orbita e tocar escolhe. */
    var sceneSelectOnly by mutableStateOf(false)
        private set
    /** Mãozinha: sem gizmo; 1 dedo leva a vista em vez de orbitar. */
    var sceneHand by mutableStateOf(false)
        private set
    private var scenePanTick by mutableStateOf(0)
    /** Olhando pela câmera ativa (a do export) em vez da vista de navegação. */
    var sceneCameraView by mutableStateOf(false)
        private set

    /** [SCENE_TOOL_SELECT] ou uma ferramenta do gizmo ([GIZMO_MOVE], [GIZMO_ROTATE], [GIZMO_SCALE]). */
    fun chooseSceneTool(tool: Int) {
        sceneHand = tool == SCENE_TOOL_HAND
        sceneSelectOnly = tool == SCENE_TOOL_SELECT || sceneHand
        if (tool >= 0) gizmoTool = tool
        refreshNow()
    }

    /** No modo de pose: selecionar, girar, mover ou IK (POSE_TOOL_*). */
    fun choosePoseTool(tool: Int) {
        sceneHand = tool == POSE_TOOL_HAND
        sceneSelectOnly = tool == POSE_TOOL_SELECT || sceneHand
        poseMove = tool == POSE_TOOL_MOVE
        poseIk = tool == POSE_TOOL_IK
    }

    fun toggleSceneCameraView() {
        if (sculpt?.spatialCamera == true) return
        sceneCameraView = !sceneCameraView
        engine.setSceneEditor(sceneEditor && !sceneCameraView, sceneYaw, scenePitch, sceneDistance)
        refreshNow()
    }

    /** Toque num eixo do gizmo de navegação: a vista gira até lá em ~200 ms. */
    fun snapSceneView(yaw: Float, pitch: Float) {
        val fromYaw = sceneYaw
        val fromPitch = scenePitch
        val turn = ((yaw - fromYaw + 540f).mod(360f)) - 180f
        viewModelScope.launch {
            for (i in 1..12) {
                val t = i / 12f
                val e = t * t * (3f - 2f * t)
                updateSceneView(fromYaw + turn * e, fromPitch + (pitch - fromPitch) * e, sceneDistance)
                kotlinx.coroutines.delay(16L)
            }
        }
    }

    // --- 0.4.6: vistas do palco como no After Effects (só a prévia) ---------------------
    /** 0 câmera ativa, 1 padrão, 2..7 frente/trás/esquerda/direita/topo/base, 8..10 personalizada 1..3. */
    var viewMode by mutableIntStateOf(0)
        private set
    /** {modo, yaw, pitch, distância, ortográfica} da vista atual (do motor). */
    var viewOrbit by mutableStateOf(floatArrayOf(0f, 0f, 0f, 1f, 0f))
        private set
    /** Frente..base e personalizadas: um dedo orbita (personalizada), pinça aproxima. */
    val viewNavigable get() = viewMode >= 2 && !sceneEditor

    fun selectViewMode(mode: Int) {
        if (!engine.setViewMode(mode)) return
        viewMode = mode
        viewOrbit = engine.queryView()
        refreshNow()
    }

    /** Arrasto de um dedo (graus) e pinça (fator) na vista atual. */
    fun navigateView(dYaw: Float, dPitch: Float, zoom: Float = 1f) {
        if (viewMode < 2) return
        val v = viewOrbit
        if (!engine.setViewOrbit(v[1] + dYaw, v[2] + dPitch, v[3] * zoom)) return
        viewOrbit = engine.queryView()
        refreshNow()
    }

    /**
     * Objeto 3D sob o dedo (px da composição), decidido pelo motor
     * (`Engine::scene_pick`): o raio da câmera de navegação contra o corpo real
     * — plano do texto/forma, triângulos do texto 3D/forma 3D/modelo — em
     * qualquer Z e órbita; ganha o mais perto. Sem corpo ali (câmera, luz,
     * nulo), a origem mais perto até [radius].
     */
    fun scenePick(cx: Float, cy: Float, radius: Float): Long? =
        engine.scenePick(cx, cy, radius).takeIf { it != 0L }

    private data class SceneDragSnapshot(
        val layer: Long, val composition: Long, val project: Long, val frame: Int,
        val basis: FloatArray, var dx: Float = 0f, var dy: Float = 0f,
        var previous: List<Float>,
    )
    private var sceneDragSnapshot: SceneDragSnapshot? = null

    /** Incremental composition-pixel deltas over one shared gesture basis, never the queued native pose. */
    fun sceneDragObject(dx: Float, dy: Float) {
        if (destroyed || !ready || !dx.isFinite() || !dy.isFinite()) return
        val id = primary ?: return
        val d = detail ?: return
        if (d.locked) return
        var snapshot = sceneDragSnapshot
        if (gestureDepth == 0 || snapshot?.layer != id || snapshot.composition != (composition?.id ?: 0L) ||
            snapshot.project != projectGeneration || snapshot.frame != playhead) {
            val basis = engine.previewGestureBasis(id)
            if (basis == null || basis.size != 13) { sceneDragSnapshot = null; return }
            snapshot = SceneDragSnapshot(id, composition?.id ?: 0L, projectGeneration, playhead,
                basis, previous = basis.take(3))
            sceneDragSnapshot = snapshot
        }
        val nextX = snapshot.dx + dx; val nextY = snapshot.dy + dy
        if (!nextX.isFinite() || !nextY.isFinite()) return
        snapshot.dx = nextX; snapshot.dy = nextY
        val out = AureaEngine.previewGestureValue(snapshot.basis, nextX, nextY, false)
        applyGizmoComponents(id, d, TrackProperty.POSITION_X, snapshot.previous, out)
        snapshot.previous = out.toList()
    }
    /** Nomes que o motor dá às camadas novas, no idioma do app (ordem de aurea/DefaultNames.hpp). */
    fun syncDefaultNames() {
        if (!engineReady) return
        engine.setDefaultNames(arrayOf(
            R.string.target_text, R.string.pn_text3d_title, R.string.panel_particulas, R.string.particular_title,
            R.string.panel_legendas, R.string.panel_rastreio, R.string.layer_tracked_camera, R.string.sh_add_tab_draw,
            R.string.layer_freehand, R.string.scene_floor, R.string.sh_dock_mask, R.string.tx_tab_animator,
            R.string.panel_caminho, R.string.panel_traco, R.string.panel_contorno, R.string.marker_frame,
            R.string.editor_grupo, R.string.panel_retangulo, R.string.panel_elipse, R.string.editor_poligono,
            R.string.editor_estrela, R.string.sh_add_null, R.string.sh_add_null_3d, R.string.panel_camera_3d,
            R.string.target_precomp, R.string.scene_light_directional, R.string.scene_light_point,
            R.string.scene_light_spot, R.string.scene_light_ambient, R.string.scene_flare3d,
            // 05/12/2026: camada vetorial e as formas de add_shape, na ordem dos presets
            // 0..34 (DefaultNames.hpp) — a forma nova nascia "Quadrado" com o app em inglês.
            R.string.layer_vector_drawing, R.string.sh_add_tab_vector,
            R.string.sh_shape_circle, R.string.layer_shape_rounded_square, R.string.sh_shape_cross, R.string.sh_shape_ring,
            R.string.sh_shape_triangle, R.string.sh_shape_slice, R.string.mask_hexagon, R.string.sh_shape_flower,
            R.string.sh_shape_arrow, R.string.mask_hexagon, R.string.sh_shape_square, R.string.editor_estrela,
            R.string.sh_shape_capsule, R.string.layer_shape_rounded_rect, R.string.layer_shape_right_triangle,
            R.string.sh_shape_octagon, R.string.sh_shape_pentagon, R.string.sh_shape_trapezoid,
            R.string.sh_shape_parallelogram, R.string.sh_shape_star4, R.string.sh_shape_star6, R.string.sh_shape_gear,
            R.string.sh_shape_double_arrow, R.string.sh_shape_burst, R.string.sh_shape_line, R.string.sh_shape_diamond,
            R.string.sh_shape_heart, R.string.sh_shape_seal, R.string.sh_shape_arc, R.string.sh_shape_bubble,
            R.string.sh_shape_bolt, R.string.sh_shape_wave, R.string.sh_shape_blob, R.string.sh_shape_moon,
            R.string.sh_shape_teardrop,
        ).map { appText(it) }.toTypedArray())
    }

    fun sceneGuideLines(): FloatArray {
        scenePanTick    // o chão e os eixos redesenham quando a mãozinha leva a vista
        val lines = FloatArray(1280)
        return lines.copyOf(engine.sceneGuides(lines) * 5)
    }

    // --- Gizmo 3D ---------------------------------------------------------------------------
    /** Setas da camada 3D escolhida: origem e pontas X, Y, Z em px da composição. */
    var gizmo by mutableStateOf<FloatArray?>(null)
        private set
    var gizmoLocalSpace by mutableStateOf(false)
        private set
    fun toggleGizmoSpace() {
        gizmoLocalSpace = !gizmoLocalSpace
        refreshNow()
    }

    /**
     * Ferramenta das alças do gizmo: [GIZMO_MOVE] (setas no espaço Mundo/Local),
     * [GIZMO_ROTATE] (Rotação X/Y/Z da camada) ou [GIZMO_SCALE] (Escala X/Y/Z
     * por eixo; o centro escala os três juntos).
     */
    var gizmoTool by mutableStateOf(GIZMO_MOVE)
        private set
    fun cycleGizmoTool() {
        gizmoTool = (gizmoTool + 1) % 3
        refreshNow()
    }

    /** 1.2.0: no palco comum a aba do Transformar escolhe a ferramenta do gizmo (Mover/Girar/Escala). */
    fun followTransformTab(tool: Int) {
        if (sceneEditor || tool == gizmoTool) return
        gizmoTool = tool
        refreshNow()
    }

    /** Arrasto numa seta: anda `amount` unidades do mundo no eixo (0 X, 1 Y, 2 Z). */
    fun gizmoDrag(axis: Int, amount: Float) {
        val id = primary ?: return
        val part = shapePartOf(id)
        if (part >= 0) {
            val out = FloatArray(3)
            if (engine.shape3dPartMove(id, part, axis + if (gizmoLocalSpace) 3 else 0, amount, out)) {
                setShapePartTransform(part, floatArrayOf(out[0], out[1], out[2], 0f, 0f, 0f, 1f, 1f, 1f), 0b111)
            }
            return
        }
        val d = detail ?: return
        val out = FloatArray(3)
        if (!engine.gizmoMoveLocal(id, axis + if (gizmoLocalSpace) 3 else 0, amount, out)) return
        applyGizmoPosition(id, d, out)
    }

    /**
     * Valores ABSOLUTOS de Escala ([TrackProperty.SCALE_X]) ou Rotação
     * ([TrackProperty.ROTATION_X]) XYZ vindos do gizmo/pinça 3D. Absolutos
     * (calculados do início do gesto) não acumulam erro nem pulam quando o
     * detalhe atrasa um quadro. Só grava os componentes que mudaram.
     */
    fun gizmoSetComponents(base: Int, values: FloatArray) {
        val id = primary ?: return
        if (shapePartOf(id) >= 0) { shapeGizmoComponents(base, values); return }
        val d = detail ?: return
        val current = when (base) {
            TrackProperty.POSITION_X -> d.position
            TrackProperty.SCALE_X -> d.scale
            TrackProperty.ROTATION_X -> d.rotation
            else -> return
        }
        applyGizmoComponents(id, d, base, current, values)
    }
    fun previewGestureBasis(id: Long): FloatArray? = engine.previewGestureBasis(id)
    internal fun pivotDragBasis(id: Long): FloatArray? = engine.pivotDragBasis(id)
    /** Trackball do gizmo de girar (TrackballStage.kt). */
    fun queryTrackball(id: Long): FloatArray? = engine.queryTrackball(id)

    private fun applyGizmoPosition(id: Long, d: LayerDetail, out: FloatArray) =
        applyGizmoComponents(id, d, TrackProperty.POSITION_X, d.position, out)

    private fun applyGizmoComponents(id: Long, d: LayerDetail, base: Int, current: List<Float>, out: FloatArray) {
        if (out.size != 3 || current.size < 3 || out.any { !it.isFinite() }) return
        if ((0..2).all { kotlin.math.abs(out[it] - current[it]) < .00001f }) return
        if (keyTransformGroup(id, d, (0..2).associate { base + it to out[it] })) return
        send {
            for (axis in 0..2) {
                if (kotlin.math.abs(out[axis] - current[axis]) < .00001f) continue
                val property = base + axis
                // Na cena 3D também: o dedo no nulo/objeto animado grava o keyframe do cabeçote.
                if (transformWrite(sceneEditor, autoKeyTransforms, d.isAnimated(property),
                        d.hasKeyAtPlayhead(property)) == TransformWrite.Keyframe) {
                    gestureKeyframe(id, property, out[axis], gestureKeyFlags(wholeGroup = false))
                } else layoutTransform(id, property, out[axis])
            }
        }
        refreshNow()
    }

    fun sceneSettings(): FloatArray = engine.sceneSettings()
    fun setSceneSetting(parameter: Int, value: Float) {
        if (engine.setSceneSetting(parameter, value)) refreshNow()
    }

    fun scene3dVfxSettings(): FloatArray = engine.scene3dVfxSettings()
    fun setScene3dVfxSetting(parameter: Int, value: Float) {
        if (engine.setScene3dVfxSetting(parameter, value)) refreshNow()
    }

    /**
     * 0.4.1: + › 3D › Reflective Floor — camada de ajuste "Reflective Floor" no topo com o
     * efeito: o chão reflete tudo o que está abaixo (2D, 3D, partículas). A camada fica
     * escolhida para os ajustes no painel de Efeitos.
     */
    fun addReflectiveFloor(): Long {
        val id = engine.addReflectiveFloor()
        if (id < 0) {
            errorMessage = appText(R.string.msg_nao_foi_possivel_criar_a_camada_2, -id)
            return -1
        }
        refreshNow()
        select(id)
        showToast(appText(R.string.scene_floor_reflective_on))
        return id
    }

    // --- Ambiente 3D (HDRI) --------------------------------------------------------------
    /** {tem HDRI, intensidade, giro°}. */
    var environment by mutableStateOf(listOf(0f, 1f, 0f, 0f))
        private set

    /** Extensão do panorama escolhido (o motor reconhece pelo conteúdo; a extensão só filtra). Nulo = não aceito. */
    private fun hdriExtension(uri: Uri): String? = hdriExtensionOf(displayName(uri))

    /** Código do motor (Errc) → frase: arquivo que não abre, formato, dados cortados, grande demais. */
    private fun hdriErrorText(code: Long): String =
        hdriErrorMessage(code)?.let { appText(it) } ?: appText(R.string.msg_hdri_unreadable_error, code)

    fun importHdri(uri: Uri) {
        if (!acceptsImport()) return
        val ext = hdriExtension(uri) ?: run {
            errorMessage = appText(R.string.msg_hdri_formats)
            return
        }
        busyMessage = appText(R.string.app_loading_hdri)
        launchImport launch@{
            val id = withContext(Dispatchers.IO) {
                val file = copyModelToSandbox(uri, ext) ?: return@withContext -1_000L
                engine.importHdri(file.absolutePath, showAsBackground = true)
            }
            busyMessage = null
            if (id < 0) errorMessage = hdriErrorText(if (id == -1_000L) id else -id)
            else showToast(appText(R.string.msg_hdri_aplicado_aos_modelos_3d))
            refreshNow()
        }
    }

    fun clearHdri() {
        engine.clearHdri()
        refreshNow()
    }

    fun setEnvironmentBackground(visible: Boolean) { engine.setEnvironmentBackground(visible); refreshNow() }
    fun setEnvironmentBackgroundRange(start: Long, end: Long) { engine.setEnvironmentBackgroundRange(start, end); refreshNow() }
    fun setEnvironment(intensity: Float, rotation: Float) {
        engine.setEnvironment(intensity, rotation)
        refreshNow()
    }

    // --- Ambiente por objeto (v22) --------------------------------------------------------
    /** {fonte, asset, intensidade, giro, exposição} do objeto escolhido. */
    var objectEnvironment by mutableStateOf<FloatArray?>(null)
        private set

    /** O asset (ou a chave do estúdio) do ambiente do objeto, exato: o [1] em float perde bits. */
    var objectEnvironmentAsset by mutableStateOf(0L)
        private set

    fun refreshObjectEnvironment() {
        val id = primary
        val out = FloatArray(5)
        objectEnvironment = if (id != null && engine.queryObjectEnvironment(id, out)) out else null
        objectEnvironmentAsset = if (id != null && objectEnvironment != null) engine.objectEnvironmentAsset(id) else 0L
    }

    /** Usa um dos estúdios do motor como ambiente só para este objeto. */
    fun setObjectStudio(preset: Int) {
        if (preset !in 1..5) return
        setObjectEnvironment(1, hdri = OBJECT_STUDIO_KEY or preset.toLong())
    }

    /** HDRI só para o objeto escolhido: o mesmo arquivo, o mesmo asset (a GPU
     *  compartilha o mapa); o que muda é de quem é o estado. */
    fun importObjectHdri(uri: Uri) {
        if (!acceptsImport()) return
        val id = primary ?: return
        val ext = hdriExtension(uri) ?: run {
            errorMessage = appText(R.string.msg_hdri_formats)
            return
        }
        busyMessage = appText(R.string.app_loading_hdri)
        launchImport launch@{
            val asset = withContext(Dispatchers.IO) {
                val file = copyModelToSandbox(uri, ext) ?: return@withContext -1_000L
                engine.importHdri(file.absolutePath, objectLayer = id)
            }
            busyMessage = null
            if (asset < 0) {
                errorMessage = hdriErrorText(if (asset == -1_000L) asset else -asset)
            } else {
                refreshNow()
                refreshObjectEnvironment()
            }
        }
    }

    /** `source` 0 = ambiente do projeto, 1 = o próprio deste objeto. */
    fun setObjectEnvironment(source: Int, hdri: Long? = null, intensity: Float? = null,
                             rotation: Float? = null, exposure: Float? = null) {
        val id = primary ?: return
        val cur = objectEnvironment
        engine.setObjectEnvironment(
            id, source,
            hdri ?: objectEnvironmentAsset,
            intensity ?: (cur?.get(2) ?: 1f),
            rotation ?: (cur?.get(3) ?: 0f),
            exposure ?: (cur?.get(4) ?: 1f),
        )
        refreshNow()
        refreshObjectEnvironment()
    }

    /**
     * Luz do objeto com keyframe (TrackProperty::ObjectLight): [luz e reflexo, giro °, exposição,
     * altura °] no cabeçote e o ◆ de cada um em [4..7] (0 não, 1 animado, 2 aqui).
     */
    fun queryObjectLight(): FloatArray? = primary?.let { engine.queryObjectLight(it) }

    /** Um canal da luz do objeto (0..3): com ◆ na trilha, o keyframe no cabeçote; senão o valor parado. */
    fun setObjectLightParam(param: Int, value: Float) {
        val id = primary ?: return
        engine.setObjectLightParam(id, param, value)
        refreshNow()
        refreshObjectEnvironment()
    }

    /** ◆ de um canal da luz do objeto. Um desfazer. */
    fun toggleObjectLightKey(param: Int) {
        val id = primary ?: return
        engine.toggleObjectLightKey(id, param)
        refreshNow()
        refreshObjectEnvironment()
        refreshDetail()
    }

    // --- Pré-composição (grupo) ----------------------------------------------------------
    /** 0 = composição principal; > 0 = dentro de uma pré-composição. */
    var precompDepth by mutableStateOf(0)
        private set
    var compositionName by mutableStateOf("")
        private set

    /** "Agrupar": as camadas viram uma pré-composição (mesmo visual, tempos iguais). */
    fun precompose(ids: Collection<Long> = editingSelection) {
        if (ids.isEmpty()) return
        val id = engine.precompose(ids.toLongArray())
        if (id < 0) {
            errorMessage = appText(R.string.msg_nao_foi_possivel_agrupar_erro, -id)
            return
        }
        refreshNow()
        select(id)
        showToast(appText(R.string.msg_agrupado_toque_em_editar_o_grupo))
    }

    /**
     * A regra do motor para "Agrupar e mascarar/excluir" (>= 2 camadas visuais
     * destravadas), sem mudar nada. Sem a biblioteca nativa (testes JVM), a
     * contagem.
     */
    fun canGroupAndMask(ids: Collection<Long> = editingSelection): Boolean =
        runCatching { engine.canGroupAndMask(ids.toLongArray()) }.getOrElse { ids.size >= 2 }

    /** The engine chooses the top selected visual layer and commits one undo step. */
    fun groupAndMask(exclude: Boolean, ids: Collection<Long> = editingSelection) {
        if (playing) pause()
        val id = engine.groupAndMask(ids.toLongArray(), exclude, appText(R.string.editor_grupo))
        if (id < 0) {
            showToast(appText(R.string.editor_group_mask_failed, -id))
            return
        }
        clearSelectedKeyframe()
        changeLayerSelectMode(false)
        timelineFocus = null
        maskEdit = null
        maskPoint = -1
        maskDrawing = false
        refreshNow()
        select(id)
        showToast(appText(R.string.msg_agrupado_toque_em_editar_o_grupo))
    }

    fun keyframeNavigation(layer: Long, target: com.aurea.aurea.engine.TrackKey,
                           compositionFrame: Int = playhead): com.aurea.aurea.engine.KeyframeNavigation? {
        keysForLayer(layer) ?: return null // Observe the engine's published anchor snapshot.
        return engine.queryKeyframeNavigation(layer, target.property, target.effectIndex, target.paramIndex, compositionFrame)
    }

    /**
     * 1.1.5: grupos que o motor só não desfez por terem efeitos. Não nulo = o
     * aviso "levar os efeitos para uma camada de ajuste?" está na tela.
     */
    var ungroupEffectsConfirm by mutableStateOf<List<Long>?>(null)

    /** "Desagrupar": as camadas voltam para cá, no mesmo lugar e tempo da tela. */
    fun ungroupPrecomp(layer: Long) = ungroupPrecomps(listOf(layer))

    /**
     * Desagrupa os grupos de [ids] (os outros tipos são ignorados) num passo de
     * desfazer. Bug #6: a seleção passa a ser a do motor — as camadas que saíram
     * dos grupos — em vez de ficar vazia (e o motor com outra seleção).
     */
    fun ungroupPrecomps(ids: Collection<Long>, effectsToAdjustment: Boolean = false) {
        val groups = layers.filter { it.id in ids && it.kind == com.aurea.aurea.ui.theme.LayerType.Group.kind }.map { it.id }
        if (groups.isEmpty()) return
        if (playing) pause()
        clearKeySelection()
        val why = engine.ungroupPrecomps(groups.toLongArray(), effectsToAdjustment)
        selection = LinkedHashSet()
        timelineOnlySelection = emptySet()
        refreshNow()
        adoptEngineSelection()
        // 1.1.5 ("Desfazer pré-composição"): recusado SÓ pelos efeitos do grupo —
        // pergunta se eles vão para uma camada de ajuste (AureaApp mostra o aviso).
        if (why == UNGROUP_EFFECTS_REASON && !effectsToAdjustment) {
            val left = layers.filter { it.id in groups && it.kind == com.aurea.aurea.ui.theme.LayerType.Group.kind }.map { it.id }
            if (left.isNotEmpty()) { ungroupEffectsConfirm = left; return }
        }
        if (why != null) errorMessage = appText(R.string.msg_nao_da_para_desagrupar_o_resultado, EngineText.reason(storeApp, why))
        else showToast(appText(R.string.msg_desagrupado))
    }

    /** A seleção que o motor escolheu numa ação direta (desagrupar, tirar do grupo). */
    private fun adoptEngineSelection() {
        val chosen = layers.filter { it.selected }.mapTo(LinkedHashSet()) { it.id }
        if (chosen.isEmpty()) return
        selection = chosen
        engine.setSelection(chosen.toLongArray())
        refreshDetail()
        refreshEffects()
    }

    /** Outra composição na timeline: tudo o que é guardado pelo id da camada recomeça. */
    private fun onCompositionSwitched() {
        selection = LinkedHashSet()
        timelineOnlySelection = emptySet()
        clearKeySelection()
        selectedKeyframe = null   // o id da camada dele vale só na composição que saiu
        timelineExpandedLayers = emptySet()
        // 0.5.3: grupos abertos na timeline são da composição que saiu.
        timelineInlineGroups = emptySet()
        groupInnerRows = emptyMap()
        groupInnerSelection = null
        // 0.3.0: os ids de camada se repetem entre grupos (cada composição tem a
        // sua tabela) e as miniaturas da timeline são guardadas pelo id: sem
        // limpar, a imagem de um grupo "pulava" para a camada de outro.
        thumbnails.clear()
    }

    fun openPrecomp(layer: Long): Boolean {
        if (aeImportExecuting || !engine.openPrecomp(layer)) return false
        onCompositionSwitched()
        refreshNow()
        return true
    }

    fun closePrecomp() {
        if (aeImportExecuting || !engine.closePrecomp()) return
        onCompositionSwitched()
        refreshNow()
    }

    // --- Rastreio de ponto / estabilização ---------------------------------------------------
    /** Esperando o toque no palco: null = não; senão, se é para estabilizar. */
    var pointPick by mutableStateOf<Boolean?>(null)
        private set
    var tracking by mutableStateOf(false)
        private set
    private val trackHandler = android.os.Handler(android.os.Looper.getMainLooper())

    var motionTool by mutableIntStateOf(0)
    var motionModel by mutableIntStateOf(0)
    var motionBackward by mutableStateOf(false)
    var motionFeature by mutableFloatStateOf(12f)
    var motionSearch by mutableFloatStateOf(48f)
    var motionConfidence by mutableFloatStateOf(.65f)
    var motionValidateBack by mutableStateOf(false)
    var motionTrailVisible by mutableStateOf(false)
    var motionStatus by mutableStateOf(FloatArray(12))
    var motionMessage by mutableStateOf("")
    var motionPicked by mutableIntStateOf(0)
    private var motionSource: Long? = null
    private var motionSeedFrame = -1
    private val motionSeeds = ArrayList<Float>()
    var pickCursor by mutableStateOf<androidx.compose.ui.geometry.Offset?>(null)
    var pickBoxes by mutableStateOf(floatArrayOf(17f, 65f))

    /**
     * Menu da camada: "Rastrear um ponto" (cria um Nulo que segue o ponto) e
     * "Estabilizar pelo ponto" (o ponto fica parado na tela). Escolhe o ponto
     * no palco, analisa em segundo plano e APLICA sozinho ao terminar — antes
     * a análise rodava e o resultado nunca era aplicado (nem o painel abria).
     */
    fun beginPointPick(stabilize: Boolean, confirm: Boolean = false) {
        beginMotionPick(0, confirm = confirm)
        if (pointPick != null) motionAutoApply = if (stabilize) 3 else 0
    }
    private var motionRectanglePick = false
    private var motionModelOverride: Int? = null
    private var motionConfirmPick = false
    private var motionRepair: IntRange? = null
    private val motionNeeded get() = if (motionTool == 0) 1 else if (motionTool == 1 || motionRectanglePick) 2 else 4
    val motionPointsReady get() = pointPick != null && motionPicked == motionNeeded

    fun beginMotionPick(tool: Int, rectangle: Boolean = false, confirm: Boolean = false,
                        modelOverride: Int? = null, auto: Boolean = false) {
        val id = primary ?: return
        val source = layers.firstOrNull { it.id == id }
        if (source?.kind != com.aurea.aurea.ui.theme.LayerType.Video.kind) {
            showToast(appText(R.string.msg_escolha_uma_camada_de_video)); return
        }
        if (source.locked) return
        if (tracking || landmarkProgress != null) { showToast(appText(R.string.app_track_cancel_first)); return }
        if (tool in 2..3 && !requireHyperSubscription()) return
        pause()
        motionAutoApply = -1
        motionRepair = null
        motionRectanglePick = rectangle && tool == 2
        motionConfirmPick = confirm
        motionModelOverride = modelOverride
        motionTool = tool; motionSource = id; motionSeeds.clear(); motionPicked = 0
        if (tool == 4 || auto && tool in 0..1) { startPickedMotion(); return }
        pointPick = false
        showToast(appText(when {
            motionRectanglePick -> R.string.trk_surface_hint
            tool >= 2 -> R.string.app_track_tap_corners
            else -> R.string.app_track_tap_detail
        }))
    }
    fun cancelMotionPick() { pointPick = null; motionSeeds.clear(); motionPicked = 0; pickCursor = null; motionAutoApply = -1; motionRectanglePick = false; motionConfirmPick = false; motionRepair = null }
    fun beginMotionRepair(first: Int, last: Int) {
        val tool = motionStatus[4].toInt()
        if (tool !in 2..3 || first >= last || motionStatus[0].toInt() != 2) return
        beginMotionPick(tool, confirm = true)
        if (pointPick != null) {
            motionRepair = first..last
            seek(first)
        }
    }
    fun finishMotionRepair(accept: Boolean) {
        if (!engine.finishMotionRepair(accept)) showToast(appText(R.string.track_start_failed))
        refreshMotionStatus()
    }
    fun finishPointPick(x: Float, y: Float) {
        if (pointPick == null || motionSource != primary) { cancelMotionPick(); return }
        if (motionPointsReady) return
        motionSeeds.add(x); motionSeeds.add(y); motionPicked++
        if (!motionPointsReady) { showToast(appText(R.string.app_track_point_n, motionPicked, motionNeeded)); return }
        if (!motionConfirmPick) confirmMotionPoints()
    }
    fun removeMotionPoint() {
        if (pointPick == null || motionSeeds.size < 2) return
        repeat(2) { motionSeeds.removeAt(motionSeeds.lastIndex) }
        motionPicked--
    }
    fun pickedMotionPoints(): List<Pair<Float, Float>> {
        val analyzingSeedFrame = motionStatus[0].toInt() == 1 && motionSeedFrame == playhead
        if ((pointPick == null && !analyzingSeedFrame) || motionSource != primary || motionPicked == 0) return emptyList()
        val transform = masks ?: return emptyList()
        if (transform.layer != motionSource) return emptyList()
        return motionSeeds.chunked(2).map { (x, y) -> transform.toCompX(x, y) to transform.toCompY(x, y) }
    }
    fun confirmMotionPoints() {
        if (!motionPointsReady || motionSource != primary) return
        if (motionRepair?.first?.let { it != playhead } == true) {
            showToast(appText(R.string.motion_repair_seed))
            return
        }
        if (motionRectanglePick) {
            val x = motionSeeds[2]
            val y = motionSeeds[3]
            val left = minOf(motionSeeds[0], x)
            val right = maxOf(motionSeeds[0], x)
            val top = minOf(motionSeeds[1], y)
            val bottom = maxOf(motionSeeds[1], y)
            motionSeeds.clear()
            motionSeeds.addAll(listOf(left, top, right, top, right, bottom, left, bottom))
        }
        pointPick = null; pickCursor = null; startPickedMotion()
    }
    /** -1 nada; 0 cria o Nulo; 3 estabiliza pelo ponto — quando a análise do menu termina. */
    private var motionAutoApply = -1
    private var motionPoll: kotlinx.coroutines.Job? = null
    private fun startPickedMotion() {
        val id = motionSource ?: return
        if (motionTool in 2..3 && !requireHyperSubscription()) {
            cancelMotionPick()
            return
        }
        val solveModel = motionModelOverride ?: if (motionRectanglePick) 0 else motionModel
        motionRectanglePick = false
        motionModelOverride = null
        val range = motionRepair
        motionRepair = null
        val points = motionSeeds.toFloatArray()
        motionSeedFrame = playhead
        val started = if (range != null) engine.startMotionRepair(id, motionTool, range.first, range.last, points)
            else engine.startMotionTrack(id, motionTool, solveModel, motionBackward, points,
                motionFeature, motionSearch, motionConfidence, motionValidateBack)
        if (!started) {
            motionAutoApply = -1
            showToast(appText(R.string.track_start_failed))
            refreshMotionStatus()
            return
        }
        refreshMotionStatus()
        // Acompanha a análise mesmo com o painel fechado (progresso, fim, aplicar).
        motionPoll?.cancel()
        motionPoll = viewModelScope.launch {
            while (true) {
                val raw = FloatArray(12)
                engine.motionTrackStatus(raw)
                if (raw[0].toInt() != 1) break
                refreshMotionStatus()
                kotlinx.coroutines.delay(200)
            }
            val auto = motionAutoApply
            motionAutoApply = -1
            val completed = FloatArray(12)
            val message = engine.motionTrackStatus(completed)
            if (completed[0].toInt() != 2 || engine.motionTrackSource() != id) {
                if (auto >= 0 && message.isNotEmpty() && completed[0].toInt() == 3) showToast(EngineText.sentence(storeApp, message))
                refreshMotionStatus()
                return@launch
            }
            // A completed analysis stays saved on A when the user moved to B.
            // Do not change B's selection or apply a stale automatic action.
            if (primary == id && auto == 3) applyMotionFromSource(id, 3, true, .5f, 1f, 0, id)
            else if (primary == id && auto == 0) applyMotionFromSource(id, 0, false, .5f, 1.15f, 1, id)
            refreshMotionStatus()
        }
    }
    fun motionSurface(): FloatArray? {
        if (pointPick != null || motionStatus[0].toInt() !in listOf(2, 5) || motionStatus[4].toInt() !in 2..3) return null
        val points = FloatArray(12)
        return points.takeIf { engine.motionTrackFeatures(playhead, it) == 4 }
    }
    fun motionPointSamples(): FloatArray? {
        val mode = motionStatus[4].toInt()
        if (pointPick != null || motionStatus[0].toInt() != 2 || (mode !in 0..1 && mode != 4)) return null
        val values = FloatArray(12)
        val count = engine.motionTrackFeatures(playhead, values)
        return if (count > 0) values.copyOf(count * 3) else null
    }
    fun motionReview(source: Long): FloatArray = engine.motionTrackReview(source)
    fun motionTrail(): FloatArray? {
        val source = primary ?: return null
        if (pointPick != null || motionStatus[0].toInt() != 2 || !motionTrailVisible) return null
        return engine.motionTrackTrail(source, playhead)
    }
    fun motionCsv(source: Long): String? = engine.motionTrackCsv(source)
    fun pauseMotion(paused: Boolean) { engine.pauseMotionTrack(paused); refreshMotionStatus() }
    var landmarkProgress by mutableStateOf<Float?>(null)
        private set
    private var landmarkJob: kotlinx.coroutines.Job? = null
    fun cancelLandmarks() { landmarkJob?.cancel() }
    fun trackLandmarks(face: Boolean) {
        if (tracking || cameraTrack?.state == 1 || landmarkJob != null) return
        val source = primary ?: return
        val row = editingLayers.firstOrNull { it.id == source && it.kind == 1 && !it.locked } ?: return
        val path = layerSourcePath(row.id)?.takeIf { it.isNotBlank() } ?: return
        if (!requireHyperSubscription()) return
        val generation = projectGeneration
        val url = if (path.contains("://")) android.net.Uri.parse(path) else android.net.Uri.fromFile(java.io.File(path))
        pause()
        landmarkProgress = 0f
        landmarkJob = viewModelScope.launch {
            try {
                val detector = com.aurea.aurea.mocap.MocapDetector(storeApp)
                val stride = com.aurea.aurea.mocap.MocapDetector.FRAME_FLOATS
                val batches = ArrayList<FloatArray>()
                val analyzed = detector.run(url, reduced = true, maxFrames = 9000,
                    onProgress = { progress -> withContext(Dispatchers.Main) { landmarkProgress = progress.coerceIn(0f, 1f) } }) { batch, count, _ ->
                    batches.add(batch.copyOf(count * stride))
                }
                if (projectGeneration != generation || layerSourcePath(source) != path || !requireHyperSubscription()) return@launch
                val count = withContext(Dispatchers.Default) {
                    val rows = FloatArray(analyzed * stride)
                    var cursor = 0
                    for (batch in batches) { batch.copyInto(rows, cursor); cursor += batch.size }
                    engine.applyLandmarkTracks(source, rows, face)
                }
                if (projectGeneration != generation) return@launch
                if (count > 0) {
                    refreshNow()
                    showToast(appText(R.string.trk_landmarks_created, count))
                } else showToast(appText(R.string.trk_landmarks_failed))
            } catch (cancelled: kotlinx.coroutines.CancellationException) {
                throw cancelled
            } catch (_: Exception) {
                if (projectGeneration == generation) showToast(appText(R.string.trk_landmarks_failed))
            } finally {
                landmarkProgress = null
                landmarkJob = null
            }
        }
    }
    fun cameraReconstruction(source: Long, frame: Int): FloatArray = engine.cameraTrackReconstruction(source, frame)
    fun selectReconstructionPoint(id: Int) {
        cameraSelectedCount = engine.selectCameraTrackPoints(intArrayOf(id), if (cameraMultiSelect) 1 else 0)
        refreshCameraFeatures(true)
    }

    fun refreshMotionStatus() {
        // A frase do motor (pt/en) sai no idioma do app.
        val values = FloatArray(12)
        var message = engine.motionTrackStatus(values)
        var source = engine.motionTrackSource()
        val selected = primary?.takeIf { id -> layers.any { it.id == id && it.kind == com.aurea.aurea.ui.theme.LayerType.Video.kind } }
        // Analysis is stored per layer; only the worker slot is global.
        // Switching clips restores that clip's result, never the previous one.
        if (values[0].toInt() != 1 && pointPick == null && selected != null && source != selected) {
            engine.restoreMotionTrack(selected)
            source = engine.motionTrackSource()
            message = engine.motionTrackStatus(values)
        }
        tracking = values[0].toInt() == 1
        val matches = selected != null && source == selected && (pointPick == null || motionSource == source)
        motionStatus = if (matches) values else FloatArray(12)
        motionMessage = if (matches && message.isNotBlank()) EngineText.sentence(storeApp, message) else ""
    }
    fun restoreMotion() { primary?.let { engine.restoreMotionTrack(it) }; refreshMotionStatus() }
    fun cancelMotion() { engine.cancelMotionTrack(); cancelMotionPick(); refreshMotionStatus() }
    fun applyMotion(apply: Int, lock: Boolean = false, smooth: Float = .5f, maxScale: Float = 1.15f, crop: Int = 1, target: Long = primary ?: 0) {
        val source = primary ?: return
        if (engine.motionTrackSource() != source) engine.restoreMotionTrack(source)
        applyMotionFromSource(source, apply, lock, smooth, maxScale, crop, target)
    }
    private fun applyMotionFromSource(source: Long, apply: Int, lock: Boolean, smooth: Float, maxScale: Float, crop: Int, target: Long) {
        if (engine.motionTrackSource() != source) { showToast(appText(R.string.app_track_check_analysis)); return }
        val analysis = FloatArray(12)
        engine.motionTrackStatus(analysis)
        if (analysis[4].toInt() in 2..3 && !requireHyperSubscription()) return
        val result = engine.applyMotionTrack(target, apply, lock, smooth, maxScale, crop)
        if (result < 0) { showToast(appText(R.string.app_track_check_analysis)); return }
        refreshNow(); refreshMotionStatus()
        if (apply == 0 || apply == 4 || apply == 5) select(result)
        showToast(appText(R.string.app_track_applied))
    }

    // --- Máscaras (roto) e track matte ----------------------------------------------------------
    /**
     * Uma máscara no cabeçote: modo (0 somar, 1 subtrair, 2 intersectar, 3
     * diferença, 4 nenhum, 5 clarear, 6 escurecer), ajustes e os pontos (6 floats cada: x, y, entrada
     * x/y, saída x/y — px da camada; tangentes relativas ao ponto).
     */
    class MaskPath(
        val id: Int,
        val op: Int,
        val inverted: Boolean,
        val feather: Float,
        val expansion: Float,
        val opacity: Float,
        val closed: Boolean,
        val keyCount: Int,
        val keyHere: Boolean,
        val active: Boolean,
        val points: FloatArray,
        /** Queda do feather: 0 suave (gaussiana), 1 linear (float 11 do cabeçalho). */
        val falloff: Int = 0,
        /** Lote M (só lido no Aurea PC): chaves 1 travada, 2 oculta, 4 RotoBezier. */
        val flags: Int = 0,
        /** Lote M: feather Y próprio (px); < 0 = acompanha o X. */
        val featherY: Float = -1f,
        /** Lote M: pontos de feather, 5 floats cada (trecho, t, raio, tensão, segurar). */
        val featherPoints: FloatArray = NO_FLOATS,
        /** Lote M: vértices ligados a nulos ("Points Follow Nulls"). */
        val drivers: Int = 0,
    ) {
        val count: Int get() = points.size / 6
        val locked: Boolean get() = flags and 1 != 0
        val hidden: Boolean get() = flags and 2 != 0
        val rotoBezier: Boolean get() = flags and 4 != 0
    }

    /** Máscaras da camada principal; [m] = composição ← camada (a b c d tx ty). */
    /** `w` é a linha de perspectiva da matriz: (0, 0, 1) em 2D; numa camada 3D a conta divide por ela. */
    class MaskState(
        val layer: Long,
        val m: FloatArray,
        val masks: List<MaskPath>,
        val w: FloatArray = floatArrayOf(0f, 0f, 1f),
        val pinState: Int = -1,
    ) {
        fun find(id: Int?) = masks.firstOrNull { it.id == id }
        private fun den(x: Float, y: Float): Float {
            val d = w[0] * x + w[1] * y + w[2]
            return if (kotlin.math.abs(d) < 1e-6f) 1e-6f else d
        }
        fun toCompX(x: Float, y: Float) = (m[0] * x + m[2] * y + m[4]) / den(x, y)
        fun toCompY(x: Float, y: Float) = (m[1] * x + m[3] * y + m[5]) / den(x, y)
        /** Composição → camada (inversa da homografia); nulo se degenerada. */
        fun toLayer(cx: Float, cy: Float): FloatArray? {
            // Linhas da adjunta de [m0 m2 m4; m1 m3 m5; w0 w1 w2] aplicadas a (cx, cy, 1).
            val a = m[0]; val b = m[2]; val c = m[4]
            val d = m[1]; val e = m[3]; val f = m[5]
            val g = w[0]; val h = w[1]; val i = w[2]
            val x = (e * i - f * h) * cx + (c * h - b * i) * cy + (b * f - c * e)
            val y = (f * g - d * i) * cx + (a * i - c * g) * cy + (c * d - a * f)
            val z = (d * h - e * g) * cx + (b * g - a * h) * cy + (a * e - b * d)
            if (kotlin.math.abs(z) < 1e-9f) return null
            return floatArrayOf(x / z, y / z)
        }
        /** Vetor da composição → camada (tangentes). */
        fun toLayerVec(dx: Float, dy: Float): FloatArray? {
            val det = m[0] * m[3] - m[1] * m[2]
            if (kotlin.math.abs(det) < 1e-9f) return null
            return floatArrayOf((m[3] * dx - m[2] * dy) / det, (-m[1] * dx + m[0] * dy) / det)
        }
    }

    var masks by mutableStateOf<MaskState?>(null)
        private set
    /** Máscara em edição no palco (modo roto); nulo = palco normal. */
    var maskEdit by mutableStateOf<Int?>(null)
    /** Desenhando o caminho (toques no palco acrescentam pontos). */
    var maskDrawing by mutableStateOf(false)
    /** Ponto escolhido da máscara em edição (alças de bezier dele no palco). */
    var maskPoint by mutableStateOf(-1)
    /** Track matte da camada principal: {matte, modo}. */
    var trackMatte by mutableStateOf<LongArray?>(null)
        private set
    var maskTracking by mutableStateOf(false)
        private set
    private var maskBuf = FloatArray(1024)
    /**
     * Camadas em que a ferramenta-efeito Máscara foi posta (catálogo, busca). O
     * cartão "Máscara" da pilha fica nelas mesmo vazio — sem caminho escolhido —
     * até o 🗑 do cartão; antes ele só existia com uma máscara pronta e sumia ao
     * fechar o painel. Vale para o projeto aberto (zera ao fechar).
     */
    var maskToolLayers by mutableStateOf<Set<Long>>(emptySet())
        private set
    fun addMaskTool() { primary?.let { if (it !in maskToolLayers) maskToolLayers = maskToolLayers + it } }
    fun dropMaskTool(layer: Long) { if (layer in maskToolLayers) maskToolLayers = maskToolLayers - layer }

    private fun refreshMasks() {
        val id = primary
        if (id == null) {
            masks = null
            trackMatte = null
            maskEdit = null
            maskDrawing = false
            return
        }
        var need = engine.queryMasks(id, maskBuf)
        if (need > maskBuf.size) {
            maskBuf = FloatArray(need + 256)
            need = engine.queryMasks(id, maskBuf)
        }
        masks = if (need >= 7) {
            val b = maskBuf
            val n = b[6].toInt()
            var o = 7
            val list = ArrayList<MaskPath>(n)
            repeat(n) {
                val pc = b[o + 7].toInt()
                val pts = b.copyOfRange(o + MASK_HEADER, o + MASK_HEADER + pc * 6)
                // Lote M: as chaves e o feather variável só interessam ao Aurea PC (o celular não consulta).
                val extra = if (com.aurea.aurea.ui.platform.PlatformFeatures.desktopAe) maskExtrasOf(id, b[o].toInt()) else null
                list += MaskPath(
                    id = b[o].toInt(), op = b[o + 1].toInt(), inverted = b[o + 2] > 0.5f, feather = b[o + 3],
                    expansion = b[o + 4], opacity = b[o + 5], closed = b[o + 6] > 0.5f, keyCount = b[o + 8].toInt(),
                    keyHere = b[o + 9] > 0.5f, active = b[o + 10] > 0.5f, points = pts,
                    falloff = if (b[o + 11] > 0.5f) 1 else 0,
                    flags = extra?.get(0)?.toInt() ?: 0,
                    featherY = extra?.get(1) ?: -1f,
                    featherPoints = extra?.let { e -> e.copyOfRange(5, 5 + e[2].toInt() * 5) } ?: NO_FLOATS,
                    drivers = extra?.get(3)?.toInt() ?: 0,
                )
                o += MASK_HEADER + pc * 6
            }
            val perspective = if (o + 3 <= need) b.copyOfRange(o, o + 3) else floatArrayOf(0f, 0f, 1f)
            MaskState(id, b.copyOfRange(0, 6), list, perspective, if (o + 3 < need) b[o + 3].toInt() else -1)
        } else {
            null
        }
        if (masks?.find(maskEdit) == null) {
            maskEdit = null
            maskDrawing = false
            maskPoint = -1
        }
        val tm = LongArray(2)
        trackMatte = if (engine.queryTrackMatte(id, tm)) tm else null
    }

    /** Começa uma máscara desenhada à mão: os próximos toques no palco põem pontos. */
    fun startMaskDrawing() {
        val id = primary ?: return
        val mid = engine.addMask(id, null, 0, false)
        if (mid < 0) { showToast(appText(R.string.msg_esta_camada_nao_aceita_mais_mascaras)); return }
        refreshNow()
        maskEdit = mid
        maskDrawing = true
        maskPoint = -1
        showToast(appText(R.string.msg_toque_no_palco_para_por_pontos))
    }

    /** Cria um caminho editável nas coordenadas da camada. */
    fun addMaskPreset(shape: Int) {
        val id = primary ?: return
        val d = detail ?: return
        val w = com.aurea.aurea.editor.LayerGeometry.width(d)
        val h = com.aurea.aurea.editor.LayerGeometry.height(d)
        val mid = engine.addMaskPreset(id, shape, w, h)
        if (mid < 0) { showToast(appText(R.string.msg_esta_camada_nao_aceita_mais_mascaras)); return }
        refreshNow()
        maskEdit = mid
        maskDrawing = false
        maskPoint = -1
    }

    /** Troca o caminho da máscara em edição (`undo` = abre um passo de desfazer). */
    fun setMaskPoints(mask: Int, pts: FloatArray, closed: Boolean, undo: Boolean) {
        val id = primary ?: return
        engine.setMaskPath(id, mask, pts, pts.size / 6, closed, undo)
        refreshMasks()
    }

    /** Operação de ponto no caminho da máscara (ver `Engine::PathOp`). Índice escolhido ou −1. */
    fun editMaskPath(mask: Int, op: Int, args: FloatArray, continuing: Boolean): Int {
        val id = primary ?: return -1
        if (playing) pause()
        val r = engine.editMaskPath(id, mask, op, args, continuing)
        refreshMasks()
        // Caminho aberto continua aceitando pontos no palco.
        masks?.find(mask)?.let { maskDrawing = !it.closed }
        if (!continuing) refreshNow()
        return r
    }

    /** O caminho da máscara como o Editar pontos lê um contorno (espaço da camada). */
    fun maskPathAt(mask: Int): com.aurea.aurea.engine.VPathAt? {
        val state = masks ?: return null
        val m = state.find(mask) ?: return null
        val v = (0 until m.count).mapTo(ArrayList()) { i ->
            val o = i * 6
            com.aurea.aurea.engine.VVertex(m.points[o], m.points[o + 1], m.points[o + 2], m.points[o + 3], m.points[o + 4], m.points[o + 5])
        }
        val flags = 1 or (if (m.keyCount > 0) 2 else 0) or (if (m.keyHere) 4 else 0)
        return com.aurea.aurea.engine.VPathAt(state.m, flags, com.aurea.aurea.engine.VBezier(v, m.closed), state.w)
    }

    /** Fim de um gesto de máscara no palco: relê tudo (timeline, keyframes). */
    fun maskGestureEnd() = refreshNow()

    fun closeMaskPath() {
        val mid = maskEdit ?: return
        val m = masks?.find(mid) ?: return
        if (m.count < 3) { showToast(appText(R.string.msg_ponha_pelo_menos_3_pontos)); return }
        setMaskPoints(mid, m.points, true, true)
        maskDrawing = false
        refreshNow()
    }

    // --- Lote M: máscaras e rig do AE (só o Aurea PC tem tela; o celular não chama) ----------
    private var maskExtraBuf = FloatArray(64)
    /** Engine::query_mask_extras: [0] chaves, [1] feather Y, [2] nº de pontos de feather, [3] vértices ligados, [4] nº de tensões, pontos (5 cada), tensões. */
    private fun maskExtrasOf(layer: Long, mask: Int): FloatArray? {
        var need = engine.queryMaskExtras(layer, mask, maskExtraBuf)
        if (need > maskExtraBuf.size) {
            maskExtraBuf = FloatArray(need + 32)
            need = engine.queryMaskExtras(layer, mask, maskExtraBuf)
        }
        return if (need >= 5) maskExtraBuf.copyOf(need) else null
    }

    /** Chaves da máscara: 1 travada, 2 oculta, 4 RotoBezier; [change] = quais bits trocar. */
    fun setMaskFlags(mask: Int, flags: Int, change: Int): Boolean {
        val id = primary ?: return false
        val ok = engine.setMaskFlags(id, mask, flags, change)
        if (ok) {
            if (change and 1 != 0 && flags and 1 != 0 && maskEdit == mask) { maskEdit = null; maskDrawing = false; maskPoint = -1 }
            refreshNow()
        }
        return ok
    }

    fun pinLayerMasks(pinned: Boolean) {
        val id = primary ?: return
        if (engine.pinLayerMasks(id, pinned)) refreshNow()
    }

    /** Tensão do RotoBezier (0..1); [point] < 0 = todos os vértices. */
    fun setMaskRotoTension(mask: Int, point: Int, tension: Float, continuing: Boolean) {
        val id = primary ?: return
        if (engine.setMaskRotoTension(id, mask, point, tension, continuing)) refreshMasks()
    }

    /** Feather X e Y separados (px da camada); [y] < 0 = o Y acompanha o X. */
    fun setMaskFeatherXY(mask: Int, x: Float, y: Float, continuing: Boolean) {
        val id = primary ?: return
        if (engine.setMaskFeatherXY(id, mask, x, y, continuing)) refreshMasks()
    }

    /** Pontos de feather de largura variável: 5 floats por ponto (trecho, t, raio, tensão, segurar). */
    fun setMaskFeatherPoints(mask: Int, points: FloatArray, continuing: Boolean): Boolean {
        val id = primary ?: return false
        val ok = engine.setMaskFeatherPoints(id, mask, points, continuing)
        if (ok) refreshMasks()
        return ok
    }

    /** Free Transform Points: afim [m6] (a b c d tx ty, px da camada) nos pontos [indices] (vazio = todos). */
    fun transformMaskPoints(mask: Int, indices: IntArray, m6: FloatArray, continuing: Boolean): Boolean {
        val id = primary ?: return false
        val ok = engine.transformMaskPoints(id, mask, indices, m6, continuing)
        if (ok) { if (continuing) refreshMasks() else refreshNow() }
        return ok
    }

    /**
     * Create Nulls from Paths. [pathKind] 0 = máscara ([a] = id), 1 = caminho vetorial ([a] grupo, [b] caminho);
     * [mode] 0 pontos seguem nulos, 1 nulos seguem pontos, 2 traçar caminho. Nulos criados, ou −Errc.
     */
    fun createNullsFromPath(layer: Long, pathKind: Int, a: Int, b: Int, mode: Int, loop: Boolean): Int {
        if (!ready || destroyed) return -1
        if (playing) pause()
        val made = engine.createNullsFromPath(layer, pathKind, a, b, mode, loop)
        if (made > 0) { refreshNow(); refreshDetail() }
        return made
    }

    fun clearPathDrivers(layer: Long, pathKind: Int, a: Int, b: Int): Boolean {
        val ok = engine.clearPathDrivers(layer, pathKind, a, b)
        if (ok) refreshNow()
        return ok
    }

    fun clearPathFollow(layer: Long): Boolean {
        val ok = engine.clearPathFollow(layer)
        if (ok) { refreshNow(); refreshDetail() }
        return ok
    }

    /** Engine::query_path_rig (9 floats: modo, tipo, a, b, vértice, progresso, laço, efeito, vértices vetoriais ligados). */
    fun pathRig(layer: Long): FloatArray? {
        val out = FloatArray(9)
        return if (engine.queryPathRig(layer, out) == 9) out else null
    }

    var autoTracing by mutableStateOf(false)
        private set

    /**
     * Auto-trace (Layer > Auto-trace): máscaras de um canal da camada. Decodifica fora da UI;
     * [done] recebe na UI o nº de máscaras (> 0) ou −Errc. A camada que as recebeu fica selecionada.
     */
    fun autoTrace(
        layer: Long, channel: Int, threshold: Float, tolerance: Float, minArea: Float, cornerRoundness: Float,
        workArea: Boolean, newLayer: Boolean, invert: Boolean, done: (Int) -> Unit,
    ) {
        if (!ready || destroyed || autoTracing) return
        if (playing) pause()
        val session = projectGeneration
        autoTracing = true
        enqueueLifecycle {
            var result = -1
            val target = LongArray(1)
            try {
                result = if (ready) engine.autoTrace(layer, channel, threshold, tolerance, minArea, cornerRoundness, workArea, newLayer, invert, target) else -1
            } catch (failure: Exception) {
                Log.w(TAG, "auto-trace failed", failure)
            } catch (failure: OutOfMemoryError) {
                result = -8 // aurea::Errc::OutOfMemory
            } finally {
                val made = result
                trackHandler.post {
                    if (destroyed) return@post
                    autoTracing = false
                    if (!ready || projectGeneration != session) return@post
                    refreshNow()
                    if (made > 0 && target[0] > 0L) { select(target[0]); refreshDetail() }
                    done(made)
                }
            }
        }
    }

    /** Queda do feather da máscara: 0 suave (gaussiana), 1 linear. */
    fun setMaskFalloff(mask: Int, falloff: Int) {
        val id = primary ?: return
        if (engine.setMaskFalloff(id, mask, falloff)) refreshMasks()
    }

    fun setMaskProps(mask: Int, op: Int, inverted: Boolean, feather: Float, expansion: Float, opacity: Float) {
        val id = primary ?: return
        engine.setMaskProps(id, mask, op, inverted, feather, expansion, opacity)
        refreshMasks()
    }

    fun deleteMask(mask: Int) {
        val id = primary ?: return
        if (engine.removeMask(id, mask)) {
            if (maskEdit == mask) { maskEdit = null; maskDrawing = false; maskPoint = -1 }
            val ofMask = { p: Int -> p == TrackProperty.MASK_PARAM || p == TrackProperty.MASK_PATH }
            if (selectedKeyframe?.second?.let { ofMask(it.property) && it.effectIndex == mask } == true) clearSelectedKeyframe()
            if (timelineFocus?.any { ofMask(it.property) && it.effectIndex == mask } == true) timelineFocus = null
            refreshNow()
        }
    }

    fun setMaskParam(mask: Int, param: Int, value: Float) {
        val id = primary ?: return
        engine.setMaskParam(id, mask, param, value)
        refreshNow()
    }

    fun toggleMaskParamKey(mask: Int, param: Int) {
        val id = primary ?: return
        engine.toggleMaskParamKey(id, mask, param)
        refreshNow()
    }

    fun toggleMaskKey(mask: Int) {
        val id = primary ?: return
        when (engine.toggleMaskPathKey(id, mask)) {
            1 -> showToast(appText(R.string.msg_keyframe_do_caminho_no_cabecote))
            0 -> showToast(appText(R.string.msg_keyframe_do_caminho_removido))
        }
        refreshNow()
    }

    /** Canto ↔ curva do ponto escolhido (a regra é do motor). */
    fun toggleMaskPointCurve(mask: Int, point: Int) {
        val id = primary ?: return
        engine.toggleMaskPointCurve(id, mask, point)
        refreshNow()
    }

    /** Rastreia a máscara no vídeo (0 posição, 1 posição + escala + giro). */
    fun trackMask(mask: Int, mode: Int) {
        val id = primary ?: return
        val row = layers.firstOrNull { it.id == id }
        if (row == null || row.kind != com.aurea.aurea.ui.theme.LayerType.Video.kind) {
            showToast(appText(R.string.msg_o_rastreio_de_mascara_precisa_de))
            return
        }
        if (maskTracking || tracking) return
        maskTracking = true
        showToast(appText(R.string.msg_rastreando_a_mascara))
        enqueueLifecycle {
            // Rastreio longo: fora do lifecycleLock (a main o usa nos callbacks de superfície).
            val r = if (ready) engine.trackMask(id, mask, mode) else -1
            trackHandler.post {
                if (destroyed) return@post
                maskTracking = false
                refreshNow()
                if (r >= 0) showToast(appText(R.string.msg_mascara_rastreada_em_quadros, r))
                else showToast(appText(R.string.msg_nao_deu_para_seguir_a_mascara))
            }
        }
    }

    fun setTrackMatte(matte: Long, mode: Int) {
        val id = primary ?: return
        if (!engine.setTrackMatte(id, matte, mode)) showToast(appText(R.string.msg_escolha_outra_camada_como_matte))
        refreshNow()
    }

    // --- Partículas ------------------------------------------------------------------------
    /** Parâmetros da camada de partículas escolhida (8, ver Engine::query_particles). */
    var particles by mutableStateOf<List<Float>?>(null)
        private set

    fun addParticles(preset: Int = 0): Long {
        val id = engine.addParticles(preset)
        if (id < 0) {
            errorMessage = appText(R.string.msg_nao_foi_possivel_criar_as_particulas, -id)
            return -1
        }
        refreshNow()
        select(id)
        return id
    }

    /** 0.4.1 (mockup "interface 03"): Elementos › Aurora — camada de ajuste com o efeito Aurora. */
    fun addAurora(): Long {
        val id = engine.addAurora()
        if (id < 0) {
            errorMessage = appText(R.string.msg_nao_foi_possivel_criar_a_camada_2, -id)
            return -1
        }
        refreshNow()
        select(id)
        return id
    }

    fun applyParticlePreset(preset: Int) {
        val id = primary ?: return
        engine.applyParticlePreset(id, preset)
        refreshNow()
    }

    /** Com keyframe, o valor vai para o keyframe do playhead (como nos efeitos). */
    fun setParticleParam(param: Int, value: Float) {
        val id = primary ?: return
        val d = detail ?: return
        if (particleKeyed(id, param)) {
            send { insertKeyframe(id, TrackProperty.PARTICLE_PARAM, NO_EFFECT, param, d.localFrame(playhead), value) }
        } else {
            engine.setParticleParam(id, param, value)
        }
        refreshDetail()
    }

    /** 8.2: {fonte, camada da textura, malha, asset da textura} da camada escolhida. */
    var particleLinks by mutableStateOf<List<Long>?>(null)
        private set
    /** 8.2: pontos das curvas ao longo da vida — [cor (pos,r,g,b)...], [tamanho (pos,×)...], [opacidade (pos,v)...]. */
    var particleCurves by mutableStateOf<List<List<Float>>>(listOf(emptyList(), emptyList(), emptyList()))
        private set

    private fun refreshParticleLinks(id: Long?) {
        if (id == null || particles == null) {
            particleLinks = null
            return
        }
        val links = LongArray(4)
        particleLinks = if (engine.queryParticleLinks(id, links)) links.toList() else null
        val buf = FloatArray(32)
        particleCurves = (0..2).map { kind ->
            val n = engine.queryParticleCurve(id, kind, buf)
            buf.copyOf(n * (if (kind == 0) 4 else 2)).toList()
        }
    }

    /** Camada que emite (Camada/Texto/Caminho/Malha); 0 = nenhuma. */
    fun setParticleSource(source: Long) {
        val id = primary ?: return
        if (!engine.setParticleSource(id, source)) showToast(appText(R.string.particular_msg_source_invalid))
        refreshNow()
    }

    /** Imagem da partícula de textura (uma camada de imagem); 0 = nenhuma. */
    fun setParticleTexture(imageLayer: Long) {
        val id = primary ?: return
        if (!engine.setParticleTexture(id, imageLayer)) showToast(appText(R.string.particular_msg_source_invalid))
        refreshNow()
    }

    /** Modelo 3D da partícula de malha; 0 = nenhum. */
    fun setParticleMesh(modelLayer: Long) {
        val id = primary ?: return
        if (!engine.setParticleMesh(id, modelLayer)) showToast(appText(R.string.particular_msg_source_invalid))
        refreshNow()
    }

    /** Curva ao longo da vida (`kind` 0 cor, 1 tamanho, 2 opacidade); lista vazia = volta às pontas. */
    fun setParticleLifeCurve(kind: Int, values: List<Float>) {
        val id = primary ?: return
        val per = if (kind == 0) 4 else 2
        engine.setParticleLifeCurve(id, kind, values.toFloatArray(), values.size / per)
        refreshDetail()
    }

    /** Losango de keyframe de um parâmetro do Aurea Particular. */
    fun toggleParticleKeyframe(param: Int) {
        val id = primary ?: return
        val d = detail ?: return
        val here = (keysForLayer(id) ?: emptyList()).filter {
            it.property == TrackProperty.PARTICLE_PARAM && it.paramIndex == param && it.time == d.localFrame(playhead)
        }
        group(if (here.isNotEmpty()) "remover keyframe" else "adicionar keyframe") {
            if (here.isNotEmpty()) {
                here.forEach { deleteKeyframe(id, it.property, it.effectIndex, it.paramIndex, it.time) }
            } else {
                insertKeyframe(id, TrackProperty.PARTICLE_PARAM, NO_EFFECT, param, d.localFrame(playhead),
                    particles?.getOrNull(param) ?: 0f)
            }
        }
    }

    /** Keyframe neste instante exatamente (para o losango cheio). */
    fun particleKeyHere(param: Int): Boolean {
        val id = primary ?: return false
        val d = detail ?: return false
        return (keysForLayer(id) ?: emptyList()).any {
            it.property == TrackProperty.PARTICLE_PARAM && it.paramIndex == param && it.time == d.localFrame(playhead)
        }
    }

    /** A trilha do parâmetro existe (animado em algum lugar da timeline). */
    fun particleKeyed(id: Long, param: Int): Boolean =
        (keysForLayer(id) ?: emptyList()).any {
            it.property == TrackProperty.PARTICLE_PARAM && it.paramIndex == param
        }

    fun queryMaterials(): List<FloatArray> {
        val id = primary ?: return emptyList()
        return engine.queryMaterials(id).asList().chunked(8).filter { it.size == 8 }.map { it.toFloatArray() }
    }

    fun setMaterialParameter(material: Int, param: Int, value: Float) {
        val id = primary ?: return
        if (!value.isFinite()) return
        // v76: a força da emissão (9) passa de 1 (até kMaterialEmissionMax = 20).
        // 10 em diante (material avançado): a faixa de cada canal é do motor (scene3d::kLobeRanges).
        engine.setMaterialParam(id, material, param, if (param >= 10) value else value.coerceIn(0f, if (param == 9) 20f else 1f))
        refreshNow()
    }

    fun toggleMaterialKeyframe(material: Int, param: Int, value: Float) {
        val id = primary ?: return
        val d = detail ?: return
        val here = (keysForLayer(id) ?: emptyList()).filter {
            it.property == TrackProperty.MATERIAL_PARAM && it.effectIndex == material && it.paramIndex == param && it.time == d.localFrame(playhead)
        }
        group("keyframe de material") {
            if (here.isEmpty()) insertKeyframe(id, TrackProperty.MATERIAL_PARAM, material, param, d.localFrame(playhead), value)
            else here.forEach { deleteKeyframe(id, it.property, it.effectIndex, it.paramIndex, it.time) }
        }
        refreshNow()
    }

    // --- Remapeamento de tempo -----------------------------------------------------------
    fun timeRemapCurrentSource(layer: Long): Double = engine.timeRemapCurrentSource(layer)

    fun enableManualTimeRemap() {
        val id = primary ?: return
        if (detail?.timeRemap != true) engine.setTimeRemap(id, true)
        refreshNow()
    }
    /** Rampa pronta (0 linear, 1 suave, 2 herói, 3 acelerar, 4 desacelerar, 5 congelar tudo, 6 ao contrário, 7 congelar aqui); −1 = sem rampa. */
    fun applySpeedRamp(preset: Int) {
        val id = primary ?: return
        if (preset < 0) engine.setTimeRemap(id, false) else engine.applySpeedRamp(id, preset)
        thumbnails.unalias(id)   // o tempo do pedaço mudou: a tira dele é outra
        refreshNow()
    }

    /** Momento da fonte em quadros da composição, na chave indicada. */
    fun setRemapSourceFrame(localFrame: Int, sourceFrame: Float) {
        val id = primary ?: return
        if (!engine.setTimeRemapValue(id, localFrame.toLong(), sourceFrame)) return
        refreshNow()
    }

    /** Manter o tom do áudio fora de 1× (velocidade ou curva de tempo). */
    fun setKeepPitch(on: Boolean) {
        val id = primary ?: return
        engine.setKeepPitch(id, on)
        refreshNow()
    }

    /** Ao contrário: espelha a curva de tempo no clipe (um passo de desfazer). */
    fun reverseRemap() {
        val id = primary ?: return
        if (!engine.reverseTimeRemap(id)) return
        thumbnails.unalias(id)
        refreshNow()
    }

    /** Chave do remapeamento tocada na faixa: o cabeçote vai até ela e ela fica escolhida (para a curva). */
    fun selectRemapKey(localFrame: Int) {
        val id = primary ?: return
        val d = detail ?: return
        seek(d.timelineFrame(localFrame))
        keysForLayer(id).orEmpty().firstOrNull { it.property == TrackProperty.TIME_REMAP && it.time == localFrame }
            ?.let { selectKeyframe(id, it) }
    }

    /** Suavidade da chave do cabeçote: 0 linear, 1 nos dois, 3 no início, 4 no fim. */
    fun setRemapEase(effectId: Int, mode: Int) {
        val id = primary ?: return
        send { setEffectParam(id, effectId, 1, mode.toFloat()) }
        refreshNow()
    }

    // --- Desfoque de movimento ---------------------------------------------------------
    var compMotionBlur by mutableStateOf(false)
        private set
    var shutterAngle by mutableStateOf(180f)
        private set
    var shutterPhase by mutableStateOf(-90f)
        private set
    var motionBlurSamples by mutableStateOf(16)
        private set
    var motionBlurAdaptiveLimit by mutableStateOf(128)
        private set
    var motionBlurPreviewSamples by mutableStateOf(16)
        private set
    /** 0.3.2: motion blur 3D rápido (vetores) da composição. */
    var motionBlurVector by mutableStateOf(false)
        private set

    fun setLayerMotionBlur(layer: Long, on: Boolean) {
        if (!ready) return
        engine.setMotionBlur(layer, on)
        refreshNow()
        showToast(if (on) appText(R.string.msg_desfoque_de_movimento_ligado) else appText(R.string.msg_desfoque_de_movimento_desligado))
    }

    // --- Rastreio de câmera 3D ------------------------------------------------------------
    /** Estado da análise (ver `camera_track_status`) e a mensagem do motor. */
    data class CameraTrackUi(
        val state: Int, val progress: Float, val frames: Int, val solved: Int, val tracks: Int, val points: Int,
        val errorPx: Float, val confidence: Float, val fovDeg: Float, val rotationOnly: Boolean, val cached: Boolean, val message: String,
        // 0.3.0: tipo de tomada (0 fixo, 1 zoom, 2 informado), método (1 típico, 2 tripé, 3 quase plana),
        // faixa de FOV, distorção da lente e o erro médio em px da FONTE (o "Average Error" do AE).
        val shotType: Int = 0, val method: Int = 0, val fovStart: Float = 0f, val fovEnd: Float = 0f, val fovMin: Float = 0f, val fovMax: Float = 0f,
        val k1: Float = 0f, val k2: Float = 0f, val lensSolved: Boolean = false, val k2Solved: Boolean = false, val averageErrorPx: Float = 0f,
    )
    var cameraTrack by mutableStateOf<CameraTrackUi?>(null)
        private set
    private var cameraTrackPoll: kotlinx.coroutines.Job? = null
    private var cameraTrackLayer: Long? = null
    val selectedCameraTrack get() = cameraTrack.takeIf { cameraTrackLayer == primary }
    var cameraMultiSelect by mutableStateOf(false)
    var cameraTargetMode by mutableStateOf(false)
    var cameraTarget by mutableStateOf<FloatArray?>(null)
    private val cameraTargetBuffer = FloatArray(64)
    var cameraGoodPointsOnly by mutableStateOf(true)
    var cameraPointSize by mutableStateOf(3f)
    var cameraContextMenu by mutableStateOf(false)
    var cameraSelectedCount by mutableIntStateOf(0)
        private set

    private fun readCameraTrack(): CameraTrackUi {
        val f = FloatArray(22)
        val msg = engine.cameraTrackStatus(f) ?: ""
        return CameraTrackUi(f[0].toInt(), f[1], f[2].toInt(), f[3].toInt(), f[4].toInt(), f[5].toInt(), f[6], f[7], f[8],
            f[9] > 0.5f, f[10] > 0.5f, msg, f[11].toInt(), f[12].toInt(), f[13], f[14], f[15], f[16], f[17], f[18],
            f[19] > 0.5f, f[20] > 0.5f, f[21])
    }

    /** Analisa a câmera do vídeo escolhido em segundo plano (0 rápido, 1 equilibrado, 2 alta). */
    fun startCameraTrack(mode: Int, motion: Int = 0, knownFov: Float = 0f, shotType: Int = 0, lens: Int = 0) {
        if (landmarkProgress != null) { showToast(appText(R.string.app_track_cancel_first)); return }
        val id = primary ?: return
        // 0.3.0: método (0 auto, 1 típico, 2 tripé, 3 cena quase plana), tipo de tomada e lente.
        if (!engine.startCameraTrack(id, mode, motion, knownFov, shotType, lens)) {
            errorMessage = appText(R.string.msg_nao_foi_possivel_analisar_esta_camada)
            return
        }
        cameraTrackPoll?.cancel()
        cameraTrackLayer = id
        cameraSelectedCount = 0
        cameraTrackPoll = viewModelScope.launch {
            while (true) {
                val st = readCameraTrack()
                cameraTrack = st
                if (st.state != 1) break
                kotlinx.coroutines.delay(150)
            }
        }
    }

    /** Pontos seguidos no quadro do cabeçote (x, y, estado, id, seleção, extra), em pixels da composição. */
    var cameraFeatures by mutableStateOf<FloatArray?>(null)
        private set
    private val featureBuf = FloatArray(6 * 1500)

    /** Chamado a cada atualização: mostra os pontos enquanto o painel de rastreio está aberto. */
    fun refreshCameraFeatures(show: Boolean) {
        if (show && primary != null && (cameraTrackLayer != primary || cameraTrack == null)) {
            if (engine.restoreCameraTrack(primary!!)) {
                cameraTrackLayer = primary
                cameraTrack = readCameraTrack()
                cameraSelectedCount = 0
            } else if (cameraTrack?.state != 1) {
                cameraTrackLayer = primary
                cameraTrack = null
            }
        }
        val st = cameraTrack
        if (!show || st == null || st.state != 2 || cameraTrackLayer != primary) {
            if (cameraFeatures != null) cameraFeatures = null
            return
        }
        val n = engine.cameraTrackDetails(playhead.toLong(), featureBuf)
        cameraFeatures = if (n > 0) featureBuf.copyOf(n * 6) else null
        val targetCount = engine.cameraTrackTarget(playhead.toLong(), cameraTargetBuffer)
        cameraTarget = if (targetCount > 0) cameraTargetBuffer.copyOf(targetCount * 2) else null
    }

    fun moveCameraTarget(x: Float, y: Float) {
        val p = cameraFeatures ?: return
        val nearby = p.indices.step(6).filter { p[it + 2] > 0f && (!cameraGoodPointsOnly || p[it + 2] >= .4f) }
            .sortedBy { (p[it] - x) * (p[it] - x) + (p[it + 1] - y) * (p[it + 1] - y) }.take(3)
        cameraSelectedCount = engine.selectCameraTrackPoints(nearby.map { p[it + 3].toInt() }.toIntArray())
        refreshCameraFeatures(true)
    }
    fun calibrateCamera(operation: Int, distance: Float = 100f) {
        if (!engine.calibrateCameraScene(operation, distance)) { showToast(appText(R.string.app_cam_calibrate_failed)); return }
        refreshNow(); refreshCameraFeatures(true); showToast(appText(R.string.app_cam_reference_updated))
    }
    fun placeTrackedModel(id: Long) {
        if (!engine.placeModelOnTrack(id)) { showToast(appText(R.string.app_cam_place_failed)); return }
        refreshNow(); showToast(appText(R.string.app_cam_model_placed))
    }

    fun selectCameraPoint(x: Float, y: Float, radius: Float) {
        pause()
        val points = cameraFeatures ?: return
        var best = -1; var distance = radius * radius
        for (i in points.indices step 6) {
            if (points[i + 2] <= 0f || (cameraGoodPointsOnly && points[i + 2] < 0.4f)) continue
            val d = (points[i] - x) * (points[i] - x) + (points[i + 1] - y) * (points[i + 1] - y)
            if (d < distance) { best = i; distance = d }
        }
        if (best >= 0) {
            val operation = if (!cameraMultiSelect) 0 else if (points[best + 4] > 0.5f) 2 else 1
            cameraSelectedCount = engine.selectCameraTrackPoints(intArrayOf(points[best + 3].toInt()), operation)
        } else if (!cameraMultiSelect) cameraSelectedCount = engine.selectCameraTrackPoints(intArrayOf())
        refreshCameraFeatures(true)
    }

    fun selectCameraPolygon(source: Long?, frame: Long, xy: FloatArray) {
        if (source == null || source != primary || frame != playhead.toLong() || selectedCameraTrack?.state != 2) return
        cameraSelectedCount = engine.selectCameraTrackPolygon(frame, xy, if (cameraMultiSelect) 1 else 0, cameraGoodPointsOnly)
        refreshCameraFeatures(true)
    }

    fun createCameraTrackObject(kind: Int) {
        val result = engine.createCameraTrackObject(kind)
        if (result < 0) { errorMessage = appText(R.string.msg_nao_foi_possivel_criar_a_camera, -result); return }
        cameraContextMenu = false
        refreshNow()
        refreshCameraFeatures(true)
    }

    fun refineCamera(remove: Boolean, motion: Int, fov: Float, shotType: Int = 0, lens: Int = 0) {
        if (!engine.refineCameraTrack(remove, motion, fov, shotType, lens)) { showToast(appText(R.string.app_cam_refine_failed)); return }
        cameraTrackPoll?.cancel(); cameraSelectedCount = 0
        cameraTrackPoll = viewModelScope.launch {
            while (true) { cameraTrack = readCameraTrack(); if (cameraTrack?.state != 1) break; kotlinx.coroutines.delay(150) }
        }
    }
    /** 0.3.0: "Distorção da lente" com o k1/k2 do solve: [redistort] false tira a distorção do vídeo, true aplica na CG. */
    fun addCameraLensEffect(redistort: Boolean) {
        // Remover: no vídeo rastreado. Aplicar: numa camada de ajuste no topo, que distorce
        // de novo o vídeo já corrigido e a CG por cima dele (o fluxo do AE).
        val layer = if (!redistort) cameraTrackLayer ?: primary ?: return else {
            val adj = engine.addNull(false)
            if (adj < 0) { showToast(appText(R.string.cam_lens_failed)); return }
            engine.setLayerAdjustment(adj, true)
            renameLayer(adj, appText(R.string.cam_lens_layer))
            adj
        }
        val id = engine.addCameraTrackLensEffect(layer, redistort)
        if (id < 0) { showToast(appText(R.string.cam_lens_failed)); return }
        refreshNow(); refreshDetail()
        showToast(appText(if (redistort) R.string.cam_lens_added_cg else R.string.cam_lens_added_video))
    }
    fun cancelCameraTrack() {
        engine.cancelCameraTrack()
        cameraTrack = readCameraTrack()
    }

    /** Cria a câmera rastreada e o Nulo de referência da cena. */
    fun applyCameraTrack() {
        val id = engine.applyCameraTrack()
        if (id < 0) {
            errorMessage = appText(R.string.msg_nao_foi_possivel_criar_a_camera, -id)
            return
        }
        refreshNow()
        select(id)
        showToast(appText(R.string.msg_camera_rastreada_criada_ligue_modelos_3d))
    }

    /** Curva de tempo da camada principal (ver `query_time_remap`); nulo = desligada. */
    var timeRemap by mutableStateOf<FloatArray?>(null)
        private set

    /** Ponto novo na curva de tempo (no valor que ela já tem). Devolve o índice. */
    fun remapInsert(localFrame: Long): Int {
        val id = primary ?: return -1
        val i = engine.editTimeRemapKey(id, -1, localFrame, 0f, -1)
        refreshNow()
        return i
    }

    fun remapMove(index: Int, localFrame: Long, sourceFrame: Float): Int {
        val id = primary ?: return -1
        val moved = engine.editTimeRemapKey(id, index, localFrame, sourceFrame, -1)
        refreshDetail()
        return moved
    }

    fun remapInterp(index: Int, interp: Int) {
        val id = primary ?: return
        val q = timeRemap ?: return
        if (index < 0 || index >= q[0].toInt()) return
        engine.editTimeRemapKey(id, index, q[5 + index * 7].toLong(), q[5 + index * 7 + 1], interp)
        refreshNow()
    }

    fun remapRemove(index: Int): Boolean {
        val id = primary ?: return false
        val ok = engine.removeTimeRemapKey(id, index)
        if (!ok) showToast(appText(R.string.msg_a_curva_precisa_de_pelo_menos))
        refreshNow()
        return ok
    }

    // --- Gráfico de velocidade (0.1.8) -----------------------------------------------
    /**
     * `query_speed_curve` da camada principal (vídeo/áudio): [0] amostras, [1] chaves,
     * [2..3] início/fim locais, [4] cabeçote local, [5] modo (0 constante, 1 curva,
     * 2 remapear), [6] velocidade no cabeçote, [7] quadro da fonte no cabeçote; depois
     * as amostras e as chaves (tempo local, ×, interpolação).
     */
    var speedCurve by mutableStateOf<FloatArray?>(null)
        private set

    /** Abas do painel de velocidade: 0 constante, 1 curva de velocidade, 2 remapear tempo. */
    fun setSpeedMode(mode: Int) {
        val id = primary ?: return
        val now = speedCurve?.getOrNull(5)?.toInt() ?: 0
        if (mode == now) return
        beginGesture("modo do tempo")
        when (mode) {
            0 -> {
                if (detail?.timeRemap == true) engine.setTimeRemap(id, false)
                engine.applySpeedCurve(id, 8)
            }
            1 -> {
                if (detail?.timeRemap == true) engine.setTimeRemap(id, false)
                if (detail?.speedAnimated != true) engine.applySpeedCurve(id, 0)
            }
            else -> engine.setTimeRemap(id, true)
        }
        endGesture()
        thumbnails.unalias(id)   // o tempo do pedaço mudou: a tira dele é outra
        refreshNow()
    }

    /** Curva pronta: 0 plana, 1 montagem, 2 herói, 3 bala, 4 entrada rápida, 5 saída rápida, 6 pulo, 7 suavizar. */
    fun applySpeedCurve(preset: Int) {
        val id = primary ?: return
        if (engine.applySpeedCurve(id, preset)) thumbnails.unalias(id)
        refreshNow()
    }

    /** Ponto novo na curva de velocidade (no valor que ela já tem). Devolve o índice. */
    fun speedKeyInsert(localFrame: Int): Int {
        val id = primary ?: return -1
        val i = engine.editSpeedKey(id, -1, localFrame.toLong(), 0f, -1)
        refreshNow()
        return i
    }

    /** Arrasto no gráfico (dentro de `beginGesture`/`endGesture`). */
    fun speedKeyMove(index: Int, localFrame: Int, speed: Float): Int {
        val id = primary ?: return -1
        val moved = engine.editSpeedKey(id, index, localFrame.toLong(), speed, -1)
        refreshDetail()
        return moved
    }

    fun speedKeyRemove(index: Int) {
        val id = primary ?: return
        if (engine.removeSpeedKey(id, index)) thumbnails.unalias(id)
        refreshNow()
    }

    // --- Fontes ---------------------------------------------------------------------------
    /** Uma fonte (arquivo) do aparelho ou importada. */
    data class FontItem(val family: String, val style: String, val weight: Int, val italic: Boolean, val path: String, val imported: Boolean,
                        /** Omega conteúdo (área 06): categoria (0 sem serifa … 4 mono) e escritas (bits do motor). */
                        val category: Int = 0, val scripts: Int = 1)

    var fonts by mutableStateOf<List<FontItem>>(emptyList())
        private set
    /** Fonte da camada de texto escolhida (família vazia = padrão do aparelho). */
    var textFont by mutableStateOf<FontItem?>(null)
        private set

    private fun parseFont(line: String): FontItem? {
        val p = line.split('\t')
        if (p.size < 6) return null
        return FontItem(p[0], p[1], p[2].toIntOrNull() ?: 400, p[3] == "1", p[4], p[5] == "1",
            p.getOrNull(6)?.toIntOrNull() ?: 0, p.getOrNull(7)?.toIntOrNull() ?: 1)
    }

    /** Lista as fontes (a varredura lê só os cabeçalhos; fora da thread de UI). */
    fun loadFonts() {
        if (fonts.isNotEmpty()) return
        viewModelScope.launch {
            val list = withContext(Dispatchers.IO) { engine.listFonts()?.let(::parseFonts) ?: emptyList() }
            fonts = list
        }
    }

    /**
     * 1.0.6: uma linha por face, 8 campos separados por TAB. Um nome de estilo
     * ou família com quebra de linha (fonte importada) partia a linha em duas:
     * a primeira se perdia e a segunda virava uma face fantasma (família vazia,
     * peso 0, caminho "1") — duas delas repetiam a chave da grade e fechavam o
     * navegador de fontes ("Key 1#|0|0 was already used", 2225). Os pedaços
     * voltam a ser uma linha só e o que não tem caminho de arquivo sai.
     */
    private fun parseFonts(text: String): List<FontItem> {
        val out = ArrayList<FontItem>()
        var pending: String? = null
        for (raw in text.split('\n')) {
            val line = (if (pending != null) "$pending $raw" else raw).replace('\r', ' ')
            if (line.isBlank()) { pending = null; continue }
            if (line.count { it == '\t' } < FONT_LINE_TABS) { pending = line; continue }
            pending = null
            val f = parseFont(line) ?: continue
            if (f.path.isBlank() || (!f.path.contains('/') && !f.path.contains('\\') && !f.path.startsWith("docs:"))) continue
            out += f.copy(family = f.family.trim(), style = f.style.trim())
        }
        return out
    }

    /** Estilo de parágrafo da camada de texto (ver `set_text_style`: 18 valores). */
    var textStyle by mutableStateOf<FloatArray?>(null)
        private set

    /** 0.4.6: texto dinâmico da camada de texto ({ligado, de, até, casas, separador, curva}). */
    var textDynamic by mutableStateOf<DoubleArray?>(null)
        private set

    /** 0.5.2: preenchimento com textura do texto (`set_text_texture`: 17 valores + há imagem). */
    var textTexture by mutableStateOf<FloatArray?>(null)
        private set

    /** Troca valores do preenchimento com textura (índice → valor) num passo só. */
    fun setTextTextureValues(changes: Map<Int, Float>) {
        val id = primary ?: return
        val v = (textTexture ?: return).copyOf()
        for ((k, x) in changes) if (k in 0 until 17) v[k] = x
        textTexture = v
        engine.setTextTexture(id, v.copyOf(17))
        refreshDetailSoon()
    }

    fun setTextDynamicValue(index: Int, value: Double) {
        val id = primary ?: return
        val v = (textDynamic ?: return).copyOf()
        v[index] = value
        textDynamic = v
        engine.setTextDynamic(id, v)
        refreshDetailSoon()
    }

    /** Troca vários valores seguidos a partir de [from] num passo só (a curva do contador). */
    fun setTextDynamicValues(from: Int, values: DoubleArray) {
        val id = primary ?: return
        val v = (textDynamic ?: return).copyOf()
        if (from + values.size > v.size) return
        values.copyInto(v, from)
        textDynamic = v
        engine.setTextDynamic(id, v)
        refreshDetailSoon()
    }

    /** Põe a marca (`{#}`, `{tc}`, `{t}`, `{f}`) no fim do texto e liga o modo dinâmico. */
    fun insertTextToken(token: String) {
        val id = primary ?: return
        val content = textDetail?.content ?: return
        val v = (textDynamic ?: return).copyOf()
        if (v[0] < .5) { v[0] = 1.0; textDynamic = v; engine.setTextDynamic(id, v) }
        setTextContent(if (content.isEmpty()) token else "$content $token")
    }

    fun setTextStyleValue(index: Int, value: Float) {
        val id = primary ?: return
        val v = (textStyle ?: return).copyOf()
        v[index] = value
        textStyle = v
        engine.setTextStyle(id, v)
        refreshDetailSoon()
    }

    /** Animadores da camada de texto (40 floats cada; ver `query_text_animators`). */
    var textAnimators by mutableStateOf<List<FloatArray>>(emptyList())
    /** Animadores de camada da escolhida (48 floats cada — Engine::kLayerAnimFloats). */
    var layerAnimators by mutableStateOf<List<FloatArray>>(emptyList())
    /** Comprimento do rastro do desfoque desta camada (× o obturador do projeto). */
    var layerMotionBlurLength by mutableStateOf(1f)
    /** Ajuste: 0 = todas abaixo, 1 = só a camada logo abaixo, 2 = só as escolhidas. */
    var adjustmentScope by mutableStateOf(0)
    /** Escopo 2: as camadas escolhidas (a lista marcada do app antigo). */
    var adjustmentTargets by mutableStateOf<Set<Long>>(emptySet())
    /** Grupo: câmera de fora alcança as camadas de dentro (−1 = não é grupo). */
    var groupCameraPassThrough by mutableStateOf(-1)
        private set
    /** "Aceita luzes" da camada (−1 = camada sem a opção). */
    var layerAcceptsLights by mutableStateOf(-1)
        private set

    fun applyTextPreset(preset: Int) {
        val id = primary ?: return
        typingHandler.removeCallbacks(applyText3d); text3dLazyPosted = false
        if (text3dPending) text3d?.let { pushText3D(id, it) }
        if (!engine.applyTextPreset(id, preset)) {
            showToast(appText(R.string.msg_animacao_de_texto_so_vale_para))
            return
        }
        refreshNow()
        refreshDetail()
    }

    /** 0.5.0: preset de texto no modelo do Motion; substitui a animação de texto da camada. */
    fun applyMotionTextPreset(preset: Int) {
        val id = primary ?: return
        typingHandler.removeCallbacks(applyText3d); text3dLazyPosted = false
        if (!engine.applyMotionTextPreset(id, preset)) {
            showToast(appText(R.string.msg_animacao_de_texto_so_vale_para))
            return
        }
        refreshNow()
        refreshDetail()
    }

    /** 0.4.4 Explodir texto: uma camada por letra (0), palavra (1) ou linha (2), no mesmo lugar. */
    fun explodeText(mode: Int) {
        val id = primary ?: return
        val made = engine.explodeText(id, mode)
        if (made <= 0) {
            showToast(appText(R.string.tx044_explode_fail))
            return
        }
        refreshNow()
        refreshDetail()
        showToast(appText(R.string.tx044_explode_done, made))
    }

    // =========================================================================
    // Presets (JSON do motor; arquivos em filesDir/presets/<tipo>/)
    // =========================================================================
    /** Criada no primeiro uso (8I): a abertura não lista as pastas de presets. */
    val presets by lazy { com.aurea.aurea.presets.PresetLibrary(app) }

    /**
     * JSON do preset `kind` a partir do que está na tela: a camada escolhida
     * (efeitos, texto, animação) ou as opções de legenda. Curva vem do painel
     * de curva ([curvePresetJson]). Nulo = nada a salvar.
     */
    fun capturePreset(kind: com.aurea.aurea.presets.PresetKind, name: String, parts: Int = 3): String? {
        return when (kind) {
            com.aurea.aurea.presets.PresetKind.Caption -> {
                val s = captions.settings
                engine.makeCaptionPreset(
                    name,
                    intArrayOf(
                        s.mode, s.maxWords, s.maxChars, s.maxLines, s.style,
                        if (s.highlight) 1 else 0, if (s.uppercase) 1 else 0, if (s.breakOnPause) 1 else 0, if (s.removeFillers) 1 else 0,
                    ),
                    floatArrayOf(s.pauseSec, s.posY, s.sizeFrac, s.highlightColor[0], s.highlightColor[1], s.highlightColor[2]),
                )
            }
            com.aurea.aurea.presets.PresetKind.Curve -> null
            else -> primary?.let { engine.savePreset(it, kind.id, name, parts) }
        }
    }

    fun curvePresetJson(name: String, interp: Int, x1: Float, y1: Float, x2: Float, y2: Float, power: Int = 1): String? =
        engine.makeCurvePreset(name, interp, x1, y1, x2, y2, power)

    /** [interp, x1, y1, x2, y2] do preset de curva; nulo = inválido. */
    fun curveOfPreset(e: com.aurea.aurea.presets.PresetEntry): FloatArray? = presets.jsonOf(e)?.let { engine.parseCurvePreset(it) }

    fun savePreset(kind: com.aurea.aurea.presets.PresetKind, name: String, json: String?): Boolean {
        if (json == null) {
            showToast(
                when (kind) {
                    com.aurea.aurea.presets.PresetKind.Effects -> appText(R.string.msg_esta_camada_nao_tem_efeitos)
                    com.aurea.aurea.presets.PresetKind.Text -> appText(R.string.msg_so_camada_de_texto_tem_estilo)
                    com.aurea.aurea.presets.PresetKind.Animation -> appText(R.string.msg_esta_camada_nao_tem_keyframes_de)
                    com.aurea.aurea.presets.PresetKind.Curve -> appText(R.string.msg_toque_num_keyframe_com_o_seguinte)
                    else -> appText(R.string.msg_nada_para_salvar)
                },
            )
            return false
        }
        val e = presets.save(kind, name, json)
        showToast(if (e != null) appText(R.string.msg_preset_salvo, e.name) else appText(R.string.msg_nao_foi_possivel_salvar_o_preset))
        return e != null
    }

    /** Aba com que o painel de presets abre na próxima vez (ex.: "Meus presets" dos efeitos). */
    var presetsOpenSearch: String? = null
    var presetsOpenKind by mutableStateOf<com.aurea.aurea.presets.PresetKind?>(null)

    /**
     * Salva UM efeito da camada (parâmetros + keyframes) como preset do
     * usuário: aparece em Presets › Efeitos e se aplica em qualquer camada.
     */
    fun saveEffectPreset(effectId: Int, name: String): Boolean {
        val id = primary ?: return false
        val json = engine.saveEffectPreset(id, effectId, name)?.takeIf { it.isNotEmpty() }
        return savePreset(com.aurea.aurea.presets.PresetKind.Effects, name, json)
    }

    /**
     * Importa efeitos de um projeto/elemento da referência (.xml, .amproj,
     * .zip): o motor converte só o que tem equivalente no Aurea (o resto vira
     * aviso, nunca erro), o resultado entra na biblioteca como preset de
     * efeitos e, com uma camada escolhida, já é aplicado nela.
     */
    fun importAlightMotion(bytes: ByteArray) {
        val envelope = runCatching { org.json.JSONObject(engine.importAlightMotion(bytes)) }.getOrNull()
        val error = envelope?.optString("error").orEmpty()
        val preset = envelope?.optString("preset").orEmpty()
        val mapped = envelope?.optInt("mapped") ?: 0
        if (envelope == null || error.isNotEmpty() || preset.isEmpty() || mapped == 0) {
            showToast(appText(R.string.am_import_failed, if (error.isEmpty()) appText(R.string.am_import_nothing) else EngineText.reason(storeApp, error)))
            return
        }
        val skipped = envelope.optJSONArray("skipped")?.length() ?: 0
        val warnings = envelope.optJSONArray("warnings")?.length() ?: 0
        if (skipped > 0 || warnings > 0) {
            showToast(appText(R.string.am_import_lossless_required))
            return
        }
        val base = envelope.optString("name").ifBlank { appText(R.string.l33_import_preset_default) }
        val name = com.aurea.aurea.presets.importedPresetName(base, { appText(R.string.l33_import_preset_name, it) }) {
            presets.exists(com.aurea.aurea.presets.PresetKind.Effects, it)
        }
        val entry = presets.save(com.aurea.aurea.presets.PresetKind.Effects, name, preset)
        if (entry == null) {
            showToast(appText(R.string.msg_nao_foi_possivel_salvar_o_preset))
            return
        }
        if (primary != null) applyPreset(entry)
        showToast(
            if (skipped > 0) appText(R.string.am_import_done_skipped, mapped, skipped, entry.name)
            else appText(R.string.am_import_done, mapped, entry.name),
        )
    }

    fun deletePreset(e: com.aurea.aurea.presets.PresetEntry) {
        showToast(if (presets.delete(e)) appText(R.string.msg_preset_apagado, e.name) else appText(R.string.msg_nao_foi_possivel_apagar))
    }

    /**
     * Aplica um preset de camada (efeitos, texto, animação: um passo de
     * desfazer) ou de legenda (opções da geração; refaz as legendas que já
     * existem). Curva é aplicada pelo painel de curva, no keyframe escolhido.
     * `stretch` = a animação ocupa do cabeçote até o fim da camada.
     */
    fun applyPreset(e: com.aurea.aurea.presets.PresetEntry, stretch: Boolean = false): Boolean {
        when (e.kind) {
            com.aurea.aurea.presets.PresetKind.Curve -> return false
            com.aurea.aurea.presets.PresetKind.Caption -> {
                val json = presets.jsonOf(e)
                val v = json?.let { engine.parseCaptionPreset(it) }
                if (v == null || v.size < 15) {
                    showToast(appText(R.string.msg_preset_de_legenda_invalido))
                    return false
                }
                // 0.4.6: o bloco "caption" inteiro (com a aparência própria), validado acima pelo motor.
                val block = runCatching { org.json.JSONObject(json).optJSONObject("caption")?.toString() }.getOrNull()
                captions.settings = com.aurea.aurea.captions.CaptionSettings.fromJson(block ?: "{}")
                val id = primary
                if (id != null && captions.layer == id && captions.captionCount > 0 && captions.words.isNotEmpty()) {
                    captions.generate()
                    showToast(appText(R.string.msg_legendas_refeitas_com, e.name))
                } else {
                    showToast(appText(R.string.msg_estilo_de_legenda_escolhido, e.name))
                }
            }
            else -> {
                val id = primary ?: return false
                val native = e.textPreset
                if (native != null) {
                    if (!engine.applyTextPreset(id, native)) {
                        showToast(appText(R.string.msg_animacao_de_texto_so_vale_para))
                        return false
                    }
                } else {
                    val json = presets.jsonOf(e) ?: run {
                        showToast(appText(R.string.msg_arquivo_do_preset_nao_encontrado))
                        return false
                    }
                    var duration = 0L
                    if (stretch && e.kind == com.aurea.aurea.presets.PresetKind.Animation) {
                        layers.firstOrNull { it.id == id }?.let { l ->
                            val from = if (playhead >= l.startFrame && playhead < l.endFrame) playhead else l.startFrame
                            duration = (l.endFrame - from - 1).coerceAtLeast(1).toLong()
                        }
                    }
                    val err = engine.applyPreset(id, json, duration)
                    if (err != null) {
                        showToast(appText(R.string.msg_preset_nao_aplicado, EngineText.reason(storeApp, err)))
                        return false
                    }
                }
                refreshNow()
                refreshDetail()
                showToast(appText(R.string.msg_aplicado, e.name))
            }
        }
        presets.markUsed(e)
        return true
    }

    fun addTextAnimator(props: Int) {
        val id = primary ?: return
        if (engine.addTextAnimator(id, props) < 0) {
            showToast(appText(R.string.app_text_anim_add_failed))
            return
        }
        refreshNow()
        refreshDetail()
    }

    fun removeTextAnimator(index: Int) {
        val id = primary ?: return
        engine.removeTextAnimator(id, index)
        clearSelectedKeyframe()
        timelineFocus = null
        refreshNow()
    }

    fun duplicateTextAnimator(index: Int) {
        val id = primary ?: return
        if (engine.duplicateTextAnimator(id, index) < 0) showToast(appText(R.string.app_text_anim_add_failed))
        clearSelectedKeyframe()
        timelineFocus = null
        refreshNow()
    }

    fun moveTextAnimator(from: Int, to: Int) {
        val id = primary ?: return
        if (!engine.moveTextAnimator(id, from, to)) return
        clearSelectedKeyframe()
        timelineFocus = null
        refreshNow()
    }

    /** Ajuste não animável (0..6, cores 28..35) do animador. */
    fun setTextAnimatorValues(index: Int, values: Map<Int, Float>) {
        val id = primary ?: return
        val v = textAnimators.getOrNull(index)?.copyOf() ?: return
        values.forEach { (k, x) -> v[k] = x }
        engine.setTextAnimator(id, index, v)
        refreshDetail()
    }

    // Agrupamento, modo e forma não entram em `textAnimators`: quem lê os campos redesenha por esta revisão.
    private var textAnimatorFieldsRevision by mutableIntStateOf(0)

    // --- Animações prontas de texto (1.1.5, text/TextMotion.hpp) ---
    var textMotionClipboard by mutableStateOf(false)
        private set
    fun textMotionCatalog(): FloatArray = engine.textMotionCatalog()
    fun textMotionSample(motion: Int, progress: Float, out: FloatArray): Boolean = engine.textMotionSample(motion, progress, out)
    /** Aplica a animação; [replace] >= 0 troca a desse animador no mesmo passo de desfazer. */
    fun applyTextMotion(motion: Int, replace: Int = -1): Int {
        val id = primary ?: return -1
        if (playing) pause()
        val index = engine.applyTextMotion(id, motion, replace)
        if (index < 0) showToast(appText(R.string.app_text_anim_add_failed)) else textMotionsChanged()
        return index
    }
    fun resetTextMotion(index: Int) { primary?.let { if (engine.resetTextMotion(it, index)) textMotionsChanged() } }
    /** Copia uma animação, ou todas com [index] < 0. */
    fun copyTextMotions(index: Int = -1): Int = (primary?.let { engine.copyTextMotions(it, index) } ?: 0).also { textMotionClipboard = engine.hasTextMotionClipboard() }
    fun pasteTextMotions() {
        val id = primary ?: return
        if (engine.pasteTextMotions(id) > 0) textMotionsChanged() else showToast(appText(R.string.app_text_anim_add_failed))
    }
    private fun textMotionsChanged() {
        clearSelectedKeyframe()
        textAnimatorFieldsRevision++
        refreshNow()
        refreshDetail()
    }

    fun textAnimatorFields(index: Int): FloatArray? =
        primary?.takeIf { textAnimatorFieldsRevision >= 0 }?.let { engine.textAnimatorFields(it, index) }
    fun setTextAnimatorField(index: Int, field: Int, value: Float) {
        val id = primary ?: return
        if (engine.setTextAnimatorField(id, index, field, value)) {
            textAnimatorFieldsRevision++
            refreshNow()
        }
    }
    /** Valor no cabeçote e estado (1 animado, 2 keyframe aqui, 4 expressão). */
    /**
     * O valor da propriedade do animador no cabeçote e as flags do ◆. 1.2.0.1:
     * lê a revisão dos animadores e o cabeçote como estado do Compose — sem
     * isso a linha da semente (sem régua própria) mostrava o valor velho depois
     * de gravar ou sortear, e o ◆ não acompanhava o cabeçote.
     */
    fun textAnimValue(index: Int, key: Int): FloatArray =
        primary?.takeIf { textAnimatorFieldsRevision >= 0 && playhead >= Int.MIN_VALUE }
            ?.let { engine.textAnimValues(it, index, intArrayOf(key)) }?.takeIf { it.size == 2 } ?: floatArrayOf(0f, 0f)
    fun addTextSelector(index: Int, type: Int) {
        val id = primary ?: return
        if (engine.addTextSelector(id, index, type) >= 0) refreshNow()
    }
    fun removeTextSelector(index: Int, selector: Int) {
        val id = primary ?: return
        if (engine.removeTextSelector(id, index, selector)) refreshNow()
    }
    fun setTextAnimParam(index: Int, param: Int, value: Float) {
        val id = primary ?: return
        engine.setTextAnimParam(id, index, param, value)
        textAnimatorFieldsRevision++
        refreshNow()
    }

    fun toggleTextAnimKey(index: Int, param: Int) {
        val id = primary ?: return
        engine.toggleTextAnimKey(id, index, param)
        textAnimatorFieldsRevision++
        refreshNow()
    }

    // --- Animadores de camada -------------------------------------------------

    fun addLayerAnimator() {
        val id = primary ?: return
        if (engine.addLayerAnimator(id) < 0) {
            showToast(appText(R.string.app_layer_anim_add_failed))
            return
        }
        refreshNow()
        refreshDetail()
    }

    fun removeLayerAnimator(index: Int) {
        val id = primary ?: return
        engine.removeLayerAnimator(id, index)
        refreshNow()
        refreshDetail()
    }

    /** Ajuste não animável (0..5) do animador de camada. */
    fun setLayerAnimatorValues(index: Int, values: Map<Int, Float>) {
        val id = primary ?: return
        val v = layerAnimators.getOrNull(index)?.copyOf() ?: return
        values.forEach { (k, x) -> v[k] = x }
        engine.setLayerAnimator(id, index, v)
        refreshNow()
        refreshDetail()
    }

    /** Nova semente do wiggle: outro movimento aleatório, mesma amplitude. */
    fun rerollLayerAnimator(index: Int) {
        val seed = (1..999_999).random().toFloat()
        setLayerAnimatorValues(index, mapOf(5 to seed))
    }

    fun setLayerAnimParam(index: Int, param: Int, value: Float) {
        val id = primary ?: return
        engine.setLayerAnimParam(id, index, param, value)
        refreshNow()
    }

    fun toggleLayerAnimKey(index: Int, param: Int) {
        val id = primary ?: return
        engine.toggleLayerAnimKey(id, index, param)
        refreshNow()
        refreshDetail()
    }

    fun copyLayerAnimators() {
        val id = primary ?: return
        val n = engine.copyLayerAnimators(id)
        showToast(appText(if (n > 0) R.string.app_layer_anim_copied else R.string.app_layer_anim_none))
    }

    fun pasteLayerAnimators() {
        val ids = selection.ifEmpty { listOfNotNull(primary) }
        if (ids.isEmpty()) return
        if (engine.pasteLayerAnimators(ids.toLongArray()) == 0) {
            showToast(appText(R.string.app_layer_anim_paste_failed))
            return
        }
        refreshNow()
        refreshDetail()
    }

    fun hasLayerAnimatorClipboard(): Boolean = engine.layerAnimatorClipboard() > 0

    fun changeLayerMotionBlurLength(factor: Float) {
        val id = primary ?: return
        engine.setLayerMotionBlurLength(id, factor)
        refreshDetail()
    }

    fun changeAdjustmentScope(scope: Int) {
        val id = primary ?: return
        engine.setAdjustmentScope(id, scope)
        refreshNow()
        refreshDetail()
    }

    /** Escopo 2: marca/desmarca uma camada da lista do ajuste (um passo de desfazer). */
    fun toggleAdjustmentTarget(target: Long) {
        val id = primary ?: return
        engine.setAdjustmentTarget(id, target, target !in adjustmentTargets)
        refreshNow()
        refreshDetail()
    }

    /** Presets do efeito (pares id → nome do motor), guardados por tipo. */
    fun effectPresets(typeId: Int): List<Pair<String, String>> = effectPresetCache.getOrPut(typeId) { engine.effectPresets(typeId) }

    /** Aplica o preset [preset] ao efeito: todos os valores num passo de desfazer. */
    /** Headbop (0.5.2): o motor gravou a análise/tap/keyframes (um passo de desfazer); relê o cartão. */
    fun headbopEdited() {
        refreshNow()
        refreshDetail()
    }

    fun applyEffectPreset(effectId: Int, preset: Int) {
        val id = primary ?: return
        if (engine.applyEffectPreset(id, effectId, preset)) {
            refreshNow()
            refreshDetail()
        }
    }

    // Omega efeitos (navegador): adicionar o efeito JÁ com uma variação. Par do
    // AureaModel.swift (`addEffectWithPreset`).
    /**
     * Adiciona o efeito [typeId] às camadas escolhidas (destravadas) e aplica a
     * variação [preset] (índice em [effectPresets]) no efeito NOVO de cada uma,
     * tudo num passo de desfazer. [preset] < 0 = só o efeito ([addEffect]).
     *
     * A consulta dos efeitos esvazia a fila do motor antes de ler a pilha.
     */
    fun addEffectWithPreset(typeId: Int, preset: Int) {
        val selected = editingSelection
        val ids = editingLayers.filter { it.id in selected && !it.locked }.map { it.id }
        if (ids.isEmpty()) {
            showToast(appText(if (selected.isEmpty()) R.string.edt_cmd_select_layer else R.string.sh_layers_locked_unlock_to_edit))
            return
        }
        if (preset < 0 || com.aurea.aurea.effects.HyperEffectGate.locked(typeId)) {
            addEffect(typeId, ids)
            return
        }
        if (destroyed || !ready) return
        val before = ids.associateWith { omegaEffectIdsOfType(it, typeId) }
        beginGesture("adicionar efeito")
        try {
            addEffect(typeId, ids)
            ids.forEach { layer ->
                val added = (omegaEffectIdsOfType(layer, typeId) - before[layer].orEmpty()).lastOrNull()
                if (added != null) engine.applyEffectPreset(layer, added, preset)
            }
        } finally {
            endGesture()
        }
        refreshDetail()
    }

    /** Os efeitos do tipo [typeId] na camada [layer], na ordem da pilha (leitura direta do motor). */
    private fun omegaEffectIdsOfType(layer: Long, typeId: Int): Set<Int> {
        val n = engine.queryLayerEffects(layer, rowBuffer, 64, textBlob)
        return (0 until max(0, n)).map { LayerEffect.read(rowBuffer, it, textBlob) }
            .filter { it.typeId == typeId }.mapTo(LinkedHashSet()) { it.effectId }
    }

    // --- Correção de cor no modo de edição (0.3.0, engine/src/engine/EngineColor.cpp) ---
    /**
     * A "Correção de cor" com o papel [role] (1 Filtro, 2 Ajustar) na camada
     * escolhida: a que existe ou uma nova (o motor decide a ordem). Nulo = sem
     * camada ou o motor recusou (travada, pilha cheia).
     */
    fun colorGradeFor(role: Int): Int? {
        val id = primary ?: return null
        val effectId = engine.ensureColorGrade(id, role)
        if (effectId < 0) return null
        if (effects.none { it.effectId == effectId }) { refreshNow(); refreshDetail() }
        return effectId
    }

    fun moveColorNode(effectId: Int, direction: Int) {
        val layer = primary ?: return
        val count = engine.queryLayerEffects(layer, rowBuffer, 64, textBlob)
        val all = List(max(0, count)) { LayerEffect.read(rowBuffer, it, textBlob) }
        val nodes = all.filter { it.typeId == com.aurea.aurea.editor.panels.effectTypeId("aurea.color.grade") }
        val current = nodes.indexOfFirst { it.effectId == effectId }
        val target = nodes.getOrNull(current + direction) ?: return
        if (current >= 0) reorderEffect(effectId, all.indexOfFirst { it.effectId == target.effectId })
    }

    /** O look [look] (−1 = nenhum) no Filtro [effectId]: um passo de desfazer. */
    fun applyColorLook(effectId: Int, look: Int) {
        val id = primary ?: return
        if (engine.applyColorLook(id, effectId, look)) { refreshNow(); refreshDetail() }
    }

    /** Todos os ajustes de cor ao padrão (menos a intensidade). */
    fun resetColorGrade(effectId: Int) {
        val id = primary ?: return
        if (engine.resetColorGrade(id, effectId)) { refreshNow(); refreshDetail() }
    }

    /** Miniaturas dos looks sobre o quadro do cabeçote (a 0 é o quadro sem look). Nulo = ocupado. */
    fun colorLookThumbnails(maxDim: Int): List<Bitmap>? {
        val generation = projectGeneration
        val cap = maxDim * maxDim * 4 * 16
        val buf = directBuffer(cap)
        val size = IntArray(3)
        if (!engine.renderColorLooks(maxDim, buf, size) || projectGeneration != generation) return null
        val (w, h, n) = Triple(size[0], size[1], size[2])
        if (w <= 0 || h <= 0 || n <= 0) return null
        val bytes = w * h * 4
        return List(n) { k ->
            val pixels = IntArray(w * h)
            for (i in 0 until w * h) {
                val o = k * bytes + i * 4
                val r = buf.get(o).toInt() and 0xff; val g = buf.get(o + 1).toInt() and 0xff
                val b = buf.get(o + 2).toInt() and 0xff; val a = buf.get(o + 3).toInt() and 0xff
                pixels[i] = (a shl 24) or (r shl 16) or (g shl 8) or b
            }
            Bitmap.createBitmap(pixels, w, h, Bitmap.Config.ARGB_8888)
        }
    }

    /** Os scopes do quadro do cabeçote (engine Scopes). Nulo = sem quadro. */
    class Scopes(val width: Int, val height: Int, val columns: Int, val histogram: IntArray,
                 val waveform: ShortArray, val parade: ShortArray, val vectorscope: ShortArray)
    fun colorScopes(maxDim: Int): Scopes? {
        val columns = maxDim.coerceIn(32, 256)
        val histogram = IntArray(1024)
        val waveform = ShortArray(columns * 128)
        val parade = ShortArray(columns * 128 * 3)
        val vectorscope = ShortArray(128 * 128)
        val size = IntArray(3)
        if (!engine.computeScopes(maxDim, histogram, waveform, parade, vectorscope, size)) return null
        return Scopes(size[0], size[1], size[2], histogram, waveform, parade, vectorscope)
    }

    /** Roto Brush (editor/RotoPaint.kt): depois de traço/desfazer no motor. */
    fun rotoChanged() {
        refreshNow()
        refreshDetail()
    }

    /**
     * "Remover fundo" (0.4.5, editor/BgRemove.kt): o efeito na camada de vídeo/imagem
     * (o que já existe ou um novo, com desfazer) e, no vídeo, a análise do clipe já
     * começa no motor. O cartão do efeito abre no painel Efeitos.
     */
    fun removeBackground(layer: Long): Boolean {
        if (playing) pause()
        if (primary != layer) select(layer, openOptions = false)
        val effectId = engine.bgRemoveApply(layer)
        if (effectId < 0) {
            showToast(appText(R.string.bg_remove_failed))
            return false
        }
        pendingEffectFocus = EffectFocusRequest(layer, com.aurea.aurea.editor.panels.BG_REMOVE_TYPE_ID, emptySet())
        refreshNow()
        refreshDetail()
        return true
    }

    /** Alternar grupo: um grupo escolhido desagrupa; senão as escolhidas viram grupo. */
    fun toggleGroup(ids: Collection<Long> = editingSelection) {
        val only = ids.singleOrNull()
        if (only != null && layers.firstOrNull { it.id == only }?.let { com.aurea.aurea.ui.theme.LayerType.of(it.kind) } == com.aurea.aurea.ui.theme.LayerType.Group) ungroupPrecomp(only)
        else precompose(ids)
    }

    fun changeGroupCameraPassThrough(on: Boolean) {
        val id = primary ?: return
        if (engine.setGroupCameraPassThrough(id, on)) {
            showToast(appText(if (on) R.string.app_group_camera_reaches else R.string.app_group_camera_sealed))
        }
        refreshNow()
        refreshDetail()
    }

    fun changeLayerAcceptsLights(on: Boolean) {
        val id = primary ?: return
        engine.setLayerAcceptsLights(id, on)
        refreshNow()
        refreshDetail()
    }

    /** Imagem ou vídeo vira objeto da cena: sombra, reflexo e profundidade de verdade. */
    fun layerTo3DObject(id: Long, name: String) {
        val image = layers.firstOrNull { it.id == id }?.kind == com.aurea.aurea.ui.theme.LayerType.Image.kind
        val source = if (image) engine.layerSourcePath(id)?.takeIf { it.isNotEmpty() } else null
        if (source == null || !acceptsImport()) { finishLayerTo3D(engine.layerTo3dObject(id, name)); return }
        busyMessage = appText(R.string.image3d_creating)
        launchImport {
            // Imagem com transparência: a silhueta vira o objeto. A placa (sem alfa) fica para a opaca.
            val made = withContext(Dispatchers.IO) {
                val uri = if (source.contains("://")) Uri.parse(source) else Uri.fromFile(File(source))
                val file = saveShapeImage(uri)?.takeIf { it.extension == "png" }
                file?.let { engine.layerToImage3d(id, it.absolutePath, name) } ?: -1L
            }
            busyMessage = null
            finishLayerTo3D(if (made >= 0) made else engine.layerTo3dObject(id, name))
        }
    }

    private fun finishLayerTo3D(made: Long) {
        if (made < 0) { showToast(appText(R.string.layer_to_3d_failed)); return }
        refreshNow()
        select(made)
    }

    fun changeLayer3D(on: Boolean) {
        val id = primary ?: return
        if (engine.setLayer3D(id, on)) { refreshNow(); refreshDetail() }
    }

    /** Liga ou desliga o 3D de uma camada qualquer (o símbolo dela no cabeçalho da linha do tempo). */
    fun setLayer3D(layer: Long, on: Boolean) {
        if (!ready) return
        if (engine.setLayer3D(layer, on)) { refreshNow(); refreshDetail() }
    }

    fun enableLayer3D() {
        val id = primary ?: return
        if (engine.enableLayer3D(id)) {
            refreshNow()
            refreshDetail()
        }
    }

    /** Põe as camadas escolhidas (ou [layer]) dentro do grupo [group]. */
    fun addToGroup(group: Long, layers: Collection<Long> = selection.ifEmpty { listOfNotNull(primary) }) {
        val ids = layers.filter { it != group }
        if (ids.isEmpty()) return
        val why = engine.addLayersToGroup(ids.toLongArray(), group)
        if (why != null) {
            errorMessage = appText(R.string.app_group_add_failed, EngineText.reason(storeApp, why))
            return
        }
        selection = LinkedHashSet()
        refreshNow()
        select(group)
    }

    /** Dentro de um grupo aberto: tira a camada dele (a timeline volta para fora). */
    fun removeFromGroup(layer: Long) {
        val why = engine.removeLayerFromGroup(layer)
        if (why != null) {
            errorMessage = appText(R.string.app_group_remove_failed, EngineText.reason(storeApp, why))
            return
        }
        selection = LinkedHashSet()
        refreshNow()   // a timeline voltou para fora: refreshModel vê a troca de composição
        // Bug #6: a camada que saiu fica escolhida (o motor já a escolheu).
        adoptEngineSelection()
    }

    // =========================================================================
    // Expressões
    // =========================================================================

    /**
     * Propriedade aberta na folha de expressão. [tracks] = as trilhas que
     * recebem o MESMO texto (Posição = X e Y: a expressão é vetorial e cada
     * trilha pega o seu componente). [scale] converte a unidade guardada para a
     * mostrada (opacidade/escala/volume: ×100).
     */
    data class ExpressionTarget(val layer: Long, val label: String, val tracks: List<TrackKey>, val scale: Float = 1f, val unit: String = "")

    /** Folha aberta (nulo = fechada). */
    var expressionTarget by mutableStateOf<ExpressionTarget?>(null)
        private set

    /** Trilhas com expressão na camada principal (o "=" das linhas). */
    var expressions by mutableStateOf<List<ExpressionRow>>(emptyList())
        private set

    fun openExpression(label: String, tracks: List<TrackKey>, scale: Float = 1f, unit: String = "") {
        val id = primary ?: return
        if (tracks.isEmpty()) return
        expressionTarget = ExpressionTarget(id, label, tracks, scale, unit)
    }

    fun closeExpression() {
        expressionTarget = null
    }

    /** Estado da 1ª trilha do alvo, avaliada no playhead agora. */
    fun expressionInfo(t: ExpressionTarget): ExpressionInfo? = engine.queryExpression(t.layer, t.tracks.first())

    /** Valor resultante (unidade mostrada) de cada trilha do alvo, no playhead. */
    fun expressionValues(t: ExpressionTarget): List<Float> =
        t.tracks.map { k -> (engine.queryExpression(t.layer, k)?.value ?: 0f) * t.scale }

    /**
     * Grava o texto em todas as trilhas do alvo (o motor faz UM passo de
     * desfazer). Vazio remove. Nulo = o motor recusou (propriedade inválida).
     */
    fun applyExpression(t: ExpressionTarget, source: String): ExpressionDiag? {
        val d = engine.setExpression(t.layer, t.tracks, source)
        refreshModel()
        refreshNow()
        return d
    }

    fun setExpressionEnabled(t: ExpressionTarget, enabled: Boolean) {
        engine.setExpressionEnabled(t.layer, t.tracks, enabled)
        refreshModel()
        refreshNow()
    }

    /** Só a sintaxe (enquanto digita). */
    fun checkExpressionSyntax(source: String): ExpressionDiag = engine.checkExpressionSyntax(source)

    /** O "=" de uma linha: alguma das [tracks] tem expressão? (erro > ligada > desligada). */
    fun expressionLook(tracks: List<TrackKey>): ExpressionLook {
        var look = ExpressionLook.None
        for (r in expressions) {
            if (r.key !in tracks) continue
            if (r.hasError && r.enabled) return ExpressionLook.Error
            look = if (r.enabled) ExpressionLook.On else if (look == ExpressionLook.None) ExpressionLook.Off else look
        }
        return look
    }

    fun setTextStyleValues(values: Map<Int, Float>) {
        val id = primary ?: return
        val v = (textStyle ?: return).copyOf()
        values.forEach { (k, x) -> v[k] = x }
        textStyle = v
        engine.setTextStyle(id, v)
        refreshDetailSoon()
    }

    /** Trecho [start, end) do texto (índices do Kotlin, UTF-16) → caracteres do motor. */
    private fun cpRange(start: Int, end: Int): Pair<Int, Int>? {
        val c = textDetail?.content ?: return null
        val s = start.coerceIn(0, c.length)
        val e = end.coerceIn(0, c.length)
        if (e <= s) return null
        return c.codePointCount(0, s) to c.codePointCount(0, e)
    }

    fun setTextSpan(start: Int, end: Int, color: FloatArray?, weight: Int, scale: Float) {
        val id = primary ?: return
        val (s, e) = cpRange(start, end) ?: return
        engine.setTextSpan(id, s, e, color != null, color?.get(0) ?: 1f, color?.get(1) ?: 1f, color?.get(2) ?: 1f, weight, scale)
        refreshDetail()
    }

    fun clearTextSpans(start: Int, end: Int) {
        val id = primary ?: return
        val (s, e) = cpRange(start, end) ?: return
        engine.clearTextSpans(id, s, e)
        refreshDetail()
    }

    fun refreshTextFont() {
        val id = primary ?: run { textFont = null; return }
        val s = engine.textFont(id) ?: run { textFont = null; return }
        val p = s.split('\t')
        textFont = if (p.size >= 4) FontItem(p[0], "", p[1].toIntOrNull() ?: 400, p[2] == "1", p[3], p[3].isNotEmpty()) else null
    }

    fun applyTextFont(item: FontItem?) {
        val id = primary ?: return
        if (item == null) engine.setTextFont(id, "", 400, false, "")
        else engine.setTextFont(id, item.family, item.weight, item.italic, if (item.imported) item.path else "")
        refreshTextFont()
        refreshNow()
    }

    /** TTF/OTF do seletor do sistema: copiado para o projeto, registrado e aplicado. */
    fun importFont(uri: Uri, forText3d: Boolean = false) {
        importFonts(listOf(uri), forText3d)
    }

    fun importFonts(uris: List<Uri>, forText3d: Boolean = false) {
        if (uris.isEmpty()) return
        if (!acceptsImport()) return
        val targetLayer = primary
        launchImport launch@{
            // F11: as faces que entraram neste lote (para sugerir uma pasta por família).
            val batch = ArrayList<FontItem>()
            for (uri in uris.distinct()) {
                val ext = (displayName(uri) ?: "fonte.ttf").substringAfterLast('.', "ttf").lowercase()
                // 0.1.8: coleções (TTC/OTC) e WOFF também — o motor converte em TTF/OTF.
                if (ext !in FONT_EXTENSIONS) {
                    errorMessage = appText(R.string.msg_use_uma_fonte_ttf_ou_otf); continue
                }
                val line = withContext(Dispatchers.IO) {
                    val file = copyToDir(uri, "fontes", ext) ?: return@withContext null
                    engine.importFont(file.absolutePath)
                }
                val item = line?.let { parseFont(it) }
                if (item == null) { errorMessage = appText(R.string.msg_nao_deu_para_ler_essa_fonte); continue }
                fonts = (fonts.filterNot { it.path == item.path } + item).sortedWith(compareBy({ it.family }, { it.italic }, { it.weight }))
                batch += item
                // Coleção: as outras faces também entraram no motor.
                if (ext == "ttc" || ext == "otc") loadFonts()
                // Importing a library must not repeatedly change the selected text.
                if (uris.size == 1 && primary == targetLayer) {
                    if (forText3d) text3d?.let { setText3D(it.copy(fontPath = item.path)) }
                    else applyTextFont(item)
                }
                showToast(appText(R.string.msg_fonte_importada, item.family))
            }
            // F11: 2+ variantes da mesma família sem pasta → "Agrupar em uma pasta?" (AureaApp).
            if (batch.isNotEmpty()) {
                com.aurea.aurea.editor.FontPrefs.load(getApplication())
                com.aurea.aurea.editor.FontPrefs.offerGrouping(batch)
            }
        }
    }

    fun colorLutName(layer: Long, effect: Int): String = engine.colorLutName(layer, effect)

    private val PALETTE_EXTENSIONS = listOf(".png", ".jpg", ".jpeg", ".gpl", ".hex")

    fun importColorLut(uri: Uri, layer: Long, effect: Int) {
        if (!acceptsImport()) return
        val name = displayName(uri)?.substringAfterLast('/')?.substringAfterLast('\\') ?: "look.cube"
        // Palettize: PNG/JPG, .gpl (GIMP) ou .hex (Lospec); o motor confere o efeito.
        val palette = PALETTE_EXTENSIONS.any { name.endsWith(it, ignoreCase = true) }
        if (!palette && !name.endsWith(".cube", ignoreCase = true)) {
            errorMessage = appText(R.string.lut_invalid)
            return
        }
        launchImport launch@{
            val ok = withContext(Dispatchers.IO) {
                val directory = File(getApplication<Application>().filesDir, "projetos/luts/${java.util.UUID.randomUUID()}")
                val file = File(directory, name.takeLast(160).replace(Regex("[^\\p{L}\\p{N}._ -]"), "_"))
                try {
                    check(directory.mkdirs())
                    getApplication<Application>().contentResolver.openInputStream(uri)?.use { input ->
                        file.outputStream().use { output ->
                            val buffer = ByteArray(65536)
                            var total = 0L
                            while (true) {
                                val count = input.read(buffer)
                                if (count < 0) break
                                total += count
                                check(total <= 32L * 1024 * 1024)
                                output.write(buffer, 0, count)
                            }
                        }
                    } ?: error("No stream")
                    check(engine.importColorLut(layer, effect, file.absolutePath) == 0)
                    true
                } catch (_: Exception) {
                    file.delete(); directory.delete(); false
                }
            }
            refreshNow()
            if (ok) showToast(appText(if (palette) R.string.palette_imported else R.string.lut_imported))
            else errorMessage = appText(if (palette) R.string.palette_invalid else R.string.lut_invalid)
        }
    }

    private fun copyToDir(uri: Uri, sub: String, ext: String): File? = try {
        val dir = File(File(getApplication<Application>().filesDir, "projetos"), sub).apply { mkdirs() }
        val tmp = File(dir, "importando.$ext")
        val digest = java.security.MessageDigest.getInstance("SHA-1")
        getApplication<Application>().contentResolver.openInputStream(uri)?.use { input ->
            FileOutputStream(tmp).use { out ->
                val buf = ByteArray(1 shl 16)
                while (true) {
                    val n = input.read(buf)
                    if (n <= 0) break
                    digest.update(buf, 0, n)
                    out.write(buf, 0, n)
                }
            }
        } ?: throw IllegalStateException("sem stream")
        val dst = File(dir, digest.digest().joinToString("") { "%02x".format(it) } + ".$ext")
        if (dst.exists()) tmp.delete() else tmp.renameTo(dst)
        dst
    } catch (e: Exception) {
        // Temporário tem dono (§52): a cópia pela metade sai; o motivo fica no log (sem a URI).
        Log.w(TAG, "copia para o app falhou ($sub): ${e.javaClass.simpleName}: ${e.message}")
        File(File(File(getApplication<Application>().filesDir, "projetos"), sub), "importando.$ext").delete()
        null
    }

    /** Câmera lenta sem "degraus": 0 repete, 1 mistura os quadros vizinhos, 2 movimento de pixels. */
    fun setFrameBlend(mode: Int) {
        val id = primary ?: return
        engine.setFrameBlend(id, mode)
        refreshNow()
    }

    /** Desfoque pelo movimento do próprio vídeo (optical flow). */
    fun setVectorBlur(layer: Long, on: Boolean) {
        engine.setVectorBlur(layer, if (on) 1f else 0f)
        refreshNow()
        showToast(if (on) appText(R.string.msg_desfoque_do_movimento_do_video_ligado) else appText(R.string.msg_desfoque_do_movimento_do_video_desligado))
    }

    fun setCompositionMotionBlur(on: Boolean) {
        updateMotionBlurSettings { it.copy(enabled = on) }
    }

    fun changeShutterAngle(degrees: Float) {
        updateMotionBlurSettings { it.copy(angle = degrees) }
    }

    fun changeShutterPhase(degrees: Float) = updateMotionBlurSettings { it.copy(phase = degrees) }
    fun centerMotionBlurExposure() = updateMotionBlurSettings { it.copy(phase = -it.angle / 2f) }
    fun changeMotionBlurSamples(samples: Int) = updateMotionBlurSettings { it.copy(samples = samples) }
    fun changeMotionBlurAdaptiveLimit(limit: Int) = updateMotionBlurSettings { it.copy(adaptiveLimit = limit) }
    /** Motion blur 3D: rápido (vetores) ou alta qualidade (amostras); o motor decide grupo a grupo. */
    fun changeMotionBlurVector(on: Boolean) {
        if (!ready) return
        val current = engine.queryMotionBlurSettings() ?: return
        if (current.vectorBlur != on && engine.setMotionBlurVector(on)) refreshNow()
    }

    private fun updateMotionBlurSettings(change: (com.aurea.aurea.engine.MotionBlurSettings) -> com.aurea.aurea.engine.MotionBlurSettings) {
        if (!ready) return
        val current = engine.queryMotionBlurSettings() ?: return
        val next = change(current)
        if (next != current && engine.setMotionBlurSettings(next)) refreshNow()
    }

    // --- Copiar e colar ---------------------------------------------------------------
    /** O que há para colar (bits: 1 camadas, 2 estilo, 4 efeitos, 8 keyframes, 16 transformação). */
    var clipboard by mutableStateOf(0)
        private set

    private fun afterClipboard() { clipboard = engine.clipboardState() }

    fun copyLayers(ids: Collection<Long> = editingSelection) {
        if (ids.isEmpty()) return
        val n = engine.copyLayers(ids.toLongArray())
        afterClipboard()
        showToast(if (n == 1) appText(R.string.msg_camada_copiada) else appText(R.string.msg_camadas_copiadas, n))
    }

    fun pasteLayers() {
        // As coladas ficam escolhidas (o mesmo caminho do duplicar).
        val inlineGroup = groupInnerSelection?.first
        if (inlineGroup != null) {
            inlineCreatedAfter = inlineGroup to groupInnerRows[inlineGroup].orEmpty().map { it.row.id }.toSet()
        } else selectCreatedAfter = layers.map { it.id }.toSet()
        val n = engine.pasteLayers(playhead.toLong())
        if (n <= 0) {
            selectCreatedAfter = null
            inlineCreatedAfter = null
        }
        refreshNow()
        showToast(
            when {
                n <= 0 -> appText(R.string.msg_nada_para_colar_a_midia_nao)
                n == 1 -> appText(R.string.msg_camada_colada_no_cabecote)
                else -> appText(R.string.msg_camadas_coladas_no_cabecote, n)
            },
        )
    }

    fun copyStyle() {
        val id = primary ?: return
        if (engine.copyStyle(id)) showToast(appText(R.string.msg_estilo_copiado))
        afterClipboard()
    }

    fun copyTransform() {
        val id = primary ?: return
        if (engine.copyTransform(id)) showToast(appText(R.string.transform_copied))
        afterClipboard()
    }

    fun pasteTransform(ids: Collection<Long> = editingSelection) {
        if (ids.isEmpty()) return
        val count = engine.pasteTransform(ids.toLongArray())
        refreshNow()
        if (count > 0) showToast(appText(R.string.transform_pasted))
    }

    fun pasteStyle(ids: Collection<Long> = editingSelection) {
        if (ids.isEmpty()) return
        val n = engine.pasteStyle(ids.toLongArray())
        refreshNow()
        if (n > 0) showToast(appText(R.string.msg_estilo_colado))
    }

    fun copyEffects(effect: Int = -1) {
        val id = primary ?: return
        val n = engine.copyEffects(id, effect)
        afterClipboard()
        showToast(if (n > 0) appText(R.string.msg_efeito_s_copiado_s, n) else appText(R.string.msg_esta_camada_nao_tem_efeitos))
    }

    fun pasteEffects(ids: Collection<Long> = editingSelection) {
        if (ids.isEmpty()) return
        val n = engine.pasteEffects(ids.toLongArray())
        refreshNow()
        if (n > 0) showToast(appText(R.string.msg_efeitos_colados))
    }

    // Omega efeitos (área 07, P0-5): menu ⋮ do efeito. Par do AureaModel.swift.
    /** Duplica o efeito no FIM da pilha (um desfazer); devolve o id novo ou null. */
    fun duplicateEffect(effectId: Int): Int? {
        val id = primary ?: return null
        if (detail?.locked == true) return null
        val made = engine.duplicateEffect(id, effectId)
        refreshNow()
        if (made < 0) return null
        showToast(appText(R.string.om_fx_effect_duplicated))
        return made
    }

    /** Cola as configurações do efeito copiado (mesmo tipo) neste efeito; um desfazer. */
    fun pasteEffectSettings(effectId: Int): Boolean {
        val id = primary ?: return false
        if (detail?.locked == true) return false
        val ok = engine.pasteEffectSettings(id, effectId)
        refreshNow()
        if (ok) showToast(appText(R.string.om_fx_settings_pasted))
        return ok
    }

    /** Tipo do efeito na área de transferência quando ela guarda UM só (0 = vazia ou vários). */
    fun clipboardEffectType(): Int = engine.clipboardEffectType()

    fun copyKeyframes() {
        val id = primary ?: return
        val n = engine.copyKeyframes(id, playhead.toLong())
        afterClipboard()
        showToast(if (n > 0) appText(R.string.msg_keyframe_s_copiado_s, n) else appText(R.string.msg_nenhum_keyframe_no_cabecote))
    }

    fun pasteKeyframes(ids: Collection<Long> = editingSelection) {
        if (ids.isEmpty()) return
        val n = engine.pasteKeyframes(ids.toLongArray(), playhead.toLong())
        refreshNow()
        showToast(if (n > 0) appText(R.string.msg_keyframe_s_colado_s_no_cabecote, n) else appText(R.string.msg_nenhuma_propriedade_compativel))
    }

    /** Copiar animação (app antigo): TODOS os keyframes da camada; colar = [pasteKeyframes] no cabeçote. */
    fun copyAnimation() {
        val id = primary ?: return
        val n = engine.copyAnimation(id)
        afterClipboard()
        showToast(if (n > 0) appText(R.string.msg_keyframe_s_copiado_s, n) else appText(R.string.msg_camada_sem_keyframes))
    }

    /**
     * Otimizar keyframes da camada escolhida — só da propriedade dos keyframes
     * escolhidos na timeline, se forem todos de uma; senão de todas. Tolerância:
     * 1 % da amplitude de cada propriedade. Um passo de desfazer.
     */
    fun optimizeKeyframes() {
        val id = primary ?: return
        val props = keySelection?.takeIf { it.layer == id && !it.isEmpty() }?.keys?.map { it.property }?.distinct()
        val property = props?.singleOrNull() ?: -1
        if (playing) pause()
        val n = engine.optimizeKeyframes(id, property, 0.01f)
        if (n > 0) keySelection = null
        refreshNow()
        showToast(if (n > 0) appText(R.string.msg_keyframes_otimizados, n) else appText(R.string.msg_nada_otimizar))
    }

    // --- Modo Edição (timeline magnética) -------------------------------------------
    /** Aparar empurra/puxa as seguintes; excluir fecha o buraco. */
    var autoKeyTransforms by mutableStateOf(true)
    /** A escolha do ímã nesta sessão; null = o padrão do modo ([snapping]). */
    private var snappingChoice by mutableStateOf<Boolean?>(null)
    /**
     * Ímã da linha do tempo. 19/12/2026 (pedido do dono: idêntico ao AM 5.0.273): na
     * Composição com a v2 no toque ele vem DESLIGADO — no Alight Motion mover, aparar e
     * arrastar keyframe não têm ímã. Na Edição (trilha magnética) e no Aurea PC continua
     * ligado. A opção dos ajustes do projeto troca nos dois casos. 1.2.6: também sem a v2
     * (a v2 que se desliga sozinha depois de duas falhas trazia o ímã de volta).
     */
    var snapping: Boolean
        get() = snappingChoice ?: (com.aurea.aurea.ui.platform.PlatformFeatures.desktopAe || uiMode == UI_MODE_EDIT || uiMode == UI_MODE_CUT)
        set(value) { snappingChoice = value }
    /**
     * Losangos de keyframe em TODAS as linhas da timeline (padrão). Desligado,
     * só as camadas escolhidas mostram (e deixam tocar) os seus — com muitas
     * camadas animadas a timeline fica legível.
     */
    var showAllKeyframes by mutableStateOf(true)
    fun toggleShowAllKeyframes() { showAllKeyframes = !showAllKeyframes }

    /**
     * "Escalonar" as escolhidas: cascata de [stepFrames] quadros na ordem da
     * timeline (de cima para baixo; passo negativo = de baixo para cima). Com
     * [keysOnly] só a animação anda; senão as camadas inteiras. O motor faz
     * tudo num passo de desfazer e pula as bloqueadas.
     */
    fun staggerSelection(stepFrames: Int, keysOnly: Boolean, ids: Collection<Long> = editingSelection) {
        val ordered = layers.filter { it.id in ids && !it.locked }.map { it.id }
        if (ordered.size < 2) {
            showToast(appText(R.string.sh_pick_two_unlocked_layers))
            return
        }
        val plan = com.aurea.aurea.editor.timeline.Stagger.plan(ordered, stepFrames) ?: return
        if (playing) pause()
        val moved = engine.staggerLayers(plan.first, plan.second, keysOnly)
        if (moved < 0) {
            showToast(appText(R.string.msg_escalonar_recusado))
            return
        }
        refreshNow()
        showToast(appText(if (keysOnly) R.string.msg_keyframes_escalonados else R.string.msg_camadas_escalonadas, moved + 1, kotlin.math.abs(stepFrames)))
    }
    /** Shared C++ timing rules, identical to the iOS multi-selection actions. */
    fun arrangeLayerTimes(mode: Int) {
        val ids = layers.filter { it.id in selection && !it.locked }.map { it.id }.toLongArray()
        if (playing) pause()
        val moved = engine.arrangeLayerTimes(ids, mode, playhead.toLong())
        if (moved < 0) showToast(appText(R.string.timeline_arrange_failed))
        else refreshNow()
    }

    // --- Omega chrome (área 02): moldura do editor (EngineOmegaChrome.cpp) -------------
    /** Trilha de grupos: os nomes das composições abertas, da principal até a atual. */
    fun compositionTrail(): List<String> = if (ready) engine.compositionTrail() else emptyList()

    /** Setas do transporte (referência): começo, último quadro, marcadores e as pontas e keyframes da camada. */
    fun stepTransportEdges(direction: Int) {
        if (!ready) return
        val target = engine.queryTransportNavigation(primary, playhead, direction) ?: return
        if (engine.seekTimelineEvent(target)) holdPlayhead(target)
    }

    /** Barra inferior da seleção múltipla: 0 cortes, 1 todas depois do cabeçote, 2 todas antes. */
    fun multiTimeVariant(): Int =
        if (!ready || editingSelection.isEmpty()) 0 else engine.queryMultiTimeActions(editingSelection.toLongArray(), playhead)

    /** Estende o início (ou o fim) das escolhidas destravadas até o cabeçote, num passo de desfazer. */
    fun extendSelectionToPlayhead(start: Boolean) {
        val targets = editingLayers.filter { it.id in editingSelection && !it.locked }.map { it.id }
        if (targets.isEmpty() || !ready) return
        if (playing) pause()
        beginGesture(if (start) "estender inicio" else "estender fim")
        targets.forEach { engine.editClipTime(it, if (start) 8 else 9, playhead.toLong()) }
        endGesture()
    }

    /** "Copiar camada (com estilo)": com UMA escolhida, o estilo dela também vai para colar estilo. */
    fun copyLayersWithStyle() {
        val ids = editingSelection.toList()
        if (ids.isEmpty() || !ready) return
        if (ids.size == 1) engine.copyStyle(ids[0])
        copyLayers(ids)
    }

    /** As partes do estilo copiado (bits de `Engine::Style*`; 0 = nada). */
    fun copiedStyleParts(): Int = if (ready) engine.copiedStyleParts() else 0

    /** Cola só as partes pedidas do estilo copiado (um passo de desfazer). */
    fun pasteStyleParts(parts: Int, ids: Collection<Long> = editingSelection) {
        if (ids.isEmpty() || parts == 0 || !ready) return
        if (playing) pause()
        val n = engine.pasteStyleParts(ids.toLongArray(), parts)
        refreshNow()
        if (n > 0) showToast(appText(R.string.msg_estilo_colado))
    }

    /** A cor em volta da composição na prévia (a do fundo do editor); negativo = a de fábrica. */
    fun setPreviewSurround(rgb: Int) {
        if (ready) engine.setPreviewSurround(rgb)
    }

    /** Modos de visão da prévia: 0 normal, 1 só as escolhidas, 2 escolhidas a 50 %; pixels reais. Nunca no export. */
    fun setPreviewView(mode: Int, pixel: Boolean) {
        if (!ready) return
        engine.setPreviewView(mode, if (mode != 0) selection.toLongArray() else LongArray(0), pixel)
    }

    var editMode by mutableStateOf(false)
        private set

    /** AE "Ocultar camadas tímidas" da composição atual (a timeline filtra as tímidas). */
    var hideShy by mutableStateOf(false)
        private set

    /**
     * INTERFACE do projeto (0.2.5): [UI_MODE_COMPOSITION] (a principal, padrão)
     * ou [UI_MODE_EDIT] (faixas, grupos e ferramentas por camada). Vem do motor:
     * fica gravada no projeto e pode ser trocada a qualquer momento.
     */
    var uiMode by mutableStateOf(UI_MODE_COMPOSITION)
        private set

    /** O tipo da transição no corte que entra em [incoming] (0 = nenhuma). */
    fun cutTransition(incoming: Long): Int = engine.cutTransition(incoming)

    fun cutTransitionLayer(incoming: Long): Long? = engine.cutTransitionLayer(incoming)

    fun cutTransitionLayerInfo(layer: Long) = engine.cutTransitionLayerInfo(layer)

    /** Transição num corte da trilha (duração por lado; um passo de desfazer). */
    fun setCutTransition(
        outgoing: Long, incoming: Long, type: Int, secondsPerSide: Double = 0.5, layerName: String? = null,
    ): Boolean {
        if (playing) pause()
        val frames = ((project.fps.takeIf { it > 0f } ?: 30f) * secondsPerSide).roundToInt().coerceAtLeast(1)
        val ok = engine.setCutTransition(outgoing, incoming, type, frames, layerName)
        if (ok) refreshNow()
        return ok
    }

    /** Troca a interface do projeto; as camadas ficam como estão. */
    fun setUiMode(mode: Int, announce: Boolean = true) {
        if (mode == uiMode || !engine.setProjectUiMode(mode)) return
        if (playing) pause()
        clearSelection()
        refreshNow()
        if (announce) showToast(appText(when (mode) {
            UI_MODE_EDIT -> R.string.ui_mode_switched_edit
            UI_MODE_CUT -> R.string.ac_switched
            else -> R.string.ui_mode_switched_composition
        }))
    }

    // --- AUREACUT: a trilha principal e as faixas (regras em EngineCut.cpp) -----------
    /** Foto, texto e figurinha novos nascem com 3 s no AUREACUT (2 s nas outras interfaces). */
    private fun syncNewLayerSeconds(mode: Int) = engine.setNewLayerSeconds(if (mode == UI_MODE_CUT) CUT_LAYER_SECONDS else NEW_LAYER_SECONDS_V2)

    private val cutPrefs by lazy { getApplication<Application>().getSharedPreferences("aureacut", android.content.Context.MODE_PRIVATE) }

    /** "Vincular à trilha": textos, figurinhas e camadas andam junto com o clipe de baixo. */
    var cutFollow by mutableStateOf(true)
        private set

    fun loadCutPreferences() {
        cutFollow = cutPrefs.getBoolean("follow", true)
        engine.setCutFollow(cutFollow)
    }

    fun changeCutFollow(on: Boolean) {
        cutFollow = on
        cutPrefs.edit().putBoolean("follow", on).apply()
        engine.setCutFollow(on)
        showToast(appText(if (on) R.string.ac_follow_on else R.string.ac_follow_off))
    }

    /**
     * Um elemento novo do AUREACUT (texto, figurinha, efeito, som): [make] cria, o motor
     * põe na faixa certa a partir do cabeçote. Um passo de desfazer para tudo.
     */
    fun cutCreate(length: Int = 0, make: () -> Long): Long {
        if (destroyed || !ready) return -1
        if (playing) pause()
        val at = playhead.toLong()
        val mark = mergeUndo()
        val id = make()
        if (id < 0) return id
        engine.cutPlace(id, at, length.toLong(), 0, true)
        mergeUndo(mark)
        refreshNow()
        select(id)
        return id
    }

    /** O emoji como imagem: a fonte do sistema desenha, porque o texto do motor não tem emoji colorido. */
    fun cutSticker(emoji: String): Long {
        if (!acceptsImport()) return -1
        val app = getApplication<Application>()
        val dir = File(app.filesDir, "projetos/import-sources").apply { mkdirs() }
        val code = emoji.codePoints().toArray().joinToString("-") { Integer.toHexString(it) }
        val file = File(dir, "emoji-$code.png")
        try {
            if (file.length() == 0L) {
                val side = 512
                val paint = android.graphics.Paint(android.graphics.Paint.ANTI_ALIAS_FLAG).apply { textSize = side * .8f }
                val box = android.graphics.Rect().also { paint.getTextBounds(emoji, 0, emoji.length, it) }
                if (box.isEmpty) return -1
                paint.textSize *= side * .96f / max(box.width(), box.height())
                paint.getTextBounds(emoji, 0, emoji.length, box)
                val picture = android.graphics.Bitmap.createBitmap(side, side, android.graphics.Bitmap.Config.ARGB_8888)
                android.graphics.Canvas(picture).drawText(emoji, (side - box.width()) / 2f - box.left, (side - box.height()) / 2f - box.top, paint)
                val part = File(dir, "emoji-$code.tmp")
                FileOutputStream(part).use { picture.compress(android.graphics.Bitmap.CompressFormat.PNG, 100, it) }
                picture.recycle()
                if (!part.renameTo(file)) return -1
            }
        } catch (failure: java.io.IOException) {
            Log.w(TAG, "figurinha nao gravada", failure)
            errorMessage = appText(R.string.msg_nao_foi_possivel_importar_a_imagem)
            return -1
        }
        val mark = mergeUndo()
        val id = cutCreate {
            val picture = AureaEngine.decodeBitmapRgba(app, Uri.fromFile(file)) ?: return@cutCreate -1L
            try {
                val pixels = directBuffer(picture.width * picture.height * 4)
                picture.copyPixelsToBuffer(pixels); pixels.rewind()
                engine.importImage(pixels, picture.width, picture.height, emoji, file.absolutePath, 1)
            } finally { picture.recycle() }
        }
        if (id < 0) { errorMessage = appText(R.string.msg_nao_foi_possivel_importar_a_imagem); return id }
        refreshNow()
        detail?.takeIf { it.id == id }?.let { d ->
            val scale = min(project.width, project.height) * .3f / com.aurea.aurea.editor.LayerGeometry.width(d).coerceAtLeast(1f)
            setTransform2(com.aurea.aurea.engine.TrackProperty.SCALE_X, scale, com.aurea.aurea.engine.TrackProperty.SCALE_Y, scale, id)
        }
        mergeUndo(mark)
        return id
    }

    /** O som que acabou de entrar vai para uma faixa livre no quadro em que nasceu. */
    private fun landCutSound(id: Long, mark: Long, whole: Boolean = false) {   // `whole`: narração e som extraído entram inteiros
        if (uiMode != UI_MODE_CUT) return
        engine.cutPlace(id, -1, if (whole) -1 else 0, 0, true)
        mergeUndo(mark)
    }

    private fun landCutImports(ids: List<Long>, audio: Set<Long>, overlay: Boolean, at: Long, mark: Long) {
        val media = ids.filter { it !in audio }
        if (overlay) media.forEach { engine.cutPlace(it, at, 0, 0, true) }
        else if (media.isNotEmpty()) engine.cutInsertMain(media.toLongArray(), at)
        ids.filter { it in audio }.forEach { engine.cutPlace(it, at, 0, 0, true) }
        mergeUndo(mark)
    }

    /** Move, estica ou troca de faixa; [laneOf] 0 = a própria (ou a primeira livre), −1 = faixa nova. */
    fun cutPlace(layer: Long, start: Int, length: Int = 0, laneOf: Long = 0): Boolean =
        engine.cutPlace(layer, start.toLong(), length.toLong(), laneOf, false).also { refreshNow() }

    /** Entra na trilha principal, na emenda mais perto de [at] (sem ele, de onde o clipe está). */
    fun cutToMain(layer: Long, at: Int? = null): Boolean {
        if (playing) pause()
        val from = at ?: layers.firstOrNull { it.id == layer }?.startFrame ?: return false
        return engine.cutInsertMain(longArrayOf(layer), from.toLong()).also { refreshNow() }
    }

    /** Sobe para uma camada; [at] −1 = no mesmo tempo. */
    fun cutToOverlay(layer: Long, at: Int = -1): Boolean {
        if (playing) pause()
        return engine.cutToOverlay(layer, at.toLong()).also { refreshNow() }
    }

    fun cutDuplicate(layer: Long) {
        if (playing) pause()
        val copy = engine.cutDuplicate(layer)
        refreshNow()
        if (copy > 0) select(copy)
    }

    /** O próprio clipe, ampliado até cobrir a tela e desfocado, atrás do vídeo. */
    fun cutBlurBackground(layer: Long, name: String): Boolean {
        if (destroyed || !ready) return false
        if (playing) pause()
        val mark = mergeUndo()
        val copy = engine.cutBackdrop(layer)
        if (copy <= 0) return false
        refreshNow()
        select(copy)
        refreshNow()
        val d = detail?.takeIf { it.id == copy } ?: return false
        val w = com.aurea.aurea.editor.LayerGeometry.width(d).coerceAtLeast(1f)
        val h = com.aurea.aurea.editor.LayerGeometry.height(d).coerceAtLeast(1f)
        val cover = max(project.width / w, project.height / h) * 1.06f
        resetLayerPosition()
        setTransform(com.aurea.aurea.engine.TrackProperty.ROTATION_Z, 0f, copy)
        setTransform2(com.aurea.aurea.engine.TrackProperty.SCALE_X, cover, com.aurea.aurea.engine.TrackProperty.SCALE_Y, cover, copy)
        renameLayer(copy, name)
        val blur = com.aurea.aurea.editor.panels.effectTypeId("aurea.blur.gaussian")
        addEffect(blur, listOf(copy))
        effects.lastOrNull { it.typeId == blur }?.let { e ->
            val params = effectParams[e.effectId].orEmpty()
            params.firstOrNull { it.index == 0 }?.let { setEffectParam(e.effectId, it, max(w, h) * .05f) }
            params.firstOrNull { it.index == 2 }?.let { setEffectParam(e.effectId, it, 1f) }
        }
        mergeUndo(mark)
        refreshNow()
        return true
    }

    /** Velocidade constante: na trilha principal o clipe encolhe ou cresce e os vizinhos acompanham. */
    fun cutSpeed(layer: Long, from: Float, length: Int, speed: Float) {
        val row = layers.firstOrNull { it.id == layer } ?: return
        val frames = (length * from / speed.coerceIn(0.1f, 16f)).roundToInt().coerceAtLeast(1)
        if (frames == row.endFrame - row.startFrame) return
        if (engine.stretchLayerSpan(layer, row.startFrame.toLong(), (row.startFrame + frames).toLong())) thumbnails.unalias(layer)
        refreshNow()
    }

    fun toggleEditMode() {
        engine.setEditMode(!editMode)
        refreshNow()
        showToast(if (editMode) appText(R.string.msg_modo_edicao_a_timeline_fecha_os) else appText(R.string.msg_modo_composicao_camadas_livres_no_tempo))
    }

    fun removeGaps() {
        val removed = engine.removeGaps()
        refreshNow()
        val fps = project.fps.takeIf { it > 0f } ?: 30f
        showToast(if (removed > 0) appText(R.string.msg_gaps_removed, "%.1f".format(removed / fps)) else appText(R.string.msg_nao_ha_espacos_vazios))
    }

    fun trimProjectAtPlayhead() {
        if (engine.trimComposition(playhead.toLong())) {
            refreshNow()
            showToast(appText(R.string.msg_projeto_aparado_no_cabecote))
        }
    }

    /**
     * Aparar o começo por um INCREMENTO (arrasto no modo Edição: a camada não
     * sai do lugar, então o alvo absoluto não serve — conta o que já aparou).
     */
    fun trimStartBy(layer: Long, delta: Int): Int {
        val before = detailOf(layer) ?: return 0
        engine.editClipTime(layer, 0, before.startFrame.toLong() + delta)
        val after = detailOf(layer) ?: return 0
        refreshNow()
        return (before.endFrame - before.startFrame) - (after.endFrame - after.startFrame)
    }

    // --- Marcas e batidas ----------------------------------------------------------
    /** Marcas da composição, em ordem de frame. */
    class Markers(val frames: IntArray, val kinds: IntArray, val colors: IntArray,
                  /** 0.3.2: o nome de cada marca ("" = sem nome), desenhado na régua. */
                  val labels: Array<String> = Array(frames.size) { "" }) {
        val size: Int get() = frames.size
    }
    var markers by mutableStateOf(Markers(IntArray(0), IntArray(0), IntArray(0)))
        private set
    private var markerBuf = LongArray(3 * 256)
    var markerEditingFrame by mutableStateOf<Int?>(null)
    /**
     * O editor aberto é de uma marca que AINDA NÃO existe: ela só nasce no
     * Salvar. Segurar a âncora e desistir (Cancelar/fora) não deixa marca
     * perdida na timeline — era uma das "marcas do nada".
     */
    var markerEditingIsNew by mutableStateOf(false)
        private set

    fun editMarkerAtPlayhead() = openMarkerEditor(playhead)

    /** Editor da marca em [frame]; se não houver marca ali, um rascunho. */
    fun openMarkerEditor(frame: Int) {
        val f = frame.coerceIn(0, (project.durationFrames - 1).coerceAtLeast(0))
        markerEditingIsNew = f !in markers.frames
        markerEditingFrame = f
    }

    fun closeMarkerEditor() {
        markerEditingFrame = null
        markerEditingIsNew = false
    }

    /** A marca mais próxima de [frame] a até [tolerance] frames, ou null. */
    fun markerNear(frame: Int, tolerance: Int): Int? {
        var best: Int? = null
        var bestDistance = Int.MAX_VALUE
        for (f in markers.frames) {
            val d = kotlin.math.abs(f - frame)
            if (d <= tolerance && d < bestDistance) { best = f; bestDistance = d }
        }
        return best
    }

    /**
     * [labels] falso (modo leve do gesto, ver [refreshModel]): marcas nos mesmos
     * quadros, tipos e cores mantêm os nomes já lidos, sem uma consulta por marca;
     * se alguma andou (ripple), os nomes são relidos como sempre.
     */
    private fun refreshMarkers(labels: Boolean = true) {
        var total = engine.queryMarkers(markerBuf)
        if (total * 3 > markerBuf.size) {
            markerBuf = LongArray(total * 3)
            total = engine.queryMarkers(markerBuf)
        }
        val n = minOf(total, markerBuf.size / 3)
        val f = IntArray(n) { markerBuf[it * 3].toInt() }
        val k = IntArray(n) { markerBuf[it * 3 + 2].toInt() }
        val c = IntArray(n) { markerBuf[it * 3 + 1].toInt() }
        if (!labels) {
            val cur = markers
            if (f.contentEquals(cur.frames) && k.contentEquals(cur.kinds) && c.contentEquals(cur.colors)) return
        }
        // Batidas (kind 1) não têm nome próprio na régua: só as marcas da pessoa.
        val l = Array(n) { if (k[it] == 1) "" else engine.markerLabel(f[it].toLong()) }
        val cur = markers
        if (f.contentEquals(cur.frames) && k.contentEquals(cur.kinds) && c.contentEquals(cur.colors) &&
            l.contentEquals(cur.labels)) return
        markers = Markers(f, k, c, l)
    }

    fun markerLabel(frame: Int): String = engine.markerLabel(frame.toLong())

    fun editMarker(from: Int, to: Int, color: Int, label: String): Boolean {
        val ok = engine.editMarker(from.toLong(), to.toLong(), color, label)
        if (ok) refreshNow()
        return ok
    }

    fun deleteMarker(frame: Int) {
        engine.deleteMarker(frame.toLong())
        refreshNow()
    }

    // =========================================================================
    // Timeline do AE (EngineAeTimeline.cpp): marcas com duração e comentário,
    // marcas de camada, área de trabalho, escalar/Easy Ease da seleção de
    // keyframes e alinhar/distribuir no motor. O mesmo contrato no iOS
    // (AureaModel.swift, bloco "Timeline do AE").
    // =========================================================================
    /** Marcas de camada da composição atual, em quadros da COMPOSIÇÃO. */
    class LayerMarkers(val layers: LongArray, val frames: IntArray, val durations: IntArray, val colors: IntArray) {
        val size: Int get() = frames.size
        /** A marca de [layer] mais perto de [frame] a até [tolerance] quadros, ou null. */
        fun near(layer: Long, frame: Int, tolerance: Int): Int? {
            var best: Int? = null
            var bestDistance = Int.MAX_VALUE
            for (i in 0 until size) {
                if (layers[i] != layer) continue
                val d = kotlin.math.abs(frames[i] - frame)
                if (d <= tolerance && d < bestDistance) { best = frames[i]; bestDistance = d }
            }
            return best
        }
        fun has(layer: Long, frame: Int): Boolean = (0 until size).any { layers[it] == layer && frames[it] == frame }
    }
    var layerMarkers by mutableStateOf(LayerMarkers(LongArray(0), IntArray(0), IntArray(0), IntArray(0)))
        private set
    private var layerMarkerBuf = LongArray(4 * 64)
    /** Área de trabalho [início, fim) em quadros; null = a composição inteira. */
    var workArea by mutableStateOf<Pair<Int, Int>?>(null)
        private set
    private val workAreaBuf = LongArray(2)
    /** Exportar só a área de trabalho (opção da sessão; o motor guarda a mesma). */
    var exportWorkAreaOnly by mutableStateOf(false)
        private set
    /** Editor da marca de camada aberto: (camada, quadro da composição). */
    var layerMarkerEditing by mutableStateOf<Pair<Long, Int>?>(null)
        private set
    /** A marca do editor ainda não existe: só nasce no Salvar. */
    var layerMarkerEditingIsNew by mutableStateOf(false)
        private set

    private fun refreshAeTimeline() {
        var total = engine.queryAllLayerMarkers(layerMarkerBuf)
        if (total * 4 > layerMarkerBuf.size) {
            layerMarkerBuf = LongArray(total * 4)
            total = engine.queryAllLayerMarkers(layerMarkerBuf)
        }
        val n = minOf(total, layerMarkerBuf.size / 4)
        val ids = LongArray(n) { layerMarkerBuf[it * 4] }
        val f = IntArray(n) { layerMarkerBuf[it * 4 + 1].toInt() }
        val d = IntArray(n) { layerMarkerBuf[it * 4 + 2].toInt() }
        val c = IntArray(n) { layerMarkerBuf[it * 4 + 3].toInt() }
        val cur = layerMarkers
        if (!(ids.contentEquals(cur.layers) && f.contentEquals(cur.frames) && d.contentEquals(cur.durations) && c.contentEquals(cur.colors))) {
            layerMarkers = LayerMarkers(ids, f, d, c)
        }
        val area = if (engine.queryWorkArea(workAreaBuf)) workAreaBuf[0].toInt() to workAreaBuf[1].toInt() else null
        if (area != workArea) workArea = area
    }

    /** Duração (quadros) e comentário da marca da composição; null = não há marca. */
    fun markerDetails(frame: Int): Pair<Int, String>? =
        engine.markerDetails(frame.toLong())?.let { it.first.toInt() to it.second }

    /** Marca da composição com tudo (um passo de desfazer); from < 0 cria. */
    fun editMarkerFull(from: Int, to: Int, color: Int, label: String, duration: Int, comment: String): Boolean {
        val ok = engine.editMarkerEx(from.toLong(), to.toLong(), color, label, duration.toLong(), comment)
        if (ok) refreshNow()
        return ok
    }

    /** Editor da marca da camada em [frame]; sem marca ali, um rascunho que só nasce no Salvar. */
    fun openLayerMarkerEditor(layer: Long, frame: Int) {
        layerMarkerEditingIsNew = !layerMarkers.has(layer, frame)
        layerMarkerEditing = layer to frame.coerceAtLeast(0)
    }

    fun closeLayerMarkerEditor() {
        layerMarkerEditing = null
        layerMarkerEditingIsNew = false
    }

    /** Nome e comentário da marca da camada; null = não há. */
    fun layerMarkerText(layer: Long, frame: Int): Pair<String, String>? = engine.layerMarkerText(layer, frame.toLong())

    fun layerMarkerDuration(layer: Long, frame: Int): Int =
        (0 until layerMarkers.size).firstOrNull { layerMarkers.layers[it] == layer && layerMarkers.frames[it] == frame }
            ?.let { layerMarkers.durations[it] } ?: 0

    fun layerMarkerColor(layer: Long, frame: Int): Int =
        (0 until layerMarkers.size).firstOrNull { layerMarkers.layers[it] == layer && layerMarkers.frames[it] == frame }
            ?.let { layerMarkers.colors[it] } ?: com.aurea.aurea.editor.timeline.MarkerColors.ENGINE_DEFAULT

    fun editLayerMarker(layer: Long, from: Int, to: Int, color: Int, label: String, duration: Int, comment: String): Boolean {
        val ok = engine.editLayerMarker(layer, from.toLong(), to.toLong(), color, label, duration.toLong(), comment)
        if (ok) refreshNow()
        return ok
    }

    fun moveLayerMarker(layer: Long, from: Int, to: Int): Boolean {
        val ok = engine.moveLayerMarker(layer, from.toLong(), to.toLong())
        if (ok) refreshNow()
        return ok
    }

    fun deleteLayerMarker(layer: Long, frame: Int) {
        if (engine.deleteLayerMarker(layer, frame.toLong())) refreshNow()
    }

    /** Área de trabalho [start, end); start < 0 apaga. Um passo de desfazer. */
    fun setWorkArea(start: Int, end: Int): Boolean {
        val ok = engine.setWorkArea(start.toLong(), end.toLong())
        if (ok) refreshNow()
        return ok
    }

    /** O "B" do AE: a área começa no cabeçote (o fim fica, ou vai ao fim da composição). */
    fun setWorkAreaStartAtPlayhead() {
        val end = workArea?.second?.takeIf { it > playhead } ?: project.durationFrames
        setWorkArea(playhead, end)
    }

    /** O "N" do AE: a área termina no quadro do cabeçote (inclusive). */
    fun setWorkAreaEndAtPlayhead() {
        val start = workArea?.first?.takeIf { it <= playhead } ?: 0
        setWorkArea(start, playhead + 1)
    }

    fun clearWorkArea() { setWorkArea(-1, -1) }

    /** "Aparar composição à área de trabalho" (um passo de desfazer). */
    fun trimToWorkArea(): Boolean {
        if (playing) pause()
        val ok = engine.trimToWorkArea()
        if (ok) {
            refreshNow()
            showToast(appText(R.string.aet_trimmed_to_work_area))
        }
        return ok
    }

    fun changeExportWorkAreaOnly(on: Boolean) {
        exportWorkAreaOnly = on
        engine.setExportWorkAreaOnly(on)
    }

    /**
     * Escala no tempo a seleção de keyframes em volta do PRIMEIRO escolhido
     * (o Alt+arrastar do AE): ×2 estica, ×0,5 encolhe. Várias camadas = um
     * passo de desfazer; se uma recusar (dois keys no mesmo quadro), tudo volta.
     */
    fun scaleTimelineKeys(factor: Double): Boolean {
        val sel = keySelection?.takeIf { timelineKeySelectionEditable } ?: return false
        if (sel.isEmpty() || !(factor > 0.0) || factor == 1.0) return false
        val clipOf = sel.layers().associateWith { id -> layers.firstOrNull { it.id == id } }
        var anchorComp = Int.MAX_VALUE
        for (id in sel.layers()) {
            val row = clipOf[id] ?: return false
            anchorComp = minOf(anchorComp, sel.on(id).minOf { it.time } + row.startFrame - row.offsetFrames)
        }
        if (playing) pause()
        beginGesture("escalar keyframes")
        var ok = true
        var any = false
        for (id in sel.layers()) {
            val row = clipOf[id]!!
            val anchor = anchorComp - row.startFrame + row.offsetFrames
            if (engine.scaleKeyframeSelection(id, sel.references(id), anchor.toLong(), factor) > 0) any = true
            else { ok = false; break }
        }
        endGesture()
        if (!ok) {
            if (any) undo()
            showToast(appText(R.string.aet_keys_scale_refused))
            return false
        }
        fun mapped(id: Long, refs: Set<KeyRef>): Set<KeyRef> {
            val row = clipOf[id]!!
            val anchor = anchorComp - row.startFrame + row.offsetFrames
            return refs.mapTo(LinkedHashSet()) { it.copy(time = (anchor + Math.round((it.time - anchor) * factor)).toInt()) }
        }
        keySelection = sel.copy(keys = mapped(sel.layer, sel.keys), others = sel.others.mapValues { (id, refs) -> mapped(id, refs) })
        selectedKeyframe = null
        refreshNow()
        return true
    }

    /** Easy Ease (0), Easy Ease In (1) ou Out (2) nos keyframes escolhidos; um passo de desfazer. */
    fun easeTimelineKeys(mode: Int): Boolean {
        val sel = keySelection?.takeIf { timelineKeySelectionEditable } ?: return false
        if (sel.isEmpty()) return false
        val many = sel.crossLayer
        if (many) beginGesture("easy ease")
        var changed = 0
        for (id in sel.layers()) changed += maxOf(0, engine.easeKeyframeSelection(id, sel.references(id), mode))
        if (many) endGesture()
        if (changed <= 0) {
            showToast(appText(R.string.aet_ease_nothing))
            return false
        }
        refreshNow()
        return true
    }

    // Lote K (AE): assistentes de keyframe, Lift/Extract e Motion Sketch ----------

    /** "Lift Work Area" ([extract] falso: deixa o buraco) / "Extract Work Area" (fecha). Um passo de desfazer. */
    fun liftWorkArea(extract: Boolean): Boolean {
        if (workArea == null) return false
        if (playing) pause()
        val changed = engine.liftWorkArea(extract)
        if (changed <= 0) return false
        refreshNow()
        showToast(appText(if (extract) R.string.aek_extracted else R.string.aek_lifted))
        return true
    }

    /** Roda [run] nos keys escolhidos de cada camada (várias camadas = um passo de desfazer). */
    private fun keyAssist(label: String, nothing: Int, run: (Long, LongArray) -> Int): Boolean {
        val sel = keySelection?.takeIf { timelineKeySelectionEditable } ?: return false
        if (sel.isEmpty()) { showToast(appText(nothing)); return false }
        if (playing) pause()
        val many = sel.crossLayer
        if (many) beginGesture(label)
        var changed = 0
        for (id in sel.layers()) changed += maxOf(0, run(id, sel.references(id)))
        if (many) endGesture()
        if (changed <= 0) {
            showToast(appText(nothing))
            return false
        }
        selectedKeyframe = null
        refreshNow()
        return true
    }

    /** "Time-Reverse Keyframes": a seleção acompanha (t' = primeiro + último − t em cada trilha). */
    fun timeReverseTimelineKeys(): Boolean {
        val sel = keySelection ?: return false
        val ok = keyAssist("inverter keyframes", R.string.aek_reverse_nothing) { id, refs -> engine.timeReverseKeys(id, refs) }
        if (!ok) return false
        fun mirrored(refs: Set<KeyRef>): Set<KeyRef> = refs.groupBy { Triple(it.property, it.effect, it.param) }.values
            .flatMap { group ->
                if (group.size < 2) group
                else {
                    val lo = group.minOf { it.time }
                    val hi = group.maxOf { it.time }
                    group.map { it.copy(time = lo + hi - it.time) }
                }
            }.toCollection(LinkedHashSet())
        keySelection = sel.copy(keys = mirrored(sel.keys), others = sel.others.mapValues { (_, refs) -> mirrored(refs) })
        return true
    }

    /** "Exponential Scale" entre o 1º e o último key de Escala escolhido. */
    fun exponentialScaleTimelineKeys(): Boolean =
        keyAssist("escala exponencial", R.string.aek_exp_scale_nothing) { id, refs -> engine.exponentialScaleKeys(id, refs) }

    /** Suavizador; [tolerance] = fração da amplitude de cada trilha (0,01 = 1 %). */
    fun smoothTimelineKeys(tolerance: Float): Boolean =
        keyAssist("suavizar keyframes", R.string.aek_smoother_nothing) { id, refs -> engine.smoothKeys(id, refs, tolerance) }

    /** Bézier automática / contínua / comum e vagante ([AureaEngine.KEY_MODE_BEZIER]…). */
    fun setTimelineKeyMode(mode: Int): Boolean =
        keyAssist("modo dos keyframes", R.string.aek_flags_nothing) { id, refs -> engine.setKeyTemporalMode(id, refs, mode) }

    /** Bits que TODOS os escolhidos têm ([AureaEngine.KEY_FLAG_AUTO]…); 0 sem seleção. */
    fun timelineKeyFlags(): Int {
        val sel = keySelection ?: return 0
        if (sel.isEmpty()) return 0
        var all = 0xFF
        for (id in sel.layers()) all = all and (engine.queryKeyFlags(id, sel.references(id)) and 0xFF)
        return all
    }

    /**
     * "Convert Expression to Keyframes": as trilhas dos keys escolhidos que têm
     * expressão; sem nenhuma, todas as expressões da camada (sem seleção, a
     * camada principal). Um key por quadro; a expressão fica desligada.
     */
    fun bakeExpressionKeys(): Boolean {
        val sel = keySelection?.takeIf { !it.isEmpty() }
        val ids = sel?.layers() ?: listOfNotNull(primary)
        if (ids.isEmpty()) return false
        if (playing) pause()
        if (ids.size > 1) beginGesture("converter expressao")
        var changed = 0
        for (id in ids) {
            val refs = sel?.references(id) ?: LongArray(0)
            var n = if (refs.isNotEmpty()) engine.bakeExpressionKeys(id, refs) else 0
            if (n <= 0) n = engine.bakeExpressionKeys(id, LongArray(0))
            changed += maxOf(0, n)
        }
        if (ids.size > 1) endGesture()
        if (changed <= 0) {
            showToast(appText(R.string.aek_bake_nothing))
            return false
        }
        refreshModel()
        refreshNow()
        return true
    }

    /** Motion Sketch ligado: arrastar a camada escolhida no palco grava a posição enquanto a prévia toca. */
    var motionSketch by mutableStateOf(false)
        private set
    private var sketchLayer = 0L
    private var sketchSamples = ArrayList<Double>()
    /** Posição da camada e ponto do palco (composição) no toque. */
    private var sketchOrigin: FloatArray? = null

    fun changeMotionSketch(on: Boolean) {
        if (motionSketch == on) return
        motionSketch = on
        if (!on && sketchOrigin != null) motionSketchEnd()
        if (on) showToast(appText(R.string.aek_motion_sketch_hint))
    }

    /** Começo do arrasto ([compX], [compY] em pixels da composição): a prévia começa a tocar. */
    fun motionSketchBegin(layer: Long, compX: Float, compY: Float): Boolean {
        val d = queryDetail(layer) ?: return false
        if (d.locked || d.position.size < 2) return false
        sketchLayer = layer
        sketchSamples = ArrayList()
        sketchOrigin = floatArrayOf(d.position[0], d.position[1], compX, compY)
        motionSketchSample(compX, compY)
        if (!playing) play()
        return true
    }

    /** Uma amostra do dedo no instante que a prévia mostra (quadro fracionário tocando). */
    fun motionSketchSample(compX: Float, compY: Float) {
        val o = sketchOrigin ?: return
        val frame = playheadSmooth.takeIf { !it.isNaN() } ?: playhead.toDouble()
        sketchSamples.add(frame)
        sketchSamples.add((o[0] + compX - o[2]).toDouble())
        sketchSamples.add((o[1] + compY - o[3]).toDouble())
    }

    /** Soltou: a prévia para e as amostras viram keys de posição (um passo de desfazer). Como no AE, uma captura por vez. */
    fun motionSketchEnd() {
        if (sketchOrigin == null) return
        sketchOrigin = null
        motionSketch = false
        if (playing) pause()
        val samples = sketchSamples.toDoubleArray()
        sketchSamples = ArrayList()
        val frames = if (samples.size >= 6) engine.setPositionKeys(sketchLayer, samples, 1.0, 0.5f) else 0
        if (frames > 0) {
            refreshNow()
            showToast(appText(R.string.aek_motion_sketch_done, frames))
        } else {
            showToast(appText(R.string.aek_motion_sketch_nothing))
        }
    }

    // =========================================================================
    // 1.1.1 MOTION SCULPT: a camada escolhida segue o dedo durante um trecho e
    // o gesto vira poucos keys de posição com curva (Engine::motion_sculpt).
    // Cada ajuste desfaz a aplicação anterior e aplica de novo: no fim fica um
    // passo de desfazer por gravação. Gêmeo: AureaModel (iOS).
    // =========================================================================
    /** Choose = a camada já tem um Motion Sculpt guardado: editar o mesmo ou gravar um novo. */
    enum class SculptPhase { Choose, Setup, Ready, Recording, Review }

    class SculptState(val layer: Long, startFrame: Int, val camera: Boolean, val spatialCamera: Boolean) {
        var phase by mutableStateOf(SculptPhase.Setup)
        var startFrame by mutableIntStateOf(startFrame)
        var seconds by mutableFloatStateOf(1.5f)
        /** Duração pelo gesto: grava enquanto o dedo arrasta (até 60 s) e a animação dura o mesmo. */
        var free by mutableStateOf(true)
        /** Segundos gravados até agora (o painel mostra enquanto grava). */
        var elapsed by mutableFloatStateOf(0f)
        var smoothing by mutableFloatStateOf(0.5f)
        var intensity by mutableFloatStateOf(1f)
        /** 0 como gravei, 1 constante, 2 suave (acelera e freia). */
        var speed by mutableIntStateOf(0)
        var detail by mutableFloatStateOf(0.5f)
        var follow by mutableStateOf(false)
        var orbitRange by mutableFloatStateOf(0.5f)
        /** 0..1 do tempo gravado. */
        var progress by mutableFloatStateOf(0f)
        /** Rastro do dedo (composição, x/y) enquanto grava. */
        var trail by mutableStateOf(FloatArray(0))
        /** Deslocamento do dedo desde o toque (composição): o contorno da camada acompanha. */
        var dragX by mutableFloatStateOf(0f)
        var dragY by mutableFloatStateOf(0f)
        /** O caminho e os keys aplicados (composição, x/y) para o desenho da revisão. */
        var path by mutableStateOf(FloatArray(0))
        var keys by mutableStateOf(FloatArray(0))
        /** Trecho a regravar (segundos desde o começo). */
        var partFrom by mutableFloatStateOf(0f)
        var partTo by mutableFloatStateOf(1.5f)
        internal var recStart = 0
        internal var recFrames = 0
        internal var reviewFrames = 0
        internal var recBlend = false
        internal var samples = DoubleArray(0)
        internal var applied = 0
        /** A gravação guardada na camada (Engine::motion_sculpt_take): [partes, 13 opções, amostras…]. */
        internal var savedTake: DoubleArray? = null
        /** Editando a gravação guardada: os ajustes valem para ela (sem gravar de novo). */
        var saved by mutableStateOf(false)
        /** Ao reaplicar a gravação inteira, os trechos regravados por cima voltam. */
        internal var keepParts = false
        /** Há uma gravação para ajustar (desta sessão ou a guardada na camada). */
        val hasTake: Boolean get() = applied > 0 || saved
        internal var t0 = 0L
        internal var originX = 0f
        internal var originY = 0f
        internal var lastX = 0.0
        internal var lastY = 0.0
        internal val buffer = ArrayList<Double>()
        internal val trailBuffer = ArrayList<Float>()
        internal var angularSamples = spatialCamera
        internal val touchAngles = DoubleArray(2)
        internal val overlaySamples = DoubleArray(if (spatialCamera) MAX_SCULPT_OVERLAY_POINTS * 3 else 0)
        internal val cameraOverlay = FloatArray(if (spatialCamera) 5 + MAX_SCULPT_OVERLAY_POINTS * 2 else 0)
        val endFrame: Int get() = if (spatialCamera && phase == SculptPhase.Review) recStart + reviewFrames
            else startFrame + recFramesFor(seconds)
        internal var fps = 30f
        fun recFramesFor(s: Float) = kotlin.math.max(1, kotlin.math.round(s * fps).toInt())

        internal companion object {
            // O traço exibido tem tamanho limitado; a gravação mantém todas as amostras.
            const val MAX_SCULPT_OVERLAY_POINTS = 512
        }
    }

    var sculpt by mutableStateOf<SculptState?>(null)
        private set
    private val MAX_SCULPT_SECONDS = 60f
    /** Engine::kMotionSculptOptions. */
    private val SCULPT_OPTIONS = 13

    /** Abre o Motion Sculpt na camada (o trecho começa no cabeçote). Falso = camada travada ou sem posição. */
    fun sculptOpen(layer: Long): Boolean {
        val d = queryDetail(layer) ?: return false
        val camera = d.kind == LayerType.Camera.kind
        if (camera && (groupInnerSelection != null ||
                (!sceneEditor && !com.aurea.aurea.ui.platform.PlatformFeatures.desktopAe))) return false
        if (d.locked || d.position.size < 2) {
            showToast(appText(R.string.sculpt_locked))
            return false
        }
        if (playing) pause()
        val s = SculptState(layer, playhead, camera = camera, spatialCamera = camera && sceneEditor)
        if (s.camera) {
            if (s.spatialCamera && sceneCameraView) updateSceneView(sceneYaw, scenePitch, sceneDistance)
            if (!s.spatialCamera && viewMode != 0) selectViewMode(0)
        }
        s.fps = project.fps.takeIf { it > 0f } ?: 30f
        s.partTo = s.seconds
        // Já tem um Motion Sculpt: o painel pergunta se edita o mesmo ou grava um novo.
        val take = engine.motionSculptTake(layer)
        if (take != null && take.size >= 1 + SCULPT_OPTIONS + 6) {
            s.savedTake = take
            s.phase = SculptPhase.Choose
        }
        sculpt = s
        return true
    }

    /** Editar o Motion Sculpt guardado: o mesmo gesto e os mesmos ajustes, direto no Ajustar. */
    fun sculptEdit() {
        val s = sculpt ?: return
        val take = s.savedTake ?: return
        if (s.phase != SculptPhase.Choose) return
        val o = 1
        s.startFrame = kotlin.math.round(take[o]).toInt()
        s.recStart = s.startFrame
        s.recFrames = kotlin.math.max(1, kotlin.math.round(take[o + 1]).toInt())
        s.recBlend = false
        s.smoothing = take[o + 2].toFloat().coerceIn(0f, 1f)
        s.intensity = take[o + 3].toFloat().coerceIn(0f, 1f)
        s.speed = kotlin.math.round(take[o + 4]).toInt().coerceIn(0, 2)
        s.detail = take[o + 5].toFloat().coerceIn(0f, 1f)
        if (s.camera) s.orbitRange = take[o + 6].toFloat().coerceIn(0f, 1f)
        else s.follow = take[o + 6] >= 0.5
        s.free = take[o + 9] >= 0.5
        s.seconds = take[o + 11].toFloat().takeIf { it >= 0.2f } ?: (s.recFrames / s.fps).coerceIn(0.2f, MAX_SCULPT_SECONDS)
        s.angularSamples = take[o + 12] >= 0.5
        s.samples = take.copyOfRange(1 + SCULPT_OPTIONS, take.size)
        s.keepParts = take[0] >= 0.5
        s.saved = true
        // Só desenha o caminho guardado: nada muda até mexer num ajuste.
        sculptRun(s, apply = false)
        s.partFrom = 0f
        s.partTo = s.seconds
        seek(s.startFrame)
        s.phase = SculptPhase.Review
    }

    /** Gravar um Motion Sculpt novo (começa no cabeçote, como sempre). */
    fun sculptNew() {
        val s = sculpt ?: return
        if (s.phase != SculptPhase.Choose) return
        s.savedTake = null
        s.phase = SculptPhase.Setup
    }

    fun sculptSetSeconds(seconds: Float) {
        val s = sculpt ?: return
        if (s.phase == SculptPhase.Ready || s.phase == SculptPhase.Recording) return
        s.free = false
        s.seconds = seconds.coerceIn(0.2f, 60f)
        s.partFrom = 0f
        s.partTo = s.seconds
    }

    /** Duração pelo gesto (ligado) ou o valor da régua. */
    fun sculptSetFree(on: Boolean) {
        val s = sculpt ?: return
        if (s.phase == SculptPhase.Ready || s.phase == SculptPhase.Recording) return
        s.free = on
    }

    /** Pronto para gravar: [part] = só o trecho [partFrom, partTo] (emenda no que vem depois). */
    fun sculptArm(part: Boolean) {
        val s = sculpt ?: return
        if (playing) pause()
        if (part && s.hasTake) {
            s.recStart = s.startFrame + kotlin.math.round(s.partFrom * s.fps).toInt()
            s.recFrames = s.recFramesFor(s.partTo - s.partFrom)
            s.recBlend = true
        } else {
            s.recStart = s.startFrame
            // Pelo gesto: até 60 s; o motor corta onde o dedo saiu.
            s.recFrames = s.recFramesFor(if (s.free) MAX_SCULPT_SECONDS else s.seconds)
            s.recBlend = false
            // Uma gravação inteira nova: os trechos de antes não voltam.
            s.keepParts = false
        }
        s.elapsed = 0f
        s.trail = FloatArray(0)
        s.progress = 0f
        s.dragX = 0f; s.dragY = 0f
        seek(s.recStart)
        s.phase = SculptPhase.Ready
    }

    /** O dedo começou a arrastar no palco ([compX], [compY] na composição): o tempo corre de verdade. */
    fun sculptBegin(compX: Float, compY: Float, uptimeMillis: Long): Boolean {
        val s = sculpt ?: return false
        if (s.phase != SculptPhase.Ready) return false
        if (s.spatialCamera && !engine.cameraSculptSample(s.layer, s.recStart, compX, compY, s.touchAngles)) return false
        s.buffer.clear()
        s.trailBuffer.clear()
        s.t0 = sculptTimeNanos(s, uptimeMillis)
        s.originX = compX; s.originY = compY
        s.phase = SculptPhase.Recording
        if (s.spatialCamera) {
            s.lastX = s.touchAngles[0]
            s.lastY = s.touchAngles[1]
            s.buffer.add(0.0); s.buffer.add(s.lastX); s.buffer.add(s.lastY)
        } else sculptMove(compX, compY, uptimeMillis)
        play()
        return true
    }

    /** Uma amostra do dedo; acaba sozinho quando o trecho termina. */
    fun sculptMove(compX: Float, compY: Float, uptimeMillis: Long) {
        val s = sculpt ?: return
        if (s.phase != SculptPhase.Recording) return
        val t = ((sculptTimeNanos(s, uptimeMillis) - s.t0) / 1e9).coerceAtLeast(0.0)
        if (s.spatialCamera) {
            if (!engine.cameraSculptSample(s.layer, s.recStart, compX, compY, s.touchAngles)) return
            s.lastX = s.touchAngles[0]
            s.lastY = s.touchAngles[1]
        } else if (s.camera) {
            s.lastX = compX.toDouble()
            s.lastY = compY.toDouble()
        } else {
            val d = queryDetail(s.layer) ?: return
            val parent = FloatArray(2)
            d.compToParent(compX, compY, parent)
            s.lastX = parent[0].toDouble()
            s.lastY = parent[1].toDouble()
        }
        s.buffer.add(t); s.buffer.add(s.lastX); s.buffer.add(s.lastY)
        if (!s.spatialCamera) {
            s.trailBuffer.add(compX); s.trailBuffer.add(compY)
            s.trail = s.trailBuffer.toFloatArray()
            s.dragX = compX - s.originX; s.dragY = compY - s.originY
        }
        val duration = s.recFrames / s.fps
        s.elapsed = t.toFloat()
        s.progress = (t / duration).toFloat().coerceIn(0f, 1f)
        if (t >= duration) sculptFinish(uptimeMillis)
    }

    // O palco pode receber vários eventos no mesmo quadro. Preserve os tempos do dedo.
    private fun sculptTimeNanos(s: SculptState, uptimeMillis: Long): Long =
        if (s.spatialCamera) uptimeMillis * 1_000_000L else System.nanoTime()

    /** Projeta a trajetória ao vivo ou a animação aplicada sem reconstruir a timeline. */
    internal fun projectCameraSculpt(s: SculptState): Int {
        if (!s.spatialCamera || !sceneEditor || sceneCameraView) return 0
        val recording = s.phase == SculptPhase.Recording
        val reviewing = s.phase == SculptPhase.Review
        val total = if (recording) s.buffer.size / 3 else 0
        val count = minOf(total, SculptState.MAX_SCULPT_OVERLAY_POINTS)
        for (i in 0 until count) {
            val source = if (count == 1) 0 else (i * (total - 1) / (count - 1)) * 3
            s.overlaySamples[i * 3] = s.buffer[source]
            s.overlaySamples[i * 3 + 1] = s.buffer[source + 1]
            s.overlaySamples[i * 3 + 2] = s.buffer[source + 2]
        }
        val start = if (recording || reviewing || s.phase == SculptPhase.Ready) s.recStart else s.startFrame
        val frames = when {
            reviewing -> s.reviewFrames
            recording -> s.recFrames
            else -> 0
        }
        return engine.cameraSculptOverlay(s.layer, start, frames, s.overlaySamples, count,
            s.orbitRange, s.intensity, reviewing, s.cameraOverlay)
    }

    /** Soltou (ou o tempo acabou): o gesto vira keys e a revisão abre. */
    fun sculptFinish(uptimeMillis: Long) {
        val s = sculpt ?: return
        if (s.phase != SculptPhase.Recording) return
        // O comando de tocar pode estar na fila mesmo antes de aparecer no status.
        if (s.spatialCamera || playing) pause()
        // Parado até soltar: a última posição vale até o instante em que o dedo saiu.
        val end = (sculptTimeNanos(s, uptimeMillis) - s.t0) / 1e9
        val holdThreshold = if (s.spatialCamera) 1e-6 else 0.02
        if (s.buffer.size >= 3 && end > s.buffer[s.buffer.size - 3] + holdThreshold) {
            s.buffer.add(minOf(end, s.recFrames / s.fps.toDouble())); s.buffer.add(s.lastX); s.buffer.add(s.lastY)
        }
        val previousSamples = s.samples
        val previousAngularSamples = s.angularSamples
        s.samples = s.buffer.toDoubleArray()
        s.angularSamples = s.spatialCamera
        s.buffer.clear()
        s.dragX = 0f; s.dragY = 0f
        val hasDuration = s.samples.size >= 6 && (s.samples[s.samples.size - 3] - s.samples[0]) * s.fps + 1e-6 >= 1.0
        if (!hasDuration || !sculptApply(s, replaceLast = !s.recBlend && s.applied > 0)) {
            s.samples = previousSamples
            s.angularSamples = previousAngularSamples
            showToast(appText(R.string.sculpt_nothing))
            s.phase = if (s.hasTake) SculptPhase.Review else SculptPhase.Setup
            return
        }
        seek(s.recStart)
        s.phase = SculptPhase.Review
    }

    /** Um ajuste da revisão (suavizar, intensidade, velocidade, pontos, seguir): aplica de novo a última gravação. */
    fun sculptAdjust() {
        val s = sculpt ?: return
        if (s.phase != SculptPhase.Review || s.samples.size < 6) return
        sculptApply(s, replaceLast = true)
    }

    private fun sculptApply(s: SculptState, replaceLast: Boolean): Boolean {
        if (replaceLast && s.applied > 0) {
            undo()
            s.applied--
        }
        return sculptRun(s, apply = true)
    }

    /** Monta a gravação no motor ([apply] = grava os keys; sem ele só o desenho da revisão). */
    private fun sculptRun(s: SculptState, apply: Boolean): Boolean {
        val direction = if (s.camera) s.orbitRange.toDouble() else if (s.follow) 1.0 else 0.0
        val options = doubleArrayOf(s.recStart.toDouble(), s.recFrames.toDouble(), s.smoothing.toDouble(),
            s.intensity.toDouble(), s.speed.toDouble(), s.detail.toDouble(), direction,
            if (apply) 1.0 else 0.0, if (s.recBlend) 1.0 else 0.0, if (s.free) 1.0 else 0.0,
            if (s.keepParts && !s.recBlend) 1.0 else 0.0, s.seconds.toDouble(), if (s.angularSamples) 1.0 else 0.0)
        val out = FloatArray(2 + 2 * 1200 + 3 * 128)
        val n = engine.motionSculpt(s.layer, s.samples, options, out)
        if (n <= 2) return false
        if (apply) {
            s.applied++
            refreshNow()
        }
        // O caminho do trecho gravado e os keys, na composição, para o desenho da revisão.
        val d = if (s.camera) null else queryDetail(s.layer)
        val m = out[0].toInt()
        val k = out[1].toInt()
        val p = FloatArray(2)
        val path = FloatArray(m * 2)
        for (i in 0 until m) {
            if (d != null) d.parentToComp(out[2 + i * 2], out[3 + i * 2], p) else { p[0] = out[2 + i * 2]; p[1] = out[3 + i * 2] }
            path[i * 2] = p[0]; path[i * 2 + 1] = p[1]
        }
        val keys = FloatArray(k * 2)
        val base = 2 + m * 2
        for (i in 0 until k) {
            if (d != null) d.parentToComp(out[base + i * 3 + 1], out[base + i * 3 + 2], p)
            else { p[0] = out[base + i * 3 + 1]; p[1] = out[base + i * 3 + 2] }
            keys[i * 2] = p[0]; keys[i * 2 + 1] = p[1]
        }
        s.path = path
        s.keys = keys
        val lastFrame = if (k > 0) out[base + (k - 1) * 3] else 0f
        s.reviewFrames = if (k > 0) lastFrame.toInt() else s.recFrames
        // Pelo gesto: a duração passa a ser a gravada (o trecho para regravar vale dentro dela).
        if (k > 0 && !s.recBlend) {
            if (s.free) {
                s.seconds = (lastFrame / s.fps).coerceAtLeast(0.2f)
                s.partFrom = s.partFrom.coerceAtMost(s.seconds - 0.2f).coerceAtLeast(0f)
                s.partTo = s.seconds
            }
        }
        return true
    }

    /** Toca o trecho de novo (o painel para no fim). */
    fun sculptPlay() {
        val s = sculpt ?: return
        seek(if (s.spatialCamera && s.phase == SculptPhase.Review) s.recStart else s.startFrame)
        play()
    }

    /** Pronto: os keys ficam (o caminho curvo segue editável em Mover e transformar). */
    fun sculptDone() {
        val s = sculpt ?: return
        if (playing) pause()
        sculpt = null
        if (s.applied > 0 || s.saved) {
            if (!s.camera) showMotionPath = true
            showToast(appText(R.string.sculpt_done, s.keys.size / 2))
        }
    }

    /** Descartar: desfaz tudo o que esta sessão aplicou. */
    fun sculptCancel() {
        val s = sculpt ?: return
        if (playing) pause()
        sculpt = null
        repeat(s.applied) { undo() }
    }

    /**
     * Alinhar (0 esquerda, 1 centro H, 2 direita, 3 topo, 4 centro V, 5 base)
     * ou distribuir (6 horizontal, 7 vertical): a conta é do motor (B6), um
     * passo de desfazer. As travadas ficam.
     */
    fun alignLayers(ids: Collection<Long>, mode: Int) {
        val free = layers.filter { it.id in ids && !it.locked }.map { it.id }.toLongArray()
        if (free.isEmpty()) return
        if (playing) pause()
        if (engine.alignLayers(free, mode) > 0) refreshNow()
    }

    /** Cabeçote na próxima marca (volta à primeira depois da última). */
    fun seekToNextMarker() {
        val f = markers.frames
        if (f.isEmpty()) return
        val next = f.firstOrNull { it > playhead } ?: f.first()
        seek(next)
    }

    // Omega timeline (área 03) -----------------------------------------------------
    /** Marcador anterior ao cabeçote (sem dar a volta); false = não há. Régua e TalkBack. */
    fun seekToPreviousMarker(): Boolean {
        val target = markers.frames.lastOrNull { it < playhead } ?: return false
        seek(target)
        return true
    }

    /** Marcador seguinte ao cabeçote (sem dar a volta); false = não há. */
    fun seekToFollowingMarker(): Boolean {
        val target = markers.frames.firstOrNull { it > playhead } ?: return false
        seek(target)
        return true
    }

    /**
     * Camadas com as trilhas de keyframes abertas na timeline. Na Omega a pílula
     * seleciona a camada; as trilhas abrem pelo ⋮ da camada (decisão D-1).
     */
    var timelineExpandedLayers by mutableStateOf<Set<Long>>(emptySet())

    fun toggleTimelineTracks(layer: Long) {
        val open = timelineExpandedLayers
        timelineExpandedLayers = if (layer in open) open - layer else open + layer
    }

    // =========================================================================
    // 0.5.3 — "Please let us expand group, seeing all contents of it without
    // ungrouping!!": o grupo abre NA timeline. As camadas de dentro aparecem
    // recuadas embaixo dele (miniatura e onda como as outras) e dá para
    // escolher, mover e aparar no lugar. O grupo continua grupo e a composição
    // aberta não muda; a regra (tempo de fora <-> de dentro, passo de desfazer)
    // é do motor (EngineGroupInline.cpp), a mesma do iOS.
    // =========================================================================
    /** Grupos (ids da composição aberta) com o conteúdo à vista na timeline. */
    var timelineInlineGroups by mutableStateOf<Set<Long>>(emptySet())
        private set
    /** As linhas de dentro de cada grupo aberto, relidas a cada revisão do modelo. */
    var groupInnerRows by mutableStateOf<Map<Long, List<GroupInnerRow>>>(emptyMap())
        private set
    /** A camada de dentro escolhida na timeline: (grupo, camada). Null = nenhuma. */
    private var inlineSelection by mutableStateOf<Pair<Long, Long>?>(null)
    var groupInnerSelection: Pair<Long, Long>?
        get() = inlineSelection
        private set(value) {
            if (inlineSelection == value) return
            val accepted = engine.setInlineEditTarget(value?.first ?: 0L, value?.second ?: 0L)
            inlineSelection = value.takeIf { accepted }
        }
    private var groupRowBuffer = directBuffer(64 * PodLayout.LAYER_ROW_BYTES)
    private var groupNameBlob = directBuffer(8 * 1024)

    fun isInlineGroupOpen(group: Long) = group in timelineInlineGroups

    /** O chevron do grupo: abre/fecha o conteúdo dele na timeline (não entra no grupo). */
    fun toggleInlineGroup(group: Long) {
        val open = timelineInlineGroups
        timelineInlineGroups = if (group in open) open - group else open + group
        if (group !in timelineInlineGroups && groupInnerSelection?.first == group) groupInnerSelection = null
        refreshGroupRows()
    }

    /** Escolhe uma camada de dentro (a seleção da composição aberta sai: são ids de outra tabela). */
    fun selectGroupInner(group: Long, layer: Long) {
        clearSelection()
        groupInnerSelection = group to layer
        refreshDetail()
        refreshEffects()
    }

    fun clearGroupInnerSelection() { groupInnerSelection = null }

    fun reorderGroupInner(group: Long, layer: Long, target: Long): Boolean {
        if (layer == target) return false
        val children = groupInnerRows[group] ?: return false
        val child = children.firstOrNull { it.row.id == layer } ?: return false
        val destination = children.indexOfFirst { it.row.id == target }
        if (child.row.locked || destination < 0) return false
        if (!engine.setInlineEditTarget(group, layer)) return false
        val previous = groupInnerSelection
        send { reorderLayer(layer, children.lastIndex - destination) }
        engine.setInlineEditTarget(previous?.first ?: 0L, previous?.second ?: 0L)
        refreshNow()
        return true
    }

    private fun refreshGroupRows() {
        val open = timelineInlineGroups
        if (open.isEmpty()) {
            if (groupInnerRows.isNotEmpty()) groupInnerRows = emptyMap()
            if (groupInnerSelection != null) groupInnerSelection = null
            return
        }
        // Grupo apagado/desagrupado (ou desfeito): sai da lista de abertos.
        val groups = layers.filter { it.kind == LAYER_KIND_GROUP && it.id in open }.map { it.id }
        if (groups.size != open.size) timelineInlineGroups = groups.toSet()
        val next = HashMap<Long, List<GroupInnerRow>>(groups.size * 2)
        for (g in groups) next[g] = readGroupRows(g)
        if (next != groupInnerRows) groupInnerRows = next
        inlineCreatedAfter?.let { (group, before) ->
            next[group]?.firstOrNull { it.row.id !in before }?.let { child ->
                inlineCreatedAfter = null
                groupInnerSelection = group to child.row.id
            }
        }
        groupInnerSelection?.let { (g, id) -> if (next[g]?.any { it.row.id == id } != true) groupInnerSelection = null }
    }

    private fun readGroupRows(group: Long): List<GroupInnerRow> {
        var capacity = groupRowBuffer.capacity() / PodLayout.LAYER_ROW_BYTES
        while (true) {
            val n = max(0, engine.queryGroupLayers(group, groupRowBuffer, capacity, groupNameBlob))
            var used = 0
            var namesFull = false
            for (i in 0 until n) {
                val b = i * PodLayout.LAYER_ROW_BYTES
                used = max(used, groupRowBuffer.getInt(b + PodLayout.LAYER_OFF_NAME_OFFSET) + groupRowBuffer.getInt(b + PodLayout.LAYER_OFF_NAME_LENGTH))
                namesFull = namesFull || groupRowBuffer.getInt(b + PodLayout.LAYER_OFF_RESERVED0) and PodLayout.LAYER_NAME_BUFFER_FULL != 0
            }
            val full = n >= capacity
            if (!full && (!namesFull || groupNameBlob.capacity() >= MAX_LAYER_NAME_BUFFER)) {
                val names = snapshotLayerNames(groupNameBlob, used)
                return List(n) {
                    GroupInnerRow(group, LayerRow.read(groupRowBuffer, it, names),
                        groupRowBuffer.getInt(it * PodLayout.LAYER_ROW_BYTES + PodLayout.LAYER_OFF_RESERVED0) and 1 != 0)
                }
            }
            if (full) {
                capacity *= 2
                groupRowBuffer = directBuffer(capacity * PodLayout.LAYER_ROW_BYTES)
            }
            if (namesFull && groupNameBlob.capacity() < MAX_LAYER_NAME_BUFFER) groupNameBlob = directBuffer(groupNameBlob.capacity() * 2)
        }
    }

    /** Mover/esticar camadas de dentro (tempo de fora). false = o grupo não anda 1:1 ou a borda passou do começo. */
    fun setGroupLayerRanges(group: Long, ids: LongArray, starts: IntArray, ends: IntArray): Boolean {
        if (ids.isEmpty()) return false
        if (playing) pause()
        val code = engine.setGroupLayerRanges(group, ids, LongArray(ids.size) { starts[it].toLong() },
            LongArray(ids.size) { ends[it].toLong() })
        refreshNow()
        return code == 0
    }

    /** Aparar o início (0) ou o fim (1) de uma camada de dentro; `frame` no tempo de fora. */
    fun trimGroupClip(group: Long, layer: Long, operation: Int, frame: Int): Boolean {
        if (playing) pause()
        val changed = engine.editGroupClipTime(group, layer, operation, frame.toLong())
        refreshNow()
        return changed
    }

    fun queryGroupWaveform(group: Long, layer: Long, startFrame: Double, framesPerBucket: Double, count: Int, out: java.nio.ByteBuffer): Int =
        if (engineReady) engine.queryGroupWaveform(group, layer, startFrame, framesPerBucket, count, out) else 0

    /**
     * Barra de informação do gesto da timeline (mover, aparar, arrastar
     * keyframe): pares rótulo–valor na ordem; null = sem barra. A timeline
     * escreve; quem mostra é a timeline (e, quando ligada, a barra de reprodução).
     */
    var timelineInfo by mutableStateOf<List<Pair<String, String>>?>(null)

    /**
     * Alça de velocidade do foco (P1-8): estica a camada para [start, end)
     * mantendo o trecho da fonte (a velocidade muda), num passo de desfazer.
     */
    fun stretchLayerSpan(layer: Long, start: Int, end: Int): Boolean {
        val ok = engine.stretchLayerSpan(layer, start.toLong(), end.toLong())
        if (ok) { thumbnails.unalias(layer); refreshNow() }
        return ok
    }

    /** "Marcas": marca (ou desmarca) o frame do cabeçote. */
    fun toggleMarker() = toggleMarkerAt(playhead)

    /** Marca (ou desmarca) um frame qualquer, sempre com aviso na tela. */
    fun toggleMarkerAt(frame: Int) {
        // Música tocando: TAP → marca, TAP → marca… sem parar o som.
        if (playing) {
            markBeatLive()
            return
        }
        // Nada de pause/seek: o cabeçote já está no frame, e um seek aqui era
        // uma descontinuidade (decoder re-posicionado, som re-preparado) — e,
        // com o status atrasado, voltava ao cabeçote VELHO (o "começa do
        // início"). Se o motor já estiver tocando, ele marca no relógio.
        val f = frame.coerceIn(0, max(0, project.durationFrames - 1))
        val on = engine.toggleMarker(f.toLong())
        refreshNow()
        showToast(if (on) appText(R.string.msg_marca_adicionada) else appText(R.string.msg_marca_removida))
    }

    /**
     * Marca de batida ao vivo: o motor lê o relógio do áudio no instante do
     * toque (não o último quadro desenhado). Não pausa, não faz seek, não
     * alterna (toques rápidos no mesmo quadro não apagam) e não mostra toast —
     * quem toca no ritmo não pode ser interrompido. Só as marcas recarregam.
     */
    fun markBeatLive(): Boolean {
        if (engine.markBeatLive() < 0) return false
        refreshMarkers()
        return true
    }

    var detectingBeats by mutableStateOf(false)
        private set
    private val beatHandler = android.os.Handler(android.os.Looper.getMainLooper())

    /**
     * "Detectar batidas" no som da camada escolhida. Decodifica o áudio fora da
     * UI (thread do ciclo de vida: o motor não fecha no meio).
     */
    fun detectBeats() = detectBeatsForLayer(primary)

    fun detectBeatsForLayer(id: Long?) {
        if (!ready || destroyed || projectWork || exporter.busy) return
        val row = layers.firstOrNull { it.id == id }
        if (id == null || row == null || (row.kind != com.aurea.aurea.ui.theme.LayerType.Audio.kind && row.kind != com.aurea.aurea.ui.theme.LayerType.Video.kind)) {
            showToast(appText(R.string.msg_escolha_uma_camada_de_audio_ou))
            return
        }
        if (detectingBeats) return
        val session = projectGeneration
        val compositionId = composition?.id
        detectingBeats = true
        pause()
        showToast(appText(R.string.msg_detectando_batidas))
        enqueueLifecycle {
            val bpm = DoubleArray(1)
            var result = -ERRC_IO.toLong()
            try {
                // Análise longa: fora do lifecycleLock (a main o usa nos callbacks de superfície).
                result = if (ready) engine.detectBeats(id, bpm) else -1L
            } catch (failure: Exception) {
                Log.w(TAG, "beat analysis failed", failure)
            } catch (failure: OutOfMemoryError) {
                result = -8L // aurea::Errc::OutOfMemory
                Log.w(TAG, "beat analysis exceeded available memory", failure)
            } finally {
                val n = result
                beatHandler.post {
                    if (destroyed) return@post
                    detectingBeats = false
                    if (!ready || projectGeneration != session || composition?.id != compositionId) return@post
                    refreshNow()
                    when {
                        n > 0 && bpm[0].isFinite() && bpm[0] in 0.0..Int.MAX_VALUE.toDouble() ->
                            showToast(appText(R.string.msg_batidas_bpm, n, bpm[0].roundToInt()))
                        n == 0L -> showToast(appText(R.string.msg_nenhuma_batida_clara_neste_som))
                        n == -8L -> showToast(appText(R.string.ac_beats_too_long))   // aurea::Errc::OutOfMemory
                        else -> showToast(appText(R.string.msg_nao_foi_possivel_analisar_o_som,
                            if (n < 0) -n else ERRC_IO.toLong()))
                    }
                }
            }
        }
    }

    /** A limpeza de som em andamento (uma de cada vez); nulo = nenhuma. */
    var audioClean by mutableStateOf<AudioCleanJob?>(null)
        private set

    fun audioCleanState(layer: Long): AudioCleanApplied {
        val v = FloatArray(3)
        return if (ready && engine.audioCleanState(layer, v)) AudioCleanApplied(v[0], v[1], v[2] > 0f) else AudioCleanApplied()
    }

    /** Remove o ruído e melhora a voz (0..1 cada). Os dois em 0 voltam ao som original na hora. */
    fun cleanLayerAudio(layer: Long, denoise: Float, voice: Float) {
        if (denoise <= 0f && voice <= 0f) {
            if (!ready || destroyed || projectWork || audioClean != null) return
            val code = engine.cleanLayerAudio(layer, 0f, 0f, "")
            refreshNow(); refreshDetail()
            if (code != 0) showToast(humanError(code))
            return
        }
        runAudioClean(AudioCleanJob(layer, false, denoise, voice), R.string.aclean_done) { engine.cleanLayerAudio(layer, denoise, voice, it) }
    }

    /** Voz e instrumental em duas camadas; o som original fica mudo. Um desfazer. */
    fun splitLayerVoice(layer: Long) {
        val voiceName = appText(R.string.aclean_layer_voice)
        val musicName = appText(R.string.aclean_layer_music)
        runAudioClean(AudioCleanJob(layer, true, 0f, 0f), R.string.aclean_split_done) { engine.splitLayerVoice(layer, it, voiceName, musicName) }
    }

    fun cancelAudioClean() {
        if (audioClean != null) engine.audioCleanProgress(cancel = true)
    }

    /** Numa linha própria: um som longo leva minutos e a fila do projeto (salvar, abrir) não pode esperar. */
    private fun runAudioClean(job: AudioCleanJob, done: Int, work: (folder: String) -> Int) {
        if (!ready || destroyed || projectWork || exporter.busy || audioClean != null) return
        val session = projectGeneration
        audioClean = job
        val poll = object : Runnable {
            override fun run() {
                if (destroyed || audioClean !== job) return
                // Outro projeto aberto: o resultado não serve mais.
                val now = engine.audioCleanProgress(cancel = projectGeneration != session)
                if (now >= 0f) job.progress = now.coerceIn(0f, 1f)
                beatHandler.postDelayed(this, 200)
            }
        }
        beatHandler.postDelayed(poll, 200)
        kotlin.concurrent.thread(name = "aurea-audio-clean", priority = Thread.MIN_PRIORITY + 2) {
            val code = try {
                val folder = File(File(getApplication<Application>().filesDir, "projetos"), "midia").apply { mkdirs() }
                work(folder.absolutePath)
            } catch (failure: Exception) {
                Log.w(TAG, "audio clean failed", failure)
                ERRC_IO
            } catch (failure: OutOfMemoryError) {
                8 // aurea::Errc::OutOfMemory
            }
            beatHandler.post {
                if (destroyed) return@post
                audioClean = null
                if (!ready || projectGeneration != session) return@post
                refreshNow()
                refreshDetail()
                showToast(if (code == 0) appText(done) else humanError(code))
            }
        }
    }

    var duckingAudio by mutableStateOf(false)
        private set

    /**
     * Abaixa [music] enquanto [voice] fala: o motor acha as falas e grava os keyframes de
     * volume num desfazer só. Decodifica o som fora da UI.
     */
    fun duckAudio(music: Long, voice: Long, amountDb: Float, sensitivity: Float, down: Float, up: Float) {
        if (!ready || destroyed || projectWork || exporter.busy || duckingAudio) return
        val session = projectGeneration
        val compositionId = composition?.id
        duckingAudio = true
        pause()
        enqueueLifecycle {
            var result = -ERRC_IO.toLong()
            try {
                result = if (ready) engine.duckAudio(music, voice, amountDb, sensitivity, down, up) else -5L
            } catch (failure: Exception) {
                Log.w(TAG, "audio ducking failed", failure)
            } catch (failure: OutOfMemoryError) {
                result = -8L // aurea::Errc::OutOfMemory
            } finally {
                val found = result
                beatHandler.post {
                    if (destroyed) return@post
                    duckingAudio = false
                    if (!ready || projectGeneration != session || composition?.id != compositionId) return@post
                    refreshNow()
                    refreshDetail()
                    showToast(when {
                        found > 0 -> appText(R.string.duck_done, found.toInt())
                        found == 0L -> appText(R.string.duck_none)
                        found == -1L -> appText(R.string.duck_not_together)
                        found == -3L -> appText(R.string.duck_need_voice)
                        found == -6L -> appText(R.string.duck_expression)
                        else -> humanError(-found.toInt())
                    })
                }
            }
        }
    }

    // --- Lote X do AE (só o Aurea PC chama; os textos ficam em desktop/) ----------
    var convertingAudio by mutableStateOf(false)
        private set

    /**
     * Convert Audio to Keyframes: nulo `name` com três controles deslizantes
     * (esquerdo, direito, ambos). `layer` nulo = o som da composição. Decodifica
     * fora da UI; `done` recebe na UI o id do nulo (> 0, já selecionado) ou −Errc.
     */
    fun audioToKeyframes(layer: Long?, name: String, done: (Long) -> Unit) {
        if (!ready || destroyed || projectWork || exporter.busy || convertingAudio) return
        val session = projectGeneration
        val compositionId = composition?.id
        convertingAudio = true
        enqueueLifecycle {
            var result = -ERRC_IO.toLong()
            try {
                result = if (ready) engine.audioToKeyframes(layer ?: 0L, name) else -1L
            } catch (failure: Exception) {
                Log.w(TAG, "audio to keyframes failed", failure)
            } catch (failure: OutOfMemoryError) {
                result = -8L // aurea::Errc::OutOfMemory
            } finally {
                val made = result
                beatHandler.post {
                    if (destroyed) return@post
                    convertingAudio = false
                    if (!ready || projectGeneration != session || composition?.id != compositionId) return@post
                    refreshNow()
                    if (made > 0) select(made)
                    done(made)
                }
            }
        }
    }

    /** Create Shapes from Text (`asMasks` falso) ou Create Masks from Text. Id da camada criada (selecionada) ou −Errc. */
    fun textToVector(layer: Long, asMasks: Boolean): Long {
        if (!ready || destroyed) return -1L
        val made = engine.textToVector(layer, asMasks)
        if (made <= 0) return made
        refreshNow()
        select(made)
        refreshDetail()
        return made
    }

    // --- Nulo e parentesco --------------------------------------------------------
    fun addLight(kind: Int) {
        val id = engine.addLight(kind)
        if (id < 0) { errorMessage = appText(R.string.scene_light_failed); return }
        refreshNow(); select(id)
    }
    fun lightInfo(): FloatArray? = primary?.let { engine.lightInfo(it) }
    val builtinPropertySchema by lazy {
        com.aurea.aurea.engine.BuiltinPropertySchema.parse(engine.builtinPropertySchemaJson())
    }

    /** Color components share one history step while retaining their native tracks. */
    fun toggleBuiltinPropertyKeyframe(domain: String, material: Int,
        spec: com.aurea.aurea.engine.BuiltinPropertySpec, values: FloatArray, component: Int? = null) {
        val id = primary ?: return
        val d = detail ?: return
        if (d.locked) return
        val time = d.localFrame(playhead)
        val components = component?.let { listOf(it) } ?: (0 until spec.components).toList()
        val tracks = components.mapNotNull { c -> spec.track(domain, material, c)?.let { c to it } }
        if (tracks.isEmpty()) return
        val here = keysForLayer(id).orEmpty().filter { key ->
            key.time == time && tracks.any { (_, track) ->
                key.property == track.property && key.effectIndex == track.effectIndex && key.paramIndex == track.paramIndex
            }
        }
        group("keyframe ${spec.id}") {
            if (here.isNotEmpty()) here.forEach { deleteKeyframe(id, it.property, it.effectIndex, it.paramIndex, it.time) }
            else tracks.forEach { (c, track) ->
                insertKeyframe(id, track.property, track.effectIndex, track.paramIndex, time, spec.value(values, c))
            }
        }
    }
    fun setLightParam(param: Int, value: Float) {
        val id = primary ?: return
        send { engine.setLightParam(id, param, value) }; refreshNow()
    }
    fun toggleLightKey(param: Int, value: Float) {
        val id = primary ?: return
        val d = detail ?: return
        val property = when (param) { in 1..4 -> 20 + param; 6 -> 25; 7 -> 26; else -> return }
        send {
            if (keysForLayer(id).orEmpty().any { it.property == property && it.effectIndex == NO_EFFECT && it.time == d.localFrame(playhead) }) deleteKeyframe(id, property, NO_EFFECT, 0, d.localFrame(playhead))
            else insertKeyframe(id, property, NO_EFFECT, 0, d.localFrame(playhead), value)
        }
        refreshNow()
    }

    // --- Lente da câmera 3D ---------------------------------------------------------
    /**
     * Lente da câmera selecionada (ver `AureaEngine.cameraLens`): [0] mm, [1] FOV°,
     * [2] DOF, [3] distância de foco (px), [4] f/, [5] desfoque ×, [6] px/m,
     * [7] máscara de trilhas com keyframe, [8] ativa. Relida com o detalhe.
     */
    var cameraLens by mutableStateOf<FloatArray?>(null)
        private set

    /**
     * Escreve um parâmetro da lente (`CAMERA_LENS_*`). Trilha com keyframe →
     * keyframe no cabeçote; senão o valor parado. Num arrasto, abra
     * `beginGesture`/`endGesture` em volta (um passo de desfazer).
     */
    fun setCameraLens(param: Int, value: Float) {
        val id = primary ?: return
        if (detail?.locked == true) { showToast(appText(R.string.editor_camada_bloqueada)); return }
        if (!value.isFinite()) return
        send { engine.setCameraParam(id, param, value) }
        refreshNow()
    }

    /** Trilha animável de um parâmetro da lente (DOF ligado não anima). */
    fun cameraLensTrack(param: Int): Int? = when (param) {
        CAMERA_LENS_FOCAL -> TrackProperty.FOCAL_LENGTH
        CAMERA_LENS_FOCUS -> TrackProperty.FOCUS_DISTANCE
        CAMERA_LENS_APERTURE -> TrackProperty.APERTURE
        CAMERA_LENS_BLUR -> TrackProperty.CAMERA_BLUR
        else -> null
    }

    /** ◇ da lente: keyframe no cabeçote alterna; o valor é o atual da lente. */
    fun toggleCameraLensKey(param: Int) {
        val id = primary ?: return
        val d = detail ?: return
        val lens = cameraLens ?: return
        val property = cameraLensTrack(param) ?: return
        val value = when (param) {
            CAMERA_LENS_FOCAL -> lens[0]
            CAMERA_LENS_FOCUS -> lens[3]
            CAMERA_LENS_APERTURE -> lens[4]
            else -> lens[5]
        }
        val here = keysForLayer(id).orEmpty().any { it.property == property && it.effectIndex == NO_EFFECT && it.time == d.localFrame(playhead) }
        group(if (here) "remover keyframe" else "adicionar keyframe") {
            if (here) deleteKeyframe(id, property, NO_EFFECT, 0, d.localFrame(playhead))
            else insertKeyframe(id, property, NO_EFFECT, 0, d.localFrame(playhead), value)
        }
    }

    /** Pick Focus armado: o próximo toque no palco mede a distância de foco. */
    var focusPick by mutableStateOf(false)
        private set

    /** "Tocar para focar": arma o próximo toque no palco (a mira segue o dedo). */
    fun armPickFocus() {
        val id = primary ?: return
        if (detail?.kind != com.aurea.aurea.ui.theme.LayerType.Camera.kind) { showToast(appText(R.string.lens_msg_not_camera)); return }
        if (detail?.locked == true) { showToast(appText(R.string.editor_camada_bloqueada)); return }
        pause()
        cancelMotionPick()
        pickBoxes = floatArrayOf(0f, 0f)
        focusPick = true
        showToast(appText(R.string.lens_msg_tap_to_focus))
    }
    fun cancelFocusPick() { focusPick = false; pickCursor = null; pickBoxes = floatArrayOf(17f, 65f) }
    /** Soltou o dedo em (x, y) da composição: mede e grava a distância de foco (um desfazer). */
    fun finishFocusPick(compX: Float, compY: Float) {
        val id = primary
        focusPick = false; pickCursor = null; pickBoxes = floatArrayOf(17f, 65f)
        if (id == null || detail?.kind != com.aurea.aurea.ui.theme.LayerType.Camera.kind) return
        val distance = engine.pickFocusDistance(id, compX, compY)
        if (!(distance >= 0f) || !distance.isFinite()) { showToast(appText(R.string.lens_msg_nothing_there)); return }
        // Um comando = um passo de desfazer (o motor grava keyframe se a trilha anima).
        send { engine.setCameraParam(id, CAMERA_LENS_FOCUS, distance) }
        refreshNow()
        showToast(appText(R.string.lens_msg_focus_set, com.aurea.aurea.ui.ds.numeroPtBr(distance, 0)))
    }

    fun addCamera() {
        val id = engine.addCamera()
        if (id < 0) { errorMessage = appText(R.string.msg_nao_foi_possivel_criar_a_camera, -id); return }
        refreshNow()
        select(id)
    }

    // ---- Real Camera: platform poses; native state, playback and keyframes ----

    fun startRealCamera() {
        val id = engine.addCamera()
        if (id < 0) { errorMessage = appText(R.string.msg_nao_foi_possivel_criar_a_camera, -id); return }
        if (sceneEditor) exitSceneEditor()
        pause()
        refreshNow()
        select(id)
        if (!engine.realCameraStart(id)) {
            showToast(appText(R.string.real_camera_tracking_failed))
            return
        }
        com.aurea.aurea.editor.RealCamera.reset()
        com.aurea.aurea.editor.RealCamera.session = com.aurea.aurea.editor.RealCameraSession(id)
    }

    /** OpenGL camera-to-world pose; no UI playhead or cached playing decision. */
    fun realCameraSample(pose: FloatArray, timestampNs: Long, positional: Boolean): Boolean =
        !destroyed && engine.realCameraSample(pose, timestampNs, positional,
            com.aurea.aurea.editor.RealCamera.sensitivity, com.aurea.aurea.editor.RealCamera.inverted)

    fun realCameraHold(): Boolean = !destroyed && engine.realCameraHold()

    fun realCameraStatus(): LongArray = if (destroyed) longArrayOf(0, 0, -1, 0) else engine.realCameraStatus()

    fun realCameraRecord(record: Boolean): Boolean {
        if (destroyed) return false
        val accepted = engine.realCameraRecord(record)
        syncRealCameraStatus()
        refreshNow()
        return accepted
    }

    fun syncRealCameraStatus() {
        val native = realCameraStatus()
        if (native.size != 4) return
        if (native[0] == 0L) com.aurea.aurea.editor.RealCamera.session = null
        com.aurea.aurea.editor.RealCamera.recording = native[1] != 0L
        com.aurea.aurea.editor.RealCamera.lastFrame = native[2].toInt()
        com.aurea.aurea.editor.RealCamera.positional = native[3] != 0L
    }

    /** Andar da Real Camera: [direction] +1 frente, −1 trás, 0 parado (velocidade e profundidade do painel). */
    fun realCameraWalk(direction: Int) {
        if (destroyed) return
        val cam = com.aurea.aurea.editor.RealCamera
        engine.realCameraWalk(direction.coerceIn(-1, 1) * cam.walkSpeed, cam.depthScale)
    }

    fun realCameraRecenter() {
        if (!destroyed) engine.realCameraRecenter()
        syncRealCameraStatus()
        refreshNow()
    }

    fun realCameraStop() {
        if (!destroyed) engine.realCameraStop()
        com.aurea.aurea.editor.RealCamera.reset()
        com.aurea.aurea.editor.RealCamera.session = null
        if (!destroyed) refreshNow()
    }

    fun addNull(threeD: Boolean) {
        val id = engine.addNull(threeD)
        if (id < 0) {
            errorMessage = appText(R.string.msg_nao_foi_possivel_criar_o_nulo, -id)
            return
        }
        refreshNow()
        select(id)
    }

    /**
     * Liga (ou solta, `parent` = 0) o pai da camada. O motor compensa: a camada
     * fica onde está na tela e passa a seguir o pai dali em diante.
     */
    fun setParent(layer: Long, parent: Long) {
        setParentMany(listOf(layer), parent)
    }

    // --- Prender a um osso (0.5.2) ----------------------------------------------
    fun modelAttachBones(model: Long): IntArray = engine.modelAttachBones(model)
    fun boneName(model: Long, node: Int): String = engine.modelNodeName(model, node)
    fun layerParentBone(layer: Long): Int = engine.layerParentBone(layer)

    /** Prende [layer] ao osso [node] do modelo [model] (−1 = solta); [label] vai no aviso. */
    fun setLayerParentBone(layer: Long, model: Long, node: Int, label: String = "") {
        if (playing) pause()
        val ok = engine.setLayerParentBone(layer, model, node)
        refreshNow()
        when {
            !ok -> showToast(appText(R.string.bone_attach_failed))
            node >= 0 -> showToast(appText(R.string.bone_attach_done, label))
            else -> showToast(appText(R.string.bone_attach_released))
        }
    }

    /** Vários filhos para o mesmo pai (0 = soltar), num passo de desfazer. */
    fun setParentMany(ids: Collection<Long>, parent: Long) {
        val rows = editingLayers
        val children = ids.filter { it != parent }
        if (children.isEmpty()) return
        // Bug #9c: o motor liga todas de uma vez (Engine::set_parent_many) — um passo
        // de desfazer, compensação de cada filho e as bloqueadas de fora.
        val changed = engine.setParentMany(children.toLongArray(), parent)
        refreshNow()
        if (changed < 0) {
            val reason = if (rows.any { it.id in children && it.locked }) R.string.editor_camada_bloqueada_desbloqueie_editar
                else R.string.editor_parent_link_failed
            showToast(appText(reason))
            return
        }
        if (parent != 0L) showToast(appText(R.string.msg_camada_s_seguindo_o_pai_escolhido, changed))
    }

    /**
     * "Vincular a novo nulo": o motor cria um nulo no centro das camadas (3D se
     * alguma é 3D) e faz dele o pai de todas — nada sai do lugar na tela. Um
     * passo de desfazer; o nulo novo fica selecionado.
     */
    fun parentSelectionToNewNull(ids: Collection<Long> = editingSelection) {
        if (ids.isEmpty()) return
        val group = groupInnerSelection?.first
        val id = engine.parentToNewNull(ids.toLongArray())
        if (id < 0) {
            errorMessage = appText(R.string.msg_nao_foi_possivel_criar_o_nulo, -id)
            return
        }
        refreshNow()
        if (group != null) selectGroupInner(group, id) else select(id)
        val rows = editingLayers
        val linked = rows.count { rows.getOrNull(it.parentIndex)?.id == id }
        showToast(appText(R.string.msg_camadas_seguindo_novo_nulo, linked))
    }

    /** Pais possíveis para todas: nenhuma das escolhidas nem descendente delas. */
    fun parentCandidatesForAll(ids: Collection<Long>): List<LayerRow> {
        if (ids.isEmpty()) return emptyList()
        val rows = editingLayers
        val selected = ids.toSet()
        if (rows.count { it.id in selected } != selected.size) return emptyList()
        return rows.filterIndexed { i, _ ->
            var cur = i
            var steps = 0
            // Omega grid: cadeia de pais sem teto (o limite só corta um ciclo).
            while (cur >= 0 && cur < rows.size && steps <= rows.size) {
                if (rows[cur].id in selected) return@filterIndexed false
                cur = rows[cur].parentIndex
                steps++
            }
            steps <= rows.size
        }
    }

    // --- Forma ------------------------------------------------------------------
    /** Ladrilho `preset` da aba Forma: nova camada no centro, já escolhida. */
    fun addShape(preset: Int) {
        val id = engine.addShape(preset)
        if (id < 0) {
            errorMessage = appText(R.string.msg_nao_foi_possivel_criar_a_forma, -id)
            return
        }
        refreshNow()
        select(id)
    }

    fun setShapeFill(r: Float, g: Float, b: Float, a: Float) {
        val id = primary ?: return
        send { setShapeFill(id, r, g, b, a) }
        refreshDetailSoon()
    }

    fun setShapeStroke(r: Float, g: Float, b: Float, a: Float) {
        val id = primary ?: return
        send { setShapeStroke(id, r, g, b, a) }
        refreshDetailSoon()
    }

    /**
     * Parâmetro da forma. Do 1 ao 14 (raio, lados, raio interno, contorno,
     * largura, altura e os das formas paramétricas — profundidade, ponta,
     * espessura, abertura, ponta e haste da seta, amplitude, variante) é
     * ANIMÁVEL: com keyframes, grava no cabeçote; parado, muda o valor. O 0
     * (tipo da forma) continua sendo um comando.
     */
    fun setShapeParam(param: Int, value: Float, continuing: Boolean = false) {
        val id = primary ?: return
        if (param >= 1) {
            engine.setShapeParamAnim(id, param, value, continuing)
            refreshDetail()
            return
        }
        send { setShapeParam(id, param, value) }
        refreshDetail()
    }

    /** Liga/desliga o keyframe do parâmetro da forma no cabeçote. */
    fun toggleShapeParamKey(param: Int) {
        val id = primary ?: return
        if (engine.toggleShapeParamKey(id, param)) refreshNow()
    }

    /** Valores da forma no cabeçote + bits de animado + bits de keyframe aqui. */
    var shapeParams by mutableStateOf<FloatArray?>(null)
        private set

    // --- Omega aparência (área 05): Cor e preenchimento, Borda e sombra, ímã ---------
    /**
     * Preenchimento da forma no cabeçote (`Engine::query_shape_fill`, 24 valores):
     * [0] tipo 0 cor/1 degradê, [1] degradê 0 linear/1 radial/2 angular, [2] preenchido,
     * [3..6] cor, [7..10] início, [11..14] fim, [15..18] pontas, [19] animados, [20] keyframe aqui,
     * [21] 1 = forma aceita, [22..23] caixa. Nulo fora de forma SDF.
     */
    /** Preenchimento de qualquer forma (o quadradinho do cabeçalho na timeline da UI v2). */
    internal fun shapeFillOf(layer: Long): FloatArray? = if (destroyed || !ready) null else engine.queryShapeFill(layer)
    /** Parâmetros de qualquer forma viva ([0] tipo, [2] lados), para a silhueta do mesmo cabeçalho. */
    internal fun shapeParamsOf(layer: Long): FloatArray? = if (destroyed || !ready) null else engine.queryShapeParams(layer)
    var shapeFill by mutableStateOf<FloatArray?>(null)
        private set

    /** 0 nenhum, 1 cor sólida, 2 degradê (um passo de desfazer). */
    fun setShapeFillMode(mode: Int) {
        val id = primary ?: return
        if (detail?.locked == true) { showToast(appText(R.string.editor_camada_bloqueada)); return }
        if (engine.setShapeFillMode(id, mode)) refreshNow()
    }

    /** 0 linear, 1 radial, 2 angular. */
    fun setShapeGradientType(type: Int) {
        val id = primary ?: return
        if (engine.setShapeGradientType(id, type)) refreshNow()
    }

    /**
     * Grupo do preenchimento: 0 cor, 1 cor do início, 2 cor do fim (RGBA sRGB 0..1),
     * 3 ponta inicial, 4 ponta final (x, y relativos à caixa). Com keyframe no grupo,
     * grava no cabeçote. Arrasto: abra [beginGesture] antes (um passo de desfazer).
     */
    fun setShapeFillValue(group: Int, values: FloatArray) {
        val id = primary ?: return
        if (values.any { !it.isFinite() }) return
        if (engine.setShapeFillValue(id, group, values)) refreshDetail()
    }

    /** ◆ do grupo do preenchimento (keyframe no cabeçote ↔ tira). */
    fun toggleShapeFillKey(group: Int) {
        val id = primary ?: return
        if (engine.toggleShapeFillKey(id, group)) refreshNow()
    }

    /** Borda e sombra: põe uma borda (Dentro, branca, 6 px) ou liga a sombra. Devolve o id do efeito. */
    fun addDecoration(role: Int): Int {
        val id = primary ?: return -1
        if (detail?.locked == true) { showToast(appText(R.string.editor_camada_bloqueada)); return -1 }
        val effect = engine.decorationAdd(id, role)
        if (effect >= 0) refreshNow()
        return effect
    }

    /** Reordena a borda dentro das bordas ([slot] 0 = a primeira). */
    fun moveDecoration(effectId: Int, slot: Int) {
        val id = primary ?: return
        if (engine.decorationMove(id, effectId, slot)) refreshNow()
    }

    /** Deslocamento X/Y (px) da sombra (vira direção/distância no motor). */
    fun setShadowOffset(effectId: Int, dx: Float, dy: Float) {
        val id = primary ?: return
        if (!dx.isFinite() || !dy.isFinite()) return
        if (engine.decorationSetShadowOffset(id, effectId, dx, dy)) refreshNow()
    }

    /** [dx, dy] da sombra no cabeçote. */
    fun shadowOffset(effectId: Int): FloatArray? = primary?.let { engine.decorationShadowOffset(it, effectId) }

    /**
     * Alvos do ímã da camada principal no cabeçote: pares (valor, guia) — [axis] 0/1 posição
     * X/Y (guia em px da composição), 2/3 larguras/alturas das outras camadas.
     */
    fun snapTargets(axis: Int, layer: Long? = primary): List<Pair<Float, Float>> {
        val id = layer ?: return emptyList()
        val raw = engine.querySnapTargets(id, axis) ?: return emptyList()
        return List(raw.size / 2) { raw[it * 2] to raw[it * 2 + 1] }
    }

    /** Linhas-guia do ímã no palco (px da composição): X verticais, Y horizontais. Vazias = nada. */
    var snapGuideX by mutableStateOf<Float?>(null)
    var snapGuideY by mutableStateOf<Float?>(null)

    /**
     * Conta-gotas ao vivo no palco (P1-1): ligado pelo seletor de cor; `onSample`/`onCommit` recebem RGBA sRGB.
     * 0.4.5: [skipLayer]/[skipEffect] = amostrar com esse efeito desligado SÓ na captura (a cor que entra
     * nele: o verde antes do Chroma Key); [collapsed] = veio da tela cheia, que se recolheu (o painel de
     * ajustes também some e o palco mostra o "Cancelar"); o pedido sai sozinho no commit/cancelar.
     */
    class EyedropperRequest(
        val onSample: (FloatArray) -> Unit,
        val onCommit: (FloatArray) -> Unit,
        val onCancel: () -> Unit,
        val skipLayer: Long = 0L,
        val skipEffect: Int = -1,
        val collapsed: Boolean = false,
    )
    var eyedropper by mutableStateOf<EyedropperRequest?>(null)

    /** Trajetória (P1-3): o painel Mover pede a linha da posição no palco. */
    var showMotionPath by mutableStateOf(false)

    // --- Tempo do clipe --------------------------------------------------------
    fun setLayerSpeed(speed: Float) {
        val id = primary ?: return
        val d = detail
        val v = speed.coerceIn(0.05f, 16f)
        // Com keyframe, mexer grava/atualiza o keyframe no cabeçote (como o volume).
        if (d != null && d.speedAnimated) send { insertKeyframe(id, TrackProperty.SPEED, -1, 0, d.localFrame(playhead), v) }
        else send { setLayerSpeed(id, v) }
        thumbnails.unalias(id)
        refreshNow()
    }

    /** Liga/desliga keyframe de velocidade no cabeçote. */
    fun toggleSpeedKeyframe() {
        val id = primary ?: return
        val d = detail ?: return
        val at = keysForLayer(id).orEmpty().any { it.property == TrackProperty.SPEED && it.time == d.localFrame(playhead) }
        if (at) send { deleteKeyframe(id, TrackProperty.SPEED, -1, 0, d.localFrame(playhead)) }
        else send { insertKeyframe(id, TrackProperty.SPEED, -1, 0, d.localFrame(playhead), d.speed.coerceIn(0.05f, 16f)) }
        refreshNow()
    }

    /** 0.4.6: caminho de movimento — muda a cada alça puxada (o palco refaz a curva). */
    var motionPathRevision by mutableIntStateOf(0)
        private set

    fun queryPositionPath(layer: Long): FloatArray? = engine.queryPositionPath(layer)

    /**
     * Alças do canto do caminho de movimento (keyframe de posição no quadro LOCAL
     * `time`), em px do espaço do pai. Tudo zero = canto reto. Arraste entre
     * `beginGesture`/`endGesture` (um passo de desfazer).
     */
    fun setPositionTangents(layer: Long, time: Int, inX: Float, inY: Float, outX: Float, outY: Float) {
        if (detail?.locked == true) { showToast(appText(R.string.editor_camada_bloqueada)); return }
        if (engine.setPositionTangents(layer, time.toLong(), floatArrayOf(inX, inY, 0f, outX, outY, 0f))) {
            motionPathRevision++
            refreshNow()
        }
    }

    /** 0.4.6: repetir o vídeo além do fim da fonte (um passo de desfazer). */
    fun setLayerMediaLoop(on: Boolean) {
        val id = primary ?: return
        if (engine.setLayerMediaLoop(id, on)) refreshNow()
    }

    fun setLayerReversed(reversed: Boolean) {
        val id = primary ?: return
        send { setLayerReversed(id, reversed) }
        thumbnails.unalias(id)
        refreshNow()
    }

    /** Congela o quadro do cabeçote por 3 s (o resto do clipe anda). */
    fun freezeFrame(layer: Long? = primary) {
        val id = layer ?: return
        val fps = project.fps.takeIf { it > 0f } ?: 30f
        val created = engine.freezeFrame(id, playhead, (fps * 3f).toInt())
        if (created < 0) {
            errorMessage = appText(R.string.msg_posicione_o_cabecote_sobre_o_video)
            return
        }
        refreshNow()
        select(created)
        showToast(appText(R.string.msg_quadro_congelado_por_3_s))
    }

    // --- Som da camada principal ---------------------------------------------
    fun setAudioMuted(muted: Boolean) {
        val id = primary ?: return
        send { setAudioMuted(id, muted) }
        refreshNow()
    }

    /** Main-sequence audio changes preserve selection and share one undo step. */
    fun setLayersAudioMuted(layers: Collection<Long>, muted: Boolean) {
        if (destroyed || !ready || layers.isEmpty()) return
        beginGesture(appText(if (muted) R.string.edit_mobile_main_audio_mute else R.string.edit_mobile_main_audio_unmute))
        try {
            layers.distinct().chunked(AureaEngine.MAX_COMMANDS_PER_FRAME).forEach { ids ->
                send { ids.forEach { setAudioMuted(it, muted) } }
            }
        } finally {
            endGesture()
        }
    }

    fun setAudioSolo(solo: Boolean) {
        val id = primary ?: return
        send { setAudioSolo(id, solo) }
        refreshNow()
    }

    /** Volume linear (1 = 100%). Animado: grava/atualiza o keyframe no playhead. */
    fun setAudioVolume(volume: Float) {
        val id = primary ?: return
        val d = detail ?: return
        val v = volume.coerceIn(0f, 2f)
        if (d.volumeAnimated) {
            send { insertKeyframe(id, TrackProperty.AUDIO_VOLUME, -1, 0, d.localFrame(playhead), v) }
        } else {
            send { setAudioVolume(id, v) }
        }
        refreshDetailSoon()
    }

    /** Liga/desliga keyframe de volume no playhead. */
    fun toggleVolumeKeyframe() {
        val id = primary ?: return
        val d = detail ?: return
        val at = keysForLayer(id).orEmpty().any { it.property == TrackProperty.AUDIO_VOLUME && it.time == d.localFrame(playhead) }
        if (at) {
            send { deleteKeyframe(id, TrackProperty.AUDIO_VOLUME, -1, 0, d.localFrame(playhead)) }
        } else {
            send { insertKeyframe(id, TrackProperty.AUDIO_VOLUME, -1, 0, d.localFrame(playhead), d.audioVolume) }
        }
        refreshNow()
    }

    /** Ganho do clipe (linear). */
    fun setAudioGain(gain: Float) {
        val id = primary ?: return
        send { setAudioGain(id, gain.coerceIn(0f, 4f)) }
        refreshDetailSoon()
    }

    fun setAudioPan(pan: Float) {
        val id = primary ?: return
        send { setAudioPan(id, pan.coerceIn(-1f, 1f)) }
        refreshDetailSoon()
    }

    fun setAudioFade(fadeIn: Boolean, frames: Int) {
        val id = primary ?: return
        val f = max(0, frames)
        send { if (fadeIn) setAudioFadeIn(id, f) else setAudioFadeOut(id, f) }
        refreshDetailSoon()
    }

    private val MODEL_EXTS = setOf("glb", "gltf", "fbx", "obj")
    /** O que acompanha um modelo (texturas, .mtl, .bin): nunca é "adivinhado" como modelo. */
    private val MODEL_SIDE_EXTS = setOf("mtl", "bin", "png", "jpg", "jpeg", "webp", "tga", "bmp", "psd", "gif", "ktx2", "dds", "tif", "tiff")

    /** "Importar texturas": a layer do modelo e os arquivos que ele referencia e não achou (só o nome). */
    data class MissingModelTextures(val layer: Long, val names: List<String>)

    /** Errc::BudgetExceeded (Result.hpp): o modelo passou do orçamento de memória do aparelho. */
    private val budgetExceeded = 9L

    /** Não nulo = o pedido "Importar texturas" está aberto (AureaApp mostra). */
    var missingModelTextures by mutableStateOf<MissingModelTextures?>(null)
        private set

    /** O modelo do último pedido: o diálogo fecha ANTES de o seletor devolver os arquivos. */
    private var texturesTarget: MissingModelTextures? = null

    private fun promptModelTextures(req: MissingModelTextures) {
        texturesTarget = req
        missingModelTextures = req
    }

    /**
     * "Otimizar modelo": o arquivo já copiado, o plano do motor (o que cabe neste
     * aparelho) e a qualidade escolhida no diálogo. Aparece só quando o Original
     * não cabe ou é denso demais para o preview — modelo leve entra direto.
     */
    data class ModelOptimizeRequest(
        val path: String,
        val name: String,
        val plan: com.aurea.aurea.engine.ModelPlan,
        val memory: LongArray?,
    )

    var modelOptimize by mutableStateOf<ModelOptimizeRequest?>(null)
        private set
    var modelOptimizeQuality by mutableStateOf(com.aurea.aurea.engine.MODEL_QUALITY_BALANCED)

    fun dismissModelOptimize() { modelOptimize = null }

    /** O botão do diálogo: importa com a qualidade escolhida (o diálogo já fechou). */
    fun confirmModelOptimize(req: ModelOptimizeRequest) {
        modelOptimize = null
        runModelImport(req.path, req.name, modelOptimizeQuality, req.memory)
    }

    /**
     * Modelo 3D (glTF/GLB, FBX ou OBJ) do seletor de arquivos. O arquivo é COPIADO para o
     * sandbox do app (`files/projetos/modelos/…`): a permissão de uma URI
     * `content://` pode sumir, e o projeto guarda só o caminho relativo — o
     * mesmo .aurea abre no Android e no iOS. Dois imports do mesmo arquivo
     * reaproveitam a cópia (hash do conteúdo).
     *
     * FBX/OBJ: as texturas e o .mtl podem vir JUNTO (seleção múltipla) ou dentro
     * de um .zip. Tudo vai para a pasta do modelo (`modelos/<hash>/`) com o nome
     * do seletor; o motor acha a textura pelo nome do arquivo, sem a pasta
     * gravada e sem diferenciar maiúsculas. O que ainda faltar abre "Importar
     * texturas" (e a pasta viaja com o projeto: mesmo caminho relativo no iOS).
     *
     * O motor valida de verdade (buffers, acessores, texturas): falha mostra o
     * MOTIVO, nunca "importado" com a tela preta.
     */
    fun importModel(uri: Uri) = importModel(listOf(uri))

    fun importModel(uris: List<Uri>) {
        if (!acceptsImport()) return
        if (uris.isEmpty()) return
        launchImport launch@{
            // Nome sem extensão (WhatsApp, Drive, Telegram entregam "arquivo" ou
            // um número): o conteúdo diz o formato — antes virava "não é modelo".
            val picks = withContext(Dispatchers.IO) {
                // Aurea PC: o .bin, o .mtl e as texturas já estão na pasta do modelo.
                val beside = com.aurea.aurea.ui.platform.PlatformFeatures.modelCompanions?.takeIf { uris.size == 1 }?.let { find ->
                    uris[0].path?.let(::File)?.takeIf { it.isFile }?.let { file -> runCatching { find(file) }.getOrNull() }
                }.orEmpty()
                (uris + beside.map { Uri.fromFile(it) }).map { it to modelPickName(it) }
            }
            val modelPick = picks.firstOrNull { it.second.substringAfterLast('.', "").lowercase() in MODEL_EXTS }
            val zipPick = picks.firstOrNull { it.second.substringAfterLast('.', "").lowercase() == "zip" }
            if (modelPick == null && zipPick == null) {
                // Só o .mtl/texturas (o modelo já entrou antes sem eles): religa no
                // modelo 3D selecionado, pelo mesmo caminho de "Importar texturas".
                val layer = primary
                val sideOnly = picks.isNotEmpty() && picks.all { it.second.substringAfterLast('.', "").lowercase() in MODEL_SIDE_EXTS }
                if (sideOnly && layer != null && engine.modelFolder(layer).isNotEmpty()) {
                    texturesTarget = MissingModelTextures(layer, engine.modelMissingTextures(layer))
                    relinkModelFiles(picks.map { it.first })
                    return@launch
                }
                errorMessage = appText(R.string.msg_esse_arquivo_nao_e_um_modelo)
                return@launch
            }
            prepareModelImport { stageModel(picks) }
        }
    }

    fun importLibraryModel(id: String, name: String) {
        if (!acceptsImport() || !id.matches(Regex("[a-z0-9_-]+"))) return
        launchImport { prepareModelImport { stageModel(emptyList(), "$id.glb")?.let { it.first to name } } }
    }

    private suspend fun prepareModelImport(stage: () -> Pair<File?, String>?) {
        busyMessage = appText(R.string.app_importing_model)
        val memory = com.aurea.aurea.engine.ModelPlan.memoryNow(getApplication())
        val staged = withContext(Dispatchers.IO) {
            val (file, name) = stage() ?: return@withContext null
            file?.let { Triple(it.absolutePath, name, engine.inspectModel(it.absolutePath, memory)) }
        }
        busyMessage = null
        if (staged == null) {
            errorMessage = appText(R.string.msg_nao_consegui_ler_esse_arquivo)
            return
        }
        val (path, name, plan) = staged
        when {
            plan.heavy && !plan.tooHeavy -> {
                modelOptimizeQuality = plan.recommended.takeIf { it != com.aurea.aurea.engine.MODEL_QUALITY_ORIGINAL }
                    ?: com.aurea.aurea.engine.MODEL_QUALITY_BALANCED
                modelOptimize = ModelOptimizeRequest(path, name, plan, memory)
            }
            else -> runModelImport(path, name, com.aurea.aurea.engine.MODEL_QUALITY_ORIGINAL, memory)
        }
    }

    /** Import de verdade (motor), com as etapas localizadas no aviso de progresso. */
    private fun runModelImport(path: String, name: String, quality: Int, memory: LongArray?) {
        launchImport launch@{
            busyMessage = appText(R.string.app_importing_model)
            val poll = launch {
                while (true) {
                    kotlinx.coroutines.delay(150)
                    val p = engine.importModelProgress()
                    val phase = when (p / 1000) {
                        1 -> appText(R.string.msg_lendo_o_arquivo)
                        2 -> appText(R.string.msg_geometria)
                        3 -> appText(R.string.msg_texturas)
                        4 -> appText(R.string.msg_otimizando)
                        5, 6 -> appText(R.string.msg_preparando)
                        7 -> appText(R.string.model3d_stage_simplifying)
                        else -> appText(R.string.msg_importando)
                    }
                    busyMessage = "$phase… ${(p % 1000) / 10}%"
                }
            }
            val detail = arrayOfNulls<String>(1)
            val id = try {
                withContext(Dispatchers.IO) { engine.importModel(path, name, detail, quality, memory) }
            } finally { poll.cancel() }
            busyMessage = null
            when {
                // Passou do orçamento no meio (a estimativa errou para baixo): recusado, nunca morto.
                id == -budgetExceeded -> errorMessage = appText(R.string.model3d_too_heavy_after)
                id < 0 -> errorMessage = appText(R.string.msg_model_import_failed, EngineText.reason(storeApp, detail[0], (-id).toInt()))
                else -> {
                    refreshNow()
                    select(id)
                    val missing = engine.modelMissingTextures(id)
                    val warnings = detail[0]?.lines()?.filter { it.isNotBlank() }.orEmpty()
                    val report = engine.lastModelImport()
                    val before = report.getOrElse(0) { 0L }
                    val after = report.getOrElse(1) { 0L }
                    // Câmeras do arquivo já entraram na timeline (0.1.8): o olho da camada liga/desliga.
                    val cameras = engine.modelCameraCount(id)
                    if (missing.isNotEmpty() && engine.modelFolder(id).isNotEmpty()) promptModelTextures(MissingModelTextures(id, missing))
                    else if (cameras > 0) showToast(appText(R.string.model3d_cameras_added, cameras))
                    else if (quality != com.aurea.aurea.engine.MODEL_QUALITY_ORIGINAL && before > after) {
                        showToast(appText(R.string.model3d_optimized_toast, modelCount(before), modelCount(after)))
                    } else if (warnings.isNotEmpty()) showToast(
                        // O aviso do motor é texto em português: fora do pt só a contagem.
                        if (EngineText.isPortuguese(storeApp)) appText(R.string.msg_modelo_importado_aviso_s, warnings.size, warnings.first())
                        else appText(R.string.eng_model_imported_warnings, warnings.size),
                    )
                }
            }
        }
    }

    private fun modelCount(n: Long): String =
        com.aurea.aurea.engine.ModelPlan.shortCount(n, appText(R.string.model3d_thousand), appText(R.string.model3d_million))

    /** Abre "Importar texturas" para o modelo selecionado (o painel do objeto 3D oferece quando falta algo). */
    fun askModelTextures() {
        val id = primary ?: return
        val missing = engine.modelMissingTextures(id)
        if (missing.isNotEmpty() && engine.modelFolder(id).isNotEmpty()) promptModelTextures(MissingModelTextures(id, missing))
    }

    /** Quantos arquivos o modelo selecionado ainda procura (0 = nada, ou não é modelo importado). */
    fun selectedModelMissingTextures(): Int = primary?.let { engine.modelMissingTextures(it).size } ?: 0

    fun dismissModelTextures() { missingModelTextures = null }

    /**
     * As imagens (e o .mtl) escolhidas para o modelo do pedido aberto: copiadas
     * para a pasta dele — com o nome que o MODELO grava quando o do seletor bate
     * sem diferenciar maiúsculas — e o modelo é relido. O que ainda faltar
     * reabre o pedido com a lista nova.
     */
    fun importModelTextures(uris: List<Uri>) {
        if (!acceptsImport()) return
        relinkModelFiles(uris)
    }

    /** Copia o .mtl/texturas escolhidos para a pasta do modelo de [texturesTarget] e relê (motor). */
    private fun relinkModelFiles(uris: List<Uri>) {
        val req = texturesTarget ?: return
        texturesTarget = null
        missingModelTextures = null
        if (uris.isEmpty()) return
        busyMessage = appText(R.string.msg_texturas) + "…"
        launchImport launch@{
            val detail = arrayOfNulls<String>(1)
            var copyFailed = false
            val left = withContext(Dispatchers.IO) {
                val folder = engine.modelFolder(req.layer).takeIf { it.isNotEmpty() }?.let(::File) ?: return@withContext -1_000
                val wanted = req.names.associateBy { it.lowercase() }
                // O .mtl escolhido com outro nome vira o .mtl que o OBJ procura.
                val missingMtl = req.names.singleOrNull { it.lowercase().endsWith(".mtl") }
                var copied = 0
                for (uri in uris) {
                    val picked = displayName(uri) ?: uri.lastPathSegment?.substringAfterLast('/') ?: continue
                    val named = wanted[picked.lowercase()]
                        ?: missingMtl?.takeIf { picked.lowercase().endsWith(".mtl") }
                    val target = named ?: safeModelFileName(picked) ?: continue
                    // Fora da lista (a textura que o .mtl escolhido agora vai pedir):
                    // entra, mas nunca por cima de um arquivo que já está na pasta.
                    if (named == null && File(folder, target).exists()) { copied++; continue }
                    if (copyUriTo(uri, File(folder, target))) copied++ else copyFailed = true
                }
                if (copied == 0) return@withContext -1_000
                engine.reloadModelTextures(req.layer, detail)
            }
            busyMessage = null
            when {
                left == -1_000 -> errorMessage = appText(R.string.msg_nao_consegui_ler_esse_arquivo)
                left < 0 -> errorMessage = appText(R.string.msg_model_import_failed, EngineText.reason(storeApp, detail[0], -left))
                else -> {
                    refreshNow()
                    val still = engine.modelMissingTextures(req.layer)
                    if (still.isEmpty() && !copyFailed) showToast(appText(R.string.model_textures_done))
                    else if (still.isNotEmpty()) promptModelTextures(MissingModelTextures(req.layer, still))
                    if (copyFailed) errorMessage = appText(R.string.msg_nao_consegui_ler_esse_arquivo)
                }
            }
        }
    }

    /**
     * Copia o que veio do seletor para o sandbox. Devolve (arquivo do modelo,
     * nome da layer); modelo nulo = nenhum modelo entre os arquivos (nem no .zip);
     * null = a cópia falhou. Um glTF/GLB sem companheiros fica em
     * `modelos/<hash>.<ext>`; com companheiros, FBX/OBJ/glTF/GLB ganham
     * a pasta `modelos/<hash>/` com os arquivos auxiliares ao lado.
     */
    /** Nome do arquivo escolhido; sem extensão conhecida, ganha a do formato lido nos primeiros bytes. */
    private fun modelPickName(uri: Uri): String {
        // Some document/file providers omit DISPLAY_NAME. Preserve a usable
        // URI filename (including ZIP and companions) before sniffing content.
        val name = displayName(uri)?.takeIf { it.isNotBlank() }
            ?: uri.lastPathSegment?.substringAfterLast('/').orEmpty()
        val ext = name.substringAfterLast('.', "").lowercase()
        if (ext in MODEL_EXTS || ext == "zip" || ext in MODEL_SIDE_EXTS) return name
        val head = try {
            getApplication<Application>().contentResolver.openInputStream(uri)?.use { input ->
                val buf = ByteArray(4096)
                var n = 0
                while (n < buf.size) { val r = input.read(buf, n, buf.size - n); if (r <= 0) break; n += r }
                buf.copyOf(n)
            }
        } catch (_: Exception) { null } ?: return name
        val sniffed = sniffModelFormat(head) ?: return name
        return (name.ifBlank { "modelo" }) + "." + sniffed
    }

    private fun stageModel(picks: List<Pair<Uri, String>>, bundled: String? = null): Pair<File?, String>? {
        val app = getApplication<Application>()
        val root = File(File(app.filesDir, "projetos"), "modelos").apply { mkdirs() }
        val unzipDir = File(root, "importando-zip-${java.util.UUID.randomUUID()}")
        try {
            // (nome, abrir) de cada arquivo: os escolhidos e o conteúdo dos .zip.
            // Keep each archive's identity: another ZIP's texture with the same
            // filename must not overwrite the selected model's companions.
            val sources = mutableListOf<Triple<String, () -> java.io.InputStream?, String?>>()
            if (bundled != null) sources += Triple(bundled, { app.assets.open("ModelLibrary/$bundled") }, null)
            val archiveHashes = mutableMapOf<String, ByteArray>()
            for ((uri, name) in picks) {
                if (name.substringAfterLast('.', "").lowercase() != "zip") {
                    sources += Triple(name, { app.contentResolver.openInputStream(uri) }, null)
                    continue
                }
                check(unzipDir.exists() || unzipDir.mkdirs())
                val archiveDir = File(unzipDir, java.util.UUID.randomUUID().toString())
                val archive = File(unzipDir, "${archiveDir.name}.zip")
                check(copyUriStreamTo(app.contentResolver.openInputStream(uri), archive))
                val archiveDigest = java.security.MessageDigest.getInstance("SHA-1")
                archive.inputStream().use { input ->
                    val buffer = ByteArray(1 shl 16)
                    while (true) {
                        val count = input.read(buffer)
                        if (count <= 0) break
                        archiveDigest.update(buffer, 0, count)
                    }
                }
                archiveHashes[archiveDir.name] = archiveDigest.digest()
                val extracted = engine.extractModelArchive(archive.absolutePath, archiveDir.absolutePath)
                    ?: throw IllegalStateException("Could not extract model archive")
                for (path in extracted) {
                    val out = File(path)
                    sources += Triple(out.relativeTo(archiveDir).invariantSeparatorsPath, { out.inputStream() }, archiveDir.name)
                }
            }
            val model = sources.firstOrNull { it.first.substringAfterLast('.', "").lowercase() in MODEL_EXTS }
                ?: return null to ""
            val ext = model.first.substringAfterLast('.').lowercase()
            val tmp = File(root, "importando.$ext")
            val digest = java.security.MessageDigest.getInstance("SHA-1")
            // Identical geometry with different archived textures gets a distinct
            // resource folder, so importing it cannot change an existing layer.
            model.third?.let { archiveHashes[it]?.let(digest::update) }
            (model.second() ?: throw IllegalStateException("sem stream")).use { input ->
                FileOutputStream(tmp).use { out ->
                    val buf = ByteArray(1 shl 16)
                    while (true) {
                        val n = input.read(buf)
                        if (n <= 0) break
                        digest.update(buf, 0, n)
                        out.write(buf, 0, n)
                    }
                }
            }
            check(tmp.length() > 0) { "Empty model file" }
            val hash = digest.digest().joinToString("") { "%02x".format(it) }
            val name = model.first.substringAfterLast('/').substringBeforeLast('.').ifBlank { appText(R.string.sh_add_model_3d) }
            // .gltf escolhido junto com o .bin/texturas (ou num .zip): pasta própria
            // com os companheiros, como FBX/OBJ — antes só o .gltf era copiado e o
            // import falhava com "arquivo .bin do modelo ausente". O motor acha o
            // .bin/textura pelo nome na pasta (GltfImporter flat_companion).
            val gltfWithCompanions = ext in setOf("gltf", "glb") && sources.size > 1
            if (ext != "fbx" && ext != "obj" && !gltfWithCompanions) {
                val dst = File(root, "$hash.$ext")
                if (dst.exists()) tmp.delete() else check(tmp.renameTo(dst)) { "Could not store model" }
                return dst to name
            }
            val folder = File(root, hash).apply { mkdirs() }
            val dst = File(folder, if (model.third != null) model.first else "$hash.$ext")
            check(dst.parentFile?.let { it.exists() || it.mkdirs() } == true)
            if (dst.exists()) tmp.delete() else if (!tmp.renameTo(dst)) throw IllegalStateException("rename")
            for (companion in sources) {
                if (companion === model) continue
                if (model.third != null && companion.third != null && companion.third != model.third) continue
                val cext = companion.first.substringAfterLast('.', "").lowercase()
                if (cext in MODEL_EXTS || cext == "zip") continue
                val target = if (companion.third == model.third && model.third != null) companion.first
                    else safeModelFileName(companion.first) ?: continue
                val destination = File(folder, target)
                check(destination.parentFile?.let { it.exists() || it.mkdirs() } == true)
                check(copyUriStreamTo(companion.second(), destination)) { "Could not store companion" }
            }
            return dst to name
        } catch (e: Exception) {
            // Temporário tem dono (§52): a cópia pela metade (disco cheio, stream cortado) sai.
            Log.w(TAG, "copia do modelo 3D para o app falhou: ${e.javaClass.simpleName}: ${e.message}")
            root.listFiles { f -> f.name.startsWith("importando.") }?.forEach { it.delete() }
            return null
        } finally {
            unzipDir.deleteRecursively()
        }
    }

    /** Cópia de um arquivo único para `projetos/modelos/<hash>.<ext>` (o HDRI usa; o modelo passa por [stageModel]). */
    private fun copyModelToSandbox(uri: Uri, ext: String): File? = try {
        val dir = File(File(getApplication<Application>().filesDir, "projetos"), "modelos").apply { mkdirs() }
        val tmp = File.createTempFile(".hdri-", ".tmp", dir)
        try {
            val digest = java.security.MessageDigest.getInstance("SHA-1")
            getApplication<Application>().contentResolver.openInputStream(uri)?.use { input ->
                FileOutputStream(tmp).use { out ->
                    val buf = ByteArray(1 shl 16)
                    while (true) {
                        val n = input.read(buf)
                        if (n <= 0) break
                        digest.update(buf, 0, n)
                        out.write(buf, 0, n)
                    }
                }
            } ?: throw IllegalStateException("sem stream")
            check(tmp.length() > 0) { "Empty environment file" }
            val hash = digest.digest().joinToString("") { "%02x".format(it) }
            val dst = File(dir, "$hash.$ext")
            check(dst.exists() || tmp.renameTo(dst)) { "Could not store environment" }
            dst
        } finally {
            tmp.delete()
        }
    } catch (e: Exception) {
        // Temporário tem dono (§52): a cópia pela metade (disco cheio, stream cortado) sai.
        Log.w(TAG, "copia do modelo 3D para o app falhou: ${e.javaClass.simpleName}: ${e.message}")
        null
    }

    private fun copyUriTo(uri: Uri, dst: File): Boolean = try {
        copyUriStreamTo(getApplication<Application>().contentResolver.openInputStream(uri), dst)
    } catch (e: Exception) {
        Log.w(TAG, "copia da textura falhou: ${e.javaClass.simpleName}: ${e.message}")
        false
    }

    /** Não trunca uma textura já usada pelo projeto se a leitura falhar. */
    private fun copyUriStreamTo(stream: java.io.InputStream?, dst: File): Boolean {
        if (stream == null) return false
        val pending = File(dst.parentFile, ".texture-${java.util.UUID.randomUUID()}.pending")
        return try {
            stream.use { input -> FileOutputStream(pending).use { input.copyTo(it) } }
            check(pending.length() > 0) { "Empty companion file" }
            java.nio.file.Files.move(pending.toPath(), dst.toPath(),
                java.nio.file.StandardCopyOption.ATOMIC_MOVE, java.nio.file.StandardCopyOption.REPLACE_EXISTING)
            true
        } catch (e: Exception) {
            Log.w(TAG, "copia da textura falhou: ${e.javaClass.simpleName}: ${e.message}")
            false
        } finally { pending.delete() }
    }

    /** Nome de arquivo seguro para a pasta do modelo (sem pasta, sem oculto); null = inválido. */
    private fun safeModelFileName(name: String): String? {
        val base = name.substringAfterLast('/').substringAfterLast('\\').trim()
        if (base.isEmpty() || base.startsWith('.') || base.length > 200) return null
        return base
    }

    /** Imagem do seletor do sistema: decodificada aqui (RGBA8) e entregue ao motor. */
    fun importImage(uri: Uri) {
        if (!acceptsImport()) return
        takePermission(uri)
        val name = displayName(uri) ?: appText(R.string.target_image)
        busyMessage = appText(R.string.app_importing_image)
        launchImport launch@{
            val id = withContext(Dispatchers.IO) {
                val source = durableSource(uri)
                val orientation = AureaEngine.exifOrientation(getApplication(), uri)
                val bmp = AureaEngine.decodeBitmapRgba(getApplication(), uri) ?: return@withContext -1L
                try {
                    val buf = directBuffer(bmp.width * bmp.height * 4)
                    bmp.copyPixelsToBuffer(buf)
                    buf.rewind()
                    engine.importImage(buf, bmp.width, bmp.height, name, source, orientation)
                } finally { bmp.recycle() }
            }
            busyMessage = null
            if (id < 0) {
                errorMessage = appText(R.string.msg_nao_foi_possivel_importar_a_imagem)
                return@launch
            }
            refreshNow()
            select(id)
        }
    }

    /**
     * A mídia de um modelo do editor: importa a foto, o vídeo ou a música e entrega a
     * camada nova a [onLayer], que a põe no lugar dela. Negativo não chega lá: vira aviso.
     */
    internal fun importForMockup(uri: Uri, sound: Boolean, onLayer: (Long) -> Unit) {
        if (!acceptsImport()) return
        if (playing) pause()
        takePermission(uri)
        val app = getApplication<Application>()
        val video = !sound && runCatching { app.contentResolver.getType(uri) }.getOrNull().orEmpty().startsWith("video/")
        val name = displayName(uri)?.let { if (sound) it.substringBeforeLast('.') else it }
            ?: appText(if (sound) R.string.target_audio else if (video) R.string.target_video else R.string.target_image)
        busyMessage = appText(if (sound) R.string.app_importing_audio else if (video) R.string.app_importing_video else R.string.app_importing_image)
        launchImport launch@{
            val id = withContext(Dispatchers.IO) {
                val source = durableSource(uri)
                if (sound) return@withContext engine.importAudio(source, name)
                if (video) return@withContext engine.importVideo(source, name)
                val orientation = AureaEngine.exifOrientation(app, uri)
                val bmp = AureaEngine.decodeBitmapRgba(app, uri) ?: return@withContext -ERRC_UNSUPPORTED_FORMAT
                try {
                    val buf = directBuffer(bmp.width * bmp.height * 4)
                    bmp.copyPixelsToBuffer(buf)
                    buf.rewind()
                    engine.importImage(buf, bmp.width, bmp.height, name, source, orientation)
                } finally { bmp.recycle() }
            }
            busyMessage = null
            if (id < 0) {
                errorMessage = if (sound) appText(R.string.app_audio_import_failed, humanError((-id).toInt()))
                    else appText(if (video) R.string.msg_nao_foi_possivel_importar_o_video else R.string.msg_nao_foi_possivel_importar_a_imagem, humanError((-id).toInt()))
                return@launch
            }
            onLayer(id)
        }
    }

    /**
     * "Substituir mídia": foto ou vídeo novo na MESMA camada (transform,
     * keyframes, efeitos, máscaras e tempo ficam; vídeo mais curto encurta o
     * fim). Um passo de desfazer, feito pelo motor.
     */
    fun replaceMedia(layer: Long, uri: Uri, verifyUpgrade: Boolean = false) {
        if (!acceptsImport()) return
        takePermission(uri)
        val app = getApplication<Application>()
        val mime = runCatching { app.contentResolver.getType(uri) }.getOrNull().orEmpty()
        // 1.1.5: na camada de áudio o motor troca só o som, pelo mesmo caminho do vídeo.
        val audio = editingLayers.firstOrNull { it.id == layer }?.kind == com.aurea.aurea.ui.theme.LayerType.Audio.kind
        val video = verifyUpgrade || audio || mime.startsWith("video/")
        val name = displayName(uri)?.let { if (audio) it.substringBeforeLast('.') else it } ?: appText(if (audio) R.string.target_audio else if (video) R.string.target_video else R.string.target_image)
        busyMessage = appText(if (verifyUpgrade) R.string.layer_improve_source_checking else R.string.layer_replacing_media)
        launchImport launch@{
            val id = withContext(Dispatchers.IO) {
                if (verifyUpgrade) {
                    val file = copyIntoApp(uri, deduplicate = false) ?: return@withContext -ERRC_IO.toLong()
                    var result = -ERRC_IO.toLong()
                    try {
                        result = engine.replaceLayerVideo(layer, file.absolutePath, name, verifyUpgrade = true)
                        return@withContext result
                    } finally {
                        if (result < 0) file.delete()
                    }
                }
                val source = durableSource(uri)
                if (video) {
                    engine.replaceLayerVideo(layer, source, name)
                } else {
                    val orientation = AureaEngine.exifOrientation(app, uri)
                    val bmp = AureaEngine.decodeBitmapRgba(app, uri) ?: return@withContext -ERRC_UNSUPPORTED_FORMAT
                    try {
                        engine.replaceLayerBitmap(layer, bmp, name, source, orientation)
                    } finally { bmp.recycle() }
                }
            }
            busyMessage = null
            if (id < 0) {
                val code = (-id).toInt()
                errorMessage = if (verifyUpgrade) when (code) {
                    2 -> appText(R.string.layer_improve_source_resolution)
                    13 -> appText(R.string.layer_improve_source_mismatch)
                    else -> appText(R.string.layer_improve_source_failed, humanError(code))
                } else appText(R.string.layer_replace_failed, humanError(code))
                return@launch
            }
            thumbnails.clear()
            refreshNow()
            select(id)
            showToast(if (verifyUpgrade) appText(R.string.layer_improve_source_done) else appText(R.string.layer_media_replaced, name))
        }
    }

    /** Arquivo de origem da camada (para "Informações da mídia"); null = sem arquivo. */
    fun layerSourcePath(layer: Long): String? = if (ready) engine.layerSourcePath(layer) else null

    /** true = a leitura da URI continua valendo depois de fechar o app. */
    private fun takePermission(uri: Uri): Boolean {
        val resolver = getApplication<Application>().contentResolver
        try {
            resolver.takePersistableUriPermission(uri, Intent.FLAG_GRANT_READ_URI_PERMISSION)
        } catch (_: Exception) {
            // Nem todo provedor concede permissão persistente (durableSource copia).
        }
        return try {
            resolver.persistedUriPermissions.any { it.uri == uri && it.isReadPermission }
        } catch (_: Exception) { false }
    }

    /**
     * O endereço que o projeto guarda para a mídia. Com permissão persistente, a
     * própria URI. Sem ela (seletor de fotos do Android ≤ 12 pelo Play Services,
     * Google Fotos, várias galerias) a URI só vale enquanto o app está aberto: ao
     * reabrir, a foto/vídeo ficava ilegível e o export e o PreRender paravam com
     * "mídia ausente" (erro 18) em quase todo aparelho. Aí a mídia é copiada para
     * dentro do app (projetos/import-sources) e o projeto guarda o arquivo — como
     * o iOS já faz na importação. Bloqueia: chame fora da main.
     */
    private fun durableSource(uri: Uri): String {
        // 1.0.8 ("A mídia original não está mais no aparelho", erro 18): a
        // permissão persistente NÃO segura o arquivo — a galeria apaga, o
        // WhatsApp limpa, o cartão sai, a nuvem fica offline, a reinstalação
        // perde a permissão — e o projeto que guardava a URI parava no export.
        // Agora TODA mídia vira cópia do app (projetos/import-sources, mesmo
        // conteúdo = mesma cópia). Só sem espaço (ou provedor que recusa ler)
        // fica a URI com permissão persistente, como antes.
        if (uri.scheme == android.content.ContentResolver.SCHEME_CONTENT) {
            copyIntoApp(uri)?.let { return it.absolutePath }
            takePermission(uri)
            return uri.toString()
        }
        // Arquivo: o que já mora nas pastas duráveis do app fica onde está;
        // cache/temporário (seletor, MCP, câmera) vira cópia antes que o
        // sistema o apague.
        val file = localFileOf(uri) ?: return uri.toString()
        if (isDurableAppFile(file)) return file.absolutePath
        if (com.aurea.aurea.ui.platform.PlatformFeatures.linkMedia && file.isFile &&
            !file.absolutePath.startsWith(getApplication<Application>().cacheDir.absolutePath)) return file.absolutePath
        return copyIntoApp(uri)?.absolutePath ?: file.absolutePath
    }

    /** O arquivo de uma URI `file:` (ou caminho cru); null para outras. */
    private fun localFileOf(uri: Uri): File? = when (uri.scheme) {
        null, "", android.content.ContentResolver.SCHEME_FILE -> uri.path?.let(::File)
        else -> null
    }

    /** Dentro de `files/` do app e fora de qualquer cache: sobrevive às limpezas do sistema. */
    private fun isDurableAppFile(file: File): Boolean {
        val app = getApplication<Application>()
        val path = runCatching { file.canonicalPath }.getOrNull() ?: return false
        fun under(dir: File?): Boolean {
            val root = dir?.let { runCatching { it.canonicalPath }.getOrNull() } ?: return false
            return path.startsWith(root + File.separator)
        }
        if (under(app.cacheDir) || under(app.codeCacheDir) || under(app.externalCacheDir)) return false
        return under(app.filesDir)
    }

    /** Arquivo que o sistema pode apagar sozinho (cache do app): a migração do projeto o copia. */
    private fun isEphemeralAppFile(path: String): Boolean {
        if (!path.startsWith("/")) return false
        val app = getApplication<Application>()
        val canonical = runCatching { File(path).canonicalPath }.getOrNull() ?: return false
        return listOfNotNull(app.cacheDir, app.codeCacheDir, app.externalCacheDir).any { dir ->
            val root = runCatching { dir.canonicalPath }.getOrNull()
            root != null && canonical.startsWith(root + File.separator)
        }
    }

    /**
     * 1.0.8 (erro 18): antes de abrir um projeto, a mídia que ele ainda guarda
     * por URI `content://` (importações até a 1.0.7.1) ou no cache do app vira
     * cópia do app ENQUANTO ainda abre, e o `.aurea` passa a apontar para a
     * cópia (motor: package::relink_media). A que já não abre fica listada em
     * [unreadableSources]: a camada mostra "mídia ausente" com Substituir mídia.
     * Bloqueia: chame fora da main, com o projeto fechado.
     */
    internal fun migrateProjectMedia(path: String): Int {
        val refs = runCatching { engine.projectFileMedia(path) }.getOrNull() ?: return 0
        val pairs = ArrayList<String>()
        val unreadable = HashSet<String>()
        val seen = HashSet<String>()
        var announced = false
        var i = 0
        while (i + 3 < refs.size) {
            val stored = refs[i]
            val kind = refs[i + 3].toIntOrNull() ?: 0
            i += 4
            // AssetKind: 1 vídeo, 2 áudio, 3 imagem.
            if (kind !in 1..3 || !seen.add(stored)) continue
            val uri = when {
                stored.startsWith("content:") -> Uri.parse(stored)
                isEphemeralAppFile(stored) && File(stored).isFile -> Uri.fromFile(File(stored))
                else -> null
            } ?: continue
            if (!announced) {
                announced = true
                busyMessage = appText(R.string.media_keep_in_app)
            }
            val copy = copyIntoApp(uri)
            if (copy != null) {
                pairs += stored
                pairs += copy.absolutePath
            } else if (stored.startsWith("content:")) {
                unreadable += stored
            }
        }
        unreadableSources = unreadable
        if (pairs.isEmpty()) return 0
        val relinked = engine.relinkProjectFileMedia(path, pairs.toTypedArray())
        Log.i(TAG, "abrir projeto: ${pairs.size / 2} midia(s) copiada(s) para o app; religadas=$relinked")
        return relinked
    }

    /**
     * Mídias do projeto aberto guardadas por URI que não abre mais (o motor não
     * confere URI). A camada com uma delas mostra o aviso de mídia ausente.
     */
    var unreadableSources: Set<String> = emptySet()
        private set

    /** A camada aponta para uma mídia que não está mais no aparelho (URI morta). */
    fun layerMediaUnreadable(layer: Long): Boolean {
        if (unreadableSources.isEmpty() || !ready) return false
        val source = engine.layerSourcePath(layer) ?: return false
        return source in unreadableSources
    }

    /** A fonte durável de um vídeo com corte (1.0.2): o caminho, onde o trecho começa no original e de onde veio. */
    private data class DurableMedia(val path: String, val windowStartUs: Long = 0L, val originRef: String = "")

    /**
     * 1.0.2 "importar só o trecho cortado" (pedido de usuário: cortar 10 min de um
     * vídeo de 1 h da galeria copiava a hora inteira para o app). Com permissão
     * persistente nada é copiado (a URI de sempre). Sem ela, o motor remuxa só o
     * trecho [inUs, outUs] com folga (AureaEngine.importTrimmedMedia) e o projeto
     * continua na régua do original; se não der (container, fonte sem seek,
     * trecho grande demais para valer a pena), a cópia inteira de sempre.
     * Bloqueia: chame fora da main.
     */
    private fun durableTrimmedSource(uri: Uri, inUs: Long, outUs: Long): DurableMedia {
        // 1.0.8: com ou sem permissão persistente, o trecho (ou a cópia) mora no app.
        if (uri.scheme != android.content.ContentResolver.SCHEME_CONTENT) return DurableMedia(durableSource(uri))
        if (outUs > inUs && inUs >= 0) cutIntoApp(uri, inUs, outUs)?.let { return it }
        return DurableMedia(durableSource(uri))
    }

    private fun cutIntoApp(uri: Uri, inUs: Long, outUs: Long): DurableMedia? {
        val app = getApplication<Application>()
        val dir = File(app.filesDir, "projetos/import-sources").apply { mkdirs() }
        val ext = displayName(uri)?.substringAfterLast('.', "")?.lowercase(java.util.Locale.ROOT)
        // A mesma URI com outro conteúdo (vídeo editado na galeria) não reaproveita o trecho antigo.
        val bytes = try {
            app.contentResolver.query(uri, arrayOf(OpenableColumns.SIZE), null, null, null)
                ?.use { c -> if (c.moveToFirst() && !c.isNull(0)) c.getLong(0) else -1L } ?: -1L
        } catch (_: Exception) { -1L }
        val origin = "$uri#$bytes"
        return try {
            app.contentResolver.openFileDescriptor(uri, "r")?.use { pfd ->
                // O motor abre o MESMO arquivo pelo descritor (o libavformat lê o caminho do /proc).
                val cut = AureaEngine.importTrimmedMedia("/proc/self/fd/${pfd.fd}", dir.absolutePath, origin,
                    if (ext == "mov") "mov" else "mp4", inUs, outUs) ?: return null
                Log.i(TAG, "trecho importado: ${cut.bytes shr 20} MB de ${cut.sourceBytes shr 20} MB" +
                    (if (cut.reused) " (reaproveitado)" else ""))
                DurableMedia(cut.path, cut.windowStartUs, origin)
            }
        } catch (failure: Exception) {
            Log.w(TAG, "corte do trecho falhou: ${failure.javaClass.simpleName}")
            null
        }
    }

    private fun copyIntoApp(uri: Uri, deduplicate: Boolean = true): File? {
        val app = getApplication<Application>()
        val dir = File(app.filesDir, "projetos/import-sources").apply { mkdirs() }
        val ext = (displayName(uri) ?: uri.lastPathSegment)?.substringAfterLast('.', "")?.lowercase(java.util.Locale.ROOT)
            ?.takeIf { it.length in 1..5 && it.all(Char::isLetterOrDigit) }
        val stamp = System.nanoTime()
        val tmp = File(dir, "copy-$stamp.tmp")
        return try {
            val digest = if (deduplicate) java.security.MessageDigest.getInstance("SHA-256") else null
            var bytes = 0L
            val input = app.contentResolver.openInputStream(uri) ?: return null
            input.use { source ->
                FileOutputStream(tmp).use { out ->
                    val buffer = ByteArray(1 shl 16)
                    while (true) {
                        val n = source.read(buffer)
                        if (n < 0) break
                        out.write(buffer, 0, n); digest?.update(buffer, 0, n); bytes += n
                    }
                    out.fd.sync()
                }
            }
            if (bytes == 0L) { tmp.delete(); return null }
            // Mesmo conteúdo importado de novo reaproveita a cópia.
            val name = digest?.digest()?.take(8)?.joinToString("") { "%02x".format(it) } ?: "source-$stamp"
            val target = File(dir, "$name-$bytes" + (ext?.let { ".$it" } ?: ""))
            when {
                deduplicate && target.length() == bytes -> { tmp.delete(); target }
                tmp.renameTo(target) -> target
                else -> { tmp.delete(); null }
            }
        } catch (failure: Exception) {
            Log.w(TAG, "copia da midia sem permissao persistente falhou: ${failure.javaClass.simpleName}")
            tmp.delete()
            null
        }
    }

    private fun displayName(uri: Uri): String? = try {
        getApplication<Application>().contentResolver
            .query(uri, arrayOf(OpenableColumns.DISPLAY_NAME), null, null, null)
            ?.use { c -> if (c.moveToFirst()) c.getString(0) else null }
    } catch (_: Exception) {
        null
    }

    // =========================================================================
    // Projetos
    // =========================================================================
    fun newProject(width: Int, height: Int, fps: Float, title: String) =
        newProject(width, height, fps.toDouble(), title, null)

    /** fps livre (1–240) e, opcional, o fundo inicial em RGBA sRGB (nulo = preto). */
    fun newProject(width: Int, height: Int, fps: Double, title: String, background: FloatArray?, uiMode: Int = UI_MODE_COMPOSITION) {
        if (!whenEngineReady { newProject(width, height, fps, title, background, uiMode) }) return
        if (!acceptsProjectChange()) return
        projectGeneration++
        launchProjectWork launch@{
            val ok = withContext(Dispatchers.Default) {
                // A interface escolhida na folha entra ANTES do primeiro salvar: o arquivo já nasce nela.
                engine.newProject(width, height, fps, title, background) &&
                    (uiMode == UI_MODE_COMPOSITION || engine.setProjectUiMode(uiMode))
            }
            if (!ok) {
                errorMessage = appText(R.string.msg_nao_foi_possivel_criar_o_projeto)
                return@launch
            }
            val path = File(directories().projects, "${uniqueName(title)}.aurea").absolutePath
            project = ProjectState(title = title, path = path, width = width, height = height, fps = fps.toFloat())
            // Establish the native path before the first autosave, including an empty project.
            val saved = withContext(Dispatchers.IO) { engine.saveProject(path) }
            if (saved != 0) {
                errorMessage = appText(R.string.msg_nao_foi_possivel_salvar, humanError(saved))
                return@launch
            }
            enterEditor()
        }
    }

    fun openProject(path: String, light: Boolean = false) {
        if (!whenEngineReady { openProject(path, light) }) return
        if (!acceptsProjectChange()) return
        // Projeto que já derrubou o app: só com a pessoa escolhendo "Recuperar".
        quarantined.firstOrNull { it.path == path }?.let { quarantinePrompt = it; return }
        val app = getApplication<Application>()
        projectGeneration++
        launchProjectWork launch@{
            // Marcador ANTES de o motor tocar no projeto; sai alguns segundos
            // depois de abrir (os primeiros quadros também são "abrir").
            withContext(Dispatchers.IO) { ProjectGuard.begin(app, ProjectGuard.Stage.OPEN, path) }
            // 1.0.8 (erro 18): mídia por URI/cache vira cópia do app antes de abrir.
            try {
                withContext(Dispatchers.IO) { runCatching { migrateProjectMedia(path) } }
            } finally { busyMessage = null }
            val code = withContext(Dispatchers.Default) { engine.loadProject(path, light) }
            if (code != 0) {
                withContext(Dispatchers.IO) { ProjectGuard.end(app, ProjectGuard.Stage.OPEN) }
                Log.w(TAG, "abrir projeto falhou: codigo $code")
                errorMessage = appText(R.string.msg_nao_foi_possivel_abrir_o_projeto, humanError(code))
                return@launch
            }
            viewModelScope.launch {
                kotlinx.coroutines.delay(OPEN_GUARD_MS)
                if (!destroyed && project.path == path) withContext(Dispatchers.IO) {
                    runCatching { ProjectGuard.end(app, ProjectGuard.Stage.OPEN) }
                }
            }
            val meta = readMeta(File(path))
            project = ProjectState(title = meta?.title ?: File(path).nameWithoutExtension, path = path)
            enterEditor()
            // O que a abertura precisou fazer vira aviso, não silêncio (§55, §120, §124).
            val notice = engine.loadNotice()
            val missing = notice ushr 16
            val parts = buildList {
                if (notice and 1 != 0) add(appText(R.string.app_open_notice_damaged))
                if (notice and 2 != 0) add(appText(R.string.app_open_notice_partial))
                if (notice and 4 != 0) add(appText(R.string.app_open_notice_old_version))
                if (notice and 8 != 0) add(appText(R.string.app_open_notice_missing, missing))
                if (notice and 16 != 0) add(appText(R.string.app_open_notice_light))
                // 1.0.8: URI que não abre mais (o motor não confere URI).
                if (unreadableSources.isNotEmpty()) add(appText(R.string.media_missing_relink_hint, unreadableSources.size))
            }
            if (parts.isNotEmpty()) {
                Log.w(TAG, "abertura com avisos: 0x${Integer.toHexString(notice)}")
                errorMessage = parts.joinToString(";\n", postfix = ".").replaceFirstChar { it.uppercase() }
            }
        }
    }

    private fun enterEditor() {
        captions.resetProject()
        timelineOnlySelection = emptySet()
        layerSelectMode = false
        // Os ids de camada recomeçam em cada projeto: o keyframe escolhido, as trilhas
        // abertas e os grupos abertos do projeto anterior apareciam em outra camada.
        selectedKeyframe = null
        timelineExpandedLayers = emptySet()
        timelineInlineGroups = emptySet()
        groupInnerRows = emptyMap()
        selection = emptySet()
        detail = null
        effects = emptyList()
        effectParams = emptyMap()
        thumbnails.clear()
        screen = Screen.Editor
        refreshNow()
    }

    fun saveProject(onDone: (() -> Unit)? = null) {
        if (!acceptsProjectChange()) return
        val path = project.path ?: return
        launchProjectWork launch@{
            val code = withContext(Dispatchers.IO) { saveBlocking(path) }
            if (code != 0) errorMessage = appText(R.string.msg_nao_foi_possivel_salvar, humanError(code))
            onDone?.invoke()
        }
    }

    /** Salva projeto, miniatura e o sidecar que a Home lê. */
    private fun saveBlocking(path: String, withThumbnail: Boolean = true): Int {
        val code = engine.saveProject(path)
        if (code != 0) {
            Log.w(TAG, "salvar projeto falhou: codigo $code (o arquivo anterior segue intacto)")
            return code
        }
        return writeHomeCard(path, withThumbnail)
    }

    /** Miniatura + sidecar `.meta.json` que a Home lê (o `.aurea` já gravado). */
    private fun writeHomeCard(path: String, withThumbnail: Boolean): Int {
        val metadata = project
        val generation = projectGeneration
        if (metadata.path != path) return 0
        val file = File(path)
        val thumbFile = File(directories().thumbs, file.nameWithoutExtension + ".jpg")
        // Miniatura e sidecar são derivados: falhar neles (disco cheio) não
        // desfaz o projeto já gravado, mas fica no log e o autosave tenta de novo.
        try {
            val thumbnailWritten = if (withThumbnail || !thumbFile.exists()) {
                writeThumbnail(thumbFile, path, generation)
            } else true
            val meta = JSONObject()
                .put("title", metadata.title)
                .put("width", metadata.width)
                .put("height", metadata.height)
                .put("fps", metadata.fps.toDouble())
                .put("durationFrames", metadata.durationFrames)
                .put("thumbnail", thumbFile.absolutePath)
            // 1.2.0 (F12): o autosave reescreve a ficha; fixado, favorito e tags ficam.
            ProjectLibrary.carry(File(path + META_SUFFIX), meta)
            writeTextAtomic(File(path + META_SUFFIX), meta.toString())
            if (projectGeneration == generation && project.path == path) homeCardStale = !thumbnailWritten
        } catch (e: java.io.IOException) {
            Log.w(TAG, "miniatura/sidecar do projeto nao gravados: ${e.message}")
            homeCardStale = true
            return if (e.message?.contains("ENOSPC") == true) ERRC_STORAGE_FULL else ERRC_IO
        }
        return 0
    }

    private fun writeThumbnail(target: File, projectPath: String, generation: Long): Boolean {
        if (projectGeneration != generation || project.path != projectPath) return false
        val bmp = captureBitmap(THUMB_MAX, preview = true) ?: return false
        // Temporário → rename: uma miniatura cortada pela metade não vira a capa do projeto.
        val tmp = File(target.path + ".tmp")
        try {
            if (projectGeneration != generation || project.path != projectPath) return false
            FileOutputStream(tmp).use { bmp.compress(Bitmap.CompressFormat.JPEG, 85, it) }
            if (projectGeneration != generation || project.path != projectPath) return false
            java.nio.file.Files.move(
                tmp.toPath(), target.toPath(),
                java.nio.file.StandardCopyOption.ATOMIC_MOVE, java.nio.file.StandardCopyOption.REPLACE_EXISTING,
            )
            return true
        } finally {
            tmp.delete()
            bmp.recycle()
        }
    }

    /** O quadro do cabeçote renderizado pelo motor (lado maior ≤ `maxDim`). */
    fun captureBitmap(maxDim: Int, preview: Boolean = false): Bitmap? {
        val generation = projectGeneration
        val buf = directBuffer(maxDim * maxDim * 4)
        val size = IntArray(2)
        val bytes = if (preview) engine.capturePreviewFrame(maxDim, buf, size) else engine.captureFrame(maxDim, buf, size)
        if (bytes <= 0 || size[0] <= 0 || size[1] <= 0 || projectGeneration != generation) return null
        buf.rewind()
        return Bitmap.createBitmap(size[0], size[1], Bitmap.Config.ARGB_8888).also { it.copyPixelsFromBuffer(buf) }
    }

    /**
     * Conta-gotas (0.4.5): o quadro da prévia com o efeito [skipEffect] da camada [skipLayer]
     * desligado só nesta captura (sem desfazer). Sem efeito pedido = [captureBitmap] da prévia.
     */
    fun captureEyedropperBitmap(maxDim: Int, skipLayer: Long, skipEffect: Int): Bitmap? {
        if (skipLayer == 0L || skipEffect < 0) return captureBitmap(maxDim, preview = true)
        val generation = projectGeneration
        val buf = directBuffer(maxDim * maxDim * 4)
        val size = IntArray(2)
        val bytes = engine.captureEyedropperFrame(maxDim, skipLayer, skipEffect, buf, size)
        if (bytes <= 0 || size[0] <= 0 || size[1] <= 0 || projectGeneration != generation) return null
        buf.rewind()
        return Bitmap.createBitmap(size[0], size[1], Bitmap.Config.ARGB_8888).also { it.copyPixelsFromBuffer(buf) }
    }

    private fun saveIfDirty() {
        if (screen != Screen.Editor || !ready) return
        val path = project.path ?: return
        saveOnLeave(path, forceCard = false)
    }

    /** Sai do editor: salva (se mudou) e volta à Home. */
    fun closeProject() {
        if (!acceptsProjectChange()) return
        textEditLayer = null   // Omega conteúdo: o modo de texto fecha com o projeto
        if (exporter.busy) {
            showToast(appText(R.string.msg_aguarde_a_exportacao_terminar))
            return
        }
        if (sceneEditor) exitSceneEditor()
        val path = project.path
        stopScrubIfNeeded()
        // Sempre, não só com `playing`: essa cópia vem do laço de estado e
        // pode estar atrasada (play recém-tocado, preparo da prévia). Pausar
        // parado não faz nada; o motor para o som no próprio comando, e a
        // gravação abaixo drena a fila mesmo sem a superfície da prévia.
        pause()
        projectGeneration++
        maskToolLayers = emptySet()
        launchProjectWork launch@{
            if (path != null) {
                // Save also drains the final queued edit (status.dirty may lag).
                // Deleting the last layer is a real edit that must survive closing.
                // Limpo = não reescreve (o .bak segue sendo a versão anterior);
                // a capa da Home sai sempre, no quadro do cabeçote de agora.
                val code = withContext(Dispatchers.IO) { saveOnLeave(path, forceCard = true) }
                if (code != 0) {
                    errorMessage = appText(R.string.msg_salvamento_automatico_falhou, humanError(code))
                    return@launch
                }
            }
            clearSelection()
            layers = emptyList()
            keyframes = emptyMap()
            keySnapshot.clear()
            screen = Screen.Home
            refreshProjects()
        }
    }

    private fun stopScrubIfNeeded() {
        if (scrubbing) scrubEnd()
    }

    fun renameProject(title: String) {
        if (title.isBlank()) return
        project = project.copy(title = title.trim())
        // O título mora no sidecar: grava já (sem a capa), senão só ao sair.
        val path = project.path ?: return
        if (screen == Screen.Editor) enqueueLifecycle { if (ready) writeHomeCard(path, withThumbnail = false) }
    }

    /**
     * Renomeia um projeto da Home SEM abri-lo: o título mora só no sidecar
     * `.meta.json` (o arquivo `.aurea` e a miniatura não mudam de nome), então
     * basta reescrever o campo e reler a lista. Sem sidecar, nasce um só com o título.
     */
    /**
     * 1.2.0 (F12): fixar, favoritar e tags. Grava na ficha `.meta.json` (merge: o resto
     * da ficha fica) e relê a lista. O autosave preserva (ProjectLibrary.carry).
     */
    fun setProjectLibrary(path: String, change: (LibraryInfo) -> LibraryInfo) {
        viewModelScope.launch(Dispatchers.IO) {
            val metaFile = File(path + META_SUFFIX)
            val j = runCatching { if (metaFile.exists()) JSONObject(metaFile.readText()) else JSONObject() }.getOrElse { JSONObject() }
            ProjectLibrary.put(j, change(ProjectLibrary.of(j)))
            try {
                writeTextAtomic(metaFile, j.toString())
            } catch (e: java.io.IOException) {
                Log.w(TAG, "organizacao do projeto nao gravada: ${e.message}")
            }
            withContext(Dispatchers.Main) { refreshProjects() }
        }
    }

    fun renameProjectFile(path: String, title: String) {
        val clean = title.trim()
        if (clean.isEmpty()) return
        viewModelScope.launch(Dispatchers.IO) {
            val metaFile = File(path + META_SUFFIX)
            val j = try {
                if (metaFile.exists()) JSONObject(metaFile.readText()) else JSONObject()
            } catch (e: Exception) {
                Log.w(TAG, "sidecar ilegivel ao renomear (refeito so com o titulo): ${e.message}")
                JSONObject()
            }
            try {
                writeTextAtomic(metaFile, j.put("title", clean).toString())
            } catch (e: java.io.IOException) {
                Log.w(TAG, "renomear projeto: sidecar nao gravado: ${e.message}")
                withContext(Dispatchers.Main) { errorMessage = appText(R.string.msg_nao_foi_possivel_renomear, humanError(ERRC_IO)) }
            }
            withContext(Dispatchers.Main) { refreshProjects() }
        }
    }

    fun deleteProjects(paths: Collection<String>, neverRead: Collection<String> = emptyList()) {
        val editorOpen = screen == Screen.Editor
        viewModelScope.launch(Dispatchers.IO) {
            // 0.5.2: apagar o projeto também libera a mídia que SÓ ele usava. O
            // motor lê todos os projetos (com .bak e cópias) ANTES de qualquer
            // arquivo sair; ilegível ou export em andamento = a mídia fica.
            val release = if (ready) runCatching { appStorage.planRelease(paths, editorOpen, neverRead) }.getOrNull() else null
            paths.forEach { p ->
                val f = File(p)
                File(directories().thumbs, f.nameWithoutExtension + ".jpg").delete()
                File(p + META_SUFFIX).delete()
                f.delete()
                // Arquivos de recuperação do motor: .bak, .tmp, .corrompido, .vN.bak.
                f.parentFile?.listFiles { s -> s.name.startsWith(f.name + ".") }?.forEach { it.delete() }
            }
            release?.let { plan -> runCatching { appStorage.release(plan) } }
            withContext(Dispatchers.Main) { refreshProjects() }
        }
    }

    // =========================================================================
    // 1.2.5 Lixeira de projetos (ProjectTrash.kt + motor: project/ProjectTrash.hpp)
    // =========================================================================
    /** As entradas da lixeira, a mais recente primeiro (lidas em [refreshTrash]). */
    var trashEntries by mutableStateOf<List<TrashEntry>>(emptyList())
        private set

    /**
     * "Apagar" na Home e no AureaMCP: o projeto vai para a lixeira (30 dias), com
     * as cópias de recuperação, o sidecar e a miniatura. A mídia fica (só sai ao
     * apagar de vez). O que o motor não conseguiu mover fica onde está e avisa.
     */
    fun trashProjects(paths: Collection<String>) {
        viewModelScope.launch(Dispatchers.IO) {
            val dirs = directories()
            val failed = paths.count { !ProjectTrash.move(it, dirs.thumbs, dirs.projects) }
            withContext(Dispatchers.Main) {
                refreshProjects()
                if (failed > 0) errorMessage = appText(R.string.trash_move_failed)
                else showToast(appText(R.string.trash_moved, paths.size))
            }
        }
    }

    /** Relê a lixeira; com o motor pronto, o que passou de 30 dias sai de vez antes. */
    fun refreshTrash() {
        viewModelScope.launch(Dispatchers.IO) {
            val dirs = directories()
            var list = ProjectTrash.list(dirs.projects)
            val now = System.currentTimeMillis()
            val expired = list.filter { it.expiresAtMs <= now }
            // Sem o motor a mídia não seria liberada: espera a próxima leitura.
            if (expired.isNotEmpty() && ready && !exporter.busy) {
                purgeTrash(expired, dirs.projects)
                list = ProjectTrash.list(dirs.projects)
            }
            withContext(Dispatchers.Main) { trashEntries = list }
        }
    }

    fun restoreFromTrash(entry: TrashEntry) {
        viewModelScope.launch(Dispatchers.IO) {
            val dirs = directories()
            val back = ProjectTrash.restore(entry, dirs.thumbs, dirs.projects)
            withContext(Dispatchers.Main) {
                if (back == null) errorMessage = appText(R.string.trash_restore_failed)
                else showToast(appText(R.string.trash_restored, entry.title))
                refreshProjects()
            }
        }
    }

    /** "Apagar de vez" / "Esvaziar lixeira" (a pessoa já confirmou): com a mídia que só eles usavam. */
    fun deleteFromTrash(entries: Collection<TrashEntry>) {
        if (entries.isEmpty()) return
        if (exporter.busy) { showToast(appText(R.string.storage_busy)); return }
        viewModelScope.launch(Dispatchers.IO) {
            val freed = purgeTrash(entries, directories().projects)
            withContext(Dispatchers.Main) {
                showToast(appText(R.string.storage_cleaned, android.text.format.Formatter.formatShortFileSize(getApplication(), freed)))
                refreshProjects()
            }
        }
    }

    /** Fora da main. O plano de mídia lê os `.aurea` da lixeira ANTES de sair; devolve os bytes. */
    private fun purgeTrash(entries: Collection<TrashEntry>, projectsDir: File): Long {
        val editorOpen = screen == Screen.Editor
        val release = if (ready) runCatching { appStorage.planRelease(entries.map { it.projectFile }, editorOpen) }.getOrNull() else null
        var freed = 0L
        entries.forEach { e -> ProjectTrash.remove(e, projectsDir).takeIf { it > 0 }?.let { freed += it } }
        release?.let { plan -> runCatching { freed += appStorage.release(plan) } }
        return freed
    }

    fun duplicateProject(path: String) {
        viewModelScope.launch(Dispatchers.IO) {
            val src = File(path)
            val meta = readMeta(src)
            val title = appText(R.string.app_project_copy_title, meta?.title ?: src.nameWithoutExtension)
            val dst = File(directories().projects, "${uniqueName(title)}.aurea")
            // Disco cheio no meio da cópia derrubava o app (exceção sem dono na
            // corrotina). Agora: o que foi copiado pela metade sai, e a pessoa é avisada.
            val tmp = File(dst.path + ".tmp")
            try {
                src.copyTo(tmp, overwrite = true)
                if (!tmp.renameTo(dst)) throw java.io.IOException("rename da copia falhou")
                meta?.thumbnailPath?.let { t ->
                    val tf = File(t)
                    if (tf.exists()) tf.copyTo(File(directories().thumbs, dst.nameWithoutExtension + ".jpg"), overwrite = true)
                }
                writeTextAtomic(
                    File(dst.absolutePath + META_SUFFIX),
                    JSONObject()
                        .put("title", title)
                        .put("width", meta?.width ?: 0)
                        .put("height", meta?.height ?: 0)
                        .put("fps", (meta?.fps ?: 30f).toDouble())
                        .put("durationFrames", meta?.durationFrames ?: 0)
                        .put("thumbnail", File(directories().thumbs, dst.nameWithoutExtension + ".jpg").absolutePath)
                        .also { j ->
                            // 1.2.0 (F12): a cópia leva favorito e tags; fixar é de um projeto só.
                            val lib = ProjectLibrary.read(path)
                            ProjectLibrary.put(j, lib.copy(pinned = false))
                        }
                        .toString(),
                )
            } catch (e: java.io.IOException) {
                Log.w(TAG, "duplicar projeto falhou: ${e.message}")
                tmp.delete()
                dst.delete()
                File(dst.absolutePath + META_SUFFIX).delete()
                val code = if (e.message?.contains("ENOSPC") == true) ERRC_STORAGE_FULL else ERRC_IO
                withContext(Dispatchers.Main) { errorMessage = appText(R.string.msg_nao_foi_possivel_duplicar, humanError(code)) }
            }
            withContext(Dispatchers.Main) { refreshProjects() }
        }
    }

    // =========================================================================
    // Arquivo do projeto (ProjectFile.kt + motor: ProjectPackage.cpp)
    // =========================================================================
    /** Nome sugerido para o documento do "Exportar arquivo do projeto". */
    fun projectFileName(path: String): String {
        val title = readMeta(File(path))?.title ?: File(path).nameWithoutExtension
        val base = title.replace(Regex("[^\\p{L}\\p{N} _-]"), "").trim().ifEmpty { appText(R.string.editor_projeto_cbe9) }
        return "$base.${ProjectFile.EXTENSION}"
    }

    /** Nome sugerido do WAV do projeto aberto. */
    fun audioFileName(): String {
        val base = project.title.replace(Regex("[^\\p{L}\\p{N} _-]"), "").trim().ifEmpty { appText(R.string.editor_projeto_cbe9) }
        return "$base.wav"
    }

    /** "Só o som": a mixagem do projeto num WAV, primeiro no cache do app e depois no destino escolhido. */
    fun exportAudioFile(target: Uri) {
        if (!acceptsImport()) return
        val app = getApplication<Application>()
        pause()
        busyMessage = appText(R.string.audio_export_working)
        launchImport {
            val code = withContext(Dispatchers.IO) {
                val temp = File.createTempFile("som", ".wav", app.cacheDir)
                try {
                    val made = engine.exportAudioFile(temp.absolutePath)
                    if (made != 0) made
                    else runCatching {
                        (app.contentResolver.openOutputStream(target, "wt") ?: throw java.io.IOException("destino")).use { out ->
                            temp.inputStream().use { it.copyTo(out, 1 shl 16) }
                        }
                        0
                    }.getOrElse { Log.w(TAG, "audio export copy failed", it); ERRC_IO }
                } finally { temp.delete() }
            }
            busyMessage = null
            when (code) {
                0 -> showToast(appText(R.string.audio_export_done))
                3 -> errorMessage = appText(R.string.audio_export_silent)
                else -> errorMessage = humanError(code)
            }
        }
    }

    /** Package the saved project for a community draft, with the same media resolver as export. */
    internal suspend fun prepareCommunityProject(path: String, target: Uri): ProjectFile.ExportOutcome {
        if (ready && project.path == path) withContext(Dispatchers.IO) { saveBlocking(path, withThumbnail = false) }
        return withContext(Dispatchers.IO) {
            val title = readMeta(File(path))?.title ?: File(path).nameWithoutExtension
            ProjectFile.export(getApplication(), engine, path, title, true, target, requireReadable = true)
        }
    }

    /** Grava o projeto (e, com `includeMedia`, a mídia) num arquivo só em `target`. */
    fun exportProjectFile(path: String, includeMedia: Boolean, target: Uri) {
        if (!acceptsImport()) return
        val app = getApplication<Application>()
        busyMessage = appText(R.string.project_file_exporting)
        launchImport launch@{
            // O projeto aberto no editor sai como está agora.
            if (ready && project.path == path) withContext(Dispatchers.IO) { saveBlocking(path, withThumbnail = false) }
            val title = readMeta(File(path))?.title ?: File(path).nameWithoutExtension
            val r = withContext(Dispatchers.IO) { ProjectFile.export(app, engine, path, title, includeMedia, target) }
            busyMessage = null
            when {
                r.code != 0 -> errorMessage = appText(R.string.project_file_export_failed, projectFileError(r.code))
                r.skipped > 0 -> showToast(appText(R.string.project_file_exported_skipped, r.skipped))
                else -> showToast(appText(R.string.project_file_exported))
            }
        }
    }

    /** Lê um arquivo do projeto (ou um `.aurea`) como projeto NOVO — nunca por cima de outro. */
    /**
     * [onDone] (20/12/2026, aba Modelos): o caminho do projeto importado, ou nulo se não
     * entrou. Chega depois de a importação soltar o app, então já dá para abrir o projeto.
     */
    fun importProjectFile(uri: Uri, onDone: ((String?) -> Unit)? = null) {
        if (!acceptsImport()) { onDone?.invoke(null); return }
        val app = getApplication<Application>()
        busyMessage = appText(R.string.project_file_importing)
        launchImport launch@{
            var imported: String? = null
            try {
            val fallback = (displayName(uri) ?: appText(R.string.project_file_imported_title))
                .substringBeforeLast('.').ifBlank { appText(R.string.project_file_imported_title) }
            val r = withContext(Dispatchers.IO) {
                val out = ProjectFile.import(app, engine, uri, directories().projects, fallback) { uniqueName(it) }
                if (out.code == 0) {
                    // Sidecar com o título (Home); tamanho e duração vêm na primeira abertura.
                    runCatching {
                        val j = JSONObject().put("title", out.title)
                        ProjectLibrary.put(j, out.library)   // 1.2.0 (F12): veio no pacote
                        writeTextAtomic(File(out.path + META_SUFFIX), j.toString())
                    }
                }
                out
            }
            busyMessage = null
            if (r.code != 0) {
                errorMessage = projectFileError(r.code)
                return@launch
            }
            refreshProjects()
            com.aurea.aurea.effects.PluginRuntime.offerEmbedded(r.plugins)
            showToast(
                if (r.missing > 0) appText(R.string.project_file_imported_missing, r.title, r.missing)
                else appText(R.string.project_file_imported, r.title),
            )
            imported = r.path
            } finally {
                // Postado: roda depois do finally do launchImport (activeImports volta a 0).
                if (onDone != null) android.os.Handler(android.os.Looper.getMainLooper()).post { onDone(imported) }
            }
        }
    }

    fun exportProjectBackup(target: Uri) {
        if (!acceptsImport()) return
        val app = getApplication<Application>()
        busyMessage = appText(R.string.project_backup_saving)
        launchImport {
            val openPath = project.path?.takeIf { ready && it.isNotEmpty() }
            val result = withContext(Dispatchers.IO) {
                if (openPath != null) {
                    val saveCode = saveBlocking(openPath, withThumbnail = false)
                    if (saveCode != 0) return@withContext ProjectFile.BackupOutcome(saveCode)
                }
                val files = directories().projects.listFiles { file -> file.isFile && file.extension.equals("aurea", ignoreCase = true) }
                    ?: return@withContext ProjectFile.BackupOutcome(ProjectFile.ERR_IO)
                val entries = files.sortedBy { it.name }.map { it to (readMeta(it)?.title ?: it.nameWithoutExtension) }
                ProjectFile.exportBackup(app, engine, entries, target)
            }
            when {
                result.code != 0 -> {
                    val reason = projectFileError(result.code)
                    errorMessage = result.projectTitle?.let { appText(R.string.project_backup_project_failed, it, reason) } ?: reason
                }
                result.count == 0 -> showToast(appText(R.string.project_backup_empty))
                else -> showToast(appText(R.string.project_backup_saved, result.count))
            }
        }
    }

    fun restoreProjectBackup(source: Uri) {
        if (!acceptsImport()) return
        val app = getApplication<Application>()
        busyMessage = appText(R.string.project_backup_restoring)
        launchImport {
            val result = withContext(Dispatchers.IO) { ProjectFile.restoreBackup(app, engine, source, directories().projects) }
            if (result.code != 0) {
                errorMessage = if (result.code == ProjectFile.ERR_NOT_PROJECT) appText(R.string.project_backup_invalid) else projectFileError(result.code)
                return@launchImport
            }
            refreshProjects()
            com.aurea.aurea.effects.PluginRuntime.offerEmbedded(result.plugins)
            showToast(appText(R.string.project_backup_restored, result.count))
        }
    }

    private fun projectFileError(code: Int): String = when (code) {
        ProjectFile.ERR_NOT_PROJECT -> appText(R.string.project_file_err_not_project)
        ProjectFile.ERR_NEWER -> appText(R.string.project_file_err_newer)
        ProjectFile.ERR_CORRUPT, ProjectFile.ERR_CHECKSUM -> appText(R.string.project_file_err_corrupt)
        ProjectFile.ERR_IO -> appText(R.string.project_file_err_unreadable)
        ProjectFile.ERR_MISSING_MEDIA -> appText(R.string.project_backup_missing)
        else -> humanError(code)
    }

    // =========================================================================
    // Quarentena (ProjectGuard): projeto com que o app morreu ao abrir,
    // importar ou exportar não é tocado de novo sem a pessoa escolher.
    // =========================================================================
    /** Projetos em quarentena (lidos na abertura). */
    var quarantined by mutableStateOf<List<ProjectGuard.Quarantined>>(emptyList())
        private set

    private fun applyQuarantine(list: List<ProjectGuard.Quarantined>) {
        quarantinedPaths = list.mapTo(HashSet()) { it.path }
        quarantined = list
    }

    /** A pergunta Recuperar/Apagar aberta na Home (null = nenhuma). */
    var quarantinePrompt by mutableStateOf<ProjectGuard.Quarantined?>(null)
        private set

    /** Título do projeto em quarentena, pelo sidecar (sem abrir o projeto). */
    fun quarantineTitle(q: ProjectGuard.Quarantined): String =
        projects.firstOrNull { it.path == q.path }?.title ?: File(q.path).nameWithoutExtension

    private fun checkQuarantineOnLaunch() {
        val app = getApplication<Application>()
        viewModelScope.launch(Dispatchers.IO) {
            val list = ProjectGuard.onLaunch(app)
            withContext(Dispatchers.Main) {
                applyQuarantine(list)
                if (list.isNotEmpty()) {
                    Log.w(TAG, "projetos em quarentena: ${list.size}")
                    quarantinePrompt = list.last()
                    refreshProjects()   // a capa deles sai da lista
                }
            }
        }
    }

    /**
     * "Recuperar": sai da quarentena e abre (o marcador volta: se cair de novo, volta à
     * quarentena). Caiu ao ABRIR: abre no modo leve, sem 3D nem efeitos na prévia. Abrir
     * igual repetia a mesma queda no driver da GPU e o projeto ficava preso.
     */
    fun recoverQuarantined(path: String) {
        val app = getApplication<Application>()
        val light = quarantined.any { it.path == path && it.stage == ProjectGuard.Stage.OPEN }
        quarantinePrompt = null
        viewModelScope.launch {
            applyQuarantine(withContext(Dispatchers.IO) { ProjectGuard.release(app, path) })
            refreshProjects()
            openProject(path, light)
        }
    }

    /** "Apagar": o projeto (e os arquivos de recuperação dele) sai do aparelho. */
    fun deleteQuarantined(path: String) {
        val app = getApplication<Application>()
        quarantinePrompt = null
        viewModelScope.launch {
            applyQuarantine(withContext(Dispatchers.IO) { ProjectGuard.release(app, path) })
            // Já derrubou o app ao abrir: o motor não o lê nem para liberar a mídia
            // (ela fica e aparece depois como "sem projeto").
            deleteProjects(listOf(path), neverRead = listOf(path))
        }
    }

    fun dismissQuarantinePrompt() { quarantinePrompt = null }

    fun refreshProjects() {
        viewModelScope.launch(Dispatchers.IO) {
            val dir = directories().projects
            val list = dir.listFiles { f -> f.extension == "aurea" }
                ?.mapNotNull { f -> readMeta(f) }
                ?.sortedByDescending { it.modifiedMs }
                ?: emptyList()
            withContext(Dispatchers.Main) {
                projects = list
                projectsLoaded = true
                refreshTrash()   // 1.2.5: a contagem da aba Lixeira e o prazo de 30 dias
            }
        }
    }

    private fun readMeta(file: File): ProjectEntry? {
        if (!file.exists()) return null
        val metaFile = File(file.absolutePath + META_SUFFIX)
        // Sidecar ilegível ou com número inválido (NaN do import): o cartão sai
        // com o nome do arquivo e os padrões — nunca uma exceção na Home.
        val json = try {
            if (metaFile.exists() && metaFile.length() in 1..(256 * 1024)) metaFile.readText() else null
        } catch (e: Exception) {
            Log.w(TAG, "sidecar ilegivel (${file.name}): ${e.message}")
            null
        }
        val entry = ProjectMeta.entry(file.absolutePath, file.nameWithoutExtension, file.lastModified(), json) { File(it).exists() }
            // Omega home: o tamanho do arquivo vai na ficha da linha.
            .copy(sizeBytes = file.length())
        // Em quarentena (o app morreu com o motor nele): nem a capa é decodificada.
        return if (entry.path in quarantinedPaths) entry.copy(thumbnailPath = null) else entry
    }

    private fun uniqueName(title: String): String {
        val base = title.replace(Regex("[^\\p{L}\\p{N} _-]"), "").trim().ifEmpty { "Projeto" }
        val dir = directories().projects
        var name = base
        var i = 2
        while (File(dir, "$name.aurea").exists()) name = "$base ($i)".also { i++ }
        return name
    }

    /** Uso de memória do motor por categoria (null = motor ainda subindo). */
    fun engineMemory(): LongArray? = if (ready) engine.memoryReport() else null

    /** Bitmaps de miniatura guardados pela UI agora. */
    fun uiThumbnailBytes(): Long = thumbnails.bytes()

    /**
     * Limpa um tipo de cache (Ajustes › Armazenamento). `MEMORY` = caches de
     * memória (miniaturas, waveform, quadros decodificados, cache de render):
     * o mesmo caminho do aviso de pressão do sistema, no nível mais forte.
     * Devolve os bytes liberados. Nunca toca em projeto.
     */
    fun clearStorage(id: String): Long {
        if (id == MEMORY) {
            thumbnails.clear()
            effectPreviews?.trimMemory()
            var freed = 0L
            synchronized(lifecycleLock) { if (ready) freed = engine.trimMemory(TRIM_COMPLETE) }
            return freed
        }
        if (id == CacheStorage.EXPORT && exporter.busy) return 0L
        // 0.5.2: PreRender e mídia otimizada são do motor (ele sabe o que está em uso).
        if (id == CacheStorage.PRERENDER) {
            if (!ready || exporter.busy) return 0L
            val before = storage.scan(exporter.busy).firstOrNull { it.id == id }?.bytes ?: 0L
            return if (engine.clearPreRenderCache()) before else 0L
        }
        if (id == CacheStorage.PROXIES) return if (ready) engine.clearProxyCache() else 0L
        if (id == AppStorage.ORPHAN_MEDIA || id == AppStorage.APP_EXPORTS) {
            if (!ready || exporter.busy) return 0L
            return appStorage.clean(id)
        }
        val freed = storage.clear(id)
        if (id == CacheStorage.PREVIEWS) effectPreviews?.clear()
        return freed
    }

    /**
     * "Limpar tudo": todos os tipos regeneráveis, em disco e na memória.
     * Onde fica cada um está em [CacheStorage]; projetos nunca. Devolve os
     * bytes liberados (disco + memória do motor).
     */
    fun clearCache() {
        // 1.0.6: fora da main. Aqui a main varria e apagava as pastas e, no fim,
        // esperava o lifecycleLock — que a subida do motor segura durante o
        // initialize (10–20 s compilando shaders em PowerVR): ANR no "Limpar
        // cache" com o motor ainda subindo (vivo 1938, build 2222/2225).
        viewModelScope.launch(Dispatchers.IO) {
            var freed = 0L
            runCatching {
                for (k in storage.scan(exporter.busy)) freed += clearStorage(k.id)
                freed += clearStorage(MEMORY)
            }.onFailure { Log.w(TAG, "limpar cache falhou", it) }
            withContext(Dispatchers.Main) {
                showToast(appText(R.string.msg_cache_cleared, "%.1f".format(freed / (1024.0 * 1024.0))))
            }
        }
    }

    /**
     * Tela de armazenamento (0.5.2): as linhas medidas agora, null = medindo.
     * Medir lê todos os projetos e as pastas inteiras: sempre fora da main.
     */
    var storageLines by mutableStateOf<List<StorageLine>?>(null)
        private set

    fun refreshStorage() {
        storageLines = null
        viewModelScope.launch(Dispatchers.IO) {
            val caches = storage.scan(exporter.busy)
            val project = if (ready) runCatching { appStorage.scan() }.getOrDefault(emptyList()) else emptyList()
            val byId = caches.associateBy { it.id }
            fun line(id: String) = byId[id]?.let { StorageLine(it.id, it.title, it.detail, it.bytes, it.files, StorageClean.CACHE) }
            val rest = caches.filter { it.id in OTHER_CACHE_IDS }
            val lines = project + listOfNotNull(line(CacheStorage.PRERENDER), line(CacheStorage.PROXIES)) +
                StorageLine(OTHER_CACHES, appText(R.string.storage_caches_title), appText(R.string.storage_caches_detail),
                    rest.sumOf { it.bytes }, rest.sumOf { it.files }, StorageClean.CACHE)
            withContext(Dispatchers.Main) { storageLines = lines }
        }
    }

    /** Limpa uma linha da tela (a de confirmação já foi confirmada na tela). */
    fun cleanStorage(id: String) {
        if (exporter.busy) { showToast(appText(R.string.storage_busy)); return }
        viewModelScope.launch(Dispatchers.IO) {
            val freed = runCatching {
                if (id == OTHER_CACHES) OTHER_CACHE_IDS.sumOf { clearStorage(it) } else clearStorage(id)
            }.getOrDefault(0L)
            withContext(Dispatchers.Main) {
                if (id == OTHER_CACHES) effectPreviews?.clear()
                showToast(if (freed > 0) appText(R.string.storage_cleaned,
                    android.text.format.Formatter.formatShortFileSize(getApplication(), freed)) else appText(R.string.storage_nothing))
            }
            refreshStorage()
        }
    }

    fun dismissError() {
        errorMessage = null
    }

    // =============================================================================
    // Omega conteúdo (área 06): editores de conteúdo — desenho, Editar pontos,
    // alças de texto e de forma, fontes. As regras moram no motor
    // (EngineOmegaContent.cpp); aqui só a ponte e o estado da casca.
    // =============================================================================
    /** Editor que a casca deve abrir (depois de criar a camada; ver EditorScreen). */
    enum class ContentEditorRequest { Drawing, EditPoints }
    var contentEditorRequest by mutableStateOf<ContentEditorRequest?>(null)

    /** A camada vetorial escolhida é de desenho (o editor de desenho abre nela). */
    val isDrawingLayer: Boolean get() = isVectorLayer && vectorDoc?.drawing == true

    /** "Mão livre": camada de desenho nova, escolhida, e o editor de desenho. */
    fun startDrawing(inScene: Boolean = false) {
        if (playing) pause()
        vectorTool = 0
        val id = engine.addDrawingLayer()
        if (id < 0) {
            errorMessage = appText(R.string.msg_nao_foi_possivel_criar_o_desenho, -id)
            return
        }
        if (inScene) engine.setLayer3D(id, true)
        refreshNow()
        vectorGroup = 0
        vectorPath = 0
        vectorPoint = -1
        select(id)
        contentEditorRequest = ContentEditorRequest.Drawing
    }

    /**
     * Um traço do editor de desenho ([tool] 0 caneta, 1 pincel, 2 preencher,
     * 3 borracha; [xyp] x, y em px da composição + pressão). Um passo de desfazer.
     */
    fun commitDrawingStroke(tool: Int, rgba: FloatArray, width: Float, xyp: FloatArray): Boolean {
        val id = primary ?: return false
        if (xyp.size < 3) return false
        val r = engine.addDrawingStroke(id, tool, rgba, width, xyp)
        if (r < 0) return false
        vectorGroup = max(0, (vectorDoc?.groups?.size ?: 0))
        refreshNow()
        return true
    }

    /** Operação de ponto do Editar pontos (ver `Engine::PathOp`). Índice escolhido ou −1. */
    fun editVectorPath(op: Int, args: FloatArray, continuing: Boolean): Int {
        val id = primary ?: return -1
        if (playing) pause()
        val r = engine.editVectorPath(id, vectorGroup, vectorPath, op, args, continuing)
        refreshVector()
        if (!continuing) refreshNow()
        return r
    }

    /**
     * Arrasto de pontos (kind 0) ou de uma alça (1 entrada, 2 saída) do caminho
     * escolhido no palco, de `from` a `to` em px da composição: o motor leva os
     * dois ao plano da camada (3D: raio da câmera × plano) e aplica a regra do
     * Editar pontos. `locks`: bit0 trava o ângulo, bit1 o comprimento.
     */
    fun dragVectorPathOnStage(kind: Int, points: IntArray, fromX: Float, fromY: Float, toX: Float, toY: Float,
        locks: Int, continuing: Boolean): Int {
        val id = primary ?: return -1
        if (playing) pause()
        val r = engine.dragVectorPathOnStage(id, vectorGroup, vectorPath, kind, points, fromX, fromY, toX, toY, locks, continuing)
        refreshVector()
        if (!continuing) refreshNow()
        return r
    }

    /** Camada 3D de lado para a câmera: o dedo não acha o plano (aviso uma vez por arrasto). */
    fun warnVectorPlaneEdgeOn() = showToast(appText(R.string.om_pts_3d_edge))

    /** Pontos do caminho escolhido no palco (Engine::vector_path_stage_points). */
    fun vectorStagePoints(): FloatArray? = primary?.let { engine.vectorPathStagePoints(it, vectorGroup, vectorPath) }

    /** Escolhe o contorno (caminho) do grupo atual sem soltar o ponto da faixa. */
    fun chooseContour(path: Int) {
        vectorPath = max(0, path)
        vectorPoint = -1
        refreshVector()
    }

    /** Alça de largura da caixa de texto no palco (dx, dy em px da composição). */
    fun dragTextBoxWidth(dx: Float, dy: Float, continuing: Boolean) {
        val id = primary ?: return
        if (playing) pause()
        if (engine.dragTextBoxWidth(id, dx, dy, continuing)) refreshDetail()
    }

    /** 0.5.0: alças dos parâmetros da forma escolhida no playhead (6 floats cada). */
    fun shapeParamHandles(): FloatArray? = primary?.let { engine.queryShapeParamHandles(it) }

    /** 0.5.0: leva a alça do parâmetro ao ponto (x, y), em px da forma, origem no centro. */
    fun dragShapeParamHandle(param: Int, x: Float, y: Float, continuing: Boolean) {
        val id = primary ?: return
        if (playing) pause()
        if (engine.dragShapeParamHandle(id, param, x, y, continuing)) refreshDetail()
    }

    /** Alça de tamanho da forma: du/dv = passo em px da forma desde o último envio. */
    fun resizeShapeHandle(handle: Int, du: Float, dv: Float, keepRatio: Boolean, fromCenter: Boolean, continuing: Boolean) {
        val id = primary ?: return
        if (playing) pause()
        if (engine.resizeShapeHandle(id, handle, du, dv, keepRatio, fromCenter, continuing)) refreshDetail()
    }

    /** Apaga uma fonte importada; os textos que a usavam voltam à fonte padrão. */
    fun removeImportedFont(item: FontItem): Boolean {
        if (!item.imported) return false
        val ok = engine.removeImportedFont(item.path)
        if (ok) {
            fonts = fonts.filterNot { it.path == item.path }
            // F11: a face sai da pasta (se nenhuma outra importada tiver a mesma chave).
            val key = com.aurea.aurea.editor.FontPrefs.key(item)
            if (fonts.none { it.imported && com.aurea.aurea.editor.FontPrefs.key(it) == key }) {
                com.aurea.aurea.editor.FontPrefs.forgetFont(key)
            }
            refreshTextFont()
            refreshNow()
        }
        return ok
    }

    /** Fonte escolhida no modo de texto (2D: a família; 3D: o arquivo). */
    fun applyFontAnywhere(item: FontItem?) {
        val t3 = text3d
        if (t3 != null) setText3D(t3.copy(fontPath = item?.path.orEmpty()))
        else applyTextFont(item)
    }

    /** Alinhamento seguinte do ciclo E → C → D (barra de estilo do modo de texto). */
    fun cycleTextAlignment() {
        val t3 = text3d
        if (t3 != null) { setText3D(t3.copy(alignment = (t3.alignment + 1).mod(3))); return }
        val a = textDetail?.alignment ?: 0
        setTextAlignment((a + 1).mod(3))
    }

    companion object {
        const val THUMB_MAX = 512
        /** Engine::kUngroupEffectsReason: a única recusa que "levar para um ajuste" resolve. */
        const val UNGROUP_EFFECTS_REASON = "a camada do grupo tem efeitos"
        /** `addLight`: 0 direcional, 1 pontual, 2 spot, 3 ambiente, 4 Flare 3D (Engine::kAddLightFlare). */
        const val LIGHT_FLARE = 4
        /** Quadros parados antes de o laço de status ficar ocioso (~0,5 s a 60 Hz). */
        const val QUIET_FRAMES = 30
        const val IDLE_POLL_MS = 250L
        /** Quanto a tela espera a malha 3D antes do véu de ocupado. */
        const val MESH_WAIT_MS = 400L
        /** Silêncio depois da última mudança antes do autosave. */
        const val AUTOSAVE_IDLE_NS = 3_000_000_000L
        /** Gesto aberto e parado por mais que isto = desemparelhado; o autosave grava assim mesmo. */
        const val STALE_GESTURE_NS = 10_000_000_000L
        /** Espera depois de um autosave que falhou (ex.: armazenamento cheio). */
        const val AUTOSAVE_RETRY_NS = 30_000_000_000L
        const val META_SUFFIX = ".meta.json"
        /** 1.2.5: Errc::NotSupported de nativeImportAnimatedImage = imagem parada (importa como imagem). */
        const val NOT_ANIMATED = 6L
        /** Quanto tempo depois de abrir um crash ainda conta como "ao abrir" (ProjectGuard). */
        const val OPEN_GUARD_MS = 5_000L
        /** 1.0.8: motor que não ficou pronto em 30 s vira aviso na tela (era silêncio). */
        const val ENGINE_SLOW_START_MS = 30_000L
        /** `kInvalidIndex` do C++: keyframe que não é de efeito. */
        const val NO_EFFECT = -1
        /** Dividir TOCANDO: quadros de atraso do cabeçote lido aqui que ainda contam (o motor decide). */
        const val LIVE_SPLIT_SLACK = 8
        /** Índices de `LayerSetCameraParam` (ver Command.hpp). */
        const val CAMERA_LENS_FOCAL = 0
        const val CAMERA_LENS_DOF = 1
        const val CAMERA_LENS_FOCUS = 2
        const val CAMERA_LENS_APERTURE = 3
        const val CAMERA_LENS_BLUR = 4
        /** A câmera afeta as camadas 2D abaixo dela (0/1). */
        const val CAMERA_AFFECTS_BELOW = 7
        /** 0.4.6: câmera paralela (ortográfica). */
        const val CAMERA_PARALLEL = 8
        /** `ParticleParam::Count` do motor (contrato v21: 70 parâmetros). */
        const val PARTICLE_PARAM_COUNT = 70
        /** Fontes aceitas na importação (o motor converte WOFF e coleções). */
        val FONT_EXTENSIONS = setOf("ttf", "otf", "ttc", "otc", "woff")
        /** Amostras do gráfico de velocidade (painel de velocidade). */
        const val SPEED_GRAPH_SAMPLES = 96
        /** Id do "tipo" memória na tela Armazenamento. */
        const val MEMORY = "memoria"
        /** Tela de armazenamento: os caches pequenos numa linha só. */
        const val OTHER_CACHES = "outros-caches"
        val OTHER_CACHE_IDS = listOf(CacheStorage.PIPELINES, CacheStorage.PREVIEWS, CacheStorage.EXPORT,
            CacheStorage.CAPTIONS, CacheStorage.ORPHAN_THUMBS, CacheStorage.OTHER)
        // ComponentCallbacks2.TRIM_MEMORY_* (valores do SDK).
        const val TRIM_RUNNING_LOW = 10
        const val TRIM_RUNNING_CRITICAL = 15
        const val TRIM_UI_HIDDEN = 20
        const val TRIM_COMPLETE = 80
        /** AureaMCP fora do app: o motor dorme depois deste tempo sem chamadas de agente. */
        const val AGENT_IDLE_MS = 3L * 60 * 1000
        const val AGENT_SAVE_MS = 4_000L
    }
}

/**
 * Miniaturas da timeline: pequenas imagens (não é o preview) pedidas ao motor,
 * que as decodifica em baixa prioridade. `get` devolve null enquanto a
 * miniatura não chegou; a UI redesenha quando `thumbnailGeneration` muda.
 */
/** `LayerKind::Composition` (grupo / pré-composição). */
internal const val LAYER_KIND_GROUP = 12

/** 0.5.3: uma camada de DENTRO de um grupo aberto na timeline (o id só vale com [group]). */
class GroupInnerRow(val group: Long, val row: LayerRow, val editable: Boolean) {
    override fun equals(other: Any?): Boolean = other is GroupInnerRow && other.group == group &&
        other.editable == editable && row.sameAs(other.row)
    override fun hashCode(): Int = (group * 31 + row.id).hashCode()
}

class ThumbnailCache(private val engine: AureaEngine) {
    internal var epoch = 0L
        private set
    // Chave composta: o id da camada é `geração << 32 | índice`, e o antigo
    // `layer * 31 + frame` colidia entre camadas vizinhas (camada 0 no frame 31
    // = camada 1 no frame 0 → miniatura de outra camada).
    // 0.5.3: `group` != 0 = camada de dentro de um grupo aberto na timeline (os
    // ids se repetem entre composições; o grupo faz parte da chave).
    // [content]: `frame` contado do começo da MÍDIA (a Edição): mover, cortar com
    // ripple e slip não trocam nem embaralham as miniaturas prontas.
    private data class Key(val layer: Long, val frame: Int, val height: Int, val group: Long = 0L, val content: Boolean = false)

    // Por BYTES (Fase 8B §12): 400 miniaturas de 96 px de altura em 16:9 já
    // passavam de 25 MB. Teto: 1/16 do heap do app, entre 8 e 24 MB.
    private val cache = object : android.util.LruCache<Key, Bitmap>(MAX_BYTES) {
        override fun sizeOf(key: Key, value: Bitmap) = value.allocationByteCount
    }
    private val buffer: ByteBuffer = directBuffer(512 * 512 * 4)
    private val width = IntArray(1)

    /**
     * Pedaço de um corte → camada dona das miniaturas. Os dois lados de um
     * split mostram a MESMA mídia no MESMO lugar (a origem `início − deslocamento`
     * não muda), então o pedaço novo usa os ladrilhos já prontos do original:
     * cortar não refaz a tira inteira (eram dezenas de consultas ao motor, cada
     * uma no lock do modelo que o preview segura, mais um Bitmap por ladrilho na
     * thread da UI — o engasgo do "cortar fica lento" em aparelho de 3 GB).
     */
    private val owners = HashMap<Long, Long>()

    fun ownerOf(layer: Long): Long = owners[layer] ?: layer

    /** O pedaço [piece] de um corte passa a ler as miniaturas de [original]. */
    fun alias(piece: Long, original: Long) {
        if (piece == original) return
        if (owners.size >= MAX_OWNERS) owners.clear()   // só perde o compartilhamento
        owners[piece] = ownerOf(original)
    }

    /** O tempo da camada mudou (velocidade, rampa, ao contrário): volta a pedir as dela. */
    fun unalias(layer: Long) {
        owners.remove(layer)
        cache.snapshot().keys.forEach { if (it.content && it.layer == layer) cache.remove(it) }
    }

    /** Quem chama arredonda o frame para a grade de 250 ms do motor (a timeline pede um frame por balde). */
    fun get(layer: Long, timelineFrame: Int, heightPx: Int, group: Long = 0L, origin: Int? = null): Bitmap? {
        val key = if (origin != null) Key(ownerOf(layer), timelineFrame - origin, heightPx, content = true) else if (group == 0L) Key(ownerOf(layer), timelineFrame, heightPx) else Key(layer, timelineFrame, heightPx, group)
        cache.get(key)?.let { return it }
        buffer.clear()
        val bytes = if (group == 0L) engine.queryThumbnail(layer, timelineFrame, heightPx, buffer, width)
            else engine.queryGroupThumbnail(group, layer, timelineFrame, heightPx, buffer, width)
        if (bytes <= 0 || width[0] <= 0) return null
        buffer.rewind()
        return try {
            val bmp = Bitmap.createBitmap(width[0], heightPx, Bitmap.Config.ARGB_8888)
            try { bmp.copyPixelsFromBuffer(buffer) } catch (failure: Exception) { bmp.recycle(); throw failure }
            cache.put(key, bmp)
            bmp
        } catch (_: OutOfMemoryError) { clear(); null }
    }

    fun clear() { epoch++; cache.evictAll(); owners.clear() }

    /** Pressão de memória: fica só a fração mais recente (o que está na tela). */
    fun trimTo(fraction: Float) { epoch++; cache.trimToSize((cache.size() * fraction).toInt()) }

    fun bytes(): Long = cache.size().toLong()

    private companion object {
        val MAX_BYTES: Int = com.aurea.aurea.engine.DeviceMemoryClass.thumbnailCacheBytes(
            Runtime.getRuntime().maxMemory(), com.aurea.aurea.engine.DeviceMemoryClass.low)
        const val MAX_OWNERS = 4096
    }
}

/** Comprimento das setas do gizmo 3D, em unidades do mundo (px da composição no plano Z = 0). */
const val GIZMO_LENGTH = 320f
const val GIZMO_MOVE = 0
const val GIZMO_ROTATE = 1
const val GIZMO_SCALE = 2
/** Cena 3D: a ferramenta Selecionar (sem gizmo). As outras são as GIZMO_*. */
const val SCENE_TOOL_SELECT = -1
/** Cena 3D: a mãozinha, que leva a vista. */
const val SCENE_TOOL_HAND = -2
/** Ferramentas do modo de pose (barra da esquerda). */
const val POSE_TOOL_SELECT = 0
const val POSE_TOOL_ROTATE = 1
const val POSE_TOOL_MOVE = 2
const val POSE_TOOL_IK = 3
const val POSE_TOOL_HAND = 4
/** Intervalo mínimo entre releituras do inspetor durante o playback (10 Hz). */
private const val DETAIL_PLAYBACK_NS = 100_000_000L
/** 1.1.4: parâmetros dos efeitos tocando: 5 Hz, o ritmo do laço de estado do iOS. */
private const val EFFECT_PARAMS_PLAYBACK_NS = 200_000_000L
/** 1.1.4: dentro de um gesto, uma releitura completa do modelo a cada 1 s (ver `refreshModel`). */
private const val GESTURE_FULL_REFRESH_NS = 1_000_000_000L
/** 1.1.4: JSON de legendas até este tamanho é lido na hora; maior vai para fora da main. */
private const val CAPTION_PARSE_INLINE_CHARS = 16 * 1024

/**
 * Receita do texto 3D: geometria, chanfro e PBR. A ordem dos numeros em
 * [toFields] e o contrato com o motor (`kText3DFields` em aurea_jni.cpp e
 * `Text3DSpec` em Text3D.hpp) - mexer aqui sem mexer la desalinha os dois.
 *
 * Profundidade e chanfro sao em "alturas de letra" (1 = o tamanho da fonte).
 */
data class Text3DInfo(
    val content: String,
    val depth: Float,
    val alignment: Int,
    val color: FloatArray,
    val bevel: Boolean = false,
    val bevelWidth: Float = 0.02f,
    val bevelDepth: Float = 0.02f,
    val bevelSegments: Int = 3,
    val bevelRoundness: Float = 1f,
    val metallic: Float = 0f,
    val roughness: Float = 0.35f,
    val specular: Float = 1f,
    val occlusion: Float = 1f,
    val emissive: FloatArray = floatArrayOf(0f, 0f, 0f),
    val emissiveStrength: Float = 1f,
    val regionMaterials: Boolean = false,
    val sideColor: FloatArray = floatArrayOf(1f, 1f, 1f, 1f),
    val sideMetallic: Float = 0f,
    val sideRoughness: Float = 0.35f,
    val bevelColor: FloatArray = floatArrayOf(1f, 1f, 1f, 1f),
    val bevelMetallic: Float = 0f,
    val bevelRoughness: Float = 0.35f,
    val fontPath: String = "",
    val animation: Int = 0,
    val animationDuration: Float = 2f,
    val animationStagger: Float = .12f,
    val animationAmount: Float = .3f,
    val surfaceFinish: Int = 0,
    val separateGlyphs: Boolean = false,
    /** 0.5.4: 0 Padrão (PBR), 1 Cartoon (cel + contorno; scene3d::kText3DStyleCartoon). */
    val style: Int = 0,
    val toonSideAuto: Boolean = true,
    val toonSideColor: FloatArray = floatArrayOf(0.62f, 0.2f, 0.3f, 1f),
    val toonHighlight: Float = 0.45f,
    val outlineColor: FloatArray = floatArrayOf(0.106f, 0.098f, 0.176f, 1f),
    /** Largura do contorno em px da composição (o valor parado; o ◆ fica na trilha). */
    val outlineWidth: Float = 8f,
    val helix: Boolean = false,
    val helixRadius: Float = 2.25f,
    val helixTurns: Float = 1.5f,
    val helixPitch: Float = 1.1f,
    val helixPhase: Float = 0f,
    val tubular: Boolean = false,
    val tubeRadius: Float = .045f,
    /** 2.0.0 Halo (scene3d::kText3DStyleGlow): cor no meio e nas pontas, alcance, força, e o bloco comprido. */
    val glowColor: FloatArray = floatArrayOf(.24f, .44f, .95f, 1f),
    val glowEdgeColor: FloatArray = floatArrayOf(.40f, .78f, .88f, 1f),
    val glowSize: Float = .75f,
    val glowStrength: Float = .75f,
    val dropLength: Float = 0f,
    val dropAngle: Float = 45f,
) {
    val cartoon: Boolean get() = style == STYLE_CARTOON
    val glow: Boolean get() = style == STYLE_GLOW
    /** Cor de exibição (Cartoon e Halo): os acabamentos metálicos e realistas não se aplicam. */
    val flat: Boolean get() = cartoon || glow
    /** O material pronto que está no texto, para a fileira marcar (null: acabamento comum, marcado pelo motor). */
    val readyPreset: Text3DPreset? get() = when {
        glow -> if (dropLength > 0f) Text3DPreset.GlowBlock else Text3DPreset.Glow
        cartoon -> if (!toonSideAuto && toonHighlight <= 0f) Text3DPreset.InkPoster else Text3DPreset.Cartoon
        else -> null
    }

    fun toFields(): FloatArray = floatArrayOf(
        depth, alignment.toFloat(), color[0], color[1], color[2],
        if (bevel) 1f else 0f, bevelWidth, bevelDepth, bevelSegments.toFloat(), bevelRoundness,
        metallic, roughness, specular, occlusion,
        emissive[0], emissive[1], emissive[2], emissiveStrength,
        if (regionMaterials) 1f else 0f,
        sideColor[0], sideColor[1], sideColor[2], sideMetallic, sideRoughness,
        bevelColor[0], bevelColor[1], bevelColor[2], bevelMetallic, bevelRoughness,
        animation.toFloat(), animationDuration, animationStagger, animationAmount,
        surfaceFinish.toFloat(), if (separateGlyphs) 1f else 0f,
        style.toFloat(), if (toonSideAuto) 1f else 0f, toonSideColor[0], toonSideColor[1], toonSideColor[2],
        toonHighlight, outlineColor[0], outlineColor[1], outlineColor[2], outlineWidth,
        if (helix) 1f else 0f, helixRadius, helixTurns, helixPitch, helixPhase,
        if (tubular) 1f else 0f, tubeRadius,
        glowColor[0], glowColor[1], glowColor[2], glowEdgeColor[0], glowEdgeColor[1], glowEdgeColor[2],
        glowSize, glowStrength, dropLength, dropAngle,
    )

    fun sameAs(o: Text3DInfo?): Boolean =
        o != null && content == o.content && alignment == o.alignment && surfaceFinish == o.surfaceFinish && separateGlyphs == o.separateGlyphs &&
            fontPath == o.fontPath && animation == o.animation && animationDuration == o.animationDuration &&
            animationStagger == o.animationStagger && animationAmount == o.animationAmount &&
            depth == o.depth && bevel == o.bevel && bevelWidth == o.bevelWidth &&
            bevelDepth == o.bevelDepth && bevelSegments == o.bevelSegments &&
            bevelRoundness == o.bevelRoundness && metallic == o.metallic &&
            roughness == o.roughness && specular == o.specular && occlusion == o.occlusion &&
            emissiveStrength == o.emissiveStrength && regionMaterials == o.regionMaterials &&
            sideMetallic == o.sideMetallic && sideRoughness == o.sideRoughness &&
            bevelMetallic == o.bevelMetallic && bevelRoughness == o.bevelRoughness &&
            color.contentEquals(o.color) && emissive.contentEquals(o.emissive) &&
            sideColor.contentEquals(o.sideColor) && bevelColor.contentEquals(o.bevelColor) &&
            style == o.style && toonSideAuto == o.toonSideAuto && toonHighlight == o.toonHighlight &&
            outlineWidth == o.outlineWidth && toonSideColor.contentEquals(o.toonSideColor) &&
            outlineColor.contentEquals(o.outlineColor) &&
            helix == o.helix && helixRadius == o.helixRadius && helixTurns == o.helixTurns &&
            helixPitch == o.helixPitch && helixPhase == o.helixPhase &&
            tubular == o.tubular && tubeRadius == o.tubeRadius &&
            glowColor.contentEquals(o.glowColor) && glowEdgeColor.contentEquals(o.glowEdgeColor) &&
            glowSize == o.glowSize && glowStrength == o.glowStrength &&
            dropLength == o.dropLength && dropAngle == o.dropAngle

    companion object {
        const val FIELDS = 62
        const val STYLE_CARTOON = 1
        const val STYLE_GLOW = 2
        /** Material pronto que liga o Cartoon (scene3d::kText3DPresetCartoon). */
        const val PRESET_CARTOON = 14

        fun of(content: String, f: FloatArray, fontPath: String = ""): Text3DInfo = Text3DInfo(
            content = content,
            depth = f[0],
            alignment = f[1].toInt(),
            color = floatArrayOf(f[2], f[3], f[4], 1f),
            bevel = f[5] >= 0.5f,
            bevelWidth = f[6],
            bevelDepth = f[7],
            bevelSegments = f[8].toInt(),
            bevelRoundness = f[9],
            metallic = f[10], roughness = f[11], specular = f[12], occlusion = f[13],
            emissive = floatArrayOf(f[14], f[15], f[16]),
            emissiveStrength = f[17],
            regionMaterials = f[18] >= 0.5f,
            sideColor = floatArrayOf(f[19], f[20], f[21], 1f),
            sideMetallic = f[22], sideRoughness = f[23],
            bevelColor = floatArrayOf(f[24], f[25], f[26], 1f),
            bevelMetallic = f[27], bevelRoughness = f[28],
            fontPath = fontPath, animation = f[29].toInt(), animationDuration = f[30],
            animationStagger = f[31], animationAmount = f[32],
            surfaceFinish = f[33].toInt(), separateGlyphs = f[34] >= .5f,
            style = if (f.size <= 44) 0 else if (f[35] >= 1.5f) STYLE_GLOW else if (f[35] >= .5f) STYLE_CARTOON else 0,
            toonSideAuto = f.size <= 44 || f[36] >= .5f,
            toonSideColor = if (f.size > 44) floatArrayOf(f[37], f[38], f[39], 1f) else floatArrayOf(0.62f, 0.2f, 0.3f, 1f),
            toonHighlight = if (f.size > 44) f[40] else 0.45f,
            outlineColor = if (f.size > 44) floatArrayOf(f[41], f[42], f[43], 1f) else floatArrayOf(0.106f, 0.098f, 0.176f, 1f),
            outlineWidth = if (f.size > 44) f[44] else 8f,
            helix = f.getOrElse(45) { 0f } >= .5f,
            helixRadius = f.getOrElse(46) { 2.25f },
            helixTurns = f.getOrElse(47) { 1.5f },
            helixPitch = f.getOrElse(48) { 1.1f },
            helixPhase = f.getOrElse(49) { 0f },
            tubular = f.getOrElse(50) { 0f } >= .5f,
            tubeRadius = f.getOrElse(51) { .045f },
            glowColor = if (f.size > 61) floatArrayOf(f[52], f[53], f[54], 1f) else floatArrayOf(.24f, .44f, .95f, 1f),
            glowEdgeColor = if (f.size > 61) floatArrayOf(f[55], f[56], f[57], 1f) else floatArrayOf(.40f, .78f, .88f, 1f),
            glowSize = f.getOrElse(58) { .75f },
            glowStrength = f.getOrElse(59) { .75f },
            dropLength = f.getOrElse(60) { 0f },
            dropAngle = f.getOrElse(61) { 45f },
        )
    }
}

/** Presets de material do texto 3D - o MESMO PBR, so parametros. */
/** Índices da receita da Imagem 3D (scene3d::image3d_to_fields, a mesma ordem no iOS). */
object Image3DField {
    const val DEPTH = 0
    const val THRESHOLD = 1
    const val BEVEL = 2
    const val BEVEL_WIDTH = 3
    const val BEVEL_DEPTH = 4
    const val BEVEL_ROUNDNESS = 5
    const val BEVEL_SEGMENTS = 6
    const val FRONT_METALLIC = 7
    const val FRONT_ROUGHNESS = 8
    const val SIDE = 9      // cada região: r, g, b, metal, rugosidade
    const val BEVEL_REGION = 14
    const val BACK = 19
    const val COUNT = 24
}

enum class Text3DPreset(val labelRes: Int) {
    Chrome(R.string.pn_t3d_preset_chrome),
    Gold(R.string.pn_t3d_preset_gold),
    Brushed(R.string.pn_t3d_preset_brushed),
    Glossy(R.string.pn_t3d_preset_glossy),
    Matte(R.string.pn_t3d_preset_matte),
    Neon(R.string.pn_t3d_preset_neon),
    CinematicMetal(R.string.pn_t3d_preset_cinematic),
    // 0.4.0: estilos de tipografia 3D (mesma ordem do motor, 7..13).
    Puffy(R.string.pn_t3d_preset_puffy),
    Retro80(R.string.pn_t3d_preset_retro80),
    NeonEdge(R.string.pn_t3d_preset_neon_edge),
    Block(R.string.pn_t3d_preset_block),
    Ice(R.string.pn_t3d_preset_ice),
    Stone(R.string.pn_t3d_preset_stone),
    RoseGold(R.string.pn_t3d_preset_rose_gold),
    // 0.5.4: cel chapado + contorno (scene3d::kText3DPresetCartoon = 14).
    Cartoon(R.string.pn_t3d_preset_cartoon),
    InkPoster(R.string.pn_t3d_preset_ink_poster),
    // 2.0.0: frente acesa, lateral escura e halo (scene3d::kText3DPresetGlow = 16 e 17).
    Glow(R.string.pn_t3d_preset_glow),
    GlowBlock(R.string.pn_t3d_preset_glow_block);

    /** Estilos que só existem no texto 3D (o motor recusa na Imagem 3D). */
    val textOnly: Boolean get() = ordinal >= 14

    companion object {
        /** A ordem na fileira: os estilos novos primeiro. */
        fun shown(text: Boolean): List<Text3DPreset> =
            (if (text) listOf(Glow, GlowBlock) else emptyList()) + CinematicMetal +
                entries.filter { it != CinematicMetal && it != Glow && it != GlowBlock && (text || !it.textOnly) }
    }

}

/** Interface de Composição (camadas): a principal e o padrão de todo projeto novo. */
const val UI_MODE_COMPOSITION = 0
/** Interface de Edição (1.1.5): as camadas em faixas, cabeçote no meio e ferramentas embaixo. O 1 era a Edição antiga. */
const val UI_MODE_EDIT = 2
/** AUREACUT: trilha principal magnética, faixas por tipo e ferramentas na barra de baixo. */
const val UI_MODE_CUT = 3
private const val CUT_LAYER_SECONDS = 3f
