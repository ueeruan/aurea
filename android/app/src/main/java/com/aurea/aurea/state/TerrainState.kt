package com.aurea.aurea.state

import android.app.Application
import android.graphics.Bitmap
import android.net.Uri
import android.provider.OpenableColumns
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableIntStateOf
import androidx.compose.runtime.mutableLongStateOf
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.setValue
import com.aurea.aurea.engine.AureaEngine
import kotlinx.coroutines.CoroutineScope
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.Job
import kotlinx.coroutines.NonCancellable
import kotlinx.coroutines.delay
import kotlinx.coroutines.launch
import kotlinx.coroutines.sync.Mutex
import kotlinx.coroutines.sync.withLock
import kotlinx.coroutines.withContext
import java.io.File
import java.nio.ByteBuffer

/**
 * 1.1.5 TERRENO 3D (motor: scene3d/Terrain.hpp, EngineTerrain.cpp). Par do iOS:
 * `TerrainModel` (TerrainPanel.swift).
 *
 * A receita vai e volta como o array de `terrain_to_fields` ([TerrainField]). Gerar
 * e assar leva de dezenas a centenas de ms: toda chamada ao motor roda fora da main
 * thread, uma de cada vez ([mutex]). Arrastar um controle manda a receita com espera
 * curta ([LAZY_MS]); a primeira chamada do arrasto abre o passo de desfazer e as
 * seguintes vão com `continuing` (um gesto = um desfazer, sem encher o projeto).
 */
