// =============================================================================
//  Aurea / platform / ios / bridge / AureaEngine.h
//
//  A superfície ObjC que o SwiftUI usa. ObjC PURO de propósito: este cabeçalho é
//  lido pelo Swift Bridging Header, que compila como ObjC — um `#include` de
//  C++ aqui dentro contaminaria a compilação do app inteiro.
//
//  REGRAS DESTA FRONTEIRA (as mesmas do JNI, e pelos mesmos motivos):
//
//   1. NENHUM BITMAP atravessa. O preview vai do renderer direto para o
//      CAMetalLayer da view; o Swift nunca monta um UIImage do preview.
//   2. A UI NÃO processa frame nem dita o ritmo. Ela manda comandos (em bloco,
//      uma travessia por frame) e lê estado.
//   3. Nenhum ponteiro do motor cruza. IDs de camada são `long long`.
//
//  A implementação (AureaEngine.mm) é o espelho do AureaEngine.kt + do
//  aurea_jni.cpp do Android: o C++ é a fonte de verdade, aqui só se traduz.
// =============================================================================
#import <Foundation/Foundation.h>
#import <Metal/Metal.h>
#import <QuartzCore/QuartzCore.h>
#import <UIKit/UIKit.h>
#import <simd/simd.h>

NS_ASSUME_NONNULL_BEGIN

/// Runs one local, synthetic Settings benchmark on a private worker/engine.
FOUNDATION_EXPORT NSDictionary<NSString*, id>* AureaRunDiagnosticProbe(
    NSString* probe, BOOL intense, NSString* scratch, BOOL (^isCancelled)(void),
    void (^checkpoint)(NSString*, NSDictionary<NSString*, id>*));

#if DEBUG
/// Native media regression used only by the opt-in simulator export probe.
FOUNDATION_EXPORT NSDictionary<NSString*, id>* AureaVerifyVideoDecoder(NSString* path, NSUInteger expectedFrames);
#endif

/// O estado do motor que a UI lê a cada frame. Campos que a UI desenha, mais
/// nada: é o recorte de `bridge::EngineStatusPOD` (BridgePods.hpp) com os nomes
/// que o Swift entende.
typedef struct {
    int32_t  state;                 ///< EngineState (0 = nao inicializado, 1 = pronto, ...)
    int32_t  lastError;             ///< Errc
    uint32_t modelRevision;         ///< muda quando a UI precisa reler as listas
    uint32_t thumbnailGeneration;   ///< muda quando uma miniatura nova fica pronta
    float    compFps;
    uint32_t compWidth;
    uint32_t compHeight;
    float    currentFps;
    float    averageFrameMs;
    float    gpuMs;
    float    cpuMs;
    float    decodeMs;
    uint32_t previewWidth;
    uint32_t previewHeight;
    uint32_t previewNumerator;
    uint32_t previewDenominator;
    uint32_t previewAuto;
    uint32_t previewBufferStatus;  ///< shared packed ready/target/active/limited flags
    int64_t  playhead;              ///< frame
    int64_t  duration;              ///< frames
    uint32_t playing;
    uint32_t layerCount;
    uint32_t selectedCount;
    uint32_t canUndo;
    uint32_t canRedo;
    uint32_t dirty;
    uint32_t recoveryAvailable;
    uint32_t droppedFrames;
    uint64_t gpuMemoryBytes;
    uint64_t cpuMemoryBytes;
} AureaStatus;

/// Chaves de `-perf` (painel DEV). Documentadas aqui em vez de espalhadas em
/// strings soltas pelo Swift.
extern NSString* const AureaPerfPreviewFps;
extern NSString* const AureaPerfCpuMs;
extern NSString* const AureaPerfGpuMs;
extern NSString* const AureaPerfDecodeMs;
extern NSString* const AureaPerfDrawCalls;
extern NSString* const AureaPerfTriangles;
extern NSString* const AureaPerfParticles;
extern NSString* const AureaPerfPipelines;
extern NSString* const AureaPerfShaders;
extern NSString* const AureaPerfPassesExecuted;
extern NSString* const AureaPerfPassesCulled;
extern NSString* const AureaPerfDroppedFrames;
extern NSString* const AureaPerfGpuMemoryBytes;
extern NSString* const AureaPerfCpuMemoryBytes;
extern NSString* const AureaPerfDecoder;
extern NSString* const AureaPerfGpuName;

/// Chaves de uma linha de camada (`-layers`). Espelham `bridge::LayerRow`.
extern NSString* const AureaLayerId;
extern NSString* const AureaLayerKind;
extern NSString* const AureaLayerName;
extern NSString* const AureaLayerStartFrame;
extern NSString* const AureaLayerEndFrame;
extern NSString* const AureaLayerOffsetFrames;
extern NSString* const AureaLayerOpacity;
extern NSString* const AureaLayerFlags;
extern NSString* const AureaLayerEffectCount;
extern NSString* const AureaLayerMaskCount;
extern NSString* const AureaLayerKeyframeCount;
extern NSString* const AureaLayerBlendMode;
extern NSString* const AureaLayerSelected;
extern NSString* const AureaLayerVisible;
extern NSString* const AureaLayerLocked;
extern NSString* const AureaLayerSolo;
extern NSString* const AureaLayerAnimated;
extern NSString* const AureaLayerThreeD;
extern NSString* const AureaLayerLabel;
/// A LINHA da timeline (`LayerRow::trackId`): mesma linha = mesma fileira.
/// 0 = projeto antigo sem linha (a camada é a linha dela).
extern NSString* const AureaLayerTrackId;
/// 0.5.3 (`-groupLayers:`): a linha de dentro pode ser movida/aparada no lugar.
extern NSString* const AureaLayerInlineEditable;

/// Chaves de um keyframe (`-keyframesForLayer:` / `-allKeyframes`).
extern NSString* const AureaKeyframeProperty;
extern NSString* const AureaKeyframeEffectIndex;
extern NSString* const AureaKeyframeTime;
extern NSString* const AureaKeyframeValue;
extern NSString* const AureaKeyframeInterpolation;

/// Chaves do inspetor de camada (`-layerDetail:`).
extern NSString* const AureaDetailKind;
extern NSString* const AureaDetailStartFrame;
extern NSString* const AureaDetailEndFrame;
extern NSString* const AureaDetailPosition;       ///< NSArray<NSNumber*> de 3
extern NSString* const AureaDetailScale;
extern NSString* const AureaDetailRotation;       ///< graus
extern NSString* const AureaDetailAnchor;
extern NSString* const AureaDetailOpacity;
extern NSString* const AureaDetailSkew;
extern NSString* const AureaDetailAnimatedMask;   ///< bit n = propriedade n animada
extern NSString* const AureaDetailKeyAtPlayhead;  ///< bit n = keyframe no playhead
extern NSString* const AureaDetailSourceSize;
extern NSString* const AureaDetailSourceFps;
extern NSString* const AureaDetailEffectCount;
extern NSString* const AureaDetailMaskCount;
extern NSString* const AureaDetailLocalPlayhead;
extern NSString* const AureaDetailParentId;
extern NSString* const AureaDetailAudioGain;
extern NSString* const AureaDetailAudioVolume;
extern NSString* const AureaDetailAudioPan;
extern NSString* const AureaDetailAudioFlags;
extern NSString* const AureaDetailSpeed;
extern NSString* const AureaDetailTimeFlags;
extern NSString* const AureaDetailShape;
extern NSString* const AureaDetailCorners;        ///< 8 floats: caixa da camada na tela
extern NSString* const AureaDetailParentAffine;   ///< 6 floats (a b c d tx ty)
extern NSString* const AureaDetailGeomFlags;

/// Chaves da composição (`-composition`).
extern NSString* const AureaCompositionId;
extern NSString* const AureaCompositionName;
extern NSString* const AureaCompositionWidth;
extern NSString* const AureaCompositionHeight;
extern NSString* const AureaCompositionFps;
extern NSString* const AureaCompositionDuration;
extern NSString* const AureaCompositionBackground;   ///< NSArray de 4 (r g b a linear)
extern NSString* const AureaCompositionSizeCap;      ///< NSArray de 2 (lado maior, lado menor)
extern NSString* const AureaCompositionDepth;        ///< pré-composição aberta (0 = principal)

/// Chaves de efeito (`-effectCatalog`, `-effectsForLayer:`).
extern NSString* const AureaEffectId;
extern NSString* const AureaEffectTypeId;
extern NSString* const AureaEffectName;
extern NSString* const AureaEffectCategory;
extern NSString* const AureaEffectEnabled;
extern NSString* const AureaEffectParamCount;
extern NSString* const AureaEffectKnown;
/// Omega aparência: 0 efeito comum; 2 borda, 3 sombra (decorações de Borda e sombra).
extern NSString* const AureaEffectRole;

/// Chaves de parâmetro de efeito (`-effectParamsForLayer:effectId:`).
extern NSString* const AureaParamIndex;
extern NSString* const AureaParamType;
extern NSString* const AureaParamLabel;
extern NSString* const AureaParamUnit;
extern NSString* const AureaParamId;
extern NSString* const AureaParamValue;        ///< NSArray de 4 (RGBA ou 1 valor)
extern NSString* const AureaParamDefault;
extern NSString* const AureaParamMin;         ///< faixa do SLIDER
extern NSString* const AureaParamMax;
extern NSString* const AureaParamHardMin;     ///< faixa DIGITADA (teclado); contém a do slider
extern NSString* const AureaParamHardMax;
extern NSString* const AureaParamAnimated;
extern NSString* const AureaParamEnumLabels;   ///< NSArray<NSString*>
/// Seção do painel (ParamSection): ordinal 1..N (0 = solto), chave, título,
/// interruptor (índice do Bool que liga a seção, −1 = sem), aberta, e a dica (ⓘ).
extern NSString* const AureaParamSection;
extern NSString* const AureaParamSectionId;
extern NSString* const AureaParamSectionLabel;
extern NSString* const AureaParamSectionToggle;
extern NSString* const AureaParamSectionOpen;
extern NSString* const AureaParamTip;
/// Omega efeitos (área 07, P0-1): apresentação resolvida pelo motor
/// (EffectParamRow +136..+159). `control` = ParamControl (0 = sem controle
/// numérico; 1 slider, 2 régua, 3 ponto, 4 XYZ, 5 orientação, 6 disco de matiz);
/// `step` = valor por risco da régua (0 = sem régua); `origin` = origem do
/// slider; `enumStyle` = 1 segmentado, 2 suspenso (0 = não é escolha);
/// `rowFlags` = bit 0 habilitado, bit 1 disco de matiz.
extern NSString* const AureaParamControl;
extern NSString* const AureaParamStep;
extern NSString* const AureaParamOrigin;
extern NSString* const AureaParamEnumStyle;
extern NSString* const AureaParamRowFlags;

/// Progresso do export (`-exportProgress`).
extern NSString* const AureaExportRunning;
extern NSString* const AureaExportFinished;
extern NSString* const AureaExportResult;      ///< Errc
extern NSString* const AureaExportFramesTotal;
extern NSString* const AureaExportFramesDone;
extern NSString* const AureaExportFps;
extern NSString* const AureaExportEtaSeconds;
extern NSString* const AureaExportFlags;
/// Motivo da falha (aurea::ExportFailure, export/ExportRules.hpp): 0 = nenhum.
extern NSString* const AureaExportFailure;
extern NSString* const AureaExportMessage;

/// Códigos de export (Engine::ExportFlag).
typedef NS_OPTIONS(uint32_t, AureaExportFlag) {
    AureaExportFlagHardwareEncoder = 1u << 0,
    AureaExportFlagSoftwareEncoder = 1u << 1,
    AureaExportFlagThermalReduced  = 1u << 2,
    AureaExportFlagFrameFallback   = 1u << 3,
    /// Export refeito no modo de segurança depois de o encoder travar.
    AureaExportFlagSafeMode        = 1u << 4,
    /// 0.3.2 (CheckpointManager, Engine::kExportResumed): esta sessão continuou
    /// um export interrompido do último GOP íntegro; `framesDone` começa nele.
    AureaExportFlagResumed         = 1u << 5,
    /// 0.3.2 (Engine::kExportResumable): terminou sem arquivo, mas a MESMA
    /// tentativa (mesmo degrau) continua do checkpoint em vez de descer a escada.
    AureaExportFlagResumable       = 1u << 6,
    /// 0.3.2: reduções que a tela avisa (antes só iam para o log).
    AureaExportFlagBlurReduced     = 1u << 13,
    AureaExportFlagResolutionCapped = 1u << 14,
    AureaExportFlagEnvironmentFallback = 1u << 15,
    AureaExportFlagModelFallback   = 1u << 18,
    /// 0.5.2 (Engine::kExportElementsOmitted): algum quadro saiu sem um
    /// elemento que não pôde ser desenhado (como a prévia mostra).
    AureaExportFlagElementsOmitted = 1u << 19,
    /// 1.1.6 (Engine::kExportAudioOmitted): o áudio de uma mídia que não pôde
    /// ser lido saiu mudo (como a prévia toca).
    AureaExportFlagAudioOmitted    = 1u << 21,
};

/// Códigos de codec de saída (ExportCodec).
typedef NS_ENUM(uint16_t, AureaExportCodec) {
    AureaExportCodecH264 NS_SWIFT_NAME(h264) = 0,
    AureaExportCodecHEVC NS_SWIFT_NAME(hevc) = 1,
    AureaExportCodecAV1 NS_SWIFT_NAME(av1) = 2,
    AureaExportCodecProRes NS_SWIFT_NAME(proRes) = 3,
};

/// Propriedade animável (TrackProperty) — as que a bridge expõe.
typedef NS_ENUM(uint16_t, AureaTrackProperty) {
    AureaTrackPropertyPositionX = 0,
    AureaTrackPropertyPositionY = 1,
    AureaTrackPropertyPositionZ = 2,
    AureaTrackPropertyScaleX = 3,
    AureaTrackPropertyScaleY = 4,
    AureaTrackPropertyScaleZ = 5,
    AureaTrackPropertyRotationX = 6,
    AureaTrackPropertyRotationY = 7,
    AureaTrackPropertyRotationZ = 8,
    AureaTrackPropertyAnchorX = 9,
    AureaTrackPropertyAnchorY = 10,
    AureaTrackPropertyAnchorZ = 11,
    AureaTrackPropertyOpacity = 12,
    AureaTrackPropertySkewX = 13,
    AureaTrackPropertySkewY = 14,
    /// Os números batem com `TrackProperty` (core/Types.hpp), contados na
    /// ordem do enum: 15..29 são as trilhas 3D, de luz, de material e de
    /// texto; 30 é o remapeamento de tempo e 31 o parâmetro de efeito.
    AureaTrackPropertyTimeRemap = 30,
    AureaTrackPropertyEffectParam = 31,
};

/// As duas trilhas que não são transform, para quem monta um `TrackRef`
/// completo (o keyframe de efeito precisa do par effectIndex/paramIndex).
static const uint32_t AureaTrackPropertyInvalidEffectIndex = 0xFFFFFFFFu;

/// A ponte. Uma instância por app (o motor é um só, como no Android).
///
/// CICLO DE VIDA, na ordem que importa:
///   init → start → attachMetalLayer → (CADisplayLink chama requestRender)
///        → detachSurface → stop
/// `stop` destrói o Engine ANTES do backend Metal (a posse do backend é do
/// motor) e cancela o display link da view — a view chama `detachSurface`
/// antes de morrer.
NS_SWIFT_NAME(AureaEngine)
@interface AureaEngine : NSObject
- (float)clampPinchFactor:(float)factor scaleX:(float)x scaleY:(float)y scaleZ:(float)z threeD:(BOOL)threeD;
/// Pinça 3D com a regra de profundidade do motor (Z de conteúdo acompanha X).
- (float)clampPinchFactor3D:(float)factor kind:(int)kind scaleX:(float)x scaleY:(float)y scaleZ:(float)z NS_SWIFT_NAME(clampPinchFactor3D(_:kind:scaleX:scaleY:scaleZ:));
/// Escala 3D de gesto já no formato gravado: axis 0..2 eixo, 3 uniforme, 4 ajustar (GestureMath.hpp).
- (NSArray<NSNumber*>*)gestureScale3D:(int)kind scaleX:(float)x scaleY:(float)y scaleZ:(float)z axis:(int)axis factor:(float)factor NS_SWIFT_NAME(gestureScale3D(_:scaleX:scaleY:scaleZ:axis:factor:));
- (NSArray<NSNumber*>*)fitCanvas:(NSArray<NSNumber*>*)values fill:(BOOL)fill NS_SWIFT_NAME(fitCanvas(_:fill:));
- (NSArray<NSNumber*>*)previewGestureBasis:(long long)layer;
- (NSArray<NSNumber*>*)pivotDragBasis:(long long)layer;
- (NSArray<NSNumber*>*)previewGestureValue:(NSArray<NSNumber*>*)basis dx:(float)dx dy:(float)dy rotate:(BOOL)rotate;

/// `cache` e `documents` são as pastas do app. `documents` é onde o .aurea e a
/// mídia importada moram — o MESMO formato de arquivo do Android.
- (instancetype)initWithCacheDirectory:(NSString*)cacheDirectory
                    documentsDirectory:(NSString*)documentsDirectory NS_DESIGNATED_INITIALIZER;
- (instancetype)init NS_UNAVAILABLE;

/// Sobe o motor: dispositivo Metal, backend, renderer, thread de render.
/// `device` nulo = o dispositivo padrão do sistema.
- (BOOL)startWithDevice:(nullable id<MTLDevice>)device
          refreshRate:(double)refreshRate
                debug:(BOOL)debug
                error:(NSString* _Nullable* _Nullable)error;

- (void)stop;
/// App em segundo plano: pausa, devolve os decoders, grava o cache de pipeline.
- (void)suspend;
- (void)resume;
/// A janela voltou a aparecer: reapresenta mesmo sem mudança no modelo.
- (void)invalidate;
/// Pressão de memória: `level` no mesmo espírito do TRIM_MEMORY_* do Android.
- (int64_t)trimMemory:(int32_t)level;
- (void)reportMemoryHeadroom:(uint64_t)available critical:(uint64_t)critical lowMemory:(BOOL)lowMemory;
/// Process allocation headroom reported by iOS; zero can mean the app exceeded its limit.
/// Simulator without an app limit uses a measured host-RAM/residency budget.
- (uint64_t)availableMemoryBytes;
/// Estado térmico (0 nominal … 4 crítico) vindo de NSProcessInfo.
- (void)setThermalLevel:(uint32_t)level throttling:(BOOL)throttling;
/// 0.5.3: degrau do orçamento de memória do export (0 = o normal … 3 = o mais
/// contido). O app sobe um degrau quando o processo anterior morreu no meio de
/// um export de vídeo e volta a 0 quando um export termina; chamado antes de
/// cada partida de vídeo (vale para o próximo start).
- (void)setExportMemoryStep:(uint32_t)step;

@property (nonatomic, readonly) BOOL running;
/// Nome da GPU + versão do driver, para os Ajustes.
@property (nonatomic, readonly, copy) NSString* deviceSummary;

// --- Superfície -------------------------------------------------------------
/// A `CAMetalLayer*` da view entra AQUI: `SurfaceDesc::nativeWindow` é o layer
/// no iOS (ver render/GPUBackend.hpp). O layer é EMPRESTADO — a posse é da view.
- (BOOL)attachMetalLayer:(CAMetalLayer*)layer width:(int)width height:(int)height;
- (void)detachSurface;
- (void)detachMetalLayer:(CAMetalLayer*)layer;
- (void)resizeMetalLayer:(CAMetalLayer*)layer width:(int)width height:(int)height;
- (void)resizeSurfaceWidth:(int)width height:(int)height;
@property (nonatomic, readonly) BOOL hasSurface;
/// Acorda a thread de render e força um quadro.
- (void)requestRender;
/// Pulso do vsync: acorda a thread, que só redesenha se algo mudou.
- (void)wakeRender;

// --- Estado -----------------------------------------------------------------
/// `YES` se leu. Sem alocação: a UI chama isto uma vez por frame.
- (BOOL)readStatus:(AureaStatus*)out NS_SWIFT_NAME(readStatus(_:));

/// Sensor transport only. The shared engine owns pose conversion, keyframes,
/// playback and the recording history group; values are OpenGL column-major.
- (BOOL)realCameraStart:(long long)layer NS_SWIFT_NAME(realCameraStart(_:));
- (BOOL)realCameraRecord:(BOOL)recording NS_SWIFT_NAME(realCameraRecord(_:));
- (BOOL)realCameraSample:(simd_float4x4)pose timestampNs:(uint64_t)timestampNs
             positional:(BOOL)positional sensitivity:(float)sensitivity inverted:(BOOL)inverted
    NS_SWIFT_NAME(realCameraSample(_:timestampNs:positional:sensitivity:inverted:));
- (BOOL)realCameraHold NS_SWIFT_NAME(realCameraHold());
- (BOOL)realCameraRecenter NS_SWIFT_NAME(realCameraRecenter());
/// Andar (m/s, + frente, 0 parado) e profundidade (× do frente/trás medido).
- (BOOL)realCameraWalk:(float)speed depth:(float)depth NS_SWIFT_NAME(realCameraWalk(_:depth:));
- (void)realCameraStop NS_SWIFT_NAME(realCameraStop());
/// active, recording, last native frame keyed, actual position tracking mode.
- (NSArray<NSNumber*>*)realCameraStatus NS_SWIFT_NAME(realCameraStatus());

/// Pares de quadros [inicio, fim exclusivo] já renderizados na composição atual.
/// Snapshot curto: não aguarda o renderer nem a GPU.
- (NSArray<NSNumber*>*)previewBufferRanges NS_SWIFT_NAME(previewBufferRanges());
- (uint32_t)localAiStatus NS_SWIFT_NAME(localAiStatus());
/// Painel DEV: medido, nunca estimado (chaves AureaPerf*).
- (NSDictionary<NSString*, id>*)perf;
#if DEBUG
/// Read-only native render/capture diagnostics for parity CI, absent in Release.
- (NSDictionary<NSString*, id>*)renderDiagnostics;
#endif
/// O que o motor decidiu para ESTE aparelho (chaves do DeviceReport do Android).
- (NSDictionary<NSString*, NSNumber*>*)deviceReport;

// --- Proxy de edição ("Otimizar vídeos pesados", 0.2.5) ---------------------
// A política, a fila e o cache são do motor (PreviewProxyService); a UI escolhe
// o modo, lê o progresso e limpa. Mesmo contrato do nativeProxy* do Android.
/// 0 Automático · 1 Sempre · 2 Desligado.
- (void)setProxyMode:(uint32_t)mode NS_SWIFT_NAME(setProxyMode(_:));
/// UI v2 (teste): refino da prévia parada em 100 ms (v1: 250 ms). Par do aurea_jni.cpp.
- (void)setQuickRefine:(BOOL)on NS_SWIFT_NAME(setQuickRefine(_:));
/// UI v2: dividir leva a metade da direita ao topo da pilha, com o mesmo nome. Par do aurea_jni.cpp.
- (void)setSplitToTop:(BOOL)on NS_SWIFT_NAME(setSplitToTop(_:));
/// UI v2: a camada nova entra com `seconds` de duração (0 = regra de antes). Par do aurea_jni.cpp.
- (void)setNewLayerSeconds:(float)seconds NS_SWIFT_NAME(setNewLayerSeconds(_:));
- (uint32_t)proxyMode NS_SWIFT_NAME(proxyMode());
/// Pedidos desta sessão de projeto: "queued", "generating", "ready", "failed"
/// e "progress" (0..1, do vídeo sendo otimizado).
- (NSDictionary<NSString*, NSNumber*>*)proxySummary NS_SWIFT_NAME(proxySummary());
/// Proxy do vídeo da camada: "state" (0 nenhum · 1 na fila · 2 gerando ·
/// 3 pronto · 4 falhou) e "progress" (0..1).
- (NSDictionary<NSString*, NSNumber*>*)proxyStatus:(long long)layer NS_SWIFT_NAME(proxyStatus(_:));
- (BOOL)regenerateProxy:(long long)layer NS_SWIFT_NAME(regenerateProxy(_:));
- (BOOL)cancelProxy:(long long)layer NS_SWIFT_NAME(cancelProxy(_:));
/// Bytes da mídia otimizada em disco (percorre a pasta: fora da main thread).
- (uint64_t)proxyCacheBytes NS_SWIFT_NAME(proxyCacheBytes());
/// Apaga a mídia otimizada; devolve os bytes liberados. O export segue no original.
- (uint64_t)clearProxyCache NS_SWIFT_NAME(clearProxyCache());
/// Export em andamento (chaves AureaExport*).
- (NSDictionary<NSString*, id>*)exportProgress;
- (NSString*)exportDiagnostics;
/// App-local organizer for effect and plugin shortcuts.
- (NSString*)effectCategories:(NSString*)request NS_SWIFT_NAME(effectCategories(_:));

// --- Projeto ----------------------------------------------------------------
- (BOOL)newProjectWidth:(uint32_t)width height:(uint32_t)height fps:(double)fps title:(nullable NSString*)title;
/// fps livre (1–240; o motor encaixa a razão NTSC) e o fundo inicial da
/// composição em RGBA sRGB, fora do histórico.
- (BOOL)newProjectWidth:(uint32_t)width height:(uint32_t)height fps:(double)fps title:(nullable NSString*)title
            backgroundR:(float)r g:(float)g b:(float)b a:(float)a;
- (BOOL)loadProject:(NSString*)path;
/// Failure belongs to this load request. Older BOOL callers remain supported.
- (BOOL)loadProject:(NSString*)path error:(NSString* _Nullable* _Nullable)error
         errorCode:(int32_t* _Nullable)errorCode NS_SWIFT_NAME(loadProject(_:error:code:));
- (BOOL)saveProject:(NSString*)path;
/// Flush UI commands before dispatching. Safe to execute on an IO queue.
- (BOOL)autosaveProject;
/// Sair do app / segundo plano: grava QUALQUER mudança (drena os comandos),
/// sem as regras do autosave. -1 = já estava gravado (nada escrito);
/// 0 = gravou; outro = código Errc da falha (o arquivo anterior segue intacto).
- (NSInteger)saveProjectIfDirty;
- (BOOL)recoverSession;
- (void)discardRecovery;
/// Nome da composição aberta ("" quando não há projeto).
@property (nonatomic, readonly, copy) NSString* compositionName;
/// Pré-composição aberta (0 = principal).
@property (nonatomic, readonly) uint32_t precompDepth;
/// Passos do Desfazer agora, com a fila já aplicada.
@property (nonatomic, readonly) uint32_t undoSteps;
- (BOOL)openPrecomp:(long long)layerId;
- (BOOL)closePrecomp;
// --- 0.5.3: o grupo aberto NA timeline (EngineGroupInline.cpp) -----------------
// Sem entrar no grupo: as camadas de dentro de `groupId` (camada de grupo da
// composição aberta). Os ids de dentro só valem junto com o grupo; os quadros
// estão no tempo de fora (dentro + início do grupo − offset do grupo).
/// Linhas de dentro (as chaves de `-layers`, mais `AureaLayerInlineEditable`).
- (NSArray<NSDictionary<NSString*, id>*>*)groupLayers:(long long)groupId;
- (BOOL)setInlineEditTarget:(long long)groupId layer:(long long)layerId;
/// Move/estica camadas de dentro (tempo de fora), um passo de desfazer.
- (BOOL)setGroupLayerRanges:(long long)groupId layers:(NSArray<NSNumber*>*)layerIds
                     starts:(NSArray<NSNumber*>*)starts ends:(NSArray<NSNumber*>*)ends;
