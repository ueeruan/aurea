package com.aurea.aurea.engine

import java.nio.ByteBuffer
import java.nio.ByteOrder

/**
 * O CONTRATO DE MEMÓRIA entre o motor e esta camada.
 *
 * Espelho exato de `engine/include/aurea/bridge/BridgePods.hpp`. Cada constante
 * aqui tem um `static_assert` do lado C++ amarrando o offset — mudar um campo lá
 * sem mudar aqui QUEBRA A COMPILAÇÃO DO MOTOR, em vez de corromper dados em
 * produção.
 *
 * POR QUE BUFFERS DIRETOS E NÃO OBJETOS:
 *
 * A alternativa "natural" seria uma data class por camada, criada pelo JNI. Isso
 * custa, por elemento, uma busca de campo por nome (`GetFieldID`), uma chamada
 * para ler cada campo e uma alocação no heap gerenciado. Com 200 camadas a
 * 60 Hz são 200 alocações e alguns milhares de buscas por frame — e o coletor
 * de lixo cobra a conta no meio do playback, que é exatamente quando não pode
 * acontecer.
 *
 * Aqui o motor escreve structs POD num `ByteBuffer` DIRETO e o Kotlin lê por
 * offset. Zero alocação, zero busca por nome, uma travessia por frame.
 */
internal object PodLayout {

    // =========================================================================
    // Command — escritos pela UI, lidos pelo motor.
    // =========================================================================
    const val COMMAND_BYTES = 128
    const val CMD_OFF_TYPE = 0            // u16
    const val CMD_OFF_STRING_OFFSET = 4   // u32
    const val CMD_OFF_STRING_LENGTH = 8   // u32
    const val CMD_OFF_PAYLOAD = 16        // union, 64 bytes
    const val CMD_PAYLOAD_BYTES = 64
    const val CMD_OFF_CORRELATION = 80    // u64

    // =========================================================================
    // LayerRow — lido pela UI para desenhar a timeline.
    // =========================================================================
    const val LAYER_ROW_BYTES = 72
    const val LAYER_OFF_ID = 0            // u64
    const val LAYER_OFF_KIND = 8          // u32
    const val LAYER_OFF_Z_INDEX = 12      // u32
    const val LAYER_OFF_START = 16        // i32
    const val LAYER_OFF_END = 20          // i32
    const val LAYER_OFF_OPACITY = 24      // f32
    const val LAYER_OFF_FLAGS = 28        // u32
    const val LAYER_OFF_EFFECT_COUNT = 32 // u32
    const val LAYER_OFF_MASK_COUNT = 36   // u32
    const val LAYER_OFF_KEYFRAME_COUNT = 40 // u32
    const val LAYER_OFF_NAME_OFFSET = 44  // u32
    const val LAYER_OFF_NAME_LENGTH = 48  // u32
    const val LAYER_OFF_BLEND_MODE = 52   // u32
    const val LAYER_OFF_PARENT_INDEX = 56 // u32
    const val LAYER_OFF_OFFSET = 60       // i32 deslocamento do conteúdo
    /** u32 A LINHA da timeline (`Layer::trackId`): mesma linha = mesma fileira. */
    const val LAYER_OFF_TRACK_ID = 64
    /** u32 `reserved0`; nas linhas de dentro de um grupo (queryGroupLayers) o bit 0 = editável no lugar. */
    const val LAYER_OFF_RESERVED0 = 68
    const val LAYER_NAME_BUFFER_FULL = 1 shl 1

    /** Bits de `LayerRow::flags`, na ordem definida em BridgePods.hpp. */
    const val FLAG_VISIBLE = 1 shl 0
    const val FLAG_LOCKED = 1 shl 1
    const val FLAG_SOLO = 1 shl 2
    const val FLAG_ANIMATED = 1 shl 3
    const val FLAG_SELECTED = 1 shl 4
    const val FLAG_THREE_D = 1 shl 5
    const val FLAG_FORCE_2D = 1 shl 21
    const val FLAG_CUT_ADJUSTMENT = 1 shl 22
    const val FLAG_SOUND = 1 shl 23
    const val FLAG_MUTED = 1 shl 24
    const val FLAG_SOUND_SOLO = 1 shl 25
    const val FLAG_MOTION_BLUR = 1 shl 26
    const val FLAG_ADJUSTMENT = 1 shl 6
    const val FLAG_GUIDE = 1 shl 7
    const val FLAG_CAPTIONS = 1 shl 12
    /**
     * Linha magnética: os cortes desta camada andam como faixa de montagem de
     * vídeo — aparar e apagar puxam os vizinhos da MESMA linha.
     */
    const val FLAG_MAGNETIC = 1 shl 13
    /** Máscara de recorte: a camada só aparece onde a de baixo tem alfa. */
    const val FLAG_CLIP_TO_BELOW = 1 shl 14
    /** "Criar máscara de recorte" vale agora (camada visual com base visual abaixo). */
    const val FLAG_CLIP_CANDIDATE = 1 shl 15
    /** Tímida (o Shy do AE): some da timeline com "Ocultar camadas tímidas". */
    const val FLAG_SHY = 1 shl 16
    /** Preservar transparência (o T do AE): pinta só onde a pilha abaixo tem alfa. */
    const val FLAG_PRESERVE_TRANSPARENCY = 1 shl 17
    /** Qualidade (o Quality do AE) nos bits 18..19: 0 Melhor, 1 Rascunho, 2 Arame (`kLayerRowQualityShift`). */
    const val QUALITY_SHIFT = 18
    const val QUALITY_MASK = 0x3
    /** Amostragem bicúbica (`kLayerRowFlagBicubic`). */
    const val FLAG_BICUBIC = 1 shl 20
    /** Etiqueta de cor (0 = nenhuma) nos bits 8..11 (`kLayerRowLabelShift`). */
    const val LABEL_SHIFT = 8
    const val LABEL_MASK = 0xF

    // =========================================================================
    // KeyframeRow
    // =========================================================================
    const val KEYFRAME_ROW_BYTES = 28
    const val KF_OFF_PROPERTY = 0         // u32
    const val KF_OFF_EFFECT_INDEX = 4     // u32
    const val KF_OFF_TIME = 8             // i32
    const val KF_OFF_VALUE = 12           // f32
    const val KF_OFF_INTERPOLATION = 16   // u32
    const val KF_OFF_PARAM_INDEX = 20     // u32 (param*4 + componente, efeito)
    const val KF_OFF_TIMELINE_FLAGS = 24  // bit 0: outside the current clip

    // =========================================================================
    // EngineStatusPOD — 256 bytes, quatro linhas de cache.
    // =========================================================================
    const val STATUS_BYTES = 256
    const val ST_OFF_STATE = 0            // i32
    const val ST_OFF_LAST_ERROR = 4       // i32
    const val ST_OFF_ERROR_DETAIL = 8     // char[96]
    const val ST_OFF_MODEL_REVISION = 104 // u32
    const val ST_OFF_PREVIEW_BUFFER = 108 // u32: active/limited flags + ready/target frames
    const val ST_OFF_COMP_FPS = 112       // f32
    const val ST_OFF_COMP_WIDTH = 116     // u32
    const val ST_OFF_COMP_HEIGHT = 120    // u32
    const val ST_OFF_THUMB_GENERATION = 124 // u32
    const val ST_OFF_CURRENT_FPS = 128    // f32
    const val ST_OFF_AVERAGE_FRAME_MS = 132
    const val ST_OFF_GPU_MS = 136
    const val ST_OFF_CPU_MS = 140
    const val ST_OFF_DECODE_MS = 144
    const val ST_OFF_CACHE_HIT_RATE = 148
    const val ST_OFF_MEMORY_PRESSURE = 152
    const val ST_OFF_PREVIEW_WIDTH = 156  // u32
    const val ST_OFF_PREVIEW_HEIGHT = 160
    const val ST_OFF_PREVIEW_NUMERATOR = 164
    const val ST_OFF_PREVIEW_DENOMINATOR = 168
    const val ST_OFF_PREVIEW_AUTO = 172
    const val ST_OFF_PLAYHEAD = 176       // i64
    const val ST_OFF_DURATION = 184       // i64
    const val ST_OFF_PLAYING = 192        // u32
    const val ST_OFF_LAYER_COUNT = 196
    const val ST_OFF_SELECTED_COUNT = 200
    const val ST_OFF_CAN_UNDO = 204
    const val ST_OFF_CAN_REDO = 208
    const val ST_OFF_UNDO_DEPTH = 212
    const val ST_OFF_ASSET_COUNT = 216
    const val ST_OFF_DIRTY = 220
    const val ST_OFF_RECOVERY = 224
    const val ST_OFF_DROPPED_FRAMES = 228
    const val ST_OFF_PASSES_EXECUTED = 232
    const val ST_OFF_PASSES_CULLED = 236
    const val ST_OFF_GPU_MEMORY = 240     // u64
    const val ST_OFF_CPU_MEMORY = 248     // u64

