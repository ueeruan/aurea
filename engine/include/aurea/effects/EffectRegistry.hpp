// =============================================================================
//  Aurea / effects / EffectRegistry.hpp
//
//  Os tipos de efeito disponíveis. Os embutidos entram na inicialização do
//  motor; os de PLUGIN entram e saem com o motor rodando (instalar, remover,
//  reinstalar — plugins/PluginManager.hpp).
//
//  Seguro entre threads SEM lock na leitura (o render, o export e a UI leem a
//  qualquer momento): as entradas nunca morrem antes do registro. Acrescentar
//  publica a entrada nova com uma barreira de liberação; tirar um tipo só o
//  APOSENTA (`retire`): ele some de `find`/`params`, mas o objeto continua
//  vivo — um quadro já planejado que ainda segura o `const Effect*` termina
//  normalmente. Quem varre por índice (`count`/`at`) pula os aposentados com
//  `retired_at`.
//
//  1.1.5: a MESMA chave volta para a MESMA posição. Reinstalar um plugin ou
//  recarregar a pasta (modo seguro, abertura) aposentava a posição e gastava
//  outra; depois de algumas recargas o registro enchia e os plugins saíam do
//  catálogo ("Efeito indisponível"). Agora a posição aposentada da chave é
//  reaproveitada (a entrada antiga continua viva, só sai da posição) e o teto
//  conta chaves distintas, não instalações.
// =============================================================================
#pragma once

#include "aurea/effects/Effect.hpp"

#include <atomic>
#include <memory>
#include <mutex>
#include <vector>

namespace aurea {

class EffectRegistry {
public:
    EffectRegistry();
    ~EffectRegistry();
    EffectRegistry(const EffectRegistry&) = delete;
    EffectRegistry& operator=(const EffectRegistry&) = delete;

    /// Registra um tipo. Recusa chave repetida entre os vivos — duas
    /// implementações com a mesma chave fariam o projeto abrir com o efeito
    /// errado. Pode ser chamado com leitores em outras threads.
    [[nodiscard]] Status add(std::unique_ptr<Effect> effect);
    /// Tira o tipo do registro sem destruí-lo (plugin removido ou trocado por
    /// uma versão nova). Projeto com o efeito passa a vê-lo como desconhecido:
    /// a instância e os valores ficam, e ele não desenha. Falso = não havia.
    bool retire(EffectTypeId id) noexcept;

    [[nodiscard]] const Effect* find(EffectTypeId id) const noexcept;
    [[nodiscard]] const ParameterRegistry* params(EffectTypeId id) const noexcept;
    [[nodiscard]] EffectTypeId find_key(std::string_view key) const noexcept;

    /// Posições ocupadas (vivas e aposentadas), em ordem de registro.
    [[nodiscard]] u32 count() const noexcept { return count_.load(std::memory_order_acquire); }
    [[nodiscard]] const Effect& at(u32 i) const noexcept { return *slot(i)->effect; }
    [[nodiscard]] const ParameterRegistry& params_at(u32 i) const noexcept { return slot(i)->params; }
    /// A posição `i` foi aposentada (não está mais no catálogo).
    [[nodiscard]] bool retired_at(u32 i) const noexcept {
        return slot(i)->retired.load(std::memory_order_acquire);
    }
    /// `add` de um efeito com esta chave cabe? (Chave viva = não; aposentada =
    /// sim, reaproveita a posição; nova = só se ainda houver posição.)
    [[nodiscard]] bool has_room_for(EffectTypeId id) const noexcept;

    /// Todos os pipelines de todos os efeitos vivos — o pré-aquecimento.
    void collect_pipelines(std::vector<PipelineKey>& out, SurfaceFormat work) const;