/// Aparar início (0) / fim (1) ou mover (6) uma camada de dentro; `frame` no tempo de fora.
- (BOOL)editGroupClipTime:(long long)groupId layer:(long long)layerId operation:(uint32_t)operation frame:(int64_t)frame;
/// Miniatura de uma camada de dentro (`frame` no tempo de fora).
- (nullable NSData*)thumbnailForGroup:(long long)groupId layer:(long long)layerId frame:(int32_t)frame
                               height:(uint32_t)height outWidth:(nullable uint32_t*)outWidth;
/// Onda de uma camada de dentro (`startFrame` no tempo de fora).
- (nullable NSData*)waveformForGroup:(long long)groupId layer:(long long)layerId startFrame:(double)startFrame
                     framesPerBucket:(double)framesPerBucket count:(uint32_t)count;
/// Bits do que a última abertura precisou fazer (Engine::LoadNotice).
@property (nonatomic, readonly) uint32_t lastLoadNotice;
@property (nonatomic, readonly) uint32_t lastLoadMissingAssets;

// --- Comandos (bloco) --------------------------------------------------------
// A UI começa um bloco, emite os comandos do gesto e fecha. O `flush` atravessa
// a fronteira UMA vez — é o mesmo desenho do CommandBatch.kt do Android.
- (void)beginBatch;
/// Manda o bloco pendente e o esvazia. Devolve quantos comandos entraram.
- (NSInteger)flush;

- (void)undo;
- (void)redo;
- (void)beginUndoGroup;
- (void)endUndoGroup;

// --- Reprodução -------------------------------------------------------------
- (void)play;
- (void)pause;
- (void)togglePlayback;
/// Startup runs on the lifecycle queue; progress is a no-I/O snapshot.
- (int32_t)startPreRender:(int32_t)direction NS_SWIFT_NAME(startPreRender(direction:));
- (int32_t)startGroupPreRender:(int64_t)layer direction:(int32_t)direction NS_SWIFT_NAME(startGroupPreRender(_:direction:));
- (void)cancelPreRender NS_SWIFT_NAME(cancelPreRender());
/// running, complete, framesDone, framesTotal, width, height, direction, error, diskBytes, residentBytes,
/// firstFrame, endFrame, divisor (0 = gesto), dirtySegments (1.0.2).
- (NSArray<NSNumber*>*)preRenderProgress NS_SWIFT_NAME(preRenderProgress());
// --- Pre Render & Pre Export (1.0.2, motor: EnginePreRenderRange.cpp) ----------
/// 0 Início no cabeçote, 1 Fim no cabeçote, 2 Inteiro, 3 Limpar.
- (BOOL)preRenderRangeAction:(int32_t)action NS_SWIFT_NAME(preRenderRangeAction(_:));
/// in, out (-1 = nenhum), effectiveIn, effectiveOut, loop, divisor, fps.
- (NSArray<NSNumber*>*)preRenderRange NS_SWIFT_NAME(preRenderRange());
- (void)setPreRenderLoop:(BOOL)on NS_SWIFT_NAME(setPreRenderLoop(_:));
- (void)setPreRenderQuality:(int32_t)divisor NS_SWIFT_NAME(setPreRenderQuality(_:));
/// width, height, divisor, mode, fps, fitsSeconds, rangeSeconds, bytesPerSecond, availableBytes, rangeBytes, fits.
- (NSArray<NSNumber*>*)preRenderFit:(int32_t)divisor mode:(int32_t)mode NS_SWIFT_NAME(preRenderFit(_:mode:));
/// Startup freezes a document: lifecycle queue.
- (int32_t)startPreRenderRange:(int32_t)divisor NS_SWIFT_NAME(startPreRenderRange(_:));
- (int32_t)startPreExport:(int32_t)divisor NS_SWIFT_NAME(startPreExport(_:));
- (void)cancelPreExport NS_SWIFT_NAME(cancelPreExport());
/// running, complete, stale, framesDone, framesTotal, in, out, width, height, divisor, dirtySegments, fps, bytes, error.
- (NSArray<NSNumber*>*)preExportStatus NS_SWIFT_NAME(preExportStatus());
/// Caminho do MP4 pronto ("" = nenhum).
- (NSString*)preExportPath NS_SWIFT_NAME(preExportPath());
/// Trechos desatualizados [de, até) em pares (mode 0 PreRender, 1 pré-export).
- (NSArray<NSNumber*>*)preRenderDirty:(int32_t)mode NS_SWIFT_NAME(preRenderDirty(_:));
- (int64_t)preExportDiskBytes NS_SWIFT_NAME(preExportDiskBytes());
- (void)seekToFrame:(int64_t)frame;
- (void)stepFrames:(int32_t)frames;
- (void)scrubToFrame:(int64_t)frame;
- (void)scrubBegin;
- (void)scrubEnd;
- (void)setLoop:(BOOL)loop;
- (void)setPlaybackSpeed:(float)speed;
- (void)setPreviewScaleNumerator:(uint32_t)numerator denominator:(uint32_t)denominator automatic:(BOOL)automatic;
/// Zoom/pan da VISTA da prévia (pan em px do drawable). Só o passe de saída:
/// sem desfazer, nunca no render/export.
- (void)setViewportZoom:(float)zoom panX:(float)panX panY:(float)panY;
- (void)setPreviewGuideFlags:(uint32_t)flags gridSpacing:(float)spacing gridRGB:(uint32_t)rgb blendMode:(uint32_t)mode;

// --- Camadas ----------------------------------------------------------------
- (void)setLayer:(long long)layerId name:(NSString*)name;
- (void)setLayer:(long long)layerId visible:(BOOL)visible;
- (void)setLayer:(long long)layerId locked:(BOOL)locked;
- (void)setLayer:(long long)layerId solo:(BOOL)solo;
- (void)setLayer:(long long)layerId label:(uint32_t)label;
/// Máscara de recorte: a camada só aparece onde a de baixo (ordem de desenho)
/// tem alfa. Criar exige o bit `clipCandidate`; liberar solta também a cadeia
/// recortada logo acima. Um passo de desfazer. NO = recusado.
- (BOOL)setLayer:(long long)layerId clipToBelow:(BOOL)on;
/// AE compositing (EngineAeCompositing.cpp). Preservar transparência (o T do
/// AE): a camada só pinta onde a pilha abaixo tem alfa (bit 17 das flags).
- (BOOL)setLayer:(long long)layerId preserveTransparency:(BOOL)on;
/// Tímida (o Shy do AE; bit 16 das flags) e "Ocultar camadas tímidas" da
/// composição atual: a timeline filtra, o quadro não muda.
- (BOOL)setLayer:(long long)layerId shy:(BOOL)on;
- (BOOL)setHideShy:(BOOL)on NS_SWIFT_NAME(setHideShy(_:));
- (BOOL)hideShy NS_SWIFT_NAME(hideShy());
// --- AE animation (EngineAeAnimation.cpp) --------------------------------------
/// Key do texto-fonte no cabeçote com o texto que aparece agora. Devolve o
/// quadro LOCAL do key (−1 = recusado). Um passo de desfazer.
- (long long)addTextSourceKey:(long long)layerId NS_SWIFT_NAME(addTextSourceKey(_:));
/// Troca o conteúdo do key do quadro LOCAL `frame`. Um passo de desfazer.
- (BOOL)setTextSourceKey:(long long)layerId frame:(long long)frame content:(NSString*)content
    NS_SWIFT_NAME(setTextSourceKey(_:frame:content:));
- (BOOL)deleteTextSourceKey:(long long)layerId frame:(long long)frame NS_SWIFT_NAME(deleteTextSourceKey(_:frame:));
/// Quadros LOCAIS dos keys do texto-fonte, em ordem.
- (NSArray<NSNumber*>*)textSourceKeys:(long long)layerId NS_SWIFT_NAME(textSourceKeys(_:));
/// Auto-orientar: 0 desligado, 1 ao longo do caminho, 2 para a câmera.
- (BOOL)setLayerAutoOrient:(long long)layerId mode:(int32_t)mode NS_SWIFT_NAME(setLayerAutoOrient(_:mode:));
- (int32_t)layerAutoOrient:(long long)layerId NS_SWIFT_NAME(layerAutoOrient(_:));
/// Câmera de dois nós (mira no Ponto de Interesse) e o POI (px do espaço do pai).
- (BOOL)setCameraTwoNode:(long long)layerId on:(BOOL)on NS_SWIFT_NAME(setCameraTwoNode(_:on:));
- (BOOL)setCameraPoi:(long long)layerId x:(float)x y:(float)y z:(float)z undo:(BOOL)undo
    NS_SWIFT_NAME(setCameraPoi(_:x:y:z:undo:));
/// {dois nós (0/1), x, y, z} no cabeçote; nil = não é câmera.
- (NSArray<NSNumber*>* _Nullable)cameraPoi:(long long)layerId NS_SWIFT_NAME(cameraPoi(_:));
- (void)setLayer:(long long)layerId blendMode:(uint32_t)blendMode;
- (void)setLayer:(long long)layerId parent:(long long)parentId;
- (void)setLayer:(long long)layerId startFrame:(int32_t)start endFrame:(int32_t)end offsetFrames:(int32_t)offset setOffset:(BOOL)setOffset;
- (void)setLayer:(long long)layerId adjustment:(BOOL)on;
- (void)setLayer:(long long)layerId guide:(BOOL)on;
- (void)setLayerOrder:(long long)layerId newIndex:(uint32_t)newIndex;
- (void)splitLayer:(long long)layerId atFrame:(int32_t)frame;
/// Divide no quadro que a prévia mostra quando o motor aplica o comando
/// (`kEditAtPlayhead`): com `pause` antes, é onde a reprodução parou.
- (void)splitLayerAtPlayhead:(long long)layerId;
/// `kEditAtPlayhead` para o `amount` de `editClipTime` (ops 0, 1 e 10).
@property(class, nonatomic, readonly) int64_t editAtPlayhead;
- (void)deleteLayers:(NSArray<NSNumber*>*)layerIds;
- (void)duplicateLayers:(NSArray<NSNumber*>*)layerIds;
- (void)rippleDeleteLayers:(NSArray<NSNumber*>*)layerIds;
- (void)setEditMode:(BOOL)on;
@property(nonatomic, readonly) BOOL timelineEditMode;
/// Interface do projeto (0.2.5): 0 = Composição (padrão), 3 = AUREACUT, 2 = Edição.
- (BOOL)setProjectUiMode:(uint32_t)mode NS_SWIFT_NAME(setProjectUiMode(_:));
@property(nonatomic, readonly) uint32_t projectUiMode;
// AUREACUT (modo 3): as regras moram no motor (EngineCut.cpp).
/// "Vincular": o que está por cima acompanha o corte de baixo.
- (void)setCutFollow:(BOOL)on NS_SWIFT_NAME(setCutFollow(_:));
/// Garante a trilha principal e a duração no fim do conteúdo; sem passo de desfazer. YES = algo mudou.
- (BOOL)cutPrepare;
/// Mídias entram na trilha principal, na emenda mais perto de `frame` (negativo = no fim). Um passo de desfazer.
- (BOOL)cutInsertMain:(NSArray<NSNumber*>*)layerIds frame:(int64_t)frame NS_SWIFT_NAME(cutInsertMain(_:frame:));
/// O corte sai da trilha principal para uma faixa por cima, em `frame` (negativo = no mesmo tempo).
- (BOOL)cutToOverlay:(long long)layerId atFrame:(int64_t)frame NS_SWIFT_NAME(cutToOverlay(_:atFrame:));
/// Move na linha do tempo: laneOf 0 = a faixa dela ou a primeira em que couber; -1 = faixa nova; restack para camada recém-criada.
- (BOOL)cutPlace:(long long)layerId start:(int64_t)start length:(int64_t)length laneOf:(long long)lane restack:(BOOL)restack
    NS_SWIFT_NAME(cutPlace(_:start:length:laneOf:restack:));
/// Cópia encostada no fim do original; 0 = recusado.
- (long long)cutDuplicate:(long long)layerId NS_SWIFT_NAME(cutDuplicate(_:));
- (long long)cutBackdrop:(long long)layerId NS_SWIFT_NAME(cutBackdrop(_:));
/// Junta passos de desfazer: -1 só devolve a marca de agora; com a marca (0 inclusive), tudo desde ela vira um passo só.
- (int64_t)mergeUndo:(int64_t)mark NS_SWIFT_NAME(mergeUndo(_:));
/// "Para camada": linha própria acima da trilha principal; atFrame >= 0 leva ao quadro. Um passo de desfazer.
- (BOOL)moveClipToOverlay:(long long)layerId atFrame:(int64_t)frame NS_SWIFT_NAME(moveClipToOverlay(_:atFrame:));
/// "Para trilha principal": entra no fim dela, magnético. Um passo de desfazer.
- (BOOL)moveClipToMainTrack:(long long)layerId NS_SWIFT_NAME(moveClipToMainTrack(_:));
/// Transição num corte: saída de `outgoing` e entrada de `incoming` (0 nenhuma … 5 girar). Um passo de desfazer.
- (BOOL)setCutTransitionFrom:(long long)outgoing to:(long long)incoming type:(uint32_t)type frames:(uint32_t)frames
    NS_SWIFT_NAME(setCutTransition(from:to:type:frames:));
- (uint32_t)cutTransitionInto:(long long)incoming NS_SWIFT_NAME(cutTransition(into:));
/// Aplica um preset do catálogo e devolve a camada de ajuste (0 em caso de falha).
- (long long)setCatalogCutTransitionFrom:(long long)outgoing to:(long long)incoming type:(uint32_t)type
                                  frames:(uint32_t)frames name:(NSString*)name
    NS_SWIFT_NAME(setCatalogCutTransition(from:to:type:frames:name:));
- (long long)cutTransitionLayerInto:(long long)incoming NS_SWIFT_NAME(cutTransitionLayer(into:));
/// [saída, entrada, preset, duração solicitada em quadros].
- (NSArray<NSNumber*>*)cutTransitionLayerInfo:(long long)layer NS_SWIFT_NAME(cutTransitionLayerInfo(_:));
/// LINHA MAGNÉTICA da camada: cortes dela andam como faixa de montagem.
- (BOOL)setLayer:(long long)layerId magneticTrack:(BOOL)on;
- (BOOL)layerMagneticTrack:(long long)layerId;
/// Arrasta o trecho para outro ponto da mesma linha, reordenando a fita.
- (BOOL)reorderClip:(long long)layerId toFrame:(int64_t)targetFrame;
/// Arrasto vertical de UM trecho (só ele anda). mode 0 = fileira própria logo
/// acima da fileira de anchorId (0 = no fundo); 1 = entrar na linha de anchorId
/// se couber no tempo (senão fileira própria ali). Um passo de desfazer.
- (BOOL)moveLayer:(long long)layerId toRowOf:(long long)anchorId mode:(int)mode NS_SWIFT_NAME(moveLayer(_:toRowOf:mode:));

// --- Transform --------------------------------------------------------------
- (void)setTransformForLayer:(long long)layerId
                  position:(simd_float3)position
                     scale:(simd_float3)scale
                  rotation:(simd_float3)rotation
                    anchor:(simd_float3)anchor
                   opacity:(float)opacity;
- (void)setPositionForLayer:(long long)layerId x:(float)x y:(float)y z:(float)z NS_SWIFT_NAME(setPosition(forLayer:x:y:z:));
- (void)setScaleForLayer:(long long)layerId x:(float)x y:(float)y z:(float)z NS_SWIFT_NAME(setScale(forLayer:x:y:z:));
- (void)setRotationForLayer:(long long)layerId x:(float)x y:(float)y z:(float)z NS_SWIFT_NAME(setRotation(forLayer:x:y:z:));
- (void)setAnchorForLayer:(long long)layerId x:(float)x y:(float)y z:(float)z NS_SWIFT_NAME(setAnchor(forLayer:x:y:z:));
- (void)setOpacityForLayer:(long long)layerId value:(float)value NS_SWIFT_NAME(setOpacity(forLayer:value:));
- (void)setSkewForLayer:(long long)layerId x:(float)x y:(float)y NS_SWIFT_NAME(setSkew(forLayer:x:y:));

// --- Keyframes --------------------------------------------------------------
- (void)insertKeyframeForLayer:(long long)layerId property:(uint32_t)property time:(int32_t)time value:(float)value;
- (void)autoKeyframeForLayer:(long long)layerId property:(uint32_t)property time:(int32_t)time value:(float)value;
/// Gesto de transform (0..14) com Auto-Key: o MOTOR decide com as trilhas vivas
/// — animada ganha chave no quadro que a prévia mostra, parada muda o valor
/// (Command.hpp kAutoKey*). `wholeGroup`: grupo XYZ do 3D animado, todo eixo
/// ganha chave. Par do `gestureKeyframe` do CommandBatch.kt.
- (void)gestureKeyframeForLayer:(long long)layerId property:(uint32_t)property value:(float)value wholeGroup:(BOOL)wholeGroup NS_SWIFT_NAME(gestureKeyframe(forLayer:property:value:wholeGroup:));
- (void)deleteKeyframeForLayer:(long long)layerId property:(uint32_t)property time:(int32_t)time NS_SWIFT_NAME(deleteKeyframe(forLayer:property:time:));
- (void)moveKeyframeForLayer:(long long)layerId property:(uint32_t)property from:(int32_t)from to:(int32_t)to;
/// A trilha inteira (TrackRef): as chaves de osso moram em `effectIndex`. Par do `moveKeyframe`/`deleteKeyframe` do CommandBatch.kt.
- (void)moveKeyframeForLayer:(long long)layerId property:(uint32_t)property effectIndex:(uint32_t)effectIndex paramIndex:(uint32_t)paramIndex from:(int32_t)from to:(int32_t)to NS_SWIFT_NAME(moveKeyframe(forLayer:property:effectIndex:paramIndex:from:to:));
- (void)deleteKeyframeForLayer:(long long)layerId property:(uint32_t)property effectIndex:(uint32_t)effectIndex paramIndex:(uint32_t)paramIndex time:(int32_t)time NS_SWIFT_NAME(deleteKeyframe(forLayer:property:effectIndex:paramIndex:time:));
- (void)setKeyframeValueForLayer:(long long)layerId property:(uint32_t)property time:(int32_t)time value:(float)value NS_SWIFT_NAME(setKeyframeValue(forLayer:property:time:value:));
- (void)setKeyframeInterpolationForLayer:(long long)layerId property:(uint32_t)property time:(int32_t)time
                            interpolation:(uint32_t)interpolation
                                      bx1:(float)bx1 by1:(float)by1 bx2:(float)bx2 by2:(float)by2 NS_SWIFT_NAME(setKeyframeInterpolation(forLayer:property:time:interpolation:bx1:by1:bx2:by2:));
/// Parâmetro de efeito animável (o TrackRef completo).
- (void)insertKeyframeForLayer:(long long)layerId effectIndex:(uint32_t)effectIndex
                     paramIndex:(uint32_t)paramIndex time:(int32_t)time value:(float)value;
- (void)setKeyframeValueForLayer:(long long)layerId effectIndex:(uint32_t)effectIndex
                      paramIndex:(uint32_t)paramIndex time:(int32_t)time value:(float)value;

// --- Efeitos ----------------------------------------------------------------
- (void)addEffect:(uint32_t)effectTypeId toLayer:(long long)layerId atIndex:(uint32_t)index;
- (void)removeEffect:(uint32_t)effectId fromLayer:(long long)layerId;
- (void)setEffect:(uint32_t)effectId forLayer:(long long)layerId enabled:(BOOL)enabled;
- (void)setEffect:(uint32_t)effectId forLayer:(long long)layerId paramIndex:(uint32_t)paramIndex value:(float)value;
- (void)setEffectColor:(uint32_t)effectId forLayer:(long long)layerId paramIndex:(uint32_t)paramIndex
                     r:(float)r g:(float)g b:(float)b a:(float)a;
- (void)moveEffect:(uint32_t)effectId inLayer:(long long)layerId toIndex:(uint32_t)newIndex;
- (void)copyEffects:(long long)layerId;
- (void)copyEffect:(unsigned int)effectId fromLayer:(long long)layerId;
- (void)pasteEffects:(NSArray<NSNumber*>*)layerIds;
/// Omega efeitos (P0-1): duplica o efeito no FIM da pilha (um desfazer).
/// Devolve o id novo, ou -1 (camada travada, efeito inexistente, tipo único).
- (int64_t)duplicateEffect:(uint32_t)effectId inLayer:(long long)layerId;
/// Omega efeitos (P0-1): cola as configurações do efeito copiado (mesmo tipo,
/// um só na área de transferência) no efeito `effectId`. Um desfazer.
- (BOOL)pasteEffectSettings:(uint32_t)effectId inLayer:(long long)layerId;
/// Omega efeitos (P0-1): tipo do efeito na área de transferência quando ela
/// guarda exatamente UM; 0 = vazia ou vários (Engine::clipboard_effect_type).
@property (nonatomic, readonly) uint32_t clipboardEffectType;
- (void)copyStyle:(long long)layerId;
- (void)pasteStyle:(NSArray<NSNumber*>*)layerIds;
- (BOOL)copyTransform:(long long)layerId;
- (uint32_t)pasteTransform:(NSArray<NSNumber*>*)layerIds;
- (void)copyKeyframes:(long long)layerId atFrame:(int32_t)frame;
- (uint32_t)keyframeSelection:(long long)layerId references:(NSArray<NSNumber*>*)references action:(uint32_t)action delta:(int32_t)delta;
- (void)pasteKeyframes:(NSArray<NSNumber*>*)layerIds atFrame:(int32_t)frame;
/// Copiar animação: todos os keyframes da camada (Engine::copy_animation).
- (uint32_t)copyAnimation:(long long)layerId;
/// Otimizar keyframes (Engine::optimize_keyframes): property < 0 = todas.
- (uint32_t)optimizeKeyframes:(long long)layerId property:(int32_t)property tolerance:(float)tolerance;
- (void)copyLayers:(NSArray<NSNumber*>*)layerIds;
- (void)pasteLayers:(int64_t)frame;
/// Bits: 1 camadas, 2 estilo, 4 efeitos, 8 keyframes (Engine::clipboard_state).
@property (nonatomic, readonly) uint32_t clipboardState;

