package com.aurea.aurea.effects

import android.graphics.Bitmap
import android.graphics.BitmapFactory
import android.util.LruCache
import androidx.compose.runtime.Composable
import androidx.compose.runtime.compositionLocalOf
import androidx.compose.runtime.key
import androidx.compose.runtime.produceState
import androidx.compose.ui.graphics.ImageBitmap
import androidx.compose.ui.graphics.asAndroidBitmap
import androidx.compose.ui.graphics.asImageBitmap
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.delay
import kotlinx.coroutines.sync.Mutex
import kotlinx.coroutines.sync.withLock
import kotlinx.coroutines.withContext
import java.io.File

// =============================================================================
//  AS PRÉVIAS DOS EFEITOS (Fase 7.3 §13–§15, §57; Fase 8I §59–63).
//
//  Cada efeito mostra o que ele FAZ, numa imagem. A prévia é o efeito real
//  rodando sobre a foto do app (assets/previa_efeitos.jpg) — não um desenho
//  genérico por categoria.
//
//  1.2.2: os efeitos do app vêm com a miniatura PRONTA (assets/effect-previews,
//  feita por tools/bake_effect_previews.py com este mesmo motor). Só plugin e
//  efeito sem miniatura passam pelo caminho abaixo.
//
//  Quatro regras que a infraestrutura tem de cumprir:
//
//   1. NADA BLOQUEIA A LISTA. O navegador abre com a cartela genérica na tela;
//      a prévia entra quando fica pronta. Nenhuma geração no main thread.
//   2. SÓ O QUE ESTÁ NA TELA, UMA DE CADA VEZ. Cada cartão pede a sua ao entrar
//      na tela (produceState); o motor renderiza UMA prévia por vez numa fila
//      própria (limitedParallelism(1)) — antes eram até N núcleos do
//      Dispatchers.Default presos esperando o mesmo mutex de render do motor.
//      Cartão que saiu da tela antes da vez dele é cancelado sem custo.
//   3. NADA RECOMPUTA. Memória (LruCache por bytes) e disco
//      (`cache/motor/previas/<versão>/<tipo>@<l>x<a>.webp`; WebP 90 — é foto,
//      PNG seria várias vezes maior em disco). A versão é a da
//      instalação do app: app atualizado (efeito ou foto novos) → pasta nova,
//      a antiga é apagada. Da segunda abertura do navegador em diante, nenhuma
//      prévia volta à GPU (nem compila o pipeline do efeito).
//   4. FALHOU? MOSTRA A CARTELA. Efeito temporal, ou sem GPU, cai na cartela
//      genérica com o ícone da categoria — nunca num buraco.
// =============================================================================

