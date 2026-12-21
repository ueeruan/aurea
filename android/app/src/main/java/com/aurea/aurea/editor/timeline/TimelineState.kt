package com.aurea.aurea.editor.timeline

import android.graphics.Bitmap
import android.util.LongSparseArray
import androidx.compose.runtime.Stable
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableDoubleStateOf
import androidx.compose.runtime.mutableFloatStateOf
import androidx.compose.runtime.mutableIntStateOf
import androidx.compose.runtime.mutableLongStateOf
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.setValue
import com.aurea.aurea.state.ThumbnailCache

/**
 * Estado de APRESENTAÇÃO da timeline — nada aqui é do projeto (spec 03 §8.3).
 * Tempo, camadas, seleção e keyframes vêm SEMPRE do store; aqui fica zoom,
 * rolagem, a vista enquanto um gesto a segura e as prévias do gesto.
 */
@Stable
internal class TimelineState {
    /** Zoom em dp por segundo. */
    var pps by mutableFloatStateOf(Zoom.DEFAULT_PPS)
    /** Rolagem vertical das linhas (px). */
    var scrollY by mutableFloatStateOf(0f)
    /**
     * Vista presa por um gesto (scrub, inércia, pinça, auto-rolagem), em frames
     * fracionários para o conteúdo andar liso sob o dedo. NaN = a vista É o
     * playhead do motor (um só "agora"; spec §8.3-1).
     */
    var heldView by mutableDoubleStateOf(Double.NaN)
    /**
     * UI v2: o elástico das pontas, em px já amortecidos ([Elastic]). overX < 0 = a vista passou
     * do começo; overY < 0 = a lista passou do topo. O tempo e o cabeçote não saem do lugar.
     */
    var overX by mutableFloatStateOf(0f)
    var overY by mutableFloatStateOf(0f)
    /** O dedo segurou a barra de rolagem da direita (ela engrossa e leva a lista). */
    var barHeld by mutableStateOf(false)
    /** Modo AE ([TimelinePlatform.anchorAtStart]): o quadro na borda esquerda das trilhas. */
    var aeOrigin by mutableDoubleStateOf(0.0)
    var compact by mutableStateOf(false)
    /**
     * 17/12 (pedido do dono, como no Alight): há um painel aberto, mesmo com a timeline
     * inteira (a curva de easing flutuante). O toque na régua só fecha o painel.
     */
    var panelOpen by mutableStateOf(false)
    /** Compacta só por causa da doca: tocar no ícone do tipo abre as trilhas em vez de sair. */
    var compactByDock by mutableStateOf(false)
    /** Relógio em caixa com borda (estado da camada escolhida / efeitos) em vez do sublinhado. */
    var timecodeBox by mutableStateOf(false)
    /** Fio do ímã (frame), [Snap.NONE] sem guia. */
    var guideFrame by mutableIntStateOf(Snap.NONE)
    /** Reordenar: linha segurada e destino sob o dedo (−1 = sem reordenar). */
    var reorderSource by mutableIntStateOf(-1)
    var reorderTarget by mutableIntStateOf(-1)
    /** Floating layer top in viewport pixels; independent of vertical auto-scroll. */
    var reorderTop by mutableFloatStateOf(0f)
    /**
     * Arrasto vertical de UM trecho (como na referência): o trecho no ar (0 = nenhum),
     * o topo dele na janela (px, segue o dedo), e onde ele cai — [RowDrop] kind,
     * y do traço de inserção (conteúdo) ou a fileira acesa ao entrar numa linha.
     */
    var liftId by mutableLongStateOf(0L)
    var liftTop by mutableFloatStateOf(0f)
    var liftKind by mutableIntStateOf(RowDrop.NONE)
    var liftLineY by mutableFloatStateOf(Float.NaN)
    var liftRow by mutableIntStateOf(-1)
    /** Losango na mão (cresce e mostra o tempo). */
    var dragKeyLayer by mutableLongStateOf(0L)
    var dragKeyFrame by mutableIntStateOf(Snap.NONE)
    /**
     * Retângulo da seleção de losangos (modo "Selecionar"): cantos no CONTEÚDO
     * — frame da timeline e y a partir do topo da 1ª fileira (com a rolagem).
     */
    var boxActive by mutableStateOf(false)
    var boxFrame0 by mutableDoubleStateOf(0.0)
    var boxFrame1 by mutableDoubleStateOf(0.0)
    var boxY0 by mutableFloatStateOf(0f)
    var boxY1 by mutableFloatStateOf(0f)
    /** Tamanho medido no layout (nunca escrito na composição; spec bug 10.24). */
    var width by mutableIntStateOf(0)
    var height by mutableIntStateOf(0)
    /** 0.3.6: px da base da timeline cobertos pelo painel por cima (doca, painel, adicionar). */
    var obscuredBottom by mutableFloatStateOf(0f)
    /** Projeto já enquadrado pelo auto-zoom da A.01 (uma vez por projeto). */
    var fittedPath: String? = null
    /** Lido no desenho: mudar pede mais um quadro (miniaturas que ficaram para depois). */
    var redrawTick by mutableIntStateOf(0)