    /// Teto de CHAVES distintas (embutidos + plugins já vistos na sessão).
    static constexpr u32 kCapacity = 4096;

private:
    struct Entry {
        std::unique_ptr<Effect> effect;
        ParameterRegistry params;
        EffectTypeId id = 0;
        std::atomic<bool> retired{false};
    };
    [[nodiscard]] const Entry* slot(u32 i) const noexcept { return slots_[i].load(std::memory_order_acquire); }
    [[nodiscard]] const Entry* live(EffectTypeId id) const noexcept;
    /// Posição -> entrada atual. Trocar a entrada de uma posição (mesma chave)
    /// é um store atômico: o leitor vê a antiga ou a nova, as duas vivas.
    std::unique_ptr<std::atomic<Entry*>[]> slots_;
    /// Dono de TODAS as entradas, vivas e aposentadas (só o escritor mexe).
    std::vector<std::unique_ptr<Entry>> owned_;
    std::atomic<u32> count_{0};
    mutable std::mutex writeMutex_;
};

/// Registra os efeitos embutidos do Aurea.
void register_builtin_effects(EffectRegistry& registry);

// Chaves estáveis dos efeitos embutidos (o id no projeto é o hash delas).
namespace effect_keys {
    inline constexpr const char* kRgbSplit = "aurea.color.rgb_split";
    inline constexpr const char* kChromaticAberration = "aurea.color.chromatic_aberration";
    inline constexpr const char* kJpegGlitch = "aurea.glitch.jpeg_codec";
    inline constexpr const char* kAnalogSignal = "aurea.glitch.analog_signal";
    inline constexpr const char* kSignalReference = "aurea.glitch.signal_reference";
    inline constexpr const char* kTracery = "aurea.generate.tracery";
    inline constexpr const char* kDeepGlow2 = "aurea.light.deep_glow_2";
    inline constexpr const char* kShadowStudio3 = "aurea.light.shadow_studio_3";
    inline constexpr const char* kStripes = "aurea.pattern.stripes";
    inline constexpr const char* kRadialRays = "aurea.pattern.radial_rays";
    inline constexpr const char* kGrid = "aurea.pattern.grid";
    inline constexpr const char* kRotobrush = "aurea.key.rotobrush";
    /// "Remover fundo" (0.4.5): recorte por quadro em cache, sem tela verde.
    inline constexpr const char* kBackgroundRemove = "aurea.key.background_remove";
    inline constexpr const char* kParentingHelper = "aurea.transform.parenting_helper";
    inline constexpr const char* kText3DLayout = "aurea.text3d.layout";
    /// Irmão do Text 3D Layout para as FORMAS 3D: mesmos índices de parâmetro,
    /// cada parte da forma faz o papel de uma letra (scene3d::apply_shape3d_layout).
    inline constexpr const char* kShape3DLayout = "aurea.shape3d.layout";
    /// Kit de céu da forma 3D Nuvem (scene3d/Cloud3D.hpp).
    inline constexpr const char* kCloud3D = "aurea.shape3d.cloud";
    inline constexpr const char* kBoxBlur = "aurea.blur.box";
    inline constexpr const char* kDirectionalBlur = "aurea.blur.directional";
    inline constexpr const char* kLensFlare = "aurea.light.lens_flare";
    inline constexpr const char* kSceneFlare = "aurea.light.scene_flare";
    inline constexpr const char* kCubeLut = "aurea.color.cube_lut";
    inline constexpr const char* kRipple = "aurea.distort.ripple";
    inline constexpr const char* kOpticsCompensation = "aurea.distort.optics_compensation";
    /// Par do Rastreio de câmera 3D: remove/aplica a distorção radial resolvida.
    inline constexpr const char* kLensDistortionMatch = "aurea.distort.lens_distortion_match";
    inline constexpr const char* kCornerPin = "aurea.distort.corner_pin";
    inline constexpr const char* kLinearWipe = "aurea.transition.linear_wipe";
    inline constexpr const char* kRangeWipe = "aurea.transition.range_wipe";
    inline constexpr const char* kRadialWipe = "aurea.transition.radial_wipe";
    inline constexpr const char* kBlockDissolve = "aurea.transition.block_dissolve";
    inline constexpr const char* kTransform          = "aurea.transform";
    inline constexpr const char* kExposure           = "aurea.color.exposure";
    inline constexpr const char* kBrightnessContrast = "aurea.color.brightness_contrast";
    inline constexpr const char* kSaturation         = "aurea.color.saturation";
    inline constexpr const char* kTint               = "aurea.color.tint";
    inline constexpr const char* kColorMatrix        = "aurea.color.matrix";
    inline constexpr const char* kLevels             = "aurea.color.levels";
    inline constexpr const char* kCurves             = "aurea.color.curves";
    /// O corretor de cor completo (0.3.0, ColorGradeEffect.cpp).
    inline constexpr const char* kColorGrade         = "aurea.color.grade";
    inline constexpr const char* kAreaDeepLight      = "aurea.color.area_deep_light";
    inline constexpr const char* kColorStudio        = "aurea.color.studio_grade";
    inline constexpr const char* kLookStudio         = "aurea.color.studio_look";
    inline constexpr u32 kColorGradeLutParam = 70;