    // =========================================================================
    // ExportProgressPOD
    // =========================================================================
    const val EXPORT_PROGRESS_BYTES = 128
    const val EPD_OFF_RUNNING = 0         // u32
    const val EPD_OFF_FINISHED = 4        // u32
    const val EPD_OFF_RESULT = 8          // i32
    const val EPD_OFF_TOTAL = 12
    const val EPD_OFF_DONE = 16
    const val EPD_OFF_FPS = 20            // f32
    const val EPD_OFF_ETA = 24
    const val EPD_OFF_FLAGS = 28          // u32: Engine::ExportFlag
    const val EPD_OFF_MESSAGE = 32        // char[96]

    // =========================================================================
    // TelemetryPOD
    // =========================================================================
    const val TELEMETRY_BYTES = 128
    const val TEL_OFF_FRAME_MS = 0
    const val TEL_OFF_GPU_MS = 4
    const val TEL_OFF_CPU_MS = 8
    const val TEL_OFF_DECODE_MS = 12
    const val TEL_OFF_FRAME_CACHE_HIT = 16
    const val TEL_OFF_PIPELINE_HIT = 20
    const val TEL_OFF_WORKER_COUNT = 24
    const val TEL_OFF_PASSES_EXECUTED = 28
    const val TEL_OFF_PASSES_CULLED = 32
    const val TEL_OFF_DRAW_CALLS = 36
    const val TEL_OFF_TRIANGLES = 40
    const val TEL_OFF_PARTICLES = 44
    const val TEL_OFF_SHADER_COUNT = 48
    const val TEL_OFF_PIPELINE_COUNT = 52
    const val TEL_OFF_SHADER_FAILURES = 56
    const val TEL_OFF_ACTIVE_EFFECTS = 60
    const val TEL_OFF_ACTIVE_LAYERS = 64
    const val TEL_OFF_ADAPTIVE_CHANGES = 68
    const val TEL_OFF_PHYSICAL_RESOURCES = 72
    const val TEL_OFF_LOGICAL_RESOURCES = 76
    const val TEL_OFF_THERMAL = 80        // f32
    const val TEL_OFF_THROTTLING = 84
    const val TEL_OFF_GPU_MEMORY = 88     // u64
    const val TEL_OFF_CPU_MEMORY = 96     // u64
    const val TEL_OFF_UNDO_BLOB = 104     // u64
    const val TEL_OFF_COMMANDS_DROPPED = 112 // u64
    const val TEL_OFF_FRAMES_IN_FLIGHT = 120
}

/**
 * Uma linha da lista de camadas.
 *
 * O nome NÃO é copiado na leitura: ele é resolvido do blob quando alguém pede.
 * Copiar a string de 200 camadas a 60 Hz seriam 200 alocações por frame — que é
 * justamente o que este desenho existe para evitar.
 */
class LayerRow internal constructor(
    val id: Long,
    val kind: Int,
    val zIndex: Int,
    val startFrame: Int,
    val endFrame: Int,
    val opacity: Float,
    val flags: Int,
    val effectCount: Int,
    val maskCount: Int,
    val keyframeCount: Int,
    val blendMode: Int,
    val parentIndex: Int,
    /** Deslocamento do conteúdo: keyframe local `t` fica na timeline em `t + startFrame - offsetFrames`. */
    val offsetFrames: Int,
    /**
     * A LINHA da timeline (`Layer::trackId`). Trechos com o mesmo número dividem
     * a mesma fileira, lado a lado no tempo (o split dá o mesmo aos dois
     * pedaços). 0 = projeto antigo sem linha: a camada é a linha dela.
     */
    val trackId: Int,
    private val nameOffset: Int,
    private val nameLength: Int,
    private val nameBlob: ByteBuffer,
) {
    val visible: Boolean get() = (flags and PodLayout.FLAG_VISIBLE) != 0
    val locked: Boolean get() = (flags and PodLayout.FLAG_LOCKED) != 0
    val solo: Boolean get() = (flags and PodLayout.FLAG_SOLO) != 0
    val animated: Boolean get() = (flags and PodLayout.FLAG_ANIMATED) != 0
    val selected: Boolean get() = (flags and PodLayout.FLAG_SELECTED) != 0
    val isThreeD: Boolean get() = (flags and PodLayout.FLAG_THREE_D) != 0
    val motionBlur: Boolean get() = (flags and PodLayout.FLAG_MOTION_BLUR) != 0
    val adjustment: Boolean get() = (flags and PodLayout.FLAG_ADJUSTMENT) != 0
    val cutAdjustment: Boolean get() = (flags and PodLayout.FLAG_CUT_ADJUSTMENT) != 0
    /** Tem som na timeline; o vídeo que já teve o som separado não conta. */
    val hasSound: Boolean get() = (flags and PodLayout.FLAG_SOUND) != 0
    val muted: Boolean get() = (flags and PodLayout.FLAG_MUTED) != 0
    val soundSolo: Boolean get() = (flags and PodLayout.FLAG_SOUND_SOLO) != 0
    val guide: Boolean get() = (flags and PodLayout.FLAG_GUIDE) != 0
    val magnetic: Boolean get() = (flags and PodLayout.FLAG_MAGNETIC) != 0
    /** Recortada pela camada abaixo (máscara de recorte). */
    val clipToBelow: Boolean get() = (flags and PodLayout.FLAG_CLIP_TO_BELOW) != 0
    /** Pode ganhar "Criar máscara de recorte" agora. */
    val clipCandidate: Boolean get() = (flags and PodLayout.FLAG_CLIP_CANDIDATE) != 0
    /** Tímida: a timeline a esconde com "Ocultar camadas tímidas" ligado. */
    val shy: Boolean get() = (flags and PodLayout.FLAG_SHY) != 0
    /** Preservar transparência (source-atop sobre a pilha abaixo). */
    val preserveTransparency: Boolean get() = (flags and PodLayout.FLAG_PRESERVE_TRANSPARENCY) != 0
    /** Qualidade da camada (só a prévia): 0 Melhor, 1 Rascunho, 2 Arame. */
    val quality: Int get() = (flags ushr PodLayout.QUALITY_SHIFT) and PodLayout.QUALITY_MASK
    /** Amostragem bicúbica (vale em Melhor). */
    val bicubic: Boolean get() = (flags and PodLayout.FLAG_BICUBIC) != 0
    /** Etiqueta de cor: 0 = nenhuma, 1..12 = `ShellColors.LabelPalette[label - 1]`. */
    val label: Int get() = (flags ushr PodLayout.LABEL_SHIFT) and PodLayout.LABEL_MASK

    val durationFrames: Int get() = endFrame - startFrame
    val hasParent: Boolean get() = parentIndex != INVALID_INDEX

    /** A decodificação fica com o snapshot imutável usado pela timeline. */
    val name: String by lazy(LazyThreadSafetyMode.NONE) {
        if (nameLength <= 0) "" else {
            val bytes = ByteArray(nameLength)
            val dup = nameBlob.duplicate()
            dup.position(nameOffset)
            dup.get(bytes, 0, nameLength)
            String(bytes, Charsets.UTF_8)
        }
    }

    /** Mesmos campos e mesmo nome, sem alocar. */
    fun sameAs(o: LayerRow): Boolean {
        if (id != o.id || kind != o.kind || zIndex != o.zIndex || startFrame != o.startFrame || endFrame != o.endFrame
            || opacity != o.opacity || flags != o.flags || effectCount != o.effectCount || maskCount != o.maskCount
            || keyframeCount != o.keyframeCount || blendMode != o.blendMode || parentIndex != o.parentIndex
            || offsetFrames != o.offsetFrames || trackId != o.trackId || nameLength != o.nameLength) return false
        for (i in 0 until nameLength) if (nameBlob.get(nameOffset + i) != o.nameBlob.get(o.nameOffset + i)) return false
        return true
    }

    /** O nome é `utf8` (os bytes)? Sem alocar — a timeline compara a cada revisão. */
    fun nameEquals(utf8: ByteArray): Boolean {
        if (utf8.size != (if (nameLength > 0) nameLength else 0)) return false
        for (i in utf8.indices) if (nameBlob.get(nameOffset + i) != utf8[i]) return false
        return true
    }

    companion object {
        const val INVALID_INDEX = -1

        /**
         * A lista lida de novo é igual à que está na tela? Uma lista nova a cada revisão
         * (efeito, keyframe, seleção) recompunha a timeline e os painéis sem mudar nada.
         */
        fun sameRows(a: List<LayerRow>, b: List<LayerRow>): Boolean {
            if (a.size != b.size) return false
            for (i in a.indices) if (!a[i].sameAs(b[i])) return false
            return true
        }

        internal fun read(buffer: ByteBuffer, index: Int, nameBlob: ByteBuffer): LayerRow {
            val b = index * PodLayout.LAYER_ROW_BYTES
            return LayerRow(
                id = buffer.getLong(b + PodLayout.LAYER_OFF_ID),
                kind = buffer.getInt(b + PodLayout.LAYER_OFF_KIND),
                zIndex = buffer.getInt(b + PodLayout.LAYER_OFF_Z_INDEX),
                startFrame = buffer.getInt(b + PodLayout.LAYER_OFF_START),
                endFrame = buffer.getInt(b + PodLayout.LAYER_OFF_END),
                opacity = buffer.getFloat(b + PodLayout.LAYER_OFF_OPACITY),
                flags = buffer.getInt(b + PodLayout.LAYER_OFF_FLAGS),
                effectCount = buffer.getInt(b + PodLayout.LAYER_OFF_EFFECT_COUNT),
                maskCount = buffer.getInt(b + PodLayout.LAYER_OFF_MASK_COUNT),
                keyframeCount = buffer.getInt(b + PodLayout.LAYER_OFF_KEYFRAME_COUNT),
                blendMode = buffer.getInt(b + PodLayout.LAYER_OFF_BLEND_MODE),
                parentIndex = buffer.getInt(b + PodLayout.LAYER_OFF_PARENT_INDEX),
                offsetFrames = buffer.getInt(b + PodLayout.LAYER_OFF_OFFSET),
                trackId = buffer.getInt(b + PodLayout.LAYER_OFF_TRACK_ID),
                nameOffset = buffer.getInt(b + PodLayout.LAYER_OFF_NAME_OFFSET),
                nameLength = buffer.getInt(b + PodLayout.LAYER_OFF_NAME_LENGTH),
                nameBlob = nameBlob,
            )
        }
    }
}