    // --- Omega 0.3.2 (área 03) ------------------------------------------------------
    /** Clipes levantados no arrasto (sombra forte e pulso); vazio fora do gesto. */
    var movingIds by mutableStateOf(LongArray(0))
    /** Começo do pulso de 130 ms ao levantar (System.nanoTime). */
    var liftStartNanos by mutableLongStateOf(0L)
    /** Régua em realce durante o mover: tiques do início/fim originais e novos ([Snap.NONE] = sem). */
    var moveOrigStart by mutableIntStateOf(Snap.NONE)
    var moveOrigEnd by mutableIntStateOf(Snap.NONE)
    var moveNewStart by mutableIntStateOf(Snap.NONE)
    var moveNewEnd by mutableIntStateOf(Snap.NONE)
    /** Alças do foco: 0 em repouso, 1 tocada, 2 arrastando, 3 escondidas (o clipe anda). */
    var handleState by mutableIntStateOf(0)
    /** Painel de velocidade aberto: as alças do foco esticam a velocidade (P1-8). */
    var speedHandles by mutableStateOf(false)
    /** Prévia da alça de velocidade: início e fim novos durante o arrasto ([Snap.NONE] = sem). */
    var stretchId by mutableLongStateOf(0L)
    var stretchStart by mutableIntStateOf(Snap.NONE)
    var stretchEnd by mutableIntStateOf(Snap.NONE)

    fun isMoving(id: Long): Boolean {
        val ids = movingIds
        for (i in ids.indices) if (ids[i] == id) return true
        return false
    }
}

/**
 * 1.2.4 (Discord, itens 10 e 11): zoom, rolagem e o chip Todas/Seleção da timeline POR
 * PROJETO, fora da composição. A timeline sai da tela e volta (modo de texto, tela cheia,
 * troca de layout, Cena 3D) com um [TimelineState] novo: antes voltava no topo, com o zoom
 * padrão ou o ajuste à duração, e com o chip no padrão. Par do `TimelineViewMemory` do iOS.
 * Vive só no processo (como no iOS); o projeto é o caminho dele.
 */
internal object TimelineViewMemory {
    data class View(val pps: Float, val scrollY: Float)

    private val views = HashMap<String, View>()
    private val showAll = HashMap<String, Boolean>()

    @Synchronized fun view(path: String?): View? = path?.let { views[it] }
    @Synchronized fun saveView(path: String?, pps: Float, scrollY: Float) {
        if (path == null || !pps.isFinite() || !scrollY.isFinite()) return
        views[path] = View(pps, scrollY.coerceAtLeast(0f))
    }
    @Synchronized fun showAll(path: String?): Boolean? = path?.let { showAll[it] }
    @Synchronized fun saveShowAll(path: String?, value: Boolean) { if (path != null) showAll[path] = value }

    /**
     * Põe no [state] o que o projeto [path] tinha. true = havia memória: o projeto conta como
     * já enquadrado e o ajuste à duração não roda de novo (nem zera a rolagem).
     */
    fun restore(state: TimelineState, path: String?): Boolean {
        val saved = view(path) ?: return false
        state.fittedPath = path
        state.pps = Zoom.clamp(saved.pps)
        state.scrollY = saved.scrollY
        return true
    }

