// =============================================================================
//  Aurea / platform / ios / app / EffectsHuman.swift
//
//  A CAMADA HUMANA DOS EFEITOS — porte fiel de
//  `android/.../editor/panels/EffectsHuman.kt` + `effects/EffectCatalogMeta.kt`.
//
//  O motor não publica "principal/avançado" nem o nome de gente: publica o
//  `typeId`, que é o FNV-1a 32 da chave estável ("aurea.blur.gaussian"). A
//  tabela abaixo é indexada pelo MESMO hash, então trocar o nome exibido no
//  motor não a quebra; efeito fora da tabela cai na regra padrão (rótulo do
//  motor, primeiros N parâmetros).
//
//  ParamFlags cross the ObjC bridge. EffectsView applies the same hidden and
//  animatable flags as Android; this table controls labels and presentation.
// =============================================================================
import Foundation
import SwiftUI

// =============================================================================
// O índice da tabela: o mesmo hash do motor
// =============================================================================

/// FNV-1a 32 da chave — bits iguais ao `aurea::effect_type_id` (o `typeId`).
func fxEffectTypeId(_ key: String) -> UInt32 {
    var h: UInt32 = 0x811C_9DC5
    for byte in key.utf8 {
        h ^= UInt32(byte)
        h = h &* 16_777_619
    }
    return h
}

let fxColorStudioGradeType = fxEffectTypeId("aurea.color.studio_grade")
let fxColorStudioLookType = fxEffectTypeId("aurea.color.studio_look")
private let FxColorGradeType = fxEffectTypeId("aurea.color.grade")

func fxColorParamSpecType(_ typeId: UInt32) -> UInt32 {
    switch typeId {
    case fxColorStudioGradeType, fxColorStudioLookType: return FxColorGradeType
    default: return typeId
    }
}

func fxColorStudioPrincipal(_ typeId: UInt32) -> [Int] {
    switch typeId {
    case fxColorStudioGradeType, fxColorStudioLookType: return FxTableById[typeId]?.principal ?? []
    default: return []
    }
}

/// A busca não distingue acento nem caixa ("saturacao" acha "Saturação").
func fxNormalizeSearch(_ s: String) -> String {
    let folded = s.folding(options: [.diacriticInsensitive, .caseInsensitive], locale: Locale(identifier: "pt_BR"))
    return folded.trimmingCharacters(in: .whitespacesAndNewlines).lowercased()
}

// =============================================================================
// Como UM parâmetro aparece
// =============================================================================

/// Rótulo humano, fator de exibição (motor × [scale] = o que a pessoa vê),
/// sufixo ("%", "°", "px", "x") e casas FIXAS. Nulo = regra padrão.
struct FxParamHuman {
    var label: String? = nil
    var scale: Float? = nil
    var suffix: String? = nil
    var decimals: Int? = nil
}

/// Um efeito do catálogo em linguagem de gente. [principal] = índices dos
/// parâmetros mostrados de cara, NA ORDEM da lista; o resto vai para "Avançado".
/// Nulo = regra padrão (até 6 mostra tudo; acima, os 5 primeiros).
struct FxEffectHuman {
    var name: String? = nil
    var keywords: String = ""
    var principal: [Int]? = nil
    var params: [Int: FxParamHuman] = [:]
    /// Efeito que será PAGO numa versão futura (grátis nesta): selo "Grátis por enquanto" e o
    /// aviso ao adicionar. A troca para pago é só aqui (sem cobrança agora). Par do Android.
    var futurePaid: Bool = false
}

private let FX_DEFAULT_PRINCIPAL = 5
private let FX_SHOW_ALL_UP_TO = 6

private let FxPercent0 = FxParamHuman(scale: 100, suffix: "%", decimals: 0)

/// As 12 células da matriz (linha = canal de saída, coluna = de onde vem). Uma
/// frase por célula: "Vermelho do verde" não se monta por concatenação.
private let FxMatrixLabels = [
    "fx_matrix_rr", "fx_matrix_rg", "fx_matrix_rb", "fx_matrix_ro",
    "fx_matrix_gr", "fx_matrix_gg", "fx_matrix_gb", "fx_matrix_go",
    "fx_matrix_br", "fx_matrix_bg", "fx_matrix_bb", "fx_matrix_bo",
]

/// A TABELA. A ordem da declaração é a ordem do catálogo (não depende do
/// idioma — ordenar pelo nome traduzido reordenaria a lista ao trocar de
/// língua).
private let FxCopyParams = Dictionary(uniqueKeysWithValues: [
        "fxl_count", "repeat_distribution", "fxl_spacing", "fxl_columns",
        "fxl_radius", "copies_end_layout", "copies_morph", "fxl_rotation_per_copy",
        "copies_scale", "copies_scatter_xyz", "copies_scatter_angle", "fxl_seed",
        "copies_focus", "copies_focus_radius", "copies_focus_scale", "copies_progress",
        "copies_stagger_width", "copies_color_start", "copies_color_end", "copies_color_mix",
        "copies_data_toggle", "copies_data_scale",
    ].enumerated().map { (index, key) in (index, FxParamHuman(label: key)) })
private let FxCopyKeywords = "replicator repeater array randomize proximity stagger color copies morph layout data repetir duplicar copias dispersar animar"
private let FxCopyEffectTypes = Set(["aurea.3d.replicator", "aurea.repeat.arrange"].map { fxEffectTypeId($0) })
func fxIsCopyLayoutEffect(_ type: UInt32) -> Bool { FxCopyEffectTypes.contains(type) }

private let FxColorGradeParams: [Int: FxParamHuman] = [
    1: FxParamHuman(label: "grade_temperature", decimals: 0),
    2: FxParamHuman(label: "grade_tint", decimals: 0),
    3: FxParamHuman(label: "grade_exposure", suffix: "EV", decimals: 2),
    4: FxParamHuman(label: "grade_contrast", decimals: 0),
    11: FxParamHuman(label: "grade_saturation", decimals: 0),
    12: FxParamHuman(label: "grade_vibrance", decimals: 0),
    76: FxParamHuman(label: "grade_intensity", decimals: 0),
]

private let FxPsykoParams = Dictionary(uniqueKeysWithValues: [
    "fx_intensidade", "fx_frequencia", "psyko_color_cycles", "fxl_phase", "fxl_phase_speed",
    "psyko_source_detail", "fx_saturacao", "fx_brilho",
].enumerated().map { ($0.offset, FxParamHuman(label: $0.element)) })

private let FxTable: [(key: String, effect: FxEffectHuman)] = [
    ("aurea.stylize.psyko_blobs", FxEffectHuman(
        keywords: "psyko blobs s_psykoblobs psychedelic color cycles manchas cores psicodelico",
        principal: [0, 1, 2, 3, 4], params: FxPsykoParams.merging(
            [8: FxParamHuman(label: "fxl_seed"), 9: FxParamHuman(label: "fxl_pattern_detail")]) { _, new in new })),
    ("aurea.stylize.psyko_stripes", FxEffectHuman(
        keywords: "psyko stripes strips psykostrips s_psykostripes psychedelic color cycles listras faixas cores psicodelico",
        principal: [0, 1, 8, 2, 3, 4], params: FxPsykoParams.merging(
            [8: FxParamHuman(label: "fxl_pattern_rotation")]) { _, new in new })),
    ("aurea.3d.replicator", FxEffectHuman(name: "fx_model_repeat", keywords: FxCopyKeywords, params: FxCopyParams)),
    ("aurea.repeat.arrange", FxEffectHuman(name: "fx_copy_arrange", keywords: FxCopyKeywords, params: FxCopyParams)),
    ("aurea.3d.toon", FxEffectHuman(name: "fx_model_toon", keywords: "cel toon cartoon anime pintura faixas modelo",
        params: [0: FxParamHuman(label: "toon_bands")])),
    ("aurea.transition.ink_bloom", FxEffectHuman(name: "fx_ink_bloom", keywords: "nanquim tinta ink bloom drip splatter spill mancha revelar respingo",
        principal: [0, 1, 2, 3, 4, 7, 5, 6],
        params: [0: FxParamHuman(label: "ink_expansion"), 1: FxParamHuman(label: "fxl_mode"),
                 2: FxParamHuman(label: "fxl_center"), 3: FxParamHuman(label: "ink_drops"),
                 4: FxParamHuman(label: "ink_fibers"), 5: FxParamHuman(label: "fxl_softness"),
                 6: FxParamHuman(label: "fxl_seed"), 7: FxParamHuman(label: "ink_color")])),
    ("aurea.transition.radial_wipe_reference", FxEffectHuman(name: "fx_ref_radial_wipe_name",
        keywords: "radial wipe varredura abertura circular horario anti horario both", principal: [0, 1, 2, 3, 4],
        params: [4: FxParamHuman(scale: 1, suffix: "px", decimals: 1)])),
    ("aurea.blur.fast_blur_reference", FxEffectHuman(name: "fx_ref_fast_blur_name", keywords: "fast blur desfoque rapido horizontal vertical", principal: [0, 1, 2],
        params: [0: FxParamHuman(scale: 1, suffix: "px", decimals: 1)])),
    // AE reference batch A.
    ("aurea.blur.radial_blur_reference", FxEffectHuman(name: "fx_name_radial_blur",
        keywords: "desfoque radial radial blur zoom blur spin giro rotacional velocidade after effects", principal: [0, 1, 2, 3, 4],
        params: [0: FxParamHuman(decimals: 1), 4: FxParamHuman(decimals: 0)])),
    ("aurea.transition.card_wipe_reference", FxEffectHuman(name: "fx_ref_card_wipe_name",
        keywords: "card wipe abertura de cartao cartoes cartas virar flip transicao 3d after effects", principal: [0, 1, 4, 5, 7, 9])),
    ("aurea.3d.card_dance_reference", FxEffectHuman(name: "fx_ref_card_dance_name",
        keywords: "card dance danca de cartas cartoes gradiente 3d grade mosaico after effects", principal: [1, 2, 4, 6, 7])),
    ("aurea.time.posterize_reference", FxEffectHuman(name: "fx_name_posterize_time",
        keywords: "posterize time posterizar tempo taxa quadros stop motion animacao after effects", principal: [0],
        params: [0: FxParamHuman(label: "fx_quadros_segundo", suffix: "fps", decimals: 2)])),
    ("aurea.time.time_displacement_reference", FxEffectHuman(name: "fx045d_name_time_displacement",
        keywords: "time displacement deslocamento no tempo deslocamento temporal slit scan fenda atraso mapa luminancia brilho after effects ae",
        principal: [0, 1, 2, 3], params: [1: FxParamHuman(decimals: 2), 2: FxParamHuman(decimals: 2)])),
    ("aurea.stylize.radial_shadow_reference", FxEffectHuman(name: "aefx_name_radial_shadow",
        keywords: "radial shadow sombra radial luz pontual projetada after effects", principal: [0, 1, 2, 3, 4, 5, 6, 7, 8])),
    ("aurea.distort.upscale_reference", FxEffectHuman(name: "aefx_name_upscale",
        keywords: "upscale ampliar ampliacao preservacao detalhes super resolucao escala aumentar resolucao sd hd after effects", principal: [0, 3])),
    // AE reference batch C.
    ("aurea.generate.extrude_reference", FxEffectHuman(name: "refc_extrude_name",
        keywords: "extrude extrusao vetor texto forma mascara 3d ponto de fuga camera plugin everything", principal: [2, 4, 5, 10, 14, 15])),
    ("aurea.ai.depth_field_reference", FxEffectHuman(name: "refc_depth_field_name",
        keywords: "depth of field profundidade de campo desfoque foco plano focal ia after effects", principal: [0, 1, 2, 3])),
    ("aurea.distort.smear_mask_reference", FxEffectHuman(name: "refc_smear_name",
        keywords: "smear mancha mascara origem limite esticar deformar after effects", principal: [0, 1, 2, 3, 4, 5, 6, 7])),
    ("aurea.glitch.glitchify_reference", FxEffectHuman(name: "fx_name_glitchify",
        keywords: "glitchify glitch defeito digital transicao canal corrupcao fatia bloco compressao cinema spice", principal: [0, 1, 2, 3])),
    ("aurea.stylize.drop_shadow_reference", FxEffectHuman(name: "fx_name_drop_shadow", keywords: "drop shadow sombra projetada distancia suavidade", principal: [0, 1, 2, 3, 4, 5],
        params: [1: FxParamHuman(scale: 1, suffix: "%", decimals: 0), 2: FxParamHuman(suffix: "°", decimals: 0),
            3: FxParamHuman(scale: 1, suffix: "px", decimals: 1), 4: FxParamHuman(scale: 1, suffix: "px", decimals: 1)])),
    ("aurea.blur.sharpen_reference", FxEffectHuman(name: "fx_name_sharpen", keywords: "sharpen nitidez detalhe", principal: [0])),
    ("aurea.stylize.find_edges_reference", FxEffectHuman(name: "fx_name_find_edges", keywords: "find edges detectar bordas contorno", principal: [0, 1])),
    ("aurea.transition.block_dissolve_reference", FxEffectHuman(name: "fx_ref_block_name", keywords: "block dissolve dissolver blocos transicao", principal: [0, 1, 2, 3, 4])),
    ("aurea.distort.wave_warp_reference", FxEffectHuman(name: "fx_name_wave_warp", keywords: "wave warp onda senoide agua", principal: [0, 1, 2, 3, 4, 5, 6, 7],
        params: [4: FxParamHuman(scale: 1, suffix: "Hz", decimals: 2)])),
    ("aurea.distort.turbulent_displace_reference", FxEffectHuman(name: "fx_name_turbulent_displace", keywords: "turbulent displace turbulencia ruido calor agua", principal: [0, 1, 2, 3, 4, 5],
        params: [0: FxParamHuman(label: "fxl_displacement_type"), 4: FxParamHuman(scale: 1, suffix: "", decimals: 1)])),
    ("aurea.stylize.pixel_encoder", FxEffectHuman(keywords: "pixel encoder pixel_encoder megakrunch ascii letras grunge", principal: [0, 1, 2, 3, 4])),
    ("aurea.stylize.pix_dither", FxEffectHuman(keywords: "pixdither pix dither pontilhado paleta atkinson bayer", principal: [0, 1, 2])),
    ("aurea.time.low_fps", FxEffectHuman(keywords: "low fps stop motion travado quadros choppy tremido", principal: [0, 1, 3])),
    ("aurea.light.glow_scan", FxEffectHuman(keywords: "glow scan varredura scanner faixa de luz brilho light sweep shine logo", principal: [0, 1, 5, 8])),
    ("aurea.color.luma_posterize", FxEffectHuman(name: "fx_name_refined_posterize", keywords: "posterize")),
    ("aurea.color.luma_hue_cycle", FxEffectHuman(name: "fx_name_refined_pseudocolor", keywords: "pseudocolor")),
    ("aurea.color.silver_retention", FxEffectHuman(name: "fx_name_refined_bleachbypass", keywords: "bleachbypass")),
    ("aurea.stylize.optical_vignette", FxEffectHuman(name: "fx_name_refined_vignette", keywords: "vignette")),
    ("aurea.blur.photographic", FxEffectHuman(name: "fx_name_refined_blur", keywords: "blur")),
    ("aurea.blur.rgb_channels", FxEffectHuman(name: "fx_name_refined_blurchannels", keywords: "blurchannels")),
    ("aurea.blur.chroma_luma", FxEffectHuman(name: "fx_name_refined_blurchroma", keywords: "blurchroma")),
    ("aurea.blur.photographic_direction", FxEffectHuman(name: "fx_name_refined_blurdirectional", keywords: "blurdirectional")),
    ("aurea.blur.transform_motion", FxEffectHuman(name: "fx_name_refined_blurmotion", keywords: "blurmotion")),
    ("aurea.blur.prism_defocus", FxEffectHuman(name: "fx_name_refined_defocusprism", keywords: "defocusprism")),
    ("aurea.blur.edge_masked", FxEffectHuman(name: "fx_name_refined_edgeblur", keywords: "edgeblur")),
    ("aurea.blur.detail_sharpen", FxEffectHuman(name: "fx_name_refined_sharpen", keywords: "sharpen")),
    ("aurea.blur.soft_focus", FxEffectHuman(name: "fx_name_refined_softfocus", keywords: "softfocus")),
    ("aurea.light.chromatic_halo", FxEffectHuman(name: "fx_name_refined_glow", keywords: "glow")),
    ("aurea.light.shadow_halo", FxEffectHuman(name: "fx_name_refined_glowdarks", keywords: "glowdarks")),
    ("aurea.light.outline_halo", FxEffectHuman(name: "fx_name_refined_glowedges", keywords: "glowedges")),
    ("aurea.stylize.sinusoidal_scanlines", FxEffectHuman(name: "fx_name_refined_scanlines", keywords: "scanlines")),
    ("aurea.stylize.sinusoidal_scanlines_mono", FxEffectHuman(name: "fx_name_refined_scanlinesmono", keywords: "scanlinesmono")),
    ("aurea.stylize.radial_screen", FxEffectHuman(name: "fx_name_refined_halftone", keywords: "halftone")),
    ("aurea.stylize.radial_screen_color", FxEffectHuman(name: "fx_name_refined_halftonecolor", keywords: "halftonecolor")),
    ("aurea.stylize.chromatic_edges", FxEffectHuman(name: "fx_name_refined_edgedetect", keywords: "edgedetect")),
    ("aurea.distort.optical_fisheye", FxEffectHuman(name: "fx_name_refined_warpfisheye", keywords: "warpfisheye")),
    ("aurea.distort.optical_lens", FxEffectHuman(name: "fx_name_refined_warpmagnify", keywords: "warpmagnify")),
    ("aurea.distort.repeated_transform", FxEffectHuman(name: "fx_name_refined_warprepeat", keywords: "warprepeat")),
    ("aurea.transition.circular_aperture", FxEffectHuman(name: "fx_name_refined_wipecircle", keywords: "wipecircle")),
    ("aurea.distort.projective_pin", FxEffectHuman(name: "fx_name_refined_warpcornerpin", keywords: "warpcornerpin")),
    ("aurea.distort.plane_perspective", FxEffectHuman(name: "fx_name_refined_warpperspective", keywords: "warpperspective")),
    ("aurea.stylize.photographic_grain", FxEffectHuman(name: "fx_name_refined_grain", keywords: "grain")),
    ("aurea.distort.refraction", FxEffectHuman(name: "fx_name_refined_distort", keywords: "distort")),
    ("aurea.distort.refraction_rgb", FxEffectHuman(name: "fx_name_refined_distortrgb", keywords: "distortrgb")),
    ("aurea.light.exposure_streaks", FxEffectHuman(name: "fx_name_refined_streaks", keywords: "streaks")),
    ("aurea.stylize.jpeg_compression_damage", FxEffectHuman(name: "fx_name_refined_jpegdamage", keywords: "jpegdamage")),
    ("aurea.light.spectral_glint", FxEffectHuman(name: "fx_name_refined_glint", keywords: "glint")),
    ("aurea.light.diffraction_glare", FxEffectHuman(name: "fx_name_refined_glare", keywords: "glare")),
    ("aurea.light.outline_rays", FxEffectHuman(name: "fx_name_refined_edgerays", keywords: "edgerays")),
    ("aurea.stylize.photochemical_film_damage", FxEffectHuman(name: "fx_name_refined_filmdamage", keywords: "filmdamage")),
    ("aurea.light.spectral_aura", FxEffectHuman(name: "fx_name_refined_glowaura", keywords: "glowaura")),
    ("aurea.light.displaced_halo", FxEffectHuman(name: "fx_name_distance_halo", keywords: "distance halo brilho contorno faixa")),
    ("aurea.light.multiscale_glow", FxEffectHuman(name: "fx_name_multiscale_glow", keywords: "multiscale glow brilho escala fino largo bloom")),
    ("aurea.light.prismatic_glints", FxEffectHuman(name: "fx_name_prismatic_glints", keywords: "prismatic glints reflexos dispersao prisma rainbow")),
    ("aurea.light.light_leak", FxEffectHuman(name: "fx_name_light_leak", keywords: "light leak vazamento luz filme pelicula")),
    ("aurea.stylize.film_profile_grain", FxEffectHuman(name: "fx_name_film_profile_grain", keywords: "grain ruido grao pelicula film profile")),
    ("aurea.transition.blur_dissolve", FxEffectHuman(name: "fx_name_blur_dissolve", keywords: "blur dissolve dissolucao desfoque transicao")),
    ("aurea.color.space_transform", FxEffectHuman(name: "fx_name_space_transform", keywords: "ocio aces color space transform transformacao espaco cor srgb p3")),
    ("aurea.distort.sine_waves", FxEffectHuman(name: "fx_name_sine_waves", keywords: "sine waves ondas senoidais frequencia amplitude wave warp")),
    ("aurea.blur.motion_curves", FxEffectHuman(name: "fx_name_motion_curve_blur", keywords: "blurmocurves motion curve blur desfoque curvas movimento obturador")),
    ("aurea.distort.polar_kaleidoscope", FxEffectHuman(name: "fx_name_polar_kaleidoscope", keywords: "kaleidopolar caleidoscopio polar cilindro fatias espelho")),
    ("aurea.color.duotone", FxEffectHuman(name: "fx_name_duotone", keywords: "duotone duotonico cor tons luma")),
    ("aurea.color.quadtone", FxEffectHuman(name: "fx_name_four_tones", keywords: "quadtone quatro tons quad tone gradiente luminancia")),
    ("aurea.blur.rack_defocus", FxEffectHuman(name: "fx_name_rack_focus", keywords: "rack defocus lens foco rack focus bokeh transicao")),
    ("aurea.light.rainbow_halo", FxEffectHuman(name: "fx_name_refined_glowrainbow", keywords: "glowrainbow")),
    ("aurea.light.glow_rings", FxEffectHuman(name: "fx_name_refined_glowrings", keywords: "glowrings")),
    ("aurea.stylize.analog_tape_damage", FxEffectHuman(name: "fx_name_refined_vhsdamage", keywords: "vhsdamage")),
    ("aurea.color.soft_rgb_threshold", FxEffectHuman(
        name: "fx_name_soft_rgb_threshold",
        keywords: "threshold limiar contraste rgb canais",
        principal: [0, 1, 2, 6],
        params: [
            0: FxParamHuman(label: "fx_limite"),
            1: FxParamHuman(label: "fx_suavidade"),
            2: FxParamHuman(label: "fx_soft_rgb_threshold_offset"),
            3: FxParamHuman(label: "fx_soft_rgb_threshold_red"),
            4: FxParamHuman(label: "fx_soft_rgb_threshold_green"),
            5: FxParamHuman(label: "fx_soft_rgb_threshold_blue"),
            6: FxParamHuman(label: "fx_saturacao"),
        ])),
    ("aurea.color.solarize", FxEffectHuman(
        name: "fx_name_solarize",
        keywords: "solarize solarizar negativo inversão",
        params: [
            0: FxParamHuman(label: "fx_limite"),
            1: FxParamHuman(label: "fx_saturacao"),
            2: FxParamHuman(label: "fx_inverter"),
            3: FxParamHuman(label: "fx_brilho"),
            4: FxParamHuman(label: "fx_sombras"),
        ])),
    ("aurea.color.threshold", FxEffectHuman(keywords: "threshold limiar limite preto e branco duas cores 2 cores", principal: [0, 1])),
    ("aurea.color.posterize", FxEffectHuman(keywords: "posterize posterizar niveis tons reduzir cores", principal: [0, 1])),
    ("aurea.color.palettize", FxEffectHuman(keywords: "palettize paleta gameboy game boy nes pico-8 cga lospec gimp gpl hex retro pontilhado dither oklab", principal: [0, 2, 4])),
    ("aurea.glitch.video_glitch", FxEffectHuman(keywords: "bcc glitch video continuum blocos flicker tremor", principal: [0, 1, 2, 3, 55])),
    ("aurea.distort.displace_transform", FxEffectHuman(keywords: "displace displacer pro mapa escala rotacao aberracao", principal: [0, 1, 2, 3, 4], params: [1: FxParamHuman(label: "fx_deslocamento"), 2: FxParamHuman(label: "fx_escala")])),
    ("aurea.light.starglow", FxEffectHuman(keywords: "starglow trapcode estrela brilho star raios shimmer", principal: [0, 1, 2, 9, 15], params: [0: FxParamHuman(label: "fx_comprimento")])),
    ("aurea.distort.lens_gradient", FxEffectHuman(name: "fx_name_map_refraction", keywords: "distort lente lens refracao matte", principal: [0, 2, 4, 5, 6])),
    ("aurea.transition.wipe_flux", FxEffectHuman(keywords: "wipeflux s_wipeflux sapphire fluxo bolhas transicao", principal: [0, 1, 3, 8, 9], params: [5: FxParamHuman(scale: 1, suffix: "", decimals: 3)])),
    ("aurea.transition.wipe_plasma", FxEffectHuman(name: "fx_name_plasma_wipe", keywords: "wipeplasma plasma filamentos transicao", principal: [0, 1, 3, 8, 9], params: [5: FxParamHuman(scale: 1, suffix: "", decimals: 3)])),
    ("aurea.move.autobeat", FxEffectHuman(keywords: "beat batida audio música music pulso sync", principal: [0, 1, 2, 3])),
    ("aurea.move.path", FxEffectHuman(name: "beta_move_path", keywords: "move along path caminho vetor trajetória percurso orientar", principal: [0, 1, 2, 3, 4, 5])),
    ("aurea.distort.bender", FxEffectHuman(name: "fx_name_bender", keywords: "bender bend curve curvar pontos", principal: [0, 1, 2, 3])),
    ("aurea.distort.bend_arc", FxEffectHuman(name: "fx27_name_bend", keywords: "bend curvar arco arc curve dobrar curva warp arquear", principal: [0, 1, 2, 3, 4])),
    ("aurea.distort.bend", FxEffectHuman(name: "fx_name_bend", keywords: "bend fold dobra papel", principal: [0, 1, 2, 5])),
    ("aurea.distort.curl", FxEffectHuman(name: "fx_name_curl", keywords: "curl roll enrolar cilindro", principal: [0, 1, 2, 3, 6])),
    ("aurea.distort.page_turn", FxEffectHuman(name: "fx_name_page_turn", keywords: "page turn pagina papel cc", principal: [0, 1, 2, 3, 8])),
    ("aurea.distort.mesh_warp", FxEffectHuman(name: "fx_name_mesh_warp", keywords: "mesh warp malha deformacao grade bezier entortar", principal: [0, 1, 2])),
    ("aurea.distort.puppet", FxEffectHuman(name: "fx_name_puppet", keywords: "puppet fantoche pino pin marionete rig autorig 2d autoanimacao png personagem deformar arap", principal: [0, 1, 2])),
    ("aurea.rig.face", FxEffectHuman(name: "fx_name_face_rig", keywords: "rig rosto face live2d anime piscar olho boca falar virar cabeca acenar respirar sobrancelha sorriso personagem 2d", principal: [0, 1, 2, 3, 4, 5])),
    ("aurea.rig.deformers", FxEffectHuman(name: "fx_name_deformers", keywords: "deformadores deformer warp live2d rig grade dobrar cabeca virar cabelo balancar respirar pendulo fisica keyform parametro personagem 2d", principal: [])),
    ("aurea.rig.part", FxEffectHuman(name: "fx_name_face_rig_part", keywords: "rig parte live2d camada profundidade controle", principal: [1, 2])),
    ("aurea.distort.headbop", FxEffectHuman(name: "fx_name_headbop", keywords: "headbop head bop cabeça balançar batida musica ritmo danca dancar pessoa beat nod groove", principal: [0, 1, 2, 3, 13])),
    ("aurea.distort.liquid_glass", FxEffectHuman(name: "fx_name_liquid_glass", keywords: "liquid glass vidro liquido lente refracao glassmorphism", principal: [0, 1, 2, 3, 5])),
    ("aurea.stylize.liquid_lens", FxEffectHuman(name: "fxlg_name", keywords: "liquid glass vidro liquido lente refracao glassmorphism capsula ajuste transparente", principal: [2, 3, 4, 0, 1, 6, 8])),
    ("aurea.transition.noise_dissolve", FxEffectHuman(name: "fx_name_noise_dissolve", keywords: "dissolve dissolver ruido queimar desintegrar", principal: [0, 1, 3, 8, 10])),
    ("aurea.stylize.eight_bit", FxEffectHuman(name: "fx_name_eight_bit", keywords: "8 bit 8bit pixel retro dither pontilhado game", principal: [0, 1, 2, 3])),
    ("aurea.glitch.jpeg_codec", FxEffectHuman(keywords: "jpeg glitch compression compressao dct quantization dano", principal: [0, 1, 2, 4, 5])),
    ("aurea.glitch.analog_signal", FxEffectHuman(keywords: "signal analog analogico ntsc pal vhs television", principal: [0, 1, 2, 3, 4])),
    ("aurea.light.deep_glow_2", FxEffectHuman(keywords: "deep glow 2 brilho bloom halo", principal: [0, 1, 2, 3, 13])),
    ("aurea.light.shadow_studio_3", FxEffectHuman(keywords: "shadow studio 3 sombra long radial inner", principal: [0, 1, 2, 3, 4])),
    ("aurea.generate.tracery", FxEffectHuman(keywords: "tracery color detection boxes rastreio cor conexoes", principal: [0, 1, 3, 7, 14], params: [2: FxParamHuman(decimals: 2)])),
    ("aurea.text.transform", FxEffectHuman(name: "text_transform_name", keywords: "text transform texto transformar letras palavras linhas intervalo fase", principal: Array(0...17))),
    // 0.4.6: o animador completo (referência: animador de texto do After Effects). Par do Android.
    ("aurea.text.animator_pro", FxEffectHuman(name: "text_animator_pro_name", keywords: "text animator pro animador texto avancado after effects seletor intervalo indice oscilacao wiggly ancora matiz linhas", principal: Array(0...43))),
    ("aurea.text.progress", FxEffectHuman(name: "text_progress_name", keywords: "text progress progresso texto digitar typewriter cursor", principal: Array(0...3))),
    ("aurea.text.randomizer", FxEffectHuman(name: "text_randomizer_name", keywords: "text randomizer aleatorio decodificar decode senha censura caracteres", principal: Array(0...6))),
    ("aurea.text.spacing", FxEffectHuman(name: "text_spacing_name", keywords: "text spacing espacamento letras linhas tracking entrelinha", principal: Array(0...1))),
    ("aurea.text.animator", FxEffectHuman(name: "text_animator_name", keywords: "text animator animador texto letras palavras linhas cor blur desfoque random aleatorio", principal: Array(0...23))),
    ("aurea.stylize.bevel_alpha", FxEffectHuman(name: "bevel_alpha_name", keywords: "bevel alpha bisel alfa relevo texto borda", principal: Array(0...4))),
    ("aurea.color.gradient_map", FxEffectHuman(name: "gradient_map_name", keywords: "gradient map mapa degrade gradiente texto cor tritone cc toner", principal: Array(0...4))),
    ("aurea.text3d.layout", FxEffectHuman(keywords: "letter rotation letras rotacao delay atraso cylinder twist random aleatorio",
        principal: [0, 1, 2, 12, 13, 9, 10])),
    // Formas 3D: o mesmo layout, parte a parte (mesmos índices do Text 3D Layout).
    ("aurea.shape3d.layout", FxEffectHuman(keywords: "shape parts partes forma 3d rotation rotacao delay atraso spread espalhar explodir twist random aleatorio",
        principal: [0, 1, 2, 12, 13, 9, 4])),
    // Nuvem 3D (10/12/2026): o kit de céu da nuvem (seções Tipo · Forma · Luz · Movimento · Realismo).
    ("aurea.shape3d.cloud", FxEffectHuman(name: "fx_name_cloud3d", keywords: "nuvem nuvens ceu sky cloud clouds cumulo cumulus estrato stratus cirro cirrus tempestade storm neblina fog nevoa mist fumaca smoke poeira dust cinzas ash bigorna anvil 3d")),
    // Efeitos 3D (beta 12/10/2026): partes do objeto 3D, Shatter e Stroke.
    ("aurea.3d.part_transform", FxEffectHuman(name: "fx3d_name_part_transform",
        keywords: "animar parte 3d animate part mover girar escala objeto modelo forma keyframe peca", principal: Array(0...7))),
    ("aurea.3d.spacing", FxEffectHuman(name: "fx3d_name_spacing", principal: [0])),
    ("aurea.3d.part_hide", FxEffectHuman(name: "fx3d_name_part_hide",
        keywords: "esconder partes 3d hide parts sumir ocultar visibilidade objeto modelo forma peca", principal: Array(0...3))),
    ("aurea.3d.part_texture", FxEffectHuman(name: "fx3d_name_part_texture",
        keywords: "trocar textura 3d swap texture imagem image material parte objeto modelo forma galeria", principal: Array(0...3))),
    ("aurea.3d.shatter", FxEffectHuman(name: "fx3d_name_shatter",
        keywords: "3d shatter quebrar estilhacar explodir explosao pecas vidro cacos shatter break glass", principal: [0, 1, 2, 4, 5, 3])),
    // Explosão (aurea.3d.explode): o objeto 3D inteiro (modelo, forma, texto 3D) em pedaços. Pago (HyperEffectGate).
    ("aurea.3d.explode", FxEffectHuman(name: "fx3d_name_explode",
        keywords: "explosao explodir explode explosion fratura fracture estilhacar shatter pedacos fragments desintegrar disintegrate montar assemble 3d modelo texto forma",
        principal: [0, 1, 4, 7, 9, 12, 14, 19])),
    // Ferramentas de cena 3D (Scene3DTools.swift, 22/12/2026).
    ("aurea.3d.deform", FxEffectHuman(name: "fx3d_name_deform",
        keywords: "deformar deform torcer twist dobrar bend afunilar taper esticar stretch squash onda wave ruido noise esfera sphere bandeira gelatina modificador modifier 3d",
        principal: [0, 1, 2, 3, 13])),
    ("aurea.3d.scatter_surface", FxEffectHuman(name: "fx3d_name_scatter",
        keywords: "espalhar superficie scatter surface distribuir copias instancias grama flores pedras instance distribute grass 3d",
        principal: [0, 1, 7, 13])),
    ("aurea.3d.physics", FxEffectHuman(name: "fx3d_name_physics",
        keywords: "fisica physics queda cair fall gravidade gravity colisao collision empilhar pile rigido rigid quicar bounce letras montar 3d",
        principal: [0, 1, 2, 3])),
    ("aurea.3d.force_field", FxEffectHuman(name: "fx3d_name_force",
        keywords: "force field campo de forca ima magnet atrair attract puxar pull repelir repel afastar push orbita orbit gravidade gravity girar em volta swirl galaxia galaxy 3d",
        principal: [0, 1, 2, 5, 9])),
    ("aurea.camera.motion", FxEffectHuman(name: "fx3d_name_camera_motion",
        keywords: "camera tremor shake mao handheld orbita orbit dolly zoom vertigem vertigo foco focus automatico 3d",
        principal: [0])),
    ("aurea.3d.stroke", FxEffectHuman(name: "fx3d_name_stroke",
        keywords: "3d stroke traco linha contorno caminho mascara circulo espiral neon trapcode write on", principal: [0, 1, 3, 4, 5, 9])),
    // --- Pacote CC (CCEffects.cpp e irmãos): o nome "CC" fica só na busca ---
    ("aurea.distort.kaleidoscope", FxEffectHuman(name: "cc_name_kaleidoscope",
        keywords: "cc kaleida caleidoscopio kaleidoscope espelho mirror simetria symmetry mandala flor flower", principal: [2, 1, 0, 3, 4])),
    ("aurea.distort.sphere_wrap", FxEffectHuman(name: "cc_name_sphere_wrap",
        keywords: "cc sphere esfera sphere globo globe planeta planet bola ball 3d embrulhar wrap", principal: [0, 1, 3, 2, 4, 5])),
    ("aurea.distort.cylinder_wrap", FxEffectHuman(name: "cc_name_cylinder_wrap",
        keywords: "cc cylinder cilindro cylinder tubo tube lata can rolo roll 3d embrulhar wrap", principal: [0, 1, 3, 2, 4, 5])),
    ("aurea.distort.twister", FxEffectHuman(name: "cc_name_twister",
        keywords: "cc twister torcer twist fita ribbon girar espiral spiral virar flip", principal: [0, 1, 2, 3, 4])),
    ("aurea.distort.flow_pinch", FxEffectHuman(name: "cc_name_flow_pinch",
        keywords: "cc flo motion flow fluxo pinca pinch sugar suck buraco negro black hole liquify liquido", principal: [0, 1, 2, 3, 4])),
    ("aurea.distort.griddler", FxEffectHuman(name: "cc_name_griddler",
        keywords: "cc griddler grade grid ladrilhos tiles mosaico mosaic quadrados squares cartoes cards", principal: [2, 3, 0, 1, 4])),
    ("aurea.stylize.repeat_tile", FxEffectHuman(name: "cc_name_repeat_tile",
        keywords: "cc repetile repetir repeat ladrilho tile espelhar mirror expandir expand padrao pattern tijolos bricks", principal: [4, 0, 1, 2, 3, 6])),
    ("aurea.distort.smear", FxEffectHuman(name: "cc_name_smear",
        keywords: "cc smear borrar smear arrastar drag dedo finger liquify esticar stretch", principal: [0, 1, 2, 3])),
    ("aurea.distort.split", FxEffectHuman(name: "cc_name_split",
        keywords: "cc split 2 rasgar split abrir open corte cut fenda slit rachar crack rasgo tear", principal: [0, 1, 2, 3])),
    ("aurea.distort.slant", FxEffectHuman(name: "cc_name_slant",
        keywords: "cc slant inclinar slant italico italic cisalhar shear sombra projetada cast shadow", principal: [0, 1, 2, 3, 4])),
    ("aurea.stylize.tiler", FxEffectHuman(name: "cc_name_tiler",
        keywords: "cc tiler mosaico tiler copias copies repetir repeat grade grid", principal: [0, 1, 2])),
    ("aurea.stylize.hex_tile", FxEffectHuman(name: "cc_name_hex_tile",
        keywords: "cc hextile hexagono hexagon colmeia honeycomb ladrilho tile mosaico mosaic", principal: [2, 0, 1, 3, 4, 5])),
    ("aurea.blur.vector_blur", FxEffectHuman(name: "cc_name_vector_blur",
        keywords: "cc vector blur desfoque vetorial vector blur pinceladas brush strokes pintura painting", principal: [1, 0, 2, 3, 5, 4])),
    ("aurea.light.light_burst", FxEffectHuman(name: "cc_name_light_burst",
        keywords: "cc light burst explosao de luz light burst raios rays brilho glow zoom radial", principal: [0, 1, 2, 3, 4, 5])),
    ("aurea.stylize.star_field", FxEffectHuman(name: "cc_name_star_field",
        keywords: "cc star burst estrelas stars campo field pontos dots espaco space warp voar fly", principal: [1, 3, 4, 0, 2, 5])),
    ("aurea.color.threshold_rgb", FxEffectHuman(name: "cc_name_threshold_rgb",
        keywords: "cc threshold rgb limiar limite threshold canais channels pop art contraste", principal: [0, 1, 2, 3, 4, 5])),
    ("aurea.color.color_offset", FxEffectHuman(name: "cc_name_color_offset",
        keywords: "cc color offset deslocar cor color shift fase phase psicodelico psychedelic matiz hue", principal: [0, 1, 2, 3, 4])),
    ("aurea.stylize.scatter", FxEffectHuman(name: "cc_name_scatter",
        keywords: "cc scatterize espalhar scatter spray grao grain dispersar desintegrar poeira dust", principal: [0, 1, 2, 3, 4])),
    ("aurea.stylize.blobby", FxEffectHuman(name: "cc_name_blobby",
        keywords: "cc blobbylize bolhas blobs liquido liquid gosma goo derretido melt relevo", principal: [1, 2, 0, 3, 5, 6])),
    ("aurea.stylize.glass", FxEffectHuman(name: "cc_name_glass",
        keywords: "cc glass vidro glass relevo emboss refracao refraction bump transparente", principal: [1, 2, 3, 0, 4, 6])),
    ("aurea.stylize.kernel", FxEffectHuman(name: "cc_name_kernel",
        keywords: "cc kernel nucleo kernel convolucao convolution matriz matrix nitidez sharpen relevo emboss bordas edges", principal: [0, 1, 2, 3, 4, 5, 6, 7, 8, 11])),
    ("aurea.light.spotlight", FxEffectHuman(name: "cc_name_spotlight",
        keywords: "cc spotlight holofote spotlight luz light palco stage cone foco focus lanterna", principal: [0, 1, 3, 6, 7, 4])),
    ("aurea.distort.drizzle", FxEffectHuman(name: "cc_name_drizzle",
        keywords: "cc drizzle garoa drizzle chuva rain gotas drops ondas ripples agua water poca puddle", principal: [0, 3, 4, 1, 2, 5])),
    ("aurea.transition.jaws", FxEffectHuman(name: "cc_name_jaws",
        keywords: "cc jaws mandibulas jaws dentes teeth transicao transition abrir open serra saw", principal: [0, 5, 1, 2, 3, 4])),
    ("aurea.transition.scale_wipe", FxEffectHuman(name: "cc_name_scale_wipe",
        keywords: "cc scale wipe esticar stretch varredura wipe riscos streaks transicao transition", principal: [0, 1, 2])),
    ("aurea.transition.radial_scale_wipe", FxEffectHuman(name: "cc_name_radial_scale_wipe",
        keywords: "cc radial scalewipe scale wipe varredura radial radial wipe furo hole escala scale transicao transition", principal: [0, 1, 2])),
    ("aurea.transition.burn_film", FxEffectHuman(name: "cc_name_burn_film",
        keywords: "cc burn film queimar burn filme film fogo fire brasa ember transicao transition", principal: [0, 1, 2])),
    ("aurea.transition.block_load", FxEffectHuman(name: "cc_name_block_load",
        keywords: "cc block load blocos blocks carregar loading pixel jpeg progressivo progressive transicao transition", principal: [0, 1, 2, 3])),
    // --- 0.1.8 BETA 2: Saber (o plugin de sabre/neon) e Luma Dissolve ---
    ("aurea.light.saber", FxEffectHuman(
        keywords: "saber video copilot sabre de luz lightsaber neon energia energy brilho glow raio laser traco stroke contorno outline eletrico electric fogo fire plasma magia magic write on desenhar mascara mask texto",
        principal: [6, 7, 8, 1, 2, 3, 4, 5, 11, 12, 31])),
    ("aurea.transition.luma_dissolve", FxEffectHuman(
        keywords: "luma dissolve dissolveluma dissolver luminancia luminance brilho transicao transition sumir aparecer fade entrada saida gradiente gradient ruido noise queimar burn padrao pattern pixel grao grain blocos blocks hexagonal halftone camuflagem camo chamas flame tinta ink respingos splatter bolinhas polkadot estilhacos shards",
        principal: [0, 3, 1, 10, 2, 8, 9, 5, 12, 13])),
    // --- 0.2.5: Progresso do desenho — corte exato no vetor, varredura nas imagens.
    // Mesmos rótulos e principais do Android (EffectsHuman.kt).
    ("aurea.draw.drawing_progress", FxEffectHuman(
        name: "fx_name_drawing_progress",
        keywords: "avanço do desenho avanco do desenho drawing progress inicio fim progresso do desenho drawing progress write on writeon desenhar desenho draw traco traço stroke contorno linha line art aparar trim path vetor vector caneta pen lapis tinta ink nanquim revelar reveal escrita handwriting caligrafia assinatura signature",
        principal: [5, 0, 1, 2, 3, 4],
        params: [
            0: FxParamHuman(label: "fx_progresso", decimals: 0),
            1: FxParamHuman(label: "fxl_draw_order"),
            2: FxParamHuman(label: "drawprog_reverse"),
            3: FxParamHuman(label: "fxl_tip_softness", decimals: 0),
            4: FxParamHuman(label: "fx_angulo"),
        ])),
    ("aurea.transform", FxEffectHuman(
        name: "fx_name_transform",
        keywords: "transform mover posicao escala girar rotacao opacidade",
        principal: [1, 2, 3, 4],
        params: [
            0: FxParamHuman(label: "fx_pivo"),
            2: FxParamHuman(suffix: "%", decimals: 0),
        ])),
    ("aurea.color.exposure", FxEffectHuman(
        name: "fx_name_exposure",
        keywords: "exposure luz clarear escurecer gama gamma",
        principal: [0],
        params: [
            0: FxParamHuman(suffix: "", decimals: 2),
            1: FxParamHuman(label: "fx_compensacao", scale: 100, suffix: "%", decimals: 0),
            2: FxParamHuman(label: "fx_tons_medios", decimals: 2),
            3: FxParamHuman(label: "fx_aplicar_em"),
        ])),
    ("aurea.color.brightness_contrast", FxEffectHuman(
        name: "fx_name_brightness_contrast",
        keywords: "brightness contrast clarear",
        params: [0: FxParamHuman(decimals: 0), 1: FxParamHuman(decimals: 0)])),
    ("aurea.color.saturation", FxEffectHuman(
        name: "fx_name_saturation",
        keywords: "saturation cor viva preto e branco desbotar",
        params: [0: FxParamHuman(decimals: 0)])),
    ("aurea.color.tint", FxEffectHuman(
        name: "fx_name_tint",
        keywords: "tint colorir duotone cc toner",
        params: [
            0: FxParamHuman(label: "fx_cor_sombras"),
            1: FxParamHuman(label: "fx_cor_luzes"),
        ])),
    ("aurea.color.matrix", FxEffectHuman(
        name: "fx_name_color_matrix",
        keywords: "matriz de cor channel mixer rgb canais shift channels",
        principal: [0, 5, 10],
        params: (0..<12).reduce(into: [Int: FxParamHuman]()) { out, i in
            // Coluna 3 é o deslocamento (%); as outras, o ganho (×).
            out[i] = i % 4 == 3
                ? FxParamHuman(label: FxMatrixLabels[i], scale: 100, suffix: "%", decimals: 0)
                : FxParamHuman(label: FxMatrixLabels[i], suffix: "x", decimals: 2)
        })),
    ("aurea.color.levels", FxEffectHuman(
        name: "fx_name_levels",
        keywords: "levels niveis preto branco",
        principal: [0, 1, 2],
        params: [
            0: FxParamHuman(label: "fx_ponto_preto", decimals: 0),
            1: FxParamHuman(label: "fx_ponto_branco", decimals: 0),
            2: FxParamHuman(label: "fx_tons_medios", decimals: 2),
            3: FxParamHuman(decimals: 0),
            4: FxParamHuman(decimals: 0),
        ])),
    ("aurea.color.curves", FxEffectHuman(name: "fx_name_curves", keywords: "curves curva tons")),
    ("aurea.blur.gaussian", FxEffectHuman(
        name: "fx_name_gaussian_blur",
        keywords: "blur gaussian gaussiano borrar embacar",
        principal: [0, 1],
        params: [
            0: FxParamHuman(label: "fx_intensidade"),
            1: FxParamHuman(label: "fx_direcao"),
            2: FxParamHuman(label: "fx_esticar_bordas"),
        ])),
    ("aurea.blur.sharpen", FxEffectHuman(name: "fx_name_sharpen", keywords: "sharpen nitidez realcar detalhe")),
    ("aurea.light.glow", FxEffectHuman(
        name: "fx_name_glow",
        keywords: "glow brilho luz neon",
        principal: [2, 1, 0, 3],
        params: [
            0: FxParamHuman(label: "fx_limite"),
            2: FxParamHuman(suffix: "x", decimals: 1),
        ])),
    ("aurea.stylize.motion_tile", FxEffectHuman(
        name: "fx_name_motion_tile",
        keywords: "motion tile azulejos repetir ladrilho mosaico tijolo fase espelhar parede de video",
        principal: [10, 1, 2, 5, 7],
        params: [
            0: FxParamHuman(label: "fx_centro"),
            1: FxParamHuman(label: "fx_mt_largura_ladrilho"),
            2: FxParamHuman(label: "fx_mt_altura_ladrilho"),
            3: FxParamHuman(label: "fx_mt_largura_saida"),
            4: FxParamHuman(label: "fx_mt_altura_saida"),
            5: FxParamHuman(label: "fx_mt_espelhar_bordas"),
            7: FxParamHuman(label: "fx_fase"),
            8: FxParamHuman(label: "fx_mt_fase_horizontal"),
            10: FxParamHuman(label: "fx_escala", suffix: "%", decimals: 1),
        ])),
    ("aurea.key.luma", FxEffectHuman(
        name: "fx_name_luma_key",
        keywords: "chave de luma luma key remover preto branco",
        params: [
            0: FxParamHuman(label: "fx_remover"),
            1: FxParamHuman(label: "fx_limite"),
        ])),
    ("aurea.key.chroma", FxEffectHuman(
        name: "fx_name_chroma_key_advanced",
        keywords: "chave de croma chroma key fundo verde green screen remover cor keylight linear color ultra",
        principal: [0, 1, 2],
        params: [
            0: FxParamHuman(label: "fx_cor_remover"),
            3: FxParamHuman(label: "fx_limpar_contorno"),
            9: FxParamHuman(label: "fx_pre_desfoque", suffix: "px", decimals: 1),
        ])),
    ("aurea.time.echo", FxEffectHuman(
        name: "fx_name_echo_trail",
        keywords: "echo eco rastro trail copias",
        principal: [0, 1, 2],
        params: [
            1: FxParamHuman(label: "fx_intervalo", suffix: "quadros", decimals: 1),
            2: FxParamHuman(label: "fx_desvanecer"),
            3: FxParamHuman(label: "fx_separar_cores", suffix: "quadros", decimals: 1),
        ])),
    // --- Fase 7.3: o pacote novo ---------------------------------------------
    ("aurea.color.invert", FxEffectHuman(name: "fx_name_invert", keywords: "inverter negativo inverter cor")),
    ("aurea.stylize.scanlines", FxEffectHuman(
        name: "fx_name_scanlines",
        keywords: "scanline varredura crt tv tubo linha",
        principal: [0, 1, 3, 4],
        params: [
            0: FxParamHuman(label: "fx_altura_linha", suffix: "px", decimals: 1),
            3: FxParamHuman(label: "fx_suavidade", decimals: 0),
            4: FxParamHuman(label: "fx_contraste", decimals: 0),
            6: FxParamHuman(label: "fx_canal"),
            8: FxParamHuman(label: "fx_rolagem", suffix: "px", decimals: 0),
        ])),
    ("aurea.stylize.grain", FxEffectHuman(
        name: "fx_name_grain",
        keywords: "grain grao filme ruido textura analogico add noise",
        principal: [0, 1, 2, 4, 7],
        params: [
            0: FxParamHuman(label: "fx_intensidade", decimals: 0),
            1: FxParamHuman(label: "fx_tamanho_grao", suffix: "px", decimals: 1),
            2: FxParamHuman(label: "fx_grao_cor", decimals: 0),
            3: FxParamHuman(label: "fx_rugosidade", suffix: "x", decimals: 2),
            4: FxParamHuman(label: "fx_sombras", decimals: 0),
            5: FxParamHuman(label: "fx_luzes", decimals: 0),
            7: FxParamHuman(label: "fx_animado"),
            8: FxParamHuman(label: "fx_monocromatico"),
        ])),
    ("aurea.stylize.halftone", FxEffectHuman(
        name: "fx_name_halftone",
        keywords: "halftone meio tom reticula pontos impressao jornal pontilhado cmyk angulos",
        // Os principais são os do Color Halftone do AE: o raio máximo e os
        // quatro ângulos das retículas.
        principal: [12, 13, 14, 15, 16],
        params: [
            0: FxParamHuman(label: "fx_passo_grade", suffix: "px", decimals: 0),
            1: FxParamHuman(label: "fx_contraste", decimals: 0),
            2: FxParamHuman(label: "fx_angulo", suffix: "°", decimals: 0),
            3: FxParamHuman(label: "fx_suavidade", decimals: 0),
            4: FxParamHuman(label: "fx_rotacao_canal", suffix: "°", decimals: 0),
            5: FxParamHuman(label: "fx_padrao"),
            6: FxParamHuman(label: "fx_grades_separadas"),
            7: FxParamHuman(label: "fx_fundo_claro", decimals: 0),
            8: FxParamHuman(label: "fx_ganho_ponto", decimals: 0),
            10: FxParamHuman(label: "fx_centro_x", suffix: "px", decimals: 0),
            11: FxParamHuman(label: "fx_centro_y", suffix: "px", decimals: 0),
            12: FxParamHuman(label: "fx_raio_maximo", suffix: "px", decimals: 1),
            13: FxParamHuman(label: "fx_angulo_canal_1", suffix: "°", decimals: 0),
            14: FxParamHuman(label: "fx_angulo_canal_2", suffix: "°", decimals: 0),
            15: FxParamHuman(label: "fx_angulo_canal_3", suffix: "°", decimals: 0),
            16: FxParamHuman(label: "fx_angulo_canal_4", suffix: "°", decimals: 0),
        ])),
    ("aurea.blur.median", FxEffectHuman(
        name: "fx_name_median_filter",
        keywords: "median mediana mediano ruido limpar denoise",
        params: [
            0: FxParamHuman(label: "fxl_radius_x", suffix: "px", decimals: 1),
            1: FxParamHuman(label: "fxl_radius_y", suffix: "px", decimals: 1),
            2: FxParamHuman(label: "fx_intensidade", decimals: 0),
        ])),
    ("aurea.stylize.minimax", FxEffectHuman(
        name: "fx_name_minimax",
        keywords: "minimax dilatar erodir morfologia matte afinar engrossar",
        principal: [1, 0, 4, 3],
        params: [
            0: FxParamHuman(label: "fx_raio", suffix: "px", decimals: 0),
            1: FxParamHuman(label: "fx_operacao"),
            2: FxParamHuman(label: "fx_forma"),
            3: FxParamHuman(label: "fx_intensidade", decimals: 0),
            4: FxParamHuman(label: "fx_comparar"),
        ])),
    ("aurea.blur.unsharp", FxEffectHuman(
        name: "fx_name_unsharp",
        keywords: "unsharp mascara de nitidez sharpen afiar detalhe mask",
        principal: [0, 1, 2],
        params: [
            0: FxParamHuman(label: "fx_intensidade", decimals: 0),
            1: FxParamHuman(label: "fx_raio", suffix: "px", decimals: 1),
            2: FxParamHuman(label: "fx_limiar", decimals: 0),
            4: FxParamHuman(label: "fx_mistura", decimals: 0),
        ])),
    ("aurea.blur.lens", FxEffectHuman(
        name: "fx_name_lens_blur",
        keywords: "lens blur desfoque de lente bokeh iris camera",
        principal: [0, 1, 2, 4],
        params: [
            0: FxParamHuman(label: "fx_raio", suffix: "px", decimals: 0),
            1: FxParamHuman(label: "fx_ganho_luzes", decimals: 0),
            2: FxParamHuman(label: "fx_lados_iris", decimals: 0),
            3: FxParamHuman(label: "fx_rotacao_iris", suffix: "°", decimals: 0),
            4: FxParamHuman(label: "fx_qualidade", decimals: 0),
            7: FxParamHuman(label: "fx_mistura", decimals: 0),
            8: FxParamHuman(label: "fx_curvatura_iris", decimals: 0),
            9: FxParamHuman(label: "fx_escala_x", decimals: 0),
            10: FxParamHuman(label: "fx_escala_y", decimals: 0),
        ])),
    ("aurea.distort.shake", FxEffectHuman(
        name: "fx_name_shake",
        keywords: "shake tremor camera balancar vibrar tremer",
        principal: [8, 2, 10, 5, 9, 11],
        params: [
            0: FxParamHuman(label: "fx_amplitude_x", suffix: "px", decimals: 0),
            1: FxParamHuman(label: "fx_amplitude_y", suffix: "px", decimals: 0),
            2: FxParamHuman(label: "fx_frequencia", suffix: "Hz", decimals: 2),
            4: FxParamHuman(label: "fx_eixos_separados"),
            5: FxParamHuman(label: "fx_rotacao", suffix: "°", decimals: 0),
            6: FxParamHuman(label: "fx_suavizacao", decimals: 0),
            7: FxParamHuman(label: "fx_mistura", decimals: 0),
        ])),
    ("aurea.distort.turbulence", FxEffectHuman(
        name: "fx_name_turbulence_legacy",
        keywords: "turbulencia displacement deslocamento ruido organico fumaca",
        principal: [12, 0, 1, 2, 4],
        params: [
            0: FxParamHuman(label: "fx_intensidade", suffix: "px", decimals: 0),
            1: FxParamHuman(label: "fx_tamanho_ruido", suffix: "px", decimals: 0),
            2: FxParamHuman(label: "fx_complexidade", suffix: "oitavas", decimals: 0),
            3: FxParamHuman(label: "fx_evolucao", suffix: "°", decimals: 1),
            4: FxParamHuman(label: "fx_deslocamento_x", suffix: "px", decimals: 0),
            5: FxParamHuman(label: "fx_deslocamento_y", suffix: "px", decimals: 0),
            8: FxParamHuman(label: "fx_bordas"),
            9: FxParamHuman(label: "fx_girar_deslocamento", suffix: "°", decimals: 0),
        ])),
    ("aurea.distort.wave_warp", FxEffectHuman(
        name: "fx_name_wave_warp",
        keywords: "wave warp onda ondular senoide agua",
        principal: [0, 1, 2, 4, 9],
        params: [
            0: FxParamHuman(label: "fx_altura_onda", suffix: "px", decimals: 0),
            1: FxParamHuman(label: "fx_largura_onda", suffix: "px", decimals: 0),
            2: FxParamHuman(label: "fx_velocidade", suffix: "px/q", decimals: 0),
            3: FxParamHuman(label: "fx_fase", suffix: "°", decimals: 0),
            4: FxParamHuman(label: "fx_direcao"),
            5: FxParamHuman(label: "fx_onda_quadrada"),
            6: FxParamHuman(label: "fx_bordas"),
            7: FxParamHuman(label: "fx_travar_nas_bordas"),
        ])),
    ("aurea.distort.warp", FxEffectHuman(
        name: "fx_name_warp",
        keywords: "warp lente distorcer empurrar puxar torcer esfera canto bulge pinch twist spherize twirl swirl",
        principal: [0, 1, 2, 3],
        params: [
            0: FxParamHuman(label: "fx_modo"),
            1: FxParamHuman(label: "fx_intensidade", suffix: "px", decimals: 0),
            2: FxParamHuman(label: "fx_raio", suffix: "px", decimals: 0),
            3: FxParamHuman(label: "fx_centro"),
            4: FxParamHuman(label: "fx_bordas"),
            5: FxParamHuman(label: "fx_mistura", decimals: 0),
            6: FxParamHuman(label: "fx_luz_esfera", decimals: 0),
        ])),
    ("aurea.distort.ripple_dissolve", FxEffectHuman(
        name: "fx_name_ripple_dissolve",
        keywords: "ripple dissolve ondulacao dissolver transicao circular agua",
        principal: [0, 1, 2, 3],
        params: [
            0: FxParamHuman(label: "fx_progresso", decimals: 0),
            1: FxParamHuman(label: "fx_ondulacao", suffix: "px", decimals: 0),
            2: FxParamHuman(label: "fx_comprimento_onda", suffix: "px", decimals: 0),
            3: FxParamHuman(label: "fx_suavidade_borda", decimals: 0),
            4: FxParamHuman(label: "fx_centro"),
            5: FxParamHuman(label: "fx_velocidade_onda", suffix: "x", decimals: 2),
            7: FxParamHuman(label: "fx_distorcer_imagem_junto"),
            8: FxParamHuman(label: "fx_fora_dentro"),
        ])),
    ("aurea.light.deep_glow", FxEffectHuman(
        name: "fx_name_deep_glow",
        keywords: "deep glow brilho profundo halo neon luz bloom deepglow 2",
        principal: [2, 13, 0, 14, 4],
        params: [
            0: FxParamHuman(label: "fx_limite", decimals: 0),
            1: FxParamHuman(label: "fx_raio_nucleo", suffix: "px", decimals: 0),
            2: FxParamHuman(label: "fx_raio_halo", suffix: "px", decimals: 0),
            3: FxParamHuman(label: "fx_forca_nucleo", suffix: "x", decimals: 2),
            4: FxParamHuman(label: "fx_forca_halo", suffix: "x", decimals: 2),
            5: FxParamHuman(label: "fx_cor_brilho"),
            6: FxParamHuman(label: "fx_preservar_sombras"),
            7: FxParamHuman(label: "fx_halo_tela"),
            10: FxParamHuman(label: "fx_so_brilho"),
            11: FxParamHuman(label: "fx_estouro", decimals: 0),
            22: FxParamHuman(label: "fxl_radius", suffix: "px", decimals: 0),
            23: FxParamHuman(label: "fxl_exposure", suffix: "x", decimals: 2),
            24: FxParamHuman(label: "fxl_threshold", suffix: "%", decimals: 0),
            25: FxParamHuman(label: "fxl_threshold_smoothness", suffix: "%", decimals: 0),
            47: FxParamHuman(scale: 1, suffix: "x", decimals: 2),
            56: FxParamHuman(label: "fxl_source_opacity", suffix: "%", decimals: 0),
        ])),
    ("aurea.light.rays", FxEffectHuman(
        name: "fx_name_rays",
        keywords: "rays raios de luz god rays sol volumetrico spread cc light",
        principal: [0, 1, 2, 3, 4],
        params: [
            0: FxParamHuman(label: "fx_intensidade", suffix: "x", decimals: 2),
            1: FxParamHuman(label: "fx_comprimento", decimals: 0),
            2: FxParamHuman(label: "fx_limite", decimals: 0),
            3: FxParamHuman(label: "fx_decaimento", decimals: 0),
            4: FxParamHuman(label: "fx_ponto_luz"),
            5: FxParamHuman(label: "fx_amostras", decimals: 0),
            7: FxParamHuman(label: "fx_guardar_cor_fonte"),
            8: FxParamHuman(label: "fx_girar_cor", suffix: "°", decimals: 0),
        ])),
    ("aurea.light.sweep", FxEffectHuman(
        name: "fx_name_light_sweep",
        keywords: "light sweep faixa de luz brilho varredura reflexo cc",
        principal: [9, 1, 2, 4, 5, 10],
        params: [:])),
    ("aurea.color.colorama", FxEffectHuman(
        name: "fx_name_colorama",
        keywords: "colorama remapeamento de cor arco-iris psicodelico mapa de cor",
        principal: [0, 1, 2, 4, 5],
        params: [
            0: FxParamHuman(label: "fx_fase", suffix: "voltas", decimals: 2),
            1: FxParamHuman(label: "fx_ciclos", suffix: "x", decimals: 2),
            2: FxParamHuman(label: "fx_saturacao", decimals: 0),
            3: FxParamHuman(label: "fx_brilho", decimals: 0),
            4: FxParamHuman(label: "fx_entrada"),
            5: FxParamHuman(label: "fx_mistura", decimals: 0),
            6: FxParamHuman(label: "fx_inverter_arco_iris"),
            7: FxParamHuman(label: "fx_peso_croma", decimals: 0),
            9: FxParamHuman(label: "fx_ganho", suffix: "x", decimals: 2),
        ])),
    ("aurea.stylize.omino_diffusion", FxEffectHuman(
        name: "fx_name_omino_diffusion", keywords: "omino omine diffusion difusao glitch paleta faixas",
        principal: [0, 1, 2, 5, 6], params: [
            0: FxParamHuman(label: "fx_intensidade", decimals: 0),
            1: FxParamHuman(label: "fx_diffusion_weight", decimals: 2),
            2: FxParamHuman(label: "fx_angulo", decimals: 0),
            3: FxParamHuman(label: "fx_diffusion_reach", decimals: 0),
            4: FxParamHuman(label: "fx_amostras", decimals: 0),
            5: FxParamHuman(label: "fx_diffusion_stripes", decimals: 1),
            6: FxParamHuman(label: "fx_diffusion_palette", decimals: 0),
            7: FxParamHuman(label: "fx_diffusion_falloff", decimals: 0),
        ])),
    ("aurea.stylize.pixel_sort", FxEffectHuman(
        name: "fx_name_pixel_sort",
        keywords: "pixel sort ordenar pixels derreter listras glitch sort angulo radial intervalo",
        principal: [0, 1, 2, 4, 10],
        params: [
            0: FxParamHuman(label: "fx_limiar_baixo", decimals: 0),
            1: FxParamHuman(label: "fx_limiar_alto", decimals: 0),
            2: FxParamHuman(label: "fx_comprimento", decimals: 0),
            3: FxParamHuman(label: "fx_aleatoriedade", decimals: 0),
            4: FxParamHuman(label: "fx_direcao"),
            5: FxParamHuman(label: "fx_sentido_inverso"),
            6: FxParamHuman(label: "fx_ordenar"),
            7: FxParamHuman(label: "fxl_seed", decimals: 0),
            8: FxParamHuman(label: "fx_faixa_tom"),
            9: FxParamHuman(label: "fx_passo", suffix: "px", decimals: 0),
            10: FxParamHuman(label: "fx_angulo", suffix: "°", decimals: 1),
            11: FxParamHuman(label: "fx_centro"),
        ])),
    ("aurea.stylize.film_damage", FxEffectHuman(
        name: "fx_name_film_damage",
        keywords: "film damage dano de filme poeira riscos arranhao projetor pelicula",
        principal: [0, 1, 2, 3, 4],
        params: [
            0: FxParamHuman(label: "fx_poeira", decimals: 0),
            1: FxParamHuman(label: "fx_riscos", decimals: 0),
            2: FxParamHuman(label: "fx_piscar", decimals: 0),
            3: FxParamHuman(label: "fx_balanco_porta", suffix: "px", decimals: 1),
            4: FxParamHuman(label: "fx_queimado", decimals: 0),
            5: FxParamHuman(label: "fx_emenda"),
            7: FxParamHuman(label: "fx_mistura", decimals: 0),
            8: FxParamHuman(label: "fx_tamanho_poeira", suffix: "px", decimals: 1),
            9: FxParamHuman(label: "fx_comprimento_risco", decimals: 0),
            11: FxParamHuman(label: "fx_calor_queimado", decimals: 0),
        ])),
    ("aurea.stylize.jpeg_damage", FxEffectHuman(
        name: "fx_name_jpeg_damage",
        keywords: "jpeg damage dano compressao artefato bloco qualidade",
        principal: [0, 1, 2, 3],
        params: [
            0: FxParamHuman(label: "fx_qualidade", decimals: 0),
            1: FxParamHuman(label: "fx_blocos", decimals: 0),
            2: FxParamHuman(label: "fx_anelamento", decimals: 0),
            3: FxParamHuman(label: "fx_dano_cor", decimals: 0),
            4: FxParamHuman(label: "fx_tamanho_bloco", suffix: "px", decimals: 0),
            5: FxParamHuman(label: "fx_suavizar_bloco", decimals: 0),
            7: FxParamHuman(label: "fx_mistura", decimals: 0),
            8: FxParamHuman(label: "fx_blocos_corrompidos", decimals: 0),
        ])),
    ("aurea.stylize.holomatrix", FxEffectHuman(
        name: "fx_name_holo_matrix",
        keywords: "holo matrix holograma projecao grade tecnologica scanner",
        principal: [0, 1, 3, 4, 6],
        params: [
            0: FxParamHuman(label: "fx_mistura_cor", decimals: 0),
            1: FxParamHuman(label: "fx_grade", decimals: 0),
            2: FxParamHuman(label: "fx_celulas_grade", decimals: 0),
            3: FxParamHuman(label: "fx_brilho_bordas", decimals: 0),
            4: FxParamHuman(label: "fx_posicao_varredura", decimals: 0),
            5: FxParamHuman(label: "fx_largura_varredura", decimals: 0),
            6: FxParamHuman(label: "fx_interferencia", decimals: 0),
            7: FxParamHuman(label: "fx_velocidade_varredura", suffix: "x", decimals: 2),
            9: FxParamHuman(label: "fx_fundo_aceso", decimals: 0),
            11: FxParamHuman(label: "fx_mistura", decimals: 0),
        ])),
    ("aurea.glitch.glitchify", FxEffectHuman(
        name: "fx_name_glitchify",
        keywords: "glitchify glitch defeito digital rasgo bloco corrupcao cinema spice transicao fatia jpeg webp compressao pontilhado ruido canal",
        principal: [17, 18, 1, 3, 13, 34],
        params: [
            0: FxParamHuman(label: "fx_altura_faixa", suffix: "px", decimals: 0),
            1: FxParamHuman(label: "fx_deslocamento", suffix: "px", decimals: 0),
            2: FxParamHuman(label: "fx_picos", decimals: 0),
            3: FxParamHuman(label: "fx_separacao_rgb", suffix: "px", decimals: 0),
            4: FxParamHuman(label: "fx_frequencia", suffix: "quadros", decimals: 1),
            6: FxParamHuman(label: "fx_travar_quadro"),
            7: FxParamHuman(label: "fx_mistura", decimals: 0),
            8: FxParamHuman(label: "fx_blocos_verticais"),
            9: FxParamHuman(label: "fx_corrupcao_cor", decimals: 0),
        ])),
    ("aurea.glitch.vhs", FxEffectHuman(
        name: "fx_name_vhs",
        keywords: "vhs fita cassette videocassete tracking dropouts analogico videotape",
        principal: [0, 1, 2, 3, 4, 5, 6],
        params: [
            0: FxParamHuman(label: "fx_borrado_luma", suffix: "px", decimals: 1),
            1: FxParamHuman(label: "fx_alargar_cor", suffix: "px", decimals: 1),
            2: FxParamHuman(label: "fx_instabilidade", suffix: "px", decimals: 0),
            3: FxParamHuman(label: "fx_perdas_fita", decimals: 0),
            4: FxParamHuman(label: "fx_varredura_cabecote", decimals: 0),
            5: FxParamHuman(label: "fx_ruido", decimals: 0),
            6: FxParamHuman(label: "fx_degradacao_cor", decimals: 0),
            7: FxParamHuman(label: "fx_sangramento", decimals: 0),
            10: FxParamHuman(label: "fx_velocidade_instabilidade", suffix: "x", decimals: 2),
            11: FxParamHuman(label: "fx_altura_perda", suffix: "px", decimals: 1),
            12: FxParamHuman(label: "fx_mistura", decimals: 0),
        ])),
    ("aurea.glitch.uni_vhs", FxEffectHuman(
        name: "fx_name_uni_vhs",
        keywords: "vhs fita estilizado anos 80 retro neon chroma warp",
        principal: [0, 1, 2, 3, 6],
        params: [
            0: FxParamHuman(label: "fx_separacao_rgb", suffix: "px", decimals: 0),
            1: FxParamHuman(label: "fx_ondulacao", suffix: "px", decimals: 0),
            2: FxParamHuman(label: "fx_brilho_sujo", decimals: 0),
            3: FxParamHuman(label: "fx_vinheta", decimals: 0),
            4: FxParamHuman(label: "fx_varredura", decimals: 0),
            5: FxParamHuman(label: "fx_ruido", decimals: 0),
            6: FxParamHuman(label: "fx_saturacao", decimals: 0),
            7: FxParamHuman(label: "fx_mistura", decimals: 0),
            9: FxParamHuman(label: "fx_frequencia_ondulacao", suffix: "x", decimals: 1),
        ])),
    ("aurea.glitch.signal", FxEffectHuman(
        name: "fx_name_signal",
        keywords: "signal glitch sinal glitch de sinal interferencia transmissao banda sincronia chiado",
        principal: [0, 1, 2, 3, 4],
        params: [
            0: FxParamHuman(label: "fx_bandas_perdidas", decimals: 0),
            1: FxParamHuman(label: "fx_deslocamento", suffix: "px", decimals: 0),
            2: FxParamHuman(label: "fx_deriva", suffix: "px/q", decimals: 2),
            3: FxParamHuman(label: "fx_altura_banda", suffix: "px", decimals: 0),
            4: FxParamHuman(label: "fx_ruido_sinal", decimals: 0),
            6: FxParamHuman(label: "fx_frequencia", suffix: "quadros", decimals: 1),
            7: FxParamHuman(label: "fx_mistura", decimals: 0),
            8: FxParamHuman(label: "fx_perder_sincronia"),
            9: FxParamHuman(label: "fx_separacao_cor", suffix: "px", decimals: 0),
        ])),
    ("aurea.glitch.signal_reference", FxEffectHuman(
        keywords: "signal sinal glitch vhs interferencia transmissao", principal: [35, 1, 4, 5, 7])),
    ("aurea.motion.twitch_reference", FxEffectHuman(
        keywords: "twitch shake tremor tranco glitch", principal: [0, 1, 6, 40, 5])),
    ("aurea.glitch.cross", FxEffectHuman(
        name: "fx_name_cross_glitch",
        keywords: "cross glitch cruz transicao varredura rasgo",
        principal: [0, 1, 2, 4],
        params: [
            0: FxParamHuman(label: "fx_progresso", decimals: 0),
            1: FxParamHuman(label: "fx_largura_faixa", decimals: 0),
            2: FxParamHuman(label: "fx_deslocamento", suffix: "px", decimals: 0),
            3: FxParamHuman(label: "fx_ruido_fundo", decimals: 0),
            4: FxParamHuman(label: "fx_separacao_rgb", suffix: "px", decimals: 0),
            6: FxParamHuman(label: "fx_frequencia", suffix: "quadros", decimals: 1),
            7: FxParamHuman(label: "fx_mistura", decimals: 0),
            8: FxParamHuman(label: "fx_faixa_vertical"),
            9: FxParamHuman(label: "fx_faixa_horizontal"),
        ])),
    ("aurea.time.posterize", FxEffectHuman(
        name: "fx_name_posterize_time",
        keywords: "posterize time posterizar tempo taxa quadros stop motion animacao",
        principal: [0, 1],
        params: [
            0: FxParamHuman(label: "fx_quadros_segundo", suffix: "fps", decimals: 1),
            1: FxParamHuman(label: "fx_segurar_quadro"),
        ])),
    ("aurea.time.warp_rgb", FxEffectHuman(
        name: "fx_name_time_warp_rgb",
        keywords: "rgb no tempo time warp separar canais atrasar cor chromatic",
        principal: [0, 1, 2, 3, 4],
        params: [
            0: FxParamHuman(label: "fx_vermelho_c031", suffix: "quadros", decimals: 1),
            1: FxParamHuman(label: "fx_verde_14e6", suffix: "quadros", decimals: 1),
            2: FxParamHuman(label: "fx_azul_582d", suffix: "quadros", decimals: 1),
            3: FxParamHuman(label: "fx_unidade"),
            4: FxParamHuman(label: "fx_intensidade", decimals: 0),
            5: FxParamHuman(label: "fx_prender_nas_pontas"),
        ])),
    // Correção de cor (0.3.0). Par do EffectsHuman.kt.
    ("aurea.color.grade", FxEffectHuman(
        name: "fx030_name_color_grade",
        keywords: "correcao de cor color grade grading lumetri resolve log slog vlog logc apple log lut rodas wheels lift gamma gain hsl curvas temperatura",
        principal: [0, 1, 2, 3, 4, 11, 12, 76],
        params: FxColorGradeParams)),
    ("aurea.color.studio_grade", FxEffectHuman(
        name: "fx_studio_grade_name",
        keywords: "estudio cor color studio colorista grade correcao grading balanço white balance wheels rodas curvas curves hsl exposição",
        principal: [3, 1, 2, 4, 11, 76],
        params: FxColorGradeParams)),
    ("aurea.color.studio_look", FxEffectHuman(
        name: "fx_studio_look_name",
        keywords: "estudio cor look looks studio cc preset ffx after effects magic bullet film cinema lut color",
        principal: [76, 70, 71],
        params: FxColorGradeParams)),
    // Tempo amplo (0.3.0): o CC Wide Time do AE. Par do EffectsHuman.kt.
    ("aurea.time.wide_time", FxEffectHuman(
        name: "fx030_name_wide_time",
        keywords: "wide time cc tempo amplo rastro eco borrao quadros frente tras echo time blend trail edit",
        principal: [0, 1, 2, 3],
        params: [
            0: FxParamHuman(label: "fx030_forward_steps", decimals: 0),
            1: FxParamHuman(label: "fx030_backward_steps", decimals: 0),
            2: FxParamHuman(label: "fx030_native_motion_blur"),
            3: FxParamHuman(label: "fx030_layer_motion"),
        ])),
    // Edições aleatórias (0.2.7): trechos embaralhados pela semente.
    ("aurea.time.random_edits", FxEffectHuman(
        name: "fx027_name_random_edits",
        keywords: "edicoes aleatorias random edits cortes embaralhar remontar jump cut sapphire",
        principal: [0, 1],
        params: [
            0: FxParamHuman(label: "fx027_edit_length", suffix: "quadros", decimals: 0),
            1: FxParamHuman(label: "fxl_seed", decimals: 3),
        ])),
    // Aurora (3D desde a 0.3.0): os controles na ordem de um gerador de aurora do AE.
    ("aurea.generate.aurora", FxEffectHuman(
        name: "fx027_name_aurora",
        keywords: "aurora boreal northern lights ceu estrelas noite reflexo agua polar crates 3d camera",
        principal: [1, 3, 4, 8, 9, 12],
        params: [
            0: FxParamHuman(label: "fxs_distortion", decimals: 1),
            1: FxParamHuman(label: "fx027_amount", decimals: 0),
            2: FxParamHuman(label: "fxl_scale", decimals: 2),
            3: FxParamHuman(label: "fxl_length", decimals: 1),
            4: FxParamHuman(label: "fxl_exposure", decimals: 1),
            5: FxParamHuman(label: "fxl_detail", decimals: 1),
            6: FxParamHuman(label: "fx3_curvatura", decimals: 2),
            7: FxParamHuman(label: "fx027_sky_glow", decimals: 1),
            8: FxParamHuman(label: "fxl_color"),
            9: FxParamHuman(label: "fx027_secondary_color"),
            10: FxParamHuman(label: "fx027_sky_color"),
            11: FxParamHuman(label: "fx027_time_offset", suffix: "s", decimals: 2),
            12: FxParamHuman(label: "fxl_speed", decimals: 1),
            13: FxParamHuman(label: "fx027_horizon", decimals: 0),
            14: FxParamHuman(label: "fx027_reflection", decimals: 0),
            15: FxParamHuman(label: "fx027_ripple", decimals: 0),
            16: FxParamHuman(label: "fx027_stars", decimals: 0),
            17: FxParamHuman(label: "fx027_tilt", suffix: "°", decimals: 1),
            18: FxParamHuman(label: "fx027_pan", suffix: "°", decimals: 1),
            19: FxParamHuman(label: "fxl_field_of_view", suffix: "°", decimals: 0),
            20: FxParamHuman(label: "fx027_sky_height", decimals: 0),
            21: FxParamHuman(label: "fxl_opacity", decimals: 0),
            22: FxParamHuman(label: "fx030_follow_camera"),
            23: FxParamHuman(label: "fxl_quality"),
        ])),
    // Constelação (0.3.0): rede 3D de pontos, linhas e triângulos (como o Plexus do AE).
    ("aurea.generate.constellation", FxEffectHuman(
        name: "fx030c_name",
        keywords: "constelacao constellation plexus rede network pontos linhas triangulos particulas 3d conexoes trapcode",
        principal: [0, 1, 33, 43, 20, 61],
        params: [
            0: FxParamHuman(label: "fx030c_source"),
            1: FxParamHuman(label: "fx030c_count", decimals: 0),
            2: FxParamHuman(label: "fxl_seed", decimals: 0),
            3: FxParamHuman(label: "fx030c_width", suffix: "%", decimals: 0),
            4: FxParamHuman(label: "fx030c_height", suffix: "%", decimals: 0),
            5: FxParamHuman(label: "fx030c_depth", suffix: "%", decimals: 0),
            6: FxParamHuman(label: "fx030c_radius", suffix: "%", decimals: 0),
            7: FxParamHuman(label: "fx030c_tube_radius", suffix: "%", decimals: 0),
            8: FxParamHuman(label: "fx030c_grid_x", decimals: 0),
            9: FxParamHuman(label: "fx030c_grid_y", decimals: 0),
            10: FxParamHuman(label: "fx030c_grid_z", decimals: 0),
            11: FxParamHuman(label: "fx030c_path_layer"),
            12: FxParamHuman(label: "fx030c_jitter", suffix: "px", decimals: 0),
            13: FxParamHuman(label: "fx030c_center"),
            14: FxParamHuman(label: "fx030c_position_z", suffix: "px", decimals: 0),
            15: FxParamHuman(label: "fx030c_scale", suffix: "%", decimals: 0),
            16: FxParamHuman(label: "fx030c_rotation_x", suffix: "°", decimals: 1),
            17: FxParamHuman(label: "fx030c_rotation_y", suffix: "°", decimals: 1),
            18: FxParamHuman(label: "fx030c_rotation_z", suffix: "°", decimals: 1),
            19: FxParamHuman(label: "fx030c_spin_x", suffix: "°/s", decimals: 1),
            20: FxParamHuman(label: "fx030c_spin_y", suffix: "°/s", decimals: 1),
            21: FxParamHuman(label: "fx030c_spin_z", suffix: "°/s", decimals: 1),
            22: FxParamHuman(label: "fx030c_noise"),
            23: FxParamHuman(label: "fx030c_noise_amount", suffix: "px", decimals: 0),
            24: FxParamHuman(label: "fx030c_noise_scale", suffix: "px", decimals: 0),
            25: FxParamHuman(label: "fx030c_noise_speed", decimals: 2),
            26: FxParamHuman(label: "fx030c_noise_octaves", decimals: 0),
            27: FxParamHuman(label: "fx030c_field"),
            28: FxParamHuman(label: "fx030c_field_center"),
            29: FxParamHuman(label: "fx030c_field_z", suffix: "px", decimals: 0),
            30: FxParamHuman(label: "fx030c_field_radius", suffix: "px", decimals: 0),
            31: FxParamHuman(label: "fx030c_field_strength", suffix: "px", decimals: 0),
            32: FxParamHuman(label: "fx030c_lines"),
            33: FxParamHuman(label: "fx030c_line_max", suffix: "px", decimals: 0),
            34: FxParamHuman(label: "fx030c_line_min", suffix: "px", decimals: 0),
            35: FxParamHuman(label: "fx030c_connections", decimals: 0),
            36: FxParamHuman(label: "fx030c_line_width", suffix: "px", decimals: 1),
            37: FxParamHuman(label: "fx030c_line_opacity", suffix: "%", decimals: 0),
            38: FxParamHuman(label: "fx030c_line_falloff", decimals: 2),
            39: FxParamHuman(label: "fx030c_line_color_mode"),
            40: FxParamHuman(label: "fx030c_line_color"),
            41: FxParamHuman(label: "fx030c_line_perspective"),
            42: FxParamHuman(label: "fx030c_points"),
            43: FxParamHuman(label: "fx030c_point_size", suffix: "px", decimals: 1),
            44: FxParamHuman(label: "fx030c_point_opacity", suffix: "%", decimals: 0),
            45: FxParamHuman(label: "fx030c_color_points"),
            46: FxParamHuman(label: "fx030c_point_perspective"),
            47: FxParamHuman(label: "fx030c_point_softness", suffix: "%", decimals: 0),
            48: FxParamHuman(label: "fx030c_only_connected"),
            49: FxParamHuman(label: "fx030c_triangles"),
            50: FxParamHuman(label: "fx030c_tri_max", suffix: "px", decimals: 0),
            51: FxParamHuman(label: "fx030c_tri_opacity", suffix: "%", decimals: 0),
            52: FxParamHuman(label: "fx030c_tri_color_mode"),
            53: FxParamHuman(label: "fx030c_tri_color"),
            54: FxParamHuman(label: "fx030c_depth_fog"),
            55: FxParamHuman(label: "fx030c_depth_near", suffix: "%", decimals: 0),
            56: FxParamHuman(label: "fx030c_depth_far", suffix: "%", decimals: 0),
            57: FxParamHuman(label: "fx030c_depth_color"),
            58: FxParamHuman(label: "fx030c_near_color"),
            59: FxParamHuman(label: "fx030c_far_color"),
            60: FxParamHuman(label: "fxl_opacity", suffix: "%", decimals: 0),
            61: FxParamHuman(label: "fx030c_blend"),
            62: FxParamHuman(label: "fx030c_show_layer"),
            63: FxParamHuman(label: "fx030_follow_camera"),
            64: FxParamHuman(label: "fxl_field_of_view", suffix: "°", decimals: 0),
        ])),
    ("aurea.time.slice", FxEffectHuman(
        name: "fx_name_time_slice",
        keywords: "timeslice time slice fatias faixas tempo slit scan helice instantes",
        principal: [0, 1, 2, 3],
        params: [
            0: FxParamHuman(label: "fxl_slice_direction", suffix: "°", decimals: 0),
            1: FxParamHuman(label: "fxl_slice_number", decimals: 0),
            2: FxParamHuman(label: "fxl_frame_offset", suffix: "quadros", decimals: 1),
            3: FxParamHuman(label: "fxl_interpolate_frames"),
        ])),
    ("aurea.time.motion_detect", FxEffectHuman(
        name: "fx_name_time_motion_detect",
        keywords: "motion detect detectar movimento diferenca quadro anterior mudou mexeu",
        principal: [0, 1, 2, 3, 4, 5],
        params: [
            0: FxParamHuman(label: "core2_fx_motion_delay", decimals: 0),
            1: FxParamHuman(label: "fx_brilho", decimals: 2),
            2: FxParamHuman(label: "core2_fx_offset_darks", decimals: 2),
            3: FxParamHuman(label: "fx_saturacao", decimals: 2),
            4: FxParamHuman(label: "core2_fx_motion_mode"),
            5: FxParamHuman(label: "fx_mistura", decimals: 0),
        ])),
    ("aurea.stylize.crt_emulator", FxEffectHuman(
        name: "fx_name_crt_emulator",
        keywords: "crt emulator emulador tv tubo televisao retro scanline varredura fosforo curvatura tela antiga",
        principal: [0, 1, 3, 4, 8, 11, 16],
        params: [
            0: FxParamHuman(label: "fx3_curvatura", decimals: 0),
            1: FxParamHuman(label: "fx3_linhas_intensidade", decimals: 0),
            2: FxParamHuman(label: "fx3_linhas_densidade", decimals: 0),
            3: FxParamHuman(label: "fx3_mascara"),
            4: FxParamHuman(label: "fx3_mascara_intensidade", decimals: 0),
            5: FxParamHuman(label: "fx3_mascara_tamanho", suffix: "px", decimals: 1),
            6: FxParamHuman(label: "fx_vinheta", decimals: 0),
            7: FxParamHuman(label: "fx3_convergencia", suffix: "px", decimals: 1),
            8: FxParamHuman(label: "fx3_brilho_bloom", decimals: 0),
            9: FxParamHuman(label: "fx3_raio_brilho", suffix: "px", decimals: 1),
            10: FxParamHuman(label: "fx3_cintilacao", decimals: 0),
            11: FxParamHuman(label: "fx3_faixa_rolando", decimals: 0),
            12: FxParamHuman(label: "fx3_velocidade_faixa", decimals: 2),
            13: FxParamHuman(label: "fx_ruido", decimals: 0),
            14: FxParamHuman(label: "fx3_brilho_geral", decimals: 0),
            15: FxParamHuman(label: "fx_contraste", decimals: 0),
            16: FxParamHuman(label: "fx_mistura", decimals: 0),
        ])),
    ("aurea.glitch.dissolve_shake", FxEffectHuman(
        name: "fx_name_dissolve_shake",
        keywords: "dissolve shake tremor dissolvente tremer quebrar fragmentos glitch desintegrar ruido",
        principal: [0, 1, 2, 3, 4, 10],
        params: [
            0: FxParamHuman(label: "fx_amplitude", suffix: "px", decimals: 0),
            1: FxParamHuman(label: "fx_frequencia", suffix: "Hz", decimals: 1),
            2: FxParamHuman(label: "fx3_dissolucao", decimals: 0),
            3: FxParamHuman(label: "fx3_tamanho_fragmento", suffix: "px", decimals: 0),
            4: FxParamHuman(label: "fx_dispersao", suffix: "px", decimals: 0),
            5: FxParamHuman(label: "fx_aleatoriedade", decimals: 0),
            6: FxParamHuman(label: "fx3_transparencia_fragmentos", decimals: 0),
            7: FxParamHuman(label: "fx3_velocidade_evolucao", decimals: 1),
            8: FxParamHuman(label: "fx3_eixos"),
            9: FxParamHuman(label: "fx_semente", decimals: 0),
            10: FxParamHuman(label: "fx_mistura", decimals: 0),
        ])),
    ("aurea.glitch.aurea_mosh", FxEffectHuman(
        keywords: "motion mosh datamosh video feedback fluxo movimento rastro distorcao rgb",
        principal: [6, 0, 1, 7, 8])),
    ("aurea.stylize.pixel_galatic", FxEffectHuman(
        keywords: "pixel galactic glitch feedback mosaic pixel blocos mosaico deriva rastro rgb",
        principal: [0, 1, 2, 4, 17])),
    // 1.1.5: nome em inglês no cartão; as palavras ajudam a busca.
    ("aurea.color.dog_vision", FxEffectHuman(keywords: "dogvision dog vision cachorro cao visao animal daltonismo dois canais cores", principal: [0, 1, 2, 3, 4])),
    ("aurea.color.vintage_2strip", FxEffectHuman(keywords: "vintagecolor2strip vintage color 2 strip duas tiras technicolor filme antigo retro vermelho ciano", principal: [0, 1, 2, 3, 4])),
    ("aurea.color.vintage_3strip", FxEffectHuman(keywords: "vintagecolor3strip vintage color 3 strip tres tiras technicolor filme classico hollywood retro saturado", principal: [0, 1, 2, 3, 4])),
    ("aurea.color.zebrafy", FxEffectHuman(keywords: "zebrafy zebra listras faixas brilho contorno topografico psicodelico", principal: [0, 1, 2, 3, 9])),
    ("aurea.color.zebrafy_color", FxEffectHuman(keywords: "zebrafycolor zebrafy color zebra colorido listras faixas rgb arco iris psicodelico", principal: [0, 1, 5, 9, 13])),
    ("aurea.stylize.band_pass", FxEffectHuman(keywords: "bandpass band pass passa banda detalhe textura relevo cinza frequencia", principal: [0, 1, 4, 5, 6])),
    ("aurea.light.glow_orthicon", FxEffectHuman(keywords: "gloworthicon glow orthicon halo escuro tv antiga televisao retro preto brilho", principal: [0, 1, 2, 4, 6])),
    ("aurea.stylize.edge_colorize", FxEffectHuman(keywords: "edgecolorize edge colorize bordas coloridas contorno neon quatro cores direcao", principal: [0, 1, 2, 3])),
    ("aurea.stylize.edges_in_direction", FxEffectHuman(keywords: "edgesindirection edges in direction bordas direcao luz contorno relevo", principal: [0, 1, 2, 4, 5])),
    ("aurea.stylize.edge_detect_double", FxEffectHuman(keywords: "edgedetectdouble edge detect double bordas duplas contorno duplo linhas neon", principal: [0, 1, 2, 3, 7])),
    ("aurea.distort.flys_eye_rect", FxEffectHuman(keywords: "flyseyerect flys eye rect olho de mosca quadrados multidao repetir grade mosaico", principal: [0, 1, 2, 3, 4])),
    ("aurea.distort.flys_eye_hex", FxEffectHuman(keywords: "flyseyehex flys eye hex olho de mosca hexagono colmeia repetir grade mosaico", principal: [0, 1, 3, 4, 5])),
    ("aurea.distort.flys_eye_circles", FxEffectHuman(keywords: "flyseyecircles flys eye circles olho de mosca circulos bolhas lentes repetir grade", principal: [0, 3, 4, 5, 6])),
    ("aurea.distort.kaleido_radial", FxEffectHuman(keywords: "kaleidoradial kaleido radial caleidoscopio fatias espelho mandala simetria", principal: [0, 1, 2, 4, 5])),
    ("aurea.distort.stretch_frame_edges", FxEffectHuman(keywords: "stretchframeedges stretch frame edges esticar laterais tela larga widescreen formato", principal: [0, 1, 2, 3, 4])),
    ("aurea.distort.warp_waves2", FxEffectHuman(keywords: "warpwaves2 warp waves 2 ondas duas ondulacao agua bandeira distorcer", principal: [0, 1, 2, 6, 7])),
    ("aurea.distort.warp_puddle", FxEffectHuman(keywords: "warppuddle warp puddle poca agua gota circulos ondulacao ripple", principal: [0, 1, 4, 5, 6])),
    ("aurea.distort.warp_puff", FxEffectHuman(keywords: "warppuff warp puff inchar inflar bordas derreter estilizar", principal: [0, 1, 2, 3])),
    ("aurea.distort.warp_chroma", FxEffectHuman(keywords: "warpchroma warp chroma aberracao cromatica rgb prisma arco iris zoom rastro", principal: [0, 1, 2, 6, 10])),
    ("aurea.blur.distort_blur", FxEffectHuman(keywords: "distortblur distort blur desfoque direcional lente vidro textura derreter", principal: [0, 1, 2, 3])),
    // Ajustes de cor: nome em inglês no cartão; as palavras ajudam a busca.
    ("aurea.color.weighted_mono", FxEffectHuman(keywords: "monochrome mono preto e branco pb cinza peso canais vermelho verde azul", principal: [0, 1, 2, 3, 4])),
    ("aurea.color.gamma_rgb", FxEffectHuman(keywords: "gamma gama rgb canais claros escuros contraste correcao", principal: [0, 4, 8, 12])),
    ("aurea.color.tint_lights_darks", FxEffectHuman(keywords: "tint tingir colorir claros escuros duas cores luzes sombras", principal: [0, 1, 2, 3, 4])),
    ("aurea.color.invert_luma_chroma", FxEffectHuman(keywords: "invert inverter negativo luma croma brilho cores canais alfa", principal: [0, 1, 2, 3, 4])),
    ("aurea.color.duotone_soft", FxEffectHuman(keywords: "duotone duo tone duas cores bicolor gradiente brilho suave", principal: [0, 1, 3, 4, 5])),
    ("aurea.color.tritone", FxEffectHuman(keywords: "tritone tri tone tres cores gradiente brilho", principal: [0, 1, 2, 3, 9])),
    ("aurea.color.quadtone_soft", FxEffectHuman(keywords: "quadtone quad tone quatro cores gradiente brilho", principal: [0, 1, 2, 3, 4])),
    ("aurea.color.threshold_soft", FxEffectHuman(keywords: "threshold limiar alto contraste preto e branco corte suave canais", principal: [0, 1, 2, 6])),
    ("aurea.light.hotspots_threshold", FxEffectHuman(keywords: "hotspots hot spots pontos claros luzes brilho limiar destaque", principal: [0, 1, 3, 4, 5])),
    ("aurea.color.hue_sat_bright", FxEffectHuman(keywords: "huesatbright hue sat bright matiz saturacao brilho cor", principal: [0, 1, 2, 3])),
    ("aurea.color.clamp_chroma", FxEffectHuman(keywords: "clampchroma clamp chroma limitar croma luma cores seguras tv", principal: [0, 1, 2, 3])),
    ("aurea.color.channel_switcher", FxEffectHuman(keywords: "channelswitcher channel switcher trocar canais rgb alfa luma montar", principal: [0, 1, 2, 3])),
    ("aurea.color.show_bad_colors", FxEffectHuman(keywords: "showbadcolors show bad colors cores fora da faixa ilegais tv verificar", principal: [0, 1, 8, 9, 10])),
    // Desfoque: nome em inglês no cartão; as palavras ajudam a busca.
    ("aurea.blur.filter_box_gauss", FxEffectHuman(keywords: "blur desfoque desfocar gauss gaussiano caixa box triangulo suave brilho", principal: [1, 0, 8, 4, 7])),
    ("aurea.blur.channel_amounts", FxEffectHuman(keywords: "blur channels desfoque por canal canais rgb alfa vermelho verde azul", principal: [0, 1, 2, 3, 4])),
    ("aurea.blur.chroma_split", FxEffectHuman(keywords: "chroma blur desfoque croma cor cores luma brilho separado", principal: [0, 1, 4, 5])),
    ("aurea.blur.line_direction", FxEffectHuman(keywords: "directional linha line blur desfoque direcional angulo movimento rastro velocidade", principal: [0, 1, 2, 3])),
    ("aurea.blur.soft_focus_glow", FxEffectHuman(keywords: "soft focus foco suave sonho sonhador difuso glow brilho", principal: [0, 3, 4, 5])),
    ("aurea.blur.median_window", FxEffectHuman(keywords: "median mediana ruido limpar pintura bordas canais", principal: [1, 0, 2])),
    ("aurea.blur.sharpen_detail_bands", FxEffectHuman(keywords: "sharpen nitidez afiar nitido detalhe detalhes definicao foco", principal: [1, 3, 2, 0])),
    ("aurea.blur.edge_aware_domain", FxEffectHuman(keywords: "edge aware blur desfoque bordas suavizar pele limpar preserva", principal: [0, 3, 6])),
    ("aurea.blur.grain_remove_edges", FxEffectHuman(keywords: "grain remove grao ruido limpar suavizar denoise bordas", principal: [0, 1, 2, 5])),
    ("aurea.blur.deband_diffuse", FxEffectHuman(keywords: "deband faixas banding degrade gradiente suavizar ceu", principal: [4, 3, 0])),
    ("aurea.blur.transform_motion_shutter", FxEffectHuman(keywords: "motion blur movimento zoom giro rastro camera velocidade", principal: [6, 7, 1, 10])),
    ("aurea.blur.defocus_prism_rings", FxEffectHuman(keywords: "defocus prism desfoque lente bokeh prisma aneis cor iris", principal: [0, 18, 19, 2, 6])),
    ("aurea.blur.rack_defocus_iris", FxEffectHuman(keywords: "rack defocus desfoque lente bokeh iris foco camera franja", principal: [1, 7, 3, 17])),
    ("aurea.blur.edge_soften", FxEffectHuman(keywords: "edge blur desfocar bordas suavizar contorno serrilhado", principal: [0, 1, 2])),
    ("aurea.glitch.datamosh", FxEffectHuman(
        name: "fx_name_datamosh",
        keywords: "datamosh data mosh glitch compressao codec blocos macrobloco arrastar derreter i-frame p-frame pixel bleed",
        principal: [0, 1, 2, 3, 4, 5, 6],
        params: [
            0: FxParamHuman(label: "fx_intensidade", decimals: 0),
            1: FxParamHuman(label: "fx_tamanho_bloco", suffix: "px", decimals: 0),
            2: FxParamHuman(label: "fx_datamosh_hold_frames", decimals: 0),
            3: FxParamHuman(label: "fx_datamosh_drag", decimals: 2),
            4: FxParamHuman(label: "fx_datamosh_corruption", decimals: 0),
            5: FxParamHuman(label: "fx_datamosh_color_bleed", decimals: 0),
            6: FxParamHuman(label: "fx_semente", decimals: 0),
        ])),
    // 0.4.5 (pedidos de usuários): glitch pesado, blocos no estilo do DaVinci e
    // o Shift Channels do AE. Mesma tabela no Android (EffectsHuman.kt).
    ("aurea.glitch.hyper_glitch", FxEffectHuman(
        name: "fx045g_name_hyper_glitch",
        keywords: "hyper glitch hiper glitch pesado forte intenso blocos fatias rgb split pixel sort rastro compressao corrupcao datamosh",
        principal: [0, 1, 2, 4, 5, 6, 8],
        params: [
            0: FxParamHuman(decimals: 0),
            2: FxParamHuman(suffix: "Hz", decimals: 1),
            3: FxParamHuman(suffix: "px", decimals: 0),
            5: FxParamHuman(suffix: "px", decimals: 0),
            7: FxParamHuman(suffix: "px", decimals: 0),
        ])),
    ("aurea.glitch.block_glitch", FxEffectHuman(
        name: "fx045g_name_block_glitch",
        keywords: "block glitch blocos glitch de blocos davinci resolve fusion bloco retangular deslocar canais trocados macrobloco",
        principal: [0, 1, 2, 4, 5, 6],
        params: [
            0: FxParamHuman(decimals: 0),
            1: FxParamHuman(suffix: "px", decimals: 0),
            2: FxParamHuman(suffix: "px", decimals: 0),
            4: FxParamHuman(suffix: "px", decimals: 0),
            5: FxParamHuman(suffix: "Hz", decimals: 1),
            7: FxParamHuman(suffix: "px", decimals: 0),
        ])),
    ("aurea.color.shift_channels", FxEffectHuman(
        name: "fx045g_name_shift_channels",
        keywords: "shift channels trocar canais mudar canais set channels canal alfa vermelho verde azul luminancia rgb trocar cores",
        principal: [0, 1, 2, 3])),
    ("aurea.distort.displacement_map", FxEffectHuman(
        name: "fx_name_displacement_map",
        keywords: "displacement map mapa de deslocamento deslocar camada mapa distorcer canal",
        principal: [0, 1, 2, 3, 4, 8],
        params: [
            0: FxParamHuman(label: "fx3_camada_mapa"),
            1: FxParamHuman(label: "fx3_canal_horizontal"),
            2: FxParamHuman(label: "fx3_canal_vertical"),
            3: FxParamHuman(label: "fx3_desloc_h_max", suffix: "px", decimals: 1),
            4: FxParamHuman(label: "fx3_desloc_v_max", suffix: "px", decimals: 1),
            5: FxParamHuman(label: "fx3_comportamento_mapa"),
            6: FxParamHuman(label: "fx_bordas"),
            7: FxParamHuman(label: "fx3_expandir_saida"),
            8: FxParamHuman(label: "fx_mistura", decimals: 0),
        ])),
    // Câmera lenta por vetores e desfoque calculado da filmagem (1.2.0: os
    // controles dos plugins de retime e de desfoque por vetores). Par do EffectsHuman.kt.
    ("aurea.time.optical_retime", FxEffectHuman(
        name: "fx_name_optical_retime",
        keywords: "retime optico optical retime twixtor kee flow retime camera lenta slow motion slowmo super slow optical flow vetores interpolar interpolacao quadros frame interpolation velocidade numero do quadro frame number remapear tempo time remap timewarp suave duplicados repetidos duplicate frames chronos topaz camara lenta rife neural ia ai fantasma ghosting deformacao warping inverse forward smart blend motion weighted blend замедленная съемка замедление स्लो मोशन धीमी गति حركة بطيئة gerak lambat",
        principal: [2, 4, 11],   // velocidade, qualidade e desfoque; o resto em Mais
        params: [
            8: FxParamHuman(decimals: 0),
            // Fração de obturador como nos plugins (0,5 = 180°), nunca "50%".
            11: FxParamHuman(scale: 1, suffix: "", decimals: 2),
            13: FxParamHuman(suffix: "fps", decimals: 2),
            15: FxParamHuman(suffix: "%", decimals: 0),
        ])),
    // Aprimorar (0.3.0): a restauração do Topaz (Proteus) com nome próprio.
    ("aurea.hyper.upscale", FxEffectHuman(
        keywords: "aurea detail melhorar qualidade upscale nitidez sharpen enhance anime resolução",
        principal: [2, 1, 0])),
    ("aurea.hyper.enchance", FxEffectHuman(
        name: "hyper_preset_enchance",
        keywords: "aurea enhance enchance reconstrução upscale 2x super resolution detalhes imagem vídeo nitidez qualidade melhorar compressão restaurar sharpen edit cor look grão grain",
        principal: [0, 1, 2, 3, 4],
        params: [
            0: FxParamHuman(label: "fxl_amount", suffix: "%", decimals: 0),
            1: FxParamHuman(suffix: "%", decimals: 0),
            2: FxParamHuman(suffix: "%", decimals: 0),
            3: FxParamHuman(suffix: "%", decimals: 0)])),
    ("aurea.enhance.video", FxEffectHuman(
        name: "fx030e_name",
        keywords: "aprimorar enhance topaz proteus restaurar melhorar qualidade upscale ruido denoise compressao deblock nitidez sharpen halo grao grain detalhe",
        principal: [0, 1, 2, 3, 4, 12],
        params: [
            1: FxParamHuman(suffix: "%", decimals: 0),
            2: FxParamHuman(suffix: "%", decimals: 0),
            3: FxParamHuman(suffix: "%", decimals: 0),
            4: FxParamHuman(suffix: "%", decimals: 0),
            5: FxParamHuman(suffix: "%", decimals: 0),
            6: FxParamHuman(suffix: "%", decimals: 0),
            7: FxParamHuman(suffix: "%", decimals: 0),
            8: FxParamHuman(suffix: "px", decimals: 1),
            9: FxParamHuman(suffix: "%", decimals: 0),
            10: FxParamHuman(decimals: 0),
            12: FxParamHuman(suffix: "%", decimals: 0),
        ])),
    // Copiar fundo (0.3.0): a camada vira uma janela; os efeitos DEPOIS dele
    // agem nas camadas abaixo, só dentro dela. Par do EffectsHuman.kt.
    ("aurea.utility.copy_background", FxEffectHuman(
        name: "fx030k_name",
        keywords: "copiar fundo copy background janela window ajustar parte do video forma shape mascara recorte camada de ajuste adjustment layer backdrop",
        principal: [0, 1],
        params: [
            0: FxParamHuman(label: "fx030k_window"),
            1: FxParamHuman(label: "fx030k_layer_mix", suffix: "%", decimals: 0),
        ])),
    ("aurea.time.vector_motion_blur", FxEffectHuman(
        name: "fx_name_vector_motion_blur",
        keywords: "motion blur por vetores vector motion blur rsmb reelsmart desfoque de movimento borrao vetores optical flow obturador shutter flow motion blur",
        principal: [4, 5, 1, 6],
        params: [4: FxParamHuman(scale: 1, suffix: "", decimals: 2), 5: FxParamHuman(decimals: 0)])),
    ("aurea.time.remap", FxEffectHuman(
        name: "fx_name_time_remap",
        // O parâmetro Tempo É a curva de remapeamento da camada. O "Manter o tom
        // do áudio" do AE não existe aqui porque o motor não faz time-stretch:
        // um interruptor que não faz nada seria pior que a linha que falta.
        keywords: "remapear tempo time remap curva velocidade camera lenta rampa twixtor slow motion",
        principal: [0, 1],
        params: [
            0: FxParamHuman(label: "fx_tempo", suffix: "s", decimals: 2),
            1: FxParamHuman(label: "fx_interpolacao_do_tempo"),
        ])),
    ("aurea.control.slider", FxEffectHuman(name: "fx_name_slider_control", keywords: "expressao slider controle", params: [0: FxParamHuman(decimals: 1)])),
    ("aurea.control.angle", FxEffectHuman(name: "fx_name_angle_control", keywords: "expressao angulo controle")),
    ("aurea.control.checkbox", FxEffectHuman(name: "fx_name_checkbox_control", keywords: "expressao caixa controle")),
    ("aurea.control.color", FxEffectHuman(name: "fx_name_color_control", keywords: "expressao cor controle")),
    ("aurea.control.point", FxEffectHuman(name: "fx_name_point_control", keywords: "expressao ponto controle")),
    // --- Pacote de paridade: movimento, transições por forma e acabamento ---
    ("aurea.motion.oscillate.cycles", FxEffectHuman(
        name: "fx_name_oscillate", keywords: "oscilar oscillate seno triangulo fase orbita",
        principal: [0, 1, 2, 3, 4, 5],
        params: [2: FxParamHuman(suffix: "Hz", decimals: 2), 3: FxParamHuman(suffix: "px", decimals: 0),
                 5: FxParamHuman(decimals: 2)])),
    ("aurea.motion.oscillate", FxEffectHuman(
        name: "fx_name_oscillate",
        keywords: "oscilar oscillate vai e vem pendular onda seno movimento decaimento balanco",
        principal: [1, 0, 2, 8, 3, 4],
        params: [
            0: FxParamHuman(label: "fx_direcao"),
            1: FxParamHuman(label: "fx_amplitude", suffix: "px", decimals: 0),
            2: FxParamHuman(label: "fx_frequencia", suffix: "Hz", decimals: 2),
            3: FxParamHuman(label: "fx_fase"),
            4: FxParamHuman(label: "fx_rotacao"),
            5: FxParamHuman(label: "fx_pulso_escala", decimals: 0),
            6: FxParamHuman(label: "fx_forma_onda"),
            7: FxParamHuman(label: "fx_semente"),
            8: FxParamHuman(label: "fx_decaimento", suffix: "1/s", decimals: 2),
            9: FxParamHuman(label: "fx_pivo"),
        ])),
    ("aurea.motion.swing", FxEffectHuman(
        name: "fx_name_swing",
        keywords: "balancar swing pendulo pendulum pivo girar oscilar",
        principal: [0, 1, 2, 3, 4],
        params: [
            0: FxParamHuman(label: "fx_angulo"),
            1: FxParamHuman(label: "fx_frequencia", suffix: "Hz", decimals: 2),
            2: FxParamHuman(label: "fx_pivo"),
            3: FxParamHuman(label: "fx_fase"),
            4: FxParamHuman(label: "fx_decaimento", suffix: "1/s", decimals: 2),
        ])),
    ("aurea.motion.wiggle", FxEffectHuman(
        name: "fx_name_wiggle",
        keywords: "wiggle agitar aleatorio tremer mexer posicao rotacao escala wiggler random",
        principal: [0, 1, 2, 3, 4, 5],
        params: [
            0: FxParamHuman(label: "fx_frequencia", suffix: "Hz", decimals: 2),
            1: FxParamHuman(label: "fx_posicao_x", suffix: "px", decimals: 0),
            2: FxParamHuman(label: "fx_posicao_y", suffix: "px", decimals: 0),
            3: FxParamHuman(label: "fx_rotacao"),
            4: FxParamHuman(label: "fx_escala", decimals: 0),
            5: FxParamHuman(label: "fx_intensidade", decimals: 0),
            6: FxParamHuman(label: "fx_oitavas"),
            7: FxParamHuman(label: "fx_segurar_saltos"),
            8: FxParamHuman(label: "fx_semente"),
            9: FxParamHuman(label: "fx_pivo"),
        ])),
    ("aurea.motion.twitch", FxEffectHuman(
        name: "fx_name_twitch",
        keywords: "tremor trancos twitch shake tremer impacto camera na mao glitch sacudir",
        principal: [0, 1, 2, 3, 4, 5],
        params: [
            0: FxParamHuman(label: "fx_frequencia", suffix: "Hz", decimals: 1),
            1: FxParamHuman(label: "fx_intensidade", decimals: 1),
            2: FxParamHuman(label: "fx_rotacao"),
            3: FxParamHuman(label: "fx_escala", decimals: 1),
            4: FxParamHuman(label: "fx_suavizar", decimals: 0),
            5: FxParamHuman(label: "fx_decaimento", suffix: "1/s", decimals: 2),
            6: FxParamHuman(label: "fx_semente"),
        ])),
    ("aurea.transition.iris_wipe", FxEffectHuman(
        name: "fx_name_iris_wipe",
        keywords: "iris wipe circulo poligono transicao revelar abrir fechar",
        principal: [0, 1, 3, 5],
        params: [
            0: FxParamHuman(label: "fx_conclusao", decimals: 0),
            1: FxParamHuman(label: "fx_suavidade", decimals: 0),
            2: FxParamHuman(label: "fx_sentido_inverso"),
            3: FxParamHuman(label: "fx_centro"),
            4: FxParamHuman(label: "fx_rotacao"),
            5: FxParamHuman(label: "fx_lados_iris"),
        ])),
    ("aurea.transition.box_wipe", FxEffectHuman(
        name: "fx_name_box_wipe",
        keywords: "caixa box wipe retangulo transicao revelar",
        principal: [0, 1, 3, 4],
        params: [
            0: FxParamHuman(label: "fx_conclusao", decimals: 0),
            1: FxParamHuman(label: "fx_suavidade", decimals: 0),
            2: FxParamHuman(label: "fx_sentido_inverso"),
            3: FxParamHuman(label: "fx_centro"),
            4: FxParamHuman(label: "fx_rotacao"),
        ])),
    ("aurea.transition.venetian_blinds", FxEffectHuman(
        name: "fx_name_venetian_blinds",
        keywords: "persianas venetian blinds faixas listras transicao",
        principal: [0, 4, 3, 1],
        params: [
            0: FxParamHuman(label: "fx_conclusao", decimals: 0),
            1: FxParamHuman(label: "fx_suavidade", decimals: 0),
            2: FxParamHuman(label: "fx_sentido_inverso"),
            3: FxParamHuman(label: "fx_direcao"),
            4: FxParamHuman(label: "fx_faixas", decimals: 0),
        ])),
    ("aurea.blur.radial", FxEffectHuman(
        name: "fx_name_radial_blur",
        keywords: "desfoque radial radial blur zoom blur spin giro rotacional velocidade cc fast radial fast blur",
        principal: [0, 1, 2, 3, 4],
        params: [
            0: FxParamHuman(label: "fx_tipo"),
            1: FxParamHuman(label: "fx_intensidade", decimals: 0),
            2: FxParamHuman(label: "fx_centro"),
            3: FxParamHuman(label: "fx_qualidade"),
            4: FxParamHuman(label: "fx_mistura", decimals: 0),
        ])),
    ("aurea.distort.mirror", FxEffectHuman(
        name: "fx_name_mirror",
        keywords: "espelho mirror refletir simetria reflexo espelhar camada mirror layer flip inverter horizontal vertical dois eixos both axes quatro quadrantes sobrepor copia overlay copy alight motion am",
        principal: [0, 1, 2, 3, 4],
        params: [
            0: FxParamHuman(label: "fx_centro"),
            1: FxParamHuman(label: "fx_angulo"),
            2: FxParamHuman(label: "fx_trocar_lado"),
            5: FxParamHuman(decimals: 0),
        ])),
    ("aurea.transform.crop", FxEffectHuman(
        name: "fx_name_crop_edges",
        keywords: "cortar crop recortar bordas margens aparar",
        params: [
            0: FxParamHuman(label: "fx_esquerda", decimals: 0),
            1: FxParamHuman(label: "fx_topo", decimals: 0),
            2: FxParamHuman(label: "fx_direita", decimals: 0),
            3: FxParamHuman(label: "fx_base", decimals: 0),
            4: FxParamHuman(label: "fx_suavidade_borda", suffix: "px", decimals: 0),
        ])),
    ("aurea.stylize.vignette", FxEffectHuman(
        name: "fx_name_vignette",
        keywords: "vinheta vignette escurecer bordas cantos cc",
        params: [
            0: FxParamHuman(label: "fx_intensidade", decimals: 0),
            1: FxParamHuman(label: "fx_tamanho", decimals: 0),
            2: FxParamHuman(label: "fx_suavidade", decimals: 0),
            3: FxParamHuman(label: "fx_arredondamento", decimals: 0),
            4: FxParamHuman(label: "fx_centro"),
            5: FxParamHuman(label: "fx_cor"),
        ])),
    ("aurea.stylize.mosaic", FxEffectHuman(
        name: "fx_name_mosaic",
        keywords: "mosaico mosaic pixelar pixelate led painel celulas pixel parede de led matriz de pontos dot matrix",
        principal: [6, 0, 1, 2, 3, 5],
        params: [
            0: FxParamHuman(label: "fx_tamanho_celula", suffix: "px", decimals: 0),
            1: FxParamHuman(label: "fx_vao_celulas", decimals: 0),
            2: FxParamHuman(label: "fx_celulas_redondas"),
            3: FxParamHuman(label: "fx_sombreado", decimals: 0),
            4: FxParamHuman(label: "fx_vinheta_celula", decimals: 0),
            5: FxParamHuman(label: "fx_cor_fundo"),
            6: FxParamHuman(label: "fx_estilo"),
            7: FxParamHuman(label: "fx_vinheta", decimals: 0),
        ])),
    ("aurea.stylize.find_edges", FxEffectHuman(
        name: "fx_name_find_edges",
        keywords: "detectar bordas find edges contorno sobel desenho lapis",
        params: [
            0: FxParamHuman(label: "fx_intensidade", decimals: 0),
            1: FxParamHuman(label: "fx_largura", suffix: "px", decimals: 1),
            2: FxParamHuman(label: "fx_inverter"),
            3: FxParamHuman(label: "fx_mistura", decimals: 0),
        ])),
    // --- Pacote do editor antigo: o que só ele tinha ---
    ("aurea.color.fill", FxEffectHuman(
        name: "fx_name_fill",
        keywords: "preencher fill cor chapada tinta solido",
        params: [
            0: FxParamHuman(label: "fx_cor"),
            1: FxParamHuman(label: "fx_opacidade", decimals: 0),
        ])),
    ("aurea.color.balance_hls", FxEffectHuman(
        name: "fx_name_color_balance_hls",
        keywords: "equilibrio balanco cor hls matiz luz saturacao",
        params: [
            0: FxParamHuman(label: "fx_matiz", suffix: "°", decimals: 0),
            1: FxParamHuman(label: "fx_luminosidade", decimals: 0),
            2: FxParamHuman(label: "fx_saturacao", decimals: 0),
        ])),
    ("aurea.transition.range_wipe", FxEffectHuman(
        name: "fx_name_range_wipe",
        keywords: "wipe linear crop reveal mask revelar recorte varredura inicio fim",
        params: [
            0: FxParamHuman(label: "fxl_start"),
            1: FxParamHuman(label: "fxl_end"),
            2: FxParamHuman(label: "fx_angulo"),
            3: FxParamHuman(label: "fxl_softness"),
        ])),
    ("aurea.blur.chromatic_zoom", FxEffectHuman(
        name: "fx_name_chromatic_zoom",
        keywords: "chromatic zoom blur rgb aberration desfoque zoom cromatico separacao radial",
        principal: [0, 1, 4, 5],
        params: [
            0: FxParamHuman(label: "fx_centro"),
            1: FxParamHuman(label: "fx_intensidade"),
            2: FxParamHuman(label: "fx_esticar_bordas"),
            3: FxParamHuman(label: "fx_mistura"),
            4: FxParamHuman(label: "fxl_rgb_separation"),
            5: FxParamHuman(label: "fxl_adaptive_sampling"),
        ])),
    ("aurea.blur.zoom", FxEffectHuman(
        name: "fx_name_zoom_blur",
        keywords: "zoom rastro radial lente empurrar desfoque cc fast blur cc radial fast blur radial fast blur mais claro mais escuro brightest darkest",
        params: [
            0: FxParamHuman(label: "fx_centro"),
            1: FxParamHuman(label: "fx_intensidade", decimals: 0),
            2: FxParamHuman(label: "fx_esticar_bordas"),
            3: FxParamHuman(label: "fx_mistura", decimals: 0),
            4: FxParamHuman(label: "fxl_mode"),
        ])),
    ("aurea.distort.bulge", FxEffectHuman(
        name: "fx_name_bulge",
        keywords: "bojo bulge pinca estufar puxar lente centro pinch",
        params: [
            0: FxParamHuman(label: "fx_centro"),
            1: FxParamHuman(label: "fx_raio", suffix: "%", decimals: 0),
            2: FxParamHuman(label: "fx_altura", suffix: "%", decimals: 0),
            3: FxParamHuman(label: "fx_mistura", decimals: 0),
        ])),
    ("aurea.pattern.checkerboard", FxEffectHuman(
        name: "fx_name_checkerboard",
        keywords: "xadrez checkerboard quadriculado tabuleiro celulas padrao",
        params: [
            0: FxParamHuman(label: "fx_largura_celula", suffix: "px", decimals: 0),
            1: FxParamHuman(label: "fx_altura_celula", suffix: "px", decimals: 0),
            2: FxParamHuman(label: "fx_ancora"),
            3: FxParamHuman(label: "fx_rotacao", suffix: "°", decimals: 0),
            4: FxParamHuman(label: "fx_suavidade_borda", suffix: "px", decimals: 0),
            5: FxParamHuman(label: "fx_inverter"),
            6: FxParamHuman(label: "fx_opacidade", decimals: 0),
            7: FxParamHuman(label: "fx_cor"),
        ])),
    ("aurea.pattern.hexagonal", FxEffectHuman(
        name: "fx_name_hexagonal",
        keywords: "hexagonal favos abelha painel led malha matriz",
        params: [
            0: FxParamHuman(label: "fx_tamanho_celula", suffix: "px", decimals: 0),
            1: FxParamHuman(label: "fx_ancora"),
            2: FxParamHuman(label: "fx_rotacao", suffix: "°", decimals: 0),
            3: FxParamHuman(label: "fx_espessura", suffix: "px", decimals: 0),
            4: FxParamHuman(label: "fx_suavidade_borda", suffix: "px", decimals: 0),
            5: FxParamHuman(label: "fx_inverter"),
            6: FxParamHuman(label: "fx_opacidade", decimals: 0),
            7: FxParamHuman(label: "fx_cor"),
        ])),
    ("aurea.stylize.drop_shadow", FxEffectHuman(
        name: "fx_name_drop_shadow",
        keywords: "sombra projetada drop shadow atras texto caixa distancia",
        params: [
            0: FxParamHuman(label: "fx_cor_sombra"),
            1: FxParamHuman(label: "fx_opacidade", decimals: 0),
            2: FxParamHuman(label: "fx_direcao", suffix: "°", decimals: 0),
            3: FxParamHuman(label: "fx_distancia", suffix: "px", decimals: 0),
            4: FxParamHuman(label: "fx_suavidade", suffix: "px", decimals: 0),
            5: FxParamHuman(label: "fxo_shadow_only"),
        ])),
    ("aurea.stylize.border", FxEffectHuman(
        name: "fx_name_border",
        keywords: "borda contorno moldura traco outline",
        params: [
            0: FxParamHuman(label: "fx_cor"),
            1: FxParamHuman(label: "fx_largura", suffix: "px", decimals: 0),
            2: FxParamHuman(label: "fx_opacidade", decimals: 0),
        ])),
    // --- IA ---
    ("aurea.color.area_deep_light", FxEffectHuman(
        name: "fx_name_area_deep_light",
        keywords: "area deep light iluminação relight key fill cor color profundidade depth",
        principal: [1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 0, 11],
        params: [
            0: FxParamHuman(label: "fx_mistura"),
            1: FxParamHuman(label: "fxdl_main"),
            2: FxParamHuman(label: "fx_direcao"),
            3: FxParamHuman(label: "fxl_light_height"),
            4: FxParamHuman(label: "fxdl_diffusion"),
            5: FxParamHuman(label: "fxl_light_color"),
            6: FxParamHuman(label: "fxdl_fill"),
            7: FxParamHuman(label: "fxdl_fill_color"),
            8: FxParamHuman(label: "fxl_exposure"),
            9: FxParamHuman(label: "fx_contraste"),
            10: FxParamHuman(label: "fx_saturacao"),
            11: FxParamHuman(label: "fxdl_use_depth"),
        ])),
    // 1.1.6 Cena 3D: os rótulos dos parâmetros vêm da tabela de tradução do motor.
    ("aurea.ai.depth_relief", FxEffectHuman(
        name: "fx_name_depth_relief",
        keywords: "relevo 3d relief profundidade depth malha mesh paralaxe parallax camera ia ai",
        principal: [0, 1, 3, 9, 5, 2])),
    ("aurea.ai.volumetric_light", FxEffectHuman(
        name: "fx_name_volumetric_light",
        keywords: "luz volumetrica volumetric light raios god rays feixes nevoa fog poeira dust ia ai contraluz rim relight",
        principal: [0, 1, 2, 19, 3, 5, 10, 13])),
    ("aurea.ai.depth_light", FxEffectHuman(
        name: "fx_name_depth_light",
        keywords: "luz 3d light iluminacao relight lanterna flashlight point light escuro dark sombra shadow reflexo specular halo profundidade depth map mir blender ia ai",
        principal: [0, 1, 2, 3, 4, 5, 10, 12, 15])),
    ("aurea.ai.depth_map", FxEffectHuman(
        name: "fx_name_depth_map",
        keywords: "profundidade depth mapa ia ai midas distancia perto longe z matte fundo",
        params: [
            0: FxParamHuman(label: "fx_mistura", decimals: 0),
            1: FxParamHuman(label: "fx_inverter"),
            2: FxParamHuman(label: "fx_suavizacao", decimals: 0),
        ])),
    ("aurea.color.hue_saturation", FxEffectHuman(
        name: "fx_name_hue_saturation",
        keywords: "matiz saturacao hue saturation luminosidade colorir tom cor",
        principal: [0, 1, 2, 3],
        params: [
            0: FxParamHuman(label: "fx_matiz"),
            1: FxParamHuman(label: "fx_saturacao", decimals: 0),
            2: FxParamHuman(label: "fx_luminosidade", decimals: 0),
            3: FxParamHuman(label: "fx_colorir"),
            4: FxParamHuman(label: "fx_matiz_colorir"),
            5: FxParamHuman(label: "fx_saturacao_colorir", decimals: 0),
            6: FxParamHuman(label: "fx_mistura", decimals: 0),
        ])),
    // --- Geradores e recorte do editor antigo ---
    ("aurea.generate.fractal_noise", FxEffectHuman(
        name: "fx_name_fractal_noise",
        keywords: "ruido fractal fractal noise nuvem fumaca textura turbulencia perlin simplex turbulent",
        principal: [0, 1, 2, 6, 7, 8],
        params: [
            0: FxParamHuman(label: "fx_tipo_ruido"),
            1: FxParamHuman(label: "fx_tipo_fractal"),
            2: FxParamHuman(label: "fx_contraste", decimals: 0),
            3: FxParamHuman(label: "fx_brilho", decimals: 0),
            4: FxParamHuman(label: "fx_inverter"),
            5: FxParamHuman(label: "fx_estouro"),
            6: FxParamHuman(label: "fx_escala", suffix: "px", decimals: 0),
            7: FxParamHuman(label: "fx_complexidade", suffix: "oitavas", decimals: 1),
            8: FxParamHuman(label: "fx_evolucao"),
            9: FxParamHuman(label: "fx_deslocamento", suffix: "px", decimals: 0),
            10: FxParamHuman(label: "fx_rotacao"),
            11: FxParamHuman(label: "fx_semente"),
            12: FxParamHuman(label: "fx_influencia_oitavas", decimals: 0),
            13: FxParamHuman(label: "fx_opacidade", decimals: 0),
            14: FxParamHuman(label: "fx_mistura_camada"),
            15: FxParamHuman(label: "fx_preencher_caixa"),
        ])),
    ("aurea.generate.gradient_ramp", FxEffectHuman(
        name: "fx_name_gradient_ramp",
        keywords: "degrade gradient ramp gradiente linear radial duas cores",
        principal: [0, 1, 2, 3, 4, 6],
        params: [
            0: FxParamHuman(label: "fx_forma"),
            1: FxParamHuman(label: "fx_ponto_inicial"),
            2: FxParamHuman(label: "fx_ponto_final"),
            3: FxParamHuman(label: "fx_cor_inicial"),
            4: FxParamHuman(label: "fx_cor_final"),
            5: FxParamHuman(label: "fx_dispersao", suffix: "px", decimals: 0),
            6: FxParamHuman(label: "fx_mistura_original", decimals: 0),
            7: FxParamHuman(label: "fx_mistura_camada"),
            8: FxParamHuman(label: "fx_preencher_caixa"),
        ])),
    ("aurea.generate.four_color_gradient", FxEffectHuman(
        name: "fx_name_four_color_gradient",
        keywords: "degrade 4 cores four color gradient quatro cores cantos",
        principal: [4, 5, 6, 7, 8, 10],
        params: [
            0: FxParamHuman(label: "fx_ponto_1"),
            1: FxParamHuman(label: "fx_ponto_2"),
            2: FxParamHuman(label: "fx_ponto_3"),
            3: FxParamHuman(label: "fx_ponto_4"),
            4: FxParamHuman(label: "fx_cor_1"),
            5: FxParamHuman(label: "fx_cor_2"),
            6: FxParamHuman(label: "fx_cor_3"),
            7: FxParamHuman(label: "fx_cor_4"),
            8: FxParamHuman(label: "fx_suavidade", decimals: 0),
            9: FxParamHuman(label: "fx_ruido", decimals: 0),
            10: FxParamHuman(label: "fx_opacidade", decimals: 0),
            11: FxParamHuman(label: "fx_mistura_camada"),
            12: FxParamHuman(label: "fx_preencher_caixa"),
        ])),
    ("aurea.generate.audio_spectrum", FxEffectHuman(
        name: "fx_name_audio_spectrum",
        keywords: "espectro de audio audio spectrum som musica barras visualizador equalizador",
        principal: [0, 1, 4, 5, 7, 8, 10],
        params: [
            0: FxParamHuman(label: "fx_fonte_som"),
            1: FxParamHuman(label: "fx_bandas"),
            2: FxParamHuman(label: "fx_ponto_inicial"),
            3: FxParamHuman(label: "fx_ponto_final"),
            4: FxParamHuman(label: "fx_altura_maxima", suffix: "px", decimals: 0),
            5: FxParamHuman(label: "fx_espessura", suffix: "px", decimals: 1),
            6: FxParamHuman(label: "fx_suavidade", decimals: 0),
            7: FxParamHuman(label: "fx_cor_dentro"),
            8: FxParamHuman(label: "fx_cor_fora"),
            9: FxParamHuman(label: "fx_giro_matiz"),
            10: FxParamHuman(label: "fx_exibicao"),
            11: FxParamHuman(label: "fx_lado"),
            12: FxParamHuman(label: "fx_em_circulo"),
            13: FxParamHuman(label: "fx_compor_original"),
            14: FxParamHuman(label: "fx_sensibilidade", decimals: 0),
        ])),
    ("aurea.generate.raster_extrude", FxEffectHuman(
        name: "fx_name_raster_extrude",
        keywords: "extrusao extrusion extrude depth profundidade volume silhueta alpha alfa 3d reflexo reflection metal hdri",
        principal: [0, 1, 4, 5, 6],
        params: [
            0: FxParamHuman(label: "fxo_depth", suffix: "px", decimals: 1),
            1: FxParamHuman(label: "fxl_side_color"),
            2: FxParamHuman(label: "fxl_shading", scale: 100, suffix: "%", decimals: 0),
            3: FxParamHuman(label: "fxl_quality"),
            // Reflexo do ambiente, como nos modelos 3D (HDRI/estúdio da cena).
            4: FxParamHuman(label: "fxl_environment_reflection", scale: 100, suffix: "%", decimals: 0),
            5: FxParamHuman(label: "fxl_metal", scale: 100, suffix: "%", decimals: 0),
            6: FxParamHuman(label: "fx_rugosidade", scale: 100, suffix: "%", decimals: 0),
        ])),
    ("aurea.stylize.stroke_outline", FxEffectHuman(
        name: "fx_name_stroke_outline",
        keywords: "contorno stroke outline traco borda silhueta",
        params: [
            0: FxParamHuman(label: "fx_largura", suffix: "px", decimals: 1),
            1: FxParamHuman(label: "fx_cor"),
            2: FxParamHuman(label: "fx_suavidade", suffix: "px", decimals: 1),
            3: FxParamHuman(label: "fx_posicao"),
            4: FxParamHuman(label: "fx_opacidade", decimals: 0),
            5: FxParamHuman(label: "fxo_depth", suffix: "px", decimals: 1),
        ])),
    ("aurea.key.matte_refine", FxEffectHuman(
        name: "fx_name_matte_refine",
        keywords: "refinar recorte matte refine choke feather encolher suavizar mascara",
        params: [
            0: FxParamHuman(label: "fx_encolher", suffix: "px", decimals: 1),
            1: FxParamHuman(label: "fx_suavizar_borda", suffix: "px", decimals: 1),
            2: FxParamHuman(label: "fx_mostrar_mascara"),
        ])),
    // --- Pacote de áudio: efeitos de SOM (categoria Áudio) e os visuais ---
    ("aurea.audio.backwards", FxEffectHuman(
        name: "afx_name_backwards",
        keywords: "reverso backwards tras para frente inverter som trocar canais",
        params: [0: FxParamHuman(label: "afx_p_swap_channels")])),
    ("aurea.audio.delay", FxEffectHuman(
        name: "afx_name_delay",
        keywords: "atraso delay eco echo repeticao realimentacao feedback",
        principal: [0, 1, 2, 3, 4],
        params: [
            0: FxParamHuman(label: "afx_p_delay_time", decimals: 0),
            1: FxParamHuman(label: "afx_p_delay_amount", decimals: 0),
            2: FxParamHuman(label: "afx_p_feedback", decimals: 0),
            3: FxParamHuman(label: "afx_p_dry_out", decimals: 0),
            4: FxParamHuman(label: "afx_p_wet_out", decimals: 0),
        ])),
    ("aurea.audio.flange_chorus", FxEffectHuman(
        name: "afx_name_flange_chorus",
        keywords: "flange flanger chorus coro vozes modulacao",
        principal: [0, 1, 2, 3, 7, 8],
        params: [
            0: FxParamHuman(label: "afx_p_voice_separation", decimals: 1),
            1: FxParamHuman(label: "afx_p_voices"),
            2: FxParamHuman(label: "afx_p_mod_rate", decimals: 2),
            3: FxParamHuman(label: "afx_p_mod_depth", decimals: 0),
            4: FxParamHuman(label: "afx_p_voice_phase", decimals: 0),
            5: FxParamHuman(label: "afx_p_invert_phase"),
            6: FxParamHuman(label: "afx_p_stereo_voices"),
            7: FxParamHuman(label: "afx_p_dry_out", decimals: 0),
            8: FxParamHuman(label: "afx_p_wet_out", decimals: 0),
        ])),
    ("aurea.audio.high_low_pass", FxEffectHuman(
        name: "afx_name_high_low_pass",
        keywords: "passa alta passa baixa high low pass filtro corte graves agudos",
        params: [
            0: FxParamHuman(label: "afx_p_filter_options"),
            1: FxParamHuman(label: "afx_p_cutoff", decimals: 0),
            2: FxParamHuman(label: "afx_p_dry_out", decimals: 0),
            3: FxParamHuman(label: "afx_p_wet_out", decimals: 0),
        ])),
    ("aurea.audio.stereo_mixer", FxEffectHuman(
        name: "afx_name_stereo_mixer",
        keywords: "mixer estereo stereo pan balanco nivel fase canais",
        params: [
            0: FxParamHuman(label: "afx_p_left_level", decimals: 0),
            1: FxParamHuman(label: "afx_p_right_level", decimals: 0),
            2: FxParamHuman(label: "afx_p_left_pan", decimals: 0),
            3: FxParamHuman(label: "afx_p_right_pan", decimals: 0),
            4: FxParamHuman(label: "afx_p_invert_phase"),
        ])),
    ("aurea.audio.modulator", FxEffectHuman(
        name: "afx_name_modulator",
        keywords: "modulador modulator vibrato tremolo",
        params: [
            0: FxParamHuman(label: "afx_p_mod_type"),
            1: FxParamHuman(label: "afx_p_mod_rate", decimals: 2),
            2: FxParamHuman(label: "afx_p_mod_depth", decimals: 1),
            3: FxParamHuman(label: "afx_p_amp_mod", decimals: 0),
        ])),
    ("aurea.audio.parametric_eq", FxEffectHuman(
        name: "afx_name_parametric_eq",
        keywords: "eq equalizador parametrico parametric bandas graves agudos",
        principal: Array(0..<12),
        params: [
            0: FxParamHuman(label: "afx_p_band1_enable"),
            1: FxParamHuman(label: "afx_p_band1_freq", decimals: 0),
            2: FxParamHuman(label: "afx_p_band1_width", decimals: 1),
            3: FxParamHuman(label: "afx_p_band1_gain", decimals: 1),
            4: FxParamHuman(label: "afx_p_band2_enable"),
            5: FxParamHuman(label: "afx_p_band2_freq", decimals: 0),
            6: FxParamHuman(label: "afx_p_band2_width", decimals: 1),
            7: FxParamHuman(label: "afx_p_band2_gain", decimals: 1),
            8: FxParamHuman(label: "afx_p_band3_enable"),
            9: FxParamHuman(label: "afx_p_band3_freq", decimals: 0),
            10: FxParamHuman(label: "afx_p_band3_width", decimals: 1),
            11: FxParamHuman(label: "afx_p_band3_gain", decimals: 1),
        ])),
    ("aurea.audio.room_reverb", FxEffectHuman(
        name: "afx_name_reverb",
        keywords: "reverb reverberacao sala eco ambiencia",
        params: [
            0: FxParamHuman(label: "afx_p_reverb_time", decimals: 0),
            1: FxParamHuman(label: "afx_p_diffusion", decimals: 0),
            2: FxParamHuman(label: "afx_p_decay", decimals: 0),
            3: FxParamHuman(label: "afx_p_brightness", decimals: 0),
            4: FxParamHuman(label: "afx_p_dry_out", decimals: 0),
            5: FxParamHuman(label: "afx_p_wet_out", decimals: 0),
        ])),
    ("aurea.audio.tone", FxEffectHuman(
        name: "afx_name_tone",
        keywords: "tom tone gerador seno onda quadrada bip nota acorde",
        principal: [0, 1, 2, 3, 4, 5, 6],
        params: [
            0: FxParamHuman(label: "afx_p_waveform"),
            1: FxParamHuman(label: "afx_p_freq1", decimals: 2),
            2: FxParamHuman(label: "afx_p_freq2", decimals: 2),
            3: FxParamHuman(label: "afx_p_freq3", decimals: 2),
            4: FxParamHuman(label: "afx_p_freq4", decimals: 2),
            5: FxParamHuman(label: "afx_p_freq5", decimals: 2),
            6: FxParamHuman(label: "afx_p_level", decimals: 0),
        ])),
    ("aurea.generate.audio_waveform", FxEffectHuman(
        name: "afx_name_audio_waveform",
        keywords: "forma de onda waveform audio osciloscopio som visualizador",
        principal: [0, 1, 2, 4, 7, 10, 11, 13],
        params: [
            0: FxParamHuman(label: "afx_p_audio_layer"),
            1: FxParamHuman(label: "fx_ponto_inicial"),
            2: FxParamHuman(label: "fx_ponto_final"),
            3: FxParamHuman(label: "afx_p_displayed_samples"),
            4: FxParamHuman(label: "fx_altura_maxima", suffix: "px", decimals: 0),
            5: FxParamHuman(label: "afx_p_audio_duration", decimals: 0),
            6: FxParamHuman(label: "afx_p_audio_offset", decimals: 0),
            7: FxParamHuman(label: "fx_espessura", suffix: "px", decimals: 1),
            8: FxParamHuman(label: "fx_suavidade", decimals: 0),
            9: FxParamHuman(label: "afx_p_random_seed"),
            10: FxParamHuman(label: "afx_p_inside_color"),
            11: FxParamHuman(label: "afx_p_outside_color"),
            12: FxParamHuman(label: "afx_p_waveform_options"),
            13: FxParamHuman(label: "afx_p_display_options"),
            14: FxParamHuman(label: "fx_compor_original"),
        ])),
    ("aurea.generate.spectrum_analyzer", FxEffectHuman(
        name: "afx_name_spectrum",
        keywords: "espectro de audio audio spectrum som musica barras visualizador equalizador frequencias",
        principal: [0, 1, 2, 3, 4, 5, 6, 7, 12, 13, 18, 19],
        params: [
            0: FxParamHuman(label: "afx_p_audio_layer"),
            1: FxParamHuman(label: "fx_ponto_inicial"),
            2: FxParamHuman(label: "fx_ponto_final"),
            3: FxParamHuman(label: "afx_p_polar"),
            4: FxParamHuman(label: "afx_p_start_freq", decimals: 0),
            5: FxParamHuman(label: "afx_p_end_freq", decimals: 0),
            6: FxParamHuman(label: "afx_p_freq_bands"),
            7: FxParamHuman(label: "fx_altura_maxima", suffix: "px", decimals: 0),
            8: FxParamHuman(label: "afx_p_audio_duration", decimals: 0),
            9: FxParamHuman(label: "afx_p_audio_offset", decimals: 0),
            10: FxParamHuman(label: "fx_espessura", suffix: "px", decimals: 1),
            11: FxParamHuman(label: "fx_suavidade", decimals: 0),
            12: FxParamHuman(label: "afx_p_inside_color"),
            13: FxParamHuman(label: "afx_p_outside_color"),
            14: FxParamHuman(label: "afx_p_blend_overlap"),
            15: FxParamHuman(label: "afx_p_hue_interp"),
            16: FxParamHuman(label: "afx_p_dynamic_hue"),
            17: FxParamHuman(label: "afx_p_color_symmetry"),
            18: FxParamHuman(label: "afx_p_display_options"),
            19: FxParamHuman(label: "afx_p_side_options"),
            20: FxParamHuman(label: "afx_p_duration_averaging"),
            21: FxParamHuman(label: "fx_compor_original"),
        ])),
    ("aurea.stylize.ball_grid", FxEffectHuman(
        name: "afx_name_balls",
        keywords: "bolas esferas balls spheres grade particulas explodir dispersar torcer cc ball action",
        principal: [0, 1, 2, 3, 4, 5, 6],
        params: [
            0: FxParamHuman(label: "afx_p_scatter", suffix: "px", decimals: 0),
            1: FxParamHuman(label: "afx_p_rotation_axis"),
            2: FxParamHuman(label: "afx_p_rotation"),
            3: FxParamHuman(label: "afx_p_twist_property"),
            4: FxParamHuman(label: "afx_p_twist_angle"),
            5: FxParamHuman(label: "afx_p_grid_spacing", suffix: "px", decimals: 1),
            6: FxParamHuman(label: "afx_p_ball_size", decimals: 0),
            7: FxParamHuman(label: "afx_p_instability_state"),
            8: FxParamHuman(label: "afx_p_instability", suffix: "px", decimals: 1),
            9: FxParamHuman(label: "fx_deform_light_direction"),
            10: FxParamHuman(label: "fx_mistura", decimals: 0),
        ])),
    // Desintegrar: a camada se desfaz em fragmentos que voam.
    ("aurea.transition.disintegrate", FxEffectHuman(
        name: "afx_name_disintegrate",
        keywords: "desintegrar disintegrate particulas particles fragmentos poeira dust cinzas dissolver explodir transicao",
        principal: [0, 1, 2, 3, 5, 11],
        params: [
            0: FxParamHuman(decimals: 0),
            2: FxParamHuman(suffix: "px", decimals: 1),
            3: FxParamHuman(decimals: 0),
            5: FxParamHuman(suffix: "px", decimals: 0),
            6: FxParamHuman(label: "particular_turbulence", suffix: "px", decimals: 0),
            7: FxParamHuman(suffix: "px", decimals: 0),
            8: FxParamHuman(decimals: 0),
            11: FxParamHuman(label: "afx_p_edge_glow", decimals: 0),
            12: FxParamHuman(label: "fx_mistura", decimals: 0),
        ])),
    // Particular: as partículas do app antigo.
    ("aurea.generate.particular", FxEffectHuman(
        name: "afx_name_particular",
        keywords: "particulas particles particular emissor emitter neve snow chuva rain fogo fire faiscas sparks fogos fireworks poeira dust bokeh cc rainfall snowfall particle world",
        principal: [48, 52, 0, 9, 13, 15, 22, 24, 27, 32, 33, 35, 38],
        params: [
            48: FxParamHuman(label: "particular_shape"),
            52: FxParamHuman(label: "particle_emission"),
            53: FxParamHuman(label: "particle_path_layer"),
            54: FxParamHuman(label: "particle_sprite_layer"),
            55: FxParamHuman(label: "particle_form_x"),
            56: FxParamHuman(label: "particle_form_y"),
            57: FxParamHuman(label: "particle_form_z"),
            58: FxParamHuman(label: "particle_disperse"),
            59: FxParamHuman(label: "particle_size_curve"),
            60: FxParamHuman(label: "particle_opacity_curve"),
            61: FxParamHuman(label: "particle_use_life_gradient"),
            62: FxParamHuman(label: "particle_life_gradient"),
        ])),
    // --- 0.4.5: pedidos de usuários. Nomes de produtos de terceiros (Light Wrap
    // dos compositores, Magic Bullet Looks, Ballpoint/Dust dos pacotes de
    // transição) só como palavras de busca, como no pacote CC. Mesmos
    // principais do Android (EffectsHuman.kt).
    ("aurea.distort.water_reflection", FxEffectHuman(
        name: "fx045_name_water_reflection",
        keywords: "reflexo na agua water reflection espelho mirror lago lake rio river mar sea oceano ocean ondas waves ondulacao ripple poca puddle superficie surface horizonte horizon",
        principal: [0, 2, 4, 5, 6, 7, 3, 11])),
    // 0.5.2: pacote "Mar" (SeaEffects.cpp) + a Ondulação radial com velocidade e
    // brilho. Mesmos principais do Android (EffectsHuman.kt).
    ("aurea.generate.ocean", FxEffectHuman(name: "sea_name_ocean",
        keywords: "oceano ocean mar sea agua water onda ondas wave waves praia beach horizonte horizon gerstner espuma foam sol sun ceu sky fundo background oceano realista desenho",
        principal: [0, 1, 2, 3, 10, 11, 5, 6, 14, 15, 7])),
    ("aurea.distort.underwater", FxEffectHuman(name: "sea_name_underwater",
        keywords: "embaixo dagua debaixo dagua underwater submerso mar sea oceano ocean agua water onda wave fundo do mar caustica caustics raios de luz god rays particulas mergulho dive piscina pool",
        principal: [0, 3, 6, 7, 8, 5, 2])),
    ("aurea.light.caustics", FxEffectHuman(name: "sea_name_caustics",
        keywords: "causticas caustics luz na agua water light mar sea oceano ocean piscina pool fundo onda wave reflexo",
        principal: [1, 3, 2, 4, 5, 0, 6])),
    ("aurea.transition.shore_wave", FxEffectHuman(name: "sea_name_shore_wave",
        keywords: "onda na praia shore wave wave wipe transicao transition mar sea oceano ocean praia beach espuma foam agua water onda ondas",
        principal: [0, 1, 2, 3, 6, 8, 4, 9])),
    ("aurea.distort.ripple", FxEffectHuman(
        keywords: "ondulacao radial ripple onda wave anel rings agua water gota drop lago lake mar sea poca puddle",
        principal: [0, 1, 2, 3, 6, 7, 5, 4])),
    ("aurea.light.light_wrap", FxEffectHuman(
        name: "fx045_name_light_wrap",
        keywords: "light wrap envolver com luz luz de borda edge light envoltorio wrap composicao compositing recorte keying chroma fundo background integrar blend",
        principal: [0, 1, 2, 3, 4, 5])),
    ("aurea.color.looks", FxEffectHuman(
        name: "fx045_name_looks",
        keywords: "magic bullet looks look looks de cinema cinematic filme film preset filtro filter teal orange bleach bypass noir vintage cyberpunk sepia pastel hora dourada golden hour noite americana day for night faroeste western correcao de cor color grade",
        principal: [0, 1, 2, 3, 4, 5])),
    ("aurea.transition.ballpoint", FxEffectHuman(
        name: "fx045_name_ballpoint",
        keywords: "ballpoint caneta esferografica pen bic rabisco scribble rabiscar hachura hatch desenho drawing escrita handwriting revelar reveal tinta ink transicao transition",
        principal: [0, 1, 2, 3, 4, 5, 9])),
    ("aurea.transition.dust", FxEffectHuman(
        name: "fx045_name_dust",
        keywords: "dust poeira po areia sand cinzas ashes vento wind desintegrar disintegrate particulas particles desfazer dissolver dissolve sumir transicao transition",
        principal: [0, 1, 5, 6, 7, 2, 13])),
    // Sinônimos de busca (nomes do After Effects e da referência) dos efeitos sem ficha.
    ("aurea.blur.box", FxEffectHuman(keywords: "fast box blur")),
    ("aurea.blur.directional", FxEffectHuman(keywords: "motion blur")),
    ("aurea.light.lens_flare", FxEffectHuman(keywords: "optical flares")),
    ("aurea.distort.fisheye", FxEffectHuman(keywords: "cc lens fisheye")),
    ("aurea.distort.corner_pin", FxEffectHuman(keywords: "cc power pin")),
    ("aurea.color.cube_lut", FxEffectHuman(keywords: "apply color lut")),
    ("aurea.key.rotobrush", FxEffectHuman(keywords: "roto brush rotoscope")),
    // 0.4.5: Remover fundo (sem tela verde). Mesma ficha do Android (EffectsHuman.kt).
    ("aurea.key.background_remove", FxEffectHuman(name: "bg_remove_fx_name",
        keywords: "remove background background remover remover fundo tirar fundo recortar pessoa sem tela verde chroma key green screen quitar fondo borrar fondo удалить фон बैकग्राउंड हटाएँ إزالة الخلفية hapus latar blurrr capcut cutout segment",
        principal: [10, 2, 1, 9, 5, 3])),
    ("aurea.color.rgb_split", FxEffectHuman(keywords: "rgb shift")),
    // 0.4.5 (pedidos de usuários): ladrilhos que se mexem e caixa oca do Alight
    // Motion, Time Displacement do AE. Mesmas fichas do Android (EffectsHuman.kt).
    ("aurea.distort.tile_shift", FxEffectHuman(name: "fx045d_name_tile_shift",
        keywords: "tile shift deslocar ladrilhos ladrilho azulejo mosaico grade quadrados blocos fileiras colunas aleatorio glitch alight motion am",
        principal: [0, 1, 2, 3, 4], params: [0: FxParamHuman(decimals: 0), 1: FxParamHuman(decimals: 0), 3: FxParamHuman(decimals: 0)])),
    ("aurea.distort.hex_tile_rotate", FxEffectHuman(name: "fx045d_name_hex_tile_rotate",
        keywords: "hexagon tile rotate hexagono hexagonal hex colmeia honeycomb celulas girar rotacao rodar mosaico alight motion am",
        principal: [0, 1, 2, 3, 4], params: [0: FxParamHuman(decimals: 0), 3: FxParamHuman(decimals: 0)])),
    ("aurea.distort.hex_tile_shift", FxEffectHuman(name: "fx045d_name_hex_tile_shift",
        keywords: "hexagon tile shift hexagono hexagonal hex colmeia honeycomb celulas deslocar mover mosaico alight motion am",
        principal: [0, 1, 2, 3, 4], params: [0: FxParamHuman(decimals: 0), 1: FxParamHuman(decimals: 0), 3: FxParamHuman(decimals: 0)])),
    ("aurea.distort.hollow_box", FxEffectHuman(name: "fx045d_name_hollow_box",
        keywords: "hollow box caixa oca vazada cubo cube box 3d lados recorte contorno moldura alight motion am",
        principal: [6, 7, 8, 10, 2, 3, 4], params: [3: FxParamHuman(decimals: 1), 4: FxParamHuman(decimals: 0), 5: FxParamHuman(decimals: 1)])),
    ("aurea.time.time_displacement", FxEffectHuman(name: "fx045d_name_time_displacement",
        keywords: "time displacement deslocamento no tempo deslocamento temporal slit scan fenda atraso mapa luminancia brilho after effects ae kee",
        principal: [0, 1, 2, 3, 4, 5], params: [2: FxParamHuman(decimals: 2), 3: FxParamHuman(decimals: 0)])),
    // 0.4.6: efeitos novos (GapEffects046.cpp).
    ("aurea.distort.swirl", FxEffectHuman(name: "fx046_name_swirl", keywords: "swirl twirl redemoinho girar espiral vortex", principal: [0, 1, 2, 3, 4])),
    ("aurea.distort.polar_coordinates", FxEffectHuman(name: "fx046_name_polar", keywords: "polar coordinates coordenadas polares circulo planeta tiny planet", principal: [0, 1, 2])),
    ("aurea.distort.tunnel", FxEffectHuman(name: "fx046_name_tunnel", keywords: "tunnel tunel infinito viagem warp", principal: [0, 1, 2, 3, 4, 5])),
    ("aurea.distort.magnify", FxEffectHuman(name: "fx046_name_magnify", keywords: "magnify lupa zoom ampliar lente", principal: [0, 1, 2, 3, 4, 5])),
    ("aurea.stylize.long_shadow", FxEffectHuman(name: "fx046_name_long_shadow", keywords: "long shadow sombra longa flat design", principal: [0, 1, 2, 3, 4, 5])),
    ("aurea.stylize.roughen_edges", FxEffectHuman(name: "fx046_name_roughen", keywords: "roughen edges bordas asperas corroer papel rasgado", principal: [0, 1, 2, 3])),
    ("aurea.stylize.contour_lines", FxEffectHuman(name: "fx046_name_contour", keywords: "contour lines curvas de nivel topografico mapa linhas", principal: [0, 1, 2, 3, 4])),
    ("aurea.light.inner_glow", FxEffectHuman(name: "fx046_name_inner_glow", keywords: "inner glow brilho interno luz borda dentro", principal: [0, 1, 2, 3, 4])),
    ("aurea.generate.lightning", FxEffectHuman(name: "fx046_name_lightning", keywords: "lightning raio relampago eletrico eletricidade descarga", principal: [0, 1, 2, 3, 4, 5, 6, 7, 8, 9])),
    ("aurea.generate.voronoi_cells", FxEffectHuman(name: "fx046_name_voronoi", keywords: "voronoi cells celulas vitral mosaico bolhas", principal: [0, 1, 2, 3, 4, 5, 6])),
    // Lote "AE 2026" (AeEffects2026*.cpp). Mesmas fichas do Android (EffectsHuman.kt).
    ("aurea.key.unmult", FxEffectHuman(name: "aefx_name_unmult", keywords: "unmult unmultiply remover preto fundo preto tirar preto luz fogo logo transparencia add screen knock out black", principal: [0, 1, 2, 3])),
    ("aurea.color.leave_color", FxEffectHuman(name: "aefx_name_leave_color", keywords: "leave color manter cor so uma cor cor seletiva sin city pb parcial isolar cor descolorir", principal: [0, 1, 2, 3, 4])),
    ("aurea.color.change_color", FxEffectHuman(name: "aefx_name_change_color", keywords: "change color mudar cor trocar cor substituir cor matiz hue recolorir", principal: [1, 2, 3, 4, 5, 6, 7])),
    ("aurea.color.change_to_color", FxEffectHuman(name: "aefx_name_change_to_color", keywords: "change to color mudar para cor trocar cor de para substituir recolorir", principal: [0, 1, 2, 3, 4, 7])),
    ("aurea.color.photo_filter", FxEffectHuman(name: "aefx_name_photo_filter", keywords: "photo filter filtro de foto quente frio aquecimento resfriamento warming cooling sepia lente", principal: [0, 1, 2, 3])),
    ("aurea.color.black_white", FxEffectHuman(name: "aefx_name_black_white", keywords: "black white preto e branco pb monocromatico cinza tons de cinza bw grayscale", principal: [0, 1, 2, 3, 4, 5, 6, 7])),
    ("aurea.color.selective_color", FxEffectHuman(name: "aefx_name_selective_color", keywords: "selective color cor seletiva cmyk ciano magenta amarelo preto correcao", principal: [0, 1, 2, 3, 4])),
    ("aurea.color.alpha_levels", FxEffectHuman(name: "aefx_name_alpha_levels", keywords: "alpha levels niveis do alfa transparencia opacidade canal alfa")),
    ("aurea.color.remove_color_matting", FxEffectHuman(name: "aefx_name_remove_color_matting", keywords: "remove color matting remover fosco de cor borda halo premultiplicado unpremultiply")),
    ("aurea.color.arithmetic", FxEffectHuman(name: "aefx_name_arithmetic", keywords: "arithmetic aritmetica canal somar subtrair multiplicar diferenca bits")),
    ("aurea.key.color_range", FxEffectHuman(name: "aefx_name_color_range", keywords: "color range faixa de cor chave key keying recorte lab yuv rgb tela verde", principal: [0, 1, 2, 3, 4, 5, 6, 7])),
    ("aurea.stylize.strobe_light", FxEffectHuman(name: "aefx_name_strobe_light", keywords: "strobe light luz estroboscopica flash piscar balada pisca", principal: [0, 1, 2, 3, 4, 5, 6])),
    ("aurea.stylize.noise_hls", FxEffectHuman(name: "aefx_name_noise_hls", keywords: "noise hls ruido hls matiz luminosidade saturacao granulado grao")),
    ("aurea.stylize.noise_hls_auto", FxEffectHuman(name: "aefx_name_noise_hls_auto", keywords: "noise hls auto ruido hls automatico animado matiz luminosidade saturacao grao")),
    ("aurea.stylize.noise_alpha", FxEffectHuman(name: "aefx_name_noise_alpha", keywords: "noise alpha ruido alfa transparencia granulado dissolver", principal: [0, 1, 2, 3, 4, 5])),
    ("aurea.color.blend_layers", FxEffectHuman(name: "aefx_name_blend_layers", keywords: "blend mesclar misturar camadas crossfade transicao cruzada so cor clarear escurecer")),
    ("aurea.key.difference_matte", FxEffectHuman(name: "aefx_name_difference_matte", keywords: "difference matte fosco por diferenca chave recorte fundo limpo plate")),
    // 1.2.5: o alfa vindo de um canal de outra camada.
    ("aurea.key.set_matte", FxEffectHuman(name: "aefx_name_set_matte", keywords: "set matte definir fosco mascara alfa canal luminancia outra camada track matte recorte")),
    // 1.2.5: a pilha de efeitos composta com a camada antes deles (busca acha "cc composite").
    ("aurea.composite.original", FxEffectHuman(name: "aefx_name_composite_original", keywords: "composite original compor com o original cc composite antes dos efeitos mesclar modo de mesclagem opacidade apenas rgb atras na frente", principal: [0, 1, 2])),
    ("aurea.distort.warp_styles", FxEffectHuman(name: "aefx_name_warp_styles", keywords: "warp styles deformar estilos arco bandeira onda peixe bojo torcer inflar espremer olho de peixe texto")),
    ("aurea.stylize.emboss", FxEffectHuman(name: "aefx_name_emboss", keywords: "emboss relevo gravado alto relevo cinza")),
    ("aurea.stylize.color_emboss", FxEffectHuman(name: "aefx_name_color_emboss", keywords: "color emboss relevo colorido gravado alto relevo")),
    ("aurea.stylize.radial_shadow", FxEffectHuman(name: "aefx_name_radial_shadow", keywords: "radial shadow sombra radial luz pontual projetada", principal: [0, 1, 2, 3, 4, 5, 6, 7])),
    ("aurea.stylize.inner_shadow", FxEffectHuman(name: "aefx_name_inner_shadow", keywords: "inner shadow sombra interna photoshop estilo de camada")),
    ("aurea.stylize.bevel_edges", FxEffectHuman(name: "aefx_name_bevel_edges", keywords: "bevel edges bisel das bordas chanfro moldura botao 3d")),
    ("aurea.stylize.brush_strokes", FxEffectHuman(name: "aefx_name_brush_strokes", keywords: "brush strokes pinceladas pintura pintado oleo aquarela artistico pincel")),
    ("aurea.key.simple_wire_removal", FxEffectHuman(name: "aefx_name_simple_wire_removal", keywords: "simple wire removal remocao de fio cabo apagar fio retoque limpar")),
    ("aurea.stylize.texturize", FxEffectHuman(name: "aefx_name_texturize", keywords: "texturize texturizar textura relevo lona tela papel")),
    // 0.5.2: Textura (TextureOverlayEffect.cpp) — folha procedural por cima da camada.
    ("aurea.stylize.texture_overlay", FxEffectHuman(name: "tex_section", keywords: "textura texture overlay sobreposicao papel paper papel amassado crumpled grao de filme film grain poeira dust arranhoes scratches concreto concrete lona canvas tecido fabric grunge meio-tom halftone ruido noise vidro fosco frosted glass pedra stone madeira wood metal escovado brushed couro leather imagem galeria foto vintage", principal: [0, 1, 2, 3, 4, 5, 6, 7])),
    ("aurea.stylize.plastic", FxEffectHuman(name: "aefx_name_plastic", keywords: "plastic plastico relevo brilho especular metal 3d luz", principal: [1, 2, 3, 6, 9, 10, 13, 14])),
    ("aurea.blur.bilateral", FxEffectHuman(name: "aefx_name_bilateral_blur", keywords: "bilateral blur desfoque bilateral suavizar pele beauty preservar bordas")),
    ("aurea.blur.smart", FxEffectHuman(name: "aefx_name_smart_blur", keywords: "smart blur desfoque inteligente suavizar bordas cartoon")),
    ("aurea.blur.cross", FxEffectHuman(name: "aefx_name_cross_blur", keywords: "cross blur desfoque em cruz horizontal vertical estrela")),
    ("aurea.generate.circle", FxEffectHuman(name: "aefx_name_circle", keywords: "circle circulo anel aro forma disco gerar", principal: [0, 1, 2, 3, 7, 8, 9])),
    ("aurea.generate.ellipse", FxEffectHuman(name: "aefx_name_ellipse", keywords: "ellipse elipse anel oval aro brilho forma gerar")),
    ("aurea.generate.fractal", FxEffectHuman(name: "aefx_name_fractal", keywords: "fractal mandelbrot julia psicodelico gerar zoom infinito", principal: [0, 1, 2, 3, 4, 5, 8, 13])),
    ("aurea.generate.eyedropper_fill", FxEffectHuman(name: "aefx_name_eyedropper_fill", keywords: "eyedropper fill preencher conta gotas amostra cor media chapada")),
    ("aurea.transition.grid_wipe", FxEffectHuman(name: "aefx_name_grid_wipe", keywords: "grid wipe limpar em grade transicao ladrilhos quadrados portas")),
    ("aurea.transition.light_wipe", FxEffectHuman(name: "aefx_name_light_wipe", keywords: "light wipe limpar com luz transicao brilho clarao")),
    ("aurea.transition.line_sweep", FxEffectHuman(name: "aefx_name_line_sweep", keywords: "line sweep varredura em linhas transicao listras faixas escada")),
    ("aurea.generate.rain", FxEffectHuman(name: "aefx_name_rain", keywords: "rain chuva gotas tempestade clima gerar")),
    ("aurea.generate.snow", FxEffectHuman(name: "aefx_name_snow", keywords: "snow neve flocos inverno clima natal gerar")),
    ("aurea.ai.depth_matte", FxEffectHuman(name: "aefx_name_depth_matte", keywords: "depth matte fosco por profundidade ia ai recorte frente fundo distancia")),
    ("aurea.ai.fog_3d", FxEffectHuman(name: "aefx_name_fog_3d", keywords: "fog 3d neblina nevoa ia ai profundidade atmosfera bruma")),
    ("aurea.audio.bass_treble", FxEffectHuman(name: "aefx_name_bass_treble", keywords: "bass treble graves agudos equalizador eq tom audio som")),
    ("aurea.audio.reverb", FxEffectHuman(name: "aefx_name_reverb_legacy", keywords: "reverb antigo envio eco sala")),
    // Lote "AE 2026", segunda leva (AeEffects2026Extra.cpp). Mesmas fichas do Android.
    ("aurea.color.channel_combiner", FxEffectHuman(name: "aefx_name_channel_combiner", keywords: "channel combiner combinador de canais canal hls yuv luminosidade matiz trocar canais")),
    ("aurea.color.broadcast_colors", FxEffectHuman(name: "aefx_name_broadcast_colors", keywords: "broadcast colors cores de transmissao ntsc pal ire seguro tv legal")),
    ("aurea.color.video_limiter", FxEffectHuman(name: "aefx_name_video_limiter", keywords: "video limiter limitador de video luma croma legal broadcast faixa")),
    ("aurea.color.color_neutralizer", FxEffectHuman(name: "aefx_name_color_neutralizer", keywords: "color neutralizer neutralizador de cor dominante balanco de branco cast corrigir")),
    ("aurea.color.overbrights", FxEffectHuman(name: "aefx_name_overbrights", keywords: "overbrights excessos de brilho hdr estourado acima de 1 clipping")),
    ("aurea.stylize.threads", FxEffectHuman(name: "aefx_name_threads", keywords: "threads fios tecido trama costura pano tafeta")),
    ("aurea.distort.vr_rotate_sphere", FxEffectHuman(name: "aefx_name_vr_rotate_sphere", keywords: "vr rotate sphere girar esfera 360 equiretangular panoramica")),
    ("aurea.distort.vr_sphere_to_plane", FxEffectHuman(name: "aefx_name_vr_sphere_to_plane", keywords: "vr sphere to plane esfera para plano 360 reframe enquadrar")),
    ("aurea.distort.vr_plane_to_sphere", FxEffectHuman(name: "aefx_name_vr_plane_to_sphere", keywords: "vr plane to sphere plano para esfera 360 equiretangular")),
    ("aurea.distort.vr_converter", FxEffectHuman(name: "aefx_name_vr_converter", keywords: "vr converter conversor 360 cubo cubemap olho de peixe equiretangular")),
    ("aurea.color.compound_arithmetic", FxEffectHuman(name: "aefx_name_compound_arithmetic", keywords: "compound arithmetic aritmetica composta camadas somar subtrair multiplicar diferenca")),
    ("aurea.color.calculations", FxEffectHuman(name: "aefx_name_calculations", keywords: "calculations calculos canais mesclar camada cinza alfa")),
    ("aurea.stylize.glasses_3d", FxEffectHuman(name: "aefx_name_glasses_3d", keywords: "3d glasses oculos 3d anaglifo estereo vermelho azul")),
    ("aurea.transition.glass_wipe", FxEffectHuman(name: "aefx_name_glass_wipe", keywords: "glass wipe limpar com vidro transicao refracao gradiente")),
    ("aurea.transition.warpomatic", FxEffectHuman(name: "aefx_name_warpomatic", keywords: "warpomatic transicao deformar morph reator")),
    ("aurea.stylize.environment", FxEffectHuman(name: "aefx_name_environment", keywords: "environment ambiente reflexo espelho cromado mapa de ambiente")),
    ("aurea.audio.distortion", FxEffectHuman(name: "aefx_name_distortion", keywords: "distortion distorcao saturacao overdrive fuzz valvula bitcrusher audio som")),
    ("aurea.audio.gate", FxEffectHuman(name: "aefx_name_gate", keywords: "gate portao de ruido noise gate limiar silencio audio som")),
    ("aurea.distort.warp_transform_plane", FxEffectHuman(keywords: "transform transformar escala girar cisalhar perspectiva inclinar", principal: [4, 6, 5, 0, 3])),
    ("aurea.distort.warp_corner_pin", FxEffectHuman(keywords: "corner pin cantos prender tela outdoor perspectiva", principal: [0, 1, 2, 3])),
    ("aurea.distort.warp_polar_disk", FxEffectHuman(keywords: "polar disco circulo enrolar planeta coordenadas", principal: [5, 6, 0, 1])),
    ("aurea.distort.warp_vortex_twist", FxEffectHuman(keywords: "vortex vortice redemoinho torcer girar espiral", principal: [0, 5, 2, 3])),
    ("aurea.distort.warp_waves_sine", FxEffectHuman(keywords: "waves ondas ondular agua seno balançar", principal: [0, 1, 2, 5])),
    ("aurea.distort.warp_fisheye_lens", FxEffectHuman(keywords: "fisheye olho de peixe lente grande angular barril", principal: [0, 1, 2])),
    ("aurea.distort.warp_magnify_glass", FxEffectHuman(keywords: "magnify lupa aumentar lente vidro zoom", principal: [0, 3, 4, 5])),
    ("aurea.distort.warp_perspective_plane", FxEffectHuman(keywords: "perspective perspectiva chao plano infinito horizonte", principal: [0, 1, 3, 4])),
    ("aurea.distort.warp_repeat_average", FxEffectHuman(keywords: "repeat repetir copias eco zoom rastro", principal: [0, 2, 6, 3])),
    ("aurea.stylize.solarize_fold", FxEffectHuman(keywords: "solarize solarizar inverter tons psicodelico", principal: [0, 3, 1])),
    ("aurea.stylize.bleach_bypass_luma", FxEffectHuman(keywords: "bleach bypass filme contraste dessaturar cinema", principal: [0, 3, 4])),
    ("aurea.stylize.pseudo_color_hue", FxEffectHuman(keywords: "pseudo color pseudocor termico arco iris colorir", principal: [0, 1, 2])),
    ("aurea.stylize.vignette_ellipse", FxEffectHuman(keywords: "vignette vinheta bordas escurecer cinema foco", principal: [2, 6, 8, 9, 0])),
    ("aurea.stylize.mosaic_center", FxEffectHuman(keywords: "mosaic mosaico pixelar censura blocos pixel", principal: [0, 1, 4])),
    ("aurea.stylize.edge_detect_single", FxEffectHuman(keywords: "edge detect bordas contorno linhas desenho", principal: [1, 3, 0])),
    ("aurea.stylize.kaleido_polar_mirror", FxEffectHuman(keywords: "kaleido caleidoscopio espelho disco mandala", principal: [6, 1, 2])),
    ("aurea.transition.wipe_circle_shape", FxEffectHuman(keywords: "wipe circle cortina circulo iris transicao", principal: [0, 3, 4])),
    ("aurea.transition.wipe_rectangle_shape", FxEffectHuman(keywords: "wipe rectangle cortina retangulo caixa transicao", principal: [0, 3, 5])),
    ("aurea.transition.wipe_clock_hands", FxEffectHuman(keywords: "wipe clock cortina relogio radial ponteiro transicao", principal: [0, 3, 5])),
    ("aurea.transition.wipe_line_edge", FxEffectHuman(keywords: "wipe line cortina linha reta lateral transicao", principal: [0, 3, 4])),
    ("aurea.transition.wipe_wedge_point", FxEffectHuman(keywords: "wipe wedge cortina cunha seta ponta transicao", principal: [0, 3, 6])),
    ("aurea.transition.wipe_double_wedge", FxEffectHuman(keywords: "wipe double wedge cortina cunha dupla transicao", principal: [0, 3, 6])),
    ("aurea.transition.wipe_four_wedges", FxEffectHuman(keywords: "wipe four wedges cortina quatro cunhas x transicao", principal: [0, 3, 6])),
    ("aurea.transition.wipe_star_points", FxEffectHuman(keywords: "wipe star cortina estrela pontas transicao", principal: [0, 3, 5])),
    ("aurea.transition.wipe_checker_grid", FxEffectHuman(keywords: "wipe checker cortina xadrez quadrados grade transicao", principal: [0, 3, 6])),
    ("aurea.transition.wipe_stripes_band", FxEffectHuman(keywords: "wipe stripes cortina listras faixas persiana transicao", principal: [0, 3, 5])),
    ("aurea.transition.wipe_dots_grid", FxEffectHuman(keywords: "wipe dots cortina pontos bolinhas grade transicao", principal: [0, 3, 6])),
    ("aurea.transition.wipe_rings_band", FxEffectHuman(keywords: "wipe rings cortina aneis circulos alvo transicao", principal: [0, 3, 4])),
    ("aurea.transition.wipe_tiles_grid", FxEffectHuman(keywords: "wipe tiles cortina ladrilhos hexagonos triangulos losangos transicao", principal: [0, 3, 7])),
    ("aurea.transition.wipe_pixelate_blocks", FxEffectHuman(keywords: "wipe pixelate cortina pixel blocos aleatorio transicao", principal: [0, 3, 5])),
    ("aurea.transition.wipe_diffuse_grain", FxEffectHuman(keywords: "wipe diffuse cortina difusa graos pontos aleatorio transicao", principal: [0, 3, 5])),
    ("aurea.transition.dissolve_ease", FxEffectHuman(keywords: "dissolve dissolver fade cruzado mistura transicao", principal: [0, 3, 4])),
    ("aurea.transition.dissolve_luma_pattern", FxEffectHuman(keywords: "dissolve luma brilho padrao surgir transicao", principal: [0, 3, 4])),
    ("aurea.transition.dissolve_film_gamma", FxEffectHuman(keywords: "dissolve film filme gama luzes transicao", principal: [0, 3])),
    ("aurea.transition.dissolve_static_pixels", FxEffectHuman(keywords: "dissolve static estatica chuvisco tv pixels transicao", principal: [0])),
    ("aurea.transition.dissolve_speckle_noise", FxEffectHuman(keywords: "dissolve speckle salpicos ruido manchas transicao", principal: [0, 3, 8])),
    ("aurea.transition.dissolve_diffuse_scatter", FxEffectHuman(keywords: "dissolve diffuse difusa espalhar pixels transicao", principal: [0, 3])),
    ("aurea.transition.dissolve_blur_cross", FxEffectHuman(keywords: "dissolve blur desfoque foco transicao", principal: [0, 3, 5])),
    ("aurea.transition.dissolve_waves_warp", FxEffectHuman(keywords: "dissolve waves ondas deformar transicao", principal: [0, 3, 4])),
    ("aurea.transition.dissolve_vortex_warp", FxEffectHuman(keywords: "dissolve vortex vortice redemoinho giro transicao", principal: [0, 3, 4])),
    ("aurea.transition.dissolve_bubble_warp", FxEffectHuman(keywords: "dissolve bubble bolhas deformar transicao", principal: [0, 3, 7])),
    ("aurea.transition.dissolve_distort_gradient", FxEffectHuman(keywords: "dissolve distort distorcer relevo transicao", principal: [0, 3, 6])),
    ("aurea.transition.dissolve_puddle_rings", FxEffectHuman(keywords: "dissolve puddle poca agua ondas circulares transicao", principal: [0, 3, 4])),
    ("aurea.generate.gradient_linear_two", FxEffectHuman(keywords: "gradient gradiente degrade linear cores fundo", principal: [0, 1, 2, 3])),
    ("aurea.generate.gradient_radial_ellipse", FxEffectHuman(keywords: "gradient radial gradiente circular elipse vinheta", principal: [0, 1, 2, 6])),
    ("aurea.generate.gradient_multi_point", FxEffectHuman(keywords: "gradient multi gradiente pontos cores mesh", principal: [0, 3, 8])),
    ("aurea.generate.grid_lines_plane", FxEffectHuman(keywords: "grid grade linhas quadriculado perspectiva", principal: [0, 1, 2, 6])),
    ("aurea.generate.shape_star_polygon", FxEffectHuman(keywords: "shape forma estrela poligono circulo flor", principal: [0, 1, 4, 5, 6])),
    ("aurea.transition.swish_pan_slide", FxEffectHuman(keywords: "swish pan deslizar empurrar slide transicao", principal: [2, 3])),
    ("aurea.transition.card_flip_spin", FxEffectHuman(keywords: "card flip carta virar girar transicao", principal: [2, 5, 6])),
    ("aurea.transition.swish_3d_move", FxEffectHuman(keywords: "swish 3d zoom movimento aproximar transicao", principal: [3, 6, 7])),
    ("aurea.stylize.emboss_relief_light", FxEffectHuman(keywords: "emboss relevo luz alto relevo bump", principal: [1, 2, 4, 6])),
    ("aurea.stylize.emboss_shiny_relief", FxEffectHuman(keywords: "emboss shiny relevo brilhante reflexo metal", principal: [1, 4, 6, 8])),
    ("aurea.stylize.emboss_distort_relief", FxEffectHuman(keywords: "emboss distort relevo lente deformar", principal: [1, 6, 10])),
    ("aurea.stylize.emboss_glass_relief", FxEffectHuman(keywords: "emboss glass relevo vidro cristal arco iris", principal: [1, 6, 10, 14])),
    ("aurea.stylize.posterize_levels", FxEffectHuman(keywords: "posterize posterizar degraus cores cartaz", principal: [0, 1, 3])),
    ("aurea.stylize.diffuse_scatter", FxEffectHuman(keywords: "diffuse difusao espalhar vidro fosco granulado", principal: [0, 1, 2])),
    ("aurea.stylize.zfog_linear_depth", FxEffectHuman(keywords: "fog neblina profundidade z depth nevoa", principal: [0, 1, 2, 3])),
    ("aurea.stylize.zfog_exponential_depth", FxEffectHuman(keywords: "fog neblina exponencial profundidade z depth", principal: [0, 1, 2])),
    ("aurea.stylize.halftone_dots_mono", FxEffectHuman(keywords: "halftone meio tom pontos retícula quadrinho impressão", principal: [1, 2, 4])),
    ("aurea.stylize.halftone_dots_color", FxEffectHuman(keywords: "halftone color meio tom colorido cmy pontos pop art", principal: [0, 1, 2, 4])),
    ("aurea.stylize.halftone_rings", FxEffectHuman(keywords: "halftone rings meio tom aneis circulos", principal: [1, 4, 6])),
    ("aurea.stylize.scan_lines_color", FxEffectHuman(keywords: "scan lines linhas tv antiga crt varredura", principal: [0, 1, 4, 12])),
    ("aurea.stylize.scan_lines_mono", FxEffectHuman(keywords: "scan lines mono linhas tv antiga monitor", principal: [0, 1, 7, 10])),
    ("aurea.stylize.grain_film_noise", FxEffectHuman(keywords: "grain grao filme ruido pelicula", principal: [1, 2, 7])),
    ("aurea.stylize.grain_static_noise", FxEffectHuman(keywords: "grain static grao estatico ruido chuvisco", principal: [1, 2])),
    ("aurea.composite.layer_blend_modes", FxEffectHuman(keywords: "layer blend mesclar modo camada multiplicar tela sobrepor", principal: [0, 1, 3])),
    ("aurea.composite.math_ops_layers", FxEffectHuman(keywords: "math ops matematica somar subtrair camadas", principal: [0, 1])),
    ("aurea.composite.matte_ops_edges", FxEffectHuman(keywords: "matte ops fosco alfa borda crescer encolher chroma", principal: [0, 1, 7])),
    ("aurea.composite.matte_ops_comp", FxEffectHuman(keywords: "matte ops comp fosco compor fundo chroma", principal: [0, 1, 2])),
    ("aurea.composite.z_comp_depth", FxEffectHuman(keywords: "z comp profundidade compor depth 3d", principal: [0, 1, 2, 3])),
    ("aurea.composite.edge_flash_light", FxEffectHuman(keywords: "edge flash luz borda vazamento compor", principal: [0, 1, 2, 3])),
    ("aurea.time.freeze_frames", FxEffectHuman(keywords: "freeze frame congelar quadro segurar stop motion", principal: [0, 1])),
    ("aurea.time.get_frame", FxEffectHuman(keywords: "get frame pegar quadro velocidade remapear", principal: [0, 1])),
    ("aurea.time.jitter_frames", FxEffectHuman(keywords: "jitter frames tremor quadros aleatorio glitch", principal: [0, 1, 2])),
    ("aurea.time.reverse_edits", FxEffectHuman(keywords: "reverse edits inverter trechos reverso", principal: [0, 1, 2])),
    ("aurea.time.reverse_clip", FxEffectHuman(keywords: "reverse clip inverter clipe reverso de tras para frente", principal: [0])),
    ("aurea.time.repair_frames", FxEffectHuman(keywords: "repair frames reparar quadros ruins consertar", principal: [0, 1])),
    ("aurea.time.cut_to_dissolve", FxEffectHuman(keywords: "cut to dissolve corte dissolucao transicao", principal: [0, 1, 2])),
    ("aurea.time.time_average", FxEffectHuman(keywords: "time average media tempo borrao rastro", principal: [0, 1])),
    ("aurea.time.time_warp_channels", FxEffectHuman(keywords: "time warp rgb canais tempo atraso cromatico", principal: [0, 1, 2])),
    ("aurea.time.trails_feedback", FxEffectHuman(keywords: "trails rastro eco quadros anteriores", principal: [0, 1, 3])),
    ("aurea.time.flicker_light", FxEffectHuman(keywords: "flicker cintilar piscar brilho luz", principal: [0, 1, 4])),
    ("aurea.time.flicker_remove_level", FxEffectHuman(keywords: "flicker remove deflicker tirar cintilacao piscar brilho estabilizar timelapse", principal: [0, 1, 2])),
    ("aurea.time.flicker_remove_color", FxEffectHuman(keywords: "flicker remove color deflicker cor cintilacao estabilizar", principal: [0, 1, 2])),
    ("aurea.time.flicker_remove_matte", FxEffectHuman(keywords: "flicker remove matte deflicker fosco cintilacao", principal: [0, 1])),
    ("aurea.time.flicker_remove_matte_color", FxEffectHuman(keywords: "flicker remove matte color deflicker fosco cor", principal: [0, 1])),
    ("aurea.time.flicker_match_level", FxEffectHuman(keywords: "flicker match casar piscar luz sincronizar", principal: [0, 1, 3])),
    ("aurea.time.flicker_match_color", FxEffectHuman(keywords: "flicker match color casar piscar cor", principal: [0, 1, 3])),
    ("aurea.time.flicker_match_matte", FxEffectHuman(keywords: "flicker match matte casar piscar fosco", principal: [0, 1, 2])),
    ("aurea.time.flicker_match_matte_color", FxEffectHuman(keywords: "flicker match matte color casar piscar fosco cor", principal: [0, 1, 2])),
    ("aurea.time.motion_detect_frames", FxEffectHuman(keywords: "motion detect detectar movimento diferenca quadros", principal: [0, 1, 5])),
    ("aurea.light.glow_threshold", FxEffectHuman(keywords: "glow brilho luz halo limiar neon", principal: [1, 3, 5])),
    ("aurea.light.glow_noise_spread", FxEffectHuman(keywords: "glow noise brilho ruido fumaca neon atmosfera", principal: [1, 3, 21])),
    ("aurea.light.glow_darks_spread", FxEffectHuman(keywords: "glow darks brilho escuro sombra escurecer", principal: [1, 2, 4])),
    ("aurea.light.glow_rings_color", FxEffectHuman(keywords: "glow rings aneis brilho halo arco cor", principal: [1, 5, 12])),
    ("aurea.transition.dissolve_glow_flash", FxEffectHuman(keywords: "dissolve glow dissolver brilho flash clarao transicao", principal: [0, 3, 4])),
    ("aurea.stylize.strip_slide_off", FxEffectHuman(keywords: "strip slide faixas deslizar listras fatias", principal: [1, 3, 7])),
    ("aurea.transition.strip_slide_reveal", FxEffectHuman(keywords: "strip slide transition faixas deslizar transicao listras", principal: [0, 3, 5])),
    ("aurea.transition.flutter_cut_frames", FxEffectHuman(keywords: "flutter cut cortes rapidos piscar flash estrobo transicao", principal: [0, 3, 12])),
    ("aurea.transition.wipe_blobs_noise", FxEffectHuman(keywords: "wipe blobs cortina manchas ruido transicao", principal: [0, 4])),
    ("aurea.transition.wipe_clouds_noise", FxEffectHuman(keywords: "wipe clouds cortina nuvens fumaca transicao", principal: [0, 4])),
    ("aurea.transition.wipe_cells_grow", FxEffectHuman(keywords: "wipe cells cortina celulas bolinhas discos transicao", principal: [0, 5])),
    ("aurea.transition.wipe_weave_strands", FxEffectHuman(keywords: "wipe weave cortina tramas tecido transicao", principal: [0, 5])),
    ("aurea.transition.wipe_pointalize_cells", FxEffectHuman(keywords: "wipe pointalize cortina pontilhar celulas mosaico transicao", principal: [0, 3, 5])),
    ("aurea.transition.wipe_bubble_front", FxEffectHuman(keywords: "wipe bubble cortina bolhas ondulada transicao", principal: [0, 3, 5])),
    ("aurea.generate.clouds_noise", FxEffectHuman(keywords: "clouds nuvens fumaca ruido textura ceu", principal: [0, 2])),
    ("aurea.generate.clouds_color_smooth", FxEffectHuman(keywords: "clouds color nuvens coloridas ruido arco iris", principal: [0, 1])),
    ("aurea.generate.clouds_mult_color", FxEffectHuman(keywords: "clouds mult color nuvens tingidas cor", principal: [0, 4])),
    ("aurea.generate.clouds_psyko", FxEffectHuman(keywords: "clouds psyko nuvens psicodelico bandas cores", principal: [0, 4])),
    ("aurea.generate.clouds_vortex", FxEffectHuman(keywords: "clouds vortex nuvens redemoinho espiral", principal: [0, 7])),
    ("aurea.generate.clouds_perspective", FxEffectHuman(keywords: "clouds perspective nuvens perspectiva ceu chao", principal: [0, 5])),
    ("aurea.generate.texture_cells", FxEffectHuman(keywords: "texture cells celulas voronoi favo textura", principal: [0, 4])),
    ("aurea.generate.texture_spots", FxEffectHuman(keywords: "texture spots manchas pontos bolinhas textura", principal: [0, 1])),
    ("aurea.generate.texture_ridges", FxEffectHuman(keywords: "texture ridges cristas pedra rocha fractal", principal: [0, 15])),
    ("aurea.generate.texture_folded", FxEffectHuman(keywords: "texture folded dobras tecido metal liquido", principal: [0, 4])),
    ("aurea.generate.texture_flux", FxEffectHuman(keywords: "texture flux fluxo fios agua torcido", principal: [0, 5])),
    ("aurea.generate.texture_loops", FxEffectHuman(keywords: "texture loops lacos linhas curvas nivel", principal: [0, 2])),
    ("aurea.generate.texture_plasma", FxEffectHuman(keywords: "texture plasma linhas brilho energia", principal: [0, 6])),
    ("aurea.generate.texture_micro", FxEffectHuman(keywords: "texture micro filamentos fumaca fina", principal: [0, 10])),
    ("aurea.generate.texture_noise_emboss", FxEffectHuman(keywords: "texture noise emboss relevo rocha superficie", principal: [0, 4])),
    ("aurea.generate.texture_weave", FxEffectHuman(keywords: "texture weave trama tecido fios", principal: [0, 12])),
    ("aurea.generate.texture_tiles", FxEffectHuman(keywords: "texture tiles ladrilhos azulejo estrelas hexagono padrao", principal: [0, 1])),
    ("aurea.generate.texture_chroma_spiral", FxEffectHuman(keywords: "texture chroma spiral espiral arco iris raios", principal: [0, 8])),
    ("aurea.generate.texture_noise_paint", FxEffectHuman(keywords: "texture noise paint pintura pinceladas tinta", principal: [0, 6])),
    ("aurea.generate.texture_neurons", FxEffectHuman(keywords: "texture neurons neuronios rede fios brilho", principal: [0, 2])),
    ("aurea.generate.caustics", FxEffectHuman(keywords: "caustics causticas agua piscina luz rede", principal: [3, 0])),
    ("aurea.generate.laser_beam", FxEffectHuman(keywords: "laser beam raio feixe luz sabre", principal: [0, 1])),
    ("aurea.stylize.tile_scramble", FxEffectHuman(keywords: "tile scramble embaralhar ladrilhos blocos glitch mosaico", principal: [3, 0])),
    ("aurea.stylize.ultra_grain", FxEffectHuman(keywords: "ultra grain grao filme ruido pelicula", principal: [0, 1])),
    ("aurea.stylize.etching", FxEffectHuman(keywords: "etching gravura linhas hachura nota dinheiro", principal: [0, 7])),
    ("aurea.stylize.sketch", FxEffectHuman(keywords: "sketch esboco desenho lapis contorno", principal: [1, 9])),
    ("aurea.distort.distort_lens", FxEffectHuman(keywords: "distort distorcer lente refracao vidro deformar", principal: [0, 2])),
    ("aurea.distort.distort_chroma", FxEffectHuman(keywords: "distort chroma distorcer cromatico arco iris lente", principal: [0, 1])),
    ("aurea.distort.distort_rgb", FxEffectHuman(keywords: "distort rgb distorcer canais separar cores lente", principal: [0, 1])),
    ("aurea.distort.warp_bubble", FxEffectHuman(keywords: "warp bubble bolhas ondular deformar agua", principal: [0, 1])),
    ("aurea.distort.warp_bubble2", FxEffectHuman(keywords: "warp bubble 2 bolhas duplas ondular deformar", principal: [0, 8])),
    ("aurea.light.spot_light", FxEffectHuman(keywords: "spot light refletor holofote luz cone palco", principal: [2, 8])),
    ("aurea.light.drop_shadow", FxEffectHuman(keywords: "drop shadow sombra projetada texto", principal: [2, 3])),
    ("aurea.transition.wipe_flux_noise", FxEffectHuman(keywords: "wipe flux cortina fluxo bolhas ruido transicao", principal: [0, 4])),
    ("aurea.transition.wipe_plasma_noise", FxEffectHuman(keywords: "wipe plasma cortina camadas ruido transicao", principal: [0, 10])),
    ("aurea.stylize.cartoon", FxEffectHuman(keywords: "cartoon desenho animado contorno quadrinhos", principal: [0, 6])),
    ("aurea.stylize.roman_tile", FxEffectHuman(keywords: "roman tile mosaico romano azulejo pastilha", principal: [0, 12])),
    ("aurea.stylize.crosshatch", FxEffectHuman(keywords: "crosshatch hachura caneta desenho rabisco", principal: [0, 2])),
    ("aurea.stylize.auto_paint", FxEffectHuman(keywords: "auto paint pintura pincel oleo van gogh quadro", principal: [0, 1])),
    ("aurea.stylize.cartoon_paint", FxEffectHuman(keywords: "cartoon paint desenho pintado contorno pincel", principal: [0, 6])),
    ("aurea.light.flashbulbs", FxEffectHuman(keywords: "flashbulbs flash camera paparazzi estadio", principal: [0, 2])),
    ("aurea.distort.parallax_strips", FxEffectHuman(keywords: "parallax strips faixas vidro glitch deslocar", principal: [2, 11])),
    ("aurea.light.edge_rays", FxEffectHuman(keywords: "edge rays raios bordas luz feixe god rays", principal: [2, 7])),
    ("aurea.light.streaks", FxEffectHuman(keywords: "streaks rastros luz zoom exposicao longa", principal: [10, 5])),
    ("aurea.transition.dissolve_edge_rays", FxEffectHuman(keywords: "dissolve edge rays dissolver raios luz transicao", principal: [40, 7])),
    ("aurea.transition.dissolve_flashbulbs", FxEffectHuman(keywords: "dissolve flashbulbs dissolver flash camera transicao", principal: [16, 0])),
    ("aurea.transition.dissolve_auto_paint", FxEffectHuman(keywords: "dissolve auto paint dissolver pintura pincel transicao", principal: [14, 0])),
    ("aurea.transition.dissolve_tiles", FxEffectHuman(keywords: "dissolve tiles dissolver ladrilhos blocos embaralhar transicao", principal: [18, 3])),
    ("aurea.transition.dissolve_shake", FxEffectHuman(keywords: "dissolve shake dissolver tremer camera transicao", principal: [36, 0])),
    ("aurea.transition.dissolve_defocus", FxEffectHuman(keywords: "dissolve defocus dissolver desfocar lente transicao", principal: [18, 0])),
    ("aurea.color.ocio_transform", FxEffectHuman(keywords: "ocio color space espaco de cor aces rec709 rec2020 linear log cineon conversao", principal: [0, 1])),
    ("aurea.generate.night_sky", FxEffectHuman(keywords: "night sky ceu noturno estrelas noite constelacao", principal: [5, 14])),
    ("aurea.generate.dust_particles", FxEffectHuman(keywords: "dust poeira particulas flutuando ar", principal: [0, 1])),
    ("aurea.light.light_leak_elements", FxEffectHuman(keywords: "light leak vazamento luz filme analogico vintage", principal: [23, 9])),
    ("aurea.generate.aurora_curtain", FxEffectHuman(keywords: "aurora boreal luz norte ceu noturno faixa", principal: [21, 25])),
    ("aurea.generate.zap_bolts", FxEffectHuman(keywords: "raio eletrico relampago trovao energia zap", principal: [12, 19])),
    ("aurea.transition.dissolve_zap", FxEffectHuman(keywords: "dissolve zap dissolver raio eletrico relampago transicao", principal: [18, 0])),
    ("aurea.generate.bokeh_lights", FxEffectHuman(keywords: "bokeh luzes desfocadas lente bolhas de luz brilho", principal: [0, 5])),
    ("aurea.generate.sparkles", FxEffectHuman(keywords: "faiscas brilho estrelas cintilar glitter raios sparkles", principal: [1, 3])),
    ("aurea.generate.sparkles_color", FxEffectHuman(keywords: "faiscas coloridas brilho estrelas cintilar glitter raios cores sparkles color", principal: [1, 3])),
    ("aurea.color.auto_levels", FxEffectHuman(name: "fx_name_tp_auto_levels", keywords: "auto levels niveis automaticos correcao rapida contraste", principal: [2, 0, 1])),
    ("aurea.color.auto_contrast", FxEffectHuman(name: "fx_name_tp_auto_contrast", keywords: "auto contrast contraste automatico correcao", principal: [2, 0, 1])),
    ("aurea.color.auto_color", FxEffectHuman(name: "fx_name_tp_auto_color", keywords: "auto color cor automatica balanco branco neutro correcao", principal: [3, 2, 0, 1])),
    ("aurea.color.equalize", FxEffectHuman(name: "fx_name_tp_equalize", keywords: "equalize equalizar histograma tons contraste", principal: [0, 1])),
    ("aurea.color.shadow_highlight", FxEffectHuman(name: "fx_name_tp_shadow_highlight", keywords: "shadow highlight sombras realces recuperar contraluz escuro claro hdr", principal: [0, 1, 2, 7])),
    ("aurea.color.tone_balance", FxEffectHuman(name: "fx_name_tp_tone_balance", keywords: "color balance equilibrio de cor sombras meios tons realces teal orange", principal: [0, 1, 2, 3, 4, 5, 6, 7, 8])),
    ("aurea.key.spill_advanced", FxEffectHuman(name: "fx_name_tp_spill_advanced", keywords: "spill suppressor vazamento verde azul chroma key tela verde fundo", principal: [0, 1, 2])),
    ("aurea.blur.compound", FxEffectHuman(name: "fx_name_tp_compound_blur", keywords: "compound blur desfoque composto mapa profundidade foco camada", principal: [0, 1, 3])),
    ("aurea.restore.dust_scratches", FxEffectHuman(name: "fx_name_tp_dust_scratches", keywords: "dust scratches poeira riscos ruido limpar restaurar filme", principal: [0, 1])),
    ("aurea.generate.radio_waves", FxEffectHuman(name: "fx_name_tp_radio_waves", keywords: "radio waves ondas circulos pulso sonar sinal estrela explosao", principal: [0, 6, 7, 12, 14, 18, 19, 2])),
    ("aurea.light.contour_lights", FxEffectHuman(name: "fx_name_tp_contour_lights", keywords: "vegas contorno luz correndo neon letreiro luminoso borda animada", principal: [7, 8, 12, 11, 16, 17])),
    ("aurea.generate.scribble", FxEffectHuman(name: "fx_name_tp_scribble", keywords: "scribble rabisco desenho mao lapis giz preencher tremido", principal: [0, 2, 3, 6, 10, 11, 13])),
    ("aurea.generate.write_on", FxEffectHuman(name: "fx_name_tp_write_on", keywords: "write on escrever pincel assinatura caligrafia revelar traco", principal: [0, 1, 2, 3, 5, 9])),
    ("aurea.generate.path_stroke", FxEffectHuman(name: "fx_name_tp_path_stroke", keywords: "stroke traco caminho mascara linha desenhar revelar", principal: [0, 1, 3, 4, 7, 8, 10], params: [1: FxParamHuman(label: "sh_dock_mask")])),
    ("aurea.distort.curl_flow", FxEffectHuman(name: "fx_name_tp_curl_flow", keywords: "curl noise fluxo redemoinho fumaca tinta liquido derreter turbulencia", principal: [0, 1, 2, 3, 8, 9])),
    ("aurea.audio.voice_changer", FxEffectHuman(name: "fx_name_tp_voice_changer", keywords: "voz voice changer pitch tom grossa fina robo monstro esquilo radio", principal: [0, 1, 2, 4, 5])),
    ("aurea.audio.leveler", FxEffectHuman(name: "fx_name_tp_leveler", keywords: "nivelar volume compressor compressao dialogo fala voz loudness", principal: [0, 1, 5, 6])),
]

/// A tabela indexada pelo `typeId`, e a posição declarada (para ordenar sem
/// depender do idioma).
/// O efeito será pago numa versão futura (hoje grátis)? Um lugar só: `FxEffectHuman.futurePaid`.
func fxEffectFuturePaid(_ typeId: UInt32) -> Bool { FxTableById[typeId]?.futurePaid == true }

private let FxTableById: [UInt32: FxEffectHuman] = {
    var out: [UInt32: FxEffectHuman] = [:]
    for entry in FxTable { out[fxEffectTypeId(entry.key)] = entry.effect }
    return out
}()

private let FxTableOrder: [UInt32: Int] = {
    var out: [UInt32: Int] = [:]
    for (index, entry) in FxTable.enumerated() { out[fxEffectTypeId(entry.key)] = index }
    return out
}()

/// Quantos efeitos a tabela cobre (o relatório da sessão usa este número).
var fxEffectTableCount: Int { FxTable.count }

/// Stable English names; localized names remain searchable aliases.
func fxEffectDisplayName(_ typeId: UInt32, _ engineName: String) -> String {
    guard let key = FxTableById[typeId]?.name else { return FxEnglishEffectNames[typeId] ?? FxPluginTexts.name(typeId, "en") ?? engineName }
    return AureaText.english(key)
}

private let FxEnglishEffectNames: [UInt32: String] = Dictionary(uniqueKeysWithValues: [
    "aurea.light.scene_flare": "3D Flare", "aurea.color.cube_lut": "LUT (.cube)",
    "aurea.light.halation": "Halation", "aurea.light.lens_flare": "Lens Flare",
    "aurea.distort.ripple": "Ripple", "aurea.distort.optics_compensation": "Optics Compensation",
    "aurea.blur.box": "Box Blur", "aurea.blur.directional": "Directional Blur",
    "aurea.transition.linear_wipe": "Linear Wipe", "aurea.transition.radial_wipe": "Radial Wipe",
    "aurea.transition.block_dissolve": "Block Dissolve",
].map { (fxEffectTypeId($0.key), $0.value) })

/// A ordem declarada do efeito; fora da tabela vai para o fim.
func fxEffectNameRank(_ typeId: UInt32) -> Int { FxTableOrder[typeId] ?? Int.max }

/// O Motion Tile e os efeitos com opção de LADRILHO / repetição de borda:
/// buscar "motion tile", "mosaico", "tile", "ladrilho"... acha todos, nos 7
/// idiomas ("fx_search_tile"). Mesma lista no Android (TileSearchEffects).
let FxTileSearchEffects: Set<UInt32> = Set([
    "aurea.stylize.motion_tile",
    "aurea.distort.shake",
    "aurea.distort.turbulence",
    "aurea.distort.wave_warp",
    "aurea.distort.warp",
    "aurea.distort.flow_pinch",
    "aurea.stylize.repeat_tile",
    "aurea.stylize.tiler",
    "aurea.stylize.hex_tile",
    "aurea.distort.displace_transform",
    "aurea.glitch.video_glitch",
    "aurea.distort.lens_gradient",
    "aurea.distort.displacement_map",
    "aurea.transform.offset",
    "aurea.repeat.grid",
    "aurea.distort.tile_shift",
    "aurea.distort.hex_tile_rotate",
    "aurea.distort.hex_tile_shift",
].map { fxEffectTypeId($0) })

/// Os termos de ladrilho do efeito no idioma atual (vazio = não ladrilha).
func fxTileSearchTerms(_ typeId: UInt32) -> String {
    FxTileSearchEffects.contains(typeId) ? AureaText.t("fx_search_tile") : ""
}

/// O texto onde a busca procura: nome humano, nome do motor, categoria e os
/// sinônimos da tabela.
func fxEffectSearchText(_ typeId: UInt32, _ engineName: String, _ category: String) -> String {
    fxNormalizeSearch([
        fxEffectDisplayName(typeId, engineName), engineName, category,
        (FxTableById[typeId]?.name).map { AureaText.t($0) } ?? "",
        FxTableById[typeId]?.keywords ?? "",
        fxTileSearchTerms(typeId),
    ].joined(separator: " "))
}

// =============================================================================
// Unidade humana de UM parâmetro
// =============================================================================

/// A exibição resolvida de um parâmetro. O motor guarda na unidade dele; a
/// linha mostra `motor × scale` com o sufixo e as casas FIXAS (a caixa não
/// "dança" de largura durante o arrasto).
struct FxParamDisplay {
    /// Rótulo da tabela humana, quando existe (o do motor é a reserva).
    var labelKey: String?
    /// Rótulo que o MOTOR publica — nome técnico, não traduzido.
    var engineLabel: String
    var scale: Float
    var suffix: String
    var decimals: Int

    func toDisplay(_ engine: Float) -> Float { engine * scale }
    func toEngine(_ display: Float) -> Float { scale != 0 ? display / scale : display }
    /// O rótulo da linha, no idioma do app.
    var label: String { labelKey.map { AureaText.t($0) } ?? engineLabel }
}

/// A FORMA de um parâmetro (sem o valor): o que o cartão precisa para montar as
/// linhas. Muda só quando o efeito muda.
struct FxParamSlot: Equatable {
    var index: Int
    var type: Int
    var min: Float
    var max: Float
    var label: String
    var unit: String
    var enumLabels: [String]

    var components: Int { fxComponentCount(type) }
    var animatable: Bool { fxComponentCount(type) > 0 }

    /// Sensibilidade, na unidade do MOTOR: `(max − min) / 500` por ponto
    /// (atravessar a régua ≈ a faixa inteira em poucos arrastos). Ângulo =
    /// 0,5 °/ponto; faixas enormes presas em 2 unidades/ponto; sem faixa, 0,5.
    var unitsPerDp: Float {
        if type == fxParamAngle { return 0.5 }
        let range = max - min
        return (range.isFinite && range > 0) ? Swift.min(range / 500, 2) : 0.5
    }
}

// `aurea::ParamType` (Parameter.hpp).
let fxParamFloat = 0
let fxParamInt = 1
let fxParamBool = 2
let fxParamColor = 3
let fxParamPoint2D = 4
let fxParamPoint3D = 5
let fxParamAngle = 6
let fxParamEnum = 7
let fxParamCurve = 8
let fxParamGradient = 9
/// Outra camada da composição ("Camada de áudio"). O valor é o ÍNDICE da
/// camada (parte baixa do id); −1 = nenhuma.
let fxParamLayerRef = 10
let fxParamTextureRef = 11

// -----------------------------------------------------------------------------
// EQ paramétrico: a resposta do gráfico, com a MESMA conta do filtro que toca
// (`audio::eq_band` no motor: pico/vale RBJ, Q = 100 / largura %).
// -----------------------------------------------------------------------------
private func fxEqBand(_ hz: Double, _ widthPercent: Double, _ gainDb: Double) -> [Double] {
    let rate = 48000.0
    let f = min(max(hz, 10.0), rate * 0.49)
    let q = 100.0 / min(max(widthPercent, 0.5), 1000.0)
    let a = pow(10.0, min(max(gainDb, -60.0), 60.0) / 40.0)
    let w0 = 2.0 * Double.pi * f / rate
    let alpha = sin(w0) / (2.0 * q)
    let c = cos(w0)
    let a0 = 1.0 + alpha / a
    return [(1.0 + alpha * a) / a0, -2.0 * c / a0, (1.0 - alpha * a) / a0, -2.0 * c / a0, (1.0 - alpha / a) / a0]
}

private func fxBiquadDb(_ b: [Double], _ hz: Double) -> Double {
    let w = 2.0 * Double.pi * min(max(hz, 0.0), 24000.0) / 48000.0
    let c1 = cos(w), s1 = -sin(w), c2 = cos(2 * w), s2 = -sin(2 * w)
    let nr = b[0] + b[1] * c1 + b[2] * c2
    let ni = b[1] * s1 + b[2] * s2
    let dr = 1.0 + b[3] * c1 + b[4] * c2
    let di = b[3] * s1 + b[4] * s2
    let mag = (nr * nr + ni * ni).squareRoot() / max((dr * dr + di * di).squareRoot(), 1e-30)
    return 20.0 * log10(max(mag, 1e-12))
}

/// Resposta somada das bandas ligadas (12 valores: ativar, Hz, largura %, dB × 3).
func fxEqResponseDb(_ values: [Float], _ hz: Double) -> Double {
    var db = 0.0
    for band in 0..<3 {
        let o = band * 4
        guard values.count > o + 3, values[o] >= 0.5 else { continue }
        db += fxBiquadDb(fxEqBand(Double(values[o + 1]), Double(values[o + 2]), Double(values[o + 3])), hz)
    }
    return db
}

/// Espelho de `aurea::component_count`.
func fxComponentCount(_ type: Int) -> Int {
    switch type {
    case fxParamFloat, fxParamInt, fxParamBool, fxParamAngle, fxParamEnum: return 1
    case fxParamPoint2D: return 2
    case fxParamPoint3D: return 3
    case fxParamColor: return 4
    default: return 0
    }
}

/// Regra padrão das unidades humanas (o que a tabela não declarar):
/// - ângulo → "°", 0 casas; inteiro → 0 casas;
/// - `%` do motor → "%"; `px` → "px" (0 casas acima de 20 de faixa, senão 1);
/// - faixa 0..1 sem unidade → ×100 "%" (nunca "0,600");
/// - senão casas pela faixa: > 20 → 0, > 2 → 1, senão 2 (nunca 6 casas).
func fxParamDisplay(_ typeId: UInt32, _ s: FxParamSlot) -> FxParamDisplay {
    let h = FxTableById[typeId]?.params[s.index]
    let range = abs(s.max - s.min)
    let finite = range.isFinite
    let unit = s.unit
    var scale: Float = 1
    var suffix = unit
    var decimals: Int
    if s.type == fxParamAngle {
        suffix = "°"; decimals = 0
    } else if s.type == fxParamInt {
        decimals = 0
    } else if unit == "%" {
        suffix = "%"; decimals = (!finite || range > 20) ? 0 : 1
    } else if unit == "px" {
        suffix = "px"; decimals = (!finite || range > 20) ? 0 : 1
    } else if unit.isEmpty && finite && s.min >= 0 && s.max <= 1 {
        scale = 100; suffix = "%"; decimals = 0
    } else {
        decimals = (!finite || range > 20) ? 0 : (range > 2 ? 1 : 2)
    }
    return FxParamDisplay(labelKey: h?.label,
                          engineLabel: s.label,
                          scale: h?.scale ?? scale,
                          suffix: h?.suffix ?? suffix,
                          decimals: h?.decimals ?? decimals)
}

/// Os parâmetros visíveis de um efeito em PRINCIPAIS (na ordem da tabela) e
/// AVANÇADOS (na ordem do motor).
func fxSplitPrincipal(_ typeId: UInt32, _ visible: [FxParamSlot]) -> (main: [FxParamSlot], rest: [FxParamSlot]) {
    let referenceGlow = typeId == fxEffectTypeId("aurea.light.deep_glow") && visible.contains { $0.index >= 22 }
    guard let wanted = referenceGlow ? [22, 23, 24, 25, 56] : FxTableById[typeId]?.principal else {
        if visible.count <= FX_SHOW_ALL_UP_TO { return (visible, []) }
        return (Array(visible.prefix(FX_DEFAULT_PRINCIPAL)), Array(visible.dropFirst(FX_DEFAULT_PRINCIPAL)))
    }
    let byIndex = Dictionary(visible.map { ($0.index, $0) }, uniquingKeysWith: { first, _ in first })
    let main = wanted.compactMap { byIndex[$0] }
    // Se a tabela não bate com o motor (efeito mudou), nada some: o que sobrou é
    // avançado.
    if main.isEmpty { return (visible, []) }
    let mainSet = Set(main.map(\.index))
    return (main, visible.filter { !mainSet.contains($0.index) })
}

// =============================================================================
// SEÇÕES, DICAS, ALÇA DE PONTO E DESLIZAR PARA APAGAR (EffectSections.kt)
//
// O motor declara as seções (`ParamSection`): título recolhível, interruptor
// opcional (o Bool que liga a seção) e a dica (ⓘ) acima de um parâmetro. A
// ORDEM da tela é a do Android (`effectLayout`): linhas soltas primeiro, depois
// as seções pelo ordinal, cada uma com os parâmetros na ordem dos índices.
// =============================================================================

/// Uma seção do cartão: título, interruptor (o Bool que liga a seção), estado e linhas.
struct FxSection: Identifiable {
    let ordinal: Int
    let key: String
    let label: String
    let toggle: EffectParamItem?
    let open: Bool
    let params: [EffectParamItem]
    var id: Int { ordinal }
}

/// O corpo do cartão: linhas soltas (principais + "Avançado") e as seções.
struct FxLayout {
    var main: [EffectParamItem]
    var advanced: [EffectParamItem]
    var sections: [FxSection]
    /// Todas as linhas, na ordem da tela (o interruptor conta antes da sua seção).
    var all: [EffectParamItem] {
        var out = main + advanced
        for section in sections {
            if let toggle = section.toggle { out.append(toggle) }
            out += section.params
        }
        return out
    }
    var isEmpty: Bool { main.isEmpty && advanced.isEmpty && sections.isEmpty }
}

/// Monta o corpo do cartão a partir dos parâmetros VISÍVEIS. Efeito sem seção:
/// o de sempre (principais e "Avançado", `fxSplitPrincipal`). Com seção: as
/// linhas soltas na ordem dos índices e cada seção (com pelo menos uma linha
/// além do interruptor) na ordem do ordinal — as seções substituem o "Avançado".
/// Os estúdios de cor trazem os controles principais para o topo e mantêm os demais nas seções.
func fxEffectLayout(_ typeId: UInt32, _ visible: [EffectParamItem], quickControls: [Int] = []) -> FxLayout {
    guard visible.contains(where: { $0.section > 0 }) else {
        let slots = visible.map { FxParamSlot(index: Int($0.index), type: Int($0.type), min: $0.minValue, max: $0.maxValue,
                                              label: $0.label, unit: $0.unit, enumLabels: $0.enumLabels) }
        let groups = fxSplitPrincipal(typeId, slots)
        let byIndex = Dictionary(visible.map { (Int($0.index), $0) }, uniquingKeysWith: { first, _ in first })
        return FxLayout(main: groups.main.compactMap { byIndex[$0.index] }, advanced: groups.rest.compactMap { byIndex[$0.index] }, sections: [])
    }
    let remaining = quickControls.isEmpty ? visible : visible.filter { !quickControls.contains(Int($0.index)) }
    let loose = remaining.filter { $0.section <= 0 }.sorted { $0.index < $1.index }
    let grouped = Dictionary(grouping: remaining.filter { $0.section > 0 }, by: \.section)
    let sections: [FxSection] = grouped.keys.sorted().compactMap { ordinal in
        guard let members = grouped[ordinal], let head = members.first else { return nil }
        let toggle = members.first { Int($0.index) == head.sectionToggle && Int($0.type) == fxParamBool }
        let rows = members.filter { Int($0.index) != head.sectionToggle }.sorted { $0.index < $1.index }
        guard !rows.isEmpty else { return nil }
        return FxSection(ordinal: ordinal, key: head.sectionId, label: head.sectionLabel, toggle: toggle, open: head.sectionOpen, params: rows)
    }
    guard !quickControls.isEmpty else { return FxLayout(main: loose, advanced: [], sections: sections) }
    let byIndex = Dictionary(visible.map { (Int($0.index), $0) }, uniquingKeysWith: { first, _ in first })
    return FxLayout(main: quickControls.compactMap { byIndex[$0] }, advanced: loose, sections: sections)
}

/// A seção recolhida que contém o parâmetro `param` (0 = nenhuma).
func fxClosedSection(_ layout: FxLayout, param: UInt32) -> Int {
    for section in layout.sections where !section.open {
        if section.toggle?.index == param || section.params.contains(where: { $0.index == param }) { return section.ordinal }
    }
    return 0
}

/// Ponto que ganha ALÇA no palco quando é o parâmetro ativo: Point2D (ou os X/Y
/// de um Point3D) em FRAÇÃO da camada (`kParamRelative` = 8) e visível (16).
func fxStagePointEligible(type: Int, flags: UInt32) -> Bool {
    (type == fxParamPoint2D || type == fxParamPoint3D) && flags & 8 != 0 && flags & 16 == 0
}

/// Deslizar para a ESQUERDA apaga o efeito quando o dedo passa de 35 % da
/// largura do cartão (nunca menos que `minimum`); para a direita não faz nada.
func fxSwipeCommits(dx: CGFloat, width: CGFloat, minimum: CGFloat) -> Bool {
    dx < 0 && -dx >= Swift.max(minimum, width * 0.35)
}

/// 0.3.6 (sidebar): o deslizar só toma o dedo quando o movimento é mais
/// horizontal que vertical; vertical (ou empate) fica com a rolagem da lista.
/// Par do `fxSwipeIsHorizontal` (EffectSections.kt).
func fxSwipeIsHorizontal(dx: CGFloat, dy: CGFloat) -> Bool {
    dx.isFinite && dy.isFinite && abs(dx) > abs(dy)
}

// =============================================================================
// Categorias, descrições, alvos e custo (EffectCatalogMeta.kt)
// =============================================================================

/// Ordem das categorias no navegador; o que o motor inventar entra no fim.
let fxEffectCategoryOrder = [
    "Distorcer", "Glitch", "Estilizar", "Desenho", "Cor", "Luz", "Desfoque", "Ruído",
    "Nitidez", "Tempo", "Transição", "Recorte", "Gerar", "Utilitário",
    "Controles de expressão",
]

/// O RÓTULO de uma categoria, no idioma do app. A categoria em si é IDENTIDADE
/// do motor (a string viaja no catálogo e no `.aurea`): o que muda é o que a
/// pessoa lê. Categoria que a UI não conhece cai no próprio nome.
func fxEffectCategoryLabel(_ category: String) -> String {
    switch fxNormalizeSearch(category) {
    case "distorcer": return AureaText.t("cat_distort")
    case "glitch": return AureaText.t("cat_glitch")
    case "estilizar": return AureaText.t("cat_stylize")
    case "cor": return AureaText.t("cat_colour")
    case "luz", "glow e luz": return AureaText.t("cat_light")
    case "desfoque": return AureaText.t("cat_blur")
    case "ruido": return AureaText.t("cat_noise")
    case "nitidez": return AureaText.t("cat_sharpen")
    case "tempo": return AureaText.t("cat_time")
    case "transicao": return AureaText.t("cat_transition")
    case "recorte": return AureaText.t("cat_cutout")
    case "composicao": return AureaText.t("fxs_compositing")   // 1.2.5: Compor com o original e o lote Composição
    case "gerar": return AureaText.t("cat_generate")
    case "utilitario": return AureaText.t("cat_utility")
    case "controles de expressao": return AureaText.t("cat_expr")
    case "pattern": return AureaText.t("cat_pattern")
    case "repetir", "repeat": return AureaText.t("fxui_group_repeat")
    case "audio": return AureaText.t("cat_audio")
    // Ferramentas que viraram efeito: categoria em pt fixa (como no Android).
    case "texto": return AureaText.t("panel_texto")
    case "rastreio": return AureaText.t("panel_rastreio")
    case "mascara": return AureaText.t("sh_dock_mask")
    case "ferramentas": return AureaText.t("fn_group_aurea_tools")   // funções do AUREA (13/11/2026)
    // Efeitos mais novos publicam a categoria em inglês: traduz igual.
    case "distort": return AureaText.t("cat_distort")
    case "light": return AureaText.t("cat_light")
    case "color": return AureaText.t("cat_colour")
    case "stylize": return AureaText.t("cat_stylize")
    case "generate": return AureaText.t("cat_generate")
    case "keying": return AureaText.t("cat_cutout")
    case "text": return AureaText.t("panel_texto")
    case "transform": return AureaText.t("panel_transformar")
    // Progresso do desenho (0.2.5): o mesmo "Desenho" da aba de adicionar.
    case "desenho", "drawing": return AureaText.t("sh_add_tab_draw")
    default: return category
    }
}

/// Mesmos glifos da cartela de espera do Android; não simula o efeito.
func fxCategoryGlyph(_ category: String) -> Character {
    switch fxNormalizeSearch(category) {
    case "cor": return CupertinoGlyph.ColorFilter
    case "desfoque": return CupertinoGlyph.DropFill
    case "luz", "glow e luz": return CupertinoGlyph.Sparkles
    case "estilizar": return CupertinoGlyph.SquareGrid2x2
    case "distorcer": return CupertinoGlyph.Move
    case "recorte": return CupertinoGlyph.Scissors
    case "tempo": return CupertinoGlyph.Timer
    case "controles de expressao": return CupertinoGlyph.SliderHorizontal3
    case "audio": return CupertinoGlyph.MusicNote
    case "desenho", "drawing": return CupertinoGlyph.PencilOutline
    default: return CupertinoGlyph.WandStars
    }
}

/// Onde o efeito funciona. O motor aplica em qualquer camada que vire textura;
/// o que muda é só o que faz SENTIDO.
enum FxTarget: String, CaseIterable {
    case imagem, video, texto, vetor, forma, cena3D, preComposicao, ajuste

    var label: String {
        switch self {
        case .imagem: return AureaText.t("target_image")
        case .video: return AureaText.t("target_video")
        case .texto: return AureaText.t("target_text")
        case .vetor: return AureaText.t("target_vector")
        case .forma: return AureaText.t("target_shape")
        case .cena3D: return AureaText.t("target_3d")
        case .preComposicao: return AureaText.t("target_precomp")
        case .ajuste: return AureaText.t("target_adjust")
        }
    }
}

private let FxAllTargets = FxTarget.allCases
private let FxVisualTargets: [FxTarget] = [.imagem, .video, .texto, .vetor, .forma, .preComposicao, .ajuste]
private let FxKeyTargets: [FxTarget] = [.imagem, .video, .preComposicao]
private let FxTimeTargets: [FxTarget] = [.video, .preComposicao, .imagem, .ajuste]

/// Descrição de gente, alvos e palavras extras, por `typeId`.
private let FxMetaTable: [UInt32: (description: String, targets: [FxTarget], keywords: String)] = {
    var out: [UInt32: (String, [FxTarget], String)] = [:]
    func put(_ key: String, _ description: String, _ targets: [FxTarget] = FxAllTargets, _ keywords: String = "") {
        out[fxEffectTypeId(key)] = (description, targets, keywords)
    }
    put("aurea.transform", "fx_desc_transform")
    put("aurea.transition.radial_wipe_reference", "fx_ref_radial_wipe_desc", FxVisualTargets)
    put("aurea.color.exposure", "fx_desc_color_exposure")
    put("aurea.color.brightness_contrast", "fx_desc_color_brightness_contrast")
    put("aurea.color.saturation", "fx_desc_color_saturation")
    put("aurea.color.tint", "fx_desc_color_tint")
    put("aurea.color.threshold", "fx_desc_color_threshold")
    put("aurea.color.soft_rgb_threshold", "fx_desc_soft_rgb_threshold")
    put("aurea.color.solarize", "fx_desc_solarize")
    put("aurea.color.posterize", "fx_desc_color_posterize")
    put("aurea.color.palettize", "fx_desc_color_palettize")
    put("aurea.light.glow_scan", "fx_desc_light_glow_scan")
    put("aurea.time.low_fps", "fx_desc_time_low_fps", FxAllTargets, "low fps stop motion travado quadros choppy tremido")
    put("aurea.color.matrix", "fx_desc_color_matrix")
    put("aurea.color.levels", "fx_desc_color_levels")
    put("aurea.color.curves", "fx_desc_color_curves")
    put("aurea.blur.gaussian", "fx_desc_blur_gaussian")
    put("aurea.blur.sharpen", "fx_desc_blur_sharpen")
    put("aurea.blur.sharpen_reference", "fx_desc_blur_sharpen")
    put("aurea.blur.fast_blur_reference", "fx_desc_blur_gaussian")
    put("aurea.stylize.drop_shadow_reference", "fx_desc_stylize_drop_shadow", FxAllTargets, "drop shadow sombra projetada distancia suavidade")
    // AE reference batch C.
    put("aurea.generate.extrude_reference", "refc_extrude_desc", [.texto, .forma, .vetor, .imagem, .video, .preComposicao], "extrude extrusao vetor texto forma mascara 3d")
    put("aurea.ai.depth_field_reference", "refc_depth_field_desc", [.imagem, .video, .preComposicao], "depth of field profundidade de campo desfoque foco")
    put("aurea.distort.smear_mask_reference", "refc_smear_desc", FxAllTargets, "smear mancha mascara esticar")
    put("aurea.glitch.glitchify_reference", "fx_desc_glitch_glitchify")
    put("aurea.stylize.find_edges_reference", "fx_desc_stylize_find_edges")
    put("aurea.distort.wave_warp_reference", "fx_desc_distort_wave_warp")
    put("aurea.distort.turbulent_displace_reference", "fx_desc_distort_turbulence")
    put("aurea.transition.block_dissolve_reference", "fx_ref_block_desc")
    put("aurea.light.glow", "fx_desc_light_glow")
    put("aurea.stylize.motion_tile", "fx_desc_stylize_motion_tile", FxVisualTargets)
    put("aurea.key.luma", "fx_desc_key_luma", FxKeyTargets)
    put("aurea.key.chroma", "fx_desc_key_chroma", FxKeyTargets)
    put("aurea.key.background_remove", "bg_remove_fx_desc", [.imagem, .video])
    put("aurea.time.echo", "fx_desc_time_echo")
    // --- Fase 7.3: o pacote novo ---------------------------------------------
    put("aurea.color.invert", "fx_desc_color_invert")
    put("aurea.color.colorama", "fx_desc_color_colorama")
    put("aurea.blur.unsharp", "fx_desc_blur_unsharp")
    put("aurea.blur.median", "fx_desc_median_filter")
    put("aurea.blur.lens", "fx_desc_blur_lens")
    put("aurea.light.deep_glow", "fx_desc_light_deep_glow")
    put("aurea.light.rays", "fx_desc_light_rays")
    put("aurea.light.sweep", "fx_desc_light_sweep")
    put("aurea.distort.shake", "fx_desc_distort_shake", FxVisualTargets)
    put("aurea.distort.turbulence", "fx_desc_distort_turbulence")
    put("aurea.distort.wave_warp", "fx_desc_distort_wave_warp")
    put("aurea.distort.warp", "fx_desc_distort_warp")
    put("aurea.distort.ripple_dissolve", "fx_desc_distort_ripple_dissolve")
    put("aurea.stylize.scanlines", "fx_desc_stylize_scanlines")
    put("aurea.stylize.psyko_blobs", "psyko_blobs_desc")
    put("aurea.stylize.psyko_stripes", "psyko_stripes_desc")
    put("aurea.stylize.grain", "fx_desc_stylize_grain")
    put("aurea.stylize.halftone", "fx_desc_stylize_halftone")
    put("aurea.stylize.minimax", "fx_desc_stylize_minimax")
    put("aurea.stylize.omino_diffusion", "fx_desc_omino_diffusion")
    put("aurea.stylize.pixel_sort", "fx030_desc_pixel_sort")
    put("aurea.stylize.film_damage", "fx_desc_stylize_film_damage")
    put("aurea.stylize.jpeg_damage", "fx_desc_stylize_jpeg_damage")
    put("aurea.stylize.holomatrix", "fx_desc_stylize_holomatrix")
    put("aurea.glitch.glitchify", "fx_desc_glitch_glitchify")
    put("aurea.glitch.vhs", "fx_desc_glitch_vhs")
    put("aurea.glitch.uni_vhs", "fx_desc_glitch_uni_vhs")
    put("aurea.glitch.signal", "fx_desc_glitch_signal")
    put("aurea.glitch.cross", "fx_desc_glitch_cross")
    put("aurea.time.posterize", "fx_desc_time_posterize", FxTimeTargets, "stop motion quadros taxa travada")
    put("aurea.transition.card_wipe_reference", "fx_ref_card_wipe_desc", FxAllTargets, "card wipe cartoes cartas virar flip transicao 3d after effects")
    put("aurea.distort.bend_arc", "fx27_desc_bend", FxAllTargets, "bend curvar arco")
    put("aurea.stylize.liquid_lens", "fxlg_desc", FxVisualTargets, "liquid glass vidro liquido lente refracao glassmorphism capsula ajuste transparente")
    put("aurea.3d.card_dance_reference", "fx_ref_card_dance_desc", FxAllTargets, "card dance cartoes cartas gradiente 3d grade after effects")
    put("aurea.time.posterize_reference", "fx_desc_time_posterize", FxTimeTargets, "stop motion quadros taxa travada after effects")
    put("aurea.time.time_displacement_reference", "fx045d_desc_time_displacement", [.video, .preComposicao], "time displacement deslocamento no tempo slit scan mapa luminancia after effects")
    put("aurea.time.optical_retime", "fx_desc_time_optical_retime", [.video], "retime optico twixtor camera lenta slow motion slowmo optical flow quadros inventados interpolacao duplicados repetidos camara lenta")
    put("aurea.time.vector_motion_blur", "fx_desc_time_vector_motion_blur", [.video], "motion blur por vetores rsmb reelsmart desfoque de movimento vetores borrao")
    put("aurea.time.warp_rgb", "fx_desc_time_warp_rgb", [.video, .preComposicao, .imagem], "rgb no tempo canais separados atraso de cor")
    put("aurea.time.slice", "fx_desc_time_slice", [.video, .preComposicao], "timeslice fatias faixas tempo slit scan helice")
    put("aurea.time.wide_time", "fx030_desc_wide_time", FxAllTargets, "wide time cc tempo amplo rastro eco borrao quadros frente tras trail")
    put("aurea.color.grade", "fx030_desc_color_grade", FxAllTargets, "correcao de cor color grade grading lumetri resolve log lut rodas hsl curvas")
    put("aurea.color.studio_grade", "fx_studio_grade_desc", FxAllTargets, "estudio cor color studio colorista grade correcao grading balanço white balance wheels rodas curvas curves hsl exposição")
    put("aurea.color.studio_look", "fx_studio_look_desc", FxAllTargets, "estudio cor look looks studio cc preset ffx after effects magic bullet film cinema lut color")
    put("aurea.time.random_edits", "fx027_desc_random_edits", [.video, .preComposicao], "edicoes aleatorias random edits cortes embaralhar jump cut")
    put("aurea.generate.aurora", "fx030_desc_aurora", FxAllTargets, "aurora boreal northern lights ceu estrelas reflexo polar 3d camera")
    put("aurea.generate.constellation", "fx030c_desc", FxAllTargets, "constelacao plexus rede pontos linhas triangulos conexoes 3d camera")
    put("aurea.enhance.video", "fx030e_desc", [.video, .preComposicao, .ajuste, .imagem], "aprimorar topaz restaurar ruido compressao nitidez grao")
    // Copiar fundo (0.3.0): camada 2D comum vira janela. Na camada de ajuste e no 3D ele é neutro.
    put("aurea.utility.copy_background", "fx030k_desc", [.forma, .vetor, .imagem, .video, .texto, .preComposicao],
        "copiar fundo janela ajustar parte do video forma mascara camada de ajuste")
    put("aurea.time.motion_detect", "fx_desc_time_motion_detect", [.video], "detectar movimento diferenca quadro anterior")
    put("aurea.stylize.crt_emulator", "fx_desc_stylize_crt_emulator", FxAllTargets, "crt tv tubo retro varredura fosforo")
    put("aurea.glitch.dissolve_shake", "fx_desc_glitch_dissolve_shake", FxAllTargets, "tremor dissolver fragmentos quebrar")
    put("aurea.glitch.datamosh", "fx_desc_glitch_datamosh", FxAllTargets, "datamosh compressao blocos arrastar derreter codec")
    let temporalGlitchTargets: [FxTarget] = [.video, .preComposicao, .ajuste]
    put("aurea.glitch.aurea_mosh", "fx_desc_aurea_mosh", temporalGlitchTargets,
        "motion mosh datamosh video feedback fluxo movimento rastro distorcao rgb")
    put("aurea.stylize.pixel_galatic", "fx_desc_pixel_galatic", temporalGlitchTargets,
        "pixel galactic glitch feedback mosaic pixel blocos mosaico deriva rastro rgb")
    // 1.1.5: vinte efeitos de estilo.
    put("aurea.color.dog_vision", "fx_desc_s115_dog_vision", FxAllTargets, "dogvision dog vision cachorro cao visao animal daltonismo dois canais cores")
    put("aurea.color.vintage_2strip", "fx_desc_s115_vintage_2strip", FxAllTargets, "vintagecolor2strip vintage color 2 strip duas tiras technicolor filme antigo retro vermelho ciano")
    put("aurea.color.vintage_3strip", "fx_desc_s115_vintage_3strip", FxAllTargets, "vintagecolor3strip vintage color 3 strip tres tiras technicolor filme classico hollywood retro saturado")
    put("aurea.color.zebrafy", "fx_desc_s115_zebrafy", FxAllTargets, "zebrafy zebra listras faixas brilho contorno topografico psicodelico")
    put("aurea.color.zebrafy_color", "fx_desc_s115_zebrafy_color", FxAllTargets, "zebrafycolor zebrafy color zebra colorido listras faixas rgb arco iris psicodelico")
    put("aurea.stylize.band_pass", "fx_desc_s115_band_pass", FxAllTargets, "bandpass band pass passa banda detalhe textura relevo cinza frequencia")
    put("aurea.light.glow_orthicon", "fx_desc_s115_glow_orthicon", FxAllTargets, "gloworthicon glow orthicon halo escuro tv antiga televisao retro preto brilho")
    put("aurea.stylize.edge_colorize", "fx_desc_s115_edge_colorize", FxAllTargets, "edgecolorize edge colorize bordas coloridas contorno neon quatro cores direcao")
    put("aurea.stylize.edges_in_direction", "fx_desc_s115_edges_in_direction", FxAllTargets, "edgesindirection edges in direction bordas direcao luz contorno relevo")
    put("aurea.stylize.edge_detect_double", "fx_desc_s115_edge_detect_double", FxAllTargets, "edgedetectdouble edge detect double bordas duplas contorno duplo linhas neon")
    put("aurea.distort.flys_eye_rect", "fx_desc_s115_flys_eye_rect", FxAllTargets, "flyseyerect flys eye rect olho de mosca quadrados multidao repetir grade mosaico")
    put("aurea.distort.flys_eye_hex", "fx_desc_s115_flys_eye_hex", FxAllTargets, "flyseyehex flys eye hex olho de mosca hexagono colmeia repetir grade mosaico")
    put("aurea.distort.flys_eye_circles", "fx_desc_s115_flys_eye_circles", FxAllTargets, "flyseyecircles flys eye circles olho de mosca circulos bolhas lentes repetir grade")
    put("aurea.distort.kaleido_radial", "fx_desc_s115_kaleido_radial", FxAllTargets, "kaleidoradial kaleido radial caleidoscopio fatias espelho mandala simetria")
    put("aurea.distort.stretch_frame_edges", "fx_desc_s115_stretch_frame_edges", FxAllTargets, "stretchframeedges stretch frame edges esticar laterais tela larga widescreen formato")
    put("aurea.distort.warp_waves2", "fx_desc_s115_warp_waves2", FxAllTargets, "warpwaves2 warp waves 2 ondas duas ondulacao agua bandeira distorcer")
    put("aurea.distort.warp_puddle", "fx_desc_s115_warp_puddle", FxAllTargets, "warppuddle warp puddle poca agua gota circulos ondulacao ripple")
    put("aurea.distort.warp_puff", "fx_desc_s115_warp_puff", FxAllTargets, "warppuff warp puff inchar inflar bordas derreter estilizar")
    put("aurea.distort.warp_chroma", "fx_desc_s115_warp_chroma", FxAllTargets, "warpchroma warp chroma aberracao cromatica rgb prisma arco iris zoom rastro")
    put("aurea.blur.distort_blur", "fx_desc_s115_distort_blur", FxAllTargets, "distortblur distort blur desfoque direcional lente vidro textura derreter")
    // Ajustes de cor: treze efeitos (Monochrome a ShowBadColors).
    put("aurea.color.weighted_mono", "fx_desc_adj_weighted_mono", FxAllTargets, "monochrome mono preto e branco pb cinza peso canais vermelho verde azul")
    put("aurea.color.gamma_rgb", "fx_desc_adj_gamma_rgb", FxAllTargets, "gamma gama rgb canais claros escuros contraste correcao")
    put("aurea.color.tint_lights_darks", "fx_desc_adj_tint_lights_darks", FxAllTargets, "tint tingir colorir claros escuros duas cores luzes sombras")
    put("aurea.color.invert_luma_chroma", "fx_desc_adj_invert_luma_chroma", FxAllTargets, "invert inverter negativo luma croma brilho cores canais alfa")
    put("aurea.color.duotone_soft", "fx_desc_adj_duotone_soft", FxAllTargets, "duotone duo tone duas cores bicolor gradiente brilho suave")
    put("aurea.color.tritone", "fx_desc_adj_tritone", FxAllTargets, "tritone tri tone tres cores gradiente brilho")
    put("aurea.color.quadtone_soft", "fx_desc_adj_quadtone_soft", FxAllTargets, "quadtone quad tone quatro cores gradiente brilho")
    put("aurea.color.threshold_soft", "fx_desc_adj_threshold_soft", FxAllTargets, "threshold limiar alto contraste preto e branco corte suave canais")
    put("aurea.light.hotspots_threshold", "fx_desc_adj_hotspots_threshold", FxAllTargets, "hotspots hot spots pontos claros luzes brilho limiar destaque")
    put("aurea.color.hue_sat_bright", "fx_desc_adj_hue_sat_bright", FxAllTargets, "huesatbright hue sat bright matiz saturacao brilho cor")
    put("aurea.color.clamp_chroma", "fx_desc_adj_clamp_chroma", FxAllTargets, "clampchroma clamp chroma limitar croma luma cores seguras tv")
    put("aurea.color.channel_switcher", "fx_desc_adj_channel_switcher", FxAllTargets, "channelswitcher channel switcher trocar canais rgb alfa luma montar")
    put("aurea.color.show_bad_colors", "fx_desc_adj_show_bad_colors", FxAllTargets, "showbadcolors show bad colors cores fora da faixa ilegais tv verificar")
    // Desfoque: seis efeitos (FilterBlur a MedianChannels).
    put("aurea.blur.filter_box_gauss", "fx_desc_bfx_filter_box_gauss", FxAllTargets, "blur desfoque desfocar gauss gaussiano caixa box triangulo suave brilho")
    put("aurea.blur.channel_amounts", "fx_desc_bfx_channel_amounts", FxAllTargets, "blur channels desfoque por canal canais rgb alfa vermelho verde azul")
    put("aurea.blur.chroma_split", "fx_desc_bfx_chroma_split", FxAllTargets, "chroma blur desfoque croma cor cores luma brilho separado")
    put("aurea.blur.line_direction", "fx_desc_bfx_line_direction", FxAllTargets, "directional linha line blur desfoque direcional angulo movimento rastro velocidade")
    put("aurea.blur.soft_focus_glow", "fx_desc_bfx_soft_focus_glow", FxAllTargets, "soft focus foco suave sonho sonhador difuso glow brilho")
    put("aurea.blur.median_window", "fx_desc_bfx_median_window", FxAllTargets, "median mediana ruido limpar pintura bordas canais")
    put("aurea.blur.sharpen_detail_bands", "fx_desc_bfx_sharpen_detail_bands", FxAllTargets, "sharpen nitidez afiar nitido detalhe detalhes definicao foco")
    put("aurea.blur.edge_aware_domain", "fx_desc_bfx_edge_aware_domain", FxAllTargets, "edge aware blur desfoque bordas suavizar pele limpar preserva")
    put("aurea.blur.grain_remove_edges", "fx_desc_bfx_grain_remove_edges", FxAllTargets, "grain remove grao ruido limpar suavizar denoise bordas")
    put("aurea.blur.deband_diffuse", "fx_desc_bfx_deband_diffuse", FxAllTargets, "deband faixas banding degrade gradiente suavizar ceu")
    put("aurea.blur.transform_motion_shutter", "fx_desc_bfx_transform_motion_shutter", FxAllTargets, "motion blur movimento zoom giro rastro camera velocidade")
    put("aurea.blur.defocus_prism_rings", "fx_desc_bfx_defocus_prism_rings", FxAllTargets, "defocus prism desfoque lente bokeh prisma aneis cor iris")
    put("aurea.blur.rack_defocus_iris", "fx_desc_bfx_rack_defocus_iris", FxAllTargets, "rack defocus desfoque lente bokeh iris foco camera franja")
    put("aurea.blur.edge_soften", "fx_desc_bfx_edge_soften", FxAllTargets, "edge blur desfocar bordas suavizar contorno serrilhado")
    // 0.4.5 (pedidos de usuários).
    put("aurea.glitch.hyper_glitch", "fx045g_desc_hyper_glitch", FxAllTargets, "hyper glitch pesado blocos fatias rgb rastro compressao")
    put("aurea.glitch.block_glitch", "fx045g_desc_block_glitch", FxAllTargets, "block glitch blocos davinci resolve canais trocados")
    put("aurea.color.shift_channels", "fx045g_desc_shift_channels", FxAllTargets, "shift channels trocar canais alfa luminancia")
    put("aurea.distort.displacement_map", "fx_desc_distort_displacement_map", FxAllTargets, "mapa deslocamento camada distorcer")
    put("aurea.control.slider", "fx_desc_control_slider")
    put("aurea.control.angle", "fx_desc_control_angle")
    put("aurea.control.checkbox", "fx_desc_control_checkbox")
    put("aurea.control.color", "fx_desc_control_color")
    put("aurea.control.point", "fx_desc_control_point")
    // --- Pacote de paridade: movimento, transições por forma e acabamento ---
    put("aurea.motion.oscillate", "fx_desc_motion_oscillate")
    put("aurea.motion.oscillate.cycles", "fx_desc_oscillate_cycles")
    put("aurea.motion.swing", "fx_desc_motion_swing")
    put("aurea.motion.wiggle", "fx_desc_motion_wiggle")
    put("aurea.motion.twitch", "fx_desc_motion_twitch")
    put("aurea.transition.iris_wipe", "fx_desc_transition_iris_wipe")
    put("aurea.transition.box_wipe", "fx_desc_transition_box_wipe")
    put("aurea.transition.venetian_blinds", "fx_desc_transition_venetian_blinds")
    put("aurea.blur.radial", "fx_desc_blur_radial")
    put("aurea.blur.radial_blur_reference", "fx_desc_blur_radial")
    put("aurea.distort.mirror", "fx_desc_distort_mirror", FxAllTargets, "espelhar camada mirror layer flip dois eixos sobrepor copia alight motion")
    put("aurea.transform.crop", "fx_desc_transform_crop")
    put("aurea.stylize.vignette", "fx_desc_stylize_vignette")
    put("aurea.stylize.mosaic", "fx_desc_stylize_mosaic")
    put("aurea.stylize.find_edges", "fx_desc_stylize_find_edges")
    put("aurea.color.hue_saturation", "fx_desc_color_hue_saturation")
    // --- Geradores e recorte do editor antigo ---
    put("aurea.generate.fractal_noise", "fx_desc_generate_fractal_noise", FxAllTargets, "fractal noise nuvem fumaca textura turbulencia")
    put("aurea.generate.gradient_ramp", "fx_desc_generate_gradient_ramp", FxAllTargets, "ramp gradiente degrade linear radial")
    put("aurea.generate.four_color_gradient", "fx_desc_generate_four_color_gradient", FxAllTargets, "4 color gradient quatro cores degrade")
    put("aurea.generate.audio_spectrum", "fx_desc_generate_audio_spectrum", FxAllTargets, "audio spectrum espectro som musica barras visualizador")
    put("aurea.generate.raster_extrude", "fx_desc_raster_extrude", [.texto, .forma, .vetor, .imagem, .video, .preComposicao], "extrusao extrusion extrude depth profundidade volume silhueta alpha alfa 3d")
    put("aurea.stylize.stroke_outline", "fx_desc_stylize_stroke_outline", FxAllTargets, "stroke contorno traco borda silhueta outline")
    put("aurea.key.matte_refine", "fx_desc_key_matte_refine", [.imagem, .video, .preComposicao, .texto, .forma], "choke feather encolher suavizar mascara matte recorte")
    // --- Pacote do editor antigo: o que só ele tinha ---
    put("aurea.color.fill", "fx_desc_color_fill", FxAllTargets, "preencher fill cor chapada tinta solido")
    put("aurea.color.balance_hls", "fx_desc_color_balance_hls", FxAllTargets, "equilibrio balanco cor hls matiz luz saturacao")
    put("aurea.transition.range_wipe", "fx_desc_range_wipe")
    put("aurea.blur.chromatic_zoom", "fx_desc_chromatic_zoom")
    put("aurea.blur.zoom", "fx_desc_blur_zoom", FxAllTargets, "zoom rastro radial lente empurrar desfoque cc radial fast blur mais claro mais escuro")
    put("aurea.distort.bulge", "fx_desc_distort_bulge", FxAllTargets, "bojo bulge pinca estufar puxar lente centro")
    put("aurea.pattern.checkerboard", "fx_desc_pattern_checkerboard", FxAllTargets, "xadrez checkerboard quadriculado tabuleiro celulas padrao")
    put("aurea.pattern.hexagonal", "fx_desc_pattern_hexagonal", FxAllTargets, "hexagonal favos abelha painel led malha matriz")
    put("aurea.stylize.drop_shadow", "fx_desc_stylize_drop_shadow", FxAllTargets, "sombra projetada drop shadow atras texto caixa distancia")
    put("aurea.stylize.border", "fx_desc_stylize_border", FxAllTargets, "borda contorno moldura traco outline")
    // --- Pacote de áudio: efeitos de SOM (categoria Áudio) e os visuais ---
    let sound: [FxTarget] = [.video, .preComposicao]
    put("aurea.audio.backwards", "afx_desc_backwards", sound, "reverso backwards tras para frente inverter som audio trocar canais")
    put("aurea.audio.delay", "afx_desc_delay", sound, "atraso delay eco echo repeticao realimentacao feedback audio")
    put("aurea.audio.voice_changer", "fx_desc_tp_voice_changer", sound, "voz voice changer pitch tom grossa fina robo monstro esquilo radio")
    put("aurea.audio.leveler", "fx_desc_tp_leveler", sound, "nivelar volume compressor compressao dialogo fala voz loudness")
    put("aurea.audio.flange_chorus", "afx_desc_flange_chorus", sound, "flange flanger chorus coro vozes modulacao audio")
    put("aurea.audio.high_low_pass", "afx_desc_high_low_pass", sound, "passa alta passa baixa high low pass filtro corte graves agudos audio")
    put("aurea.audio.stereo_mixer", "afx_desc_stereo_mixer", sound, "mixer estereo stereo pan balanco nivel fase canais audio")
    put("aurea.audio.modulator", "afx_desc_modulator", sound, "modulador modulator vibrato tremolo audio")
    put("aurea.audio.parametric_eq", "afx_desc_parametric_eq", sound, "eq equalizador parametrico parametric bandas graves agudos audio")
    put("aurea.audio.room_reverb", "afx_desc_reverb", sound, "reverb reverberacao sala eco ambiencia audio")
    put("aurea.audio.tone", "afx_desc_tone", FxAllTargets, "tom tone gerador seno onda quadrada bip nota acorde audio")
    put("aurea.generate.audio_waveform", "afx_desc_audio_waveform", FxAllTargets, "forma de onda waveform audio osciloscopio som visualizador")
    put("aurea.generate.spectrum_analyzer", "afx_desc_spectrum", FxAllTargets, "espectro spectrum audio barras frequencias visualizador equalizador")
    put("aurea.stylize.ball_grid", "afx_desc_balls", FxVisualTargets, "bolas esferas balls spheres grade particulas explodir dispersar torcer cc ball cc ball action")
    put("aurea.transition.disintegrate", "afx_desc_disintegrate", FxVisualTargets, "desintegrar disintegrate particulas particles fragmentos poeira dust cinzas dissolver explodir transicao")
    put("aurea.shape3d.layout", "fx_desc_shape3d_layout", [.cena3D], "forma 3d shape partes parts girar espalhar explodir atraso aleatorio")
    put("aurea.shape3d.cloud", "fx_desc_cloud3d", [.cena3D], "nuvem nuvens ceu sky cloud clouds cumulo cumulus estrato stratus cirro cirrus tempestade storm neblina fog nevoa mist fumaca smoke poeira dust cinzas ash bigorna anvil 3d")
    put("aurea.3d.part_transform", "fx3d_desc_part_transform", [.cena3D], "animar parte 3d animate part mover girar escala objeto modelo forma keyframe peca")
    put("aurea.3d.spacing", "fx3d_desc_spacing", [.cena3D], "3d spacing espacamento separar afastar partes modelo spread separate parts exploded view")
    put("aurea.3d.part_hide", "fx3d_desc_part_hide", [.cena3D], "esconder partes 3d hide parts sumir ocultar visibilidade objeto modelo forma peca")
    put("aurea.3d.part_texture", "fx3d_desc_part_texture", [.cena3D], "trocar textura 3d swap texture imagem image material parte objeto modelo forma galeria")
    put("aurea.3d.explode", "fx3d_desc_explode", [.cena3D], "explosão explosao explodir explode explosion fratura fracture estilhaçar estilhacar shatter pedaços pedacos fragments desintegrar disintegrate montar assemble 3d modelo texto forma")
    put("aurea.3d.replicator", "fx_model_repeat_desc", [.cena3D])
    put("aurea.3d.deform", "fx3d_desc_deform", [.cena3D], "deformar deform torcer twist dobrar bend afunilar taper esticar stretch onda wave ruido noise esfera sphere bandeira gelatina modificador 3d")
    put("aurea.3d.scatter_surface", "fx3d_desc_scatter", [.cena3D], "espalhar superficie scatter surface distribuir copias instancias grama flores pedras distribute grass 3d")
    put("aurea.3d.physics", "fx3d_desc_physics", [.cena3D], "fisica physics queda cair fall gravidade gravity colisao collision empilhar pile rigido rigid quicar bounce letras montar 3d")
    put("aurea.3d.force_field", "fx3d_desc_force", [.cena3D], "force field campo de forca ima magnet atrair attract puxar pull repelir repel afastar push orbita orbit gravidade gravity girar em volta swirl galaxia galaxy 3d")
    put("aurea.camera.motion", "fx3d_desc_camera_motion", [.cena3D], "camera tremor shake mao handheld orbita orbit dolly zoom vertigem vertigo foco focus automatico 3d")
    put("aurea.3d.toon", "fx_model_toon_desc", [.cena3D])
    put("aurea.repeat.arrange", "fx_copy_arrange_desc", FxVisualTargets + [.cena3D])
    put("aurea.transition.ink_bloom", "fx_ink_bloom_desc", FxVisualTargets + [.cena3D])
    put("aurea.3d.shatter", "fx3d_desc_shatter", FxVisualTargets + [.cena3D], "3d shatter quebrar estilhacar explodir explosao pecas vidro cacos shatter break glass")
    put("aurea.3d.stroke", "fx3d_desc_stroke", FxVisualTargets + [.cena3D], "3d stroke traco linha contorno caminho mascara circulo espiral neon trapcode write on")
    // --- Pacote CC ---
    put("aurea.distort.kaleidoscope", "cc_desc_kaleidoscope", FxVisualTargets + [.cena3D], "cc kaleida caleidoscopio kaleidoscope espelho mirror simetria symmetry mandala flor flower")
    put("aurea.distort.sphere_wrap", "cc_desc_sphere_wrap", FxVisualTargets + [.cena3D], "cc sphere esfera sphere globo globe planeta planet bola ball 3d embrulhar wrap")
    put("aurea.distort.cylinder_wrap", "cc_desc_cylinder_wrap", FxVisualTargets + [.cena3D], "cc cylinder cilindro cylinder tubo tube lata can rolo roll 3d embrulhar wrap")
    put("aurea.distort.twister", "cc_desc_twister", FxVisualTargets + [.cena3D], "cc twister torcer twist fita ribbon girar espiral spiral virar flip")
    put("aurea.distort.flow_pinch", "cc_desc_flow_pinch", FxVisualTargets + [.cena3D], "cc flo motion flow fluxo pinca pinch sugar suck buraco negro black hole liquify liquido")
    put("aurea.distort.griddler", "cc_desc_griddler", FxVisualTargets + [.cena3D], "cc griddler grade grid ladrilhos tiles mosaico mosaic quadrados squares cartoes cards")
    put("aurea.stylize.repeat_tile", "cc_desc_repeat_tile", FxVisualTargets + [.cena3D], "cc repetile repetir repeat ladrilho tile espelhar mirror expandir expand padrao pattern tijolos bricks")
    put("aurea.distort.smear", "cc_desc_smear", FxVisualTargets + [.cena3D], "cc smear borrar smear arrastar drag dedo finger liquify esticar stretch")
    put("aurea.distort.split", "cc_desc_split", FxVisualTargets + [.cena3D], "cc split 2 rasgar split abrir open corte cut fenda slit rachar crack rasgo tear")
    put("aurea.distort.slant", "cc_desc_slant", FxVisualTargets + [.cena3D], "cc slant inclinar slant italico italic cisalhar shear sombra projetada cast shadow")
    put("aurea.stylize.tiler", "cc_desc_tiler", FxVisualTargets + [.cena3D], "cc tiler mosaico tiler copias copies repetir repeat grade grid")
    // 0.4.5 (pedidos de usuários): ladrilhos que se mexem, caixa oca e deslocamento no tempo.
    put("aurea.distort.tile_shift", "fx045d_desc_tile_shift", FxVisualTargets + [.cena3D], "tile shift deslocar ladrilhos mosaico grade blocos alight motion")
    put("aurea.distort.hex_tile_rotate", "fx045d_desc_hex_tile_rotate", FxVisualTargets + [.cena3D], "hexagon tile rotate hexagono colmeia girar celulas alight motion")
    put("aurea.distort.hex_tile_shift", "fx045d_desc_hex_tile_shift", FxVisualTargets + [.cena3D], "hexagon tile shift hexagono colmeia deslocar celulas alight motion")
    put("aurea.distort.hollow_box", "fx045d_desc_hollow_box", FxVisualTargets + [.cena3D], "hollow box caixa oca cubo 3d lados recorte alight motion")
    put("aurea.time.time_displacement", "fx045d_desc_time_displacement", [.video, .preComposicao], "time displacement deslocamento no tempo slit scan mapa luminancia after effects")
    put("aurea.stylize.hex_tile", "cc_desc_hex_tile", FxVisualTargets + [.cena3D], "cc hextile hexagono hexagon colmeia honeycomb ladrilho tile mosaico mosaic")
    put("aurea.blur.vector_blur", "cc_desc_vector_blur", FxVisualTargets + [.cena3D], "cc vector blur desfoque vetorial vector blur pinceladas brush strokes pintura painting")
    put("aurea.light.light_burst", "cc_desc_light_burst", FxVisualTargets + [.cena3D], "cc light burst explosao de luz light burst raios rays brilho glow zoom radial")
    put("aurea.stylize.star_field", "cc_desc_star_field", FxVisualTargets + [.cena3D], "cc star burst estrelas stars campo field pontos dots espaco space warp voar fly")
    put("aurea.color.threshold_rgb", "cc_desc_threshold_rgb", FxVisualTargets + [.cena3D], "cc threshold rgb limiar limite threshold canais channels pop art contraste")
    put("aurea.color.color_offset", "cc_desc_color_offset", FxVisualTargets + [.cena3D], "cc color offset deslocar cor color shift fase phase psicodelico psychedelic matiz hue")
    put("aurea.stylize.scatter", "cc_desc_scatter", FxVisualTargets + [.cena3D], "cc scatterize espalhar scatter spray grao grain dispersar desintegrar poeira dust")
    put("aurea.stylize.blobby", "cc_desc_blobby", FxVisualTargets + [.cena3D], "cc blobbylize bolhas blobs liquido liquid gosma goo derretido melt relevo")
    put("aurea.stylize.glass", "cc_desc_glass", FxVisualTargets + [.cena3D], "cc glass vidro glass relevo emboss refracao refraction bump transparente")
    put("aurea.stylize.kernel", "cc_desc_kernel", FxVisualTargets + [.cena3D], "cc kernel nucleo kernel convolucao convolution matriz matrix nitidez sharpen relevo emboss bordas edges")
    put("aurea.light.spotlight", "cc_desc_spotlight", FxVisualTargets + [.cena3D], "cc spotlight holofote spotlight luz light palco stage cone foco focus lanterna")
    put("aurea.distort.drizzle", "cc_desc_drizzle", FxVisualTargets + [.cena3D], "cc drizzle garoa drizzle chuva rain gotas drops ondas ripples agua water poca puddle")
    put("aurea.transition.jaws", "cc_desc_jaws", FxVisualTargets + [.cena3D], "cc jaws mandibulas jaws dentes teeth transicao transition abrir open serra saw")
    put("aurea.transition.scale_wipe", "cc_desc_scale_wipe", FxVisualTargets + [.cena3D], "cc scale wipe esticar stretch varredura wipe riscos streaks transicao transition")
    put("aurea.transition.radial_scale_wipe", "cc_desc_radial_scale_wipe", FxVisualTargets + [.cena3D], "cc radial scalewipe scale wipe varredura radial radial wipe furo hole escala scale transicao transition")
    put("aurea.transition.burn_film", "cc_desc_burn_film", FxVisualTargets + [.cena3D], "cc burn film queimar burn filme film fogo fire brasa ember transicao transition")
    put("aurea.transition.block_load", "cc_desc_block_load", FxVisualTargets + [.cena3D], "cc block load blocos blocks carregar loading pixel jpeg progressivo progressive transicao transition")
    // --- 0.1.8 BETA 2 (também em camada de ajuste: vale para o que está abaixo) ---
    put("aurea.light.saber", "saber_desc", FxVisualTargets + [.cena3D], "saber sabre lightsaber neon energia energy brilho glow laser eletrico electric fogo fire plasma световой меч неон नियॉन نيون")
    put("aurea.transition.luma_dissolve", "luma_dissolve_desc", FxVisualTargets + [.cena3D], "luma dissolve dissolveluma dissolver luminancia luminance transicao transition fade disolver растворение विलय تلاشي")
    // --- 0.2.5: o vetor primeiro (corte exato do traço); nas outras, varredura ---
    put("aurea.draw.drawing_progress", "drawing_progress_desc", [.vetor, .imagem, .video, .texto, .forma, .preComposicao], "write on progreso del dibujo dibujar trazo прорисовка рисование штрих रेखांकन ड्रॉइंग स्ट्रोक رسم تقدم خط progres gambar goresan menggambar")
    put("aurea.generate.particular", "afx_desc_particular", FxAllTargets, "particulas particles particular emissor emitter neve snow chuva rain fogo fire faiscas sparks fogos fireworks poeira dust bokeh")
    // --- IA: a rede lê a FONTE da camada (foto ou vídeo) ---
    put("aurea.ai.depth_map", "fx_desc_ai_depth_map", [.imagem, .video], "profundidade depth mapa ia ai midas distancia perto longe z matte fundo")
    put("aurea.ai.depth_relief", "fx_desc_depth_relief", [.imagem, .video, .cena3D], "relevo 3d relief profundidade depth malha mesh paralaxe parallax displacement deslocamento ia ai camera")
    put("aurea.ai.volumetric_light", "fx_desc_volumetric_light", [.imagem, .video], "luz volumetrica volumetric light raios god rays feixes shafts nevoa fog poeira dust particulas janela window ia ai profundidade")
    put("aurea.ai.depth_light", "fx_desc_depth_light", [.imagem, .video], "luz 3d light iluminacao relight lanterna flashlight point light escuro dark sombra shadow reflexo specular halo profundidade depth map mir blender ia ai malha mesh 3d lighting")
    put("aurea.color.area_deep_light", "fx_desc_area_deep_light", [.imagem, .video], "area deep light iluminação relight cor profundidade")
    put("aurea.distort.puppet", "fx_desc_puppet", FxAllTargets, "fantoche puppet pino pin marionete rig autorig 2d autoanimacao png personagem deformar")
    put("aurea.rig.face", "fx_desc_face_rig", [.imagem, .video], "rig rosto face live2d anime piscar olho boca falar virar cabeca acenar respirar sobrancelha sorriso personagem 2d")
    put("aurea.rig.deformers", "fx_desc_deformers", FxAllTargets, "deformadores deformer warp live2d rig grade dobrar cabeca virar cabelo balancar respirar pendulo fisica keyform parametro personagem 2d")
    put("aurea.distort.warp_transform_plane", "fx_desc_dst1_warp_transform_plane", FxAllTargets, "transform transformar escala girar cisalhar perspectiva inclinar")
    put("aurea.distort.warp_corner_pin", "fx_desc_dst1_warp_corner_pin", FxAllTargets, "corner pin cantos prender tela outdoor perspectiva")
    put("aurea.distort.warp_polar_disk", "fx_desc_dst1_warp_polar_disk", FxAllTargets, "polar disco circulo enrolar planeta coordenadas")
    put("aurea.distort.warp_vortex_twist", "fx_desc_dst1_warp_vortex_twist", FxAllTargets, "vortex vortice redemoinho torcer girar espiral")
    put("aurea.distort.warp_waves_sine", "fx_desc_dst1_warp_waves_sine", FxAllTargets, "waves ondas ondular agua seno balançar")
    put("aurea.distort.warp_fisheye_lens", "fx_desc_dst1_warp_fisheye_lens", FxAllTargets, "fisheye olho de peixe lente grande angular barril")
    put("aurea.distort.warp_magnify_glass", "fx_desc_dst1_warp_magnify_glass", FxAllTargets, "magnify lupa aumentar lente vidro zoom")
    put("aurea.distort.warp_perspective_plane", "fx_desc_dst1_warp_perspective_plane", FxAllTargets, "perspective perspectiva chao plano infinito horizonte")
    put("aurea.distort.warp_repeat_average", "fx_desc_dst1_warp_repeat_average", FxAllTargets, "repeat repetir copias eco zoom rastro")
    put("aurea.stylize.solarize_fold", "fx_desc_sty1_solarize_fold", FxAllTargets, "solarize solarizar inverter tons psicodelico")
    put("aurea.stylize.bleach_bypass_luma", "fx_desc_sty1_bleach_bypass_luma", FxAllTargets, "bleach bypass filme contraste dessaturar cinema")
    put("aurea.stylize.pseudo_color_hue", "fx_desc_sty1_pseudo_color_hue", FxAllTargets, "pseudo color pseudocor termico arco iris colorir")
    put("aurea.stylize.vignette_ellipse", "fx_desc_sty1_vignette_ellipse", FxAllTargets, "vignette vinheta bordas escurecer cinema foco")
    put("aurea.stylize.mosaic_center", "fx_desc_sty1_mosaic_center", FxAllTargets, "mosaic mosaico pixelar censura blocos pixel")
    put("aurea.stylize.edge_detect_single", "fx_desc_sty2_edge_detect_single", FxAllTargets, "edge detect bordas contorno linhas desenho")
    put("aurea.stylize.kaleido_polar_mirror", "fx_desc_sty2_kaleido_polar_mirror", FxAllTargets, "kaleido caleidoscopio espelho disco mandala")
    put("aurea.transition.wipe_circle_shape", "fx_desc_tr1_wipe_circle_shape", FxAllTargets, "wipe circle cortina circulo iris transicao")
    put("aurea.transition.wipe_rectangle_shape", "fx_desc_tr1_wipe_rectangle_shape", FxAllTargets, "wipe rectangle cortina retangulo caixa transicao")
    put("aurea.transition.wipe_clock_hands", "fx_desc_tr1_wipe_clock_hands", FxAllTargets, "wipe clock cortina relogio radial ponteiro transicao")
    put("aurea.transition.wipe_line_edge", "fx_desc_tr1_wipe_line_edge", FxAllTargets, "wipe line cortina linha reta lateral transicao")
    put("aurea.transition.wipe_wedge_point", "fx_desc_tr1_wipe_wedge_point", FxAllTargets, "wipe wedge cortina cunha seta ponta transicao")
    put("aurea.transition.wipe_double_wedge", "fx_desc_tr1_wipe_double_wedge", FxAllTargets, "wipe double wedge cortina cunha dupla transicao")
    put("aurea.transition.wipe_four_wedges", "fx_desc_tr1_wipe_four_wedges", FxAllTargets, "wipe four wedges cortina quatro cunhas x transicao")
    put("aurea.transition.wipe_star_points", "fx_desc_tr1_wipe_star_points", FxAllTargets, "wipe star cortina estrela pontas transicao")
    put("aurea.transition.wipe_checker_grid", "fx_desc_tr1_wipe_checker_grid", FxAllTargets, "wipe checker cortina xadrez quadrados grade transicao")
    put("aurea.transition.wipe_stripes_band", "fx_desc_tr1_wipe_stripes_band", FxAllTargets, "wipe stripes cortina listras faixas persiana transicao")
    put("aurea.transition.wipe_dots_grid", "fx_desc_tr1_wipe_dots_grid", FxAllTargets, "wipe dots cortina pontos bolinhas grade transicao")
    put("aurea.transition.wipe_rings_band", "fx_desc_tr1_wipe_rings_band", FxAllTargets, "wipe rings cortina aneis circulos alvo transicao")
    put("aurea.transition.wipe_tiles_grid", "fx_desc_tr1_wipe_tiles_grid", FxAllTargets, "wipe tiles cortina ladrilhos hexagonos triangulos losangos transicao")
    put("aurea.transition.wipe_pixelate_blocks", "fx_desc_tr1_wipe_pixelate_blocks", FxAllTargets, "wipe pixelate cortina pixel blocos aleatorio transicao")
    put("aurea.transition.wipe_diffuse_grain", "fx_desc_tr1_wipe_diffuse_grain", FxAllTargets, "wipe diffuse cortina difusa graos pontos aleatorio transicao")
    put("aurea.transition.dissolve_ease", "fx_desc_tr1_dissolve_ease", FxAllTargets, "dissolve dissolver fade cruzado mistura transicao")
    put("aurea.transition.dissolve_luma_pattern", "fx_desc_tr2_dissolve_luma_pattern", FxAllTargets, "dissolve luma brilho padrao surgir transicao")
    put("aurea.transition.dissolve_film_gamma", "fx_desc_tr2_dissolve_film_gamma", FxAllTargets, "dissolve film filme gama luzes transicao")
    put("aurea.transition.dissolve_static_pixels", "fx_desc_tr2_dissolve_static_pixels", FxAllTargets, "dissolve static estatica chuvisco tv pixels transicao")
    put("aurea.transition.dissolve_speckle_noise", "fx_desc_tr2_dissolve_speckle_noise", FxAllTargets, "dissolve speckle salpicos ruido manchas transicao")
    put("aurea.transition.dissolve_diffuse_scatter", "fx_desc_tr2_dissolve_diffuse_scatter", FxAllTargets, "dissolve diffuse difusa espalhar pixels transicao")
    put("aurea.transition.dissolve_blur_cross", "fx_desc_tr2_dissolve_blur_cross", FxAllTargets, "dissolve blur desfoque foco transicao")
    put("aurea.transition.dissolve_waves_warp", "fx_desc_tr2_dissolve_waves_warp", FxAllTargets, "dissolve waves ondas deformar transicao")
    put("aurea.transition.dissolve_vortex_warp", "fx_desc_tr2_dissolve_vortex_warp", FxAllTargets, "dissolve vortex vortice redemoinho giro transicao")
    put("aurea.transition.dissolve_bubble_warp", "fx_desc_tr2_dissolve_bubble_warp", FxAllTargets, "dissolve bubble bolhas deformar transicao")
    put("aurea.transition.dissolve_distort_gradient", "fx_desc_tr2_dissolve_distort_gradient", FxAllTargets, "dissolve distort distorcer relevo transicao")
    put("aurea.transition.dissolve_puddle_rings", "fx_desc_tr2_dissolve_puddle_rings", FxAllTargets, "dissolve puddle poca agua ondas circulares transicao")
    put("aurea.generate.gradient_linear_two", "fx_desc_r1_gradient_linear_two", FxAllTargets, "gradient gradiente degrade linear cores fundo")
    put("aurea.generate.gradient_radial_ellipse", "fx_desc_r1_gradient_radial_ellipse", FxAllTargets, "gradient radial gradiente circular elipse vinheta")
    put("aurea.generate.gradient_multi_point", "fx_desc_r1_gradient_multi_point", FxAllTargets, "gradient multi gradiente pontos cores mesh")
    put("aurea.generate.grid_lines_plane", "fx_desc_r1_grid_lines_plane", FxAllTargets, "grid grade linhas quadriculado perspectiva")
    put("aurea.generate.shape_star_polygon", "fx_desc_r1_shape_star_polygon", FxAllTargets, "shape forma estrela poligono circulo flor")
    put("aurea.transition.swish_pan_slide", "fx_desc_tr3_swish_pan_slide", FxAllTargets, "swish pan deslizar empurrar slide transicao")
    put("aurea.transition.card_flip_spin", "fx_desc_tr3_card_flip_spin", FxAllTargets, "card flip carta virar girar transicao")
    put("aurea.transition.swish_3d_move", "fx_desc_tr3_swish_3d_move", FxAllTargets, "swish 3d zoom movimento aproximar transicao")
    put("aurea.stylize.emboss_relief_light", "fx_desc_s3_emboss_relief_light", FxAllTargets, "emboss relevo luz alto relevo bump")
    put("aurea.stylize.emboss_shiny_relief", "fx_desc_s3_emboss_shiny_relief", FxAllTargets, "emboss shiny relevo brilhante reflexo metal")
    put("aurea.stylize.emboss_distort_relief", "fx_desc_s3_emboss_distort_relief", FxAllTargets, "emboss distort relevo lente deformar")
    put("aurea.stylize.emboss_glass_relief", "fx_desc_s3_emboss_glass_relief", FxAllTargets, "emboss glass relevo vidro cristal arco iris")
    put("aurea.stylize.posterize_levels", "fx_desc_s3_posterize_levels", FxAllTargets, "posterize posterizar degraus cores cartaz")
    put("aurea.stylize.diffuse_scatter", "fx_desc_s3_diffuse_scatter", FxAllTargets, "diffuse difusao espalhar vidro fosco granulado")
    put("aurea.stylize.zfog_linear_depth", "fx_desc_s3_zfog_linear_depth", FxAllTargets, "fog neblina profundidade z depth nevoa")
    put("aurea.stylize.zfog_exponential_depth", "fx_desc_s3_zfog_exponential_depth", FxAllTargets, "fog neblina exponencial profundidade z depth")
    put("aurea.stylize.halftone_dots_mono", "fx_desc_s4_halftone_dots_mono", FxAllTargets, "halftone meio tom pontos retícula quadrinho impressão")
    put("aurea.stylize.halftone_dots_color", "fx_desc_s4_halftone_dots_color", FxAllTargets, "halftone color meio tom colorido cmy pontos pop art")
    put("aurea.stylize.halftone_rings", "fx_desc_s4_halftone_rings", FxAllTargets, "halftone rings meio tom aneis circulos")
    put("aurea.stylize.scan_lines_color", "fx_desc_s4_scan_lines_color", FxAllTargets, "scan lines linhas tv antiga crt varredura")
    put("aurea.stylize.scan_lines_mono", "fx_desc_s4_scan_lines_mono", FxAllTargets, "scan lines mono linhas tv antiga monitor")
    put("aurea.stylize.grain_film_noise", "fx_desc_s4_grain_film_noise", FxAllTargets, "grain grao filme ruido pelicula")
    put("aurea.stylize.grain_static_noise", "fx_desc_s4_grain_static_noise", FxAllTargets, "grain static grao estatico ruido chuvisco")
    put("aurea.composite.original", "fx_desc_composite_original", FxAllTargets, "composite original compor com o original antes dos efeitos mesclar modo opacidade apenas rgb atras na frente")
    put("aurea.composite.layer_blend_modes", "fx_desc_cp_layer_blend_modes", FxAllTargets, "layer blend mesclar modo camada multiplicar tela sobrepor")
    put("aurea.composite.math_ops_layers", "fx_desc_cp_math_ops_layers", FxAllTargets, "math ops matematica somar subtrair camadas")
    put("aurea.composite.matte_ops_edges", "fx_desc_cp_matte_ops_edges", FxAllTargets, "matte ops fosco alfa borda crescer encolher chroma")
    put("aurea.composite.matte_ops_comp", "fx_desc_cp_matte_ops_comp", FxAllTargets, "matte ops comp fosco compor fundo chroma")
    put("aurea.composite.z_comp_depth", "fx_desc_cp_z_comp_depth", FxAllTargets, "z comp profundidade compor depth 3d")
    put("aurea.composite.edge_flash_light", "fx_desc_cp_edge_flash_light", FxAllTargets, "edge flash luz borda vazamento compor")
    put("aurea.time.freeze_frames", "fx_desc_t1_freeze_frames", FxAllTargets, "freeze frame congelar quadro segurar stop motion")
    put("aurea.time.get_frame", "fx_desc_t1_get_frame", FxAllTargets, "get frame pegar quadro velocidade remapear")
    put("aurea.time.jitter_frames", "fx_desc_t1_jitter_frames", FxAllTargets, "jitter frames tremor quadros aleatorio glitch")
    put("aurea.time.reverse_edits", "fx_desc_t1_reverse_edits", FxAllTargets, "reverse edits inverter trechos reverso")
    put("aurea.time.reverse_clip", "fx_desc_t1_reverse_clip", FxAllTargets, "reverse clip inverter clipe reverso de tras para frente")
    put("aurea.time.repair_frames", "fx_desc_t1_repair_frames", FxAllTargets, "repair frames reparar quadros ruins consertar")
    put("aurea.time.cut_to_dissolve", "fx_desc_t1_cut_to_dissolve", FxAllTargets, "cut to dissolve corte dissolucao transicao")
    put("aurea.time.time_average", "fx_desc_t1_time_average", FxAllTargets, "time average media tempo borrao rastro")
    put("aurea.time.time_warp_channels", "fx_desc_t1_time_warp_channels", FxAllTargets, "time warp rgb canais tempo atraso cromatico")
    put("aurea.time.trails_feedback", "fx_desc_t1_trails_feedback", FxAllTargets, "trails rastro eco quadros anteriores")
    put("aurea.time.flicker_light", "fx_desc_t1_flicker_light", FxAllTargets, "flicker cintilar piscar brilho luz")
    put("aurea.time.flicker_remove_level", "fx_desc_t2_flicker_remove_level", FxAllTargets, "flicker remove deflicker tirar cintilacao piscar brilho estabilizar timelapse")
    put("aurea.time.flicker_remove_color", "fx_desc_t2_flicker_remove_color", FxAllTargets, "flicker remove color deflicker cor cintilacao estabilizar")
    put("aurea.time.flicker_remove_matte", "fx_desc_t2_flicker_remove_matte", FxAllTargets, "flicker remove matte deflicker fosco cintilacao")
    put("aurea.time.flicker_remove_matte_color", "fx_desc_t2_flicker_remove_matte_color", FxAllTargets, "flicker remove matte color deflicker fosco cor")
    put("aurea.time.flicker_match_level", "fx_desc_t2_flicker_match_level", FxAllTargets, "flicker match casar piscar luz sincronizar")
    put("aurea.time.flicker_match_color", "fx_desc_t2_flicker_match_color", FxAllTargets, "flicker match color casar piscar cor")
    put("aurea.time.flicker_match_matte", "fx_desc_t2_flicker_match_matte", FxAllTargets, "flicker match matte casar piscar fosco")
    put("aurea.time.flicker_match_matte_color", "fx_desc_t2_flicker_match_matte_color", FxAllTargets, "flicker match matte color casar piscar fosco cor")
    put("aurea.time.motion_detect_frames", "fx_desc_t3_motion_detect_frames", FxAllTargets, "motion detect detectar movimento diferenca quadros")
    put("aurea.light.glow_threshold", "fx_desc_l1_glow_threshold", FxAllTargets, "glow brilho luz halo limiar neon")
    put("aurea.light.glow_noise_spread", "fx_desc_l1_glow_noise_spread", FxAllTargets, "glow noise brilho ruido fumaca neon atmosfera")
    put("aurea.light.glow_darks_spread", "fx_desc_l1_glow_darks_spread", FxAllTargets, "glow darks brilho escuro sombra escurecer")
    put("aurea.light.glow_rings_color", "fx_desc_l2_glow_rings_color", FxAllTargets, "glow rings aneis brilho halo arco cor")
    put("aurea.transition.dissolve_glow_flash", "fx_desc_dg_dissolve_glow_flash", FxAllTargets, "dissolve glow dissolver brilho flash clarao transicao")
    put("aurea.stylize.strip_slide_off", "fx_desc_st_strip_slide_off", FxAllTargets, "strip slide faixas deslizar listras fatias")
    put("aurea.transition.strip_slide_reveal", "fx_desc_st_strip_slide_reveal", FxAllTargets, "strip slide transition faixas deslizar transicao listras")
    put("aurea.transition.flutter_cut_frames", "fx_desc_fc_flutter_cut_frames", FxAllTargets, "flutter cut cortes rapidos piscar flash estrobo transicao")
    put("aurea.transition.wipe_blobs_noise", "fx_desc_wn_wipe_blobs_noise", FxAllTargets, "wipe blobs cortina manchas ruido transicao")
    put("aurea.transition.wipe_clouds_noise", "fx_desc_wn_wipe_clouds_noise", FxAllTargets, "wipe clouds cortina nuvens fumaca transicao")
    put("aurea.transition.wipe_cells_grow", "fx_desc_wn_wipe_cells_grow", FxAllTargets, "wipe cells cortina celulas bolinhas discos transicao")
    put("aurea.transition.wipe_weave_strands", "fx_desc_wn_wipe_weave_strands", FxAllTargets, "wipe weave cortina tramas tecido transicao")
    put("aurea.transition.wipe_pointalize_cells", "fx_desc_wn_wipe_pointalize_cells", FxAllTargets, "wipe pointalize cortina pontilhar celulas mosaico transicao")
    put("aurea.transition.wipe_bubble_front", "fx_desc_wn_wipe_bubble_front", FxAllTargets, "wipe bubble cortina bolhas ondulada transicao")
    put("aurea.generate.clouds_noise", "fx_desc_cl_clouds_noise", FxAllTargets, "clouds nuvens fumaca ruido textura ceu")
    put("aurea.generate.clouds_color_smooth", "fx_desc_cl_clouds_color_smooth", FxAllTargets, "clouds color nuvens coloridas ruido arco iris")
    put("aurea.generate.clouds_mult_color", "fx_desc_cl_clouds_mult_color", FxAllTargets, "clouds mult color nuvens tingidas cor")
    put("aurea.generate.clouds_psyko", "fx_desc_cl_clouds_psyko", FxAllTargets, "clouds psyko nuvens psicodelico bandas cores")
    put("aurea.generate.clouds_vortex", "fx_desc_cl_clouds_vortex", FxAllTargets, "clouds vortex nuvens redemoinho espiral")
    put("aurea.generate.clouds_perspective", "fx_desc_cl_clouds_perspective", FxAllTargets, "clouds perspective nuvens perspectiva ceu chao")
    put("aurea.generate.texture_cells", "fx_desc_tx_texture_cells", FxAllTargets, "texture cells celulas voronoi favo textura")
    put("aurea.generate.texture_spots", "fx_desc_tx_texture_spots", FxAllTargets, "texture spots manchas pontos bolinhas textura")
    put("aurea.generate.texture_ridges", "fx_desc_tx_texture_ridges", FxAllTargets, "texture ridges cristas pedra rocha fractal")
    put("aurea.generate.texture_folded", "fx_desc_tx_texture_folded", FxAllTargets, "texture folded dobras tecido metal liquido")
    put("aurea.generate.texture_flux", "fx_desc_tx_texture_flux", FxAllTargets, "texture flux fluxo fios agua torcido")
    put("aurea.generate.texture_loops", "fx_desc_tx_texture_loops", FxAllTargets, "texture loops lacos linhas curvas nivel")
    put("aurea.generate.texture_plasma", "fx_desc_tx_texture_plasma", FxAllTargets, "texture plasma linhas brilho energia")
    put("aurea.generate.texture_micro", "fx_desc_tx_texture_micro", FxAllTargets, "texture micro filamentos fumaca fina")
    put("aurea.generate.texture_noise_emboss", "fx_desc_tx_texture_noise_emboss", FxAllTargets, "texture noise emboss relevo rocha superficie")
    put("aurea.generate.texture_weave", "fx_desc_tx_texture_weave", FxAllTargets, "texture weave trama tecido fios")
    put("aurea.generate.texture_tiles", "fx_desc_tx_texture_tiles", FxAllTargets, "texture tiles ladrilhos azulejo estrelas hexagono padrao")
    put("aurea.generate.texture_chroma_spiral", "fx_desc_tx_texture_chroma_spiral", FxAllTargets, "texture chroma spiral espiral arco iris raios")
    put("aurea.generate.texture_noise_paint", "fx_desc_tx_texture_noise_paint", FxAllTargets, "texture noise paint pintura pinceladas tinta")
    put("aurea.generate.texture_neurons", "fx_desc_tx_texture_neurons", FxAllTargets, "texture neurons neuronios rede fios brilho")
    put("aurea.generate.caustics", "fx_desc_r6_caustics", FxAllTargets, "caustics causticas agua piscina luz rede")
    put("aurea.generate.laser_beam", "fx_desc_r6_laser_beam", FxAllTargets, "laser beam raio feixe luz sabre")
    put("aurea.stylize.tile_scramble", "fx_desc_s5_tile_scramble", FxAllTargets, "tile scramble embaralhar ladrilhos blocos glitch mosaico")
    put("aurea.stylize.ultra_grain", "fx_desc_s5_ultra_grain", FxAllTargets, "ultra grain grao filme ruido pelicula")
    put("aurea.stylize.etching", "fx_desc_s5_etching", FxAllTargets, "etching gravura linhas hachura nota dinheiro")
    put("aurea.stylize.sketch", "fx_desc_s5_sketch", FxAllTargets, "sketch esboco desenho lapis contorno")
    put("aurea.distort.distort_lens", "fx_desc_d2_distort_lens", FxAllTargets, "distort distorcer lente refracao vidro deformar")
    put("aurea.distort.distort_chroma", "fx_desc_d2_distort_chroma", FxAllTargets, "distort chroma distorcer cromatico arco iris lente")
    put("aurea.distort.distort_rgb", "fx_desc_d2_distort_rgb", FxAllTargets, "distort rgb distorcer canais separar cores lente")
    put("aurea.distort.warp_bubble", "fx_desc_d2_warp_bubble", FxAllTargets, "warp bubble bolhas ondular deformar agua")
    put("aurea.distort.warp_bubble2", "fx_desc_d2_warp_bubble2", FxAllTargets, "warp bubble 2 bolhas duplas ondular deformar")
    put("aurea.light.spot_light", "fx_desc_l3_spot_light", FxAllTargets, "spot light refletor holofote luz cone palco")
    put("aurea.light.drop_shadow", "fx_desc_l3_drop_shadow", FxAllTargets, "drop shadow sombra projetada texto")
    put("aurea.transition.wipe_flux_noise", "fx_desc_wn2_wipe_flux_noise", FxAllTargets, "wipe flux cortina fluxo bolhas ruido transicao")
    put("aurea.transition.wipe_plasma_noise", "fx_desc_wn2_wipe_plasma_noise", FxAllTargets, "wipe plasma cortina camadas ruido transicao")
    put("aurea.stylize.cartoon", "fx_desc_s6_cartoon", FxAllTargets, "cartoon desenho animado contorno quadrinhos")
    put("aurea.stylize.roman_tile", "fx_desc_s6_roman_tile", FxAllTargets, "roman tile mosaico romano azulejo pastilha")
    put("aurea.stylize.crosshatch", "fx_desc_s6_crosshatch", FxAllTargets, "crosshatch hachura caneta desenho rabisco")
    put("aurea.stylize.auto_paint", "fx_desc_s7_auto_paint", FxAllTargets, "auto paint pintura pincel oleo van gogh quadro")
    put("aurea.stylize.cartoon_paint", "fx_desc_s7_cartoon_paint", FxAllTargets, "cartoon paint desenho pintado contorno pincel")
    put("aurea.light.flashbulbs", "fx_desc_s7_flashbulbs", FxAllTargets, "flashbulbs flash camera paparazzi estadio")
    put("aurea.distort.parallax_strips", "fx_desc_ps_parallax_strips", FxAllTargets, "parallax strips faixas vidro glitch deslocar")
    put("aurea.light.edge_rays", "fx_desc_er_edge_rays", FxAllTargets, "edge rays raios bordas luz feixe god rays")
    put("aurea.light.streaks", "fx_desc_er_streaks", FxAllTargets, "streaks rastros luz zoom exposicao longa")
    put("aurea.transition.dissolve_edge_rays", "fx_desc_dis_edge_rays", FxAllTargets, "dissolve edge rays dissolver raios luz transicao")
    put("aurea.transition.dissolve_flashbulbs", "fx_desc_dis_flashbulbs", FxAllTargets, "dissolve flashbulbs dissolver flash camera transicao")
    put("aurea.transition.dissolve_auto_paint", "fx_desc_dis_auto_paint", FxAllTargets, "dissolve auto paint dissolver pintura pincel transicao")
    put("aurea.transition.dissolve_tiles", "fx_desc_dis_tiles", FxAllTargets, "dissolve tiles dissolver ladrilhos blocos embaralhar transicao")
    put("aurea.transition.dissolve_shake", "fx_desc_d3_shake", FxAllTargets, "dissolve shake dissolver tremer camera transicao")
    put("aurea.transition.dissolve_defocus", "fx_desc_d3_defocus", FxAllTargets, "dissolve defocus dissolver desfocar lente transicao")
    put("aurea.color.ocio_transform", "fx_desc_oc_ocio_transform", FxAllTargets, "ocio color space espaco de cor aces rec709 rec2020 linear log cineon conversao")
    put("aurea.generate.night_sky", "fx_desc_r7_night_sky", FxAllTargets, "night sky ceu noturno estrelas noite constelacao")
    put("aurea.generate.dust_particles", "fx_desc_r7_dust_particles", FxAllTargets, "dust poeira particulas flutuando ar")
    put("aurea.light.light_leak_elements", "fx_desc_ll_light_leak_elements", FxAllTargets, "light leak vazamento luz filme analogico vintage")
    put("aurea.generate.aurora_curtain", "fx_desc_au_aurora_curtain", FxAllTargets, "aurora boreal luz norte ceu noturno faixa")
    put("aurea.generate.zap_bolts", "fx_desc_zp_zap_bolts", FxAllTargets, "raio eletrico relampago trovao energia zap")
    put("aurea.transition.dissolve_zap", "fx_desc_dz_dissolve_zap", FxAllTargets, "dissolve zap dissolver raio eletrico relampago transicao")
    put("aurea.generate.bokeh_lights", "fx_desc_bk_bokeh_lights", FxAllTargets, "bokeh luzes desfocadas lente bolhas de luz brilho")
    put("aurea.generate.sparkles", "fx_desc_sk_sparkles", FxAllTargets, "faiscas brilho estrelas cintilar glitter raios sparkles")
    put("aurea.generate.sparkles_color", "fx_desc_skc_sparkles_color", FxAllTargets, "faiscas coloridas brilho estrelas cintilar glitter raios cores sparkles color")
    put("aurea.color.auto_levels", "fx_desc_tp_auto_levels", FxAllTargets, "auto levels niveis automaticos correcao rapida contraste")
    put("aurea.color.auto_contrast", "fx_desc_tp_auto_contrast", FxAllTargets, "auto contrast contraste automatico correcao")
    put("aurea.color.auto_color", "fx_desc_tp_auto_color", FxAllTargets, "auto color cor automatica balanco branco neutro correcao")
    put("aurea.color.equalize", "fx_desc_tp_equalize", FxAllTargets, "equalize equalizar histograma tons contraste")
    put("aurea.color.shadow_highlight", "fx_desc_tp_shadow_highlight", FxAllTargets, "shadow highlight sombras realces recuperar contraluz escuro claro hdr")
    put("aurea.color.tone_balance", "fx_desc_tp_tone_balance", FxAllTargets, "color balance equilibrio de cor sombras meios tons realces teal orange")
    put("aurea.key.spill_advanced", "fx_desc_tp_spill_advanced", FxAllTargets, "spill suppressor vazamento verde azul chroma key tela verde fundo")
    put("aurea.blur.compound", "fx_desc_tp_compound_blur", FxAllTargets, "compound blur desfoque composto mapa profundidade foco camada")
    put("aurea.restore.dust_scratches", "fx_desc_tp_dust_scratches", FxAllTargets, "dust scratches poeira riscos ruido limpar restaurar filme")
    put("aurea.generate.radio_waves", "fx_desc_tp_radio_waves", FxAllTargets, "radio waves ondas circulos pulso sonar sinal estrela explosao")
    put("aurea.light.contour_lights", "fx_desc_tp_contour_lights", FxAllTargets, "vegas contorno luz correndo neon letreiro luminoso borda animada")
    put("aurea.generate.scribble", "fx_desc_tp_scribble", FxAllTargets, "scribble rabisco desenho mao lapis giz preencher tremido")
    put("aurea.generate.write_on", "fx_desc_tp_write_on", FxAllTargets, "write on escrever pincel assinatura caligrafia revelar traco")
    put("aurea.generate.path_stroke", "fx_desc_tp_path_stroke", FxAllTargets, "stroke traco caminho mascara linha desenhar revelar")
    put("aurea.distort.curl_flow", "fx_desc_tp_curl_flow", FxAllTargets, "curl noise fluxo redemoinho fumaca tinta liquido derreter turbulencia")
    // --- 0.4.5: pedidos de usuários (mesma tabela no Android, EffectCatalogMeta.kt) ---
    put("aurea.distort.water_reflection", "fx045_desc_water_reflection", [.imagem, .video, .texto, .vetor, .forma, .preComposicao, .cena3D],
        "reflejo agua отражение вода प्रतिबिंब पानी انعكاس ماء pantulan air")
    put("aurea.light.light_wrap", "fx045_desc_light_wrap", [.imagem, .video, .texto, .vetor, .forma, .preComposicao, .cena3D],
        "envoltura de luz световое обтекание लाइट रैप التفاف الضوء bungkus cahaya")
    put("aurea.color.looks", "fx045_desc_looks", FxAllTargets,
        "looks de cine кинолуки सिनेमैटिक लुक्स مظاهر سينمائية look sinematik")
    put("aurea.transition.ballpoint", "fx045_desc_ballpoint", [.imagem, .video, .texto, .vetor, .forma, .preComposicao, .cena3D],
        "boligrafo garabato шариковая ручка बॉलपॉइंट पेन قلم حبر جاف pulpen coretan")
    put("aurea.transition.dust", "fx045_desc_dust", [.imagem, .video, .texto, .vetor, .forma, .preComposicao, .cena3D],
        "polvo viento пыль ветер धूल हवा غبار رياح debu angin")
    // Funções do AUREA (13/11/2026): as funções da camada que abrem pelo navegador.
    put(FxEffectTool.animation.key, "fn_tool_animation_desc", FxAllTargets, FxEffectTool.animation.keywords)
    put(FxEffectTool.tracking.key, "fn_tool_tracking_desc", [.video], FxEffectTool.tracking.keywords)
    put(FxEffectTool.preciseCut.key, "fn_tool_precise_cut_desc", [.video], FxEffectTool.preciseCut.keywords)
    put(FxEffectTool.puppet.key, "fn_tool_puppet_desc", [.imagem], FxEffectTool.puppet.keywords)
    put(FxEffectTool.rigMocap.key, "fn_tool_rig_desc", [.cena3D], FxEffectTool.rigMocap.keywords)
    put(FxEffectTool.shapeOperators.key, "fn_tool_operators_desc", [.vetor], FxEffectTool.shapeOperators.keywords)
    put(FxEffectTool.layer3D.key, "fn_tool_layer3d_desc", FxAllTargets, FxEffectTool.layer3D.keywords)
    put(FxEffectTool.layerOptions.key, "fn_tool_layer_options_desc", FxAllTargets, FxEffectTool.layerOptions.keywords)
    put(FxEffectTool.textLayout.key, "fn_text_layout_desc", [.texto], FxEffectTool.textLayout.keywords)
    put(FxEffectTool.depthScene.key, "depth_scene_intro", [.imagem, .video, .cena3D], FxEffectTool.depthScene.keywords)
    put(FxEffectTool.live2d.key, "l2d_desc", [.imagem], FxEffectTool.live2d.keywords)
    put(FxEffectTool.bones.key, "bones2d_desc", [.imagem, .texto, .forma, .vetor, .preComposicao], FxEffectTool.bones.keywords)
    return out
}()

/// A descrição de gente. Efeito sem ficha não fica mudo: diz o que ele é (a
/// frase leva a CATEGORIA, que é rótulo traduzido).
func fxEffectDescription(_ typeId: UInt32, _ category: String) -> String {
    if let key = FxMetaTable[typeId]?.description { return AureaText.t(key) }
    // Plugin (0.3.0): a descrição do plugin.json, no idioma do app.
    if let text = FxPluginTexts.description(typeId, FxPluginTexts.appTag), !text.isEmpty { return text }
    return AureaText.t("effect_default_description", fxEffectCategoryLabel(category))
}

/// Onde ele funciona. Fora da tabela, em todo lugar (é o que o motor faz).
func fxEffectTargets(_ typeId: UInt32) -> [FxTarget] { FxMetaTable[typeId]?.targets ?? FxAllTargets }

/// A linha curta de compatibilidade: "Vídeo, imagem e pré-composição".
func fxEffectCompatibilityLine(_ typeId: UInt32) -> String {
    let targets = fxEffectTargets(typeId)
    if targets.count == FxAllTargets.count { return AureaText.t("effect_any_layer") }
    return targets.map(\.label).joined(separator: ", ")
}

/// A classe vem do catálogo do core, como no Android.
func fxEffectCost(_ effectClass: UInt32) -> Int {
    switch effectClass {
    case 1, 2: return 2
    case 3: return 3
    case 4: return 4
    default: return 1
    }
}

/// A linha de custo do cartão: "Desfoque · pesado para o celular".
func fxEffectCostLine(_ category: String, _ cost: Int) -> String {
    let label = fxEffectCategoryLabel(category)
    return cost > 1 ? AureaText.t("effect_cost_heavy", label) : label
}

// =============================================================================
// O navegador: filtro, ordenação e índice de busca
// =============================================================================

/// O que o seletor de categoria mostra.
enum FxEffectFilter: Equatable {
    case all
    case recent
    case favorite
    case category(String)
}

/// Categorias do catálogo, na ordem do navegador.
func fxEffectCategories(_ catalog: [EffectCatalogItem]) -> [String] {
    let names = Array(Set(catalog.map(\.category)))
    return names.sorted { a, b in
        let ra = fxEffectCategoryOrder.firstIndex(of: a) ?? fxEffectCategoryOrder.count
        let rb = fxEffectCategoryOrder.firstIndex(of: b) ?? fxEffectCategoryOrder.count
        if ra != rb { return ra < rb }
        return a.lowercased() < b.lowercased()
    }
}

/// Os efeitos agrupados por categoria, na ordem das fichas e por nome humano.
/// A ordenação NÃO pode depender do idioma.
func fxArrangeCatalog(_ catalog: [EffectCatalogItem], _ categories: [String]) -> [EffectCatalogItem] {
    catalog.sorted { a, b in
        let ca = categories.firstIndex(of: a.category) ?? categories.count
        let cb = categories.firstIndex(of: b.category) ?? categories.count
        if ca != cb { return ca < cb }
        let ra = fxEffectNameRank(a.typeId), rb = fxEffectNameRank(b.typeId)
        if ra != rb { return ra < rb }
        return a.name < b.name
    }
}

/// O texto indexado pela busca: nome humano, nome do motor, categoria,
/// sinônimos do painel e a descrição.
func fxCatalogHaystack(_ catalog: [EffectCatalogItem]) -> [UInt32: String] {
    var out: [UInt32: String] = [:]
    for entry in catalog {
        let text = [
            fxEffectDisplayName(entry.typeId, entry.name),
            (FxTableById[entry.typeId]?.name).map { AureaText.t($0) } ?? "",
            entry.name,
            entry.category,
            FxTableById[entry.typeId]?.keywords ?? "",
            FxMetaTable[entry.typeId]?.keywords ?? "",
            fxEffectDescription(entry.typeId, entry.category),
            fxTileSearchTerms(entry.typeId),
        ].joined(separator: " ")
        out[entry.typeId] = fxNormalizeSearch(text)
    }
    return out
}

/// Os efeitos que passam pelo filtro e pela busca, na ordem de exibição.
/// Busca vazia = o filtro manda; busca cheia = a busca manda (em todo o
/// catálogo).
func fxFilterCatalog(_ catalog: [EffectCatalogItem],
                     _ sorted: [EffectCatalogItem],
                     _ haystack: [UInt32: String],
                     _ query: String,
                     _ filter: FxEffectFilter,
                     _ recents: [UInt32],
                     _ favorites: Set<UInt32>) -> [EffectCatalogItem] {
    let q = fxNormalizeSearch(query)
    if !q.isEmpty {
        let terms = q.split(separator: " ").map(String.init).filter { !$0.isEmpty }
        return sorted.filter { entry in
            let hay = haystack[entry.typeId] ?? ""
            return terms.allSatisfy { hay.contains($0) }
        }
    }
    switch filter {
    case .all:
        return sorted
    case .recent:
        return recents.compactMap { id in catalog.first { $0.typeId == id } }
    case .favorite:
        return sorted.filter { favorites.contains($0.typeId) }
    case .category(let name):
        return sorted.filter { $0.category == name }
    }
}

// =============================================================================
// Preferências do catálogo (favoritos e recentes) — do APARELHO, não do
// projeto, como no Android: o mesmo efeito é favorito em qualquer projeto.
// =============================================================================

final class FxEffectPrefs: ObservableObject {
    static let recentMax = 12
    /// "Prévias de efeitos" (Ajustes; padrão ligado). Desligado, os cartões
    /// mostram só a cartela com o ícone da categoria e nada é renderizado.
    /// Lido pelas views com @AppStorage (mesma semântica do EffectPrefs.kt).
    static let previewsEnabledKey = "aurea.efeitos.previas"
    private let favoritesKey = "aurea.efeitos.favoritos"
    private let recentsKey = "aurea.efeitos.recentes"

    @Published private(set) var favorites: Set<UInt32>
    @Published private(set) var recents: [UInt32]

    init() {
        let stored = UserDefaults.standard.stringArray(forKey: "aurea.efeitos.favoritos") ?? []
        favorites = Set(stored.compactMap { UInt32($0) })
        let recent = UserDefaults.standard.string(forKey: "aurea.efeitos.recentes") ?? ""
        recents = recent.split(separator: ",").compactMap { UInt32($0) }
    }

    func isFavorite(_ typeId: UInt32) -> Bool { favorites.contains(typeId) }

    @discardableResult
    func toggleFavorite(_ typeId: UInt32) -> Bool {
        let on = !favorites.contains(typeId)
        if on { favorites.insert(typeId) } else { favorites.remove(typeId) }
        UserDefaults.standard.set(favorites.map(String.init), forKey: favoritesKey)
        return on
    }

    func addRecent(_ typeId: UInt32) {
        recents = ([typeId] + recents.filter { $0 != typeId }).prefix(Self.recentMax).map { $0 }
        UserDefaults.standard.set(recents.map(String.init).joined(separator: ","), forKey: recentsKey)
    }

    func clearRecents() {
        recents = []
        UserDefaults.standard.removeObject(forKey: recentsKey)
    }
}

// MARK: - Texto que o motor publica no efeito, no idioma do app

/// Unidades que o motor escreve em português; "%", "px", "Hz", "°"... ficam como estão.
private let FxUnitKeys: [String: String] = ["quadros": "fxu_frames", "px/quadro": "fxu_px_per_frame", "oitavas": "fxu_octaves", "voltas": "fxu_turns"]

/// Rótulos do motor que a tabela gerada ainda não alcança (`tools/i18n_effect_catalog.py`).
private let FxLabelFallback: [String: String] = ["Disposição": "fxf_arrangement", "Altura": "fxf_height", "Raio do núcleo": "fxf_core_radius", "Força do núcleo": "fxf_core_strength", "Força do halo": "fxf_halo_strength", "Halo em tela": "fxf_halo_screen", "Exposição": "fxf_exposure", "Traços": "fxf_strokes", "Altura máxima": "fxf_max_height", "Espaçamento": "fxf_spacing", "Pino (posição)": "fxf_pin_position"]

/// Rótulo, opções e unidade de um parâmetro no idioma do app, pela IDENTIDADE
/// (typeId + índice → tabela gerada `EffectI18nTable`). Sem entrada, o texto do motor.
func fxLocalizedParam(_ typeId: UInt32, index: Int, label: String, unit: String, options: [String]) -> (label: String, unit: String, options: [String]) {
    let entry = EffectI18nTable.entries["\(fxColorParamSpecType(typeId))#\(index)"]
    let localizedUnit = FxUnitKeys[unit].map { AureaText.t($0) } ?? unit
    // Plugin (0.3.0): rótulo e opções do plugin.json, no idioma do app.
    if let decl = FxPluginTexts.param(typeId, index) {
        let tag = FxPluginTexts.appTag
        let pluginOptions = decl.options.count == options.count ? zip(decl.options, options).map { FxPluginTexts.pick($0.0, tag) ?? $0.1 } : options
        return (FxPluginTexts.pick(decl.labels, tag) ?? label, localizedUnit, pluginOptions)
    }
    guard let entry else { return (FxLabelFallback[label].map { AureaText.t($0) } ?? label, localizedUnit, options) }
    // Opções só pela identidade completa: se o motor mudou a lista, fica a dele.
    let localizedOptions = entry.options.count == options.count ? entry.options.map { AureaText.t($0) } : options
    return (AureaText.t(entry.label), localizedUnit, localizedOptions)
}

/// Título da seção do painel pela identidade (efeito + ordinal); sem entrada, o do motor.
func fxLocalizedSection(_ typeId: UInt32, ordinal: Int, sectionId: String, label: String) -> String {
    guard ordinal > 0 else { return label }
    let specType = fxColorParamSpecType(typeId)
    if specType != typeId, sectionId == "window" { return AureaText.t("grade_window") }
    guard let key = EffectI18nTable.sections["\(specType)#\(ordinal)"] else { return label }
    return AureaText.t(key)
}

/// Dica (ⓘ) do parâmetro pela identidade (efeito + índice); sem entrada, a do motor.
func fxLocalizedTip(_ typeId: UInt32, index: Int, tip: String) -> String {
    guard !tip.isEmpty, let key = EffectI18nTable.tips["\(fxColorParamSpecType(typeId))#\(index)"] else { return tip }
    return AureaText.t(key)
}

/// A ficha de um parâmetro do catálogo (`effectSpecs`) com rótulo, opções e unidade traduzidos.
func fxLocalizedSpec(_ typeId: UInt32, _ spec: [String: Any]) -> [String: Any] {
    let index = (spec["index"] as? NSNumber)?.intValue ?? -1
    let text = fxLocalizedParam(typeId, index: index, label: spec["label"] as? String ?? "", unit: spec["unit"] as? String ?? "",
                                options: spec["enumLabels"] as? [String] ?? [])
    var out = spec
    out["label"] = text.label
    out["unit"] = text.unit
    out["enumLabels"] = text.options
    return out
}

// MARK: - Plugins de efeito (0.3.0, PluginTexts.kt)
// O motor publica o nome e os parâmetros de cada plugin em pt-BR no catálogo, e
// os textos de TODOS os idiomas do plugin.json em `pluginsJSON`. Escolha: a
// etiqueta exata, o idioma, "*" (todos), inglês, pt-BR e o primeiro que houver.

struct FxPluginParam {
    let id: String
    let labels: [String: String]
    let options: [[String: String]]
}

struct FxPluginInfo: Identifiable {
    let id: String
    let version: String
    let author: String
    let kind: String
    let effectTypeId: UInt32
    let names: [String: String]
    let descriptions: [String: String]
    let ok: Bool
    let error: String
    let testRenderMs: Double
    let params: [FxPluginParam]
    /// 0.3.1: "kind": "shader3d" (câmera da cena e camadas ligadas).
    var scene3d: Bool = false
}

enum FxPluginTexts {
    static func isAudio(_ type: UInt32) -> Bool { byType[type]?.kind == "audio" }
    private(set) static var plugins: [FxPluginInfo] = []
    private static var byType: [UInt32: FxPluginInfo] = [:]
    /// O idioma do app, na etiqueta do plugin.json ("pt-BR", "en", …).
    static var appTag: String { AureaText.language.resolved.rawValue }

    static func update(_ json: String) {
        let rows = (try? JSONSerialization.jsonObject(with: Data(json.utf8))) as? [[String: Any]] ?? []
        func texts(_ value: Any?) -> [String: String] { (value as? [String: Any] ?? [:]).compactMapValues { $0 as? String } }
        plugins = rows.map { o in
            FxPluginInfo(
                id: o["id"] as? String ?? "", version: o["version"] as? String ?? "", author: o["author"] as? String ?? "",
                kind: o["kind"] as? String ?? "", effectTypeId: UInt32(truncatingIfNeeded: (o["effectTypeId"] as? NSNumber)?.int64Value ?? 0),
                names: texts(o["name"]), descriptions: texts(o["description"]), ok: (o["ok"] as? NSNumber)?.boolValue ?? false,
                error: o["error"] as? String ?? "", testRenderMs: (o["testRenderMs"] as? NSNumber)?.doubleValue ?? 0,
                params: (o["params"] as? [[String: Any]] ?? []).map { q in
                    FxPluginParam(id: q["id"] as? String ?? "", labels: texts(q["label"]),
                                  options: (q["options"] as? [Any] ?? []).map { texts($0) })
                },
                scene3d: (o["scene3d"] as? NSNumber)?.boolValue ?? false)
        }
        byType = Dictionary(plugins.map { ($0.effectTypeId, $0) }, uniquingKeysWith: { _, last in last })
    }

    static func pick(_ texts: [String: String], _ tag: String) -> String? {
        guard !texts.isEmpty else { return nil }
        let lang = tag.split(separator: "-").first.map(String.init)?.lowercased() ?? tag
        if let exact = texts[tag] ?? texts.first(where: { $0.key.caseInsensitiveCompare(tag) == .orderedSame })?.value { return exact }
        if let same = texts.first(where: { ($0.key.split(separator: "-").first.map(String.init)?.lowercased() ?? "") == lang })?.value { return same }
        return texts["*"] ?? texts["en"] ?? texts["pt-BR"] ?? texts.sorted { $0.key < $1.key }.first?.value
    }

    static func name(_ typeId: UInt32, _ tag: String) -> String? { byType[typeId].flatMap { pick($0.names, tag) } }
    static func description(_ typeId: UInt32, _ tag: String) -> String? { byType[typeId].flatMap { pick($0.descriptions, tag) } }
    static func param(_ typeId: UInt32, _ index: Int) -> FxPluginParam? {
        guard let p = byType[typeId], index >= 0, index < p.params.count else { return nil }
        return p.params[index]
    }
}

// =============================================================================
// Omega efeitos (área 07): a CONTA dos controles da referência — slider com
// zonas de encaixe, régua de riscos (1 risco = 1 passo, arremesso, encaixe),
// alturas das linhas, casas pelo passo, voltas de ângulo, a regra de abrir o
// efeito novo, os tempos do guia e o trackball da orientação. Espelho EXATO do
// `FxParamMath` do ParamRowMath.kt (mesmos nomes, mesma conta; arredondamento
// "metade para o par", como o `kotlin.math.round`). Os mesmos casos do
// `FxParamMathTest` rodam em `verify/check_effects_omega.py` (swiftc no macOS).
// =============================================================================
enum FxParamMath {
    /// Alturas das linhas (pt). 1.0.8 visual minimalista: mais compactas para sobrar
    /// espaço (eram 60 / 66 / 46 / 48). O slider virou régua: a linha dele tem a
    /// altura da régua. Par do `ParamRowMath.kt`.
    static let ROW_SLIDER: CGFloat = 52
    static let ROW_RULER: CGFloat = 52
    static let ROW_SMALL: CGFloat = 40
    static let ROW_SECTION: CGFloat = 42
    static let ROW_LIST: CGFloat = 44
    /// Folga entre itens da lista e padding da sobreposição (pt).
    static let LIST_GAP: CGFloat = 6.5
    /// Rótulo e caixa de valor (pt; eram 80 / 62); margem 3 em volta do rótulo.
    static let LABEL_W: CGFloat = 74
    static let VALUE_W: CGFloat = 56
    static let LABEL_MARGIN: CGFloat = 3
    /// Régua: risco a cada 5,5 pt, maior a cada 5 riscos.
    static let TICK_SPACING: CGFloat = 5.5
    static let MAJOR_EVERY = 5
    /// Faixa de cada borda da régua (fração da largura) onde os riscos somem.
    static let RULER_FADE_EDGE: CGFloat = 0.22
    /// Slider-régua: a faixa inteira cabe em até ~120 riscos.
    static let SLIDER_RULER_TICKS = 120
    /// Arremesso acima de 300 pt/s.
    static let FLING_MIN_PX_S: CGFloat = 300
    /// 1.0.8: régua e slider só tomam o dedo depois do touch slop INTEIRO e com
    /// o movimento claramente de lado (par do ParamRowMath.kt).
    static let RULER_SLOP_FRACTION: CGFloat = 1
    /// Slider: 10 pt de pista em cada encaixe.
    static let SLIDER_SLOP_FRACTION: CGFloat = 1
    /// O lateral tem de passar 1,5× o vertical para o controle tomar o gesto.
    static let HORIZONTAL_DOMINANCE: CGFloat = 1.5
    static let SLIDER_SNAP_DP: CGFloat = 10
    /// Abrir/fechar os controles e a seta da seção (ms).
    static let OPEN_MS = 200
    static let SECTION_ARROW_MS = 300
    /// iOS: o touch slop (o `scaledTouchSlop` do Android, ~8 dp).
    static let TOUCH_SLOP: CGFloat = 8

    /// Esmaecimento dos riscos da régua em `x` (largura `width`): 1 no miolo e
    /// cai suave (smoothstep) até 0 nos `RULER_FADE_EDGE` de cada borda.
    static func rulerFade(x: CGFloat, width: CGFloat) -> CGFloat {
        guard width > 0, x.isFinite else { return 0 }
        let edge = width * RULER_FADE_EDGE
        let d = Swift.min(x, width - x)
        if d <= 0 { return 0 }
        if d >= edge { return 1 }
        let t = d / edge
        return t * t * (3 - 2 * t)
    }

    /// Passo por risco do slider que virou régua (faixa fechada): o `step` do
    /// parâmetro, mas nunca menor que o "redondo" (1, 2 ou 5 × 10ⁿ) que põe a faixa
    /// inteira em ~`SLIDER_RULER_TICKS` riscos; continua múltiplo de `step`.
    /// Ex.: 0–100 % com passo 1 → 1; 0–1 sem passo → 0,01; −180..180 → 5.
    static func sliderRulerStep(min: Float, max: Float, step: Float) -> Float {
        let span = abs(Double(max) - Double(min))
        let base = step > 0 && step.isFinite ? Double(step) : 0
        guard span > 0, span.isFinite else { return base > 0 ? Float(base) : 1 }
        let need = span / Double(SLIDER_RULER_TICKS)
        let p = pow(10, floor(log10(need)))
        let nice = [1.0, 2.0, 5.0, 10.0].map { $0 * p }.first { $0 >= need * (1 - 1e-9) } ?? 10 * p
        if base <= 0 { return Float(nice) }
        if base >= nice { return Float(base) }
        return Float(base * ceil(nice / base - 1e-9))
    }

    /// Altura da linha pelo controle do motor (`ParamControl`).
    static func rowHeight(_ control: Int, _ type: Int) -> CGFloat {
        switch control {
        case FxParamControl.slider: return ROW_SLIDER
        case FxParamControl.ruler, FxParamControl.point, FxParamControl.xyz, FxParamControl.orientation: return ROW_RULER
        case FxParamControl.hueDisc: return 150
        default:
            return type == fxParamFloat || type == fxParamInt || type == fxParamAngle ? ROW_RULER : ROW_SMALL
        }
    }

    /// O controle que a linha usa: o do motor; linha antiga (0) num número cai na
    /// régua, num ponto em Point/Xyz.
    static func controlFor(_ control: Int, _ type: Int) -> Int {
        if control != FxParamControl.auto { return control }
        if type == fxParamPoint2D { return FxParamControl.point }
        if type == fxParamPoint3D { return FxParamControl.xyz }
        if type == fxParamFloat || type == fxParamInt || type == fxParamAngle { return FxParamControl.ruler }
        return FxParamControl.auto
    }

    // --- Slider ---------------------------------------------------------------

    /// Encaixes dentro da faixa, ordenados e sem repetição.
    private static func snapsIn(_ min: Float, _ max: Float, _ snaps: [Float]) -> [Float] {
        var out: [Float] = []
        for s in snaps where s.isFinite && s > min && s < max && !out.contains(s) { out.append(s) }
        return out.sorted()
    }

    /// Valor na posição `x` (pt) de um trilho de `width` pt: cada encaixe ganha
    /// `snapPx` de pista onde o valor fica parado; fora deles, linear, preso e
    /// quantizado em `step` (0 = contínuo). Absoluto: o valor vai para o dedo.
    static func sliderValueAt(x: Float, width: Float, min: Float, max: Float, step: Float, snaps: [Float], snapPx: Float) -> Float {
        if !(max > min) || !(width > 0) { return min }
        let inner = snapsIn(min, max, snaps)
        let zone: Float = snapPx.isFinite && snapPx > 0 ? snapPx : 0
        let usable = Swift.max(width - zone * Float(inner.count), 1)
        let range = max - min
        let pos = Swift.min(Swift.max(x, 0), width)
        // Pistas: antes do encaixe k (a partir de 0) já passaram k zonas.
        var passed = 0
        for (k, s) in inner.enumerated() {
            let start = (s - min) / range * usable + zone * Float(k)
            if pos < start { break }
            if pos <= start + zone { return s }
            passed = k + 1
        }
        let raw = min + Swift.min(Swift.max((pos - zone * Float(passed)) / usable, 0), 1) * range
        let q = step > 0 && step.isFinite ? min + ((raw - min) / step).rounded(.toNearestOrEven) * step : raw
        return Swift.min(Swift.max(q, min), max)
    }

    /// O inverso: onde (pt) o polegar fica para `value` (no meio da pista do encaixe).
    static func sliderX(value: Float, width: Float, min: Float, max: Float, snaps: [Float], snapPx: Float) -> Float {
        if !(max > min) || !(width > 0) { return 0 }
        let inner = snapsIn(min, max, snaps)
        let zone: Float = snapPx.isFinite && snapPx > 0 ? snapPx : 0
        let usable = Swift.max(width - zone * Float(inner.count), 1)
        let v = Swift.min(Swift.max(value, min), max)
        let before = inner.filter { $0 < v }.count
        let onSnap = inner.firstIndex(of: v) != nil
        let base = (v - min) / (max - min) * usable + zone * Float(before)
        return onSnap ? base + zone / 2 : base
    }

    // --- Régua ---------------------------------------------------------------

    /// Valor depois de andar `scrolledPx` (dedo para a esquerda = positivo): 1 risco = 1 `step`.
    static func rulerValueAfter(start: Float, scrolledPx: Float, spacingPx: Float, step: Float) -> Float {
        if !(spacingPx > 0) || !step.isFinite || step <= 0 { return start }
        return start + scrolledPx / spacingPx * step
    }

    /// Encaixa no risco mais próximo (múltiplos de `step`).
    static func snapToTick(_ value: Float, step: Float) -> Float {
        if !(step > 0) || !step.isFinite || !value.isFinite { return value }
        return (value / step).rounded(.toNearestOrEven) * step
    }

    /// Prende na faixa da régua (faixa invertida ou NaN: devolve o valor).
    static func limitRange(_ value: Float, min: Float, max: Float) -> Float {
        if min.isNaN || max.isNaN { return value }
        return Swift.min(Swift.max(value, Swift.min(min, max)), Swift.max(min, max))
    }

    /// UI v2 (teste): o passo de `from` para `to` ENCOSTOU no limite da faixa (`lo` ou `hi`),
    /// vindo de dentro dela. Vibra uma vez; empurrar mais contra o limite não vibra de novo.
    static func reachedLimit(from: Float, to: Float, lo: Float, hi: Float) -> Bool {
        if from == to || !to.isFinite { return false }
        return (lo.isFinite && to == lo && from > lo) || (hi.isFinite && to == hi && from < hi)
    }

    /// O passo de `from` para `to` cruzou (ou chegou a) um risco de encaixe? Vibra uma vez.
    static func crossedSnap(from: Float, to: Float, snaps: [Float]) -> Bool {
        if from == to { return false }
        let lo = Swift.min(from, to)
        let hi = Swift.max(from, to)
        return snaps.contains { $0.isFinite && $0 != from && $0 >= lo && $0 <= hi }
    }

    // --- Formato --------------------------------------------------------------

    /// Casas pelo passo (regra da referência): < 0,00009 → 5 … < 0,9 → 1; senão 0.
    static func decimalsForStep(_ step: Float) -> Int {
        let s = abs(step)
        if !s.isFinite || s == 0 { return 2 }
        if s < 0.00009 { return 5 }
        if s < 0.0009 { return 4 }
        if s < 0.009 { return 3 }
        if s < 0.09 { return 2 }
        if s < 0.9 { return 1 }
        return 0
    }

    /// Ângulo além de ±360°: as voltas inteiras vão para a linha auxiliar ("N× +")
    /// e o valor mostra o resto. Dentro de ±360°: sem auxiliar (0 voltas).
    static func angleTurns(_ degrees: Float) -> (turns: Int, rest: Float) {
        if !degrees.isFinite || abs(degrees) <= 360 { return (0, degrees) }
        let turns = Int(degrees / 360)
        return (turns, degrees - Float(turns) * 360)
    }

    // --- Lista -----------------------------------------------------------------

    /// O efeito recém-adicionado abre os controles sozinho? Só quando a camada
    /// NÃO tinha efeito nenhum antes de adicionar (referência: `autoSelectEffect`).
    static func opensAfterAdd(previousCount: Int, addedCount: Int) -> Bool { previousCount == 0 && addedCount > 0 }

    // --- Guia "deslize para ajustar" -------------------------------------------

    /// Tempos do guia (ms): entra, espera, sai.
    enum Guide {
        case short, medium, long
        var fadeIn: Int {
            switch self {
            case .short: return 100
            case .medium: return 100
            case .long: return 300
            }
        }
        var hold: Int {
            switch self {
            case .short: return 500
            case .medium: return 900
            case .long: return 1800
            }
        }
        var fadeOut: Int {
            switch self {
            case .short: return 900
            case .medium: return 1400
            case .long: return 2000
            }
        }
        var total: Int { fadeIn + hold + fadeOut }

        /// Alfa do guia `t` ms depois de aparecer.
        func alphaAt(_ t: Int64) -> Float {
            if t < 0 { return 0 }
            if t < Int64(fadeIn) { return Float(t) / Float(fadeIn) }
            if t < Int64(fadeIn + hold) { return 1 }
            if t < Int64(total) { return 1 - Float(t - Int64(fadeIn + hold)) / Float(fadeOut) }
            return 0
        }
    }

    // --- Trackball da orientação (α inclinação em X, β guinada em Y, γ rolagem em Z) ---

    /// Gira a orientação (graus) pelo arrasto de (x0,y0) a (x1,y1), normalizados em
    /// [−1, 1] (centro do preview = 0, y para baixo). Trackball clássico: os dois
    /// pontos sobem para a esfera unitária e a rotação entre eles compõe com a
    /// atual. `invert` troca a ordem do produto (referência). Devolve α, β, γ.
    static func trackball(alpha: Float, beta: Float, gamma: Float, x0: Float, y0: Float, x1: Float, y1: Float,
                          invert: Bool = false) -> [Float] {
        func sphere(_ x: Float, _ y: Float) -> [Double] {
            let px = Double(x)
            let py = -Double(y)
            let d = px * px + py * py
            if d <= 1 { return [px, py, (1 - d).squareRoot()] }
            let n = d.squareRoot()
            return [px / n, py / n, 0]
        }
        let a = sphere(x0, y0)
        let b = sphere(x1, y1)
        let ax = a[1] * b[2] - a[2] * b[1]
        let ay = a[2] * b[0] - a[0] * b[2]
        let az = a[0] * b[1] - a[1] * b[0]
        let dot = Swift.min(Swift.max(a[0] * b[0] + a[1] * b[1] + a[2] * b[2], -1), 1)
        let len = (ax * ax + ay * ay + az * az).squareRoot()
        if len < 1e-9 { return [alpha, beta, gamma] }
        let half = acos(dot) / 2
        let s = sin(half) / len
        let drag: [Double] = [cos(half), ax * s, ay * s, az * s]   // w, x, y, z
        let cur = eulerToQuat(Double(alpha), Double(beta), Double(gamma))
        let q = invert ? quatMul(cur, drag) : quatMul(drag, cur)
        let e = quatToEuler(q)
        return [Float(e[0]), Float(e[1]), Float(e[2])]
    }

    /// Ordem X (α) → Y (β) → Z (γ), graus → quatérnio (w, x, y, z).
    static func eulerToQuat(_ alpha: Double, _ beta: Double, _ gamma: Double) -> [Double] {
        let r = Double.pi / 180
        let cx = cos(alpha * r / 2), sx = sin(alpha * r / 2)
        let cy = cos(beta * r / 2), sy = sin(beta * r / 2)
        let cz = cos(gamma * r / 2), sz = sin(gamma * r / 2)
        // q = qz · qy · qx (aplica X, depois Y, depois Z)
        let w = cz * cy * cx + sz * sy * sx
        let x = cz * cy * sx - sz * sy * cx
        let y = cz * sy * cx + sz * cy * sx
        let z = sz * cy * cx - cz * sy * sx
        return [w, x, y, z]
    }

    /// O inverso de `eulerToQuat` (graus).
    static func quatToEuler(_ q: [Double]) -> [Double] {
        let w = q[0], x = q[1], y = q[2], z = q[3]
        let d = 180 / Double.pi
        let sinp = Swift.min(Swift.max(2 * (w * y - z * x), -1), 1)
        let alpha = atan2(2 * (w * x + y * z), 1 - 2 * (x * x + y * y)) * d
        let beta = asin(sinp) * d
        let gamma = atan2(2 * (w * z + x * y), 1 - 2 * (y * y + z * z)) * d
        return [alpha, beta, gamma]
    }

    private static func quatMul(_ a: [Double], _ b: [Double]) -> [Double] {
        let w = a[0] * b[0] - a[1] * b[1] - a[2] * b[2] - a[3] * b[3]
        let x = a[0] * b[1] + a[1] * b[0] + a[2] * b[3] - a[3] * b[2]
        let y = a[0] * b[2] - a[1] * b[3] + a[2] * b[0] + a[3] * b[1]
        let z = a[0] * b[3] + a[1] * b[2] - a[2] * b[1] + a[3] * b[0]
        return [w, x, y, z]
    }
}

/// Omega efeitos (P0-2): o efeito aparece na lista de Efeitos? As decorações de
/// Borda e sombra (`role` ≠ 0, área 05) ficam fora. O modelo já as separa em
/// `decorations`; o filtro fica aqui para a regra ter um nome só.
func fxShownInEffectList(_ e: EffectItem) -> Bool { !e.isDecoration }

/// Omega efeitos (P0-4): passo de reserva quando a linha não traz `step` (ponte
/// antiga): Int e ângulo = 1; Float = faixa/200 arredondado para 1·10ⁿ, 2·10ⁿ
/// ou 5·10ⁿ (a regra `resolve_step` do motor).
func fxFallbackStep(type: Int, min: Float, max: Float) -> Float {
    if type == fxParamInt || type == fxParamAngle { return 1 }
    let range = Double(max - min)
    guard range.isFinite, range > 0 else { return 0.01 }
    let raw = range / 200
    let power = pow(10, floor(log10(raw)))
    let mantissa = raw / power
    let nice: Double = mantissa < 1.5 ? 1 : mantissa < 3.5 ? 2 : mantissa < 7.5 ? 5 : 10
    return Float(nice * power)
}

/// O passo por risco da linha, na unidade do MOTOR (o `step` do motor ou a reserva).
func fxParamStep(_ param: EffectParamItem) -> Float {
    param.step > 0 && param.step.isFinite ? param.step
        : fxFallbackStep(type: Int(param.type), min: param.minValue, max: param.maxValue)
}

/// Omega efeitos (P2-3): a exibição com as casas pelo PASSO quando o efeito o
/// declarou (`rowFlags` bit 2) e a tabela humana não fixa as casas; sem o bit,
/// a regra de sempre (casas pela faixa). Igual no Android.
func fxParamDisplay(_ typeId: UInt32, _ s: FxParamSlot, step: Float, rowFlags: UInt32) -> FxParamDisplay {
    var d = fxParamDisplay(typeId, s)
    let fixed = FxTableById[typeId]?.params[s.index]?.decimals != nil
    if rowFlags & 4 != 0 && !fixed && step.isFinite && step > 0 {
        d.decimals = FxParamMath.decimalsForStep(step * d.scale)
    }
    return d
}

/// Plugin de efeito instalado (0.3.0)? O selo da lista mostra a peça.
func fxIsPluginEffect(_ typeId: UInt32) -> Bool { FxPluginTexts.plugins.contains { $0.effectTypeId == typeId } }