class TerrainState(
    private val app: Application,
    private val engine: AureaEngine,
    private val scope: CoroutineScope,
    private val primary: () -> Long?,
    private val select: (Long) -> Unit,
    private val redraw: () -> Unit,
    private val report: (String) -> Unit,
) {
    /** Receita do terreno escolhido ([TerrainField]); nulo = a camada não é terreno. */
    var recipe by mutableStateOf<FloatArray?>(null)
        private set
    /** Camada dona de [recipe]. */
    var layer by mutableLongStateOf(0L)
        private set
    /** Gerando/assando (a UI mostra a barra e não manda outra receita por cima). */
    var busy by mutableStateOf(false)
        private set
    /** Sobe a cada mudança aplicada: a prévia de cima do pincel se refaz. */
    var revision by mutableIntStateOf(0)
        private set

    private val mutex = Mutex()
    private var pending: Job? = null
    private var gestureOpen = false
    private var gestureCommitted = false
    private var running = 0

    /** Lê a receita da camada escolhida (chamado no refresh do EditorStore). */
    fun refresh(id: Long?, model: Boolean) {
        if (id == null || !model) { recipe = null; layer = 0L; return }
        // Edição local ainda não aplicada: não troca pelo que o motor tem.
        if (id == layer && (pending?.isActive == true || gestureOpen)) return
        val f = FloatArray(TerrainField.COUNT)
        if (engine.queryTerrain(id, f)) {
            if (id != layer || !f.contentEquals(recipe)) { recipe = f; layer = id }
        } else {
            recipe = null; layer = 0L
        }
    }

    /** + › 3D › Terreno 3D: cria com o preset. `onDone` recebe a camada (ou -Errc). */
    fun add(preset: Int, name: String, onDone: (Long) -> Unit) {
        if (busy) { onDone(-CANCELLED.toLong()); return }
        busy = true
        scope.launch {
            val id = withContext(NonCancellable) { mutex.withLock { withContext(Dispatchers.Default) { engine.addTerrain(preset, name) } } }
            busy = false
            if (id < 0) report(humanError((-id).toInt())) else select(id)
            redraw()
            onDone(id)
        }
    }

    /** Arrasto começou (o próximo envio abre o passo de desfazer). */
    fun beginGesture() { gestureOpen = true; gestureCommitted = false }

    /** Arrasto terminou: manda o valor final no mesmo passo de desfazer. */
    fun endGesture() {
        gestureOpen = false
        val values = recipe ?: return
        push(layer, values.copyOf(), 0L)
    }

    /** Muda a receita. `lazy`: arrasto (o terreno acompanha em passos de [LAZY_MS]). */
    fun set(lazy: Boolean = false, change: (FloatArray) -> Unit) {
        val id = layer.takeIf { it != 0L } ?: return
        val next = recipe?.copyOf()?.also(change) ?: return
        recipe = next
        if (!lazy) gestureCommitted = false
        push(id, next.copyOf(), if (lazy) LAZY_MS else 0L)
    }

    private fun push(id: Long, values: FloatArray, wait: Long) {
        pending?.cancel()
        pending = scope.launch {
            if (wait > 0) delay(wait)
            // Começou: termina mesmo que outra edição chegue (ela espera na fila).
            withContext(NonCancellable) {
                engineCall {
                    val continuing = gestureCommitted && layer == id
                    val code = withContext(Dispatchers.Default) { engine.setTerrain(id, values, continuing) }
                    if (code == 0) gestureCommitted = gestureOpen
                    code
                }
            }
        }
    }

    /** Roda `work` no motor, uma chamada por vez, e refaz a tela. `work` devolve o Errc (0 = ok). */
    private suspend fun engineCall(work: suspend () -> Int) {
        running++
        busy = true
        val code = try {
            mutex.withLock { work() }
        } finally {
            running--
            busy = running > 0
        }
        if (code != 0 && code != CANCELLED) report(humanError(code))
        if (code == 0) revision++
        val id = layer.takeIf { it != 0L } ?: primary()
        if (id != null) refresh(id, true)
        redraw()
    }

    private fun launchWork(work: () -> Int) {
        pending?.cancel()
        pending = scope.launch {
            withContext(NonCancellable) { engineCall { withContext(Dispatchers.Default) { work() } } }
        }
    }

    fun applyPreset(preset: Int) {
        val id = layer.takeIf { it != 0L } ?: return
        gestureCommitted = false
        launchWork { engine.applyTerrainPreset(id, preset) }
    }

    /** Nova semente aleatória (o "dado" da Geração). */
    fun reseed(second: Boolean = false) = set { it[if (second) TerrainField.SECOND_SEED else TerrainField.SEED] = (1..999_999).random().toFloat() }

    /**
     * Pincel no espaço UV do terreno (0..1). `phase`: 0 começo, 1 arrasto, 2 fim.
     * Os toques do arrasto que chegam enquanto o motor trabalha se juntam no próximo envio.
     */
    private val strokeQueue = ArrayList<Float>()
    private var strokeJob: Job? = null
    fun sculpt(op: Int, u: Float, v: Float, radius: Float, strength: Float, phase: Int) {
        val id = layer.takeIf { it != 0L } ?: return
        synchronized(strokeQueue) { strokeQueue.add(u); strokeQueue.add(v) }
        if (phase == 1 && strokeJob?.isActive == true) return
        val previous = strokeJob
        strokeJob = scope.launch {
            previous?.join()
            val points = synchronized(strokeQueue) { strokeQueue.toFloatArray().also { strokeQueue.clear() } }
            if (phase == 0) gestureOpen = true
            withContext(NonCancellable) {
                engineCall { withContext(Dispatchers.Default) { engine.terrainSculpt(id, op, points, radius, strength, phase) } }
            }
            if (phase == 2) gestureOpen = false
        }
    }

    /** O traço acabou sem ponto final (outra camada foi escolhida no meio dele): volta a acompanhar o motor. */
    fun dropStroke() { gestureOpen = false }

    /**
     * 1.2.0 (F6) pincel de PINTURA de material na camada `slot` (0..3). Mesma fila do
     * esculpir: os toques que chegam com o motor ocupado vão juntos no próximo envio.
     */
    fun paint(slot: Int, erase: Boolean, u: Float, v: Float, radius: Float, strength: Float, softness: Float, phase: Int) {
        val id = layer.takeIf { it != 0L } ?: return
        synchronized(strokeQueue) { strokeQueue.add(u); strokeQueue.add(v) }
        if (phase == 1 && strokeJob?.isActive == true) return
        val previous = strokeJob
        strokeJob = scope.launch {
            previous?.join()
            val points = synchronized(strokeQueue) { strokeQueue.toFloatArray().also { strokeQueue.clear() } }
            if (phase == 0) gestureOpen = true
            withContext(NonCancellable) {
                engineCall { withContext(Dispatchers.Default) { engine.terrainPaint(id, slot, erase, points, radius, strength, softness, phase) } }
            }
            if (phase == 2) gestureOpen = false
        }
    }

    /** Prévia de cima (relevo sombreado) para a área do pincel. */
    suspend fun preview(size: Int): Bitmap? {
        val id = layer.takeIf { it != 0L } ?: return null
        val px = withContext(Dispatchers.Default) { engine.terrainPreview(id, size) } ?: return null
        if (px.size != size * size * 4) return null
        val bmp = Bitmap.createBitmap(size, size, Bitmap.Config.ARGB_8888)
        bmp.copyPixelsFromBuffer(ByteBuffer.wrap(px))
        return bmp
    }

    /** Importa PNG 8/16 bits, JPEG ou RAW 16 bits (copiado sem recodificar: 16 bits ficam 16 bits). */
    fun importHeightmap(uri: Uri) {
        val id = layer.takeIf { it != 0L } ?: return
        launchWork {
            val file = copyToProject(uri, "png") ?: return@launchWork NOT_FOUND
            engine.setTerrainHeightmap(id, file.absolutePath)
        }
    }

    /** Exporta o mapa final: `format` 0 = PNG 16 bits, 1 = RAW 16 bits. */
    fun exportHeightmap(uri: Uri, format: Int, onDone: (Boolean) -> Unit) {
        val id = layer.takeIf { it != 0L } ?: return
        scope.launch {
            var ok = false
            engineCall {
                val temp = File(app.cacheDir, "terreno-${System.nanoTime()}.${if (format == 0) "png" else "raw"}")
                val code = withContext(Dispatchers.IO) {
                    val c = engine.exportTerrainHeightmap(id, temp.absolutePath, format)
                    if (c == 0) {
                        ok = runCatching {
                            app.contentResolver.openOutputStream(uri, "w")?.use { out -> temp.inputStream().use { it.copyTo(out) } } != null
                        }.getOrDefault(false)
                    }
                    temp.delete()
                    c
                }
                if (code != 0) code else if (ok) 0 else IO_ERROR
            }
            onDone(ok)
        }
    }

    /** Mapa PBR do usuário numa posição de material (`map` 0 cor base … 5 altura); nulo tira. */
    fun setMaterialMap(slot: Int, map: Int, uri: Uri?) {
        val id = layer.takeIf { it != 0L } ?: return
        launchWork {
            val path = if (uri == null) "" else (copyToProject(uri, "png")?.absolutePath ?: return@launchWork NOT_FOUND)
            engine.setTerrainMaterialMap(id, slot, map, path)
        }
    }

    /** 1.2.0 (F7): material PBR em ZIP (o motor reconhece os mapas pelo nome). */
    suspend fun importPbrArchive(uri: Uri): Pair<Int, List<PbrArchiveMaterial>> =
        withContext(Dispatchers.IO) { PbrArchiveMaterial.import(app, engine, uri) }

    /** 1.2.0 (F7): os 6 mapas do material do pacote no slot (cor, normal, rugosidade, metal, AO, altura). */
    fun applyPbrMaterial(slot: Int, m: PbrArchiveMaterial) {
        val id = layer.takeIf { it != 0L } ?: return
        launchWork {
            var code = NOT_FOUND
            for (map in 0 until PbrArchiveMaterial.SHAPE_MAPS) {
                val path = m.maps.getOrNull(map).orEmpty()
                if (path.isEmpty()) continue
                val copied = copyToProject(Uri.fromFile(File(path)), "png")?.absolutePath ?: continue
                code = engine.setTerrainMaterialMap(id, slot, map, copied)
            }
            code
        }
    }

    /** Limpa: 0 escultura, 1 máscara, 2 mapa importado, 3 mapas PBR do usuário, 4 pintura de materiais. */
    fun reset(what: Int) {
        val id = layer.takeIf { it != 0L } ?: return
        launchWork { engine.resetTerrain(id, what) }
    }

    /** Cópia fiel (bytes) em `projetos/terrenos/`, nome pelo conteúdo: viaja com o projeto. */
    private fun copyToProject(uri: Uri, fallbackExt: String): File? = runCatching {
        val resolver = app.contentResolver
        val name = resolver.query(uri, arrayOf(OpenableColumns.DISPLAY_NAME), null, null, null)?.use { c ->
            if (c.moveToFirst()) c.getString(0) else null
        } ?: uri.lastPathSegment ?: ""
        val ext = name.substringAfterLast('.', fallbackExt).lowercase().takeIf { it.length in 2..4 && it.all(Char::isLetterOrDigit) } ?: fallbackExt
        val dir = File(File(app.filesDir, "projetos"), "terrenos").apply { mkdirs() }
        val temp = File.createTempFile("mapa-", ".tmp", dir)
        val digest = java.security.MessageDigest.getInstance("SHA-1")
        resolver.openInputStream(uri)?.use { input ->
            java.security.DigestOutputStream(temp.outputStream(), digest).use { input.copyTo(it) }
        } ?: run { temp.delete(); return@runCatching null }
        val hex = digest.digest().joinToString("") { "%02x".format(it) }
        val target = File(dir, "$hex.$ext")
        if (target.exists()) temp.delete() else if (!temp.renameTo(target)) { temp.copyTo(target, true); temp.delete() }
        target
    }.getOrNull()

    companion object {
        const val LAZY_MS = 160L
        private const val CANCELLED = 25
        private const val NOT_FOUND = 3
        private const val IO_ERROR = 10
        /** Presets na ordem do motor (TerrainPreset). */
        const val PRESETS = 6
    }
}