/** Um keyframe, para a barra de keyframes da timeline. */
/**
 * Um keyframe. `time` é o tempo LOCAL da camada: na timeline fica em
 * `time + start - offset` (ver [LayerDetail]).
 */
data class KeyframeRow(
    val property: Int,
    val effectIndex: Int,
    val time: Int,
    val value: Float,
    val interpolation: Int,
    val paramIndex: Int,
    val timelineVisible: Boolean = true,
) {
    companion object {
        internal fun read(buffer: ByteBuffer, index: Int): KeyframeRow {
            val b = index * PodLayout.KEYFRAME_ROW_BYTES
            return KeyframeRow(
                property = buffer.getInt(b + PodLayout.KF_OFF_PROPERTY),
                effectIndex = buffer.getInt(b + PodLayout.KF_OFF_EFFECT_INDEX),
                time = buffer.getInt(b + PodLayout.KF_OFF_TIME),
                value = buffer.getFloat(b + PodLayout.KF_OFF_VALUE),
                interpolation = buffer.getInt(b + PodLayout.KF_OFF_INTERPOLATION),
                paramIndex = buffer.getInt(b + PodLayout.KF_OFF_PARAM_INDEX),
                timelineVisible = buffer.getInt(b + PodLayout.KF_OFF_TIMELINE_FLAGS) and 1 == 0,
            )
        }
    }
}

/**
 * Estado do motor. REUSADO entre frames — `readStatus` sobrescreve os campos.
 *
 * Não é imutável de propósito: alocar um objeto por frame a 60 Hz dá 3600
 * objetos por minuto no heap gerenciado, e o coletor cobraria essa conta durante
 * o playback. A UI lê os campos e os copia para o estado do Compose, que é onde
 * a imutabilidade importa.
 */
class EngineStatus {
    var state: Int = 0
    var lastError: Int = 0
    var errorDetail: String = ""
    var currentFps: Float = 0f
    var averageFrameMs: Float = 0f
    var gpuMs: Float = 0f
    var cpuMs: Float = 0f
    var decodeMs: Float = 0f
    var cacheHitRate: Float = 0f
    var memoryPressure: Float = 0f
    var previewWidth: Int = 0
    var previewHeight: Int = 0
    var previewNumerator: Int = 1
    var previewDenominator: Int = 1
    var previewAuto: Boolean = true
    var playhead: Long = 0
    var duration: Long = 0
    var playing: Boolean = false
    var compFps: Float = 0f
    var compWidth: Int = 0
    var compHeight: Int = 0
    var modelRevision: Int = 0
    var previewBufferStatus: Int = 0
    var thumbnailGeneration: Int = 0
    var layerCount: Int = 0
    var selectedCount: Int = 0
    var canUndo: Boolean = false
    var canRedo: Boolean = false
    var undoDepth: Int = 0
    var assetCount: Int = 0
    var dirty: Boolean = false
    var recoveryAvailable: Boolean = false
    var droppedFrames: Int = 0
    var passesExecuted: Int = 0
    var passesCulled: Int = 0
    var gpuMemoryBytes: Long = 0
    var cpuMemoryBytes: Long = 0

    internal fun readFrom(buffer: ByteBuffer) {
        state = buffer.getInt(PodLayout.ST_OFF_STATE)
        lastError = buffer.getInt(PodLayout.ST_OFF_LAST_ERROR)
        currentFps = buffer.getFloat(PodLayout.ST_OFF_CURRENT_FPS)
        averageFrameMs = buffer.getFloat(PodLayout.ST_OFF_AVERAGE_FRAME_MS)
        gpuMs = buffer.getFloat(PodLayout.ST_OFF_GPU_MS)
        cpuMs = buffer.getFloat(PodLayout.ST_OFF_CPU_MS)
        decodeMs = buffer.getFloat(PodLayout.ST_OFF_DECODE_MS)
        cacheHitRate = buffer.getFloat(PodLayout.ST_OFF_CACHE_HIT_RATE)
        memoryPressure = buffer.getFloat(PodLayout.ST_OFF_MEMORY_PRESSURE)
        previewWidth = buffer.getInt(PodLayout.ST_OFF_PREVIEW_WIDTH)
        previewHeight = buffer.getInt(PodLayout.ST_OFF_PREVIEW_HEIGHT)
        previewNumerator = buffer.getInt(PodLayout.ST_OFF_PREVIEW_NUMERATOR)
        previewDenominator = buffer.getInt(PodLayout.ST_OFF_PREVIEW_DENOMINATOR)
        previewAuto = buffer.getInt(PodLayout.ST_OFF_PREVIEW_AUTO) != 0
        playhead = buffer.getLong(PodLayout.ST_OFF_PLAYHEAD)
        duration = buffer.getLong(PodLayout.ST_OFF_DURATION)
        playing = buffer.getInt(PodLayout.ST_OFF_PLAYING) != 0
        compFps = buffer.getFloat(PodLayout.ST_OFF_COMP_FPS)
        compWidth = buffer.getInt(PodLayout.ST_OFF_COMP_WIDTH)
        compHeight = buffer.getInt(PodLayout.ST_OFF_COMP_HEIGHT)
        modelRevision = buffer.getInt(PodLayout.ST_OFF_MODEL_REVISION)
        previewBufferStatus = buffer.getInt(PodLayout.ST_OFF_PREVIEW_BUFFER)
        thumbnailGeneration = buffer.getInt(PodLayout.ST_OFF_THUMB_GENERATION)
        layerCount = buffer.getInt(PodLayout.ST_OFF_LAYER_COUNT)
        selectedCount = buffer.getInt(PodLayout.ST_OFF_SELECTED_COUNT)
        canUndo = buffer.getInt(PodLayout.ST_OFF_CAN_UNDO) != 0
        canRedo = buffer.getInt(PodLayout.ST_OFF_CAN_REDO) != 0
        undoDepth = buffer.getInt(PodLayout.ST_OFF_UNDO_DEPTH)
        assetCount = buffer.getInt(PodLayout.ST_OFF_ASSET_COUNT)
        dirty = buffer.getInt(PodLayout.ST_OFF_DIRTY) != 0
        recoveryAvailable = buffer.getInt(PodLayout.ST_OFF_RECOVERY) != 0
        droppedFrames = buffer.getInt(PodLayout.ST_OFF_DROPPED_FRAMES)
        passesExecuted = buffer.getInt(PodLayout.ST_OFF_PASSES_EXECUTED)
        passesCulled = buffer.getInt(PodLayout.ST_OFF_PASSES_CULLED)
        gpuMemoryBytes = buffer.getLong(PodLayout.ST_OFF_GPU_MEMORY)
        cpuMemoryBytes = buffer.getLong(PodLayout.ST_OFF_CPU_MEMORY)
    }
}