    [[nodiscard]] constexpr bool is_color_grade(EffectTypeId type) noexcept {
        return type == effect_type_id(kColorGrade) || type == effect_type_id(kColorStudio) ||
               type == effect_type_id(kLookStudio);
    }
    inline constexpr const char* kGaussianBlur       = "aurea.blur.gaussian";
    inline constexpr const char* kSharpen            = "aurea.blur.sharpen";
    inline constexpr const char* kSharpenReference   = "aurea.blur.sharpen_reference";
    inline constexpr const char* kFindEdgesReference = "aurea.stylize.find_edges_reference";
    inline constexpr const char* kWaveWarpReference  = "aurea.distort.wave_warp_reference";
    inline constexpr const char* kGlow               = "aurea.light.glow";
    inline constexpr const char* kMotionTile         = "aurea.stylize.motion_tile";
    inline constexpr const char* kLumaKey            = "aurea.key.luma";
    inline constexpr const char* kChromaKey          = "aurea.key.chroma";
    inline constexpr const char* kEchoTrail          = "aurea.time.echo";

    // --- Fase 7.3 (§22): o pacote de efeitos novos ---
    // Cor
    inline constexpr const char* kInvert             = "aurea.color.invert";
    inline constexpr const char* kColorama           = "aurea.color.colorama";
    // Desfoque e nitidez
    inline constexpr const char* kUnsharp            = "aurea.blur.unsharp";
    inline constexpr const char* kLensBlur           = "aurea.blur.lens";
    // Luz
    inline constexpr const char* kHalation           = "aurea.light.halation";
    inline constexpr const char* kDeepGlow           = "aurea.light.deep_glow";
    inline constexpr const char* kRays               = "aurea.light.rays";
    inline constexpr const char* kLightSweep         = "aurea.light.sweep";
    // Distorção
    inline constexpr const char* kShake              = "aurea.distort.shake";
    inline constexpr const char* kTurbulence         = "aurea.distort.turbulence";
    inline constexpr const char* kWaveWarp           = "aurea.distort.wave_warp";
    inline constexpr const char* kWarp               = "aurea.distort.warp";
    inline constexpr const char* kRippleDissolve     = "aurea.distort.ripple_dissolve";
    // Estilizar
    inline constexpr const char* kScanlines          = "aurea.stylize.scanlines";
    inline constexpr const char* kGrain              = "aurea.stylize.grain";
    inline constexpr const char* kHalftone           = "aurea.stylize.halftone";
    inline constexpr const char* kMinimax            = "aurea.stylize.minimax";
    inline constexpr const char* kPixelSort          = "aurea.stylize.pixel_sort";
    inline constexpr const char* kFilmDamage         = "aurea.stylize.film_damage";
    inline constexpr const char* kJpegDamage         = "aurea.stylize.jpeg_damage";
    inline constexpr const char* kHoloMatrix         = "aurea.stylize.holomatrix";
    // Glitch
    inline constexpr const char* kGlitchify          = "aurea.glitch.glitchify";
    inline constexpr const char* kVhs                = "aurea.glitch.vhs";
    inline constexpr const char* kUniVhs             = "aurea.glitch.uni_vhs";
    inline constexpr const char* kSignal             = "aurea.glitch.signal";
    inline constexpr const char* kCrossGlitch        = "aurea.glitch.cross";
    // 0.4.5 (pedidos de usuários): glitch pesado, blocos no estilo do DaVinci
    // e o Shift Channels do AE (GlitchEffects.cpp).
    inline constexpr const char* kHyperGlitch        = "aurea.glitch.hyper_glitch";
    inline constexpr const char* kBlockGlitch        = "aurea.glitch.block_glitch";
    inline constexpr const char* kShiftChannels      = "aurea.color.shift_channels";
    // Tempo (integrados ao Temporal Engine, não desenham na cadeia de pixels)
    inline constexpr const char* kPosterizeTime      = "aurea.time.posterize";
    inline constexpr const char* kLowFps             = "aurea.time.low_fps";
    inline constexpr const char* kTimeWarpRgb        = "aurea.time.warp_rgb";
    inline constexpr const char* kTimeSlice          = "aurea.time.slice";
    inline constexpr const char* kRandomEdits        = "aurea.time.random_edits";
    /// Média de quadros para a frente e para trás (o CC Wide Time do AE, 0.3.0).
    inline constexpr const char* kWideTime           = "aurea.time.wide_time";
    inline constexpr const char* kTimeRemap        = "aurea.time.remap";
    // Controles de expressão (não desenham; ver ExpressionControls.cpp).
    inline constexpr const char* kSliderControl      = "aurea.control.slider";
    inline constexpr const char* kAngleControl       = "aurea.control.angle";
    inline constexpr const char* kCheckboxControl    = "aurea.control.checkbox";
    inline constexpr const char* kColorControl       = "aurea.control.color";
    inline constexpr const char* kPointControl       = "aurea.control.point";
    // AE expressions (lote E): Dropdown Menu, Layer e 3D Point Control.
    inline constexpr const char* kDropdownControl    = "aurea.control.dropdown";
    inline constexpr const char* kLayerControl       = "aurea.control.layer";
    inline constexpr const char* kPoint3DControl     = "aurea.control.point3d";