// --- Texto / forma / 3D -----------------------------------------------------
- (nullable NSDictionary<NSString*, id>*)textForLayer:(long long)layerId NS_SWIFT_NAME(text(forLayer:));
- (BOOL)setTextFontForLayer:(long long)layerId family:(NSString*)family weight:(uint32_t)weight italic:(BOOL)italic path:(NSString*)path NS_SWIFT_NAME(setTextFont(forLayer:family:weight:italic:path:));
- (NSArray<NSDictionary<NSString*, id>*>*)availableFonts;
- (nullable NSDictionary<NSString*, id>*)importFontAtPath:(NSString*)path;
- (int)importColorLut:(long long)layer effect:(uint32_t)effect path:(NSString*)path;
- (NSString*)colorLutName:(long long)layer effect:(uint32_t)effect;
- (nullable NSDictionary<NSString*, id>*)text3DForLayer:(long long)layerId NS_SWIFT_NAME(text3D(forLayer:));
- (BOOL)setText3DForLayer:(long long)layerId property:(NSString*)property stringValue:(nullable NSString*)stringValue numberValue:(float)numberValue NS_SWIFT_NAME(setText3D(forLayer:property:stringValue:numberValue:));
/// Errc da última edição de texto 3D (0 = aplicada): o motivo de um setText3D NO (0.3.6).
- (int32_t)lastText3DStatus;
- (void)setText:(long long)layerId content:(NSString*)content;
- (void)setText:(long long)layerId size:(float)size;
- (void)setText:(long long)layerId colorR:(float)r g:(float)g b:(float)b a:(float)a;
- (void)setText:(long long)layerId strokeR:(float)r g:(float)g b:(float)b a:(float)a;
- (void)setText:(long long)layerId alignment:(uint32_t)alignment;
- (void)setText:(long long)layerId strokeWidth:(float)width;
- (NSInteger)addTextAnimator:(long long)layerId props:(uint32_t)props;
- (void)removeTextAnimator:(long long)layerId index:(uint32_t)index;
- (NSInteger)duplicateTextAnimator:(long long)layerId index:(uint32_t)index;
- (BOOL)moveTextAnimator:(long long)layerId from:(uint32_t)from to:(uint32_t)to;
- (void)setTextAnimParam:(long long)layerId index:(uint32_t)index param:(uint32_t)param value:(float)value;
- (void)toggleTextAnimKey:(long long)layerId index:(uint32_t)index param:(uint32_t)param;
/// 0.5.0, animador universal: campos que não animam (Engine::query_text_animator_fields).
- (NSArray<NSNumber*>*)textAnimatorFields:(long long)layerId index:(uint32_t)index NS_SWIFT_NAME(textAnimatorFields(_:index:));
- (BOOL)setTextAnimatorField:(long long)layerId index:(uint32_t)index field:(uint32_t)field value:(float)value NS_SWIFT_NAME(setTextAnimatorField(_:index:field:value:));
/// Valor no cabeçote e estado (1 animado, 2 keyframe aqui, 4 expressão): 2 números por chave.
- (NSArray<NSNumber*>*)textAnimValues:(long long)layerId index:(uint32_t)index keys:(NSArray<NSNumber*>*)keys NS_SWIFT_NAME(textAnimValues(_:index:keys:));
- (NSInteger)addTextSelector:(long long)layerId index:(uint32_t)index type:(uint32_t)type NS_SWIFT_NAME(addTextSelector(_:index:type:));
- (BOOL)removeTextSelector:(long long)layerId index:(uint32_t)index selector:(uint32_t)selector NS_SWIFT_NAME(removeTextSelector(_:index:selector:));
/// 1.1.5, animações prontas do texto: catálogo com 37 números por animação (categoria, base,
/// aleatório, saída, 0 e 8 × nome/mínimo/máximo/padrão). `replace` < 0 acrescenta; senão troca no mesmo desfazer.
+ (NSArray<NSNumber*>*)textMotionCatalog;
/// 6 letras × 12 números da miniatura em `progress` (0..1).
+ (NSArray<NSNumber*>*)textMotionSample:(uint32_t)motion progress:(float)progress NS_SWIFT_NAME(textMotionSample(_:progress:));
- (NSInteger)applyTextMotion:(long long)layerId motion:(uint32_t)motion replace:(NSInteger)replace NS_SWIFT_NAME(applyTextMotion(_:motion:replace:));
- (BOOL)resetTextMotion:(long long)layerId index:(uint32_t)index NS_SWIFT_NAME(resetTextMotion(_:index:));
- (NSInteger)copyTextMotions:(long long)layerId index:(NSInteger)index NS_SWIFT_NAME(storeTextMotions(_:index:));
- (NSInteger)pasteTextMotions:(long long)layerId NS_SWIFT_NAME(pasteTextMotions(_:));
- (BOOL)hasTextMotionClipboard;
- (BOOL)applyTextPreset:(long long)layerId preset:(uint32_t)preset;
/// 0.5.0: preset no modelo do Motion (efeitos de texto com keyframes; 0..9).
- (BOOL)applyMotionTextPreset:(long long)layerId preset:(uint32_t)preset;
/// 0.4.4 Explodir texto: 0 letras, 1 palavras, 2 linhas. Quantas camadas criou (-1 = não deu).
- (int32_t)explodeText:(long long)layerId mode:(uint32_t)mode keepOriginal:(BOOL)keepOriginal;
// --- Animadores de camada (48 floats cada — Engine::kLayerAnimFloats) --------
- (NSArray<NSNumber*>*)layerAnimators:(long long)layerId;
- (NSInteger)addLayerAnimator:(long long)layerId;
- (void)removeLayerAnimator:(long long)layerId index:(uint32_t)index;
- (BOOL)setLayerAnimator:(long long)layerId index:(uint32_t)index values:(NSArray<NSNumber*>*)values;
- (void)setLayerAnimParam:(long long)layerId index:(uint32_t)index param:(uint32_t)param value:(float)value;
- (void)toggleLayerAnimKey:(long long)layerId index:(uint32_t)index param:(uint32_t)param;
- (uint32_t)copyLayerAnimators:(long long)layerId;
- (uint32_t)pasteLayerAnimators:(NSArray<NSNumber*>*)layerIds;
- (uint32_t)layerAnimatorClipboard;
/// Comprimento do rastro do desfoque desta camada (× o obturador do projeto).
- (void)setLayerMotionBlurLength:(float)factor forLayer:(long long)layerId;
- (float)layerMotionBlurLength:(long long)layerId;
/// Ajuste: 0 = todas abaixo, 1 = só a logo abaixo, 2 = só as escolhidas.
- (void)setAdjustmentScope:(uint32_t)scope forLayer:(long long)layerId;
- (uint32_t)adjustmentScope:(long long)layerId;
/// Escopo 2: põe/tira a camada `targetId` da lista do ajuste (a lista marcada do app antigo).
- (void)setAdjustmentTarget:(long long)targetId on:(BOOL)on forLayer:(long long)layerId NS_SWIFT_NAME(setAdjustmentTarget(_:on:forLayer:));
- (NSArray<NSNumber*>*)adjustmentTargets:(long long)layerId NS_SWIFT_NAME(adjustmentTargets(_:));
/// Presets do tipo de efeito, achatados: [id estável, nome do motor, id, nome, …].
- (NSArray<NSString*>*)effectPresets:(uint32_t)typeId NS_SWIFT_NAME(effectPresets(_:));
/// Aplica o preset (todos os valores, um passo de desfazer).
- (BOOL)applyEffectPreset:(uint32_t)preset effect:(uint32_t)effectId forLayer:(long long)layerId NS_SWIFT_NAME(applyEffectPreset(_:effect:forLayer:));
/// Correção de cor do modo de edição (0.3.0, EngineColor.cpp). Papel 1 = Filtro, 2 = Ajustar.
/// Devolve o id do efeito; -1 = falhou.
- (int32_t)ensureColorGradeForLayer:(long long)layerId role:(uint32_t)role NS_SWIFT_NAME(ensureColorGrade(forLayer:role:));
- (BOOL)applyColorLook:(int32_t)look effect:(uint32_t)effectId forLayer:(long long)layerId NS_SWIFT_NAME(applyColorLook(_:effect:forLayer:));
- (BOOL)resetColorGradeEffect:(uint32_t)effectId forLayer:(long long)layerId NS_SWIFT_NAME(resetColorGrade(effect:forLayer:));
/// Miniaturas dos looks sobre o quadro do cabeçote (a 0 é o quadro sem look), como
/// as prévias de efeito: bytes RGBA8 sRGB em sequência em @"data", com @"width",
/// @"height" e @"count". nil = ocupado.
- (nullable NSDictionary<NSString *, id> *)colorLookThumbnails:(uint32_t)maxDim NS_SWIFT_NAME(colorLookThumbnails(_:));
/// Scopes: @"width", @"height", @"columns", @"histogram" (1024 NSNumber), @"waveform",
/// @"parade", @"vectorscope" (NSData de uint16). nil = sem quadro.
- (nullable NSDictionary<NSString *, id> *)colorScopes:(uint32_t)maxDim NS_SWIFT_NAME(colorScopes(_:));
/// Roto Brush do Rotobrush IA: pontos em px da composição (x,y intercalados).
- (BOOL)rotoAddStroke:(NSArray<NSNumber *> *)xy background:(BOOL)background radius:(float)radius refine:(BOOL)refine effect:(uint32_t)effectId forLayer:(long long)layerId NS_SWIFT_NAME(rotoAddStroke(_:background:radius:refine:effect:forLayer:));
/// Um toque: a seleção por clique (px da composição).
- (BOOL)rotoAddClickAtX:(float)x y:(float)y background:(BOOL)background effect:(uint32_t)effectId forLayer:(long long)layerId NS_SWIFT_NAME(rotoAddClick(x:y:background:effect:forLayer:));
- (BOOL)rotoUndoStrokeForEffect:(uint32_t)effectId layer:(long long)layerId NS_SWIFT_NAME(rotoUndoStroke(effect:layer:));
- (BOOL)rotoPropagateEffect:(uint32_t)effectId layer:(long long)layerId freeze:(BOOL)freeze NS_SWIFT_NAME(rotoPropagate(effect:layer:freeze:));
- (void)rotoCancel NS_SWIFT_NAME(rotoCancel());
- (BOOL)rotoSetView:(uint32_t)mode effect:(uint32_t)effectId layer:(long long)layerId NS_SWIFT_NAME(rotoSetView(_:effect:layer:));
/// [feitos, total, rodando, falhou, traços no quadro, traços no total]
- (NSArray<NSNumber *> *)rotoStatusForEffect:(uint32_t)effectId layer:(long long)layerId NS_SWIFT_NAME(rotoStatus(effect:layer:));
/// AureaEnchance Image 1.0 (EngineImageEnhance.cpp): a foto da camada restaurada e
/// ampliada em segundo plano, uma por vez. 0 = começou; senão o código de erro.
@property (class, nonatomic, readonly) BOOL imageEnhanceAvailable;
- (int32_t)imageEnhanceStartForLayer:(long long)layerId scale:(uint32_t)scale NS_SWIFT_NAME(imageEnhanceStart(layer:scale:));
- (void)imageEnhanceCancel NS_SWIFT_NAME(imageEnhanceCancel());
/// [estado, erro, progresso em milésimos, camada, escala, largura e altura de entrada,
///  largura e altura de saída, GPU, milissegundos]
- (NSArray<NSNumber *> *)imageEnhanceStatus NS_SWIFT_NAME(imageEnhanceStatus());
/// "width", "height" e "rgba" (RGBA8 reto) do original ou do resultado; vazio = não há. Lento: fora da main.
- (NSDictionary<NSString *, id> *)imageEnhancePreview:(BOOL)enhanced maxSide:(uint32_t)maxSide NS_SWIFT_NAME(imageEnhancePreview(_:maxSide:));
/// Grava e troca a imagem da camada (um Desfazer). Lento: fora da main.
- (int32_t)imageEnhanceApply:(float)amount NS_SWIFT_NAME(imageEnhanceApply(_:));
- (void)imageEnhanceDiscard NS_SWIFT_NAME(imageEnhanceDiscard());
/// Remover fundo (0.4.5, EngineBgRemove.cpp): o efeito na camada de vídeo/imagem
/// (existente ou novo, com desfazer) e, no vídeo, a análise do clipe. −1 = falhou.
- (int32_t)bgRemoveApplyForLayer:(long long)layerId NS_SWIFT_NAME(bgRemoveApply(layer:));
- (BOOL)bgRemoveAnalyzeEffect:(uint32_t)effectId layer:(long long)layerId NS_SWIFT_NAME(bgRemoveAnalyze(effect:layer:));
- (void)bgRemoveCancel NS_SWIFT_NAME(bgRemoveCancel());
/// [analisados, total, analisando, falhou (motivo), quadro atual pronto, quadros do clipe
///  prontos, quadros do clipe, modelo efetivo, válido]. válido = 0: o render estava ocupado.
- (NSArray<NSNumber *> *)bgRemoveStatusForEffect:(uint32_t)effectId layer:(long long)layerId NS_SWIFT_NAME(bgRemoveStatus(effect:layer:));
/// Há segmentador nativo de pessoa (Vision) registrado no motor.
@property (nonatomic, readonly) BOOL bgRemoveNativeAvailable;
/// Headbop (0.5.2, EngineHeadbop.cpp): pontos de corpo/rosto da plataforma
/// (formato do Motion Capture: [tempo s, pessoa, 33 × (x, y, z, confiança)]),
/// análise (bloqueia: chamar fora da main), tap tempo e "Converter em keyframes".
- (BOOL)headbopBeginEffect:(uint32_t)effectId layer:(long long)layerId NS_SWIFT_NAME(headbopBegin(effect:layer:));
- (BOOL)headbopPushFrames:(NSData *)data frames:(int32_t)frames aspect:(float)aspect NS_SWIFT_NAME(headbopPushFrames(_:frames:aspect:));
- (BOOL)headbopAnalyze NS_SWIFT_NAME(headbopAnalyze());
- (void)headbopCancel NS_SWIFT_NAME(headbopCancel());
/// [estado, progresso ×1000, pessoas, BPM ×100, quadros, rig, BPM em uso ×100, fonte da pose, válido].
- (NSArray<NSNumber *> *)headbopStatusForEffect:(uint32_t)effectId layer:(long long)layerId NS_SWIFT_NAME(headbopStatus(effect:layer:));
- (BOOL)headbopSetTaps:(NSArray<NSNumber *> *)times effect:(uint32_t)effectId layer:(long long)layerId NS_SWIFT_NAME(headbopSetTaps(_:effect:layer:));
- (int32_t)headbopBakeEffect:(uint32_t)effectId layer:(long long)layerId NS_SWIFT_NAME(headbopBake(effect:layer:));
/// Grupo: câmera de fora alcança as camadas de dentro (−1 = não é grupo).
- (BOOL)setGroupCameraPassThrough:(BOOL)on forLayer:(long long)layerId;
- (int32_t)groupCameraPassThrough:(long long)layerId;
/// "Aceita luzes": a camada 2D no espaço 3D recebe as luzes da composição.
- (BOOL)setLayerAcceptsLights:(BOOL)on forLayer:(long long)layerId;
/// Opt into the scene camera without changing the layer's transform.
- (void)setContentBoundedPlayback:(BOOL)on;
- (long long)navigationEnd;
- (BOOL)setLayer3D:(BOOL)on forLayer:(long long)layerId;
- (BOOL)enableLayer3D:(long long)layerId;
/// −1 = camada sem a opção (câmera, luz, modelo 3D, áudio, nulo); 0/1.
- (int32_t)layerAcceptsLights:(long long)layerId;
/// "" = deu certo; senão o motivo da recusa.
- (NSString*)addLayers:(NSArray<NSNumber*>*)layerIds toGroup:(long long)groupId;
- (NSString*)removeLayerFromGroup:(long long)layerId NS_SWIFT_NAME(removeLayerFromGroup(_:));
- (void)setShape:(long long)layerId param:(uint32_t)param value:(float)value;
- (void)setShape:(long long)layerId fillR:(float)r g:(float)g b:(float)b a:(float)a;
- (void)setShape:(long long)layerId strokeR:(float)r g:(float)g b:(float)b a:(float)a;
/// Começa a análise da câmera 3D. NO = não começou (outra análise rodando,
/// camada que não é vídeo ou com menos de 10 quadros) — par do Android.
- (BOOL)setCameraTrack:(uint32_t)mode forLayer:(long long)layerId;
/// Efeito de parte 3D já apontando para a parte `part` (0 = a 1ª). −1 = não entrou.
- (int)addPartEffect:(uint32_t)type part:(uint32_t)part forLayer:(long long)layerId;
/// Imagem do "Trocar textura 3D" (arquivo já copiado para o app).
- (BOOL)setEffectImage:(NSString *)path effect:(uint32_t)effect forLayer:(long long)layerId;
- (NSString *)effectImageName:(uint32_t)effect forLayer:(long long)layerId;
/// Nome de cada parte da camada 3D (vazio = sem nome no arquivo).
- (NSArray<NSString *> *)modelPartNames:(long long)layerId;
- (NSArray<NSString *> *)modelPartNames:(long long)layerId includeJoints:(BOOL)includeJoints;
- (void)setModelTransformInScene:(uint64_t)scene modelIndex:(uint32_t)modelIndex
                          x:(float)x y:(float)y z:(float)z
                         sx:(float)sx sy:(float)sy sz:(float)sz
                         rx:(float)rx ry:(float)ry rz:(float)rz;
- (void)setMaterialInScene:(uint64_t)scene modelIndex:(uint32_t)modelIndex
             materialIndex:(uint32_t)materialIndex param:(uint32_t)param value:(float)value;
/// Ambiente do PROJETO (HDRI + intensidade + giro, em graus).
- (NSArray<NSNumber*>*)sceneSettings;
- (BOOL)setSceneSetting:(uint32_t)parameter value:(float)value;
- (NSArray<NSNumber*>*)sceneVfxSettings;
- (BOOL)setSceneVfxSetting:(uint32_t)parameter value:(float)value;
- (BOOL)setEnvironmentBackground:(BOOL)visible;
- (BOOL)setEnvironmentBackgroundRangeStart:(long long)start end:(long long)end;
- (BOOL)setEnvironmentIntensity:(float)intensity rotation:(float)rotation;
/// {tem HDRI, intensidade, giro}.
- (NSArray<NSNumber*>*)environment;
/// Ambiente POR OBJETO (v22): `source` 0 = o do projeto, 1 = o dele;
/// `hdri` 0 volta ao estudio neutro daquele objeto.
- (BOOL)setObjectEnvironmentForLayer:(long long)layerId source:(uint32_t)source hdri:(long long)hdri
                           intensity:(float)intensity rotation:(float)rotation exposure:(float)exposure NS_SWIFT_NAME(setObjectEnvironment(forLayer:source:hdri:intensity:rotation:exposure:));
/// {fonte, asset, intensidade, giro, exposicao}.
- (NSArray<NSNumber*>*)objectEnvironmentForLayer:(long long)layerId;
- (NSArray<NSNumber*>*)materialsForLayer:(long long)layerId NS_SWIFT_NAME(materials(forLayer:));
- (BOOL)setMaterialForLayer:(long long)layerId index:(uint32_t)index param:(uint32_t)param value:(float)value NS_SWIFT_NAME(setMaterial(forLayer:index:param:value:));

// --- Composição -------------------------------------------------------------
- (void)setComposition:(uint64_t)composition width:(uint32_t)width height:(uint32_t)height;
- (void)setComposition:(uint64_t)composition fps:(double)fps;
- (void)setComposition:(uint64_t)composition duration:(int64_t)frames;
- (void)setComposition:(uint64_t)composition backgroundR:(float)r g:(float)g b:(float)b a:(float)a;

// --- Áudio da camada --------------------------------------------------------
- (void)setLayer:(long long)layerId audioGain:(float)gain;
- (void)setLayer:(long long)layerId audioVolume:(float)volume;
- (void)setLayer:(long long)layerId audioPan:(float)pan;
- (void)setLayer:(long long)layerId audioMuted:(BOOL)muted;
- (void)setLayer:(long long)layerId audioSolo:(BOOL)solo;
- (void)setLayer:(long long)layerId fadeIn:(int32_t)frames;
- (void)setLayer:(long long)layerId fadeOut:(int32_t)frames;
- (void)setLayer:(long long)layerId speed:(float)speed;
- (void)setLayer:(long long)layerId reversed:(BOOL)reversed;

// --- Pré-composição ---------------------------------------------------------
/// Agrupar: as camadas viram uma composição nova e no lugar delas fica UMA
/// camada que a mostra. Devolve a camada nova, ou −Errc.
- (long long)precomposeLayers:(NSArray<NSNumber*>*)layerIds name:(nullable NSString*)name;
/// Desagrupar. Devolve "" quando deu certo, ou o motivo da recusa (a frase que
/// a UI mostra — o motor recusa o que MUDARIA o resultado, nunca o que é
/// trabalhoso).
- (NSString*)ungroupPrecomp:(long long)layerId;
/// Vários grupos num passo de desfazer. "" = todos desfeitos; senão o motivo
/// da 1ª recusa (os outros grupos foram desfeitos mesmo assim).
- (NSString*)ungroupPrecomps:(NSArray<NSNumber*>*)layerIds NS_SWIFT_NAME(ungroupPrecomps(_:));
/// 1.1.5 ("Desfazer pré-composição"): o mesmo, e com `effectsToAdjustment` os
/// efeitos do grupo vão para uma camada de ajuste (a pessoa confirmou; a
/// recusa sem ele é `ungroupEffectsReason`).
- (NSString*)ungroupPrecomps:(NSArray<NSNumber*>*)layerIds effectsToAdjustment:(BOOL)effectsToAdjustment
    NS_SWIFT_NAME(ungroupPrecomps(_:effectsToAdjustment:));
/// O motivo de recusa que `effectsToAdjustment` resolve (Engine::kUngroupEffectsReason).
@property (class, nonatomic, readonly) NSString* ungroupEffectsReason;

// --- Importação -------------------------------------------------------------
/// Caminho de arquivo no sandbox (o Swift copia o que vem do seletor para lá).
/// Devolve o id da camada, ou −Errc (ver `-lastImportError`).
- (long long)importVideo:(NSString*)path name:(NSString*)name;
/// 1.0.2: vídeo cujo arquivo é um TRECHO do original (`+importTrimmedMedia:`):
/// `windowStartUs` = onde ele começa na régua do original; o projeto continua
/// nessa régua. 0 e origem vazia = `-importVideo:name:`.
- (long long)importVideo:(NSString*)path name:(NSString*)name windowStartUs:(int64_t)windowStartUs
               originRef:(NSString*)originRef NS_SWIFT_NAME(importVideo(_:name:windowStartUs:originRef:));
/// 1.0.2 "importar só o trecho cortado" (motor: media/MediaCut.hpp): remuxa
/// [inUs, outUs] (com folga) de `source` para `directory`, reaproveitando um
/// trecho do mesmo `originRef` que já cubra o corte. Bloqueia (segundos): fora
/// da main. Devolve @{path, windowStartUs, windowEndUs, bytes, sourceBytes,
/// reused} ou nil (o app copia o arquivo inteiro, como antes).
+ (nullable NSDictionary<NSString*, id>*)importTrimmedMedia:(NSString*)source directory:(NSString*)directory
                                                  originRef:(NSString*)originRef fileExtension:(NSString*)fileExtension
                                                       inUs:(int64_t)inUs outUs:(int64_t)outUs
    NS_SWIFT_NAME(importTrimmedMedia(_:directory:originRef:fileExtension:inUs:outUs:));
- (long long)importAudio:(NSString*)path name:(NSString*)name;
/// Sequência de imagens (PNG/JPG/TGA/BMP/EXR numerados, ou um .zip deles).
/// `paths`: caminhos no sandbox — os quadros, um quadro só (o motor acha os
/// irmãos), a pasta ou o .zip (extraído em Documents/Media/sequences/<hash>/).
/// Devolve @{ok, pattern, directory, prefix, suffix, format, firstFile, padding,
/// first, last, frameCount, presentCount, missingCount, missing (NSArray),
/// width, height, channels, bitDepth, hasAlpha, linear, suggestedFps,
/// suggestedAlphaMode, suggestedColorMode, candidates, fromArchive, totalBytes}
/// ou @{ok: NO, error: Errc, detail}. Bloqueia: fora da thread principal.
- (NSDictionary<NSString*, id>*)probeImageSequence:(NSArray<NSString*>*)paths NS_SWIFT_NAME(probeImageSequence(_:));
/// Importa como clipe de vídeo. `fps` 0 = o sugerido; `alphaMode` 0 auto,
/// 1 reto, 2 pré-multiplicado, 3 ignorar; `colorMode` 0 auto, 1 sRGB, 2 linear.
/// Id da camada, ou −Errc (motivo em `-lastImportError`).
- (long long)importImageSequence:(NSArray<NSString*>*)paths fps:(double)fps alphaMode:(int)alphaMode
                       colorMode:(int)colorMode NS_SWIFT_NAME(importImageSequence(_:fps:alphaMode:colorMode:));
- (long long)extractAudioFromLayer:(long long)layerId;
/// RGBA8 sRGB de alfa reto, já decodificado pelo Swift (ImageIO num helper não
/// é necessário: use `-importImageFile:` para o caminho sem cópia de ida).
- (long long)importImageFile:(NSString*)path name:(NSString*)name;
/// 1.1.6 (AureaMCP): PNG com muita borda transparente entra recortado, no mesmo lugar da tela.
- (void)setImportTrimTransparent:(BOOL)on;
- (int)importsTrimmed;
- (long long)importModel:(NSString*)path name:(NSString*)name;
/// "Otimizar modelo": `quality` = 0 Original, 1 Equilibrado, 2 Leve (scene3d::ModelQuality).
/// A memória do aparelho (physicalMemory, os_proc_available_memory) é medida
/// aqui na hora. Erro −9 (BudgetExceeded) = pesado demais: recusado, nunca morto.
- (long long)importModel:(NSString*)path name:(NSString*)name quality:(int)quality;
/// Antes do import: custo do arquivo e o que cabe neste aparelho. Mesmo layout
/// do Android (aurea_jni.cpp, nativeInspectModel): 0 válido · 1 exato ·
/// 2 pesado · 3 pesado demais · 4 recomendada · 5 triângulos · 6 vértices ·
/// 7 texturas · 8 maior lado · 9 orçamento · 10..12 cabe · 13..15 pico ·
/// 16..18 triângulos que ficam · 19..21 teto de textura (por qualidade).
- (NSArray<NSNumber*>*)inspectModel:(NSString*)path;
/// Shared ZIP extraction; destination must not exist. Relative paths and CRCs are preserved.
+ (nullable NSArray<NSString*>*)extractModelArchive:(NSString*)archive to:(NSString*)directory;
/// 1.2.0 (F7): material PBR em ZIP. Devolve [código (0 = ok), quantos materiais] e, por
/// material: nome, normal DirectX ("1"/"0"), os 9 mapas na ordem do PbrMap (albedo, normal,
/// roughness, metallic, ao, height, emissive, opacity, orm; "" = não veio), quantas
/// imagens sem reconhecer e os caminhos delas.
+ (NSArray<NSString*>*)importPbrArchive:(NSString*)archive to:(NSString*)directory;
/// Etapa (ImportPhase) × 1000 + fração × 1000 do import em curso.
- (int)importModelProgress;
- (void)cancelModelImport;
/// O último import: [triângulos do arquivo, que ficaram, texturas reduzidas, puladas, qualidade].
- (NSArray<NSNumber*>*)lastModelImport;
/// Texturas (e o .mtl do OBJ) que o modelo 3D da layer referencia e não achou: só o nome do arquivo.
- (NSArray<NSString*>*)modelMissingTextures:(long long)layerId;
/// Pasta absoluta do arquivo do modelo (com a barra no fim); vazio = não é modelo importado.
- (NSString*)modelFolder:(long long)layerId;
/// Relê o modelo com as texturas copiadas para a pasta dele. ≥ 0 = quantas ainda faltam; < 0 = −código
/// (motivo em lastImportError). Bloqueia: chamar fora da thread principal.
- (int)reloadModelTextures:(long long)layerId;
- (long long)importHdri:(NSString*)path;
- (long long)importHdri:(NSString*)path showAsBackground:(BOOL)visible;
- (long long)importObjectHDRI:(NSString*)path layer:(long long)layer;
- (void)clearHdri;
- (long long)addShape:(uint32_t)preset;
- (long long)addText:(nullable NSString*)content;
- (NSString*)playbackReport;
/// Position actually presented by the audio output, in timeline nanoseconds.
- (int64_t)audioPositionNs;
- (BOOL)setRawPlayback:(BOOL)enabled;
- (void)setSceneEditor:(BOOL)enabled yaw:(float)yaw pitch:(float)pitch distance:(float)distance;
/// Mãozinha da Cena 3D: dx e dy em pixels da composição.
- (void)panSceneViewDx:(float)dx dy:(float)dy NS_SWIFT_NAME(panSceneView(dx:dy:));
- (void)resetScenePan;
/// O cabeçote em quadros fracionários, para agora (a timeline anda a cada vsync). Sem lock.
- (double)playheadPrecise;
/// Nomes das camadas novas, na ordem de aurea/DefaultNames.hpp.
- (void)setDefaultNames:(NSArray<NSString*>*)names;
/// 0.4.6: vista do palco do AE (0 câmera ativa, 1 padrão, 2..7 frente/trás/esquerda/direita/topo/base,
/// 8..10 vista personalizada 1..3). Só a prévia; a exportação usa a câmera ativa.
- (BOOL)setViewMode:(int)mode;
/// 0.4.6: assistente de IA — ferramentas (JSON "tools" da OpenAI), instruções de sistema e execução de uma ferramenta.
- (NSString*)assistantTools;
- (NSString*)assistantSystemPrompt:(NSString*)language version:(NSString*)version;
/// Bloqueia (um script pode demorar): chame fora da main thread. Devolve o JSON da resposta.
- (NSString*)assistantCall:(NSString*)name args:(NSString*)args;
/// Órbita/zoom da vista atual (personalizada: tudo; frente..base: só o zoom).
- (BOOL)setViewOrbitYaw:(float)yaw pitch:(float)pitch distance:(float)distance;
/// [modo, yaw, pitch, distância, ortográfica 0/1].
- (NSArray<NSNumber*>*)queryView;
- (NSArray<NSNumber*>*)sceneGuides;
/// Cena 3D: camada 3D sob o ponto (px da composição) pelo corpo real; 0 = nada.
- (long long)scenePickX:(float)x y:(float)y radius:(float)radius NS_SWIFT_NAME(scenePick(x:y:radius:));
- (void)layoutTransform:(long long)layer property:(uint32_t)property value:(float)value;
- (long long)addLight:(uint32_t)kind;
- (NSArray<NSNumber*>*)lightInfo:(long long)layer;
- (void)setLightParam:(long long)layer param:(uint32_t)param value:(float)value;
/// Lente da câmera 3D (9 valores, ver Engine::query_camera_lens): mm, FOV°,
/// DOF, foco (px), f/, desfoque ×, px/m, máscara de trilhas com keyframe,
/// ativa. Vazio se a camada não é câmera.
- (NSArray<NSNumber*>*)cameraLens:(long long)layer NS_SWIFT_NAME(cameraLens(_:));
/// Pick Focus: distância no eixo ótico até o 3D sob o ponto (px da
/// composição); < 0 = nada 3D ali. Só mede; grave com setCameraParam.
- (float)pickFocusDistance:(long long)layer x:(float)x y:(float)y NS_SWIFT_NAME(pickFocusDistance(_:x:y:));
/// LayerSetCameraParam: 0 mm, 1 DOF (0/1), 2 distância de foco, 3 f/, 4 desfoque ×.
- (void)setCameraParam:(long long)layer param:(uint32_t)param value:(float)value NS_SWIFT_NAME(setCameraParam(_:param:value:));
- (long long)addCamera;
/// Aponta a câmera para uma camada 3D da composição. Alvo 0 retira o vínculo.
- (BOOL)setCameraTarget:(long long)cameraLayer target:(long long)targetLayer NS_SWIFT_NAME(setCameraTarget(_:target:));
/// Id do alvo atual. 0 se a câmera não tiver um alvo válido.
- (long long)cameraTarget:(long long)cameraLayer NS_SWIFT_NAME(cameraTarget(_:));
- (long long)addNull:(BOOL)threeD;
/// "Vincular a novo nulo": cria um nulo no centro (mundo) das camadas e faz
/// dele o pai de todas — nada sai do lugar na tela; nulo 3D se alguma camada
/// é 3D; um passo de desfazer. Devolve o id do nulo, ou −Errc.
- (long long)parentToNewNull:(NSArray<NSNumber*>*)layerIds;
/// "Vincular selecionadas" (bug #9c): todas ao MESMO pai já existente (0 =
/// soltar), com a compensação de cada filho; bloqueadas ficam de fora. Um
/// passo de desfazer. Devolve quantas mudaram (≥ 1), ou −Errc.
- (int)parentLayers:(NSArray<NSNumber*>*)layerIds toParent:(long long)parent NS_SWIFT_NAME(parentLayers(_:to:));
/// "Escalonar": cascata de `stepFrames` na ordem de `layerIds` (a primeira
/// fica); `keysOnly` = só a animação anda. Um passo de desfazer. Devolve
/// quantas camadas andaram, ou −Errc.
- (int)staggerLayers:(NSArray<NSNumber*>*)layerIds stepFrames:(int)stepFrames keysOnly:(BOOL)keysOnly;
/// Shared timing arrangement (0 starts, 1 sequence, 2 ends, 3/4 distribution, 5/6 playhead).
- (int)arrangeLayerTimes:(NSArray<NSNumber*>*)layerIds mode:(uint32_t)mode playhead:(int64_t)playhead;
- (long long)addText3D:(NSString*)content depth:(float)depth alignment:(uint32_t)alignment
                     r:(float)r g:(float)g b:(float)b;