/** Telemetria do painel de debug. Só é lida quando o painel está aberto. */
class EngineTelemetry {
    var frameMs: Float = 0f
    var gpuMs: Float = 0f
    var cpuMs: Float = 0f
    var decodeMs: Float = 0f
    var frameCacheHit: Float = 0f
    var pipelineHit: Float = 0f
    var workerCount: Int = 0
    var passesExecuted: Int = 0
    var passesCulled: Int = 0
    var drawCalls: Int = 0
    var triangles: Int = 0
    var particles: Int = 0
    var shaderCount: Int = 0
    var pipelineCount: Int = 0
    var shaderFailures: Int = 0
    var activeEffects: Int = 0
    var activeLayers: Int = 0
    var adaptiveChanges: Int = 0
    var physicalResources: Int = 0
    var logicalResources: Int = 0
    var thermal: Float = 0f
    var throttling: Boolean = false
    var gpuMemoryBytes: Long = 0
    var cpuMemoryBytes: Long = 0
    var undoBlobBytes: Long = 0
    var commandsDropped: Long = 0
    var framesInFlight: Int = 0

    internal fun readFrom(buffer: ByteBuffer) {
        frameMs = buffer.getFloat(PodLayout.TEL_OFF_FRAME_MS)
        gpuMs = buffer.getFloat(PodLayout.TEL_OFF_GPU_MS)
        cpuMs = buffer.getFloat(PodLayout.TEL_OFF_CPU_MS)
        decodeMs = buffer.getFloat(PodLayout.TEL_OFF_DECODE_MS)
        frameCacheHit = buffer.getFloat(PodLayout.TEL_OFF_FRAME_CACHE_HIT)
        pipelineHit = buffer.getFloat(PodLayout.TEL_OFF_PIPELINE_HIT)
        workerCount = buffer.getInt(PodLayout.TEL_OFF_WORKER_COUNT)
        passesExecuted = buffer.getInt(PodLayout.TEL_OFF_PASSES_EXECUTED)
        passesCulled = buffer.getInt(PodLayout.TEL_OFF_PASSES_CULLED)
        drawCalls = buffer.getInt(PodLayout.TEL_OFF_DRAW_CALLS)
        triangles = buffer.getInt(PodLayout.TEL_OFF_TRIANGLES)
        particles = buffer.getInt(PodLayout.TEL_OFF_PARTICLES)
        shaderCount = buffer.getInt(PodLayout.TEL_OFF_SHADER_COUNT)
        pipelineCount = buffer.getInt(PodLayout.TEL_OFF_PIPELINE_COUNT)
        shaderFailures = buffer.getInt(PodLayout.TEL_OFF_SHADER_FAILURES)
        activeEffects = buffer.getInt(PodLayout.TEL_OFF_ACTIVE_EFFECTS)
        activeLayers = buffer.getInt(PodLayout.TEL_OFF_ACTIVE_LAYERS)
        adaptiveChanges = buffer.getInt(PodLayout.TEL_OFF_ADAPTIVE_CHANGES)
        physicalResources = buffer.getInt(PodLayout.TEL_OFF_PHYSICAL_RESOURCES)
        logicalResources = buffer.getInt(PodLayout.TEL_OFF_LOGICAL_RESOURCES)
        thermal = buffer.getFloat(PodLayout.TEL_OFF_THERMAL)
        throttling = buffer.getInt(PodLayout.TEL_OFF_THROTTLING) != 0
        gpuMemoryBytes = buffer.getLong(PodLayout.TEL_OFF_GPU_MEMORY)
        cpuMemoryBytes = buffer.getLong(PodLayout.TEL_OFF_CPU_MEMORY)
        undoBlobBytes = buffer.getLong(PodLayout.TEL_OFF_UNDO_BLOB)
        commandsDropped = buffer.getLong(PodLayout.TEL_OFF_COMMANDS_DROPPED)
        framesInFlight = buffer.getInt(PodLayout.TEL_OFF_FRAMES_IN_FLIGHT)
    }
}

/** Progresso de exportação. */
class ExportProgress {
    var running: Boolean = false
    var finished: Boolean = false
    var result: Int = 0
    var framesTotal: Int = 0
    var framesDone: Int = 0
    var fps: Float = 0f
    var etaSeconds: Int = 0
    var message: String = ""
    /** Bits de Engine::ExportFlag: encoder de hardware/software, calor (0..23). */
    var flags: Int = 0
    /**
     * Motivo da falha (aurea::ExportFailure, export/ExportRules.hpp), nos bits
     * 24..31 de `flags`. A tela traduz o código; `message` é diagnóstico do
     * motor (em português) e não vai para o usuário.
     */
    val failure: Int get() = (flags ushr FAILURE_SHIFT) and 0xFF

    val hardwareEncoder: Boolean get() = flags and FLAG_HARDWARE_ENCODER != 0
    val softwareEncoder: Boolean get() = flags and FLAG_SOFTWARE_ENCODER != 0
    val thermalReduced: Boolean get() = flags and FLAG_THERMAL_REDUCED != 0
    /** Algum quadro saiu com o vídeo decodificado mais próximo (o exato não veio). */
    val frameFallback: Boolean get() = flags and FLAG_FRAME_FALLBACK != 0
    /** 0.3.2: motion blur com menos amostras que o pedido em algum quadro. */
    val blurReduced: Boolean get() = flags and FLAG_BLUR_REDUCED != 0
    /** 0.3.2: a resolução pedida passou do aparelho; saiu no teto dele. */
    val resolutionCapped: Boolean get() = flags and FLAG_RESOLUTION_CAPPED != 0
    /** 0.3.2: a imagem HDR do ambiente não coube; ambiente neutro. */
    val environmentFallback: Boolean get() = flags and FLAG_ENVIRONMENT_FALLBACK != 0
    /** 0.3.2: o modelo Original não coube; saiu o da prévia. */
    val modelFallback: Boolean get() = flags and FLAG_MODEL_FALLBACK != 0
    /** 0.5.2: algum quadro saiu sem um elemento que não pôde ser desenhado (como a prévia mostra). */
    val elementsOmitted: Boolean get() = flags and FLAG_ELEMENTS_OMITTED != 0
    /** 1.1.6: o áudio de uma mídia que não pôde ser lido saiu mudo (como a prévia toca). */
    val audioOmitted: Boolean get() = flags and FLAG_AUDIO_OMITTED != 0
    /** Este export roda no modo de segurança (refeito depois de o encoder travar). */
    val safeMode: Boolean get() = flags and FLAG_SAFE_MODE != 0
    /**
     * 0.3.2 (Engine::kExportResumed): este export continuou um interrompido do
     * último GOP íntegro do checkpoint; `framesDone` começa nesse quadro.
     */
    val resumed: Boolean get() = flags and FLAG_RESUMED != 0
    /**
     * 0.3.2 (Engine::kExportResumable): terminou sem arquivo, mas a MESMA
     * tentativa (mesmas opções e o mesmo degrau da escada) continua do
     * checkpoint em vez de descer a escada. O motor limita quantas vezes; nunca
     * depois de o usuário cancelar.
     */
    val resumable: Boolean get() = flags and FLAG_RESUMABLE != 0
    /**
     * Falhou pelo encoder: o modo de segurança em que o MOTOR manda refazer
     * (bits 16..17, kExportRetryShift em export/ExportWatchdog.hpp). 0 = não refazer.
     */
    val retrySafeMode: Int get() = (flags ushr RETRY_SHIFT) and 0x3
    /** O conselho inclui a decodificação compatível (o decoder da mídia travou; bit 18). */
    val retrySoftwareDecode: Boolean get() = flags and RETRY_SOFTWARE_DECODE != 0
    /** Esta sessão decodifica a mídia pelo decoder de software (modo compatível). */
    val softwareDecode: Boolean get() = flags and FLAG_SOFTWARE_DECODE != 0
    /** Publicado com avisos da verificação tolerante (detalhe no diagnóstico do motor). */
    val verifyWarnings: Boolean get() = flags and FLAG_VERIFY_WARNINGS != 0

