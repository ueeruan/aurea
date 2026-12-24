// =============================================================================
//  Aurea / project / AeImportTable.cpp
//
//  A TABELA: efeito do After Effects (matchName) → efeito do Aurea, parâmetro
//  a parâmetro. Números e nomes dos parâmetros do AE vêm dos presets
//  instalados (build/reference/ae2026/ae_effect_params.json, ordem da
//  interface); os ids do Aurea foram conferidos no registro dos efeitos
//  (`mapping_problems` acusa qualquer divergência — teste AeImport).
//
//  Unidades do lado AE = o valor gravado no .ffx/devolvido pelo scripting:
//  opacidade da Sombra projetada e limiar do Brilho em 0..255, níveis em
//  0..1, opacidade do Preencher em fração; pontos em px da camada (o .ffx
//  guarda fração do tamanho — o leitor converte); cores RGBA 0..1 sRGB.
//
//  Menus do AE contam o separador "(-" como item: os mapas abaixo seguem a
//  lista de `pdnm` com os separadores (−1 = opção sem equivalente → relatada).
//
//  Só entra efeito que o Aurea tem de verdade; os outros ficam na tabela com
//  `key` nulo e o motivo, para o relatório dizer o que é.
// =============================================================================
#include "AeImportBind.hpp"

#include "aurea/effects/EffectRegistry.hpp"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <iterator>

namespace aurea::ae {
namespace detail {
namespace {

constexpr PRule P(u16 ae, const char* name, const char* id, PConv c = PConv::Same, f64 k = 1.0, f64 b = 0.0,
                  u8 comp = 0, u8 tcomp = 0xFF) {
    PRule r;
    r.ae = ae; r.aeName = name; r.id = id; r.conv = c; r.k = k; r.b = b; r.comp = comp; r.tcomp = tcomp;
    return r;
}
template <usize N>
constexpr PRule E(u16 ae, const char* name, const char* id, const i8 (&map)[N]) {
    PRule r;
    r.ae = ae; r.aeName = name; r.id = id; r.conv = PConv::Enum; r.map = map; r.mapN = static_cast<u8>(N);
    return r;
}
/// Sem equivalente: relatado quando o valor ≠ `def` ou animado.
constexpr PRule U(u16 ae, const char* name, f64 def) {
    PRule r;
    r.ae = ae; r.aeName = name; r.conv = PConv::None; r.def = def; r.hasDef = true;
    return r;
}
/// Sem equivalente e sem efeito visual aqui (qualidade, opção de interface).
constexpr PRule I(u16 ae, const char* name) {
    PRule r;
    r.ae = ae; r.aeName = name; r.conv = PConv::None; r.silent = true;
    return r;
}

// --- mapas de menu (índice = valor do AE, 1..) --------------------------------
constexpr i8 kMinus1[] = {-1, 0, 1, 2, 3, 4, 5, 6, 7, 8, 9};      // valor − 1
constexpr i8 kFractalType[] = {-1, 0, -1, 1, 1, 2, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1};
constexpr i8 kNoiseType[] = {-1, 0, 1, 2, 3};
constexpr i8 kOverflow[] = {-1, 0, 1, 2, 0};
// None, Normal, (-, Add, Multiply, Screen, Overlay, Soft Light, Hard Light → Normal|Mult|Tela|Sobrepor|Adicionar
constexpr i8 kGenBlend[] = {-1, 0, 0, -1, 4, 1, 2, 3, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1};
constexpr i8 kGlowComposite[] = {-1, 0, 0, 1};                  // On Top, Behind, None
constexpr i8 kGlowOperation[] = {-1, -1, 0, 1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1};
constexpr i8 kInvertAlpha[] = {-1, 0, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, 1};
constexpr i8 kMinimaxOp[] = {-1, 1, 0, 2, 3};                    // Min → Erodir, Max → Dilatar
constexpr i8 kMinimaxChannel[] = {-1, 2, 3, -1, -1, -1, 1};
constexpr i8 kWavePin[] = {-1, 0, 1, 2, -1, 3, 4, 5, 6, -1, 7, 8};
constexpr i8 kTurbDisplace[] = {-1, 0, 1, 2, -1, 3, 4, 5, -1, 6, 7, 8};
constexpr i8 kTurbPinning[] = {-1, 0, -1, 1, 2, 3, 4, 5, 6, 7, -1, 8, 9, 10, 11, 12, 13, 14};
constexpr i8 kRadialFastZoom[] = {-1, 0, 1, 2};
constexpr i8 kColoramaInput[] = {-1, 0, 2, 3, 4, 1, -1, -1, -1, -1, -1};
// AE 2026
constexpr i8 kTwoChoice[] = {-1, 0, 1};
constexpr i8 kMinus1Long[] = {-1, 0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16, 17, 18, 19, 20};
constexpr i8 kGlowBasedOn[] = {-1, 1, 0};                        // Alpha Channel, Color Channels
constexpr i8 kGlowCompositeMode[] = {-1, 0, 1, 2};               // On Top, Behind, None
constexpr i8 kLevelsChannel[] = {-1, 0, 1, 2, 3, 4};
constexpr i8 kLevelsClip[] = {-1, 1, 0, 1};                       // On, Off, Off for 32 bpc
// RGB, R, G, B, (-, HLS, Hue, Lightness, Saturation, (-, YIQ, Luminance, I, Q, (-, Alpha
constexpr i8 kInvertChannel[] = {-1, 0, 1, 2, 3, -1, 4, 5, 6, 7, -1, 8, 9, 10, 11, -1, 12};
constexpr i8 kInvertColorAll[] = {-1, 1, 1, 1, 1, -1, 1, 1, 1, 1, -1, 1, 1, 1, 1, -1, 0};
// None, Normal, Stencil Alpha, (-, Add, Multiply, Screen, Overlay → Nenhum, Normal, Estêncil, Somar, Mult., Tela, Sobrepor
constexpr i8 kCircleBlend[] = {-1, 0, 1, 6, -1, 2, 3, 4, 5, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1};
// Uniform Random, Squared Random, (-, Uniform Animation, Squared Animation
constexpr i8 kNoiseAlphaType[] = {-1, 0, 1, -1, 2, 3};

// --- parâmetros por efeito (ordem da interface do AE) -------------------------
constexpr PRule kSlider[] = {P(1, "Slider", "slider")};
constexpr PRule kAngle[] = {P(1, "Angle", "angle")};
constexpr PRule kCheckbox[] = {P(1, "Checkbox", "checkbox", PConv::Bool)};
constexpr PRule kColor[] = {P(1, "Color", "color", PConv::Color)};
constexpr PRule kPoint[] = {P(1, "Point", "point", PConv::PointPx)};
// AE expressions (lote E): Dropdown Menu (o valor do AE é 1..; o Aurea guarda
// o índice 0.. e a expressão volta a ler 1..), Layer (a camada escolhida não
// vem no preset: fica para escolher aqui) e 3D Point Control.
constexpr PRule kDropdown[] = {E(1, "Menu", "menu", kMinus1Long)};
constexpr PRule kLayerControl[] = {U(1, "Layer", 0)};
constexpr PRule kPoint3D[] = {P(1, "3D Point", "point3d")};

constexpr PRule kGeometry2[] = {
    P(1, "Anchor Point", "anchor", PConv::PointRel),
    P(2, "Position", "position", PConv::PointRel),
    I(11, "Uniform Scale"),
    // Escala uniforme (o padrão do AE): "Scale Height" vale para os dois eixos.
    P(3, "Scale Height", "scale", PConv::Same, 1, 0, 0, 1),
    P(3, "Scale Height", "scale", PConv::Same, 1, 0, 0, 0),
    I(4, "Scale Width"),
    P(5, "Skew", "skew"),
    P(6, "Skew Axis", "skew_axis"),
    P(7, "Rotation", "rotation"),
    P(8, "Opacity", "opacity"),
    I(9, "Use Composition's Shutter Angle"),
    I(10, "Shutter Angle"),
    I(12, "Sampling"),
};

constexpr PRule kFractalNoise[] = {
    E(1, "Fractal Type", "fractal_type", kFractalType),
    E(2, "Noise Type", "noise_type", kNoiseType),
    P(3, "Invert", "invert", PConv::Bool),
    P(4, "Contrast", "contrast"),
    P(5, "Brightness", "brightness"),
    E(6, "Overflow", "overflow", kOverflow),
    P(8, "Rotation", "rotation"),
    I(9, "Uniform Scaling"),
    P(10, "Scale", "scale", PConv::Same, 2.0),
    U(11, "Scale Width", 100),
    U(12, "Scale Height", 100),
    P(13, "Offset Turbulence", "offset", PConv::PointCenter),
    I(31, "Perspective Offset"),
    P(15, "Complexity", "complexity"),
    P(17, "Sub Influence (%)", "sub_influence"),
    U(18, "Sub Scaling", 56),
    U(19, "Sub Rotation", 0),
    U(20, "Sub Offset", 0),
    I(21, "Center Subscale"),
    P(23, "Evolution", "evolution"),
    U(25, "Cycle Evolution", 0),
    U(26, "Cycle (in Revolutions)", 1),
    P(27, "Random Seed", "seed"),
    P(29, "Opacity", "opacity"),
    E(30, "Blending Mode", "blend", kGenBlend),
};

constexpr PRule kTritone[] = {
    P(1, "Highlights", "highlights", PConv::Color),
    P(2, "Midtones", "midtones", PConv::Color),
    P(3, "Shadows", "shadows", PConv::Color),
    P(4, "Blend With Original", "mix", PConv::Same, -1, 100),
};

constexpr PRule kLevels[] = {
    E(1, "Channel:", "channel", kLevelsChannel),
    I(2, "Histogram"),
    P(3, "Input Black", "input_black", PConv::Same, 255),
    P(4, "Input White", "input_white", PConv::Same, 255),
    P(5, "Gamma", "gamma"),
    P(6, "Output Black", "output_black", PConv::Same, 255),
    P(7, "Output White", "output_white", PConv::Same, 255),
    E(8, "Clip To Output Black", "clip_to_output_black", kLevelsClip),
    E(9, "Clip To Output White", "clip_to_output_white", kLevelsClip),
};

constexpr PRule kBoxBlur[] = {
    P(1, "Blur Radius", "radius"),
    U(2, "Iterations", 3),
    U(3, "Blur Dimensions", 1),
    P(4, "Repeat Edge Pixels", "repeat_edges", PConv::Bool),
};

constexpr PRule kLinearWipe[] = {
    P(1, "Transition Completion", "completion"),
    P(2, "Wipe Angle", "angle"),
    P(3, "Feather", "feather", PConv::PxPercentMax),
};

constexpr PRule kGlow[] = {
    E(1, "Glow Based On", "glow_based_on", kGlowBasedOn),
    P(2, "Glow Threshold", "threshold", PConv::Same, 100.0 / 255.0),
    P(3, "Glow Radius", "radius"),
    P(4, "Glow Intensity", "intensity"),
    E(5, "Composite Original", "glow_only", kGlowComposite),
    E(5, "Composite Original", "composite_original", kGlowCompositeMode),
    E(6, "Glow Operation", "add_mode", kGlowOperation),
    I(7, "Glow Colors"),
    E(8, "Color Looping", "color_looping", kMinus1),
    P(9, "Color Loops", "color_loops"),
    P(10, "Color Phase", "color_phase"),
    P(11, "A & B Midpoint", "ab_midpoint"),
    P(12, "Color A", "color_a", PConv::Color),
    P(13, "Color B", "color_b", PConv::Color),
    E(14, "Glow Dimensions", "glow_dimensions", kMinus1),   // H e V, Horizontal, Vertical
};

// PEDG 1.6.6: parameter numbers are matchName suffixes, not UI positions.
// REA ParamSetup and the installed host property enumeration agree on these IDs.
constexpr PRule kDeepGlow[] = {
    I(72, "Version"), I(73, "Vendor"), I(74, "Renderer"), I(75, "Shader Version"),
    P(1, "Radius", "ref_radius"),
    P(2, "Exposure", "ref_exposure"),
    P(4, "Threshold", "ref_threshold"),
    P(5, "Threshold Smooth", "ref_threshold_smooth"),
    U(56, "Layer", 0), // AE layer indices need composition-level reference resolution.
    E(57, "Mask Mode", "ref_mask_mode", kTwoChoice),
    P(59, "Invert", "ref_mask_invert", PConv::Bool),
    E(8, "Blend Mode", "ref_blend", kTwoChoice),
    P(35, "Smooth Blending", "ref_smooth_blending", PConv::Bool),
    P(11, "Spread", "ref_spread"),
    P(43, "Auto Detect Gamma", "ref_auto_gamma", PConv::Bool),
    P(9, "Gamma Correction", "ref_gamma", PConv::Bool),
    P(10, "Aspect Ratio", "ref_aspect"),
    P(52, "Enable Angle", "ref_angle_enabled", PConv::Bool),
    P(53, "Aspect Angle", "ref_angle"),
    P(13, "Enable Chromatic", "ref_chromatic_enabled", PConv::Bool),
    E(14, "Channels", "ref_channels", kMinus1),
    P(15, "Amount", "ref_chromatic_amount"),
    P(37, "Enable Tint", "ref_tint_enabled", PConv::Bool),
    P(38, "Color", "ref_tint_color", PConv::Color),
    E(39, "Mode", "ref_tint_mode", kMinus1),
    P(41, "Mix", "ref_tint_mix"),
    P(47, "Fixed Steps", "ref_fixed_steps", PConv::Bool),
    P(48, "Number of Steps", "ref_steps"),
    P(19, "Downsample", "ref_downsample"),
    P(20, "Steps Multiplier", "ref_steps_multiplier"),
    P(50, "Auto Iterations", "ref_auto_iterations", PConv::Bool),
    P(21, "Glow Iterations", "ref_iterations"),
    E(84, "Buffer Expansion", "ref_buffer_expansion", kTwoChoice),
    P(85, "Aux Expansion", "ref_aux_expansion"),
    P(31, "Enable Dither", "ref_dither_enabled", PConv::Bool),
    P(32, "Monochromatic", "ref_dither_mono", PConv::Bool),
    P(33, "Dither Amount", "ref_dither_amount"),
    E(23, "View", "ref_view", kTwoChoice),
    P(24, "Source Opacity", "ref_source_opacity"),
    P(25, "Unmult", "ref_unmult", PConv::Bool),
    E(55, "Edge Behaviour", "ref_edge_behaviour", kMinus1),
    I(66, "Show Buffers"), I(88, "Draw Dimensions Comp UI"),
    I(86, "Output PreRender Rects"), I(87, "Output Buffer Dimensions"),
    U(89, "View Input CPU", 0),
    P(26, "Left", "ref_left"), P(27, "Top", "ref_top"),
    P(28, "Right", "ref_right"), P(29, "Bottom", "ref_bottom"),
};
constexpr FixedValue kDeepGlowFixed[] = {{"render_mode", {1, 0, 0, 0}}};

constexpr PRule kInvert[] = {
    E(1, "Channel", "invert_color", kInvertColorAll),
    E(1, "Channel", "invert_alpha", kInvertAlpha),
    E(1, "Channel", "channel", kInvertChannel),
    P(2, "Blend With Original", "blend"),
};

constexpr PRule kRamp[] = {
    P(1, "Start of Ramp", "start", PConv::PointRel),
    P(2, "Start Color", "start_color", PConv::Color),
    P(3, "End of Ramp", "end", PConv::PointRel),
    P(4, "End Color", "end_color", PConv::Color),
    E(5, "Ramp Shape", "shape", kMinus1),
    P(6, "Ramp Scatter", "scatter"),
    P(7, "Blend With Original", "blend_original"),
    I(8, "Swap Colors"),
};

constexpr PRule kVenetian[] = {
    P(1, "Transition Completion", "completion"),
    P(2, "Direction", "direction"),
    P(3, "Width", "count", PConv::BlocksH),
    P(4, "Feather", "feather", PConv::PxPercentMax),
};

constexpr PRule kBevelAlpha[] = {
    P(1, "Edge Thickness", "width"),
    P(2, "Light Angle", "angle"),
    P(3, "Light Color", "highlight", PConv::Color),
    P(4, "Light Intensity", "strength", PConv::Same, 100),
};

constexpr PRule kShiftChannels[] = {
    I(1, "Take Alpha From"),
    I(2, "Take Red From"),
    I(3, "Take Green From"),
    I(4, "Take Blue From"),
};

constexpr PRule kTone[] = {
    E(1, "Waveform options", "waveform", kMinus1),
    P(2, "Frequency 1", "frequency1"),
    P(3, "Frequency 2", "frequency2"),
    P(4, "Frequency 3", "frequency3"),
    P(5, "Frequency 4", "frequency4"),
    P(6, "Frequency 5", "frequency5"),
    P(7, "Level", "level"),
};

constexpr PRule kBalanceHls[] = {
    P(1, "Hue", "hue"),
    P(2, "Lightness", "lightness"),
    P(3, "Saturation", "saturation"),
};

constexpr PRule kDropShadow[] = {
    P(1, "Shadow Color", "shadow_color", PConv::Color),
    P(2, "Opacity", "opacity", PConv::Same, 100.0 / 255.0),
    P(3, "Direction", "direction"),
    P(4, "Distance", "distance"),
    P(5, "Softness", "softness"),
    P(6, "Shadow Only", "shadow_only", PConv::Bool),
};

constexpr PRule kMosaic[] = {
    P(1, "Horizontal Blocks", "cell_size", PConv::BlocksW),
    I(2, "Vertical Blocks"),
    I(3, "Sharp Colors"),
};

constexpr PRule kMinimax[] = {
    E(1, "Operation", "mode", kMinimaxOp),
    P(2, "Radius", "radius"),
    E(3, "Channel", "channel", kMinimaxChannel),
    U(4, "Direction", 1),
    I(5, "Don't Shrink Edges"),
};

constexpr PRule kWaveWarp[] = {
    E(1, "Wave Type", "wave_type", kMinus1),
    P(2, "Wave Height", "height"),
    P(3, "Wave Width", "width"),
    P(4, "Direction", "direction"),
    P(5, "Wave Speed", "speed"),
    E(6, "Pinning", "pinning", kWavePin),
    P(7, "Phase", "phase"),
    E(8, "Antialiasing (Best Quality)", "antialias", kMinus1),
};

constexpr PRule kSharpen[] = {P(1, "Sharpen Amount", "amount")};

constexpr PRule kNoise[] = {
    P(1, "Amount of Noise", "intensity"),
    P(2, "Use Color Noise", "monochrome", PConv::Bool, -1, 1),
    I(3, "Clip Result Values"),
};

constexpr PRule kBlockDissolve[] = {
    P(1, "Transition Completion", "completion"),
    P(2, "Block Width", "block_width"),
    P(3, "Block Height", "block_height"),
    P(4, "Feather", "feather"),
    P(5, "Soft Edges (Best Quality)", "soft_edges", PConv::Bool),
};

constexpr PRule kDirectionalBlur[] = {
    // Direção 0 do AE = borrão vertical; o ângulo do Aurea mede o eixo do borrão.
    P(1, "Direction", "angle", PConv::Same, 1, 90),
    P(2, "Blur Length", "radius", PConv::Same, 0.5),
};

constexpr PRule kPosterizeTime[] = {P(1, "Frame Rate", "frame_rate")};

// AE reference batch A2 (Time_Displace.aex). The layer menu defaults to the
// layer itself, which is the Aurea default (no map layer); another AE layer
// needs composition-level index resolution and is left at that default.
constexpr PRule kTimeDisplacementReference[] = {
    I(1, "Time Displacement Layer"),
    P(2, "Max Displacement Time [sec]", "max_time"),
    P(3, "Time Resolution [fps]", "time_resolution"),
    P(4, "If Layer Sizes Differ", "stretch", PConv::Bool),
};

constexpr PRule kGaussian[] = {
    P(1, "Blurriness", "blurriness"),
    E(2, "Blur Dimensions", "dimensions", kMinus1),
    P(3, "Repeat Edge Pixels", "repeat_edges", PConv::Bool),
};

constexpr PRule kFastBlurReference[] = {
    P(1, "Blurriness", "radius"),
    E(2, "Blur Dimensions", "dimensions", kMinus1),
    P(3, "Repeat Edge Pixels", "repeat_edges", PConv::Bool),
};

constexpr PRule kTint[] = {
    P(1, "Map Black To", "map_black", PConv::Color),
    P(2, "Map White To", "map_white", PConv::Color),
    P(3, "Amount to Tint", "amount"),
    I(4, "Swap Colors"),
};

constexpr PRule kColorama[] = {
    E(2, "Get Phase From", "input", kColoramaInput),
    U(4, "Add Phase", 0),
    I(6, "Add Phase From"),
    I(40, "Add Mode"),
    P(8, "Phase Shift", "phase", PConv::Same, 1.0 / 360.0),
    U(10, "Use Preset Palette", 1),
    I(12, "Output Cycle"),
    P(38, "Cycle Repetitions", "cycles"),
    I(14, "Interpolate Palette"),
    U(16, "Modify", 1),
    I(18, "Modify Alpha"),
    I(34, "Change Empty Pixels"),
    I(20, "Matching Color"),
    I(22, "Matching Tolerance"),
    I(24, "Matching Softness"),
    U(26, "Matching Mode", 1),
    I(28, "Mask Layer"),
    U(30, "Masking Mode", 1),
    I(32, "Composite Over Layer"),
    P(36, "Blend With Original", "mix", PConv::Same, -1, 100),
};

constexpr PRule kFindEdges[] = {
    P(1, "Invert", "invert", PConv::Bool),
    P(2, "Blend With Original", "blend_original"),
};

constexpr PRule kRadialFastBlur[] = {
    P(1, "Center", "center", PConv::PointRel),
    P(2, "Amount", "amount"),
    E(3, "Zoom", "mode", kRadialFastZoom),   // Standard, Brightest, Darkest (0.4.5)
};

constexpr PRule kTurbulentDisplace[] = {
    E(1, "Displacement", "displacement", kTurbDisplace),
    P(2, "Amount", "amount"),
    P(3, "Size", "size"),
    P(4, "Offset (Turbulence)", "offset", PConv::PointRel),
    P(5, "Complexity", "complexity"),
    P(6, "Evolution", "evolution"),
    I(7, "Evolution Options"),
    P(8, "Cycle Evolution", "cycle_evolution", PConv::Bool),
    P(9, "Cycle (in Revolutions)", "cycle"),
    P(10, "Random Seed", "seed"),
    I(11, "Random Seed"),
    E(12, "Pinning", "pinning", kTurbPinning),
    P(13, "Resize Layer", "resize", PConv::Bool),
    E(14, "Antialiasing for Best Quality", "antialias", kTwoChoice),
};

constexpr PRule kFill[] = {
    I(1, "Fill Mask"),
    I(7, "All Masks"),
    P(2, "Color", "color", PConv::Color),
    U(6, "Invert", 0),
    U(3, "Horizontal Feather", 0),
    U(4, "Vertical Feather", 0),
    P(5, "Opacity", "opacity", PConv::Same, 100),
};

constexpr PRule kHueSaturation[] = {
    U(2, "Channel Control", 1),
    I(3, "Channel Range"),
    P(4, "Master Hue", "hue"),
    P(5, "Master Saturation", "saturation"),
    P(6, "Master Lightness", "lightness"),
    P(7, "Colorize", "colorize", PConv::Bool),
    P(8, "Colorize Hue", "colorize_hue"),
    P(9, "Colorize Saturation", "colorize_saturation"),
    U(10, "Colorize Lightness", 0),
};

constexpr PRule kToner[] = {
    U(5, "Tones", 2),
    P(1, "Highlights", "highlights", PConv::Color),
    I(6, "Brights"),
    P(2, "Midtones", "midtones", PConv::Color),
    I(7, "Darktones"),
    P(3, "Shadows", "shadows", PConv::Color),
    P(4, "Blend w. Original", "mix", PConv::Same, -1, 100),
};

constexpr PRule kMotionTile[] = {
    P(1, "Tile Center", "tile_center", PConv::PointRel),
    P(2, "Tile Width", "tile_width"),
    P(3, "Tile Height", "tile_height"),
    P(4, "Output Width", "output_width"),
    P(5, "Output Height", "output_height"),
    P(6, "Mirror Edges", "mirror_edges", PConv::Bool),
    P(7, "Phase", "phase"),
    P(8, "Horizontal Phase Shift", "horizontal_phase_shift", PConv::Bool),
};

constexpr PRule kPosterize[] = {P(1, "Level", "levels")};

// AE reference batch A (RadialBlurReferenceEffect.cpp): every native control.
constexpr PRule kRadialBlurReference[] = {
    P(1, "Amount", "amount"),
    P(2, "Center", "center", PConv::PointRel),
    E(3, "Type", "type", kMinus1),
    E(4, "Antialiasing (Best Quality)", "antialias", kMinus1),
    I(5, ""),
    P(6, "Random Seed", "seed"),
};

constexpr PRule kRotoBrush[] = {
    P(0, "Feather", "feather"),
    P(0, "Contrast", "contrast"),
    P(0, "Shift Edge", "expand"),
    P(0, "Shift Edges", "expand"),
    P(0, "Reduce Chatter", "chatter"),
    P(0, "Decontaminate Edge Colors", "decontaminate", PConv::Same, 100.0),
    P(0, "Decontamination Amount", "decontaminate"),
    P(0, "Base Refine Edge Radius", "edge_radius"),
};

// Detail-preserving Upscale (batch A2): the Fit buttons have no value.
constexpr PRule kUpscaleReference[] = {
    I(3, "Fit to Comp Width"),
    I(4, "Fit to Comp Height"),
    P(1, "Scale", "scale"),
    P(2, "Reduce Noise", "reduce_noise"),
    P(7, "Detail", "detail"),
    E(5, "Alpha", "alpha", kMinus1),
};

constexpr PRule kRipple[] = {
    I(1, "Radius"),
    P(2, "Center of Ripple", "center_x", PConv::PointPercent, 1, 0, 0),
    P(2, "Center of Ripple", "center_y", PConv::PointPercent, 1, 0, 1),
    I(3, "Type of Conversion"),
    U(4, "Wave Speed", 1),
    P(5, "Wave Width", "wavelength"),
    P(6, "Wave Height", "amplitude"),
    P(7, "Ripple Phase", "phase"),
};

constexpr PRule kEcho[] = {
    // O tempo do eco do AE é negativo (para trás); o atraso do Aurea é positivo.
    P(1, "Echo Time (seconds)", "delay", PConv::Seconds, -1),
    P(2, "Number Of Echoes", "copies"),
    P(3, "Starting Intensity", "starting_intensity", PConv::Same, 100),
    P(4, "Decay", "decay"),
    E(5, "Echo Operator", "echo_operator", kMinus1),   // Add, Maximum, Minimum, Screen, In Back, In Front, Blend
};

constexpr PRule kRadialWipe[] = {
    P(1, "Transition Completion", "completion"),
    P(2, "Start Angle", "angle"),
    P(3, "Wipe Center", "center", PConv::PointRel),
    E(4, "Wipe", "direction", kMinus1),
    P(5, "Feather", "feather"),
};

constexpr PRule kBulge[] = {
    P(1, "Horizontal Radius", "radius", PConv::PxPercentMin),
    I(2, "Vertical Radius"),
    P(3, "Bulge Center", "center", PConv::PointRel),
    P(4, "Bulge Height", "height", PConv::Same, 25),
    U(5, "Taper Radius", 0),
    I(6, "Antialiasing (Best Qual Only)"),
    U(7, "Pinning", 0),
};

constexpr PRule kPowerPin[] = {
    P(2, "Top Left", "tl_x", PConv::PointPercent, 1, 0, 0),
    P(2, "Top Left", "tl_y", PConv::PointPercent, 1, 0, 1),
    P(3, "Top Right", "tr_x", PConv::PointPercent, 1, 0, 0),
    P(3, "Top Right", "tr_y", PConv::PointPercent, 1, 0, 1),
    P(4, "Bottom Left", "bl_x", PConv::PointPercent, 1, 0, 0),
    P(4, "Bottom Left", "bl_y", PConv::PointPercent, 1, 0, 1),
    P(5, "Bottom Right", "br_x", PConv::PointPercent, 1, 0, 0),
    P(5, "Bottom Right", "br_y", PConv::PointPercent, 1, 0, 1),
    U(6, "Perspective", 100),
    I(7, "Unstretch"),
    U(9, "Top", 0),
    U(10, "Left", 0),
    U(11, "Right", 0),
    U(12, "Bottom", 0),
};

constexpr PRule kThreshold[] = {P(1, "Level", "limit", PConv::Same, 100)};

constexpr PRule kVignette[] = {
    P(1, "Amount", "amount"),
    I(2, "Angle of View"),
    P(3, "Center", "center", PConv::PointRel),
    U(5, "Pin Highlights", 0),
};

constexpr PRule kFourColor[] = {
    P(1, "Point 1", "point_1", PConv::PointRel),
    P(2, "Color 1", "color_1", PConv::Color),
    P(3, "Point 2", "point_2", PConv::PointRel),
    P(4, "Color 2", "color_2", PConv::Color),
    P(5, "Point 3", "point_3", PConv::PointRel),
    P(6, "Color 3", "color_3", PConv::Color),
    P(7, "Point 4", "point_4", PConv::PointRel),
    P(8, "Color 4", "color_4", PConv::Color),
    P(9, "Blend", "softness", PConv::Same, 0.5),
    P(10, "Jitter", "jitter"),
    P(13, "Opacity", "opacity"),
    E(14, "Blending Mode", "blend", kGenBlend),
};

constexpr PRule kSpherize[] = {
    P(1, "Radius", "radius"),
    P(2, "Center of Sphere", "center", PConv::PointRel),
};
constexpr FixedValue kSpherizeFixed[] = {{"mode", {3, 0, 0, 0}}};

constexpr PRule kOffset[] = {
    P(1, "Shift Center To", "offset", PConv::PointCenter),
    U(2, "Blend With Original", 0),
};

// Solid Composite = a camada sobre um sólido: o mesmo do "Solid Matte" do Aurea
// quando a opacidade da origem fica em 100% e a mistura em Normal.
constexpr PRule kSolidComposite[] = {
    U(1, "Source Opacity", 100),
    P(2, "Color", "color", PConv::Color),
    P(3, "Opacity", "opacity"),
    U(4, "Blending Mode", 1),
};
// CC Composite → Compor com o original (1.2.5). Menu do AE (pdnm, com os "(-"):
// Copy, Behind, In front, (-, Darken, Multiply, Linear Burn, Color Burn, Classic
// Color Burn, (-, Add, Lighten, Screen, Linear Dodge, Color Dodge, Classic Color
// Dodge, (-, Overlay, Soft Light, Hard Light, Linear Light, Vivid Light, Pin Light,
// Hard Mix, (-, Difference, Classic Difference, Exclusion, (-, Hue, Saturation,
// Color, Luminosity, (-, Stencil Alpha, Stencil Luma, Silhouette Alpha, Silhouette
// Luma, (-, Add Alpha, Luminescent Premul → a ordem do menu do Aurea
// (Na frente, Atrás, Copiar, ...; ver CompositeOriginal em AeEffects2026Color.cpp).
constexpr i8 kCompositeOriginalMode[] = {-1, 2, 1, 0, -1, 3, 4, 5, 6, 7, -1, 9, 10, 11, 12, 13, 14, -1, 16, 17, 18, 19, 20, 21, 22,
                                         -1, 24, 25, 26, -1, 29, 30, 31, 32, -1, 33, 34, 35, 36, -1, 37, 38};
static_assert(std::size(kCompositeOriginalMode) == 42, "um item por opção do menu do AE, com os separadores");
constexpr PRule kCompositeOriginal[] = {
    P(1, "Opacity", "opacity"),
    E(2, "Transfer Mode", "mode", kCompositeOriginalMode),
    P(3, "RGB Only", "rgb_only", PConv::Bool),
    I(4, "Top Layer"),
};

constexpr PRule kChannelMixer[] = {
    P(1, "Red-Red", "rr", PConv::Same, 0.01), P(2, "Red-Green", "rg", PConv::Same, 0.01),
    P(3, "Red-Blue", "rb", PConv::Same, 0.01), P(4, "Red-Const", "ro", PConv::Same, 0.01),
    P(5, "Green-Red", "gr", PConv::Same, 0.01), P(6, "Green-Green", "gg", PConv::Same, 0.01),
    P(7, "Green-Blue", "gb", PConv::Same, 0.01), P(8, "Green-Const", "go", PConv::Same, 0.01),
    P(9, "Blue-Red", "br", PConv::Same, 0.01), P(10, "Blue-Green", "bg", PConv::Same, 0.01),
    P(11, "Blue-Blue", "bb", PConv::Same, 0.01), P(12, "Blue-Const", "bo", PConv::Same, 0.01),
    U(13, "Monochrome", 0),
};

constexpr PRule kKeylight[] = {P(4, "Screen Colour", "key_color", PConv::Color)};

constexpr PRule kReverb[] = {
    P(1, "Reverb Time (ms)", "reverb_time"),
    P(2, "Diffusion", "diffusion"),
    P(3, "Decay", "decay"),
    P(4, "Brightness", "brightness"),
    P(5, "Dry Out", "dry_out"),
    P(6, "Wet Out", "wet_out"),
};

constexpr PRule kPixelMotionBlur[] = {
    I(1, "Shutter Control"),
    P(2, "Shutter Angle", "blur_amount", PConv::Same, 1.0 / 360.0),   // 180° = 0,5
    I(3, "Shutter Samples"),
    I(4, "Vector Detail"),
};

constexpr PRule kBrightnessContrast[] = {
    P(1, "Brightness", "brightness"),
    P(2, "Contrast", "contrast"),
    I(3, "Use Legacy (supports HDR)"),
};


// --- AE 2026: os efeitos que passaram a existir no Aurea ---------------------
// Conferidos no ae_effect_params.json: Leave Color, Circle, Color Emboss, Noise
// Alpha, Remove Color Matting, Magnify, Polar Coordinates, Roughen Edges,
// Advanced Lightning e Cell Pattern. Os outros (sem preset instalado para
// conferir) seguem a ordem da interface da documentação pública — a regra diz
// isso no motivo, e o relatório mostra.

constexpr PRule kLeaveColor[] = {
    P(1, "Amount to Decolor", "amount"),
    P(2, "Color To Leave", "color", PConv::Color),
    P(3, "Tolerance", "tolerance"),
    P(4, "Edge Softness", "softness"),
    E(5, "Match colors", "match", kTwoChoice),
};

constexpr PRule kCircle[] = {
    P(1, "Center", "center", PConv::PointRel),
    P(2, "Radius", "radius"),
    E(3, "Edge", "edge", kMinus1),
    P(4, "Thickness", "thickness"),
    P(6, "Feather Outer Edge", "feather_outer"),
    P(7, "Feather Inner Edge", "feather_inner"),
    P(9, "Invert Circle", "invert", PConv::Bool),
    P(10, "Color", "color", PConv::Color),
    P(11, "Opacity", "opacity"),
    E(12, "Blending Mode", "blend", kCircleBlend),
};

constexpr PRule kColorEmboss[] = {
    P(1, "Direction", "direction"),
    P(2, "Relief", "relief"),
    P(3, "Contrast", "contrast"),
    P(4, "Blend With Original", "blend"),
};

constexpr PRule kNoiseAlpha[] = {
    E(1, "Noise", "noise", kNoiseAlphaType),
    P(2, "Amount", "amount"),
    E(3, "Original Alpha", "original_alpha", kMinus1),
    E(4, "Overflow", "overflow", kMinus1),
    P(5, "Noise Phase", "phase"),
    P(7, "Cycle Noise", "cycle", PConv::Bool),
    P(8, "Cycle (in Revolutions)", "cycles"),
};

constexpr PRule kRemoveColorMatting[] = {
    P(1, "Background Color", "background", PConv::Color),
    P(2, "Clip HDR Results", "clip_hdr", PConv::Bool),
};

constexpr PRule kMagnify[] = {
    U(10, "Shape", 1),
    P(1, "Center", "center", PConv::PointRel),
    P(3, "Magnification", "zoom"),
    I(11, "Link"),
    P(2, "Size", "radius", PConv::PxPercentMin),
    U(4, "Feather", 0),
    U(5, "Opacity", 100),
    U(8, "Scaling", 1),
    U(12, "Blending Mode", 2),
    I(9, "Resize Layer"),
};

constexpr PRule kPolarCoordinates[] = {
    P(1, "Interpolation", "amount"),
    E(2, "Type of Conversion", "mode", kMinus1),
};

constexpr PRule kRoughenEdges[] = {
    U(1, "Edge Type", 1),
    I(10, "Edge Color"),
    P(2, "Border", "border"),
    P(3, "Edge Sharpness", "sharpness", PConv::Same, 10),
    U(4, "Fractal Influence", 1),
    I(5, "Scale"),
    U(6, "Stretch Width or Height", 0),
    I(7, "Offset (Turbulence)"),
    I(8, "Complexity"),
    P(9, "Evolution", "evolution"),
    I(12, "Cycle Evolution"),
    I(13, "Cycle (in Revolutions)"),
    I(14, "Random Seed"),
};

constexpr PRule kAdvancedLightning[] = {
    I(1, "Lightning Type"),
    P(2, "Origin", "start", PConv::PointRel),
    P(3, "Direction", "end", PConv::PointRel),
    I(4, "Conductivity State"),
    P(6, "Core Radius", "width"),
    I(7, "Core Opacity"),
    I(8, "Core Color"),
    P(11, "Glow Radius", "glow"),
    I(12, "Glow Opacity"),
    P(13, "Glow Color", "color", PConv::Color),
    I(15, "Alpha Obstacle"),
    I(16, "Turbulence"),
    I(17, "Forking"),
    I(18, "Decay"),
    I(19, "Decay Main Core"),
    I(20, "Composite on Original"),
    I(22, "Complexity"),
    I(23, "Min. Forkdistance"),
    I(24, "Termination Threshold"),
    I(25, "Main Core Collision Only"),
    I(26, "Fractal Type"),
    I(27, "Core Drain"),
    I(28, "Fork Strength"),
    I(29, "Fork Variation"),
};

constexpr PRule kCellPattern[] = {
    I(1, "Cell Pattern"),
    I(2, "Invert"),
    I(3, "Contrast"),
    I(4, "Overflow"),
    I(5, "Disperse"),
    P(6, "Size", "size"),
    I(7, "Offset"),
    I(9, "Enable Tiling"),
    I(10, "Cells Horizontal"),
    I(11, "Cells Vertical"),
    P(13, "Evolution", "evolution"),
    I(15, "Cycle Evolution"),
    I(16, "Cycle (in Revolutions)"),
    I(17, "Random Seed"),
};

constexpr PRule kTwirl[] = {
    P(1, "Angle", "angle"),
    P(2, "Twirl Radius", "radius"),
    P(3, "Twirl Center", "center", PConv::PointRel),
};

// Pela ordem da documentação (sem preset para conferir os números).
constexpr PRule kEmboss[] = {
    P(1, "Direction", "direction"),
    P(2, "Relief", "relief"),
    P(3, "Contrast", "contrast"),
    P(4, "Blend With Original", "blend"),
};
constexpr PRule kUnmult[] = {
    E(1, "Background Color", "background", kTwoChoice),
    P(2, "Black Level", "black_level"),
    P(3, "White Level", "white_level"),
    P(4, "Softness", "softness"),
    P(5, "Remove Color Matting", "remove_matting", PConv::Bool),
    P(6, "Clip HDR Results", "clip_hdr", PConv::Bool),
};
constexpr PRule kChangeColor[] = {
    E(1, "View", "view", kMinus1),
    P(2, "Hue Transform", "hue_transform"),
    P(3, "Lightness Transform", "lightness_transform"),
    P(4, "Saturation Transform", "saturation_transform"),
    P(5, "Color To Change", "color_to_change", PConv::Color),
    P(6, "Matching Tolerance", "tolerance"),
    P(7, "Matching Softness", "softness"),
    E(8, "Match Colors", "match", kMinus1),
    P(9, "Invert Color Correction Mask", "invert_mask", PConv::Bool),
};
constexpr PRule kChangeToColor[] = {
    P(1, "From", "from", PConv::Color),
    P(2, "To", "to", PConv::Color),
    E(3, "Change", "change", kMinus1),
    E(4, "Change By", "change_by", kMinus1),
    P(6, "Hue", "hue_tolerance"),
    P(7, "Lightness", "lightness_tolerance"),
    P(8, "Saturation", "saturation_tolerance"),
    P(10, "Softness", "softness"),
    P(11, "View Correction Matte", "view_matte", PConv::Bool),
};
constexpr PRule kAlphaLevels[] = {
    // Níveis gravados em 0..1, como nos Níveis (cabeçalho deste arquivo).
    P(1, "Input Black Level", "input_black", PConv::Same, 100),
    P(2, "Input White Level", "input_white", PConv::Same, 100),
    P(3, "Gamma", "gamma"),
    P(4, "Output Black Level", "output_black", PConv::Same, 100),
    P(5, "Output White Level", "output_white", PConv::Same, 100),
};
constexpr PRule kArithmetic[] = {
    E(1, "Operator", "operator", kMinus1Long),
    P(2, "Red Value", "red"),
    P(3, "Green Value", "green"),
    P(4, "Blue Value", "blue"),
    P(5, "Clip Result Values", "clip", PConv::Bool),
};
constexpr PRule kBilateral[] = {
    P(1, "Radius", "radius"),
    P(2, "Threshold", "threshold"),
    P(3, "Colorize", "colorize", PConv::Bool),
};
constexpr PRule kSmartBlur[] = {
    P(1, "Radius", "radius"),
    P(2, "Threshold", "threshold"),
    E(3, "Quality", "quality", kMinus1),
    E(4, "Mode", "mode", kMinus1),
};
constexpr PRule kBrushStrokes[] = {
    P(1, "Stroke Angle", "stroke_angle"),
    P(2, "Brush Size", "brush_size"),
    P(3, "Stroke Length", "stroke_length"),
    P(4, "Stroke Density", "stroke_density"),
    P(5, "Stroke Randomness", "stroke_randomness"),
    E(6, "Paint Surface", "paint_surface", kMinus1),
    P(7, "Blend With Original", "blend"),
};
// AE reference batch A (RadialShadowReferenceEffect.cpp): opacity and color
// influence are stored as fractions (1 = 100%).
constexpr PRule kRadialShadowReference[] = {
    P(1, "Shadow Color", "shadow_color", PConv::Color),
    P(2, "Opacity", "opacity", PConv::Same, 100),
    P(3, "Light Source", "light_source", PConv::PointRel),
    P(4, "Projection Distance", "projection_distance"),
    P(5, "Softness", "softness"),
    E(6, "Render", "render", kMinus1),
    P(7, "Color Influence", "color_influence", PConv::Same, 100),
    P(8, "Shadow Only", "shadow_only", PConv::Bool),
    P(9, "Resize Layer", "resize_layer", PConv::Bool),
};
#define AUREA_CARD_CAMERA(sys, rx, ry, rz, xy, z, fl, ord, ul, ur, ll, lr, af, cf)              E(sys, "Camera System", "camera_system", kMinus1), P(rx, "X Rotation", "camera_rotation_x"),     P(ry, "Y Rotation", "camera_rotation_y"), P(rz, "Z Rotation", "camera_rotation_z"),             P(xy, "X,Y Position", "camera_position", PConv::PointRel), P(z, "Z Position", "camera_z"),       P(fl, "Focal Length", "focal_length"), E(ord, "Transform Order", "camera_order", kMinus1Long),     P(ul, "Upper Left Corner", "corner_upper_left", PConv::PointRel),                               P(ur, "Upper Right Corner", "corner_upper_right", PConv::PointRel),                             P(ll, "Lower Left Corner", "corner_lower_left", PConv::PointRel),                               P(lr, "Lower Right Corner", "corner_lower_right", PConv::PointRel),                             P(af, "Auto Focal Length", "auto_focal_length", PConv::Bool), P(cf, "Focal Length", "corner_focal_length")
#define AUREA_CARD_LIGHT(in, co, po, de, ty, am, di, sp, sh)                                          P(in, "Light Intensity", "light_intensity"), P(co, "Light Color", "light_color", PConv::Color),     P(po, "Light Position", "light_position", PConv::PointRel), P(de, "Light Depth", "light_depth"),     E(ty, "Light Type", "light_type", kMinus1), P(am, "Ambient Light", "ambient_light"),              P(di, "Diffuse Reflection", "diffuse_reflection"), P(sp, "Specular Reflection", "specular_reflection"),     P(sh, "Highlight Sharpness", "highlight_sharpness")
// AE reference batch B (CardReferenceEffects.cpp): the NNNN of the live AE
// matchNames (added/runtime/parameters.jsonl). Layer choices are not in the
// preset: the back layer stays this layer, the gradient layers are reported.
constexpr PRule kCardWipeReference[] = {
    P(2, "Transition Completion", "completion"), P(4, "Transition Width", "width"), I(6, "Back Layer"),
    E(8, "Rows & Columns", "rows_columns", kMinus1), P(10, "Rows", "rows"), P(12, "Columns", "columns"),
    P(14, "Card Scale", "card_scale"), E(16, "Flip Axis", "flip_axis", kMinus1),
    E(18, "Flip Direction", "flip_direction", kMinus1), E(20, "Flip Order", "flip_order", kMinus1),
    U(22, "Gradient Layer", 1), P(24, "Timing Randomness", "timing_randomness"),
    P(26, "Random Seed", "random_seed"),
    AUREA_CARD_CAMERA(28, 30, 32, 34, 36, 38, 40, 42, 44, 46, 48, 50, 52, 54),
    AUREA_CARD_LIGHT(56, 58, 60, 62, 64, 66, 68, 70, 72),
    P(74, "X Jitter Amount", "x_jitter"), P(76, "X Jitter Speed", "x_jitter_speed"),
    P(78, "Y Jitter Amount", "y_jitter"), P(80, "Y Jitter Speed", "y_jitter_speed"),
    P(82, "Z Jitter Amount", "z_jitter"), P(84, "Z Jitter Speed", "z_jitter_speed"),
    P(86, "X Rot Jitter Amount", "x_rotation_jitter"), P(88, "X Rot Jitter Speed", "x_rotation_jitter_speed"),
    P(90, "Y Rot Jitter Amount", "y_rotation_jitter"), P(92, "Y Rot Jitter Speed", "y_rotation_jitter_speed"),
    P(94, "Z Rot Jitter Amount", "z_rotation_jitter"), P(96, "Z Rot Jitter Speed", "z_rotation_jitter_speed"),
};
constexpr PRule kCardDanceReference[] = {
    E(2, "Rows & Columns", "rows_columns", kMinus1), P(4, "Rows", "rows"), P(6, "Columns", "columns"),
    I(8, "Back Layer"), U(10, "Gradient Layer 1", 0), U(12, "Gradient Layer 2", 0),
    E(14, "Rotation Order", "rotation_order", kMinus1), E(16, "Transformation Order", "transformation_order", kMinus1),
    E(18, "Source", "x_position_source", kMinus1Long), P(20, "Multiplier", "x_position_multiplier"),
    P(22, "Offset", "x_position_offset"),
    E(24, "Source", "y_position_source", kMinus1Long), P(26, "Multiplier", "y_position_multiplier"),
    P(28, "Offset", "y_position_offset"),
    E(30, "Source", "z_position_source", kMinus1Long), P(32, "Multiplier", "z_position_multiplier"),
    P(34, "Offset", "z_position_offset"),
    E(36, "Source", "x_rotation_source", kMinus1Long), P(38, "Multiplier", "x_rotation_multiplier"),
    P(40, "Offset", "x_rotation_offset"),
    E(42, "Source", "y_rotation_source", kMinus1Long), P(44, "Multiplier", "y_rotation_multiplier"),
    P(46, "Offset", "y_rotation_offset"),
    E(48, "Source", "z_rotation_source", kMinus1Long), P(50, "Multiplier", "z_rotation_multiplier"),
    P(52, "Offset", "z_rotation_offset"),
    E(54, "Source", "x_scale_source", kMinus1Long), P(56, "Multiplier", "x_scale_multiplier"),
    P(58, "Offset", "x_scale_offset"),
    E(60, "Source", "y_scale_source", kMinus1Long), P(62, "Multiplier", "y_scale_multiplier"),
    P(64, "Offset", "y_scale_offset"),
    AUREA_CARD_CAMERA(66, 68, 70, 72, 74, 76, 78, 80, 82, 84, 86, 88, 90, 92),
    AUREA_CARD_LIGHT(94, 96, 98, 100, 102, 104, 106, 108, 110),
};
#undef AUREA_CARD_CAMERA
#undef AUREA_CARD_LIGHT
// AE reference batch C (ExtrudeReferenceEffect.cpp): Plugin Everything Extrude.
// The NNNN numbers come from the live AE property matchNames
// (batch-c/status.json, deepglow-extrude/PEMUEXTRUDE-runtime-controls.json).
// The gradient-wheel editor (Gradient Pt Select / Point Angle) is UI state.
constexpr PRule kExtrudeReference[] = {
    P(35, "Mask Path", "mask_path"),
    P(36, "Use All Paths", "all_paths", PConv::Bool),
    E(2, "Mode", "mode", kMinus1),
    P(10, "Inner Extrude", "inner", PConv::Bool),
    P(1002, "Extrusion Direction", "direction"),
    P(3, "Extrusion Length Back", "back_length"),
    P(4, "Extrusion Length Front", "front_length"),
    P(5, "Vanishing Point", "vanishing", PConv::PointRel),
    P(6, "Extrusion Amount Back", "back_amount"),
    P(7, "Extrusion Amount Front", "front_amount"),
    P(8, "Stroke Width", "stroke_width"),
    P(9, "Stroke Color", "stroke_color", PConv::Color),
    P(66, "Stroke Opacity", "stroke_opacity"),
    P(11, "Inherit Layer Color", "inherit_color", PConv::Bool),
    P(12, "Front Fill Color", "front_color", PConv::Color),
    E(28, "Side Fill Mode", "side_mode", kMinus1),
    P(13, "Number of Side Fill Colors", "color_count"),
    P(14, "Side Fill Color", "side_color", PConv::Color),
    I(33, "Gradient Pt Select"),
    I(17, "Point Angle"),
    P(15, "Global Offset", "global_offset"),
    P(58, "Interpolate Gradient", "interpolate", PConv::Bool),
    P(70, "Fill Opacity", "fill_opacity"),
    P(16, "Side Fill 2 Color", "color_2", PConv::Color),
    P(18, "Side Fill 3 Color", "color_3", PConv::Color),
    P(19, "Side Fill 3 Angle", "angle_3"),
    P(20, "Side Fill 4 Color", "color_4", PConv::Color),
    P(21, "Side Fill 4 Angle", "angle_4"),
    P(22, "Side Fill 5 Color", "color_5", PConv::Color),
    P(23, "Side Fill 5 Angle", "angle_5"),
    U(80, "Parent Layer", 0),
    P(81, "Anchor Point", "anchor", PConv::PointRel),
    P(65, "Input Opacity", "input_opacity"),
    P(57, "Master Resolution", "resolution"),
    P(24, "Corner Angle Threshold", "corner_threshold"),
    P(25, "Flatness Threshold", "flatness"),
    P(26, "Front Mask Resolution Scale", "front_resolution"),
    E(59, "Debug View", "debug_view", kMinus1),
    P(60, "Debug View X-Offset", "debug_x"),
    P(61, "Debug View Y-Offset", "debug_y"),
    P(71, "Left", "left"),
    P(72, "Top", "top"),
    P(73, "Right", "right"),
    P(74, "Bottom", "bottom"),
    I(75, "Sentinel Init Value"),
};
// AE reference batch C: Depth of Field (Z from the Aurea AI depth, see
// ReferenceBatchC.cpp), Smear (masks by index) and Glitchify (native PF ids).
constexpr PRule kDepthFieldReference[] = {
    P(1, "Focal Plane", "focal_plane"),
    P(2, "Maximum Radius", "max_radius"),
    P(3, "Focal Plane Thickness", "focal_thickness"),
    P(4, "Focal Bias", "focal_bias"),
};
constexpr PRule kSmearReference[] = {
    P(1, "Source Mask", "source_mask"),
    P(2, "Boundary Mask", "boundary_mask"),
    P(3, "Mask Offset", "mask_offset", PConv::PointRel),
    P(4, "Mask Rotation", "mask_rotation"),
    P(5, "Mask Scale", "mask_scale"),
    P(6, "Percent", "percent"),
    E(7, "Elasticity", "elasticity", kMinus1),
    E(8, "Interpolation Method", "interpolation", kMinus1),
};
// Glitchify menus keep their separators in AE: Red, Green, Blue, Alpha, (-,
// Luminance, Lightness, Hue, Saturation, (-, Noise …
constexpr i8 kGlitchTransition[] = {-1, 0, 1, 2, 3, -1, 4, 5, 6, 7, -1, 8};
constexpr i8 kGlitchSplit[] = {-1, 0, 1, 2, -1, 3, 4, 5, -1, 6, 7, 8};
constexpr i8 kGlitchScale[] = {-1, 0, 1, 2, 3, -1, 4, 5, 6, 7};
constexpr i8 kGlitchTransfer[] = {-1, 0, 1, 2, 3, -1, 4, 5, 6, 7, 8, 9, -1, 10, 11, 12, 13, 14, 15, 16, -1,
                                  17, 18, 19, 20, 21, 22, 23, -1, 24, 25, 26, 27, 28, -1, 29, 30, 31, 32, -1,
                                  33, 34, 35, 36, -1, 37, 38};
constexpr PRule kGlitchifyReference[] = {
    P(1, "Glitchify Amount", "amount"), P(2, "Glitchify Speed", "speed"), P(3, "Random Seed", "seed"),
    P(5, "Completion", "completion"), P(6, "Softness", "softness"),
    E(7, "Channel", "transition_channel", kGlitchTransition),
    P(10, "Speed", "transform_speed"), P(11, "Position", "position", PConv::PointRel),
    P(12, "Position Wiggle", "position_wiggle"), P(13, "Scale", "scale"), P(14, "Scale Wiggle", "scale_wiggle"),
    P(15, "Crop", "crop_top_left", PConv::PointRel), P(16, "Crop", "crop_bottom_right", PConv::PointRel),
    P(17, "Crop Wiggle", "crop_wiggle"), P(18, "Opacity", "transform_opacity"),
    E(19, "Transfer Mode", "transform_mode", kGlitchTransfer), P(20, "Composite Over", "composite_over", PConv::Bool),
    P(23, "Enable", "channel_enabled", PConv::Bool), E(25, "Channel", "split_channel", kGlitchSplit),
    P(26, "Horizontal Amount", "split_horizontal"), P(27, "Vertical amount", "split_vertical"),
    P(28, "Speed Multiplier", "split_speed"), P(31, "Scale", "channel_scale"),
    E(32, "Channel", "scale_channel", kGlitchScale), P(33, "Vertical", "scale_vertical", PConv::Bool),
    P(34, "Offset", "scale_offset"), P(35, "Speed Multiplier", "scale_speed"),
    E(37, "Transfer Mode", "channel_mode", kGlitchTransfer),
    P(40, "Enable", "color_enabled", PConv::Bool), P(41, "Offset", "color_offset"), P(42, "Amount", "color_amount"),
    P(43, "Opacity", "color_opacity"), E(44, "Transfer Mode", "color_mode", kGlitchTransfer),
    P(47, "Enable", "image_enabled", PConv::Bool), P(48, "Pixel Streak", "pixel_streak"),
    P(49, "Vertical Sort", "vertical_sort", PConv::Bool), P(51, "Amount", "slice_amount"),
    P(52, "Position", "slice_position"), P(53, "Opacity", "slice_opacity"),
    E(54, "Transfer Mode", "slice_mode", kGlitchTransfer), P(57, "Amount", "block_amount"),
    P(58, "Speed Multiplier", "block_speed"), P(59, "Horizontal Size", "block_width"),
    P(60, "Vertical Size", "block_height"), E(61, "Direction", "block_direction", kMinus1),
    E(63, "Transfer Mode", "image_mode", kGlitchTransfer),
    P(66, "Enable", "compression_enabled", PConv::Bool), P(67, "Multiplier", "compression_multiplier"),
    P(68, "Dither Amount", "dither_amount"), P(69, "JPEG Amount", "jpeg_amount"),
    P(73, "Show noise engine", "show_noise", PConv::Bool), P(74, "Gain", "noise_gain"),
    P(75, "Lacunarity", "noise_lacunarity"), P(76, "Octaves", "noise_octaves"),
    P(79, "Repeat Edge Pixels", "repeat_edges", PConv::Bool), P(82, "Sigmoidal Steps", "sigmoid_steps", PConv::Bool),
    P(83, "Quantization Steps", "scale_steps"), P(84, "Fill Gaps", "fill_gaps", PConv::Bool),
    P(87, "Use Noise", "use_noise", PConv::Bool), P(88, "Noise Cutoff", "noise_cutoff"),
    P(91, "Quality", "slice_quality"), P(92, "Max Random Shift", "slice_shift"),
    P(93, "Quantization Steps", "slice_steps"), P(96, "Grouping Factor", "grouping"),
    P(99, "Wiggle Quantization Steps", "wiggle_steps"),
};
constexpr PRule kBevelEdges[] = {
    P(1, "Edge Thickness", "edge_thickness", PConv::Same, 100),
    P(2, "Light Angle", "light_angle"),
    P(3, "Light Color", "light_color", PConv::Color),
    P(4, "Light Intensity", "light_intensity", PConv::Same, 100),
};
constexpr PRule kEllipse[] = {
    P(1, "Center", "center", PConv::PointRel),
    P(2, "Width", "width"),
    P(3, "Height", "height"),
    P(4, "Thickness", "thickness"),
    P(5, "Softness", "softness"),
    P(6, "Inside Color", "inside_color", PConv::Color),
    P(7, "Outside Color", "outside_color", PConv::Color),
    P(8, "Composite On Original", "composite_on_original", PConv::Bool),
};
constexpr PRule kEyedropperFill[] = {
    P(1, "Sample Point", "sample_point", PConv::PointRel),
    P(2, "Sample Radius", "sample_radius"),
    E(3, "Average Pixel Colors", "average", kMinus1),
    P(4, "Maintain Original Alpha", "maintain_alpha", PConv::Bool),
    P(5, "Blend With Original", "blend"),
};
constexpr PRule kStrobe[] = {
    P(1, "Strobe Color", "color", PConv::Color),
    P(2, "Blend With Original", "blend"),
    P(3, "Strobe Duration (secs)", "duration"),
    P(4, "Strobe Period (secs)", "period"),
    P(5, "Random Strobe Probability", "probability"),
    E(6, "Strobe", "strobe", kMinus1),
    I(7, "Strobe Operator"),
    P(8, "Random Seed", "seed"),
};
constexpr PRule kNoiseHls[] = {
    E(1, "Noise", "noise", kMinus1),
    P(2, "Hue", "hue"),
    P(3, "Lightness", "lightness"),
    P(4, "Saturation", "saturation"),
    P(5, "Grain Size", "grain_size"),
    P(6, "Noise Phase", "phase"),
};
constexpr PRule kNoiseHlsAuto[] = {
    E(1, "Noise", "noise", kMinus1),
    P(2, "Hue", "hue"),
    P(3, "Lightness", "lightness"),
    P(4, "Saturation", "saturation"),
    P(5, "Grain Size", "grain_size"),
    P(6, "Noise Animation Speed", "speed"),
};
constexpr PRule kBlend[] = {
    I(1, "Blend With Layer"),
    E(2, "Mode", "mode", kMinus1),
    P(3, "Blend With Original", "blend_with_original"),
    E(4, "If Layer Sizes Differ", "size_mode", kMinus1),
};
constexpr PRule kDifferenceMatte[] = {
    E(1, "View", "view", kMinus1),
    I(2, "Difference Layer"),
    E(3, "If Layer Sizes Differ", "size_mode", kMinus1),
    P(4, "Matching Tolerance", "tolerance"),
    P(5, "Matching Softness", "softness"),
    P(6, "Blur Before Difference", "blur"),
};
constexpr PRule kColorRange[] = {
    I(1, "Preview"),
    P(2, "Fuzziness", "fuzziness"),
    E(3, "Color Space", "color_space", kMinus1),
    P(4, "Min (L, Y, R)", "min_1"),
    P(5, "Max (L, Y, R)", "max_1"),
    P(6, "Min (a, U, G)", "min_2"),
    P(7, "Max (a, U, G)", "max_2"),
    P(8, "Min (b, V, B)", "min_3"),
    P(9, "Max (b, V, B)", "max_3"),
};
constexpr PRule kDepthMatte[] = {
    P(1, "Depth", "depth"),
    P(2, "Feather", "feather"),
    P(3, "Invert", "invert", PConv::Bool),
};
constexpr PRule kFog3D[] = {
    P(1, "Fog Color", "fog_color", PConv::Color),
    P(2, "Fog Start Depth", "start_depth"),
    P(3, "Fog End Depth", "end_depth"),
    P(4, "Fog Opacity", "opacity"),
    P(5, "Scattering Density", "scattering_density"),
    P(6, "Foggy Background", "foggy_background", PConv::Bool),
};
constexpr PRule kBassTreble[] = {
    P(1, "Bass", "bass"),
    P(2, "Treble", "treble"),
};
constexpr PRule kWarp[] = {
    E(1, "Warp Style", "style", kMinus1Long),
    E(2, "Warp Axis", "axis", kMinus1),
    P(3, "Bend", "bend"),
    P(4, "Horizontal Distortion", "horizontal_distortion"),
    P(5, "Vertical Distortion", "vertical_distortion"),
};
constexpr PRule kGridWipe[] = {
    P(1, "Completion", "completion"),
    P(2, "Center", "center", PConv::PointRel),
    P(3, "Rotation", "rotation"),
    P(4, "Border", "border"),
    P(5, "Tiles", "tiles"),
    E(6, "Shape", "shape", kMinus1),
    P(7, "Reverse Transition", "reverse", PConv::Bool),
};
constexpr PRule kLightWipe[] = {
    P(1, "Completion", "completion"),
    P(2, "Center", "center", PConv::PointRel),
    P(3, "Intensity", "intensity"),
    E(4, "Shape", "shape", kMinus1),
    P(5, "Direction", "direction"),
    P(6, "Color from Source", "color_from_source", PConv::Bool),
    P(7, "Color", "color", PConv::Color),
    P(8, "Reverse Transition", "reverse", PConv::Bool),
};

constexpr PRule kJaws[] = {
    P(1, "Completion", "completion"),
    P(2, "Center", "center", PConv::PointRel),
    P(3, "Direction", "direction"),
    P(4, "Height", "height"),
    P(5, "Width", "width"),
    E(6, "Shape", "shape", kMinus1),
};
constexpr PRule kLineSweep[] = {
    P(1, "Completion", "completion"),
    P(2, "Direction", "direction"),
    P(3, "Thickness", "thickness"),
    P(4, "Slant", "slant"),
    P(5, "Flip Direction", "flip_direction", PConv::Bool),
};
constexpr PRule kRain[] = {
    P(1, "Amount", "amount"),
    P(2, "Speed", "speed"),
    P(3, "Angle", "angle"),
    P(4, "Angle Variation", "angle_variation"),
    P(5, "Drop Size", "drop_size"),
    P(6, "Source Depth", "source_depth"),
    P(7, "Opacity", "opacity"),
};
constexpr PRule kSnow[] = {
    P(1, "Amount", "amount"),
    P(2, "Speed", "speed"),
    P(3, "Amplitude", "amplitude"),
    P(4, "Frequency", "frequency"),
    P(5, "Flake Size", "flake_size"),
    P(6, "Source Depth", "source_depth"),
    P(7, "Opacity", "opacity"),
};
constexpr PRule kCrossBlur[] = {
    P(1, "Radius X", "radius_x"),
    P(2, "Radius Y", "radius_y"),
    E(3, "Transfer Mode", "transfer_mode", kMinus1),
    P(4, "Repeat Edge Pixels", "repeat_edge", PConv::Bool),
};
constexpr PRule kWireRemoval[] = {
    P(1, "Point A", "point_a", PConv::PointRel),
    P(2, "Point B", "point_b", PConv::PointRel),
    E(3, "Removal Style", "removal_style", kMinus1),
    P(4, "Thickness", "thickness"),
    P(5, "Slope", "slope"),
    P(6, "Mirror Blend", "mirror_blend"),
};
constexpr PRule kInnerShadow[] = {
    I(1, "Blend Mode"),
    P(2, "Color", "color", PConv::Color),
    P(3, "Opacity", "opacity"),
    I(4, "Use Global Light"),
    P(5, "Angle", "angle"),
    P(6, "Distance", "distance"),
    P(7, "Choke", "choke"),
    P(8, "Size", "size"),
};

// --- acertos que dependem de mais de um parâmetro (.ffx) ----------------------

u32 find_param(const ParameterRegistry& s, const char* id) noexcept { return s.find(id); }
void set_param(EffectInstance& fx, const ParameterRegistry& s, const char* id, u32 comp, f32 v) noexcept {
    const u32 p = find_param(s, id);
    if (p != kInvalidIndex && p < fx.params.size() && comp < 4) fx.params[p].constant.v[comp] = v;
}

void post_geometry2(EffectInstance& fx, const ParameterRegistry& s, const PostIn& in, ImportReport&) {
    if (in.get(11, 0, 1.0) < 0.5)   // escala não uniforme: a largura vale no X
        set_param(fx, s, "scale", 0, static_cast<f32>(in.get(4, 0, 100.0)));
}

void post_glow(EffectInstance& fx, const ParameterRegistry& s, const PostIn& in, ImportReport& rep) {
    const f64 mode = in.get(7, 0, 1.0);
    if (mode >= 1.5 && mode < 2.5) {   // A & B: as cores A e B do Aurea (AE 2026); a cor única fica na A
        const PostIn::V* a = in.find(12);
        if (a && a->v.size() >= 3) {
            for (u32 c = 0; c < 3; ++c)
                set_param(fx, s, "color", c, Color::srgb_to_linear(static_cast<f32>(std::clamp(a->v[c], 0.0, 1.0))));
            set_param(fx, s, "color", 3, 1.0f);
        }
        set_param(fx, s, "tint_amount", 0, 100.0f);
        set_param(fx, s, "glow_colors", 0, 1.0f);
    } else {
        set_param(fx, s, "tint_amount", 0, 0.0f);   // cores originais
        if (mode > 2.5) rep.note("parametro", "Glow > Glow Colors", "mapa arbitrário de cores não existe no Aurea");
    }
}

void post_mosaic(EffectInstance&, const ParameterRegistry&, const PostIn& in, ImportReport& rep) {
    const f64 hb = std::max(1.0, in.get(1, 0, 10.0)), vb = std::max(1.0, in.get(2, 0, 10.0));
    const f64 cw = in.layerW / hb, ch = in.layerH / vb;
    if (std::fabs(cw - ch) > 0.05 * std::max(cw, ch))
        rep.note("parametro", "Mosaic > Vertical Blocks", "o Aurea usa células quadradas: valeu a largura dos blocos horizontais");
}

void post_shift_channels(EffectInstance& fx, const ParameterRegistry& s, const PostIn& in, ImportReport& rep) {
    // Pegar R/G/B de outro canal = uma linha da matriz de cor.
    static const char* rows[3][4] = {{"rr", "rg", "rb", "ro"}, {"gr", "gg", "gb", "go"}, {"br", "bg", "bb", "bo"}};
    for (u32 t = 0; t < 3; ++t) {
        const i32 src = static_cast<i32>(std::lround(in.get(static_cast<u16>(2 + t), 0, 2.0 + t)));
        f32 row[4] = {0, 0, 0, 0};
        switch (src) {
            case 2: row[0] = 1; break;
            case 3: row[1] = 1; break;
            case 4: row[2] = 1; break;
            case 5: case 7: row[0] = 0.299f; row[1] = 0.587f; row[2] = 0.114f; break;
            case 9: row[3] = 1; break;
            case 10: break;
            default:
                row[t] = 1;
                rep.note("parametro", "Shift Channels", "canal de origem (alfa/matiz/saturação) sem equivalente; ficou o próprio canal");
        }
        for (u32 c = 0; c < 4; ++c) set_param(fx, s, rows[t][c], 0, row[c]);
    }
    if (std::lround(in.get(1, 0, 1.0)) != 1)
        rep.note("parametro", "Shift Channels > Take Alpha From", "o alfa não muda de canal no Aurea");
}

// --- Lote "AE 2026", segunda leva (AeEffects2026Extra.cpp) ----------------------
// Menus pela lista do .aex (com os separadores "(-"); a ordem dos parâmetros
// segue a documentação pública (os grupos de tópico do AE contam um índice).
// RGB to HLS, HLS to RGB, RGB to YUV, YUV to RGB, Straight to Premultiplied, (-, Red, Green,
// Blue, Alpha, (-, Hue, Lightness, Luminance, Saturation, Saturation Multiplied, (-, Min RGB, Max RGB
constexpr i8 kCombinerFrom[] = {-1, 10, 11, 12, 13, -1, -1, 4, 5, 6, 7, -1, 0, 1, 3, 2, 2, -1, 8, 9};
// Red, Green, Blue, Alpha, (-, Hue, Lightness, Saturation, (-, Red only ... Saturation only
constexpr i8 kCombinerTo[] = {-1, 0, 1, 2, 3, -1, 4, 5, 6, -1, 0, 1, 2, 3, -1, 4, 5, 6};
constexpr PRule kChannelCombiner[] = {
    U(1, "Use 2nd Layer", 0),
    I(2, "Source Layer"),
    E(3, "From", "from", kCombinerFrom),
    E(4, "To", "to", kCombinerTo),
    P(5, "Invert", "invert", PConv::Bool),
    P(6, "Solid Alpha", "solid_alpha", PConv::Bool),
};
// Reduce Luminance, Reduce Saturation, (-, Key Out Unsafe, Key Out Safe
constexpr i8 kBroadcastMethod[] = {-1, 0, 1, -1, 2, 3};
constexpr PRule kBroadcastColors[] = {
    E(1, "Broadcast Locale", "locale", kMinus1),
    E(2, "How to Make Color Safe", "method", kBroadcastMethod),
    P(3, "Maximum Signal Amplitude (IRE)", "max_amplitude"),
};
constexpr PRule kCompoundArithmetic[] = {
    I(1, "Second Source Layer"),
    E(2, "Operator", "operator", kMinus1Long),
    E(3, "Operate on Channels", "channels", kMinus1),
    E(4, "Overflow Behavior", "overflow", kMinus1),
    P(5, "Stretch Second Source to Fit", "stretch", PConv::Bool),
    P(6, "Blend With Original", "blend"),
};
// Stereo Pair (Side by Side), Over Under, Interlace Upper L Lower R, Difference, (-, Red Green LR,
// Red Blue LR, (-, Balanced Red Green LR, Balanced Red Blue LR, (-, Balanced Colored Red Blue
constexpr i8 kGlassesView[] = {-1, 0, -1, 1, -1, -1, 2, 3, -1, 2, 4, -1, 5};
constexpr PRule kGlasses3D[] = {
    I(1, "Left View"),
    I(2, "Right View"),
    P(3, "Scene Convergence", "convergence"),
    P(4, "Vertical Alignment", "vertical_alignment"),
    U(5, "Units", 1),
    E(6, "3D View", "view", kGlassesView),
    P(7, "Balance", "balance"),
    P(8, "Swap Left-Right", "swap", PConv::Bool),
};
constexpr PRule kGlassWipe[] = {
    P(1, "Completion", "completion"),
    I(2, "Layer to Reveal"),
    I(3, "Gradient Layer"),
    P(4, "Softness", "softness"),
    P(5, "Displacement Amount", "displacement"),
};
constexpr PRule kWarpoMatic[] = {
    P(1, "Completion", "completion"),
    I(2, "Layer to Reveal"),
    E(3, "Reactor", "reactor", kMinus1),
    P(4, "Smoothness", "smoothness"),
    P(5, "Warp Amount", "warp_amount"),
    E(6, "Warp Direction", "warp_direction", kMinus1),
    P(7, "Blend Span", "blend_span"),
};
constexpr PRule kEnvironment[] = {
    I(1, "Environment"),
    E(2, "Mapping", "mapping", kMinus1),
    P(3, "Filter Environment", "filter_environment", PConv::Bool),
};
constexpr PRule kThreads[] = {
    P(1, "Width", "width"),
    P(2, "Height", "height"),
    P(3, "Overlaps", "overlaps"),
    P(4, "Direction", "direction"),
    P(5, "Center", "center", PConv::PointRel),
    P(6, "Coverage", "coverage"),
    P(7, "Shadowing", "shadowing"),
    P(8, "Texture", "texture"),
};
constexpr PRule kColorNeutralizer[] = {
    P(1, "Shadows Unbalance", "shadows_unbalance", PConv::Color),
    P(2, "Midtones Unbalance", "midtones_unbalance", PConv::Color),
    P(3, "Highlights Unbalance", "highlights_unbalance", PConv::Color),
    P(4, "Pinning", "pinning"),
    P(5, "Blend", "blend"),
};
// Distortion: os grupos "Amp" e "Bitcrusher" do AE contam um índice cada (palpite pela ordem do .aex).
constexpr PRule kAudDistortion[] = {
    I(1, "Amp"),
    E(2, "Type", "type", kMinus1),
    P(3, "Drive", "drive"),
    P(4, "Gain", "gain"),
    P(5, "Mix", "mix"),
    P(6, "Volume", "volume"),
    I(7, "Bitcrusher"),
    P(8, "Resolution (bit)", "resolution"),
    P(9, "Downsample (x)", "downsample"),
};
constexpr PRule kAudGate[] = {
    P(1, "Threshold (dB)", "threshold"),
    P(2, "Attack (ms)", "attack"),
    P(3, "Hold (ms)", "hold"),
    P(4, "Release (ms)", "release"),
};
constexpr PRule kOverbrights[] = {
    U(1, "Channel", 1),
    P(2, "Clip Color", "clip_color", PConv::Color),
};

// Mapeamentos a partir dos match names e pard do projeto AEP de referência.
constexpr i8 kExposureMode[] = {-1, 0, 1};
constexpr PRule kAeExposure[] = {
    E(1, "Channel", "channels", kExposureMode),
    I(2, "Master Group"), P(3, "Exposure", "exposure"), P(4, "Offset", "offset"), P(5, "Gamma Correction", "gamma"),
    I(6, "Master End"), I(7, "Red Group"),
    P(8, "Red Exposure", "red_exposure"), P(9, "Red Offset", "red_offset"), P(10, "Red Gamma", "red_gamma"),
    I(11, "Red End"), I(12, "Green Group"),
    P(13, "Green Exposure", "green_exposure"), P(14, "Green Offset", "green_offset"), P(15, "Green Gamma", "green_gamma"),
    I(16, "Green End"), I(17, "Blue Group"),
    P(18, "Blue Exposure", "blue_exposure"), P(19, "Blue Offset", "blue_offset"), P(20, "Blue Gamma", "blue_gamma"),
    I(21, "Blue End"),
};
constexpr PRule kAeBlackWhite[] = {
    P(1, "Reds", "reds"), P(2, "Yellows", "yellows"), P(3, "Greens", "greens"),
    P(4, "Cyans", "cyans"), P(5, "Blues", "blues"), P(6, "Magentas", "magentas"),
    P(7, "Tint", "tint", PConv::Bool), P(8, "Tint Color", "tint_color", PConv::Color),
};
constexpr PRule kAeVibrance[] = {
    P(1, "Vibrance", "vibrance"), P(2, "Saturation", "saturation", PConv::Same, 1, 100),
};
constexpr PRule kSapphireRandomEdits[] = {
    P(50, "Edit Frame Length", "edit_length"), P(51, "Seed", "seed"),
};
constexpr PRule kSapphireShake[] = {
    U(2, "Mask from Layer", 0),
    E(1100, "Style", "style", kMinus1),
    P(50, "Amplitude", "amount", PConv::Same, 100),
    P(51, "Frequency", "frequency"), P(52, "Phase", "phase"),
    P(56, "Seed", "seed"), P(59, "X Rand Amp", "amplitude_x"),
    P(60, "X Rand Freq", "frequency_x"), P(64, "Y Rand Amp", "amplitude_y"),
    P(1101, "Y Rand Freq", "frequency_y"), P(68, "Y Phase", "phase_y"),
    P(69, "Z Rand Amp", "zoom"), P(1102, "Z Rand Freq", "frequency_zoom"),
    P(74, "Tilt Rand Amp", "rotation"), P(1103, "Tilt Rand Freq", "frequency_rotation"),
    P(110, "Stillness", "stillness", PConv::Same, 100),
    P(111, "Twitch Frequency", "twitch_frequency"),
    P(113, "Drift", "drift", PConv::Same, 100),
    P(114, "Center Bias", "center_bias", PConv::Same, 100),
    I(238, "Save Preset"), I(239, "Load Preset"), I(241, "Edit Mocha"), I(249, "Help"),
    I(250, "Mocha"), I(251, ""), I(252, "X Shake"), I(253, ""), I(254, "Y Shake"), I(255, ""),
    I(256, "Z Shake"), I(257, ""), I(258, "Tilt Shake"), I(259, ""), I(260, "Channels"),
    I(261, ""), I(262, "Crop Input"), I(263, ""),
};
constexpr PRule kTwitchReference[] = {
    P(2, "Amount", "amount"), P(1, "Speed", "speed"), I(64, "Enable"),
    P(7, "Blur", "blur_enabled", PConv::Bool), P(4, "Color", "color_enabled", PConv::Bool),
    P(5, "Light", "light_enabled", PConv::Bool), P(6, "Scale", "scale_enabled", PConv::Bool),
    P(8, "Slide", "slide_enabled", PConv::Bool), P(9, "Time", "time_enabled", PConv::Bool),
    I(65, ""), I(66, "Behaviour"), P(10, "Ease In", "ease_in"), P(11, "Ease Out", "ease_out"),
    E(15, "Border", "border", kMinus1), P(13, "Show Twitch Only", "show_twitch_only", PConv::Bool),
    P(16, "Seed", "seed"), P(63, "Randomize Minimum", "randomize_minimum"), I(67, ""),
    I(12, "Operator Controls"), I(33, ""),
    P(34, "Blur Amount", "blur_amount"), P(35, "Blur Twitches [sec]", "blur_rate"),
    P(39, "Blur Tint", "blur_tint", PConv::Color), P(40, "Blur Holdout", "blur_holdout"),
    P(59, "Blur Holdout Sharpness", "blur_sharpness"), P(41, "Blur Boost", "blur_boost"),
    P(36, "Blur Opacity", "blur_opacity"), E(37, "Blur Transfer Mode", "blur_blend", kMinus1),
    P(38, "Blur Aspect", "blur_aspect"), P(60, "Use Lens Blur", "lens_blur", PConv::Bool),
    P(42, "Unique Blur Seed", "blur_seed"), I(43, ""), I(17, ""),
    P(18, "Color Amount", "color_amount"), P(19, "Color Twitches [sec]", "color_rate"),
    P(3, "Colorize", "colorize", PConv::Color), P(20, "Color Randomize", "color_randomize"),
    P(21, "Unique Color Seed", "color_seed"), I(22, ""), I(23, ""),
    P(24, "Light Amount", "light_amount"), P(25, "Light Twitches [sec]", "light_rate"),
    E(68, "Light Behaviour", "light_behavior", kMinus1), P(26, "Unique Light Seed", "light_seed"),
    I(27, ""), I(28, ""), P(29, "Scale Amount", "scale_amount"), P(30, "Scale Twitches [sec]", "scale_rate"),
    P(78, "Scale Origin", "scale_origin", PConv::PointRel), P(79, "Scale Origin Randomize", "scale_origin_random"),
    P(82, "Scale Motion Blur", "scale_motion_blur"), P(31, "Unique Scale Seed", "scale_seed"), I(32, ""),
    I(44, ""), P(45, "Slide Amount", "slide_amount"), P(46, "Slide Twitches [sec]", "slide_rate"),
    P(49, "Slide Direction", "slide_direction"), P(61, "Slide Spread", "slide_spread"),
    P(62, "Slide Tendency", "slide_tendency"), P(77, "Slide RGB Split", "slide_rgb_split"),
    P(14, "Slide Motion Blur", "slide_motion_blur"), P(50, "Unique Slide Seed", "slide_seed"), I(51, ""),
    I(52, ""), P(56, "Time Amount", "time_amount"), P(54, "Time Twitches [sec]", "time_rate"),
    E(55, "Time Direction", "time_direction", kMinus1), P(53, "Unique Time Seed", "time_seed"), I(57, ""), I(58, ""),
};
constexpr PRule kBccLensBlur[] = {
    P(1, "Iris Scale", "radius"), P(2, "Scale X", "scale_x"), P(3, "Scale Y", "scale_y"),
    P(4, "Iris Rotation", "iris_rotation"), P(5, "Iris Curvature", "iris_curvature"),
    P(6, "Highlight Boost", "highlight_boost"), P(7, "Mix with Original", "mix", PConv::Same, -1, 100),
    I(8, "Show Iris Widget"),
};
constexpr PRule kBccDirectionalBlur[] = {
    P(1, "Blur Amount", "amount"), P(2, "Angle", "angle"), P(3, "Mix with Original", "mix_source"),
    P(4, "Avoid Clipping", "boundary", PConv::Same, 1, 1),
};
constexpr PRule kBccLinearLumaKey[] = {
    I(1, "Effect Presets & Docs"), P(5, "Threshold", "threshold", PConv::Same, 100.0 / 255.0),
    P(1100, "Softness", "softness", PConv::Same, 100.0 / 255.0),
};
constexpr PRule kSapphireGlowDist[] = {
    P(1, "Brightness", "brightness"), P(2, "Color", "tint", PConv::Color),
    P(3, "Threshold", "threshold", PConv::Same, 100),
    P(4, "Threshold Add Color", "threshold_color", PConv::Color), P(5, "Glow Width", "width"),
    P(6, "Width Red", "width_red"), P(7, "Width Green", "width_green"), P(8, "Width Blue", "width_blue"),
    U(9, "Mask from Layer", 0), I(10, "Load Preset"), I(11, "Save Preset"), I(12, "Edit Mocha"),
    I(13, "Show Glow Width"), I(14, "Help"),
};
constexpr PRule kSapphireVignette[] = {
    U(45, "Effect", 1), P(50, "Center XY", "center", PConv::PointRel),
    P(51, "Squareness", "squareness"), P(52, "Radius", "radius"),
    P(53, "Rel Height", "relative_height"), P(54, "Rel Width", "relative_width"),
    P(55, "Rotate", "rotation"), P(56, "Edge Softness", "softness"), P(57, "Smooth Curve", "curve"),
    P(58, "Color", "color", PConv::Color), P(59, "Opacity", "opacity", PConv::Same, 100),
    U(60, "Source Brightness", 1), U(61, "Combine", 1),
    U(101, "Blur Amount", 0), U(102, "Blur Inside", 0),
    I(200, "Show Radius"), I(201, "Show Rotate"), I(202, "Show Center"),
    I(238, "Save Preset"), I(239, "Load Preset"), I(249, "Help"), I(241, "Edit Mocha"), I(250, "Mocha"),
};
// Lote 1.1.5 (Fx115.cpp): mesmos nomes, faixas e unidades; px e frações 1:1.
constexpr PRule kSDogVision[] = {
    E(50, "Channels", "channels", kMinus1), P(51, "Rotate Channels", "rotate_channels"),
    P(52, "Blur Channel1", "blur_channel1"), P(53, "Blur Channel2", "blur_channel2"),
    P(54, "Mix Original", "mix_original"), P(55, "Brightness", "brightness"), P(56, "Offset Darks", "offset_darks"),
    P(57, "Saturation", "saturation"), P(58, "Weight Source R", "weight_red"),
    P(59, "Weight Source G", "weight_green"), P(60, "Weight Source B", "weight_blue"), I(61, "Opacity"), I(0, "*"),
};
constexpr PRule kSVintageColor2Strip[] = {
    P(100, "Amount", "amount"), P(50, "Red Filter", "red_filter", PConv::Color),
    P(51, "Bluegreen Filter", "bluegreen_filter", PConv::Color), P(52, "Red Dye", "red_dye", PConv::Color),
    P(53, "Cyan Dye", "cyan_dye", PConv::Color), U(54, "Grain Amp", 0), U(55, "Grain Blur", 0),
    P(56, "Brightness", "brightness"), P(57, "Saturation", "saturation"), P(58, "Offset Darks", "offset_darks"),
    U(59, "Show", 1), I(0, "*"),
};
constexpr PRule kSVintageColor3Strip[] = {
    P(50, "Amount", "amount"), P(51, "Key Layer Density", "key_density"), U(52, "Grain Amp", 0),
    U(53, "Grain Blur", 0), P(54, "Brightness", "brightness"), P(55, "Tint", "tint", PConv::Color),
    P(56, "Saturation", "saturation"), P(57, "Offset Darks", "offset_darks"), U(58, "Show", 1), I(0, "*"),
};
constexpr PRule kSZebrafy[] = {
    P(50, "Source Blur", "source_blur"), P(51, "Frequency", "frequency"), P(52, "Phase Start", "phase"),
    P(53, "Phase Speed", "phase_speed"), P(54, "Brightness", "brightness"), P(55, "Color", "color", PConv::Color),
    P(56, "Offset", "offset"), P(57, "Scale By Source", "scale_by_source"), P(58, "Scale By Src Amp", "scale_amp"),
    P(100, "Mix With Source", "mix_source"), I(59, "Opacity"), I(0, "*"),
};
constexpr PRule kSZebrafyColor[] = {
    P(50, "Source Blur", "source_blur"), P(51, "Frequency", "frequency"), P(52, "Freq Red", "freq_red"),
    P(53, "Freq Green", "freq_green"), P(54, "Freq Blue", "freq_blue"), P(55, "Phase Start", "phase"),
    P(56, "Phase Red", "phase_red"), P(57, "Phase Green", "phase_green"), P(58, "Phase Blue", "phase_blue"),
    P(59, "Phase Speed", "phase_speed"), P(60, "Brightness", "brightness"), P(61, "Color", "color", PConv::Color),
    P(62, "Offset", "offset"), P(63, "Saturation", "saturation"), P(64, "Scale By Source", "scale_by_source"),
    P(65, "Scale By Src Amp", "scale_amp"), P(100, "Mix With Source", "mix_source"), I(66, "Opacity"), I(0, "*"),
};
constexpr PRule kSBandPass[] = {
    P(50, "Blur Amount1", "blur_amount1"), P(51, "Blur Amount2", "blur_amount2"), P(52, "Blur Rel X", "blur_rel_x"),
    P(53, "Blur Rel Y", "blur_rel_y"), P(54, "Brightness", "brightness"), P(55, "Saturation", "saturation"),
    P(56, "Offset Darks", "offset_darks"), I(57, "Opacity"), I(0, "*"),
};
constexpr PRule kSGlowOrthicon[] = {
    U(1, "Background", 0), U(2, "Matte from Layer", 0), P(50, "Darkness", "darkness"),
    P(51, "Color", "color", PConv::Color), P(52, "Threshold", "threshold"),
    P(53, "Threshold Add Color", "threshold_color", PConv::Color), P(54, "Darks Width", "width"),
    P(55, "Protect Width", "protect_width"), P(56, "Protect Amount", "protect_amount"), P(57, "Width X", "width_x"),
    P(58, "Width Y", "width_y"), P(59, "Subpixel", "subpixel", PConv::Bool), U(60, "Glow From Alpha", 0),
    U(61, "Glow Under Source", 0), U(62, "Source Opacity", 1), U(63, "Bg Brightness", 1), U(100, "Show", 1),
    U(64, "Invert Matte", 0), I(65, "Opacity"), I(0, "*"),
};
constexpr PRule kSEdgeColorize[] = {
    P(50, "Edge Smooth", "edge_smooth"), I(51, "Subpixel Smooth"), P(52, "Brightness", "brightness"),
    P(53, "Rotate Colors", "rotate_colors"), P(54, "Background", "background", PConv::Color),
    P(55, "Top", "top", PConv::Color), P(56, "Right", "right", PConv::Color), P(57, "Bottom", "bottom", PConv::Color),
    P(58, "Left", "left", PConv::Color), I(59, "Opacity"), I(0, "*"),
};
constexpr PRule kSEdgesInDirection[] = {
    P(50, "Edge Smooth", "edge_smooth"), I(51, "Subpixel Smooth"), P(52, "Brightness", "brightness"),
    P(53, "Saturation", "saturation"), P(54, "Offset Color", "offset_color", PConv::Color),
    P(55, "Direction XY", "direction", PConv::PointRel), P(56, "Bidirectional", "bidirectional", PConv::Bool),
    I(57, "Opacity"), I(0, "*"),
};
constexpr PRule kSEdgeDetectDouble[] = {
    P(50, "Edge Smooth1", "edge_smooth1"), P(51, "Edge Smooth2", "edge_smooth2"), I(52, "Subpixel Smooth"),
    P(53, "Brightness1", "brightness1"), P(54, "Brightness2", "brightness2"), P(55, "Saturation", "saturation"),
    P(56, "Threshold1", "threshold1"), P(57, "Threshold2", "threshold2"), E(58, "Show", "show", kMinus1),
    I(59, "Opacity"), I(0, "*"),
};
constexpr PRule kSFlysEyeRect[] = {
    P(50, "Tile Frequency", "tile_frequency"), P(51, "Tile Rel Height", "tile_rel_height"),
    P(52, "Tile Shift XY", "tile_shift", PConv::PointRel), P(53, "Inside Zdist", "inside_zdist"),
    P(54, "Inside Rotate", "inside_rotate"), P(55, "Overall Zdist", "overall_zdist"), E(56, "Wrap", "wrap", kMinus1),
    P(57, "Filter", "filter", PConv::Bool), I(58, "Opacity"), I(0, "*"),
};
constexpr PRule kSFlysEyeHex[] = {
    P(50, "Tile Frequency", "tile_frequency"), P(51, "Tile Rel Height", "tile_rel_height"),
    P(52, "Tile Shift XY", "tile_shift", PConv::PointRel), P(53, "Tile Rotate", "tile_rotate"),
    P(54, "Edge Softness", "edge_softness"), P(55, "Inside Zdist", "inside_zdist"),
    P(56, "Inside Rotate", "inside_rotate"), P(57, "Overall Zdist", "overall_zdist"), E(58, "Wrap", "wrap", kMinus1),
    P(59, "Filter", "filter", PConv::Bool), I(60, "Opacity"), I(0, "*"),
};
constexpr PRule kSFlysEyeCircles[] = {
    P(50, "Tile Frequency", "tile_frequency"), P(51, "Tile Rel Height", "tile_rel_height"),
    P(52, "Tile Shift XY", "tile_shift", PConv::PointRel), E(53, "Circle Overlap", "circle_overlap", kMinus1),
    P(54, "Circle Radius", "circle_radius"), P(55, "Edge Softness", "edge_softness"),
    P(56, "Inside Zdist", "inside_zdist"), P(57, "Inside Rotate", "inside_rotate"),
    P(58, "Overall Zdist", "overall_zdist"), E(59, "Wrap", "wrap", kMinus1), P(60, "Filter", "filter", PConv::Bool),
    I(61, "Opacity"), I(0, "*"),
};
constexpr PRule kSKaleidoRadial[] = {
    P(50, "Center XY", "center", PConv::PointRel), P(51, "Z Dist", "zdist"), P(52, "Slices", "slices"),
    P(53, "Rotate", "rotate"), P(54, "Rotate Kaleido", "rotate_kaleido"), P(55, "Rotate Inside", "rotate_inside"),
    P(56, "Rotate Inside Speed", "inside_speed"), P(57, "Shift Inside", "shift_inside", PConv::PointRel),
    P(100, "Kaleido Amount", "amount"), E(58, "Wrap", "wrap", kMinus1), P(59, "Filter", "filter", PConv::Bool),
    I(60, "Opacity"), I(0, "*"),
};
constexpr PRule kSStretchFrameEdges[] = {
    P(50, "Center Squeeze", "center_squeeze"), P(51, "Center Width", "center_width"),
    P(52, "Border Width", "border_width"), P(53, "Shift X", "shift_x"), P(54, "Smooth", "smooth"),
    E(55, "Wrap", "wrap", kMinus1), I(0, "*"),
};
constexpr PRule kSWarpWaves2[] = {
    U(1, "Matte from Layer", 0), P(50, "A Amplitude", "a_amplitude"), P(51, "A Frequency", "a_frequency"),
    P(52, "A Angle", "a_angle"), P(53, "A Displace Angle", "a_displace_angle"), P(54, "A Phase Start", "a_phase"),
    P(55, "A Phase Speed", "a_phase_speed"), P(56, "B Amplitude", "b_amplitude"), P(57, "B Frequency", "b_frequency"),
    P(58, "B Angle", "b_angle"), P(59, "B Displace Angle", "b_displace_angle"), P(60, "B Phase Start", "b_phase"),
    P(61, "B Phase Speed", "b_phase_speed"), P(62, "Z Dist", "zdist"), E(63, "Wrap X", "wrap_x", kMinus1),
    E(64, "Wrap Y", "wrap_y", kMinus1), P(65, "Filter", "filter", PConv::Bool), U(66, "Blur Matte", 0),
    U(67, "Invert Matte", 0), U(68, "Matte Use", 1), I(69, "Opacity"), I(0, "*"),
};
constexpr PRule kSWarpPuddle[] = {
    U(1, "Matte from Layer", 0), P(50, "Amplitude", "amplitude"), P(51, "Frequency", "frequency"),
    P(52, "Rel Height", "rel_height"), P(53, "Rotate Puddle", "rotate"),
    P(54, "Center XY", "center", PConv::PointRel), P(55, "Phase Start", "phase"), P(56, "Phase Speed", "phase_speed"),
    P(57, "Inner Radius", "inner_radius"), P(58, "Inner Softness", "inner_softness"),
    P(59, "Outer Radius", "outer_radius"), P(60, "Outer Softness", "outer_softness"), P(61, "Z Dist", "zdist"),
    E(62, "Wrap X", "wrap_x", kMinus1), E(63, "Wrap Y", "wrap_y", kMinus1), P(64, "Filter", "filter", PConv::Bool),
    U(65, "Blur Matte", 0), U(66, "Invert Matte", 0), U(67, "Matte Use", 1), I(68, "Opacity"), I(0, "*"),
};
constexpr PRule kSWarpPuff[] = {
    U(1, "Matte from Layer", 0), E(50, "Direction", "direction", kMinus1), P(51, "Amount", "amount"),
    P(52, "Smoothness", "smoothness"), P(53, "Rotate Warp Dir", "rotate_direction"),
    E(54, "Wrap X", "wrap_x", kMinus1), E(55, "Wrap Y", "wrap_y", kMinus1), P(56, "Filter", "filter", PConv::Bool),
    U(57, "Blur Matte", 0), U(58, "Invert Matte", 0), U(59, "Matte Use", 1), I(60, "Opacity"), I(0, "*"),
};
constexpr PRule kSWarpChroma[] = {
    U(1, "Matte from Layer", 0), P(50, "Steps", "steps"), P(51, "Center XY", "center", PConv::PointRel),
    P(52, "From Z Dist", "from_zdist"), P(53, "From Rotate", "from_rotate"), P(54, "From Shift X", "from_shift_x"),
    P(55, "From Shift Y", "from_shift_y"), P(56, "To Z Dist", "to_zdist"), P(57, "To Rotate", "to_rotate"),
    P(58, "To Shift X", "to_shift_x"), P(59, "To Shift Y", "to_shift_y"), P(100, "Warp Amount", "warp_amount"),
    P(60, "Brightness", "brightness"), P(61, "Color1", "color1", PConv::Color),
    P(62, "Color2", "color2", PConv::Color), P(63, "Color3", "color3", PConv::Color),
    P(64, "White Balance", "white_balance", PConv::Bool), E(65, "Wrap X", "wrap_x", kMinus1),
    E(66, "Wrap Y", "wrap_y", kMinus1), P(67, "Filter", "filter", PConv::Bool), U(68, "Blur Matte", 0),
    U(69, "Invert Matte", 0), U(70, "Matte Use", 1), I(71, "Opacity"), I(0, "*"),
};
constexpr PRule kSDistortBlur[] = {
    U(1, "Lens", 0), U(2, "Matte from Layer", 0), P(50, "Blur Amount", "blur_amount"),
    P(51, "Warp Amount", "warp_amount"), P(52, "Blur Lens", "blur_lens"),
    P(53, "Rotate Blur Dir", "rotate_direction"), P(100, "Amount Rel X", "amount_rel_x"),
    P(101, "Amount Rel Y", "amount_rel_y"), E(54, "Wrap X", "wrap_x", kMinus1), E(55, "Wrap Y", "wrap_y", kMinus1),
    I(56, "Subpixel"), U(57, "Blur Matte", 0), U(58, "Invert Matte", 0), U(59, "Matte Use", 1), I(60, "Opacity"),
    I(0, "*"),
};
constexpr FixedValue kBccLensDefaults[] = {{"highlight_boost", {0, 0, 0, 0}}};
constexpr FixedValue kBccDirectionalDefaults[] = {{"boundary", {1, 0, 0, 0}}, {"angle", {0, 0, 0, 0}}};
constexpr FixedValue kBccLinearLumaDefaults[] = {{"key_type", {1, 0, 0, 0}}, {"softness", {0, 0, 0, 0}}};
constexpr PRule kSapphireRays[] = {
    P(50, "Center XY", "center", PConv::PointRel),
    P(51, "Rays Length", "length", PConv::Same, 100),
    P(52, "Rays Brightness", "intensity"), P(53, "Rays Color", "color", PConv::Color),
    P(56, "Threshold", "threshold", PConv::Same, 100),
};
constexpr PRule kBccUnsharp[] = {
    P(2, "Radius", "radius"), P(3, "Amount", "amount"), P(4, "Threshold", "threshold"),
    P(6, "Mix with Original", "blend", PConv::Same, -1, 100),
};
constexpr PRule kBccHls[] = {
    P(2, "Hue", "hue"), P(3, "Saturation", "saturation"), P(4, "Lightness", "lightness"),
};

// 1.0.8: "Importar tudo do AE". Efeitos de plugins e do AE que o Aurea tem,
// sem a lista de parâmetros conferida num preset: entram com os padrões do
// Aurea (nota "parâmetros aproximados"). I(0, "*") = os parâmetros do AE que
// a regra não conhece ficam de fora em silêncio (a nota já diz).
constexpr PRule kApprox[] = {I(0, "*")};
// Unsharp Mask do AE: Amount (%), Radius (px), Threshold (0..255 níveis).
constexpr PRule kAeUnsharp[] = {
    P(1, "Amount", "amount"), P(2, "Radius", "radius"),
    P(3, "Threshold", "threshold", PConv::Same, 100.0 / 255.0),
    I(0, "*"),
};
// Camera Lens Blur: o raio; íris, mapa de desfoque e realces ficam no padrão.
constexpr PRule kCameraLensBlur[] = {P(1, "Blur Radius", "radius"), I(0, "*")};
constexpr PRule kColorista[] = {
    P(1, "Exposure", "exposure"), P(2, "Temperature", "temperature"), P(3, "Tint", "tint"),
    P(4, "Contrast", "contrast"), P(5, "Saturation", "saturation"),
    P(6, "Highlights", "highlights"), P(7, "Shadows", "shadows"),
    P(8, "Whites", "whites"), P(9, "Blacks", "blacks"), P(10, "Strength", "mix"),
};
constexpr PRule kBccBrightnessContrast[] = {
    P(2, "Brightness", "brightness"), P(3, "Contrast", "contrast"), I(0, "*"),
};
// O padrão do Retime óptico é 50 %; sem a velocidade do plugin, fica 100 %.
constexpr FixedValue kRetimeFixed[] = {{"speed", {100, 0, 0, 0}}};

// --- a tabela ----------------------------------------------------------------
// Lote Ajuste (FxAdjust.cpp): índices medidos no AE; números e cores 1:1, menus − 1.
constexpr PRule kAMonochrome[] = {
    U(1, "Mask from Layer", 0), P(50, "Weight Red", "weight_red"), P(51, "Weight Green", "weight_green"),
    P(52, "Weight Blue", "weight_blue"), P(53, "Brightness", "brightness"),
    P(54, "Mix With Source", "mix_with_source"), I(0, "*"),
};
constexpr PRule kAGamma[] = {
    U(1, "Mask from Layer", 0), P(50, "Gamma", "gamma"), P(51, "Gamma Red", "gamma_red"),
    P(52, "Gamma Green", "gamma_green"), P(53, "Gamma Blue", "gamma_blue"), P(54, "From Gamma", "from_gamma"),
    P(55, "From Gamma Red", "from_gamma_red"), P(56, "From Gamma Green", "from_gamma_green"),
    P(57, "From Gamma Blue", "from_gamma_blue"), P(58, "Scale Lights", "scale_lights"),
    P(59, "Scale Lights Red", "scale_lights_red"), P(60, "Scale Lights Green", "scale_lights_green"),
    P(61, "Scale Lights Blue", "scale_lights_blue"), P(62, "Offset Darks", "offset_darks"),
    P(63, "Offset Darks Red", "offset_darks_red"), P(64, "Offset Darks Green", "offset_darks_green"),
    P(65, "Offset Darks Blue", "offset_darks_blue"), I(0, "*"),
};
constexpr PRule kATint[] = {
    U(1, "Mask from Layer", 0), P(50, "Tint Lights", "tint_lights", PConv::Color),
    P(51, "Tint Darks", "tint_darks", PConv::Color), P(52, "Source Saturation", "source_saturation"),
    P(53, "Scale Lights", "scale_lights"), P(54, "Offset Darks", "offset_darks"), I(0, "*"),
};
constexpr PRule kAInvert[] = {
    U(1, "Mask from Layer", 0), P(50, "Invert Luma", "invert_luma", PConv::Bool),
    P(51, "Invert Chroma", "invert_chroma", PConv::Bool), P(52, "Invert Red", "invert_red", PConv::Bool),
    P(53, "Invert Green", "invert_green", PConv::Bool), P(54, "Invert Blue", "invert_blue", PConv::Bool),
    P(55, "Invert Alpha", "invert_alpha", PConv::Bool), P(56, "Remult By Alpha", "remult_by_alpha", PConv::Bool),
    P(57, "Scale Lights", "scale_lights"), P(58, "Tint Lights", "tint_lights", PConv::Color),
    P(59, "Tint Darks", "tint_darks", PConv::Color), P(60, "Offset Darks", "offset_darks"),
    P(61, "Saturation", "saturation"), I(0, "*"),
};
constexpr PRule kADuoTone[] = {
    U(1, "Mask from Layer", 0), P(50, "Color1", "color1", PConv::Color), P(51, "Color0", "color0", PConv::Color),
    P(52, "Invert", "invert", PConv::Bool), P(53, "Threshold", "threshold"), P(54, "Softness", "softness"),
    P(55, "Mix With Source", "mix_with_source"), I(0, "*"),
};
constexpr PRule kATriTone[] = {
    U(1, "Mask from Layer", 0), P(50, "Color2", "color2", PConv::Color), P(51, "Color1", "color1", PConv::Color),
    P(52, "Color0", "color0", PConv::Color), P(53, "Softness", "softness"), P(54, "Softness 12", "softness_12"),
    P(55, "Softness 01", "softness_01"), P(56, "Color2 At Bright", "color2_at"),
    P(57, "Color1 At Bright", "color1_at"), P(58, "Color0 At Bright", "color0_at"),
    P(59, "Mix With Source", "mix_with_source"), I(0, "*"),
};
constexpr PRule kAQuadTone[] = {
    U(1, "Mask from Layer", 0), P(50, "Color3", "color3", PConv::Color), P(51, "Color2", "color2", PConv::Color),
    P(52, "Color1", "color1", PConv::Color), P(53, "Color0", "color0", PConv::Color), P(54, "Softness", "softness"),
    P(55, "Softness 23", "softness_23"), P(56, "Softness 12", "softness_12"), P(57, "Softness 01", "softness_01"),
    P(58, "Color3 At Bright", "color3_at"), P(59, "Color2 At Bright", "color2_at"),
    P(60, "Color1 At Bright", "color1_at"), P(61, "Color0 At Bright", "color0_at"),
    P(62, "Mix With Source", "mix_with_source"), I(0, "*"),
};
constexpr PRule kAThreshold[] = {
    U(1, "Mask from Layer", 0), P(50, "Threshold", "threshold"),
    P(51, "Threshold Add Color", "threshold_add_color", PConv::Color), P(52, "Softness", "softness"),
    P(53, "Soft Rel Red", "soft_rel_red"), P(54, "Soft Rel Green", "soft_rel_green"),
    P(55, "Soft Rel Blue", "soft_rel_blue"), P(56, "Saturation", "saturation"), I(0, "*"),
};
constexpr PRule kAHotspots[] = {
    U(1, "Mask from Layer", 0), P(50, "Blur Input", "blur_input"), P(51, "Threshold", "threshold"),
    P(52, "Threshold Add Color", "threshold_add_color", PConv::Color), P(53, "Saturation", "saturation"),
    P(54, "Brightness", "brightness"), E(55, "Opacity", "opacity", kMinus1), I(0, "*"),
};
constexpr PRule kAHueSatBright[] = {
    U(1, "Mask from Layer", 0), P(50, "Hue Shift", "hue_shift"), P(51, "Preserve Luma", "preserve_luma", PConv::Bool),
    P(52, "Saturation", "saturation"), P(53, "Brightness", "brightness"),
    P(54, "Scale Colors", "scale_colors", PConv::Color), P(55, "Offset Darks", "offset_darks"), I(0, "*"),
};
constexpr PRule kAClampChroma[] = {
    U(1, "Mask from Layer", 0), P(50, "Clamp Chroma", "clamp_chroma"), P(51, "Scale Chroma", "scale_chroma"),
    P(52, "Clamp Luma", "clamp_luma"), P(53, "Scale Luma", "scale_luma"), I(0, "*"),
};
constexpr PRule kAChannelSwitcher[] = {
    U(1, "Mask from Layer", 0), E(50, "Red <-", "red_from", kMinus1), E(51, "Green <-", "green_from", kMinus1),
    E(52, "Blue <-", "blue_from", kMinus1), E(53, "Alpha <-", "alpha_from", kMinus1),
    P(54, "Scale Lights Red", "scale_red"), P(55, "Scale Lights Green", "scale_green"),
    P(56, "Scale Lights Blue", "scale_blue"), P(57, "Scale Lights Alpha", "scale_alpha"),
    P(58, "Offset Darks Red", "offset_red"), P(59, "Offset Darks Green", "offset_green"),
    P(60, "Offset Darks Blue", "offset_blue"), P(61, "Offset Darks Alpha", "offset_alpha"),
    P(62, "Output Premult", "output_premult", PConv::Bool), P(63, "Mix With Source", "mix_with_source"), I(0, "*"),
};
constexpr PRule kAShowBadColors[] = {
    U(1, "Mask from Layer", 0), P(50, "Min", "min"), P(51, "Max", "max"), P(52, "Min Luma", "min_luma"),
    P(53, "Max Luma", "max_luma"), P(54, "Min Chroma", "min_chroma"), P(55, "Max Chroma", "max_chroma"),
    P(56, "Min Rgb", "min_rgb", PConv::Color), P(57, "Max Rgb", "max_rgb", PConv::Color),
    P(58, "High Color", "high_color", PConv::Color), P(59, "Low Color", "low_color", PConv::Color),
    P(60, "Output Matte", "output_matte", PConv::Bool), P(61, "Invert Matte", "invert_matte", PConv::Bool), I(0, "*"),
};
// Lote Desfoque 1 (FxBlur.cpp): índices medidos de cada parâmetro.
constexpr PRule kABlur[] = {
    U(1, "Matte from Layer", 0), E(2, "Effect", "effect", kMinus1), P(50, "Blur Amount", "blur_amount"),
    P(51, "Blur Rel X", "blur_rel_x"), P(52, "Blur Rel Y", "blur_rel_y"), P(53, "Brightness", "brightness"),
    P(100, "Scale Opacity", "scale_opacity"), P(54, "Offset Darks", "offset_darks"),
    P(101, "Mix With Source", "mix_with_source"), E(55, "Filter", "filter", kMinus1),
    P(56, "Subpixel", "subpixel", PConv::Bool), E(60, "Opacity", "opacity", kMinus1), I(0, "*"),
};
constexpr PRule kABlurChannels[] = {
    U(1, "Matte from Layer", 0), P(50, "Blur Amount", "blur_amount"), P(51, "Blur Red", "blur_red"),
    P(52, "Blur Green", "blur_green"), P(53, "Blur Blue", "blur_blue"), P(54, "Blur Alpha", "blur_alpha"),
    P(55, "Blur Rel X", "blur_rel_x"), P(56, "Blur Rel Y", "blur_rel_y"), P(57, "Brightness", "brightness"),
    P(58, "Scale Red", "scale_red"), P(59, "Scale Green", "scale_green"), P(60, "Scale Blue", "scale_blue"),
    P(61, "Scale Alpha", "scale_alpha"), P(62, "Offset Darks", "offset_darks"), P(63, "Offset Red", "offset_red"),
    P(64, "Offset Green", "offset_green"), P(65, "Offset Blue", "offset_blue"), P(66, "Offset Alpha", "offset_alpha"),
    P(100, "Mix With Source", "mix_with_source"), E(67, "Filter", "filter", kMinus1),
    P(68, "Subpixel", "subpixel", PConv::Bool), E(72, "Opacity", "opacity", kMinus1), I(0, "*"),
};
constexpr PRule kABlurChroma[] = {
    U(1, "Matte from Layer", 0), P(50, "Blur Chroma", "blur_chroma"), P(51, "Blur Luminance", "blur_luminance"),
    P(52, "Blur Rel X", "blur_rel_x"), P(53, "Blur Rel Y", "blur_rel_y"), P(54, "Scale Chroma", "scale_chroma"),
    P(55, "Scale Luminance", "scale_luminance"), P(56, "Offset Result", "offset_result"),
    P(100, "Mix With Source", "mix_with_source"), E(57, "Filter", "filter", kMinus1),
    P(58, "Subpixel", "subpixel", PConv::Bool), E(61, "Opacity", "opacity", kMinus1), I(0, "*"),
};
constexpr PRule kABlurDirectional[] = {
    U(1, "Matte from Layer", 0), P(50, "Blur Amount", "blur_amount"), P(51, "Angle", "angle"),
    P(52, "Shift", "shift"), P(53, "Bias", "bias"), P(54, "Blur Red", "blur_red"), P(55, "Blur Green", "blur_green"),
    P(56, "Blur Blue", "blur_blue"), P(57, "Shift Red", "shift_red"), P(58, "Shift Green", "shift_green"),
    P(59, "Shift Blue", "shift_blue"), P(60, "Brightness", "brightness"), P(61, "Offset Darks", "offset_darks"),
    P(62, "Mix With Source", "mix_with_source"), E(63, "Edge Mode", "edge_mode", kMinus1),
    E(64, "Filter", "filter", kMinus1), E(68, "Opacity", "opacity", kMinus1), I(0, "*"),
};
constexpr PRule kASoftFocus[] = {
    U(1, "Mask from Layer", 0), P(50, "Soft Width", "soft_width"), P(51, "Width Rel X", "width_rel_x"),
    P(52, "Width Rel Y", "width_rel_y"), P(53, "Mix With Blurred", "mix_with_blurred"),
    P(54, "Mix With Source", "mix_with_source"), P(55, "Brightness", "brightness"),
    P(56, "Offset Darks", "offset_darks"), P(57, "Subpixel", "subpixel", PConv::Bool),
    E(58, "Opacity", "opacity", kMinus1), I(0, "*"),
};
constexpr PRule kAMedian[] = {
    U(2, "Mask from Layer", 0), E(1, "Effect", "effect", kMinus1), P(50, "Size", "size"),
    P(51, "Subpixel", "subpixel", PConv::Bool), P(52, "Size Rel X", "size_rel_x"), P(53, "Size Rel Y", "size_rel_y"),
    P(54, "Red Rel Size X", "red_rel_size_x"), P(55, "Red Rel Size Y", "red_rel_size_y"),
    P(56, "Green Rel Size X", "green_rel_size_x"), P(57, "Green Rel Size Y", "green_rel_size_y"),
    P(58, "Blue Rel Size X", "blue_rel_size_x"), P(59, "Blue Rel Size Y", "blue_rel_size_y"),
    P(60, "Alpha Rel Size X", "alpha_rel_size_x"), P(61, "Alpha Rel Size Y", "alpha_rel_size_y"), I(0, "*"),
};
// Lote Desfoque 2 (FxBlur2.cpp): índices medidos de cada parâmetro.
constexpr PRule kASharpen[] = {
    U(2, "Matte from Layer", 0), E(1, "Quality", "quality", kMinus1), P(50, "Sharpen Amp", "sharpen_amp"),
    P(105, "Edge Threshold", "edge_threshold"), P(106, "Small Detail Size", "small_detail_size"),
    P(107, "Scale Tiny Details", "scale_tiny_details"), P(108, "Scale Small Details", "scale_small_details"),
    P(109, "Scale Medium Details", "scale_medium_details"), P(110, "Scale Large Details", "scale_large_details"),
    P(51, "Sharpen Width", "sharpen_width"), P(100, "Sharpen Luma", "sharpen_luma"), P(101, "Sharpen Chroma", "sharpen_chroma"),
    P(102, "Sharpen Red", "sharpen_red"), P(103, "Sharpen Green", "sharpen_green"), P(104, "Sharpen Blue", "sharpen_blue"),
    E(52, "Opacity", "opacity", kMinus1), I(0, "*"),
};
constexpr PRule kAEdgeAwareBlur[] = {
    U(1, "Edge_Source", 0), U(2, "Matte from Layer", 0), P(50, "Blur Amount", "blur_amount"),
    P(51, "Blur Rel X", "blur_rel_x"), P(52, "Blur Rel Y", "blur_rel_y"), P(53, "Edge Threshold", "edge_threshold"),
    P(54, "Edge Smooth", "edge_smooth"), P(55, "Use Alpha Edges", "use_alpha_edges", PConv::Bool),
    E(56, "Blur Type", "blur_type", kMinus1), E(57, "Filter", "filter", kMinus1), P(58, "Subpixel", "subpixel", PConv::Bool),
    E(61, "Opacity", "opacity", kMinus1), I(0, "*"),
};
constexpr PRule kAGrainRemove[] = {
    U(1, "Mask from Layer", 0), P(50, "Smooth", "smooth"), P(51, "Smooth Luma", "smooth_luma"),
    P(52, "Smooth Chroma", "smooth_chroma"), P(53, "Edges Width", "edges_width"), P(54, "Edges Scale", "edges_scale"),
    P(55, "Edges Threshold", "edges_threshold"), E(56, "Show", "show", kMinus1), I(0, "*"),
};
constexpr PRule kADeband[] = {
    U(1, "Mask from Layer", 0), P(50, "Edge Threshold", "edge_threshold"), P(51, "Grow Edges", "grow_edges"),
    E(52, "Show", "show", kMinus1), P(53, "Diffuse Threshold", "diffuse_threshold"), P(54, "Diffuse Radius", "diffuse_radius"),
    P(55, "Pre Blur", "pre_blur"), P(56, "Post Blur", "post_blur"), E(57, "Opacity", "opacity", kMinus1), I(0, "*"),
};
constexpr PRule kABlurMotion[] = {
    U(1, "Matte from Layer", 0), E(2, "Effect", "effect", kMinus1), P(50, "Center XY", "center", PConv::PointRel),
    P(51, "From Z Dist", "from_z_dist"), P(52, "From Rotate", "from_rotate"), P(53, "From Shift X", "from_shift_x"),
    P(54, "From Shift Y", "from_shift_y"), P(55, "To Z Dist", "to_z_dist"), P(56, "To Rotate", "to_rotate"),
    P(57, "To Shift X", "to_shift_x"), P(58, "To Shift Y", "to_shift_y"), P(59, "Exposure Bias", "exposure_bias"),
    P(60, "Brightness", "brightness"), E(61, "Wrap X", "wrap_x", kMinus1), E(62, "Wrap Y", "wrap_y", kMinus1),
    E(63, "Blur Res", "blur_res", kMinus1), P(64, "Subpixel", "subpixel", PConv::Bool), E(68, "Opacity", "opacity", kMinus1),
    I(0, "*"),
};
constexpr PRule kADefocusPrism[] = {
    U(1, "Mask from Layer", 0), P(51, "Defocus Width", "defocus_width"), P(52, "Rel Height", "rel_height"),
    E(110, "Shape", "shape", kMinus1), P(111, "Show Shape", "show_shape", PConv::Bool), P(112, "Roundness", "roundness"),
    P(113, "Rotate", "rotate"), P(114, "Bokeh", "bokeh"), P(115, "Lens Noise", "lens_noise"), P(116, "Noise Freq", "noise_freq"),
    P(117, "Noise Freq Rel X", "noise_freq_rel_x"), P(118, "Noise Seed", "noise_seed"), P(53, "Gauss Blur", "gauss_blur"),
    P(54, "Use Gamma", "use_gamma"), P(100, "Boost Highlights", "boost_highlights"),
    P(101, "Hilight Threshold", "highlight_threshold"), P(55, "Brightness", "brightness"), P(56, "Offset Darks", "offset_darks"),
    P(58, "Scale Color", "scale_color", PConv::Color), P(59, "Chroma Sep", "chroma_sep"),
    P(60, "Chroma Ringthick", "chroma_ringthick"), P(104, "Chroma Distort", "chroma_distort"),
    P(102, "Mix With Source", "mix_with_source"), E(103, "Edge Mode", "edge_mode", kMinus1), E(61, "Opacity", "opacity", kMinus1),
    I(0, "*"),
};
constexpr PRule kARackDefocus[] = {
    U(2, "Mask from Layer", 0), E(1, "Effect", "mode", kMinus1), P(51, "Defocus Width", "defocus_width"),
    P(52, "Rel Height", "rel_height"), E(110, "Shape", "shape", kMinus1), P(111, "Show Shape", "show_shape", PConv::Bool),
    P(112, "Roundness", "roundness"), P(113, "Rotate", "rotate"), P(114, "Bokeh", "bokeh"), P(115, "Lens Noise", "lens_noise"),
    P(116, "Noise Freq", "noise_freq"), P(117, "Noise Freq Rel X", "noise_freq_rel_x"), P(118, "Noise Seed", "noise_seed"),
    P(53, "Gauss Blur", "gauss_blur"), P(54, "Use Gamma", "use_gamma"), P(100, "Boost Highlights", "boost_highlights"),
    P(101, "Hilight Threshold", "highlight_threshold"), P(104, "Chroma Distort", "chroma_distort"),
    P(105, "Color Fringing", "color_fringing"), P(55, "Brightness", "brightness"), P(56, "Offset Darks", "offset_darks"),
    P(102, "Mix With Source", "mix_with_source"), E(103, "Edge Mode", "edge_mode", kMinus1),
    P(58, "Soft Borders", "soft_borders", PConv::Bool), E(59, "Opacity", "opacity", kMinus1), I(0, "*"),
};
constexpr PRule kAEdgeBlur[] = {
    U(1, "Edge_Source", 0), P(50, "Blur Width", "blur_width"), P(51, "Edge Width", "edge_width"),
    P(52, "Edge Strength", "edge_strength"), P(53, "Edge Threshold", "edge_threshold"), E(54, "Show", "show", kMinus1),
    P(55, "Subpixel", "subpixel", PConv::Bool), E(56, "Matte Use", "matte_use", kMinus1), E(57, "Opacity", "opacity", kMinus1),
    I(0, "*"),
};
// Lote Distorcer 1 (FxDistort.cpp): índices medidos de cada parâmetro.
constexpr PRule kAWarpTransform[] = {
    U(1, "Matte from Layer", 0), P(50, "Scale X", "scale_x"), P(51, "Scale Y", "scale_y"),
    P(52, "Shift XY", "shift", PConv::PointRel), P(53, "Z Dist", "z_dist"), P(54, "Rotate", "rotate"),
    P(100, "Swivel", "swivel"), P(101, "Tilt", "tilt"), P(102, "Perspective Amount", "perspective_amount"),
    P(55, "Shear X", "shear_x"), P(56, "Shear Y", "shear_y"),
    E(57, "Wrap X", "wrap_x", kMinus1), E(58, "Wrap Y", "wrap_y", kMinus1), P(59, "Filter", "filter", PConv::Bool),
    I(0, "*"),
};
constexpr PRule kAWarpCornerPin[] = {
    P(50, "Corner1 XY", "corner1", PConv::PointRel), P(51, "Corner2 XY", "corner2", PConv::PointRel),
    P(52, "Corner3 XY", "corner3", PConv::PointRel), P(53, "Corner4 XY", "corner4", PConv::PointRel),
    P(54, "Filter", "filter", PConv::Bool), P(55, "Bulge X", "bulge_x"), P(56, "Bulge Y", "bulge_y"),
    E(57, "Wrap X", "wrap_x", kMinus1), E(58, "Wrap Y", "wrap_y", kMinus1), I(0, "*"),
};
constexpr PRule kAWarpPolar[] = {
    U(1, "Matte from Layer", 0), P(50, "Angle", "angle"), P(51, "Angle Repeats", "angle_repeats"),
    P(52, "Center XY", "center", PConv::PointRel), P(53, "Stretch X", "stretch_x"), P(54, "Stretch Y", "stretch_y"),
    P(55, "Inner Radius", "inner_radius"), P(56, "Outer Radius", "outer_radius"),
    E(57, "Wrap X", "wrap_x", kMinus1), E(58, "Wrap Y", "wrap_y", kMinus1), P(59, "Filter", "filter", PConv::Bool),
    I(0, "*"),
};
constexpr PRule kAWarpVortex[] = {
    U(1, "Matte from Layer", 0), P(50, "Vortex Start", "vortex_start"), P(51, "Vortex Speed", "vortex_speed"),
    P(52, "Angle Offset", "angle_offset"), P(53, "Center XY", "center", PConv::PointRel), P(54, "Z Dist", "z_dist"),
    P(55, "Inner Radius", "inner_radius"), E(56, "Wrap X", "wrap_x", kMinus1), E(57, "Wrap Y", "wrap_y", kMinus1),
    P(58, "Filter", "filter", PConv::Bool), I(0, "*"),
};
constexpr PRule kAWarpWaves[] = {
    U(1, "Matte from Layer", 0), P(50, "Amplitude", "amplitude"), P(51, "Frequency", "frequency"),
    P(52, "Angle", "angle"), P(53, "Displace Angle", "displace_angle"), P(54, "Phase Start", "phase_start"),
    P(55, "Phase Speed", "phase_speed"), P(56, "Z Dist", "z_dist"),
    E(57, "Wrap X", "wrap_x", kMinus1), E(58, "Wrap Y", "wrap_y", kMinus1), P(59, "Filter", "filter", PConv::Bool),
    I(0, "*"),
};
constexpr PRule kAWarpFishEye[] = {
    U(1, "Matte from Layer", 0), P(50, "Amount", "amount"), P(51, "Center XY", "center", PConv::PointRel),
    P(52, "Z Dist", "z_dist"), P(53, "Rotate", "rotate"), P(54, "Shift Orig X", "shift_orig_x"),
    P(55, "Shift Orig Y", "shift_orig_y"), E(56, "Wrap X", "wrap_x", kMinus1), E(57, "Wrap Y", "wrap_y", kMinus1),
    P(58, "Filter", "filter", PConv::Bool), I(0, "*"),
};
constexpr PRule kAWarpMagnify[] = {
    U(1, "Matte from Layer", 0), P(50, "Magnify Amount", "magnify_amount"), P(51, "Magnify Rel X", "magnify_rel_x"),
    P(52, "Magnify Rel Y", "magnify_rel_y"), P(53, "Lens Center", "lens_center", PConv::PointRel),
    P(54, "Lens Radius", "lens_radius"), P(55, "Lens Edge Width", "lens_edge_width"),
    P(56, "Lens Rel Height", "lens_rel_height"), P(57, "Lens Rel Width", "lens_rel_width"),
    P(58, "Lens Rotate", "lens_rotate"), P(59, "Lens Edge Shape", "lens_edge_shape"),
    E(60, "Wrap X", "wrap_x", kMinus1), E(61, "Wrap Y", "wrap_y", kMinus1), P(62, "Filter", "filter", PConv::Bool),
    I(0, "*"),
};
constexpr PRule kAWarpPerspective[] = {
    U(1, "Matte from Layer", 0), P(50, "Latitude", "latitude"), P(51, "Swing", "swing"), P(52, "Roll", "roll"),
    P(53, "Z Dist", "z_dist"), P(54, "Tele Lens Width", "tele_lens_width"), P(55, "Shift Orig X", "shift_orig_x"),
    P(56, "Shift Orig Y", "shift_orig_y"), E(57, "Wrap X", "wrap_x", kMinus1), E(58, "Wrap Y", "wrap_y", kMinus1),
    P(100, "Wrap Above Horizon", "wrap_above_horizon", PConv::Bool), P(59, "Filter", "filter", PConv::Bool),
    I(0, "*"),
};
constexpr PRule kAWarpRepeat[] = {
    U(1, "Matte from Layer", 0), P(50, "Steps", "steps"), P(51, "Center XY", "center", PConv::PointRel),
    P(52, "From Z Dist", "from_z_dist"), P(53, "From Rotate", "from_rotate"), P(54, "From Shift X", "from_shift_x"),
    P(55, "From Shift Y", "from_shift_y"), P(56, "To Z Dist", "to_z_dist"), P(57, "To Rotate", "to_rotate"),
    P(58, "To Shift X", "to_shift_x"), P(59, "To Shift Y", "to_shift_y"), P(100, "Warp Amount", "warp_amount"),
    P(60, "Exposure Bias", "exposure_bias"), E(61, "Wrap X", "wrap_x", kMinus1), E(62, "Wrap Y", "wrap_y", kMinus1),
    P(63, "Filter", "filter", PConv::Bool), I(0, "*"),
};
// Lote Estilizar 1 (FxStylize.cpp): índices medidos de cada parâmetro.
constexpr PRule kASolarize[] = {
    U(1, "Mask from Layer", 0), P(50, "Threshold", "threshold"), P(51, "Saturation", "saturation"),
    P(52, "Invert", "invert", PConv::Bool), P(53, "Brightness", "brightness"), P(54, "Offset Darks", "offset_darks"),
    I(0, "*"),
};
constexpr PRule kABleachBypass[] = {
    U(1, "Mask from Layer", 0), P(50, "Amount", "amount"), P(51, "Soft Focus", "soft_focus"),
    P(52, "Sharpen", "sharpen"), P(53, "Saturation", "saturation"), P(54, "Scale Lights", "scale_lights"),
    P(55, "Offset Darks", "offset_darks"), P(56, "Grain Amp", "grain_amp"), P(57, "Grain Amp Red", "grain_amp_red"),
    P(58, "Grain Amp Green", "grain_amp_green"), P(59, "Grain Amp Blue", "grain_amp_blue"),
    P(60, "Grain Amp Darks", "grain_amp_darks"), P(61, "Grain Amp Brights", "grain_amp_brights"),
    P(62, "Grain Blur", "grain_blur"), P(63, "Grain Blur Red", "grain_blur_red"),
    P(64, "Grain Blur Green", "grain_blur_green"), P(65, "Grain Blur Blue", "grain_blur_blue"),
    P(66, "Grain Mono", "grain_mono", PConv::Bool), P(67, "Grain Seed", "grain_seed"),
    P(68, "Scale Colors", "scale_colors", PConv::Color), I(0, "*"),
};
constexpr PRule kAPseudoColor[] = {
    U(1, "Mask from Layer", 0), P(50, "Frequency", "frequency"), P(51, "Hue Shift", "hue_shift"),
    P(52, "Saturation", "saturation"), P(53, "Brightness", "brightness"), P(54, "Scale By Source", "scale_by_source"),
    P(55, "Scale By Src Amp", "scale_by_src_amp"), P(56, "Mix With Source", "mix_with_source"), I(0, "*"),
};
constexpr PRule kAVignette[] = {
    P(50, "Center XY", "center", PConv::PointRel), P(51, "Squareness", "squareness"), P(52, "Radius", "radius"),
    P(53, "Rel Height", "rel_height"), P(54, "Rel Width", "rel_width"), P(55, "Rotate", "rotate"),
    P(56, "Edge Softness", "edge_softness"), P(57, "Smooth Curve", "smooth_curve"),
    P(58, "Color", "color", PConv::Color), P(59, "Opacity", "opacity"), P(101, "Blur Amount", "blur_amount"),
    P(102, "Blur Inside", "blur_inside"), P(60, "Source Brightness", "source_brightness"),
    E(61, "Combine", "combine", kMinus1), I(0, "*"),
};
constexpr PRule kAMosaic[] = {
    U(1, "Matte from Layer", 0), P(50, "Pixel Frequency", "pixel_frequency"),
    P(51, "Pixel Rel Height", "pixel_rel_height"), P(52, "Pixel Shift X", "pixel_shift_x"),
    P(53, "Pixel Shift Y", "pixel_shift_y"), P(54, "Smooth Colors", "smooth_colors"),
    P(100, "Mix With Source", "mix_with_source"), E(58, "Opacity", "opacity", kMinus1), I(0, "*"),
};
// Lote Estilizar 2 (EdgeDetect e KaleidoPolar): índices medidos de cada parâmetro.
constexpr PRule kAEdgeDetect[] = {
    U(2, "Mask from Layer", 0), E(1, "Effect", "effect", kMinus1), P(50, "Edge Smooth", "edge_smooth"),
    P(51, "Subpixel Smooth", "subpixel_smooth", PConv::Bool), P(52, "Brightness", "brightness"),
    P(53, "Saturation", "saturation"), P(54, "Threshold", "threshold"), P(55, "Weight Red", "weight_red"),
    P(56, "Weight Green", "weight_green"), P(57, "Weight Blue", "weight_blue"), E(58, "Opacity", "opacity", kMinus1),
    I(0, "*"),
};
constexpr PRule kAKaleidoPolar[] = {
    U(1, "Mask from Layer", 0), P(50, "Center XY", "center", PConv::PointRel), P(51, "Z Dist", "z_dist"),
    P(52, "Rotate", "rotate"), P(53, "Stretch X", "stretch_x"), P(54, "Stretch Y", "stretch_y"),
    P(55, "Inside Shift Y", "inside_shift_y"), P(56, "Angle Repeats", "angle_repeats"),
    P(100, "Kaleido Amount", "kaleido_amount"), P(57, "Filter", "filter", PConv::Bool), I(0, "*"),
};
// Lote Transições 1 (cortinas WipeCircle a WipeDiffuse e Dissolve): índices medidos de cada parâmetro.
constexpr PRule kAWipeCircle[] = {
    U(1, "Background", 0), E(50, "Transition Dir", "transition_dir", kMinus1),
    P(51, "Auto Trans", "auto_transition", PConv::Bool, 1, -1), P(52, "Wipe Percent", "wipe_percent"),
    E(53, "Wipe Direction", "wipe_direction", kMinus1), P(54, "Edge Softness", "edge_softness"),
    P(55, "Rel Width", "rel_width"), P(56, "Rotate", "rotate"), P(57, "Center XY", "center", PConv::PointRel),
    P(58, "Border Width", "border_width"), P(59, "Border Color", "border_color", PConv::Color),
    P(60, "Border Opacity", "border_opacity"), P(61, "Border Softness", "border_softness"),
    P(62, "Border Shift", "border_shift"), P(252, "Border Glow", "border_glow"), P(150, "Border Glow", "border_glow"),
    P(151, "Glow Width", "glow_width"), P(152, "Width Red", "width_red"), P(153, "Width Green", "width_green"),
    P(154, "Width Blue", "width_blue"), P(155, "Glow Color", "glow_color", PConv::Color),
    P(156, "Noise Amp", "noise_amp"), P(157, "Noise Freq", "noise_freq"), P(158, "Noise Speed", "noise_speed"),
    E(63, "Opacity", "opacity", kMinus1), I(0, "*"),
};
constexpr PRule kAWipeRectangle[] = {
    U(1, "Background", 0), E(50, "Transition Dir", "transition_dir", kMinus1),
    P(51, "Auto Trans", "auto_transition", PConv::Bool, 1, -1), P(52, "Wipe Percent", "wipe_percent"),
    E(53, "Wipe Direction", "wipe_direction", kMinus1), P(54, "Edge Softness", "edge_softness"),
    P(55, "Angle", "angle"), P(56, "Rel Width", "rel_width"), P(57, "Center XY", "center", PConv::PointRel),
    P(58, "Border Width", "border_width"), P(59, "Border Color", "border_color", PConv::Color),
    P(60, "Border Opacity", "border_opacity"), P(61, "Border Softness", "border_softness"),
    P(62, "Border Shift", "border_shift"), P(252, "Border Glow", "border_glow"), P(150, "Border Glow", "border_glow"),
    P(151, "Glow Width", "glow_width"), P(152, "Width Red", "width_red"), P(153, "Width Green", "width_green"),
    P(154, "Width Blue", "width_blue"), P(155, "Glow Color", "glow_color", PConv::Color),
    P(156, "Noise Amp", "noise_amp"), P(157, "Noise Freq", "noise_freq"), P(158, "Noise Speed", "noise_speed"),
    E(63, "Opacity", "opacity", kMinus1), I(0, "*"),
};
constexpr PRule kAWipeClock[] = {
    U(1, "Background", 0), E(50, "Transition Dir", "transition_dir", kMinus1),
    P(51, "Auto Trans", "auto_transition", PConv::Bool, 1, -1), P(52, "Wipe Percent", "wipe_percent"),
    E(53, "Direction", "direction", kMinus1), P(54, "Edge Softness", "edge_softness"),
    P(55, "Angle Open", "angle_open"), P(56, "Angle Close", "angle_close"),
    P(57, "Center XY", "center", PConv::PointRel), P(58, "Border Width", "border_width"),
    P(59, "Border Color", "border_color", PConv::Color), P(60, "Border Opacity", "border_opacity"),
    P(61, "Border Softness", "border_softness"), P(62, "Border Shift", "border_shift"),
    P(252, "Border Glow", "border_glow"), P(150, "Border Glow", "border_glow"), P(151, "Glow Width", "glow_width"),
    P(152, "Width Red", "width_red"), P(153, "Width Green", "width_green"), P(154, "Width Blue", "width_blue"),
    P(155, "Glow Color", "glow_color", PConv::Color), P(156, "Noise Amp", "noise_amp"),
    P(157, "Noise Freq", "noise_freq"), P(158, "Noise Speed", "noise_speed"), E(63, "Opacity", "opacity", kMinus1),
    I(0, "*"),
};
constexpr PRule kAWipeLine[] = {
    U(1, "Background", 0), E(50, "Transition Dir", "transition_dir", kMinus1),
    P(51, "Auto Trans", "auto_transition", PConv::Bool, 1, -1), P(52, "Wipe Percent", "wipe_percent"),
    P(53, "Edge Softness", "edge_softness"), P(54, "Angle", "angle"), P(55, "Border Width", "border_width"),
    P(56, "Border Color", "border_color", PConv::Color), P(57, "Border Opacity", "border_opacity"),
    P(58, "Border Softness", "border_softness"), P(59, "Border Shift", "border_shift"),
    P(252, "Border Glow", "border_glow"), P(150, "Border Glow", "border_glow"), P(151, "Glow Width", "glow_width"),
    P(152, "Width Red", "width_red"), P(153, "Width Green", "width_green"), P(154, "Width Blue", "width_blue"),
    P(155, "Glow Color", "glow_color", PConv::Color), P(156, "Noise Amp", "noise_amp"),
    P(157, "Noise Freq", "noise_freq"), P(158, "Noise Speed", "noise_speed"), E(60, "Opacity", "opacity", kMinus1),
    I(0, "*"),
};
constexpr PRule kAWipeWedge[] = {
    U(1, "Background", 0), E(50, "Transition Dir", "transition_dir", kMinus1),
    P(51, "Auto Trans", "auto_transition", PConv::Bool, 1, -1), P(52, "Wipe Percent", "wipe_percent"),
    E(53, "Wipe Direction", "wipe_direction", kMinus1), P(54, "Edge Softness", "edge_softness"),
    P(55, "Angle", "angle"), P(56, "Pointiness", "pointiness"), P(57, "Border Width", "border_width"),
    P(58, "Border Color", "border_color", PConv::Color), P(59, "Border Opacity", "border_opacity"),
    P(60, "Border Softness", "border_softness"), P(61, "Border Shift", "border_shift"),
    P(252, "Border Glow", "border_glow"), P(150, "Border Glow", "border_glow"), P(151, "Glow Width", "glow_width"),
    P(152, "Width Red", "width_red"), P(153, "Width Green", "width_green"), P(154, "Width Blue", "width_blue"),
    P(155, "Glow Color", "glow_color", PConv::Color), P(156, "Noise Amp", "noise_amp"),
    P(157, "Noise Freq", "noise_freq"), P(158, "Noise Speed", "noise_speed"), E(62, "Opacity", "opacity", kMinus1),
    I(0, "*"),
};
constexpr PRule kAWipeDoubleWedge[] = {
    U(1, "Background", 0), E(50, "Transition Dir", "transition_dir", kMinus1),
    P(51, "Auto Trans", "auto_transition", PConv::Bool, 1, -1), P(52, "Wipe Percent", "wipe_percent"),
    E(53, "Wipe Direction", "wipe_direction", kMinus1), P(54, "Edge Softness", "edge_softness"),
    P(55, "Angle", "angle"), P(56, "Pointiness", "pointiness"), P(57, "Border Width", "border_width"),
    P(58, "Border Color", "border_color", PConv::Color), P(59, "Border Opacity", "border_opacity"),
    P(60, "Border Softness", "border_softness"), P(61, "Border Shift", "border_shift"),
    P(252, "Border Glow", "border_glow"), P(150, "Border Glow", "border_glow"), P(151, "Glow Width", "glow_width"),
    P(152, "Width Red", "width_red"), P(153, "Width Green", "width_green"), P(154, "Width Blue", "width_blue"),
    P(155, "Glow Color", "glow_color", PConv::Color), P(156, "Noise Amp", "noise_amp"),
    P(157, "Noise Freq", "noise_freq"), P(158, "Noise Speed", "noise_speed"), E(62, "Opacity", "opacity", kMinus1),
    I(0, "*"),
};
constexpr PRule kAWipeFourWedges[] = {
    U(1, "Background", 0), E(50, "Transition Dir", "transition_dir", kMinus1),
    P(51, "Auto Trans", "auto_transition", PConv::Bool, 1, -1), P(52, "Wipe Percent", "wipe_percent"),
    E(53, "Wipe Direction", "wipe_direction", kMinus1), P(54, "Edge Softness", "edge_softness"),
    P(55, "Angle", "angle"), P(56, "Aspect Scale", "aspect_scale"), P(57, "Border Width", "border_width"),
    P(58, "Border Color", "border_color", PConv::Color), P(59, "Border Opacity", "border_opacity"),
    P(60, "Border Softness", "border_softness"), P(61, "Border Shift", "border_shift"),
    P(252, "Border Glow", "border_glow"), P(150, "Border Glow", "border_glow"), P(151, "Glow Width", "glow_width"),
    P(152, "Width Red", "width_red"), P(153, "Width Green", "width_green"), P(154, "Width Blue", "width_blue"),
    P(155, "Glow Color", "glow_color", PConv::Color), P(156, "Noise Amp", "noise_amp"),
    P(157, "Noise Freq", "noise_freq"), P(158, "Noise Speed", "noise_speed"), E(62, "Opacity", "opacity", kMinus1),
    I(0, "*"),
};
constexpr PRule kAWipeStar[] = {
    U(1, "Background", 0), E(50, "Transition Dir", "transition_dir", kMinus1),
    P(51, "Auto Trans", "auto_transition", PConv::Bool, 1, -1), P(52, "Wipe Percent", "wipe_percent"),
    E(53, "Wipe Direction", "wipe_direction", kMinus1), P(54, "Edge Softness", "edge_softness"),
    P(55, "Points", "points"), P(56, "Pointiness", "pointiness"), P(57, "Angle", "angle"),
    P(58, "Rel Width", "rel_width"), P(59, "Center XY", "center", PConv::PointRel),
    P(60, "Border Width", "border_width"), P(61, "Border Color", "border_color", PConv::Color),
    P(62, "Border Opacity", "border_opacity"), P(63, "Border Softness", "border_softness"),
    P(64, "Border Shift", "border_shift"), P(252, "Border Glow", "border_glow"), P(150, "Border Glow", "border_glow"),
    P(151, "Glow Width", "glow_width"), P(152, "Width Red", "width_red"), P(153, "Width Green", "width_green"),
    P(154, "Width Blue", "width_blue"), P(155, "Glow Color", "glow_color", PConv::Color),
    P(156, "Noise Amp", "noise_amp"), P(157, "Noise Freq", "noise_freq"), P(158, "Noise Speed", "noise_speed"),
    E(65, "Opacity", "opacity", kMinus1), I(0, "*"),
};
constexpr PRule kAWipeChecker[] = {
    U(1, "Background", 0), E(50, "Transition Dir", "transition_dir", kMinus1),
    P(51, "Auto Trans", "auto_transition", PConv::Bool, 1, -1), P(52, "Wipe Percent", "wipe_percent"),
    E(53, "Checkers", "checkers", kMinus1), P(54, "Edge Softness", "edge_softness"), P(55, "Angle", "angle"),
    P(56, "Frequency", "frequency"), P(57, "Rel Width", "rel_width"), P(58, "Rel Wid Pre Rot", "rel_wid_pre_rot"),
    P(59, "Shift XY", "shift", PConv::PointRel), P(60, "Grad Add", "grad_add"), P(61, "Grad Angle", "grad_angle"),
    P(62, "Border Width", "border_width"), P(63, "Border Color", "border_color", PConv::Color),
    P(64, "Border Opacity", "border_opacity"), P(65, "Border Softness", "border_softness"),
    P(66, "Border Shift", "border_shift"), P(252, "Border Glow", "border_glow"), P(150, "Border Glow", "border_glow"),
    P(151, "Glow Width", "glow_width"), P(152, "Width Red", "width_red"), P(153, "Width Green", "width_green"),
    P(154, "Width Blue", "width_blue"), P(155, "Glow Color", "glow_color", PConv::Color),
    P(156, "Noise Amp", "noise_amp"), P(157, "Noise Freq", "noise_freq"), P(158, "Noise Speed", "noise_speed"),
    E(67, "Opacity", "opacity", kMinus1), I(0, "*"),
};
constexpr PRule kAWipeStripes[] = {
    U(1, "Background", 0), E(50, "Transition Dir", "transition_dir", kMinus1),
    P(51, "Auto Trans", "auto_transition", PConv::Bool, 1, -1), P(52, "Wipe Percent", "wipe_percent"),
    P(53, "Edge Softness", "edge_softness"), P(54, "Angle", "angle"), P(55, "Frequency", "frequency"),
    P(56, "Shift Stripes", "shift_stripes"), P(57, "Grad Add", "grad_add"), P(58, "Grad Angle", "grad_angle"),
    P(59, "Border Width", "border_width"), P(60, "Border Color", "border_color", PConv::Color),
    P(61, "Border Opacity", "border_opacity"), P(62, "Border Softness", "border_softness"),
    P(63, "Border Shift", "border_shift"), P(252, "Border Glow", "border_glow"), P(150, "Border Glow", "border_glow"),
    P(151, "Glow Width", "glow_width"), P(152, "Width Red", "width_red"), P(153, "Width Green", "width_green"),
    P(154, "Width Blue", "width_blue"), P(155, "Glow Color", "glow_color", PConv::Color),
    P(156, "Noise Amp", "noise_amp"), P(157, "Noise Freq", "noise_freq"), P(158, "Noise Speed", "noise_speed"),
    E(64, "Opacity", "opacity", kMinus1), I(0, "*"),
};
constexpr PRule kAWipeDots[] = {
    U(1, "Background", 0), E(50, "Transition Dir", "transition_dir", kMinus1),
    P(51, "Auto Trans", "auto_transition", PConv::Bool, 1, -1), P(52, "Wipe Percent", "wipe_percent"),
    E(53, "Dots", "dots", kMinus1), P(54, "Edge Softness", "edge_softness"), P(55, "Angle", "angle"),
    P(56, "Frequency", "frequency"), P(57, "Rel Width", "rel_width"), P(58, "Rel Wid Pre Rot", "rel_wid_pre_rot"),
    P(59, "Shift XY", "shift", PConv::PointRel), P(60, "Grad Add", "grad_add"), P(61, "Grad Angle", "grad_angle"),
    P(62, "Border Width", "border_width"), P(63, "Border Color", "border_color", PConv::Color),
    P(64, "Border Opacity", "border_opacity"), P(65, "Border Softness", "border_softness"),
    P(66, "Border Shift", "border_shift"), P(252, "Border Glow", "border_glow"), P(150, "Border Glow", "border_glow"),
    P(151, "Glow Width", "glow_width"), P(152, "Width Red", "width_red"), P(153, "Width Green", "width_green"),
    P(154, "Width Blue", "width_blue"), P(155, "Glow Color", "glow_color", PConv::Color),
    P(156, "Noise Amp", "noise_amp"), P(157, "Noise Freq", "noise_freq"), P(158, "Noise Speed", "noise_speed"),
    E(67, "Opacity", "opacity", kMinus1), I(0, "*"),
};
constexpr PRule kAWipeRings[] = {
    U(1, "Background", 0), E(50, "Transition Dir", "transition_dir", kMinus1),
    P(51, "Auto Trans", "auto_transition", PConv::Bool, 1, -1), P(52, "Wipe Percent", "wipe_percent"),
    P(53, "Edge Softness", "edge_softness"), P(54, "Frequency", "frequency"), P(55, "Rel Width", "rel_width"),
    P(56, "Shift Stripes", "shift_stripes"), P(57, "Center XY", "center", PConv::PointRel), P(58, "Bulge", "bulge"),
    P(59, "Rotate", "rotate"), P(60, "Grad Add", "grad_add"), P(61, "Grad Angle", "grad_angle"),
    P(62, "Radial Grad", "radial_grad"), P(63, "Border Width", "border_width"),
    P(64, "Border Color", "border_color", PConv::Color), P(65, "Border Opacity", "border_opacity"),
    P(66, "Border Softness", "border_softness"), P(67, "Border Shift", "border_shift"),
    P(252, "Border Glow", "border_glow"), P(150, "Border Glow", "border_glow"), P(151, "Glow Width", "glow_width"),
    P(152, "Width Red", "width_red"), P(153, "Width Green", "width_green"), P(154, "Width Blue", "width_blue"),
    P(155, "Glow Color", "glow_color", PConv::Color), P(156, "Noise Amp", "noise_amp"),
    P(157, "Noise Freq", "noise_freq"), P(158, "Noise Speed", "noise_speed"), E(68, "Opacity", "opacity", kMinus1),
    I(0, "*"),
};
constexpr PRule kAWipeTiles[] = {
    U(1, "Background", 0), E(50, "Transition Dir", "transition_dir", kMinus1),
    P(51, "Auto Trans", "auto_transition", PConv::Bool, 1, -1), P(52, "Wipe Percent", "wipe_percent"),
    E(53, "Tile Shapes", "tile_shapes", kMinus1), E(54, "Shapes Dir", "shapes_dir", kMinus1),
    P(55, "Edge Softness", "edge_softness"), P(56, "Angle", "angle"), P(57, "Frequency", "frequency"),
    P(58, "Rel Width", "rel_width"), P(59, "Rel Wid Pre Rot", "rel_wid_pre_rot"),
    P(60, "Shift XY", "shift", PConv::PointRel), P(61, "Morph Shapes", "morph_shapes"), P(62, "Grad Add", "grad_add"),
    P(63, "Grad Angle", "grad_angle"), P(64, "Border Width", "border_width"),
    P(65, "Border Color", "border_color", PConv::Color), P(66, "Border Opacity", "border_opacity"),
    P(67, "Border Softness", "border_softness"), P(68, "Border Shift", "border_shift"),
    P(252, "Border Glow", "border_glow"), P(150, "Border Glow", "border_glow"), P(151, "Glow Width", "glow_width"),
    P(152, "Width Red", "width_red"), P(153, "Width Green", "width_green"), P(154, "Width Blue", "width_blue"),
    P(155, "Glow Color", "glow_color", PConv::Color), P(156, "Noise Amp", "noise_amp"),
    P(157, "Noise Freq", "noise_freq"), P(158, "Noise Speed", "noise_speed"), E(69, "Opacity", "opacity", kMinus1),
    I(0, "*"),
};
constexpr PRule kAWipePixelate[] = {
    U(1, "Background", 0), E(50, "Transition Dir", "transition_dir", kMinus1),
    P(51, "Auto Trans", "auto_transition", PConv::Bool, 1, -1), P(52, "Wipe Percent", "wipe_percent"),
    P(53, "Edge Width", "edge_width"), P(54, "Angle", "angle"), P(55, "Pixel Frequency", "pixel_frequency"),
    P(56, "Pixel Rel Width", "pixel_rel_width"), P(57, "Chunky", "chunky"), P(58, "Seed", "seed"), I(0, "*"),
};
constexpr PRule kAWipeDiffuse[] = {
    U(1, "Background", 0), E(50, "Transition Dir", "transition_dir", kMinus1),
    P(51, "Auto Trans", "auto_transition", PConv::Bool, 1, -1), P(52, "Wipe Percent", "wipe_percent"),
    P(53, "Edge Width", "edge_width"), P(54, "Angle", "angle"), P(55, "Diffuse Amount", "diffuse_amount"),
    E(56, "Wrap X", "wrap_x", kMinus1), E(57, "Wrap Y", "wrap_y", kMinus1), U(502, "Crop Left", 0),
    U(503, "Crop Right", 0), U(504, "Crop Top", 0), U(505, "Crop Bottom", 0), I(0, "*"),
};
constexpr PRule kADissolve[] = {
    U(1, "Background", 0), E(50, "Transition Dir", "transition_dir", kMinus1),
    P(51, "Auto Trans", "auto_transition", PConv::Bool, 1, -1), P(52, "Dissolve Percent", "dissolve_percent"),
    P(53, "Dissolve Speed", "dissolve_speed"), P(54, "Slow In", "slow_in"), P(55, "Slow Out", "slow_out"), I(0, "*"),
};
// Lote Transições 2 (DissolveLuma a DissolvePuddle): índices medidos de cada parâmetro.
constexpr PRule kADissolveLuma[] = {
    U(1, "Background", 0), E(50, "Transition Dir", "transition_dir", kMinus1),
    P(51, "Auto Trans", "auto_transition", PConv::Bool, 1, -1), P(52, "Dissolve Percent", "dissolve_percent"),
    P(53, "Softness", "softness"), E(54, "Use Luma Of", "use_luma_of", kMinus1),
    P(55, "Invert Pattern", "invert_pattern", PConv::Bool), P(56, "Smooth Pattern", "smooth_pattern"),
    E(57, "Opacity", "opacity", kMinus1), I(0, "*"),
};
constexpr PRule kADissolveFilm[] = {
    U(1, "Background", 0), E(50, "Transition Dir", "transition_dir", kMinus1),
    P(51, "Auto Trans", "auto_transition", PConv::Bool, 1, -1), P(52, "Dissolve Percent", "dissolve_percent"),
    P(53, "Gamma", "gamma"), E(54, "Opacity", "opacity", kMinus1), I(0, "*"),
};
constexpr PRule kADissolveStatic[] = {
    U(1, "Background", 0), E(50, "Transition Dir", "transition_dir", kMinus1),
    P(51, "Auto Trans", "auto_transition", PConv::Bool, 1, -1), P(52, "Dissolve Percent", "dissolve_percent"),
    I(0, "*"),
};
constexpr PRule kADissolveSpeckle[] = {
    U(1, "Background", 0), E(50, "Transition Dir", "transition_dir", kMinus1),
    P(51, "Auto Trans", "auto_transition", PConv::Bool, 1, -1), P(52, "Dissolve Percent", "dissolve_percent"),
    P(53, "Frequency", "frequency"), P(54, "Frequency Rel Y", "frequency_rel_y"), P(55, "Octaves", "octaves"),
    P(56, "Seed", "seed"), E(57, "Opacity", "opacity", kMinus1), P(100, "Edge Softness", "edge_softness"), I(0, "*"),
};
constexpr PRule kADissolveDiffuse[] = {
    U(1, "Background", 0), E(50, "Transition Dir", "transition_dir", kMinus1),
    P(51, "Auto Trans", "auto_transition", PConv::Bool, 1, -1), P(52, "Dissolve Percent", "dissolve_percent"),
    P(53, "Max Amount", "max_amount"), P(54, "Rel Amount X", "rel_amount_x"), P(55, "Rel Amount Y", "rel_amount_y"),
    E(56, "Wrap X", "wrap_x", kMinus1), E(57, "Wrap Y", "wrap_y", kMinus1), U(502, "Crop Left", 0),
    U(503, "Crop Right", 0), U(504, "Crop Top", 0), U(505, "Crop Bottom", 0), I(0, "*"),
};
constexpr PRule kADissolveBlur[] = {
    U(1, "Background", 0), E(50, "Transition Dir", "transition_dir", kMinus1),
    P(51, "Auto Trans", "auto_transition", PConv::Bool, 1, -1), P(52, "Dissolve Percent", "dissolve_percent"),
    P(53, "Blur Amount", "blur_amount"), P(54, "Blur Rel X", "blur_rel_x"), P(55, "Blur Rel Y", "blur_rel_y"),
    P(56, "Blur Rel From", "blur_rel_from"), P(57, "Blur Rel To", "blur_rel_to"),
    E(58, "Blur Filter", "blur_filter", kMinus1), E(59, "Opacity", "opacity", kMinus1), I(0, "*"),
};
constexpr PRule kADissolveWaves[] = {
    U(1, "Background", 0), E(50, "Transition Dir", "transition_dir", kMinus1),
    P(51, "Auto Trans", "auto_transition", PConv::Bool, 1, -1), P(52, "Dissolve Percent", "dissolve_percent"),
    P(53, "Frequency", "frequency"), P(54, "Amplitude", "amplitude"), P(55, "Rel Amp2", "rel_amp2"),
    P(56, "Angle", "angle"), P(57, "Displace Angle", "displace_angle"), P(58, "Phase Start", "phase_start"),
    P(59, "Phase Speed", "phase_speed"), P(60, "Slow In", "slow_in"), P(61, "Slow Out", "slow_out"),
    E(62, "Wrap X", "wrap_x", kMinus1), E(63, "Wrap Y", "wrap_y", kMinus1), P(64, "Filter", "filter", PConv::Bool),
    E(65, "Opacity", "opacity", kMinus1), U(502, "Crop Left", 0), U(503, "Crop Right", 0), U(504, "Crop Top", 0),
    U(505, "Crop Bottom", 0), I(0, "*"),
};
constexpr PRule kADissolveVortex[] = {
    U(1, "Background", 0), E(50, "Transition Dir", "transition_dir", kMinus1),
    P(51, "Auto Trans", "auto_transition", PConv::Bool, 1, -1), P(52, "Dissolve Percent", "dissolve_percent"),
    P(53, "Center XY", "center", PConv::PointRel), P(54, "Vortex Amount", "vortex_amount"),
    P(55, "Rel Amount2", "rel_amount2"), P(56, "Rotate Amount", "rotate_amount"),
    P(57, "Inner Radius", "inner_radius"), P(58, "Slow In", "slow_in"), P(59, "Slow Out", "slow_out"),
    E(60, "Wrap X", "wrap_x", kMinus1), E(61, "Wrap Y", "wrap_y", kMinus1), P(62, "Filter", "filter", PConv::Bool),
    E(63, "Opacity", "opacity", kMinus1), U(502, "Crop Left", 0), U(503, "Crop Right", 0), U(504, "Crop Top", 0),
    U(505, "Crop Bottom", 0), I(0, "*"),
};
constexpr PRule kADissolveBubble[] = {
    U(1, "Background", 0), E(50, "Transition Dir", "transition_dir", kMinus1),
    P(51, "Auto Trans", "auto_transition", PConv::Bool, 1, -1), P(52, "Dissolve Percent", "dissolve_percent"),
    P(53, "Frequency", "frequency"), P(54, "Frequency Rel Y", "frequency_rel_y"), P(55, "Octaves", "octaves"),
    P(56, "Seed", "seed"), P(57, "Amplitude", "amplitude"), P(58, "Rel Amp2", "rel_amp2"),
    P(59, "Slow In", "slow_in"), P(60, "Slow Out", "slow_out"), E(61, "Wrap X", "wrap_x", kMinus1),
    E(62, "Wrap Y", "wrap_y", kMinus1), P(63, "Filter", "filter", PConv::Bool), E(64, "Opacity", "opacity", kMinus1),
    U(502, "Crop Left", 0), U(503, "Crop Right", 0), U(504, "Crop Top", 0), U(505, "Crop Bottom", 0), I(0, "*"),
};
constexpr PRule kADissolveDistort[] = {
    U(1, "Background", 0), E(50, "Transition Dir", "transition_dir", kMinus1),
    P(51, "Auto Trans", "auto_transition", PConv::Bool, 1, -1), P(52, "Dissolve Percent", "dissolve_percent"),
    P(53, "Amplitude", "amplitude"), P(54, "Rel Amp From", "rel_amp_from"), P(55, "Rel Amp To", "rel_amp_to"),
    P(56, "Smoothness", "smoothness"), P(57, "Rotate Warp Dir", "rotate_warp_dir"), P(58, "Slow In", "slow_in"),
    P(59, "Slow Out", "slow_out"), E(60, "Wrap X", "wrap_x", kMinus1), E(61, "Wrap Y", "wrap_y", kMinus1),
    P(62, "Filter", "filter", PConv::Bool), E(63, "Opacity", "opacity", kMinus1), I(0, "*"),
};
constexpr PRule kADissolvePuddle[] = {
    U(1, "Background", 0), E(50, "Transition Dir", "transition_dir", kMinus1),
    P(51, "Auto Trans", "auto_transition", PConv::Bool, 1, -1), P(52, "Dissolve Percent", "dissolve_percent"),
    P(53, "Center XY", "center", PConv::PointRel), P(54, "Frequency", "frequency"), P(55, "Rel Height", "rel_height"),
    P(56, "Amplitude", "amplitude"), P(57, "Rel Amp2", "rel_amp2"), P(58, "Rotate Puddle", "rotate_puddle"),
    P(59, "Phase Start", "phase_start"), P(60, "Phase Speed", "phase_speed"), P(61, "Inner Radius", "inner_radius"),
    P(62, "Inner Softness", "inner_softness"), P(63, "Outer Radius", "outer_radius"),
    P(64, "Outer Softness", "outer_softness"), P(65, "Slow In", "slow_in"), P(66, "Slow Out", "slow_out"),
    E(67, "Wrap X", "wrap_x", kMinus1), E(68, "Wrap Y", "wrap_y", kMinus1), P(69, "Filter", "filter", PConv::Bool),
    E(70, "Opacity", "opacity", kMinus1), U(502, "Crop Left", 0), U(503, "Crop Right", 0), U(504, "Crop Top", 0),
    U(505, "Crop Bottom", 0), I(0, "*"),
};
// Lote Renderizar 1 (gradientes, grade e forma): índices medidos de cada parâmetro.
constexpr PRule kAGradient[] = {
    U(1, "Mask from Layer", 0), U(235, "Mask from Path", 0), U(544, "Dilation Quality", 0),
    U(530, "Combine Masks", 0), P(50, "Start XY", "start", PConv::PointRel), P(51, "End XY", "end", PConv::PointRel),
    P(52, "Start Color", "start_color", PConv::Color), P(53, "End Color", "end_color", PConv::Color),
    P(100, "Swap Colors", "swap_colors", PConv::Bool), P(54, "Brightness", "brightness"),
    P(55, "Add Noise", "add_noise"), P(56, "Smooth Curve", "smooth_curve"), P(57, "Bg Brightness", "bg_brightness"),
    E(58, "Combine", "combine", kMinus1), E(59, "Input Opacity", "input_opacity", kMinus1),
    E(60, "Output Opacity", "output_opacity", kMinus1), U(540, "Mask Use", 0), U(541, "Blur Mask", 0),
    U(542, "Invert Mask", 0), I(0, "*"),
};
constexpr PRule kAGradientRadial[] = {
    U(1, "Mask from Layer", 0), U(235, "Mask from Path", 0), U(544, "Dilation Quality", 0),
    U(530, "Combine Masks", 0), P(50, "Center XY", "center", PConv::PointRel), P(51, "Inner Radius", "inner_radius"),
    P(52, "Outer Radius", "outer_radius"), P(53, "Rel Height", "rel_height"), P(54, "Rel Width", "rel_width"),
    P(55, "Rotate", "rotate"), P(56, "Inner Color", "inner_color", PConv::Color),
    P(57, "Outer Color", "outer_color", PConv::Color), P(100, "Swap Colors", "swap_colors", PConv::Bool),
    P(58, "Brightness", "brightness"), P(59, "Add Noise", "add_noise"), P(60, "Smooth Curve", "smooth_curve"),
    P(61, "Bg Brightness", "bg_brightness"), E(62, "Combine", "combine", kMinus1),
    E(63, "Input Opacity", "input_opacity", kMinus1), E(64, "Output Opacity", "output_opacity", kMinus1),
    U(540, "Mask Use", 0), U(541, "Blur Mask", 0), U(542, "Invert Mask", 0), I(0, "*"),
};
constexpr PRule kAGradientMulti[] = {
    U(1, "Mask from Layer", 0), U(235, "Mask from Path", 0), U(544, "Dilation Quality", 0),
    U(530, "Combine Masks", 0), P(50, "Softness", "softness"), P(51, "Softness Falloff", "softness_falloff"),
    P(52, "Point 1 Enable", "point1_enable", PConv::Bool), P(53, "Color 1", "color1", PConv::Color),
    P(54, "Point 1 XY", "point1", PConv::PointRel), P(55, "Softness 1", "softness1"), P(56, "Size 1", "size1"),
    P(57, "Point 2 Enable", "point2_enable", PConv::Bool), P(58, "Color 2", "color2", PConv::Color),
    P(59, "Point 2 XY", "point2", PConv::PointRel), P(60, "Softness 2", "softness2"), P(61, "Size 2", "size2"),
    P(62, "Point 3 Enable", "point3_enable", PConv::Bool), P(63, "Color 3", "color3", PConv::Color),
    P(64, "Point 3 XY", "point3", PConv::PointRel), P(65, "Softness 3", "softness3"), P(66, "Size 3", "size3"),
    P(67, "Point 4 Enable", "point4_enable", PConv::Bool), P(68, "Color 4", "color4", PConv::Color),
    P(69, "Point 4 XY", "point4", PConv::PointRel), P(70, "Softness 4", "softness4"), P(71, "Size 4", "size4"),
    P(72, "Point 5 Enable", "point5_enable", PConv::Bool), P(73, "Color 5", "color5", PConv::Color),
    P(74, "Point 5 XY", "point5", PConv::PointRel), P(75, "Softness 5", "softness5"), P(76, "Size 5", "size5"),
    P(77, "Point 6 Enable", "point6_enable", PConv::Bool), P(78, "Color 6", "color6", PConv::Color),
    P(79, "Point 6 XY", "point6", PConv::PointRel), P(80, "Softness 6", "softness6"), P(81, "Size 6", "size6"),
    E(82, "Combine", "combine", kMinus1), P(83, "Bg Brightness", "bg_brightness"),
    E(84, "Input Opacity", "input_opacity", kMinus1), E(85, "Output Opacity", "output_opacity", kMinus1),
    U(540, "Mask Use", 0), U(541, "Blur Mask", 0), U(542, "Invert Mask", 0), I(0, "*"),
};
constexpr PRule kAGrid[] = {
    U(1, "Mask from Layer", 0), U(235, "Mask from Path", 0), U(544, "Dilation Quality", 0),
    U(530, "Combine Masks", 0), P(50, "Boxes X", "boxes_x"), P(51, "Boxes Y", "boxes_y"),
    P(52, "Grid Size", "grid_size"), P(53, "Grid Size X", "grid_size_x"), P(54, "Grid Size Y", "grid_size_y"),
    P(55, "Shift XY", "shift", PConv::PointRel), P(56, "Line Width", "line_width"),
    P(57, "H Line Rel Width", "h_line_rel_width"), P(58, "V Line Rel Width", "v_line_rel_width"),
    P(59, "Major Line Spacing", "major_line_spacing"), P(60, "Major Line Width", "major_line_width"),
    P(61, "Brightness", "brightness"), P(62, "Color", "color", PConv::Color), P(63, "Grid Opacity", "grid_opacity"),
    P(64, "Latitude", "latitude"), P(65, "Swing", "swing"), P(66, "Roll", "roll"), P(67, "Z Dist", "z_dist"),
    P(68, "Tele Lens Width", "tele_lens_width"), P(69, "Bg Brightness", "bg_brightness"),
    E(70, "Combine", "combine", kMinus1), E(71, "Opacity", "opacity", kMinus1), U(540, "Mask Use", 0),
    U(541, "Blur Mask", 0), U(542, "Invert Mask", 0), U(506, "Enable Motion Blur", 0), U(507, "Shutter Angle", 0),
    U(508, "Samples", 0), I(0, "*"),
};
constexpr PRule kAShape[] = {
    U(1, "Mask from Layer", 0), U(235, "Mask from Path", 0), U(544, "Dilation Quality", 0),
    U(530, "Combine Masks", 0), P(50, "Center XY", "center", PConv::PointRel), P(51, "Size", "size"),
    P(52, "Rel Width", "rel_width"), P(53, "Rel Height", "rel_height"), P(54, "Points", "points"),
    P(55, "Pointiness", "pointiness"), P(56, "Roundness", "roundness"), P(57, "Swirl", "swirl"),
    P(58, "Rotate", "rotate"), P(59, "Rotate Pre Scale", "rotate_pre_scale"), P(60, "Blur", "blur"),
    P(61, "Brightness1", "brightness1"), P(62, "Color1", "color1", PConv::Color),
    P(63, "Color0", "color0", PConv::Color), P(64, "Offset0", "offset0"), P(65, "Bg Brightness", "bg_brightness"),
    E(66, "Combine", "combine", kMinus1), E(67, "Opacity", "opacity", kMinus1), U(540, "Mask Use", 0),
    U(541, "Blur Mask", 0), U(542, "Invert Mask", 0), U(506, "Enable Motion Blur", 0), U(507, "Shutter Angle", 0),
    U(508, "Samples", 0), I(0, "*"),
};
// Lote Transições 3 (SwishPan, CardFlip, Swish3D): índices medidos de cada parâmetro.
constexpr PRule kASwishPan[] = {
    U(1, "Background", 0), E(50, "Transition Dir", "transition_dir", kMinus1),
    P(51, "Auto Trans", "auto_transition", PConv::Bool, 1, -1), P(52, "Wipe Percent", "wipe_percent"),
    E(53, "Direction", "direction", kMinus1), P(54, "Blur Amount", "blur_amount"), P(55, "Overlap", "overlap"),
    P(56, "Slow In", "slow_in"), P(57, "Slow Out", "slow_out"), E(58, "Opacity", "opacity", kMinus1),
    P(59, "Swish Auto Trans", "swish_auto_trans", PConv::Bool), I(0, "*"),
};
constexpr PRule kACardFlip[] = {
    U(1, "Background", 0), E(50, "Transition Dir", "transition_dir", kMinus1),
    P(51, "Auto Trans", "auto_transition", PConv::Bool, 1, -1), P(52, "Amount", "amount"),
    P(53, "Slow In", "slow_in"), P(54, "Slow Out", "slow_out"), P(55, "Revolutions", "revolutions"),
    E(56, "Spin Direction", "spin_direction", kMinus1), P(57, "Shift", "shift"),
    E(58, "Shift Direction", "shift_direction", kMinus1), P(59, "Perspective Amount", "perspective_amount"),
    P(60, "Shadow Color", "shadow_color", PConv::Color), P(61, "Shadow Opacity", "shadow_opacity"),
    P(62, "Shadow Blur", "shadow_blur"), P(63, "Shadow Shift X", "shadow_shift_x"),
    P(64, "Shadow Shift Y", "shadow_shift_y"), E(65, "Opacity", "opacity", kMinus1),
    U(252, "Motion Blur", 0), U(506, "Enable Motion Blur", 0), U(507, "Shutter Angle", 0),
    U(508, "Samples", 0), I(0, "*"),
};
constexpr PRule kASwish3D[] = {
    U(1, "Background", 0), E(2, "Effect", "mode", kMinus1), E(50, "Transition Dir", "transition_dir", kMinus1),
    P(51, "Auto Trans", "auto_transition", PConv::Bool, 1, -1), P(52, "Wipe Percent", "wipe_percent"),
    P(53, "Center XY", "center", PConv::PointRel), P(54, "Motion Blur", "motion_blur"), P(55, "Z Dist", "z_dist"),
    P(56, "Rotate", "rotate"), P(57, "Swivel", "swivel"), P(58, "Tilt", "tilt"),
    P(59, "Perspective Amount", "perspective_amount"), P(60, "Shift X", "shift_x"), P(61, "Shift Y", "shift_y"),
    P(62, "Scale", "scale"), P(63, "Scale Rel X", "scale_rel_x"), P(64, "Scale Rel Y", "scale_rel_y"),
    P(65, "Shear X", "shear_x"), P(66, "Shear Y", "shear_y"), P(67, "Rel Amp From", "rel_amp_from"),
    P(68, "Rel Amp To", "rel_amp_to"), E(69, "Fade", "fade", kMinus1), P(70, "Fade Mid Time", "fade_mid_time"),
    P(71, "Slow In", "slow_in"), P(72, "Slow Out", "slow_out"), E(73, "Wrap From X", "wrap_from_x", kMinus1),
    E(74, "Wrap From Y", "wrap_from_y", kMinus1), E(75, "Wrap To X", "wrap_to_x", kMinus1),
    E(76, "Wrap To Y", "wrap_to_y", kMinus1), P(77, "Filter", "filter", PConv::Bool),
    P(78, "Brightness", "brightness"), P(79, "Mid Brightness", "mid_brightness"),
    P(105, "Swish Auto Trans", "swish_auto_trans", PConv::Bool), U(100, "Steps", 0), U(101, "Color1", 0),
    U(102, "Color2", 0), U(103, "Color3", 0), U(104, "White Balance", 0), U(80, "Opacity", 0),
    I(0, "*"),
};
// Lote Estilizar 3 (relevo, posterizar, difusão e neblina): índices medidos de cada parâmetro.
constexpr PRule kAEmboss[] = {
    U(1, "Bumps", 0), U(2, "Matte from Layer", 0), U(235, "Matte from Path", 0),
    P(50, "Light Dir XY", "light_dir", PConv::PointRel), P(51, "Brightness", "brightness"),
    P(52, "Light Color", "light_color", PConv::Color), P(53, "Bumps Scale", "bumps_scale"),
    P(54, "Bumps Threshold", "bumps_threshold"), P(55, "Bumps Smooth", "bumps_smooth"),
    P(56, "Subpixel Smooth", "subpixel_smooth", PConv::Bool), P(57, "Blur Matte", "blur_matte"),
    P(58, "Invert Matte", "invert_matte", PConv::Bool), E(59, "Matte Use", "matte_use", kMinus1),
    E(60, "Opacity", "opacity", kMinus1), U(502, "Crop Left", 0), U(503, "Crop Right", 0), U(504, "Crop Top", 0),
    U(505, "Crop Bottom", 0), I(0, "*"),
};
constexpr PRule kAEmbossShiny[] = {
    U(1, "Bumps", 0), U(2, "Matte from Layer", 0), U(235, "Matte from Path", 0),
    P(50, "Light Dir XY", "light_dir", PConv::PointRel), P(51, "Brightness", "brightness"),
    P(52, "Light Color", "light_color", PConv::Color), P(53, "Bumps Scale", "bumps_scale"),
    P(54, "Bumps Threshold", "bumps_threshold"), P(55, "Bumps Smooth", "bumps_smooth"),
    P(56, "Subpixel Smooth", "subpixel_smooth", PConv::Bool), P(57, "Hilight Brightness", "hilight_brightness"),
    P(58, "Hilight Size", "hilight_size"), P(59, "Blur Matte", "blur_matte"),
    P(60, "Invert Matte", "invert_matte", PConv::Bool), E(61, "Matte Use", "matte_use", kMinus1),
    E(62, "Opacity", "opacity", kMinus1), U(502, "Crop Left", 0), U(503, "Crop Right", 0), U(504, "Crop Top", 0),
    U(505, "Crop Bottom", 0), I(0, "*"),
};
constexpr PRule kAEmbossDistort[] = {
    U(1, "Bumps", 0), U(2, "Matte from Layer", 0), U(235, "Matte from Path", 0),
    P(50, "Light Dir XY", "light_dir", PConv::PointRel), P(51, "Brightness", "brightness"),
    P(52, "Light Color", "light_color", PConv::Color), P(53, "Bumps Scale", "bumps_scale"),
    P(54, "Bumps Threshold", "bumps_threshold"), P(55, "Bumps Smooth", "bumps_smooth"),
    P(56, "Subpixel Smooth", "subpixel_smooth", PConv::Bool), P(57, "Hilight Brightness", "hilight_brightness"),
    P(58, "Hilight Size", "hilight_size"), P(59, "Distort Amount", "distort_amount"),
    P(60, "Filter", "filter", PConv::Bool), E(100, "Wrap X", "wrap_x", kMinus1), E(101, "Wrap Y", "wrap_y", kMinus1),
    P(61, "Blur Matte", "blur_matte"), P(62, "Invert Matte", "invert_matte", PConv::Bool),
    E(63, "Matte Use", "matte_use", kMinus1), E(64, "Opacity", "opacity", kMinus1), U(502, "Crop Left", 0),
    U(503, "Crop Right", 0), U(504, "Crop Top", 0), U(505, "Crop Bottom", 0), I(0, "*"),
};
constexpr PRule kAEmbossGlass[] = {
    U(1, "Bumps", 0), U(2, "Matte from Layer", 0), U(235, "Matte from Path", 0),
    P(50, "Light Dir XY", "light_dir", PConv::PointRel), P(51, "Brightness", "brightness"),
    P(52, "Light Color", "light_color", PConv::Color), P(53, "Bumps Scale", "bumps_scale"),
    P(54, "Bumps Threshold", "bumps_threshold"), P(55, "Bumps Smooth", "bumps_smooth"),
    P(56, "Subpixel Smooth", "subpixel_smooth", PConv::Bool), P(57, "Hilight Brightness", "hilight_brightness"),
    P(58, "Hilight Size", "hilight_size"), P(59, "Distort Amount", "distort_amount"),
    P(60, "Filter", "filter", PConv::Bool), E(100, "Wrap X", "wrap_x", kMinus1), E(101, "Wrap Y", "wrap_y", kMinus1),
    P(61, "Warp Red", "warp_red"), P(62, "Warp Blue", "warp_blue"), P(63, "Steps", "steps"),
    P(64, "Blur Matte", "blur_matte"), P(65, "Invert Matte", "invert_matte", PConv::Bool),
    E(66, "Matte Use", "matte_use", kMinus1), E(67, "Opacity", "opacity", kMinus1), U(502, "Crop Left", 0),
    U(503, "Crop Right", 0), U(504, "Crop Top", 0), U(505, "Crop Bottom", 0), I(0, "*"),
};
constexpr PRule kAPosterize[] = {
    U(1, "Mask from Layer", 0), U(235, "Mask from Path", 0), P(50, "Amount", "amount"),
    P(51, "Preserve Chroma", "preserve_chroma", PConv::Bool), P(52, "Smooth Edges", "smooth_edges"),
    P(53, "Smooth Source", "smooth_source"), P(54, "Color Phase", "color_phase"), P(55, "Phase Red", "phase_red"),
    P(56, "Phase Green", "phase_green"), P(57, "Phase Blue", "phase_blue"), P(58, "Scale Lights", "scale_lights"),
    P(59, "Offset Darks", "offset_darks"), P(60, "Saturation", "saturation"), E(61, "Opacity", "opacity", kMinus1),
    I(0, "*"),
};
constexpr PRule kADiffuse[] = {
    U(1, "Matte from Layer", 0), U(235, "Matte from Path", 0), P(50, "Diffuse Amount", "diffuse_amount"),
    P(51, "Rel Amount X", "rel_amount_x"), P(52, "Rel Amount Y", "rel_amount_y"), E(53, "Wrap X", "wrap_x", kMinus1),
    E(54, "Wrap Y", "wrap_y", kMinus1), P(55, "Blur Matte", "blur_matte"),
    P(56, "Invert Matte", "invert_matte", PConv::Bool), E(57, "Matte Use", "matte_use", kMinus1),
    U(502, "Crop Left", 0), U(503, "Crop Right", 0), U(504, "Crop Top", 0), U(505, "Crop Bottom", 0), I(0, "*"),
};
constexpr PRule kAZFogLinear[] = {
    U(1, "ZBuffer", 0), P(50, "Fog Near", "fog_near"), P(51, "Fog Far", "fog_far"),
    P(52, "Fog Color", "fog_color", PConv::Color), E(53, "Z Buffer Type", "z_buffer_type", kMinus1),
    E(54, "Z Buffer Use", "z_buffer_use", kMinus1), E(55, "Opacity", "opacity", kMinus1), I(0, "*"),
};
constexpr PRule kAZFogExponential[] = {
    U(1, "ZBuffer", 0), P(50, "Fog Density", "fog_density"), P(51, "Fog Color", "fog_color", PConv::Color),
    E(52, "Z Buffer Type", "z_buffer_type", kMinus1), E(53, "Z Buffer Use", "z_buffer_use", kMinus1), I(0, "*"),
};
// Lote Estilizar 4 (meio-tom, linhas e grão): índices medidos de cada parâmetro.
constexpr PRule kAHalfTone[] = {
    U(1, "Mask from Layer", 0), U(235, "Mask from Path", 0), E(50, "Dots", "dots", kMinus1),
    P(51, "Dots Frequency", "dots_frequency"), P(52, "Dots Angle", "dots_angle"),
    P(53, "Dots Rel Width", "dots_rel_width"), P(54, "Dots Sharpness", "dots_sharpness"),
    P(55, "Dots Lighten", "dots_lighten"), P(56, "Smooth Source", "smooth_source"),
    P(57, "Color1", "color1", PConv::Color), P(58, "Color0", "color0", PConv::Color),
    P(59, "Dots Shift X", "dots_shift_x"), P(60, "Dots Shift Y", "dots_shift_y"),
    E(61, "Opacity", "opacity", kMinus1), I(0, "*"),
};
constexpr PRule kAHalfToneColor[] = {
    U(1, "Mask from Layer", 0), U(235, "Mask from Path", 0), E(50, "Dots Color", "dots_color", kMinus1),
    P(51, "Dots Frequency", "dots_frequency"), P(52, "Dots Angle", "dots_angle"),
    P(53, "Dots Rel Width", "dots_rel_width"), P(54, "Dots Sharpness", "dots_sharpness"),
    P(55, "Dots Lighten", "dots_lighten"), P(56, "Smooth Source", "smooth_source"), P(57, "Saturation", "saturation"),
    P(58, "Dots Shift X", "dots_shift_x"), P(59, "Dots Shift Y", "dots_shift_y"), P(60, "Shift Red X", "shift_red_x"),
    P(61, "Shift Red Y", "shift_red_y"), P(62, "Shift Green X", "shift_green_x"),
    P(63, "Shift Green Y", "shift_green_y"), P(64, "Shift Blue X", "shift_blue_x"),
    P(65, "Shift Blue Y", "shift_blue_y"), E(66, "Opacity", "opacity", kMinus1), I(0, "*"),
};
constexpr PRule kAHalfToneRings[] = {
    U(1, "Mask from Layer", 0), U(235, "Mask from Path", 0), E(50, "Center", "center", kMinus1),
    P(51, "Rings Frequency", "rings_frequency"), P(52, "Rings Angle", "rings_angle"),
    P(53, "Rings Rel Width", "rings_rel_width"), P(54, "Rings Sharpness", "rings_sharpness"),
    P(55, "Rings Lighten", "rings_lighten"), P(56, "Ring Number", "ring_number"), P(57, "Ring Phase", "ring_phase"),
    P(58, "Smooth Source", "smooth_source"), P(59, "Color1", "color1", PConv::Color),
    P(60, "Color0", "color0", PConv::Color), P(61, "Rings Shift X", "rings_shift_x"),
    P(62, "Rings Shift Y", "rings_shift_y"), E(63, "Opacity", "opacity", kMinus1), I(0, "*"),
};
constexpr PRule kAScanLines[] = {
    U(1, "Mask from Layer", 0), U(235, "Mask from Path", 0), P(50, "Lines Frequency", "lines_frequency"),
    P(51, "Lines Sharpness", "lines_sharpness"), P(52, "Lines Angle", "lines_angle"),
    P(53, "Lines Shift", "lines_shift"), P(54, "Shift Red", "shift_red"), P(55, "Shift Green", "shift_green"),
    P(56, "Shift Blue", "shift_blue"), P(57, "Add Noise", "add_noise"), P(58, "Noise Freq Rel", "noise_freq_rel"),
    P(59, "Brightness", "brightness"), P(60, "Scale Color", "scale_color", PConv::Color), P(61, "Offset", "offset"),
    P(62, "Gamma", "gamma"), P(63, "Saturation", "saturation"), P(64, "Smooth Source", "smooth_source"),
    E(65, "Opacity", "opacity", kMinus1), I(0, "*"),
};
constexpr PRule kAScanLinesMono[] = {
    U(1, "Mask from Layer", 0), U(235, "Mask from Path", 0), P(50, "Lines Frequency", "lines_frequency"),
    P(51, "Lines Sharpness", "lines_sharpness"), P(52, "Lines Angle", "lines_angle"),
    P(53, "Lines Shift", "lines_shift"), P(54, "Add Noise", "add_noise"), P(55, "Noise Freq Rel", "noise_freq_rel"),
    P(56, "Brightness", "brightness"), P(57, "Color1", "color1", PConv::Color),
    P(58, "Color0", "color0", PConv::Color), P(59, "Offset", "offset"), P(60, "Gamma", "gamma"),
    P(61, "Smooth Source", "smooth_source"), E(62, "Opacity", "opacity", kMinus1), I(0, "*"),
};
constexpr PRule kAGrain[] = {
    U(1, "Mask from Layer", 0), U(235, "Mask from Path", 0), P(50, "Color Scale", "color_scale", PConv::Color),
    P(51, "Color Amplitude", "color_amplitude"), P(52, "Color Frequency", "color_frequency"),
    P(53, "Red Freq", "red_freq"), P(54, "Green Freq", "green_freq"), P(55, "Blue Freq", "blue_freq"),
    P(56, "Color Octaves", "color_octaves"), P(57, "Bw Amplitude", "bw_amplitude"),
    P(58, "Bw Frequency", "bw_frequency"), P(59, "Bw Octaves", "bw_octaves"), P(60, "Seed", "seed"),
    P(61, "Jitter Frames", "jitter_frames", PConv::Bool), I(0, "*"),
};
constexpr PRule kAGrainStatic[] = {
    U(1, "Mask from Layer", 0), U(235, "Mask from Path", 0), P(50, "Color Scale", "color_scale", PConv::Color),
    P(51, "Color Amplitude", "color_amplitude"), P(52, "Bw Amplitude", "bw_amplitude"), I(0, "*"),
};
// Lote Composição (Layer, MathOps, MatteOps, ZComp, EdgeFlash): índices medidos de cada parâmetro.
constexpr PRule kALayer[] = {
    U(1, "Background", 0), U(2, "Matte from Layer", 0), U(235, "Matte from Path", 0), E(3, "Mode", "mode", kMinus1),
    P(50, "Swap Inputs", "swap_inputs", PConv::Bool), P(51, "Fg Opacity", "fg_opacity"),
    P(52, "Fg Lights", "fg_lights"), P(53, "Fg Darks", "fg_darks"), P(54, "Fg Saturation", "fg_saturation"),
    P(100, "Fg Hue Shift", "fg_hue_shift"), P(101, "Fg Blur", "fg_blur"), U(254, "Background", 0),
    P(55, "Bg Lights", "bg_lights"), P(56, "Bg Darks", "bg_darks"), P(57, "Bg Saturation", "bg_saturation"),
    P(102, "Bg Hue Shift", "bg_hue_shift"), P(103, "Bg Blur", "bg_blur"), P(58, "Result Lights", "result_lights"),
    P(59, "Result Darks", "result_darks"), P(60, "Result Saturation", "result_saturation"),
    P(104, "Result Hue Shift", "result_hue_shift"), E(61, "Matte Use", "matte_use", kMinus1),
    P(105, "Blur Subpixel", "blur_subpixel", PConv::Bool), P(106, "Soft Borders", "soft_borders"),
    P(62, "Comp Premult", "comp_premult", PConv::Bool), E(63, "Opacity", "opacity", kMinus1), I(0, "*"),
};
constexpr PRule kAMathOps[] = {
    U(1, "SourceB", 0), U(3, "Mask from Layer", 0), U(235, "Mask from Path", 0),
    E(2, "Operation", "operation", kMinus1), P(50, "Swap Inputs", "swap_inputs", PConv::Bool),
    P(51, "A Lights", "a_lights"), P(52, "A Darks", "a_darks"), P(53, "A Saturation", "a_saturation"),
    P(54, "B Lights", "b_lights"), P(55, "B Darks", "b_darks"), P(56, "B Saturation", "b_saturation"),
    P(57, "Dest Lights", "dest_lights"), P(58, "Dest Darks", "dest_darks"),
    P(59, "Dest Saturation", "dest_saturation"), E(60, "Opacity", "opacity", kMinus1),
    E(540, "Mask Use", "mask_use", kMinus1), P(541, "Blur Mask", "blur_mask"),
    P(542, "Invert Mask", "invert_mask", PConv::Bool), I(0, "*"),
};
constexpr PRule kAMatteOps[] = {
    P(50, "Shrink- Grow+", "shrink_grow"), P(51, "Edge Softness", "edge_softness"), P(52, "Post Blur", "post_blur"),
    E(53, "Filter", "filter", kMinus1), E(54, "Matte Use", "matte_use", kMinus1),
    P(55, "Invert Matte", "invert_matte", PConv::Bool), P(100, "Soft Borders", "soft_borders"),
    E(56, "Output", "output", kMinus1), P(57, "Noise Amplitude", "noise_amplitude"),
    P(58, "Noise Width", "noise_width"), P(59, "Frequency", "frequency"), P(60, "Frequency Rel X", "frequency_rel_x"),
    P(61, "Octaves", "octaves"), P(62, "Seed", "seed"), P(63, "Noise Shift X", "noise_shift_x"),
    P(64, "Noise Shift Y", "noise_shift_y"), P(65, "Jitter Frames", "jitter_frames", PConv::Bool), I(0, "*"),
};
constexpr PRule kAMatteOpsComp[] = {
    U(1, "Background", 0), U(2, "Matte from Layer", 0), U(235, "Matte from Path", 0),
    P(50, "Shrink- Grow+", "shrink_grow"), P(51, "Edge Softness", "edge_softness"), P(52, "Post Blur", "post_blur"),
    E(53, "Filter", "filter", kMinus1), E(54, "Matte Use", "matte_use", kMinus1),
    P(55, "Invert Matte", "invert_matte", PConv::Bool), P(100, "Soft Borders", "soft_borders"),
    P(56, "Noise Amplitude", "noise_amplitude"), P(57, "Noise Width", "noise_width"), P(58, "Frequency", "frequency"),
    P(59, "Frequency Rel X", "frequency_rel_x"), P(60, "Octaves", "octaves"), P(61, "Seed", "seed"),
    P(62, "Noise Shift X", "noise_shift_x"), P(63, "Noise Shift Y", "noise_shift_y"),
    P(64, "Jitter Frames", "jitter_frames", PConv::Bool), I(0, "*"),
};
constexpr PRule kAZComp[] = {
    U(1, "SourceB", 0), U(2, "DepthA", 0), U(3, "DepthB", 0), P(50, "Anti Alias", "anti_alias"),
    P(51, "Invert Z", "invert_z", PConv::Bool), E(52, "Opacity", "opacity", kMinus1), I(0, "*"),
};
constexpr PRule kAEdgeFlash[] = {
    U(1, "Background", 0), U(2, "Matte from Layer", 0), U(235, "Matte from Path", 0),
    P(50, "Fg Flash Amp", "fg_flash_amp"), P(51, "Bg Flash Amp", "bg_flash_amp"), P(52, "Flash Width", "flash_width"),
    P(100, "Fg Lights", "fg_lights"), P(101, "Fg Darks", "fg_darks"), P(102, "Fg Saturation", "fg_saturation"),
    P(103, "Bg Lights", "bg_lights"), P(104, "Bg Darks", "bg_darks"), P(105, "Bg Saturation", "bg_saturation"),
    E(53, "Output", "output", kMinus1), P(54, "Subpixel Widths", "subpixel_widths", PConv::Bool),
    P(55, "Comp Premult", "comp_premult", PConv::Bool), E(56, "Matte Use", "matte_use", kMinus1),
    P(57, "Invert Matte", "invert_matte", PConv::Bool), I(0, "*"),
};
// Lote Tempo 1 (FreezeFrame, GetFrame, Reverse*, CutToDissolve, TimeAverage, Trails, Flicker): índices medidos de cada parâmetro.
constexpr PRule kAFreezeFrame[] = {
    U(1, "Mask from Layer", 0), U(235, "Mask from Path", 0), P(50, "Freeze Frames", "freeze_frames"),
    P(51, "Frame Start", "frame_start"), I(0, "*"),
};
constexpr PRule kAGetFrame[] = {
    U(1, "Mask from Layer", 0), U(235, "Mask from Path", 0), P(50, "Get Frame", "get_frame"),
    P(51, "Interp Frames", "interp_frames", PConv::Bool), I(0, "*"),
};
constexpr PRule kAJitterFrames[] = {
    U(1, "Mask from Layer", 0), U(235, "Mask from Path", 0), P(50, "Edit Frame Length", "edit_frame_length"),
    P(51, "Jitter Frame Dist", "jitter_frame_dist"), P(52, "Seed", "seed"), I(0, "*"),
};
constexpr PRule kAReverseEdits[] = {
    U(1, "Mask from Layer", 0), U(235, "Mask from Path", 0), P(50, "Edit Frame Length", "edit_frame_length"),
    P(51, "Edits Start", "edits_start"), P(52, "Reverse All", "reverse_all", PConv::Bool), I(0, "*"),
};
constexpr PRule kAReverseClip[] = {
    U(1, "Mask from Layer", 0), U(235, "Mask from Path", 0), I(0, "*"),
};
constexpr PRule kARepairFrames[] = {
    P(50, "First Bad Frame", "first_bad_frame"), P(51, "Bad Frame Count", "bad_frame_count"),
    E(52, "Show", "show", kMinus1), I(0, "*"),
};
constexpr PRule kACutToDissolve[] = {
    P(50, "Cut Point", "cut_point"), P(52, "Dissolve Length", "dissolve_length"), P(53, "Slow In Out", "slow_in_out"),
    P(54, "Gamma", "gamma"), E(55, "Show", "show", kMinus1), I(0, "*"),
};
constexpr PRule kATimeAverage[] = {
    U(1, "Mask from Layer", 0), U(235, "Mask from Path", 0), P(50, "Ave Over Frames", "ave_over_frames"),
    P(51, "Brightness", "brightness"), I(0, "*"),
};
constexpr PRule kATimeWarpRGB[] = {
    U(1, "Mask from Layer", 0), U(235, "Mask from Path", 0), P(50, "Red Shift Frames", "red_shift_frames"),
    P(51, "Green Shift Frames", "green_shift_frames"), P(52, "Blue Shift Frames", "blue_shift_frames"),
    E(55, "Output Opacity", "output_opacity", kMinus1), I(0, "*"),
};
constexpr PRule kATrails[] = {
    U(1, "Mask from Layer", 0), U(235, "Mask from Path", 0), P(100, "Max Steps", "max_steps"),
    P(50, "Prev Brightness", "prev_brightness"), P(51, "Prev Color", "prev_color", PConv::Color),
    E(53, "Combine New", "combine_new", kMinus1), P(54, "New Color", "new_color", PConv::Color),
    P(55, "New Opacity", "new_opacity"), I(0, "*"),
};
constexpr PRule kAFlicker[] = {
    P(50, "Amplitude", "amplitude"), P(51, "Rand Luma Amp", "rand_luma_amp"),
    P(52, "Rand Color Amp", "rand_color_amp"), P(53, "Rand Freq", "rand_freq"), P(54, "Wave Amp", "wave_amp"),
    P(55, "Wave Freq", "wave_freq"), P(56, "Wave R Phase", "wave_r_phase"), P(57, "Wave G Phase", "wave_g_phase"),
    P(58, "Wave B Phase", "wave_b_phase"), P(59, "Red Amp", "red_amp"), P(60, "Green Amp", "green_amp"),
    P(61, "Blue Amp", "blue_amp"), P(62, "Brightness", "brightness"), P(63, "Seed", "seed"), I(0, "*"),
};
// Lote Tempo 2 (FlickerRemove e FlickerMatch, com cor e fosco): índices medidos de cada parâmetro.
constexpr PRule kAFlickerRemove[] = {
    P(50, "Rect Corner1", "rect_corner1", PConv::PointRel), P(51, "Rect Corner2", "rect_corner2", PConv::PointRel),
    P(52, "Hold Level", "hold_level"), E(54, "Opacity", "opacity", kMinus1), I(0, "*"),
};
constexpr PRule kAFlickerRemoveColor[] = {
    P(50, "Rect Corner1", "rect_corner1", PConv::PointRel), P(51, "Rect Corner2", "rect_corner2", PConv::PointRel),
    P(52, "Hold Color", "hold_color", PConv::Color), E(54, "Opacity", "opacity", kMinus1), I(0, "*"),
};
constexpr PRule kAFlickerRemoveMatte[] = {
    U(1, "Matte from Layer", 0), U(235, "Matte from Path", 0), P(50, "Hold Level", "hold_level"),
    E(52, "Matte Use", "matte_use", kMinus1), P(53, "Invert Matte", "invert_matte", PConv::Bool),
    E(54, "Opacity", "opacity", kMinus1), I(0, "*"),
};
constexpr PRule kAFlickerRmMatteColor[] = {
    U(1, "Matte from Layer", 0), U(235, "Matte from Path", 0), P(50, "Hold Color", "hold_color", PConv::Color),
    E(52, "Matte Use", "matte_use", kMinus1), P(53, "Invert Matte", "invert_matte", PConv::Bool),
    E(54, "Opacity", "opacity", kMinus1), I(0, "*"),
};
constexpr PRule kAFlickerMatch[] = {
    U(1, "Match", 0), P(50, "Rect Corner1", "rect_corner1", PConv::PointRel),
    P(51, "Rect Corner2", "rect_corner2", PConv::PointRel), P(52, "Match Level", "match_level"),
    E(54, "Opacity", "opacity", kMinus1), I(0, "*"),
};
constexpr PRule kAFlickerMatchColor[] = {
    U(1, "Match", 0), P(50, "Rect Corner1", "rect_corner1", PConv::PointRel),
    P(51, "Rect Corner2", "rect_corner2", PConv::PointRel), P(52, "Match Color", "match_color", PConv::Color),
    E(54, "Opacity", "opacity", kMinus1), I(0, "*"),
};
constexpr PRule kAFlickerMatchMatte[] = {
    U(1, "Match", 0), U(2, "Matte from Layer", 0), U(235, "Matte from Path", 0), P(50, "Match Level", "match_level"),
    E(52, "Matte Use", "matte_use", kMinus1), P(53, "Invert Matte", "invert_matte", PConv::Bool),
    E(54, "Opacity", "opacity", kMinus1), I(0, "*"),
};
constexpr PRule kAFlickerMchMatteColor[] = {
    U(1, "Match", 0), U(2, "Matte from Layer", 0), U(235, "Matte from Path", 0),
    P(50, "Match Color", "match_color", PConv::Color), E(52, "Matte Use", "matte_use", kMinus1),
    P(53, "Invert Matte", "invert_matte", PConv::Bool), E(54, "Opacity", "opacity", kMinus1), I(0, "*"),
};
// Lote Tempo 3 (MotionDetect): índices medidos de cada parâmetro.
constexpr PRule kAMotionDetect[] = {
    U(1, "Mask from Layer", 0), U(235, "Mask from Path", 0), P(50, "Delay Frames", "delay_frames"),
    P(51, "Brightness", "brightness"), P(100, "Offset Darks", "offset_darks"), P(52, "Saturation", "saturation"),
    E(53, "Motion", "motion", kMinus1), E(101, "Combine", "combine", kMinus1),
    E(54, "Input Opacity", "input_opacity", kMinus1), E(55, "Output Opacity", "output_opacity", kMinus1), I(0, "*"),
};
// Lote Iluminação 1 (Glow): índices medidos de cada parâmetro.
constexpr PRule kAGlow[] = {
    U(1, "Background", 0), U(2, "Matte from Layer", 0), U(235, "Matte from Path", 0),
    P(50, "Brightness", "brightness"), P(51, "Color", "color", PConv::Color), P(52, "Threshold", "threshold"),
    P(53, "Threshold Add Color", "threshold_add_color", PConv::Color), P(54, "Glow Width", "glow_width"),
    P(55, "Width X", "width_x"), P(56, "Width Y", "width_y"), P(57, "Width Red", "width_red"),
    P(58, "Width Green", "width_green"), P(59, "Width Blue", "width_blue"),
    P(60, "Subpixel", "subpixel", PConv::Bool), E(100, "Show", "show", kMinus1),
    E(101, "Combine", "combine", kMinus1), E(102, "Edge Mode", "edge_mode", kMinus1),
    P(61, "Affect Alpha", "affect_alpha"), P(62, "Glow From Alpha", "glow_from_alpha"),
    P(63, "Glow Under Source", "glow_under_source"), P(64, "Light Background", "light_background"),
    P(65, "Source Opacity", "source_opacity"), P(66, "Bg Brightness", "bg_brightness"),
    E(69, "Opacity", "opacity", kMinus1), I(0, "*"),
};
// Lote Iluminação 1 (GlowNoise, GlowDarks): índices medidos de cada parâmetro.
constexpr PRule kAGlowNoise[] = {
    U(1, "Background", 0), U(2, "Matte from Layer", 0), U(235, "Matte from Path", 0),
    P(50, "Brightness", "brightness"), P(51, "Color", "color", PConv::Color), P(52, "Threshold", "threshold"),
    P(53, "Threshold Add Color", "threshold_add_color", PConv::Color), P(54, "Glow Width", "glow_width"),
    P(55, "Width X", "width_x"), P(56, "Width Y", "width_y"), P(57, "Width Red", "width_red"),
    P(58, "Width Green", "width_green"), P(59, "Width Blue", "width_blue"),
    P(60, "Subpixel", "subpixel", PConv::Bool), P(61, "Noise Amplitude", "noise_amplitude"),
    P(62, "Noise Frequency", "noise_frequency"), P(63, "Noise Freq Rel Y", "noise_freq_rel_y"),
    P(64, "Noise Octaves", "noise_octaves"), P(65, "Noise Seed", "noise_seed"),
    P(66, "Noise Shift X", "noise_shift_x"), P(67, "Noise Shift Y", "noise_shift_y"),
    P(68, "Spread Speed X", "spread_speed_x"), P(69, "Spread Speed Y", "spread_speed_y"),
    P(70, "Jitter Frames", "jitter_frames", PConv::Bool), E(100, "Show", "show", kMinus1),
    E(101, "Combine", "combine", kMinus1), E(102, "Edge Mode", "edge_mode", kMinus1),
    P(71, "Affect Alpha", "affect_alpha"), P(72, "Glow From Alpha", "glow_from_alpha"),
    P(73, "Glow Under Source", "glow_under_source"), P(74, "Light Background", "light_background"),
    P(75, "Source Opacity", "source_opacity"), P(76, "Bg Brightness", "bg_brightness"),
    E(79, "Opacity", "opacity", kMinus1), I(0, "*"),
};
constexpr PRule kAGlowDarks[] = {
    U(1, "Background", 0), U(2, "Matte from Layer", 0), U(235, "Matte from Path", 0), P(50, "Darkness", "darkness"),
    P(51, "Threshold", "threshold"), P(52, "Glow Saturation", "glow_saturation"), P(53, "Glow Width", "glow_width"),
    P(54, "Width X", "width_x"), P(55, "Width Y", "width_y"), P(56, "Subpixel", "subpixel", PConv::Bool),
    P(57, "Glow From Alpha", "glow_from_alpha"), P(58, "Glow Under Source", "glow_under_source"),
    P(59, "Source Opacity", "source_opacity"), P(60, "Bg Brightness", "bg_brightness"),
    E(100, "Show", "show", kMinus1), E(62, "Opacity", "opacity", kMinus1), I(0, "*"),
};
// Lote Iluminação 2 (GlowRings): índices medidos de cada parâmetro.
constexpr PRule kAGlowRings[] = {
    U(1, "Background", 0), U(2, "Matte from Layer", 0), U(235, "Matte from Path", 0),
    P(50, "Brightness", "brightness"), P(51, "Color", "color", PConv::Color), P(52, "Threshold", "threshold"),
    P(53, "Threshold Add Color", "threshold_add_color", PConv::Color), P(54, "Glow Width", "glow_width"),
    P(55, "Width X", "width_x"), P(56, "Width Y", "width_y"), P(57, "Width Red", "width_red"),
    P(58, "Width Green", "width_green"), P(59, "Width Blue", "width_blue"),
    P(60, "Subpixel", "subpixel", PConv::Bool), P(61, "Thickness Red", "thickness_red"),
    P(62, "Thickness Green", "thickness_green"), P(63, "Thickness Blue", "thickness_blue"),
    E(100, "Show", "show", kMinus1), E(101, "Combine", "combine", kMinus1), P(64, "Affect Alpha", "affect_alpha"),
    P(65, "Glow From Alpha", "glow_from_alpha"), P(66, "Glow Under Source", "glow_under_source"),
    P(67, "Light Background", "light_background"), P(68, "Source Opacity", "source_opacity"),
    P(69, "Bg Brightness", "bg_brightness"), E(72, "Opacity", "opacity", kMinus1), I(0, "*"),
};
// Lote Transições 4 (DissolveGlow): índices medidos de cada parâmetro.
constexpr PRule kADissolveGlow[] = {
    U(1, "Background", 0), E(50, "Transition Dir", "transition_dir", kMinus1),
    P(51, "Auto Trans", "auto_transition", PConv::Bool, 1, -1), P(52, "Dissolve Percent", "dissolve_percent"),
    P(53, "Dissolve Speed", "dissolve_speed"), P(54, "Glow Brightness", "glow_brightness"),
    P(55, "Glow Threshold", "glow_threshold"), P(56, "Glow Color", "glow_color", PConv::Color),
    P(57, "Glow Width", "glow_width"), P(58, "Width X", "width_x"), P(59, "Width Y", "width_y"),
    P(60, "Width Red", "width_red"), P(61, "Width Green", "width_green"), P(62, "Width Blue", "width_blue"),
    P(63, "Rel From Brightness", "rel_from_brightness"), P(64, "Rel From Width", "rel_from_width"),
    P(65, "From Offset Threshold", "from_offset_threshold"), P(66, "Rel From Color", "rel_from_color", PConv::Color),
    P(67, "Rel To Brightness", "rel_to_brightness"), P(68, "Rel To Width", "rel_to_width"),
    P(69, "To Offset Threshold", "to_offset_threshold"), P(70, "Rel To Color", "rel_to_color", PConv::Color),
    E(71, "Opacity", "opacity", kMinus1), I(0, "*"),
};
// Lote Faixas (StripSlide, StripSlideTransition): índices medidos de cada parâmetro.
constexpr PRule kAStripSlide[] = {
    U(1, "Background", 0), P(50, "Amount", "amount"), P(51, "Motion Blur", "motion_blur"),
    P(52, "Strip Size", "strip_size"), P(53, "Randomize Size", "randomize_size"), P(54, "Strip Angle", "strip_angle"),
    P(55, "Strip Shift", "strip_shift"), P(56, "Speed", "speed"), P(57, "Slow Start", "slow_start"),
    E(58, "Order", "order", kMinus1), P(59, "Seed", "seed"), E(61, "Opacity", "opacity", kMinus1), I(0, "*"),
};
constexpr PRule kAStripSlideTransition[] = {
    U(1, "To", 0), E(50, "Transition Dir", "transition_dir", kMinus1),
    P(51, "Auto Trans", "auto_transition", PConv::Bool, 1, -1), P(52, "Amount", "amount"),
    E(53, "Style", "style", kMinus1), P(54, "Motion Blur", "motion_blur"), P(55, "Strip Size", "strip_size"),
    P(56, "Randomize Size", "randomize_size"), P(57, "Strip Angle", "strip_angle"),
    P(58, "Strip Shift", "strip_shift"), P(59, "Speed", "speed"), P(60, "Slow Start", "slow_start"),
    E(61, "Order", "order", kMinus1), P(62, "Seed", "seed"), E(64, "Opacity", "opacity", kMinus1), I(0, "*"),
};
// Lote Faixas 2 (FlutterCut): índices medidos de cada parâmetro.
constexpr PRule kAFlutterCut[] = {
    U(1, "Background", 0), P(50, "From Start Frames", "from_start_frames"),
    P(100, "From End Frames", "from_end_frames"), P(101, "From Acceleration", "from_acceleration"),
    P(51, "To Start Frames", "to_start_frames"), P(102, "To End Frames", "to_end_frames"),
    P(103, "To Acceleration", "to_acceleration"), P(54, "Color1", "color1", PConv::Color),
    P(52, "Color1 Frames", "color1_frames"), E(53, "Color1 Position", "color1_position", kMinus1),
    P(104, "Color2", "color2", PConv::Color), P(105, "Color2 Frames", "color2_frames"),
    E(106, "Color2 Position", "color2_position", kMinus1), E(107, "Invert", "invert", kMinus1),
    P(55, "Invert Length", "invert_length"), P(56, "Normal Before", "normal_before"),
    P(57, "Normal After", "normal_after"), I(0, "*"),
};
// Lote Transições 5 (cortinas de ruído): índices medidos de cada parâmetro.
constexpr PRule kAWipeBlobs[] = {
    U(1, "Background", 0), E(50, "Transition Dir", "transition_dir", kMinus1),
    P(51, "Auto Trans", "auto_transition", PConv::Bool, 1, -1), P(52, "Wipe Percent", "wipe_percent"),
    P(53, "Edge Softness", "edge_softness"), P(54, "Frequency", "frequency"), P(55, "Rel Width", "rel_width"),
    P(56, "Octaves", "octaves"), P(57, "Seed", "seed"), P(58, "Shift XY", "shift", PConv::PointRel),
    P(59, "Grad Add", "grad_add"), P(60, "Grad Angle", "grad_angle"), P(61, "Border Width", "border_width"),
    P(62, "Border Color", "border_color", PConv::Color), P(63, "Border Opacity", "border_opacity"),
    P(64, "Border Softness", "border_softness"), P(65, "Border Shift", "border_shift"),
    P(252, "Border Glow", "border_glow"), P(151, "Glow Width", "glow_width"), P(152, "Width Red", "width_red"),
    P(153, "Width Green", "width_green"), P(154, "Width Blue", "width_blue"),
    P(155, "Glow Color", "glow_color", PConv::Color), P(156, "Noise Amp", "noise_amp"),
    P(157, "Noise Freq", "noise_freq"), P(158, "Noise Speed", "noise_speed"), E(66, "Opacity", "opacity", kMinus1),
    I(0, "*"),
};
constexpr PRule kAWipeClouds[] = {
    U(1, "Background", 0), E(50, "Transition Dir", "transition_dir", kMinus1),
    P(51, "Auto Trans", "auto_transition", PConv::Bool, 1, -1), P(52, "Wipe Percent", "wipe_percent"),
    P(53, "Frequency", "frequency"), P(54, "Frequency Rel X", "frequency_rel_x"), P(55, "Octaves", "octaves"),
    P(56, "Seed", "seed"), P(57, "Shift Start X", "shift_start_x"), P(58, "Shift Start Y", "shift_start_y"),
    P(59, "Shift Speed X", "shift_speed_x"), P(60, "Shift Speed Y", "shift_speed_y"), P(61, "Grad Add", "grad_add"),
    P(62, "Grad Angle", "grad_angle"), E(63, "Opacity", "opacity", kMinus1), I(0, "*"),
};
constexpr PRule kAWipeCells[] = {
    U(1, "Background", 0), E(50, "Transition Dir", "transition_dir", kMinus1),
    P(51, "Auto Trans", "auto_transition", PConv::Bool, 1, -1), P(52, "Wipe Percent", "wipe_percent"),
    P(53, "Cells", "cells"), P(54, "Edge Softness", "edge_softness"), P(55, "Frequency", "frequency"),
    P(56, "Rel Width", "rel_width"), P(57, "Seed", "seed"), P(58, "Shift XY", "shift", PConv::PointRel),
    P(59, "Grad Add", "grad_add"), P(60, "Grad Angle", "grad_angle"), P(61, "Border Width", "border_width"),
    P(62, "Border Color", "border_color", PConv::Color), P(63, "Border Opacity", "border_opacity"),
    P(64, "Border Softness", "border_softness"), P(65, "Border Shift", "border_shift"),
    P(252, "Border Glow", "border_glow"), P(151, "Glow Width", "glow_width"), P(152, "Width Red", "width_red"),
    P(153, "Width Green", "width_green"), P(154, "Width Blue", "width_blue"),
    P(155, "Glow Color", "glow_color", PConv::Color), P(156, "Noise Amp", "noise_amp"),
    P(157, "Noise Freq", "noise_freq"), P(158, "Noise Speed", "noise_speed"), E(66, "Opacity", "opacity", kMinus1),
    I(0, "*"),
};
constexpr PRule kAWipeWeave[] = {
    U(1, "Background", 0), E(50, "Transition Dir", "transition_dir", kMinus1),
    P(51, "Auto Trans", "auto_transition", PConv::Bool, 1, -1), P(52, "Wipe Percent", "wipe_percent"),
    P(53, "Strands", "strands"), P(54, "Edge Softness", "edge_softness"), P(55, "Frequency", "frequency"),
    P(56, "Rel Length", "rel_length"), P(57, "Octaves", "octaves"), P(58, "Seed", "seed"),
    P(59, "Shift XY", "shift", PConv::PointRel), P(60, "H Speed X", "h_speed_x"), P(61, "V Speed Y", "v_speed_y"),
    P(62, "Grad Add", "grad_add"), P(63, "Grad Angle", "grad_angle"), P(64, "Border Width", "border_width"),
    P(65, "Border Color", "border_color", PConv::Color), P(66, "Border Opacity", "border_opacity"),
    P(67, "Border Softness", "border_softness"), P(68, "Border Shift", "border_shift"),
    P(252, "Border Glow", "border_glow"), P(151, "Glow Width", "glow_width"), P(152, "Width Red", "width_red"),
    P(153, "Width Green", "width_green"), P(154, "Width Blue", "width_blue"),
    P(155, "Glow Color", "glow_color", PConv::Color), P(156, "Noise Amp", "noise_amp"),
    P(157, "Noise Freq", "noise_freq"), P(158, "Noise Speed", "noise_speed"), E(69, "Opacity", "opacity", kMinus1),
    I(0, "*"),
};
constexpr PRule kAWipePointalize[] = {
    U(1, "Background", 0), E(50, "Transition Dir", "transition_dir", kMinus1),
    P(51, "Auto Trans", "auto_transition", PConv::Bool, 1, -1), P(52, "Wipe Percent", "wipe_percent"),
    P(53, "Edge Width", "edge_width"), P(54, "Angle", "angle"), P(55, "Frequency", "frequency"),
    P(56, "Chunky", "chunky"), P(57, "Stroke Length", "stroke_length"), P(58, "Stroke Align", "stroke_align"),
    P(59, "Seed", "seed"), I(0, "*"),
};
constexpr PRule kAWipeBubble[] = {
    U(1, "Background", 0), E(50, "Transition Dir", "transition_dir", kMinus1),
    P(51, "Auto Trans", "auto_transition", PConv::Bool, 1, -1), P(52, "Wipe Percent", "wipe_percent"),
    P(53, "Edge Width", "edge_width"), P(54, "Angle", "angle"), P(55, "Bubble Amount", "bubble_amount"),
    P(56, "Frequency", "frequency"), P(57, "Frequency Rel X", "frequency_rel_x"), P(58, "Octaves", "octaves"),
    P(59, "Seed", "seed"), E(100, "Wrap X", "wrap_x", kMinus1), E(101, "Wrap Y", "wrap_y", kMinus1), I(0, "*"),
};
// Lote Renderizar 3 (nuvens): índices medidos de cada parâmetro.
constexpr PRule kAClouds[] = {
    U(1, "Mask from Layer", 0), U(235, "Mask from Path", 0), P(50, "Frequency", "frequency"),
    P(51, "Frequency Rel X", "frequency_rel_x"), P(52, "Octaves", "octaves"), P(53, "Seed", "seed"),
    P(57, "Brightness1", "brightness1"), P(58, "Color1", "color1", PConv::Color),
    P(59, "Color0", "color0", PConv::Color), P(60, "Offset0", "offset0"), P(61, "Bg Brightness", "bg_brightness"),
    E(62, "Combine", "combine", kMinus1), E(63, "Input Opacity", "input_opacity", kMinus1),
    E(64, "Output Opacity", "output_opacity", kMinus1), I(0, "*"),
};
constexpr PRule kACloudsColorSmooth[] = {
    U(1, "Mask from Layer", 0), U(235, "Mask from Path", 0), P(50, "Frequency", "frequency"),
    P(51, "Frequency Rel X", "frequency_rel_x"), P(52, "Octaves", "octaves"), P(53, "Seed", "seed"),
    P(57, "Brightness", "brightness"), P(58, "Scale Colors", "scale_colors", PConv::Color),
    P(59, "Saturation", "saturation"), P(60, "Offset", "offset"), P(61, "Bg Brightness", "bg_brightness"),
    E(62, "Combine", "combine", kMinus1), E(63, "Input Opacity", "input_opacity", kMinus1),
    E(64, "Output Opacity", "output_opacity", kMinus1), I(0, "*"),
};
constexpr PRule kACloudsMultColor[] = {
    U(1, "Mask from Layer", 0), U(235, "Mask from Path", 0), P(50, "Frequency", "frequency"),
    P(51, "Frequency Rel X", "frequency_rel_x"), P(52, "Octaves", "octaves"), P(53, "Seed", "seed"),
    P(54, "Color Amount", "color_amount"), P(55, "Color Freq", "color_freq"),
    P(56, "Color Freq Relx", "color_freq_relx"), P(58, "Color Seed", "color_seed"), P(62, "Brightness", "brightness"),
    P(63, "Color", "color", PConv::Color), P(100, "Color Noise Color", "color_noise_color", PConv::Color),
    P(64, "Offset", "offset"), P(65, "Bg Brightness", "bg_brightness"), E(66, "Combine", "combine", kMinus1),
    E(67, "Input Opacity", "input_opacity", kMinus1), E(68, "Output Opacity", "output_opacity", kMinus1), I(0, "*"),
};
constexpr PRule kACloudsPsyko[] = {
    U(1, "Mask from Layer", 0), U(235, "Mask from Path", 0), P(50, "Frequency", "frequency"),
    P(51, "Frequency Rel X", "frequency_rel_x"), P(52, "Octaves", "octaves"), P(53, "Seed", "seed"),
    P(54, "Color Freq", "color_freq"), P(55, "Freq Red", "freq_red"), P(56, "Freq Green", "freq_green"),
    P(57, "Freq Blue", "freq_blue"), P(61, "Phase Start", "phase_start"), P(62, "Phase Speed", "phase_speed"),
    P(63, "Brightness", "brightness"), P(64, "Scale Color", "scale_colors", PConv::Color),
    P(65, "Saturation", "saturation"), P(66, "Offset", "offset"), P(67, "Bg Brightness", "bg_brightness"),
    E(68, "Combine", "combine", kMinus1), E(69, "Input Opacity", "input_opacity", kMinus1),
    E(70, "Output Opacity", "output_opacity", kMinus1), I(0, "*"),
};
constexpr PRule kACloudsVortex[] = {
    U(1, "Mask from Layer", 0), U(235, "Mask from Path", 0), P(50, "Frequency", "frequency"),
    P(51, "Frequency Rel X", "frequency_rel_x"), P(52, "Octaves", "octaves"), P(53, "Seed", "seed"),
    P(55, "Z Dist", "z_dist"), P(56, "Latitude", "latitude"), P(57, "Vortex Start", "vortex_start"),
    P(58, "Vortex Speed", "vortex_speed"), P(59, "Angle Offset", "angle_offset"),
    P(60, "Inner Radius", "inner_radius"), P(61, "Brightness1", "brightness1"),
    P(62, "Color1", "color1", PConv::Color), P(63, "Color0", "color0", PConv::Color), P(64, "Offset0", "offset0"),
    P(65, "Bg Brightness", "bg_brightness"), E(66, "Combine", "combine", kMinus1),
    E(67, "Input Opacity", "input_opacity", kMinus1), E(68, "Output Opacity", "output_opacity", kMinus1), I(0, "*"),
};
constexpr PRule kACloudsPerspective[] = {
    U(1, "Mask from Layer", 0), U(235, "Mask from Path", 0), P(50, "Frequency", "frequency"),
    P(51, "Frequency Rel X", "frequency_rel_x"), P(52, "Octaves", "octaves"), P(53, "Seed", "seed"),
    P(54, "Z Dist", "z_dist"), P(55, "Latitude", "latitude"), P(62, "Brightness1", "brightness1"),
    P(63, "Color1", "color1", PConv::Color), P(64, "Color0", "color0", PConv::Color), P(65, "Offset0", "offset0"),
    P(66, "Bg Brightness", "bg_brightness"), E(67, "Combine", "combine", kMinus1),
    E(68, "Input Opacity", "input_opacity", kMinus1), E(69, "Output Opacity", "output_opacity", kMinus1), I(0, "*"),
};
// Lote Renderizar 4 (texturas): índices medidos de cada parâmetro.
constexpr PRule kATextureCells[] = {
    U(1, "Mask from Layer", 0), U(235, "Mask from Path", 0), P(50, "Frequency", "frequency"),
    P(51, "Frequency Rel X", "frequency_rel_x"), P(52, "Seed", "seed"), P(53, "Rotate Centers", "rotate_centers"),
    P(54, "Rotate Speed", "rotate_speed"), P(55, "Shift XY", "shift", PConv::PointRel),
    P(56, "Brightness1", "brightness1"), P(57, "Color1", "color1", PConv::Color),
    P(58, "Color0", "color0", PConv::Color), P(59, "Offset0", "offset0"), P(60, "Invert", "invert", PConv::Bool),
    P(61, "Bg Brightness", "bg_brightness"), E(62, "Combine", "combine", kMinus1),
    E(63, "Input Opacity", "input_opacity", kMinus1), E(64, "Output Opacity", "output_opacity", kMinus1), I(0, "*"),
};
constexpr PRule kATextureSpots[] = {
    U(1, "Mask from Layer", 0), U(235, "Mask from Path", 0), P(50, "Frequency", "frequency"),
    P(51, "Radius", "radius"), P(52, "Seed", "seed"), P(53, "Rand Warp Amp", "rand_warp_amp"),
    P(54, "Rand Warp Freq", "rand_warp_freq"), P(55, "Shift XY", "shift", PConv::PointRel),
    P(56, "Warp Start X", "warp_start_x"), P(57, "Warp Start Y", "warp_start_y"),
    P(58, "Warp Speed X", "warp_speed_x"), P(59, "Warp Speed Y", "warp_speed_y"), P(60, "Brightness1", "brightness1"),
    P(61, "Color1", "color1", PConv::Color), P(62, "Color0", "color0", PConv::Color), P(63, "Offset0", "offset0"),
    P(64, "Invert", "invert", PConv::Bool), P(65, "Bg Brightness", "bg_brightness"),
    E(66, "Combine", "combine", kMinus1), E(67, "Input Opacity", "input_opacity", kMinus1),
    E(68, "Output Opacity", "output_opacity", kMinus1), I(0, "*"),
};
constexpr PRule kATextureRidges[] = {
    U(1, "Mask from Layer", 0), U(235, "Mask from Path", 0), P(50, "Frequency", "frequency"),
    P(51, "Rel Freq X", "rel_freq_x"), P(52, "Rel Freq Y", "rel_freq_y"), P(53, "Noise Octaves", "noise_octaves"),
    P(54, "Noise Details", "noise_details"), P(55, "Boil Speed", "boil_speed"),
    P(56, "Ridged Fractal Octaves", "ridged_octaves"), P(57, "Octave Freq Scale", "octave_freq_scale"),
    P(58, "Octave Gain", "octave_gain"), P(59, "Shift Start X", "shift_start_x"),
    P(60, "Shift Start Y", "shift_start_y"), P(61, "Shift Speed X", "shift_speed_x"),
    P(62, "Shift Speed Y", "shift_speed_y"), P(63, "Color1", "color1", PConv::Color),
    P(64, "Color2", "color2", PConv::Color), P(65, "Inversion Threshold", "inversion_threshold"),
    P(66, "Scale Lights", "scale_lights"), P(67, "Offset Darks", "offset_darks"), P(68, "Seed", "seed"),
    E(69, "Combine", "combine", kMinus1), I(0, "*"),
};
constexpr PRule kATextureFolded[] = {
    U(1, "Mask from Layer", 0), U(235, "Mask from Path", 0), P(50, "Frequency", "frequency"),
    P(51, "Frequency Rel X", "frequency_rel_x"), P(52, "Octaves", "octaves"), P(53, "Seed", "seed"),
    P(54, "Fold Amp", "fold_amp"), P(55, "Fold Freq", "fold_freq"), P(56, "Fold Octaves", "fold_octaves"),
    P(57, "Shift XY", "shift", PConv::PointRel), P(58, "Fold Start X", "fold_start_x"),
    P(59, "Fold Start Y", "fold_start_y"), P(60, "Fold Speed X", "fold_speed_x"),
    P(61, "Fold Speed Y", "fold_speed_y"), P(62, "Brightness1", "brightness1"),
    P(63, "Color1", "color1", PConv::Color), P(64, "Color0", "color0", PConv::Color), P(65, "Offset0", "offset0"),
    P(66, "Bg Brightness", "bg_brightness"), E(67, "Combine", "combine", kMinus1),
    E(68, "Input Opacity", "input_opacity", kMinus1), E(69, "Output Opacity", "output_opacity", kMinus1), I(0, "*"),
};
constexpr PRule kATextureFlux[] = {
    U(1, "Mask from Layer", 0), U(235, "Mask from Path", 0), P(50, "Frequency", "frequency"),
    P(51, "Frequency Rel X", "frequency_rel_x"), P(52, "Octaves", "octaves"), P(53, "Seed", "seed"),
    P(54, "Shift XY", "shift", PConv::PointRel), P(55, "Bubble Amount", "bubble_amount"),
    P(56, "Bubble Smooth", "bubble_smooth"), P(57, "Rotate Warp Dir", "rotate_warp_dir"),
    P(58, "Morph Speed", "morph_speed"), P(59, "Morph X", "morph_x"), P(60, "Morph Y", "morph_y"),
    P(61, "Brightness1", "brightness1"), P(62, "Color1", "color1", PConv::Color),
    P(63, "Color0", "color0", PConv::Color), P(64, "Offset0", "offset0"), P(65, "Filter", "filter", PConv::Bool),
    P(66, "Bg Brightness", "bg_brightness"), E(67, "Combine", "combine", kMinus1),
    E(68, "Input Opacity", "input_opacity", kMinus1), E(69, "Output Opacity", "output_opacity", kMinus1), I(0, "*"),
};
constexpr PRule kATextureLoops[] = {
    U(1, "Mask from Layer", 0), U(235, "Mask from Path", 0), P(50, "Frequency", "frequency"),
    P(51, "Frequency Rel X", "frequency_rel_x"), P(52, "Loop Freq", "loop_freq"), P(53, "Phase Start", "phase_start"),
    P(54, "Phase Speed", "phase_speed"), P(55, "Seed", "seed"), P(56, "Thickness", "thickness"),
    P(57, "Softness", "softness"), P(58, "Smooth", "smooth"), P(59, "Shift XY", "shift", PConv::PointRel),
    P(60, "Brightness1", "brightness1"), P(61, "Color1", "color1", PConv::Color),
    P(62, "Color0", "color0", PConv::Color), P(63, "Offset0", "offset0"), P(64, "Saturation", "saturation"),
    P(65, "Loops1 Freq", "loops1_freq"), P(66, "Loops2 Freq", "loops2_freq"), P(67, "Loops3 Freq", "loops3_freq"),
    P(68, "Loops1 Thick", "loops1_thick"), P(69, "Loops2 Thick", "loops2_thick"),
    P(70, "Loops3 Thick", "loops3_thick"), P(71, "Loops1 Bright", "loops1_bright"),
    P(72, "Loops2 Bright", "loops2_bright"), P(73, "Loops3 Bright", "loops3_bright"),
    P(74, "Loops1 Color", "loops1_color", PConv::Color), P(75, "Loops2 Color", "loops2_color", PConv::Color),
    P(76, "Loops3 Color", "loops3_color", PConv::Color), P(77, "Invert", "invert", PConv::Bool),
    E(78, "Combine Loops", "combine_loops", kMinus1), P(79, "Bg Brightness", "bg_brightness"),
    E(80, "Combine", "combine", kMinus1), E(81, "Input Opacity", "input_opacity", kMinus1),
    E(82, "Output Opacity", "output_opacity", kMinus1), I(0, "*"),
};
constexpr PRule kATexturePlasma[] = {
    U(1, "Mask from Layer", 0), U(235, "Mask from Path", 0), P(50, "Noise Frequency", "noise_frequency"),
    P(51, "Noise Freq Rel X", "noise_freq_rel_x"), P(52, "Noise Octaves", "noise_octaves"),
    P(53, "Noise Seed", "noise_seed"), P(54, "Add Grad X", "add_grad_x"), P(55, "Add Grad Y", "add_grad_y"),
    P(56, "Layers", "layers"), P(57, "Threshold", "threshold"), P(58, "Shift XY", "shift", PConv::PointRel),
    P(59, "Phase Start", "phase_start"), P(60, "Phase Speed", "phase_speed"), P(61, "Brightness", "brightness"),
    P(62, "Color", "color", PConv::Color), P(63, "Glow Brightness", "glow_brightness"),
    P(64, "Glow Color", "glow_color", PConv::Color), P(65, "Glow Width", "glow_width"),
    P(66, "Glow Width Red", "glow_width_red"), P(67, "Glow Width Grn", "glow_width_green"),
    P(68, "Glow Width Blue", "glow_width_blue"), P(69, "Bg Brightness", "bg_brightness"),
    E(70, "Combine", "combine", kMinus1), E(71, "Input Opacity", "input_opacity", kMinus1),
    E(72, "Output Opacity", "output_opacity", kMinus1), I(0, "*"),
};
constexpr PRule kATextureMicro[] = {
    U(1, "Mask from Layer", 0), U(235, "Mask from Path", 0), P(50, "Frequency", "frequency"),
    P(51, "Frequency Rel X", "frequency_rel_x"), P(52, "Octaves", "octaves"), P(53, "Seed", "seed"),
    P(54, "Details", "details"), P(55, "Boil Speed", "boil_speed"), P(56, "Shift Start X", "shift_start_x"),
    P(57, "Shift Start Y", "shift_start_y"), P(58, "Shift Speed X", "shift_speed_x"),
    P(59, "Shift Speed Y", "shift_speed_y"), P(60, "Threshold", "threshold"), P(61, "Brightness1", "brightness1"),
    P(62, "Color1", "color1", PConv::Color), P(63, "Color0", "color0", PConv::Color), P(64, "Offset0", "offset0"),
    P(65, "Bg Brightness", "bg_brightness"), E(66, "Combine", "combine", kMinus1), I(0, "*"),
};
constexpr PRule kATextureNoiseEmboss[] = {
    U(1, "Mask from Layer", 0), U(235, "Mask from Path", 0), P(50, "Frequency", "frequency"),
    P(51, "Frequency Rel X", "frequency_rel_x"), P(52, "Octaves", "octaves"), P(53, "Seed", "seed"),
    P(54, "Bumps Scale", "bumps_scale"), P(55, "Bumps Threshold", "bumps_threshold"),
    P(56, "Bumps Smooth", "bumps_smooth"), P(57, "Shift XY", "shift", PConv::PointRel),
    P(58, "Light Dir XY", "light_dir", PConv::PointRel), P(59, "Hilight Brightness", "hilight_brightness"),
    P(60, "Hilight Size", "hilight_size"), P(61, "Brightness", "brightness"),
    P(62, "Surface Color", "surface_color", PConv::Color), P(63, "Light Color", "light_color", PConv::Color),
    P(64, "Bg Brightness", "bg_brightness"), E(65, "Combine", "combine", kMinus1),
    E(66, "Input Opacity", "input_opacity", kMinus1), E(67, "Output Opacity", "output_opacity", kMinus1), I(0, "*"),
};
constexpr PRule kATextureWeave[] = {
    U(1, "Mask from Layer", 0), U(235, "Mask from Path", 0), P(50, "Frequency", "frequency"),
    P(51, "H Freq Rel X", "h_freq_rel_x"), P(52, "H Octaves", "h_octaves"), P(53, "H Speed X", "h_speed_x"),
    P(54, "V Frequency", "v_frequency"), P(55, "V Freq Rel Y", "v_freq_rel_y"), P(56, "V Octaves", "v_octaves"),
    P(57, "V Speed Y", "v_speed_y"), P(58, "Seed", "seed"), P(59, "Shift XY", "shift", PConv::PointRel),
    P(60, "Shift Speed X", "shift_speed_x"), P(61, "Shift Speed Y", "shift_speed_y"), P(62, "Sharpen", "sharpen"),
    P(63, "Sharpen Width", "sharpen_width"), P(64, "Brightness1", "brightness1"),
    P(65, "Color1", "color1", PConv::Color), P(66, "Color0", "color0", PConv::Color), P(67, "Offset0", "offset0"),
    P(68, "Bg Brightness", "bg_brightness"), E(69, "Combine", "combine", kMinus1),
    E(70, "Input Opacity", "input_opacity", kMinus1), E(71, "Output Opacity", "output_opacity", kMinus1), I(0, "*"),
};
// Lote Renderizar 5 (texturas 2): índices medidos de cada parâmetro.
constexpr PRule kATextureTiles[] = {
    U(1, "Mask from Layer", 0), U(235, "Mask from Path", 0), P(50, "Size", "size"), P(51, "Frequency", "frequency"),
    P(52, "Angle", "angle"), P(53, "Rel Width", "rel_width"), P(54, "Rel Wid Pre Rot", "rel_wid_pre_rot"),
    P(55, "Shift XY", "shift", PConv::PointRel), P(56, "Morph Shapes", "morph_shapes"),
    P(57, "Morph Speed", "morph_speed"), P(58, "Morph Grad Add", "morph_grad_add"),
    P(59, "Morph Grad Angle", "morph_grad_angle"), P(60, "Morph Radial", "morph_radial"),
    P(61, "Size Grad Add", "size_grad_add"), P(62, "Size Grad Angle", "size_grad_angle"),
    P(63, "Size Radial", "size_radial"), P(64, "Edge Softness", "edge_softness"),
    P(65, "Softness Red", "softness_red"), P(66, "Softness Green", "softness_green"),
    P(67, "Softness Blue", "softness_blue"), P(68, "Invert", "invert", PConv::Bool),
    P(69, "Brightness1", "brightness1"), P(70, "Color1", "color1", PConv::Color),
    P(71, "Color0", "color0", PConv::Color), P(72, "Offset0", "offset0"), P(73, "Bg Brightness", "bg_brightness"),
    E(74, "Combine", "combine", kMinus1), E(75, "Input Opacity", "input_opacity", kMinus1),
    E(76, "Output Opacity", "output_opacity", kMinus1), I(0, "*"),
};
constexpr PRule kATextureChromaSpiral[] = {
    U(1, "Mask from Layer", 0), U(235, "Mask from Path", 0), P(50, "Noise Frequency", "noise_frequency"),
    P(51, "Noise Octaves", "noise_octaves"), P(52, "Noise Shift X", "noise_shift_x"),
    P(53, "Noise Shift Y", "noise_shift_y"), P(54, "Noise Seed", "noise_seed"),
    P(55, "Center XY", "center", PConv::PointRel), P(56, "Z Dist", "z_dist"), P(57, "Rotate", "rotate"),
    P(58, "Steps", "steps"), P(59, "Brightness", "brightness"), P(60, "Color", "color", PConv::Color),
    P(61, "Offset", "offset"), P(62, "Bg Brightness", "bg_brightness"), E(63, "Combine", "combine", kMinus1),
    E(64, "Input Opacity", "input_opacity", kMinus1), E(65, "Output Opacity", "output_opacity", kMinus1), I(0, "*"),
};
constexpr PRule kATextureNoisePaint[] = {
    U(1, "Mask from Layer", 0), U(235, "Mask from Path", 0), P(50, "Noise Frequency", "noise_frequency"),
    P(51, "Noise Freq Rel X", "noise_freq_rel_x"), P(52, "Noise Octaves", "noise_octaves"),
    P(53, "Noise Seed", "noise_seed"), P(54, "Noise Shift X", "noise_shift_x"),
    P(55, "Noise Shift Y", "noise_shift_y"), P(56, "Stroke Frequency", "stroke_frequency"),
    P(57, "Stroke Length", "stroke_length"), P(58, "Stroke Align", "stroke_align"), P(59, "Sharpen", "sharpen"),
    P(60, "Sharpen Width", "sharpen_width"), P(61, "Jitter Frames", "jitter_frames"),
    P(62, "Brightness", "brightness"), P(63, "Color", "color", PConv::Color), P(64, "Saturation", "saturation"),
    P(65, "Offset", "offset"), P(66, "Bg Brightness", "bg_brightness"), E(67, "Combine", "combine", kMinus1),
    E(68, "Input Opacity", "input_opacity", kMinus1), E(69, "Output Opacity", "output_opacity", kMinus1), I(0, "*"),
};
constexpr PRule kATextureNeurons[] = {
    U(1, "Mask from Layer", 0), U(235, "Mask from Path", 0), P(50, "Frequency", "frequency"),
    P(51, "Frequency Rel X", "frequency_rel_x"), P(52, "Arms", "arms"), P(53, "Softness", "softness"),
    P(54, "Thickness", "thickness"), P(55, "Outer Bright", "outer_bright"), P(56, "Seed", "seed"),
    P(57, "Shift XY", "shift", PConv::PointRel), P(58, "Phase Start", "phase_start"),
    P(59, "Phase Speed", "phase_speed"), P(60, "Morph Speed", "morph_speed"), P(61, "Morph X", "morph_x"),
    P(62, "Morph Y", "morph_y"), P(63, "Twist", "twist"), P(64, "Wiggle Amp", "wiggle_amp"),
    P(65, "Wiggle Freq Rel", "wiggle_freq_rel"), P(66, "Wiggle Octaves", "wiggle_octaves"), P(67, "Smooth", "smooth"),
    P(68, "Brightness", "brightness"), P(69, "Color", "color", PConv::Color),
    P(70, "Glow Brightness", "glow_brightness"), P(71, "Glow Color", "glow_color", PConv::Color),
    P(72, "Glow Width", "glow_width"), P(73, "Glow Width Red", "glow_width_red"),
    P(74, "Glow Width Grn", "glow_width_green"), P(75, "Glow Width Blue", "glow_width_blue"),
    P(76, "Bg Brightness", "bg_brightness"), E(77, "Combine", "combine", kMinus1),
    E(78, "Input Opacity", "input_opacity", kMinus1), E(79, "Output Opacity", "output_opacity", kMinus1), I(0, "*"),
};
// Lote Renderizar 6 (cáusticas e laser): índices medidos de cada parâmetro.
constexpr PRule kACaustics[] = {
    U(2, "Mask from Layer", 0), U(235, "Mask from Path", 0), P(50, "Ray Focus", "ray_focus"),
    P(51, "Ray Density", "ray_density"), P(52, "Ray Blur", "ray_blur"), P(53, "Frequency", "frequency"),
    P(54, "Complexity", "complexity"), P(55, "Shift XY", "shift", PConv::PointRel), P(56, "Speed", "speed"),
    P(57, "Seed", "seed"), P(58, "Blur Bump Image", "blur_bump_image"), P(59, "Brightness1", "brightness1"),
    P(60, "Color1", "color1", PConv::Color), P(61, "Color0", "color0", PConv::Color), P(62, "Offset0", "offset0"),
    P(63, "Bg Brightness", "bg_brightness"), E(64, "Bg Combine", "combine", kMinus1),
    E(65, "Input Opacity", "input_opacity", kMinus1), E(66, "Output Opacity", "output_opacity", kMinus1), I(0, "*"),
};
constexpr PRule kALaserBeam[] = {
    U(1, "Mask from Layer", 0), U(235, "Mask from Path", 0), P(50, "Start XY", "start", PConv::PointRel),
    P(51, "Stop XY", "stop", PConv::PointRel), P(105, "Shift X", "shift_x"), P(106, "Shift Y", "shift_y"),
    P(52, "Position", "position"), P(53, "Length", "length"), P(54, "Width", "width"),
    P(55, "Core Color", "core_color", PConv::Color), P(56, "Edge Color", "edge_color", PConv::Color),
    P(57, "Color Balance", "color_balance"), P(58, "Brightness", "brightness"), P(59, "Softness", "softness"),
    P(107, "Fade Back", "fade_back"), P(108, "Fade Front", "fade_front"), P(60, "Start Time", "start_time"),
    P(61, "Duration", "duration"), P(62, "Laser Shape", "laser_shape"), P(63, "Perspective", "perspective"),
    P(64, "Use Time", "use_time", PConv::Bool), P(65, "Breakup", "breakup"), P(66, "Smooth", "smooth"),
    P(100, "Atmosphere Amp", "atmosphere_amp"), P(101, "Atmosphere Freq", "atmosphere_freq"),
    P(102, "Atmosphere Detail", "atmosphere_detail"), P(103, "Atmosphere Seed", "atmosphere_seed"),
    P(104, "Atmosphere Speed", "atmosphere_speed"), P(67, "Affect Alpha", "affect_alpha", PConv::Bool),
    E(109, "Combine", "combine", kMinus1), E(68, "Opacity", "output_opacity", kMinus1), I(0, "*"),
};
// Lote Estilizar 5 (embaralhar, grão, gravura, esboço): índices medidos de cada parâmetro.
constexpr PRule kATileScramble[] = {
    U(1, "Matte from Layer", 0), U(235, "Matte from Path", 0), P(50, "Scramble Speed", "scramble_speed"),
    P(51, "Scramble Rel X", "scramble_rel_x"), P(52, "Scramble Rel Y", "scramble_rel_y"), P(53, "Tiles", "tiles"),
    P(54, "Tile Rel Width", "tile_rel_width"), P(55, "Tile Rel Height", "tile_rel_height"),
    P(56, "Tile Shift XY", "tile_shift", PConv::PointRel), P(57, "Rotate Warp Dir", "rotate_warp_dir"),
    P(58, "Z Dist", "z_dist"), P(59, "Seed", "seed"), P(60, "Wrap", "wrap", PConv::Bool),
    P(61, "Filter", "filter", PConv::Bool), E(63, "Opacity", "output_opacity", kMinus1), I(0, "*"),
};
constexpr PRule kAUltraGrain[] = {
    U(1, "Matte from Layer", 0), U(235, "Matte from Path", 0), P(51, "Grain Amp", "grain_amp"),
    P(52, "Grain Size", "grain_size"), P(53, "Grain Blur", "grain_blur"), P(54, "Grain Amp Red", "grain_amp_red"),
    P(55, "Grain Amp Green", "grain_amp_green"), P(56, "Grain Amp Blue", "grain_amp_blue"),
    P(57, "Grain Blur Red", "grain_blur_red"), P(58, "Grain Blur Green", "grain_blur_green"),
    P(59, "Grain Blur Blue", "grain_blur_blue"), P(60, "Grain Amp Darks", "grain_amp_darks"),
    P(61, "Grain Amp Mids", "grain_amp_mids"), P(62, "Grain Amp Brights", "grain_amp_brights"),
    P(63, "Midtone Pos Red", "midtone_pos_red"), P(64, "Midtone Pos Green", "midtone_pos_green"),
    P(65, "Midtone Pos Blue", "midtone_pos_blue"), P(66, "Grain Mono", "grain_mono", PConv::Bool),
    P(67, "Grain Seed", "grain_seed"), I(0, "*"),
};
constexpr PRule kAEtching[] = {
    U(1, "Mask from Layer", 0), U(235, "Mask from Path", 0), P(50, "Lines Frequency", "lines_frequency"),
    P(51, "Lines1 Frequency", "lines1_frequency"), P(52, "Lines2 Frequency", "lines2_frequency"),
    P(53, "Lines Angle", "lines_angle"), P(54, "Lines1 Angle", "lines1_angle"), P(55, "Lines2 Angle", "lines2_angle"),
    P(100, "Lines Shift", "lines_shift", PConv::PointRel), P(56, "Lines Sharpness", "lines_sharpness"),
    P(57, "Lines Add Width", "lines_add_width"), P(58, "Smooth Source", "smooth_source"),
    P(59, "Color1", "color1", PConv::Color), P(60, "Color0", "color0", PConv::Color), P(61, "Wave Amp", "wave_amp"),
    P(62, "Wave Frequency", "wave_frequency"), P(63, "Warp Amp", "warp_amp"), P(64, "Warp Smooth", "warp_smooth"),
    P(65, "Edges Scale", "edges_scale"), P(66, "Edges Threshold", "edges_threshold"),
    P(67, "Edges Width", "edges_width"), P(68, "Edges Sharpness", "edges_sharpness"),
    E(69, "Opacity", "output_opacity", kMinus1), I(0, "*"),
};
constexpr PRule kASketch[] = {
    U(1, "Mask from Layer", 0), U(235, "Mask from Path", 0), P(50, "Style", "style"), P(51, "Frequency", "frequency"),
    P(52, "Stroke Length", "stroke_length"), P(53, "Stroke Align", "stroke_align"),
    P(54, "Smooth Colors", "smooth_colors"), P(55, "Seed", "seed"), P(56, "Jitter Frames", "jitter_frames"),
    P(57, "Background Color", "background_color", PConv::Color), P(58, "Line Thickness", "line_thickness"),
    P(59, "Line Strength", "line_strength"), E(60, "Opacity", "output_opacity", kMinus1), I(0, "*"),
};
// Lote Distorcer 2 (lente e bolhas): índices medidos de cada parâmetro.
constexpr PRule kADistort[] = {
    U(1, "Lens", 0), U(2, "Matte from Layer", 0), U(235, "Matte from Path", 0), P(50, "Amount", "amount"),
    P(51, "Fine", "fine"), P(52, "Blur Lens", "blur_lens"), P(53, "Rotate Warp Dir", "rotate_warp_dir"),
    P(100, "Amount Rel X", "amount_rel_x"), P(101, "Amount Rel Y", "amount_rel_y"), P(54, "Wrap X", "wrap_x"),
    P(55, "Wrap Y", "wrap_y"), P(56, "Filter", "filter", PConv::Bool), E(60, "Opacity", "output_opacity", kMinus1),
    P(502, "Crop Left", "crop_left"), P(503, "Crop Right", "crop_right"), P(504, "Crop Top", "crop_top"),
    P(505, "Crop Bottom", "crop_bottom"), I(0, "*"),
};
constexpr PRule kADistortChroma[] = {
    U(1, "Lens", 0), U(2, "Matte from Layer", 0), U(235, "Matte from Path", 0), P(50, "Amount", "amount"),
    P(51, "Blur Lens", "blur_lens"), P(52, "Rotate Warp Dir", "rotate_warp_dir"), P(53, "Warp Red", "warp_red"),
    P(54, "Warp Blue", "warp_blue"), P(55, "Steps", "steps"), P(56, "Color1", "color1", PConv::Color),
    P(57, "Color2", "color2", PConv::Color), P(58, "Color3", "color3", PConv::Color),
    P(59, "White Balance", "white_balance"), P(100, "Amount Rel X", "amount_rel_x"),
    P(101, "Amount Rel Y", "amount_rel_y"), P(60, "Wrap X", "wrap_x"), P(61, "Wrap Y", "wrap_y"),
    P(62, "Filter", "filter", PConv::Bool), E(66, "Opacity", "output_opacity", kMinus1),
    P(502, "Crop Left", "crop_left"), P(503, "Crop Right", "crop_right"), P(504, "Crop Top", "crop_top"),
    P(505, "Crop Bottom", "crop_bottom"), I(0, "*"),
};
constexpr PRule kADistortRGB[] = {
    U(1, "Lens", 0), U(2, "Matte from Layer", 0), U(235, "Matte from Path", 0), P(50, "Amount", "amount"),
    P(51, "Blur Lens", "blur_lens"), P(52, "Rotate Warp Dir", "rotate_warp_dir"), P(53, "Warp Red", "warp_red"),
    P(54, "Warp Green", "warp_green"), P(55, "Warp Blue", "warp_blue"), P(100, "Amount Rel X", "amount_rel_x"),
    P(101, "Amount Rel Y", "amount_rel_y"), P(56, "Wrap X", "wrap_x"), P(57, "Wrap Y", "wrap_y"),
    P(58, "Filter", "filter", PConv::Bool), E(62, "Opacity", "output_opacity", kMinus1),
    P(502, "Crop Left", "crop_left"), P(503, "Crop Right", "crop_right"), P(504, "Crop Top", "crop_top"),
    P(505, "Crop Bottom", "crop_bottom"), I(0, "*"),
};
constexpr PRule kAWarpBubble[] = {
    U(1, "Matte from Layer", 0), U(235, "Matte from Path", 0), P(50, "Amplitude", "amplitude"),
    P(51, "Frequency", "frequency"), P(52, "Frequency Rel X", "frequency_rel_x"), P(53, "Octaves", "octaves"),
    P(54, "Seed", "seed"), P(55, "Rotate Warp Dir", "rotate_warp_dir"), P(56, "Shift Start X", "shift_start_x"),
    P(57, "Shift Start Y", "shift_start_y"), P(58, "Shift Speed X", "shift_speed_x"),
    P(59, "Shift Speed Y", "shift_speed_y"), P(60, "Z Dist", "z_dist"), P(61, "Wrap X", "wrap_x"),
    P(62, "Wrap Y", "wrap_y"), P(63, "Filter", "filter", PConv::Bool), E(67, "Opacity", "output_opacity", kMinus1),
    P(502, "Crop Left", "crop_left"), P(503, "Crop Right", "crop_right"), P(504, "Crop Top", "crop_top"),
    P(505, "Crop Bottom", "crop_bottom"), I(0, "*"),
};
constexpr PRule kAWarpBubble2[] = {
    U(1, "Matte from Layer", 0), U(235, "Matte from Path", 0), P(50, "A Amplitude", "a_amplitude"),
    P(51, "A Frequency", "a_frequency"), P(52, "A Octaves", "a_octaves"), P(53, "A Seed", "a_seed"),
    P(54, "A Shift Start X", "a_shift_start_x"), P(55, "A Shift Start Y", "a_shift_start_y"),
    P(56, "A Speed X", "a_speed_x"), P(57, "A Speed Y", "a_speed_y"), P(58, "B Amplitude", "b_amplitude"),
    P(59, "B Frequency", "b_frequency"), P(60, "B Octaves", "b_octaves"), P(61, "B Seed", "b_seed"),
    P(62, "B Shift Start X", "b_shift_start_x"), P(63, "B Shift Start Y", "b_shift_start_y"),
    P(64, "B Speed X", "b_speed_x"), P(65, "B Speed Y", "b_speed_y"), P(66, "Z Dist", "z_dist"),
    P(67, "Wrap X", "wrap_x"), P(68, "Wrap Y", "wrap_y"), P(69, "Filter", "filter", PConv::Bool),
    E(73, "Opacity", "output_opacity", kMinus1), P(502, "Crop Left", "crop_left"), P(503, "Crop Right", "crop_right"),
    P(504, "Crop Top", "crop_top"), P(505, "Crop Bottom", "crop_bottom"), I(0, "*"),
};
// Lote Iluminação 3 (refletor e sombra): índices medidos de cada parâmetro.
constexpr PRule kASpotLight[] = {
    U(1, "Mask from Layer", 0), U(235, "Mask from Path", 0), P(50, "Light1 Enable", "light1_enable", PConv::Bool),
    P(604, "Smooth Light1 Track", "smooth_light1_track"), P(51, "Light1 Bright", "light1_bright"),
    P(52, "Light1 Color", "light1_color", PConv::Color), P(53, "Light1 XY", "light1_xy", PConv::PointRel),
    P(54, "Light1 Z", "light1_z"), P(55, "Aim1 XY", "aim1_xy", PConv::PointRel),
    P(605, "Smooth Aim1 Track", "smooth_aim1_track"), P(56, "Spread Angle1", "spread_angle1"),
    P(57, "Softness1", "softness1"), P(58, "Falloff Power1", "falloff_power1"),
    P(59, "Light2 Enable", "light2_enable", PConv::Bool), P(606, "Smooth Light2 Track", "smooth_light2_track"),
    P(60, "Light2 Bright", "light2_bright"), P(61, "Light2 Color", "light2_color", PConv::Color),
    P(62, "Light2 XY", "light2_xy", PConv::PointRel), P(63, "Light2 Z", "light2_z"),
    P(64, "Aim2 XY", "aim2_xy", PConv::PointRel), P(607, "Smooth Aim2 Track", "smooth_aim2_track"),
    P(65, "Spread Angle2", "spread_angle2"), P(66, "Softness2", "softness2"),
    P(67, "Falloff Power2", "falloff_power2"), P(68, "Ambient Bright", "ambient_bright"),
    P(69, "Ambient Color", "ambient_color", PConv::Color), P(70, "All Lights Bright", "all_lights_bright"),
    P(71, "All Lights Color", "all_lights_color", PConv::Color), P(72, "All Aims Shift X", "all_aims_shift_x"),
    P(73, "All Aims Shift Y", "all_aims_shift_y"), P(74, "All Shift X", "all_shift_x"),
    P(75, "All Shift Y", "all_shift_y"), E(76, "Combine", "combine", kMinus1), I(0, "*"),
};
constexpr PRule kADropShadow[] = {
    U(1, "Background", 0), U(2, "Matte from Layer", 0), U(235, "Matte from Path", 0),
    P(50, "Shadow Color", "shadow_color", PConv::Color), P(51, "Shadow Opacity", "shadow_opacity"),
    P(52, "Shadow Blur", "shadow_blur"), P(53, "Shift X", "shift_x"), P(54, "Shift Y", "shift_y"),
    P(55, "Fg Opacity", "fg_opacity"), P(56, "Comp Premult", "comp_premult", PConv::Bool),
    P(59, "Expand Borders", "expand_borders", PConv::Bool), E(60, "Opacity", "output_opacity", kMinus1), I(0, "*"),
};
// Lote Transições 6 (cortinas de fluxo e plasma): índices medidos de cada parâmetro.
constexpr PRule kAWipeFlux[] = {
    U(1, "Background", 0), E(50, "Transition Dir", "transition_dir", kMinus1),
    P(51, "Auto Trans", "auto_transition", PConv::Bool, 1, -1), P(52, "Wipe Percent", "wipe_percent"),
    P(53, "Edge Softness", "edge_softness"), P(54, "Frequency", "frequency"), P(55, "Freq Rel X", "frequency_rel_x"),
    P(56, "Seed", "seed"), P(57, "Shift XY", "shift", PConv::PointRel), P(58, "Octaves", "octaves"),
    P(59, "Bubble Amount", "bubble_amount"), P(60, "Bubble Smooth", "bubble_smooth"),
    P(61, "Rotate Warp Dir", "rotate"), P(62, "Morph X", "morph_x"), P(63, "Morph Y", "morph_y"),
    P(64, "Morph Speed", "morph_speed"), P(65, "Grad Add", "grad_add"), P(66, "Grad Angle", "grad_angle"),
    P(67, "Border Width", "border_width"), P(68, "Border Color", "border_color", PConv::Color),
    P(69, "Border Opacity", "border_opacity"), P(70, "Border Softness", "border_softness"),
    P(71, "Border Shift", "border_shift"), P(252, "Border Glow", "border_glow"), P(151, "Glow Width", "glow_width"),
    P(152, "Width Red", "width_red"), P(153, "Width Green", "width_green"), P(154, "Width Blue", "width_blue"),
    P(155, "Glow Color", "glow_color", PConv::Color), P(156, "Noise Amp", "noise_amp"),
    P(157, "Noise Freq", "noise_freq"), P(158, "Noise Speed", "noise_speed"), E(72, "Opacity", "opacity", kMinus1),
    I(0, "*"),
};
constexpr PRule kAWipePlasma[] = {
    U(1, "Background", 0), E(50, "Transition Dir", "transition_dir", kMinus1),
    P(51, "Auto Trans", "auto_transition", PConv::Bool, 1, -1), P(52, "Wipe Percent", "wipe_percent"),
    P(53, "Edge Softness", "edge_softness"), P(54, "Frequency", "frequency"), P(55, "Freq Rel X", "frequency_rel_x"),
    P(56, "Octaves", "octaves"), P(57, "Seed", "seed"), P(58, "Plasma Grad", "plasma_grad"),
    P(59, "Plasma Grad Angle", "plasma_grad_angle"), P(60, "Layers", "layers"),
    P(61, "Shift XY", "shift", PConv::PointRel), P(62, "Phase Start", "phase_start"),
    P(63, "Phase Speed", "phase_speed"), P(64, "Grad Add", "grad_add"), P(65, "Grad Angle", "grad_angle"),
    P(66, "Border Width", "border_width"), P(67, "Border Color", "border_color", PConv::Color),
    P(68, "Border Opacity", "border_opacity"), P(69, "Border Softness", "border_softness"),
    P(70, "Border Shift", "border_shift"), P(252, "Border Glow", "border_glow"), P(151, "Glow Width", "glow_width"),
    P(152, "Width Red", "width_red"), P(153, "Width Green", "width_green"), P(154, "Width Blue", "width_blue"),
    P(155, "Glow Color", "glow_color", PConv::Color), P(156, "Noise Amp", "noise_amp"),
    P(157, "Noise Freq", "noise_freq"), P(158, "Noise Speed", "noise_speed"), E(71, "Opacity", "opacity", kMinus1),
    I(0, "*"),
};
// Lote Estilizar 6 (desenho, mosaico, hachura): índices medidos de cada parâmetro.
constexpr PRule kACartoon[] = {
    U(1, "Mask from Layer", 0), U(235, "Mask from Path", 0), P(50, "Edge Width", "edge_width"),
    P(51, "Edge Strength", "edge_strength"), P(52, "Edge Threshold", "edge_threshold"),
    P(53, "Edge Color", "edge_color", PConv::Color), P(54, "Suppress Small Edges", "suppress_small_edges"),
    P(55, "Edge Sharpen", "edge_sharpen"), P(56, "Smooth", "cartoon_smooth"),
    P(57, "Posterize Amount", "posterize_amount"), P(58, "Posterize Smooth", "posterize_smooth"),
    P(59, "Posterize Phase", "posterize_phase"), P(60, "Saturation", "saturation"),
    P(61, "Scale Lights", "scale_lights"), P(62, "Tint Lights", "tint_lights", PConv::Color),
    P(63, "Tint Darks", "tint_darks", PConv::Color), P(64, "Offset Darks", "offset_darks"),
    P(100, "Mix With Source", "mix_with_source"), E(65, "Opacity", "output_opacity", kMinus1), I(0, "*"),
};
constexpr PRule kARomanTile[] = {
    U(1, "Matte from Layer", 0), U(235, "Matte from Path", 0), P(50, "Tile Size", "tile_size"),
    E(51, "Tile Shape", "tile_shape", kMinus1), P(52, "Vary Shape", "vary_shape"),
    P(53, "Tile Shift XY", "tile_shift", PConv::PointRel), P(54, "Tile Edge Sharpness", "tile_edge_sharpness"),
    P(55, "Tile Texture Freq", "tile_texture_freq"), P(56, "Tile Roughness", "tile_roughness"),
    P(57, "Tile Height", "tile_height"), P(58, "Tile Opacity", "tile_opacity"),
    P(59, "Cracked Tiles", "cracked_tiles"), P(60, "Smooth Colors", "smooth_colors"),
    P(61, "Edge Attract", "edge_attract"), P(62, "Grout Color", "grout_color", PConv::Color),
    P(63, "Grout Width", "grout_width"), P(64, "Grout Texture Freq", "grout_texture_freq"),
    P(65, "Grout Roughness", "grout_roughness"), P(66, "Grout Octaves", "grout_octaves"),
    P(67, "Grout Opacity", "grout_opacity"), P(68, "Light Position", "light_position", PConv::PointRel),
    P(69, "Light Brightness", "light_brightness"), P(70, "Light Color", "light_color", PConv::Color),
    P(71, "Light Z", "light_z"), P(72, "Crop To Alpha", "crop_to_alpha", PConv::Bool),
    P(73, "Bg Brightness", "bg_brightness"), P(76, "Seed", "seed"), E(77, "Opacity", "output_opacity", kMinus1),
    I(0, "*"),
};
constexpr PRule kACrosshatch[] = {
    U(2, "Mask from Layer", 0), U(235, "Mask from Path", 0), P(50, "Stroke Frequency", "stroke_frequency"),
    P(51, "Stroke Length", "stroke_length"), P(52, "Stroke Strength", "stroke_strength"),
    P(53, "Stroke Softness", "stroke_softness"), P(54, "Stroke Angle", "stroke_angle"),
    P(100, "Stroke Shift", "stroke_shift", PConv::PointRel), P(55, "Animate Speed", "animate_speed"),
    P(56, "Threshold Darks", "threshold_darks"), P(57, "Threshold Mids", "threshold_mids"),
    P(58, "Threshold Brights", "threshold_brights"), P(59, "Thresholds Add", "thresholds_add"),
    P(60, "Mix Threshold", "mix_threshold"), P(61, "Strokes Use Source", "strokes_use_source"),
    P(62, "Stroke Color", "stroke_color", PConv::Color), P(63, "Stroke  Color", "stroke_color2", PConv::Color),
    P(64, "Posterize Amount", "posterize_amount"), P(65, "Posterize Smooth", "posterize_smooth"),
    P(66, "Posterize Phase", "posterize_phase"), P(67, "Edge Strength", "edge_strength"),
    P(68, "Edge Width", "edge_width"), P(69, "Edge Threshold", "edge_threshold"),
    P(70, "Edge Color", "edge_color", PConv::Color), E(73, "Back Style", "back_style", kMinus1),
    P(74, "Solid Color", "solid_color", PConv::Color), P(78, "Saturation", "saturation"),
    P(79, "Scale Lights", "scale_lights"), P(80, "Offset Darks", "offset_darks"),
    P(81, "Tint Lights", "tint_lights", PConv::Color), P(83, "Mix With Source", "mix_with_source"),
    P(84, "Seed", "seed"), E(85, "Opacity", "output_opacity", kMinus1), I(0, "*"),
};
// Lote Estilizar 7 (pintura e flashes): índices medidos de cada parâmetro.
constexpr PRule kAAutoPaint[] = {
    U(1, "Mask from Layer", 0), U(235, "Mask from Path", 0), E(50, "Style", "style", kMinus1),
    P(51, "Frequency", "frequency"), P(52, "Stroke Length", "stroke_length"), P(53, "Stroke Align", "stroke_align"),
    P(54, "Smooth Colors", "smooth_colors"), P(55, "Seed", "seed"), P(56, "Jitter Frames", "jitter_frames"),
    P(57, "Sharpen", "sharpen"), P(58, "Sharpen Width", "sharpen_width"), E(59, "Opacity", "output_opacity", kMinus1),
    P(60, "Mix With Source", "mix_with_source"), I(0, "*"),
};
constexpr PRule kACartoonPaint[] = {
    U(1, "Mask from Layer", 0), U(235, "Mask from Path", 0), P(50, "Edge Width", "edge_width"),
    P(51, "Edge Strength", "edge_strength"), P(52, "Edge Threshold", "edge_threshold"),
    P(53, "Edge Color", "edge_color", PConv::Color), P(54, "Suppress Small Edges", "suppress_small_edges"),
    P(55, "Edge Sharpen", "edge_sharpen"), P(56, "Frequency", "frequency"), P(57, "Stroke Length", "stroke_length"),
    P(58, "Stroke Align", "stroke_align"), P(59, "Smooth Colors", "smooth_colors"), P(60, "Seed", "seed"),
    P(61, "Jitter Frames", "jitter_frames"), P(62, "Posterize Amount", "posterize_amount"),
    P(63, "Posterize Smooth", "posterize_smooth"), P(64, "Posterize Phase", "posterize_phase"),
    P(65, "Saturation", "saturation"), P(66, "Scale Lights", "scale_lights"), P(67, "Offset Darks", "offset_darks"),
    P(68, "Tint Lights", "tint_lights", PConv::Color), P(69, "Tint Darks", "tint_darks", PConv::Color),
    E(70, "Opacity", "output_opacity", kMinus1), I(0, "*"),
};
constexpr PRule kAFlashbulbs[] = {
    U(1, "Matte from Layer", 0), U(235, "Matte from Path", 0), P(51, "Brightness", "brightness"),
    P(52, "Vary Brightness", "vary_brightness"), P(53, "Flashes", "flashes"),
    P(54, "Flash Randomness", "flash_randomness"), P(55, "Flash Size", "flash_size"),
    P(56, "Flash Size Rel X", "flash_size_rel_x"), P(57, "Flash Size Rel Y", "flash_size_rel_y"),
    P(58, "Flash Gamma", "flash_gamma"), P(59, "Hold Frames", "hold_frames"),
    P(60, "Flash Decay Rate", "flash_decay_rate"), P(61, "Bg Brightness", "bg_brightness"),
    E(62, "Combine", "combine", kMinus1), P(63, "Seed", "seed"), P(100, "Affect Alpha", "affect_alpha"),
    E(101, "Opacity", "output_opacity", kMinus1), P(1101, "Flip Vertically", "flip_vertically", PConv::Bool),
    I(0, "*"),
};
// Lote Distorcer 3 (faixas de vidro): índices medidos de cada parâmetro.
constexpr PRule kAParallaxStrips[] = {
    U(1, "Mask from Layer", 0), U(235, "Mask from Path", 0), E(50, "Mode", "mode", kMinus1),
    P(51, "Manual Amount", "manual_amount"), P(52, "N Strips", "n_strips"), P(53, "Size", "size"),
    P(54, "Rel Height", "rel_height"), P(55, "Size Vary X", "size_vary_x"), P(56, "Size Vary Y", "size_vary_y"),
    P(57, "Angle", "angle"), P(58, "Depth", "depth"), P(59, "Strip Speed", "strip_speed"),
    P(60, "Strip Speed Vary", "strip_speed_vary"), P(61, "Shift Amount", "shift_amount"),
    P(62, "Shift Vary", "shift_vary"), P(63, "All Strips Shift X", "all_strips_shift_x"),
    P(64, "All Strips Shift Y", "all_strips_shift_y"), P(65, "Z Dist", "z_dist"), P(67, "Slow Fade", "slow_fade"),
    P(68, "Full Height", "full_height", PConv::Bool), E(69, "Fade", "fade", kMinus1), P(70, "Wrap", "wrap"),
    P(71, "Seed", "seed"), P(101, "Flip Tiles", "flip_tiles", PConv::Bool), I(0, "*"),
};
// Lote Iluminação 4 (raios e rastros): índices medidos de cada parâmetro.
constexpr PRule kAEdgeRays[] = {
    U(1, "Background", 0), U(2, "Matte from Layer", 0), U(235, "Matte from Path", 0),
    P(50, "Center XY", "center", PConv::PointRel), P(116, "Smooth Center Track", "smooth_center_track"),
    P(51, "Rays Length", "rays_length"), P(106, "Length Red", "length_red"), P(107, "Length Green", "length_green"),
    P(108, "Length Blue", "length_blue"), P(100, "Reverse Rays", "reverse_rays"),
    P(52, "Rays Brightness", "rays_brightness"), P(117, "Blur Rays", "blur_rays"),
    P(118, "Blur Rays Rel X", "blur_rays_rel_x"), P(119, "Blur Rays Rel Y", "blur_rays_rel_y"),
    P(53, "Rays Color", "rays_color", PConv::Color), P(101, "Enable Dark Rays", "enable_dark_rays", PConv::Bool),
    P(54, "Bias Outer Bright", "bias_outer_bright"), P(55, "Rays Res", "rays_res"), E(57, "Show", "show", kMinus1),
    P(58, "Edge Thickness", "edge_thickness"), P(59, "Edge Brightness", "edge_brightness"),
    P(60, "Edge Subpixel", "edge_subpixel", PConv::Bool), P(61, "Shimmer Amp", "shimmer_amp"),
    P(62, "Shimmer Freq", "shimmer_freq"), P(63, "Shimmer Seed", "shimmer_seed"),
    P(64, "Shimmer Shift X", "shimmer_shift_x"), P(65, "Shimmer Shift Y", "shimmer_shift_y"),
    P(66, "Shimmer Speed X", "shimmer_speed_x"), P(67, "Shimmer Speed Y", "shimmer_speed_y"),
    P(102, "Atmosphere Amp", "atmosphere_amp"), P(103, "Atmosphere Freq", "atmosphere_freq"),
    P(104, "Atmosphere Detail", "atmosphere_detail"), P(105, "Atmosphere Speed", "atmosphere_speed"),
    P(56, "Affect Alpha", "affect_alpha"), P(68, "Rays From Alpha", "rays_from_alpha"),
    P(69, "Rays Under Source", "rays_under_source"), P(70, "Source Opacity", "source_opacity"),
    P(71, "Bg Brightness", "bg_brightness"), E(75, "Opacity", "output_opacity", kMinus1), I(0, "*"),
};
constexpr PRule kAStreaks[] = {
    U(1, "Matte from Layer", 0), U(235, "Matte from Path", 0), P(50, "Center XY", "center", PConv::PointRel),
    P(51, "From Z Dist", "from_z_dist"), P(52, "From Rotate", "from_rotate"), P(53, "From Shift X", "from_shift_x"),
    P(54, "From Shift Y", "from_shift_y"), P(55, "To Z Dist", "to_z_dist"), P(56, "To Rotate", "to_rotate"),
    P(57, "To Shift X", "to_shift_x"), P(58, "To Shift Y", "to_shift_y"), P(59, "Exposure Bias", "exposure_bias"),
    P(60, "Streaks Brightness", "streaks_brightness"), P(61, "Threshold", "threshold"),
    P(62, "Threshold Add Color", "threshold_add_color", PConv::Color), P(63, "Mix Source Darks", "mix_source_darks"),
    P(64, "Mix Source Brights", "mix_source_brights"), P(65, "Result Brightness", "result_brightness"),
    E(66, "Combine", "combine", kMinus1), P(67, "Wrap", "wrap"), P(68, "Streaks Res", "streaks_res"),
    P(69, "Subpixel", "subpixel", PConv::Bool), P(101, "Affect Alpha", "affect_alpha"),
    E(73, "Opacity", "output_opacity", kMinus1), I(0, "*"),
};
// Lote Transições 7 (dissoluções com efeito): índices medidos de cada parâmetro.
constexpr PRule kADissolveEdgeRays[] = {
    U(1, "Background", 0), E(50, "Transition Dir", "transition_dir", kMinus1),
    P(51, "Auto Trans", "auto_transition", PConv::Bool, 1, -1), P(52, "Dissolve Percent", "dissolve_percent"),
    P(53, "Dissolve Speed", "dissolve_speed"), P(54, "Rays Center", "center", PConv::PointRel),
    P(55, "Rays Center Speed", "rays_center_speed"), P(56, "Rays Center Angle", "rays_center_angle"),
    P(57, "Rays Length", "rays_length"), P(106, "Length Red", "length_red"), P(107, "Length Green", "length_green"),
    P(108, "Length Blue", "length_blue"), P(100, "Reverse Rays", "reverse_rays"), P(58, "Rays Shrink", "rays_shrink"),
    P(59, "Rays Brightness", "rays_brightness"), P(60, "Rays Fade", "rays_fade"), P(109, "Blur Rays", "blur_rays"),
    P(110, "Blur Rays Rel X", "blur_rays_rel_x"), P(111, "Blur Rays Rel Y", "blur_rays_rel_y"),
    P(61, "Rays Color", "rays_color", PConv::Color), P(101, "Enable Dark Rays", "enable_dark_rays", PConv::Bool),
    P(62, "Bias Outer Bright", "bias_outer_bright"), P(63, "Rays Res", "rays_res"), E(64, "Show", "show", kMinus1),
    P(65, "Edge Thickness", "edge_thickness"), P(66, "Edge Brightness", "edge_brightness"),
    P(67, "Edge Subpixel", "edge_subpixel", PConv::Bool), P(68, "Shimmer Amp", "shimmer_amp"),
    P(69, "Shimmer Freq", "shimmer_freq"), P(70, "Shimmer Seed", "shimmer_seed"),
    P(71, "Shimmer Shift X", "shimmer_shift_x"), P(72, "Shimmer Shift Y", "shimmer_shift_y"),
    P(73, "Shimmer Speed X", "shimmer_speed_x"), P(74, "Shimmer Speed Y", "shimmer_speed_y"),
    P(102, "Atmosphere Amp", "atmosphere_amp"), P(103, "Atmosphere Freq", "atmosphere_freq"),
    P(104, "Atmosphere Detail", "atmosphere_detail"), P(105, "Atmosphere Speed", "atmosphere_speed"),
    P(75, "Affect Alpha", "affect_alpha"), P(76, "Rays From Alpha", "rays_from_alpha"),
    P(77, "Source Opacity", "source_opacity"), E(78, "Opacity", "output_opacity", kMinus1), I(0, "*"),
};
constexpr PRule kADissolveFlashbulbs[] = {
    U(1, "Background", 0), E(50, "Transition Dir", "transition_dir", kMinus1),
    P(51, "Auto Trans", "auto_transition", PConv::Bool, 1, -1), P(52, "Dissolve Percent", "dissolve_percent"),
    P(53, "Dissolve Speed", "dissolve_speed"), P(55, "Max Flashes", "flashes"),
    P(56, "Flash Randomness", "flash_randomness"), P(57, "Flash Size", "flash_size"),
    P(58, "Flash Rel Height", "flash_size_rel_y"), P(59, "Brightness", "brightness"),
    P(60, "Vary Brightness", "vary_brightness"), P(61, "Flash Gamma", "flash_gamma"),
    P(62, "Hold Frames", "hold_frames"), P(63, "Flash Decay Rate", "flash_decay_rate"),
    E(64, "Combine", "combine", kMinus1), P(65, "Seed", "seed"), P(66, "Affect Alpha", "affect_alpha"),
    E(67, "Opacity", "output_opacity", kMinus1), P(100, "Flip Vertically", "flip_vertically", PConv::Bool), I(0, "*"),
};
constexpr PRule kADissolveAutoPaint[] = {
    U(1, "Background", 0), E(50, "Transition Dir", "transition_dir", kMinus1),
    P(51, "Auto Trans", "auto_transition", PConv::Bool, 1, -1), P(52, "Dissolve Percent", "dissolve_percent"),
    P(53, "Dissolve Speed", "dissolve_speed"), P(54, "Paint Fade", "paint_fade"), E(55, "Style", "style", kMinus1),
    P(56, "Min Brush Size", "min_brush_size"), P(57, "Max Brush Size", "max_brush_size"),
    P(58, "Stroke Length", "stroke_length"), P(59, "Stroke Align", "stroke_align"),
    P(60, "Smooth Colors", "smooth_colors"), P(61, "Seed", "seed"), P(62, "Jitter Frames", "jitter_frames"),
    P(63, "Sharpen", "sharpen"), P(64, "Sharpen Width", "sharpen_width"), I(0, "*"),
};
constexpr PRule kADissolveTiles[] = {
    U(1, "Background", 0), E(50, "Transition Dir", "transition_dir", kMinus1),
    P(51, "Auto Trans", "auto_transition", PConv::Bool, 1, -1), P(52, "Dissolve Percent", "dissolve_percent"),
    P(53, "Scramble Speed", "scramble_speed"), P(54, "Scramble Rel X", "scramble_rel_x"),
    P(55, "Scramble Rel Y", "scramble_rel_y"), P(56, "Scramble Rel From", "scramble_rel_from"),
    P(57, "Scramble Rel To", "scramble_rel_to"), P(58, "Slow In", "slow_in"), P(59, "Slow Out", "slow_out"),
    P(60, "Tiles", "tiles"), P(61, "Tile Rel Width", "tile_rel_width"), P(62, "Tile Rel Height", "tile_rel_height"),
    P(63, "Dissolve Delay", "dissolve_delay"), P(65, "Rotate Warp Dir", "rotate_warp_dir"), P(66, "Seed", "seed"),
    E(67, "Opacity", "output_opacity", kMinus1), I(0, "*"),
};
// Lote Transições 8 (dissolver tremendo e desfocando): índices medidos de cada parâmetro.
constexpr PRule kADissolveShake[] = {
    U(1, "Background", 0), E(50, "Transition Dir", "transition_dir", kMinus1),
    P(51, "Auto Trans", "auto_transition", PConv::Bool, 1, -1), P(52, "Dissolve Percent", "dissolve_percent"),
    P(53, "Dissolve Speed", "dissolve_speed"), P(54, "Amplitude", "amplitude"), P(55, "Frequency", "frequency"),
    P(56, "Motion Blur", "motion_blur", PConv::Bool), P(57, "Mo Blur Length", "mo_blur_length"),
    P(58, "Seed", "seed"), P(59, "Wrap X", "wrap_x"), P(60, "Wrap Y", "wrap_y"), P(61, "X Rand Amp", "x_rand_amp"),
    P(62, "X Rand Freq", "x_rand_freq"), P(63, "X Wave Amp", "x_wave_amp"), P(64, "X Wave Freq", "x_wave_freq"),
    P(65, "X Phase", "x_phase"), P(66, "Y Rand Amp", "y_rand_amp"), P(67, "Y Rand Freq", "y_rand_freq"),
    P(68, "Y Wave Amp", "y_wave_amp"), P(69, "Y Wave Freq", "y_wave_freq"), P(70, "Y Phase", "y_phase"),
    P(71, "Z Rand Amp", "z_rand_amp"), P(72, "Z Rand Freq", "z_rand_freq"), P(73, "Z Wave Amp", "z_wave_amp"),
    P(74, "Z Wave Freq", "z_wave_freq"), P(75, "Z Phase", "z_phase"), P(76, "Tilt Rand Amp", "tilt_rand_amp"),
    P(77, "Tilt Rand Freq", "tilt_rand_freq"), P(78, "Tilt Wave Amp", "tilt_wave_amp"),
    P(79, "Tilt Wave Freq", "tilt_wave_freq"), P(80, "Tilt Phase", "tilt_phase"),
    P(100, "Red Amplitude", "red_amplitude"), P(101, "Green Amplitude", "green_amplitude"),
    P(102, "Blue Amplitude", "blue_amplitude"), P(103, "Red Phase", "red_phase"),
    P(104, "Green Phase", "green_phase"), P(105, "Blue Phase", "blue_phase"),
    P(106, "RGB Randomness", "rgb_randomness"), P(107, "RGB Frequency", "rgb_frequency"),
    E(81, "Opacity", "output_opacity", kMinus1), I(0, "*"),
};
constexpr PRule kADissolveDefocus[] = {
    U(1, "Background", 0), E(50, "Transition Dir", "transition_dir", kMinus1),
    P(51, "Auto Trans", "auto_transition", PConv::Bool, 1, -1), P(52, "Dissolve Percent", "dissolve_percent"),
    P(53, "Defocus Width", "defocus_width"), P(54, "Defocus Rel From", "defocus_rel_from"),
    P(55, "Defocus Rel To", "defocus_rel_to"), P(56, "Rel Height", "rel_height"), E(110, "Shape", "shape", kMinus1),
    P(112, "Roundness", "roundness"), P(113, "Rotate", "rotate"), P(114, "Bokeh", "bokeh"),
    P(115, "Lens Noise", "lens_noise"), P(116, "Noise Freq", "noise_freq"),
    P(117, "Noise Freq Rel X", "noise_freq_rel_x"), P(118, "Noise Seed", "noise_seed"),
    P(57, "Use Gamma", "use_gamma"), P(58, "Boost Highlights", "boost_highlights"),
    P(59, "Hilight Threshold", "hilight_threshold"), P(60, "Brightness", "brightness"),
    P(61, "Edge Mode", "edge_mode"), E(62, "Opacity", "output_opacity", kMinus1), I(0, "*"),
};
// Lote Ajuste 2 (espaço de cor): índices medidos de cada parâmetro.
constexpr PRule kAOCIOTransform[] = {
    U(1, "Mask from Layer", 0), U(235, "Mask from Path", 0), E(50, "From", "from_space", kMinus1), E(51, "To", "to_space", kMinus1),
    P(100, "Switch To And From", "switch_to_and_from", PConv::Bool), I(0, "*"),
};
// Lote Renderizar 7 (céu noturno e poeira): índices medidos de cada parâmetro.
constexpr PRule kANightSky[] = {
    U(1, "Matte from Layer", 0), U(235, "Matte from Path", 0), P(50, "Latitude", "latitude"),
    P(51, "Longitude", "longitude"), P(52, "GMT Offset", "gmt_offset"), E(53, "Location", "location", kMinus1),
    P(54, "Star Size", "star_size"), P(55, "Star Brightness", "star_brightness"), P(56, "Altitude", "altitude"),
    P(57, "Azimuth", "azimuth"), P(58, "Field Of View", "field_of_view"), P(59, "Year", "year"),
    P(60, "Month", "month"), P(61, "Day", "day"), P(62, "Hour", "hour"), P(63, "Minute", "minute"),
    P(64, "Magnitude Limit", "magnitude_limit"), P(65, "Vary Size By Mag", "vary_size_by_mag"),
    P(66, "Star Saturation", "star_saturation"), P(68, "Glare Brightness", "glare_brightness"),
    P(69, "Glare Size", "glare_size"), P(70, "Rel Height", "rel_height"),
    P(71, "Glare Color", "glare_color", PConv::Color), P(72, "Glare Rotate", "glare_rotate"),
    P(73, "Rays Length", "rays_length"), P(74, "Glare Star Mag", "glare_star_mag"),
    P(75, "Streak Length", "streak_length"), P(76, "Streak Brightness", "streak_brightness"),
    P(77, "Streak Number", "streak_number"), P(78, "Streak Rotation", "streak_rotation"),
    P(79, "Streak Symmetry", "streak_symmetry"), P(80, "Streak Star Mag", "streak_star_mag"),
    P(81, "Twinkle Amount", "twinkle_amount"), P(82, "Twinkle Frequency", "twinkle_frequency"),
    P(83, "Twinkle Always", "twinkle_always"), P(84, "Flicker Amount", "flicker_amount"),
    P(85, "Flicker Frequency", "flicker_frequency"), P(86, "Bg Brightness", "bg_brightness"),
    E(87, "Combine", "combine", kMinus1), P(91, "Seed", "seed"), E(92, "Opacity", "output_opacity", kMinus1),
    I(0, "*"),
};
constexpr PRule kADust[] = {
    U(1, "Matte from Layer", 0), U(235, "Matte from Path", 0), P(50, "Number Of Points", "number_of_points"),
    P(51, "Size", "size"), P(52, "Brightness", "brightness"), P(53, "Color", "color", PConv::Color),
    P(54, "Vary Hue", "vary_hue"), P(55, "Vary Saturation", "vary_saturation"),
    P(56, "Vary Brightness", "vary_brightness"), P(57, "Softness", "softness"), P(58, "Near Plane", "near_plane"),
    P(59, "Box Depth", "box_depth"), P(60, "Field Of View", "field_of_view"),
    P(61, "Near Plane Fade", "near_plane_fade"), P(62, "Seed", "seed"), P(63, "Scale Drift", "scale_drift"),
    P(64, "Drift Speed", "drift_speed"), P(65, "Vary Drift Speed", "vary_drift_speed"),
    P(66, "Drift Angle", "drift_angle"), P(67, "Vary Drift Angle", "vary_drift_angle"), P(68, "Drift Z", "drift_z"),
    P(69, "Vary Drift Z", "vary_drift_z"), P(70, "Scale Turbulence", "scale_turbulence"),
    P(71, "Turbulence Speed", "turbulence_speed"), P(72, "Turbulence X", "turbulence_x"),
    P(73, "Vary Turbulence X", "vary_turbulence_x"), P(74, "Turbulence Y", "turbulence_y"),
    P(75, "Vary Turbulence Y", "vary_turbulence_y"), P(76, "Turbulence Z", "turbulence_z"),
    P(77, "Vary Turbulence Z", "vary_turbulence_z"), P(78, "Turb Octaves", "turb_octaves"),
    P(79, "Flicker Amp", "flicker_amp"), P(80, "Flicker Speed", "flicker_speed"),
    P(81, "Flicker Randomness", "flicker_randomness"), P(82, "Flicker Octaves", "flicker_octaves"),
    P(83, "Coverage Percent", "coverage_percent"), P(84, "Depth Blur Amount", "depth_blur_amount"),
    P(85, "Focus Depth", "focus_depth"), P(86, "Depth Of Field", "depth_of_field"),
    E(91, "Combine", "combine", kMinus1), I(0, "*"),
};
// Lote Iluminação 5 (vazamento de luz): índices medidos de cada parâmetro.
constexpr PRule kALightLeak[] = {
    U(1, "Mask from Layer", 0), U(235, "Mask from Path", 0), P(50, "Scale Lights", "scale_lights"),
    P(51, "Offset Darks", "offset_darks"), P(52, "Color", "color", PConv::Color), P(53, "Hue Shift", "hue_shift"),
    P(54, "Saturation", "saturation"), P(55, "Gamma", "gamma"), P(56, "Speed", "speed"), P(57, "Shift X", "shift_x"),
    P(58, "Shift Y", "shift_y"), P(59, "Flicker Amp", "flicker_amp"), P(60, "Flicker Freq", "flicker_freq"),
    P(61, "Random Motion", "random_motion"), P(62, "Random Frequency", "random_frequency"), P(63, "Seed", "seed"),
    P(64, "Bg Brightness", "bg_brightness"), E(65, "Combine", "combine", kMinus1),
    P(66, "Affect Alpha", "affect_alpha"), P(67, "Glow Brightness", "glow_brightness"),
    P(68, "Glow Width", "glow_width"), P(69, "Glow Threshold", "glow_threshold"),
    P(70, "Element1 Enable", "element1_enable", PConv::Bool), P(71, "Size1", "size1"),
    P(72, "Rel Height1", "rel_height1"), P(73, "Brightness1", "brightness1"), P(74, "Speed1", "speed1"),
    P(75, "Angle1", "angle1"), P(76, "Center1 XY", "center1", PConv::PointRel),
    P(77, "Outer Color1", "outer_color1", PConv::Color), P(78, "Mid Color1", "mid_color1", PConv::Color),
    P(79, "Center Color1", "center_color1", PConv::Color), P(80, "Midpoint1", "midpoint1"),
    P(81, "Softness1", "softness1"), P(82, "Noise Amp1", "noise_amp1"), P(83, "Noise Freq1", "noise_freq1"),
    P(84, "Noise Freq Rel Y1", "noise_freq_rel_y1"), P(85, "Noise Detail1", "noise_detail1"),
    P(86, "Noise Boil Speed1", "noise_boil_speed1"), P(87, "Element2 Enable", "element2_enable", PConv::Bool),
    P(88, "Size2", "size2"), P(89, "Rel Height2", "rel_height2"), P(90, "Brightness2", "brightness2"),
    P(91, "Speed2", "speed2"), P(92, "Angle2", "angle2"), P(93, "Center2 XY", "center2", PConv::PointRel),
    P(94, "Outer Color2", "outer_color2", PConv::Color), P(95, "Mid Color2", "mid_color2", PConv::Color),
    P(96, "Center Color2", "center_color2", PConv::Color), P(97, "Midpoint2", "midpoint2"),
    P(98, "Softness2", "softness2"), P(99, "Noise Amp2", "noise_amp2"), P(100, "Noise Freq2", "noise_freq2"),
    P(101, "Noise Freq Rel Y2", "noise_freq_rel_y2"), P(102, "Noise Detail2", "noise_detail2"),
    P(103, "Noise Boil Speed2", "noise_boil_speed2"), P(104, "Element3 Enable", "element3_enable", PConv::Bool),
    P(105, "Size3", "size3"), P(106, "Rel Height3", "rel_height3"), P(107, "Brightness3", "brightness3"),
    P(108, "Speed3", "speed3"), P(109, "Angle3", "angle3"), P(110, "Center3 XY", "center3", PConv::PointRel),
    P(111, "Outer Color3", "outer_color3", PConv::Color), P(112, "Mid Color3", "mid_color3", PConv::Color),
    P(113, "Center Color3", "center_color3", PConv::Color), P(114, "Midpoint3", "midpoint3"),
    P(115, "Softness3", "softness3"), P(116, "Noise Amp3", "noise_amp3"), P(117, "Noise Freq3", "noise_freq3"),
    P(118, "Noise Freq Rel Y3", "noise_freq_rel_y3"), P(119, "Noise Detail3", "noise_detail3"),
    P(120, "Noise Boil Speed3", "noise_boil_speed3"), E(121, "Opacity", "output_opacity", kMinus1), I(0, "*"),
};
// Lote Renderizar 8 (aurora): índices medidos de cada parâmetro.
constexpr PRule kAAurora[] = {
    U(2, "Mask from Layer", 0), U(235, "Mask from Path", 0), E(1, "Effect", "mode", kMinus1),
    P(50, "Start XY", "start", PConv::PointRel), P(601, "Smooth Start Track", "smooth_start_track"),
    P(51, "Point 1 Enable", "point1_enable", PConv::Bool),
    P(52, "Control Point 1", "control_point1", PConv::PointRel), P(603, "Smooth Point1 Track", "smooth_point1_track"),
    P(53, "Point 2 Enable", "point2_enable", PConv::Bool),
    P(54, "Control Point 2", "control_point2", PConv::PointRel), P(605, "Smooth Point2 Track", "smooth_point2_track"),
    P(55, "Point 3 Enable", "point3_enable", PConv::Bool),
    P(56, "Control Point 3", "control_point3", PConv::PointRel), P(607, "Smooth Point3 Track", "smooth_point3_track"),
    P(57, "Point 4 Enable", "point4_enable", PConv::Bool),
    P(58, "Control Point 4", "control_point4", PConv::PointRel), P(609, "Smooth Point4 Track", "smooth_point4_track"),
    P(59, "End XY", "end", PConv::PointRel), P(611, "Smooth End Track", "smooth_end_track"),
    P(61, "Start Color", "start_color", PConv::Color), P(62, "End Color", "end_color", PConv::Color),
    P(63, "Color Phase", "color_phase"), P(64, "Stroke Size", "stroke_size"), P(65, "Brightness", "brightness"),
    P(66, "Softness", "softness"), P(67, "Softness Rel Y", "softness_rel_y"),
    P(68, "Swirl Complexity", "swirl_complexity"), P(69, "Swirl Magnitude", "swirl_magnitude"),
    P(70, "Magnitude Rel Y", "magnitude_rel_y"), P(71, "Swirl Frequency", "swirl_frequency"),
    P(72, "Frequency Rel Y", "frequency_rel_y"), P(73, "Swirl Speed X", "swirl_speed_x"),
    P(74, "Swirl Speed Y", "swirl_speed_y"), P(75, "Light Brightness", "light_brightness"),
    P(76, "Light Pos XY", "light_pos", PConv::PointRel), P(77, "Light Color", "light_color", PConv::Color),
    P(78, "Ambient Light", "ambient_light"), P(79, "Light Radius", "light_radius"),
    P(80, "Light Softness", "light_softness"), P(81, "Seed", "seed"), P(82, "Bg Brightness", "bg_brightness"),
    E(83, "Combine", "combine", kMinus1), P(84, "Affect Alpha", "affect_alpha"),
    E(85, "Opacity", "output_opacity", kMinus1), I(0, "*"),
};
// Lote Renderizar 9 (raio elétrico): índices medidos de cada parâmetro.
constexpr PRule kAZap[] = {
    U(2, "Matte from Layer", 0), U(235, "Matte from Path", 0), P(50, "Bolts", "bolts"),
    P(51, "Start XY", "start", PConv::PointRel), P(100, "Point 1 Enable", "point1_enable", PConv::Bool),
    P(101, "Control Point 1", "control_point1", PConv::PointRel),
    P(102, "Point 2 Enable", "point2_enable", PConv::Bool),
    P(103, "Control Point 2", "control_point2", PConv::PointRel),
    P(104, "Point 3 Enable", "point3_enable", PConv::Bool),
    P(105, "Control Point 3", "control_point3", PConv::PointRel),
    P(106, "Point 4 Enable", "point4_enable", PConv::Bool),
    P(107, "Control Point 4", "control_point4", PConv::PointRel), P(52, "End XY", "end", PConv::PointRel),
    P(53, "Vary Endpoint", "vary_endpoint"), P(54, "Bolt Width", "bolt_width"), P(55, "Vary Width", "vary_width"),
    P(56, "End Pointiness", "end_pointiness"), P(57, "Wiggle Start", "wiggle_start"),
    P(58, "Wiggle Speed", "wiggle_speed"), P(59, "Jitter Frames", "jitter_frames"), P(60, "Rand Seed", "rand_seed"),
    P(61, "Wrinkle Amp", "wrinkle_amp"), P(62, "Curve Amp", "curve_amp"), P(63, "Branchiness", "branchiness"),
    P(64, "Branch Angle", "branch_angle"), P(65, "Branch Length", "branch_length"),
    P(66, "Glow Bright", "glow_bright"), P(67, "Glow Color", "glow_color", PConv::Color),
    P(68, "Glow Width", "glow_width"), P(69, "Glow Width Red", "glow_width_red"),
    P(70, "Glow Width Grn", "glow_width_green"), P(71, "Glow Width Blue", "glow_width_blue"),
    P(72, "Affect Alpha", "affect_alpha"), P(73, "Zap Bright", "zap_bright"),
    P(74, "Zap Color", "zap_color", PConv::Color), P(75, "Start Offset", "start_offset"), P(76, "Length", "length"),
    P(77, "Bg Brightness", "bg_brightness"), E(78, "Combine", "combine", kMinus1),
    P(1110, "Atmosphere Amp", "atmosphere_amp"), P(111, "Atmosphere Freq", "atmosphere_freq"),
    P(112, "Atmosphere Detail", "atmosphere_detail"), P(113, "Atmosphere Seed", "atmosphere_seed"),
    P(114, "Atmosphere Speed", "atmosphere_speed"), E(79, "Opacity", "output_opacity", kMinus1), I(0, "*"),
};
// Lote Transições 9 (dissolver em raios elétricos): índices medidos de cada parâmetro.
constexpr PRule kADissolveZap[] = {
    U(1, "Background", 0), E(50, "Transition Dir", "transition_dir", kMinus1),
    P(51, "Auto Trans", "auto_transition", PConv::Bool, 1, -1), P(52, "Dissolve Percent", "dissolve_percent"),
    P(53, "Dissolve Speed", "dissolve_speed"), P(54, "Max Bolts", "max_bolts"),
    P(55, "Start XY", "start", PConv::PointRel), P(56, "End XY", "end", PConv::PointRel),
    P(57, "Vary Endpoint", "vary_endpoint"), P(58, "Bolt Width", "bolt_width"), P(59, "Branchiness", "branchiness"),
    P(60, "Zap Bright", "zap_bright"), P(61, "Zap Color", "zap_color", PConv::Color),
    P(62, "Zap Glow Bright", "glow_bright"), P(63, "Zap Glow Color", "glow_color", PConv::Color),
    P(64, "Zap Glow Width", "glow_width"), P(65, "Bg Glow Bright", "bg_glow_bright"),
    P(66, "Bg Glow Color", "bg_glow_color", PConv::Color), P(67, "Bg Glow Width", "bg_glow_width"),
    P(68, "Start Offset", "start_offset"), P(69, "Length", "length"), P(70, "Rand Seed", "rand_seed"),
    P(71, "Affect Alpha", "affect_alpha"), I(0, "*"),
};
// Lote Renderizar 10 (luzes desfocadas): índices medidos de cada parâmetro.
constexpr PRule kABokehLights[] = {
    U(1, "Matte from Layer", 0), U(235, "Matte from Path", 0), P(50, "Brightness", "brightness"),
    P(51, "Color", "color", PConv::Color), P(52, "Vary Hue", "vary_hue"), P(53, "Vary Saturation", "vary_saturation"),
    P(54, "Vary Brightness", "vary_brightness"), P(55, "Size", "size"), P(56, "Rel Height", "rel_height"),
    P(57, "Vary Size", "vary_size"), P(58, "Softness", "softness"), P(59, "Lights", "lights"),
    P(60, "Drift Speed", "drift_speed"), P(61, "Drift Distance", "drift_distance"),
    P(62, "Drift Size Speed", "drift_size_speed"), P(63, "Drift Size Distance", "drift_size_distance"),
    P(64, "Drift Smoothness", "drift_smoothness"), P(65, "Shift Speed X", "shift_speed_x"),
    P(66, "Shift Speed Y", "shift_speed_y"), P(67, "Shift Start X", "shift_start_x"),
    P(68, "Shift Start Y", "shift_start_y"), P(69, "Use Source Color", "use_source_color"),
    P(70, "Smooth Source Color", "smooth_source_color"), E(71, "Shape", "shape", kMinus1),
    P(72, "Roundness", "roundness"), P(73, "Rotate", "rotate"), P(74, "Bokeh", "bokeh"),
    P(75, "Lens Noise", "lens_noise"), P(76, "Noise Freq", "noise_freq"),
    P(77, "Noise Freq Rel X", "noise_freq_rel_x"), P(78, "Chroma Distort", "chroma_distort"),
    P(79, "Color Fringing", "color_fringing"), P(80, "Flicker Amp", "flicker_amp"),
    P(81, "Flicker Speed", "flicker_speed"), P(82, "Flicker Randomness", "flicker_randomness"), P(83, "Seed", "seed"),
    E(84, "Combine", "combine", kMinus1), P(85, "Affect Alpha", "affect_alpha"),
    E(89, "Opacity", "output_opacity", kMinus1), I(0, "*"),
};
// Lote Renderizar 11 (faíscas): índices medidos de cada parâmetro.
constexpr PRule kASparkles[] = {
    U(1, "Matte from Layer", 0), U(235, "Matte from Path", 0), P(50, "Frequency", "frequency"),
    P(51, "Density", "density"), P(52, "Seed", "seed"), P(53, "Brightness", "brightness"),
    P(54, "Color", "color", PConv::Color), P(55, "Brightness X", "brightness_x"),
    P(56, "Brightness Y", "brightness_y"), P(57, "Brightness Diag1", "brightness_diag1"),
    P(58, "Brightness Diag2", "brightness_diag2"), P(59, "Size", "size"), P(60, "Size X", "size_x"),
    P(61, "Size Y", "size_y"), P(62, "Size Diag1", "size_diag1"), P(63, "Size Diag2", "size_diag2"),
    P(64, "Size Red", "size_red"), P(65, "Size Green", "size_green"), P(66, "Size Blue", "size_blue"),
    P(67, "Shift Start", "shift_start", PConv::PointRel), P(68, "Shift Speed X", "shift_speed_x"),
    P(69, "Shift Speed Y", "shift_speed_y"), P(70, "Sparkle Speed X", "sparkle_speed_x"),
    P(71, "Sparkle Speed Y", "sparkle_speed_y"), P(72, "Affect Alpha", "affect_alpha"),
    P(73, "Bg Brightness", "bg_brightness"), P(74, "Smooth Anim", "smooth_anim", PConv::Bool),
    E(76, "Opacity", "output_opacity", kMinus1), P(101, "Swap Diagonals", "swap_diagonals", PConv::Bool), I(0, "*"),
};
// Lote Renderizar 12 (faíscas coloridas): índices medidos de cada parâmetro.
constexpr PRule kASparklesColor[] = {
    U(1, "Matte from Layer", 0), U(235, "Matte from Path", 0), P(50, "Frequency", "frequency"),
    P(51, "Density", "density"), P(52, "Seed", "seed"), P(53, "Brightness", "brightness"),
    P(54, "Color", "color", PConv::Color), P(55, "Color Variation", "color_variation"),
    P(56, "Brightness X", "brightness_x"), P(57, "Brightness Y", "brightness_y"),
    P(58, "Brightness Diag1", "brightness_diag1"), P(59, "Brightness Diag2", "brightness_diag2"),
    P(60, "Size", "size"), P(61, "Size X", "size_x"), P(62, "Size Y", "size_y"), P(63, "Size Diag1", "size_diag1"),
    P(64, "Size Diag2", "size_diag2"), P(65, "Size Red", "size_red"), P(66, "Size Green", "size_green"),
    P(67, "Size Blue", "size_blue"), P(68, "Shift Start", "shift_start", PConv::PointRel),
    P(69, "Shift Speed X", "shift_speed_x"), P(70, "Shift Speed Y", "shift_speed_y"),
    P(71, "Sparkle Speed X", "sparkle_speed_x"), P(72, "Sparkle Speed Y", "sparkle_speed_y"),
    P(73, "Affect Alpha", "affect_alpha"), P(74, "Bg Brightness", "bg_brightness"),
    P(75, "Smooth Anim", "smooth_anim", PConv::Bool), E(77, "Opacity", "output_opacity", kMinus1),
    P(101, "Swap Diagonals", "swap_diagonals", PConv::Bool), I(0, "*"),
};
// 1.2.6: tom, pintura e recorte. Índices e unidades conferidos nos presets
// instalados do AE 2026 (opacidade, dureza, comprimento e curvas em fração).
constexpr i8 kRadioProfile[] = {-1, 0, 1, 1, 1, 2, 2, 3};         // Square, Triangle, Sawtooth Out/In, Gaussian, Bell, Sine
constexpr i8 kVegasChannel[] = {-1, 1, 2, 3, 4, 0, -1, -1, -1, -1}; // Intensity, R, G, B, Alpha, Hue, Lightness, Saturation, Value
constexpr i8 kVegasBlend[] = {-1, 1, 0, 2, 3};                    // Transparent, Over, Under, Stencil
constexpr PRule kAutoTone[] = {
    U(1, "Temporal Smoothing (seconds)", 0), U(2, "Scene Detect", 0),
    P(3, "Black Clip", "black_clip"), P(4, "White Clip", "white_clip"), P(5, "Blend With Original", "blend"),
};
constexpr PRule kAutoColorTone[] = {
    U(1, "Temporal Smoothing (seconds)", 0), U(2, "Scene Detect", 0),
    P(3, "Black Clip", "black_clip"), P(4, "White Clip", "white_clip"),
    P(5, "Snap Neutral Midtones", "snap_neutral", PConv::Bool), P(6, "Blend With Original", "blend"),
};
constexpr PRule kEqualizeTone[] = {E(1, "Equalize", "equalize", kMinus1), I(2, "Amount to Equalize")};
constexpr PRule kToneBalance[] = {
    P(1, "Shadow Red Balance", "shadow_red"), P(2, "Shadow Green Balance", "shadow_green"), P(3, "Shadow Blue Balance", "shadow_blue"),
    P(4, "Midtone Red Balance", "midtone_red"), P(5, "Midtone Green Balance", "midtone_green"), P(6, "Midtone Blue Balance", "midtone_blue"),
    P(7, "Highlight Red Balance", "highlight_red"), P(8, "Highlight Green Balance", "highlight_green"), P(9, "Highlight Blue Balance", "highlight_blue"),
    P(10, "Preserve Luminosity", "preserve_luminosity", PConv::Bool),
};
constexpr PRule kSpillAdvanced[] = {
    E(1, "Method", "method", kTwoChoice), P(1001, "Suppression", "suppression"), P(3, "Key Color", "key_color", PConv::Color),
    P(4, "Tolerance", "tolerance"), P(5, "Desaturate", "desaturate"), P(6, "Spill Range", "spill_range"),
    P(7, "Spill Color Correction", "color_correction"), P(8, "Luma Correction", "luma_correction"),
};
constexpr PRule kCompoundBlur[] = {
    U(1, "Blur Layer", 0), P(2, "Maximum Blur", "maximum"), P(3, "Stretch Map to Fit", "stretch", PConv::Bool),
    P(4, "Invert Blur", "invert", PConv::Bool),
};
constexpr PRule kDustScratches[] = {
    P(1, "Radius", "radius"), P(2, "Threshold", "threshold"), P(3, "Operate on Alpha channel", "operate_on_alpha", PConv::Bool),
};
constexpr PRule kMedianLegacy[] = {
    P(1, "Radius", "radius_x"), P(1, "Radius", "radius_y"), U(2, "Operate On Alpha Channel", 0),
};
constexpr PRule kSetMatte3[] = {
    U(1, "Take Matte From Layer", 0), E(2, "Use For Matte", "channel", kMinus1), P(3, "Invert Matte", "invert", PConv::Bool),
    P(4, "Stretch Matte to Fit", "stretch", PConv::Bool), P(5, "Composite Matte with Original", "composite", PConv::Bool),
    P(6, "Premultiply Matte Layer", "premultiply", PConv::Bool),
};
constexpr PRule kRadioWaves[] = {
    P(4, "Producer Point", "producer", PConv::PointRel), E(6, "Parameters are set at", "set_at", kTwoChoice), I(64, "Render Quality"),
    U(2, "Wave Type", 1), P(8, "Sides", "sides"), I(10, "Curve Size"), P(12, "Curvyness", "curve", PConv::Same, 100),
    P(14, "Star", "star", PConv::Bool), P(16, "Star Depth", "star_depth", PConv::Same, 100),
    P(34, "Frequency", "frequency"), P(36, "Expansion", "expansion", PConv::Same, 40), P(38, "Orientation", "orientation"),
    P(42, "Direction", "direction"), P(40, "Velocity", "velocity", PConv::Same, 40), P(44, "Spin", "spin"),
    P(56, "Lifespan (sec)", "lifespan"), U(62, "Reflection", 0), E(48, "Profile", "profile", kRadioProfile),
    P(46, "Color", "color", PConv::Color), P(54, "Opacity", "opacity", PConv::Same, 100), P(58, "Fade-in Time", "fade_in"),
    P(60, "Fade-out Time", "fade_out"), P(50, "Start Width", "start_width"), P(52, "End Width", "end_width"),
};
constexpr PRule kScribble[] = {
    I(64, "Scribble"), I(2, "Mask"), U(50, "Fill Type", 1), P(6, "Color", "color", PConv::Color),
    P(24, "Opacity", "opacity", PConv::Same, 100), P(10, "Angle", "angle"), P(8, "Stroke Width", "stroke_width"),
    P(12, "Curviness", "curviness", PConv::Same, 100), P(66, "Curviness Variation", "curviness_variation", PConv::Same, 100),
    P(60, "Spacing", "spacing"), I(62, "Spacing Variation"), P(38, "Path Overlap", "path_overlap"),
    P(40, "Path Overlap Variation", "path_overlap_variation"), P(30, "Start", "start"), P(32, "End", "end"),
    I(28, "Fill Paths Sequentially"), E(48, "Wiggle Type", "wiggle_type", kMinus1), P(44, "Wiggles/Second", "wiggles_per_second"),
    P(46, "Random Seed", "seed"), E(26, "Composite", "composite", kMinus1),
};
constexpr PRule kWriteOn[] = {
    P(1, "Brush Position", "brush_position", PConv::PointRel), P(2, "Color", "color", PConv::Color), P(3, "Brush Size", "brush_size"),
    P(4, "Brush Hardness", "brush_hardness", PConv::Same, 100), P(5, "Brush Opacity", "brush_opacity", PConv::Same, 100),
    P(6, "Stroke Length (secs)", "stroke_length"), P(7, "Brush Spacing (secs)", "brush_spacing"),
    E(8, "Paint Time Properties", "paint_time", kMinus1), E(9, "Brush Time Properties", "brush_time", kMinus1),
    E(10, "Paint Style", "paint_style", kMinus1),
};
constexpr PRule kPathStroke[] = {
    U(1, "Path", 0), P(10, "All Masks", "all_masks", PConv::Bool), I(11, "Stroke Sequentially"), P(2, "Color", "color", PConv::Color),
    P(3, "Brush Size", "brush_size"), P(4, "Brush Hardness", "brush_hardness", PConv::Same, 100), P(5, "Opacity", "opacity", PConv::Same, 100),
    P(8, "Start", "start"), P(9, "End", "end"), P(6, "Spacing", "spacing"), E(7, "Paint Style", "paint_style", kMinus1),
};
constexpr PRule kContourLights[] = {
    U(52, "Stroke", 1), U(2, "Input Layer", 0), P(4, "Invert Input", "invert", PConv::Bool), P(6, "If Layer Sizes Differ", "stretch", PConv::Bool, 1, -1),
    E(10, "Channel", "channel", kVegasChannel), P(12, "Threshold", "threshold", PConv::Same, 100.0 / 255.0), P(14, "Pre-Blur", "pre_blur"),
    I(16, "Tolerance"), U(44, "Render", 1), I(46, "Selected Contour"), E(48, "Shorter Contours Have", "shorter", kTwoChoice), I(50, "Path"),
    P(28, "Segments", "segments"), P(24, "Length", "length", PConv::Same, 100), E(26, "Segment Distribution", "distribution", kTwoChoice),
    P(30, "Rotation", "rotation"), P(32, "Random Phase", "random_phase", PConv::Bool), P(34, "Random Seed", "seed"),
    E(8, "Blend Mode", "blend_mode", kVegasBlend), P(18, "Color", "color", PConv::Color), P(20, "Width", "width"),
    P(22, "Hardness", "hardness", PConv::Same, 100), P(36, "Start Opacity", "start_opacity", PConv::Same, 100),
    P(38, "Mid-point Opacity", "mid_opacity", PConv::Same, 100), P(40, "Mid-point Position", "mid_position", PConv::Same, 100),
    P(42, "End Opacity", "end_opacity", PConv::Same, 100),
};
#define RULE(ae, name, key, params) ERule{ae, name, key, params, static_cast<u32>(std::size(params)), nullptr, nullptr, 0, nullptr}
#define RULEX(ae, name, key, params, reason, fixed, nfixed, post) \
    ERule{ae, name, key, params, static_cast<u32>(std::size(params)), reason, fixed, nfixed, post}
#define NONE(ae, name, reason) ERule{ae, name, nullptr, nullptr, 0, reason, nullptr, 0, nullptr}
#define NAMED_RULE(ae, name, key, params, reason, fixed, nfixed) \
    ERule{ae, name, key, params, static_cast<u32>(std::size(params)), reason, fixed, nfixed, nullptr, true}
#define SAPPHIRE(ae, key) RULEX(ae, ae, key, kApprox, "parâmetros aproximados: o que o Aurea não lê do plugin ficou no padrão do Aurea", nullptr, 0, nullptr)

const ERule kRules[] = {
    // Controles de expressão
    RULE("ADBE Slider Control", "Slider Control", effect_keys::kSliderControl, kSlider),
    RULE("ADBE Angle Control", "Angle Control", effect_keys::kAngleControl, kAngle),
    RULE("ADBE Checkbox Control", "Checkbox Control", effect_keys::kCheckboxControl, kCheckbox),
    RULE("ADBE Color Control", "Color Control", effect_keys::kColorControl, kColor),
    RULE("ADBE Point Control", "Point Control", effect_keys::kPointControl, kPoint),
    RULE("ADBE Dropdown Control", "Dropdown Menu Control", effect_keys::kDropdownControl, kDropdown),
    RULE("ADBE Layer Control", "Layer Control", effect_keys::kLayerControl, kLayerControl),
    RULE("ADBE Point3D Control", "3D Point Control", effect_keys::kPoint3DControl, kPoint3D),
    // Transformar e geradores
    RULEX("ADBE Geometry2", "Transform", effect_keys::kTransform, kGeometry2, nullptr, nullptr, 0, post_geometry2),
    RULEX("ADBE Fractal Noise", "Fractal Noise", effect_keys::kFractalNoise, kFractalNoise,
          "escala do ruído convertida pela escala base do Aurea (inferido)", nullptr, 0, nullptr),
    RULE("ADBE Ramp", "Gradient Ramp", effect_keys::kGradientRamp, kRamp),
    RULE("ADBE 4ColorGradient", "4-Color Gradient", effect_keys::kFourColorGradient, kFourColor),
    // Cor
    RULE("ADBE Tritone", "Tritone", "aurea.color.gradient_map", kTritone),
    RULE("CC Toner", "CC Toner", "aurea.color.gradient_map", kToner),
    RULE("ADBE Easy Levels2", "Levels", effect_keys::kLevels, kLevels),
    RULE("ADBE Exposure2", "Exposure", effect_keys::kExposure, kAeExposure),
    RULE("ADBE Black&White", "Black & White", "aurea.color.black_white", kAeBlackWhite),
    RULEX("ADBE Vibrance", "Vibrance", effect_keys::kColorGrade, kAeVibrance,
          "vibração e saturação usam a correção de cor nativa", nullptr, 0, nullptr),
    RULEX("BCC3Hue-Sat-Lightness", "BCC Hue-Sat-Lightness", effect_keys::kColorBalanceHls, kBccHls,
          "matiz, saturação e luminosidade entram; opções de espaço de cor e recortes do plugin precisam de revisão",
          nullptr, 0, nullptr),
    RULE("ADBE Tint", "Tint", effect_keys::kTint, kTint),
    RULE("ADBE Fill", "Fill", effect_keys::kFill, kFill),
    RULE("ADBE Invert", "Invert", effect_keys::kInvert, kInvert),
    RULE("ADBE HUE SATURATION", "Hue/Saturation", effect_keys::kHueSaturation, kHueSaturation),
    RULE("ADBE Color Balance (HLS)", "Color Balance (HLS)", effect_keys::kColorBalanceHls, kBalanceHls),
    RULEX("APC Colorama", "Colorama", effect_keys::kColorama, kColorama,
          "o ciclo de cores do AE não é lido: o Aurea usa o arco-íris padrão", nullptr, 0, nullptr),
    RULE("ADBE Posterize", "Posterize", "aurea.color.posterize", kPosterize),
    RULE("ADBE Threshold2", "Threshold", "aurea.color.threshold", kThreshold),
    RULE("ADBE CHANNEL MIXER", "Channel Mixer", effect_keys::kColorMatrix, kChannelMixer),
    RULEX("ADBE Shift Channels", "Shift Channels", effect_keys::kColorMatrix, kShiftChannels, nullptr, nullptr, 0,
          post_shift_channels),
    RULE("ADBE Brightness & Contrast 2", "Brightness & Contrast", effect_keys::kBrightnessContrast, kBrightnessContrast),
    RULEX("BCC3Brightness-Contrast", "BCC Brightness-Contrast", effect_keys::kBrightnessContrast, kBccBrightnessContrast,
          "brilho e contraste convertidos; a máscara e os controles secundários do BCC não foram convertidos", nullptr, 0, nullptr),
    // Desfoque
    RULE("ADBE Gaussian Blur 2", "Gaussian Blur", effect_keys::kGaussianBlur, kGaussian),
    RULE("ADBE Gaussian Blur", "Gaussian Blur (Legacy)", effect_keys::kGaussianBlur, kGaussian),
    RULE("ADBE Fast Blur", "Fast Blur (Legacy)", "aurea.blur.fast_blur_reference", kFastBlurReference),
    RULE("ADBE Sharpen", "Sharpen", effect_keys::kSharpenReference, kSharpen),
    RULEX("BCC3Unsharp Mask", "BCC Unsharp Mask", effect_keys::kUnsharp, kBccUnsharp,
          "o ganho e o raio entram na máscara de nitidez nativa; o filtro e a seleção de pixels do plugin diferem",
          nullptr, 0, nullptr),
    RULE("ADBE Box Blur2", "Fast Box Blur", effect_keys::kBoxBlur, kBoxBlur),
    RULE("ADBE Motion Blur", "Directional Blur", effect_keys::kDirectionalBlur, kDirectionalBlur),
    RULE("ADBE Radial Blur", "Radial Blur", "aurea.blur.radial_blur_reference", kRadialBlurReference),
    NAMED_RULE("ADBE Roto Brush & Refine Edge", "Roto Brush & Refine Edge", effect_keys::kRotobrush,
               kRotoBrush, "Pinte o quadro-base no Aurea. Os traços e o cache do After Effects precisam ser refeitos.", nullptr, 0),
    RULE("ADBE Upscale", "Detail-preserving Upscale", "aurea.distort.upscale_reference", kUpscaleReference),
    RULE("Videocopilot Twitch", "Twitch", "aurea.motion.twitch_reference", kTwitchReference),
    RULE("CC Radial Fast Blur", "CC Radial Fast Blur", effect_keys::kZoomBlur, kRadialFastBlur),
    // Luz e estilo
    RULEX("ADBE Glo2", "Glow", effect_keys::kGlow, kGlow, nullptr, nullptr, 0, post_glow),
    RULEX("PEDG", "Deep Glow", effect_keys::kDeepGlow, kDeepGlow, nullptr, kDeepGlowFixed, 1, nullptr),
    RULE("ADBE Drop Shadow", "Drop Shadow", "aurea.stylize.drop_shadow_reference", kDropShadow),
    RULE("ADBE Bevel Alpha", "Bevel Alpha", "aurea.stylize.bevel_alpha", kBevelAlpha),
    RULEX("ADBE Mosaic", "Mosaic", effect_keys::kMosaic, kMosaic, nullptr, nullptr, 0, post_mosaic),
    RULE("ADBE Minimax", "Minimax", effect_keys::kMinimax, kMinimax),
    RULE("ADBE Noise2", "Noise", effect_keys::kGrain, kNoise),
    RULE("ADBE Find Edges", "Find Edges", effect_keys::kFindEdgesReference, kFindEdges),
    RULE("ADBE Tile", "Motion Tile", effect_keys::kMotionTile, kMotionTile),
    RULE("CS Vignette", "CC Vignette", effect_keys::kVignette, kVignette),
    RULEX("S_Rays", "Rays", effect_keys::kRays, kSapphireRays,
          "raios de luz nativos; o perfil luminoso e a dispersão espectral diferem", nullptr, 0, nullptr),
    // Distorção
    RULE("ADBE Wave Warp", "Wave Warp", effect_keys::kWaveWarpReference, kWaveWarp),
    RULE("ADBE Turbulent Displace", "Turbulent Displace", "aurea.distort.turbulent_displace_reference", kTurbulentDisplace),
    RULEX("ADBE Ripple", "Ripple", effect_keys::kRipple, kRipple, "o Aurea ondula a camada inteira (sem o raio do AE)", nullptr, 0,
          nullptr),
    RULEX("ADBE Bulge", "Bulge", effect_keys::kBulge, kBulge, "raio e altura do bojo convertidos por aproximação", nullptr, 0,
          nullptr),
    RULEX("ADBE Spherize", "Spherize", effect_keys::kWarp, kSpherize, nullptr, kSpherizeFixed, 1, nullptr),
    RULE("CC Power Pin", "CC Power Pin", effect_keys::kCornerPin, kPowerPin),
    RULE("ADBE Offset", "Offset", "aurea.transform.offset", kOffset),
    RULEX("S_Shake", "Shake", effect_keys::kShake, kSapphireShake,
          "amplitudes e frequência entram; a trajetória de ruído do Aurea difere", nullptr, 0, nullptr),
    // Transições
    RULE("ADBE Linear Wipe", "Linear Wipe", effect_keys::kLinearWipe, kLinearWipe),
    RULE("CC Jaws", "CC Jaws", effect_keys::kJaws, kJaws),
    RULE("ADBE Radial Wipe", "Radial Wipe", "aurea.transition.radial_wipe_reference", kRadialWipe),
    RULE("ADBE Block Dissolve", "Block Dissolve", "aurea.transition.block_dissolve_reference", kBlockDissolve),
    RULEX("ADBE Venetian Blinds", "Venetian Blinds", effect_keys::kVenetianBlinds, kVenetian,
          "largura das faixas convertida em quantidade de faixas", nullptr, 0, nullptr),
    // Tempo
    RULE("ADBE Posterize Time", "Posterize Time", "aurea.time.posterize_reference", kPosterizeTime),
    RULE("ADBE Time Displacement", "Time Displacement", "aurea.time.time_displacement_reference", kTimeDisplacementReference),
    RULE("ADBE Echo", "Echo", effect_keys::kEchoTrail, kEcho),
    RULEX("S_RandomEdits", "Random Edits", effect_keys::kRandomEdits, kSapphireRandomEdits,
          "duração dos cortes arredondada em quadros; a ordem sorteada pelo Aurea difere", nullptr, 0, nullptr),
    RULEX("ADBE OFMotionBlur", "Pixel Motion Blur", effect_keys::kVectorMotionBlur, kPixelMotionBlur,
          "desfoque pelo movimento dos pixels do Aurea (fluxo óptico próprio)", nullptr, 0, nullptr),
    // Chave
    RULEX("Keylight 906", "Keylight (1.2)", effect_keys::kChromaKey, kKeylight,
          "Keylight: só a cor da tela entra; o resto é a chave de croma do Aurea", nullptr, 0, nullptr),
    RULEX("BCC3Linear Luma Key", "BCC Linear Luma Key", effect_keys::kLumaKey, kBccLinearLumaKey,
          "limiar convertido para a chave de luma do Aurea; confira o tipo de recorte", kBccLinearLumaDefaults,
          std::size(kBccLinearLumaDefaults), nullptr),
    // Áudio
    RULE("ADBE Aud Tone", "Tone", "aurea.audio.tone", kTone),
    RULE("ADBE Aud Reverb", "Reverb", "aurea.audio.room_reverb", kReverb),

    // AE 2026: efeitos novos do Aurea (AeEffects2026*.cpp) e os da 0.4.6.
    RULE("ADBE Leave Color", "Leave Color", "aurea.color.leave_color", kLeaveColor),
    RULE("ADBE Circle", "Circle", "aurea.generate.circle", kCircle),
    RULE("ADBE Color Emboss", "Color Emboss", "aurea.stylize.color_emboss", kColorEmboss),
    RULE("ADBE Noise Alpha2", "Noise Alpha", "aurea.stylize.noise_alpha", kNoiseAlpha),
    RULE("ADBE Remove Color Matting", "Remove Color Matting", "aurea.color.remove_color_matting", kRemoveColorMatting),
    RULEX("ADBE Magnify", "Magnify", "aurea.distort.magnify", kMagnify,
          "lupa redonda do Aurea: tamanho vira raio em % da altura (forma, ligação e escala do AE ficam de fora)",
          nullptr, 0, nullptr),
    RULE("ADBE Polar Coordinates", "Polar Coordinates", "aurea.distort.polar_coordinates", kPolarCoordinates),
    RULEX("ADBE Roughen Edges", "Roughen Edges", "aurea.stylize.roughen_edges", kRoughenEdges,
          "bordas ásperas do Aurea: tipo de borda, influência fractal e escala do AE não são lidos", nullptr, 0, nullptr),
    RULEX("ADBE Lightning 2", "Advanced Lightning", "aurea.generate.lightning", kAdvancedLightning,
          "raio do Aurea: origem, direção, raios do núcleo e do brilho e a cor do brilho", nullptr, 0, nullptr),
    RULEX("ADBE Cell Pattern", "Cell Pattern", "aurea.generate.voronoi_cells", kCellPattern,
          "células do Aurea: tamanho e evolução; o estilo do AE não é lido", nullptr, 0, nullptr),
    RULEX("ADBE Twirl", "Twirl", "aurea.distort.swirl", kTwirl, "parâmetros pela ordem da documentação do AE (sem preset para conferir os números)", nullptr, 0, nullptr),
    RULEX("ADBE Emboss", "Emboss", "aurea.stylize.emboss", kEmboss, "parâmetros pela ordem da documentação do AE (sem preset para conferir os números)", nullptr, 0, nullptr),
    RULEX("ADBE Unmult", "Unmult", "aurea.key.unmult", kUnmult, "parâmetros pela ordem da documentação do AE (sem preset para conferir os números)", nullptr, 0, nullptr),
    RULEX("ADBE Change Color", "Change Color", "aurea.color.change_color", kChangeColor, "parâmetros pela ordem da documentação do AE (sem preset para conferir os números)", nullptr, 0, nullptr),
    RULEX("ADBE Change To Color", "Change to Color", "aurea.color.change_to_color", kChangeToColor, "parâmetros pela ordem da documentação do AE (sem preset para conferir os números)", nullptr, 0, nullptr),
    RULEX("ADBE Alpha Levels2", "Alpha Levels", "aurea.color.alpha_levels", kAlphaLevels, "parâmetros pela ordem da documentação do AE (sem preset para conferir os números)", nullptr, 0, nullptr),
    RULEX("ADBE Arithmetic", "Arithmetic", "aurea.color.arithmetic", kArithmetic, "parâmetros pela ordem da documentação do AE (sem preset para conferir os números)", nullptr, 0, nullptr),
    RULEX("ADBE Bilateral", "Bilateral Blur", "aurea.blur.bilateral", kBilateral, "parâmetros pela ordem da documentação do AE (sem preset para conferir os números)", nullptr, 0, nullptr),
    RULEX("ADBE Smart Blur", "Smart Blur", "aurea.blur.smart", kSmartBlur, "parâmetros pela ordem da documentação do AE (sem preset para conferir os números)", nullptr, 0, nullptr),
    RULEX("ADBE Brush Strokes", "Brush Strokes", "aurea.stylize.brush_strokes", kBrushStrokes, "parâmetros pela ordem da documentação do AE (sem preset para conferir os números)", nullptr, 0, nullptr),
    RULE("ADBE Radial Shadow", "Radial Shadow", "aurea.stylize.radial_shadow_reference", kRadialShadowReference),
    RULE("PEMUEXTRUDE", "Extrude", "aurea.generate.extrude_reference", kExtrudeReference),
    RULEX("ADBE DEPTH FIELD", "Depth of Field", "aurea.ai.depth_field_reference", kDepthFieldReference,
          "a profundidade vem da IA do Aurea, não do canal 3D do render", nullptr, 0, nullptr),
    RULE("ADBE SCHMEAR", "Smear", "aurea.distort.smear_mask_reference", kSmearReference),
    RULE("CSpice Glitchify", "Glitchify", "aurea.glitch.glitchify_reference", kGlitchifyReference),
    RULEX("ADBE Bevel Edges", "Bevel Edges", "aurea.stylize.bevel_edges", kBevelEdges, "parâmetros pela ordem da documentação do AE (sem preset para conferir os números)", nullptr, 0, nullptr),
    RULEX("ADBE ELLIPSE", "Ellipse", "aurea.generate.ellipse", kEllipse, "parâmetros pela ordem da documentação do AE (sem preset para conferir os números)", nullptr, 0, nullptr),
    RULEX("ADBE Eyedropper Fill", "Eyedropper Fill", "aurea.generate.eyedropper_fill", kEyedropperFill, "parâmetros pela ordem da documentação do AE (sem preset para conferir os números)", nullptr, 0,
          nullptr),
    RULEX("ADBE Strobe", "Strobe Light", "aurea.stylize.strobe_light", kStrobe, "parâmetros pela ordem da documentação do AE (sem preset para conferir os números)", nullptr, 0, nullptr),
    RULEX("ADBE Noise HLS2", "Noise HLS", "aurea.stylize.noise_hls", kNoiseHls, "parâmetros pela ordem da documentação do AE (sem preset para conferir os números)", nullptr, 0, nullptr),
    RULEX("ADBE Noise HLS Auto2", "Noise HLS Auto", "aurea.stylize.noise_hls_auto", kNoiseHlsAuto, "parâmetros pela ordem da documentação do AE (sem preset para conferir os números)", nullptr, 0,
          nullptr),
    RULEX("ADBE Blend", "Blend", "aurea.color.blend_layers", kBlend,
          "a camada de mesclagem do AE não é lida: escolha a camada no Aurea", nullptr, 0, nullptr),
    RULEX("ADBE Difference Matte2", "Difference Matte", "aurea.key.difference_matte", kDifferenceMatte,
          "a camada de diferença do AE não é lida: escolha a camada no Aurea", nullptr, 0, nullptr),
    RULEX("ADBE Color Range", "Color Range", "aurea.key.color_range", kColorRange, "parâmetros pela ordem da documentação do AE (sem preset para conferir os números)", nullptr, 0, nullptr),
    RULEX("ADBE DEPTH MATTE", "Depth Matte", "aurea.ai.depth_matte", kDepthMatte,
          "a profundidade vem da IA do Aurea, não do canal 3D do render", nullptr, 0, nullptr),
    RULEX("ADBE FOG_3D", "Fog 3D", "aurea.ai.fog_3d", kFog3D, "a profundidade vem da IA do Aurea, não do canal 3D do render",
          nullptr, 0, nullptr),
    RULEX("ADBE Aud BT", "Bass & Treble", "aurea.audio.bass_treble", kBassTreble, "parâmetros pela ordem da documentação do AE (sem preset para conferir os números)", nullptr, 0, nullptr),
    RULEX("ADBE WRPMESH", "Warp", "aurea.distort.warp_styles", kWarp, "parâmetros pela ordem da documentação do AE (sem preset para conferir os números)", nullptr, 0, nullptr),
    RULEX("CC Grid Wipe", "CC Grid Wipe", "aurea.transition.grid_wipe", kGridWipe, "parâmetros pela ordem da documentação do AE (sem preset para conferir os números)", nullptr, 0, nullptr),
    RULEX("CC Light Wipe", "CC Light Wipe", "aurea.transition.light_wipe", kLightWipe, "parâmetros pela ordem da documentação do AE (sem preset para conferir os números)", nullptr, 0, nullptr),
    RULEX("CC Line Sweep", "CC Line Sweep", "aurea.transition.line_sweep", kLineSweep, "parâmetros pela ordem da documentação do AE (sem preset para conferir os números)", nullptr, 0, nullptr),
    RULEX("CC Rain", "CC Rain", "aurea.generate.rain", kRain, "parâmetros pela ordem da documentação do AE (sem preset para conferir os números)", nullptr, 0, nullptr),
    RULEX("CC Snow", "CC Snow", "aurea.generate.snow", kSnow, "parâmetros pela ordem da documentação do AE (sem preset para conferir os números)", nullptr, 0, nullptr),
    RULEX("CC Cross Blur", "CC Cross Blur", "aurea.blur.cross", kCrossBlur, "parâmetros pela ordem da documentação do AE (sem preset para conferir os números)", nullptr, 0, nullptr),
    RULEX("CC Simple Wire Removal", "CC Simple Wire Removal", "aurea.key.simple_wire_removal", kWireRemoval, "parâmetros pela ordem da documentação do AE (sem preset para conferir os números)",
          nullptr, 0, nullptr),
    RULEX("ADBE PSL Inner Shadow", "Photoshop Inner Shadow", "aurea.stylize.inner_shadow", kInnerShadow, "parâmetros pela ordem da documentação do AE (sem preset para conferir os números)", nullptr, 0,
          nullptr),

    // Segunda leva do lote "AE 2026" (AeEffects2026Extra.cpp).
    RULEX("ADBE Channel Combiner", "Channel Combiner", "aurea.color.channel_combiner", kChannelCombiner,
          "a segunda camada do AE não é lida; os destinos \"só o canal\" viram o próprio canal", nullptr, 0, nullptr),
    RULEX("ADBE Broadcast Colors", "Broadcast Colors", "aurea.color.broadcast_colors", kBroadcastColors, "parâmetros pela ordem da documentação do AE (sem preset para conferir os números)", nullptr, 0, nullptr),
    RULEX("ADBE Compound Arithmetic", "Compound Arithmetic", "aurea.color.compound_arithmetic", kCompoundArithmetic,
          "a segunda camada do AE não é lida: escolha a camada no Aurea", nullptr, 0, nullptr),
    RULEX("ADBE 3D Glasses2", "3D Glasses", "aurea.stylize.glasses_3d", kGlasses3D,
          "a camada é a vista esquerda; a direita do AE não é lida (escolha no Aurea); unidades em px", nullptr, 0, nullptr),
    RULEX("CC Glass Wipe", "CC Glass Wipe", "aurea.transition.glass_wipe", kGlassWipe,
          "as camadas do AE não são lidas: escolha a revelada e a do gradiente no Aurea", nullptr, 0, nullptr),
    RULEX("CC WarpoMatic", "CC WarpoMatic", "aurea.transition.warpomatic", kWarpoMatic,
          "a camada a revelar do AE não é lida: escolha no Aurea", nullptr, 0, nullptr),
    RULEX("CC Environment", "CC Environment", "aurea.stylize.environment", kEnvironment,
          "a camada de ambiente do AE não é lida: escolha no Aurea", nullptr, 0, nullptr),
    RULEX("CC Threads", "CC Threads", "aurea.stylize.threads", kThreads, "parâmetros pela ordem da documentação do AE (sem preset para conferir os números)", nullptr, 0, nullptr),
    RULEX("CC Color Neutralizer", "CC Color Neutralizer", "aurea.color.color_neutralizer", kColorNeutralizer, "parâmetros pela ordem da documentação do AE (sem preset para conferir os números)", nullptr, 0,
          nullptr),
    RULEX("CC Overbrights", "CC Overbrights", "aurea.color.overbrights", kOverbrights,
          "o canal do AE não é lido (sem a lista do menu): fica RGB", nullptr, 0, nullptr),
    RULEX("ADBE Aud Distortion", "Distortion", "aurea.audio.distortion", kAudDistortion,
          "curvas do Aurea com os nomes do AE; índices dos grupos pela ordem do .aex (sem preset para conferir)", nullptr, 0, nullptr),
    RULEX("ADBE Aud Gate", "Gate", "aurea.audio.gate", kAudGate, "parâmetros pela ordem da documentação do AE (sem preset para conferir os números)", nullptr, 0, nullptr),

    // 1.0.8: plugins e efeitos que antes ficavam "sem equivalente".
    RULEX("ADBE Unsharp Mask", "Unsharp Mask", effect_keys::kUnsharp, kAeUnsharp,
          "parâmetros pela ordem da documentação do AE (sem preset para conferir os números)", nullptr, 0, nullptr),
    RULEX("ADBE Unsharp Mask2", "Unsharp Mask", effect_keys::kUnsharp, kAeUnsharp,
          "parâmetros pela ordem da documentação do AE (sem preset para conferir os números)", nullptr, 0, nullptr),
    RULEX("ADBE Camera Lens Blur", "Camera Lens Blur", effect_keys::kLensBlur, kCameraLensBlur, "parâmetros aproximados: o que o Aurea não lê do plugin ficou no padrão do Aurea", nullptr, 0, nullptr),
    RULEX("ADBE Lumetri", "Lumetri Color", effect_keys::kColorGrade, kApprox, "parâmetros aproximados: o que o Aurea não lê do plugin ficou no padrão do Aurea", nullptr, 0, nullptr),
    RULEX("ADBE CurvesCustom", "Curves", effect_keys::kCurves, kApprox,
          "curva aproximada: os pontos da curva do AE não são lidos; a curva do Aurea entrou neutra para ajustar",
          nullptr, 0, nullptr),
    RULEX("ADBE Displacement Map", "Displacement Map", effect_keys::kDisplacementMap, kApprox, "parâmetros aproximados: o que o Aurea não lê do plugin ficou no padrão do Aurea", nullptr, 0, nullptr),
    RULEX("ADBE Optics Compensation", "Optics Compensation", effect_keys::kOpticsCompensation, kApprox, "parâmetros aproximados: o que o Aurea não lê do plugin ficou no padrão do Aurea", nullptr, 0, nullptr),
    RULEX("CC Scale Wipe", "CC Scale Wipe", effect_keys::kScaleWipe, kApprox, "parâmetros aproximados: o que o Aurea não lê do plugin ficou no padrão do Aurea", nullptr, 0, nullptr),
    RULEX("CC Light Rays", "CC Light Rays", effect_keys::kRays, kApprox, "parâmetros aproximados: o que o Aurea não lê do plugin ficou no padrão do Aurea", nullptr, 0, nullptr),
    ERule{"MB LookSuite3", "Looks", effect_keys::kLookStudio, nullptr, 0, nullptr, nullptr, 0, nullptr},
    NAMED_RULE("RG MB COLORISTA IV", "Colorista", effect_keys::kColorStudio, kColorista,
               "ajustes Colorista convertidos pelo nome publicado dos controles; a resposta tonal pode variar", nullptr, 0),
    RULEX("Twixtor Pro", "Twixtor Pro", effect_keys::kOpticalRetime, kApprox, "parâmetros aproximados: o que o Aurea não lê do plugin ficou no padrão do Aurea", kRetimeFixed, 1, nullptr),
    RULEX("RSMB", "RSMB", effect_keys::kVectorMotionBlur, kApprox, "parâmetros aproximados: o que o Aurea não lê do plugin ficou no padrão do Aurea", nullptr, 0, nullptr),
    RULEX("CROSSPHERE_Bokeh", "Bokeh", effect_keys::kLensBlur, kApprox, "parâmetros aproximados: o que o Aurea não lê do plugin ficou no padrão do Aurea", nullptr, 0, nullptr),
    RULEX("Universe_Blur_Box_Bokeh", "uni.Bokeh", effect_keys::kLensBlur, kApprox, "parâmetros aproximados: o que o Aurea não lê do plugin ficou no padrão do Aurea", nullptr, 0, nullptr),
    RULEX("DRFL Depth of Field", "FL Depth Of Field", effect_keys::kLensBlur, kApprox, "parâmetros aproximados: o que o Aurea não lê do plugin ficou no padrão do Aurea", nullptr, 0, nullptr),
    RULEX("DRFL RadialBlur", "FL Radial Blur", "aurea.blur.radial_blur_reference", kApprox, "parâmetros aproximados: o que o Aurea não lê do plugin ficou no padrão do Aurea", nullptr, 0, nullptr),
    RULEX("FilmConvert Nitrate", "FilmConvert Nitrate", "aurea.stylize.film_profile_grain", kApprox,
          "parâmetros aproximados: só o grão de película entra; a emulação de cor do FilmConvert não", nullptr, 0, nullptr),
    RULEX("BCC Magic Sharp", "BCC Magic Sharp", effect_keys::kUnsharp, kApprox, "parâmetros aproximados: o que o Aurea não lê do plugin ficou no padrão do Aurea", nullptr, 0, nullptr),
    RULEX("BCC Fast Film Glow", "BCC Fast Film Glow", effect_keys::kGlow, kApprox, "parâmetros aproximados: o que o Aurea não lê do plugin ficou no padrão do Aurea", nullptr, 0, nullptr),
    NAMED_RULE("BCC6LensBlur", "BCC Lens Blur", effect_keys::kLensBlur, kBccLensBlur,
               "parâmetros aproximados: o que o Aurea não lê do plugin ficou no padrão do Aurea", kBccLensDefaults, 1),
    NAMED_RULE("BCC3Directional Blur", "BCC Directional Blur", "aurea.blur.photographic_direction", kBccDirectionalBlur,
               "parâmetros aproximados: o que o Aurea não lê do plugin ficou no padrão do Aurea", kBccDirectionalDefaults, 2),
    RULEX("Universe_Stylize_Glitch", "uni.Glitch", "aurea.glitch.video_glitch", kApprox, "parâmetros aproximados: o que o Aurea não lê do plugin ficou no padrão do Aurea", nullptr, 0, nullptr),
    RULEX("com.FXHOME.HitFilm.Flicker", "HitFilm Flicker", "aurea.motion.flicker", kApprox, "parâmetros aproximados: o que o Aurea não lê do plugin ficou no padrão do Aurea", nullptr, 0, nullptr),
    RULEX("com.FXHOME.HitFilm.Echo", "HitFilm Echo", effect_keys::kEchoTrail, kApprox, "parâmetros aproximados: o que o Aurea não lê do plugin ficou no padrão do Aurea", nullptr, 0, nullptr),

    // Sapphire (docs/release/1.0.7-effects.md): o efeito do Aurea de cada um,
    // com os padrões do Aurea. S_Rays, S_Shake e S_RandomEdits têm tabela acima.
    // Lote 1.1.5: efeitos medidos, com todos os parâmetros.
    RULE("S_DogVision", "S_DogVision", "aurea.color.dog_vision", kSDogVision),
    RULE("S_VintageColor2Strip", "S_VintageColor2Strip", "aurea.color.vintage_2strip", kSVintageColor2Strip),
    RULE("S_VintageColor3Strip", "S_VintageColor3Strip", "aurea.color.vintage_3strip", kSVintageColor3Strip),
    RULE("S_Zebrafy", "S_Zebrafy", "aurea.color.zebrafy", kSZebrafy),
    RULE("S_ZebrafyColor", "S_ZebrafyColor", "aurea.color.zebrafy_color", kSZebrafyColor),
    RULE("S_BandPass", "S_BandPass", "aurea.stylize.band_pass", kSBandPass),
    RULE("S_GlowOrthicon", "S_GlowOrthicon", "aurea.light.glow_orthicon", kSGlowOrthicon),
    RULE("S_EdgeColorize", "S_EdgeColorize", "aurea.stylize.edge_colorize", kSEdgeColorize),
    RULE("S_EdgesInDirection", "S_EdgesInDirection", "aurea.stylize.edges_in_direction", kSEdgesInDirection),
    RULE("S_EdgeDetectDouble", "S_EdgeDetectDouble", "aurea.stylize.edge_detect_double", kSEdgeDetectDouble),
    RULE("S_FlysEyeRect", "S_FlysEyeRect", "aurea.distort.flys_eye_rect", kSFlysEyeRect),
    RULE("S_FlysEyeHex", "S_FlysEyeHex", "aurea.distort.flys_eye_hex", kSFlysEyeHex),
    RULE("S_FlysEyeCircles", "S_FlysEyeCircles", "aurea.distort.flys_eye_circles", kSFlysEyeCircles),
    RULE("S_KaleidoRadial", "S_KaleidoRadial", "aurea.distort.kaleido_radial", kSKaleidoRadial),
    RULE("S_StretchFrameEdges", "S_StretchFrameEdges", "aurea.distort.stretch_frame_edges", kSStretchFrameEdges),
    RULE("S_WarpWaves2", "S_WarpWaves2", "aurea.distort.warp_waves2", kSWarpWaves2),
    RULE("S_WarpPuddle", "S_WarpPuddle", "aurea.distort.warp_puddle", kSWarpPuddle),
    RULE("S_WarpPuff", "S_WarpPuff", "aurea.distort.warp_puff", kSWarpPuff),
    RULE("S_WarpChroma", "S_WarpChroma", "aurea.distort.warp_chroma", kSWarpChroma),
    RULE("S_DistortBlur", "S_DistortBlur", "aurea.blur.distort_blur", kSDistortBlur),
    // Lote Ajuste: efeitos medidos, com todos os parâmetros.
    RULE("S_Monochrome", "S_Monochrome", "aurea.color.weighted_mono", kAMonochrome),
    RULE("S_Gamma", "S_Gamma", "aurea.color.gamma_rgb", kAGamma),
    RULE("S_Tint", "S_Tint", "aurea.color.tint_lights_darks", kATint),
    RULE("S_Invert", "S_Invert", "aurea.color.invert_luma_chroma", kAInvert),
    RULE("S_DuoTone", "S_DuoTone", "aurea.color.duotone_soft", kADuoTone),
    RULE("S_TriTone", "S_TriTone", "aurea.color.tritone", kATriTone),
    RULE("S_QuadTone", "S_QuadTone", "aurea.color.quadtone_soft", kAQuadTone),
    RULE("S_Threshold", "S_Threshold", "aurea.color.threshold_soft", kAThreshold),
    RULE("S_Hotspots", "S_Hotspots", "aurea.light.hotspots_threshold", kAHotspots),
    RULE("S_HueSatBright", "S_HueSatBright", "aurea.color.hue_sat_bright", kAHueSatBright),
    RULE("S_ClampChroma", "S_ClampChroma", "aurea.color.clamp_chroma", kAClampChroma),
    RULE("S_ChannelSwitcher", "S_ChannelSwitcher", "aurea.color.channel_switcher", kAChannelSwitcher),
    RULE("S_ShowBadColors", "S_ShowBadColors", "aurea.color.show_bad_colors", kAShowBadColors),
    RULE("S_Blur", "S_Blur", "aurea.blur.filter_box_gauss", kABlur),
    RULE("S_BlurChannels", "S_BlurChannels", "aurea.blur.channel_amounts", kABlurChannels),
    RULE("S_BlurChroma", "S_BlurChroma", "aurea.blur.chroma_split", kABlurChroma),
    RULE("S_BlurDirectional", "S_BlurDirectional", "aurea.blur.line_direction", kABlurDirectional),
    RULE("S_SoftFocus", "S_SoftFocus", "aurea.blur.soft_focus_glow", kASoftFocus),
    RULE("S_Median", "S_Median", "aurea.blur.median_window", kAMedian),
    RULE("S_Sharpen", "S_Sharpen", "aurea.blur.sharpen_detail_bands", kASharpen),
    RULE("S_EdgeAwareBlur", "S_EdgeAwareBlur", "aurea.blur.edge_aware_domain", kAEdgeAwareBlur),
    RULE("S_GrainRemove", "S_GrainRemove", "aurea.blur.grain_remove_edges", kAGrainRemove),
    RULE("S_Deband", "S_Deband", "aurea.blur.deband_diffuse", kADeband),
    RULE("S_BlurMotion", "S_BlurMotion", "aurea.blur.transform_motion_shutter", kABlurMotion),
    RULE("S_DefocusPrism", "S_DefocusPrism", "aurea.blur.defocus_prism_rings", kADefocusPrism),
    RULE("S_RackDefocus", "S_RackDefocus", "aurea.blur.rack_defocus_iris", kARackDefocus),
    RULE("S_EdgeBlur", "S_EdgeBlur", "aurea.blur.edge_soften", kAEdgeBlur),
    RULE("S_WarpTransform", "S_WarpTransform", "aurea.distort.warp_transform_plane", kAWarpTransform),
    RULE("S_WarpCornerPin", "S_WarpCornerPin", "aurea.distort.warp_corner_pin", kAWarpCornerPin),
    RULE("S_WarpPolar", "S_WarpPolar", "aurea.distort.warp_polar_disk", kAWarpPolar),
    RULE("S_WarpVortex", "S_WarpVortex", "aurea.distort.warp_vortex_twist", kAWarpVortex),
    RULE("S_WarpWaves", "S_WarpWaves", "aurea.distort.warp_waves_sine", kAWarpWaves),
    RULE("S_WarpFishEye", "S_WarpFishEye", "aurea.distort.warp_fisheye_lens", kAWarpFishEye),
    RULE("S_WarpMagnify", "S_WarpMagnify", "aurea.distort.warp_magnify_glass", kAWarpMagnify),
    RULE("S_WarpPerspective", "S_WarpPerspective", "aurea.distort.warp_perspective_plane", kAWarpPerspective),
    RULE("S_WarpRepeat", "S_WarpRepeat", "aurea.distort.warp_repeat_average", kAWarpRepeat),
    RULE("S_Solarize", "S_Solarize", "aurea.stylize.solarize_fold", kASolarize),
    RULE("S_BleachBypass", "S_BleachBypass", "aurea.stylize.bleach_bypass_luma", kABleachBypass),
    RULE("S_PseudoColor", "S_PseudoColor", "aurea.stylize.pseudo_color_hue", kAPseudoColor),
    RULE("S_Vignette", "S_Vignette", "aurea.stylize.vignette_ellipse", kAVignette),
    RULE("S_Mosaic", "S_Mosaic", "aurea.stylize.mosaic_center", kAMosaic),
    RULE("S_EdgeDetect", "S_EdgeDetect", "aurea.stylize.edge_detect_single", kAEdgeDetect),
    RULE("S_KaleidoPolar", "S_KaleidoPolar", "aurea.stylize.kaleido_polar_mirror", kAKaleidoPolar),
    RULE("S_WipeCircle", "S_WipeCircle", "aurea.transition.wipe_circle_shape", kAWipeCircle),
    RULE("S_WipeRectangle", "S_WipeRectangle", "aurea.transition.wipe_rectangle_shape", kAWipeRectangle),
    RULE("S_WipeClock", "S_WipeClock", "aurea.transition.wipe_clock_hands", kAWipeClock),
    RULE("S_WipeLine", "S_WipeLine", "aurea.transition.wipe_line_edge", kAWipeLine),
    RULE("S_WipeWedge", "S_WipeWedge", "aurea.transition.wipe_wedge_point", kAWipeWedge),
    RULE("S_WipeDoubleWedge", "S_WipeDoubleWedge", "aurea.transition.wipe_double_wedge", kAWipeDoubleWedge),
    RULE("S_WipeFourWedges", "S_WipeFourWedges", "aurea.transition.wipe_four_wedges", kAWipeFourWedges),
    RULE("S_WipeStar", "S_WipeStar", "aurea.transition.wipe_star_points", kAWipeStar),
    RULE("S_WipeChecker", "S_WipeChecker", "aurea.transition.wipe_checker_grid", kAWipeChecker),
    RULE("S_WipeStripes", "S_WipeStripes", "aurea.transition.wipe_stripes_band", kAWipeStripes),
    RULE("S_WipeDots", "S_WipeDots", "aurea.transition.wipe_dots_grid", kAWipeDots),
    RULE("S_WipeRings", "S_WipeRings", "aurea.transition.wipe_rings_band", kAWipeRings),
    RULE("S_WipeTiles", "S_WipeTiles", "aurea.transition.wipe_tiles_grid", kAWipeTiles),
    RULE("S_WipePixelate", "S_WipePixelate", "aurea.transition.wipe_pixelate_blocks", kAWipePixelate),
    RULE("S_WipeDiffuse", "S_WipeDiffuse", "aurea.transition.wipe_diffuse_grain", kAWipeDiffuse),
    RULE("S_Dissolve", "S_Dissolve", "aurea.transition.dissolve_ease", kADissolve),
    RULE("S_DissolveLuma", "S_DissolveLuma", "aurea.transition.dissolve_luma_pattern", kADissolveLuma),
    RULE("S_DissolveFilm", "S_DissolveFilm", "aurea.transition.dissolve_film_gamma", kADissolveFilm),
    RULE("S_DissolveStatic", "S_DissolveStatic", "aurea.transition.dissolve_static_pixels", kADissolveStatic),
    RULE("S_DissolveSpeckle", "S_DissolveSpeckle", "aurea.transition.dissolve_speckle_noise", kADissolveSpeckle),
    RULE("S_DissolveDiffuse", "S_DissolveDiffuse", "aurea.transition.dissolve_diffuse_scatter", kADissolveDiffuse),
    RULE("S_DissolveBlur", "S_DissolveBlur", "aurea.transition.dissolve_blur_cross", kADissolveBlur),
    RULE("S_DissolveWaves", "S_DissolveWaves", "aurea.transition.dissolve_waves_warp", kADissolveWaves),
    RULE("S_DissolveVortex", "S_DissolveVortex", "aurea.transition.dissolve_vortex_warp", kADissolveVortex),
    RULE("S_DissolveBubble", "S_DissolveBubble", "aurea.transition.dissolve_bubble_warp", kADissolveBubble),
    RULE("S_DissolveDistort", "S_DissolveDistort", "aurea.transition.dissolve_distort_gradient", kADissolveDistort),
    RULE("S_DissolvePuddle", "S_DissolvePuddle", "aurea.transition.dissolve_puddle_rings", kADissolvePuddle),
    RULE("S_Gradient", "S_Gradient", "aurea.generate.gradient_linear_two", kAGradient),
    RULE("S_GradientRadial", "S_GradientRadial", "aurea.generate.gradient_radial_ellipse", kAGradientRadial),
    RULE("S_GradientMulti", "S_GradientMulti", "aurea.generate.gradient_multi_point", kAGradientMulti),
    RULE("S_Grid", "S_Grid", "aurea.generate.grid_lines_plane", kAGrid),
    RULE("S_Shape", "S_Shape", "aurea.generate.shape_star_polygon", kAShape),
    RULE("S_SwishPan", "S_SwishPan", "aurea.transition.swish_pan_slide", kASwishPan),
    RULE("S_CardFlip", "S_CardFlip", "aurea.transition.card_flip_spin", kACardFlip),
    RULE("S_Swish3D", "S_Swish3D", "aurea.transition.swish_3d_move", kASwish3D),
    RULE("S_Emboss", "S_Emboss", "aurea.stylize.emboss_relief_light", kAEmboss),
    RULE("S_EmbossShiny", "S_EmbossShiny", "aurea.stylize.emboss_shiny_relief", kAEmbossShiny),
    RULE("S_EmbossDistort", "S_EmbossDistort", "aurea.stylize.emboss_distort_relief", kAEmbossDistort),
    RULE("S_EmbossGlass", "S_EmbossGlass", "aurea.stylize.emboss_glass_relief", kAEmbossGlass),
    RULE("S_Posterize", "S_Posterize", "aurea.stylize.posterize_levels", kAPosterize),
    RULE("S_Diffuse", "S_Diffuse", "aurea.stylize.diffuse_scatter", kADiffuse),
    RULE("S_ZFogLinear", "S_ZFogLinear", "aurea.stylize.zfog_linear_depth", kAZFogLinear),
    RULE("S_ZFogExponential", "S_ZFogExponential", "aurea.stylize.zfog_exponential_depth", kAZFogExponential),
    RULE("S_HalfTone", "S_HalfTone", "aurea.stylize.halftone_dots_mono", kAHalfTone),
    RULE("S_HalfToneColor", "S_HalfToneColor", "aurea.stylize.halftone_dots_color", kAHalfToneColor),
    RULE("S_HalfToneRings", "S_HalfToneRings", "aurea.stylize.halftone_rings", kAHalfToneRings),
    RULE("S_ScanLines", "S_ScanLines", "aurea.stylize.scan_lines_color", kAScanLines),
    RULE("S_ScanLinesMono", "S_ScanLinesMono", "aurea.stylize.scan_lines_mono", kAScanLinesMono),
    RULE("S_Grain", "S_Grain", "aurea.stylize.grain_film_noise", kAGrain),
    RULE("S_GrainStatic", "S_GrainStatic", "aurea.stylize.grain_static_noise", kAGrainStatic),
    RULE("S_Layer", "S_Layer", "aurea.composite.layer_blend_modes", kALayer),
    RULE("S_MathOps", "S_MathOps", "aurea.composite.math_ops_layers", kAMathOps),
    RULE("S_MatteOps", "S_MatteOps", "aurea.composite.matte_ops_edges", kAMatteOps),
    RULE("S_MatteOpsComp", "S_MatteOpsComp", "aurea.composite.matte_ops_comp", kAMatteOpsComp),
    RULE("S_ZComp", "S_ZComp", "aurea.composite.z_comp_depth", kAZComp),
    RULE("S_EdgeFlash", "S_EdgeFlash", "aurea.composite.edge_flash_light", kAEdgeFlash),
    RULE("S_FreezeFrame", "S_FreezeFrame", "aurea.time.freeze_frames", kAFreezeFrame),
    RULE("S_GetFrame", "S_GetFrame", "aurea.time.get_frame", kAGetFrame),
    RULE("S_JitterFrames", "S_JitterFrames", "aurea.time.jitter_frames", kAJitterFrames),
    RULE("S_ReverseEdits", "S_ReverseEdits", "aurea.time.reverse_edits", kAReverseEdits),
    RULE("S_ReverseClip", "S_ReverseClip", "aurea.time.reverse_clip", kAReverseClip),
    RULE("S_RepairFrames", "S_RepairFrames", "aurea.time.repair_frames", kARepairFrames),
    RULE("S_CutToDissolve", "S_CutToDissolve", "aurea.time.cut_to_dissolve", kACutToDissolve),
    RULE("S_TimeAverage", "S_TimeAverage", "aurea.time.time_average", kATimeAverage),
    RULE("S_TimeWarpRGB", "S_TimeWarpRGB", "aurea.time.time_warp_channels", kATimeWarpRGB),
    RULE("S_Trails", "S_Trails", "aurea.time.trails_feedback", kATrails),
    RULE("S_Flicker", "S_Flicker", "aurea.time.flicker_light", kAFlicker),
    RULE("S_FlickerRemove", "S_FlickerRemove", "aurea.time.flicker_remove_level", kAFlickerRemove),
    RULE("S_FlickerRemoveColor", "S_FlickerRemoveColor", "aurea.time.flicker_remove_color", kAFlickerRemoveColor),
    RULE("S_FlickerRemoveMatte", "S_FlickerRemoveMatte", "aurea.time.flicker_remove_matte", kAFlickerRemoveMatte),
    RULE("S_FlickerRmMatteColor", "S_FlickerRmMatteColor", "aurea.time.flicker_remove_matte_color", kAFlickerRmMatteColor),
    RULE("S_FlickerMatch", "S_FlickerMatch", "aurea.time.flicker_match_level", kAFlickerMatch),
    RULE("S_FlickerMatchColor", "S_FlickerMatchColor", "aurea.time.flicker_match_color", kAFlickerMatchColor),
    RULE("S_FlickerMatchMatte", "S_FlickerMatchMatte", "aurea.time.flicker_match_matte", kAFlickerMatchMatte),
    RULE("S_FlickerMchMatteColor", "S_FlickerMchMatteColor", "aurea.time.flicker_match_matte_color", kAFlickerMchMatteColor),
    RULE("S_MotionDetect", "S_MotionDetect", "aurea.time.motion_detect_frames", kAMotionDetect),
    RULE("S_Glow", "S_Glow", "aurea.light.glow_threshold", kAGlow),
    RULE("S_GlowNoise", "S_GlowNoise", "aurea.light.glow_noise_spread", kAGlowNoise),
    RULE("S_GlowDarks", "S_GlowDarks", "aurea.light.glow_darks_spread", kAGlowDarks),
    RULE("S_GlowRings", "S_GlowRings", "aurea.light.glow_rings_color", kAGlowRings),
    RULE("S_DissolveGlow", "S_DissolveGlow", "aurea.transition.dissolve_glow_flash", kADissolveGlow),
    RULE("S_StripSlide", "S_StripSlide", "aurea.stylize.strip_slide_off", kAStripSlide),
    RULE("S_StripSlideTransition", "S_StripSlideTransition", "aurea.transition.strip_slide_reveal", kAStripSlideTransition),
    RULE("S_FlutterCut", "S_FlutterCut", "aurea.transition.flutter_cut_frames", kAFlutterCut),
    RULE("S_WipeBlobs", "S_WipeBlobs", "aurea.transition.wipe_blobs_noise", kAWipeBlobs),
    RULE("S_WipeClouds", "S_WipeClouds", "aurea.transition.wipe_clouds_noise", kAWipeClouds),
    RULE("S_WipeCells", "S_WipeCells", "aurea.transition.wipe_cells_grow", kAWipeCells),
    RULE("S_WipeWeave", "S_WipeWeave", "aurea.transition.wipe_weave_strands", kAWipeWeave),
    RULE("S_WipePointalize", "S_WipePointalize", "aurea.transition.wipe_pointalize_cells", kAWipePointalize),
    RULE("S_WipeBubble", "S_WipeBubble", "aurea.transition.wipe_bubble_front", kAWipeBubble),
    RULE("S_Clouds", "S_Clouds", "aurea.generate.clouds_noise", kAClouds),
    RULE("S_CloudsColorSmooth", "S_CloudsColorSmooth", "aurea.generate.clouds_color_smooth", kACloudsColorSmooth),
    RULE("S_CloudsMultColor", "S_CloudsMultColor", "aurea.generate.clouds_mult_color", kACloudsMultColor),
    RULE("S_CloudsPsyko", "S_CloudsPsyko", "aurea.generate.clouds_psyko", kACloudsPsyko),
    RULE("S_CloudsVortex", "S_CloudsVortex", "aurea.generate.clouds_vortex", kACloudsVortex),
    RULE("S_CloudsPerspective", "S_CloudsPerspective", "aurea.generate.clouds_perspective", kACloudsPerspective),
    RULE("S_TextureCells", "S_TextureCells", "aurea.generate.texture_cells", kATextureCells),
    RULE("S_TextureSpots", "S_TextureSpots", "aurea.generate.texture_spots", kATextureSpots),
    RULE("S_TextureRidges", "S_TextureRidges", "aurea.generate.texture_ridges", kATextureRidges),
    RULE("S_TextureFolded", "S_TextureFolded", "aurea.generate.texture_folded", kATextureFolded),
    RULE("S_TextureFlux", "S_TextureFlux", "aurea.generate.texture_flux", kATextureFlux),
    RULE("S_TextureLoops", "S_TextureLoops", "aurea.generate.texture_loops", kATextureLoops),
    RULE("S_TexturePlasma", "S_TexturePlasma", "aurea.generate.texture_plasma", kATexturePlasma),
    RULE("S_TextureMicro", "S_TextureMicro", "aurea.generate.texture_micro", kATextureMicro),
    RULE("S_TextureNoiseEmboss", "S_TextureNoiseEmboss", "aurea.generate.texture_noise_emboss", kATextureNoiseEmboss),
    RULE("S_TextureWeave", "S_TextureWeave", "aurea.generate.texture_weave", kATextureWeave),
    RULE("S_TextureTiles", "S_TextureTiles", "aurea.generate.texture_tiles", kATextureTiles),
    RULE("S_TextureChromaSpiral", "S_TextureChromaSpiral", "aurea.generate.texture_chroma_spiral", kATextureChromaSpiral),
    RULE("S_TextureNoisePaint", "S_TextureNoisePaint", "aurea.generate.texture_noise_paint", kATextureNoisePaint),
    RULE("S_TextureNeurons", "S_TextureNeurons", "aurea.generate.texture_neurons", kATextureNeurons),
    RULE("S_Caustics", "S_Caustics", "aurea.generate.caustics", kACaustics),
    RULE("S_LaserBeam", "S_LaserBeam", "aurea.generate.laser_beam", kALaserBeam),
    RULE("S_TileScramble", "S_TileScramble", "aurea.stylize.tile_scramble", kATileScramble),
    RULE("S_UltraGrain", "S_UltraGrain", "aurea.stylize.ultra_grain", kAUltraGrain),
    RULE("S_Etching", "S_Etching", "aurea.stylize.etching", kAEtching),
    RULE("S_Sketch", "S_Sketch", "aurea.stylize.sketch", kASketch),
    RULE("S_Distort", "S_Distort", "aurea.distort.distort_lens", kADistort),
    RULE("S_DistortChroma", "S_DistortChroma", "aurea.distort.distort_chroma", kADistortChroma),
    RULE("S_DistortRGB", "S_DistortRGB", "aurea.distort.distort_rgb", kADistortRGB),
    RULE("S_WarpBubble", "S_WarpBubble", "aurea.distort.warp_bubble", kAWarpBubble),
    RULE("S_WarpBubble2", "S_WarpBubble2", "aurea.distort.warp_bubble2", kAWarpBubble2),
    RULE("S_SpotLight", "S_SpotLight", "aurea.light.spot_light", kASpotLight),
    RULE("S_DropShadow", "S_DropShadow", "aurea.light.drop_shadow", kADropShadow),
    RULE("S_WipeFlux", "S_WipeFlux", "aurea.transition.wipe_flux_noise", kAWipeFlux),
    RULE("S_WipePlasma", "S_WipePlasma", "aurea.transition.wipe_plasma_noise", kAWipePlasma),
    RULE("S_Cartoon", "S_Cartoon", "aurea.stylize.cartoon", kACartoon),
    RULE("S_RomanTile", "S_RomanTile", "aurea.stylize.roman_tile", kARomanTile),
    RULE("S_Crosshatch", "S_Crosshatch", "aurea.stylize.crosshatch", kACrosshatch),
    RULE("S_AutoPaint", "S_AutoPaint", "aurea.stylize.auto_paint", kAAutoPaint),
    RULE("S_CartoonPaint", "S_CartoonPaint", "aurea.stylize.cartoon_paint", kACartoonPaint),
    RULE("S_Flashbulbs", "S_Flashbulbs", "aurea.light.flashbulbs", kAFlashbulbs),
    RULE("S_ParallaxStrips", "S_ParallaxStrips", "aurea.distort.parallax_strips", kAParallaxStrips),
    RULE("S_EdgeRays", "S_EdgeRays", "aurea.light.edge_rays", kAEdgeRays),
    RULE("S_Streaks", "S_Streaks", "aurea.light.streaks", kAStreaks),
    RULE("S_DissolveEdgeRays", "S_DissolveEdgeRays", "aurea.transition.dissolve_edge_rays", kADissolveEdgeRays),
    RULE("S_DissolveFlashbulbs", "S_DissolveFlashbulbs", "aurea.transition.dissolve_flashbulbs", kADissolveFlashbulbs),
    RULE("S_DissolveAutoPaint", "S_DissolveAutoPaint", "aurea.transition.dissolve_auto_paint", kADissolveAutoPaint),
    RULE("S_DissolveTiles", "S_DissolveTiles", "aurea.transition.dissolve_tiles", kADissolveTiles),
    RULE("S_DissolveShake", "S_DissolveShake", "aurea.transition.dissolve_shake", kADissolveShake),
    RULE("S_DissolveDefocus", "S_DissolveDefocus", "aurea.transition.dissolve_defocus", kADissolveDefocus),
    RULE("S_DissolveZap", "S_DissolveZap", "aurea.transition.dissolve_zap", kADissolveZap),
    RULE("S_OCIOTransform", "S_OCIOTransform", "aurea.color.ocio_transform", kAOCIOTransform),
    RULE("S_NightSky", "S_NightSky", "aurea.generate.night_sky", kANightSky),
    RULE("S_Dust", "S_Dust", "aurea.generate.dust_particles", kADust),
    RULE("S_LightLeak", "S_LightLeak", "aurea.light.light_leak_elements", kALightLeak),
    RULE("S_Aurora", "S_Aurora", "aurea.generate.aurora_curtain", kAAurora),
    RULE("S_Zap", "S_Zap", "aurea.generate.zap_bolts", kAZap),
    RULE("S_BokehLights", "S_BokehLights", "aurea.generate.bokeh_lights", kABokehLights),
    RULE("S_Sparkles", "S_Sparkles", "aurea.generate.sparkles", kASparkles),
    RULE("S_SparklesColor", "S_SparklesColor", "aurea.generate.sparkles_color", kASparklesColor),
                        SAPPHIRE("S_BlurMoCurves", "aurea.blur.motion_curves"),
    SAPPHIRE("S_AdvancedDefocus", "aurea.blur.lens"),
        SAPPHIRE("S_GlowAura", "aurea.light.spectral_aura"),     NAMED_RULE("S_GlowDist", "GlowDist", "aurea.light.displaced_halo", kSapphireGlowDist,
               "halo por distância do Aurea; máscaras e composição avançada do plugin podem diferir", nullptr, 0),
    SAPPHIRE("S_GlowEdges", "aurea.light.outline_halo"), SAPPHIRE("S_GlowRainbow", "aurea.light.rainbow_halo"),
    SAPPHIRE("S_UltraGlow", "aurea.light.multiscale_glow"),
    SAPPHIRE("S_Glare", "aurea.light.diffraction_glare"), SAPPHIRE("S_Glint", "aurea.light.spectral_glint"),
    SAPPHIRE("S_GlintRainbow", "aurea.light.prismatic_glints"), SAPPHIRE("S_LensFlare", "aurea.light.lens_flare"),
                    SAPPHIRE("S_Retime", "aurea.time.optical_retime"),
    SAPPHIRE("S_TimeDisplace", "aurea.time.time_displacement_reference"), SAPPHIRE("S_TimeSlice", "aurea.time.slice"),
        SAPPHIRE("S_PixelSort", "aurea.stylize.pixel_sort"),
    SAPPHIRE("S_PixelMosh", "aurea.glitch.datamosh"), SAPPHIRE("S_JpegDamage", "aurea.stylize.jpeg_compression_damage"),
    SAPPHIRE("S_VHSDamage", "aurea.stylize.analog_tape_damage"), SAPPHIRE("S_TVDamage", "aurea.glitch.signal_reference"),
    SAPPHIRE("S_FilmDamage", "aurea.stylize.photochemical_film_damage"),                                             SAPPHIRE("S_Kaleido", "aurea.distort.kaleidoscope"),
                
    // --- sem equivalente no Aurea (relatados com o motivo) --------------------
    RULE("ADBE Solid Composite", "Solid Composite", "aurea.key.solid_matte", kSolidComposite),
    // Cálculos existe (aurea.color.calculations), mas a importação fica de fora: a segunda camada e
    // os 30 modos do menu do AE não têm leitura confiável (os testes AeImport usam este como "desconhecido").
    // 1.2.6: tom, pintura e recorte.
    RULE("ADBE AutoContrast", "Auto Contrast", "aurea.color.auto_contrast", kAutoTone),
    RULEX("ADBE AutoLevels", "Auto Levels", "aurea.color.auto_levels", kAutoTone,
          "parâmetros pela ordem da documentação do AE (sem preset para conferir os números)", nullptr, 0, nullptr),
    RULEX("ADBE AutoColor", "Auto Color", "aurea.color.auto_color", kAutoColorTone,
          "parâmetros pela ordem da documentação do AE (sem preset para conferir os números)", nullptr, 0, nullptr),
    RULEX("ADBE Equalize", "Equalize", "aurea.color.equalize", kEqualizeTone,
          "a quantidade do AE não é lida (sem preset para conferir a unidade): confira aqui", nullptr, 0, nullptr),
    RULE("ADBE Color Balance 2", "Color Balance", "aurea.color.tone_balance", kToneBalance),
    RULE("ADBE Spill2", "Advanced Spill Suppressor", "aurea.key.spill_advanced", kSpillAdvanced),
    RULEX("ADBE Compound Blur", "Compound Blur", "aurea.blur.compound", kCompoundBlur,
          "escolha aqui a camada do desfoque", nullptr, 0, nullptr),
    RULE("ADBE Dust & Scratches", "Dust & Scratches", "aurea.restore.dust_scratches", kDustScratches),
    RULE("ADBE Median", "Median (Legacy)", "aurea.blur.median", kMedianLegacy),
    RULEX("ADBE Set Matte3", "Set Matte", "aurea.key.set_matte", kSetMatte3, "escolha aqui a camada do fosco", nullptr, 0, nullptr),
    RULEX("APC Radio Waves", "Radio Waves", "aurea.generate.radio_waves", kRadioWaves,
          "expansão e velocidade convertidas para px/s (inferido); ondas de contorno ou de máscara viram polígono", nullptr, 0, nullptr),
    RULEX("ADBE Scribble Fill", "Scribble", "aurea.generate.scribble", kScribble,
          "o rabisco preenche a forma da camada (com a máscara dela)", nullptr, 0, nullptr),
    RULEX("ADBE Write-on", "Write-on", "aurea.generate.write_on", kWriteOn,
          "parâmetros pela ordem da documentação do AE (sem preset para conferir os números)", nullptr, 0, nullptr),
    RULEX("ADBE Stroke", "Stroke", "aurea.generate.path_stroke", kPathStroke,
          "escolha aqui o número da máscara quando não forem todas", nullptr, 0, nullptr),
    RULEX("APC Vegas", "Vegas", "aurea.light.contour_lights", kContourLights,
          "contornos da própria camada; para seguir uma máscara use Traço no caminho", nullptr, 0, nullptr),

    NONE("ADBE Calculations", "Calculations", "a importação de Cálculos não lê a segunda camada nem os modos do AE: aplique Cálculos no Aurea"),
    RULE("CS Composite", "CC Composite", "aurea.composite.original", kCompositeOriginal),
    NONE("ADBE Layer Control", "Layer Control", "controle de camada não existe no Aurea"),
    RULE("APC CardWipeCam", "Card Wipe", "aurea.transition.card_wipe_reference", kCardWipeReference),
    RULE("APC CardDanceCam", "Card Dance", "aurea.3d.card_dance_reference", kCardDanceReference),
    NONE("APC Shatter", "Shatter", "Shatter (simulação de peças) ainda não foi reconstruído no Aurea"),
    NONE("ADBE Channel Blur", "Channel Blur", "a escala por canal do AE é outra: aplique Desfoque por canal no Aurea"),
    NONE("ADBE Basic 3D", "Basic 3D", "use a camada 3D do Aurea"),
    NONE("ADBE KeyCleaner", "Key Cleaner", "use o refinar recorte do Aurea"),
    NONE("ADBE Difference", "Time Difference", "diferença no tempo não existe no Aurea"),
    NONE("ADBE GROW BOUNDS", "Grow Bounds", "o Aurea cresce a área do efeito sozinho"),
    NONE("ADBE Sample Image", "Sample Image", "amostragem de cor não existe no Aurea"),
    NONE("ADBE Compander", "HDR Compander", "não existe no Aurea"),
    NONE("ADBE Set Channels", "Set Channels", "canais de outras camadas não existem no Aurea"),
    NONE("APC Wave World", "Wave World", "simulação de ondas não existe no Aurea"),
    NONE("ADBE Separate XYZ Position", "Separate XYZ Position", "controle de expressão próprio do AE"),
    NONE("ADBE Separate XYZ Scale", "Separate XYZ Scale", "controle de expressão próprio do AE"),
};

#undef RULE
#undef RULEX
#undef NONE
#undef SAPPHIRE
#undef NAMED_RULE

/// Número do sufixo "-NNNN" do matchName do parâmetro (0 = não tem).
u16 suffix_number(std::string_view m, std::string_view effect) noexcept {
    if (m.size() != effect.size() + 5 || m.compare(0, effect.size(), effect) != 0 || m[effect.size()] != '-') return 0;
    u32 v = 0;
    for (usize i = effect.size() + 1; i < m.size(); ++i) {
        if (m[i] < '0' || m[i] > '9') return 0;
        v = v * 10 + static_cast<u32>(m[i] - '0');
    }
    return static_cast<u16>(std::min<u32>(v, 9999));
}

} // namespace

namespace {
/// matchNames e nomes de exibição alternativos de plugins de terceiros (a
/// versão e o fabricante mudam o matchName; o nome no painel do AE fica).
struct RuleAlias { const char* name; const char* rule; };
constexpr RuleAlias kAliases[] = {
    {"Twixtor", "Twixtor Pro"}, {"Twixtor Pro, Vectors In", "Twixtor Pro"},
    {"REVisionEffects Twixtor", "Twixtor Pro"}, {"REVisionEffects Twixtor Pro", "Twixtor Pro"},
    {"RE:Vision Twixtor Pro", "Twixtor Pro"},
    {"RSMB Pro", "RSMB"}, {"RSMB Pro Vectors", "RSMB"}, {"ReelSmart Motion Blur", "RSMB"},
    {"ReelSmart Motion Blur Pro", "RSMB"}, {"RE:Vision Smart Motion Blur", "RSMB"},
    {"REVisionEffects RSMB", "RSMB"}, {"REVisionEffects RSMB Pro", "RSMB"},
    {"Magic Bullet Looks", "MB LookSuite3"}, {"Looks", "MB LookSuite3"}, {"MB LookSuite", "MB LookSuite3"},
    {"MB LookSuite4", "MB LookSuite3"}, {"MB Looks", "MB LookSuite3"},
    {"FilmConvert", "FilmConvert Nitrate"}, {"FilmConvert Pro", "FilmConvert Nitrate"},
    {"FilmConvert Nitrate AE", "FilmConvert Nitrate"},
    {"Colorista V", "RG MB COLORISTA IV"}, {"Colorista IV", "RG MB COLORISTA IV"},
    {"VIDEOCOPILOT CROSSPHERE", "CROSSPHERE_Bokeh"}, {"CROSSPHERE Bokeh", "CROSSPHERE_Bokeh"},
    {"Lumetri Color", "ADBE Lumetri"}, {"BCC Magic Sharp OBSOLETE", "BCC Magic Sharp"},
    {"BCC Fast Film Glow OBSOLETE", "BCC Fast Film Glow"},
    {"BCC Lens Blur", "BCC6LensBlur"}, {"BCC Lens Blur OBS", "BCC6LensBlur"},
    {"BCC Lens Blur OBSOLETE", "BCC6LensBlur"}, {"BCC Fast Lens Blur", "BCC6LensBlur"},
    {"BCC Directional Blur", "BCC3Directional Blur"}, {"BCC Directional Blur OBS", "BCC3Directional Blur"},
    {"BCC Directional Blur OBSOLETE", "BCC3Directional Blur"},
    {"BCC Linear Luma Key", "BCC3Linear Luma Key"}, {"BCC Linear Luma Key OBSOLETE", "BCC3Linear Luma Key"},
    {"ADBE Rotobrush", "ADBE Roto Brush & Refine Edge"},
    {"Roto Brush", "ADBE Roto Brush & Refine Edge"},
    {"Twitch", "Videocopilot Twitch"}, {"Video Copilot Twitch", "Videocopilot Twitch"},
    {"HueSatBright", "S_HueSatBright"}, {"Sapphire HueSatBright", "S_HueSatBright"},
};

const ERule* exact_rule(std::string_view m) noexcept {
    for (const ERule& r : kRules) if (iequals(m, r.ae)) return &r;
    return nullptr;
}
} // namespace

const ERule* find_effect_rule(std::string_view m) noexcept {
    if (const ERule* r = exact_rule(m)) return r;
    for (const RuleAlias& a : kAliases) if (iequals(m, a.name)) return exact_rule(a.rule);
    return nullptr;
}

const ERule* find_effect_rule_alias(std::string_view displayName) noexcept {
    for (const RuleAlias& a : kAliases) if (iequals(displayName, a.name)) return exact_rule(a.rule);
    // Plugin cujo nome no painel é o matchName de uma regra ("Twixtor Pro").
    return exact_rule(displayName);
}

const ERule* find_effect_rule_by_name(std::string_view name) noexcept {
    for (const ERule& r : kRules) if (iequals(name, r.aeName) || iequals(name, r.ae)) return &r;
    return nullptr;
}

u16 effect_param_number(const ERule& r, std::string_view s) noexcept {
    if (!r.paramsByNameOnly) {
        if (const u16 n = suffix_number(s, r.ae)) return n;
    }
    for (u32 i = 0; i < r.paramCount; ++i) if (iequals(s, r.params[i].aeName) && r.params[i].aeName[0]) return r.params[i].ae;
    return 0;
}

u16 effect_param_by_position(const ERule& r, u32 position) noexcept {
    if (r.paramsByNameOnly) return 0;
    if (std::strcmp(r.ae, "PEDG") == 0) {
        // The native UI includes nested groups and help fields between controls.
        // Numeric JSX property access must retain the observed physical positions.
        struct Position { u16 ui; u16 suffix; };
        static constexpr Position positions[] = {
            {10,72},{11,73},{12,74},{13,75},
            {21,1},{22,2},{24,4},{25,5},{27,56},{28,57},{29,59},
            {33,8},{34,35},{35,11},{37,43},{38,9},{42,10},{43,52},{44,53},
            {47,13},{48,14},{49,15},{52,37},{53,38},{54,39},{55,41},
            {58,47},{59,48},{63,19},{64,20},{65,50},{66,21},{67,84},{68,85},
            {70,31},{71,32},{72,33},{75,23},{76,24},{77,25},{78,55},
            {80,66},{81,88},{82,86},{83,87},{84,89},
            {85,26},{86,27},{87,28},{88,29},
        };
        for (const Position& p : positions) if (p.ui == position) return p.suffix;
        return 0;
    }
    // Posição na interface = ordem das regras, sem repetir o mesmo parâmetro.
    u32 seen = 0;
    u16 last = 0;
    for (u32 i = 0; i < r.paramCount; ++i) {
        if (r.params[i].ae == last) continue;
        last = r.params[i].ae;
        if (++seen == position) return last;
    }
    return 0;
}

const char* aurea_param_for(const ERule& r, u16 ae) noexcept {
    for (u32 i = 0; i < r.paramCount; ++i) if (r.params[i].ae == ae && r.params[i].id) return r.params[i].id;
    return nullptr;
}

u32 rule_count() noexcept { return static_cast<u32>(std::size(kRules)); }
const ERule& rule_at(u32 i) noexcept { return kRules[std::min<u32>(i, rule_count() - 1)]; }

Binding bind_effect_param(const ERule& r, u32 effectId, u16 ae, u32 dims, const EffectRegistry& reg, f64 w, f64 h, f64 fps) {
    Binding b;
    b.label = std::string(r.aeName) + " > ";
    if (std::strcmp(r.ae, "PEDG") == 0 && ae == 11)
        b.approx = "Spread foi preservado no projeto; seu comportamento visual ainda não foi implementado";
    // CC Jaws stores Completion as a fraction in the project/preset. The
    // scripting API and the Aurea parameter both use percentages.
    if (std::strcmp(r.ae, "CC Jaws") == 0 && ae == 1) b.fileMul[0] = 100.0;
    const ParameterRegistry* specs = r.key ? reg.params(effect_type_id(r.key)) : nullptr;
    w = std::max(1.0, w);
    h = std::max(1.0, h);
    bool named = false;
    for (u32 i = 0; i < r.paramCount; ++i) {
        const PRule& p = r.params[i];
        if (p.ae != ae) continue;
        if (!named) { b.label += p.aeName; named = true; }
        if (p.conv == PConv::None) {
            if (!b.ok()) b.unsupported = p.silent ? "~" : "parâmetro sem equivalente no Aurea";
            continue;
        }
        if (!specs || !p.id) continue;
        const u32 pi = specs->find(p.id);
        if (pi == kInvalidIndex) continue;
        const ParamSpec& spec = specs->at(pi);
        const u32 comps = std::max<u32>(1, component_count(spec.type));
        b.unsupported.clear();
        auto make = [&](u32 tc, u8 src) {
            Channel c;
            c.prop = TrackProperty::EffectParam;
            c.ei = effectId;
            c.pi = param_track_key(pi, tc);
            c.src = src;
            c.mul = p.k;
            c.add = p.b;
            c.lo = spec.typed_min();
            c.hi = spec.typed_max();
            if (spec.type == ParamType::Bool) { c.lo = 0; c.hi = 1; }
            return c;
        };
        const bool point = p.conv == PConv::PointRel || p.conv == PConv::PointPx || p.conv == PConv::PointCenter;
        const bool vector = spec.type == ParamType::Point2D || spec.type == ParamType::Point3D || spec.type == ParamType::Color;
        if (point) {
            b.spatial = true;
            b.dims = std::max<u32>(b.dims, 2);
            b.fileMul[0] = w;   // o .ffx guarda fração do tamanho da camada
            b.fileMul[1] = h;
            const f64 size[2] = {w, h};
            for (u32 c = 0; c < std::min<u32>(comps, 2); ++c) {
                Channel ch = make(c, static_cast<u8>(c));
                ch.mul = 1.0;
                ch.add = 0.0;
                if (p.conv == PConv::PointRel) ch.mul = 1.0 / size[c];
                else if (p.conv == PConv::PointCenter) ch.add = -0.5 * size[c];
                b.ch.push_back(ch);
            }
            continue;
        }
        if (p.conv == PConv::PointPercent) {
            b.spatial = true;
            b.dims = std::max<u32>(b.dims, 2);
            b.fileMul[0] = w;
            b.fileMul[1] = h;
            Channel ch = make(0, p.comp);
            ch.mul = 100.0 / (p.comp == 0 ? w : h);
            ch.add = 0.0;
            b.ch.push_back(ch);
            continue;
        }
        if (p.conv == PConv::Color) {
            b.dims = 4;
            for (u32 c = 0; c < 4; ++c) {
                Channel ch = make(c, static_cast<u8>(c));
                ch.conv = c < 3 ? Conv::SrgbToLinear : Conv::Linear;
                ch.mul = 1.0; ch.add = 0.0;
                ch.lo = 0.0; ch.hi = 1.0;
                b.ch.push_back(ch);
            }
            continue;
        }
        if (vector && p.tcomp == 0xFF) {
            b.dims = std::max(b.dims, comps);
            for (u32 c = 0; c < comps; ++c) b.ch.push_back(make(c, static_cast<u8>(c)));
            continue;
        }
        Channel ch = make(p.tcomp == 0xFF ? 0u : p.tcomp, p.comp);
        switch (p.conv) {
            case PConv::Bool: ch.conv = Conv::Bool; break;
            case PConv::Enum: ch.conv = Conv::Enum; ch.map = p.map; ch.mapN = p.mapN; break;
            case PConv::Seconds: ch.mul = p.k * fps; break;
            case PConv::BlocksW: ch.conv = Conv::Reciprocal; ch.mul = w; break;
            case PConv::BlocksH: ch.conv = Conv::Reciprocal; ch.mul = h; break;
            case PConv::PxPercentMax: ch.mul = 100.0 / std::max(w, h); break;
            case PConv::PxPercentMin: ch.mul = 100.0 / std::min(w, h); break;
            default: break;
        }
        if (spec.type == ParamType::Int && ch.conv == Conv::Linear) ch.conv = Conv::Round;
        b.dims = std::max<u32>(b.dims, std::max<u32>(dims, static_cast<u32>(p.comp) + 1));
        b.ch.push_back(ch);
    }
    if (!named) b.label += "#" + std::to_string(ae);
    if (b.ch.empty() && b.unsupported.empty()) b.unsupported = "parâmetro sem equivalente no Aurea";
    return b;
}

} // namespace detail

const char* aurea_effect_for(std::string_view m) noexcept {
    const detail::ERule* r = detail::find_effect_rule(m);
    return r ? r->key : nullptr;
}

u32 table_size() noexcept { return detail::rule_count(); }

std::vector<std::string> mapping_problems(const EffectRegistry& registry) {
    std::vector<std::string> out;
    for (u32 i = 0; i < detail::rule_count(); ++i) {
        const detail::ERule& r = detail::rule_at(i);
        if (!r.key) continue;
        const ParameterRegistry* specs = registry.params(effect_type_id(r.key));
        if (!specs) { out.push_back(std::string(r.ae) + ": chave " + r.key + " não existe"); continue; }
        for (u32 k = 0; k < r.paramCount; ++k) {
            const detail::PRule& p = r.params[k];
            if (p.conv == detail::PConv::None || !p.id) continue;
            if (specs->find(p.id) == kInvalidIndex) out.push_back(std::string(r.ae) + ": parâmetro " + p.id + " não existe em " + r.key);
        }
        for (u32 k = 0; k < r.fixedCount; ++k)
            if (specs->find(r.fixed[k].id) == kInvalidIndex)
                out.push_back(std::string(r.ae) + ": fixo " + r.fixed[k].id + " não existe em " + r.key);
    }
    return out;
}

} // namespace aurea::ae