- (long long)addText3D:(NSString*)content depth:(float)depth alignment:(uint32_t)alignment
                     r:(float)r g:(float)g b:(float)b helical:(BOOL)helical
    NS_SWIFT_NAME(addText3D(_:depth:alignment:r:g:b:helical:));
- (long long)addParticles:(uint32_t)preset;
/// 0.4.1: Elementos › Aurora (Engine::add_aurora).
- (long long)addAurora;
/// 0.4.1: + › 3D › Reflective Floor (Engine::add_reflective_floor).
/// PNG para 3D. Decodifica e traça: chame fora da thread principal. Negativo = -Errc.
- (long long)addImage3D:(NSString*)path name:(NSString*)name NS_SWIFT_NAME(addImage3D(_:name:));
/// A receita em números (scene3d::image3d_to_fields); nil = não é Imagem 3D.
- (nullable NSArray<NSNumber*>*)image3DForLayer:(long long)layerId NS_SWIFT_NAME(image3D(forLayer:));
- (BOOL)setImage3D:(long long)layerId values:(NSArray<NSNumber*>*)values NS_SWIFT_NAME(setImage3D(_:values:));
- (BOOL)applyImage3DPreset:(long long)layerId preset:(uint32_t)preset NS_SWIFT_NAME(applyImage3DPreset(_:preset:));

// --- 1.1.5 Terreno 3D (scene3d/Terrain.hpp) ------------------------------------
/// Nova camada de terreno com o preset (0 montanhas, 1 colinas, 2 dunas, 3 cânion,
/// 4 ilhas, 5 planícies). Gera e assa: chame fora da main thread. <0 = -Errc.
- (long long)addTerrain:(uint32_t)preset name:(NSString*)name NS_SWIFT_NAME(addTerrain(_:name:));
/// A receita em números (scene3d::terrain_to_fields, kTerrainFields); nil = não é terreno.
- (nullable NSArray<NSNumber*>*)terrainForLayer:(long long)layerId NS_SWIFT_NAME(terrain(forLayer:));
/// Aplica a receita (gera de novo). `continuing` = parte do gesto em curso (um desfazer só). Errc (0 = ok).
- (int32_t)setTerrain:(long long)layerId values:(NSArray<NSNumber*>*)values continuing:(BOOL)continuing NS_SWIFT_NAME(setTerrain(_:values:continuing:));
- (int32_t)applyTerrainPreset:(long long)layerId preset:(uint32_t)preset NS_SWIFT_NAME(applyTerrainPreset(_:preset:));
/// Pincel: `points` = u,v,u,v… (0..1). op: 0 subir, 1 descer, 2 suavizar, 3 achatar,
/// 4 pintar máscara, 5 apagar máscara. phase: 0 começo, 1 arrasto, 2 fim.
- (int32_t)terrainSculpt:(long long)layerId op:(uint32_t)op points:(NSArray<NSNumber*>*)points radius:(float)radius strength:(float)strength phase:(uint32_t)phase NS_SWIFT_NAME(terrainSculpt(_:op:points:radius:strength:phase:));
/// 1.2.0 (F6): pincel de pintura de material na camada `slot` (0..3); `softness` 0 dura..1 suave;
/// `erase` apaga. phase: 0 começo, 1 arrasto, 2 fim (uma pincelada = um desfazer).
- (int32_t)terrainPaint:(long long)layerId slot:(uint32_t)slot erase:(BOOL)erase points:(NSArray<NSNumber*>*)points radius:(float)radius strength:(float)strength softness:(float)softness phase:(uint32_t)phase NS_SWIFT_NAME(terrainPaint(_:slot:erase:points:radius:strength:softness:phase:));
/// PNG 8/16 bits, JPEG ou RAW 16 bits; caminho vazio tira o mapa.
- (int32_t)setTerrainHeightmap:(long long)layerId path:(NSString*)path NS_SWIFT_NAME(setTerrainHeightmap(_:path:));
/// format: 0 PNG 16 bits, 1 RAW 16 bits.
- (int32_t)exportTerrainHeightmap:(long long)layerId path:(NSString*)path format:(uint32_t)format NS_SWIFT_NAME(exportTerrainHeightmap(_:path:format:));
- (int32_t)setTerrainMaterialMap:(long long)layerId slot:(uint32_t)slot map:(uint32_t)map path:(NSString*)path NS_SWIFT_NAME(setTerrainMaterialMap(_:slot:map:path:));
/// what: 0 escultura, 1 máscara, 2 mapa importado, 3 mapas PBR do usuário, 4 pintura de materiais (1.2.0).
- (int32_t)resetTerrain:(long long)layerId what:(uint32_t)what NS_SWIFT_NAME(resetTerrain(_:what:));
/// Prévia de cima size×size em RGBA8 sRGB; nil = não é terreno.
- (nullable NSData*)terrainPreview:(long long)layerId size:(uint32_t)size NS_SWIFT_NAME(terrainPreview(_:size:));
- (long long)addReflectiveFloor;
- (long long)freezeFrameForLayer:(long long)layerId frame:(int32_t)frame hold:(int32_t)holdFrames;
/// Motivo legível da última importação que falhou ("" quando deu certo).
@property (nonatomic, readonly, copy) NSString* lastImportError;
/// Motivo da última recusa de `startExportTo:` (0.1.8): o código Errc e a frase
/// do motor. Antes a recusa chegava vazia e o iPhone só dizia "Não foi possível
/// iniciar a exportação".

// --- Consultas --------------------------------------------------------------
/// Uma linha por camada, da frente para o fundo (chaves AureaLayer*).
- (NSArray<NSDictionary<NSString*, id>*>*)layers;
- (NSArray<NSDictionary<NSString*, id>*>*)keyframesForLayer:(long long)layerId;
/// Todos os keyframes da composição numa travessia: NSArray de NSDictionary com
/// `layerId` + `keys`.
- (NSArray<NSDictionary<NSString*, id>*>*)allKeyframes;
/// Otimização geral (par do `queryLayers` do EditorStore.kt): as camadas em bytes
/// crus, sem um NSDictionary por camada. `rows` recebe `capacity` linhas
/// `bridge::LayerRow` (72 bytes; o leitor é `LayerRowSnapshot`, AureaModel.swift)
/// e `names` o blob de nomes UTF-8 (`nameBytes`). Devolve quantas linhas
/// escreveu; cheio (= capacity) ou uma linha com `kLayerRowNameBufferFull` em
/// `reserved0` pede buffers maiores (a mesma regra de `-layers`). Os buffers são
/// do chamador.
- (uint32_t)queryLayerRows:(void*)rows capacity:(uint32_t)capacity names:(void*)names nameBytes:(uint32_t)nameBytes
    NS_SWIFT_NAME(queryLayerRows(_:capacity:names:nameBytes:));
/// Otimização geral (par do `queryAllKeyframes` do EditorStore.kt e do
/// `KeyframeSnapshot.kt`): keyframes de todas as camadas em bytes crus.
/// `index` recebe `bridge::KeyframeIndexRow` (16 bytes: id u64, quantidade u32)
/// e `rows` as linhas `bridge::KeyframeRow` (28 bytes) concatenadas. Devolve
/// (camadas << 32) | total; se não coube (camadas > layerCapacity ou total >
/// capacity) nada é escrito e o chamador cresce os buffers.
- (uint64_t)queryAllKeyframesIndex:(void*)index layerCapacity:(uint32_t)layerCapacity rows:(void*)rows capacity:(uint32_t)capacity
    NS_SWIFT_NAME(queryAllKeyframes(index:layerCapacity:rows:capacity:));
/// Otimização geral (par do `queryKeyframesSince` do EditorStore.kt): como
/// `queryAllKeyframes`, mas só escreve as linhas das camadas que mudaram depois
/// de `since` (0 = todas). O índice vem inteiro; `reserved` (+12) = 1 marca as
/// camadas cujas linhas vieram, concatenadas em `rows`. `revision` recebe a
/// revisão atual dos keyframes (igual a `since` = nada mudou, nada escrito).
/// `total` = linhas que vêm; se não coube (camadas > layerCapacity ou total >
/// capacity) nada é escrito. NO = sem motor (o chamador lê tudo).
- (BOOL)queryKeyframesSince:(uint64_t)since index:(void*)index layerCapacity:(uint32_t)layerCapacity
                       rows:(void*)rows capacity:(uint32_t)capacity total:(uint32_t*)total
                     layers:(uint32_t*)layers revision:(uint64_t*)revision
    NS_SWIFT_NAME(queryKeyframes(since:index:layerCapacity:rows:capacity:total:layers:revision:));
/// Revisão dos keyframes da composição aberta (`Engine::keyframes_revision`).
@property (nonatomic, readonly) uint64_t keyframesRevision;
/// Revisão do conteúdo (`Engine::content_revision`): não sobe com o arrasto do
/// transform no palco. 0 = sem motor.
@property (nonatomic, readonly) uint64_t contentRevision;
/// Otimização geral (par do `hitTestStage` do EditorStore.kt): a camada de cima
/// no ponto (px da composição) numa travessia e num lock só, com a regra do toque
/// do palco (`Engine::hit_test_layers`). `flags`: 1 inclui travadas, 2 não pula
/// opacidade ≤ 1 %. `fallbackSlack` < 0 = sem segunda passada. `only` (nil = todas)
/// limita às camadas dadas. `result` recebe o id (0 = nenhuma). NO = sem motor (o
/// chamador usa o laço antigo).
- (BOOL)hitTestLayersAtX:(float)x y:(float)y slack:(float)slack fallbackSlack:(float)fallbackSlack
                   frame:(int32_t)frame flags:(uint32_t)flags
                    only:(const long long* _Nullable)only onlyCount:(uint32_t)onlyCount result:(long long*)result
    NS_SWIFT_NAME(hitTestLayers(x:y:slack:fallbackSlack:frame:flags:only:onlyCount:result:));
/// Otimização geral (par do `queryDetails` do EditorStore.kt): `-layerDetail:` de
/// várias camadas num lock só. Só as camadas que existem entram no dicionário
/// (id → o mesmo dicionário de `-layerDetail:`). nil = sem motor.
- (nullable NSDictionary<NSNumber*, NSDictionary<NSString*, id>*>*)layerDetails:(const long long*)ids count:(uint32_t)count
    NS_SWIFT_NAME(layerDetails(_:count:));
- (nullable NSDictionary<NSString*, id>*)layerDetail:(long long)layerId;
- (NSArray<NSNumber*>*)shapeParams:(long long)layerId;
// --- Omega aparência (área 05) — EngineOmegaAppearance.cpp, core/SnapMath.hpp, core/ColorCode.hpp ---
/// Borda e sombra: põe uma decoração (role 2 borda, 3 sombra). Id do efeito ou −1. Um passo de desfazer.
- (int)decorationAdd:(long long)layerId role:(int)role NS_SWIFT_NAME(decorationAdd(_:role:));
/// Reordena a decoração dentro do grupo do papel dela (slot 0 = a primeira).
- (BOOL)decorationMove:(long long)layerId effect:(uint32_t)effectId slot:(uint32_t)slot NS_SWIFT_NAME(decorationMove(_:effect:slot:));
/// Deslocamento X/Y (px) da sombra → direção/distância do efeito.
- (BOOL)decorationSetShadowOffset:(long long)layerId effect:(uint32_t)effectId dx:(float)dx dy:(float)dy NS_SWIFT_NAME(decorationSetShadowOffset(_:effect:dx:dy:));
/// [dx, dy] da sombra no cabeçote (vazio = não é sombra).
- (NSArray<NSNumber*>*)decorationShadowOffset:(long long)layerId effect:(uint32_t)effectId NS_SWIFT_NAME(decorationShadowOffset(_:effect:));
/// Preenchimento da forma no cabeçote (24 valores; Engine::query_shape_fill). Vazio fora de forma.
- (NSArray<NSNumber*>*)shapeFill:(long long)layerId NS_SWIFT_NAME(shapeFill(_:));
/// 0 nenhum, 1 cor, 2 degradê.
- (BOOL)setShapeFillMode:(long long)layerId mode:(int)mode NS_SWIFT_NAME(setShapeFillMode(_:mode:));
/// 0 linear, 1 radial, 2 angular.
- (BOOL)setShapeGradientType:(long long)layerId type:(int)type NS_SWIFT_NAME(setShapeGradientType(_:type:));
/// Grupo 0 cor, 1 início, 2 fim (4 valores RGBA); 3/4 pontas (2 valores).
- (BOOL)setShapeFillValue:(long long)layerId group:(int)group values:(NSArray<NSNumber*>*)values NS_SWIFT_NAME(setShapeFillValue(_:group:values:));
- (BOOL)toggleShapeFillKey:(long long)layerId group:(int)group NS_SWIFT_NAME(toggleShapeFillKey(_:group:));
/// Alvos do ímã intercalados [valor, guia, …]: axis 0/1 posição X/Y, 2/3 largura/altura.
- (NSArray<NSNumber*>*)snapTargets:(long long)layerId axis:(int)axis NS_SWIFT_NAME(snapTargets(_:axis:));
/// Ímã grudento: [valor, índice do alvo em que parou ou −1].
- (NSArray<NSNumber*>*)snapValueFromFinger:(NSArray<NSNumber*>*)targets plateau:(float)plateau finger:(float)finger NS_SWIFT_NAME(snapValueFromFinger(_:plateau:finger:));
- (float)snapFingerFromValue:(NSArray<NSNumber*>*)targets plateau:(float)plateau value:(float)value NS_SWIFT_NAME(snapFingerFromValue(_:plateau:value:));
/// Roda: [ângulo com ímã de 45°, 1 se grudou]. Matiz: [matiz com ímã de 60°, 1 se grudou].
- (NSArray<NSNumber*>*)dialSnap:(float)accumDeg NS_SWIFT_NAME(dialSnap(_:));
- (NSArray<NSNumber*>*)hueSnap:(float)hueDeg NS_SWIFT_NAME(hueSnap(_:));
- (float)hueTouchStart:(float)currentDeg touch:(float)touchDeg NS_SWIFT_NAME(hueTouchStart(_:touch:));
- (float)padAcceleration:(float)smoothedSpeed NS_SWIFT_NAME(padAcceleration(_:));
/// 0 nada, 1 esquerda, 2 cima, 3 direita, 4 baixo.
- (int)nudgeSide:(float)x y:(float)y width:(float)width height:(float)height NS_SWIFT_NAME(nudgeSide(_:y:width:height:));
/// Código colado → [r, g, b, a] 0..1; vazio = não é cor.
- (NSArray<NSNumber*>*)parseColorCode:(NSString*)text NS_SWIFT_NAME(parseColorCode(_:));
- (NSString*)formatColorCode:(float)r g:(float)g b:(float)b a:(float)a withAlpha:(BOOL)withAlpha NS_SWIFT_NAME(formatColorCode(_:g:b:a:withAlpha:));
- (BOOL)colorWantsDarkText:(float)r g:(float)g b:(float)b a:(float)a NS_SWIFT_NAME(colorWantsDarkText(_:g:b:a:));
- (NSArray<NSNumber*>*)keyframeEasing:(long long)layerId property:(uint32_t)property frame:(int32_t)frame;
- (BOOL)editShape:(long long)layerId param:(uint32_t)param value:(float)value continuing:(BOOL)continuing;
- (BOOL)keyShape:(long long)layerId param:(uint32_t)param;
- (NSArray<NSNumber*>*)trackMatte:(long long)layerId;
- (NSArray<NSNumber*>*)maskData:(long long)layerId;
- (BOOL)pinLayerMasks:(long long)layerId pinned:(BOOL)pinned;
- (int32_t)addMask:(long long)layerId points:(NSArray<NSNumber*>*)points closed:(BOOL)closed;
- (int32_t)addMaskPreset:(long long)layerId preset:(uint32_t)preset width:(float)width height:(float)height;
- (BOOL)removeMask:(long long)layerId mask:(uint32_t)mask;
- (BOOL)setMaskPath:(long long)layerId mask:(uint32_t)mask points:(NSArray<NSNumber*>*)points closed:(BOOL)closed undo:(BOOL)undo;
- (BOOL)setMaskProps:(long long)layerId mask:(uint32_t)mask operation:(uint32_t)operation inverted:(BOOL)inverted feather:(float)feather expansion:(float)expansion opacity:(float)opacity;
/// Queda do feather da máscara: 0 suave (gaussiana), 1 linear (float 11 de `maskData`).
- (BOOL)setMaskFalloff:(long long)layerId mask:(uint32_t)mask falloff:(uint32_t)falloff;
- (BOOL)keyMask:(long long)layerId mask:(uint32_t)mask;
- (BOOL)toggleMaskKey:(long long)layerId mask:(uint32_t)mask NS_SWIFT_NAME(toggleMaskKey(_:mask:));
- (int)toggleMaskPointCurve:(long long)layerId mask:(uint32_t)mask point:(uint32_t)point NS_SWIFT_NAME(toggleMaskPointCurve(_:mask:point:));
- (BOOL)setMaskParam:(long long)layerId mask:(uint32_t)mask param:(uint32_t)param value:(float)value;
- (BOOL)toggleMaskParamKey:(long long)layerId mask:(uint32_t)mask param:(uint32_t)param;
// Rig 2D (camada de imagem; Engine::query_rig e família). Juntas: 5 floats
// cada (id, pai ou −1, x, y na composição, key no cabeçote).
- (NSArray<NSNumber*>*)rigJoints:(long long)layerId bind:(BOOL)bind;
- (int32_t)rigAddJoint:(long long)layerId parent:(int32_t)parent x:(float)x y:(float)y;
- (BOOL)rigMoveJoint:(long long)layerId joint:(int32_t)joint x:(float)x y:(float)y continuing:(BOOL)continuing;
- (BOOL)rigRemoveJoint:(long long)layerId joint:(int32_t)joint;
- (BOOL)rigClear:(long long)layerId;
- (int32_t)rigAutoHumanoid:(long long)layerId NS_SWIFT_NAME(rigAutoHumanoid(_:));
- (BOOL)rigPoseJoint:(long long)layerId joint:(int32_t)joint x:(float)x y:(float)y continuing:(BOOL)continuing;
- (void)setRigSetupLayer:(long long)layerId;
// 20/12/2026: criador de Ossos (Engine::query_rig_bones e família; layout no Engine.hpp).
- (NSArray<NSNumber*>*)rigBones:(long long)layerId NS_SWIFT_NAME(rigBones(_:));
- (NSArray<NSString*>*)rigJointNames:(long long)layerId NS_SWIFT_NAME(rigJointNames(_:));
- (BOOL)rigRenameJoint:(long long)layerId joint:(int32_t)joint name:(NSString*)name;
/// op: 0 junta nova (joint = pai/−1; a, b = x, y da composição; devolve o id), 1 mover com as de baixo,
/// 2 ângulo (a °), 3 deslocamento da raiz (a, b px), 4 ◆ no playhead, 5 raio (a px; 0 = automático).
- (int32_t)rigBoneEdit:(long long)layerId op:(int32_t)op joint:(int32_t)joint a:(float)a b:(float)b continuing:(BOOL)continuing;
- (NSArray<NSNumber*>*)rigAttachedLayers:(long long)layerId joint:(int32_t)joint;
// Malha de deformação (Engine::query_mesh_warp e família): 4 floats de cabeçalho
// {linhas, colunas, key no cabeçote, animada} + 10 por vértice, normalizados à
// caixa da camada. `grip` 0 = vértice, 1..4 = alça esquerda, direita, cima, baixo.
- (NSArray<NSNumber*>*)meshWarp:(long long)layerId effect:(int32_t)effectId NS_SWIFT_NAME(meshWarp(_:effect:));
- (BOOL)meshWarpDrag:(long long)layerId effect:(int32_t)effectId vertex:(int32_t)vertex grip:(int32_t)grip u:(float)u v:(float)v autoKey:(BOOL)autoKey continuing:(BOOL)continuing NS_SWIFT_NAME(meshWarpDrag(_:effect:vertex:grip:u:v:autoKey:continuing:));
- (BOOL)meshWarpReset:(long long)layerId effect:(int32_t)effectId NS_SWIFT_NAME(meshWarpReset(_:effect:));
- (BOOL)meshWarpToggleKey:(long long)layerId effect:(int32_t)effectId NS_SWIFT_NAME(meshWarpToggleKey(_:effect:));
// Fantoche (Engine::query_puppet e família; u, v = fração da caixa da camada):
// pinos = 4 floats cada {índice, u, v, key no cabeçote}; malha = 6 por triângulo.
- (NSArray<NSNumber*>*)puppetPins:(long long)layerId effect:(int32_t)effectId NS_SWIFT_NAME(puppetPins(_:effect:));
- (NSArray<NSNumber*>*)puppetMesh:(long long)layerId effect:(int32_t)effectId NS_SWIFT_NAME(puppetMesh(_:effect:));
- (int32_t)puppetAutoRigImage:(long long)layerId effect:(int32_t)effectId pose:(NSData *)pose parts:(BOOL)parts NS_SWIFT_NAME(puppetAutoRigImage(_:effect:pose:parts:));
+ (nullable NSData *)detectIllustratedPose:(NSData *)rgba width:(uint32_t)width height:(uint32_t)height
                                     stride:(uint32_t)stride modelPrefix:(NSString *)modelPrefix
    NS_SWIFT_NAME(detectIllustratedPose(_:width:height:stride:modelPrefix:));
- (int32_t)puppetAddPin:(long long)layerId effect:(int32_t)effectId u:(float)u v:(float)v NS_SWIFT_NAME(puppetAddPin(_:effect:u:v:));
- (BOOL)puppetMovePin:(long long)layerId effect:(int32_t)effectId pin:(int32_t)pin u:(float)u v:(float)v autoKey:(BOOL)autoKey continuing:(BOOL)continuing NS_SWIFT_NAME(puppetMovePin(_:effect:pin:u:v:autoKey:continuing:));
- (BOOL)puppetRemovePin:(long long)layerId effect:(int32_t)effectId pin:(int32_t)pin NS_SWIFT_NAME(puppetRemovePin(_:effect:pin:));
// 1.1.6 — rig do Fantoche (Engine::query_puppet_rig / puppet_rig_edit; layout e operações no Engine.hpp).
- (NSArray<NSNumber*>*)puppetRig:(long long)layerId effect:(int32_t)effectId NS_SWIFT_NAME(puppetRig(_:effect:));
- (int32_t)puppetRigEdit:(long long)layerId effect:(int32_t)effectId op:(int32_t)op a:(int32_t)a b:(int32_t)b values:(NSArray<NSNumber*>*)values autoKey:(BOOL)autoKey continuing:(BOOL)continuing NS_SWIFT_NAME(puppetRigEdit(_:effect:op:a:b:values:autoKey:continuing:));
- (NSArray<NSString*>*)puppetRigNames:(long long)layerId effect:(int32_t)effectId NS_SWIFT_NAME(puppetRigNames(_:effect:));
- (BOOL)puppetRigRename:(long long)layerId effect:(int32_t)effectId param:(int32_t)param name:(NSString *)name NS_SWIFT_NAME(puppetRigRename(_:effect:param:name:));
// 1.2.0 (F9) — Deformadores (Engine::query_deformers / deformer_edit; layout e operações no Engine.hpp).
- (NSArray<NSNumber*>*)deformers:(long long)layerId effect:(int32_t)effectId NS_SWIFT_NAME(deformers(_:effect:));
- (int32_t)deformerEdit:(long long)layerId effect:(int32_t)effectId op:(int32_t)op a:(int32_t)a b:(int32_t)b values:(NSArray<NSNumber*>*)values autoKey:(BOOL)autoKey continuing:(BOOL)continuing NS_SWIFT_NAME(deformerEdit(_:effect:op:a:b:values:autoKey:continuing:));
- (NSArray<NSString*>*)deformerNames:(long long)layerId effect:(int32_t)effectId kind:(int32_t)kind NS_SWIFT_NAME(deformerNames(_:effect:kind:));
- (BOOL)deformerRename:(long long)layerId effect:(int32_t)effectId kind:(int32_t)kind index:(int32_t)index name:(NSString *)name NS_SWIFT_NAME(deformerRename(_:effect:kind:index:name:));
/// 0.4.5: gira os pinos de `mask` (bit i = pino i) em volta do pino `pivot`; o dedo de (u0, v0) a (u1, v1).
- (BOOL)puppetRotatePins:(long long)layerId effect:(int32_t)effectId pivot:(int32_t)pivot mask:(int32_t)mask u0:(float)u0 v0:(float)v0 u1:(float)u1 v1:(float)v1 autoKey:(BOOL)autoKey continuing:(BOOL)continuing NS_SWIFT_NAME(puppetRotatePins(_:effect:pivot:mask:u0:v0:u1:v1:autoKey:continuing:));
// Rig 2D de rosto (Engine::query_face_rig e família; u, v = fração da caixa da camada):
// 10 alças (u, v) na ordem de face_rig::Handle e o estado dos pontos (0 proporções,
// 1 só olhos, 2 olhos e boca, 3 à mão). Detectar: 2/1/0 ou −1 sem efeito.
- (NSArray<NSNumber*>*)faceRigHandles:(long long)layerId effect:(int32_t)effectId NS_SWIFT_NAME(faceRigHandles(_:effect:));
- (int32_t)faceRigAutoPlace:(long long)layerId effect:(int32_t)effectId NS_SWIFT_NAME(faceRigAutoPlace(_:effect:));
- (BOOL)faceRigMoveHandle:(long long)layerId effect:(int32_t)effectId handle:(int32_t)handle u:(float)u v:(float)v continuing:(BOOL)continuing NS_SWIFT_NAME(faceRigMoveHandle(_:effect:handle:u:v:continuing:));
/// Rig 2D v2 "Separar em partes" (pesado: fora da main). Devolve a camada da
/// pré-composição (e o Controle em `controller`) ou −código.
- (long long)faceRigSplitParts:(long long)layerId effect:(int32_t)effectId controller:(long long*)controller NS_SWIFT_NAME(faceRigSplitParts(_:effect:controller:));
/// Andamento do "Separar em partes" em curso (0..1; 1 = parado).
- (float)faceRigSplitProgress NS_SWIFT_NAME(faceRigSplitProgress());
// Aurea Live2D (Engine::query_character e família; a camada é a que a pessoa tocou).
// Criar e copiar do vídeo são pesados: fora da main. Devolvem a camada/os quadros ou −código.
- (NSArray<NSNumber*>*)character:(long long)layerId NS_SWIFT_NAME(character(_:));
/// `alive` = nasce piscando, balançando e respirando; NO = parado, a pessoa anima.
- (long long)characterCreate:(long long)layerId alive:(BOOL)alive NS_SWIFT_NAME(characterCreate(_:alive:));
// Corrigir partes (Engine::character_parts_*): coordenadas 0..1 na imagem do personagem.
// Abrir e aplicar são pesados: fora da main.
/// 0 = aberto, ou −código.
- (int32_t)characterPartsOpen:(long long)layerId NS_SWIFT_NAME(characterPartsOpen(_:));
/// Largura, altura, passos para desfazer, há mudança, máscara das partes; vazio = fechado.
- (NSArray<NSNumber*>*)characterPartsInfo NS_SWIFT_NAME(characterPartsInfo());
/// `phase` 0 = o dedo desceu, 1 = continua, 2 = soltou; `radius` em fração do lado maior.
- (BOOL)characterPartsStrokeFrom:(CGPoint)from to:(CGPoint)to radius:(float)radius role:(int32_t)role snap:(BOOL)snap phase:(int32_t)phase NS_SWIFT_NAME(characterPartsStroke(from:to:radius:role:snap:phase:));
- (BOOL)characterPartsFill:(CGPoint)at role:(int32_t)role NS_SWIFT_NAME(characterPartsFill(_:role:));
- (BOOL)characterPartsUndo NS_SWIFT_NAME(characterPartsUndo());
- (int32_t)characterPartsRoleAt:(CGPoint)at NS_SWIFT_NAME(characterPartsRole(at:));
/// O desenho com a parte acesa (RGBA8, alfa pré-multiplicado), ou nulo.
- (nullable NSData*)characterPartsView:(int32_t)role width:(int32_t)width height:(int32_t)height NS_SWIFT_NAME(characterPartsView(role:width:height:));
/// Quantas partes mudaram (um passo de desfazer), ou −código.
- (int32_t)characterPartsApply NS_SWIFT_NAME(characterPartsApply());
- (void)characterPartsClose NS_SWIFT_NAME(characterPartsClose());
- (BOOL)characterSet:(long long)layerId params:(NSArray<NSNumber*>*)params values:(NSArray<NSNumber*>*)values continuing:(BOOL)continuing NS_SWIFT_NAME(characterSet(_:params:values:continuing:));
/// Os quadradinhos do palco (layout no Engine.hpp, query_character_pads); vazio = não há.
- (NSArray<NSNumber*>*)characterPads:(long long)layerId NS_SWIFT_NAME(characterPads(_:));
/// `phase` 0 = começou a mexer, 1 = continua, 2 = soltou.
- (BOOL)characterPadMove:(long long)layerId pad:(int32_t)pad x:(float)x y:(float)y phase:(int32_t)phase NS_SWIFT_NAME(characterPadMove(_:pad:x:y:phase:));
- (BOOL)characterExpression:(long long)layerId index:(int32_t)index NS_SWIFT_NAME(characterExpression(_:index:));
- (BOOL)characterMotion:(long long)layerId index:(int32_t)index seconds:(float)seconds NS_SWIFT_NAME(characterMotion(_:index:seconds:));
/// Pose pronta dos braços e das pernas 0..5: do desenho, abertos, para cima, acenando, na cintura, passo.
- (BOOL)characterBodyPose:(long long)layerId index:(int32_t)index NS_SWIFT_NAME(characterBodyPose(_:index:));
- (int32_t)characterCopyVideo:(long long)layerId video:(long long)videoLayerId path:(NSString*)path options:(NSArray<NSNumber*>*)options NS_SWIFT_NAME(characterCopyVideo(_:video:path:options:));
- (BOOL)characterRetune:(long long)layerId options:(NSArray<NSNumber*>*)options continuing:(BOOL)continuing NS_SWIFT_NAME(characterRetune(_:options:continuing:));
/// "Gravar pose" no cabeçote: 1 gravou, 2 tirou, 0 nada.
- (int32_t)characterPoseKey:(long long)layerId NS_SWIFT_NAME(characterPoseKey(_:));
- (BOOL)characterClearKeys:(long long)layerId NS_SWIFT_NAME(characterClearKeys(_:));
- (float)characterProgress NS_SWIFT_NAME(characterProgress());
- (void)characterCancel NS_SWIFT_NAME(characterCancel());
// Formas 3D (Engine::add_shape3d e família; scene3d/Shape3D.hpp). Receita:
// [forma, nº de partes, 5 por parte (RGBA sRGB, 1 = tem imagem)]. Partes no
// cabeçote: 14 floats cada (Engine::kShapePartFloats).
- (long long)addShape3D:(uint32_t)kind name:(NSString*)name NS_SWIFT_NAME(addShape3D(kind:name:));
- (long long)layerTo3DObject:(long long)layerId name:(NSString*)name NS_SWIFT_NAME(layerTo3DObject(_:name:));
/// PNG com transparência vira Imagem 3D no mesmo lugar. Decodifica e traça: fora da thread principal.
- (long long)layerToImage3D:(long long)layerId path:(NSString*)path name:(NSString*)name NS_SWIFT_NAME(layerToImage3D(_:path:name:));
- (NSArray<NSNumber*>*)shape3D:(long long)layerId NS_SWIFT_NAME(shape3D(_:));
- (BOOL)setShape3DPartStyle:(long long)layerId part:(int32_t)part color:(nullable NSArray<NSNumber*>*)color image:(nullable NSString*)image NS_SWIFT_NAME(setShape3DPartStyle(_:part:color:image:));
- (NSArray<NSNumber*>*)shapePbr:(long long)layerId NS_SWIFT_NAME(shapePbr(_:));
- (int32_t)setShapePbr:(long long)layerId updates:(NSDictionary<NSNumber*, NSString*>*)updates
              options:(NSArray<NSNumber*>*)options NS_SWIFT_NAME(setShapePbr(_:updates:options:));
