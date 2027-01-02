// =============================================================================
//  Peças internas dos efeitos embutidos. Não é cabeçalho público: o resto do
//  motor fala com efeito só pela API de Effect.hpp.
// =============================================================================
#pragma once

#include "aurea/effects/EffectRegistry.hpp"
#include "aurea/effects/MotionTile.hpp"

namespace aurea::builtin {
void register_matte_choker(EffectRegistry& r);

void register_color_effects(EffectRegistry& r);
void register_blur_effects(EffectRegistry& r);
void register_fast_blur_reference(EffectRegistry& r);
void register_glow_effect(EffectRegistry& r);
void register_transform_effect(EffectRegistry& r);
void register_motion_tile_effect(EffectRegistry& r);
void register_keying_effects(EffectRegistry& r);
void register_expression_controls(EffectRegistry& r);
void register_echo_effect(EffectRegistry& r);
void register_distort_effects(EffectRegistry& r);
/// 0.4.6: Redemoinho, Coordenadas polares, Túnel, Lupa, Sombra longa, Bordas
/// ásperas, Curvas de nível, Brilho interno, Raio e Células (GapEffects046.cpp).
void register_gap_effects_046(EffectRegistry& r);
void register_surface_deform_effects(EffectRegistry& r);
void register_bend_effect(EffectRegistry& r);
void register_page_turn_effect(EffectRegistry& r);
void register_optical_stylize_effects(EffectRegistry& r);
/// Liquid Glass (LiquidGlassEffect.cpp). No fim.
void register_liquid_lens_effect(EffectRegistry& r);
void register_stylize_effects(EffectRegistry& r);
void register_light_effects(EffectRegistry& r);
void register_glitch_effects(EffectRegistry& r);
void register_temporal_effects(EffectRegistry& r);
void register_cartoon_motion_effect(EffectRegistry& r);
void register_twitch_reference_effect(EffectRegistry& r);
void register_random_edits_effect(EffectRegistry& r);
void register_transition_effects(EffectRegistry& r);
void register_radial_wipe_reference(EffectRegistry& r);
/// AE reference batch A (RadialBlurReferenceEffect.cpp and siblings). At the end.
void register_reference_batch_a(EffectRegistry& r);
void register_reference_batch_c(EffectRegistry& r);
/// Lote 1.1.5 (Fx115.cpp): DogVision a DistortBlur. No fim.
void register_fx115(EffectRegistry& r);
/// Lote Ajuste (FxAdjust.cpp): Monochrome a ShowBadColors. No fim.
void register_fx_adjust(EffectRegistry& r);
/// Lote Desfoque 1 (FxBlur.cpp): FilterBlur a MedianChannels. No fim.
void register_fx_blur(EffectRegistry& r);
/// Lote Desfoque 2 (FxBlur2.cpp): DetailSharpen a PrismDefocus. No fim.
void register_fx_blur2(EffectRegistry& r);
/// Lote Distorcer 1 (FxDistort.cpp): WarpTransform a WarpMagnify. No fim.
void register_fx_distort(EffectRegistry& r);
/// Lote Estilizar 1 (FxStylize.cpp): Solarize a Mosaic. No fim.
void register_fx_stylize(EffectRegistry& r);
/// Lote Transições 1 (FxWipe.cpp): cortinas WipeCircle a WipeDiffuse e Dissolve. No fim.
void register_fx_wipe(EffectRegistry& r);
/// Lote Transições 2 (FxDissolve.cpp): DissolveLuma a DissolvePuddle. No fim.
void register_fx_dissolve(EffectRegistry& r);
/// Lote Renderizar 1 (FxRender.cpp): gradientes, grade e forma. No fim.
void register_fx_render(EffectRegistry& r);
/// Lote Transições 3 (FxMotionTransition.cpp): SwishPan, CardFlip, Swish3D. No fim.
void register_fx_motion_transition(EffectRegistry& r);
/// Lote Estilizar 3 (FxStylize3.cpp): relevo, posterizar, difusão e neblina. No fim.
void register_fx_stylize3(EffectRegistry& r);
/// Lote Estilizar 4 (FxStylize4.cpp): meio-tom, linhas e grão. No fim.
void register_fx_stylize4(EffectRegistry& r);
/// Lote Composição (FxComposite.cpp): Layer, MathOps, MatteOps, ZComp, EdgeFlash. No fim.
void register_fx_composite(EffectRegistry& r);
void register_fx_time(EffectRegistry& r);
void register_fx_light(EffectRegistry& r);
void register_fx_strip(EffectRegistry& r);
void register_fx_wipe_noise(EffectRegistry& r);
void register_fx_clouds(EffectRegistry& r);
void register_fx_texture(EffectRegistry& r);
void register_fx_wipe_noise2(EffectRegistry& r);
/// AE reference batch B (CardReferenceEffects.cpp, ShatterReferenceEffect.cpp). At the end.
void register_reference_batch_b(EffectRegistry& r);
/// AE reference batch A2: Detail-preserving Upscale (UpscaleReferenceEffect.cpp). At the end.
void register_upscale_reference(EffectRegistry& r);
void register_radial_blur_reference(EffectRegistry& r);
void register_radial_shadow_reference(EffectRegistry& r);
void register_optical_effects(EffectRegistry& r);
void register_sampled_blur_effects(EffectRegistry& r);
void register_pattern_effects(EffectRegistry& r);
void register_corner_pin_effect(EffectRegistry& r);
void register_media_lab_effects(EffectRegistry& r);
void register_studio_light_effects(EffectRegistry& r);
void register_tracery_effect(EffectRegistry& r);
// Pacote de paridade (registrados no fim: a ordem dos antigos não muda).
void register_motion_behavior_effects(EffectRegistry& r);
void register_shape_transition_effects(EffectRegistry& r);
void register_finishing_effects(EffectRegistry& r);
// Geradores (ruído fractal, degradês, espectro de áudio) e recorte
// (contorno da silhueta, refinar recorte). Também no fim.
void register_generate_effects(EffectRegistry& r);
void register_aurora_effect(EffectRegistry& r);
void register_reflective_floor(EffectRegistry& r);   // 0.4.1: ReflectiveFloorEffect.cpp
void register_color_grade_effect(EffectRegistry& r);
void register_matte_effects(EffectRegistry& r);
// O VHS de Estilizar (o look de fita com OSD). Também no fim.
void register_vhs_look_effect(EffectRegistry& r);
// Mapa de profundidade (IA). O último de todos.
void register_depth_effects(EffectRegistry& r);
void register_rotobrush_effect(EffectRegistry& r);
void register_background_remove_effect(EffectRegistry& r);   // 0.4.5: BackgroundRemoveEffect.cpp
void register_lens_distortion_effect(EffectRegistry& r);
void register_grid_layout_effects(EffectRegistry& r);
// Pacote de áudio (efeitos de som + Forma de onda, Espectro e Bolas). Depois de todos.
void register_audio_pack_effects(EffectRegistry& r);
// Particular (as partículas do app antigo). Depois do pacote de áudio.
void register_particular_effect(EffectRegistry& r);
// Tremor em trancos (do app antigo). Depois de todos.
void register_twitch_effect(EffectRegistry& r);
void register_move_along_path_effect(EffectRegistry& r);
void register_procedural_wipes(EffectRegistry& r);
void register_lens_gradient(EffectRegistry& r);
void register_pixel_encoder(EffectRegistry& r);
void register_starglow(EffectRegistry& r);
void register_pix_dither(EffectRegistry& r);
void register_color_quantize_effects(EffectRegistry& r);
void register_glow_scan_effect(EffectRegistry& r);
void register_video_glitch(EffectRegistry& r);
void register_displace_transform(EffectRegistry& r);
void register_raster_extrude(EffectRegistry& r);
void register_depth_relief_effect(EffectRegistry& r);
void register_volumetric_light_effect(EffectRegistry& r);
void register_depth_light_effect(EffectRegistry& r);
/// Animar parte 3D, Esconder partes 3D, Trocar textura 3D, 3D Shatter e
/// 3D Stroke (Object3DEffects.cpp). No fim.
void register_object3d_effects(EffectRegistry& r);
/// Explosão (Explode3DEffect.cpp; o movimento 3D em scene3d/Explode3D.cpp).
void register_explode3d_effect(EffectRegistry& r);
/// Flow Retime (câmera lenta por optical flow) e Flow Motion Blur
/// (FlowTimeEffects.cpp). No fim.
void register_flow_time_effects(EffectRegistry& r);
/// Shape 3D Layout (PatternEffects.cpp): o Text 3D Layout das formas 3D.
void register_shape3d_layout_effect(EffectRegistry& r);
/// Nuvem 3D (PatternEffects.cpp): tipo, forma, luz, movimento e qualidade da
/// forma 3D Nuvem (scene3d/Cloud3D.hpp). Só vale em camada de nuvem.
void register_cloud3d_effect(EffectRegistry& r);
/// Detectar movimento (MotionDetectEffect.cpp). Sempre no fim.
void register_motion_detect_effect(EffectRegistry& r);
/// Emulador CRT, Tremor dissolvente e Mapa de deslocamento (RetroDisplaceEffects.cpp).
void register_retro_displace_effects(EffectRegistry& r);
/// Datamosh (DatamoshEffect.cpp). Sempre no fim.
void register_datamosh_effect(EffectRegistry& r);
void register_aurea_mosh_effect(EffectRegistry& r);
void register_pixel_galatic_effect(EffectRegistry& r);
void register_motion_extras(EffectRegistry& r);
void register_repeat_extras(EffectRegistry& r);
void register_scene3d_tools(EffectRegistry& r);
void register_keying_extras(EffectRegistry& r);
/// Desintegrar (DisintegrateEffect.cpp). No fim.
void register_disintegrate_effect(EffectRegistry& r);
/// Malha de deformação (MeshWarpEffect.cpp). No fim.
void register_mesh_warp_effect(EffectRegistry& r);
/// Fantoche — pinos com ARAP (PuppetEffect.cpp). No fim.
void register_puppet_effect(EffectRegistry& r);
/// Rig 2D de rosto — parâmetros de rosto sem IA (FaceRigEffect.cpp). No fim.
void register_face_rig_effect(EffectRegistry& r);
void register_face_rig_part_effect(EffectRegistry& r);   // Rig 2D v2: partes separadas
/// 1.2.0 (F9): Deformadores estilo Live2D (DeformersEffect.cpp). No fim.
void register_deformers_effect(EffectRegistry& r);
/// 1.2.6: mudador de voz e nivelar volume (AudioVoiceEffects.cpp). No fim.
void register_audio_voice_effects(EffectRegistry& r);
/// Pacote CC: distorções/ladrilhos (CCEffects.cpp), estilo/luz/cor
/// (CCStylizeEffects.cpp) e transições (CCTransitions.cpp). No fim.
void register_cc_distort_effects(EffectRegistry& r);
void register_cc_stylize_effects(EffectRegistry& r);
void register_cc_transitions(EffectRegistry& r);
/// Saber (SaberEffect.cpp) e Luma Dissolve (LumaDissolveEffect.cpp). No fim.
void register_saber_effect(EffectRegistry& r);
void register_luma_dissolve_effect(EffectRegistry& r);
/// Progresso do desenho (DrawingProgressEffect.cpp) — 0.2.5. No fim.
void register_drawing_progress_effect(EffectRegistry& r);
/// Constelação (ConstellationEffect.cpp) — 0.3.0. No fim.
void register_constellation_effect(EffectRegistry& r);
/// Aprimorar (EnhanceEffect.cpp) — 0.3.0. No fim.
void register_enhance_effect(EffectRegistry& r);
/// Copiar fundo (CopyBackgroundEffect.cpp) — 0.3.0. No fim.
void register_copy_background_effect(EffectRegistry& r);
/// AureaHyper (HyperEffects.cpp): Hyper Upscale, Hyper Clean e Hyper Motion. No fim.
void register_hyper_effects(EffectRegistry& r);
/// 0.4.5 (pedidos de usuários): Tile Shift, Hexagon Tile Rotate/Shift
/// (TileShiftEffects.cpp), Hollow Box (HollowBoxEffect.cpp) e Time
/// Displacement (TimeDisplacementEffect.cpp). No fim.
void register_tile_shift_effects(EffectRegistry& r);
void register_hollow_box_effect(EffectRegistry& r);
void register_time_displacement_effect(EffectRegistry& r);
/// Pedidos de usuários da 0.4.5. No fim: Reflexo na água, Envolver com luz e
/// Caneta esferográfica (WaterWrapBallpointEffects.cpp), Poeira
/// (DisintegrateEffect.cpp) e Looks de cinema (ColorGradeEffect.cpp).
void register_water_wrap_ballpoint_effects(EffectRegistry& r);
void register_dust_transition(EffectRegistry& r);
void register_color_looks_effect(EffectRegistry& r);
/// Lote "AE 2026" (AeEffects2026Color/Stylize/Generate.cpp): os efeitos do AE
/// que faltavam, especificados pelo comportamento. Sempre no FIM.
void register_ae_effects_2026(EffectRegistry& r);
/// Headbop (HeadbopEffect.cpp, 0.5.2): a pessoa balança na batida. No fim.
void register_headbop_effect(EffectRegistry& r);
/// Pacote "Mar" (SeaEffects.cpp, 0.5.2): Oceano, Embaixo d'água, Cáusticas e
/// Onda na praia. No fim.
void register_sea_effects(EffectRegistry& r);
/// Textura (TextureOverlayEffect.cpp, 0.5.2): papel, grão, poeira, concreto,
/// lona, grunge, meio-tom... por cima da camada. No fim.
void register_texture_overlay_effect(EffectRegistry& r);

/// O bloco de uniforms dos efeitos novos, num layout só.
///
/// Um efeito novo não inventa layout: ele preenche este bloco e o shader lê
/// `p0..p3`, `color` e `texel` nos mesmos lugares. Uniformizar isto é o que
/// permite revisar dez efeitos de uma vez sem reler dez blocos diferentes — e
/// é o que impede o erro clássico de desalinhamento em std140.
struct EffectUniforms {
    Vec4 uvMap{};    ///< uv de entrada = uv da saída * xy + zw
    Vec4 texel{};    ///< x = 1/largura, y = 1/altura, z/w = texels por pixel da layer
    Vec4 p0{};
    Vec4 p1{};
    Vec4 p2{};
    Vec4 p3{};
    Vec4 color{};    ///< tinta/cor do efeito, linear
};
static_assert(sizeof(EffectUniforms) == 112, "layout std140 dos uniforms de efeito");

/// Um passe de tela cheia que NÃO muda a região: lê a entrada, escreve a saída
/// do mesmo tamanho e densidade. É o corpo de quase todo efeito — o que sobra
/// para o efeito é a conta e o preenchimento dos uniforms.
[[nodiscard]] Status single_pass(EffectBuildContext& ctx, ShaderId frag, const LayerImage& input,
                                 const EffectUniforms& u, const char* name, LayerImage& out);

/// Uniforms já com o mapa de uv e a escala de texel preenchidos para um passe
/// que mantém a região (o caso de [single_pass]).
[[nodiscard]] EffectUniforms base_uniforms(const LayerImage& input) noexcept;

/// Restore reduced input density when an affine shrinks the image, capped at
/// the frame's working density. Avoid a second resolution loss after tiling.
[[nodiscard]] f32 affine_texel_density(const LayerImage& input, const Mat4& m, f32 workingDensity) noexcept;

/// Saída transparente de 1×1 (nada a desenhar).
[[nodiscard]] Status empty_pass(EffectBuildContext& ctx, const LayerImage& input, const char* name, LayerImage& out);

/// Um passe de REAMOSTRAGEM AFIM: a saída lê a entrada pela inversa de `m`,
/// com a região da caixa transformada. É o corpo do Transformar e do Shake —
/// os dois são "mover a imagem no plano", só que um pelo usuário e o outro
/// por um sorteio determinístico.
[[nodiscard]] Status affine_pass(EffectBuildContext& ctx, const LayerImage& input, const Mat4& m,
                                 const LayerPlacement* placement, f32 opacity, const char* name,
                                 f32 margin, LayerImage& out, f32 workingDensity);

/// Pedido de gaussiano, em pixels de LAYER. O construtor converte para texels
/// pela densidade da entrada e reduz a imagem enquanto o sigma passar de 8
/// texels — o custo por pixel fica limitado, qualquer que seja o raio.
struct BlurRequest {
    f32  sigmaX = 0.0f;
    f32  sigmaY = 0.0f;
    bool repeatEdges = false;
    Rect outRegion{};
    /// `outRegion` foi RECORTADA ao quadro visível (spread_region cortou): a
    /// redução e o passe horizontal trabalham numa área maior (saída + 3σ),
    /// senão a borda do recorte lê transparente e escurece.
    bool clippedRegion = false;
    const char* label = "blur";
    /// Reduz a imagem por 2 enquanto o sigma passar disto (texels). 8 é o
    /// padrão; halos largos e suaves (lóbulos do Deep Glow) aceitam menos —
    /// o borrão sai igual e cada passe custa uma fração.
    f32 maxSigmaTexels = 8.0f;
};

[[nodiscard]] Status build_gaussian(EffectBuildContext& ctx, const LayerImage& input,
                                    const BlurRequest& request, LayerImage& out);

enum class BlurKernel { Gaussian, Box, Triangle };

[[nodiscard]] Status build_separable_blur(EffectBuildContext& ctx, const LayerImage& input,
                                          const BlurRequest& request, BlurKernel kernel, LayerImage& out);

/// Região de saída de um efeito que espalha luz: a entrada expandida pela
/// extensão do kernel, recortada ao que o quadro mostra (mais a margem que os
/// efeitos seguintes leem). Sem o recorte, um blur numa layer em 1000% de
/// escala alocaria uma textura do tamanho da layer inteira ampliada.
[[nodiscard]] Rect spread_region(const Rect& input, f32 extendX, f32 extendY,
                                 const LayerPlacement* placement, f32 margin) noexcept;

/// Brilho em oitavas (GlowEffect.cpp): o algoritmo 1 do Brilho e do Brilho
/// profundo. Frações em 0..1; raio em px da layer.
struct OctaveGlow {
    f32  threshold = 0.4f;   ///< limiar no valor sRGB do canal mais forte
    f32  softness = 0.4f;    ///< joelho do limiar
    f32  radius = 55.0f;     ///< alcance: quantas oitavas acendem
    f32  falloff = 0.15f;    ///< quanto cada oitava larga perde
    f32  exposure = 1.4f;    ///< multiplica a luz somada
    Vec4 color{1, 1, 1, 1};  ///< cor (linear)
    f32  tintAmount = 1.0f;
    f32  chromatic = 0.0f;
    bool addMode = false;    ///< soma limitada em vez de tela + mapa de tom
    bool glowOnly = false;
    // AE 2026 (Brilho): padrões = o desenho de sempre (o Brilho profundo não muda).
    bool basedOnAlpha = false;   ///< o brilho nasce do alfa, não da cor
    u32  composite = 0;          ///< 0 na frente (tela), 1 atrás da camada, 2 nenhum (só o brilho)
    bool abColors = false;       ///< cores A e B pelo brilho, em vez da cor única
    Vec4 colorA{1, 1, 1, 1};
    Vec4 colorB{0, 0, 0, 1};
    u32  looping = 2;            ///< 0 dente A-B, 1 dente B-A, 2 triângulo A-B-A, 3 triângulo B-A-B
    f32  loops = 1.0f;
    f32  phase = 0.0f;           ///< voltas
    f32  midpoint = 0.5f;
    /// AE 2026 (Glow Dimensions): 0 horizontal e vertical (o de sempre),
    /// 1 só horizontal, 2 só vertical — a pirâmide só reduz/espalha naquele eixo.
    u32  dimensions = 0;
};
/// Margem (px da layer) que o brilho ocupa além da entrada.
[[nodiscard]] f32 octave_glow_reach(f32 radius) noexcept;
void octave_glow_pipelines(std::vector<PipelineKey>& out, SurfaceFormat work);
[[nodiscard]] Status build_octave_glow(EffectBuildContext& ctx, const OctaveGlow& g, const LayerPlacement* placement,
                                       const LayerImage& input, f32 margin, LayerImage& out);

} // namespace aurea::builtin