/** Onde a prévia pronta de um efeito fica guardada. */
class EffectPreviewStore(
    cacheDir: File,
    private val version: String,
    /** Miniatura que já vem no app (assets/effect-previews), pelo id do efeito. */
    private val baked: ((typeId: Int) -> ImageBitmap?)? = null,
    private val render: (typeId: Int, width: Int, height: Int) -> ImageBitmap?,
    renderSequence: ((typeId: Int, width: Int, height: Int, frames: Int, scene: Int) -> EffectSequenceResult)? = null,
) : com.aurea.aurea.engine.TrimmableImageCache {
    init { com.aurea.aurea.engine.UiImageCaches.register(this) }
    override fun releaseImages() = trimMemory()

    private val root = File(cacheDir, "previas")
    private val dir = File(root, version)
    @Volatile private var dirReady = false
    @Volatile private var trimEpoch = 0L

    /** As prévias ANIMADAS (ficha do efeito), na mesma pasta versionada. */
    val animated: EffectAnimatedPreviewStore? = renderSequence?.let { r ->
        EffectAnimatedPreviewStore({ ensureDir(); dir }, r)
    }

    /** Em memória: por BYTES, não por número — 128 prévias de 256² são 32 MB. */
    private val memory = object : LruCache<String, ImageBitmap>(MAX_MEMORY_BYTES) {
        override fun sizeOf(key: String, value: ImageBitmap) = value.width * value.height * 4
    }

    /** O que já está pronto agora, sem gerar nada. */
    fun peek(typeId: Int, width: Int, height: Int): ImageBitmap? = memory.get(key(typeId, width, height))

    /**
     * A prévia do efeito: memória → disco → GPU. Disco e GPU FORA do main
     * thread; a GPU numa fila de um só.
     */
    suspend fun load(typeId: Int, width: Int, height: Int, generate: Boolean = true): ImageBitmap? {
        val k = key(typeId, width, height)
        memory.get(k)?.let { return it }
        val epoch = trimEpoch
        // 1.2.2: compilar o shader de cada efeito só para o cartão derrubava o app
        // por falta de memória (a maior causa de queda da 1.2.0). Os efeitos do
        // app já vêm com a miniatura; a GPU fica para os plugins.
        baked?.let { b -> withContext(EffectPreviewDisk) { runCatching { b(typeId) }.getOrNull() } }
            ?.let { if (epoch == trimEpoch) memory.put(k, it); return it }
        val file = File(dir, "$k.webp")
        withContext(EffectPreviewDisk) { readPng(file) }?.let { if (epoch == trimEpoch) memory.put(k, it); return it }
        if (!generate) return null
        val bmp = EffectPreviewGpuGate.withLock {
            val made = withContext(EffectPreviewGpu) {
                // Outro cartão com o mesmo efeito pode ter gerado enquanto este esperava.
                if (epoch != trimEpoch) null else memory.get(k) ?: try { render(typeId, width, height) }
                    catch (_: OutOfMemoryError) { trimMemory(); null }
            }
            // 1.2.0.1: cada prévia segura o mutex de render do motor (e pode
            // compilar o pipeline do efeito). Em fila corrida, o preview do
            // editor não pegava a GPU entre uma e outra e a tela engasgava.
            delay(EFFECT_PREVIEW_GPU_BREATH_MS)
            made
        } ?: return null
        if (epoch == trimEpoch) memory.put(k, bmp)
        withContext(EffectPreviewDisk) { writePng(file, bmp) }
        return bmp
    }

    /** Quantas prévias já estão em memória (o painel de desempenho mostra). */
    fun residentCount(): Int = memory.size()

    /** Pressão de memória (Fase 8B): solta as prévias em memória; refeitas sob demanda. */
    fun trimMemory() { trimEpoch++; memory.evictAll(); animated?.trimMemory() }

    /** "Limpar cache" (main thread): renomeia na hora, apaga em segundo plano. */
    fun clear() {
        memory.evictAll()
        animated?.trimMemory()
        dirReady = false
        val trash = File(root.parentFile, "previas.apagar.${System.nanoTime()}")
        if (root.renameTo(trash)) kotlin.concurrent.thread(name = "aurea-previas-limpar") { trash.deleteRecursively() }
    }

    /** Cria a pasta da versão e apaga as de versões antigas (uma vez, no disco). */
    private fun ensureDir() {
        if (dirReady) return
        root.listFiles()?.forEach { if (it.name != version) it.deleteRecursively() }
        dir.mkdirs()
        dirReady = true
    }

    private fun readPng(file: File): ImageBitmap? {
        ensureDir()
        if (!file.isFile) return null
        return runCatching { BitmapFactory.decodeFile(file.path)?.asImageBitmap() }.getOrNull()
            ?: run { file.delete(); null }   // arquivo estragado: refaz
    }

    private fun writePng(file: File, bmp: ImageBitmap) {
        ensureDir()
        val tmp = File(file.path + ".tmp")
        runCatching {
            tmp.outputStream().use { bmp.asAndroidBitmap().compress(WEBP_LOSSY, 90, it) }
            if (!tmp.renameTo(file)) tmp.delete()
        }.onFailure { tmp.delete() }   // disco cheio: só não guarda
    }

    private fun key(typeId: Int, width: Int, height: Int) = "$typeId@${width}x$height"

    private companion object {
        /** 16 MB; 8 MB na classe de memória LOW (aparelhos de até ~4 GB). */
        val MAX_MEMORY_BYTES = com.aurea.aurea.engine.DeviceMemoryClass.effectPreviewCacheBytes(
            com.aurea.aurea.engine.DeviceMemoryClass.low)
        /** WebP com perda: o nome novo existe a partir do Android 11. */
        @Suppress("DEPRECATION")
        val WEBP_LOSSY: Bitmap.CompressFormat =
            if (android.os.Build.VERSION.SDK_INT >= 30) Bitmap.CompressFormat.WEBP_LOSSY else Bitmap.CompressFormat.WEBP
    }
}

/**
 * O motor serializa o render: mais de uma aqui só prende threads. A mesma fila
 * para a prévia parada e para a animada (EffectAnimatedPreview.kt).
 */
@OptIn(kotlinx.coroutines.ExperimentalCoroutinesApi::class)
internal val EffectPreviewGpu = Dispatchers.Default.limitedParallelism(1)
/** A vez de cada prévia na GPU, com uma pausa depois (EFFECT_PREVIEW_GPU_BREATH_MS). */
internal val EffectPreviewGpuGate = Mutex()
internal const val EFFECT_PREVIEW_GPU_BREATH_MS = 40L
@OptIn(kotlinx.coroutines.ExperimentalCoroutinesApi::class)
internal val EffectPreviewDisk = Dispatchers.IO.limitedParallelism(2)

/**
 * A prévia de um efeito como estado do Compose.
 *
 * Devolve `null` enquanto ela não existe — e quem chama DESENHA a cartela
 * genérica nesse caso. É por isso que a lista nunca "pisca vazia": o cartão
 * tem sempre algo para mostrar.
 */
data class EffectPreviewResult(val image: ImageBitmap? = null, val loading: Boolean = false)

internal val LocalFxThumbnailWork = compositionLocalOf { true }

@Composable
fun rememberEffectPreviewState(
    store: EffectPreviewStore?,
    effectTypeId: Int,
    width: Int,
    height: Int,
    generate: Boolean = true,
    active: Boolean = true,
): EffectPreviewResult {
    if (store == null) return EffectPreviewResult()
    return key(store, effectTypeId, width, height) {
        val cached = store.peek(effectTypeId, width, height)
        produceState(EffectPreviewResult(cached, cached == null && generate), active, generate) {
            if (!active || value.image != null) return@produceState
            // Espera o cartão ficar na tela com a lista parada: rolando, nenhum
            // pede a GPU (1.2.0.1: 150 ms deixava a rolagem rápida gerar dezenas).
            delay(300)
            value = EffectPreviewResult(store.load(effectTypeId, width, height, generate))
        }.value
    }
}

@Composable
fun rememberEffectPreview(
    store: EffectPreviewStore?,
    effectTypeId: Int,
    width: Int,
    height: Int,
): ImageBitmap? {
    return rememberEffectPreviewState(store, effectTypeId, width, height).image
}