- (NSArray<NSNumber*>*)shape3DParts:(long long)layerId NS_SWIFT_NAME(shape3DParts(_:));
- (BOOL)setShape3DPart:(long long)layerId part:(int32_t)part values:(NSArray<NSNumber*>*)values mask:(uint32_t)mask continuing:(BOOL)continuing NS_SWIFT_NAME(setShape3DPart(_:part:values:mask:continuing:));
- (int32_t)toggleShape3DPartKey:(long long)layerId part:(int32_t)part NS_SWIFT_NAME(toggleShape3DPartKey(_:part:));
- (BOOL)resetShape3DPart:(long long)layerId part:(int32_t)part NS_SWIFT_NAME(resetShape3DPart(_:part:));
- (NSArray<NSNumber*>*)shape3DPartGizmo:(long long)layerId part:(int32_t)part length:(float)length localSpace:(BOOL)localSpace NS_SWIFT_NAME(shape3DPartGizmo(_:part:length:localSpace:));
- (NSArray<NSNumber*>*)shape3DPartMove:(long long)layerId part:(int32_t)part axis:(uint32_t)axis amount:(float)amount NS_SWIFT_NAME(shape3DPartMove(_:part:axis:amount:));
// Divide o cubo em `count` fatias (2..16) no eixo `axis` (0 X, 1 Y, 2 Z): a camada vira um
// nulo 3D com as fatias filhas (Engine::split_shape3d). Id do nulo, ou -1.
- (long long)splitShape3D:(long long)layerId axis:(uint32_t)axis count:(uint32_t)count NS_SWIFT_NAME(splitShape3D(_:axis:count:));
- (NSArray<NSNumber*>*)textAnimators:(long long)layerId;
- (BOOL)setTextAnimator:(long long)layerId index:(uint32_t)index values:(NSArray<NSNumber*>*)values;
- (NSArray<NSNumber*>*)textStyle:(long long)layerId;
- (BOOL)setTextStyle:(long long)layerId values:(NSArray<NSNumber*>*)values;
// 0.4.6: caminho de movimento curvo (Engine::set_position_tangents / query_position_path).
- (BOOL)setPositionTangents:(long long)layerId time:(long long)time values:(NSArray<NSNumber*>*)values NS_SWIFT_NAME(setPositionTangents(_:time:values:));
- (NSArray<NSNumber*>*)positionPath:(long long)layerId NS_SWIFT_NAME(positionPath(_:));
/// 1.1.1 Motion Sculpt (Engine::motion_sculpt): samples = (segundos, x, y no espaço do pai) em trincas;
/// options inclui o quadro, duração, ajustes e flags do take; a opção 12 indica amostras orbitais da Cena 3D.
/// Devolve [m, k, m × (x, y), k × (quadro, x, y)]; vazio = nada.
- (NSArray<NSNumber*>*)motionSculpt:(long long)layerId samples:(NSArray<NSNumber*>*)samples options:(NSArray<NSNumber*>*)options NS_SWIFT_NAME(motionSculpt(_:samples:options:));
/// A gravação do Motion Sculpt guardada na camada (Engine::motion_sculpt_take):
/// [partes, 13 opções (quadro inicial da composição), amostras…]; vazio = nenhuma.
- (NSArray<NSNumber*>*)motionSculptTake:(long long)layerId NS_SWIFT_NAME(motionSculptTake(_:));
/// Interseção da vista 3D com a órbita do alvo, como [azimute, inclinação].
- (NSArray<NSNumber*>*)cameraSculptSample:(long long)layerId first:(long long)first x:(float)x y:(float)y NS_SWIFT_NAME(cameraSculptSample(_:first:x:y:));
/// Câmera, alvo e caminho projetados na vista atual. NaN indica ponto oculto.
- (NSArray<NSNumber*>*)cameraSculptOverlay:(long long)layerId first:(long long)first frames:(long long)frames samples:(NSArray<NSNumber*>*)samples orbitRange:(float)orbitRange intensity:(float)intensity showKeyedPath:(BOOL)showKeyedPath NS_SWIFT_NAME(cameraSculptOverlay(_:first:frames:samples:orbitRange:intensity:showKeyedPath:));
// 0.4.6: repetir o vídeo além do fim da fonte (bit 9 do timeFlags).
- (BOOL)setLayerMediaLoop:(long long)layerId on:(BOOL)on NS_SWIFT_NAME(setLayerMediaLoop(_:on:));
// 0.4.6: texto dinâmico (Engine::set_text_dynamic) — {ligado, de, até, casas, separador, curva, x1, y1, x2, y2}.
- (NSArray<NSNumber*>*)textDynamic:(long long)layerId;
- (BOOL)setTextDynamic:(long long)layerId values:(NSArray<NSNumber*>*)values;
// 0.5.2: preenchimento com textura do texto (Engine::set_text_texture) — 17 valores; a consulta
// devolve 18 (o último = há imagem da galeria). Vazio = não é texto.
- (NSArray<NSNumber*>*)textTexture:(long long)layerId;
- (BOOL)setTextTexture:(long long)layerId values:(NSArray<NSNumber*>*)values;
- (BOOL)setTextTextureImage:(long long)layerId path:(NSString*)path;
- (NSArray<NSNumber*>*)particleParams:(long long)layerId;
- (BOOL)setParticle:(long long)layerId param:(uint32_t)param value:(float)value;
- (BOOL)applyParticlePreset:(long long)layerId preset:(uint32_t)preset;
- (NSArray<NSNumber*>*)particleLinks:(long long)layerId;
- (BOOL)setParticleLink:(long long)layerId kind:(uint32_t)kind target:(long long)target;
- (NSArray<NSNumber*>*)particleCurve:(long long)layerId kind:(uint32_t)kind;
- (BOOL)setParticleCurve:(long long)layerId kind:(uint32_t)kind values:(NSArray<NSNumber*>*)values;
- (void)keyParameter:(long long)layerId property:(uint32_t)property effect:(uint32_t)effect param:(uint32_t)param time:(int32_t)time value:(float)value;
- (NSString*)savePreset:(long long)layerId kind:(uint32_t)kind name:(NSString*)name;
- (NSString*)savePreset:(long long)layerId kind:(uint32_t)kind name:(NSString*)name parts:(uint32_t)parts NS_SWIFT_NAME(savePreset(_:kind:name:parts:));
/// Preset de efeitos com SÓ o efeito `effectId` (id da instância) e os keyframes dele. "" = não existe.
- (NSString*)saveEffectPreset:(long long)layerId effect:(uint32_t)effectId name:(NSString*)name NS_SWIFT_NAME(saveEffectPreset(_:effect:name:));
/// XML de projeto da referência (ou os bytes do pacote .zip/.amproj) → envelope JSON
/// {"preset", "name", "layer", "mapped", "skipped", "warnings", "error"}; "preset" vai para applyPreset.
- (NSString*)importAlightMotion:(NSData*)data NS_SWIFT_NAME(importAlightMotion(_:));
/// Preset (.ffx) ou script (.jsx) do After Effects (Engine::import_ae_file) na camada `layer`
/// (0 = nenhuma; o script pode criar camadas), num passo de desfazer. Relatório JSON:
/// {"ok":bool,"kind":"ffx|jsx","effects":n,"keyframes":n,"layers":n,"expressions":n,"animators":n,
///  "skipped":[{"kind","name","reason","line"}],"notes":[…],"message":"…"}.
- (NSString*)importAeFile:(NSString*)path layer:(uint64_t)layer NS_SWIFT_NAME(importAeFile(_:layer:));
/// O mesmo com os bytes já lidos; `fileName` só dá a extensão.
- (NSString*)importAeData:(NSData*)data fileName:(NSString*)fileName layer:(uint64_t)layer NS_SWIFT_NAME(importAeData(_:fileName:layer:));
/// 0.4.6: `textAnimatorPro` = animadores de texto do .ffx viram efeitos Text Animator Pro (editáveis).
- (NSString*)importAeData:(NSData*)data fileName:(NSString*)fileName layer:(uint64_t)layer textAnimatorPro:(BOOL)pro NS_SWIFT_NAME(importAeData(_:fileName:layer:textAnimatorPro:));
+ (NSString*)importAeProjectFile:(NSString*)inputPath outputPath:(NSString*)outputPath title:(NSString*)title NS_SWIFT_NAME(importAeProjectFile(_:outputPath:title:));
- (NSArray<NSNumber*>*)parseCaptionPreset:(NSString*)json NS_SWIFT_NAME(parseCaptionPreset(_:));
- (NSString*)makeCaptionPreset:(NSString*)name options:(NSDictionary<NSString*, NSNumber*>*)options NS_SWIFT_NAME(makeCaptionPreset(_:options:));
- (NSArray<NSNumber*>*)parseCurvePreset:(NSString*)json NS_SWIFT_NAME(parseCurvePreset(_:));
- (NSString*)makeCurvePreset:(NSString*)name interpolation:(uint32_t)interpolation handles:(NSArray<NSNumber*>*)handles NS_SWIFT_NAME(makeCurvePreset(_:interpolation:handles:));
/// O trecho de curva amostrado pelo motor (`sample_keyframe_ease`): `count` valores em t = i/(count−1).
/// handles = [x1, y1, x2, y2, força]; [] = pedido inválido.
- (NSArray<NSNumber*>*)sampleEase:(uint32_t)interpolation handles:(NSArray<NSNumber*>*)handles count:(uint32_t)count NS_SWIFT_NAME(sampleEase(_:handles:count:));
/// Curva LIVRE (animation/FreeEase.hpp): pontos = [x, y, inX, inY, outX, outY] por ponto.
/// Uma curva do motor (interp + [x1, y1, x2, y2, força]) em pontos editáveis; [] = recusado.
- (NSArray<NSNumber*>*)freeEaseFromCurve:(uint32_t)interpolation handles:(NSArray<NSNumber*>*)handles NS_SWIFT_NAME(freeEaseFromCurve(_:handles:));
/// A curva livre amostrada pelo motor (`free_ease_eval`): `count` valores em t = i/(count−1).
- (NSArray<NSNumber*>*)sampleFreeEase:(NSArray<NSNumber*>*)points count:(uint32_t)count NS_SWIFT_NAME(sampleFreeEase(_:count:));
/// Põe um ponto em cima da curva no progresso x sem mudar a forma; [] = não coube.
- (NSArray<NSNumber*>*)freeEaseInsert:(NSArray<NSNumber*>*)points x:(float)x NS_SWIFT_NAME(freeEaseInsert(_:x:));
/// Tira o ponto `index` (as pontas ficam); [] = não pode.
- (NSArray<NSNumber*>*)freeEaseRemove:(NSArray<NSNumber*>*)points index:(uint32_t)index NS_SWIFT_NAME(freeEaseRemove(_:index:));
/// Quantos ciclos (vaivéns) a curva tem, e a mesma curva com outra quantidade (aceita fração).
- (uint32_t)freeEaseCycles:(NSArray<NSNumber*>*)points NS_SWIFT_NAME(freeEaseCycles(_:));
- (NSArray<NSNumber*>*)freeEaseWithCycles:(NSArray<NSNumber*>*)points cycles:(float)cycles NS_SWIFT_NAME(freeEaseWithCycles(_:cycles:));
/// Velocidade e influência <-> alças da bézier: [x1, y1, x2, y2] ou
/// [velocidade saída, influência saída, velocidade entrada, influência entrada]; [] = recusado.
- (NSArray<NSNumber*>*)temporalEase:(BOOL)toHandles values:(NSArray<NSNumber*>*)values seconds:(float)seconds delta:(float)delta NS_SWIFT_NAME(temporalEase(_:values:seconds:delta:));
- (NSArray<NSNumber*>*)speedGraphTangent:(NSArray<NSNumber*>*)handles incoming:(BOOL)incoming
    power:(uint32_t)power base:(float)base fraction:(float)fraction velocity:(float)velocity editing:(BOOL)editing;
- (NSString*)applyPreset:(long long)layerId json:(NSString*)json duration:(int64_t)duration;
- (NSString*)trackPoint:(long long)layerId x:(float)x y:(float)y stabilize:(BOOL)stabilize;
- (NSDictionary<NSString*, id>*)cameraTrackingStatus;
- (BOOL)startMotionTrack:(long long)layer tool:(uint32_t)tool model:(uint32_t)model backward:(BOOL)backward points:(NSArray<NSNumber*>*)points feature:(float)feature search:(float)search confidence:(float)confidence validateBack:(BOOL)validateBack;
- (BOOL)startMotionRepair:(long long)layer tool:(uint32_t)tool first:(long long)first last:(long long)last points:(NSArray<NSNumber*>*)points;
- (BOOL)finishMotionRepair:(BOOL)accept;
- (void)cancelMotionTrack;
- (void)pauseMotionTrack:(BOOL)paused;
- (NSArray<NSNumber*>*)motionTrackReview:(long long)source;
- (NSArray<NSNumber*>*)motionTrackTrail:(long long)source frame:(long long)frame;
- (nullable NSString*)motionTrackCsv:(long long)source;
- (uint32_t)applyLandmarkTracks:(long long)source samples:(NSData*)samples face:(BOOL)face;
- (BOOL)restoreMotionTrack:(long long)layer;
- (long long)motionTrackSource;
- (NSArray<NSNumber*>*)motionTrackFeatures:(long long)frame;
- (NSDictionary<NSString*, id>*)motionTrackStatus;
- (NSString*)applyMotionTrack:(long long)target apply:(uint32_t)apply lock:(BOOL)lock smooth:(float)smooth maxScale:(float)maxScale crop:(uint32_t)crop;
- (NSArray<NSNumber*>*)gizmo:(long long)layerId length:(float)length NS_SWIFT_NAME(gizmo(_:length:));
- (NSArray<NSNumber*>*)gizmo:(long long)layerId length:(float)length localSpace:(BOOL)localSpace NS_SWIFT_NAME(gizmo(_:length:localSpace:));
- (NSArray<NSNumber*>*)gizmoMoveLocal:(long long)layerId axis:(uint32_t)axis amount:(float)amount NS_SWIFT_NAME(gizmoMoveLocal(_:axis:amount:));
/// Trackball do gizmo de girar (core/Trackball.hpp): origem (2), eixos na vista A (9),
/// frame F (9) e Rotação XYZ (3) — 23 números, ou vazio sem gizmo 3D.
- (NSArray<NSNumber*>*)trackball:(long long)layerId NS_SWIFT_NAME(trackball(_:));
/// Um passo do arrasto: 27 argumentos → Rotação XYZ + Q acumulado (7), ou vazio.
- (NSArray<NSNumber*>*)trackballDrag:(NSArray<NSNumber*>*)args NS_SWIFT_NAME(trackballDrag(_:));
/// Parte sob o dedo: 0..2 anel X/Y/Z, 3 anel da vista, 4 esfera, −1 nada.
- (int)trackballHit:(NSArray<NSNumber*>*)axes x:(float)x y:(float)y radius:(float)radius tolerance:(float)tolerance NS_SWIFT_NAME(trackballHit(_:x:y:radius:tolerance:));
- (void)cancelCameraTracking;
- (BOOL)refineCameraTrack:(BOOL)remove motion:(uint32_t)motion fov:(float)fov;
/// Rastreio de câmera com tipo de tomada (0 FOV fixa, 1 zoom variável, 2 FOV informada — exige fov > 0),
/// método (0 automático, 1 típico, 2 tripé, 3 cena quase plana) e lente (1 = estimar k1; k2 se estável).
- (BOOL)startCameraTrack:(long long)layerId mode:(uint32_t)mode motion:(uint32_t)motion fov:(float)fov
                shotType:(uint32_t)shotType lens:(uint32_t)lens NS_SWIFT_NAME(startCameraTrack(_:mode:motion:fov:shotType:lens:));
- (BOOL)refineCameraTrack:(BOOL)remove motion:(uint32_t)motion fov:(float)fov shotType:(uint32_t)shotType lens:(uint32_t)lens
    NS_SWIFT_NAME(refineCameraTrack(_:motion:fov:shotType:lens:));
/// Por quadro analisado: [FOV°, erro médio em px da fonte (−1 = sem pose)] intercalados.
- (NSArray<NSNumber*>*)cameraTrackFrameInfo;
/// Efeito "Distorção da lente" com o k1/k2 do solve na camada (redistort: NO remove, YES aplica).
/// Devolve "" ou a mensagem do erro.
- (NSString*)addCameraTrackLensEffect:(long long)layerId redistort:(BOOL)redistort NS_SWIFT_NAME(addCameraTrackLensEffect(_:redistort:));
- (NSArray<NSNumber*>*)cameraTrackTarget:(long long)frame;
- (BOOL)calibrateCameraScene:(uint32_t)operation distance:(float)distance;
- (BOOL)placeModelOnTrack:(long long)layer NS_SWIFT_NAME(placeModelOnTrack(_:));
- (NSString*)applyCameraTracking;
- (BOOL)restoreCameraTrackForLayer:(long long)layerId NS_SWIFT_NAME(restoreCameraTrack(forLayer:));
- (NSArray<NSNumber*>*)cameraTrackDetailsAtFrame:(long long)frame NS_SWIFT_NAME(cameraTrackDetails(atFrame:));
- (uint32_t)selectCameraTrackPoints:(NSArray<NSNumber*>*)ids operation:(uint32_t)operation NS_SWIFT_NAME(selectCameraTrackPoints(_:operation:));
- (uint32_t)selectCameraTrackPolygon:(long long)frame points:(NSArray<NSNumber*>*)points
                          operation:(uint32_t)operation onlyGood:(BOOL)onlyGood
    NS_SWIFT_NAME(selectCameraTrackPolygon(_:points:operation:onlyGood:));
- (NSArray<NSNumber*>*)cameraTrackReconstruction:(long long)source frame:(long long)frame;
- (NSString*)createCameraTrackObject:(uint32_t)kind NS_SWIFT_NAME(createCameraTrackObject(_:));
- (NSArray<NSNumber*>*)cameraFeaturesAtFrame:(long long)frame NS_SWIFT_NAME(cameraFeatures(atFrame:));
- (NSString*)applyCameraSelectionAtFrame:(long long)frame x0:(float)x0 y0:(float)y0 x1:(float)x1 y1:(float)y1 NS_SWIFT_NAME(applyCameraSelection(atFrame:x0:y0:x1:y1:));
- (NSString*)trackMask:(long long)layerId mask:(uint32_t)mask mode:(uint32_t)mode;
- (NSString*)layerMediaPath:(long long)layerId;
/// "Substituir mídia" (EngineMedia.cpp): vídeo ou foto novo na MESMA camada
/// (transform, keyframes, efeitos, máscaras e tempo ficam). Id ou −Errc.
- (long long)replaceLayer:(long long)layerId withVideo:(NSString*)path name:(NSString*)name;
- (long long)replaceLayer:(long long)layerId withVideo:(NSString*)path name:(NSString*)name verifyUpgrade:(BOOL)verifyUpgrade;
- (long long)replaceLayer:(long long)layerId withImageFile:(NSString*)path name:(NSString*)name;
/// Arquivo de origem da camada de vídeo/áudio/imagem ("" = nenhum).
- (NSString*)layerSourcePath:(long long)layerId;
/// Mídias de um `.aurea` fechado: 4 strings por mídia (gravado, legível, nome, tipo). nil = não abre.
- (nullable NSArray<NSString*>*)projectFileMedia:(NSString*)path;
/// Plugins instalados que um `.aurea` fechado usa: 3 strings por plugin (id, versão, pasta).
- (nullable NSArray<NSString*>*)projectFilePlugins:(NSString*)path NS_SWIFT_NAME(projectFilePlugins(_:));
// --- Armazenamento (0.5.2, EngineStorage.cpp; par do AureaEngine.kt) --------
// A regra de o que pode sair do disco é do motor. `roots` = pastas de mídia do
// app (as únicas apagáveis); `keep` = bibliotecas dentro delas (Media/Modelos).
/// Apagar projetos: a mídia que SÓ eles usam. Chame com os projetos ainda no disco.
/// Chaves: blocked (BOOL), bytes, unreadable, paths ([String]). nil = sem motor.
- (nullable NSDictionary<NSString*, id>*)mediaReleasePlanIn:(NSString*)projectsDirectory deleted:(NSArray<NSString*>*)deleted
    roots:(NSArray<NSString*>*)roots keep:(NSArray<NSString*>*)keep editorOpen:(BOOL)editorOpen
    NS_SWIFT_NAME(mediaReleasePlan(in:deleted:roots:keep:editorOpen:));
/// Tela de armazenamento. Chaves: blocked, usedBytes, usedFiles, orphanBytes, orphanFiles,
/// unreadable, orphans ([String]). `anyFile` = qualquer arquivo (varredura do tmp).
- (nullable NSDictionary<NSString*, id>*)mediaStorageScanIn:(NSString*)projectsDirectory roots:(NSArray<NSString*>*)roots
    keep:(NSArray<NSString*>*)keep minAgeSeconds:(int64_t)minAgeSeconds anyFile:(BOOL)anyFile
    NS_SWIFT_NAME(mediaStorageScan(in:roots:keep:minAgeSeconds:anyFile:));
/// Apaga só o que continua dentro de `roots` (e fora de `keep`): [bytes, arquivos, recusados].
- (NSArray<NSNumber*>*)removeManagedMedia:(NSArray<NSString*>*)paths roots:(NSArray<NSString*>*)roots
    keep:(NSArray<NSString*>*)keep NS_SWIFT_NAME(removeManagedMedia(_:roots:keep:));
/// "Limpar PreRender": NO = um PreRender está gravando agora.
- (BOOL)clearPreRenderCache NS_SWIFT_NAME(clearPreRenderCache());
// --- Quadros soltos de sequência (MediaStorage::plan_frame_folder) -----------
// A mesma seleção importada de novo acha a pasta pronta (nada é copiado); a
// cópia vai para uma `.parcial` que só vira a pasta depois de conferida.
/// Chave do conteúdo de um arquivo (MediaStorage): [hash (UInt64), bytes]. nil = ilegível.
+ (nullable NSArray<NSNumber*>*)contentKeyOfFile:(NSString*)path NS_SWIFT_NAME(contentKey(ofFile:));
// 1.2.5 Lixeira de projetos (project/ProjectTrash.hpp): só arquivos, sem motor
// ligado. Entrada = dicionário: id, directory, projectFile, originalPath,
// thumbnail, metaFile (vazios = sem), deletedAt, expiresAt (segundos), bytes.
/// Move o projeto (com as cópias, o sidecar e a miniatura) para a lixeira. nil = falhou.
+ (nullable NSDictionary<NSString*, id>*)trashMoveProject:(NSString*)project thumbs:(NSString*)thumbs trash:(NSString*)trash
    now:(int64_t)nowSeconds NS_SWIFT_NAME(trashMove(project:thumbs:trash:now:));