    // --- Pacote de paridade: o que faltava para editar movimento e acabamento ---
    // Comportamentos de movimento (função pura do tempo; ver MotionBehaviorEffects.cpp)
    inline constexpr const char* kOscillate          = "aurea.motion.oscillate";
    inline constexpr const char* kOscillateCycles    = "aurea.motion.oscillate.cycles";
    inline constexpr const char* kSwing              = "aurea.motion.swing";
    inline constexpr const char* kWiggle             = "aurea.motion.wiggle";
    // Transições por forma (ver TransitionEffects.cpp)
    inline constexpr const char* kIrisWipe           = "aurea.transition.iris_wipe";
    inline constexpr const char* kBoxWipe            = "aurea.transition.box_wipe";
    inline constexpr const char* kVenetianBlinds     = "aurea.transition.venetian_blinds";
    // Acabamento (ver FinishingEffects.cpp e MatteEffects.cpp)
    inline constexpr const char* kRadialBlur         = "aurea.blur.radial";
    inline constexpr const char* kMirror             = "aurea.distort.mirror";
    inline constexpr const char* kCrop               = "aurea.transform.crop";
    inline constexpr const char* kVignette           = "aurea.stylize.vignette";
    inline constexpr const char* kMosaic             = "aurea.stylize.mosaic";
    inline constexpr const char* kFindEdges          = "aurea.stylize.find_edges";
    inline constexpr const char* kHueSaturation      = "aurea.color.hue_saturation";
    inline constexpr const char* kStroke             = "aurea.stylize.stroke";
    inline constexpr const char* kMatteRefine        = "aurea.key.matte_refine";
    /// Contorno da silhueta (alfa) de QUALQUER camada — o traço de forma e
    /// texto continua sendo o deles; este é o do pixel.
    inline constexpr const char* kStrokeOutline      = "aurea.stylize.stroke_outline";
    inline constexpr const char* kRasterExtrude      = "aurea.generate.raster_extrude";
    // Geradores (ver GenerateEffects.cpp)
    inline constexpr const char* kFractalNoise       = "aurea.generate.fractal_noise";
    inline constexpr const char* kAurora             = "aurea.generate.aurora";
    inline constexpr const char* kReflectiveFloor    = "aurea.generate.reflective_floor";   // 0.4.1
    inline constexpr const char* kGradientRamp       = "aurea.generate.gradient_ramp";
    inline constexpr const char* kFourColorGradient  = "aurea.generate.four_color_gradient";
    inline constexpr const char* kAudioSpectrum      = "aurea.generate.audio_spectrum";
    // O look de fita pronto (ver VhsLookEffect.cpp); o de Glitch é o defeito.
    inline constexpr const char* kVhsLook            = "aurea.stylize.vhs";