    internal fun readFrom(buffer: ByteBuffer) {
        running = buffer.getInt(PodLayout.EPD_OFF_RUNNING) != 0
        finished = buffer.getInt(PodLayout.EPD_OFF_FINISHED) != 0
        result = buffer.getInt(PodLayout.EPD_OFF_RESULT)
        framesTotal = buffer.getInt(PodLayout.EPD_OFF_TOTAL)
        framesDone = buffer.getInt(PodLayout.EPD_OFF_DONE)
        fps = buffer.getFloat(PodLayout.EPD_OFF_FPS)
        etaSeconds = buffer.getInt(PodLayout.EPD_OFF_ETA)
        flags = buffer.getInt(PodLayout.EPD_OFF_FLAGS)
        val bytes = ByteArray(95)
        val dup = buffer.duplicate()
        dup.position(PodLayout.EPD_OFF_MESSAGE)
        dup.get(bytes, 0, 95)
        message = String(bytes, Charsets.UTF_8).takeWhile { it.code != 0 }
    }

    companion object {
        // Engine::ExportFlag (Engine.hpp).
        const val FLAG_HARDWARE_ENCODER = 1 shl 0
        const val FLAG_SOFTWARE_ENCODER = 1 shl 1
        const val FLAG_THERMAL_REDUCED = 1 shl 2
        const val FLAG_FRAME_FALLBACK = 1 shl 3
        const val FLAG_SAFE_MODE = 1 shl 4
        const val FLAG_RESUMED = 1 shl 5
        const val FLAG_RESUMABLE = 1 shl 6
        const val FLAG_SOFTWARE_DECODE = 1 shl 7
        const val FLAG_VERIFY_WARNINGS = 1 shl 12
        /** 0.3.2 (Engine::ExportFlag): reduções que a tela avisa. */
        const val FLAG_BLUR_REDUCED = 1 shl 13
        const val FLAG_RESOLUTION_CAPPED = 1 shl 14
        const val FLAG_ENVIRONMENT_FALLBACK = 1 shl 15
        const val FLAG_MODEL_FALLBACK = 1 shl 18
        /** 0.5.2 (Engine::kExportElementsOmitted). */
        const val FLAG_ELEMENTS_OMITTED = 1 shl 19
        /** 1.1.6 (Engine::kExportAudioOmitted). */
        const val FLAG_AUDIO_OMITTED = 1 shl 21
        const val QUALITY_NOTICE_FLAGS = FLAG_BLUR_REDUCED or FLAG_RESOLUTION_CAPPED or
            FLAG_ENVIRONMENT_FALLBACK or FLAG_MODEL_FALLBACK or FLAG_ELEMENTS_OMITTED or FLAG_AUDIO_OMITTED
        // aurea::kExportRetryShift / kExportRetrySoftwareDecode (ExportWatchdog.hpp).
        const val RETRY_SHIFT = 16
        const val RETRY_SOFTWARE_DECODE = 1 shl 18
        // aurea::kExportFailureShift / ExportFailure (ExportRules.hpp).
        const val FAILURE_SHIFT = 24
        const val FAILURE_NONE = 0
        const val FAILURE_ENCODER = 1
        const val FAILURE_ENCODER_STALLED = 2
        const val FAILURE_RENDER = 3
        const val FAILURE_GPU_MEMORY = 4
        const val FAILURE_MEDIA = 5
        const val FAILURE_FILE = 6
        const val FAILURE_STORAGE = 7
        const val FAILURE_UNSUPPORTED = 8
        const val FAILURE_RENDER_HUNG = 9
        /** O codec do aparelho travou (watchdog/quarentena) — não é memória. */
        const val FAILURE_CODEC_HUNG = 9
    }
}

/** Cria um buffer direto, com a ordem de bytes nativa do aparelho. */
internal fun directBuffer(bytes: Int): ByteBuffer =
    ByteBuffer.allocateDirect(bytes).also { it.order(ByteOrder.nativeOrder()) }

// =============================================================================
// Efeitos
// =============================================================================

/** Lê `length` bytes UTF-8 do blob de texto das consultas. */
internal fun ByteBuffer.utf8(offset: Int, length: Int): String {
    if (length <= 0 || offset < 0 || offset + length > capacity()) return ""
    val bytes = ByteArray(length)
    val dup = duplicate()
    dup.position(offset)
    dup.get(bytes, 0, length)
    return String(bytes, Charsets.UTF_8)
}

/** Espelho de `bridge::EffectCatalogRow` (32 bytes). */
data class EffectCatalogEntry(
    val typeId: Int,
    val effectClass: Int,
    val paramCount: Int,
    val name: String,
    val category: String,
    val flags: Int = 0,
) {
    val isNew get() = flags and 1 != 0

    internal fun supportsLayer(kind: Int, textModel: Boolean?, shapeModel: Boolean?): Boolean {
        if (kind == 6 && flags and 8 == 0) return false
        val layerMask = flags ushr 8
        if (layerMask == 0) return true
        if (kind !in 1..31 || layerMask and (1 shl kind) == 0) return false
        if (kind != 10) return true
        return (flags and 2 == 0 || textModel != false) && (flags and 4 == 0 || shapeModel != false)
    }

    companion object {
        const val ROW_BYTES = 32

        internal fun read(rows: ByteBuffer, index: Int, blob: ByteBuffer): EffectCatalogEntry {
            val b = index * ROW_BYTES
            return EffectCatalogEntry(
                typeId = rows.getInt(b),
                effectClass = rows.getInt(b + 4),
                paramCount = rows.getInt(b + 8),
                name = blob.utf8(rows.getInt(b + 12), rows.getInt(b + 16)),
                category = blob.utf8(rows.getInt(b + 20), rows.getInt(b + 24)),
                flags = rows.getInt(b + 28),
            )
        }

        /**
         * 1.1.5: o catálogo INTEIRO. Antes a leitura parava em 1024 linhas e
         * 64 KiB de texto; os plugins entram depois dos embutidos no registro,
         * então os últimos instalados (e, ao reabrir, os últimos em ordem
         * alfabética) ficavam de fora: "instalado" sem aparecer na busca e
         * "Efeito indisponível" nos atalhos. Agora o motor diz o tamanho
         * ([size] = linhas, bytes) e o buffer sai desse tamanho, com folga para
         * um plugin que entre entre as duas chamadas.
         */
        internal fun readAll(size: () -> IntArray, query: (ByteBuffer, Int, ByteBuffer) -> Int): List<EffectCatalogEntry> {
            var extra = 16
            while (true) {
                val needed = size()
                val capacity = needed.getOrElse(0) { 0 }.coerceAtLeast(0) + extra
                val rows = directBuffer(capacity * ROW_BYTES)
                val blob = directBuffer(needed.getOrElse(1) { 0 }.coerceAtLeast(0) + extra * 256)
                val n = query(rows, capacity, blob)
                // Linha a mais que a folga: o catálogo cresceu no meio; relê (a folga dobra).
                if (n < capacity || extra >= 4096) return List(n.coerceIn(0, capacity)) { read(rows, it, blob) }
                extra *= 4
            }
        }
    }
}

/** Espelho de `bridge::LayerEffectRow` (32 bytes). */
data class LayerEffect(
    val effectId: Int,
    val typeId: Int,
    val enabled: Boolean,
    val paramCount: Int,
    val name: String,
    val known: Boolean,
    /** Omega aparência: 0 efeito comum; 2 borda, 3 sombra (decorações de Borda e sombra, fora da lista de Efeitos). */
    val role: Int = 0,
) {
    /** Decoração de Borda e sombra (não aparece na lista de Efeitos). */
    val isDecoration: Boolean get() = role != 0

    companion object {
        const val ROW_BYTES = 32
        // Omega aparência: `bridge::LayerEffectRow::role` (EffectInstance::role).
        const val ROLE_NONE = 0
        const val ROLE_STROKE = 1
        const val ROLE_BORDER = 2
        const val ROLE_SHADOW = 3

        internal fun read(rows: ByteBuffer, index: Int, blob: ByteBuffer): LayerEffect {
            val b = index * ROW_BYTES
            return LayerEffect(
                effectId = rows.getInt(b),
                typeId = rows.getInt(b + 4),
                enabled = rows.getInt(b + 8) != 0,
                paramCount = rows.getInt(b + 12),
                name = blob.utf8(rows.getInt(b + 16), rows.getInt(b + 20)),
                known = rows.getInt(b + 24) != 0,
                role = rows.getInt(b + 28),
            )
        }
    }
}

/** `aurea::ParamType` e `aurea::ParamFlags`. */
object ParamType {
    const val FLOAT = 0
    const val INT = 1
    const val BOOL = 2
    const val COLOR = 3
    const val POINT2D = 4
    const val POINT3D = 5
    const val ANGLE = 6
    const val ENUM = 7
    const val CURVE = 8
    const val GRADIENT = 9
    const val LAYER_REFERENCE = 10
    const val TEXTURE_REFERENCE = 11