/// As entradas, a mais recente primeiro.
+ (NSArray<NSDictionary<NSString*, id>*>*)trashList:(NSString*)trash NS_SWIFT_NAME(trashList(_:));
/// Restaura (nome livre ao lado se outro já usa o nome): o `.aurea` restaurado. nil = falhou.
+ (nullable NSString*)trashRestore:(NSString*)trash entry:(NSString*)entryId thumbs:(NSString*)thumbs
    NS_SWIFT_NAME(trashRestore(_:entry:thumbs:));
/// Apaga a entrada de vez: bytes liberados; -1 = não era entrada.
+ (int64_t)trashRemove:(NSString*)trash entry:(NSString*)entryId NS_SWIFT_NAME(trashRemove(_:entry:));
/// Chaves: error (0 = ok), reuse (BOOL: a pasta pronta, nada a copiar), directory, staging
/// (a `.parcial` vazia onde copiar). nil = sem motor.
- (nullable NSDictionary<NSString*, id>*)planSequenceFrames:(NSArray<NSString*>*)names hashes:(NSArray<NSNumber*>*)hashes
    sizes:(NSArray<NSNumber*>*)sizes NS_SWIFT_NAME(planSequenceFrames(names:hashes:sizes:));
/// Depois da cópia. Chaves: error (0 = ok; erro = a cópia já saiu), reused (BOOL), directory.
- (nullable NSDictionary<NSString*, id>*)commitSequenceFrames:(NSString*)staging NS_SWIFT_NAME(commitSequenceFrames(_:));
/// Cancelou ou falhou no meio da cópia: a `.parcial` sai agora.
- (BOOL)discardSequenceFrames:(NSString*)staging NS_SWIFT_NAME(discardSequenceFrames(_:));
/// Arquivo do projeto (ProjectPackage.cpp): [erro (0 = ok), incluídas, puladas].
/// `media` = 3 strings por mídia (gravado, legível agora, nome).
/// `library` (1.2.0, F12): [fixado "1"/"0", favorito "1"/"0", tags...] — viaja no pacote.
+ (NSArray<NSNumber*>*)exportProjectPackage:(NSString*)projectPath to:(NSString*)outPath title:(NSString*)title
                                  appVersion:(NSString*)appVersion media:(NSArray<NSString*>*)media plugins:(NSArray<NSString*>*)plugins
                                     library:(NSArray<NSString*>*)library;
/// [erro (0 = ok), título, versão do app, religadas, ausentes, fixado, favorito, tags separadas
/// por "\n"] e, depois, 3 strings por plugin. Nunca sobrescreve `projectOut`.
+ (NSArray<NSString*>*)importProjectPackage:(NSString*)packagePath project:(NSString*)projectOut mediaDir:(NSString*)mediaDir;
+ (NSInteger)appendBackupProject:(NSString*)packagePath to:(NSString*)backupPath index:(NSInteger)index count:(NSInteger)count;
+ (NSArray<NSString*>*)restoreProjectBackup:(NSString*)backupPath projects:(NSString*)projectsDir media:(NSString*)mediaRoot batch:(NSString*)batch;
- (NSArray<NSDictionary<NSString*, id>*>*)parseSRT:(NSString*)srt;
- (BOOL)isFillerWord:(NSString*)word NS_SWIFT_NAME(isFillerWord(_:));
- (NSString*)createCaptions:(long long)layerId words:(NSArray<NSDictionary<NSString*, id>*>*)words options:(NSDictionary<NSString*, NSNumber*>*)options;
- (uint32_t)captionCount:(long long)layerId;
- (NSArray<NSDictionary<NSString*, id>*>* _Nullable)transcribeLocal:(long long)layerId model:(NSString*)model language:(NSString*)language translateEnglish:(BOOL)translateEnglish error:(NSError* _Nullable * _Nullable)error;
/// 1.2.0 Biblioteca de edits: a letra cantada da música (o modo de letra do Whisper local).
- (NSArray<NSDictionary<NSString*, id>*>* _Nullable)transcribeLyrics:(long long)layerId model:(NSString*)model language:(NSString*)language hint:(NSString*)hint error:(NSError* _Nullable * _Nullable)error;
/// 0.4.1 (legendas na nuvem): trechos WAV 16 kHz mono da camada em `dir`; linhas "início	fim	caminho".
- (NSString* _Nullable)exportSpeechChunks:(long long)layerId dir:(NSString*)dir error:(NSError* _Nullable * _Nullable)error;
- (int)captionProgress:(BOOL)cancel;
/// 1.0.8 Edição automática (Engine::auto_edit): relatório JSON ({"ok":…}); demora — chamar fora da thread principal.
- (NSString*)autoEdit:(long long)layer request:(NSString*)request;
/// Etapa × 100 + porcentagem (1000 = pronto); `cancel` pede para parar.
- (int)autoEditProgress:(BOOL)cancel;
/// 1.2.0 Biblioteca de edits (Engine::lyric_edit): o edit de letra sobre a música; relatório JSON ({"ok":…}).
- (NSString*)lyricEdit:(long long)layer request:(NSString*)request;
/// 01/2027 Modelos do editor (Engine::mockup_command): pedido e resposta em JSON ({"ok":…}).
- (NSString*)mockup:(NSString*)request;
/// Área Deep Light analisa uma mídia ou o quadro da composição (layer = 0).
- (NSString*)areaDeepLight:(long long)layer request:(NSString*)request;
- (int)areaDeepLightProgress:(BOOL)cancel;
/// 1.1.6 Cena 3D (IA): relevo + sujeito + câmera + luz em um toque (JSON). Vídeo analisa o recorte: fora da main.
- (NSString*)depthScene:(long long)layer request:(NSString*)request;
- (NSString*)captionTracks;
- (NSString*)saveCaptionBundle:(long long)layer name:(NSString*)name;
- (BOOL)applyCaptionBundle:(long long)layer data:(NSString*)data;
- (BOOL)editCaptionTrack:(long long)layer command:(NSString*)command;
- (long long)captionWordFrame:(long long)layer seconds:(double)seconds;
/// 0.5.3: as legendas da faixa como SRT (ou WebVTT), nos tempos da timeline; vazio = sem faixa.
- (NSString*)captionExport:(long long)layer vtt:(BOOL)vtt;
/// 0.4.6: opções da legenda em JSON (o bloco "caption" do preset), com fonte,
/// cores, contorno, fundo e sombra próprios. Vazio = gerou; senão, o erro.
- (NSString*)createCaptions:(long long)layerId words:(NSArray<NSDictionary<NSString*, id>*>*)words optionsJSON:(NSString*)json;
/// Opções da faixa de legendas da camada (ou da faixa feita da fala dela); vazio = sem faixa.
- (NSString*)captionOptions:(long long)layer;
/// Troca estilo/aparência/tamanho/altura da faixa pronta (um passo de desfazer).
- (BOOL)setCaptionOptions:(long long)layer json:(NSString*)json;
/// Modelos prontos: [{id, options, preview}].
- (NSString*)captionTemplates;
/// As opções com o modelo aplicado (estilo e aparência; fonte, posição e agrupamento ficam). Vazio = inválido.
- (NSString*)captionOptions:(NSString*)json withTemplate:(NSString*)templateId;
/// Aparência resolvida das opções (para desenhar a amostra).
- (NSString*)captionPreview:(NSString*)json;
- (void)removeCaptions:(long long)layerId;
- (NSArray<NSNumber*>*)trackCurve:(long long)layerId property:(uint32_t)property effect:(uint32_t)effect param:(uint32_t)param from:(int32_t)from to:(int32_t)to;
- (NSArray<NSNumber*>*)trackEasing:(long long)layerId property:(uint32_t)property effect:(uint32_t)effect param:(uint32_t)param time:(int32_t)time;
/// Pontos da curva LIVRE do trecho (6 números por ponto); [] = o trecho não é livre.
- (NSArray<NSNumber*>*)trackFreeEase:(long long)layerId property:(uint32_t)property effect:(uint32_t)effect param:(uint32_t)param time:(int32_t)time;
/// Grava a curva LIVRE do trecho (interpolação 16). Junta-se ao gesto aberto (um desfazer).
/// linkAxes = a curva é da propriedade (eixos irmãos com keyframe no mesmo instante).
- (BOOL)setTrackFreeEase:(long long)layerId property:(uint32_t)property effect:(uint32_t)effect param:(uint32_t)param time:(int32_t)time points:(NSArray<NSNumber*>*)points linkAxes:(BOOL)linkAxes;
/// action: 0 valor, 1 apagar, 2 mover, 3 interpolação, 4 inserir (cria a track se faltar).
- (void)editTrackKey:(long long)layerId property:(uint32_t)property effect:(uint32_t)effect param:(uint32_t)param time:(int32_t)time action:(uint32_t)action value:(float)value targetTime:(int32_t)targetTime interpolation:(uint32_t)interpolation handles:(NSArray<NSNumber*>*)handles;
- (NSDictionary<NSString*, id>*)expression:(long long)layerId property:(uint32_t)property effect:(uint32_t)effect param:(uint32_t)param;
- (NSString*)setExpression:(long long)layerId property:(uint32_t)property effect:(uint32_t)effect param:(uint32_t)param source:(NSString*)source;
- (void)enableExpression:(long long)layerId property:(uint32_t)property effect:(uint32_t)effect param:(uint32_t)param enabled:(BOOL)enabled;
- (NSDictionary<NSString*, id>*)setExpressions:(long long)layerId tracks:(NSArray<NSNumber*>*)tracks source:(NSString*)source NS_SWIFT_NAME(setExpressions(_:tracks:source:));
- (BOOL)enableExpressions:(long long)layerId tracks:(NSArray<NSNumber*>*)tracks enabled:(BOOL)enabled NS_SWIFT_NAME(enableExpressions(_:tracks:enabled:));
- (NSDictionary<NSString*, id>*)checkExpressionSyntax:(NSString*)source NS_SWIFT_NAME(checkExpressionSyntax(_:));
- (NSArray<NSNumber*>*)timeRemap:(long long)layerId;
- (double)timeRemapCurrentSource:(int64_t)layerId NS_SWIFT_NAME(timeRemapCurrentSource(_:));
- (int32_t)editTimeRemap:(long long)layerId index:(int32_t)index time:(int64_t)time value:(float)value interpolation:(int32_t)interpolation;
- (BOOL)setTimeRemapValue:(long long)layerId time:(int64_t)time value:(float)value;
- (void)removeTimeRemap:(long long)layerId index:(uint32_t)index;
/// Gráfico de velocidade (`query_speed_curve`): cabeçalho de 8, amostras e chaves (tempo, ×, interpolação).
- (NSArray<NSNumber*>*)speedCurve:(long long)layerId samples:(uint32_t)samples;
/// Curva pronta: 0 plana, 1 montagem, 2 herói, 3 bala, 4 entrada rápida, 5 saída rápida, 6 pulo, 7 suavizar, 8 tirar.
- (BOOL)applySpeedCurve:(uint32_t)preset forLayer:(long long)layerId;
- (int32_t)editSpeedKey:(long long)layerId index:(int32_t)index time:(int64_t)time speed:(float)speed interpolation:(int32_t)interpolation;
- (BOOL)removeSpeedKey:(long long)layerId index:(uint32_t)index;
/// Câmeras do arquivo do modelo 3D (glTF/FBX); a importação já as põe na timeline.
- (uint32_t)modelCameraCount:(long long)layerId;
/// Pose do rig 3D (0.1.8): ossos (10 floats por osso, ver Engine::query_model_bones),
/// giro pelo dedo (trackball), keyframe (node −1 = todos) e reset.
- (NSArray<NSNumber*>*)modelBones:(long long)layerId;
- (BOOL)dragBone:(long long)layerId node:(int32_t)node dx:(float)dx dy:(float)dy twist:(float)twist continuing:(BOOL)continuing;
- (int32_t)toggleBoneKey:(long long)layerId node:(int32_t)node;
- (BOOL)resetBonePose:(long long)layerId node:(int32_t)node;
/// Esqueleto 3D (0.4.5) — Engine::query_bone_gizmo e família (EngineRigSkeleton.cpp). Par do Android: AureaEngine.kt.
/// Anéis do osso (21 floats: junta na tela, na frente, U/V (x, y, z) por eixo local); vazio = sem osso.
- (NSArray<NSNumber*>*)boneGizmo:(long long)layerId node:(int32_t)node radius:(float)radius NS_SWIFT_NAME(boneGizmo(_:node:radius:));
/// Dedo no anel `axis` (0..2 eixo local, 3 = em volta do olhar), px da composição. Um desfazer por gesto.
- (BOOL)dragBoneRing:(long long)layerId node:(int32_t)node axis:(int32_t)axis x0:(float)x0 y0:(float)y0 x1:(float)x1 y1:(float)y1 radius:(float)radius continuing:(BOOL)continuing NS_SWIFT_NAME(dragBoneRing(_:node:axis:x0:y0:x1:y1:radius:continuing:));
/// Rotações em lote, 4 números por osso {nó, X, Y, Z °}: um passo de desfazer.
- (BOOL)setBoneRotations:(long long)layerId values:(NSArray<NSNumber*>*)values continuing:(BOOL)continuing NS_SWIFT_NAME(setBoneRotations(_:values:continuing:));
- (int32_t)boneMirrorPartner:(long long)layerId node:(int32_t)node NS_SWIFT_NAME(boneMirrorPartner(_:node:));
/// node ≥ 0: o osso espelhado no par; −1: troca os lados da pose inteira.
- (BOOL)mirrorBonePose:(long long)layerId node:(int32_t)node NS_SWIFT_NAME(mirrorBonePose(_:node:));
/// IK simples: a ponta anda (dx, dy) px e os dois ossos acima seguem.
- (BOOL)dragBoneIk:(long long)layerId node:(int32_t)node dx:(float)dx dy:(float)dy continuing:(BOOL)continuing NS_SWIFT_NAME(dragBoneIk(_:node:dx:dy:continuing:));
/// AutoRig 3D (0.3.6 BETA) — Engine::humanoid_* / autorig_* (rig/AutoRig.hpp).
/// 0 sem esqueleto, 1 esqueleto não humanoide, 2 rig compatível, 3 AutoRig.
- (int32_t)humanoidStatus:(long long)layerId NS_SWIFT_NAME(humanoidStatus(_:));
- (BOOL)autoRigStart:(long long)layerId NS_SWIFT_NAME(autoRigStart(_:));
/// [estado (0 parado, 1 processando, 2 pronto, 3 falhou, 4 cancelado), progresso 0..1, erro].
- (NSArray<NSNumber*>*)autoRigProgress;
- (void)autoRigCancel;
/// 8 floats por osso canônico (Engine::query_humanoid_joints).
- (NSArray<NSNumber*>*)humanoidJoints:(long long)layerId NS_SWIFT_NAME(humanoidJoints(_:));
- (BOOL)humanoidMoveJoint:(long long)layerId bone:(int32_t)bone x:(float)x y:(float)y NS_SWIFT_NAME(humanoidMoveJoint(_:bone:x:y:));
- (BOOL)humanoidAssignBone:(long long)layerId bone:(int32_t)bone node:(int32_t)node NS_SWIFT_NAME(humanoidAssignBone(_:bone:node:));
- (NSString*)modelNodeName:(long long)layerId node:(int32_t)node NS_SWIFT_NAME(modelNodeName(_:node:));
/// 0.5.2 "Prender a um osso": os ossos do modelo onde uma camada pode ser presa.
- (NSArray<NSNumber*>*)modelAttachBones:(long long)modelId NS_SWIFT_NAME(modelAttachBones(_:));
/// Prende a camada à junta `node` do modelo (−1 = solta do osso). Um passo de desfazer.
- (BOOL)setLayerParentBone:(long long)layerId model:(long long)modelId node:(int32_t)node NS_SWIFT_NAME(setLayerParentBone(_:model:node:));
- (int32_t)layerParentBone:(long long)layerId NS_SWIFT_NAME(layerParentBone(_:));
- (BOOL)dragBoneTranslate:(long long)layerId node:(int32_t)node dx:(float)dx dy:(float)dy continuing:(BOOL)continuing NS_SWIFT_NAME(dragBoneTranslate(_:node:dx:dy:continuing:));
- (BOOL)humanoidSetIk:(long long)layerId limb:(int32_t)limb on:(BOOL)on NS_SWIFT_NAME(humanoidSetIk(_:limb:on:));
/// 7 floats por membro (Engine::query_humanoid_ik).
- (NSArray<NSNumber*>*)humanoidIk:(long long)layerId NS_SWIFT_NAME(humanoidIk(_:));
- (BOOL)dragHumanoidIk:(long long)layerId limb:(int32_t)limb pole:(BOOL)pole dx:(float)dx dy:(float)dy continuing:(BOOL)continuing NS_SWIFT_NAME(dragHumanoidIk(_:limb:pole:dx:dy:continuing:));
- (int32_t)toggleHumanoidIkKey:(long long)layerId limb:(int32_t)limb NS_SWIFT_NAME(toggleHumanoidIkKey(_:limb:));
/// Motion Capture (0.3.6 BETA) — Engine::mocap_* (rig/Mocap.hpp). Quadros em
/// NSData de floats: 134 por quadro (tempo, tem 3D, 33 × x, y, z, confiança).
- (int32_t)mocapBegin:(long long)layerId NS_SWIFT_NAME(mocapBegin(_:));
- (BOOL)mocapPushFrames:(NSData*)data frames:(int32_t)frames aspect:(float)aspect NS_SWIFT_NAME(mocapPushFrames(_:frames:aspect:));
/// Bloqueia (chame fora da main): [intensidade, suavização, velocidade, giro°, chão, foot lock, IK mãos, quadril].
- (BOOL)mocapAnalyze:(NSArray<NSNumber*>*)params NS_SWIFT_NAME(mocapAnalyze(_:));
- (void)mocapCancel;
- (float)mocapProgress;
/// 12 floats: quadros, duração, 3D, aviso, incerteza ×6, pé preso, interpolado.
- (NSArray<NSNumber*>*)mocapReport;
- (BOOL)mocapPreview:(BOOL)on NS_SWIFT_NAME(mocapPreview(_:));
- (int32_t)mocapApply;
- (void)mocapEnd;
- (uint32_t)addModelCameras:(long long)layerId;
- (long long)addVector:(uint32_t)preset;
- (NSArray<NSDictionary<NSString*, id>*>*)vectorGroups:(long long)layerId;
- (NSDictionary<NSString*, id>*)vectorTree:(long long)layerId;
- (NSArray<NSDictionary<NSString*, id>*>*)precompControls:(long long)group;
- (NSArray<NSDictionary<NSString*, id>*>*)exportSourceIssues;
- (NSArray<NSNumber*>*)reportedLayerRoute:(long long)comp layer:(long long)layer;
- (BOOL)editPrecompControl:(long long)group target:(long long)target kind:(uint32_t)kind operation:(uint32_t)operation
    text:(NSString*)text rgba:(NSArray<NSNumber*>*)rgba;
- (BOOL)moveVectorTreeItem:(long long)layerId group:(NSArray<NSNumber*>*)path from:(uint32_t)from to:(uint32_t)to;
- (BOOL)editVectorGroup:(long long)layerId group:(uint32_t)group field:(uint32_t)field values:(NSArray<NSNumber*>*)values;
- (BOOL)renameVectorGroup:(long long)layerId group:(uint32_t)group name:(NSString*)name;
- (int32_t)addVectorGroup:(long long)layerId kind:(uint32_t)kind;
- (BOOL)removeVectorGroup:(long long)layerId group:(uint32_t)group;
- (int32_t)addVectorPath:(long long)layerId group:(uint32_t)group kind:(uint32_t)kind;
- (BOOL)removeVectorPath:(long long)layerId group:(uint32_t)group path:(uint32_t)path;
- (NSArray<NSNumber*>*)vectorPath:(long long)layerId group:(uint32_t)group path:(uint32_t)path;
/// Pontos do vetor 3D no palco (Engine::vector_path_stage_points): [nº, 3D, fechado] + 9 por ponto
/// (x, y, visível; entrada; saída) em px da composição. Par do `vectorPathStagePoints` do AureaEngine.kt.
- (NSArray<NSNumber*>*)vectorPathStagePoints:(long long)layerId group:(uint32_t)group path:(uint32_t)path
    NS_SWIFT_NAME(vectorPathStagePoints(_:group:path:));
/// Composição → grupo pelo plano da camada (raio × plano). Vazio = de lado ou atrás da câmera.
- (NSArray<NSNumber*>*)vectorPathUnproject:(long long)layerId group:(uint32_t)group x:(float)x y:(float)y
    NS_SWIFT_NAME(vectorPathUnproject(_:group:x:y:));
/// Arrasto no palco (kind 0 pontos, 1 alça de entrada, 2 de saída) de from a to (px da composição) no
/// plano da camada; locks: bit0 ângulo, bit1 comprimento. −1 = recusado. Par do `dragVectorPathOnStage`.
- (int32_t)dragVectorPathOnStage:(long long)layerId group:(uint32_t)group path:(uint32_t)path kind:(uint32_t)kind
                          points:(NSArray<NSNumber*>*)points fromX:(float)fromX fromY:(float)fromY toX:(float)toX toY:(float)toY
                           locks:(uint32_t)locks continuing:(BOOL)continuing
    NS_SWIFT_NAME(dragVectorPathOnStage(_:group:path:kind:points:fromX:fromY:toX:toY:locks:continuing:));
- (BOOL)setVectorPath:(long long)layerId group:(uint32_t)group path:(uint32_t)path values:(NSArray<NSNumber*>*)values continuing:(BOOL)continuing;
- (BOOL)keyVectorPath:(long long)layerId group:(uint32_t)group path:(uint32_t)path;
- (BOOL)makeVectorPathEditable:(long long)layerId group:(uint32_t)group path:(uint32_t)path NS_SWIFT_NAME(makeVectorPathEditable(_:group:path:));
/// Bugs 0.3.4 (bug 11): "Converter em contorno" — forma viva vira camada vetorial (EngineOmegaOutline.cpp).
- (BOOL)convertShapeToOutline:(long long)layerId NS_SWIFT_NAME(convertShapeToOutline(_:));
- (BOOL)toggleVectorPathKey:(long long)layerId group:(uint32_t)group path:(uint32_t)path NS_SWIFT_NAME(toggleVectorPathKey(_:group:path:));
/// 0.5.0: keyframe só dos pontos escolhidos da máscara, no cabeçote.
- (BOOL)toggleMaskPathPointsKey:(long long)layerId mask:(uint32_t)mask points:(NSArray<NSNumber*>*)points NS_SWIFT_NAME(toggleMaskPathPointsKey(_:mask:points:));
/// 0.5.0: keyframe só dos pontos escolhidos, no cabeçote.
- (BOOL)toggleVectorPathPointsKey:(long long)layerId group:(uint32_t)group path:(uint32_t)path points:(NSArray<NSNumber*>*)points NS_SWIFT_NAME(toggleVectorPathPointsKey(_:group:path:points:));
- (BOOL)setVectorParam:(long long)layerId group:(uint32_t)group param:(uint32_t)param value:(float)value;
- (BOOL)keyVectorParam:(long long)layerId group:(uint32_t)group param:(uint32_t)param;
- (BOOL)toggleVectorParamKey:(long long)layerId group:(uint32_t)group param:(uint32_t)param NS_SWIFT_NAME(toggleVectorParamKey(_:group:param:));
/// Operadores de caminho do grupo (AE shape operators; Engine::add_vector_modifier e companhia).
/// Os valores vão por setVectorParam/toggleVectorParamKey com o id 0x10000 + operador × 16 + parâmetro;
/// vectorGroups traz "modifiers" (por operador: tipo, ligado, bits animados, bits com keyframe, 16 valores).
- (int32_t)addVectorModifier:(long long)layerId group:(uint32_t)group type:(uint32_t)type NS_SWIFT_NAME(addVectorModifier(_:group:type:));
- (BOOL)removeVectorModifier:(long long)layerId group:(uint32_t)group index:(uint32_t)index NS_SWIFT_NAME(removeVectorModifier(_:group:index:));
- (BOOL)moveVectorModifier:(long long)layerId group:(uint32_t)group from:(uint32_t)from to:(uint32_t)to NS_SWIFT_NAME(moveVectorModifier(_:group:from:to:));
- (BOOL)setVectorModifierEnabled:(long long)layerId group:(uint32_t)group index:(uint32_t)index enabled:(BOOL)enabled NS_SWIFT_NAME(setVectorModifierEnabled(_:group:index:enabled:));
- (long long)addFreehand:(long long)layerId points:(NSArray<NSNumber*>*)points error:(float)error;
// --- Omega conteúdo (área 06; Engine::add_drawing_* e companhia) ---------------
/// Camada de desenho vazia. Id ou −código.
- (long long)addDrawingLayer NS_SWIFT_NAME(addDrawingLayer());
/// Traço do editor de desenho (tool: 0 caneta, 1 pincel, 2 preencher, 3 borracha);
/// `points` = x, y (px da composição) e pressão intercalados; `layerId` 0 cria a camada.
- (long long)addDrawingStroke:(long long)layerId tool:(uint32_t)tool color:(NSArray<NSNumber*>*)rgba width:(float)width
                       points:(NSArray<NSNumber*>*)points NS_SWIFT_NAME(addDrawingStroke(_:tool:color:width:points:));
/// Bits: 1 vetorial, 2 desenho.
- (uint32_t)vectorLayerFlags:(long long)layerId NS_SWIFT_NAME(vectorLayerFlags(_:));
/// Operação de ponto (Engine::PathOp) no espaço do grupo. Índice escolhido ou −1.
/// As mesmas operações de ponto no caminho da máscara (espaço da camada). Par do `editMaskPath` do AureaEngine.kt.
- (int32_t)editMaskPath:(long long)layerId mask:(uint32_t)mask op:(uint32_t)op
                    args:(NSArray<NSNumber*>*)args continuing:(BOOL)continuing NS_SWIFT_NAME(editMaskPath(_:mask:op:args:continuing:));
- (int32_t)editVectorPath:(long long)layerId group:(uint32_t)group path:(uint32_t)path op:(uint32_t)op
                     args:(NSArray<NSNumber*>*)args continuing:(BOOL)continuing NS_SWIFT_NAME(editVectorPath(_:group:path:op:args:continuing:));
/// Alça de largura da caixa de texto (dx, dy em px da composição).
- (BOOL)dragTextBoxWidth:(long long)layerId dx:(float)dx dy:(float)dy continuing:(BOOL)continuing NS_SWIFT_NAME(dragTextBoxWidth(_:dx:dy:continuing:));
/// Alça de tamanho da forma (0..7): du/dv = passo em px da forma.
/// 0.5.0: alças dos parâmetros da forma, 6 floats cada (x, y, parâmetro, estilo, empurrão X/Y).
- (NSArray<NSNumber*>*)shapeParamHandles:(long long)layerId NS_SWIFT_NAME(shapeParamHandles(_:));
/// 0.5.0: leva a alça do parâmetro ao ponto (x, y), em px da forma, origem no centro.
- (BOOL)dragShapeParamHandle:(long long)layerId param:(uint32_t)param x:(float)x y:(float)y continuing:(BOOL)continuing NS_SWIFT_NAME(dragShapeParamHandle(_:param:x:y:continuing:));
- (BOOL)resizeShapeHandle:(long long)layerId handle:(uint32_t)handle du:(float)du dv:(float)dv keepRatio:(BOOL)keepRatio
               fromCenter:(BOOL)fromCenter continuing:(BOOL)continuing NS_SWIFT_NAME(resizeShapeHandle(_:handle:du:dv:keepRatio:fromCenter:continuing:));