    // --- Pacote do editor antigo (2026-09-27): o que só ele tinha ---
    // Cor
    inline constexpr const char* kFill               = "aurea.color.fill";
    inline constexpr const char* kColorBalanceHls    = "aurea.color.balance_hls";
    // Desfoque
    inline constexpr const char* kZoomBlur           = "aurea.blur.zoom";
    inline constexpr const char* kChromaticZoomBlur  = "aurea.blur.chromatic_zoom";
    // Distorção
    inline constexpr const char* kBulge              = "aurea.distort.bulge";
    // Padrões
    inline constexpr const char* kCheckerboard       = "aurea.pattern.checkerboard";
    inline constexpr const char* kHexagonalArray     = "aurea.pattern.hexagonal";
    // Acabamento
    inline constexpr const char* kDropShadow         = "aurea.stylize.drop_shadow";
    inline constexpr const char* kBorder             = "aurea.stylize.border";

    // --- IA ---
    /// Mapa de profundidade estimado por rede (MiDaS v2.1 small; ver
    /// ai/DepthEstimator.hpp e engine/assets/ai/README.md).
    inline constexpr const char* kDepthMap           = "aurea.ai.depth_map";

    // --- Pacote de áudio ---
    // Os nove efeitos de SOM têm as chaves em audio/AudioEffects.hpp
    // (audio::fx_keys, prefixo "aurea.audio."). Os visuais:
    inline constexpr const char* kAudioWaveform         = "aurea.generate.audio_waveform";
    inline constexpr const char* kAudioSpectrumAnalyzer = "aurea.generate.spectrum_analyzer";
    inline constexpr const char* kBallGrid              = "aurea.stylize.ball_grid";

    // --- Do app antigo: tremor em trancos (ver MotionBehaviorEffects.cpp) ---
    inline constexpr const char* kTwitch                = "aurea.motion.twitch";

    // --- Particular (o sistema de partículas do app antigo, nativo) ---
    // Motor das camadas de partículas novas (ParticleEmitter::Particular) e
    // também um efeito comum de Gerar. Ver ParticularEffect.cpp.
    inline constexpr const char* kParticular            = "aurea.generate.particular";

    // --- Detectar movimento (Tempo): a diferença entre o quadro e um anterior ---
    inline constexpr const char* kMotionDetect          = "aurea.time.motion_detect";

    // --- Emulador CRT, Tremor dissolvente e Mapa de deslocamento (RetroDisplaceEffects.cpp) ---
    inline constexpr const char* kCrtEmulator           = "aurea.stylize.crt_emulator";
    inline constexpr const char* kDissolveShake         = "aurea.glitch.dissolve_shake";
    /// Lê OUTRA camada como mapa (Effect::input_layer_param / layer_input).
    inline constexpr const char* kDisplacementMap       = "aurea.distort.displacement_map";

    // --- Datamosh (Glitch): o quadro antigo arrastado pelo movimento do atual ---
    // Lê a fonte num instante anterior como o Detectar movimento (ver DatamoshEffect.cpp).
    inline constexpr const char* kDatamosh              = "aurea.glitch.datamosh";
    inline constexpr const char* kWipeFlux              = "aurea.transition.wipe_flux";
    inline constexpr const char* kWipePlasma            = "aurea.transition.wipe_plasma";