    /** Componentes numéricos animáveis (espelho de `aurea::component_count`). */
    fun componentCount(type: Int): Int = when (type) {
        FLOAT, INT, BOOL, ANGLE, ENUM -> 1
        POINT2D -> 2
        POINT3D -> 3
        COLOR -> 4
        else -> 0
    }

    const val FLAG_ANIMATABLE = 1 shl 0
    const val FLAG_PIXELS = 1 shl 1
    const val FLAG_PERCENT = 1 shl 2
    const val FLAG_RELATIVE = 1 shl 3
    const val FLAG_HIDDEN = 1 shl 4
}

/**
 * Espelho de `bridge::EffectParamRow` (136 bytes). `value` é o valor no playhead.
 * [min]..[max] é a faixa do SLIDER; [hardMin]..[hardMax] é a faixa DIGITADA
 * (teclado numérico) — sempre a contém, e é a que o motor impõe.
 * [section] (1..N, 0 = nenhuma) agrupa a linha sob um título recolhível do
 * painel (`ParamSection` do motor); [sectionToggle] é o Bool que liga a seção
 * (−1 = sem interruptor); [tip] é a dica (ⓘ) mostrada acima da linha.
 */
class EffectParam(
    val index: Int,
    val type: Int,
    val flags: Int,
    val min: Float,
    val max: Float,
    val value: FloatArray,
    val defaultValue: FloatArray,
    val label: String,
    val unit: String,
    val enumLabels: List<String>,
    val animated: Boolean,
    val hardMin: Float = min,
    val hardMax: Float = max,
    val section: Int = 0,
    val sectionId: String = "",
    val sectionLabel: String = "",
    val sectionToggle: Int = -1,
    val sectionOpen: Boolean = true,
    val tip: String = "",
    // Omega efeitos (área 07, P0-1): apresentação resolvida pelo motor (+136..+159).
    /** [ParamControl] (0 = sem controle numérico: Bool, escolha, cor...). */
    val control: Int = ParamControl.AUTO,
    /** Valor por risco da régua, na unidade do motor (0 = sem régua). */
    val step: Float = 0f,
    /** Origem do preenchimento do slider, na unidade do motor. */
    val origin: Float = 0f,
    /** [ParamControl.ENUM_SEGMENTED] / [ParamControl.ENUM_DROPDOWN] (0 = não é escolha). */
    val enumStyle: Int = 0,
    /** Bits [ROW_ENABLED] e [ROW_HUE_DISC]. Linha antiga: habilitada. */
    val rowFlags: Int = ROW_ENABLED,
) {
    val hidden: Boolean get() = (flags and ParamType.FLAG_HIDDEN) != 0
    /** Editável agora (habilitação cruzada e interruptor da seção, regra do motor). */
    val enabled: Boolean get() = (rowFlags and ROW_ENABLED) != 0

    override fun equals(other: Any?): Boolean =
        other is EffectParam && index == other.index && type == other.type &&
            value.contentEquals(other.value) && label == other.label && animated == other.animated &&
            section == other.section && sectionOpen == other.sectionOpen && tip == other.tip &&
            rowFlags == other.rowFlags && control == other.control

    override fun hashCode(): Int = 31 * (31 * index + type) + value.contentHashCode()

    companion object {
        /** 160 bytes desde a Omega (era 136): a apresentação entrou no fim. */
        const val ROW_BYTES = 160
        /** `bridge::kEffectSectionOpen` (EffectParamRow::sectionFlags). */
        const val SECTION_OPEN = 1
        /** `bridge::kEffectRowEnabled` / `kEffectRowHueDisc` (EffectParamRow::rowFlags). */
        const val ROW_ENABLED = 1
        const val ROW_HUE_DISC = 2
        /** `bridge::kEffectRowStepDeclared`: o efeito declarou o passo (casas pelo passo). */
        const val ROW_STEP_DECLARED = 4

        internal fun read(rows: ByteBuffer, i: Int, blob: ByteBuffer): EffectParam {
            val b = i * ROW_BYTES
            val enumText = blob.utf8(rows.getInt(b + 72), rows.getInt(b + 76))
            val min = rows.getFloat(b + 16)
            val max = rows.getFloat(b + 20)
            // A faixa digitada nunca é mais estreita que a do slider (nem NaN).
            val hardMin = rows.getFloat(b + 92).let { if (it.isNaN() || it > min) min else it }
            val hardMax = rows.getFloat(b + 96).let { if (it.isNaN() || it < max) max else it }
            return EffectParam(
                index = rows.getInt(b),
                type = rows.getInt(b + 4),
                flags = rows.getInt(b + 8),
                min = min,
                max = max,
                hardMin = hardMin,
                hardMax = hardMax,
                value = FloatArray(4) { rows.getFloat(b + 24 + it * 4) },
                defaultValue = FloatArray(4) { rows.getFloat(b + 40 + it * 4) },
                label = blob.utf8(rows.getInt(b + 56), rows.getInt(b + 60)),
                unit = blob.utf8(rows.getInt(b + 64), rows.getInt(b + 68)),
                enumLabels = if (enumText.isEmpty()) emptyList() else enumText.split('|'),
                animated = rows.getInt(b + 80) != 0,
                section = rows.getInt(b + 100),
                sectionToggle = rows.getInt(b + 104),
                sectionOpen = (rows.getInt(b + 108) and SECTION_OPEN) != 0,
                sectionId = blob.utf8(rows.getInt(b + 112), rows.getInt(b + 116)),
                sectionLabel = blob.utf8(rows.getInt(b + 120), rows.getInt(b + 124)),
                tip = blob.utf8(rows.getInt(b + 128), rows.getInt(b + 132)),
                control = rows.getInt(b + 136),
                step = rows.getFloat(b + 140).let { if (it.isFinite() && it > 0f) it else 0f },
                origin = rows.getFloat(b + 144).let { if (it.isFinite()) it else 0f },
                enumStyle = rows.getInt(b + 148),
                rowFlags = rows.getInt(b + 152),
            )
        }
    }
}

/**
 * Omega efeitos (área 07, P0-1): espelho de `aurea::ParamControl` e `EnumStyle`
 * (`EffectParamRow::control` / `enumStyle`). Mesmos números no iOS (`FxParamControl`).
 */
object ParamControl {
    const val AUTO = 0
    const val SLIDER = 1
    const val RULER = 2
    const val POINT = 3
    const val XYZ = 4
    const val ORIENTATION = 5
    const val HUE_DISC = 6

    const val ENUM_SEGMENTED = 1
    const val ENUM_DROPDOWN = 2
}