    /** Só para os testes. */
    @Synchronized internal fun clear() { views.clear(); showAll.clear() }
}

/**
 * Miniaturas da tira, indexadas pelo balde de 250 ms da MÍDIA (não pelo frame
 * da timeline): mover ou aparar o clipe não troca a chave, então a tira não
 * pisca nem pede de novo ao motor. LRU limitado — as imagens são do cache do
 * store; aqui só se guarda a referência.
 */
internal class ThumbStrip : com.aurea.aurea.engine.TrimmableImageCache {
    init { com.aurea.aurea.engine.UiImageCaches.register(this) }
    private var cacheEpoch = -1L
    override fun releaseImages() { hits.clear(); misses.clear(); aspects.clear() }
    private class Key(var layer: Long = 0L, var bucket: Int = 0, var height: Int = 0) {
        fun set(layer: Long, bucket: Int, height: Int): Key {
            this.layer = layer
            this.bucket = bucket
            this.height = height
            return this
        }

        fun copy() = Key(layer, bucket, height)
        override fun equals(other: Any?) =
            other is Key && other.layer == layer && other.bucket == bucket && other.height == height

        override fun hashCode(): Int = ((layer xor (layer ushr 32)).toInt() * 31 + bucket) * 31 + height
    }

    /**
     * Perguntas ao motor que ainda cabem neste quadro (fase 8D). Cada uma trava
     * o modelo do motor (que o quadro do preview segura enquanto prepara) e a
     * que acerta cria um Bitmap na thread da UI: rolando rápido, dezenas de
     * baldes novos por quadro viravam engasgo. O resto espera o próximo quadro
     * ([starved] pede o redesenho) — a miniatura perfeita não passa na frente
     * da rolagem.
     */
    var budget = Int.MAX_VALUE
    var starved = false
        private set

    fun beginFrame(queries: Int) {
        budget = queries
        starved = false
    }

    // Busca com uma chave reaproveitada: acerto no cache não aloca (a tira repinta a 60 Hz).
    private val probe = Key()
    private val hits = object : LinkedHashMap<Key, java.lang.ref.WeakReference<Bitmap>>(128, 0.75f, true) {
        override fun removeEldestEntry(eldest: MutableMap.MutableEntry<Key, java.lang.ref.WeakReference<Bitmap>>?) = size > MAX_HITS
    }
    /** Balde que o motor ainda não tinha → geração em que foi pedido (não repergunta até ela mudar). */
    private val misses = HashMap<Key, Int>()
    private val aspects = LongSparseArray<Float>()

    /**
     * Largura/altura da miniatura da camada (16:9 até a primeira chegar). Pela
     * DONA ([ThumbnailCache.ownerOf]): o pedaço de um corte usa a medida do
     * original, senão os ladrilhos dele teriam outra largura e outros baldes.
     */
    fun aspect(cache: ThumbnailCache, layer: Long, group: Long = 0L): Float =
        aspects.get(if (group == 0L) cache.ownerOf(layer) else innerKey(group, layer)) ?: DEFAULT_ASPECT

    fun get(cache: ThumbnailCache, layer: Long, bucket: Int, timelineFrame: Int, heightPx: Int, generation: Int, group: Long = 0L): Bitmap? {
        if (cacheEpoch != cache.epoch) { releaseImages(); cacheEpoch = cache.epoch }
        // Os dois lados de um corte dividem a chave (mesma mídia, mesma origem).
        // 0.5.3: camada de dentro de um grupo aberto — o grupo entra na chave (ids se repetem).
        val owner = if (group == 0L) cache.ownerOf(layer) else innerKey(group, layer)
        probe.set(owner, bucket, heightPx)
        hits[probe]?.get()?.let { return it }
        val missed = misses[probe]
        if (missed != null && missed == generation) return null
        if (budget <= 0) {
            starved = true
            return null
        }
        budget--
        val bmp = cache.get(layer, timelineFrame, heightPx, group)
        val key = probe.copy()
        if (bmp == null) {
            if (misses.size > MAX_MISSES) misses.clear()
            misses[key] = generation
            return null
        }
        misses.remove(key)
        hits[key] = java.lang.ref.WeakReference(bmp)
        if (aspects.get(owner) == null && bmp.height > 0) {
            aspects.put(owner, (bmp.width.toFloat() / bmp.height).coerceIn(MIN_ASPECT, MAX_ASPECT))
        }
        return bmp
    }