/// Apaga uma fonte importada (arquivo + lista); os textos voltam à fonte padrão.
- (BOOL)removeImportedFont:(NSString*)path NS_SWIFT_NAME(removeImportedFont(_:));
/// Apaga todos os keyframes de forma do contorno; a forma do cabeçote fica parada (um passo de desfazer).
- (BOOL)clearVectorPathKeys:(long long)layerId group:(uint32_t)group path:(uint32_t)path NS_SWIFT_NAME(clearVectorPathKeys(_:group:path:));
- (long long)importSVG:(NSString*)text name:(NSString*)name;
- (long long)importPSD:(NSString*)path name:(NSString*)name;
/// GIF animado (0.2.7, AureaEngine.kt `importGif`): os quadros numa pré-composição em loop. Id ou −código.
- (long long)importGIF:(NSString*)path name:(NSString*)name;
/// 1.2.5 WebP animado (ImageIO): a mesma pré-composição em loop do GIF. Id ou −código;
/// −6 (NotSupported) = imagem parada: importe como imagem comum.
- (long long)importAnimatedImage:(NSString*)path name:(NSString*)name;
- (NSString*)foregroundModelDirectory;
- (long long)createGrid:(NSArray<NSNumber*>*)layers;
// Omega grid (0.3.5): a grade "controlada por" um nulo (AureaEngine.kt `setGridControlNull` e família).
/// A camada é a controladora de uma grade?
- (BOOL)isGridController:(long long)layerId;
/// O nulo que controla a grade (0 = nenhum).
- (long long)gridControlNull:(long long)gridId;
/// Vincula (0 = desvincular). 0 = ok, 1 não é grade, 2 não é nulo, 3 fecharia um ciclo, 4 bloqueada, 5 falhou.
- (int)setGridControlNull:(long long)gridId nullId:(long long)nullId;
/// Nulo 3D novo no centro da grade, já vinculado. Id ou −código.
- (long long)createGridControlNull:(long long)gridId name:(NSString*)name;
- (NSArray<NSNumber*>*)textPath:(long long)layerId;
- (BOOL)setTextPath:(long long)layerId target:(long long)target offset:(float)offset perpendicular:(BOOL)perpendicular reversed:(BOOL)reversed;
/// Texto no caminho completo (0.2.7, AureaEngine.kt `queryTextPath`): [guia, margem inicial,
/// perpendicular, invertido, máscara (-1 = usa a guia), margem final, forçar alinhamento]; vazio = sem texto.
- (NSArray<NSNumber*>*)textPathOptions:(long long)layerId;
- (BOOL)setTextPathOptions:(long long)layerId target:(long long)target mask:(int32_t)mask firstMargin:(float)firstMargin
                lastMargin:(float)lastMargin perpendicular:(BOOL)perpendicular reversed:(BOOL)reversed forceAlign:(BOOL)forceAlign;
- (BOOL)setTextSpan:(long long)layerId start:(uint32_t)start end:(uint32_t)end color:(NSArray<NSNumber*>*)color weight:(uint32_t)weight scale:(float)scale;
- (BOOL)clearTextSpans:(long long)layerId start:(uint32_t)start end:(uint32_t)end;
- (BOOL)setText3DColor:(long long)layerId region:(uint32_t)region values:(NSArray<NSNumber*>*)values;
- (BOOL)applyText3DPreset:(long long)layerId preset:(uint32_t)preset;
/// 0.5.4 Cartoon: contorno no cabeçote [largura px, R, G, B sRGB, ◆ largura, ◆ cor] (◆: 0 não,
/// 1 animada, 2 keyframe aqui). Vazio = não é texto Cartoon (Engine::query_text3d_outline).
- (NSArray<NSNumber*>*)text3DOutline:(long long)layerId;
/// `param` 0 largura (px da composição), 1..3 cor sRGB: com ◆ na trilha, o keyframe no cabeçote.
- (BOOL)setText3DOutline:(long long)layerId param:(uint32_t)param value:(float)value;
/// ◆ da largura (0) ou da cor (1) do contorno.
- (BOOL)toggleText3DOutlineKey:(long long)layerId group:(uint32_t)group;
/// Material do texto 3D com keyframe (Engine::query_text3d_material_keys): [0..5] ◆ de cada linha
/// (cor, metal, rugosidade, rugosidade da lateral, cor do chanfro, metal do chanfro — 0 não,
/// 1 animada, 2 aqui), [6..8] cor sRGB, [9] metal, [10] rugosidade, [11] rugosidade da lateral,
/// [12..14] cor do chanfro, [15] metal do chanfro, no cabeçote. Vazio = não é texto 3D (ou é Cartoon).
- (NSArray<NSNumber*>*)text3DMaterialKeys:(long long)layerId;
/// ◆ de uma linha do material do texto 3D (a ordem acima). Um desfazer.
- (BOOL)toggleText3DMaterialKey:(long long)layerId row:(uint32_t)row;
/// Luz do objeto com keyframe (Engine::query_object_light): [luz e reflexo, giro °, exposição,
/// altura °] no cabeçote e o ◆ de cada um [4..7] (0 não, 1 animado, 2 aqui). Vazio = não é objeto 3D.
- (NSArray<NSNumber*>*)objectLight:(long long)layerId;
/// `param` 0 luz e reflexo, 1 giro °, 2 exposição, 3 altura °: com ◆ na trilha, o keyframe no cabeçote.
- (BOOL)setObjectLight:(long long)layerId param:(uint32_t)param value:(float)value;
/// ◆ de um canal da luz do objeto. Um desfazer.
- (BOOL)toggleObjectLightKey:(long long)layerId param:(uint32_t)param;
/// Animação de texto 3D: 3 modos (entrada, saída, loop) × 5 floats — preset (−1
/// nenhum), unidade (1 letra, 2 palavra, 3 linha), duração (s), atraso (ms),
/// unidades do texto. Vazio = a camada não é texto 3D.
- (NSArray<NSNumber*>*)text3DAnim:(long long)layerId;
/// Um toque aplica o preset no modo (preset < 0 remove); as letras viram nós próprios.
- (BOOL)applyText3DAnim:(long long)layerId preset:(int32_t)preset mode:(uint32_t)mode unit:(uint32_t)unit
               duration:(float)duration stagger:(float)stagger;
- (NSArray<NSNumber*>*)modelShadows:(long long)layerId;
- (BOOL)modelUnlitColors:(long long)layerId;
- (BOOL)setModelUnlitColors:(long long)layerId enabled:(BOOL)enabled;
- (BOOL)setModelShadows:(long long)layerId cast:(BOOL)cast receive:(BOOL)receive;
/// Mostrar interior (dupla face) do objeto 3D: 1 mostra, 0 não, −1 não é objeto 3D.
- (int32_t)modelInterior:(long long)layerId;
/// Liga/desliga o interior (um passo de desfazer).
- (BOOL)setModelInterior:(long long)layerId on:(BOOL)on;
/// Miniatura (bola de estúdio) do material `material` do objeto 3D, `size` ×
/// `size` em RGBA8 sRGB com alfa reto. Pode ser chamada fora da main thread.
- (nullable NSData*)materialPreview:(long long)layerId material:(uint32_t)material size:(uint32_t)size;
/// A bola de um material pronto do texto 3D (0..6), no mesmo formato.
- (nullable NSData*)text3DPresetPreview:(uint32_t)preset size:(uint32_t)size;
/// Cartão de uma opção do painel Ambiente 3D (0 pronto, 1 luz, 2 chão), RGBA8 width×height.
- (nullable NSData*)sceneCardPreview:(uint32_t)kind index:(uint32_t)index width:(uint32_t)width height:(uint32_t)height;
/// PAINEL DO MODELO 3D (EngineModelPanel.cpp; par do AureaEngine.kt). Clipe de animação
/// do arquivo: −1 = pose parada; nomes vazios = a UI numera.
- (NSArray<NSString*>*)modelAnimationClips:(long long)layerId;
- (int32_t)modelAnimationClip:(long long)layerId;
- (BOOL)setModelAnimationClip:(long long)layerId clip:(int32_t)clip;
/// Animação: `param` 0 Evolução (0..1; negativo = toca sozinho), 1 Repetir (0/1), 2 Velocidade
/// (com ◆, vira o keyframe no cabeçote); v76: 3 Começar em (0..1), 4 De trás para frente, 5 Ida e volta.
- (BOOL)setModelAnimationParam:(long long)layerId param:(uint32_t)param value:(float)value;
/// ◆ da Evolução no cabeçote (liga/desliga), um passo de desfazer.
- (BOOL)toggleModelAnimationKey:(long long)layerId;
/// v76: ◆ de um parâmetro da Animação (0 Evolução, 2 Velocidade), um passo de desfazer.
- (BOOL)toggleModelAnimationParamKey:(long long)layerId param:(uint32_t)param;
/// [clipe, duração s, evolução parada (−1), evolução no cabeçote, repetir, velocidade,
/// tem keyframe, keyframe aqui, (v76) começar em, de trás para frente, ida e volta,
/// velocidade tem keyframe, keyframe de velocidade aqui, velocidade no cabeçote];
/// vazio = não é modelo 3D.
- (NSArray<NSNumber*>*)modelAnimation:(long long)layerId;
/// v76: posição do modelo — 0 assentar no chão, 1 centralizar, 2 ajustar à tela (um passo de desfazer).
- (BOOL)placeModelLayer:(long long)layerId mode:(uint32_t)mode;
- (BOOL)resetLayerPosition:(long long)layerId;
/// v76: emissão do material no cabeçote {R, G, B lineares, força}; `UInt32.max` = o modelo inteiro.
- (NSArray<NSNumber*>*)materialEmission:(long long)layerId material:(uint32_t)material;
/// Visual do modelo inteiro: 0 Original, 1 Plástico, 2 Fosco, 3 Metal, 4 Cromo, 5 Ouro, 6 Vidro, 7 Neon (v76).
- (BOOL)applyModelMaterialPreset:(long long)layerId preset:(uint32_t)preset;
/// O visual que o modelo mostra (−1 = ajustado à mão).
- (int32_t)modelMaterialPreset:(long long)layerId;
/// Os mesmos visuais numa parte só (`UInt32.max` = o objeto inteiro); 18.. = a biblioteca de materiais realistas.
- (BOOL)applyModelMaterialPreset:(long long)layerId preset:(uint32_t)preset material:(uint32_t)material;
- (int32_t)modelMaterialPreset:(long long)layerId material:(uint32_t)material;
/// Material avançado no cabeçote (Engine::query_material_lobes): 20 valores, 20 estados de ◆ (0/1/2) e o desenho em uso.
- (NSArray<NSNumber*>*)materialLobes:(long long)layerId material:(uint32_t)material;
/// A bola do visual `preset` neste modelo (RGBA8 sRGB, alfa reto). Fora da main thread.
- (nullable NSData*)modelMaterialPresetPreview:(long long)layerId preset:(uint32_t)preset size:(uint32_t)size;
/// ◆ dos canais `paramMask` (bits R, G, B, opacidade, metal, rugosidade; v76: 6..8 cor da emissão,
/// 9 força da emissão) do material
/// (`UInt32.max` = o modelo inteiro), num passo de desfazer.
- (BOOL)toggleMaterialKeys:(long long)layerId material:(uint32_t)material paramMask:(uint32_t)paramMask;
/// 0.3.6 Textura do material (EngineMedia.cpp): cobre o material com uma imagem
/// (arquivo) ou com uma camada da composição; cada troca é um passo de desfazer.
- (BOOL)setMaterialTextureImage:(long long)layerId material:(uint32_t)material path:(NSString*)path;
- (BOOL)setMaterialTextureLayer:(long long)layerId material:(uint32_t)material source:(long long)source;
- (BOOL)clearMaterialTexture:(long long)layerId material:(uint32_t)material;
/// @{@"kind": 0 nada / 1 imagem / 2 camada, @"ref": asset ou camada, @"name": nome}.
- (NSDictionary<NSString*, id>*)materialTexture:(long long)layerId material:(uint32_t)material;
/// As camadas que podem cobrir um material deste objeto (de cima para baixo).
- (NSArray<NSNumber*>*)materialTextureLayers:(long long)layerId;
- (int64_t)removeGaps;
/// 0/1 trim absoluto, 2 slip, 3/4 roll, 5 slide; 6 move ao quadro absoluto.
- (BOOL)editClipTime:(long long)layerId operation:(uint32_t)operation amount:(int64_t)amount previous:(long long)previous next:(long long)next;
- (uint32_t)queryClipTimeActions:(long long)layerId frame:(int64_t)frame;
/// Omega timeline (área 03, P1-8): alça de velocidade — estica a camada para
/// [start, end) mantendo o trecho da fonte (Engine::stretch_layer_span).
- (BOOL)stretchLayerSpan:(long long)layerId start:(int64_t)start end:(int64_t)end NS_SWIFT_NAME(stretchLayerSpan(_:start:end:));
/// Omega painel: (área 04) painel da camada — Engine::query_layer_panel (bits
/// iguais aos do Android: `LayerPanelBits`), mover/retempo no cabeçote e a
/// velocidade constante em qualquer tipo (reescala a animação da camada).
- (uint32_t)queryLayerPanel:(long long)layerId frame:(int64_t)frame NS_SWIFT_NAME(queryLayerPanel(_:frame:));
- (BOOL)moveLayerToPlayhead:(long long)layerId frame:(int64_t)frame alignEnd:(BOOL)alignEnd NS_SWIFT_NAME(moveLayerToPlayhead(_:frame:alignEnd:));
- (BOOL)retimeLayerToPlayhead:(long long)layerId edge:(uint32_t)edge frame:(int64_t)frame NS_SWIFT_NAME(retimeLayerToPlayhead(_:edge:frame:));
- (BOOL)setLayerSpeedBaked:(long long)layerId speed:(float)speed NS_SWIFT_NAME(setLayerSpeedBaked(_:speed:));
- (BOOL)trimComposition:(int64_t)frame;
/// Abaixa a música enquanto a voz fala (keyframes de volume, um desfazer). Falas achadas ou −Errc. Decodifica: fora da main.
- (long long)duckAudio:(long long)music voice:(long long)voice amountDb:(float)amount sensitivity:(float)sensitivity
                 down:(float)down up:(float)up NS_SWIFT_NAME(duckAudio(_:voice:amountDb:sensitivity:down:up:));
/// Remover ruído e melhorar voz (0..1; 0 e 0 = original). WAV em `folder`. 0 ou o Errc. Demora: fora da main.
- (int)cleanLayerAudio:(long long)layerId denoise:(float)denoise voice:(float)voice folder:(NSString*)folder NS_SWIFT_NAME(cleanLayerAudio(_:denoise:voice:folder:));
/// Voz e instrumental em duas camadas no lugar do som da camada. 0 ou o Errc. Demora: fora da main.
- (int)splitLayerVoice:(long long)layerId folder:(NSString*)folder voiceName:(NSString*)voiceName musicName:(NSString*)musicName NS_SWIFT_NAME(splitLayerVoice(_:folder:voiceName:musicName:));
/// 0..1 da limpeza em andamento (−1 = nenhuma); `cancel` pede para parar.
- (float)audioCleanProgress:(BOOL)cancel NS_SWIFT_NAME(audioCleanProgress(_:));
/// [ruído, voz, 1 se a camada saiu do trecho limpo]; vazio = sem som.
- (NSArray<NSNumber*>*)audioCleanState:(long long)layerId NS_SWIFT_NAME(audioCleanState(_:));
/// O som do projeto num WAV estéreo de 48 kHz e 16 bits. 0 ou o Errc. Demora: fora da main.
- (int)exportAudioFile:(NSString*)path NS_SWIFT_NAME(exportAudioFile(_:));
- (long long)detectBeatsForLayer:(long long)layerId bpm:(double*)bpm NS_SWIFT_NAME(detectBeats(forLayer:bpm:));
/// [enabled, shutterAngle, shutterPhase, samples, adaptiveLimit, previewSamples, vectorBlur].
- (NSArray<NSNumber*>*)motionBlurSettings;
/// 0.3.2 motion blur 3D: YES = rápido (vetores de movimento), NO = alta qualidade (amostras). Desfazível.
- (BOOL)setMotionBlurVector:(BOOL)on NS_SWIFT_NAME(setMotionBlurVector(_:));
- (void)setMotionBlurSettings:(BOOL)enabled shutter:(float)shutter;
- (BOOL)setMotionBlurSettings:(BOOL)enabled shutter:(float)shutter phase:(float)phase
                      samples:(uint32_t)samples adaptiveLimit:(uint32_t)adaptiveLimit;
- (nullable NSDictionary<NSString*, id>*)composition;
- (NSArray<NSDictionary<NSString*, id>*>*)effectCatalog;
- (NSArray<NSDictionary<NSString*, id>*>*)effectsForLayer:(long long)layerId;
/// 1.2.2: efeito AUSENTE da pilha (`known` falso; o nome é o id dele):
/// 0 não está ausente, 1 efeito do Aurea (só Remover), 2 plugin não instalado
/// (Remover ou Instalar). Regra do motor (Engine::missing_effect_source), igual no Android.
- (uint32_t)missingEffectSource:(long long)layerId effectId:(uint32_t)effectId;
- (NSArray<NSDictionary<NSString*, id>*>*)effectParamsForLayer:(long long)layerId effectId:(uint32_t)effectId;
/// Metadados built-in versionados de propriedades 3D; leituras/escritas continuam nas APIs atuais.
- (NSString*)builtinPropertySchemaJSON NS_SWIFT_NAME(builtinPropertySchemaJSON());

// --- Plugins de efeito (docs/plugins/README.md) -----------------------------
// Um plugin acrescenta um efeito à categoria "Plugins" do catálogo (chave
// `plugin.<id>`). A pasta é Documents/Plugins (ligada no startWithDevice:).
// Instalar compila os shaders e desenha um quadro de teste: chamar FORA da
// main thread.

/// Instala um `.aureaplugin` (ZIP com plugin.json) ou um `.fs` (ISF 2.0) do
/// caminho no sandbox. Devolve "ok:<id>" ou "error:<mensagem>" (os erros de
/// shader trazem arquivo:linha). Mesmo id com versão igual ou mais nova substitui.
- (NSString*)installPlugin:(NSString*)path NS_SWIFT_NAME(installPlugin(_:));
/// Os plugins instalados em JSON: lista de objetos com id, version, author,
/// kind, category, name/description (objeto idioma -> texto), effectKey,
/// effectTypeId, ok, errorCode, error, directory, passCount, testRenderMs, params.
@property (nonatomic, readonly, copy) NSString* pluginsJSON;
/// Desinstala (o efeito sai do catálogo; projetos guardam os valores).
- (BOOL)removePlugin:(NSString*)pluginId NS_SWIFT_NAME(removePlugin(_:));
/// A pasta de plugins em uso pelo motor.
@property (nonatomic, readonly, copy) NSString* pluginDirectory;
/// Modo seguro: plugins fora do catálogo. `Automatic` = ligou sozinho depois de quedas na abertura.
@property (nonatomic, readonly) BOOL pluginsSafeMode;
@property (nonatomic, readonly) BOOL pluginsSafeModeAutomatic;
- (void)setPluginsSafeMode:(BOOL)on NS_SWIFT_NAME(setPluginsSafeMode(_:));
- (void)markPluginsHealthy NS_SWIFT_NAME(markPluginsHealthy());

// --- 0.3.4 plugins: painéis, scripts e APIs (EnginePluginsV2.cpp) -----------
// As chamadas BLOQUEIAM (o script roda na thread de quem chama): só de uma
// thread de trabalho com pilha grande (PluginsV2.swift). Respostas em JSON.
/// Liga rede (URLSession), área de transferência e o seletor ao motor. O
/// seletor de arquivo é o bloco abaixo (a interface mostra e espera).
- (BOOL)installPluginHost NS_SWIFT_NAME(installPluginHost());
/// Chamado NA THREAD DO SCRIPT: devolve [nome, caminho, tamanho] ou nil (cancelado).
@property (nonatomic, copy, nullable) NSArray<NSString*>* _Nullable (^pluginPickFile)(NSString* pluginId, NSArray<NSString*>* types);
/// Lê um pacote sem instalar: o que ele pede (folha de consentimento).
- (NSString*)inspectPlugin:(NSString*)path NS_SWIFT_NAME(inspectPlugin(_:));
// --- Criar plugin no app (1.2.5, plugins/PluginCreator.hpp) -------------------
/// Modelos por tipo, ícones e os embutidos que entram numa pilha (JSON).
@property (nonatomic, readonly, copy) NSString* pluginCreatorInfo;
/// Confere o rascunho (pasta com plugin.json) e desenha a prévia. Chaves:
/// "report" (JSON: ok, code, message, errors[{file,line,text}], ms), "rgba"
/// (NSData RGBA8 sRGB, só com imagem), "width", "height".
- (NSDictionary<NSString*, id>*)previewPluginDraft:(NSString*)folder width:(uint32_t)width height:(uint32_t)height
    NS_SWIFT_NAME(previewPluginDraft(_:width:height:));
/// Confere sem GPU e grava o `.aureaplugin` em `outPath`. Relatório em JSON.
- (NSString*)packPluginDraft:(NSString*)folder to:(NSString*)outPath NS_SWIFT_NAME(packPluginDraft(_:to:));
- (BOOL)setPluginEnabled:(NSString*)pluginId on:(BOOL)on NS_SWIFT_NAME(setPluginEnabled(_:on:));
/// Permissões concedidas: 1 rede, 2 área de transferência, 4 arquivos.
- (BOOL)setPluginPermissions:(NSString*)pluginId mask:(uint32_t)mask NS_SWIFT_NAME(setPluginPermissions(_:mask:));
- (NSString*)pluginCall:(NSString*)pluginId function:(NSString*)function args:(NSString*)argsJSON locale:(NSString*)locale NS_SWIFT_NAME(pluginCall(_:function:args:locale:));
- (NSString*)pluginEvent:(NSString*)pluginId control:(NSString*)control kind:(NSString*)kind value:(NSString*)valueJSON locale:(NSString*)locale NS_SWIFT_NAME(pluginEvent(_:control:kind:value:locale:));
- (NSString*)pluginOpenPanel:(NSString*)pluginId panel:(NSString*)panel locale:(NSString*)locale NS_SWIFT_NAME(pluginOpenPanel(_:panel:locale:));
- (NSString*)pluginState:(NSString*)pluginId NS_SWIFT_NAME(pluginState(_:));
- (NSString*)pluginConsole:(NSString*)pluginId NS_SWIFT_NAME(pluginConsole(_:));
- (void)pluginClearConsole:(NSString*)pluginId NS_SWIFT_NAME(pluginClearConsole(_:));
/// Para a chamada em andamento (qualquer thread).
- (void)pluginCancel:(NSString*)pluginId NS_SWIFT_NAME(pluginCancel(_:));
- (void)pluginReload:(NSString*)pluginId NS_SWIFT_NAME(pluginReload(_:));
- (NSArray<NSNumber*>*)effectCurve:(long long)layerId effect:(uint32_t)effect param:(uint32_t)param channel:(uint32_t)channel samples:(BOOL)samples NS_SWIFT_NAME(effectCurve(_:effect:param:channel:samples:));
- (int32_t)editEffectCurve:(long long)layerId effect:(uint32_t)effect param:(uint32_t)param channel:(uint32_t)channel action:(uint32_t)action point:(uint32_t)point x:(float)x y:(float)y NS_SWIFT_NAME(editEffectCurve(_:effect:param:channel:action:point:x:y:));
/// Paradas do degradê: [posição, r, g, b, a] por parada (RGBA linear).
- (NSArray<NSNumber*>*)effectGradient:(long long)layerId effect:(uint32_t)effect param:(uint32_t)param NS_SWIFT_NAME(effectGradient(_:effect:param:));
- (BOOL)setEffectGradient:(long long)layerId effect:(uint32_t)effect param:(uint32_t)param stops:(NSArray<NSNumber*>*)stops NS_SWIFT_NAME(setEffectGradient(_:effect:param:stops:));
/// Declaração dos parâmetros de um TIPO (o catálogo, sem camada).
- (NSArray<NSDictionary<NSString*, id>*>*)effectSpecs:(uint32_t)typeId;
/// Abre/recolhe a seção `section` (ordinal 1..N) do efeito no painel. Apresentação:
/// sem passo de desfazer; o estado vai no projeto. NO = seção inexistente.
- (BOOL)setEffectSection:(long long)layerId effect:(uint32_t)effect section:(uint32_t)section open:(BOOL)open NS_SWIFT_NAME(setEffectSection(_:effect:section:open:));
/// Curva de uma propriedade: `count` amostras entre `from` e `to` (frames).
- (NSArray<NSNumber*>*)curveForLayer:(long long)layerId property:(uint32_t)property
                                from:(int32_t)from to:(int32_t)to count:(uint32_t)count;
/// Waveform: `count` baldes u8 (compansão raiz) a partir de `startFrame`.
- (nullable NSData*)waveformForLayer:(long long)layerId startFrame:(double)startFrame
                    framesPerBucket:(double)framesPerBucket count:(uint32_t)count;
- (void)selectLayers:(NSArray<NSNumber*>*)layerIds;
- (void)clearSelection;
- (NSArray<NSNumber*>*)selection;
- (NSArray<NSNumber*>*)searchLayers:(NSString*)query;
- (void)setTimeRemap:(BOOL)on forLayer:(long long)layerId;
- (void)applySpeedRamp:(uint32_t)preset forLayer:(long long)layerId;
- (void)setEchoForLayer:(long long)layerId count:(uint32_t)count delay:(float)delay decay:(float)decay;
- (void)setRgbTimeForLayer:(long long)layerId delay:(float)delay;
- (void)setMotionBlur:(BOOL)on forLayer:(long long)layerId;
- (void)setTransitionForLayer:(long long)layerId out:(BOOL)out type:(uint32_t)type frames:(uint32_t)frames
    NS_SWIFT_NAME(setTransition(forLayer:out:type:frames:));
- (BOOL)setTrackMatteForLayer:(long long)layerId matte:(long long)matteLayerId mode:(uint32_t)mode;
- (void)setFrameBlendForLayer:(long long)layerId mode:(uint32_t)mode;
/// Ao contrário do Remapear tempo: espelha a curva no clipe (liga se preciso).
- (BOOL)reverseTimeRemapForLayer:(long long)layerId NS_SWIFT_NAME(reverseTimeRemap(forLayer:));
/// Manter o tom do áudio fora de 1× (velocidade/remapeamento).
- (void)setKeepPitchForLayer:(long long)layerId on:(BOOL)on NS_SWIFT_NAME(setKeepPitch(forLayer:on:));
- (void)setVectorBlurForLayer:(long long)layerId amount:(float)amount NS_SWIFT_NAME(setVectorBlur(forLayer:amount:));
- (void)toggleMarker:(int64_t)frame;
/// Tap de batida tocando: marca o instante que soa, sem pausar nem alternar. Quadro ou -1.
- (int64_t)markBeatLive;
- (BOOL)editMarker:(int64_t)from to:(int64_t)to color:(uint32_t)color label:(NSString*)label NS_SWIFT_NAME(editMarker(from:to:color:label:));
- (BOOL)deleteMarker:(int64_t)frame;
- (NSString*)markerLabel:(int64_t)frame;
- (NSArray<NSNumber*>*)markers;   ///< tripletas (frame, cor, tipo)
// --- Timeline do AE (EngineAeTimeline.cpp) --------------------------------------
/// Marca da composição com duração (quadros) e comentário; from < 0 cria. Um passo de desfazer.
- (BOOL)editMarkerEx:(int64_t)from to:(int64_t)to color:(uint32_t)color label:(NSString*)label
            duration:(int64_t)duration comment:(NSString*)comment NS_SWIFT_NAME(editMarkerEx(from:to:color:label:duration:comment:));