// =============================================================================
// Métricas do painel DEV — espelho de `bridge::PerfPOD` (384 bytes)
// =============================================================================
data class PerfStats(
    val previewFps: Float = 0f,
    val cpuFrameMs: Float = 0f,
    val gpuFrameMs: Float = 0f,
    val decodeMs: Float = 0f,
    val colorConvMs: Float = 0f,
    val effectsMs: Float = 0f,
    val blurMs: Float = 0f,
    val glowMs: Float = 0f,
    val compositeMs: Float = 0f,
    val outputMs: Float = 0f,
    val presentMs: Float = 0f,
    val acquireMs: Float = 0f,
    val lastSeekMs: Float = 0f,
    val frameBudgetMs: Float = 0f,
    val droppedFrames: Int = 0,
    val droppedRecent: Int = 0,
    val renderScaleNum: Int = 1,
    val renderScaleDen: Int = 1,
    val renderAuto: Boolean = true,
    val previewWidth: Int = 0,
    val previewHeight: Int = 0,
    val decodedCacheFrames: Int = 0,
    val decodedCacheBytes: Long = 0,
    val ramBytes: Long = 0,
    val gpuMemoryBytes: Long = 0,
    val transientBytes: Long = 0,
    val passesExecuted: Int = 0,
    val passesCulled: Int = 0,
    val texturesCreated: Int = 0,
    val transientTextures: Int = 0,
    val physicalTextures: Int = 0,
    val aliasedTextures: Int = 0,
    val pipelineCompilesLive: Int = 0,
    val pipelinesTotal: Int = 0,
    val zeroCopy: Boolean = false,
    val hardwareDecoder: Boolean = false,
    val gpuTimers: Boolean = false,
    val seeks: Int = 0,
    val coalesced: Int = 0,
    val staleFrames: Int = 0,
    val layersRendered: Int = 0,
    val thermal: Int = 0,
    val decoder: String = "",
    val gpuName: String = "",
    // Fase 8A (HUD): contadores que o motor já tinha na mão.
    val pacingP50Ms: Float = 0f,
    val pacingP95Ms: Float = 0f,
    val pacingP99Ms: Float = 0f,
    val pacingStdMs: Float = 0f,
    val pacingSamples: Int = 0,
    val cpuPrepareMs: Float = 0f,
    val cpuRecordMs: Float = 0f,
    val drawCalls: Int = 0,
    val draws3D: Int = 0,
    val triangles3D: Int = 0,
    val culled3D: Int = 0,
    val particles: Int = 0,
    val activeEffects: Int = 0,
    val flowCacheHits: Int = 0,
    val flowCacheMisses: Int = 0,
    val maskCacheHits: Int = 0,
    val maskCacheMisses: Int = 0,
    val audioQueuedMs: Int = 0,
    val audioOutputMs: Int = 0,
    val audioUnderruns: Int = 0,
    val audioMissingBlocks: Int = 0,
    val audioOutputOpen: Boolean = false,
    val heavyScale: Float = 1f,
    val memoryBudgetMB: Int = 0,
    val scene3dBytes: Long = 0,
    val gpuReservedBytes: Long = 0,
    val gpuAllocations: Int = 0,
) {
    companion object {
        const val BYTES = 384

        private fun ByteBuffer.cString(offset: Int, max: Int): String {
            var n = 0
            while (n < max && get(offset + n) != 0.toByte()) n++
            return utf8(offset, n)
        }

        internal fun read(b: ByteBuffer) = PerfStats(
            previewFps = b.getFloat(0),
            cpuFrameMs = b.getFloat(4),
            gpuFrameMs = b.getFloat(8),
            decodeMs = b.getFloat(12),
            colorConvMs = b.getFloat(16),
            effectsMs = b.getFloat(20),
            blurMs = b.getFloat(24),
            glowMs = b.getFloat(28),
            compositeMs = b.getFloat(32),
            outputMs = b.getFloat(36),
            presentMs = b.getFloat(40),
            acquireMs = b.getFloat(44),
            lastSeekMs = b.getFloat(48),
            frameBudgetMs = b.getFloat(52),
            droppedFrames = b.getInt(56),
            droppedRecent = b.getInt(60),
            renderScaleNum = b.getInt(64),
            renderScaleDen = b.getInt(68),
            renderAuto = b.getInt(72) != 0,
            previewWidth = b.getInt(76),
            previewHeight = b.getInt(80),
            decodedCacheFrames = b.getInt(84),
            decodedCacheBytes = b.getLong(88),
            ramBytes = b.getLong(96),
            gpuMemoryBytes = b.getLong(104),
            transientBytes = b.getLong(112),
            passesExecuted = b.getInt(120),
            passesCulled = b.getInt(124),
            texturesCreated = b.getInt(128),
            transientTextures = b.getInt(132),
            physicalTextures = b.getInt(136),
            aliasedTextures = b.getInt(140),
            pipelineCompilesLive = b.getInt(144),
            pipelinesTotal = b.getInt(148),
            zeroCopy = b.getInt(152) != 0,
            hardwareDecoder = b.getInt(156) != 0,
            gpuTimers = b.getInt(160) != 0,
            seeks = b.getInt(164),
            coalesced = b.getInt(168),
            staleFrames = b.getInt(172),
            layersRendered = b.getInt(176),
            thermal = b.getInt(180),
            decoder = b.cString(184, 48),
            gpuName = b.cString(232, 24),
            pacingP50Ms = b.getFloat(256),
            pacingP95Ms = b.getFloat(260),
            pacingP99Ms = b.getFloat(264),
            pacingStdMs = b.getFloat(268),
            pacingSamples = b.getInt(272),
            cpuPrepareMs = b.getFloat(276),
            cpuRecordMs = b.getFloat(280),
            drawCalls = b.getInt(284),
            draws3D = b.getInt(288),
            triangles3D = b.getInt(292),
            culled3D = b.getInt(296),
            particles = b.getInt(300),
            activeEffects = b.getInt(304),
            flowCacheHits = b.getInt(308),
            flowCacheMisses = b.getInt(312),
            maskCacheHits = b.getInt(316),
            maskCacheMisses = b.getInt(320),
            audioQueuedMs = b.getInt(324),
            audioOutputMs = b.getInt(328),
            audioUnderruns = b.getInt(332),
            audioMissingBlocks = b.getInt(336),
            audioOutputOpen = b.getInt(340) != 0,
            heavyScale = b.getFloat(344),
            memoryBudgetMB = b.getInt(348),
            scene3dBytes = b.getLong(352),
            gpuReservedBytes = b.getLong(360),
            gpuAllocations = b.getInt(368),
        )
    }
}

// =============================================================================
// Detalhe da camada — espelho de `bridge::LayerDetailPOD` (256 bytes)
// =============================================================================

/** Propriedades de transform (`aurea::TrackProperty`), na ordem dos bits de `animatedMask`. */
object TrackProperty {
    const val POSITION_X = 0
    const val POSITION_Y = 1
    const val POSITION_Z = 2
    const val SCALE_X = 3
    const val SCALE_Y = 4
    const val SCALE_Z = 5
    const val ROTATION_X = 6
    const val ROTATION_Y = 7
    const val ROTATION_Z = 8
    const val ANCHOR_X = 9
    const val ANCHOR_Y = 10
    const val ANCHOR_Z = 11
    const val OPACITY = 12
    const val SKEW_X = 13
    const val SKEW_Y = 14
    // Câmera (lente): os ids do `aurea::TrackProperty`.
    const val FOV = 15
    const val FOCAL_LENGTH = 16
    const val FOCUS_DISTANCE = 17
    const val APERTURE = 18
    const val TIME_REMAP = 30
    const val TEXT_TRACKING = 29
    const val EFFECT_PARAM = 31
    const val AUDIO_VOLUME = 32
    const val TEXT_ANIM_PARAM = 33
    const val MASK_PARAM = 43
    /** Whole distortion mesh; effect is the stable instance id, param is zero. */
    const val MESH_WARP = 44
    /** Osso do rig 3D (pose na Cena 3D): effect = nó da junta, param 0..2 = rotação X/Y/Z °. */
    const val BONE_POSE = 45
    /** Texto no caminho: margem inicial e final (px), animáveis (0.2.7). */
    const val TEXT_PATH_FIRST_MARGIN = 46
    const val TEXT_PATH_LAST_MARGIN = 47
    /** Keys de FORMA de um caminho vetorial (trilha virtual): effect = grupo, param = caminho. */
    const val VECTOR_PATH = 48
    const val MASK_PATH = 49
    /** AE animation: keys do texto-fonte (trilha virtual, sempre congelados). */
    const val TEXT_SOURCE = 50
    /** Câmera de dois nós: Ponto de Interesse X/Y/Z (px do espaço do pai). */
    const val CAMERA_POI_X = 51
    const val CAMERA_POI_Y = 52
    const val CAMERA_POI_Z = 53
    /** Painel 3D › Animação: Evolução do clipe do modelo (0..1), animável (v75). */
    const val MODEL_ANIM_PROGRESS = 54
    /** Painel 3D › Animação: Velocidade do clipe do modelo com keyframe (1 = 100 %; v76). */
    const val MODEL_ANIM_SPEED = 55
    /** Cartoon do texto 3D: contorno com keyframe (param 0 largura px, 1..3 cor RGB sRGB). */
    const val TEXT3D_OUTLINE = 56
    const val VECTOR_PARAM = 34
    const val SHAPE_PARAM = 35
    const val PARTICLE_PARAM = 36
    const val MATERIAL_PARAM = 37
    /** Lente: força do desfoque de profundidade (× o círculo de confusão). */
    const val CAMERA_BLUR = 38
    /** Velocidade animada do conteúdo (a fonte anda a integral dela). */
    const val SPEED = 39
    /** Animador de camada (effect = animador, param = LayerAnimParam). */
    const val LAYER_ANIM_PARAM = 40
}

data class CutTransitionLayerInfo(val outgoing: Long, val incoming: Long, val preset: Int, val frames: Int)

/**
 * Transform avaliado no playhead (animação aplicada), o que está animado e o
 * que tem keyframe exatamente no playhead. A UI NÃO guarda cópia: relê quando
 * `modelRevision` ou o playhead mudam.
 */