/** Índices da receita do terreno (scene3d::terrain_field, a mesma ordem no iOS). */
object TerrainField {
    const val PRESET = 0
    const val NOISE_TYPE = 1
    const val SCALE = 2
    const val OCTAVES = 3
    const val PERSISTENCE = 4
    const val LACUNARITY = 5
    const val SEED = 6
    const val WARP = 7
    const val SIZE = 8
    const val RESOLUTION = 9
    const val MAX_HEIGHT = 10
    const val FALLOFF = 11
    const val EXPONENT = 12
    const val PLATEAU = 13
    const val TERRACES = 14
    const val TERRACE_STRENGTH = 15
    const val HYDRAULIC = 16
    const val THERMAL = 17
    const val TALUS = 18
    const val WATER = 19
    const val SEA_LEVEL = 20
    const val WATER_R = 21
    const val WATER_OPACITY = 24
    const val BLEND = 25
    const val SECOND_TYPE = 26
    const val SECOND_SCALE = 27
    const val SECOND_OCTAVES = 28
    const val SECOND_PERSISTENCE = 29
    const val SECOND_SEED = 30
    const val BLEND_WEIGHT = 31
    const val BLEND_MASK = 32
    const val BLEND_MODE = 33
    const val SNOW_LINE = 34
    const val ROCK_SLOPE = 35
    const val SHORE_HEIGHT = 36
    const val CURVATURE = 37
    const val SHARPNESS = 38
    const val TILING = 39
    const val TRIPLANAR = 40
    const val TEXTURE_SIZE = 41
    const val SLOT0 = 42
    const val HEIGHTMAP_MIX = 46
    const val HAS_HEIGHTMAP = 47
    const val HAS_SCULPT = 48
    const val HAS_MASK = 49
    const val CUSTOM_MAPS = 50
    const val MAX_RESOLUTION = 51
    // 1.2.0 (bloco B): superfície, neve, vento, água e pintura de materiais.
    const val SURFACE_QUALITY = 52
    const val DISPLACEMENT = 53
    const val ANTI_TILING = 54
    const val DETAIL_NORMAL = 55
    const val SNOW = 56
    const val SNOW_DEPTH = 57
    const val SNOW_SLOPE = 58
    const val SNOW_DRIFT = 59
    const val SNOW_MELT = 60
    const val SNOW_SPARKLE = 61
    const val SNOW_SUBSURFACE = 62
    const val WIND_DIR = 63
    const val WIND_STRENGTH = 64
    const val WATER_TYPE = 65
    const val WAVE_HEIGHT = 66
    const val WATER_CLARITY = 67
    const val FOAM = 68
    const val CAUSTICS = 69
    const val WET_SHORE = 70
    const val FLOW_SPEED = 71
    /** 72..75: máscara de cada camada pintada (0 nenhuma, 1 altura, 2 inclinação, 3 curvatura). */
    const val PAINT_MASK_BY0 = 72
    /** 76..79 / 80..83: faixa 0..1 da máscara de cada camada. */
    const val PAINT_MIN0 = 76
    const val PAINT_MAX0 = 80
    /** Só leitura: bit por camada pintada. */
    const val HAS_PAINT = 84
    const val COUNT = 85
}
