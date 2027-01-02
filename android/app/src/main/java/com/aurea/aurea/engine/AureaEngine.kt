package com.aurea.aurea.engine

import android.content.Context
import android.net.Uri
import android.view.Surface
import java.nio.ByteBuffer

/**
 * A fronteira com o motor C++.
 *
 * REGRA DESTA CLASSE: ela é a ÚNICA porta para o motor. Nenhum outro arquivo
 * Kotlin declara `external fun`.
 *
 * O PREVIEW NÃO PASSA POR AQUI. O motor tem a sua própria thread de render,
 * pacificada pelo vsync do swapchain Vulkan, que desenha direto no `Surface`
 * do `SurfaceView`. A UI só:
 *
 *   1. envia comandos POD em lote ([submitCommands]);
 *   2. lê o estado condensado ([readStatus]) e, no painel DEV, as métricas
 *      ([readPerf]);
 *   3. consulta listas (camadas, efeitos, parâmetros) em buffers diretos.
 *
 * Recomposição do Compose nunca bloqueia o preview, e um preview pesado nunca
 * trava a interface.
 */
class AureaEngine private constructor() {

    companion object {
        /** [saveProjectIfDirty]: o projeto já estava gravado, nada foi escrito. */
        const val SAVE_CLEAN = -1

        /** Floats por animador de camada (Engine::kLayerAnimFloats; 32..45 = a onda, 0.5.0). */
        const val LAYER_ANIM_FLOATS = 48

        /** [missingEffectSource] (Engine::kMissingEffect*): não ausente, efeito do Aurea, plugin. */
        const val MISSING_NONE = 0
        const val MISSING_BUILTIN = 1
        const val MISSING_PLUGIN = 2

        /**
         * Pasta padrão dos plugins de efeito: `files/plugins`, irmã da pasta de
         * projetos (`files/projetos`) que o app passa como `documentsDir`.
         */
        @JvmStatic
        fun defaultPluginDir(documentsDir: String): String {
            val docs = java.io.File(documentsDir)
            return java.io.File(docs.parentFile ?: docs, "plugins").absolutePath
        }

        /** Códigos de `Errc` (core/Result.hpp, com `static_assert` lá). */
        const val ERR_NOT_IMPLEMENTED = 7
        const val ERR_SHUTTING_DOWN = 27
        const val ERR_BUSY = 32

        /** Tamanho de um `Command` no C++ (`static_assert` do lado nativo). */
        const val COMMAND_SIZE_BYTES = 128

        /** Lote K: modos de [setKeyTemporalMode] (Engine::kKeyMode*). */
        const val KEY_MODE_BEZIER = 0
        const val KEY_MODE_AUTO = 1
        const val KEY_MODE_CONTINUOUS = 2
        const val KEY_MODE_ROVE_ON = 3
        const val KEY_MODE_ROVE_OFF = 4
        /** Bits de Keyframe::flags (Curve.hpp), como [queryKeyFlags] devolve. */
        const val KEY_FLAG_AUTO = 1
        const val KEY_FLAG_CONTINUOUS = 2
        const val KEY_FLAG_ROVING = 4

        /** `MemoryClass::_Count` do C++ (MemoryManager.hpp). */
        const val MEMORY_CLASSES = 11
        /** Índices de MemoryClass usados na tela Armazenamento. */
        const val MEM_THUMBNAILS = 0
        const val MEM_WAVEFORMS = 1
        const val MEM_DECODED_FRAMES = 3

        /** Capacidade do lote. 4096 comandos = 512 KB, o pior caso de um gesto. */
        const val MAX_COMMANDS_PER_FRAME = 4096

        /** Blob de strings por lote (nomes, conteúdo de texto). */
        const val STRING_BLOB_BYTES = 64 * 1024

        @Volatile
        private var appContext: Context? = null

        init {
            System.loadLibrary("aurea")
        }

        fun create(context: Context): AureaEngine {
            appContext = context.applicationContext
            val engine = AureaEngine()
            // AureaHyper: modelos sob demanda (GFPGAN) ficam em files/hyper-models.
            runCatching { nativeHyperSetModelDirectory(java.io.File(context.filesDir, "hyper-models").apply { mkdirs() }.absolutePath) }
            return engine
        }

        /** AureaHyper: o modelo sob demanda que cada pasta guarda (hyper/HyperNeural.hpp). */
        /**
         * Chave do conteúdo (MediaStorage) de um descritor aberto, sem gravar nada:
         * [hash, bytes]; null = ilegível. O descritor continua de quem chamou.
         */
        @JvmStatic external fun nativeContentKeyFd(fd: Int): LongArray?

        /**
         * 1.2.5 Lixeira de projetos (motor: project/ProjectTrash.hpp). Não precisa do
         * motor ligado (só arquivos). Entrada = 9 campos: id, pasta, .aurea, caminho
         * original, miniatura, sidecar, apagado (s), expira (s), bytes.
         */
        @JvmStatic external fun nativeTrashMove(project: String, thumbs: String, trash: String, nowSeconds: Long): Array<String>?
        @JvmStatic external fun nativeTrashList(trash: String): Array<String>?
        /** O `.aurea` restaurado (nome livre ao lado se outro já usa o nome); null = falhou. */
        @JvmStatic external fun nativeTrashRestore(trash: String, id: String, thumbs: String): String?
        /** Apaga a entrada de vez: bytes liberados; -1 = falhou. */
        @JvmStatic external fun nativeTrashRemove(trash: String, id: String): Long

        /**
         * 1.0.2 "importar só o trecho cortado" (motor: media/MediaCut.hpp). Remuxa
         * [inUs, outUs] (com folga) de [source] para [directory], reaproveitando um
         * trecho do mesmo [originRef] que já cubra o corte. Bloqueia (pode levar
         * segundos): fora da main. null = o arquivo inteiro tem de ser copiado.
         */
        fun importTrimmedMedia(source: String, directory: String, originRef: String, extension: String,
                               inUs: Long, outUs: Long): TrimmedMedia? {
            val r = runCatching { nativeImportTrimmedMedia(source, directory, originRef, extension, inUs, outUs) }.getOrNull()
            if (r == null || r.size < 6 || r[0].isEmpty()) return null
            return TrimmedMedia(r[0], r[1].toLongOrNull() ?: return null, r[2].toLongOrNull() ?: 0L,
                r[3].toLongOrNull() ?: 0L, r[4].toLongOrNull() ?: 0L, r[5] == "1")
        }

        @JvmStatic external fun nativeImportTrimmedMedia(source: String, directory: String, originRef: String,
                                                                  extension: String, inUs: Long, outUs: Long): Array<String>?

        @JvmStatic external fun nativeHyperSetModelDirectory(path: String)

        @JvmStatic external fun nativeDetectIllustratedPose(
            rgba: ByteBuffer, width: Int, height: Int, stride: Int, modelPrefix: String,
        ): FloatArray?
        /** Classificação de acesso dos efeitos, compartilhada com o iOS no motor. */
        @JvmStatic external fun nativeEffectRequiresHyper(typeId: Int): Boolean
        /** 1.0.2: opção paga de um efeito grátis (Retime óptico › Neural (IA)); só o AureaHyper libera. */
        @JvmStatic external fun nativeEffectOptionRequiresHyper(typeId: Int, paramIndex: Int, value: Float): Boolean
        /** Política compartilhada de acesso ao Texto 3D (hyper::text3d_requires_access). */
        @JvmStatic external fun nativeText3dRequiresHyper(): Boolean
        /** 16/11/2026: a assinatura avulsa que libera o efeito pago (null = grátis ou só AureaHyper). */
        @JvmStatic external fun nativeEffectProductId(typeId: Int): String?
        /** A assinatura avulsa do Texto 3D (hyper::text3d_product_id). */
        @JvmStatic external fun nativeText3dProductId(): String
        /** A assinatura que libera tudo (hyper::kHyperSubscriptionId). */
        @JvmStatic external fun nativeHyperSubscriptionId(): String
        /** Tudo o que o app reconhece (restaurar): os 3 planos do AureaHyper, depois cada avulso legado (hyper::subscription_product_ids). */
        @JvmStatic external fun nativeSubscriptionProductIds(): Array<String>?
        /** 1.0.9: os planos do AureaHyper à venda, na ordem da tela: semanal, mensal, anual (hyper::hyper_plans_on_sale). */
        @JvmStatic external fun nativeHyperPlansOnSale(): Array<String>?
        /** 1.0.9: "economize N%" do anual contra um ano do plano curto mais barato (micros da loja; 0 = sem selo). */
        @JvmStatic external fun nativeHyperAnnualSavingsPercent(weeklyMicros: Long, monthlyMicros: Long, annualMicros: Long): Int
        /** A regra única de acesso (hyper::has_access); [itemProduct] null = item só do AureaHyper. */
        @JvmStatic external fun nativeHasPaidAccess(owned: Array<String>, itemProduct: String?): Boolean
        /** [detector de rostos registrado, modelo de rostos (gfpgan-v1.4) presente]. */
        @JvmStatic external fun nativeHyperFaceStatus(): BooleanArray?

        /**
         * Chamado pelo motor (threads nativas) para abrir uma URI `content://`
         * de vídeo. Devolve um descritor que passa a ser do motor, ou -1.
         *
         * É o que permite reabrir o vídeo de um projeto salvo: o asset guarda a
         * URI, e cada decoder pede um descritor novo quando precisa.
         */
        @JvmStatic
        fun openContentFd(uri: String): Int {
            val content = Uri.parse(uri)
            if (content.scheme != "content" || content.authority.isNullOrBlank()) return -1
            return try {
                appContext?.contentResolver?.openFileDescriptor(content, "r")?.use { it.detachFd() } ?: -1
            } catch (e: Exception) {
                android.util.Log.w("AureaEngine", "openContentFd falhou: ${e.javaClass.simpleName}")
                -1
            }
        }

        /**
         * Chamado pelo motor ao reabrir um projeto com imagens: decodifica a
         * origem (URI `content://` ou caminho) em RGBA8 com alfa reto. Resposta:
         * 12 bytes (largura, altura, orientação EXIF em u32 little-endian) +
         * pixels CRUS (quem gira é o motor); null se falhar.
         */
        @JvmStatic
        fun decodeImage(source: String): ByteArray? {
            val ctx = appContext ?: return null
            // Caminho solto (mídia restaurada de um arquivo do projeto) vira file://.
            val uri = if (source.startsWith("/")) Uri.fromFile(java.io.File(source)) else Uri.parse(source)
            when (uri.scheme) {
                "content" -> if (uri.authority.isNullOrBlank()) return null
                "file" -> if (!uri.authority.isNullOrEmpty() || uri.path?.startsWith("/") != true) return null
                else -> return null
            }
            val orientation = exifOrientation(ctx, uri)
            val bmp = decodeBitmapRgba(ctx, uri) ?: return null
            return try {
                val w = bmp.width
                val h = bmp.height
                val out = ByteArray(12 + w * h * 4)
                val header = java.nio.ByteBuffer.wrap(out, 0, 12).order(java.nio.ByteOrder.LITTLE_ENDIAN)
                header.putInt(w).putInt(h).putInt(orientation)
                bmp.copyPixelsToBuffer(java.nio.ByteBuffer.wrap(out, 12, w * h * 4))
                out
            } catch (_: Exception) {
                null
            } catch (_: OutOfMemoryError) {
                null
            } finally { bmp.recycle() }
        }

        /**
         * Orientação EXIF 1..8 do arquivo (1 = normal ou sem EXIF). O
         * BitmapFactory entrega os pixels crus; sem isto o retrato do celular
         * entrava deitado. PNG/WebP/HEIF sem EXIF dão 1.
         */
        fun exifOrientation(ctx: Context, uri: Uri): Int = try {
            ctx.contentResolver.openInputStream(uri)?.use {
                android.media.ExifInterface(it).getAttributeInt(
                    android.media.ExifInterface.TAG_ORIENTATION, android.media.ExifInterface.ORIENTATION_NORMAL)
            }?.takeIf { it in 1..8 } ?: 1
        } catch (_: Throwable) {
            1
        }

        /** Stable straight-alpha asset dimensions; reject if temporary copies cannot fit safely. */
        fun decodeBitmapRgba(ctx: Context, uri: Uri, maxDimension: Int = 4096): android.graphics.Bitmap? = try {
            val cr = ctx.contentResolver
            val bounds = android.graphics.BitmapFactory.Options().apply { inJustDecodeBounds = true }
            cr.openInputStream(uri)?.use { android.graphics.BitmapFactory.decodeStream(it, null, bounds) }
            val sample = ImageMemoryPolicy.decodeSample(bounds.outWidth, bounds.outHeight, maxDimension.coerceAtMost(4096),
                available = ImageMemoryPolicy::availablePixels, reclaim = { Runtime.getRuntime().gc() })
            if (sample == null) null else {
                val opts = android.graphics.BitmapFactory.Options().apply {
                    inSampleSize = sample
                    inPreferredConfig = android.graphics.Bitmap.Config.ARGB_8888
                    inPremultiplied = false
                    // O motor quer sRGB: sem isto uma foto Display P3 / Adobe RGB
                    // (ICC) chegava com os números do outro espaço e desbotava.
                    inPreferredColorSpace = android.graphics.ColorSpace.get(android.graphics.ColorSpace.Named.SRGB)
                }
                val decoded = cr.openInputStream(uri)?.use { android.graphics.BitmapFactory.decodeStream(it, null, opts) }
                // HEIF 10 bits (RGBA_1010102), PNG 16 bits/HDR (RGBA_F16) ou
                // HARDWARE ignoram o pedido de ARGB_8888 em alguns aparelhos: o
                // copyPixelsToBuffer de w*h*4 estourava ou entregava cor errada.
                if (decoded == null || decoded.config == android.graphics.Bitmap.Config.ARGB_8888) decoded
                else decoded.copy(android.graphics.Bitmap.Config.ARGB_8888, false).also { decoded.recycle() }
            }
        } catch (e: Throwable) {
            android.util.Log.w("AureaEngine", "decodeBitmapRgba falhou: ${e.javaClass.simpleName}")
            null
        }

        @JvmStatic external fun nativeCreate(): Long
        @JvmStatic external fun nativeBgRemoveNativeAvailable(): Boolean
        @JvmStatic external fun nativeImageEnhanceAvailable(): Boolean
        /** Shared limits for a proportional 2D/3D pinch; no render/model lock. */
        @JvmStatic external fun clampPinchFactor(factor: Float, x: Float, y: Float, z: Float, threeD: Boolean): Float
        /** Pinça 3D: limite com a regra de profundidade do motor (Z de conteúdo acompanha X). */
        @JvmStatic external fun clampPinchFactor3D(kind: Int, factor: Float, x: Float, y: Float, z: Float): Float
        /** Escala 3D de gesto já no formato gravado; [axis] 0..2 eixo, 3 uniforme, 4 ajustar (GestureMath.hpp). */
        @JvmStatic external fun gestureScale3D(kind: Int, x: Float, y: Float, z: Float, axis: Int, factor: Float): FloatArray
        /** Trackball (core/Trackball.hpp): 27 argumentos → Euler XYZ + Q acumulado (7), ou vazio. */
        @JvmStatic external fun trackballDrag(args: FloatArray): FloatArray
        /** Parte do trackball sob o dedo: 0..2 anel X/Y/Z, 3 anel da vista, 4 esfera, −1 nada. */
        @JvmStatic external fun trackballHit(axes: FloatArray, x: Float, y: Float, radius: Float, tolerance: Float): Int
        @JvmStatic external fun fitCanvas(values: FloatArray, fill: Boolean): FloatArray
        // Omega aparência (área 05): contas puras do motor (core/SnapMath.hpp, core/ColorCode.hpp),
        // as mesmas do iOS.
        /** Ímã grudento: [valor, índice do alvo em que parou ou −1]. `targets` crescentes. */
        @JvmStatic external fun snapValueFromFinger(targets: FloatArray, plateau: Float, finger: Float): FloatArray
        /** Ponto de partida do gesto no eixo do dedo (meio do patamar se o valor já está num alvo). */
        @JvmStatic external fun snapFingerFromValue(targets: FloatArray, plateau: Float, value: Float): Float
        /** Roda de rotação: [ângulo com o ímã de 45° (zona 2°), 1 se grudou]. */
        @JvmStatic external fun dialSnap(accumDeg: Float): FloatArray
        /** Anel de matiz: [matiz com o ímã de 60°, 1 se grudou]. */
        @JvmStatic external fun hueSnap(hueDeg: Float): FloatArray
        /** Toque no anel: continua da matiz atual ou salta para o múltiplo de 60° (> 45° de distância). */
        @JvmStatic external fun hueTouchStart(currentDeg: Float, touchDeg: Float): Float
        /** Aceleração opcional do trackpad para a velocidade amortecida (px/s). */
        @JvmStatic external fun padAcceleration(smoothedSpeed: Float): Float
        /** Toque-empurrão: 0 nada, 1 esquerda, 2 cima, 3 direita, 4 baixo. */
        @JvmStatic external fun nudgeSide(x: Float, y: Float, width: Float, height: Float): Int
        /** Código de cor colado → RGBA 0..1, ou null se não for cor. */
        @JvmStatic external fun parseColorCode(text: String): FloatArray?
        /** "#RRGGBB" (ou "#RRGGBBAA" com alfa e [withAlpha]). */
        @JvmStatic external fun formatColorCode(r: Float, g: Float, b: Float, a: Float, withAlpha: Boolean): String
        /** Texto escuro por cima da cor (luminância > ½ ou alfa < ½). */
        @JvmStatic external fun colorWantsDarkText(r: Float, g: Float, b: Float, a: Float): Boolean
        @JvmStatic external fun previewGestureValue(basis: FloatArray, dx: Float, dy: Float, rotate: Boolean): FloatArray
        @JvmStatic external fun nativeDestroy(handle: Long)

        /**
         * O trecho de curva amostrado pelo MOTOR (`sample_keyframe_ease`,
         * animation/Curve.hpp): [out] recebe valores em t = i/(n−1). É o que o
         * editor de curva desenha. Devolve quantos escreveu (0 = inválido).
         */
        @JvmStatic external fun nativeSampleEase(interp: Int, x1: Float, y1: Float, x2: Float, y2: Float, power: Int, out: FloatArray): Int
        @JvmStatic external fun nativeTemporalEase(toHandles: Boolean, a: Float, b: Float, c: Float, d: Float, seconds: Float, delta: Float, out: FloatArray): Boolean
        /**
         * Curva LIVRE (animation/FreeEase.hpp). Pontos = [x, y, inX, inY, outX,
         * outY] por ponto. [nativeFreeEaseFromCurve]: uma curva do motor vira
         * pontos editáveis; [nativeSampleFreeEase]: o motor amostra (o gráfico
         * desenha isto); [nativeFreeEaseInsert]/[nativeFreeEaseRemove]: pôr um
         * ponto em cima da curva (sem mudar a forma) / tirar um ponto do meio.
         * Nulo/0 = pedido inválido.
         */
        @JvmStatic external fun nativeFreeEaseFromCurve(interp: Int, x1: Float, y1: Float, x2: Float, y2: Float, power: Int): FloatArray?
        @JvmStatic external fun nativeSampleFreeEase(points: FloatArray, out: FloatArray): Int
        @JvmStatic external fun nativeFreeEaseInsert(points: FloatArray, x: Float): FloatArray?
        @JvmStatic external fun nativeFreeEaseRemove(points: FloatArray, index: Int): FloatArray?
        /** Quantos ciclos (vaivéns) a curva tem, e a mesma curva com outra quantidade (aceita fração). */
        @JvmStatic external fun nativeFreeEaseCycles(points: FloatArray): Int
        @JvmStatic external fun nativeFreeEaseWithCycles(points: FloatArray, cycles: Float): FloatArray?
        @JvmStatic external fun nativeSpeedGraphTangent(handles: FloatArray, incoming: Boolean, power: Int,
            base: Float, fraction: Float, velocity: Float, editing: Boolean): FloatArray?
        /** Taxa de vídeo (bps) que o export usaria: a regra do motor (BitratePolicy). `quality` 0/1/2. */
        @JvmStatic external fun nativeExportBitrateBps(width: Int, height: Int, fps: Double, codec: Int, quality: Int, customMbps: Int): Long
        /**
         * Omega adicionar (área 08, P1-8): fps da exportação Baixo (0) | Reduzido (1) |
         * Cheio (2), em CENTÉSIMOS de fps (export_fps_option, ExportRules.hpp): 30 fps
         * → 750 / 1500 / 3000. Truncado, sem mínimo (a regra da referência).
         */
        @JvmStatic external fun nativeExportFpsOption(fps100: Int, option: Int): Int
        /**
         * O degrau do encoder de vídeo que o último export usou (escada do motor:
         * "surface:…", "buffer:…", "legacy:…", "software:…", com os que falharam
         * antes). Para o diagnóstico do relato de bug; vazio = nenhum export ainda.
         */
        @JvmStatic external fun nativeLastExportEncoderPath(): String
        /**
         * 0.5.3 (P2-1): a memória da escada de encoders entre aberturas do app
         * (o degrau que falhou e o que deu certo neste aparelho). [identity] =
         * aparelho + versão do sistema + versão do app: outra identidade começa do zero.
         */
        @JvmStatic external fun nativeConfigureExportRungMemory(path: String, identity: String)
        /** O que essa memória guarda, uma nota por linha (relato local do export). */
        @JvmStatic external fun nativeExportRungMemory(): String
        /**
         * A escada de tentativas do export (export/ExportAttempts.hpp no motor):
         * o próximo degrau depois de uma falha. 0 = nada mais ajuda;
         * [EXPORT_ATTEMPT_WAIT] = esperar e refazer o mesmo degrau.
         */
        @JvmStatic external fun nativeExportNextAttempt(attempt: Int, code: Int, failure: Int, stalled: Boolean, tooLong: Boolean,
                                                        shortSide: Int, fps: Double, hevc: Boolean, upscale: Boolean): Int
        /** O lado menor que o degrau exporta (`requested` 0 = o da composição). */
        @JvmStatic external fun nativeExportAttemptShortSide(attempt: Int, requested: Int): Int
        /** Teto de motion blur do degrau (0 = o do projeto; 1 = sem desfoque). */
        @JvmStatic external fun nativeExportAttemptBlurCap(attempt: Int): Int
        /** Teto de fps do degrau (0 = o pedido). */
        @JvmStatic external fun nativeExportAttemptFpsCap(attempt: Int): Double
        /** kExportAttemptWait: refazer o mesmo degrau depois de esperar. */
        const val EXPORT_ATTEMPT_WAIT = 0x100
        /** kExportAttemptBusyRetries. */
        const val EXPORT_ATTEMPT_BUSY_RETRIES = 2
        /** kExportAttemptMax: o último degrau da escada. */
        const val EXPORT_ATTEMPT_MAX = 6
    }

    /** Identificador opaco do JNI. Só 0 indica contexto ausente. */
    private var nativeHandle: Long = nativeCreate()
    private val nativeWork = NativeWorkGate()

    private val commandBuffer: ByteBuffer = directBuffer(MAX_COMMANDS_PER_FRAME * COMMAND_SIZE_BYTES)
    private val stringBuffer: ByteBuffer = directBuffer(STRING_BLOB_BYTES)

    private var stringWriteOffset = 0
    private var commandCount = 0

    // =========================================================================
    // Ciclo de vida
    // =========================================================================

    /**
     * Sobe GPU, renderer e a thread de render. NÃO precisa de superfície: ela
     * chega depois, por [attachSurface]. Pesado (dezenas a centenas de ms na
     * primeira vez, antes do cache de pipeline existir) — fora da thread da UI.
     */
    fun initialize(
        refreshRate: Float,
        cacheDir: String,
        documentsDir: String,
        debug: Boolean,
        probe: LongArray? = null,
        codecs: IntArray? = null,
        /** Pasta dos plugins de efeito. Padrão: `files/plugins` (irmã de `files/projetos`). */
        pluginDir: String = defaultPluginDir(documentsDir),
    ): Boolean = initializeNativeContext(nativeHandle) {
        nativeInitialize(it, refreshRate, cacheDir, documentsDir, debug, probe, codecs, pluginDir)
    }

    // -------------------------------------------------------------------------
    // Plugins de efeito (docs/plugins/README.md). Um plugin acrescenta um efeito
    // à categoria "Plugins" do catálogo (chave `plugin.<id>`). Instalar compila
    // e desenha um quadro de teste: chamar FORA da thread da UI.
    // -------------------------------------------------------------------------

    /** Resultado de [installPlugin]: o id instalado, ou a mensagem de recusa. */
    data class PluginInstallResult(val ok: Boolean, val id: String, val error: String)

    /**
     * Instala um `.aureaplugin` (ZIP com plugin.json) ou um `.fs` (ISF 2.0) do
     * caminho dado (o app copia o arquivo escolhido para o sandbox antes).
     * Mesmo id com versão igual ou mais nova substitui a instalada.
     */
    fun installPlugin(path: String): PluginInstallResult {
        val raw = nativeWork.run("error:motor encerrado") { nativeInstallPlugin(nativeHandle, path) }
        return when {
            raw.startsWith("ok:") -> PluginInstallResult(true, raw.substring(3), "")
            raw.startsWith("error:") -> PluginInstallResult(false, "", raw.substring(6))
            else -> PluginInstallResult(false, "", raw)
        }
    }

    /** O texto cru da ponte: `ok:<id>` ou `error:<mensagem>`. */
    fun installPluginRaw(path: String): String =
        nativeWork.run("error:motor encerrado") { nativeInstallPlugin(nativeHandle, path) }

    /**
     * Plugins instalados em JSON (lista de objetos: id, version, author, kind,
     * category, name/description por idioma, effectKey, effectTypeId, ok,
     * errorCode, error, directory, passCount, testRenderMs, params).
     */
    fun pluginsJson(): String = nativeWork.run("[]") { nativeListPlugins(nativeHandle) }

    /** Desinstala; o efeito sai do catálogo (projetos guardam os valores). */
    fun removePlugin(id: String): Boolean = nativeWork.run(false) { nativeRemovePlugin(nativeHandle, id) }

    /** Formato 3: [modo seguro ligado, ligado sozinho pelas quedas]. */
    fun pluginsSafeMode(): BooleanArray = nativeWork.run(BooleanArray(2)) { nativePluginsSafeMode(nativeHandle) ?: BooleanArray(2) }
    fun setPluginsSafeMode(on: Boolean) = nativeWork.run(Unit) { nativeSetPluginsSafeMode(nativeHandle, on) }
    fun markPluginsHealthy() = nativeWork.run(Unit) { nativeMarkPluginsHealthy(nativeHandle) }

    /** A pasta de plugins em uso pelo motor. */
    fun pluginDirectory(): String = nativeWork.run("") { nativePluginDirectory(nativeHandle) }

    // 0.3.4 plugins: painéis, scripts e APIs (EnginePluginsV2.cpp). As chamadas
    // BLOQUEIAM (o script roda nesta thread): só da thread de plugins com pilha
    // grande (effects/PluginRuntime.kt). Respostas em JSON (docs/plugins/README.md).
    private val pluginEngineGone = "{\"ok\":false,\"value\":null,\"error\":{\"name\":\"Error\",\"message\":\"motor encerrado\",\"text\":\"motor encerrado\"}}"
    /** Liga rede/área de transferência/seletor (effects.PluginHost) ao motor. */
    fun installPluginHost(): Boolean = nativeWork.run(false) { nativeInstallPluginHost(nativeHandle) }
    /** Lê um pacote sem instalar: o que ele pede (folha de consentimento). */
    fun inspectPlugin(path: String): String = nativeWork.run("{\"ok\":false}") { nativeInspectPlugin(nativeHandle, path) }
    // Criar plugin no app (1.2.5, engine/plugins/PluginCreator.hpp): modelos, a
    // prévia ao vivo do rascunho e o empacotador. Relatórios em JSON.
    private val draftEngineGone = "{\"ok\":false,\"code\":\"engine\",\"message\":\"motor encerrado\",\"errors\":[]}"
    fun pluginCreatorInfo(): String = nativeWork.run("{\"templates\":[],\"icons\":[],\"stackable\":[]}") { nativePluginCreatorInfo(nativeHandle) }
    /** Confere o rascunho e desenha a prévia em [out] (RGBA8); [outSize] = largura, altura (0 = sem imagem). */
    fun previewPluginDraft(folder: String, width: Int, height: Int, out: ByteBuffer, outSize: IntArray): String =
        nativeWork.run(draftEngineGone) { nativePreviewPluginDraft(nativeHandle, folder, width, height, out, outSize) }
    fun packPluginDraft(folder: String, outPath: String): String =
        nativeWork.run(draftEngineGone) { nativePackPluginDraft(nativeHandle, folder, outPath) }
    fun setPluginEnabled(id: String, on: Boolean): Boolean = nativeWork.run(false) { nativeSetPluginEnabled(nativeHandle, id, on) }
    /** Permissões concedidas: 1 rede, 2 área de transferência, 4 arquivos. */
    fun setPluginPermissions(id: String, mask: Int): Boolean = nativeWork.run(false) { nativeSetPluginPermissions(nativeHandle, id, mask) }
    fun pluginCall(id: String, function: String, argsJson: String, locale: String): String =
        nativeWork.run(pluginEngineGone) { nativePluginCall(nativeHandle, id, function, argsJson, locale) }
    fun pluginEvent(id: String, control: String, kind: String, valueJson: String, locale: String): String =
        nativeWork.run(pluginEngineGone) { nativePluginEvent(nativeHandle, id, control, kind, valueJson, locale) }
    fun pluginOpenPanel(id: String, panel: String, locale: String): String =
        nativeWork.run(pluginEngineGone) { nativePluginOpenPanel(nativeHandle, id, panel, locale) }
    fun pluginState(id: String): String = nativeWork.run("{}") { nativePluginState(nativeHandle, id) }
    fun pluginConsole(id: String): String = nativeWork.run("[]") { nativePluginConsole(nativeHandle, id) }
    fun pluginClearConsole(id: String) = nativeWork.run(Unit) { nativePluginClearConsole(nativeHandle, id) }
    /** Para a chamada em andamento (qualquer thread). */
    fun pluginCancel(id: String) = nativeWork.run(Unit) { nativePluginCancel(nativeHandle, id) }
    fun pluginReload(id: String) = nativeWork.run(Unit) { nativePluginReload(nativeHandle, id) }
    private external fun nativeInstallPluginHost(handle: Long): Boolean
    private external fun nativeInspectPlugin(handle: Long, path: String): String
    private external fun nativePluginCreatorInfo(handle: Long): String
    private external fun nativePreviewPluginDraft(handle: Long, folder: String, width: Int, height: Int, out: ByteBuffer, outSize: IntArray): String
    private external fun nativePackPluginDraft(handle: Long, folder: String, outPath: String): String
    private external fun nativeSetPluginEnabled(handle: Long, id: String, on: Boolean): Boolean
    private external fun nativeSetPluginPermissions(handle: Long, id: String, mask: Int): Boolean
    private external fun nativePluginCall(handle: Long, id: String, function: String, args: String, locale: String): String
    private external fun nativePluginEvent(handle: Long, id: String, control: String, kind: String, value: String, locale: String): String
    private external fun nativePluginOpenPanel(handle: Long, id: String, panel: String, locale: String): String
    private external fun nativePluginState(handle: Long, id: String): String
    private external fun nativePluginConsole(handle: Long, id: String): String
    private external fun nativePluginClearConsole(handle: Long, id: String)
    private external fun nativePluginCancel(handle: Long, id: String)
    private external fun nativePluginReload(handle: Long, id: String)

    fun startupError(): String = nativeStartupError(nativeHandle)
    private external fun nativeStartupError(handle: Long): String

    /** Static, versioned native metadata; values still use the existing layer queries. */
    fun builtinPropertySchemaJson(): String = nativeBuiltinPropertySchema()
    private external fun nativeBuiltinPropertySchema(): String

    /** Modo seguro de vídeo: planos YUV pela CPU, sem zero-copy na GPU (decoders abertos depois). */
    fun useReadableVideoPlanes() = nativeUseReadableVideoPlanes(nativeHandle)
    private external fun nativeUseReadableVideoPlanes(handle: Long)

    /**
     * O que o motor decidiu para ESTE aparelho, já em números.
     *
     * É o que a tela de Ajustes mostra e o que a folha "Novo projeto" usa para
     * não oferecer uma resolução que o aparelho não exporta. Nulo = motor fora
     * do ar.
     */
    fun deviceReport(): DeviceReport? {
        val out = LongArray(DeviceReport.SLOTS)
        if (!nativeDeviceReport(nativeHandle, out)) return null
        return DeviceReport(out)
    }

    /** "Adreno (TM) 740 · driver 0x…" — o aparelho, não um rótulo genérico. */
    fun deviceSummary(): String = nativeDeviceSummary(nativeHandle) ?: ""

    // --- Proxy de edição ("Otimizar vídeos pesados", 0.2.5) -----------------
    // Política, fila e cache são do motor (PreviewProxyService). Daqui só o
    // modo escolhido, o progresso e a limpeza. Par do AureaEngine.mm.

    /** [ProxyMode]: 0 Automático · 1 Sempre · 2 Desligado. */
    fun setProxyMode(mode: Int) = nativeWork.run(Unit) { nativeSetProxyMode(nativeHandle, mode) }
    /** UI v2 (teste): refino da prévia parada em 100 ms em vez de 250 ms. */
    fun setQuickRefine(on: Boolean) = nativeWork.run(Unit) { nativeSetQuickRefine(nativeHandle, on) }
    /** UI v2: dividir leva a metade da direita ao topo da pilha, com o mesmo nome. Par do iOS. */
    fun setSplitToTop(on: Boolean) = nativeWork.run(Unit) { nativeSetSplitToTop(nativeHandle, on) }
    /** UI v2: a camada nova entra com [seconds] de duração (0 = regra de antes). Par do iOS. */
    fun setNewLayerSeconds(seconds: Float) = nativeWork.run(Unit) { nativeSetNewLayerSeconds(nativeHandle, seconds) }
    fun proxyMode(): Int = nativeWork.run(0) { nativeProxyMode(nativeHandle) }
    /** Pedidos desta sessão de projeto. Nulo = motor fora do ar. */
    fun proxySummary(): ProxySummary? = nativeWork.run<ProxySummary?>(null) {
        val out = LongArray(ProxySummary.SLOTS)
        if (nativeProxySummary(nativeHandle, out)) ProxySummary.decode(out) else null
    }
    /** Proxy do vídeo da camada [layer]. */
    fun proxyStatus(layer: Long): ProxyClipStatus =
        nativeWork.run(ProxyClipStatus.NONE) { ProxyClipStatus.decode(nativeProxyStatus(nativeHandle, layer)) }
    fun regenerateProxy(layer: Long): Boolean = nativeWork.run(false) { nativeRegenerateProxy(nativeHandle, layer) }
    fun cancelProxy(layer: Long): Boolean = nativeWork.run(false) { nativeCancelProxy(nativeHandle, layer) }
    /** Bytes da mídia otimizada (percorre a pasta: chamar fora da main thread). */
    fun proxyCacheBytes(): Long = nativeWork.run(0L) { nativeProxyCacheBytes(nativeHandle) }
    /** Apaga a mídia otimizada; devolve os bytes liberados. O export segue no original. */
    fun clearProxyCache(): Long = nativeWork.run(0L) { nativeClearProxyCache(nativeHandle) }
    private external fun nativeSetProxyMode(handle: Long, mode: Int)
    private external fun nativeSetQuickRefine(handle: Long, on: Boolean)
    private external fun nativeSetSplitToTop(handle: Long, on: Boolean)
    private external fun nativeSetNewLayerSeconds(handle: Long, seconds: Float)
    private external fun nativeProxyMode(handle: Long): Int
    private external fun nativeProxySummary(handle: Long, out: LongArray): Boolean
    private external fun nativeProxyStatus(handle: Long, layer: Long): Int
    private external fun nativeRegenerateProxy(handle: Long, layer: Long): Boolean
    private external fun nativeCancelProxy(handle: Long, layer: Long): Boolean
    private external fun nativeProxyCacheBytes(handle: Long): Long
    private external fun nativeClearProxyCache(handle: Long): Long

    /** Foto de base das prévias de efeito (RGBA8, alfa reto). */
    fun setEffectPreviewSource(rgba: ByteArray, width: Int, height: Int): Boolean =
        nativeWork.run(false) { nativeSetEffectPreviewSource(nativeHandle, rgba, width, height) }

    fun shutdown() = nativeWork.close(cancelOngoing = {
        if (nativeHandle != 0L) {
            nativeCancelModelImport(nativeHandle)
            nativeCancelExport(nativeHandle)
            nativeCancelPreRender(nativeHandle)
            nativeCaptionProgress(nativeHandle, true)
            nativeAutoEditProgress(nativeHandle, true)   // 1.0.8: a edição automática também para
            nativeAreaDeepLightProgress(nativeHandle, true)
            nativeAudioCleanProgress(nativeHandle, true)
        }
    }) { if (nativeHandle != 0L) nativeShutdown(nativeHandle) }

    fun destroy() = nativeWork.close {
        if (nativeHandle != 0L) {
            nativeDestroy(nativeHandle)
            nativeHandle = 0L
        }
    }

    /** App em segundo plano: pausa, devolve os decoders, grava o cache de pipeline. */
    fun suspend() = nativeSuspend(nativeHandle)

    fun resume() = nativeResume(nativeHandle)

    /**
     * Pressão de memória do sistema (Fase 8B): o nível de
     * ComponentCallbacks2.onTrimMemory. O motor solta caches na ordem do spec
     * (miniaturas fora da tela → waveform antiga → quadros sem uso → cache de
     * render → assets 3D sem uso → temporários); o projeto nunca. Devolve os
     * bytes liberados.
     */
    fun trimMemory(level: Int): Long = nativeWork.run(0L) { if (nativeHandle != 0L) nativeTrimMemory(nativeHandle, level) else 0L }
    fun reportMemoryHeadroom(available: Long, critical: Long, lowMemory: Boolean) = nativeWork.run(Unit) {
        if (nativeHandle != 0L) nativeReportMemoryHeadroom(nativeHandle, available, critical, lowMemory)
    }

    /**
     * Uso e orçamento de memória do motor por categoria (MemoryClass):
     * [usado, orçamento] intercalados. null = motor ainda não subiu.
     */
    fun memoryReport(): LongArray? {
        if (nativeHandle == 0L) return null
        val out = LongArray(MEMORY_CLASSES * 2)
        return if (nativeMemoryReport(nativeHandle, out) > 0) out else null
    }
    /** Redesenha o preview mesmo sem mudança (a janela voltou a aparecer). */
    fun invalidate() = nativeInvalidate(nativeHandle)

    // =========================================================================
    // Superfície
    // =========================================================================

    fun attachSurface(surface: Surface, widthPx: Int, heightPx: Int): Boolean =
        nativeAttachSurface(nativeHandle, surface, widthPx, heightPx)

    /** Só volta quando a GPU largou a janela (o Android a destrói logo depois). */
    fun detachSurface() = nativeDetachSurface(nativeHandle)

    fun resizeSurface(widthPx: Int, heightPx: Int) = nativeResizeSurface(nativeHandle, widthPx, heightPx)

    // =========================================================================
    // Comandos
    // =========================================================================

    fun beginCommandBatch() {
        commandCount = 0
        stringWriteOffset = 0
    }

    /** Escreve uma string no blob do lote e devolve o offset, ou -1 se não couber. */
    fun writeString(text: String): Int {
        val bytes = text.toByteArray(Charsets.UTF_8)
        if (stringWriteOffset + bytes.size > STRING_BLOB_BYTES) return -1
        val offset = stringWriteOffset
        stringBuffer.position(offset)
        stringBuffer.put(bytes)
        stringWriteOffset += bytes.size
        return offset
    }

    /** Slot do próximo comando, ou `null` com o lote cheio. Só o [CommandBatch] escreve nele. */
    internal fun reserveCommandSlot(): ByteBuffer? {
        if (commandCount >= MAX_COMMANDS_PER_FRAME) return null
        commandBuffer.limit(commandBuffer.capacity())
        commandBuffer.position(commandCount * COMMAND_SIZE_BYTES)
        return commandBuffer.slice().order(java.nio.ByteOrder.nativeOrder())
    }

    internal fun endCommand() {
        commandCount++
    }

    fun pendingCommandCount(): Int = commandCount

    /** Envia o lote (fila sem trava: nunca bloqueia) e acorda o render. */
    fun submitCommands(): Int {
        if (commandCount == 0) return 0
        val accepted = nativeWork.run(0) { nativeSubmitCommands(
            nativeHandle, commandBuffer, commandCount,
            if (stringWriteOffset > 0) stringBuffer else null, stringWriteOffset,
        ) }
        commandCount = 0
        stringWriteOffset = 0
        return accepted
    }

    // =========================================================================
    // Estado
    // =========================================================================

    fun readStatus(out: ByteBuffer): Boolean = nativeWork.run(false) { nativeReadStatus(nativeHandle, out) }
    fun readTelemetry(out: ByteBuffer): Boolean = nativeReadTelemetry(nativeHandle, out)
    fun readPerf(out: ByteBuffer): Boolean = nativeReadPerf(nativeHandle, out)

    // =========================================================================
    // Consultas
    // =========================================================================

    fun queryLayers(outBuffer: ByteBuffer, capacity: Int, nameBlob: ByteBuffer): Int =
        nativeQueryLayers(nativeHandle, outBuffer, capacity, nameBlob, nameBlob.capacity())

    fun queryKeyframes(layer: Long, outBuffer: ByteBuffer, capacity: Int): Int =
        nativeQueryKeyframes(nativeHandle, layer, outBuffer, capacity)

    /**
     * Keyframes de todas as camadas numa consulta só: `index` recebe 16 bytes
     * por camada (id u64, quantidade u32, reservado) e `rows` as linhas
     * concatenadas. Devolve `(camadas shl 32) or total`; se não coube, nada
     * foi escrito e quem chama cresce os buffers.
     */
    /** [x1, y1, x2, y2, força 1..3] do trecho que sai do keyframe. */
    fun queryKeyframeEasing(layer: Long, property: Int, effect: Int, param: Int, time: Int): FloatArray? {
        val handles = floatArrayOf(0f, 0f, 0f, 0f, 1f)
        return if (nativeQueryKeyframeEasing(nativeHandle, layer, property, effect, param, time, handles)) handles else null
    }

    /** Pontos da curva livre do trecho ([x, y, inX, inY, outX, outY]…); nulo = o trecho não é livre. */
    fun queryKeyframeFreeEase(layer: Long, property: Int, effect: Int, param: Int, time: Int): FloatArray? =
        nativeQueryKeyframeFreeEase(nativeHandle, layer, property, effect, param, time)

    /** Grava a curva livre do trecho (um passo de desfazer; [linkAxes] = os eixos irmãos também). */
    fun setKeyframeFreeEase(layer: Long, property: Int, effect: Int, param: Int, time: Int, points: FloatArray, linkAxes: Boolean): Boolean =
        nativeSetKeyframeFreeEase(nativeHandle, layer, property, effect, param, time, points, linkAxes)

    fun queryAllKeyframes(index: ByteBuffer, layerCapacity: Int, rows: ByteBuffer, capacity: Int): Long =
        nativeQueryAllKeyframes(nativeHandle, index, layerCapacity, rows, capacity)

    fun queryTrackCurve(layer: Long, property: Int, effect: Int, param: Int, from: Int, to: Int): FloatArray {
        val values = FloatArray(160)
        val count = nativeQueryTrackCurve(nativeHandle, layer, property, effect, param, from, to, values)
        return if (count == values.size) values else values.copyOf(count.coerceIn(0, values.size))
    }

    fun queryCurve(layer: Long, property: Int, from: Int, to: Int, out: FloatArray): Int =
        nativeQueryCurve(nativeHandle, layer, property, from, to, out, out.size)

    fun queryEffectCatalog(rows: ByteBuffer, capacity: Int, blob: ByteBuffer): Int =
        nativeQueryEffectCatalog(nativeHandle, rows, capacity, blob)

    /** 1.1.5: [linhas, bytes de texto] que [queryEffectCatalog] escreve agora. */
    fun effectCatalogSize(): IntArray = IntArray(2).also { nativeEffectCatalogSize(nativeHandle, it) }

    fun queryLayerEffects(layer: Long, rows: ByteBuffer, capacity: Int, blob: ByteBuffer): Int =
        nativeQueryLayerEffects(nativeHandle, layer, rows, capacity, blob)

    /**
     * 1.2.2: de onde vem o efeito AUSENTE da pilha ([LayerEffect.known] falso;
     * o nome da linha é o id dele): [MISSING_NONE], [MISSING_BUILTIN] (só
     * Remover) ou [MISSING_PLUGIN] (Remover ou Instalar). Regra do motor
     * (`Engine::missing_effect_source`), igual no iOS.
     */
    fun missingEffectSource(layer: Long, effectId: Int): Int = nativeMissingEffectSource(nativeHandle, layer, effectId)

    fun queryEffectParams(layer: Long, effectId: Int, rows: ByteBuffer, capacity: Int, blob: ByteBuffer): Int =
        nativeQueryEffectParams(nativeHandle, layer, effectId, rows, capacity, blob)

    fun effectCurve(layer: Long, effect: Int, param: Int, channel: Int, samples: Boolean = false): FloatArray {
        val out = FloatArray(if (samples) 256 else 128)
        val count = nativeQueryEffectCurve(nativeHandle, layer, effect, param, channel, samples, out)
        return out.copyOf(count.coerceIn(0, out.size))
    }
    /** Paradas do degradê: [posição, r, g, b, a] por parada (RGBA linear). */
    fun effectGradient(layer: Long, effect: Int, param: Int): FloatArray {
        val out = FloatArray(80)
        val count = nativeQueryEffectGradient(nativeHandle, layer, effect, param, out)
        return out.copyOf(count.coerceIn(0, out.size))
    }
    fun setEffectGradient(layer: Long, effect: Int, param: Int, stops: FloatArray): Boolean =
        nativeWork.run(false) { nativeSetEffectGradient(nativeHandle, layer, effect, param, stops) }
    fun editEffectCurve(layer: Long, effect: Int, param: Int, channel: Int, action: Int, point: Int, x: Float, y: Float): Int =
        nativeWork.run(-1) { nativeEditEffectCurve(nativeHandle, layer, effect, param, channel, action, point, x, y) }

    /** Abre/recolhe a seção [section] (ordinal 1..N) do efeito no painel; sem passo de desfazer. */
    fun setEffectSectionOpen(layer: Long, effect: Int, section: Int, open: Boolean): Boolean =
        nativeWork.run(false) { nativeSetEffectSectionOpen(nativeHandle, layer, effect, section, open) }

    /** Declaração dos parâmetros de um TIPO de efeito (a ficha do catálogo). */
    fun queryEffectSpecs(typeId: Int, rows: ByteBuffer, capacity: Int, blob: ByteBuffer): Int =
        nativeQueryEffectSpecs(nativeHandle, typeId, rows, capacity, blob)

    fun queryLayerDetail(layer: Long, out: ByteBuffer): Boolean = nativeQueryLayerDetail(nativeHandle, layer, out)

    // --- 18/12/2026 (otimização geral): consultas da UI num lock só ---------------
    // Uma biblioteca nativa antiga (cópia do PC sem a DLL nova) não tem estas
    // funções: o chamador cai no caminho antigo, camada por camada.
    @Volatile private var uiBatchMissing = false
    val uiBatchQueries: Boolean get() = !uiBatchMissing
    private inline fun <T> uiBatch(fallback: T, block: () -> T): T {
        if (uiBatchMissing) return fallback
        return try { block() } catch (_: UnsatisfiedLinkError) { uiBatchMissing = true; fallback }
    }

    /**
     * Camada de cima no ponto (px da composição) com a regra do toque no palco
     * (`Engine::hit_test_layers`): 0 = nenhuma; nulo = sem a função nativa.
     */
    fun hitTestLayers(x: Float, y: Float, slack: Float, fallbackSlack: Float, frame: Int, flags: Int, only: LongArray?): Long? =
        uiBatch(null) { nativeHitTestLayers(nativeHandle, x, y, slack, fallbackSlack, frame, flags, only) }

    /** Um `LayerDetail.BYTES` por id em [out] (id 0 = não existe); -1 = sem a função nativa. */
    fun queryLayerDetails(ids: LongArray, out: ByteBuffer): Int =
        uiBatch(-1) { nativeQueryLayerDetails(nativeHandle, ids, out) }

    /** Revisão dos keyframes da composição aberta (só sobe quando algum muda); -1 = sem a função nativa. */
    fun keyframesRevision(): Long = uiBatch(-1L) { nativeKeyframesRevision(nativeHandle) }

    /** Revisão de conteúdo: sobe em toda edição menos as só de transform; -1 = sem a função nativa. */
    fun contentRevision(): Long = uiBatch(-1L) { nativeContentRevision(nativeHandle) }

    /**
     * Keyframes das camadas que mudaram depois de [since] (`Engine::query_keyframes_since`).
     * [info] recebe [revisão, camadas]; devolve o total de linhas, -1 = sem a função nativa.
     */
    fun queryKeyframesSince(since: Long, index: ByteBuffer, layerCapacity: Int, rows: ByteBuffer, capacity: Int, info: LongArray): Int =
        uiBatch(-1) { nativeQueryKeyframesSince(nativeHandle, since, index, layerCapacity, rows, capacity, info) }

    /** Composição atual: devolve o id (0 = nenhuma); `out` = [w, h, fps, duração, r, g, b, a]. */
    fun queryComposition(out: DoubleArray): Long = nativeQueryComposition(nativeHandle, out)
    fun frameTimeNs(frame: Long): Long = nativeFrameTimeNs(nativeHandle, frame)

    /**
     * Medida do último quadro renderizado FORA da tela — é o que a captura de
     * quadro usa. Fora do editor não há prévia viva e o `PerfPOD` fica zerado,
     * mas a captura renderiza de verdade: este é o número que sobra, e é ele que
     * diz se o tempo foi para a CPU, para o decoder ou para a GPU.
     */
    fun readOffscreenMeasure(out: DoubleArray): Boolean = nativeWork.run(false) { nativeReadOffscreenMeasure(nativeHandle, out) }

    /// Liga as timestamp queries do render fora da tela (só a medição usa).
    fun setOffscreenTimers(on: Boolean) = nativeOffscreenTimers(nativeHandle, on)

    /** RGBA8 da miniatura em `out`; 0 = ainda na fila (ver `thumbnailGeneration`). */
    fun queryThumbnail(layer: Long, frame: Int, height: Int, out: ByteBuffer, outWidth: IntArray): Int =
        nativeWork.run(0) { nativeQueryThumbnail(nativeHandle, layer, frame, height, out, outWidth) }

    /** Frame do playhead em RGBA8 sRGB (lado maior = `maxDim`); `outSize` recebe largura/altura. */
    fun captureFrame(maxDim: Int, out: ByteBuffer, outSize: IntArray): Int =
        nativeWork.run(0) { nativeCaptureFrame(nativeHandle, maxDim, out, outSize) }

    /** Capa da Home: escala de miniatura e políticas da prévia, sem render final. */
    fun capturePreviewFrame(maxDim: Int, out: ByteBuffer, outSize: IntArray): Int =
        nativeWork.run(0) { nativeCapturePreviewFrame(nativeHandle, maxDim, out, outSize) }

    /**
     * Conta-gotas (0.4.5): o quadro da prévia com o efeito [effectId] da camada
     * [layer] desligado SÓ nesta captura (a cor que entra nele: o verde antes do
     * Chroma Key). [layer] 0 / [effectId] < 0 = a prévia comum. Sem desfazer.
     */
    fun captureEyedropperFrame(maxDim: Int, layer: Long, effectId: Int, out: ByteBuffer, outSize: IntArray): Int =
        nativeWork.run(0) { nativeCaptureEyedropperFrame(nativeHandle, maxDim, layer, effectId, out, outSize) }

    /** Conta-gotas (0.4.5): RGBA sRGB do ponto ([x], [y]) px da composição em [out]; falso = sem quadro. */
    fun sampleCompositionColor(x: Float, y: Float, layer: Long, effectId: Int, out: FloatArray): Boolean =
        nativeWork.run(false) { nativeSampleCompositionColor(nativeHandle, x, y, layer, effectId, out) }

    /**
     * A prévia de um efeito: o efeito de verdade rodando sobre a cartela de
     * demonstração do motor, em RGBA8 (pré-multiplicado não: alfa reto).
     * `outSize` recebe largura/altura de verdade. Falso = não deu para
     * pré-visualizar (efeito temporal, sem GPU, tipo desconhecido).
     */
    fun renderEffectPreview(typeId: Int, width: Int, height: Int, out: ByteBuffer, outSize: IntArray): Boolean =
        nativeWork.run(false) { nativeRenderEffectPreview(nativeHandle, typeId, width, height, out, outSize) }

    /**
     * A prévia ANIMADA de um efeito: `frames` (12..16) quadros antes/depois,
     * RGBA8 de alfa reto, um atrás do outro em [out] (capacidade para
     * `frames × width × height × 4`). `scene`: 0 foto, 1 cartela, 2 formas,
     * 3 baixa luz. `outSize` recebe largura, altura e quadros de verdade.
     * Devolve 0 (ok) ou o código de erro do motor ([ERR_BUSY] = o preview do
     * editor está com a GPU: tente de novo mais tarde).
     */
    fun renderEffectPreviewSequence(
        typeId: Int, width: Int, height: Int, frames: Int, scene: Int, out: ByteBuffer, outSize: IntArray,
    ): Int = nativeWork.run(ERR_SHUTTING_DOWN) {
        nativeRenderEffectPreviewSequence(nativeHandle, typeId, width, height, frames, scene, out, outSize)
    }

    fun setSelection(layers: LongArray) = nativeSetSelection(nativeHandle, layers)
    fun clearSelection() = nativeClearSelection(nativeHandle)

    // =========================================================================
    // Importação e projeto
    // =========================================================================

    /** Id da layer criada (≥ 0), ou `-código` do erro. */
    fun importVideo(source: String, displayName: String): Long =
        nativeWork.run(-5L) { nativeImportVideo(nativeHandle, source, displayName) }

    /**
     * 1.0.2: vídeo cujo arquivo é um TRECHO do original ([importTrimmedMedia]):
     * o projeto continua na régua do original. `windowStartUs` 0 = [importVideo].
     */
    fun importVideoWindow(source: String, displayName: String, windowStartUs: Long, originRef: String): Long =
        if (windowStartUs <= 0L && originRef.isEmpty()) importVideo(source, displayName)
        else nativeWork.run(-5L) { nativeImportVideoWindow(nativeHandle, source, displayName, windowStartUs, originRef) }

    /** Arquivo de áudio: camada de áudio no topo. Id ≥ 0 ou −Errc. */
    fun importAudio(source: String, displayName: String): Long =
        nativeWork.run(-5L) { nativeImportAudio(nativeHandle, source, displayName) }

    /**
     * Sequência de imagens (PNG/JPG/TGA/BMP/EXR numerados, ou um .zip deles): sondagem.
     * `absolutePaths` = arquivos JÁ copiados para o armazenamento do app (os quadros,
     * um quadro só, a pasta ou o .zip). Devolve o JSON do motor:
     * `{"ok":true,"pattern","directory","first","last","frameCount","presentCount",
     * "missingCount","missing":[…],"width","height","bitDepth","hasAlpha","linear",
     * "suggestedFps","suggestedAlphaMode","suggestedColorMode",…}` ou
     * `{"ok":false,"error":<Errc>,"detail"}`. Nulo = motor encerrando. Fora da thread da UI.
     */
    fun probeImageSequence(absolutePaths: Array<String>): String? =
        nativeWork.run<String?>(null) { nativeProbeImageSequence(nativeHandle, absolutePaths) }

    /**
     * Importa a sequência como clipe de vídeo. `fps` 0 = o sugerido; `alphaMode`
     * 0 auto, 1 reto, 2 pré-multiplicado, 3 ignorar; `colorMode` 0 auto, 1 sRGB,
     * 2 linear. Id da camada ≥ 0 ou −Errc.
     */
    fun importImageSequence(absolutePaths: Array<String>, fps: Double, alphaMode: Int, colorMode: Int): Long =
        nativeWork.run(-5L) { nativeImportImageSequence(nativeHandle, absolutePaths, fps, alphaMode, colorMode) }

    /** O som do vídeo vira camada própria; o vídeo fica mudo. Id ≥ 0 ou −Errc. */
    fun extractAudio(layer: Long): Long = nativeExtractAudio(nativeHandle, layer)

    /** Nova camada de texto no centro. Id ≥ 0 ou −Errc. */
    fun addText(content: String): Long = nativeAddText(nativeHandle, content)

    /** Texto da camada: conteúdo (nulo = não é texto) e 13 floats (ver TextDetail). */
    fun queryText(layer: Long, out: FloatArray): String? = nativeQueryText(nativeHandle, layer, out)

    /** Nova forma (ladrilho `preset` da aba Forma) no centro. Id ≥ 0 ou −Errc. */
    fun addShape(preset: Int): Long = nativeAddShape(nativeHandle, preset)

    // Copiar e colar (área de transferência do motor).
    fun copyLayers(ids: LongArray): Int = nativeCopyLayers(nativeHandle, ids)
    fun pasteLayers(frame: Long): Int = nativePasteLayers(nativeHandle, frame)
    fun copyStyle(layer: Long): Boolean = nativeCopyStyle(nativeHandle, layer)
    fun pasteStyle(ids: LongArray): Int = nativePasteStyle(nativeHandle, ids)
    fun copyTransform(layer: Long): Boolean = nativeCopyTransform(nativeHandle, layer)
    fun pasteTransform(ids: LongArray): Int = nativePasteTransform(nativeHandle, ids)
    fun copyEffects(layer: Long, effect: Int = -1): Int = nativeCopyEffects(nativeHandle, layer, effect)
    fun pasteEffects(ids: LongArray): Int = nativePasteEffects(nativeHandle, ids)
    // Omega efeitos (área 07, P0-1): menu ⋮ do efeito.
    /** Duplica o efeito no FIM da pilha (um desfazer); devolve o id novo ou −1. */
    fun duplicateEffect(layer: Long, effect: Int): Int = nativeDuplicateEffect(nativeHandle, layer, effect)
    /** Cola as configurações do efeito copiado (mesmo tipo) neste efeito; um desfazer. */
    fun pasteEffectSettings(layer: Long, effect: Int): Boolean = nativePasteEffectSettings(nativeHandle, layer, effect)
    /** Tipo do efeito na área de transferência quando ela guarda UM só; 0 = vazia ou vários. */
    fun clipboardEffectType(): Int = nativeClipboardEffectType(nativeHandle)
    private external fun nativeDuplicateEffect(handle: Long, layer: Long, effect: Int): Int
    private external fun nativePasteEffectSettings(handle: Long, layer: Long, effect: Int): Boolean
    private external fun nativeClipboardEffectType(handle: Long): Int
    fun copyKeyframes(layer: Long, frame: Long): Int = nativeCopyKeyframes(nativeHandle, layer, frame)
    fun copyKeyframeSelection(layer: Long, references: LongArray): Int = nativeKeyframeSelection(nativeHandle, layer, references, 0, 0)
    fun editKeyframeSelection(layer: Long, references: LongArray, delta: Int, remove: Boolean = false): Int =
        nativeKeyframeSelection(nativeHandle, layer, references, if (remove) 2 else 1, delta)
    fun pasteKeyframes(ids: LongArray, frame: Long): Int = nativePasteKeyframes(nativeHandle, ids, frame)
    /** Todos os keyframes da camada (tempo relativo ao primeiro); cola com [pasteKeyframes]. */
    fun copyAnimation(layer: Long): Int = nativeCopyAnimation(nativeHandle, layer)
    /** Tira keyframes redundantes (`property` < 0 = todas); tolerância = fração da amplitude. */
    fun optimizeKeyframes(layer: Long, property: Int, tolerance: Float): Int = nativeOptimizeKeyframes(nativeHandle, layer, property, tolerance)
    /** Bits: 1 camadas, 2 estilo, 4 efeitos, 8 keyframes. */
    fun clipboardState(): Int = nativeClipboardState(nativeHandle)

    // Gizmo 3D.
    fun queryGizmo(layer: Long, length: Float, out: FloatArray, localSpace: Boolean = false): Boolean = nativeQueryGizmo(nativeHandle, layer, length, out, localSpace)
    fun gizmoMoveLocal(layer: Long, axis: Int, amount: Float, out: FloatArray): Boolean = nativeGizmoMoveLocal(nativeHandle, layer, axis, amount, out)
    fun previewGestureBasis(layer: Long): FloatArray? = FloatArray(13).takeIf { nativePreviewGestureBasis(nativeHandle, layer, it) }
    fun pivotDragBasis(layer: Long): FloatArray? = FloatArray(14).takeIf { nativePivotDragBasis(nativeHandle, layer, it) }
    private external fun nativePivotDragBasis(handle: Long, layer: Long, out: FloatArray): Boolean
    private external fun nativePreviewGestureBasis(handle: Long, layer: Long, out: FloatArray): Boolean
    /** Trackball: origem (2), eixos na vista A (9), frame F (9), Rotação XYZ (3). */
    fun queryTrackball(layer: Long): FloatArray? = FloatArray(23).takeIf { nativeQueryTrackball(nativeHandle, layer, it) }
    private external fun nativeQueryTrackball(handle: Long, layer: Long, out: FloatArray): Boolean

    fun sceneSettings(): FloatArray = nativeSceneSettings(nativeHandle)
    fun setSceneSetting(parameter: Int, value: Float): Boolean = nativeSetSceneSetting(nativeHandle, parameter, value)
    fun scene3dVfxSettings(): FloatArray = nativeScene3dVfxSettings(nativeHandle) ?: floatArrayOf()
    fun setScene3dVfxSetting(parameter: Int, value: Float): Boolean = nativeSetScene3dVfxSetting(nativeHandle, parameter, value)
    private external fun nativeScene3dVfxSettings(handle: Long): FloatArray?
    private external fun nativeSetScene3dVfxSetting(handle: Long, parameter: Int, value: Float): Boolean
    private external fun nativeSceneSettings(handle: Long): FloatArray
    private external fun nativeSetSceneSetting(handle: Long, parameter: Int, value: Float): Boolean

    // Ambiente 3D (HDRI).
    fun importHdri(path: String, objectLayer: Long = 0, showAsBackground: Boolean = false): Long =
        nativeWork.run(-5L) { nativeImportHdri(nativeHandle, path, objectLayer, showAsBackground) }
    fun clearHdri(): Boolean = nativeClearHdri(nativeHandle)
    fun setEnvironmentBackground(visible: Boolean): Boolean = nativeSetEnvironmentBackground(nativeHandle, visible)
    fun setEnvironmentBackgroundRange(start: Long, end: Long): Boolean = nativeSetEnvironmentBackgroundRange(nativeHandle, start, end)
    fun setEnvironment(intensity: Float, rotation: Float): Boolean = nativeSetEnvironment(nativeHandle, intensity, rotation)
    fun queryEnvironment(out: FloatArray): Boolean = nativeQueryEnvironment(nativeHandle, out)

    /** Ambiente PRÓPRIO de um objeto 3D (v22). `source` 0 = do projeto, 1 = dele. */
    fun setObjectEnvironment(layer: Long, source: Int, hdri: Long, intensity: Float, rotation: Float, exposure: Float): Boolean =
        nativeSetObjectEnvironment(nativeHandle, layer, source, hdri, intensity, rotation, exposure)

    /** {fonte, asset, intensidade, giro, exposição}. */
    fun queryObjectEnvironment(layer: Long, out: FloatArray): Boolean =
        nativeQueryObjectEnvironment(nativeHandle, layer, out)
    /** O asset (ou a chave do estúdio) do ambiente do objeto, exato (o [1] do float perde bits). */
    fun objectEnvironmentAsset(layer: Long): Long = nativeObjectEnvironmentAsset(nativeHandle, layer)

    fun queryMaterials(layer: Long): FloatArray = nativeQueryMaterials(nativeHandle, layer)
    fun setMaterialParam(layer: Long, material: Int, param: Int, value: Float): Boolean =
        nativeSetMaterialParam(nativeHandle, layer, material, param, value)

    // Pré-composição.
    fun precompose(ids: LongArray): Long = nativePrecompose(nativeHandle, ids)
    fun groupAndMask(ids: LongArray, exclude: Boolean, name: String? = null): Long = nativeGroupAndMask(nativeHandle, ids, exclude, name)
    /** A mesma regra de [groupAndMask], sem mudar nada (habilita os botões da seleção). */
    fun canGroupAndMask(ids: LongArray): Boolean = nativeWork.run(false) { nativeCanGroupAndMask(nativeHandle, ids) }
    fun queryKeyframeNavigation(layer: Long, property: Int, effect: Int, param: Int, compositionFrame: Int): KeyframeNavigation? {
        val out = LongArray(7)
        if (!nativeQueryKeyframeNavigation(nativeHandle, layer, property, effect, param, compositionFrame.toLong(), out)) return null
        return KeyframeNavigation(out[0].toInt(), out[1].toInt(), out[2].toInt(), out[3].toInt(), out[4].toInt(), out[5].toInt(), out[6].toInt())
    }
    /** Null means no marker/selected-layer key lies strictly in that direction. */
    fun queryTimelineNavigation(layer: Long?, compositionFrame: Int, direction: Int): Int? =
        nativeQueryTimelineNavigation(nativeHandle, layer ?: 0L, compositionFrame.toLong(), direction)
            .takeIf { it in 0..Int.MAX_VALUE.toLong() }?.toInt()
    fun seekTimelineEvent(compositionFrame: Int): Boolean = nativeSeekTimelineEvent(nativeHandle, compositionFrame.toLong())
    fun openPrecomp(layer: Long): Boolean = nativeOpenPrecomp(nativeHandle, layer)
    // 0.5.3: o grupo aberto NA timeline (EngineGroupInline.cpp) — sem entrar nele.
    // Os ids de dentro só valem junto com o grupo; os quadros estão no tempo de fora.
    /** Linhas de dentro do grupo (mesmo formato de [queryLayers]; `reserved0` bit 0 = editável no lugar). */
    fun setInlineEditTarget(group: Long, layer: Long): Boolean {
        submitCommands()
        return nativeSetInlineEditTarget(nativeHandle, group, layer)
    }
    private external fun nativeSetInlineEditTarget(handle: Long, group: Long, layer: Long): Boolean

    fun queryGroupLayers(group: Long, outBuffer: ByteBuffer, capacity: Int, nameBlob: ByteBuffer): Int =
        nativeQueryGroupLayers(nativeHandle, group, outBuffer, capacity, nameBlob, nameBlob.capacity())
    /** Move/estica camadas de dentro (tempo de fora), um passo de desfazer. 0 ou −Errc. */
    fun setGroupLayerRanges(group: Long, ids: LongArray, starts: LongArray, ends: LongArray): Int =
        nativeSetGroupLayerRanges(nativeHandle, group, ids, starts, ends)
    /** Aparar início (0) / fim (1) ou mover (6) uma camada de dentro; `frame` no tempo de fora. */
    fun editGroupClipTime(group: Long, layer: Long, operation: Int, frame: Long): Boolean =
        nativeEditGroupClipTime(nativeHandle, group, layer, operation, frame)
    fun queryGroupThumbnail(group: Long, layer: Long, frame: Int, height: Int, out: ByteBuffer, outWidth: IntArray): Int =
        nativeWork.run(0) { nativeQueryGroupThumbnail(nativeHandle, group, layer, frame, height, out, outWidth) }
    fun queryGroupWaveform(group: Long, layer: Long, startFrame: Double, framesPerBucket: Double, count: Int, out: ByteBuffer): Int =
        nativeWork.run(0) { nativeQueryGroupWaveform(nativeHandle, group, layer, startFrame, framesPerBucket, count, out) }
    /** null = desagrupou; senão o motivo da recusa. */
    fun ungroupPrecomp(layer: Long): String? = nativeUngroupPrecomp(nativeHandle, layer)
    /** Vários grupos num passo de desfazer. null = todos desfeitos; senão o motivo da 1ª recusa. */
    fun ungroupPrecomps(layers: LongArray, effectsToAdjustment: Boolean = false): String? =
        nativeUngroupPrecomps(nativeHandle, layers, effectsToAdjustment)
    fun closePrecomp(): Boolean = nativeClosePrecomp(nativeHandle)
    fun precompDepth(): Int = nativePrecompDepth(nativeHandle)

    /** Passos do Desfazer agora, com a fila já aplicada (o status pode ser o do quadro anterior). */
    fun undoSteps(): Int = nativeUndoSteps(nativeHandle)
    fun compositionName(): String = nativeCompositionName(nativeHandle) ?: ""

    /** Rastreio/estabilização (síncrono, fora da UI). Id da camada com os keyframes ou −Errc. */
    fun trackPoint(layer: Long, x: Float, y: Float, stabilize: Boolean, tracked: IntArray): Long =
        nativeTrackPoint(nativeHandle, layer, x, y, stabilize, tracked)

    // Máscaras (roto) e track matte. Pontos = 6 floats cada (x, y, entrada x/y,
    // saída x/y — px da camada).
    fun addMask(layer: Long, pts: FloatArray?, count: Int, closed: Boolean): Int = nativeAddMask(nativeHandle, layer, pts, count, closed)
    fun addMaskPreset(layer: Long, preset: Int, width: Float, height: Float): Int =
        nativeAddMaskPreset(nativeHandle, layer, preset, width, height)
    fun removeMask(layer: Long, mask: Int): Boolean = nativeRemoveMask(nativeHandle, layer, mask)
    fun setMaskPath(layer: Long, mask: Int, pts: FloatArray?, count: Int, closed: Boolean, undo: Boolean): Boolean =
        nativeSetMaskPath(nativeHandle, layer, mask, pts, count, closed, undo)
    fun setMaskProps(layer: Long, mask: Int, op: Int, inverted: Boolean, feather: Float, expansion: Float, opacity: Float): Boolean =
        nativeSetMaskProps(nativeHandle, layer, mask, op, inverted, feather, expansion, opacity)
    /** 1 = ficou com key no cabeçote, 0 = tirou, −1 = falhou. */
    fun toggleMaskPathKey(layer: Long, mask: Int): Int = nativeToggleMaskPathKey(nativeHandle, layer, mask)
    fun setMaskParam(layer: Long, mask: Int, param: Int, value: Float): Boolean = nativeSetMaskParam(nativeHandle, layer, mask, param, value)
    fun toggleMaskParamKey(layer: Long, mask: Int, param: Int): Boolean = nativeToggleMaskParamKey(nativeHandle, layer, mask, param)
    /** Floats necessários (Engine::query_masks); só escreve se couber em [out]. */
    /** Canto ↔ curva do ponto: 1 virou curva, 0 virou canto, −1 nada mudou. */
    fun toggleMaskPointCurve(layer: Long, mask: Int, point: Int): Int = nativeToggleMaskPointCurve(nativeHandle, layer, mask, point)
    fun queryMasks(layer: Long, out: FloatArray): Int = nativeQueryMasks(nativeHandle, layer, out)
    /** Síncrono (decodifica): fora da UI. Quadros rastreados, ou −Errc. */
    fun trackMask(layer: Long, mask: Int, mode: Int): Int = nativeWork.run(-5) { nativeTrackMask(nativeHandle, layer, mask, mode) }

    // Rig 2D (camada de imagem): juntas em px da COMPOSIÇÃO (Engine::query_rig).
    /** Floats necessários (5 por junta: id, pai ou −1, x, y, key no playhead); só escreve se couber. */
    fun queryRig(layer: Long, bind: Boolean, out: FloatArray): Int = nativeQueryRig(nativeHandle, layer, bind, out)
    /** Id da junta nova (−1 = falhou). [parent] −1 = raiz solta. */
    fun rigAddJoint(layer: Long, parent: Int, x: Float, y: Float): Int = nativeRigAddJoint(nativeHandle, layer, parent, x, y)
    // 20/12/2026: criador de Ossos (Engine::query_rig_bones; layout no Engine.hpp).
    fun queryRigBones(layer: Long, out: FloatArray): Int = nativeQueryRigBones(nativeHandle, layer, out)
    fun rigJointNames(layer: Long): Array<String> = nativeRigJointNames(nativeHandle, layer) ?: emptyArray()
    fun rigRenameJoint(layer: Long, joint: Int, name: String): Boolean = nativeRigRenameJoint(nativeHandle, layer, joint, name)
    /** op: 0 junta nova (joint = pai/−1; a, b = x, y da composição; devolve o id), 1 mover com as de baixo,
     *  2 ângulo (a °), 3 deslocamento da raiz (a, b px), 4 ◆ no cabeçote, 5 raio (a px; 0 = automático). ≥ 0 = ok. */
    fun rigBoneEdit(layer: Long, op: Int, joint: Int, a: Float, b: Float, continuing: Boolean): Int =
        nativeRigBoneEdit(nativeHandle, layer, op, joint, a, b, continuing)
    fun rigAttachedLayers(layer: Long, joint: Int): LongArray = nativeRigAttachedLayers(nativeHandle, layer, joint) ?: LongArray(0)
    fun rigMoveJoint(layer: Long, joint: Int, x: Float, y: Float, continuing: Boolean): Boolean =
        nativeRigMoveJoint(nativeHandle, layer, joint, x, y, continuing)
    fun rigRemoveJoint(layer: Long, joint: Int): Boolean = nativeRigRemoveJoint(nativeHandle, layer, joint)
    fun rigClear(layer: Long): Boolean = nativeRigClear(nativeHandle, layer)
    fun rigAutoHumanoid(layer: Long): Int = nativeRigAutoHumanoid(nativeHandle, layer)
    /** Animar: leva a junta até (x, y) e grava keyframe no playhead (IK na ponta, FK no resto). */
    fun rigPoseJoint(layer: Long, joint: Int, x: Float, y: Float, continuing: Boolean): Boolean =
        nativeRigPoseJoint(nativeHandle, layer, joint, x, y, continuing)
    /** Montagem aberta nesta camada (a prévia sem deformação); 0 = nenhuma. */
    fun setRigSetupLayer(layer: Long) = nativeSetRigSetupLayer(nativeHandle, layer)
    // Malha de deformação (Engine::query_mesh_warp): 4 floats de cabeçalho
    // {linhas, colunas, key no cabeçote, animada} + 10 por vértice, normalizados à camada.
    fun queryMeshWarp(layer: Long, effect: Int, out: FloatArray): Int = nativeQueryMeshWarp(nativeHandle, layer, effect, out)
    /** [grip] 0 = vértice (alças juntas), 1..4 = alça esquerda, direita, cima, baixo; (u, v) normalizado. */
    fun meshWarpDrag(layer: Long, effect: Int, vertex: Int, grip: Int, u: Float, v: Float, autoKey: Boolean, continuing: Boolean): Boolean =
        nativeMeshWarpDrag(nativeHandle, layer, effect, vertex, grip, u, v, autoKey, continuing)
    fun meshWarpReset(layer: Long, effect: Int): Boolean = nativeMeshWarpReset(nativeHandle, layer, effect)
    fun meshWarpToggleKey(layer: Long, effect: Int): Boolean = nativeMeshWarpToggleKey(nativeHandle, layer, effect)
    // Fantoche (Engine::query_puppet): 4 floats por pino {índice, u, v, key no cabeçote};
    // a malha deformada: 6 floats por triângulo (u, v). u, v = fração da camada.
    fun queryPuppet(layer: Long, effect: Int, out: FloatArray): Int = nativeQueryPuppet(nativeHandle, layer, effect, out)
    fun queryPuppetMesh(layer: Long, effect: Int, out: FloatArray): Int = nativeQueryPuppetMesh(nativeHandle, layer, effect, out)
    /** Pino novo (−1 = cheio). */
    fun puppetAutoRigImage(layer: Long, effect: Int, pose: FloatArray, parts: Boolean = false): Int =
        nativePuppetAutoRigImage(nativeHandle, layer, effect, pose, parts)
    fun puppetAddPin(layer: Long, effect: Int, u: Float, v: Float): Int = nativePuppetAddPin(nativeHandle, layer, effect, u, v)
    fun puppetMovePin(layer: Long, effect: Int, pin: Int, u: Float, v: Float, autoKey: Boolean, continuing: Boolean): Boolean =
        nativePuppetMovePin(nativeHandle, layer, effect, pin, u, v, autoKey, continuing)
    fun puppetRemovePin(layer: Long, effect: Int, pin: Int): Boolean = nativePuppetRemovePin(nativeHandle, layer, effect, pin)
    // 1.1.6 — rig do Fantoche (Engine::query_puppet_rig / puppet_rig_edit; layout no Engine.hpp).
    fun queryPuppetRig(layer: Long, effect: Int, out: FloatArray): Int = nativeQueryPuppetRig(nativeHandle, layer, effect, out)
    fun puppetRigEdit(layer: Long, effect: Int, op: Int, a: Int, b: Int, values: FloatArray?, autoKey: Boolean, continuing: Boolean): Int =
        nativePuppetRigEdit(nativeHandle, layer, effect, op, a, b, values, autoKey, continuing)
    fun puppetRigNames(layer: Long, effect: Int): Array<String> = nativePuppetRigNames(nativeHandle, layer, effect) ?: emptyArray()
    fun puppetRigRename(layer: Long, effect: Int, param: Int, name: String): Boolean =
        nativePuppetRigRename(nativeHandle, layer, effect, param, name)
    // 1.2.0 (F9) — Deformadores (Engine::query_deformers / deformer_edit; layout e operações no Engine.hpp).
    fun queryDeformers(layer: Long, effect: Int, out: FloatArray): Int = nativeQueryDeformers(nativeHandle, layer, effect, out)
    fun deformerEdit(layer: Long, effect: Int, op: Int, a: Int, b: Int, values: FloatArray?, autoKey: Boolean, continuing: Boolean): Int =
        nativeDeformerEdit(nativeHandle, layer, effect, op, a, b, values, autoKey, continuing)
    fun deformerNames(layer: Long, effect: Int, kind: Int): Array<String> = nativeDeformerNames(nativeHandle, layer, effect, kind) ?: emptyArray()
    fun deformerRename(layer: Long, effect: Int, kind: Int, index: Int, name: String): Boolean =
        nativeDeformerRename(nativeHandle, layer, effect, kind, index, name)
    /** 0.4.5: gira os pinos de [mask] (bit i = pino i) em volta do pino [pivot]; o dedo de (u0, v0) a (u1, v1). */
    fun puppetRotatePins(layer: Long, effect: Int, pivot: Int, mask: Int, u0: Float, v0: Float, u1: Float, v1: Float,
                         autoKey: Boolean, continuing: Boolean): Boolean =
        nativePuppetRotatePins(nativeHandle, layer, effect, pivot, mask, u0, v0, u1, v1, autoKey, continuing)
    // Rig 2D de rosto (Engine::query_face_rig): 10 alças (u, v) e o estado dos pontos
    // (0 proporções, 1 só olhos, 2 olhos e boca, 3 à mão). u, v = fração da camada.
    fun queryFaceRig(layer: Long, effect: Int, out: FloatArray): Int = nativeQueryFaceRig(nativeHandle, layer, effect, out)
    /** Acha os pontos nos pixels (sem IA): 2 olhos e boca, 1 só olhos, 0 proporções, −1 sem efeito. */
    fun faceRigAutoPlace(layer: Long, effect: Int): Int = nativeFaceRigAutoPlace(nativeHandle, layer, effect)
    fun faceRigMoveHandle(layer: Long, effect: Int, handle: Int, u: Float, v: Float, continuing: Boolean): Boolean =
        nativeFaceRigMoveHandle(nativeHandle, layer, effect, handle, u, v, continuing)
    private external fun nativeQueryFaceRig(handle: Long, layer: Long, effect: Int, out: FloatArray): Int
    private external fun nativeFaceRigAutoPlace(handle: Long, layer: Long, effect: Int): Int
    /** Rig 2D v2 "Separar em partes" (pesado: fora da UI): [pré-composição, Controle], ou [−código, 0]. */
    fun faceRigSplitParts(layer: Long, effect: Int): LongArray {
        val out = LongArray(1)
        val rig = nativeFaceRigSplitParts(nativeHandle, layer, effect, out)
        return longArrayOf(rig, out[0])
    }
    /** Andamento do "Separar em partes" em curso (0..1; 1 = parado). */
    fun faceRigSplitProgress(): Float = nativeFaceRigSplitProgress(nativeHandle)
    // Aurea Live2D (Engine::query_character e família). [layer] = a camada que a
    // pessoa tocou: a imagem ou a pré-composição do personagem.
    /** 4 de cabeçalho + 29 valores + 29 estados de keyframe (layout no Engine.hpp). */
    fun queryCharacter(layer: Long, out: FloatArray): Boolean = nativeQueryCharacter(nativeHandle, layer, out)
    /** Pesado (fora da UI): a camada do personagem, ou −código. */
    fun characterCreate(layer: Long, alive: Boolean = true): Long = nativeWork.run(-5L) { nativeCharacterCreate(nativeHandle, layer, alive) }
    // Corrigir partes (Engine::character_parts_*): coordenadas 0..1 na imagem do personagem.
    /** Pesado (fora da UI): 0 = aberto, ou −código. */
    fun characterPartsOpen(layer: Long): Int = nativeWork.run(-5) { nativeCharacterPartsOpen(nativeHandle, layer) }
    /** Largura, altura, passos para desfazer, há mudança, máscara das partes. */
    fun characterPartsInfo(out: IntArray): Boolean = nativeWork.run(false) { nativeCharacterPartsInfo(nativeHandle, out) }
    /** [phase] 0 = o dedo desceu, 1 = continua, 2 = soltou; [radius] em fração do lado maior. */
    fun characterPartsStroke(x0: Float, y0: Float, x1: Float, y1: Float, radius: Float, role: Int, snap: Boolean, phase: Int): Boolean =
        nativeWork.run(false) { nativeCharacterPartsStroke(nativeHandle, x0, y0, x1, y1, radius, role, snap, phase) }
    fun characterPartsFill(x: Float, y: Float, role: Int): Boolean = nativeWork.run(false) { nativeCharacterPartsFill(nativeHandle, x, y, role) }
    fun characterPartsUndo(): Boolean = nativeWork.run(false) { nativeCharacterPartsUndo(nativeHandle) }
    fun characterPartsRoleAt(x: Float, y: Float): Int = nativeWork.run(255) { nativeCharacterPartsRoleAt(nativeHandle, x, y) }
    /** O desenho com a parte acesa em [rgba] (buffer direto, alfa pré-multiplicado). */
    fun characterPartsView(role: Int, rgba: ByteBuffer, width: Int, height: Int): Boolean =
        nativeWork.run(false) { nativeCharacterPartsView(nativeHandle, role, rgba, width, height) }
    /** Pesado (fora da UI): quantas partes mudaram (um passo de desfazer), ou −código. */
    fun characterPartsApply(): Int = nativeWork.run(-5) { nativeCharacterPartsApply(nativeHandle) }
    fun characterPartsClose() = nativeWork.run(Unit) { nativeCharacterPartsClose(nativeHandle) }
    fun characterSet(layer: Long, params: IntArray, values: FloatArray, continuing: Boolean): Boolean =
        nativeCharacterSet(nativeHandle, layer, params, values, continuing)
    /** Os quadradinhos do palco (layout no Engine.hpp, query_character_pads). */
    fun characterPads(layer: Long, out: FloatArray): Boolean = nativeCharacterPads(nativeHandle, layer, out)
    /** [phase] 0 = começou a mexer, 1 = continua, 2 = soltou. */
    fun characterPadMove(layer: Long, pad: Int, x: Float, y: Float, phase: Int): Boolean =
        nativeCharacterPadMove(nativeHandle, layer, pad, x, y, phase)
    fun characterExpression(layer: Long, index: Int): Boolean = nativeCharacterExpression(nativeHandle, layer, index)
    fun characterMotion(layer: Long, index: Int, seconds: Float): Boolean = nativeCharacterMotion(nativeHandle, layer, index, seconds)
    /** Pose pronta dos braços e das pernas 0..5: do desenho, abertos, para cima, acenando, na cintura, passo. */
    fun characterBodyPose(layer: Long, index: Int): Boolean = nativeCharacterBodyPose(nativeHandle, layer, index)
    /** Pesado (fora da UI): quadros com rosto, ou −código. [video] 0 = o arquivo [path], a partir do cabeçote. */
    fun characterCopyVideo(layer: Long, video: Long, path: String, options: FloatArray): Int =
        nativeWork.run(-5) { nativeCharacterCopyVideo(nativeHandle, layer, video, path, options) }
    fun characterRetune(layer: Long, options: FloatArray, continuing: Boolean): Boolean =
        nativeCharacterRetune(nativeHandle, layer, options, continuing)
    /** "Gravar pose" no cabeçote: 1 gravou, 2 tirou, 0 nada. */
    fun characterPoseKey(layer: Long): Int = nativeCharacterPoseKey(nativeHandle, layer)
    fun characterClearKeys(layer: Long): Boolean = nativeCharacterClearKeys(nativeHandle, layer)
    fun characterProgress(): Float = nativeCharacterProgress(nativeHandle)
    fun characterCancel() = nativeCharacterCancel(nativeHandle)
    private external fun nativeQueryCharacter(handle: Long, layer: Long, out: FloatArray): Boolean
    private external fun nativeCharacterCreate(handle: Long, layer: Long, alive: Boolean): Long
    private external fun nativeCharacterPartsOpen(handle: Long, layer: Long): Int
    private external fun nativeCharacterPartsInfo(handle: Long, out: IntArray): Boolean
    private external fun nativeCharacterPartsStroke(handle: Long, x0: Float, y0: Float, x1: Float, y1: Float, radius: Float, role: Int, snap: Boolean, phase: Int): Boolean
    private external fun nativeCharacterPartsFill(handle: Long, x: Float, y: Float, role: Int): Boolean
    private external fun nativeCharacterPartsUndo(handle: Long): Boolean
    private external fun nativeCharacterPartsRoleAt(handle: Long, x: Float, y: Float): Int
    private external fun nativeCharacterPartsView(handle: Long, role: Int, rgba: ByteBuffer, width: Int, height: Int): Boolean
    private external fun nativeCharacterPartsApply(handle: Long): Int
    private external fun nativeCharacterPartsClose(handle: Long)
    private external fun nativeCharacterSet(handle: Long, layer: Long, params: IntArray, values: FloatArray, continuing: Boolean): Boolean
    private external fun nativeCharacterPads(handle: Long, layer: Long, out: FloatArray): Boolean
    private external fun nativeCharacterPadMove(handle: Long, layer: Long, pad: Int, x: Float, y: Float, phase: Int): Boolean
    private external fun nativeCharacterExpression(handle: Long, layer: Long, index: Int): Boolean
    private external fun nativeCharacterMotion(handle: Long, layer: Long, index: Int, seconds: Float): Boolean
    private external fun nativeCharacterBodyPose(handle: Long, layer: Long, index: Int): Boolean
    private external fun nativeCharacterCopyVideo(handle: Long, layer: Long, video: Long, path: String, options: FloatArray): Int
    private external fun nativeCharacterRetune(handle: Long, layer: Long, options: FloatArray, continuing: Boolean): Boolean
    private external fun nativeCharacterPoseKey(handle: Long, layer: Long): Int
    private external fun nativeCharacterClearKeys(handle: Long, layer: Long): Boolean
    private external fun nativeCharacterProgress(handle: Long): Float
    private external fun nativeCharacterCancel(handle: Long)
    private external fun nativeFaceRigSplitParts(handle: Long, layer: Long, effect: Int, out: LongArray): Long
    private external fun nativeFaceRigSplitProgress(handle: Long): Float
    private external fun nativeFaceRigMoveHandle(handle: Long, layer: Long, effect: Int, h: Int, u: Float, v: Float,
                                                 continuing: Boolean): Boolean
    fun setTrackMatte(layer: Long, matte: Long, mode: Int): Boolean = nativeSetTrackMatte(nativeHandle, layer, matte, mode)
    /** {matte, modo} (matte 0 = nenhuma). */
    fun queryTrackMatte(layer: Long, out: LongArray): Boolean = nativeQueryTrackMatte(nativeHandle, layer, out)

    // Eco e RGB no tempo.
    fun setEcho(layer: Long, count: Int, delay: Float, decay: Float): Boolean = nativeSetEcho(nativeHandle, layer, count, delay, decay)
    fun setRgbTime(layer: Long, delay: Float): Boolean = nativeSetRgbTime(nativeHandle, layer, delay)
    fun queryEcho(layer: Long, out: FloatArray): Boolean = nativeQueryEcho(nativeHandle, layer, out)

    /** Transição de entrada/saída (tipo 0..5, duração em quadros). */
    fun setTransition(layer: Long, out: Boolean, type: Int, frames: Int): Boolean = nativeSetTransition(nativeHandle, layer, out, type, frames)

    // Partículas.
    fun addParticles(preset: Int): Long = nativeAddParticles(nativeHandle, preset)
    /** 0.4.1: Elementos › Aurora (Engine::add_aurora). */
    fun addAurora(): Long = nativeAddAurora(nativeHandle)
    /** 0.4.1: + › 3D › Reflective Floor (Engine::add_reflective_floor). */
    fun addReflectiveFloor(): Long = nativeAddReflectiveFloor(nativeHandle)

    // Texto 3D.
    fun addText3d(content: String, fields: FloatArray, fontPath: String = ""): Long = nativeAddText3d(nativeHandle, content, fields, fontPath)
    fun setText3d(layer: Long, content: String, fields: FloatArray, fontPath: String = ""): Boolean =
        nativeWork.run(false) { nativeSetText3d(nativeHandle, layer, content, fields, fontPath) }
    /** Errc da última edição de texto 3D (0 = aplicada): por que um setText3d voltou falso. */
    fun lastText3dStatus(): Int = nativeLastText3dStatus(nativeHandle)
    fun queryText3dFont(layer: Long): String = nativeQueryText3dFont(nativeHandle, layer) ?: ""
    fun queryText3dTexture(layer: Long): String = nativeQueryText3dTexture(nativeHandle, layer) ?: ""
    fun setText3dTexture(layer: Long, path: String): Boolean = nativeSetText3dTexture(nativeHandle, layer, path)
    fun queryText3d(layer: Long, out: FloatArray): String? = nativeQueryText3d(nativeHandle, layer, out)
    // Pelo nativeWork: o EditorStore chama fora da main thread e o motor pode ser encerrado no meio.
    fun applyText3dPreset(layer: Long, preset: Int): Boolean = nativeWork.run(false) { nativeApplyText3dPreset(nativeHandle, layer, preset) }
    /** 0.5.4 Cartoon: contorno no cabeçote [largura px, R, G, B, ◆ largura, ◆ cor] (0 não, 1 animada, 2 aqui); nulo = não é Cartoon. */
    fun queryText3dOutline(layer: Long): FloatArray? =
        FloatArray(6).takeIf { nativeQueryText3dOutline(nativeHandle, layer, it) }
    /** `param` 0 largura (px), 1..3 cor sRGB: com keyframe vira o keyframe no cabeçote; senão a receita. */
    fun setText3dOutline(layer: Long, param: Int, value: Float): Boolean = nativeSetText3dOutline(nativeHandle, layer, param, value)
    /** ◆ da largura (0) ou da cor (1). */
    fun toggleText3dOutlineKey(layer: Long, group: Int): Boolean = nativeToggleText3dOutlineKey(nativeHandle, layer, group)
    /**
     * Material do texto 3D com keyframe (Engine::query_text3d_material_keys): [0..5] ◆ de cada linha
     * (cor, metal, rugosidade, rugosidade da lateral, cor do chanfro, metal do chanfro — 0 não,
     * 1 animada, 2 aqui), [6..8] cor sRGB, [9] metal, [10] rugosidade, [11] rugosidade da lateral,
     * [12..14] cor do chanfro, [15] metal do chanfro, no cabeçote. Nulo = não é texto 3D (ou é Cartoon).
     */
    fun queryText3dMaterialKeys(layer: Long): FloatArray? =
        FloatArray(16).takeIf { nativeQueryText3dMaterialKeys(nativeHandle, layer, it) }
    /** ◆ de uma linha do material do texto 3D (a ordem acima). Um desfazer. */
    fun toggleText3dMaterialKey(layer: Long, row: Int): Boolean = nativeToggleText3dMaterialKey(nativeHandle, layer, row)
    /**
     * Luz do objeto com keyframe (Engine::query_object_light): [luz e reflexo, giro °, exposição,
     * altura °] no cabeçote e o ◆ de cada um [4..7] (0 não, 1 animado, 2 aqui).
     */
    fun queryObjectLight(layer: Long): FloatArray? =
        FloatArray(8).takeIf { nativeQueryObjectLight(nativeHandle, layer, it) }
    /** `param` 0 luz e reflexo, 1 giro °, 2 exposição, 3 altura °: com keyframe, o keyframe no cabeçote. */
    fun setObjectLightParam(layer: Long, param: Int, value: Float): Boolean = nativeSetObjectLightParam(nativeHandle, layer, param, value)
    /** ◆ de um canal da luz do objeto. Um desfazer. */
    fun toggleObjectLightKey(layer: Long, param: Int): Boolean = nativeToggleObjectLightKey(nativeHandle, layer, param)
    /** PNG para 3D: decodifica e traça, então fora da thread principal. Negativo = -Errc. */
    fun addImage3d(path: String, name: String): Long = nativeAddImage3d(nativeHandle, path, name)
    fun queryImage3d(layer: Long, out: FloatArray): Boolean = nativeQueryImage3d(nativeHandle, layer, out)
    fun setImage3d(layer: Long, values: FloatArray): Boolean = nativeSetImage3d(nativeHandle, layer, values)
    fun applyImage3dPreset(layer: Long, preset: Int): Boolean = nativeWork.run(false) { nativeApplyImage3dPreset(nativeHandle, layer, preset) }

    // 1.1.5 Terreno 3D (scene3d/Terrain.hpp). Gerar e assar leva de dezenas a
    // centenas de ms: o EditorStore chama fora da main thread, pelo nativeWork.
    fun addTerrain(preset: Int, name: String): Long = nativeWork.run(-5L) { nativeAddTerrain(nativeHandle, preset, name) }
    fun queryTerrain(layer: Long, out: FloatArray): Boolean = nativeQueryTerrain(nativeHandle, layer, out)
    fun setTerrain(layer: Long, values: FloatArray, continuing: Boolean): Int =
        nativeWork.run(5) { nativeSetTerrain(nativeHandle, layer, values, continuing) }
    fun applyTerrainPreset(layer: Long, preset: Int): Int = nativeWork.run(5) { nativeApplyTerrainPreset(nativeHandle, layer, preset) }
    fun terrainSculpt(layer: Long, op: Int, points: FloatArray, radius: Float, strength: Float, phase: Int): Int =
        nativeWork.run(5) { nativeTerrainSculpt(nativeHandle, layer, op, points, radius, strength, phase) }
    /** 1.2.0 (F6): pincel de pintura de material na camada `slot` (0..3); `softness` 0 dura..1 suave. */
    fun terrainPaint(layer: Long, slot: Int, erase: Boolean, points: FloatArray, radius: Float, strength: Float, softness: Float, phase: Int): Int =
        nativeWork.run(5) { nativeTerrainPaint(nativeHandle, layer, slot, erase, points, radius, strength, softness, phase) }
    fun setTerrainHeightmap(layer: Long, path: String): Int = nativeWork.run(5) { nativeSetTerrainHeightmap(nativeHandle, layer, path) }
    fun exportTerrainHeightmap(layer: Long, path: String, format: Int): Int =
        nativeWork.run(5) { nativeExportTerrainHeightmap(nativeHandle, layer, path, format) }
    fun setTerrainMaterialMap(layer: Long, slot: Int, map: Int, path: String): Int =
        nativeWork.run(5) { nativeSetTerrainMaterialMap(nativeHandle, layer, slot, map, path) }
    fun resetTerrain(layer: Long, what: Int): Int = nativeWork.run(5) { nativeResetTerrain(nativeHandle, layer, what) }
    fun terrainPreview(layer: Long, size: Int): ByteArray? = nativeWork.run(null) { nativeTerrainPreview(nativeHandle, layer, size) }

    /** Real Camera: andar (m/s, + frente, 0 parado) e profundidade (× do frente/trás medido). */
    fun realCameraWalk(speed: Float, depth: Float): Boolean = nativeWork.run(false) { nativeRealCameraWalk(nativeHandle, speed, depth) }
    private external fun nativeRealCameraWalk(handle: Long, speed: Float, depth: Float): Boolean

    /** Sombras do objeto 3D: projeta / recebe. */
    fun setModelShadows(layer: Long, cast: Boolean, receive: Boolean): Boolean =
        nativeSetModelShadows(nativeHandle, layer, cast, receive)
    fun queryModelShadows(layer: Long, out: FloatArray): Boolean = nativeQueryModelShadows(nativeHandle, layer, out)
    fun modelUnlitColors(layer: Long): Boolean = nativeModelUnlitColors(nativeHandle, layer)
    fun setModelUnlitColors(layer: Long, enabled: Boolean): Boolean = nativeSetModelUnlitColors(nativeHandle, layer, enabled)

    /** Mostrar interior (dupla face) do objeto 3D: um passo de desfazer. */
    fun setModelInterior(layer: Long, on: Boolean): Boolean = nativeSetModelInterior(nativeHandle, layer, on)
    /** 1 = mostra o interior, 0 = não, −1 = não é objeto 3D. */
    fun queryModelInterior(layer: Long): Int = nativeQueryModelInterior(nativeHandle, layer)

    /**
     * Miniatura (bola de estúdio) do material [material] da camada 3D, [size]×[size]
     * em ARGB (o formato de `Bitmap.createBitmap(int[])`). Nulo = sem material.
     * Pode rodar fora da thread principal (a bola é calculada na CPU, com cache).
     */
    fun materialPreview(layer: Long, material: Int, size: Int): IntArray? =
        nativeWork.run<IntArray?>(null) { nativeMaterialPreview(nativeHandle, layer, material, size) }
    /** A bola de um material pronto do texto 3D (0..6). */
    fun text3dPresetPreview(preset: Int, size: Int): IntArray? =
        nativeWork.run<IntArray?>(null) { nativeText3DPresetPreview(nativeHandle, preset, size) }
    /** Cartão do painel Ambiente 3D: [kind] 0 pronto, 1 luz, 2 chão. [width]×[height] em ARGB. */
    fun sceneCardPreview(kind: Int, index: Int, width: Int, height: Int): IntArray? =
        nativeWork.run<IntArray?>(null) { nativeSceneCardPreview(nativeHandle, kind, index, width, height) }

    // --- 0.3.6 Textura do material (Engine::set_material_texture_*, EngineMedia.cpp) ----------
    /** Cobre o material com a imagem do arquivo [path] (um passo de desfazer). */
    fun setMaterialTextureImage(layer: Long, material: Int, path: String): Boolean =
        nativeWork.run(false) { nativeSetMaterialTextureImage(nativeHandle, layer, material, path) }
    /** Cobre o material com a camada [source] da composição (renderizada a cada quadro). */
    fun setMaterialTextureLayer(layer: Long, material: Int, source: Long): Boolean =
        nativeWork.run(false) { nativeSetMaterialTextureLayer(nativeHandle, layer, material, source) }
    /** Volta ao mapa do arquivo. */
    fun clearMaterialTexture(layer: Long, material: Int): Boolean =
        nativeWork.run(false) { nativeClearMaterialTexture(nativeHandle, layer, material) }
    /** out[0] = 0 nada, 1 imagem, 2 camada; out[1] = asset/camada. Devolve o nome do arquivo ou da camada. */
    fun queryMaterialTexture(layer: Long, material: Int, out: LongArray): String =
        nativeWork.run("") { nativeQueryMaterialTexture(nativeHandle, layer, material, out) ?: "" }
    /** As camadas que podem cobrir um material deste objeto (de cima para baixo). */
    fun materialTextureLayers(layer: Long): LongArray =
        nativeWork.run(LongArray(0)) { nativeMaterialTextureLayers(nativeHandle, layer) ?: LongArray(0) }
    private external fun nativeSetMaterialTextureImage(handle: Long, layer: Long, material: Int, path: String): Boolean
    private external fun nativeSetMaterialTextureLayer(handle: Long, layer: Long, material: Int, source: Long): Boolean
    private external fun nativeClearMaterialTexture(handle: Long, layer: Long, material: Int): Boolean
    private external fun nativeQueryMaterialTexture(handle: Long, layer: Long, material: Int, out: LongArray): String?
    private external fun nativeMaterialTextureLayers(handle: Long, layer: Long): LongArray?

    // --- Formas 3D (Engine::add_shape3d e família) -----------------------------------------
    /** Nova camada de forma 3D ([kind] = Shape3DKind 0..9). Id da camada, ou −Errc. */
    fun addShape3d(kind: Int, name: String): Long = nativeAddShape3d(nativeHandle, kind, name)
    fun layerTo3dObject(layer: Long, name: String): Long = nativeLayerTo3dObject(nativeHandle, layer, name)
    /** PNG com transparência vira Imagem 3D no mesmo lugar. Decodifica e traça: fora da thread principal. */
    fun layerToImage3d(layer: Long, path: String, name: String): Long = nativeLayerToImage3d(nativeHandle, layer, path, name)
    /** Receita: out[0] forma, out[1] partes, 5 por parte (RGBA sRGB, tem imagem). −1 = não é forma. */
    fun queryShape3d(layer: Long, out: FloatArray): Int = nativeQueryShape3d(nativeHandle, layer, out)
    /** Cor ([rgba] nula = mantém) e imagem ([image] nula = mantém, "" = tira) da parte (−1 = todas). */
    fun setShape3dPartStyle(layer: Long, part: Int, rgba: FloatArray?, image: String?): Boolean =
        nativeWork.run(false) { nativeSetShape3dPartStyle(nativeHandle, layer, part, rgba, image) }
    fun queryShapePbr(layer: Long, options: FloatArray): Int = nativeQueryShapePbr(nativeHandle, layer, options)
    fun setShapePbr(layer: Long, paths: Array<String?>, options: FloatArray): Int =
        nativeWork.run(32) { nativeSetShapePbr(nativeHandle, layer, paths, options) }
    /** Partes no cabeçote (Engine::kShapePartFloats cada). Devolve os floats precisos. */
    fun queryShape3dParts(layer: Long, out: FloatArray): Int = nativeQueryShape3dParts(nativeHandle, layer, out)
    fun setShape3dPart(layer: Long, part: Int, values: FloatArray, mask: Int, continuing: Boolean): Boolean =
        nativeSetShape3dPart(nativeHandle, layer, part, values, mask, continuing)
    fun toggleShape3dPartKey(layer: Long, part: Int): Int = nativeToggleShape3dPartKey(nativeHandle, layer, part)
    fun resetShape3dPart(layer: Long, part: Int): Boolean = nativeResetShape3dPart(nativeHandle, layer, part)
    fun queryShape3dPartGizmo(layer: Long, part: Int, length: Float, out: FloatArray, localSpace: Boolean): Boolean =
        nativeQueryShape3dPartGizmo(nativeHandle, layer, part, length, out, localSpace)
    fun shape3dPartMove(layer: Long, part: Int, axis: Int, amount: Float, out: FloatArray): Boolean =
        nativeShape3dPartMove(nativeHandle, layer, part, axis, amount, out)
    /**
     * Divide o cubo em [count] fatias (2..16) no eixo [axis] (0 X, 1 Y, 2 Z): a camada vira
     * um nulo 3D com as fatias filhas (Engine::split_shape3d). Id do nulo, ou −Errc.
     */
    fun splitShape3d(layer: Long, axis: Int, count: Int): Long = nativeSplitShape3d(nativeHandle, layer, axis, count)
    fun applyParticlePreset(layer: Long, preset: Int): Boolean = nativeApplyParticlePreset(nativeHandle, layer, preset)
    fun setParticleParam(layer: Long, param: Int, value: Float): Boolean = nativeSetParticleParam(nativeHandle, layer, param, value)
    fun queryParticles(layer: Long, out: FloatArray): Boolean = nativeQueryParticles(nativeHandle, layer, out)
    /** 8.2: camada que emite (Camada/Texto/Caminho/Malha); 0 = nenhuma. */
    fun setParticleSource(layer: Long, source: Long): Boolean = nativeSetParticleSource(nativeHandle, layer, source)
    /** 8.2: imagem da partícula — camada de imagem (ou asset de imagem); 0 = nenhuma. */
    fun setParticleTexture(layer: Long, image: Long): Boolean = nativeSetParticleTexture(nativeHandle, layer, image)
    /** 8.2: modelo 3D da partícula de malha (camada de modelo); 0 = nenhum. */
    fun setParticleMesh(layer: Long, model: Long): Boolean = nativeSetParticleMesh(nativeHandle, layer, model)
    /** 8.2: curva ao longo da vida (0 cor: pos,r,g,b; 1 tamanho e 2 opacidade: pos,valor). */
    fun setParticleLifeCurve(layer: Long, kind: Int, values: FloatArray, count: Int): Boolean =
        nativeSetParticleLifeCurve(nativeHandle, layer, kind, values, count)
    /** {fonte, camada da textura, malha, asset da textura}. */
    fun queryParticleLinks(layer: Long, out: LongArray): Boolean = nativeQueryParticleLinks(nativeHandle, layer, out)
    /** Pontos da curva `kind` em `out`; devolve quantos. */
    fun queryParticleCurve(layer: Long, kind: Int, out: FloatArray): Int = nativeQueryParticleCurve(nativeHandle, layer, kind, out)

    // Remapeamento de tempo / rampas.
    fun setTimeRemap(layer: Long, on: Boolean): Boolean = nativeSetTimeRemap(nativeHandle, layer, on)
    fun setTimeRemapValue(layer: Long, frame: Long, value: Float): Boolean = nativeSetTimeRemapValue(nativeHandle, layer, frame, value)
    fun applySpeedRamp(layer: Long, preset: Int): Boolean = nativeApplySpeedRamp(nativeHandle, layer, preset)

    // Desfoque de movimento.
    fun setMotionBlur(layer: Long, on: Boolean): Boolean = nativeSetMotionBlur(nativeHandle, layer, on)

    // Organização e papel da camada (7H).
    fun setLayerAdjustment(layer: Long, on: Boolean): Boolean = nativeSetLayerAdjustment(nativeHandle, layer, on)
    fun setLayerGuide(layer: Long, on: Boolean): Boolean = nativeSetLayerGuide(nativeHandle, layer, on)
    fun setLayerLabel(layer: Long, label: Int): Boolean = nativeSetLayerLabel(nativeHandle, layer, label)
    /**
     * Máscara de recorte: a camada só aparece onde a de baixo (ordem de desenho)
     * tem alfa. Criar exige `LayerRow.clipCandidate`; liberar solta também a
     * cadeia recortada logo acima. Um passo de desfazer.
     */
    fun setLayerClipToBelow(layer: Long, on: Boolean): Boolean = nativeSetLayerClipToBelow(nativeHandle, layer, on)
    // AE compositing (EngineAeCompositing.cpp).
    /** Preservar transparência (o T do AE): pinta só onde a pilha abaixo tem alfa. */
    fun setLayerPreserveTransparency(layer: Long, on: Boolean): Boolean = nativeSetLayerPreserveTransparency(nativeHandle, layer, on)
    /** Tímida (o Shy do AE): some da timeline com [setHideShy] ligado. */
    fun setLayerShy(layer: Long, on: Boolean): Boolean = nativeSetLayerShy(nativeHandle, layer, on)
    /** "Ocultar camadas tímidas" da composição atual. */
    fun setHideShy(on: Boolean): Boolean = nativeSetHideShy(nativeHandle, on)
    fun hideShy(): Boolean = nativeHideShy(nativeHandle)
    // AE layers (EngineAeLayers.cpp).
    /** Qualidade (o Quality do AE): 0 Melhor, 1 Rascunho, 2 Arame (só a prévia); sampling 0 bilinear, 1 bicúbica. */
    fun setLayerQuality(layer: Long, quality: Int, sampling: Int): Boolean = nativeSetLayerQuality(nativeHandle, layer, quality, sampling)
    /** Clipe de animação do modelo 3D: -1 = pose parada; senão o índice em [modelAnimationClips]. */
    fun setModelAnimationClip(layer: Long, clip: Int): Boolean = nativeSetModelAnimationClip(nativeHandle, layer, clip)
    fun modelAnimationClip(layer: Long): Int = nativeModelAnimationClip(nativeHandle, layer)
    /** Nomes dos clipes do arquivo (nome vazio = a UI numera). */
    fun modelAnimationClips(layer: Long): Array<String> = nativeModelAnimationClips(nativeHandle, layer) ?: emptyArray()
    // Painel do modelo 3D (EngineModelPanel.cpp): a regra mora no motor.
    /**
     * Animação: 0 Evolução (0..1; negativo = toca sozinho), 1 Repetir (0/1), 2 Velocidade
     * (com ◆, vira o keyframe no cabeçote); v76: 3 Começar em (0..1), 4 De trás para frente, 5 Ida e volta.
     */
    fun setModelAnimationParam(layer: Long, param: Int, value: Float): Boolean = nativeSetModelAnimationParam(nativeHandle, layer, param, value)
    /** ◆ da Evolução no cabeçote (liga/desliga). */
    fun toggleModelAnimationKey(layer: Long): Boolean = nativeToggleModelAnimationKey(nativeHandle, layer)
    /** v76: ◆ de um parâmetro da Animação (0 Evolução, 2 Velocidade). */
    fun toggleModelAnimationParamKey(layer: Long, param: Int): Boolean = nativeToggleModelAnimationParamKey(nativeHandle, layer, param)
    /**
     * [clipe, duração s, evolução parada (−1), evolução no cabeçote, repetir, velocidade, tem key, key aqui,
     * (v76) começar em, de trás para frente, ida e volta, velocidade tem key, key de velocidade aqui,
     * velocidade no cabeçote]; nulo = não é modelo.
     */
    fun queryModelAnimation(layer: Long): FloatArray? = nativeQueryModelAnimation(nativeHandle, layer)
    /** v76: posição do modelo — 0 assentar no chão, 1 centralizar, 2 ajustar à tela (um passo de desfazer). */
    fun placeModelLayer(layer: Long, mode: Int): Boolean = nativePlaceModelLayer(nativeHandle, layer, mode)
    fun resetLayerPosition(layer: Long): Boolean = nativeResetLayerPosition(nativeHandle, layer)
    /** v76: emissão do material no cabeçote {R, G, B lineares, força}; −1 = o modelo inteiro (1º material). */
    fun queryMaterialEmission(layer: Long, material: Int): FloatArray? = nativeQueryMaterialEmission(nativeHandle, layer, material)
    /** Visual do modelo inteiro: 0 Original, 1 Plástico, 2 Fosco, 3 Metal, 4 Cromo, 5 Ouro, 6 Vidro, 7 Neon (v76). */
    fun applyModelMaterialPreset(layer: Long, preset: Int): Boolean = nativeApplyModelMaterialPreset(nativeHandle, layer, preset)
    fun modelMaterialPreset(layer: Long): Int = nativeModelMaterialPreset(nativeHandle, layer)
    /** Os mesmos visuais numa parte só ([material]); 18.. = a biblioteca de materiais realistas. */
    fun applyModelMaterialPreset(layer: Long, preset: Int, material: Int): Boolean =
        nativeApplyModelMaterialPresetTo(nativeHandle, layer, preset, material)
    fun modelMaterialPreset(layer: Long, material: Int): Int = nativeModelMaterialPresetOf(nativeHandle, layer, material)
    /** Material avançado no cabeçote (Engine::query_material_lobes): 20 valores, 20 estados de ◆ (0/1/2) e o desenho em uso. */
    fun queryMaterialLobes(layer: Long, material: Int): FloatArray? = nativeQueryMaterialLobes(nativeHandle, layer, material)
    fun modelMaterialPresetPreview(layer: Long, preset: Int, size: Int): IntArray? =
        nativeWork.run<IntArray?>(null) { nativeModelMaterialPresetPreview(nativeHandle, layer, preset, size) }
    /** ◆ dos canais `paramMask` (bits R, G, B, opacidade, metal, rugosidade) do material (−1 = todos), num passo. */
    fun toggleMaterialKeys(layer: Long, material: Int, paramMask: Int): Boolean = nativeToggleMaterialKeys(nativeHandle, layer, material, paramMask)
    /** Guias da prévia (só na tela): bit 0 grade, bit 1 margens de ação/título, bit 2 réguas. */
    fun setPreviewGuides(flags: Int, gridSpacing: Float, rgb: Int, blend: Int) =
        nativeSetPreviewGuides(nativeHandle, flags, gridSpacing, rgb, blend)
    fun previewGuides(): Int = nativePreviewGuides(nativeHandle)
    /** Queda do feather da máscara: 0 suave, 1 linear (o atual vem no float 11 de `queryMasks`). */
    fun setMaskFalloff(layer: Long, mask: Int, falloff: Int): Boolean = nativeSetMaskFalloff(nativeHandle, layer, mask, falloff)
    // Lote M (EngineAeMasks.cpp): máscaras e rig do AE. Só o Aurea PC tem tela para isto.
    /** Chaves da máscara: 1 travada, 2 oculta, 4 RotoBezier; [change] = quais bits trocar. */
    fun setMaskFlags(layer: Long, mask: Int, flags: Int, change: Int): Boolean = nativeSetMaskFlags(nativeHandle, layer, mask, flags, change)
    fun pinLayerMasks(layer: Long, pinned: Boolean): Boolean = nativePinLayerMasks(nativeHandle, layer, pinned)
    /** Tensão do RotoBezier (0..1) do vértice; [point] < 0 = todos. */
    fun setMaskRotoTension(layer: Long, mask: Int, point: Int, tension: Float, continuing: Boolean): Boolean =
        nativeSetMaskRotoTension(nativeHandle, layer, mask, point, tension, continuing)
    /** Feather X e Y separados (px da camada); [y] < 0 = o Y acompanha o X. */
    fun setMaskFeatherXY(layer: Long, mask: Int, x: Float, y: Float, continuing: Boolean): Boolean =
        nativeSetMaskFeatherXY(nativeHandle, layer, mask, x, y, continuing)
    /** Pontos de feather: 5 floats por ponto (trecho, t, raio, tensão, segurar). Vazio tira todos. */
    fun setMaskFeatherPoints(layer: Long, mask: Int, points: FloatArray, continuing: Boolean): Boolean =
        nativeSetMaskFeatherPoints(nativeHandle, layer, mask, points, continuing)
    /** Floats necessários (Engine::query_mask_extras); só escreve se couber em [out]. */
    fun queryMaskExtras(layer: Long, mask: Int, out: FloatArray): Int = nativeQueryMaskExtras(nativeHandle, layer, mask, out)
    /** Free Transform Points: afim [m6] (a b c d tx ty, px da camada) nos pontos [indices] (vazio = todos). */
    fun transformMaskPoints(layer: Long, mask: Int, indices: IntArray, m6: FloatArray, continuing: Boolean): Boolean =
        nativeTransformMaskPoints(nativeHandle, layer, mask, indices, m6, continuing)
    /** Create Nulls from Paths: [pathKind] 0 máscara ([a] = id), 1 vetor ([a] grupo, [b] caminho);
     *  [mode] 0 pontos seguem nulos, 1 nulos seguem pontos, 2 traçar caminho. Nulos criados, ou −Errc. */
    fun createNullsFromPath(layer: Long, pathKind: Int, a: Int, b: Int, mode: Int, loop: Boolean): Int =
        nativeCreateNullsFromPath(nativeHandle, layer, pathKind, a, b, mode, loop)
    fun clearPathDrivers(layer: Long, pathKind: Int, a: Int, b: Int): Boolean = nativeClearPathDrivers(nativeHandle, layer, pathKind, a, b)
    fun clearPathFollow(layer: Long): Boolean = nativeClearPathFollow(nativeHandle, layer)
    /** Ligação da camada com um caminho (Engine::query_path_rig, 9 floats). */
    fun queryPathRig(layer: Long, out: FloatArray): Int = nativeQueryPathRig(nativeHandle, layer, out)
    /** Auto-trace. Síncrono (decodifica): fora da UI. Máscaras criadas, ou −Errc; [outLayer][0] = a camada que as recebeu. */
    fun autoTrace(
        layer: Long, channel: Int, threshold: Float, tolerance: Float, minArea: Float, cornerRoundness: Float,
        workArea: Boolean, newLayer: Boolean, invert: Boolean, outLayer: LongArray?,
    ): Int = nativeWork.run(-5) {
        nativeAutoTrace(nativeHandle, layer, channel, threshold, tolerance, minArea, cornerRoundness, workArea, newLayer, invert, outLayer)
    }
    // AE animation (EngineAeAnimation.cpp).
    /** Key do texto-fonte no cabeçote com o texto que aparece agora. Devolve o quadro LOCAL (-1 = recusado). */
    fun addTextSourceKey(layer: Long): Long = nativeAddTextSourceKey(nativeHandle, layer)
    /** Troca o conteúdo do key do quadro LOCAL [frame]. Um passo de desfazer. */
    fun setTextSourceKey(layer: Long, frame: Long, content: String): Boolean = nativeSetTextSourceKey(nativeHandle, layer, frame, content)
    fun deleteTextSourceKey(layer: Long, frame: Long): Boolean = nativeDeleteTextSourceKey(nativeHandle, layer, frame)
    /** Quadros LOCAIS dos keys do texto-fonte, em ordem. */
    fun textSourceKeys(layer: Long): LongArray = nativeTextSourceKeys(nativeHandle, layer)
    /** Auto-orientar: 0 desligado, 1 ao longo do caminho, 2 para a câmera. */
    fun setLayerAutoOrient(layer: Long, mode: Int): Boolean = nativeSetLayerAutoOrient(nativeHandle, layer, mode)
    fun layerAutoOrient(layer: Long): Int = nativeLayerAutoOrient(nativeHandle, layer)
    /** Câmera de dois nós (mira no Ponto de Interesse). */
    fun setCameraTwoNode(layer: Long, on: Boolean): Boolean = nativeSetCameraTwoNode(nativeHandle, layer, on)
    /** Ponto de Interesse (px do espaço do pai); [undo] falso = continuação de um arrasto. */
    fun setCameraPoi(layer: Long, x: Float, y: Float, z: Float, undo: Boolean = true): Boolean =
        nativeSetCameraPoi(nativeHandle, layer, x, y, z, undo)
    /** {dois nós (0/1), x, y, z} no cabeçote; nulo = não é câmera. */
    fun cameraPoi(layer: Long): FloatArray? = nativeCameraPoi(nativeHandle, layer)
    fun cameraTarget(layer: Long): Long = nativeCameraTarget(nativeHandle, layer)
    fun setCameraTarget(layer: Long, target: Long): Boolean = nativeSetCameraTarget(nativeHandle, layer, target)
    fun setLayerSolo(layer: Long, on: Boolean): Boolean = nativeSetLayerSolo(nativeHandle, layer, on)

    /** Aurea PC: só o som destas camadas toca; vazio = todas. */
    /** Junta num passo de desfazer tudo desde a marca; negativo só devolve a marca. */
    fun mergeUndo(mark: Long = -1L): Long = nativeMergeUndo(nativeHandle, mark)
    fun setSoundSolo(layers: LongArray): Boolean = nativeSetSoundSolo(nativeHandle, layers)
    /** Camadas cujo nome/texto contém [query] (sem maiúscula nem acento), da frente para o fundo. */
    fun searchLayers(query: String): LongArray = nativeSearchLayers(nativeHandle, query)
    fun setFrameBlend(layer: Long, mode: Int): Boolean = nativeSetFrameBlend(nativeHandle, layer, mode)
    fun setVectorBlur(layer: Long, amount: Float): Boolean = nativeSetVectorBlur(nativeHandle, layer, amount)

    // Fontes.
    fun listFonts(): String? = nativeWork.run(null) { nativeListFonts(nativeHandle) }
    fun importFont(path: String): String? = nativeWork.run(null) { nativeImportFont(nativeHandle, path) }
    fun importColorLut(layer: Long, effect: Int, path: String): Int = nativeWork.run(5) { nativeImportColorLut(nativeHandle, layer, effect, path) }
    fun colorLutName(layer: Long, effect: Int): String = nativeColorLutName(nativeHandle, layer, effect)
    /** Efeito de parte 3D já apontando para a parte `part` (0 = a 1ª). −1 = não entrou. */
    fun addPartEffect(layer: Long, type: Int, part: Int): Int = nativeAddPartEffect(nativeHandle, layer, type, part)
    /** Imagem do "Trocar textura 3D" (arquivo já copiado para o app). */
    fun setEffectImage(layer: Long, effect: Int, path: String): Boolean = nativeWork.run(false) { nativeSetEffectImage(nativeHandle, layer, effect, path) }
    fun effectImageName(layer: Long, effect: Int): String = nativeEffectImageName(nativeHandle, layer, effect)
    /** Nome de cada parte da camada 3D (vazio = sem nome no arquivo). */
    fun modelPartNames(layer: Long, includeJoints: Boolean = false): Array<String> = nativeModelPartNames(nativeHandle, layer, includeJoints) ?: emptyArray()
    fun setTextFont(layer: Long, family: String, weight: Int, italic: Boolean, path: String): Boolean =
        nativeSetTextFont(nativeHandle, layer, family, weight, italic, path)
    fun textFont(layer: Long): String? = nativeTextFont(nativeHandle, layer)
    fun setTextStyle(layer: Long, v: FloatArray): Boolean = nativeSetTextStyle(nativeHandle, layer, v)
    fun queryTextStyle(layer: Long, out: FloatArray): Boolean = nativeQueryTextStyle(nativeHandle, layer, out)
    /** 0.4.6: texto dinâmico — {ligado, de, até, casas, separador, curva, x1, y1, x2, y2} (`set_text_dynamic`). */
    fun setTextDynamic(layer: Long, v: DoubleArray): Boolean = nativeSetTextDynamic(nativeHandle, layer, v)
    /**
     * 0.5.2: preenchimento com textura do texto (`set_text_texture`): {tipo (0 lisa, 1..18, 19 imagem),
     * mapeamento, contorno, escala, rotação, desloc. x, y, contraste, brilho, tinta r g b a, velocidade,
     * relevo, ângulo da luz, semente}. A consulta traz mais 1: há imagem guardada.
     */
    fun setTextTexture(layer: Long, v: FloatArray): Boolean = nativeSetTextTexture(nativeHandle, layer, v)
    fun queryTextTexture(layer: Long): FloatArray? = nativeQueryTextTexture(nativeHandle, layer)
    fun setTextTextureImage(layer: Long, path: String): Boolean =
        nativeWork.run(false) { nativeSetTextTextureImage(nativeHandle, layer, path) }
    private external fun nativeSetTextTexture(handle: Long, layer: Long, v: FloatArray): Boolean
    private external fun nativeQueryTextTexture(handle: Long, layer: Long): FloatArray?
    private external fun nativeSetTextTextureImage(handle: Long, layer: Long, path: String): Boolean
    /** 0.4.6: repetir o vídeo além do fim da fonte. */
    fun setLayerMediaLoop(layer: Long, on: Boolean): Boolean = nativeSetLayerMediaLoop(nativeHandle, layer, on)
    /** 0.4.6: caminho curvo — tangentes do keyframe de posição (entrada xyz, saída xyz). */
    fun setPositionTangents(layer: Long, time: Long, v: FloatArray): Boolean = nativeSetPositionTangents(nativeHandle, layer, time, v)
    /** O caminho avaliado: [n, k, n×(x,y), k×(tempo, x, y, entrada x/y, saída x/y)] no espaço do pai. */
    fun queryPositionPath(layer: Long): FloatArray? = nativeQueryPositionPath(nativeHandle, layer)
    fun queryTextDynamic(layer: Long): DoubleArray? = nativeQueryTextDynamic(nativeHandle, layer)
    fun setTextSpan(layer: Long, start: Int, end: Int, hasColor: Boolean, r: Float, g: Float, b: Float, weight: Int, scale: Float): Boolean =
        nativeSetTextSpan(nativeHandle, layer, start, end, hasColor, r, g, b, weight, scale)
    fun clearTextSpans(layer: Long, start: Int, end: Int): Boolean = nativeClearTextSpans(nativeHandle, layer, start, end)
    fun queryTextAnimators(layer: Long): FloatArray? = nativeQueryTextAnimators(nativeHandle, layer)
    fun layerMediaPath(layer: Long): String? = nativeLayerMediaPath(nativeHandle, layer)

    /** "Substituir mídia": troca a fonte da camada de vídeo/imagem por um vídeo. id ou −código. */
    fun replaceLayerVideo(layer: Long, source: String, name: String, verifyUpgrade: Boolean = false): Long =
        nativeWork.run(-5L) { nativeReplaceLayerVideo(nativeHandle, layer, source, name, verifyUpgrade) }
    /** "Substituir mídia" por uma foto (RGBA8 em buffer direto, como [importImage]). */
    fun replaceLayerImage(layer: Long, rgba: ByteBuffer, width: Int, height: Int, name: String, source: String,
                          orientation: Int = 1): Long =
        nativeWork.run(-5L) { nativeReplaceLayerImage(nativeHandle, layer, rgba, width, height, name, source, orientation) }
    fun replaceLayerBitmap(layer: Long, bitmap: android.graphics.Bitmap, name: String, source: String, orientation: Int): Long =
        // Aurea PC: o Bitmap é do Skia, sem a função nativa do Android; vão os pixels.
        if (com.aurea.aurea.ui.platform.PlatformFeatures.linkMedia) {
            val pixels = ByteBuffer.allocateDirect(bitmap.width * bitmap.height * 4)
            bitmap.copyPixelsToBuffer(pixels); pixels.rewind()
            replaceLayerImage(layer, pixels, bitmap.width, bitmap.height, name, source, orientation)
        } else
        nativeWork.run(-5L) { nativeReplaceLayerBitmap(nativeHandle, layer, bitmap, name, source, orientation) }
    /** Arquivo de origem da camada de vídeo, áudio ou imagem (caminho ou URI); null = nenhum. */
    fun layerSourcePath(layer: Long): String? = nativeWork.run(null) { nativeLayerSourcePath(nativeHandle, layer) }
    /** Mídias de um `.aurea` fechado: 4 strings por mídia (gravado, legível, nome, tipo). null = não abre. */
    fun projectFileMedia(path: String): Array<String>? = nativeWork.run(null) { nativeProjectFileMedia(nativeHandle, path) }
    /**
     * 1.0.8 (erro 18): num `.aurea` FECHADO, troca o caminho gravado de cada mídia
     * (`pairs` = gravado, novo, gravado, novo…). Devolve quantas religou ou −Errc.
     */
    fun relinkProjectFileMedia(path: String, pairs: Array<String>): Int =
        nativeWork.run(-5) { nativeRelinkProjectFileMedia(nativeHandle, path, pairs) }
    /** Arquivo do projeto: [erro (0 = ok), incluídas, puladas]. `media` = 3 strings por mídia. */
    fun projectFilePlugins(path: String): Array<String>? = nativeWork.run(null) { nativeProjectFilePlugins(nativeHandle, path) }

    // --- Armazenamento (0.5.2, EngineStorage.cpp): a regra é do motor ---------
    /**
     * Apagar projetos: a mídia que SÓ eles usam. Chame com os projetos ainda no
     * disco. [bloqueado (0/1), bytes, ilegíveis, caminhos…]; null = sem motor.
     */
    fun mediaReleasePlan(projectsDir: String, deleted: Array<String>, roots: Array<String>, keep: Array<String>,
                         skip: Array<String>, editorOpen: Boolean): Array<String>? =
        nativeWork.run(null) { nativeMediaReleasePlan(nativeHandle, projectsDir, deleted, roots, keep, skip, editorOpen) }
    /**
     * [bloqueado, bytes usados, arquivos usados, bytes órfãos, arquivos órfãos, ilegíveis, órfãos…].
     * `skip` = projetos em quarentena (nunca lidos: contam como ilegíveis).
     */
    fun mediaStorageScan(projectsDir: String, roots: Array<String>, keep: Array<String>, skip: Array<String>,
                         minAgeSeconds: Long, anyFile: Boolean): Array<String>? =
        nativeWork.run(null) { nativeMediaStorageScan(nativeHandle, projectsDir, roots, keep, skip, minAgeSeconds, anyFile) }
    /** Apaga pela porta do motor (só dentro de `roots`, fora de `keep`): [bytes, arquivos, recusados]. */
    fun removeManagedMedia(paths: Array<String>, roots: Array<String>, keep: Array<String>): LongArray =
        nativeWork.run(null) { nativeRemoveManagedMedia(nativeHandle, paths, roots, keep) } ?: longArrayOf(0L, 0L, 0L)
    /** "Limpar PreRender": false = um PreRender está gravando agora. */
    fun clearPreRenderCache(): Boolean = nativeWork.run(false) { nativeClearPreRenderCache(nativeHandle) }
    /**
     * Quadros soltos de sequência (MediaStorage::plan_frame_folder): com o nome e a
     * chave de cada quadro, [erro (0 = ok), reaproveitada (1/0), pasta, cópia]. Pasta
     * reaproveitada = a mesma seleção já está no app: nada a copiar. Senão, copie
     * para `cópia` (.parcial) e entregue em [commitSequenceFrames].
     */
    fun planSequenceFrames(names: Array<String>, hashes: LongArray, sizes: LongArray): Array<String>? =
        nativeWork.run(null) { nativePlanSequenceFrames(nativeHandle, names, hashes, sizes) }
    /** Depois da cópia: [erro (0 = ok), reaproveitada (1/0), pasta]. Erro = a cópia já saiu. */
    fun commitSequenceFrames(staging: String): Array<String>? =
        nativeWork.run(null) { nativeCommitSequenceFrames(nativeHandle, staging) }
    /** Cancelou ou falhou no meio da cópia: a `.parcial` sai agora. */
    fun discardSequenceFrames(staging: String): Boolean =
        nativeWork.run(false) { nativeDiscardSequenceFrames(nativeHandle, staging) }
    /** `library` (1.2.0, F12): [fixado "1"/"0", favorito "1"/"0", tags...] — viaja no pacote. */
    fun exportProjectPackage(project: String, out: String, title: String, appVersion: String, media: Array<String>,
                             plugins: Array<String> = emptyArray(), library: Array<String> = emptyArray()): IntArray =
        nativeExportProjectPackage(project, out, title, appVersion, media, plugins, library) ?: intArrayOf(10, 0, 0)   // 10 = Errc::IoError
    /** [erro (0 = ok), título, versão do app, religadas, ausentes]. */
    fun importProjectPackage(pkg: String, projectOut: String, mediaDir: String): Array<String> =
        nativeImportProjectPackage(pkg, projectOut, mediaDir) ?: arrayOf("10", "", "", "0", "0", "0", "0", "")

    fun appendBackupProject(backup: String, project: String, index: Int, count: Int): Int =
        nativeAppendBackupProject(backup, project, index, count)

    fun restoreProjectBackup(backup: String, projects: String, media: String, batch: String): Array<String> =
        nativeRestoreProjectBackup(backup, projects, media, batch) ?: arrayOf("10", "0")
    fun extractModelArchive(archive: String, directory: String): Array<String>? = nativeExtractModelArchive(archive, directory)
    /** 1.2.0 (F7): material PBR em ZIP (ver PbrArchive.hpp); [código, n, por material…]. */
    fun importPbrArchive(archive: String, directory: String): Array<String> =
        nativeImportPbrArchive(archive, directory) ?: arrayOf("10", "0")
    fun createCaptions(layer: Long, texts: Array<String>, times: DoubleArray, ints: IntArray, floats: FloatArray): Int =
        nativeWork.run(-5) { nativeCreateCaptions(nativeHandle, layer, texts, times, ints, floats) }
    fun removeCaptions(layer: Long): Int = nativeRemoveCaptions(nativeHandle, layer)
    fun captionCount(layer: Long): Int = nativeCaptionCount(nativeHandle, layer)
    fun parseSrt(srt: String): String? = nativeParseSrt(srt)
    /** 0.4.1: o áudio da camada em trechos WAV 16 kHz (cortados nas pausas) em [dir], para a nuvem. */
    fun exportSpeechChunks(layer: Long, dir: String): List<Triple<Double, Double, String>> =
        nativeExportSpeechChunks(nativeHandle, layer, dir.toByteArray()).toString(Charsets.UTF_8).lineSequence().mapNotNull { line ->
            val f = line.split('\t', limit = 3)
            if (f.size != 3) null else Triple(f[0].toDoubleOrNull() ?: return@mapNotNull null, f[1].toDoubleOrNull() ?: return@mapNotNull null, f[2])
        }.toList()
    fun transcribeLocal(layer: Long, model: String, language: String, translateEnglish: Boolean = false): String =
        nativeWork.run("") { nativeTranscribeLocal(nativeHandle, layer, model.toByteArray(Charsets.UTF_8), language.toByteArray(Charsets.UTF_8), translateEnglish).toString(Charsets.UTF_8) }
    fun captionProgress(cancel: Boolean = false): Int = nativeWork.run(0) { nativeCaptionProgress(nativeHandle, cancel) }
    /** 1.0.8 Edição automática: relatório JSON (`{"ok":…}`); demora — chamar fora da thread da UI. */
    fun autoEdit(layer: Long, request: String): String =
        nativeWork.run("{\"ok\":false,\"error\":\"engine\"}") { nativeAutoEdit(nativeHandle, layer, request.toByteArray(Charsets.UTF_8)).toString(Charsets.UTF_8) }
    /** Etapa × 100 + porcentagem (1000 = pronto); [cancel] pede para parar. */
    fun autoEditProgress(cancel: Boolean = false): Int = nativeWork.run(0) { nativeAutoEditProgress(nativeHandle, cancel) }
    private external fun nativeAutoEdit(handle: Long, layer: Long, request: ByteArray): ByteArray
    /** 1.2.0 Biblioteca de edits: o edit de letra sobre a música [layer]; relatório JSON (`{"ok":…}`). */
    fun lyricEdit(layer: Long, request: String): String =
        nativeWork.run("{\"ok\":false,\"error\":\"engine\"}") { nativeLyricEdit(nativeHandle, layer, request.toByteArray(Charsets.UTF_8)).toString(Charsets.UTF_8) }
    private external fun nativeLyricEdit(handle: Long, layer: Long, request: ByteArray): ByteArray
    /** 01/2027 Modelos do editor (`Engine::mockup_command`): pedido e resposta em JSON. */
    fun mockup(request: String): String =
        nativeWork.run("{\"ok\":false,\"error\":\"engine\"}") { nativeMockup(nativeHandle, request.toByteArray(Charsets.UTF_8)).toString(Charsets.UTF_8) }
    private external fun nativeMockup(handle: Long, request: ByteArray): ByteArray
    private external fun nativeAutoEditProgress(handle: Long, cancel: Boolean): Int

    fun areaDeepLight(layer: Long, request: String): String =
        nativeWork.run("{\"ok\":false,\"error\":\"engine\"}") {
            nativeAreaDeepLight(nativeHandle, layer, request.toByteArray(Charsets.UTF_8)).toString(Charsets.UTF_8)
        }

    fun areaDeepLightProgress(cancel: Boolean = false): Int =
        nativeWork.run(-1) { nativeAreaDeepLightProgress(nativeHandle, cancel) }

    private external fun nativeAreaDeepLight(handle: Long, layer: Long, request: ByteArray): ByteArray
    private external fun nativeAreaDeepLightProgress(handle: Long, cancel: Boolean): Int

    /** 1.1.6 Cena 3D (IA): relevo + sujeito + câmera + luz em um toque (JSON). Vídeo analisa o recorte: fora da UI. */
    fun depthScene(layer: Long, request: String): String =
        nativeWork.run("{\"ok\":false,\"error\":\"engine\"}") {
            nativeDepthScene(nativeHandle, layer, request.toByteArray(Charsets.UTF_8)).toString(Charsets.UTF_8)
        }
    private external fun nativeDepthScene(handle: Long, layer: Long, request: ByteArray): ByteArray
    fun captionTracks(): String = nativeCaptionTracks(nativeHandle).toString(Charsets.UTF_8)
    fun saveCaptionBundle(layer: Long, name: String): String = nativeSaveCaptionBundle(nativeHandle, layer, name.toByteArray(Charsets.UTF_8)).toString(Charsets.UTF_8)
    fun applyCaptionBundle(layer: Long, data: String): Boolean = nativeApplyCaptionBundle(nativeHandle, layer, data.toByteArray(Charsets.UTF_8))
    private external fun nativeSaveCaptionBundle(handle: Long, layer: Long, name: ByteArray): ByteArray
    private external fun nativeApplyCaptionBundle(handle: Long, layer: Long, data: ByteArray): Boolean
    fun editCaptionTrack(layer: Long, command: String): Boolean = nativeEditCaptionTrack(nativeHandle, layer, command.toByteArray(Charsets.UTF_8))
    fun captionWordFrame(layer: Long, seconds: Double): Long = nativeCaptionWordFrame(nativeHandle, layer, seconds)
    private external fun nativeCaptionWordFrame(handle: Long, layer: Long, seconds: Double): Long
    /** 0.5.3: as legendas da faixa como SRT (ou WebVTT), nos tempos da timeline; vazio = sem faixa. */
    fun captionExport(layer: Long, vtt: Boolean): String = nativeCaptionExport(nativeHandle, layer, vtt).toString(Charsets.UTF_8)
    private external fun nativeCaptionExport(handle: Long, layer: Long, vtt: Boolean): ByteArray
    // 0.4.6: opções da legenda em JSON (o bloco "caption" do preset), com a aparência própria.
    fun createCaptionsJson(layer: Long, texts: Array<String>, times: DoubleArray, options: String): Int =
        nativeWork.run(-5) { nativeCreateCaptionsJson(nativeHandle, layer, texts, times, options.toByteArray(Charsets.UTF_8)) }
    /** Opções da faixa de legendas da camada (ou da faixa feita da fala dela); vazio = sem faixa. */
    fun captionOptions(layer: Long): String = nativeCaptionOptions(nativeHandle, layer).toString(Charsets.UTF_8)
    /** Troca estilo/aparência/tamanho/altura da faixa pronta (um passo de desfazer). */
    fun setCaptionOptions(layer: Long, options: String): Boolean = nativeSetCaptionOptions(nativeHandle, layer, options.toByteArray(Charsets.UTF_8))
    fun captionTemplates(): String = nativeCaptionTemplates().toString(Charsets.UTF_8)
    fun captionPreview(options: String): String = nativeCaptionPreview(options.toByteArray(Charsets.UTF_8)).toString(Charsets.UTF_8)
    /** As opções com o modelo [id] aplicado (estilo e aparência; o resto fica). Vazio = inválido. */
    fun captionWithTemplate(options: String, id: String): String =
        nativeCaptionWithTemplate(options.toByteArray(Charsets.UTF_8), id.toByteArray(Charsets.UTF_8)).toString(Charsets.UTF_8)
    private external fun nativeCaptionWithTemplate(options: ByteArray, id: ByteArray): ByteArray
    private external fun nativeCreateCaptionsJson(handle: Long, layer: Long, texts: Array<String>, times: DoubleArray, options: ByteArray): Int
    private external fun nativeCaptionOptions(handle: Long, layer: Long): ByteArray
    private external fun nativeSetCaptionOptions(handle: Long, layer: Long, options: ByteArray): Boolean
    private external fun nativeCaptionTemplates(): ByteArray
    private external fun nativeCaptionPreview(options: ByteArray): ByteArray
    private external fun nativeCaptionTracks(handle: Long): ByteArray
    private external fun nativeEditCaptionTrack(handle: Long, layer: Long, command: ByteArray): Boolean
    private external fun nativeExportSpeechChunks(handle: Long, layer: Long, dir: ByteArray): ByteArray
    private external fun nativeTranscribeLocal(handle: Long, layer: Long, model: ByteArray, language: ByteArray, translateEnglish: Boolean): ByteArray
    /** 1.2.0 Biblioteca de edits: a letra cantada da música (linhas início\tfim\tpalavra, segundos da mídia). */
    fun transcribeLyrics(layer: Long, model: String, language: String, hint: String = ""): String =
        nativeWork.run("") { nativeTranscribeLyrics(nativeHandle, layer, model.toByteArray(Charsets.UTF_8), language.toByteArray(Charsets.UTF_8),
            hint.toByteArray(Charsets.UTF_8)).toString(Charsets.UTF_8) }
    private external fun nativeTranscribeLyrics(handle: Long, layer: Long, model: ByteArray, language: ByteArray, hint: ByteArray): ByteArray
    private external fun nativeCaptionProgress(handle: Long, cancel: Boolean): Int
    fun isFillerWord(word: String): Boolean = nativeIsFillerWord(word)
    fun addTextAnimator(layer: Long, props: Int): Int = nativeAddTextAnimator(nativeHandle, layer, props)
    fun removeTextAnimator(layer: Long, index: Int): Boolean = nativeRemoveTextAnimator(nativeHandle, layer, index)
    fun duplicateTextAnimator(layer: Long, index: Int): Int = nativeDuplicateTextAnimator(nativeHandle, layer, index)
    fun moveTextAnimator(layer: Long, from: Int, to: Int): Boolean = nativeMoveTextAnimator(nativeHandle, layer, from, to)
    fun setTextAnimator(layer: Long, index: Int, v: FloatArray): Boolean = nativeSetTextAnimator(nativeHandle, layer, index, v)
    fun setTextAnimParam(layer: Long, index: Int, param: Int, value: Float): Boolean = nativeSetTextAnimParam(nativeHandle, layer, index, param, value)
    fun toggleTextAnimKey(layer: Long, index: Int, param: Int): Boolean = nativeToggleTextAnimKey(nativeHandle, layer, index, param)
    fun textAnimatorFields(layer: Long, index: Int): FloatArray? = nativeTextAnimatorFields(nativeHandle, layer, index)
    fun setTextAnimatorField(layer: Long, index: Int, field: Int, value: Float): Boolean = nativeSetTextAnimatorField(nativeHandle, layer, index, field, value)
    fun textAnimValues(layer: Long, index: Int, keys: IntArray): FloatArray? = nativeTextAnimValues(nativeHandle, layer, index, keys)
    fun addTextSelector(layer: Long, index: Int, type: Int): Int = nativeAddTextSelector(nativeHandle, layer, index, type)
    fun removeTextSelector(layer: Long, index: Int, selector: Int): Boolean = nativeRemoveTextSelector(nativeHandle, layer, index, selector)
    /** Animações prontas do texto (1.1.5): [replace] < 0 acrescenta; senão troca a do animador no mesmo desfazer. */
    fun applyTextMotion(layer: Long, motion: Int, replace: Int = -1): Int = nativeApplyTextMotion(nativeHandle, layer, motion, replace)
    fun resetTextMotion(layer: Long, index: Int): Boolean = nativeResetTextMotion(nativeHandle, layer, index)
    fun copyTextMotions(layer: Long, index: Int = -1): Int = nativeCopyTextMotions(nativeHandle, layer, index)
    fun pasteTextMotions(layer: Long): Int = nativePasteTextMotions(nativeHandle, layer)
    fun hasTextMotionClipboard(): Boolean = nativeHasTextMotionClipboard(nativeHandle)
    fun textMotionCatalog(): FloatArray = nativeTextMotionCatalog() ?: FloatArray(0)
    fun textMotionSample(motion: Int, progress: Float, out: FloatArray): Boolean = nativeTextMotionSample(motion, progress, out)
    fun applyTextPreset(layer: Long, preset: Int): Boolean = nativeApplyTextPreset(nativeHandle, layer, preset)
    /** 0.5.0: preset no modelo do Motion (efeitos de texto com keyframes; 0..9). */
    fun applyMotionTextPreset(layer: Long, preset: Int): Boolean = nativeApplyMotionTextPreset(nativeHandle, layer, preset)
    /** 0.4.4 Explodir texto: 0 letras, 1 palavras, 2 linhas. Quantas camadas criou (-1 = não deu). */
    fun explodeText(layer: Long, mode: Int, keepOriginal: Boolean = false): Int = nativeExplodeText(nativeHandle, layer, mode, keepOriginal)

    /** Animadores de camada: [LAYER_ANIM_FLOATS] floats cada (ver Engine::kLayerAnimFloats). */
    fun queryLayerAnimators(layer: Long): FloatArray? = nativeQueryLayerAnimators(nativeHandle, layer)
    /** Animação de texto 3D: 3 modos (entrada, saída, loop) × 5 (preset, unidade, duração s, atraso ms, unidades). */
    fun queryText3dAnim(layer: Long): FloatArray? = nativeQueryText3dAnim(nativeHandle, layer)
    fun applyText3dAnim(layer: Long, preset: Int, mode: Int, unit: Int, durationSec: Float, staggerMs: Float): Boolean =
        nativeApplyText3dAnim(nativeHandle, layer, preset, mode, unit, durationSec, staggerMs)
    fun addLayerAnimator(layer: Long): Int = nativeAddLayerAnimator(nativeHandle, layer)
    fun removeLayerAnimator(layer: Long, index: Int): Boolean = nativeRemoveLayerAnimator(nativeHandle, layer, index)
    fun setLayerAnimator(layer: Long, index: Int, v: FloatArray): Boolean = nativeSetLayerAnimator(nativeHandle, layer, index, v)
    fun setLayerAnimParam(layer: Long, index: Int, param: Int, value: Float): Boolean = nativeSetLayerAnimParam(nativeHandle, layer, index, param, value)
    fun toggleLayerAnimKey(layer: Long, index: Int, param: Int): Boolean = nativeToggleLayerAnimKey(nativeHandle, layer, index, param)
    fun copyLayerAnimators(layer: Long): Int = nativeCopyLayerAnimators(nativeHandle, layer)
    fun pasteLayerAnimators(ids: LongArray): Int = nativePasteLayerAnimators(nativeHandle, ids)
    fun layerAnimatorClipboard(): Int = nativeLayerAnimatorClipboard(nativeHandle)
    fun setLayerMotionBlurLength(layer: Long, factor: Float): Boolean = nativeSetLayerMotionBlurLength(nativeHandle, layer, factor)
    fun queryLayerMotionBlurLength(layer: Long): Float = nativeQueryLayerMotionBlurLength(nativeHandle, layer)
    fun setAdjustmentScope(layer: Long, scope: Int): Boolean = nativeSetAdjustmentScope(nativeHandle, layer, scope)
    fun queryAdjustmentScope(layer: Long): Int = nativeQueryAdjustmentScope(nativeHandle, layer)
    /** Escopo 2 do ajuste: põe/tira a camada da lista (a lista marcada do app antigo). */
    fun setAdjustmentTarget(layer: Long, target: Long, on: Boolean): Boolean = nativeSetAdjustmentTarget(nativeHandle, layer, target, on)
    fun queryAdjustmentTargets(layer: Long): LongArray = nativeQueryAdjustmentTargets(nativeHandle, layer) ?: LongArray(0)
    /** Presets do tipo de efeito: pares (id estável, nome do motor). */
    fun effectPresets(typeId: Int): List<Pair<String, String>> =
        (nativeEffectPresets(nativeHandle, typeId) ?: emptyArray()).toList().chunked(2).filter { it.size == 2 }.map { it[0] to it[1] }
    fun applyEffectPreset(layer: Long, effectId: Int, preset: Int): Boolean = nativeApplyEffectPreset(nativeHandle, layer, effectId, preset)
    // Correção de cor no modo de edição (0.3.0): papéis 1 = Filtro, 2 = Ajustar.
    fun ensureColorGrade(layer: Long, role: Int): Int = nativeWork.run(-1) { nativeEnsureColorGrade(nativeHandle, layer, role) }
    fun applyColorLook(layer: Long, effectId: Int, look: Int): Boolean =
        nativeWork.run(false) { nativeApplyColorLook(nativeHandle, layer, effectId, look) }
    fun resetColorGrade(layer: Long, effectId: Int): Boolean = nativeWork.run(false) { nativeResetColorGrade(nativeHandle, layer, effectId) }
    /** Miniaturas dos looks em [out]; [size] = largura, altura, quantidade. */
    fun renderColorLooks(maxDim: Int, out: java.nio.ByteBuffer, size: IntArray): Boolean =
        nativeRenderColorLooks(nativeHandle, maxDim, out, size)
    fun computeScopes(maxDim: Int, histogram: IntArray, waveform: ShortArray, parade: ShortArray, vectorscope: ShortArray,
                      size: IntArray): Boolean = nativeComputeScopes(nativeHandle, maxDim, histogram, waveform, parade, vectorscope, size)
    // Roto Brush do Rotobrush IA: pontos em px da composição (x,y intercalados).
    fun rotoAddStroke(layer: Long, effectId: Int, background: Boolean, radius: Float, xy: FloatArray, refine: Boolean = false): Boolean =
        nativeRotoAddStroke(nativeHandle, layer, effectId, background, radius, xy, refine)
    /** Um toque: a seleção por clique (px da composição). */
    fun rotoAddClick(layer: Long, effectId: Int, background: Boolean, x: Float, y: Float): Boolean =
        nativeRotoAddClick(nativeHandle, layer, effectId, background, x, y)
    fun rotoUndoStroke(layer: Long, effectId: Int): Boolean = nativeRotoUndoStroke(nativeHandle, layer, effectId)
    fun rotoPropagate(layer: Long, effectId: Int, freeze: Boolean = false): Boolean = nativeRotoPropagate(nativeHandle, layer, effectId, freeze)
    fun rotoCancel() = nativeRotoCancel(nativeHandle)
    fun rotoSetView(layer: Long, effectId: Int, mode: Int): Boolean = nativeRotoSetView(nativeHandle, layer, effectId, mode)
    /** [feitos, total, rodando, falhou, traços no quadro, traços no total] */
    /** [propagados, total, propagando, falhou, traços aqui, traços total, quadro atual pronto,
     *  quadros do clipe prontos, quadros do clipe, há traços] */
    fun rotoStatus(layer: Long, effectId: Int): LongArray =
        nativeRotoStatus(nativeHandle, layer, effectId)?.takeIf { it.size >= 10 } ?: LongArray(10)

    // AureaEnchance Image 1.0 (EngineImageEnhance.cpp): a foto da camada restaurada e ampliada
    // em segundo plano. Uma por vez; a prévia e o aplicar são lentos (fora da main).
    fun imageEnhanceAvailable(): Boolean = nativeImageEnhanceAvailable()
    /** 0 = começou; senão o código de erro do motor. */
    fun imageEnhanceStart(layer: Long, scale: Int): Int = nativeImageEnhanceStart(nativeHandle, layer, scale)
    fun imageEnhanceCancel() = nativeImageEnhanceCancel(nativeHandle)
    /** [estado (0 parado, 1 trabalhando, 2 pronto, 3 falhou, 4 cancelado), erro, progresso em
     *  milésimos, camada, escala, largura e altura de entrada, largura e altura de saída, GPU, ms]. */
    fun imageEnhanceStatus(): LongArray = nativeImageEnhanceStatus(nativeHandle)?.takeIf { it.size >= 11 } ?: LongArray(11)
    /** RGBA do original ou do resultado, com o lado maior até [maxSide]; [size] recebe largura e altura. */
    fun imageEnhancePreview(enhanced: Boolean, maxSide: Int, size: IntArray): ByteArray? =
        nativeWork.run<ByteArray?>(null) { nativeImageEnhancePreview(nativeHandle, enhanced, maxSide, size) }
    /** Troca a imagem da camada pelo resultado misturado com o original; um passo de desfazer. */
    fun imageEnhanceApply(amount: Float): Int = nativeWork.run(5) { nativeImageEnhanceApply(nativeHandle, amount) }
    fun imageEnhanceDiscard() = nativeImageEnhanceDiscard(nativeHandle)

    // Remover fundo (0.4.5, EngineBgRemove.cpp): a ação da camada (efeito + análise
    // do clipe), a análise com progresso/cancelamento e o estado para a interface.
    /** Id do efeito "Remover fundo" da camada (existente ou novo, com desfazer); -1 falhou. */
    fun bgRemoveApply(layer: Long): Int = nativeBgRemoveApply(nativeHandle, layer)
    fun bgRemoveAnalyze(layer: Long, effectId: Int): Boolean = nativeBgRemoveAnalyze(nativeHandle, layer, effectId)
    fun bgRemoveCancel() = nativeBgRemoveCancel(nativeHandle)
    /** [analisados, total, analisando, falhou (motivo), quadro atual pronto, quadros do clipe
     *  prontos, quadros do clipe, modelo efetivo, válido]. válido = 0: o render estava ocupado
     *  (mantenha o último estado). */
    fun bgRemoveStatus(layer: Long, effectId: Int): LongArray =
        nativeBgRemoveStatus(nativeHandle, layer, effectId)?.takeIf { it.size >= 9 } ?: LongArray(9)
    /** Há segmentador nativo de pessoa (no Android não há: o modelo embutido vale). */
    fun bgRemoveNativeAvailable(): Boolean = nativeBgRemoveNativeAvailable()
    // --- Headbop (0.5.2) ---
    fun headbopBegin(layer: Long, effectId: Int): Boolean = nativeHeadbopBegin(nativeHandle, layer, effectId)
    /** Quadros do formato do Motion Capture: [tempo s, pessoa, 33 × (x, y, z, confiança)]. */
    fun headbopPushFrames(data: FloatArray, frames: Int, aspect: Float): Boolean = nativeHeadbopPushFrames(nativeHandle, data, frames, aspect)
    /** Bloqueia (chame fora da main): rig + batidas, um passo de desfazer. */
    fun headbopAnalyze(): Boolean = nativeHeadbopAnalyze(nativeHandle)
    fun headbopCancel() = nativeHeadbopCancel(nativeHandle)
    /** [estado, progresso ×1000, pessoas, BPM ×100, quadros, rig, BPM em uso ×100, fonte da pose, válido]. */
    fun headbopStatus(layer: Long, effectId: Int): LongArray =
        nativeHeadbopStatus(nativeHandle, layer, effectId)?.takeIf { it.size >= 9 } ?: LongArray(9)
    fun headbopSetTaps(layer: Long, effectId: Int, times: DoubleArray): Boolean = nativeHeadbopSetTaps(nativeHandle, layer, effectId, times)
    fun headbopBake(layer: Long, effectId: Int): Int = nativeHeadbopBake(nativeHandle, layer, effectId)
    fun setGroupCameraPassThrough(layer: Long, on: Boolean): Boolean = nativeSetGroupCameraPassThrough(nativeHandle, layer, on)
    /** −1 = não é grupo. */
    fun queryGroupCameraPassThrough(layer: Long): Int = nativeQueryGroupCameraPassThrough(nativeHandle, layer)
    /** "Aceita luzes": a camada 2D no espaço 3D recebe as luzes da composição. */
    fun setLayerAcceptsLights(layer: Long, on: Boolean): Boolean = nativeSetLayerAcceptsLights(nativeHandle, layer, on)
    fun setContentBoundedPlayback(on: Boolean) = nativeSetContentBoundedPlayback(nativeHandle, on)
    fun queryNavigationEnd(): Long = nativeQueryNavigationEnd(nativeHandle)
    fun setLayer3D(layer: Long, on: Boolean): Boolean = nativeSetLayer3D(nativeHandle, layer, on)
    fun enableLayer3D(layer: Long): Boolean = nativeEnableLayer3D(nativeHandle, layer)
    /** −1 = camada sem a opção (câmera, luz, modelo 3D, áudio, nulo). */
    fun queryLayerAcceptsLights(layer: Long): Int = nativeQueryLayerAcceptsLights(nativeHandle, layer)
    /** Nulo = deu certo; senão o motivo da recusa. */
    fun addLayersToGroup(ids: LongArray, group: Long): String? = nativeAddLayersToGroup(nativeHandle, ids, group)
    fun removeLayerFromGroup(layer: Long): String? = nativeRemoveLayerFromGroup(nativeHandle, layer)

    // Presets (JSON do motor, formato em engine/include/aurea/project/Presets.hpp).
    /** kind 0 efeitos, 1 texto, 2 animação; parts (texto) 1 estilo, 2 animadores. Nulo = nada a salvar. */
    fun savePreset(layer: Long, kind: Int, name: String, parts: Int = 3): String? =
        nativeSavePreset(nativeHandle, layer, kind, name.toByteArray(Charsets.UTF_8), parts)?.toString(Charsets.UTF_8)
    /** Preset de efeitos com SÓ o efeito [effectId] (id da instância) e os keyframes dele. Nulo = não existe. */
    fun saveEffectPreset(layer: Long, effectId: Int, name: String): String? =
        nativeSaveEffectPreset(nativeHandle, layer, effectId, name.toByteArray(Charsets.UTF_8))?.toString(Charsets.UTF_8)
    /**
     * XML de projeto da referência (ou os bytes do pacote .zip/.amproj) → envelope JSON
     * {"preset", "name", "layer", "mapped", "skipped", "warnings", "error"}.
     * "preset" é o JSON de efeitos para [applyPreset]; vazio = nada aproveitável.
     */
    fun importAlightMotion(data: ByteArray): String =
        nativeImportAlightMotion(nativeHandle, data)?.toString(Charsets.UTF_8) ?: """{"preset":"","error":"motor indisponivel"}"""
    fun importAlightMotion(xml: String): String = importAlightMotion(xml.toByteArray(Charsets.UTF_8))
    /**
     * Preset (.ffx) ou script (.jsx) do After Effects na camada [layer] (0 =
     * nenhuma; o script pode criar camadas), num passo de desfazer. O caminho
     * é um arquivo já copiado para a pasta do app. Devolve o relatório JSON:
     * {"ok":bool,"kind":"ffx|jsx","effects":n,"keyframes":n,"layers":n,
     *  "expressions":n,"animators":n,"skipped":[{"kind","name","reason","line"}],
     *  "notes":[…],"message":"…"}.
     */
    fun importAeFile(path: String, layer: Long): String =
        nativeImportAeFile(nativeHandle, path.toByteArray(Charsets.UTF_8), layer)?.toString(Charsets.UTF_8)
            ?: """{"ok":false,"skipped":[],"notes":[],"message":"motor indisponivel"}"""
    /** O mesmo com os bytes já lidos (ex.: content://); [fileName] só dá a extensão. */
    /** [textAnimatorPro] (0.4.6): animadores de texto do .ffx viram efeitos Text Animator Pro (editáveis). */
    fun importAeData(data: ByteArray, fileName: String, layer: Long, textAnimatorPro: Boolean = false): String =
        nativeImportAeData(nativeHandle, data, fileName.toByteArray(Charsets.UTF_8), layer, textAnimatorPro)?.toString(Charsets.UTF_8)
            ?: """{"ok":false,"skipped":[],"notes":[],"message":"motor indisponivel"}"""
    fun importAeProjectFile(inputPath: String, outputPath: String, title: String): String =
        nativeImportAeProjectFile(inputPath.toByteArray(Charsets.UTF_8), outputPath.toByteArray(Charsets.UTF_8),
            title.toByteArray(Charsets.UTF_8))?.toString(Charsets.UTF_8).orEmpty()
    /** Um passo de desfazer. Nulo = aplicado; senão, o motivo. `duration` > 0 estica a animação. */
    fun applyPreset(layer: Long, json: String, duration: Long = 0): String? =
        nativeApplyPreset(nativeHandle, layer, json.toByteArray(Charsets.UTF_8), duration)?.toString(Charsets.UTF_8)
    fun makeCaptionPreset(name: String, ints: IntArray, floats: FloatArray): String? =
        nativeMakeCaptionPreset(name.toByteArray(Charsets.UTF_8), ints, floats)?.toString(Charsets.UTF_8)
    fun parseCaptionPreset(json: String): FloatArray? = nativeParseCaptionPreset(json.toByteArray(Charsets.UTF_8))
    fun makeCurvePreset(name: String, interp: Int, x1: Float, y1: Float, x2: Float, y2: Float, power: Int = 1): String? =
        nativeMakeCurvePreset(name.toByteArray(Charsets.UTF_8), interp, x1, y1, x2, y2, power)?.toString(Charsets.UTF_8)
    /** [interp, x1, y1, x2, y2]; nulo = não é um preset de curva válido. */
    fun parseCurvePreset(json: String): FloatArray? = nativeParseCurvePreset(json.toByteArray(Charsets.UTF_8))
    // --- Expressões (motor: expr/Expression.hpp) ---------------------------------
    /**
     * Grava o MESMO texto em todas as [keys] num passo de desfazer (Posição =
     * X e Y); vazio remove. Nulo = camada/propriedade inválida.
     */
    fun setExpression(layer: Long, keys: List<TrackKey>, source: String): ExpressionDiag? =
        ExpressionDiag.decode(nativeSetExpression(nativeHandle, layer, packKeys(keys), source.toByteArray(Charsets.UTF_8)))
    fun setExpressionEnabled(layer: Long, keys: List<TrackKey>, enabled: Boolean): Boolean =
        nativeSetExpressionEnabled(nativeHandle, layer, packKeys(keys), enabled)
    private fun packKeys(keys: List<TrackKey>): IntArray =
        IntArray(keys.size * 3) { i -> keys[i / 3].let { k -> when (i % 3) { 0 -> k.property; 1 -> k.effectIndex; else -> k.paramIndex } } }
    /** Estado no playhead (avaliada agora: o erro de execução é o do instante visto). */
    fun queryExpression(layer: Long, key: TrackKey): ExpressionInfo? =
        ExpressionInfo.decode(nativeQueryExpression(nativeHandle, layer, key.property, key.effectIndex, key.paramIndex))
    fun queryExpressions(layer: Long): List<ExpressionRow> = ExpressionRow.decode(nativeQueryExpressions(nativeHandle, layer))
    /** Só a sintaxe, sem gravar (validação enquanto digita). */
    fun checkExpressionSyntax(source: String): ExpressionDiag =
        ExpressionDiag.decode(nativeCheckExpressionSyntax(source.toByteArray(Charsets.UTF_8))) ?: ExpressionDiag.OK
    /** PowerManager.THERMAL_STATUS_* → o preview reduz o que é caro sob calor. */
    fun setThermal(status: Int) = nativeSetThermal(nativeHandle, status)
    /**
     * 0.5.3 (P0-1): degrau de memória do export, 0..3 (state/ExportKillMemory.kt):
     * quantas vezes seguidas o sistema matou o app no meio de um export. O motor
     * aperta o orçamento de memória do próximo por ele. Chamar antes de startExport.
     */
    fun setExportMemoryStep(step: Int) = nativeSetExportMemoryStep(nativeHandle, step)
    fun queryTimeRemap(layer: Long, out: FloatArray): Int = nativeQueryTimeRemap(nativeHandle, layer, out)
    fun timeRemapCurrentSource(layer: Long): Double = nativeWork.run(Double.NaN) { nativeQueryTimeRemapCurrentSource(nativeHandle, layer) }

    // Rastreio de câmera 3D.
    fun startMotionTrack(layer: Long, tool: Int, model: Int, backward: Boolean, points: FloatArray, feature: Float, search: Float,
                         confidence: Float = .65f, validateBack: Boolean = false): Boolean =
        nativeStartMotionTrack(nativeHandle, layer, tool, model, backward, points, feature, search, confidence, validateBack)
    fun cancelMotionTrack() = nativeCancelMotionTrack(nativeHandle)
    fun startMotionRepair(layer: Long, tool: Int, first: Int, last: Int, points: FloatArray): Boolean =
        nativeStartMotionRepair(nativeHandle, layer, tool, first.toLong(), last.toLong(), points)
    fun finishMotionRepair(accept: Boolean): Boolean = nativeFinishMotionRepair(nativeHandle, accept)
    fun pauseMotionTrack(paused: Boolean) = nativePauseMotionTrack(nativeHandle, paused)
    fun motionTrackReview(source: Long): FloatArray = nativeMotionTrackReview(nativeHandle, source) ?: FloatArray(0)
    fun motionTrackTrail(source: Long, frame: Int): FloatArray =
        nativeMotionTrackTrail(nativeHandle, source, frame.toLong()) ?: FloatArray(0)
    fun motionTrackCsv(source: Long): String? = nativeMotionTrackCsv(nativeHandle, source)
    fun applyLandmarkTracks(source: Long, rows: FloatArray, face: Boolean): Int =
        nativeApplyLandmarkTracks(nativeHandle, source, rows, face)
    fun restoreMotionTrack(layer: Long): Boolean = nativeRestoreMotionTrack(nativeHandle, layer)
    fun motionTrackSource(): Long = nativeMotionTrackSource(nativeHandle)
    fun motionTrackFeatures(frame: Int, out: FloatArray): Int = nativeMotionTrackFeatures(nativeHandle, frame.toLong(), out)
    fun motionTrackStatus(out: FloatArray): String = nativeMotionTrackStatus(nativeHandle, out) ?: ""
    fun applyMotionTrack(target: Long, apply: Int, lock: Boolean, smooth: Float, maxScale: Float, crop: Int): Long = nativeApplyMotionTrack(nativeHandle, target, apply, lock, smooth, maxScale, crop)
    private external fun nativeStartMotionTrack(handle: Long, layer: Long, tool: Int, model: Int, backward: Boolean, points: FloatArray, feature: Float, search: Float, confidence: Float, validateBack: Boolean): Boolean
    private external fun nativeCancelMotionTrack(handle: Long)
    private external fun nativeStartMotionRepair(handle: Long, layer: Long, tool: Int, first: Long, last: Long, points: FloatArray): Boolean
    private external fun nativeFinishMotionRepair(handle: Long, accept: Boolean): Boolean
    private external fun nativePauseMotionTrack(handle: Long, paused: Boolean)
    private external fun nativeMotionTrackReview(handle: Long, source: Long): FloatArray?
    private external fun nativeMotionTrackTrail(handle: Long, source: Long, frame: Long): FloatArray?
    private external fun nativeMotionTrackCsv(handle: Long, source: Long): String?
    private external fun nativeApplyLandmarkTracks(handle: Long, source: Long, rows: FloatArray, face: Boolean): Int
    private external fun nativeRestoreMotionTrack(handle: Long, layer: Long): Boolean
    private external fun nativeMotionTrackFeatures(handle: Long, frame: Long, out: FloatArray): Int
    private external fun nativeMotionTrackStatus(handle: Long, out: FloatArray): String?
    private external fun nativeMotionTrackSource(handle: Long): Long
    private external fun nativeApplyMotionTrack(handle: Long, target: Long, apply: Int, lock: Boolean, smooth: Float, maxScale: Float, crop: Int): Long
    fun startCameraTrack(layer: Long, mode: Int): Boolean = nativeStartCameraTrack(nativeHandle, layer, mode)
    fun cameraTrackReconstruction(source: Long, frame: Int): FloatArray =
        nativeCameraTrackReconstruction(nativeHandle, source, frame.toLong()) ?: FloatArray(0)
    private external fun nativeCameraTrackReconstruction(handle: Long, source: Long, frame: Long): FloatArray?
    /** motion: 0 auto, 1 típico, 2 tripé, 3 cena quase plana; shotType: 0 FOV fixa, 1 zoom variável,
     *  2 FOV informada (knownFov > 0); lens: 1 = estimar a distorção radial (k1; k2 se estável). */
    fun startCameraTrack(layer: Long, mode: Int, motion: Int, knownFov: Float, shotType: Int, lens: Int): Boolean =
        nativeStartCameraTrackEx(nativeHandle, layer, mode, motion, knownFov, shotType, lens)
    fun refineCameraTrack(remove: Boolean, motion: Int, fov: Float, shotType: Int, lens: Int): Boolean =
        nativeRefineCameraTrackEx(nativeHandle, remove, motion, fov, shotType, lens)
    /** Por quadro: (FOV°, erro médio em px da fonte; −1 = sem pose). Devolve quantos quadros. */
    fun cameraTrackFrameInfo(out: FloatArray): Int = nativeCameraTrackFrameInfo(nativeHandle, out)
    /** "Distorção da lente" com o k1/k2 do solve: id do efeito, ou negativo (código do erro). */
    fun addCameraTrackLensEffect(layer: Long, redistort: Boolean): Long = nativeAddCameraTrackLensEffect(nativeHandle, layer, redistort)
    fun cancelCameraTrack() = nativeCancelCameraTrack(nativeHandle)
    fun refineCameraTrack(remove: Boolean, motion: Int, fov: Float): Boolean = nativeRefineCameraTrack(nativeHandle, remove, motion, fov)
    fun cameraTrackTarget(frame: Long, out: FloatArray): Int = nativeCameraTrackTarget(nativeHandle, frame, out)
    fun calibrateCameraScene(operation: Int, distance: Float): Boolean = nativeCalibrateCameraScene(nativeHandle, operation, distance)
    fun placeModelOnTrack(layer: Long): Boolean = nativePlaceModelOnTrack(nativeHandle, layer)
    private external fun nativeCameraTrackTarget(handle: Long, frame: Long, out: FloatArray): Int
    private external fun nativeCalibrateCameraScene(handle: Long, operation: Int, distance: Float): Boolean
    private external fun nativePlaceModelOnTrack(handle: Long, layer: Long): Boolean
    private external fun nativeRefineCameraTrack(handle: Long, remove: Boolean, motion: Int, fov: Float): Boolean
    /** out[0..10]: estado, progresso, quadros, resolvidos, rastros, pontos, erro px (análise), confiança, FOV°,
     *  só rotação, do cache. Com out.size >= 22, também out[11..21]: tipo de tomada, método, FOV inicial°,
     *  FOV final°, FOV mín°, FOV máx°, k1, k2, lente resolvida (0/1), k2 resolvido (0/1), erro médio em px da fonte. */
    fun cameraTrackStatus(out: FloatArray): String? = nativeCameraTrackStatus(nativeHandle, out)
    fun applyCameraTrack(frame: Long = -1, rect: FloatArray? = null): Long = nativeApplyCameraTrack(nativeHandle, frame, rect?.get(0) ?: 0f, rect?.get(1) ?: 0f, rect?.get(2) ?: 0f, rect?.get(3) ?: 0f)
    fun cameraTrackFeatures(frame: Long, out: FloatArray): Int = nativeCameraTrackFeatures(nativeHandle, frame, out)
    fun restoreCameraTrack(layer: Long): Boolean = nativeRestoreCameraTrack(nativeHandle, layer)
    fun cameraTrackDetails(frame: Long, out: FloatArray): Int = nativeCameraTrackDetails(nativeHandle, frame, out)
    fun selectCameraTrackPoints(ids: IntArray, operation: Int = 0): Int = nativeSelectCameraTrackPoints(nativeHandle, ids, operation)
    fun selectCameraTrackPolygon(frame: Long, xy: FloatArray, operation: Int, goodPointsOnly: Boolean): Int =
        nativeSelectCameraTrackPolygon(nativeHandle, frame, xy, operation, goodPointsOnly)
    fun createCameraTrackObject(kind: Int): Long = nativeCreateCameraTrackObject(nativeHandle, kind)
    fun editTimeRemapKey(layer: Long, index: Int, frame: Long, value: Float, interp: Int): Int =
        nativeEditTimeRemapKey(nativeHandle, layer, index, frame, value, interp)
    fun removeTimeRemapKey(layer: Long, index: Int): Boolean = nativeRemoveTimeRemapKey(nativeHandle, layer, index)
    /** Gráfico de velocidade (`query_speed_curve`): cabeçalho de 8, amostras e chaves (tempo, ×, interpolação). */
    fun querySpeedCurve(layer: Long, samples: Int, out: FloatArray): Int = nativeQuerySpeedCurve(nativeHandle, layer, samples, out)
    /** Curva pronta: 0 plana, 1 montagem, 2 herói, 3 bala, 4 entrada rápida, 5 saída rápida, 6 pulo, 7 suavizar, 8 tirar. */
    fun applySpeedCurve(layer: Long, preset: Int): Boolean = nativeApplySpeedCurve(nativeHandle, layer, preset)
    fun editSpeedKey(layer: Long, index: Int, frame: Long, speed: Float, interp: Int): Int =
        nativeEditSpeedKey(nativeHandle, layer, index, frame, speed, interp)
    fun removeSpeedKey(layer: Long, index: Int): Boolean = nativeRemoveSpeedKey(nativeHandle, layer, index)
    /** Câmeras do arquivo do modelo 3D (glTF/FBX); a importação já as põe na timeline. */
    fun modelCameraCount(layer: Long): Int = nativeModelCameraCount(nativeHandle, layer)
    /** Ossos posáveis do modelo (`query_model_bones`, BONE_FLOATS por osso); array curto devolve o tamanho pedido. */
    fun queryModelBones(layer: Long, out: FloatArray?): Int = nativeQueryModelBones(nativeHandle, layer, out)
    /** Dedo na cena 3D: gira o osso como trackball (px da composição; twist em graus em volta do olhar). */
    fun dragBone(layer: Long, node: Int, dx: Float, dy: Float, twist: Float, continuing: Boolean): Boolean =
        nativeDragBone(nativeHandle, layer, node, dx, dy, twist, continuing)
    /** Keyframe do osso no cabeçote (node −1 = todos): 1 marcou, 0 tirou, −1 fora da camada. */
    fun toggleBoneKey(layer: Long, node: Int): Int = nativeToggleBoneKey(nativeHandle, layer, node)
    fun resetBonePose(layer: Long, node: Int): Boolean = nativeResetBonePose(nativeHandle, layer, node)
    // Esqueleto 3D (0.4.5) — Engine::query_bone_gizmo e família (EngineRigSkeleton.cpp).
    /** Anéis do osso (BONE_GIZMO_FLOATS): junta na tela, na frente, e U/V (x, y, z) por eixo local; 0 = sem osso. */
    fun queryBoneGizmo(layer: Long, node: Int, radius: Float, out: FloatArray?): Int =
        nativeQueryBoneGizmo(nativeHandle, layer, node, radius, out)
    /** Dedo no anel [axis] (0..2 eixo local, 3 = em volta do olhar), px da composição. */
    fun dragBoneRing(layer: Long, node: Int, axis: Int, x0: Float, y0: Float, x1: Float, y1: Float, radius: Float, continuing: Boolean): Boolean =
        nativeDragBoneRing(nativeHandle, layer, node, axis, x0, y0, x1, y1, radius, continuing)
    /** Rotações em lote, 4 floats por osso {nó, X, Y, Z °}: um passo de desfazer. */
    fun setBoneRotations(layer: Long, values: FloatArray, continuing: Boolean): Boolean =
        nativeSetBoneRotations(nativeHandle, layer, values, continuing)
    fun boneMirrorPartner(layer: Long, node: Int): Int = nativeBoneMirrorPartner(nativeHandle, layer, node)
    /** node ≥ 0: o osso espelhado no par; −1: troca os lados da pose inteira. */
    fun mirrorBonePose(layer: Long, node: Int): Boolean = nativeMirrorBonePose(nativeHandle, layer, node)
    /** IK simples: a ponta anda (dx, dy) px e os dois ossos acima seguem. */
    fun dragBoneIk(layer: Long, node: Int, dx: Float, dy: Float, continuing: Boolean): Boolean =
        nativeDragBoneIk(nativeHandle, layer, node, dx, dy, continuing)
    // AutoRig 3D (0.3.6 BETA) — Engine::humanoid_* / autorig_* (rig/AutoRig.hpp).
    /** 0 sem esqueleto, 1 esqueleto não humanoide, 2 rig compatível, 3 AutoRig; −1 sem motor. */
    fun humanoidStatus(layer: Long): Int = nativeHumanoidStatus(nativeHandle, layer)
    /** Começa o AutoRig (thread do motor); acompanhe com [autoRigProgress]. */
    fun autoRigStart(layer: Long): Boolean = nativeAutoRigStart(nativeHandle, layer)
    /** [0] estado (0 parado, 1 processando, 2 pronto, 3 falhou, 4 cancelado), [1] progresso 0..1, [2] erro. */
    fun autoRigProgress(): FloatArray = FloatArray(3).also { nativeAutoRigProgress(nativeHandle, it) }
    fun autoRigCancel() = nativeAutoRigCancel(nativeHandle)
    /** HUMANOID_JOINT_FLOATS por osso canônico (17); array curto devolve o tamanho pedido. */
    fun queryHumanoidJoints(layer: Long, out: FloatArray?): Int = nativeQueryHumanoidJoints(nativeHandle, layer, out)
    fun humanoidMoveJoint(layer: Long, bone: Int, x: Float, y: Float): Boolean = nativeHumanoidMoveJoint(nativeHandle, layer, bone, x, y)
    fun humanoidAssignBone(layer: Long, bone: Int, node: Int): Boolean = nativeHumanoidAssignBone(nativeHandle, layer, bone, node)
    fun modelNodeName(layer: Long, node: Int): String = nativeModelNodeName(nativeHandle, layer, node) ?: ""
    /** 0.5.2 "Prender a um osso": os ossos do modelo onde uma camada pode ser presa. */
    fun modelAttachBones(model: Long): IntArray = nativeModelAttachBones(nativeHandle, model) ?: IntArray(0)
    /** Prende [layer] à junta [node] do modelo [model] (−1 = solta do osso). Um passo de desfazer. */
    fun setLayerParentBone(layer: Long, model: Long, node: Int): Boolean = nativeSetLayerParentBone(nativeHandle, layer, model, node)
    fun layerParentBone(layer: Long): Int = nativeLayerParentBone(nativeHandle, layer)
    fun dragBoneTranslate(layer: Long, node: Int, dx: Float, dy: Float, continuing: Boolean): Boolean =
        nativeDragBoneTranslate(nativeHandle, layer, node, dx, dy, continuing)
    fun humanoidSetIk(layer: Long, limb: Int, on: Boolean): Boolean = nativeHumanoidSetIk(nativeHandle, layer, limb, on)
    /** HUMANOID_IK_FLOATS por membro (4): ligado, alvo x/y, polo x/y, key no cabeçote, peso. */
    fun queryHumanoidIk(layer: Long, out: FloatArray?): Int = nativeQueryHumanoidIk(nativeHandle, layer, out)
    fun dragHumanoidIk(layer: Long, limb: Int, pole: Boolean, dx: Float, dy: Float, continuing: Boolean): Boolean =
        nativeDragHumanoidIk(nativeHandle, layer, limb, pole, dx, dy, continuing)
    fun toggleHumanoidIkKey(layer: Long, limb: Int): Int = nativeToggleHumanoidIkKey(nativeHandle, layer, limb)
    // Motion Capture (0.3.6 BETA) — Engine::mocap_* (rig/Mocap.hpp).
    /** humanoid_status da camada (2/3 = rig pronto; 0/1 = oferecer AutoRig) ou −1. */
    fun mocapBegin(layer: Long): Int = nativeMocapBegin(nativeHandle, layer)
    /** [MOCAP_FRAME_FLOATS] por quadro: tempo, tem 3D, 33 × (x, y, z, confiança). */
    fun mocapPushFrames(data: FloatArray, frames: Int, aspect: Float): Boolean = nativeMocapPushFrames(nativeHandle, data, frames, aspect)
    /** Bloqueia (chame fora da main). [intensidade, suavização, velocidade, giro°, chão, foot lock, IK mãos, quadril]. */
    fun mocapAnalyze(params: FloatArray): Boolean = nativeMocapAnalyze(nativeHandle, params)
    fun mocapCancel() = nativeMocapCancel(nativeHandle)
    fun mocapProgress(): Float = nativeMocapProgress(nativeHandle)
    /** 12 floats: quadros, duração, 3D, aviso, incerteza ×6 (tronco, cabeça, braços, pernas), pé preso, interpolado. */
    fun mocapReport(): FloatArray = FloatArray(12).also { nativeMocapReport(nativeHandle, it) }
    fun mocapPreview(on: Boolean): Boolean = nativeMocapPreview(nativeHandle, on)
    fun mocapApply(): Int = nativeMocapApply(nativeHandle)
    fun mocapEnd() = nativeMocapEnd(nativeHandle)
    fun addModelCameras(layer: Long): Int = nativeAddModelCameras(nativeHandle, layer)
    /** Ao contrário: espelha a curva de tempo no clipe (liga o remapeamento se preciso). */
    fun reverseTimeRemap(layer: Long): Boolean = nativeReverseTimeRemap(nativeHandle, layer)
    fun setKeepPitch(layer: Long, on: Boolean): Boolean = nativeSetKeepPitch(nativeHandle, layer, on)
    fun setCompositionMotionBlur(on: Boolean) = nativeSetCompositionMotionBlur(nativeHandle, on)
    fun setShutterAngle(degrees: Float) = nativeSetShutterAngle(nativeHandle, degrees)
    /** > 0 = ligado; |valor| − 1 = obturador em graus; 0 = sem projeto. */
    fun motionBlurState(): Float = nativeMotionBlurState(nativeHandle)
    fun queryMotionBlurSettings(): MotionBlurSettings? = nativeWork.run<MotionBlurSettings?>(null) {
        val values = FloatArray(7)
        if (nativeQueryMotionBlurSettings(nativeHandle, values)) MotionBlurSettings.fromNative(values) else null
    }
    /** Motion blur 3D: true = rápido (vetores), false = alta qualidade (amostras). Desfazível. */
    fun setMotionBlurVector(on: Boolean): Boolean = nativeWork.run(false) {
        nativeSetMotionBlurVector(nativeHandle, on)
    }
    fun setMotionBlurSettings(settings: MotionBlurSettings): Boolean = nativeWork.run(false) {
        nativeSetMotionBlurSettings(nativeHandle, settings.enabled, settings.angle, settings.phase,
            settings.samples, settings.adaptiveLimit)
    }

    /** Modo Edição (timeline magnética) da composição atual. */
    fun setEditMode(on: Boolean) = nativeSetEditMode(nativeHandle, on)
    fun editMode(): Boolean = nativeEditMode(nativeHandle)
    /** Interface do projeto (0.2.5): 0 = Composição (padrão), 2 = Edição. Só a tela muda. */
    fun setProjectUiMode(mode: Int): Boolean = nativeSetProjectUiMode(nativeHandle, mode)
    fun projectUiMode(): Int = nativeProjectUiMode(nativeHandle)
    // AUREACUT (modo 3): as regras moram no motor (EngineCut.cpp).
    /** "Vincular": o que está por cima acompanha o corte de baixo. */
    fun setCutFollow(on: Boolean) = nativeSetCutFollow(nativeHandle, on)
    /** Garante a trilha principal e a duração no fim do conteúdo; sem passo de desfazer. true = algo mudou. */
    fun cutPrepare(): Boolean = nativeCutPrepare(nativeHandle)
    /** Mídias entram na trilha principal, na emenda mais perto de [frame] (negativo = no fim). Um passo de desfazer. */
    fun cutInsertMain(ids: LongArray, frame: Long): Boolean = nativeCutInsertMain(nativeHandle, ids, frame)
    /** O corte sai da trilha principal para uma faixa por cima, em [atFrame] (negativo = no mesmo tempo). */
    fun cutToOverlay(layer: Long, atFrame: Long): Boolean = nativeCutToOverlay(nativeHandle, layer, atFrame)
    /** Move na linha do tempo: [laneOf] 0 = a faixa dela ou a primeira em que couber; -1 = faixa nova; [restack] para camada recém-criada. */
    fun cutPlace(layer: Long, start: Long, length: Long = 0L, laneOf: Long = 0L, restack: Boolean = false): Boolean =
        nativeCutPlace(nativeHandle, layer, start, length, laneOf, restack)
    /** Cópia encostada no fim do original; 0 = recusado. */
    fun cutDuplicate(layer: Long): Long = nativeCutDuplicate(nativeHandle, layer)
    fun cutBackdrop(layer: Long): Long = nativeCutBackdrop(nativeHandle, layer)
    /** "Para camada": linha própria acima da trilha principal; [atFrame] >= 0 leva ao quadro. Um passo de desfazer. */
    fun moveClipToOverlay(layer: Long, atFrame: Long = -1): Boolean = nativeMoveClipToOverlay(nativeHandle, layer, atFrame)
    /** "Para trilha principal": entra no fim dela, magnético. Um passo de desfazer. */
    fun moveClipToMainTrack(layer: Long): Boolean = nativeMoveClipToMainTrack(nativeHandle, layer)
    /** Transição num corte: saída de [outgoing] e entrada de [incoming] (0 nenhuma … 5 girar). Um passo de desfazer. */
    fun setCutTransition(outgoing: Long, incoming: Long, type: Int, frames: Int, layerName: String? = null): Boolean =
        nativeSetCutTransition(nativeHandle, outgoing, incoming, type, frames, layerName)
    fun cutTransition(incoming: Long): Int = nativeCutTransition(nativeHandle, incoming)
    fun cutTransitionLayer(incoming: Long): Long? = nativeCutTransitionLayer(nativeHandle, incoming).takeIf { it != 0L }
    fun cutTransitionLayerInfo(layer: Long): CutTransitionLayerInfo? =
        nativeCutTransitionLayerInfo(nativeHandle, layer)?.let {
            CutTransitionLayerInfo(it[0], it[1], it[2].toInt(), it[3].toInt())
        }
    /** Exclui e fecha só os buracos criados (um passo de desfazer). */
    fun rippleDelete(ids: LongArray): Boolean = nativeRippleDelete(nativeHandle, ids)
    /** Fecha todos os espaços vazios. Devolve os frames removidos. */
    fun removeGaps(): Long = nativeRemoveGaps(nativeHandle)
    /** 0/1 trim absoluto, 2 slip, 3/4 roll, 5 slide; 6 move ao quadro absoluto. */
    fun editClipTime(layer: Long, operation: Int, amount: Long, previous: Long = 0, next: Long = 0): Boolean =
        nativeEditClipTime(nativeHandle, layer, operation, amount, previous, next)
    fun queryClipTimeActions(layer: Long, frame: Long): Int = nativeQueryClipTimeActions(nativeHandle, layer, frame)
    fun trimComposition(frame: Long): Boolean = nativeTrimComposition(nativeHandle, frame)
    // Omega timeline (área 03, P1-8): alça de velocidade — estica mantendo o trecho da fonte.
    fun stretchLayerSpan(layer: Long, start: Long, end: Long): Boolean = nativeStretchLayerSpan(nativeHandle, layer, start, end)
    private external fun nativeStretchLayerSpan(handle: Long, layer: Long, start: Long, end: Long): Boolean
    // Omega aparência (área 05) — EngineOmegaAppearance.cpp.
    /** Decoração de Borda e sombra ([role] 2 borda, 3 sombra): id do efeito ou −1. Um passo de desfazer. */
    fun decorationAdd(layer: Long, role: Int): Int = nativeDecorationAdd(nativeHandle, layer, role)
    /** Reordena a decoração dentro do grupo do papel dela ([slot] 0 = a primeira). */
    fun decorationMove(layer: Long, effectId: Int, slot: Int): Boolean = nativeDecorationMove(nativeHandle, layer, effectId, slot)
    /** Deslocamento X/Y (px) da sombra → direção e distância do efeito. */
    fun decorationSetShadowOffset(layer: Long, effectId: Int, dx: Float, dy: Float): Boolean =
        nativeDecorationSetShadowOffset(nativeHandle, layer, effectId, dx, dy)
    /** [dx, dy] da sombra no cabeçote, ou null. */
    fun decorationShadowOffset(layer: Long, effectId: Int): FloatArray? = nativeDecorationShadowOffset(nativeHandle, layer, effectId)
    /** Preenchimento da forma no cabeçote (24 valores; ver Engine::query_shape_fill), ou null. */
    fun queryShapeFill(layer: Long): FloatArray? = nativeQueryShapeFill(nativeHandle, layer)
    /** 0 nenhum, 1 cor, 2 degradê. */
    fun setShapeFillMode(layer: Long, mode: Int): Boolean = nativeSetShapeFillMode(nativeHandle, layer, mode)
    /** 0 linear, 1 radial, 2 angular. */
    fun setShapeGradientType(layer: Long, type: Int): Boolean = nativeSetShapeGradientType(nativeHandle, layer, type)
    /** Grupo 0 cor, 1 cor do início, 2 cor do fim (4 valores); 3/4 pontas (2 valores). */
    fun setShapeFillValue(layer: Long, group: Int, values: FloatArray): Boolean = nativeSetShapeFillValue(nativeHandle, layer, group, values)
    fun toggleShapeFillKey(layer: Long, group: Int): Boolean = nativeToggleShapeFillKey(nativeHandle, layer, group)
    /** Alvos do ímã intercalados [valor, guia, …]: [axis] 0/1 posição X/Y, 2/3 largura/altura. */
    fun querySnapTargets(layer: Long, axis: Int): FloatArray? = nativeQuerySnapTargets(nativeHandle, layer, axis)
    private external fun nativeDecorationAdd(handle: Long, layer: Long, role: Int): Int
    private external fun nativeDecorationMove(handle: Long, layer: Long, effectId: Int, slot: Int): Boolean
    private external fun nativeDecorationSetShadowOffset(handle: Long, layer: Long, effectId: Int, dx: Float, dy: Float): Boolean
    private external fun nativeDecorationShadowOffset(handle: Long, layer: Long, effectId: Int): FloatArray?
    private external fun nativeQueryShapeFill(handle: Long, layer: Long): FloatArray?
    private external fun nativeSetShapeFillMode(handle: Long, layer: Long, mode: Int): Boolean
    private external fun nativeSetShapeGradientType(handle: Long, layer: Long, type: Int): Boolean
    private external fun nativeSetShapeFillValue(handle: Long, layer: Long, group: Int, values: FloatArray): Boolean
    private external fun nativeToggleShapeFillKey(handle: Long, layer: Long, group: Int): Boolean
    private external fun nativeQuerySnapTargets(handle: Long, layer: Long, axis: Int): FloatArray?
    // Omega chrome (área 02): moldura do editor — EngineOmegaChrome.cpp.
    /** Nomes das composições abertas, da principal até a atual (a trilha de grupos). */
    fun compositionTrail(): List<String> =
        (nativeCompositionTrail(nativeHandle) ?: "").split('\u001F')
    /** Setas do transporte: começo, último quadro, marcadores e, com camada, as pontas e os keyframes dela. */
    fun queryTransportNavigation(layer: Long?, compositionFrame: Int, direction: Int): Int? =
        nativeQueryTransportNavigation(nativeHandle, layer ?: 0L, compositionFrame.toLong(), direction)
            .takeIf { it in 0..Int.MAX_VALUE.toLong() }?.toInt()
    /** Barra inferior da seleção: 0 cortes, 1 todas depois do cabeçote, 2 todas antes. */
    fun queryMultiTimeActions(ids: LongArray, frame: Int): Int = nativeQueryMultiTimeActions(nativeHandle, ids, frame.toLong())
    /** Partes do estilo copiado (bits de `Engine::Style*`). */
    fun copiedStyleParts(): Int = nativeCopiedStyleParts(nativeHandle)
    /** Cola só as partes pedidas (um passo de desfazer); quantas camadas mudaram. */
    fun pasteStyleParts(ids: LongArray, parts: Int): Int = nativePasteStyleParts(nativeHandle, ids, parts)
    /** Modos de visão da prévia (0 normal, 1 só as escolhidas, 2 escolhidas a 50 %) e pixels reais. Nunca no export. */
    fun setPreviewView(mode: Int, ids: LongArray, pixel: Boolean) = nativeSetPreviewView(nativeHandle, mode, ids, pixel)
    /** A cor em volta da composição na prévia (0xRRGGBB); negativo = a de fábrica. Nunca no export. */
    fun setPreviewSurround(rgb: Int) = nativeSetPreviewSurround(nativeHandle, rgb)
    private external fun nativeSetPreviewSurround(handle: Long, rgb: Int)
    private external fun nativeCompositionTrail(handle: Long): String?
    private external fun nativeQueryTransportNavigation(handle: Long, layer: Long, frame: Long, direction: Int): Long
    private external fun nativeQueryMultiTimeActions(handle: Long, ids: LongArray, frame: Long): Int
    private external fun nativeCopiedStyleParts(handle: Long): Int
    private external fun nativePasteStyleParts(handle: Long, ids: LongArray, parts: Int): Int
    private external fun nativeSetPreviewView(handle: Long, mode: Int, ids: LongArray, pixel: Boolean)
    // Omega painel: (área 04) painel da camada — Engine::query_layer_panel e cia.
    /** Bits do painel da camada com o cabeçote em [frame] (ver [LayerPanelBits]). */
    fun queryLayerPanel(layer: Long, frame: Long): Int = nativeQueryLayerPanel(nativeHandle, layer, frame)
    /** Move a camada para começar (ou, com [alignEnd], terminar) no cabeçote. */
    fun moveLayerToPlayhead(layer: Long, frame: Long, alignEnd: Boolean): Boolean =
        nativeMoveLayerToPlayhead(nativeHandle, layer, frame, alignEnd)
    /** Retempo: 0 esticar início, 1 encurtar início, 2 encurtar fim, 3 esticar fim (muda a velocidade). */
    fun retimeLayerToPlayhead(layer: Long, edge: Int, frame: Long): Boolean =
        nativeRetimeLayerToPlayhead(nativeHandle, layer, edge, frame)
    /** Velocidade constante em qualquer tipo, reescalando a animação da camada. */
    fun setLayerSpeedBaked(layer: Long, speed: Float): Boolean = nativeSetLayerSpeedBaked(nativeHandle, layer, speed)
    private external fun nativeQueryLayerPanel(handle: Long, layer: Long, frame: Long): Int
    private external fun nativeMoveLayerToPlayhead(handle: Long, layer: Long, frame: Long, alignEnd: Boolean): Boolean
    private external fun nativeRetimeLayerToPlayhead(handle: Long, layer: Long, edge: Int, frame: Long): Boolean
    private external fun nativeSetLayerSpeedBaked(handle: Long, layer: Long, speed: Float): Boolean

    /**
     * LINHA MAGNÉTICA da camada: os cortes dela viram uma faixa de montagem de
     * vídeo (aparar e apagar puxam os vizinhos DA MESMA linha; quem está em
     * outra linha não anda). Nasce no estado do modo Edição da composição.
     */
    fun setLayerMagneticTrack(layer: Long, on: Boolean): Boolean = nativeSetLayerMagneticTrack(nativeHandle, layer, on)
    fun layerMagneticTrack(layer: Long): Boolean = nativeLayerMagneticTrack(nativeHandle, layer)
    /** Arrasta o trecho para outro ponto da mesma linha, com reordenação. */
    fun reorderClip(layer: Long, targetFrame: Long): Boolean = nativeReorderClip(nativeHandle, layer, targetFrame)
    /**
     * Arrasto vertical de UM trecho (só ele anda). [mode] 0 = fileira própria logo
     * acima da fileira de [anchor] (0 = no fundo); 1 = entrar na linha de [anchor]
     * se couber no tempo (senão fileira própria ali). Um passo de desfazer.
     */
    /** Faixas de editor de vídeo (Aurea PC): quem não se cruza no tempo divide a faixa; a imagem não muda. */
    fun arrangeTracks(): Boolean = nativeArrangeTracks(nativeHandle)

    /** Solta clipes [delta] quadros adiante, sobrescrevendo ([insert]: empurrando) o que estiver no caminho; 0 = recusado. */
    fun dropClips(ids: LongArray, delta: Long, anchor: Long, insert: Boolean, copy: Boolean): Long =
        nativeDropClips(nativeHandle, ids, delta, anchor, insert, copy)
    fun moveLayerToRow(layer: Long, anchor: Long, mode: Int): Boolean = nativeMoveLayerToRow(nativeHandle, layer, anchor, mode)

    /** Liga/desliga a marca no frame. true = ficou marcada. */
    fun toggleMarker(frame: Long): Boolean = nativeToggleMarker(nativeHandle, frame)
    /** Tap de batida tocando: marca o instante que soa, sem pausar nem alternar. Quadro ou -1. */
    fun markBeatLive(): Long = nativeMarkBeatLive(nativeHandle)
    fun moveMarker(from: Long, to: Long): Boolean = nativeMoveMarker(nativeHandle, from, to)
    fun editMarker(from: Long, to: Long, color: Int, label: String): Boolean =
        nativeEditMarker(nativeHandle, from, to, color, label.toByteArray(Charsets.UTF_8))
    fun deleteMarker(frame: Long): Boolean = nativeDeleteMarker(nativeHandle, frame)
    fun markerLabel(frame: Long): String = nativeMarkerLabel(nativeHandle, frame).toString(Charsets.UTF_8)
    /** Marcas: frame, cor, tipo (3 longs cada). Devolve o total. */
    fun queryMarkers(out: LongArray): Int = nativeQueryMarkers(nativeHandle, out)

    // --- Timeline do AE (EngineAeTimeline.cpp) ---------------------------------------
    /** Marca da composição com duração (quadros) e comentário; from < 0 insere. Um passo de desfazer. */
    fun editMarkerEx(from: Long, to: Long, color: Int, label: String, duration: Long, comment: String): Boolean =
        nativeEditMarkerEx(nativeHandle, from, to, color, label.toByteArray(Charsets.UTF_8), duration, comment.toByteArray(Charsets.UTF_8))
    /** Duração e comentário da marca da composição; null = não há marca no quadro. */
    fun markerDetails(frame: Long): Pair<Long, String>? {
        val duration = LongArray(1)
        val bytes = nativeMarkerDetails(nativeHandle, frame, duration) ?: return null
        return duration[0] to bytes.toString(Charsets.UTF_8)
    }
    /** Marca da CAMADA (quadros da composição; o motor guarda em tempo local). from < 0 insere. */
    fun editLayerMarker(layer: Long, from: Long, to: Long, color: Int, label: String, duration: Long, comment: String): Boolean =
        nativeEditLayerMarker(nativeHandle, layer, from, to, color, label.toByteArray(Charsets.UTF_8), duration, comment.toByteArray(Charsets.UTF_8))
    fun moveLayerMarker(layer: Long, from: Long, to: Long): Boolean = nativeMoveLayerMarker(nativeHandle, layer, from, to)
    fun deleteLayerMarker(layer: Long, frame: Long): Boolean = nativeDeleteLayerMarker(nativeHandle, layer, frame)
    /** Todas as marcas de camada: id, quadro, duração, cor (4 longs cada). Devolve o total. */
    fun queryAllLayerMarkers(out: LongArray): Int = nativeQueryAllLayerMarkers(nativeHandle, out)
    /** Nome e comentário da marca da camada; null = não há. */
    fun layerMarkerText(layer: Long, frame: Long): Pair<String, String>? {
        val bytes = nativeLayerMarkerText(nativeHandle, layer, frame) ?: return null
        val cut = bytes.indexOf(0.toByte())
        if (cut < 0) return bytes.toString(Charsets.UTF_8) to ""
        return bytes.copyOfRange(0, cut).toString(Charsets.UTF_8) to bytes.copyOfRange(cut + 1, bytes.size).toString(Charsets.UTF_8)
    }
    /** Escala no tempo os keyframes escolhidos em volta de [anchor] (quadro local). Quantos andaram. */
    fun scaleKeyframeSelection(layer: Long, references: LongArray, anchor: Long, factor: Double): Int =
        nativeScaleKeyframeSelection(nativeHandle, layer, references, anchor, factor)
    /** Easy Ease nos escolhidos: 0 os dois lados, 1 entrada, 2 saída. Quantos mudaram. */
    fun easeKeyframeSelection(layer: Long, references: LongArray, mode: Int): Int =
        nativeEaseKeyframeSelection(nativeHandle, layer, references, mode)
    /** Área de trabalho [in, out); in < 0 apaga. */
    fun setWorkArea(start: Long, end: Long): Boolean = nativeSetWorkArea(nativeHandle, start, end)
    /** [in, out) efetivos em [out]; true = há uma área menor que a composição. */
    fun queryWorkArea(out: LongArray): Boolean = nativeQueryWorkArea(nativeHandle, out)
    fun trimToWorkArea(): Boolean = nativeTrimToWorkArea(nativeHandle)
    /** Opção da sessão: a próxima exportação sai só com a área de trabalho. */
    fun setExportWorkAreaOnly(on: Boolean) = nativeSetExportWorkAreaOnly(nativeHandle, on)
    /** Alinhar (0..5) / distribuir (6 horizontal, 7 vertical) no motor; um passo de desfazer. */
    fun alignLayers(ids: LongArray, mode: Int): Int = nativeAlignLayers(nativeHandle, ids, mode)

    // --- Lote K (AE): assistentes de keyframe, Lift/Extract e Motion Sketch ------
    /** "Lift Work Area" (false: deixa o buraco) / "Extract Work Area" (true: fecha). Camadas que mudaram. */
    fun liftWorkArea(extract: Boolean): Int = nativeLiftWorkArea(nativeHandle, extract)
    /** Inverte no tempo os keys escolhidos (2+ por trilha). Trilhas que mudaram; 0 = recusou ou nada a fazer. */
    fun timeReverseKeys(layer: Long, references: LongArray): Int = nativeKeyAssistant(nativeHandle, layer, references, 0, 0f)
    /** Escala exponencial entre o 1º e o último key de escala escolhido. */
    fun exponentialScaleKeys(layer: Long, references: LongArray): Int = nativeKeyAssistant(nativeHandle, layer, references, 1, 0f)
    /** Suavizador (3+ keys por trilha); [tolerance] em unidades da trilha. */
    fun smoothKeys(layer: Long, references: LongArray, tolerance: Float): Int =
        nativeKeyAssistant(nativeHandle, layer, references, 2, tolerance)
    /** Converte a expressão em um key por quadro e a desliga; [references] vazio = todas as trilhas com expressão. */
    fun bakeExpressionKeys(layer: Long, references: LongArray): Int =
        nativeKeyAssistant(nativeHandle, layer, references.takeIf { it.isNotEmpty() }, 3, 0f)
    /** Bits temporais: [KEY_MODE_BEZIER], [KEY_MODE_AUTO], [KEY_MODE_CONTINUOUS], [KEY_MODE_ROVE_ON], [KEY_MODE_ROVE_OFF]. */
    fun setKeyTemporalMode(layer: Long, references: LongArray, mode: Int): Int =
        nativeKeyAssistant(nativeHandle, layer, references, 10 + mode.coerceIn(0, 4), 0f)
    /** Bits dos escolhidos ([KEY_FLAG_AUTO]…): E nos 8 de baixo, OU nos 8 seguintes. */
    fun queryKeyFlags(layer: Long, references: LongArray): Int = nativeQueryKeyframeFlags(nativeHandle, layer, references)
    /** Motion Sketch: trincas (quadro da composição, x, y) viram keys de posição. Quadros gravados. */
    fun setPositionKeys(layer: Long, samples: DoubleArray, captureSpeed: Double, smoothing: Float): Int =
        nativeSetPositionKeys(nativeHandle, layer, samples, captureSpeed, smoothing)
    /**
     * 1.1.1 Motion Sculpt: o gesto vira poucos keys de posição com curva (Engine::motion_sculpt).
     * [samples] = (segundos, x, y no espaço do pai), ou ângulos no Sculpting da Cena 3D.
     * [out] = [m, k, m × (x, y), k × (quadro, x, y)].
     */
    fun motionSculpt(layer: Long, samples: DoubleArray, options: DoubleArray, out: FloatArray?): Int =
        nativeMotionSculpt(nativeHandle, layer, samples, options, out)
    /** Converte o toque da cena em ângulos para a órbita da câmera. */
    fun cameraSculptSample(layer: Long, first: Int, x: Float, y: Float, out: DoubleArray): Boolean =
        nativeCameraSculptSample(nativeHandle, layer, first, x, y, out)

    /** Projeta trajetória, câmera e alvo na vista da Scene 3D (pixels da composição). */
    fun cameraSculptOverlay(layer: Long, first: Int, frames: Int, samples: DoubleArray?, sampleCount: Int,
                            orbitRange: Float, intensity: Float, showKeyedPath: Boolean, out: FloatArray): Int =
        nativeCameraSculptOverlay(nativeHandle, layer, first, frames, samples, sampleCount, orbitRange,
            intensity, showKeyedPath, out)

    /** A gravação guardada na camada: [partes, 13 opções, amostras…]; null = nenhuma. */
    fun motionSculptTake(layer: Long): DoubleArray? = nativeMotionSculptTake(nativeHandle, layer)
    /** Síncrono (decodifica o som): fora da thread de UI. Nº de batidas ou −Errc. */
    fun detectBeats(layer: Long, bpm: DoubleArray): Long = nativeWork.run(-5L) { nativeDetectBeats(nativeHandle, layer, bpm) }
    /** Abaixa a música enquanto a voz fala (keyframes de volume, um desfazer). Número de falas ou −Errc. Decodifica: fora da UI. */
    fun duckAudio(music: Long, voice: Long, amountDb: Float, sensitivity: Float, down: Float, up: Float): Long =
        nativeWork.run(-5L) { nativeDuckAudio(nativeHandle, music, voice, amountDb, sensitivity, down, up) }
    /** Remover ruído e melhorar voz (0..1; 0 e 0 = original). WAV em [folder]. 0 ou o Errc. Demora: fora da UI. */
    fun cleanLayerAudio(layer: Long, denoise: Float, voice: Float, folder: String): Int =
        nativeWork.run(5) { nativeCleanLayerAudio(nativeHandle, layer, denoise, voice, folder) }
    /** Voz e instrumental em duas camadas no lugar do som da camada. 0 ou o Errc. Demora: fora da UI. */
    fun splitLayerVoice(layer: Long, folder: String, voiceName: String, musicName: String): Int =
        nativeWork.run(5) { nativeSplitLayerVoice(nativeHandle, layer, folder, voiceName, musicName) }
    /** 0..1 da limpeza em andamento (−1 = nenhuma); [cancel] pede para parar. */
    fun audioCleanProgress(cancel: Boolean = false): Float = nativeWork.run(-1f) { nativeAudioCleanProgress(nativeHandle, cancel) }
    /** Ruído, voz (0..1) e 1 se a camada saiu do trecho limpo. false = sem som. */
    fun audioCleanState(layer: Long, out: FloatArray): Boolean = nativeWork.run(false) { nativeAudioCleanState(nativeHandle, layer, out) }
    /** O som do projeto num WAV estéreo de 48 kHz e 16 bits em [path]. 0 ou o Errc. Demora: fora da UI. */
    fun exportAudioFile(path: String): Int = nativeWork.run(5) { nativeExportAudioFile(nativeHandle, path) }
    /** Lote X (AE, Convert Audio to Keyframes): nulo com três controles deslizantes (esquerdo, direito, ambos) e um key por quadro. `layer` 0 = o som da composição. Id do nulo ou −Errc. Decodifica o áudio: fora da UI. */
    fun audioToKeyframes(layer: Long, name: String?): Long = nativeWork.run(-5L) { nativeAudioToKeyframes(nativeHandle, layer, name) }
    /** Lote X (AE, Create Shapes / Masks from Text): camada vetorial com um grupo por glifo, ou sólido com uma máscara por contorno. O texto fica escondido. Id da camada criada ou −Errc. */
    fun textToVector(layer: Long, asMasks: Boolean): Long = nativeTextToVector(nativeHandle, layer, asMasks)

    /** Nulo 2D ou 3D no centro. Id ≥ 0 ou −Errc. */
    fun playbackReport(): String = nativePlaybackReport(nativeHandle)
    /** Position actually presented by the audio output, for playback diagnostics. */
    fun audioPositionNs(): Long = nativeAudioPositionNs(nativeHandle)
    private external fun nativeAudioPositionNs(handle: Long): Long
    private external fun nativePlaybackReport(handle: Long): String
    fun setRawPlayback(enabled: Boolean): Boolean = nativeSetRawPlayback(nativeHandle, enabled)
    private external fun nativeSetRawPlayback(handle: Long, enabled: Boolean): Boolean
    fun setSceneEditor(enabled: Boolean, yaw: Float, pitch: Float, distance: Float) = nativeSetSceneEditor(nativeHandle, enabled, yaw, pitch, distance)
    /** Mãozinha da Cena 3D: [dx] e [dy] em pixels da composição. */
    fun panSceneView(dx: Float, dy: Float) = nativePanSceneView(nativeHandle, dx, dy)
    fun resetScenePan() = nativeResetScenePan(nativeHandle)
    /** Aurea PC (Cena 3D): órbita ortográfica (Numpad 5) e limite do pitch (80 = o de sempre). */
    fun setSceneViewOptions(orthographic: Boolean, pitchLimit: Float) = nativeSetSceneViewOptions(nativeHandle, orthographic, pitchLimit)
    /** Aurea PC (Cena 3D): o alvo da órbita vai para o centro destas camadas (Numpad .). */
    fun focusSceneView(layers: LongArray): Boolean = nativeFocusSceneView(nativeHandle, layers)
    /** {yaw, pitch, distância, ortográfica, alvoX, alvoY, alvoZ, limite do pitch}. */
    fun querySceneView(): FloatArray? = FloatArray(8).takeIf { nativeQuerySceneView(nativeHandle, it) }
    /** Tempos por passe na GPU: custam desempenho, só com o painel aberto. */
    fun setDetailGpuTimers(enabled: Boolean) = nativeSetDetailGpuTimers(nativeHandle, enabled)
    /** O cabeçote em quadros fracionários, para agora. Sem lock: pode ser chamado a cada vsync. */
    fun playheadPrecise(): Double = nativePlayheadPrecise(nativeHandle)
    /** Nomes das camadas novas, na ordem de aurea/DefaultNames.hpp. */
    fun setDefaultNames(names: Array<String>) = nativeSetDefaultNames(names)
    /** 0.4.6: assistente de IA — ferramentas (formato OpenAI), instruções e execução no motor. */
    fun assistantTools(): String = nativeAssistantTools().toString(Charsets.UTF_8)
    fun assistantSystemPrompt(language: String, version: String): String =
        nativeAssistantSystemPrompt(language.toByteArray(Charsets.UTF_8), version.toByteArray(Charsets.UTF_8)).toString(Charsets.UTF_8)
    /** Uma ferramenta pedida pelo modelo; devolve o JSON da resposta. Pode demorar (script): fora da UI. */
    fun assistantCall(name: String, args: String): String =
        nativeWork.run("{\"ok\":false,\"error\":\"engine busy\"}") {
            nativeAssistantCall(nativeHandle, name.toByteArray(Charsets.UTF_8), args.toByteArray(Charsets.UTF_8)).toString(Charsets.UTF_8)
        }
    private external fun nativeAssistantTools(): ByteArray
    private external fun nativeAssistantSystemPrompt(language: ByteArray, version: ByteArray): ByteArray
    private external fun nativeAssistantCall(handle: Long, name: ByteArray, args: ByteArray): ByteArray
    /** 0.4.6: vista do palco do AE (0 câmera ativa … 10 vista personalizada 3); só a prévia. */
    fun setViewMode(mode: Int): Boolean = nativeSetViewMode(nativeHandle, mode)
    /** Órbita/zoom da vista atual (personalizada: tudo; frente..base: só o zoom). */
    fun setViewOrbit(yaw: Float, pitch: Float, distance: Float): Boolean = nativeSetViewOrbit(nativeHandle, yaw, pitch, distance)
    /** {modo, yaw, pitch, distância, ortográfica}. */
    fun queryView(): FloatArray = nativeQueryView(nativeHandle) ?: floatArrayOf(0f, 0f, 0f, 1f, 0f)
    private external fun nativeSetViewMode(handle: Long, mode: Int): Boolean
    private external fun nativeSetViewOrbit(handle: Long, yaw: Float, pitch: Float, distance: Float): Boolean
    private external fun nativeQueryView(handle: Long): FloatArray?
    fun sceneGuides(output: FloatArray): Int = nativeSceneGuides(nativeHandle, output)
    /** Cena 3D: camada 3D sob o ponto (px da composição) pelo corpo real; 0 = nada. */
    fun scenePick(x: Float, y: Float, radius: Float): Long = nativeScenePick(nativeHandle, x, y, radius)
    fun layoutTransform(layer: Long, property: Int, value: Float): Boolean = nativeLayoutTransform(nativeHandle, layer, property, value)
    fun addLight(kind: Int): Long = nativeAddLight(nativeHandle, kind)
    fun lightInfo(layer: Long): FloatArray? = FloatArray(11).takeIf { nativeLightInfo(nativeHandle, layer, it) }
    fun setLightParam(layer: Long, param: Int, value: Float): Boolean = nativeSetLightParam(nativeHandle, layer, param, value)
    // Real Camera rules, recording state and key creation live in the shared engine.
    fun realCameraStart(layer: Long): Boolean = nativeWork.run(false) { nativeRealCameraStart(nativeHandle, layer) }
    fun realCameraRecord(record: Boolean): Boolean = nativeWork.run(false) { nativeRealCameraRecord(nativeHandle, record) }
    fun realCameraSample(pose: FloatArray, timestampNs: Long, positional: Boolean, sensitivity: Float, inverted: Boolean): Boolean =
        nativeWork.run(false) { nativeRealCameraSample(nativeHandle, pose, timestampNs, positional, sensitivity, inverted) }
    fun realCameraHold(): Boolean = nativeWork.run(false) { nativeRealCameraHold(nativeHandle) }
    fun realCameraRecenter(): Boolean = nativeWork.run(false) { nativeRealCameraRecenter(nativeHandle) }
    fun realCameraStop() = nativeWork.run(Unit) { nativeRealCameraStop(nativeHandle) }
    /** [active, recording, last local frame, positional] from the native session. */
    fun realCameraStatus(): LongArray = nativeWork.run(longArrayOf(0, 0, -1, 0)) { nativeRealCameraStatus(nativeHandle) }
    private external fun nativeRealCameraStart(handle: Long, layer: Long): Boolean
    private external fun nativeRealCameraRecord(handle: Long, record: Boolean): Boolean
    private external fun nativeRealCameraSample(handle: Long, pose: FloatArray, timestampNs: Long, positional: Boolean, sensitivity: Float, inverted: Boolean): Boolean
    private external fun nativeRealCameraHold(handle: Long): Boolean
    private external fun nativeRealCameraRecenter(handle: Long): Boolean
    private external fun nativeRealCameraStop(handle: Long)
    private external fun nativeRealCameraStatus(handle: Long): LongArray

    fun addCamera(): Long = nativeAddCamera(nativeHandle)
    /** Lente da câmera 3D (10 valores, ver `nativeQueryCameraLens`; [9] = afeta camadas abaixo); null se não é câmera. */
    fun cameraLens(layer: Long): FloatArray? = FloatArray(11).takeIf { nativeQueryCameraLens(nativeHandle, layer, it) }
    /** Pick Focus: distância no eixo ótico até o 3D sob o ponto (px da composição); < 0 = nada ali. */
    fun pickFocusDistance(layer: Long, compX: Float, compY: Float): Float = nativePickFocusDistance(nativeHandle, layer, compX, compY)
    /** LayerSetCameraParam: 0 mm, 1 DOF, 2 distância de foco, 3 f/, 4 desfoque ×, 7 afeta abaixo, 8 paralela (0.4.6). */
    fun setCameraParam(layer: Long, param: Int, value: Float): Boolean = nativeSetCameraParam(nativeHandle, layer, param, value)
    fun addNull(threeD: Boolean): Long = nativeAddNull(nativeHandle, threeD)
    /** "Vincular a novo nulo": nulo no centro das camadas, pai de todas (um desfazer). Id ≥ 0 ou −Errc. */
    fun parentToNewNull(ids: LongArray): Long = nativeParentToNewNull(nativeHandle, ids)
    /** "Vincular selecionadas": todas ao mesmo pai (0 = soltar), um desfazer. Quantas mudaram ≥ 1 ou −Errc. */
    fun setParentMany(ids: LongArray, parent: Long): Int = nativeSetParentMany(nativeHandle, ids, parent)
    /** "Escalonar": cascata de `stepFrames` na ordem de `ids` (a primeira fica). Camadas que andaram ≥ 0 ou −Errc. */
    fun staggerLayers(ids: LongArray, stepFrames: Int, keysOnly: Boolean): Int = nativeStaggerLayers(nativeHandle, ids, stepFrames, keysOnly)
    fun arrangeLayerTimes(ids: LongArray, mode: Int, playhead: Long): Int = nativeArrangeLayerTimes(nativeHandle, ids, mode, playhead)

    /** Congela o quadro do clipe no `frame` por `holdFrames`; o resto anda. Id ≥ 0 ou −Errc. */
    fun freezeFrame(layer: Long, frame: Int, holdFrames: Int): Long = nativeFreezeFrame(nativeHandle, layer, frame, holdFrames)

    /** Waveform: `count` baldes (u8, compansão raiz) a partir de `startFrame`. 0 = sem som. */
    fun queryWaveform(layer: Long, startFrame: Double, framesPerBucket: Double, count: Int, out: ByteBuffer): Int =
        nativeWork.run(0) { nativeQueryWaveform(nativeHandle, layer, startFrame, framesPerBucket, count, out) }

    /**
     * RGBA8 sRGB (alfa reto) num buffer direto de `width * height * 4` bytes.
     * [orientation] = EXIF 1..8 dos pixels CRUS: o motor gira e reduz o que não
     * couber (ImageResample.hpp) em vez de recusar a foto.
     */
    // --- Omega adicionar (área 08): lote, grupo vazio, projeto como camada -------
    /** Abre um lote de importação: tudo até [endImportBatch] vira UM passo de desfazer. */
    fun beginImportBatch() = nativeWork.run(Unit) { nativeBeginImportBatch(nativeHandle) }
    /** Fecha o lote: `placement` 0 = mesmo início, 1 = em sequência (ordem de [ids]). Camadas que andaram, ou −Errc. */
    fun endImportBatch(ids: LongArray, placement: Int): Int = nativeWork.run(-5) { nativeEndImportBatch(nativeHandle, ids, placement) }
    /** Duração da imagem (quadros) ou corte do vídeo (µs), no mesmo passo de desfazer da importação. Errc. */
    fun applyImportTiming(layer: Long, durationFrames: Long, sourceInUs: Long, sourceOutUs: Long): Int =
        nativeWork.run(5) { nativeApplyImportTiming(nativeHandle, layer, durationFrames, sourceInUs, sourceOutUs) }
    /** "Grupo vazio": a camada nova (id) ou −Errc. */
    fun addEmptyGroup(name: String): Long = nativeWork.run(-5L) { nativeAddEmptyGroup(nativeHandle, name) }
    /** "Elemento/Projeto": outro projeto como camada de grupo; −Errc (InvalidArgument = o próprio projeto). */
    fun insertProjectAsLayer(path: String, name: String): Long = nativeWork.run(-5L) { nativeInsertProjectAsLayer(nativeHandle, path, name) }
    private external fun nativeBeginImportBatch(handle: Long)
    private external fun nativeEndImportBatch(handle: Long, ids: LongArray, placement: Int): Int
    private external fun nativeApplyImportTiming(handle: Long, layer: Long, durationFrames: Long, sourceInUs: Long, sourceOutUs: Long): Int
    private external fun nativeAddEmptyGroup(handle: Long, name: String): Long
    private external fun nativeInsertProjectAsLayer(handle: Long, path: String, name: String): Long

    fun importImage(rgba: ByteBuffer, width: Int, height: Int, name: String, source: String, orientation: Int = 1): Long =
        nativeWork.run(-5L) { nativeImportImage(nativeHandle, rgba, width, height, name, source, orientation) }

    /** 1.1.6 (AureaMCP): PNG com muita borda transparente entra recortado, no mesmo lugar da tela. */
    fun setImportTrimTransparent(on: Boolean) { if (nativeHandle != 0L) nativeSetImportTrimTransparent(nativeHandle, on) }
    fun importsTrimmed(): Int = if (nativeHandle != 0L) nativeImportsTrimmed(nativeHandle) else 0

    fun newProject(width: Int, height: Int, fps: Float, title: String): Boolean =
        newProject(width, height, fps.toDouble(), title, null)

    /**
     * fps livre (1–240, decimais como 29,97; o motor encaixa a razão NTSC) e,
     * opcional, o fundo da composição em RGBA sRGB (nulo = preto).
     */
    fun newProject(width: Int, height: Int, fps: Double, title: String, background: FloatArray?): Boolean =
        nativeWork.run(false) { nativeNewProject(nativeHandle, width, height, fps, title, background) }

    /** [light] = "Recuperar": a prévia não desenha camadas 3D nem com efeito (o projeto não muda). */
    fun loadProject(path: String, light: Boolean = false): Int = nativeWork.run(5) { nativeLoadProject(nativeHandle, path, light) }
    fun saveProject(path: String): Int = nativeWork.run(5) { nativeSaveProject(nativeHandle, path) }
    fun autosaveProject(): Int = nativeWork.run(5) { nativeSaveProject(nativeHandle, null) }
    /** Sair do app: grava qualquer mudança (fila drenada). [SAVE_CLEAN] = nada a gravar. */
    fun saveProjectIfDirty(): Int = nativeWork.run(5) { nativeSaveProjectIfDirty(nativeHandle) }
    /**
     * O que a última abertura precisou fazer (Engine::LoadNotice): bits 0–15 =
     * 1 abriu da cópia (.bak/.tmp), 2 parcial, 4 formato antigo (cópia
     * guardada), 8 mídia ausente; bits 16+ = quantos assets faltaram.
     */
    fun loadNotice(): Int = nativeLoadNotice(nativeHandle)
    fun discardRecovery(): Int = nativeDiscardRecovery(nativeHandle)
    fun recoverSession(): Int = nativeRecoverSession(nativeHandle)

    /**
     * Exporta a composição atual para MP4. `shortSide` = lado menor (720…2160),
     * `fps` 0 = o da composição, `codec` 0 = H.264 / 1 = HEVC, `bitrateMbps` 0 =
     * automático. `safeMode` = o modo de segurança que o motor sugeriu depois de
     * o encoder travar ([ExportProgress.retrySafeMode]; 0 = o pedido). Devolve o
     * código de erro do motor (0 = começou).
     */
    fun startExport(outputPath: String, shortSide: Int, fps: Double, codec: Int, bitrateMbps: Int, aiUpscale: Int = 0, trimToContent: Boolean = false,
                    quality: Int = 1, rateMode: Int = 1, safeMode: Int = 0): Int =
        nativeWork.run(5) { nativeStartExport(nativeHandle, outputPath, shortSide, fps, codec, bitrateMbps, aiUpscale, trimToContent, quality, rateMode, safeMode) }

    /**
     * 0.3.2 (CheckpointManager do motor): um export interrompido deste projeto
     * com estas opções (o processo morreu no meio) que vale continuar, ou nulo.
     * Os argumentos são os do [startExport] (sem o degrau: o checkpoint diz em
     * qual degrau foi gravado e é nele que continua).
     */
    fun exportResumeCandidate(shortSide: Int, fps: Double, codec: Int, bitrateMbps: Int, aiUpscale: Int,
                              trimToContent: Boolean, quality: Int, rateMode: Int): ExportResumeCandidate? {
        val values = nativeWork.run(intArrayOf()) {
            nativeExportResumeCandidate(nativeHandle, shortSide, fps, codec, bitrateMbps, aiUpscale, trimToContent, quality, rateMode)
        }
        if (values.size < 4 || values[0] == 0) return null
        return ExportResumeCandidate(values[1], values[2], values[3])
    }

    fun exportDuration(trimToContent: Boolean = true): Long = nativeExportDuration(nativeHandle, trimToContent)
    fun exportUsesMotionBlur(): Boolean = nativeExportUsesMotionBlur(nativeHandle)

    /** Native startup may freeze a document; call from the lifecycle worker. */
    fun startPreRender(direction: Int, groupLayer: Long = 0): Int = nativeWork.run(5) {
        val normalized = if (direction < 0) -1 else 1
        if (groupLayer == 0L) nativeStartPreRender(nativeHandle, normalized)
        else nativeStartGroupPreRender(nativeHandle, groupLayer, normalized)
    }

    fun cancelPreRender() = nativeWork.run(Unit) { nativeCancelPreRender(nativeHandle) }

    /** Atomic counters only: no file access or GPU wait. */
    fun preRenderProgress(): PreRenderProgress =
        PreRenderProgress.from(nativeWork.run(longArrayOf()) { nativePreRenderProgress(nativeHandle) })

    // --- Pre Render & Pre Export (1.0.2, motor: EnginePreRenderRange.cpp) -----------
    /** 0 Início no cabeçote, 1 Fim no cabeçote, 2 Inteiro, 3 Limpar. */
    fun preRenderRangeAction(action: Int): Boolean =
        nativeWork.run(false) { nativePreRenderRangeAction(nativeHandle, action) }
    fun preRenderRange(): PreRenderRange =
        PreRenderRange.from(nativeWork.run(longArrayOf()) { nativePreRenderRange(nativeHandle) })
    fun setPreRenderLoop(on: Boolean) = nativeWork.run(Unit) { nativeSetPreRenderLoop(nativeHandle, on) }
    fun setPreRenderQuality(divisor: Int) = nativeWork.run(Unit) { nativeSetPreRenderQuality(nativeHandle, divisor) }
    /** "Cabe ~Xs" na qualidade ([divisor] 1, 2, 4, 8) e no modo (0 PreRender, 1 pré-export). */
    fun preRenderFit(divisor: Int, mode: Int): PreRenderFit =
        PreRenderFit.from(nativeWork.run(longArrayOf()) { nativePreRenderFit(nativeHandle, divisor, mode) })
    /** Native startup freezes a document; call from the lifecycle worker. */
    fun startPreRenderRange(divisor: Int): Int = nativeWork.run(5) { nativeStartPreRenderRange(nativeHandle, divisor) }
    fun startPreExport(divisor: Int): Int = nativeWork.run(5) { nativeStartPreExport(nativeHandle, divisor) }
    fun cancelPreExport() = nativeWork.run(Unit) { nativeCancelPreExport(nativeHandle) }
    fun preExportStatus(): PreExportStatus {
        val values = nativeWork.run(longArrayOf()) { nativePreExportStatus(nativeHandle) }
        val path = if (values.size > 1 && values[1] != 0L) nativeWork.run("") { nativePreExportPath(nativeHandle) } else ""
        return PreExportStatus.from(values, path)
    }
    /** Trechos desatualizados `[de, até)` (quadros) do PreRender (0) ou do pré-export (1). */
    fun preRenderDirty(mode: Int): List<LongRange> {
        val v = nativeWork.run(longArrayOf()) { nativePreRenderDirty(nativeHandle, mode) }
        return (0 until v.size / 2).map { v[it * 2] until v[it * 2 + 1] }
    }
    fun preExportDiskBytes(): Long = nativeWork.run(0L) { nativePreExportDiskBytes(nativeHandle) }

    /**
     * Export como imagem (motor: export/ImageEncode.hpp). `format` 0 = quadro do
     * playhead em PNG, 1 = sequência PNG num .zip, 2 = GIF. `shortSide` 0 = a
     * resolução da composição; `maxWidth` = largura máxima do GIF; `fps` 0 =
     * padrão do formato. Progresso e cancelamento são os do vídeo.
     */
    fun startImageExport(outputPath: String, format: Int, shortSide: Int, maxWidth: Int, fps: Double, trimToContent: Boolean): Int =
        nativeWork.run(5) { nativeStartImageExport(nativeHandle, outputPath, format, shortSide, maxWidth, fps, trimToContent) }

    /** [largura, altura, quadros, alfa, bytes estimados, fps × 1000] pela regra do motor; nulo sem composição. */
    fun imageExportPlan(format: Int, shortSide: Int, maxWidth: Int, fps: Double, trimToContent: Boolean): LongArray? =
        nativeImageExportPlan(nativeHandle, format, shortSide, maxWidth, fps, trimToContent)
    fun cancelExport(): Int = nativeWork.run(5) { nativeCancelExport(nativeHandle) }
    /** Explicit recovery restores the frozen project and restarts at frame zero. */
    fun restartExport(recoveryPath: String, outputPath: String): Int =
        nativeWork.run(5) { nativeRestartExport(nativeHandle, recoveryPath, outputPath) }

    // -------------------------------------------------------------------------
    // AureaHyper (0.3.2; engine/include/aurea/hyper/Hyper.hpp). A receita vai
    // empacotada em HyperRecipe.pack() (a ordem que aurea_jni.cpp lê).
    // -------------------------------------------------------------------------

    /** hyper_device_profile: o medidor (~10 s na primeira vez; `remeasure` refaz). Bloqueia. */
    fun hyperDeviceProfile(remeasure: Boolean): com.aurea.aurea.hyper.HyperDeviceProfile? =
        com.aurea.aurea.hyper.HyperDeviceProfile.parse(nativeWork.run<String?>(null) { nativeHyperDeviceProfile(nativeHandle, remeasure) })

    /** hyper_estimate para o vídeo inteiro, por caminho. Nulo = motor fora do ar. */
    fun hyperEstimate(recipe: com.aurea.aurea.hyper.HyperRecipe, sourcePath: String): com.aurea.aurea.hyper.HyperEstimate? =
        com.aurea.aurea.hyper.HyperEstimate.decode(nativeWork.run<DoubleArray?>(null) { nativeHyperEstimate(nativeHandle, recipe.pack(), sourcePath) })

    /**
     * hyper_preview_frame: o quadro em `seconds`, antes e depois, em RGBA 8 bits.
     * `size` recebe [status, largura, altura]. Nulo = falhou (status em size[0]).
     */
    fun hyperPreviewFrame(recipe: com.aurea.aurea.hyper.HyperRecipe, sourcePath: String, seconds: Double, path: Int,
                          size: IntArray): Array<ByteArray>? =
        nativeWork.run<Array<ByteArray>?>(null) { nativeHyperPreviewFrame(nativeHandle, recipe.pack(), sourcePath, seconds, path, size) }

    /** start_hyper_job: o job da Home. Progresso e cancelamento = os do export. 0 = começou. */
    fun startHyperJob(sourcePath: String, recipe: com.aurea.aurea.hyper.HyperRecipe, outputPath: String): Int =
        nativeWork.run(5) { nativeStartHyperJob(nativeHandle, sourcePath, recipe.pack(), outputPath) }

    /** hyper_job_steps: um estado por hyper::Step (0 esperando, 1 rodando, 2 feito, 3 pulado). */
    fun hyperJobSteps(): IntArray = nativeWork.run(IntArray(0)) { nativeHyperJobSteps(nativeHandle) ?: IntArray(0) }

    private external fun nativeHyperDeviceProfile(handle: Long, remeasure: Boolean): String?
    private external fun nativeHyperEstimate(handle: Long, recipe: DoubleArray, sourcePath: String): DoubleArray?
    private external fun nativeHyperPreviewFrame(handle: Long, recipe: DoubleArray, sourcePath: String, seconds: Double, path: Int,
                                                 size: IntArray): Array<ByteArray>?
    private external fun nativeStartHyperJob(handle: Long, sourcePath: String, recipe: DoubleArray, outputPath: String): Int
    private external fun nativeHyperJobSteps(handle: Long): IntArray?


    /**
     * Importa um glTF/GLB (arquivo no sandbox do app). Bloqueia: chamar fora da
     * UI. Devolve o id da layer, ou −código de erro; `detail[0]` recebe o
     * motivo (falha) ou os avisos do import (sucesso).
     */
    fun importModel(
        path: String,
        name: String,
        detail: Array<String?>,
        quality: Int = MODEL_QUALITY_ORIGINAL,
        memory: LongArray? = null,
    ): Long = nativeWork.run(-5L) { nativeImportModel(nativeHandle, path, name, detail, quality, memory) }

    /**
     * "Otimizar modelo": custo do arquivo (só cabeçalhos/contagens) e o que cabe
     * neste aparelho por qualidade, ANTES do import. `memory` = [totalMem,
     * availMem, isLowRamDevice] medidos agora (ver [ModelPlan.memoryNow]).
     */
    fun inspectModel(path: String, memory: LongArray?): ModelPlan = ModelPlan(nativeWork.run(longArrayOf()) { nativeInspectModel(nativeHandle, path, memory) })

    /** O último import de modelo: triângulos do arquivo → os que ficaram. */
    fun lastModelImport(): LongArray = nativeLastModelImport(nativeHandle)
    /** Etapa × 1000 + fração × 1000 (ImportPhase do motor). */
    fun importModelProgress(): Int = nativeWork.run(0) { nativeImportModelProgress(nativeHandle) }
    /** Texturas (e o .mtl do OBJ) que o modelo 3D da layer referencia e não achou: só o nome do arquivo. */
    fun modelMissingTextures(layer: Long): List<String> =
        nativeModelMissingTextures(nativeHandle, layer).lines().filter { it.isNotBlank() }
    /** Pasta absoluta do arquivo do modelo (com a barra no fim); vazio = não é modelo importado. */
    fun modelFolder(layer: Long): String = nativeWork.run("") { nativeModelFolder(nativeHandle, layer) }
    /** Relê o modelo com as texturas copiadas para a pasta dele. ≥ 0 = quantas ainda faltam; < 0 = −código. Bloqueia. */
    fun reloadModelTextures(layer: Long, detail: Array<String?>): Int = nativeWork.run(-5) { nativeReloadModelTextures(nativeHandle, layer, detail) }
    fun cancelModelImport() = nativeWork.run(Unit) { nativeCancelModelImport(nativeHandle) }
    fun exportProgress(out: ByteBuffer): Boolean = nativeWork.run(false) { nativeExportProgress(nativeHandle, out) }
    fun exportDiagnostics(): String = nativeWork.run("{}") { nativeExportDiagnostics(nativeHandle) ?: "{}" }
    fun effectCategories(request: String): String {
        val unavailable = "{\"ok\":false,\"error\":\"storage\",\"categories\":[]}"
        return nativeWork.run(unavailable) { nativeEffectCategories(nativeHandle, request) ?: unavailable }
    }
    /** Copies absolute [start, end) pairs; returns the number of ranges, at most 30. */
    fun localAiStatus(): Int = nativeWork.run(0) { nativeLocalAiStatus(nativeHandle) }
    fun previewBufferRanges(out: LongArray): Int = nativeWork.run(0) { nativePreviewBufferRanges(nativeHandle, out) }

    // -------------------------------------------------------------------------
    // Declarações nativas (engine/platform/android/aurea_jni.cpp)
    // -------------------------------------------------------------------------
    private external fun nativeInitialize(
        handle: Long, refreshRate: Float, cacheDir: String, documentsDir: String, debug: Boolean,
        probe: LongArray?, codecs: IntArray?, pluginDir: String,
    ): Boolean
    private external fun nativeInstallPlugin(handle: Long, path: String): String
    private external fun nativeListPlugins(handle: Long): String
    private external fun nativeRemovePlugin(handle: Long, id: String): Boolean
    private external fun nativePluginDirectory(handle: Long): String
    private external fun nativePluginsSafeMode(handle: Long): BooleanArray?
    private external fun nativeSetPluginsSafeMode(handle: Long, on: Boolean)
    private external fun nativeMarkPluginsHealthy(handle: Long)
    private external fun nativeQueryEffectGradient(handle: Long, layer: Long, effect: Int, param: Int, out: FloatArray): Int
    private external fun nativeSetEffectGradient(handle: Long, layer: Long, effect: Int, param: Int, stops: FloatArray): Boolean
    private external fun nativeDeviceReport(handle: Long, out: LongArray): Boolean
    private external fun nativeDeviceSummary(handle: Long): String?
    private external fun nativeSetEffectPreviewSource(handle: Long, rgba: ByteArray, width: Int, height: Int): Boolean
    private external fun nativeShutdown(handle: Long)
    private external fun nativeSuspend(handle: Long)
    private external fun nativeResume(handle: Long)
    private external fun nativeTrimMemory(handle: Long, level: Int): Long
    private external fun nativeReportMemoryHeadroom(handle: Long, available: Long, critical: Long, lowMemory: Boolean)
    private external fun nativeMemoryReport(handle: Long, out: LongArray): Int
    private external fun nativeInvalidate(handle: Long)
    private external fun nativeAttachSurface(handle: Long, surface: Surface, width: Int, height: Int): Boolean
    private external fun nativeDetachSurface(handle: Long)
    private external fun nativeResizeSurface(handle: Long, width: Int, height: Int)
    private external fun nativeSubmitCommands(
        handle: Long, commands: ByteBuffer, count: Int, stringBlob: ByteBuffer?, stringBlobSize: Int,
    ): Int
    private external fun nativeReadStatus(handle: Long, out: ByteBuffer): Boolean
    private external fun nativeReadTelemetry(handle: Long, out: ByteBuffer): Boolean
    private external fun nativeReadPerf(handle: Long, out: ByteBuffer): Boolean
    private external fun nativeQueryLayers(
        handle: Long, rows: ByteBuffer, capacity: Int, blob: ByteBuffer, blobCapacity: Int,
    ): Int
    private external fun nativeQueryTrackCurve(handle: Long, layer: Long, property: Int, effect: Int, param: Int, from: Int, to: Int, out: FloatArray): Int
    private external fun nativeQueryKeyframeEasing(handle: Long, layer: Long, property: Int, effect: Int, param: Int, time: Int, out: FloatArray): Boolean
    private external fun nativeQueryKeyframeFreeEase(handle: Long, layer: Long, property: Int, effect: Int, param: Int, time: Int): FloatArray?
    private external fun nativeSetKeyframeFreeEase(handle: Long, layer: Long, property: Int, effect: Int, param: Int, time: Int, points: FloatArray, linkAxes: Boolean): Boolean
    private external fun nativeQueryKeyframes(handle: Long, layer: Long, rows: ByteBuffer, capacity: Int): Int
    private external fun nativeQueryAllKeyframes(handle: Long, index: ByteBuffer, layerCapacity: Int, rows: ByteBuffer, capacity: Int): Long
    private external fun nativeQueryCurve(
        handle: Long, layer: Long, property: Int, from: Int, to: Int, out: FloatArray, count: Int,
    ): Int
    private external fun nativeQueryEffectCurve(handle: Long, layer: Long, effect: Int, param: Int, channel: Int, samples: Boolean, out: FloatArray): Int
    private external fun nativeEditEffectCurve(handle: Long, layer: Long, effect: Int, param: Int, channel: Int, action: Int, point: Int, x: Float, y: Float): Int
    private external fun nativeSetEffectSectionOpen(handle: Long, layer: Long, effect: Int, section: Int, open: Boolean): Boolean
    private external fun nativeQueryEffectCatalog(handle: Long, rows: ByteBuffer, capacity: Int, blob: ByteBuffer): Int
    private external fun nativeEffectCatalogSize(handle: Long, out: IntArray)
    private external fun nativeQueryEffectSpecs(
        handle: Long, typeId: Int, rows: ByteBuffer, capacity: Int, blob: ByteBuffer,
    ): Int
    private external fun nativeQueryLayerEffects(
        handle: Long, layer: Long, rows: ByteBuffer, capacity: Int, blob: ByteBuffer,
    ): Int
    private external fun nativeMissingEffectSource(handle: Long, layer: Long, effectId: Int): Int
    private external fun nativeQueryEffectParams(
        handle: Long, layer: Long, effectId: Int, rows: ByteBuffer, capacity: Int, blob: ByteBuffer,
    ): Int
    private external fun nativeQueryLayerDetail(handle: Long, layer: Long, out: ByteBuffer): Boolean
    private external fun nativeHitTestLayers(
        handle: Long, x: Float, y: Float, slack: Float, fallbackSlack: Float, frame: Int, flags: Int, only: LongArray?,
    ): Long
    private external fun nativeQueryLayerDetails(handle: Long, ids: LongArray, out: ByteBuffer): Int
    private external fun nativeKeyframesRevision(handle: Long): Long
    private external fun nativeContentRevision(handle: Long): Long
    private external fun nativeQueryKeyframesSince(
        handle: Long, since: Long, index: ByteBuffer, layerCapacity: Int, rows: ByteBuffer, capacity: Int, info: LongArray,
    ): Int
    private external fun nativeQueryComposition(handle: Long, out: DoubleArray): Long
    private external fun nativeFrameTimeNs(handle: Long, frame: Long): Long
    private external fun nativeReadOffscreenMeasure(handle: Long, out: DoubleArray): Boolean
    private external fun nativeOffscreenTimers(handle: Long, on: Boolean): Boolean
    private external fun nativeQueryThumbnail(
        handle: Long, layer: Long, frame: Int, height: Int, out: ByteBuffer, outWidth: IntArray,
    ): Int
    private external fun nativeCaptureFrame(handle: Long, maxDim: Int, out: ByteBuffer, outSize: IntArray): Int
    private external fun nativeCapturePreviewFrame(handle: Long, maxDim: Int, out: ByteBuffer, outSize: IntArray): Int
    private external fun nativeCaptureEyedropperFrame(handle: Long, maxDim: Int, layer: Long, effectId: Int, out: ByteBuffer, outSize: IntArray): Int
    private external fun nativeSampleCompositionColor(handle: Long, x: Float, y: Float, layer: Long, effectId: Int, out: FloatArray): Boolean
    private external fun nativeRenderEffectPreview(
        handle: Long, typeId: Int, width: Int, height: Int, out: ByteBuffer, outSize: IntArray,
    ): Boolean
    private external fun nativeRenderEffectPreviewSequence(
        handle: Long, typeId: Int, width: Int, height: Int, frames: Int, scene: Int, out: ByteBuffer, outSize: IntArray,
    ): Int
    private external fun nativeSetSelection(handle: Long, layers: LongArray)
    private external fun nativeClearSelection(handle: Long)
    private external fun nativeImportVideo(handle: Long, source: String, name: String): Long
    private external fun nativeImportVideoWindow(handle: Long, source: String, name: String, windowStartUs: Long, originRef: String): Long
    private external fun nativeImportAudio(handle: Long, source: String, name: String): Long
    private external fun nativeProbeImageSequence(handle: Long, absolutePaths: Array<String>): String?
    private external fun nativeImportImageSequence(
        handle: Long, absolutePaths: Array<String>, fps: Double, alphaMode: Int, colorMode: Int,
    ): Long
    private external fun nativeExtractAudio(handle: Long, layer: Long): Long
    private external fun nativeAddShape(handle: Long, preset: Int): Long
    private external fun nativeSetSceneEditor(handle: Long, enabled: Boolean, yaw: Float, pitch: Float, distance: Float)
    private external fun nativeSetDefaultNames(names: Array<String>)
    private external fun nativeSetDetailGpuTimers(handle: Long, enabled: Boolean)
    private external fun nativePlayheadPrecise(handle: Long): Double
    private external fun nativePanSceneView(handle: Long, dx: Float, dy: Float)
    private external fun nativeResetScenePan(handle: Long)
    private external fun nativeSetSceneViewOptions(handle: Long, orthographic: Boolean, pitchLimit: Float)
    private external fun nativeFocusSceneView(handle: Long, layers: LongArray): Boolean
    private external fun nativeQuerySceneView(handle: Long, out: FloatArray): Boolean
    /** Aurea PC, Cena 3D: consultas do motor (caixas, pivôs, cursor 3D, câmera); ver `nativeSceneOp` no aurea_jni.cpp. */
    fun sceneOp(op: Int, layer: Long, layers: LongArray?, input: FloatArray?, output: FloatArray?): Boolean =
        nativeSceneOp(nativeHandle, op, layer, layers, input, output) != 0
    private external fun nativeSceneOp(handle: Long, op: Int, layer: Long, layers: LongArray?, input: FloatArray?, output: FloatArray?): Int
    private external fun nativeSceneGuides(handle: Long, output: FloatArray): Int
    private external fun nativeScenePick(handle: Long, x: Float, y: Float, radius: Float): Long
    private external fun nativeLayoutTransform(handle: Long, layer: Long, property: Int, value: Float): Boolean
    private external fun nativeAddLight(handle: Long, kind: Int): Long
    private external fun nativeLightInfo(handle: Long, layer: Long, output: FloatArray): Boolean
    private external fun nativeSetLightParam(handle: Long, layer: Long, param: Int, value: Float): Boolean
    private external fun nativeQueryCameraLens(handle: Long, layer: Long, output: FloatArray): Boolean
    private external fun nativePickFocusDistance(handle: Long, layer: Long, compX: Float, compY: Float): Float
    private external fun nativeSetCameraParam(handle: Long, layer: Long, param: Int, value: Float): Boolean
    private external fun nativeAddCamera(handle: Long): Long
    private external fun nativeAddNull(handle: Long, threeD: Boolean): Long
    private external fun nativeParentToNewNull(handle: Long, ids: LongArray): Long
    private external fun nativeSetParentMany(handle: Long, ids: LongArray, parent: Long): Int
    private external fun nativeStaggerLayers(handle: Long, ids: LongArray, stepFrames: Int, keysOnly: Boolean): Int
    private external fun nativeArrangeLayerTimes(handle: Long, ids: LongArray, mode: Int, playhead: Long): Int
    private external fun nativeToggleMarker(handle: Long, frame: Long): Boolean
    private external fun nativeMarkBeatLive(handle: Long): Long
    private external fun nativeSetEditMode(handle: Long, on: Boolean)
    private external fun nativeSetProjectUiMode(handle: Long, mode: Int): Boolean
    private external fun nativeProjectUiMode(handle: Long): Int
    private external fun nativeSetCutFollow(handle: Long, on: Boolean)
    private external fun nativeCutPrepare(handle: Long): Boolean
    private external fun nativeCutInsertMain(handle: Long, ids: LongArray, frame: Long): Boolean
    private external fun nativeCutToOverlay(handle: Long, layer: Long, atFrame: Long): Boolean
    private external fun nativeCutPlace(handle: Long, layer: Long, start: Long, length: Long, laneOf: Long, restack: Boolean): Boolean
    private external fun nativeCutDuplicate(handle: Long, layer: Long): Long
    private external fun nativeCutBackdrop(handle: Long, layer: Long): Long
    private external fun nativeMoveClipToOverlay(handle: Long, layer: Long, atFrame: Long): Boolean
    private external fun nativeMoveClipToMainTrack(handle: Long, layer: Long): Boolean
    private external fun nativeSetCutTransition(handle: Long, outgoing: Long, incoming: Long, type: Int, frames: Int, layerName: String?): Boolean
    private external fun nativeCutTransition(handle: Long, incoming: Long): Int
    private external fun nativeCutTransitionLayer(handle: Long, incoming: Long): Long
    private external fun nativeCutTransitionLayerInfo(handle: Long, layer: Long): LongArray?
    private external fun nativeSetMotionBlur(handle: Long, layer: Long, on: Boolean): Boolean
    private external fun nativeSetLayerAdjustment(handle: Long, layer: Long, on: Boolean): Boolean
    private external fun nativeSetLayerGuide(handle: Long, layer: Long, on: Boolean): Boolean
    private external fun nativeSetLayerLabel(handle: Long, layer: Long, label: Int): Boolean
    private external fun nativeSetLayerClipToBelow(handle: Long, layer: Long, on: Boolean): Boolean
    private external fun nativeSetLayerPreserveTransparency(handle: Long, layer: Long, on: Boolean): Boolean
    private external fun nativeSetLayerShy(handle: Long, layer: Long, on: Boolean): Boolean
    private external fun nativeSetHideShy(handle: Long, on: Boolean): Boolean
    private external fun nativeHideShy(handle: Long): Boolean
    private external fun nativeSetLayerQuality(handle: Long, layer: Long, quality: Int, sampling: Int): Boolean
    private external fun nativeSetModelAnimationClip(handle: Long, layer: Long, clip: Int): Boolean
    private external fun nativeModelAnimationClip(handle: Long, layer: Long): Int
    private external fun nativeModelAnimationClips(handle: Long, layer: Long): Array<String>?
    private external fun nativeSetModelAnimationParam(handle: Long, layer: Long, param: Int, value: Float): Boolean
    private external fun nativeToggleModelAnimationKey(handle: Long, layer: Long): Boolean
    private external fun nativeQueryModelAnimation(handle: Long, layer: Long): FloatArray?
    private external fun nativeToggleModelAnimationParamKey(handle: Long, layer: Long, param: Int): Boolean
    private external fun nativePlaceModelLayer(handle: Long, layer: Long, mode: Int): Boolean
    private external fun nativeResetLayerPosition(handle: Long, layer: Long): Boolean
    private external fun nativeQueryMaterialEmission(handle: Long, layer: Long, material: Int): FloatArray?
    private external fun nativeObjectEnvironmentAsset(handle: Long, layer: Long): Long
    private external fun nativeApplyModelMaterialPreset(handle: Long, layer: Long, preset: Int): Boolean
    private external fun nativeModelMaterialPreset(handle: Long, layer: Long): Int
    private external fun nativeApplyModelMaterialPresetTo(handle: Long, layer: Long, preset: Int, material: Int): Boolean
    private external fun nativeModelMaterialPresetOf(handle: Long, layer: Long, material: Int): Int
    private external fun nativeQueryMaterialLobes(handle: Long, layer: Long, material: Int): FloatArray?
    private external fun nativeModelMaterialPresetPreview(handle: Long, layer: Long, preset: Int, size: Int): IntArray?
    private external fun nativeToggleMaterialKeys(handle: Long, layer: Long, material: Int, paramMask: Int): Boolean
    private external fun nativeSetPreviewGuides(handle: Long, flags: Int, gridSpacing: Float, rgb: Int, blend: Int)
    private external fun nativePreviewGuides(handle: Long): Int
    private external fun nativeSetMaskFalloff(handle: Long, layer: Long, mask: Int, falloff: Int): Boolean
    private external fun nativeSetMaskFlags(handle: Long, layer: Long, mask: Int, flags: Int, change: Int): Boolean
    private external fun nativePinLayerMasks(handle: Long, layer: Long, pinned: Boolean): Boolean
    private external fun nativeSetMaskRotoTension(handle: Long, layer: Long, mask: Int, point: Int, tension: Float, continuing: Boolean): Boolean
    private external fun nativeSetMaskFeatherXY(handle: Long, layer: Long, mask: Int, x: Float, y: Float, continuing: Boolean): Boolean
    private external fun nativeSetMaskFeatherPoints(handle: Long, layer: Long, mask: Int, points: FloatArray, continuing: Boolean): Boolean
    private external fun nativeQueryMaskExtras(handle: Long, layer: Long, mask: Int, out: FloatArray): Int
    private external fun nativeTransformMaskPoints(handle: Long, layer: Long, mask: Int, indices: IntArray, m6: FloatArray, continuing: Boolean): Boolean
    private external fun nativeCreateNullsFromPath(handle: Long, layer: Long, pathKind: Int, a: Int, b: Int, mode: Int, loop: Boolean): Int
    private external fun nativeClearPathDrivers(handle: Long, layer: Long, pathKind: Int, a: Int, b: Int): Boolean
    private external fun nativeClearPathFollow(handle: Long, layer: Long): Boolean
    private external fun nativeQueryPathRig(handle: Long, layer: Long, out: FloatArray): Int
    private external fun nativeAutoTrace(
        handle: Long, layer: Long, channel: Int, threshold: Float, tolerance: Float, minArea: Float, cornerRoundness: Float,
        workArea: Boolean, newLayer: Boolean, invert: Boolean, outLayer: LongArray?,
    ): Int
    private external fun nativeAddTextSourceKey(handle: Long, layer: Long): Long
    private external fun nativeSetTextSourceKey(handle: Long, layer: Long, frame: Long, content: String): Boolean
    private external fun nativeDeleteTextSourceKey(handle: Long, layer: Long, frame: Long): Boolean
    private external fun nativeTextSourceKeys(handle: Long, layer: Long): LongArray
    private external fun nativeSetLayerAutoOrient(handle: Long, layer: Long, mode: Int): Boolean
    private external fun nativeLayerAutoOrient(handle: Long, layer: Long): Int
    private external fun nativeSetCameraTwoNode(handle: Long, layer: Long, on: Boolean): Boolean
    private external fun nativeSetCameraPoi(handle: Long, layer: Long, x: Float, y: Float, z: Float, undo: Boolean): Boolean
    private external fun nativeCameraPoi(handle: Long, layer: Long): FloatArray?
    private external fun nativeCameraTarget(handle: Long, cameraLayer: Long): Long
    private external fun nativeSetCameraTarget(handle: Long, cameraLayer: Long, targetLayer: Long): Boolean
    private external fun nativeSetLayerSolo(handle: Long, layer: Long, on: Boolean): Boolean
    private external fun nativeMergeUndo(handle: Long, mark: Long): Long
    private external fun nativeSetSoundSolo(handle: Long, layers: LongArray): Boolean
    private external fun nativeSearchLayers(handle: Long, query: String): LongArray
    private external fun nativeSetThermal(handle: Long, status: Int)
    private external fun nativeSetExportMemoryStep(handle: Long, step: Int)
    private external fun nativeListFonts(handle: Long): String?
    private external fun nativeImportFont(handle: Long, path: String): String?
    private external fun nativeImportColorLut(handle: Long, layer: Long, effect: Int, path: String): Int
    private external fun nativeColorLutName(handle: Long, layer: Long, effect: Int): String
    private external fun nativeAddPartEffect(handle: Long, layer: Long, type: Int, part: Int): Int
    private external fun nativeSetEffectImage(handle: Long, layer: Long, effect: Int, path: String): Boolean
    private external fun nativeEffectImageName(handle: Long, layer: Long, effect: Int): String
    private external fun nativeModelPartNames(handle: Long, layer: Long, includeJoints: Boolean): Array<String>?
    private external fun nativeSetTextFont(handle: Long, layer: Long, family: String, weight: Int, italic: Boolean, path: String): Boolean
    private external fun nativeSetTextStyle(handle: Long, layer: Long, v: FloatArray): Boolean
    private external fun nativeSetTextDynamic(handle: Long, layer: Long, v: DoubleArray): Boolean
    private external fun nativeSetLayerMediaLoop(handle: Long, layer: Long, on: Boolean): Boolean
    private external fun nativeSetPositionTangents(handle: Long, layer: Long, time: Long, v: FloatArray): Boolean
    private external fun nativeQueryPositionPath(handle: Long, layer: Long): FloatArray?
    private external fun nativeQueryTextDynamic(handle: Long, layer: Long): DoubleArray?
    private external fun nativeQueryTextStyle(handle: Long, layer: Long, out: FloatArray): Boolean
    private external fun nativeSetTextSpan(handle: Long, layer: Long, start: Int, end: Int, hasColor: Boolean, r: Float, g: Float, b: Float, weight: Int, scale: Float): Boolean
    private external fun nativeClearTextSpans(handle: Long, layer: Long, start: Int, end: Int): Boolean
    private external fun nativeQueryTextAnimators(handle: Long, layer: Long): FloatArray?
    private external fun nativeLayerMediaPath(handle: Long, layer: Long): String?
    private external fun nativeReplaceLayerVideo(handle: Long, layer: Long, source: String, name: String, verifyUpgrade: Boolean): Long
    private external fun nativeReplaceLayerImage(
        handle: Long, layer: Long, rgba: ByteBuffer, width: Int, height: Int, name: String, source: String, orientation: Int,
    ): Long
    private external fun nativeReplaceLayerBitmap(
        handle: Long, layer: Long, bitmap: android.graphics.Bitmap, name: String, source: String, orientation: Int,
    ): Long
    private external fun nativeLayerSourcePath(handle: Long, layer: Long): String?
    private external fun nativeProjectFileMedia(handle: Long, path: String): Array<String>?
    private external fun nativeRelinkProjectFileMedia(handle: Long, path: String, pairs: Array<String>): Int
    private external fun nativeProjectFilePlugins(handle: Long, path: String): Array<String>?
    private external fun nativeMediaReleasePlan(
        handle: Long, projects: String, deleted: Array<String>, roots: Array<String>, keep: Array<String>, skip: Array<String>,
        editorOpen: Boolean,
    ): Array<String>?
    private external fun nativeMediaStorageScan(
        handle: Long, projects: String, roots: Array<String>, keep: Array<String>, skip: Array<String>, minAgeSeconds: Long,
        anyFile: Boolean,
    ): Array<String>?
    private external fun nativeRemoveManagedMedia(handle: Long, paths: Array<String>, roots: Array<String>, keep: Array<String>): LongArray?
    private external fun nativeClearPreRenderCache(handle: Long): Boolean
    private external fun nativePlanSequenceFrames(handle: Long, names: Array<String>, hashes: LongArray, sizes: LongArray): Array<String>?
    private external fun nativeCommitSequenceFrames(handle: Long, staging: String): Array<String>?
    private external fun nativeDiscardSequenceFrames(handle: Long, staging: String): Boolean
    private external fun nativeExportProjectPackage(project: String, out: String, title: String, appVersion: String, media: Array<String>, plugins: Array<String>, library: Array<String>): IntArray?
    private external fun nativeImportProjectPackage(pkg: String, projectOut: String, mediaDir: String): Array<String>?
    private external fun nativeAppendBackupProject(backup: String, project: String, index: Int, count: Int): Int
    private external fun nativeRestoreProjectBackup(backup: String, projects: String, media: String, batch: String): Array<String>?
    private external fun nativeExtractModelArchive(archive: String, directory: String): Array<String>?
    private external fun nativeImportPbrArchive(archive: String, directory: String): Array<String>?
    private external fun nativeCreateCaptions(handle: Long, layer: Long, texts: Array<String>, times: DoubleArray, ints: IntArray, floats: FloatArray): Int
    private external fun nativeRemoveCaptions(handle: Long, layer: Long): Int
    private external fun nativeCaptionCount(handle: Long, layer: Long): Int
    private external fun nativeParseSrt(srt: String): String?
    private external fun nativeIsFillerWord(word: String): Boolean
    private external fun nativeAddTextAnimator(handle: Long, layer: Long, props: Int): Int
    private external fun nativeRemoveTextAnimator(handle: Long, layer: Long, index: Int): Boolean
    private external fun nativeDuplicateTextAnimator(handle: Long, layer: Long, index: Int): Int
    private external fun nativeMoveTextAnimator(handle: Long, layer: Long, from: Int, to: Int): Boolean
    private external fun nativeSetTextAnimator(handle: Long, layer: Long, index: Int, v: FloatArray): Boolean
    private external fun nativeSetTextAnimParam(handle: Long, layer: Long, index: Int, param: Int, value: Float): Boolean
    private external fun nativeToggleTextAnimKey(handle: Long, layer: Long, index: Int, param: Int): Boolean
    private external fun nativeTextMotionCatalog(): FloatArray?
    private external fun nativeTextMotionSample(motion: Int, progress: Float, out: FloatArray): Boolean
    private external fun nativeApplyTextMotion(handle: Long, layer: Long, motion: Int, replace: Int): Int
    private external fun nativeResetTextMotion(handle: Long, layer: Long, index: Int): Boolean
    private external fun nativeCopyTextMotions(handle: Long, layer: Long, index: Int): Int
    private external fun nativePasteTextMotions(handle: Long, layer: Long): Int
    private external fun nativeHasTextMotionClipboard(handle: Long): Boolean
    private external fun nativeApplyTextPreset(handle: Long, layer: Long, preset: Int): Boolean
    private external fun nativeApplyMotionTextPreset(handle: Long, layer: Long, preset: Int): Boolean
    private external fun nativeExplodeText(handle: Long, layer: Long, mode: Int, keepOriginal: Boolean): Int
    private external fun nativeQueryLayerAnimators(handle: Long, layer: Long): FloatArray?
    private external fun nativeQueryText3dAnim(handle: Long, layer: Long): FloatArray?
    private external fun nativeApplyText3dAnim(handle: Long, layer: Long, preset: Int, mode: Int, unit: Int, durationSec: Float, staggerMs: Float): Boolean
    private external fun nativeAddLayerAnimator(handle: Long, layer: Long): Int
    private external fun nativeRemoveLayerAnimator(handle: Long, layer: Long, index: Int): Boolean
    private external fun nativeSetLayerAnimator(handle: Long, layer: Long, index: Int, v: FloatArray): Boolean
    private external fun nativeSetLayerAnimParam(handle: Long, layer: Long, index: Int, param: Int, value: Float): Boolean
    private external fun nativeToggleLayerAnimKey(handle: Long, layer: Long, index: Int, param: Int): Boolean
    private external fun nativeCopyLayerAnimators(handle: Long, layer: Long): Int
    private external fun nativePasteLayerAnimators(handle: Long, ids: LongArray): Int
    private external fun nativeLayerAnimatorClipboard(handle: Long): Int
    private external fun nativeSetLayerMotionBlurLength(handle: Long, layer: Long, factor: Float): Boolean
    private external fun nativeQueryLayerMotionBlurLength(handle: Long, layer: Long): Float
    private external fun nativeSetAdjustmentScope(handle: Long, layer: Long, scope: Int): Boolean
    private external fun nativeQueryAdjustmentScope(handle: Long, layer: Long): Int
    private external fun nativeSetAdjustmentTarget(handle: Long, layer: Long, target: Long, on: Boolean): Boolean
    private external fun nativeQueryAdjustmentTargets(handle: Long, layer: Long): LongArray?
    private external fun nativeEffectPresets(handle: Long, typeId: Int): Array<String>?
    private external fun nativeApplyEffectPreset(handle: Long, layer: Long, effectId: Int, preset: Int): Boolean
    private external fun nativeEnsureColorGrade(handle: Long, layer: Long, role: Int): Int
    private external fun nativeApplyColorLook(handle: Long, layer: Long, effectId: Int, look: Int): Boolean
    private external fun nativeResetColorGrade(handle: Long, layer: Long, effectId: Int): Boolean
    private external fun nativeRenderColorLooks(handle: Long, maxDim: Int, out: java.nio.ByteBuffer, size: IntArray): Boolean
    private external fun nativeComputeScopes(handle: Long, maxDim: Int, histogram: IntArray, waveform: ShortArray,
                                             parade: ShortArray, vectorscope: ShortArray, size: IntArray): Boolean
    private external fun nativeRotoAddClick(handle: Long, layer: Long, effectId: Int, background: Boolean, x: Float, y: Float): Boolean
    private external fun nativeRotoAddStroke(handle: Long, layer: Long, effectId: Int, background: Boolean, radius: Float, xy: FloatArray, refine: Boolean): Boolean
    private external fun nativeRotoUndoStroke(handle: Long, layer: Long, effectId: Int): Boolean
    private external fun nativeRotoPropagate(handle: Long, layer: Long, effectId: Int, freeze: Boolean): Boolean
    private external fun nativeRotoCancel(handle: Long)
    private external fun nativeRotoSetView(handle: Long, layer: Long, effectId: Int, mode: Int): Boolean
    private external fun nativeRotoStatus(handle: Long, layer: Long, effectId: Int): LongArray?
    private external fun nativeImageEnhanceStart(handle: Long, layer: Long, scale: Int): Int
    private external fun nativeImageEnhanceCancel(handle: Long)
    private external fun nativeImageEnhanceStatus(handle: Long): LongArray?
    private external fun nativeImageEnhancePreview(handle: Long, enhanced: Boolean, maxSide: Int, size: IntArray): ByteArray?
    private external fun nativeImageEnhanceApply(handle: Long, amount: Float): Int
    private external fun nativeImageEnhanceDiscard(handle: Long)
    private external fun nativeBgRemoveApply(handle: Long, layer: Long): Int
    private external fun nativeBgRemoveAnalyze(handle: Long, layer: Long, effectId: Int): Boolean
    private external fun nativeBgRemoveCancel(handle: Long)
    private external fun nativeBgRemoveStatus(handle: Long, layer: Long, effectId: Int): LongArray?
    private external fun nativeSetGroupCameraPassThrough(handle: Long, layer: Long, on: Boolean): Boolean
    private external fun nativeQueryGroupCameraPassThrough(handle: Long, layer: Long): Int
    private external fun nativeSetLayerAcceptsLights(handle: Long, layer: Long, on: Boolean): Boolean
    private external fun nativeSetContentBoundedPlayback(handle: Long, on: Boolean)
    private external fun nativeQueryNavigationEnd(handle: Long): Long
    private external fun nativeSetLayer3D(handle: Long, layer: Long, on: Boolean): Boolean
    private external fun nativeEnableLayer3D(handle: Long, layer: Long): Boolean
    private external fun nativeQueryLayerAcceptsLights(handle: Long, layer: Long): Int
    private external fun nativeAddLayersToGroup(handle: Long, ids: LongArray, group: Long): String?
    private external fun nativeRemoveLayerFromGroup(handle: Long, layer: Long): String?
    private external fun nativeSavePreset(handle: Long, layer: Long, kind: Int, name: ByteArray, parts: Int): ByteArray?
    private external fun nativeSaveEffectPreset(handle: Long, layer: Long, effectId: Int, name: ByteArray): ByteArray?
    private external fun nativeImportAlightMotion(handle: Long, data: ByteArray): ByteArray?
    private external fun nativeApplyPreset(handle: Long, layer: Long, json: ByteArray, duration: Long): ByteArray?
    private external fun nativeImportAeFile(handle: Long, path: ByteArray, layer: Long): ByteArray?
    private external fun nativeTextAnimatorFields(handle: Long, layer: Long, index: Int): FloatArray?
    private external fun nativeSetTextAnimatorField(handle: Long, layer: Long, index: Int, field: Int, value: Float): Boolean
    private external fun nativeTextAnimValues(handle: Long, layer: Long, index: Int, keys: IntArray): FloatArray?
    private external fun nativeAddTextSelector(handle: Long, layer: Long, index: Int, type: Int): Int
    private external fun nativeRemoveTextSelector(handle: Long, layer: Long, index: Int, selector: Int): Boolean
    private external fun nativeImportAeData(handle: Long, data: ByteArray, fileName: ByteArray, layer: Long, textAnimatorPro: Boolean): ByteArray?
    private external fun nativeImportAeProjectFile(input: ByteArray, output: ByteArray, title: ByteArray): ByteArray?
    private external fun nativeMakeCaptionPreset(name: ByteArray, ints: IntArray, floats: FloatArray): ByteArray?
    private external fun nativeParseCaptionPreset(json: ByteArray): FloatArray?
    private external fun nativeMakeCurvePreset(name: ByteArray, interp: Int, x1: Float, y1: Float, x2: Float, y2: Float, power: Int): ByteArray?
    private external fun nativeParseCurvePreset(json: ByteArray): FloatArray?
    private external fun nativeSetExpression(handle: Long, layer: Long, keys: IntArray, source: ByteArray): ByteArray?
    private external fun nativeSetExpressionEnabled(handle: Long, layer: Long, keys: IntArray, enabled: Boolean): Boolean
    private external fun nativeQueryExpression(handle: Long, layer: Long, property: Int, effectIndex: Int, paramIndex: Int): ByteArray?
    private external fun nativeQueryExpressions(handle: Long, layer: Long): IntArray?
    private external fun nativeCheckExpressionSyntax(source: ByteArray): ByteArray?
    private external fun nativeTextFont(handle: Long, layer: Long): String?
    private external fun nativeSetVectorBlur(handle: Long, layer: Long, amount: Float): Boolean
    private external fun nativeSetFrameBlend(handle: Long, layer: Long, mode: Int): Boolean
    private external fun nativeStartCameraTrack(handle: Long, layer: Long, mode: Int): Boolean
    private external fun nativeStartCameraTrackEx(handle: Long, layer: Long, mode: Int, motion: Int, knownFov: Float, shotType: Int, lens: Int): Boolean
    private external fun nativeRefineCameraTrackEx(handle: Long, remove: Boolean, motion: Int, fov: Float, shotType: Int, lens: Int): Boolean
    private external fun nativeCameraTrackFrameInfo(handle: Long, out: FloatArray): Int
    private external fun nativeAddCameraTrackLensEffect(handle: Long, layer: Long, redistort: Boolean): Long
    private external fun nativeCancelCameraTrack(handle: Long)
    private external fun nativeCameraTrackStatus(handle: Long, out: FloatArray): String?
    private external fun nativeCameraTrackFeatures(handle: Long, frame: Long, out: FloatArray): Int
    private external fun nativeApplyCameraTrack(handle: Long, frame: Long, x0: Float, y0: Float, x1: Float, y1: Float): Long
    private external fun nativeRestoreCameraTrack(handle: Long, layer: Long): Boolean
    private external fun nativeCameraTrackDetails(handle: Long, frame: Long, out: FloatArray): Int
    private external fun nativeSelectCameraTrackPoints(handle: Long, ids: IntArray, operation: Int): Int
    private external fun nativeSelectCameraTrackPolygon(handle: Long, frame: Long, xy: FloatArray, operation: Int, goodPointsOnly: Boolean): Int
    private external fun nativeCreateCameraTrackObject(handle: Long, kind: Int): Long
    private external fun nativeQueryTimeRemap(handle: Long, layer: Long, out: FloatArray): Int
    private external fun nativeQueryTimeRemapCurrentSource(handle: Long, layer: Long): Double
    private external fun nativeEditTimeRemapKey(handle: Long, layer: Long, index: Int, frame: Long, value: Float, interp: Int): Int
    private external fun nativeRemoveTimeRemapKey(handle: Long, layer: Long, index: Int): Boolean
    private external fun nativeQuerySpeedCurve(handle: Long, layer: Long, samples: Int, out: FloatArray): Int
    private external fun nativeApplySpeedCurve(handle: Long, layer: Long, preset: Int): Boolean
    private external fun nativeEditSpeedKey(handle: Long, layer: Long, index: Int, frame: Long, speed: Float, interp: Int): Int
    private external fun nativeRemoveSpeedKey(handle: Long, layer: Long, index: Int): Boolean
    private external fun nativeModelCameraCount(handle: Long, layer: Long): Int
    private external fun nativeQueryModelBones(handle: Long, layer: Long, out: FloatArray?): Int
    private external fun nativeDragBone(handle: Long, layer: Long, node: Int, dx: Float, dy: Float, twist: Float, continuing: Boolean): Boolean
    private external fun nativeToggleBoneKey(handle: Long, layer: Long, node: Int): Int
    private external fun nativeResetBonePose(handle: Long, layer: Long, node: Int): Boolean
    private external fun nativeQueryBoneGizmo(handle: Long, layer: Long, node: Int, radius: Float, out: FloatArray?): Int
    private external fun nativeDragBoneRing(handle: Long, layer: Long, node: Int, axis: Int, x0: Float, y0: Float, x1: Float, y1: Float,
                                            radius: Float, continuing: Boolean): Boolean
    private external fun nativeSetBoneRotations(handle: Long, layer: Long, values: FloatArray, continuing: Boolean): Boolean
    private external fun nativeBoneMirrorPartner(handle: Long, layer: Long, node: Int): Int
    private external fun nativeMirrorBonePose(handle: Long, layer: Long, node: Int): Boolean
    private external fun nativeDragBoneIk(handle: Long, layer: Long, node: Int, dx: Float, dy: Float, continuing: Boolean): Boolean
    private external fun nativeHumanoidStatus(handle: Long, layer: Long): Int
    private external fun nativeAutoRigStart(handle: Long, layer: Long): Boolean
    private external fun nativeAutoRigProgress(handle: Long, out: FloatArray)
    private external fun nativeAutoRigCancel(handle: Long)
    private external fun nativeQueryHumanoidJoints(handle: Long, layer: Long, out: FloatArray?): Int
    private external fun nativeHumanoidMoveJoint(handle: Long, layer: Long, bone: Int, x: Float, y: Float): Boolean
    private external fun nativeHumanoidAssignBone(handle: Long, layer: Long, bone: Int, node: Int): Boolean
    private external fun nativeModelNodeName(handle: Long, layer: Long, node: Int): String?
    private external fun nativeModelAttachBones(handle: Long, model: Long): IntArray?
    private external fun nativeSetLayerParentBone(handle: Long, layer: Long, model: Long, node: Int): Boolean
    private external fun nativeLayerParentBone(handle: Long, layer: Long): Int
    private external fun nativeDragBoneTranslate(handle: Long, layer: Long, node: Int, dx: Float, dy: Float, continuing: Boolean): Boolean
    private external fun nativeHumanoidSetIk(handle: Long, layer: Long, limb: Int, on: Boolean): Boolean
    private external fun nativeQueryHumanoidIk(handle: Long, layer: Long, out: FloatArray?): Int
    private external fun nativeDragHumanoidIk(handle: Long, layer: Long, limb: Int, pole: Boolean, dx: Float, dy: Float, continuing: Boolean): Boolean
    private external fun nativeToggleHumanoidIkKey(handle: Long, layer: Long, limb: Int): Int
    private external fun nativeMocapBegin(handle: Long, layer: Long): Int
    private external fun nativeMocapPushFrames(handle: Long, data: FloatArray, frames: Int, aspect: Float): Boolean
    private external fun nativeHeadbopBegin(handle: Long, layer: Long, effectId: Int): Boolean
    private external fun nativeHeadbopPushFrames(handle: Long, data: FloatArray, frames: Int, aspect: Float): Boolean
    private external fun nativeHeadbopAnalyze(handle: Long): Boolean
    private external fun nativeHeadbopCancel(handle: Long)
    private external fun nativeHeadbopStatus(handle: Long, layer: Long, effectId: Int): LongArray?
    private external fun nativeHeadbopSetTaps(handle: Long, layer: Long, effectId: Int, times: DoubleArray): Boolean
    private external fun nativeHeadbopBake(handle: Long, layer: Long, effectId: Int): Int
    private external fun nativeMocapAnalyze(handle: Long, params: FloatArray?): Boolean
    private external fun nativeMocapCancel(handle: Long)
    private external fun nativeMocapProgress(handle: Long): Float
    private external fun nativeMocapReport(handle: Long, out: FloatArray): Int
    private external fun nativeMocapPreview(handle: Long, on: Boolean): Boolean
    private external fun nativeMocapApply(handle: Long): Int
    private external fun nativeMocapEnd(handle: Long)
    private external fun nativeAddModelCameras(handle: Long, layer: Long): Int
    private external fun nativeReverseTimeRemap(handle: Long, layer: Long): Boolean
    private external fun nativeSetKeepPitch(handle: Long, layer: Long, on: Boolean): Boolean
    private external fun nativeSetTimeRemap(handle: Long, layer: Long, on: Boolean): Boolean
    private external fun nativeSetTimeRemapValue(handle: Long, layer: Long, frame: Long, value: Float): Boolean
    private external fun nativeAddParticles(handle: Long, preset: Int): Long
    private external fun nativeAddAurora(handle: Long): Long
    private external fun nativeAddReflectiveFloor(handle: Long): Long
    private external fun nativeAddText3d(handle: Long, content: String, fields: FloatArray, fontPath: String): Long
    private external fun nativeSetText3d(handle: Long, layer: Long, content: String, fields: FloatArray, fontPath: String): Boolean
    private external fun nativeAddImage3d(handle: Long, path: String, name: String): Long
    private external fun nativeQueryImage3d(handle: Long, layer: Long, out: FloatArray): Boolean
    private external fun nativeSetImage3d(handle: Long, layer: Long, values: FloatArray): Boolean
    private external fun nativeApplyImage3dPreset(handle: Long, layer: Long, preset: Int): Boolean
    private external fun nativeAddTerrain(handle: Long, preset: Int, name: String): Long
    private external fun nativeQueryTerrain(handle: Long, layer: Long, out: FloatArray): Boolean
    private external fun nativeSetTerrain(handle: Long, layer: Long, values: FloatArray, continuing: Boolean): Int
    private external fun nativeApplyTerrainPreset(handle: Long, layer: Long, preset: Int): Int
    private external fun nativeTerrainSculpt(handle: Long, layer: Long, op: Int, points: FloatArray, radius: Float, strength: Float, phase: Int): Int
    private external fun nativeTerrainPaint(handle: Long, layer: Long, slot: Int, erase: Boolean, points: FloatArray, radius: Float, strength: Float, softness: Float, phase: Int): Int
    private external fun nativeSetTerrainHeightmap(handle: Long, layer: Long, path: String): Int
    private external fun nativeExportTerrainHeightmap(handle: Long, layer: Long, path: String, format: Int): Int
    private external fun nativeSetTerrainMaterialMap(handle: Long, layer: Long, slot: Int, map: Int, path: String): Int
    private external fun nativeResetTerrain(handle: Long, layer: Long, what: Int): Int
    private external fun nativeTerrainPreview(handle: Long, layer: Long, size: Int): ByteArray?
    private external fun nativeSetText3dTexture(handle: Long, layer: Long, path: String): Boolean
    private external fun nativeLastText3dStatus(handle: Long): Int
    private external fun nativeQueryText3dTexture(handle: Long, layer: Long): String?
    private external fun nativeApplyText3dPreset(handle: Long, layer: Long, preset: Int): Boolean
    private external fun nativeQueryText3dOutline(handle: Long, layer: Long, out: FloatArray): Boolean
    private external fun nativeQueryText3dMaterialKeys(handle: Long, layer: Long, out: FloatArray): Boolean
    private external fun nativeToggleText3dMaterialKey(handle: Long, layer: Long, row: Int): Boolean
    private external fun nativeQueryObjectLight(handle: Long, layer: Long, out: FloatArray): Boolean
    private external fun nativeSetObjectLightParam(handle: Long, layer: Long, param: Int, value: Float): Boolean
    private external fun nativeToggleObjectLightKey(handle: Long, layer: Long, param: Int): Boolean
    private external fun nativeSetText3dOutline(handle: Long, layer: Long, param: Int, value: Float): Boolean
    private external fun nativeToggleText3dOutlineKey(handle: Long, layer: Long, group: Int): Boolean
    private external fun nativeQueryText3dFont(handle: Long, layer: Long): String?
    private external fun nativeQueryText3d(handle: Long, layer: Long, out: FloatArray): String?
    private external fun nativeSetModelShadows(handle: Long, layer: Long, cast: Boolean, receive: Boolean): Boolean
    private external fun nativeQueryModelShadows(handle: Long, layer: Long, out: FloatArray): Boolean
    private external fun nativeModelUnlitColors(handle: Long, layer: Long): Boolean
    private external fun nativeSetModelUnlitColors(handle: Long, layer: Long, enabled: Boolean): Boolean
    private external fun nativeSetModelInterior(handle: Long, layer: Long, on: Boolean): Boolean
    private external fun nativeQueryModelInterior(handle: Long, layer: Long): Int
    private external fun nativeMaterialPreview(handle: Long, layer: Long, material: Int, size: Int): IntArray?
    private external fun nativeText3DPresetPreview(handle: Long, preset: Int, size: Int): IntArray?
    private external fun nativeSceneCardPreview(handle: Long, kind: Int, index: Int, width: Int, height: Int): IntArray?
    private external fun nativeAddShape3d(handle: Long, kind: Int, name: String): Long
    private external fun nativeLayerTo3dObject(handle: Long, layer: Long, name: String): Long
    private external fun nativeLayerToImage3d(handle: Long, layer: Long, path: String, name: String): Long
    private external fun nativeQueryShape3d(handle: Long, layer: Long, out: FloatArray): Int
    private external fun nativeSetShape3dPartStyle(handle: Long, layer: Long, part: Int, rgba: FloatArray?, image: String?): Boolean
    private external fun nativeQueryShapePbr(handle: Long, layer: Long, options: FloatArray): Int
    private external fun nativeSetShapePbr(handle: Long, layer: Long, paths: Array<String?>, options: FloatArray): Int
    private external fun nativeQueryShape3dParts(handle: Long, layer: Long, out: FloatArray): Int
    private external fun nativeSetShape3dPart(handle: Long, layer: Long, part: Int, values: FloatArray, mask: Int, continuing: Boolean): Boolean
    private external fun nativeToggleShape3dPartKey(handle: Long, layer: Long, part: Int): Int
    private external fun nativeResetShape3dPart(handle: Long, layer: Long, part: Int): Boolean
    private external fun nativeQueryShape3dPartGizmo(handle: Long, layer: Long, part: Int, length: Float, out: FloatArray, localSpace: Boolean): Boolean
    private external fun nativeShape3dPartMove(handle: Long, layer: Long, part: Int, axis: Int, amount: Float, out: FloatArray): Boolean
    private external fun nativeSplitShape3d(handle: Long, layer: Long, axis: Int, count: Int): Long
    private external fun nativeSetTransition(handle: Long, layer: Long, out: Boolean, type: Int, frames: Int): Boolean
    private external fun nativeSetEcho(handle: Long, layer: Long, count: Int, delay: Float, decay: Float): Boolean
    private external fun nativeAddMask(handle: Long, layer: Long, pts: FloatArray?, count: Int, closed: Boolean): Int
    private external fun nativeAddMaskPreset(handle: Long, layer: Long, preset: Int, width: Float, height: Float): Int
    private external fun nativeRemoveMask(handle: Long, layer: Long, mask: Int): Boolean
    private external fun nativeSetMaskPath(handle: Long, layer: Long, mask: Int, pts: FloatArray?, count: Int, closed: Boolean, undo: Boolean): Boolean
    private external fun nativeSetMaskProps(handle: Long, layer: Long, mask: Int, op: Int, inverted: Boolean, feather: Float, expansion: Float, opacity: Float): Boolean
    private external fun nativeToggleMaskPathKey(handle: Long, layer: Long, mask: Int): Int
    private external fun nativeToggleMaskPointCurve(handle: Long, layer: Long, mask: Int, point: Int): Int
    private external fun nativeSetMaskParam(handle: Long, layer: Long, mask: Int, param: Int, value: Float): Boolean
    private external fun nativeToggleMaskParamKey(handle: Long, layer: Long, mask: Int, param: Int): Boolean
    private external fun nativeQueryMasks(handle: Long, layer: Long, out: FloatArray): Int
    private external fun nativeTrackMask(handle: Long, layer: Long, mask: Int, mode: Int): Int
    private external fun nativeQueryRig(handle: Long, layer: Long, bind: Boolean, out: FloatArray): Int
    private external fun nativeQueryRigBones(handle: Long, layer: Long, out: FloatArray): Int
    private external fun nativeRigJointNames(handle: Long, layer: Long): Array<String>?
    private external fun nativeRigRenameJoint(handle: Long, layer: Long, joint: Int, name: String): Boolean
    private external fun nativeRigBoneEdit(handle: Long, layer: Long, op: Int, joint: Int, a: Float, b: Float, continuing: Boolean): Int
    private external fun nativeRigAttachedLayers(handle: Long, layer: Long, joint: Int): LongArray?
    private external fun nativeRigAddJoint(handle: Long, layer: Long, parent: Int, x: Float, y: Float): Int
    private external fun nativeRigMoveJoint(handle: Long, layer: Long, joint: Int, x: Float, y: Float, continuing: Boolean): Boolean
    private external fun nativeRigRemoveJoint(handle: Long, layer: Long, joint: Int): Boolean
    private external fun nativeRigClear(handle: Long, layer: Long): Boolean
    private external fun nativeRigAutoHumanoid(handle: Long, layer: Long): Int
    private external fun nativeRigPoseJoint(handle: Long, layer: Long, joint: Int, x: Float, y: Float, continuing: Boolean): Boolean
    private external fun nativeSetRigSetupLayer(handle: Long, layer: Long)
    private external fun nativeQueryMeshWarp(handle: Long, layer: Long, effect: Int, out: FloatArray): Int
    private external fun nativeMeshWarpDrag(handle: Long, layer: Long, effect: Int, vertex: Int, grip: Int, u: Float, v: Float,
                                            autoKey: Boolean, continuing: Boolean): Boolean
    private external fun nativeMeshWarpReset(handle: Long, layer: Long, effect: Int): Boolean
    private external fun nativeMeshWarpToggleKey(handle: Long, layer: Long, effect: Int): Boolean
    private external fun nativeQueryPuppet(handle: Long, layer: Long, effect: Int, out: FloatArray): Int
    private external fun nativeQueryPuppetMesh(handle: Long, layer: Long, effect: Int, out: FloatArray): Int
    private external fun nativePuppetAutoRigImage(handle: Long, layer: Long, effect: Int, pose: FloatArray, parts: Boolean): Int
    private external fun nativePuppetAddPin(handle: Long, layer: Long, effect: Int, u: Float, v: Float): Int
    private external fun nativePuppetMovePin(handle: Long, layer: Long, effect: Int, pin: Int, u: Float, v: Float,
                                             autoKey: Boolean, continuing: Boolean): Boolean
    private external fun nativePuppetRemovePin(handle: Long, layer: Long, effect: Int, pin: Int): Boolean
    private external fun nativeQueryPuppetRig(handle: Long, layer: Long, effect: Int, out: FloatArray): Int
    private external fun nativePuppetRigEdit(handle: Long, layer: Long, effect: Int, op: Int, a: Int, b: Int, values: FloatArray?,
                                             autoKey: Boolean, continuing: Boolean): Int
    private external fun nativePuppetRigNames(handle: Long, layer: Long, effect: Int): Array<String>?
    private external fun nativePuppetRigRename(handle: Long, layer: Long, effect: Int, param: Int, name: String): Boolean
    private external fun nativeQueryDeformers(handle: Long, layer: Long, effect: Int, out: FloatArray): Int
    private external fun nativeDeformerEdit(handle: Long, layer: Long, effect: Int, op: Int, a: Int, b: Int, values: FloatArray?,
                                            autoKey: Boolean, continuing: Boolean): Int
    private external fun nativeDeformerNames(handle: Long, layer: Long, effect: Int, kind: Int): Array<String>?
    private external fun nativeDeformerRename(handle: Long, layer: Long, effect: Int, kind: Int, index: Int, name: String): Boolean
    private external fun nativePuppetRotatePins(handle: Long, layer: Long, effect: Int, pivot: Int, mask: Int, u0: Float, v0: Float,
                                                u1: Float, v1: Float, autoKey: Boolean, continuing: Boolean): Boolean
    private external fun nativeSetTrackMatte(handle: Long, layer: Long, matte: Long, mode: Int): Boolean
    private external fun nativeQueryTrackMatte(handle: Long, layer: Long, out: LongArray): Boolean
    private external fun nativeTrackPoint(handle: Long, layer: Long, x: Float, y: Float, stabilize: Boolean, tracked: IntArray): Long
    private external fun nativeSetRgbTime(handle: Long, layer: Long, delay: Float): Boolean
    private external fun nativeQueryEcho(handle: Long, layer: Long, out: FloatArray): Boolean
    private external fun nativeApplyParticlePreset(handle: Long, layer: Long, preset: Int): Boolean
    private external fun nativeSetParticleParam(handle: Long, layer: Long, param: Int, value: Float): Boolean
    private external fun nativeQueryParticles(handle: Long, layer: Long, out: FloatArray): Boolean
    private external fun nativeSetParticleSource(handle: Long, layer: Long, source: Long): Boolean
    private external fun nativeSetParticleTexture(handle: Long, layer: Long, image: Long): Boolean
    private external fun nativeSetParticleMesh(handle: Long, layer: Long, model: Long): Boolean
    private external fun nativeSetParticleLifeCurve(handle: Long, layer: Long, kind: Int, values: FloatArray, count: Int): Boolean
    private external fun nativeQueryParticleLinks(handle: Long, layer: Long, out: LongArray): Boolean
    private external fun nativeQueryParticleCurve(handle: Long, layer: Long, kind: Int, out: FloatArray): Int
    private external fun nativeApplySpeedRamp(handle: Long, layer: Long, preset: Int): Boolean
    private external fun nativePrecompose(handle: Long, ids: LongArray): Long
    private external fun nativeGroupAndMask(handle: Long, ids: LongArray, exclude: Boolean, name: String?): Long
    private external fun nativeCanGroupAndMask(handle: Long, ids: LongArray): Boolean
    private external fun nativeQueryKeyframeNavigation(handle: Long, layer: Long, property: Int, effect: Int, param: Int, frame: Long, out: LongArray): Boolean
    private external fun nativeQueryTimelineNavigation(handle: Long, layer: Long, frame: Long, direction: Int): Long
    private external fun nativeSeekTimelineEvent(handle: Long, frame: Long): Boolean
    private external fun nativeUngroupPrecomp(handle: Long, layer: Long): String?
    private external fun nativeUngroupPrecomps(handle: Long, layers: LongArray, effectsToAdjustment: Boolean): String?
    private external fun nativeImportHdri(handle: Long, path: String, objectLayer: Long, showAsBackground: Boolean): Long
    private external fun nativeQueryGizmo(handle: Long, layer: Long, length: Float, out: FloatArray, localSpace: Boolean): Boolean
    private external fun nativeGizmoMoveLocal(handle: Long, layer: Long, axis: Int, amount: Float, out: FloatArray): Boolean
    private external fun nativeClearHdri(handle: Long): Boolean
    private external fun nativeSetEnvironmentBackground(handle: Long, visible: Boolean): Boolean
    private external fun nativeSetEnvironmentBackgroundRange(handle: Long, start: Long, end: Long): Boolean
    private external fun nativeSetEnvironment(handle: Long, intensity: Float, rotation: Float): Boolean
    private external fun nativeQueryEnvironment(handle: Long, out: FloatArray): Boolean
    private external fun nativeSetObjectEnvironment(handle: Long, layer: Long, source: Int, hdri: Long, intensity: Float, rotation: Float, exposure: Float): Boolean
    private external fun nativeQueryObjectEnvironment(handle: Long, layer: Long, out: FloatArray): Boolean
    private external fun nativeQueryMaterials(handle: Long, layer: Long): FloatArray
    private external fun nativeSetMaterialParam(handle: Long, layer: Long, material: Int, param: Int, value: Float): Boolean
    private external fun nativeOpenPrecomp(handle: Long, layer: Long): Boolean
    private external fun nativeQueryGroupLayers(handle: Long, group: Long, rows: ByteBuffer, capacity: Int, blob: ByteBuffer, blobCapacity: Int): Int
    private external fun nativeSetGroupLayerRanges(handle: Long, group: Long, ids: LongArray, starts: LongArray, ends: LongArray): Int
    private external fun nativeEditGroupClipTime(handle: Long, group: Long, layer: Long, operation: Int, frame: Long): Boolean
    private external fun nativeQueryGroupThumbnail(handle: Long, group: Long, layer: Long, frame: Int, height: Int, out: ByteBuffer, outWidth: IntArray): Int
    private external fun nativeQueryGroupWaveform(handle: Long, group: Long, layer: Long, startFrame: Double, framesPerBucket: Double, count: Int, out: ByteBuffer): Int
    private external fun nativeClosePrecomp(handle: Long): Boolean
    private external fun nativePrecompDepth(handle: Long): Int
    private external fun nativeUndoSteps(handle: Long): Int
    private external fun nativeCompositionName(handle: Long): String?
    private external fun nativeSetCompositionMotionBlur(handle: Long, on: Boolean)
    private external fun nativeSetShutterAngle(handle: Long, degrees: Float)
    private external fun nativeMotionBlurState(handle: Long): Float
    private external fun nativeQueryMotionBlurSettings(handle: Long, out: FloatArray): Boolean
    private external fun nativeSetMotionBlurSettings(handle: Long, enabled: Boolean, angle: Float,
        phase: Float, samples: Int, adaptiveLimit: Int): Boolean
    private external fun nativeSetMotionBlurVector(handle: Long, on: Boolean): Boolean
    private external fun nativeCopyLayers(handle: Long, ids: LongArray): Int
    private external fun nativePasteLayers(handle: Long, frame: Long): Int
    private external fun nativeCopyStyle(handle: Long, layer: Long): Boolean
    private external fun nativePasteStyle(handle: Long, ids: LongArray): Int
    private external fun nativeCopyTransform(handle: Long, layer: Long): Boolean
    private external fun nativePasteTransform(handle: Long, ids: LongArray): Int
    private external fun nativeCopyEffects(handle: Long, layer: Long, effect: Int): Int
    private external fun nativePasteEffects(handle: Long, ids: LongArray): Int
    private external fun nativeCopyKeyframes(handle: Long, layer: Long, frame: Long): Int
    private external fun nativeKeyframeSelection(handle: Long, layer: Long, references: LongArray, action: Int, delta: Int): Int
    private external fun nativePasteKeyframes(handle: Long, ids: LongArray, frame: Long): Int
    private external fun nativeCopyAnimation(handle: Long, layer: Long): Int
    private external fun nativeOptimizeKeyframes(handle: Long, layer: Long, property: Int, tolerance: Float): Int
    private external fun nativeClipboardState(handle: Long): Int
    private external fun nativeEditMode(handle: Long): Boolean
    private external fun nativeRippleDelete(handle: Long, ids: LongArray): Boolean
    private external fun nativeRemoveGaps(handle: Long): Long
    private external fun nativeEditClipTime(handle: Long, layer: Long, operation: Int, amount: Long, previous: Long, next: Long): Boolean
    private external fun nativeQueryClipTimeActions(handle: Long, layer: Long, frame: Long): Int
    private external fun nativeTrimComposition(handle: Long, frame: Long): Boolean
    private external fun nativeSetLayerMagneticTrack(handle: Long, layer: Long, on: Boolean): Boolean
    private external fun nativeLayerMagneticTrack(handle: Long, layer: Long): Boolean
    private external fun nativeReorderClip(handle: Long, layer: Long, targetFrame: Long): Boolean
    private external fun nativeArrangeTracks(handle: Long): Boolean
    private external fun nativeDropClips(handle: Long, ids: LongArray, delta: Long, anchor: Long, insert: Boolean, copy: Boolean): Long
    private external fun nativeMoveLayerToRow(handle: Long, layer: Long, anchor: Long, mode: Int): Boolean
    private external fun nativeMoveMarker(handle: Long, from: Long, to: Long): Boolean
    private external fun nativeEditMarker(handle: Long, from: Long, to: Long, color: Int, label: ByteArray): Boolean
    private external fun nativeDeleteMarker(handle: Long, frame: Long): Boolean
    private external fun nativeMarkerLabel(handle: Long, frame: Long): ByteArray
    private external fun nativeQueryMarkers(handle: Long, out: LongArray): Int
    private external fun nativeEditMarkerEx(handle: Long, from: Long, to: Long, color: Int, label: ByteArray, duration: Long, comment: ByteArray): Boolean
    private external fun nativeMarkerDetails(handle: Long, frame: Long, durationOut: LongArray): ByteArray?
    private external fun nativeEditLayerMarker(handle: Long, layer: Long, from: Long, to: Long, color: Int, label: ByteArray, duration: Long, comment: ByteArray): Boolean
    private external fun nativeMoveLayerMarker(handle: Long, layer: Long, from: Long, to: Long): Boolean
    private external fun nativeDeleteLayerMarker(handle: Long, layer: Long, frame: Long): Boolean
    private external fun nativeQueryAllLayerMarkers(handle: Long, out: LongArray): Int
    private external fun nativeLayerMarkerText(handle: Long, layer: Long, frame: Long): ByteArray?
    private external fun nativeScaleKeyframeSelection(handle: Long, layer: Long, references: LongArray, anchor: Long, factor: Double): Int
    private external fun nativeEaseKeyframeSelection(handle: Long, layer: Long, references: LongArray, mode: Int): Int
    private external fun nativeSetWorkArea(handle: Long, start: Long, end: Long): Boolean
    private external fun nativeQueryWorkArea(handle: Long, out: LongArray): Boolean
    private external fun nativeTrimToWorkArea(handle: Long): Boolean
    private external fun nativeSetExportWorkAreaOnly(handle: Long, on: Boolean)
    private external fun nativeAlignLayers(handle: Long, ids: LongArray, mode: Int): Int
    private external fun nativeLiftWorkArea(handle: Long, extract: Boolean): Int
    private external fun nativeKeyAssistant(handle: Long, layer: Long, references: LongArray?, op: Int, amount: Float): Int
    private external fun nativeQueryKeyframeFlags(handle: Long, layer: Long, references: LongArray): Int
    private external fun nativeSetPositionKeys(handle: Long, layer: Long, samples: DoubleArray, captureSpeed: Double, smoothing: Float): Int
    private external fun nativeMotionSculpt(handle: Long, layer: Long, samples: DoubleArray, options: DoubleArray, out: FloatArray?): Int
    private external fun nativeCameraSculptSample(handle: Long, layer: Long, first: Int, x: Float, y: Float, out: DoubleArray): Boolean
    private external fun nativeCameraSculptOverlay(handle: Long, layer: Long, first: Int, frames: Int, samples: DoubleArray?,
                                                   sampleCount: Int, orbitRange: Float, intensity: Float,
                                                   showKeyedPath: Boolean, out: FloatArray): Int
    private external fun nativeMotionSculptTake(handle: Long, layer: Long): DoubleArray?
    private external fun nativeDetectBeats(handle: Long, layer: Long, bpm: DoubleArray): Long
    private external fun nativeDuckAudio(handle: Long, music: Long, voice: Long, amountDb: Float, sensitivity: Float, down: Float, up: Float): Long
    private external fun nativeExportAudioFile(handle: Long, path: String): Int
    private external fun nativeCleanLayerAudio(handle: Long, layer: Long, denoise: Float, voice: Float, folder: String): Int
    private external fun nativeSplitLayerVoice(handle: Long, layer: Long, folder: String, voiceName: String, musicName: String): Int
    private external fun nativeAudioCleanProgress(handle: Long, cancel: Boolean): Float
    private external fun nativeAudioCleanState(handle: Long, layer: Long, out: FloatArray): Boolean
    private external fun nativeAudioToKeyframes(handle: Long, layer: Long, name: String?): Long
    private external fun nativeTextToVector(handle: Long, layer: Long, asMasks: Boolean): Long
    private external fun nativeAddText(handle: Long, content: String): Long
    private external fun nativeQueryText(handle: Long, layer: Long, out: FloatArray): String?
    private external fun nativeFreezeFrame(handle: Long, layer: Long, frame: Int, holdFrames: Int): Long
    private external fun nativeQueryWaveform(
        handle: Long, layer: Long, startFrame: Double, framesPerBucket: Double, count: Int, out: ByteBuffer,
    ): Int
    private external fun nativeImportImage(
        handle: Long, rgba: ByteBuffer, width: Int, height: Int, name: String, source: String, orientation: Int,
    ): Long
    private external fun nativeSetImportTrimTransparent(handle: Long, on: Boolean)
    private external fun nativeImportsTrimmed(handle: Long): Int
    private external fun nativeNewProject(handle: Long, width: Int, height: Int, fps: Double, title: String, background: FloatArray?): Boolean
    private external fun nativeLoadProject(handle: Long, path: String, light: Boolean): Int
    private external fun nativeSaveProject(handle: Long, path: String?): Int
    private external fun nativeSaveProjectIfDirty(handle: Long): Int
    private external fun nativeLoadNotice(handle: Long): Int
    private external fun nativeDiscardRecovery(handle: Long): Int
    private external fun nativeRecoverSession(handle: Long): Int
    private external fun nativeStartExport(handle: Long, outputPath: String, shortSide: Int, fps: Double, codec: Int, bitrateMbps: Int, aiUpscale: Int, trimToContent: Boolean, quality: Int, rateMode: Int, safeMode: Int): Int
    private external fun nativeExportResumeCandidate(handle: Long, shortSide: Int, fps: Double, codec: Int, bitrateMbps: Int,
        aiUpscale: Int, trimToContent: Boolean, quality: Int, rateMode: Int): IntArray
    private external fun nativeExportDuration(handle: Long, trimToContent: Boolean): Long
    private external fun nativeExportUsesMotionBlur(handle: Long): Boolean
    private external fun nativeStartPreRender(handle: Long, direction: Int): Int
    private external fun nativeStartGroupPreRender(handle: Long, layer: Long, direction: Int): Int
    private external fun nativeCancelPreRender(handle: Long)
    private external fun nativePreRenderProgress(handle: Long): LongArray
    private external fun nativePreRenderRangeAction(handle: Long, action: Int): Boolean
    private external fun nativePreRenderRange(handle: Long): LongArray
    private external fun nativeSetPreRenderLoop(handle: Long, on: Boolean)
    private external fun nativeSetPreRenderQuality(handle: Long, divisor: Int)
    private external fun nativePreRenderFit(handle: Long, divisor: Int, mode: Int): LongArray
    private external fun nativeStartPreRenderRange(handle: Long, divisor: Int): Int
    private external fun nativeStartPreExport(handle: Long, divisor: Int): Int
    private external fun nativeCancelPreExport(handle: Long)
    private external fun nativePreExportStatus(handle: Long): LongArray
    private external fun nativePreExportPath(handle: Long): String
    private external fun nativePreRenderDirty(handle: Long, mode: Int): LongArray
    private external fun nativePreExportDiskBytes(handle: Long): Long
    private external fun nativeCancelExport(handle: Long): Int
    private external fun nativeRestartExport(handle: Long, recoveryPath: String, outputPath: String): Int
    private external fun nativeStartImageExport(handle: Long, outputPath: String, format: Int, shortSide: Int, maxWidth: Int, fps: Double, trimToContent: Boolean): Int
    private external fun nativeImageExportPlan(handle: Long, format: Int, shortSide: Int, maxWidth: Int, fps: Double, trimToContent: Boolean): LongArray?
    private external fun nativeImportModel(handle: Long, path: String, name: String, detail: Array<String?>, quality: Int, memory: LongArray?): Long
    private external fun nativeInspectModel(handle: Long, path: String, memory: LongArray?): LongArray
    private external fun nativeLastModelImport(handle: Long): LongArray
    private external fun nativeImportModelProgress(handle: Long): Int
    private external fun nativeModelMissingTextures(handle: Long, layer: Long): String
    private external fun nativeModelFolder(handle: Long, layer: Long): String
    private external fun nativeReloadModelTextures(handle: Long, layer: Long, detail: Array<String?>): Int
    private external fun nativeCancelModelImport(handle: Long)
    private external fun nativeExportProgress(handle: Long, out: ByteBuffer): Boolean
    private external fun nativeExportDiagnostics(handle: Long): String?
    private external fun nativeEffectCategories(handle: Long, request: String): String?
    private external fun nativeLocalAiStatus(handle: Long): Int
    private external fun nativePreviewBufferRanges(handle: Long, out: LongArray): Int

    // --- Camada vetorial (Fase 7D) ---------------------------------------------
    /** Nova camada vetorial: 0 vazia (modo de pontos), 1 retângulo, 2 elipse, 3 polígono, 4 estrela. Id ≥ 0 ou −Errc. */
    fun addVectorLayer(preset: Int): Long = nativeAddVectorLayer(nativeHandle, preset)
    /** Documento (codec de VectorDocument.cpp; ver VectorDoc.kt). */
    fun vectorDocument(layer: Long): FloatArray? = nativeVectorDocument(nativeHandle, layer)
    fun vectorGroupNames(layer: Long): String? = nativeVectorGroupNames(nativeHandle, layer)
    fun setVectorDocument(layer: Long, doc: FloatArray, names: String, continuing: Boolean): Boolean =
        nativeSetVectorDocument(nativeHandle, layer, doc, names, continuing)
    /** Lote X (árvore de formas do AE, só o Aurea PC): linhas [profundidade, tipo, n-ésimo, posição, ligado, nº de valores, valores…] depois de [versão, nº de linhas]. */
    fun vectorTree(layer: Long): FloatArray? = nativeVectorTree(nativeHandle, layer)
    /** O nome de cada linha de GRUPO da árvore, um por linha de texto. */
    fun vectorTreeNames(layer: Long): String? = nativeVectorTreeNames(nativeHandle, layer)
    fun precompControls(group: Long): Array<String> = nativePrecompControls(nativeHandle, group) ?: emptyArray()
    fun exportSourceIssues(): Array<String> = nativeWork.run(emptyArray()) { nativeExportSourceIssues(nativeHandle) ?: emptyArray() }
    fun reportedLayerRoute(comp: Long, layer: Long): LongArray = nativeReportedLayerRoute(nativeHandle, comp, layer) ?: LongArray(0)
    private external fun nativeExportSourceIssues(handle: Long): Array<String>?
    private external fun nativeReportedLayerRoute(handle: Long, comp: Long, layer: Long): LongArray?
    fun editPrecompControl(group: Long, target: Long, kind: Int, operation: Int, text: String, rgba: FloatArray): Boolean =
        rgba.size == 4 && nativeEditPrecompControl(nativeHandle, group, target, kind, operation, text, rgba[0], rgba[1], rgba[2], rgba[3])
    private external fun nativePrecompControls(handle: Long, group: Long): Array<String>?
    private external fun nativeEditPrecompControl(handle: Long, group: Long, target: Long,
        kind: Int, operation: Int, text: String, r: Float, g: Float, b: Float, a: Float): Boolean
    /** Edita a árvore (Engine::vector_tree_edit): `path` = o grupo dono; op 0 acrescentar, 1 remover, 2 mover, 3 ligar, 4 valores, 5 renomear, 6 transform do grupo, 7 ordem livre, 8 grupo novo no primeiro nível. */
    fun vectorTreeEdit(layer: Long, path: IntArray, op: Int, a: Int = 0, b: Int = 0, c: Int = 0, values: FloatArray? = null,
        name: String? = null, continuing: Boolean = false): Boolean =
        nativeVectorTreeEdit(nativeHandle, layer, path, op, a, b, c, values, name, continuing)
    /** [afim grupo→composição (6), flags, bezier…] do caminho no cabeçote; flags bit3 (3D): + linha de perspectiva (3). */
    fun vectorPathAt(layer: Long, group: Int, path: Int): FloatArray? = nativeVectorPathAt(nativeHandle, layer, group, path)
    /** Pontos 3D no palco: [nº, 3D, fechado] + 9 por ponto (x, y, visível; entrada; saída) em px da composição. */
    fun vectorPathStagePoints(layer: Long, group: Int, path: Int): FloatArray? = nativeVectorPathStagePoints(nativeHandle, layer, group, path)
    /** Composição → grupo pelo plano da camada (raio × plano); nulo = de lado ou atrás da câmera. */
    fun vectorPathUnproject(layer: Long, group: Int, x: Float, y: Float): FloatArray? = nativeVectorPathUnproject(nativeHandle, layer, group, x, y)
    /** Arrasto no palco (kind 0 pontos, 1 alça de entrada, 2 de saída) de `from` a `to` (px da composição) no plano da camada. */
    fun dragVectorPathOnStage(layer: Long, group: Int, path: Int, kind: Int, points: IntArray, fromX: Float, fromY: Float,
        toX: Float, toY: Float, locks: Int, continuing: Boolean): Int =
        nativeDragVectorPathOnStage(nativeHandle, layer, group, path, kind, points, fromX, fromY, toX, toY, locks, continuing)
    fun setVectorPath(layer: Long, group: Int, path: Int, bez: FloatArray, continuing: Boolean): Boolean =
        nativeSetVectorPath(nativeHandle, layer, group, path, bez, continuing)
    /** 0.5.0: keyframe só dos pontos escolhidos da máscara, no cabeçote. */
    fun toggleMaskPathPointsKey(layer: Long, mask: Int, points: IntArray): Boolean =
        nativeToggleMaskPathPointsKey(nativeHandle, layer, mask, points)
    /** 0.5.0: keyframe só dos pontos escolhidos, no cabeçote. */
    fun toggleVectorPathPointsKey(layer: Long, group: Int, path: Int, points: IntArray): Boolean =
        nativeToggleVectorPathPointsKey(nativeHandle, layer, group, path, points)
    fun toggleVectorPathKey(layer: Long, group: Int, path: Int): Boolean = nativeToggleVectorPathKey(nativeHandle, layer, group, path)
    fun addVectorGroup(layer: Long, kind: Int): Int = nativeAddVectorGroup(nativeHandle, layer, kind)
    fun removeVectorGroup(layer: Long, group: Int): Boolean = nativeRemoveVectorGroup(nativeHandle, layer, group)
    fun addVectorPath(layer: Long, group: Int, kind: Int, bez: FloatArray?): Int = nativeAddVectorPath(nativeHandle, layer, group, kind, bez)
    fun removeVectorPath(layer: Long, group: Int, path: Int): Boolean = nativeRemoveVectorPath(nativeHandle, layer, group, path)
    fun makeVectorPathEditable(layer: Long, group: Int, path: Int): Boolean = nativeMakeVectorPathEditable(nativeHandle, layer, group, path)
    /** Bugs 0.3.4 (bug 11): forma viva → camada vetorial com a mesma silhueta (um desfazer). */
    fun convertShapeToOutline(layer: Long): Boolean = nativeConvertShapeToOutline(nativeHandle, layer)
    /** Valores animáveis do grupo no cabeçote + bits animados + bits com keyframe. */
    fun queryVectorParams(layer: Long, group: Int): FloatArray? = nativeQueryVectorParams(nativeHandle, layer, group)
    fun queryShapeParams(layer: Long): FloatArray? = nativeQueryShapeParams(nativeHandle, layer)
    fun setShapeParamAnim(layer: Long, param: Int, value: Float, continuing: Boolean): Boolean =
        nativeSetShapeParamAnim(nativeHandle, layer, param, value, continuing)
    fun toggleShapeParamKey(layer: Long, param: Int): Boolean = nativeToggleShapeParamKey(nativeHandle, layer, param)
    fun setVectorParam(layer: Long, group: Int, param: Int, value: Float, continuing: Boolean): Boolean =
        nativeSetVectorParam(nativeHandle, layer, group, param, value, continuing)
    fun toggleVectorParamKey(layer: Long, group: Int, param: Int): Boolean = nativeToggleVectorParamKey(nativeHandle, layer, group, param)
    /**
     * Operadores de caminho do grupo (AE shape operators): [VParam.MOD_FLOATS] floats por operador —
     * tipo, ligado, bits animados, bits com keyframe, os [VParam.MOD_PARAMS] valores no cabeçote.
     * Os valores mudam por [setVectorParam] / [toggleVectorParamKey] com [VParam.mod].
     */
    fun queryVectorModifiers(layer: Long, group: Int): FloatArray? = nativeQueryVectorModifiers(nativeHandle, layer, group)
    fun addVectorModifier(layer: Long, group: Int, type: Int): Int = nativeAddVectorModifier(nativeHandle, layer, group, type)
    fun removeVectorModifier(layer: Long, group: Int, index: Int): Boolean = nativeRemoveVectorModifier(nativeHandle, layer, group, index)
    fun moveVectorModifier(layer: Long, group: Int, from: Int, to: Int): Boolean = nativeMoveVectorModifier(nativeHandle, layer, group, from, to)
    fun setVectorModifierEnabled(layer: Long, group: Int, index: Int, enabled: Boolean): Boolean =
        nativeSetVectorModifierEnabled(nativeHandle, layer, group, index, enabled)
    /** Traço do dedo (x,y em px da composição) → caminho suave. `layer` 0 = camada nova. Id ≥ 0 ou −Errc. */
    fun addFreehandPath(layer: Long, xy: FloatArray, error: Float): Long = nativeAddFreehandPath(nativeHandle, layer, xy, error)
    fun importSvg(bytes: ByteArray, name: String): Long = nativeWork.run(-5L) { nativeImportSvg(nativeHandle, bytes, name) }
    fun importPsd(path: String, name: String): Long = nativeWork.run(-5L) { nativeImportPsd(nativeHandle, path, name) }
    /** GIF animado: pré-composição com os quadros, em loop (0.2.7). */
    fun importGif(path: String, name: String): Long = nativeWork.run(-5L) { nativeImportGif(nativeHandle, path, name) }
    /**
     * 1.2.5 WebP animado (Android 12+, decodificador do sistema): a mesma pré-composição
     * em loop do GIF. [NOT_ANIMATED] = imagem parada (ou Android sem animação): importe
     * como imagem comum.
     */
    fun importAnimatedImage(path: String, name: String): Long = nativeWork.run(-5L) { nativeImportAnimatedImage(nativeHandle, path, name) }
    fun foregroundModelDirectory(): String = nativeWork.run("") { nativeForegroundModelDirectory(nativeHandle) }
    fun createGrid(ids: LongArray): Long = nativeCreateGrid(nativeHandle, ids)
    // Omega grid (0.3.5): a grade "controlada por" um nulo (Engine::set_grid_control_null).
    /** A camada é a controladora de uma grade? */
    fun isGridController(layer: Long): Boolean = nativeIsGridController(nativeHandle, layer)
    /** O nulo que controla a grade (0 = nenhum). */
    fun gridControlNull(grid: Long): Long = nativeGridControlNull(nativeHandle, grid)
    /** Vincula (0 = desvincular). Devolve um [GridLink] (0 = ok, 3 = fecharia um ciclo). */
    fun setGridControlNull(grid: Long, nullId: Long): Int = nativeSetGridControlNull(nativeHandle, grid, nullId)
    /** Nulo 3D novo no centro da grade, já vinculado. Id ≥ 0 ou −Errc. */
    fun createGridControlNull(grid: Long, name: String): Long = nativeCreateGridControlNull(nativeHandle, grid, name)
    private external fun nativeIsGridController(handle: Long, layer: Long): Boolean
    private external fun nativeGridControlNull(handle: Long, grid: Long): Long
    private external fun nativeSetGridControlNull(handle: Long, grid: Long, nullId: Long): Int
    private external fun nativeCreateGridControlNull(handle: Long, grid: Long, name: String): Long
    private external fun nativeForegroundModelDirectory(handle: Long): String
    private external fun nativeCreateGrid(handle: Long, ids: LongArray): Long
    private external fun nativeImportPsd(handle: Long, path: String, name: String): Long
    private external fun nativeImportGif(handle: Long, path: String, name: String): Long
    private external fun nativeImportAnimatedImage(handle: Long, path: String, name: String): Long
    fun setTextPath(layer: Long, pathLayer: Long, offset: Float, perpendicular: Boolean, reverse: Boolean): Boolean =
        nativeSetTextPath(nativeHandle, layer, pathLayer, offset, perpendicular, reverse)
    /**
     * [guia, bits da margem inicial, perpendicular, invertido, máscara (-1 = nenhuma),
     * bits da margem final, forçar alinhamento] ou nulo. As margens são as do cabeçote.
     */
    fun queryTextPath(layer: Long): LongArray? = nativeQueryTextPath(nativeHandle, layer)
    /** Texto no caminho completo (0.2.7): máscara da própria camada (-1 = usa a guia), as duas margens e forçar alinhamento. */
    fun setTextPathOptions(layer: Long, pathLayer: Long, mask: Int, firstMargin: Float, lastMargin: Float,
                           perpendicular: Boolean, reverse: Boolean, forceAlign: Boolean): Boolean =
        nativeSetTextPathOptions(nativeHandle, layer, pathLayer, mask, firstMargin, lastMargin, perpendicular, reverse, forceAlign)

    private external fun nativeAddVectorLayer(handle: Long, preset: Int): Long
    private external fun nativeVectorDocument(handle: Long, layer: Long): FloatArray?
    private external fun nativeVectorGroupNames(handle: Long, layer: Long): String?
    private external fun nativeSetVectorDocument(handle: Long, layer: Long, doc: FloatArray, names: String, continuing: Boolean): Boolean
    private external fun nativeVectorTree(handle: Long, layer: Long): FloatArray?
    private external fun nativeVectorTreeNames(handle: Long, layer: Long): String?
    private external fun nativeVectorTreeEdit(handle: Long, layer: Long, path: IntArray, op: Int, a: Int, b: Int, c: Int,
        values: FloatArray?, name: String?, continuing: Boolean): Boolean
    private external fun nativeVectorPathAt(handle: Long, layer: Long, group: Int, path: Int): FloatArray?
    private external fun nativeVectorPathStagePoints(handle: Long, layer: Long, group: Int, path: Int): FloatArray?
    private external fun nativeVectorPathUnproject(handle: Long, layer: Long, group: Int, x: Float, y: Float): FloatArray?
    private external fun nativeDragVectorPathOnStage(handle: Long, layer: Long, group: Int, path: Int, kind: Int, points: IntArray,
        fromX: Float, fromY: Float, toX: Float, toY: Float, locks: Int, continuing: Boolean): Int
    private external fun nativeSetVectorPath(handle: Long, layer: Long, group: Int, path: Int, bez: FloatArray, continuing: Boolean): Boolean
    private external fun nativeToggleMaskPathPointsKey(handle: Long, layer: Long, mask: Int, points: IntArray): Boolean
    private external fun nativeToggleVectorPathPointsKey(handle: Long, layer: Long, group: Int, path: Int, points: IntArray): Boolean
    private external fun nativeToggleVectorPathKey(handle: Long, layer: Long, group: Int, path: Int): Boolean
    private external fun nativeAddVectorGroup(handle: Long, layer: Long, kind: Int): Int
    private external fun nativeRemoveVectorGroup(handle: Long, layer: Long, group: Int): Boolean
    private external fun nativeAddVectorPath(handle: Long, layer: Long, group: Int, kind: Int, bez: FloatArray?): Int
    private external fun nativeRemoveVectorPath(handle: Long, layer: Long, group: Int, path: Int): Boolean
    private external fun nativeMakeVectorPathEditable(handle: Long, layer: Long, group: Int, path: Int): Boolean
    private external fun nativeConvertShapeToOutline(handle: Long, layer: Long): Boolean
    private external fun nativeQueryShapeParams(handle: Long, layer: Long): FloatArray?
    private external fun nativeSetShapeParamAnim(handle: Long, layer: Long, param: Int, value: Float, continuing: Boolean): Boolean
    private external fun nativeToggleShapeParamKey(handle: Long, layer: Long, param: Int): Boolean
    private external fun nativeQueryVectorParams(handle: Long, layer: Long, group: Int): FloatArray?
    private external fun nativeSetVectorParam(handle: Long, layer: Long, group: Int, param: Int, value: Float, continuing: Boolean): Boolean
    private external fun nativeToggleVectorParamKey(handle: Long, layer: Long, group: Int, param: Int): Boolean
    private external fun nativeQueryVectorModifiers(handle: Long, layer: Long, group: Int): FloatArray?
    private external fun nativeAddVectorModifier(handle: Long, layer: Long, group: Int, type: Int): Int
    private external fun nativeRemoveVectorModifier(handle: Long, layer: Long, group: Int, index: Int): Boolean
    private external fun nativeMoveVectorModifier(handle: Long, layer: Long, group: Int, from: Int, to: Int): Boolean
    private external fun nativeSetVectorModifierEnabled(handle: Long, layer: Long, group: Int, index: Int, enabled: Boolean): Boolean
    private external fun nativeAddFreehandPath(handle: Long, layer: Long, xy: FloatArray, error: Float): Long
    private external fun nativeImportSvg(handle: Long, bytes: ByteArray, name: String): Long
    private external fun nativeSetTextPath(handle: Long, layer: Long, pathLayer: Long, offset: Float, perpendicular: Boolean, reverse: Boolean): Boolean
    private external fun nativeQueryTextPath(handle: Long, layer: Long): LongArray?
    private external fun nativeSetTextPathOptions(handle: Long, layer: Long, pathLayer: Long, mask: Int, firstMargin: Float, lastMargin: Float,
                                                  perpendicular: Boolean, reverse: Boolean, forceAlign: Boolean): Boolean

    // --- Omega conteúdo (área 06; EngineOmegaContent.cpp) -----------------------
    /** Camada de desenho vazia (vetorial marcada como desenho). Id ≥ 0 ou −Errc. */
    fun addDrawingLayer(): Long = nativeAddDrawingLayer(nativeHandle)
    /**
     * Um traço do editor de desenho (Engine::add_drawing_stroke): [tool] 0 caneta,
     * 1 pincel, 2 preencher, 3 borracha; [xyp] = x, y (px da composição) e pressão
     * intercalados. `layer` 0 cria a camada. Id ≥ 0 ou −Errc.
     */
    fun addDrawingStroke(layer: Long, tool: Int, rgba: FloatArray, width: Float, xyp: FloatArray): Long =
        nativeAddDrawingStroke(nativeHandle, layer, tool, rgba, width, xyp)
    /** Bits: 1 vetorial, 2 desenho. */
    fun vectorLayerFlags(layer: Long): Int = nativeVectorLayerFlags(nativeHandle, layer)
    /** Operação de ponto (Engine::PathOp) no espaço do grupo. Índice escolhido ou −1. */
    fun editMaskPath(layer: Long, mask: Int, op: Int, args: FloatArray, continuing: Boolean): Int =
        nativeEditMaskPath(nativeHandle, layer, mask, op, args, continuing)
    fun editVectorPath(layer: Long, group: Int, path: Int, op: Int, args: FloatArray, continuing: Boolean): Int =
        nativeEditVectorPath(nativeHandle, layer, group, path, op, args, continuing)
    /** Alça de largura da caixa de texto (dx, dy em px da composição). */
    fun dragTextBoxWidth(layer: Long, dx: Float, dy: Float, continuing: Boolean): Boolean =
        nativeDragTextBoxWidth(nativeHandle, layer, dx, dy, continuing)
    /** 0.5.0: alças dos parâmetros da forma, 6 floats cada (x, y, parâmetro, estilo, empurrão X/Y). */
    fun queryShapeParamHandles(layer: Long): FloatArray? = nativeQueryShapeParamHandles(nativeHandle, layer)
    /** 0.5.0: leva a alça do parâmetro ao ponto (x, y), em px da forma, origem no centro. */
    fun dragShapeParamHandle(layer: Long, param: Int, x: Float, y: Float, continuing: Boolean): Boolean =
        nativeDragShapeParamHandle(nativeHandle, layer, param, x, y, continuing)
    /** Alça de tamanho da forma (0..7), du/dv = passo em px da forma. */
    fun resizeShapeHandle(layer: Long, handle: Int, du: Float, dv: Float, keepRatio: Boolean, fromCenter: Boolean, continuing: Boolean): Boolean =
        nativeResizeShapeHandle(nativeHandle, layer, handle, du, dv, keepRatio, fromCenter, continuing)
    /** Apaga uma fonte importada (arquivo + lista); os textos voltam à fonte padrão. */
    fun removeImportedFont(path: String): Boolean = nativeWork.run(false) { nativeRemoveImportedFont(nativeHandle, path) }

    private external fun nativeAddDrawingLayer(handle: Long): Long
    private external fun nativeAddDrawingStroke(handle: Long, layer: Long, tool: Int, rgba: FloatArray, width: Float, xyp: FloatArray): Long
    private external fun nativeVectorLayerFlags(handle: Long, layer: Long): Int
    private external fun nativeEditMaskPath(handle: Long, layer: Long, mask: Int, op: Int, args: FloatArray, continuing: Boolean): Int
    private external fun nativeEditVectorPath(handle: Long, layer: Long, group: Int, path: Int, op: Int, args: FloatArray, continuing: Boolean): Int
    private external fun nativeDragTextBoxWidth(handle: Long, layer: Long, dx: Float, dy: Float, continuing: Boolean): Boolean
    private external fun nativeQueryShapeParamHandles(handle: Long, layer: Long): FloatArray?
    private external fun nativeDragShapeParamHandle(handle: Long, layer: Long, param: Int, x: Float, y: Float, continuing: Boolean): Boolean
    private external fun nativeResizeShapeHandle(handle: Long, layer: Long, which: Int, du: Float, dv: Float,
                                                 keepRatio: Boolean, fromCenter: Boolean, continuing: Boolean): Boolean
    private external fun nativeRemoveImportedFont(handle: Long, path: String): Boolean
}

/** The ten-slot JNI contract uses integers, including cache byte counters. */
data class PreRenderProgress(
    val running: Boolean = false,
    val complete: Boolean = false,
    val framesDone: Long = 0,
    val framesTotal: Long = 0,
    val width: Int = 0,
    val height: Int = 0,
    val direction: Int = 1,
    val error: Int = 0,
    val diskBytes: Long = 0,
    val residentBytes: Long = 0,
    /** 1.0.2: trecho do cache em quadros da composição `[firstFrame, endFrame)`. */
    val firstFrame: Long = 0,
    val endFrame: Long = 0,
    /** 1, 2, 4, 8 = qualidade do painel; 0 = o PreRender de 540p do gesto. */
    val divisor: Int = 0,
    /** Trechos de 8 quadros que edições desatualizaram (tocam ao vivo). */
    val dirtySegments: Int = 0,
) {
    val fraction: Float get() = if (framesTotal > 0) (framesDone.toDouble() / framesTotal).coerceIn(0.0, 1.0).toFloat() else 0f
    companion object {
        fun from(values: LongArray): PreRenderProgress {
            if (values.size < 10) return PreRenderProgress()
            val extra = values.size >= 14
            return PreRenderProgress(values[0] != 0L, values[1] != 0L,
                values[2].coerceAtLeast(0), values[3].coerceAtLeast(0),
                values[4].coerceIn(0, Int.MAX_VALUE.toLong()).toInt(), values[5].coerceIn(0, Int.MAX_VALUE.toLong()).toInt(),
                if (values[6] < 0) -1 else 1, values[7].toInt(), values[8].coerceAtLeast(0), values[9].coerceAtLeast(0),
                if (extra) values[10] else 0L, if (extra) values[11] else 0L,
                if (extra) values[12].coerceIn(0, 8).toInt() else 0,
                if (extra) values[13].coerceIn(0, Int.MAX_VALUE.toLong()).toInt() else 0)
        }
    }
}

/** O trecho do painel Pre Render & Pre Export (quadros da composição, `[in, out)`; -1 = nenhum escolhido). */
data class PreRenderRange(
    val inFrame: Long = -1,
    val outFrame: Long = -1,
    val effectiveIn: Long = 0,
    val effectiveOut: Long = 0,
    val loop: Boolean = false,
    val divisor: Int = 2,
    val fps: Double = 30.0,
) {
    val chosen: Boolean get() = inFrame >= 0 && outFrame > inFrame
    companion object {
        fun from(v: LongArray): PreRenderRange {
            if (v.size < 7) return PreRenderRange()
            return PreRenderRange(v[0], v[1], v[2], v[3], v[4] != 0L, v[5].toInt().takeIf { it in setOf(1, 2, 4, 8) } ?: 2,
                (v[6] / 1000.0).takeIf { it > 0.0 } ?: 30.0)
        }
    }
}

/** "Cabe ~Xs" (motor: render/PreRenderPlan.hpp). */
data class PreRenderFit(
    val width: Int = 0,
    val height: Int = 0,
    val divisor: Int = 2,
    val mode: Int = 0,
    val fps: Double = 30.0,
    val fitsSeconds: Double = 0.0,
    val rangeSeconds: Double = 0.0,
    val bytesPerSecond: Long = 0,
    val availableBytes: Long = 0,
    val rangeBytes: Long = 0,
    val fits: Boolean = false,
) {
    companion object {
        fun from(v: LongArray): PreRenderFit {
            if (v.size < 11) return PreRenderFit()
            return PreRenderFit(v[0].toInt(), v[1].toInt(), v[2].toInt(), v[3].toInt(), v[4] / 1000.0, v[5] / 1000.0,
                v[6] / 1000.0, v[7], v[8], v[9], v[10] != 0L)
        }
    }
}

/** O pré-export: um MP4 do trecho no cache; `stale` = uma edição mudou o trecho depois. */
data class PreExportStatus(
    val running: Boolean = false,
    val complete: Boolean = false,
    val stale: Boolean = false,
    val framesDone: Long = 0,
    val framesTotal: Long = 0,
    val inFrame: Long = 0,
    val outFrame: Long = 0,
    val width: Int = 0,
    val height: Int = 0,
    val divisor: Int = 2,
    val dirtySegments: Int = 0,
    val fps: Double = 30.0,
    val bytes: Long = 0,
    val error: Int = 0,
    val path: String = "",
) {
    val fraction: Float get() = if (framesTotal > 0) (framesDone.toDouble() / framesTotal).coerceIn(0.0, 1.0).toFloat() else 0f
    /** Pronto e ainda igual à edição: a reprodução pode tocar o vídeo. */
    val playable: Boolean get() = complete && !stale && path.isNotEmpty()
    companion object {
        fun from(v: LongArray, path: String): PreExportStatus {
            if (v.size < 14) return PreExportStatus()
            return PreExportStatus(v[0] != 0L, v[1] != 0L, v[2] != 0L, v[3], v[4], v[5], v[6], v[7].toInt(), v[8].toInt(),
                v[9].toInt(), v[10].toInt(), (v[11] / 1000.0).takeIf { it > 0.0 } ?: 30.0, v[12], v[13].toInt(), path)
        }
    }
}

/**
 * 1.0.2: o trecho importado ([AureaEngine.importTrimmedMedia]). [windowStartUs] é
 * onde ele começa na régua do original; [reused] = um trecho que já cobria o corte.
 */
data class TrimmedMedia(val path: String, val windowStartUs: Long, val windowEndUs: Long,
                        val bytes: Long, val sourceBytes: Long, val reused: Boolean)

/** Checkpoint de export que o motor continua: do quadro [resumeFrame] de [totalFrames], no degrau [safeMode]. */
data class ExportResumeCandidate(val resumeFrame: Int, val totalFrames: Int, val safeMode: Int) {
    val percent: Int get() = if (totalFrames > 0) (resumeFrame.toLong() * 100 / totalFrames).toInt().coerceIn(0, 99) else 0
}