data class LayerDetail(
    val id: Long,
    val kind: Int,
    val flags: Int,
    val startFrame: Int,
    val endFrame: Int,
    val offsetFrames: Int,
    val blendMode: Int,
    val position: List<Float>,
    val scale: List<Float>,
    val rotation: List<Float>,
    val anchor: List<Float>,
    val opacity: Float,
    val skew: List<Float>,
    val animatedMask: Int,
    val keyAtPlayheadMask: Int,
    val sourceWidth: Int,
    val sourceHeight: Int,
    val sourceFps: Float,
    val sourceFrames: Int,
    val effectCount: Int,
    val maskCount: Int,
    val localPlayhead: Int,
    val parentId: Long,
    val audioGain: Float = 1f,
    val audioVolume: Float = 1f,
    val audioPan: Float = 0f,
    val audioFadeIn: Int = 0,
    val audioFadeOut: Int = 0,
    val audioFlags: Int = 0,
    val speed: Float = 1f,
    val timeFlags: Int = 0,
    val shapeTypePoints: Int = 0,
    val shapeFill: Int = 0,
    val shapeStroke: Int = 0,
    val shapeStrokeWidth: Float = 0f,
    val shapeCorner: Float = 0f,
    val shapeInner: Float = 0f,
    /** Cantos TL,TR,BR,BL em px da composição (mundo, com pais e câmera), do motor. */
    val worldCorners: FloatArray = FloatArray(8),
    /** Pai → composição (a b c d tx ty). Identidade sem pai. */
    val parentAffine: FloatArray = floatArrayOf(1f, 0f, 0f, 1f, 0f, 0f),
    val geomFlags: Int = 0,
    val transitions: Int = 0,
) {
    val transitionIn: Int get() = transitions and 0xF
    val transitionOut: Int get() = (transitions shr 4) and 0xF
    val transitionInFrames: Int get() = (transitions ushr 8) and 0xFFF
    val transitionOutFrames: Int get() = (transitions ushr 20) and 0xFFF

    val hasWorldCorners: Boolean get() = (geomFlags and 1) != 0
    val perspective: Boolean get() = (geomFlags and 2) != 0

    /** Ponto no espaço do pai → composição. */
    fun parentToComp(x: Float, y: Float, out: FloatArray) {
        val a = parentAffine
        out[0] = a[0] * x + a[2] * y + a[4]
        out[1] = a[1] * x + a[3] * y + a[5]
    }

    /** Composição → espaço do pai (o que a posição local usa). */
    fun compToParent(x: Float, y: Float, out: FloatArray) {
        val a = parentAffine
        val det = a[0] * a[3] - a[2] * a[1]
        if (kotlin.math.abs(det) < 1e-9f) { out[0] = x; out[1] = y; return }
        val dx = x - a[4]
        val dy = y - a[5]
        out[0] = (a[3] * dx - a[2] * dy) / det
        out[1] = (-a[1] * dx + a[0] * dy) / det
    }

    val reversed: Boolean get() = (timeFlags and 1) != 0
    val motionBlur: Boolean get() = (timeFlags and 2) != 0
    val timeRemap: Boolean get() = (timeFlags and 4) != 0
    /** 0 repete o quadro, 1 mistura, 2 movimento de pixels (optical flow). */
    val vectorBlur: Boolean get() = (timeFlags and 32) != 0
    /** A velocidade tem keyframe: `speed` é a do cabeçote e mexer grava keyframe. */
    val speedAnimated: Boolean get() = (timeFlags and 64) != 0
    val frameBlendMode: Int get() = if ((timeFlags and 16) != 0) 2 else if ((timeFlags and 8) != 0) 1 else 0
    /** Manter o tom do áudio fora de 1× (velocidade/remapeamento). */
    val keepPitch: Boolean get() = (timeFlags and 128) != 0
    /** A curva de remapeamento anda para trás (Ao contrário ligado). */
    val remapReversed: Boolean get() = (timeFlags and 256) != 0
    /** 0.4.6: o vídeo repete além do fim da fonte. */
    val loopMedia: Boolean get() = (timeFlags and 512) != 0

    val audioMuted: Boolean get() = (audioFlags and 1) != 0
    val audioSolo: Boolean get() = (audioFlags and 2) != 0
    /** A camada tem som de verdade (vídeo com trilha, ou camada de áudio). */
    val hasAudio: Boolean get() = (audioFlags and 4) != 0
    val volumeAnimated: Boolean get() = (audioFlags and 8) != 0

    fun isAnimated(property: Int) = (animatedMask and (1 shl property)) != 0
    fun hasKeyAtPlayhead(property: Int) = (keyAtPlayheadMask and (1 shl property)) != 0

    /** Tempo local (dos keyframes) → frame da timeline. */
    fun timelineFrame(localFrame: Int) = localFrame + startFrame - offsetFrames

    /** Frame da timeline → tempo local. */
    fun localFrame(timelineFrame: Int) = timelineFrame - startFrame + offsetFrames

    val visible: Boolean get() = (flags and PodLayout.FLAG_VISIBLE) != 0
    val locked: Boolean get() = (flags and PodLayout.FLAG_LOCKED) != 0
    val solo: Boolean get() = (flags and PodLayout.FLAG_SOLO) != 0
    val adjustment: Boolean get() = (flags and PodLayout.FLAG_ADJUSTMENT) != 0
    val guide: Boolean get() = (flags and PodLayout.FLAG_GUIDE) != 0
    val magnetic: Boolean get() = (flags and PodLayout.FLAG_MAGNETIC) != 0
    val clipToBelow: Boolean get() = (flags and PodLayout.FLAG_CLIP_TO_BELOW) != 0
    val clipCandidate: Boolean get() = (flags and PodLayout.FLAG_CLIP_CANDIDATE) != 0
    val shy: Boolean get() = (flags and PodLayout.FLAG_SHY) != 0
    val preserveTransparency: Boolean get() = (flags and PodLayout.FLAG_PRESERVE_TRANSPARENCY) != 0
    val quality: Int get() = (flags ushr PodLayout.QUALITY_SHIFT) and PodLayout.QUALITY_MASK
    val bicubic: Boolean get() = (flags and PodLayout.FLAG_BICUBIC) != 0
    val label: Int get() = (flags ushr PodLayout.LABEL_SHIFT) and PodLayout.LABEL_MASK

    companion object {
        const val BYTES = 256

        internal fun read(b: ByteBuffer): LayerDetail {
            fun v3(o: Int) = listOf(b.getFloat(o), b.getFloat(o + 4), b.getFloat(o + 8))
            return LayerDetail(
                id = b.getLong(0),
                kind = b.getInt(8),
                flags = b.getInt(12),
                startFrame = b.getInt(16),
                endFrame = b.getInt(20),
                offsetFrames = b.getInt(24),
                blendMode = b.getInt(28),
                position = v3(32),
                scale = v3(44),
                rotation = v3(56),
                anchor = v3(68),
                opacity = b.getFloat(80),
                skew = listOf(b.getFloat(84), b.getFloat(88)),
                animatedMask = b.getInt(92),
                keyAtPlayheadMask = b.getInt(96),
                sourceWidth = b.getInt(100),
                sourceHeight = b.getInt(104),
                sourceFps = b.getFloat(108),
                sourceFrames = b.getInt(112),
                effectCount = b.getInt(116),
                maskCount = b.getInt(120),
                localPlayhead = b.getInt(124),
                parentId = b.getLong(128),
                audioGain = b.getFloat(136),
                audioVolume = b.getFloat(140),
                audioPan = b.getFloat(144),
                audioFadeIn = b.getInt(148),
                audioFadeOut = b.getInt(152),
                audioFlags = b.getInt(156),
                speed = b.getFloat(160),
                timeFlags = b.getInt(164),
                shapeTypePoints = b.getInt(168),
                shapeFill = b.getInt(172),
                shapeStroke = b.getInt(176),
                shapeStrokeWidth = b.getFloat(180),
                shapeCorner = b.getFloat(184),
                shapeInner = b.getFloat(188),
                worldCorners = FloatArray(8) { b.getFloat(192 + it * 4) },
                parentAffine = FloatArray(6) { b.getFloat(224 + it * 4) },
                geomFlags = b.getInt(248),
                transitions = b.getInt(252),
            )
        }
    }
}


/** Texto da camada de texto (lido por `queryText`, não cabe no LayerDetail). */
data class TextDetail(
    val content: String,
    val size: Float,
    val color: FloatArray,
    val strokeWidth: Float,
    val strokeColor: FloatArray,
    val alignment: Int,
    val lineHeight: Float,
    val tracking: Float,
) {
    companion object {
        fun of(content: String, v: FloatArray) = TextDetail(
            content = content,
            size = v[0],
            color = floatArrayOf(v[1], v[2], v[3], v[4]),
            strokeWidth = v[5],
            strokeColor = floatArrayOf(v[6], v[7], v[8], v[9]),
            alignment = v[10].toInt(),
            lineHeight = v[11],
            tracking = v[12],
        )
    }
}