    private companion object {
        /** Chave da tira de uma camada de dentro: o grupo misturado ao id (as duas tabelas de ids se repetem). */
        fun innerKey(group: Long, layer: Long): Long = layer xor (group * -0x61c8864680b583ebL) xor Long.MIN_VALUE
        const val MAX_HITS = 240
        const val MAX_MISSES = 512
        const val DEFAULT_ASPECT = 16f / 9f
        const val MIN_ASPECT = 0.3f
        const val MAX_ASPECT = 4f
    }
}

/** Quem responde a waveform (o store; nos testes, um falso). */
internal fun interface WaveSource {
    fun query(layer: Long, startFrame: Double, framesPerBucket: Double, count: Int, out: java.nio.ByteBuffer): Int
}

/**
 * Waveform da timeline guardada por linha em grade fixa do tempo
 * ([WaveGrid]), numa janela maior que a tela (fase 8D). Antes cada linha de
 * áudio/vídeo visível perguntava ao motor A CADA QUADRO (tocando, rolando) —
 * travando o modelo do motor, que o quadro do preview segura enquanto
 * prepara. Agora pergunta quando a vista sai da janela, o degrau de zoom
 * muda, o modelo muda ou chega pedaço novo da waveform.
 */
internal class WaveStrip(private val capacity: Int) {
    class Entry(capacity: Int) {
        var model: Any? = null
        var generation = -1
        var fpb = 0.0
        /** Janela guardada: baldes `[w0, w1)`. */
        var w0 = 0L
        var w1 = 0L
        var count = 0
        val data = ByteArray(capacity)

        fun at(k: Long): Int = if (k < w0 || k >= w0 + count) 0 else data[(k - w0).toInt()].toInt() and 0xFF
    }

    // Poucas linhas de som na tela: busca linear num array (sem encaixotar o id a cada quadro).
    private val ids = LongArray(MAX_ROWS)
    private val entries = arrayOfNulls<Entry>(MAX_ROWS)
    private var used = 0
    private var nextSlot = 0
    private val buf: java.nio.ByteBuffer = java.nio.ByteBuffer.allocateDirect(capacity)
    private val win = LongArray(2)
    /** Perguntas feitas ao motor (telemetria dos testes). */
    var queries = 0
        private set

    /** A entrada da camada com `[first, last]` coberto, pedindo ao motor só se preciso; null = sem som. */
    fun get(
        source: WaveSource, layer: Long, model: Any?, generation: Int,
        fpb: Double, first: Long, last: Long,
    ): Entry? {
        if (last < first || last - first + 1 > capacity) return null
        var e: Entry? = null
        for (i in 0 until used) if (ids[i] == layer) { e = entries[i]; break }
        if (e != null && e.model === model && e.generation == generation && e.fpb == fpb &&
            first >= e.w0 && last < e.w1
        ) {
            return if (e.count > 0) e else null
        }
        if (e == null) {
            val slot = if (used < MAX_ROWS) used++ else nextSlot.also { nextSlot = (nextSlot + 1) % MAX_ROWS }
            e = entries[slot] ?: Entry(capacity).also { entries[slot] = it }
            ids[slot] = layer
        }
        WaveGrid.window(first, last, capacity, win)
        val n = (win[1] - win[0]).toInt()
        queries++
        buf.clear()
        val got = source.query(layer, win[0] * fpb, fpb, n, buf)
        e.model = model
        e.generation = generation
        e.fpb = fpb
        e.w0 = win[0]
        e.w1 = win[1]
        e.count = if (got > 0) minOf(got, n) else 0
        if (e.count > 0) {
            buf.position(0)
            buf.get(e.data, 0, e.count)
        }
        return if (e.count > 0) e else null
    }

    private companion object {
        const val MAX_ROWS = 32
    }
}