    // --- Efeitos 3D (pedido de beta 12/10/2026; Object3DEffects.cpp) ---------
    // Partes dos objetos 3D: lidos pelo renderer 3D (scene3d/PartEffects.cpp).
    inline constexpr const char* kPart3DTransform       = "aurea.3d.part_transform";
    inline constexpr const char* kPart3DHide            = "aurea.3d.part_hide";
    inline constexpr const char* kPart3DTexture         = "aurea.3d.part_texture";
    // Geometria na GPU, em qualquer camada.
    inline constexpr const char* kShatter3D             = "aurea.3d.shatter";
    inline constexpr const char* kStroke3D              = "aurea.3d.stroke";
    // Explosão (23/11/2026): o objeto 3D quebra em peças da própria malha
    // (scene3d/Explode3D.cpp); em camada 2D, peças planas como o 3D Shatter.
    inline constexpr const char* kExplode3D             = "aurea.3d.explode";
    inline constexpr const char* kSpacing3D             = "aurea.3d.spacing";
    // Ferramentas de cena (22/12/2026; Scene3DToolEffects.cpp): declarativas,
    // lidas pela cena 3D (Deform3D, Copies3D, Physics3D) e pela câmera.
    inline constexpr const char* kDeform3D              = "aurea.3d.deform";
    inline constexpr const char* kScatterSurface3D      = "aurea.3d.scatter_surface";
    inline constexpr const char* kPhysics3D             = "aurea.3d.physics";
    inline constexpr const char* kCameraMotion          = "aurea.camera.motion";
    inline constexpr const char* kForceField3D          = "aurea.3d.force_field";