/// Duração e comentário da marca da composição: @{"duration": n, "comment": s}; nil = não há.
- (nullable NSDictionary<NSString*, id>*)markerDetails:(int64_t)frame NS_SWIFT_NAME(markerDetails(_:));
/// Marca da CAMADA (quadros da composição; o motor guarda em tempo local). from < 0 cria.
- (BOOL)editLayerMarker:(long long)layerId from:(int64_t)from to:(int64_t)to color:(uint32_t)color label:(NSString*)label
               duration:(int64_t)duration comment:(NSString*)comment
    NS_SWIFT_NAME(editLayerMarker(_:from:to:color:label:duration:comment:));
- (BOOL)moveLayerMarker:(long long)layerId from:(int64_t)from to:(int64_t)to NS_SWIFT_NAME(moveLayerMarker(_:from:to:));
- (BOOL)deleteLayerMarker:(long long)layerId frame:(int64_t)frame NS_SWIFT_NAME(deleteLayerMarker(_:frame:));
/// Todas as marcas de camada: quádruplas (id da camada, quadro, duração, cor).
- (NSArray<NSNumber*>*)allLayerMarkers;
/// Nome e comentário da marca da camada: @[nome, comentário]; nil = não há.
- (nullable NSArray<NSString*>*)layerMarkerText:(long long)layerId frame:(int64_t)frame NS_SWIFT_NAME(layerMarkerText(_:frame:));
/// Escala no tempo os keyframes escolhidos em volta de `anchor` (quadro local). Quantos andaram.
- (uint32_t)scaleKeyframeSelection:(long long)layerId references:(NSArray<NSNumber*>*)references anchor:(int64_t)anchor
                            factor:(double)factor NS_SWIFT_NAME(scaleKeyframeSelection(_:references:anchor:factor:));
/// Easy Ease nos escolhidos: 0 os dois lados, 1 entrada, 2 saída.
- (uint32_t)easeKeyframeSelection:(long long)layerId references:(NSArray<NSNumber*>*)references mode:(uint32_t)mode
    NS_SWIFT_NAME(easeKeyframeSelection(_:references:mode:));
/// Área de trabalho [início, fim); início < 0 apaga.
- (BOOL)setWorkAreaStart:(int64_t)start end:(int64_t)end NS_SWIFT_NAME(setWorkArea(start:end:));
/// @[início, fim] efetivos quando há uma área menor que a composição; nil = não há.
- (nullable NSArray<NSNumber*>*)workArea;
- (BOOL)trimToWorkArea;
/// Opção da sessão: a próxima exportação sai só com a área de trabalho.
- (void)setExportWorkAreaOnly:(BOOL)on;
/// Alinhar (0..5) / distribuir (6 horizontal, 7 vertical) no motor; um passo de desfazer.
- (uint32_t)alignLayers:(NSArray<NSNumber*>*)layerIds mode:(uint32_t)mode NS_SWIFT_NAME(alignLayers(_:mode:));

// --- Imagens (miniatura / captura / prévia de efeito) -----------------------
/// Miniatura da camada em RGBA8 sRGB (nil = ainda na fila; `AureaStatus.
/// thumbnailGeneration` avisa quando chega). `outWidth` recebe a largura.
- (nullable NSData*)thumbnailForLayer:(long long)layerId frame:(int32_t)frame
                               height:(uint32_t)height outWidth:(nullable uint32_t*)outWidth;
/// Captura final do playhead em RGBA8 sRGB com o lado maior em `maxDim`.
- (nullable NSData*)captureFrame:(uint32_t)maxDim outWidth:(nullable uint32_t*)outWidth
                        outHeight:(nullable uint32_t*)outHeight;
/// Miniatura atual com a política de prévia, dimensionada antes dos efeitos.
/// Não altera a captura final nem a saída de exportação.
- (nullable NSData*)capturePreviewFrame:(uint32_t)maxDim outWidth:(nullable uint32_t*)outWidth
                               outHeight:(nullable uint32_t*)outHeight;
/// Conta-gotas (0.4.5): o quadro da prévia com o efeito `effectId` da camada
/// `layerId` desligado SÓ nesta captura (a cor que entra nele: o verde antes do
/// Chroma Key). `layerId` 0 / `effectId` < 0 = a prévia comum. Sem desfazer.
- (nullable NSData*)captureEyedropperFrame:(uint32_t)maxDim skipLayer:(long long)layerId skipEffect:(int32_t)effectId
                                   outWidth:(nullable uint32_t*)outWidth outHeight:(nullable uint32_t*)outHeight;
/// Conta-gotas (0.4.5): RGBA sRGB (alfa reto) do ponto (x, y) px da composição,
/// com o mesmo efeito ignorado; vazio = sem quadro.
- (NSArray<NSNumber*>*)sampleCompositionColorAtX:(float)x y:(float)y skipLayer:(long long)layerId
                                        skipEffect:(int32_t)effectId;
/// Prévia de um efeito (ficha do catálogo) em RGBA8 sRGB.
- (nullable NSData*)effectPreview:(uint32_t)typeId width:(uint32_t)width height:(uint32_t)height
                          outSize:(nullable CGSize*)outSize;
/// Prévia ANIMADA de um efeito: `frames` (12..16) quadros RGBA8 sRGB
/// concatenados, sobre a cena `scene` (0 foto, 1 cartela, 2 formas, 3 baixa
/// luz). `status` recebe 0 ou o código Errc (32 = Busy: tentar de novo).
- (nullable NSData*)effectPreviewSequence:(uint32_t)typeId width:(uint32_t)width height:(uint32_t)height
                                   frames:(uint32_t)frames scene:(uint32_t)scene
                                 outWidth:(nullable uint32_t*)outWidth outHeight:(nullable uint32_t*)outHeight
                                outFrames:(nullable uint32_t*)outFrames status:(nullable int32_t*)status;
/// Foto de base das prévias de efeito (RGBA8). O app manda uma vez.
- (BOOL)setEffectPreviewSource:(NSData*)rgba width:(uint32_t)width height:(uint32_t)height;

// --- Export -----------------------------------------------------------------
/// `path` é o arquivo de saída no sandbox. `height` é o LADO MENOR pedido; a
/// largura sai da proporção da composição (nunca estica).
- (BOOL)startExportTo:(NSString*)path codec:(AureaExportCodec)codec
               height:(uint32_t)height fps:(double)fps
          bitrateMbps:(uint32_t)bitrateMbps audioBitrateKbps:(uint32_t)audioBitrateKbps;
- (BOOL)startExportTo:(NSString*)path codec:(AureaExportCodec)codec
               height:(uint32_t)height fps:(double)fps
          bitrateMbps:(uint32_t)bitrateMbps audioBitrateKbps:(uint32_t)audioBitrateKbps
            aiUpscale:(uint32_t)aiUpscale;
- (BOOL)startExportTo:(NSString*)path codec:(AureaExportCodec)codec
               height:(uint32_t)height fps:(double)fps
          bitrateMbps:(uint32_t)bitrateMbps audioBitrateKbps:(uint32_t)audioBitrateKbps
            aiUpscale:(uint32_t)aiUpscale trimToContent:(BOOL)trimToContent;
/// `quality` 0 Baixa / 1 Normal / 2 Alta: a taxa automática do motor
/// (BitratePolicy.hpp) quando `bitrateMbps` é 0.
- (BOOL)startExportTo:(NSString*)path codec:(AureaExportCodec)codec
               height:(uint32_t)height fps:(double)fps
          bitrateMbps:(uint32_t)bitrateMbps audioBitrateKbps:(uint32_t)audioBitrateKbps
            aiUpscale:(uint32_t)aiUpscale trimToContent:(BOOL)trimToContent
              quality:(uint32_t)quality;
/// `safeMode` 0..2: o modo de segurança que o motor sugeriu depois de o
/// encoder travar (bits 16..17 de AureaExportFlags; export/ExportWatchdog.hpp).
- (BOOL)startExportTo:(NSString*)path codec:(AureaExportCodec)codec
               height:(uint32_t)height fps:(double)fps
          bitrateMbps:(uint32_t)bitrateMbps audioBitrateKbps:(uint32_t)audioBitrateKbps
            aiUpscale:(uint32_t)aiUpscale trimToContent:(BOOL)trimToContent
              quality:(uint32_t)quality safeMode:(uint32_t)safeMode;
/// Exact startup status (0 = started). Preparation may fail before the native
/// export progress is published; callers must not reuse an earlier session.
- (int32_t)startExportCheckedTo:(NSString*)path codec:(AureaExportCodec)codec
                        height:(uint32_t)height fps:(double)fps
                   bitrateMbps:(uint32_t)bitrateMbps audioBitrateKbps:(uint32_t)audioBitrateKbps
                     aiUpscale:(uint32_t)aiUpscale trimToContent:(BOOL)trimToContent
                       quality:(uint32_t)quality safeMode:(uint32_t)safeMode
    NS_SWIFT_NAME(startExportChecked(to:codec:height:fps:bitrateMbps:audioBitrateKbps:aiUpscale:trimToContent:quality:safeMode:));
/// 0.3.2 (CheckpointManager): um export interrompido deste projeto com estas
/// opções (o processo morreu no meio) que vale continuar. Chaves "resumeFrame",
/// "totalFrames" e "safeMode" (o degrau que gravou: é nele que continua). nil =
/// nada a continuar. Os argumentos são os do startExportChecked, sem o degrau.
- (nullable NSDictionary<NSString*, NSNumber*>*)exportResumeCandidateCodec:(AureaExportCodec)codec
                        height:(uint32_t)height fps:(double)fps
                   bitrateMbps:(uint32_t)bitrateMbps audioBitrateKbps:(uint32_t)audioBitrateKbps
                     aiUpscale:(uint32_t)aiUpscale trimToContent:(BOOL)trimToContent
                       quality:(uint32_t)quality
    NS_SWIFT_NAME(exportResumeCandidate(codec:height:fps:bitrateMbps:audioBitrateKbps:aiUpscale:trimToContent:quality:));
/// A taxa de vídeo (bps) que o export usaria — a mesma regra do encoder, para a
/// tela mostrar o tamanho estimado sem conta própria.
- (uint32_t)exportBitrateBps:(uint32_t)width height:(uint32_t)height fps:(double)fps
                       codec:(AureaExportCodec)codec quality:(uint32_t)quality
                  customMbps:(uint32_t)customMbps;

// --- Omega adicionar (área 08) — EngineOmegaAdd.cpp, ExportRules.hpp ------------
/// fps da exportação Baixo (0) | Reduzido (1) | Cheio (2), em CENTÉSIMOS de fps
/// (30 fps → 750 / 1500 / 3000; truncado, sem mínimo: a regra da referência).
/// `quality` das funções de export acima: 0..2 = fichas antigas; 20..100 = porcentagem.
+ (uint32_t)exportFpsOption:(uint32_t)fps100 option:(uint32_t)option;
/// Abre um lote de importação: tudo até `endImportBatch` vira UM passo de desfazer.
- (void)beginImportBatch;
/// Fecha o lote: `placement` 0 = mesmo início, 1 = em sequência (na ordem de
/// `layerIds`). Devolve quantas camadas andaram, ou −Errc.
- (int)endImportBatch:(NSArray<NSNumber*>*)layerIds placement:(uint32_t)placement;
/// Duração da imagem (quadros) ou corte do vídeo (µs) da camada recém-importada,
/// no mesmo passo de desfazer. Devolve o Errc (0 = ok).
- (int)applyImportTiming:(long long)layerId durationFrames:(int64_t)durationFrames
              sourceInUs:(int64_t)sourceInUs sourceOutUs:(int64_t)sourceOutUs;
/// "Grupo vazio": id da camada nova, ou −Errc.
- (long long)addEmptyGroup:(NSString*)name;
/// "Elemento/Projeto": outro `.aurea` como camada de grupo; −Errc
/// (InvalidArgument = o próprio projeto; motivo em `-lastImportError`).
- (long long)insertProjectAsLayer:(NSString*)path name:(NSString*)name;
- (long long)exportDuration:(BOOL)trimToContent;
/// One shared undoable operation. A positive ID is the new group; a negative
/// error code leaves the selection unchanged. The highest selected layer masks
/// the other selected layers, with exclude selecting its inverse.
- (long long)groupAndMask:(NSArray<NSNumber*>*)layerIds exclude:(BOOL)exclude name:(nullable NSString*)name NS_SWIFT_NAME(groupAndMask(_:exclude:name:));
/// Mesma regra de groupAndMask, sem mudar nada (habilita os botões da seleção).
- (BOOL)canGroupAndMask:(NSArray<NSNumber*>*)layerIds NS_SWIFT_NAME(canGroupAndMask(_:));
/// The core decides visible keys, neighbors and the editable curve segment.
/// flags: 1=keyHere, 2=previous, 4=next, 8=segment. Neighbor frames are in the
/// composition; segment endpoints and localFrame are in layer time.
- (nullable NSDictionary<NSString*, NSNumber*>*)keyframeNavigation:(long long)layerId property:(uint32_t)property effect:(uint32_t)effect param:(uint32_t)param compositionFrame:(long long)compositionFrame NS_SWIFT_NAME(keyframeNavigation(_:property:effect:param:compositionFrame:));
/// Nearest marker or visible key of this layer; layerId=0 searches only markers.
/// Nil means no strict neighbor, so transport leaves the playhead unchanged.
- (nullable NSNumber*)timelineNavigation:(long long)layerId compositionFrame:(long long)compositionFrame direction:(int32_t)direction NS_SWIFT_NAME(timelineNavigation(_:compositionFrame:direction:));
- (BOOL)seekTimelineEvent:(long long)compositionFrame NS_SWIFT_NAME(seekTimelineEvent(_:));
/// O degrau do encoder de vídeo que o último export usou (escada do motor,
/// FFmpegExportSink: "videotoolbox:…", "videotoolbox-i420:…", "software:…",
/// com os que falharam antes), para o log e o diagnóstico do relato de bug.
/// Vazio = nenhum export neste processo. Mesmo texto do Android.
+ (NSString*)lastExportEncoderPath;
/// 0.5.3 (P2-1): a memória da escada de encoders entre aberturas do app
/// (FFmpegExportSink.hpp): o degrau que falhou duas vezes é pulado, o encoder
/// que descartou quadros vai em taxa constante. `identity` = aparelho + iOS +
/// build do app; outra identidade começa do zero. Mesma regra do Android.
+ (void)configureExportRungMemory:(NSString*)path identity:(NSString*)identity;
/// O que essa memória guarda, uma nota por linha (relato local).
+ (NSString*)exportRungMemory;
/// A escada de tentativas do export (export/ExportAttempts.hpp): o próximo
/// degrau depois de uma falha. 0 = nada mais ajuda; bit 0x100 = esperar e
/// refazer o mesmo degrau. A mesma regra do Android.
+ (uint32_t)exportNextAttempt:(uint32_t)attempt code:(int32_t)code failure:(uint32_t)failure stalled:(BOOL)stalled
                       tooLong:(BOOL)tooLong shortSide:(uint32_t)shortSide fps:(double)fps hevc:(BOOL)hevc
                       upscale:(BOOL)upscale NS_SWIFT_NAME(exportNextAttempt(_:code:failure:stalled:tooLong:shortSide:fps:hevc:upscale:));
/// O lado menor que o degrau exporta (`requested` 0 = o da composição).
+ (uint32_t)exportAttemptShortSide:(uint32_t)attempt requested:(uint32_t)requested NS_SWIFT_NAME(exportAttemptShortSide(_:requested:));
/// O teto de fps do degrau (0 = a taxa pedida).
+ (double)exportAttemptFpsCap:(uint32_t)attempt NS_SWIFT_NAME(exportAttemptFpsCap(_:));
- (void)cancelExport;
/// 0.3.2 (CheckpointManager): pausa o export como a suspensão do app (o
/// checkpoint fica para o mesmo export continuar). Ir para segundo plano ainda
/// no "Preparando"; o Cancelar do usuário continua sendo cancelExport.
- (void)pauseExport;
/// Explicitly restores the checked export snapshot, then restarts from zero.
- (int32_t)restartExportRecovery:(NSString*)recoveryPath outputPath:(NSString*)outputPath;
/// Export como imagem (motor: export/ImageEncode.hpp). `format` 0 = quadro do
/// playhead em PNG, 1 = sequência PNG num .zip, 2 = GIF. `shortSide` 0 = a
/// resolução da composição; `maxWidth` = largura máxima do GIF; `fps` 0 =
/// padrão do formato. Progresso e cancelamento são os do vídeo
/// (`-exportProgress`, `-cancelExport`). Devolve o código de erro (0 = começou).
- (int32_t)startImageExportTo:(NSString*)path format:(uint32_t)format shortSide:(uint32_t)shortSide
                     maxWidth:(uint32_t)maxWidth fps:(double)fps trimToContent:(BOOL)trimToContent;
/// O plano pela regra do motor: "width", "height", "frames", "alpha", "bytes", "fps".
/// Nulo sem composição.
- (nullable NSDictionary<NSString*, NSNumber*>*)imageExportPlan:(uint32_t)format shortSide:(uint32_t)shortSide
                                                        maxWidth:(uint32_t)maxWidth fps:(double)fps
                                                   trimToContent:(BOOL)trimToContent;
/// Thumbnail quadrado do frame do playhead não é export: use `captureFrame`.

// ---- AureaHyper (0.3.2; aurea/hyper/Hyper.hpp) -------------------------------
// A receita vai como NSArray de 13 números, na MESMA ordem do Android
// (HyperRecipe.pack(): upscale, modo, ruído, blocos, entrelaçado, rosto, força
// do rosto, fps alvo, câmera lenta, estabilizar, força, keyframes, caminho).
// Nenhuma destas pode ser chamada da thread de render do motor.

/// hyper_device_profile: "measured", "abi64", "freeRamBytes", "vulkan",
/// "vulkanFp16", "gles3", "npu", "turboMsPerFrame", "liteMsPerTile",
/// "thermalAfter", "defaultPath", "tile", "tileMargin", "backendNote".
/// BLOQUEIA ~1–10 s quando mede (primeira vez ou `remeasure`).
- (NSDictionary<NSString*, id>*)hyperDeviceProfile:(BOOL)remeasure NS_SWIFT_NAME(hyperDeviceProfile(remeasure:));
/// hyper_estimate: [s0, s1, s2, s3 (índice = caminho; < 0 indisponível), peakBytes, largura, altura, fps].
- (nullable NSArray<NSNumber*>*)hyperEstimate:(NSArray<NSNumber*>*)recipe source:(NSString*)sourcePath
    NS_SWIFT_NAME(hyperEstimate(_:source:));
/// hyper_preview_frame: "status" (Errc), "width", "height", "before" e "after"
/// (RGBA8, stride 4·largura). Sem "before"/"after" = falhou. BLOQUEIA.
- (NSDictionary<NSString*, id>*)hyperPreviewFrame:(NSArray<NSNumber*>*)recipe source:(NSString*)sourcePath
                                           seconds:(double)seconds path:(int32_t)path
    NS_SWIFT_NAME(hyperPreviewFrame(_:source:seconds:path:));
/// start_hyper_job: o job da Home pelo export do motor (progresso/cancelamento/
/// pausa = os do export). 0 = começou.
- (int32_t)startHyperJob:(NSString*)sourcePath recipe:(NSArray<NSNumber*>*)recipe output:(NSString*)outputPath
    NS_SWIFT_NAME(startHyperJob(_:recipe:output:));
/// hyper_job_steps: [estado por passo ×8 (0 na fila, 1 rodando, 2 feito, 3 não
/// existe), ativo, rodando, terminou, resultado, passagem, passagens, som mudo,
/// progresso ×1000, caminho por passo ×8, largura, altura, quadros] — o mesmo do Android.
- (NSArray<NSNumber*>*)hyperJobSteps;
/// A pasta dos modelos sob demanda (GFPGAN; hyper/HyperNeural.hpp).
+ (void)hyperSetModelDirectory:(NSString*)path NS_SWIFT_NAME(hyperSetModelDirectory(_:));
/// [detector de rostos registrado, modelo de rostos (gfpgan-v1.4) presente e conferido].
+ (NSArray<NSNumber*>*)hyperFaceStatus;
/// Classificação de acesso do catálogo comum às duas plataformas.
+ (BOOL)effectRequiresHyper:(uint32_t)typeId NS_SWIFT_NAME(effectRequiresHyper(_:));
/// 1.0.2: uma opção paga de um efeito grátis (Retime óptico › Neural (IA)); só o AureaHyper libera.
+ (BOOL)effectOptionRequiresHyper:(uint32_t)typeId param:(uint32_t)paramIndex value:(float)value NS_SWIFT_NAME(effectOptionRequiresHyper(_:param:value:));
/// 0.5.4: criar texto 3D pede o mesmo acesso (hyper::text3d_requires_access).
+ (BOOL)text3DRequiresHyper NS_SWIFT_NAME(text3DRequiresHyper());
/// 16/11/2026: assinaturas mensais. A assinatura avulsa que libera o efeito pago
/// (hyper::effect_product_id); nil = grátis ou só no AureaHyper.
+ (nullable NSString*)effectProductId:(uint32_t)typeId NS_SWIFT_NAME(effectProductId(_:));
/// A assinatura avulsa do Texto 3D (hyper::text3d_product_id).
+ (NSString*)text3DProductId NS_SWIFT_NAME(text3DProductId());
/// A assinatura que libera tudo (hyper::kHyperSubscriptionId).
+ (NSString*)hyperSubscriptionId NS_SWIFT_NAME(hyperSubscriptionId());
/// Tudo o que o app reconhece (restaurar): os 3 planos do AureaHyper, depois cada avulso legado (hyper::subscription_product_ids).
+ (NSArray<NSString*>*)subscriptionProductIds NS_SWIFT_NAME(subscriptionProductIds());
/// 1.0.9: os planos do AureaHyper à venda, na ordem da tela: semanal, mensal, anual (hyper::hyper_plans_on_sale).
+ (NSArray<NSString*>*)hyperPlansOnSale NS_SWIFT_NAME(hyperPlansOnSale());
/// 1.0.9: "economize N%" do anual contra um ano do plano curto mais barato
/// (preços da loja em micros, mesma moeda; 0 = sem selo). hyper::hyper_annual_savings_percent.
+ (int32_t)hyperAnnualSavingsPercentWeekly:(int64_t)weeklyMicros monthly:(int64_t)monthlyMicros annual:(int64_t)annualMicros
    NS_SWIFT_NAME(hyperAnnualSavingsPercent(weekly:monthly:annual:));
/// A regra única de acesso (hyper::has_access); `item` nil = item só do AureaHyper.
+ (BOOL)hasPaidAccess:(NSArray<NSString*>*)owned item:(nullable NSString*)item NS_SWIFT_NAME(hasPaidAccess(_:item:));
/// O detector de rostos da plataforma (Vision, HyperPlatform.swift) para a
/// etapa Face. O bloco roda na thread do grafo com um quadro R'G'B' 8 bits
/// (`rgb` vale só durante a chamada) e devolve 17 números por rosto: x, y,
/// largura, altura (pixels, origem no topo), confiança, yaw (graus), tem
/// pontos (0/1) e 5 pontos (x, y): olho esquerdo, olho direito, nariz, canto
/// esquerdo e direito da boca — esquerdo/direito NA IMAGEM. Nulo remove.
+ (void)setHyperFaceDetector:(nullable NSArray<NSNumber*>* _Nullable (^)(NSData* rgb, uint32_t width, uint32_t height,
                                                                          uint32_t stride, uint32_t maxBoxes))detector
    NS_SWIFT_NAME(setHyperFaceDetector(_:));
/// O aparelho tem Neural Engine usável pelo Core ML (informa o medidor;
/// EngineConfig::hyperNpuAvailable). Vale para motores criados DEPOIS.
+ (void)setHyperNpuAvailable:(BOOL)available NS_SWIFT_NAME(setHyperNpuAvailable(_:));
// Omega chrome (área 02): moldura do editor (EngineOmegaChrome.cpp).
/// Os nomes das composições abertas, da principal até a atual (trilha de grupos).
- (NSArray<NSString*>*)compositionTrail;
/// Setas do transporte: começo, último quadro, marcadores e, com camada, as
/// pontas e os keyframes visíveis dela. nil = nada naquela direção.
- (nullable NSNumber*)transportNavigation:(long long)layerId compositionFrame:(long long)compositionFrame direction:(int32_t)direction NS_SWIFT_NAME(transportNavigation(_:compositionFrame:direction:));
/// Barra inferior da seleção: 0 cortes, 1 todas depois do cabeçote, 2 todas antes.
- (uint32_t)multiTimeActions:(NSArray<NSNumber*>*)ids frame:(long long)frame NS_SWIFT_NAME(multiTimeActions(_:frame:));
/// Partes do estilo copiado (bits Engine::Style*).
- (uint32_t)copiedStyleParts;
/// Cola só as partes pedidas (um passo de desfazer); quantas camadas mudaram.
- (uint32_t)pasteStyleParts:(NSArray<NSNumber*>*)ids parts:(uint32_t)parts NS_SWIFT_NAME(pasteStyleParts(_:parts:));
/// Modos de visão da prévia (0 normal, 1 só as escolhidas, 2 escolhidas a 50 %) e pixels reais. Nunca no export.
- (void)setPreviewView:(uint32_t)mode ids:(NSArray<NSNumber*>*)ids pixel:(BOOL)pixel NS_SWIFT_NAME(setPreviewView(_:ids:pixel:));
/// A cor em volta da composição na prévia (0xRRGGBB); negativo = a de fábrica. Nunca no export.
- (void)setPreviewSurround:(int32_t)rgb NS_SWIFT_NAME(setPreviewSurround(_:));
@end

// =============================================================================
// A view do preview.
//
// UIView cujo LAYER é um CAMetalLayer (`+layerClass`): o preview do motor vai
// direto para esse layer, sem bitmap no caminho — nada de UIImage, nada de
// `drawRect:`. O SwiftUI a envolve num UIViewRepresentable.
//
// O CADisplayLink vive aqui: um tique por vsync chama `-requestRender` no
// motor. Ele NÃO desenha nada — o desenho é da thread de render do motor, que
// dorme quando não há o que mostrar (`render_frame(onlyIfChanged)`). O tique é
// o pulso que mantém o preview andando no ritmo da tela.
// =============================================================================
NS_SWIFT_NAME(MetalPreviewView)
@interface AureaMetalView : UIView

/// O motor. Fraco: a view não é dona do motor (quem é, é a sessão do app).
@property (nonatomic, weak, nullable) AureaEngine* engine;

/// O dispositivo Metal. Precisa ser O MESMO com que o backend do motor foi
/// criado (`-startWithDevice:`), senão o layer recusa os drawables.
@property (nonatomic, strong, nullable) id<MTLDevice> device;

/// O CAMetalLayer desta view, pronto para o `attachMetalLayer:`.
@property (nonatomic, readonly) CAMetalLayer* metalLayer;

/// Pausa o display link (a view saiu da tela, o app foi para segundo plano).
@property (nonatomic, getter=isPaused) BOOL paused;

/// A view de fato anexou/desanexou a superfície (a UI usa para saber se o
/// preview está de pé). KVO-observável.
@property (nonatomic, readonly) BOOL surfaceAttached;

@end

NS_ASSUME_NONNULL_END