    // --- Tempo por optical flow (1.2.0; FlowTimeEffects.cpp) ----------------
    // Declarativos: o renderer lê os parâmetros onde escolhe os quadros da
    // fonte (o mesmo optical flow do Movimento suave). Só o vídeo; o som não muda.
    // Retime óptico e Motion Blur por vetores: os mesmos controles dos plugins
    // de retime por vetores e de desfoque por vetores (especificação clean-room
    // em docs/architecture/VECTOR_BLUR_OPTICAL_RETIME.md).
    inline constexpr const char* kOpticalRetime         = "aurea.time.optical_retime";
    inline constexpr const char* kVectorMotionBlur      = "aurea.time.vector_motion_blur";
    // Os de 0.1.8–1.1.x (Flow Retime e Flow Motion Blur) saíram do catálogo em
    // 1.2.0: só a chave fica, para abrir projeto antigo convertido
    // (effects/FlowTimeMigrate.cpp) e importar colagem antiga.
    inline constexpr const char* kFlowRetimeLegacy      = "aurea.time.flow_retime";
    inline constexpr const char* kFlowMotionBlurLegacy  = "aurea.time.flow_motion_blur";
    // --- Pacote CC (comportamento dos efeitos "CC" dos editores de movimento) ---
    // CCEffects.cpp, CCStylizeEffects.cpp e CCTransitions.cpp. Nomes exibidos
    // genéricos; o nome "CC" fica só nas palavras de busca.
    inline constexpr const char* kKaleidoscope         = "aurea.distort.kaleidoscope";
    inline constexpr const char* kSphereWrap           = "aurea.distort.sphere_wrap";
    inline constexpr const char* kCylinderWrap         = "aurea.distort.cylinder_wrap";
    inline constexpr const char* kTwister              = "aurea.distort.twister";
    inline constexpr const char* kFlowPinch            = "aurea.distort.flow_pinch";
    inline constexpr const char* kGriddler             = "aurea.distort.griddler";
    inline constexpr const char* kRepeatTile           = "aurea.stylize.repeat_tile";
    inline constexpr const char* kSmear                = "aurea.distort.smear";
    inline constexpr const char* kSplit                = "aurea.distort.split";
    inline constexpr const char* kSlant                = "aurea.distort.slant";
    inline constexpr const char* kTiler                = "aurea.stylize.tiler";
    inline constexpr const char* kHexTile              = "aurea.stylize.hex_tile";
    inline constexpr const char* kVectorBlur           = "aurea.blur.vector_blur";
    inline constexpr const char* kLightBurst           = "aurea.light.light_burst";
    inline constexpr const char* kStarField            = "aurea.stylize.star_field";
    inline constexpr const char* kThresholdRgb         = "aurea.color.threshold_rgb";
    inline constexpr const char* kColorOffset          = "aurea.color.color_offset";
    inline constexpr const char* kScatter              = "aurea.stylize.scatter";
    inline constexpr const char* kBlobby               = "aurea.stylize.blobby";
    inline constexpr const char* kGlass                = "aurea.stylize.glass";
    inline constexpr const char* kKernel               = "aurea.stylize.kernel";
    inline constexpr const char* kSpotlight            = "aurea.light.spotlight";
    inline constexpr const char* kDrizzle              = "aurea.distort.drizzle";
    inline constexpr const char* kJaws                 = "aurea.transition.jaws";
    inline constexpr const char* kScaleWipe            = "aurea.transition.scale_wipe";
    inline constexpr const char* kRadialScaleWipe      = "aurea.transition.radial_scale_wipe";
    inline constexpr const char* kBurnFilm             = "aurea.transition.burn_film";
    inline constexpr const char* kBlockLoad            = "aurea.transition.block_load";
    // --- 0.1.8 BETA 2 ---
    /// Saber (Luz): núcleo + brilho de energia (SaberEffect.cpp).
    inline constexpr const char* kSaber                = "aurea.light.saber";
    /// Luma Dissolve (Transição): some/aparece pelo brilho (LumaDissolveEffect.cpp).
    inline constexpr const char* kLumaDissolve         = "aurea.transition.luma_dissolve";
    // --- 0.2.5 ---
    /// Progresso do desenho (Desenho): o desenho aparece traço a traço — corte
    /// exato dos contornos na camada vetorial (Effect::vector_progress), varredura
    /// nas outras (DrawingProgressEffect.cpp).
    inline constexpr const char* kDrawingProgress      = "aurea.draw.drawing_progress";
    // --- 0.3.0 ---
    /// Constelação (3D): pontos 3D ligados por linhas quando perto, com faces,
    /// ruído, campo esférico e a câmera da composição (ConstellationEffect.cpp).
    inline constexpr const char* kConstellation        = "aurea.generate.constellation";
    /// Aprimorar (Nitidez): restauração espaço-temporal no espírito dos
    /// modelos de aprimoramento de vídeo (compressão, ruído, detalhe, halos,
    /// serrilhado, grão), com estimativa automática na GPU e vizinhos no
    /// tempo compensados por optical flow (EnhanceEffect.cpp).
    inline constexpr const char* kEnhance              = "aurea.enhance.video";
    /// Copiar fundo (Utilitário): a camada vira uma janela; os efeitos depois
    /// dele agem nas camadas abaixo, só dentro dela (CopyBackgroundEffect.cpp,
    /// a divisão da pilha em Renderer::prepare).
    inline constexpr const char* kCopyBackground       = "aurea.utility.copy_background";
    /// Liquid Glass: a peça de vidro sobre o que está embaixo (LiquidGlassEffect.cpp).
    /// Em texto e forma a camada vira o vidro (a divisão em Renderer::prepare).
    inline constexpr const char* kLiquidLens           = "aurea.stylize.liquid_lens";
    /// 1.1.6 "Cena 3D" (IA): a foto/PNG/vídeo vira malha com profundidade
    /// real para a câmera 3D (DepthReliefEffect.cpp) e a luz volumétrica com
    /// névoa e poeira pela profundidade (VolumetricLightEffect.cpp).
    inline constexpr const char* kDepthRelief          = "aurea.ai.depth_relief";
    inline constexpr const char* kVolumetricLight      = "aurea.ai.volumetric_light";
    inline constexpr const char* kDepthLight           = "aurea.ai.depth_light";
}

[[nodiscard]] inline constexpr bool supports_null_effect(EffectTypeId type) noexcept {
    return type == effect_type_id(effect_keys::kShake) ||
           type == effect_type_id(effect_keys::kMotionTile) ||
           type == effect_type_id(effect_keys::kParentingHelper);
}

/// Teto do atraso do Detectar movimento (quadros). O renderer decodifica a
/// fonte nesse instante; o parâmetro 0 do efeito é o atraso.
inline constexpr i32 kMotionDetectMaxDelay = 30;

/// Teto dos "Quadros segurados" do Datamosh: o quadro de referência fica preso
/// por até isto antes de renovar (o renderer busca a fonte em t − fase).
inline constexpr i32 kDatamoshMaxHold = 30;

} // namespace aurea
