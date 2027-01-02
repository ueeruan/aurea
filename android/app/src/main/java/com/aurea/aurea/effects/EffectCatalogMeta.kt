package com.aurea.aurea.effects

import com.aurea.aurea.editor.panels.effectDisplayName
import com.aurea.aurea.editor.panels.effectNameRank
import com.aurea.aurea.editor.panels.effectSearchText
import com.aurea.aurea.editor.panels.effectTypeId
import com.aurea.aurea.editor.panels.normalizeSearch
import com.aurea.aurea.engine.EffectCatalogEntry
import com.aurea.aurea.engine.ParamType
import com.aurea.aurea.ui.theme.CupertinoGlyph
import androidx.annotation.StringRes
import androidx.compose.runtime.Composable
import androidx.compose.runtime.remember
import androidx.compose.ui.res.stringResource
import com.aurea.aurea.R

// =============================================================================
//  O QUE O MOTOR NÃO CONTA SOBRE UM EFEITO (Fase 7.3 §12, §62, §68).
//
//  O motor publica key, nome, categoria e classe. O navegador precisa de mais:
//  a descrição curta de gente, a compatibilidade e o custo relativo. Tudo isso
//  é chaveado pelo `typeId` (FNV-1a da chave estável), então trocar o nome do
//  efeito no motor não quebra nada disto.
//
//  Efeito fora das tabelas cai na regra padrão — nunca fica sem descrição nem
//  sem compatibilidade.
// =============================================================================

/** Ordem das categorias no navegador; o que o motor inventar entra no fim, em ordem alfabética. */
val EffectCategoryOrder = listOf(
    "Distorcer",
    "Glitch",
    "Estilizar",
    "Desenho",
    "Cor",
    "Luz",
    "Desfoque",
    "Ruído",
    "Nitidez",
    "Tempo",
    "Transição",
    "Recorte",
    "Gerar",
    "Áudio",
    "Utilitário",
    "Controles de expressão",
)

/** Custo relativo derivado da classe do efeito: o que o usuário sente na prévia. */
fun effectCost(effectClass: Int): Int = when (effectClass) {
    1 -> 2      // Neighborhood: precisa da vizinhança
    2 -> 2      // Domain: quebra a fusão
    3 -> 3      // Temporal: guarda quadros
    4 -> 4      // Global: varre o quadro inteiro
    else -> 1   // PerPixel: funde com os vizinhos
}

/**
 * Onde o efeito funciona (Fase 7.3 §62).
 *
 * [label] é ID de recurso: o rótulo muda de idioma, o NOME do enum não — é ele
 * que está no código e que casa com a tabela de cada efeito.
 */
enum class EffectTarget(@StringRes val label: Int) {
    Imagem(R.string.target_image),
    Video(R.string.target_video),
    Texto(R.string.target_text),
    Vetor(R.string.target_vector),
    Forma(R.string.target_shape),
    Cena3D(R.string.target_3d),
    PreComposicao(R.string.target_precomp),
    Ajuste(R.string.target_adjust),
    /** Camada com som (vídeo com trilha ou áudio): os efeitos de SOM. */
    Audio(R.string.target_audio),
}

/**
 * Onde cada efeito funciona. O motor aplica em qualquer camada que vire
 * textura — o que muda é só o que faz SENTIDO: um recorte por croma num texto
 * não tem o que recortar, um efeito de tempo não tem o que remapear.
 *
 * O padrão (efeito fora da tabela) é a lista inteira: prometer menos do que o
 * motor entrega seria esconder recurso que funciona.
 */
private val AllTargets = EffectTarget.entries.toList()

/**
 * Onde os efeitos de som valem: o que tem trilha (e a pré-comp, que mixa as
 * dela). Declarada ANTES da tabela: propriedades de topo iniciam na ordem do
 * arquivo.
 */
private val SoundTargets = listOf(EffectTarget.Audio, EffectTarget.Video, EffectTarget.PreComposicao)

private val Table: Map<Int, EffectMeta> = buildMap {
    fun put(key: String, meta: EffectMeta) = put(effectTypeId(key), meta)
    val visual = AllTargets.filter { it != EffectTarget.Audio }
    put("aurea.3d.replicator", EffectMeta(R.string.fx_model_repeat_desc, listOf(EffectTarget.Cena3D)))
    put("aurea.3d.toon", EffectMeta(R.string.fx_model_toon_desc, listOf(EffectTarget.Cena3D)))
    put("aurea.repeat.arrange", EffectMeta(R.string.fx_copy_arrange_desc, visual))
    put("aurea.transition.ink_bloom", EffectMeta(R.string.fx_ink_bloom_desc, visual))
    put("aurea.transition.radial_wipe_reference", EffectMeta(R.string.fx_ref_radial_wipe_desc,
        listOf(EffectTarget.Imagem, EffectTarget.Video, EffectTarget.Texto, EffectTarget.Vetor,
            EffectTarget.Forma, EffectTarget.PreComposicao, EffectTarget.Ajuste)))

    put("aurea.transform", EffectMeta(R.string.fx_desc_transform, AllTargets))
    put("aurea.color.exposure", EffectMeta(R.string.fx_desc_color_exposure, AllTargets))
    put("aurea.color.brightness_contrast", EffectMeta(R.string.fx_desc_color_brightness_contrast, AllTargets))
    put("aurea.color.saturation", EffectMeta(R.string.fx_desc_color_saturation, AllTargets))
    put("aurea.color.tint", EffectMeta(R.string.fx_desc_color_tint, AllTargets))
    put("aurea.color.threshold", EffectMeta(R.string.fx_desc_color_threshold, AllTargets))
    put("aurea.color.soft_rgb_threshold", EffectMeta(R.string.fx_desc_soft_rgb_threshold, AllTargets))
    put("aurea.color.solarize", EffectMeta(R.string.fx_desc_solarize, AllTargets))
    put("aurea.color.posterize", EffectMeta(R.string.fx_desc_color_posterize, AllTargets))
    put("aurea.color.palettize", EffectMeta(R.string.fx_desc_color_palettize, AllTargets))
    put("aurea.light.glow_scan", EffectMeta(R.string.fx_desc_light_glow_scan, AllTargets))
    put("aurea.time.low_fps", EffectMeta(R.string.fx_desc_time_low_fps, AllTargets, "low fps stop motion travado quadros choppy tremido"))
    put("aurea.color.matrix", EffectMeta(R.string.fx_desc_color_matrix, AllTargets))
    put("aurea.color.levels", EffectMeta(R.string.fx_desc_color_levels, AllTargets))
    put("aurea.color.curves", EffectMeta(R.string.fx_desc_color_curves, AllTargets))
    put("aurea.blur.gaussian", EffectMeta(R.string.fx_desc_blur_gaussian, AllTargets))
    put("aurea.blur.sharpen", EffectMeta(R.string.fx_desc_blur_sharpen, AllTargets))
    put("aurea.blur.sharpen_reference", EffectMeta(R.string.fx_desc_blur_sharpen, AllTargets))
    put("aurea.blur.fast_blur_reference", EffectMeta(R.string.fx_desc_blur_gaussian, AllTargets))
    put("aurea.stylize.drop_shadow_reference", EffectMeta(R.string.fx_desc_stylize_drop_shadow, AllTargets,
        "drop shadow sombra projetada distancia suavidade"))
    // AE reference batch C.
    put("aurea.generate.extrude_reference", EffectMeta(R.string.refc_extrude_desc,
        listOf(EffectTarget.Texto, EffectTarget.Forma, EffectTarget.Vetor, EffectTarget.Imagem, EffectTarget.Video, EffectTarget.PreComposicao),
        "extrude extrusao vetor texto forma mascara 3d"))
    put("aurea.ai.depth_field_reference", EffectMeta(R.string.refc_depth_field_desc,
        listOf(EffectTarget.Imagem, EffectTarget.Video, EffectTarget.PreComposicao), "depth of field profundidade de campo desfoque foco"))
    put("aurea.distort.smear_mask_reference", EffectMeta(R.string.refc_smear_desc, AllTargets, "smear mancha mascara esticar"))
    put("aurea.glitch.glitchify_reference", EffectMeta(R.string.fx_desc_glitch_glitchify, AllTargets))
    put("aurea.stylize.find_edges_reference", EffectMeta(R.string.fx_desc_stylize_find_edges, AllTargets))
    put("aurea.distort.wave_warp_reference", EffectMeta(R.string.fx_desc_distort_wave_warp, AllTargets))
    put("aurea.distort.turbulent_displace_reference", EffectMeta(R.string.fx_desc_distort_turbulence, AllTargets))
    put("aurea.transition.block_dissolve_reference", EffectMeta(R.string.fx_ref_block_desc, AllTargets))
    put("aurea.light.glow", EffectMeta(R.string.fx_desc_light_glow, AllTargets))
    put(
        "aurea.stylize.motion_tile",
        EffectMeta(
            R.string.fx_desc_stylize_motion_tile,
            listOf(EffectTarget.Imagem, EffectTarget.Video, EffectTarget.Texto, EffectTarget.Vetor, EffectTarget.Forma, EffectTarget.PreComposicao, EffectTarget.Ajuste),
        ),
    )
    put("aurea.key.luma", EffectMeta(R.string.fx_desc_key_luma, listOf(EffectTarget.Imagem, EffectTarget.Video, EffectTarget.PreComposicao)))
    put("aurea.key.chroma", EffectMeta(R.string.fx_desc_key_chroma, listOf(EffectTarget.Imagem, EffectTarget.Video, EffectTarget.PreComposicao)))
    put("aurea.key.background_remove", EffectMeta(R.string.bg_remove_fx_desc, listOf(EffectTarget.Imagem, EffectTarget.Video)))
    put("aurea.time.echo", EffectMeta(R.string.fx_desc_time_echo, AllTargets))
    // --- Fase 7.3: o pacote novo ---------------------------------------------
    put("aurea.color.invert", EffectMeta(R.string.fx_desc_color_invert, AllTargets))
    put("aurea.color.colorama", EffectMeta(R.string.fx_desc_color_colorama, AllTargets))
    put("aurea.blur.unsharp", EffectMeta(R.string.fx_desc_blur_unsharp, AllTargets))
    put("aurea.blur.median", EffectMeta(R.string.fx_desc_median_filter, AllTargets))
    put("aurea.blur.lens", EffectMeta(
        R.string.fx_desc_blur_lens,
        AllTargets,
    ))
    put("aurea.light.deep_glow", EffectMeta(R.string.fx_desc_light_deep_glow, AllTargets))
    put("aurea.light.rays", EffectMeta(R.string.fx_desc_light_rays, AllTargets))
    put("aurea.light.sweep", EffectMeta(R.string.fx_desc_light_sweep, AllTargets))
    put(
        "aurea.distort.shake",
        EffectMeta(
            R.string.fx_desc_distort_shake,
            listOf(EffectTarget.Imagem, EffectTarget.Video, EffectTarget.Texto, EffectTarget.Vetor, EffectTarget.Forma, EffectTarget.PreComposicao, EffectTarget.Ajuste),
        ),
    )
    put("aurea.distort.turbulence", EffectMeta(R.string.fx_desc_distort_turbulence, AllTargets))
    put("aurea.distort.wave_warp", EffectMeta(R.string.fx_desc_distort_wave_warp, AllTargets))
    put("aurea.distort.warp", EffectMeta(R.string.fx_desc_distort_warp, AllTargets))
    put("aurea.distort.ripple_dissolve", EffectMeta(R.string.fx_desc_distort_ripple_dissolve, AllTargets))
    put("aurea.stylize.scanlines", EffectMeta(R.string.fx_desc_stylize_scanlines, AllTargets))
    put("aurea.stylize.psyko_blobs", EffectMeta(R.string.psyko_blobs_desc, AllTargets))
    put("aurea.stylize.psyko_stripes", EffectMeta(R.string.psyko_stripes_desc, AllTargets))
    put("aurea.stylize.grain", EffectMeta(R.string.fx_desc_stylize_grain, AllTargets))
    put("aurea.stylize.halftone", EffectMeta(R.string.fx_desc_stylize_halftone, AllTargets))
    put("aurea.stylize.minimax", EffectMeta(R.string.fx_desc_stylize_minimax, AllTargets))
    put("aurea.stylize.omino_diffusion", EffectMeta(R.string.fx_desc_omino_diffusion, AllTargets))
    put("aurea.stylize.pixel_sort", EffectMeta(R.string.fx030_desc_pixel_sort, AllTargets))
    put("aurea.stylize.film_damage", EffectMeta(R.string.fx_desc_stylize_film_damage, AllTargets))
    put("aurea.stylize.jpeg_damage", EffectMeta(R.string.fx_desc_stylize_jpeg_damage, AllTargets))
    put("aurea.stylize.holomatrix", EffectMeta(R.string.fx_desc_stylize_holomatrix, AllTargets))
    put("aurea.glitch.glitchify", EffectMeta(R.string.fx_desc_glitch_glitchify, AllTargets))
    put("aurea.glitch.vhs", EffectMeta(R.string.fx_desc_glitch_vhs, AllTargets))
    put("aurea.glitch.uni_vhs", EffectMeta(R.string.fx_desc_glitch_uni_vhs, AllTargets))
    put("aurea.glitch.signal", EffectMeta(R.string.fx_desc_glitch_signal, AllTargets))
    put("aurea.glitch.cross", EffectMeta(R.string.fx_desc_glitch_cross, AllTargets))
    put("aurea.time.posterize", EffectMeta(
        R.string.fx_desc_time_posterize,
        listOf(EffectTarget.Video, EffectTarget.PreComposicao, EffectTarget.Imagem, EffectTarget.Ajuste),
        "stop motion quadros taxa travada",
    ))
    put("aurea.transition.card_wipe_reference", EffectMeta(R.string.fx_ref_card_wipe_desc, AllTargets,
        "card wipe cartoes cartas virar flip transicao 3d after effects"))
    put("aurea.distort.bend_arc", EffectMeta(R.string.fx27_desc_bend, AllTargets))
    put("aurea.stylize.liquid_lens", EffectMeta(R.string.fxlg_desc, visual.filter { it != EffectTarget.Cena3D }, "liquid glass vidro liquido lente refracao glassmorphism capsula ajuste transparente"))
    put("aurea.3d.card_dance_reference", EffectMeta(R.string.fx_ref_card_dance_desc, AllTargets,
        "card dance cartoes cartas gradiente 3d grade after effects"))
    put("aurea.time.posterize_reference", EffectMeta(
        R.string.fx_desc_time_posterize,
        listOf(EffectTarget.Video, EffectTarget.PreComposicao, EffectTarget.Imagem, EffectTarget.Ajuste),
        "stop motion quadros taxa travada after effects",
    ))
    put("aurea.time.optical_retime", EffectMeta(
        R.string.fx_desc_time_optical_retime,
        listOf(EffectTarget.Video),
        "retime optico twixtor camera lenta slow motion slowmo optical flow quadros inventados interpolacao duplicados repetidos camara lenta",
    ))
    // Aprimorar (0.3.0): vídeo, pré-composição e camada de ajuste usam os quadros vizinhos; foto, só o quadro.
    put("aurea.enhance.video", EffectMeta(R.string.fx030e_desc,
        listOf(EffectTarget.Video, EffectTarget.PreComposicao, EffectTarget.Ajuste, EffectTarget.Imagem),
        "aprimorar topaz restaurar ruido compressao nitidez grao"))
    // Copiar fundo (0.3.0): camada 2D comum vira janela. Na camada de ajuste e no 3D ele é neutro.
    put("aurea.utility.copy_background", EffectMeta(R.string.fx030k_desc,
        listOf(EffectTarget.Forma, EffectTarget.Vetor, EffectTarget.Imagem, EffectTarget.Video,
               EffectTarget.Texto, EffectTarget.PreComposicao),
        "copiar fundo janela ajustar parte do video forma mascara camada de ajuste"))
    put("aurea.time.vector_motion_blur", EffectMeta(
        R.string.fx_desc_time_vector_motion_blur,
        listOf(EffectTarget.Video),
        "motion blur por vetores rsmb reelsmart desfoque de movimento vetores borrao",
    ))
    put("aurea.time.warp_rgb", EffectMeta(
        R.string.fx_desc_time_warp_rgb,
        listOf(EffectTarget.Video, EffectTarget.PreComposicao, EffectTarget.Imagem),
        "rgb no tempo canais separados atraso de cor",
    ))
    put("aurea.time.random_edits", EffectMeta(
        R.string.fx027_desc_random_edits,
        listOf(EffectTarget.Video, EffectTarget.PreComposicao),
        "edicoes aleatorias random edits cortes embaralhar jump cut",
    ))
    put("aurea.color.grade", EffectMeta(R.string.fx030_desc_color_grade, AllTargets,
        "correcao de cor color grade grading lumetri resolve log lut rodas hsl curvas"))
    put("aurea.color.studio_grade", EffectMeta(R.string.fx_studio_grade_desc, AllTargets,
        "estudio cor color studio colorista grade correcao grading balanço white balance wheels rodas curvas curves hsl exposição"))
    put("aurea.color.studio_look", EffectMeta(R.string.fx_studio_look_desc, AllTargets,
        "estudio cor look looks studio cc preset ffx after effects magic bullet film cinema lut color"))
    put("aurea.time.wide_time", EffectMeta(
        R.string.fx030_desc_wide_time,
        AllTargets,
        "wide time cc tempo amplo rastro eco borrao quadros frente tras trail",
    ))
    put("aurea.time.slice", EffectMeta(
        R.string.fx_desc_time_slice,
        listOf(EffectTarget.Video, EffectTarget.PreComposicao),
        "timeslice fatias faixas tempo slit scan helice",
    ))
    put("aurea.time.motion_detect", EffectMeta(
        R.string.fx_desc_time_motion_detect,
        listOf(EffectTarget.Video),
        "detectar movimento diferenca quadro anterior",
    ))
    put("aurea.stylize.crt_emulator", EffectMeta(R.string.fx_desc_stylize_crt_emulator, AllTargets, "crt tv tubo retro varredura fosforo"))
    put("aurea.glitch.dissolve_shake", EffectMeta(R.string.fx_desc_glitch_dissolve_shake, AllTargets, "tremor dissolver fragmentos quebrar"))
    put("aurea.glitch.datamosh", EffectMeta(R.string.fx_desc_glitch_datamosh, AllTargets, "datamosh compressao blocos arrastar derreter codec"))
    val temporalGlitchTargets = listOf(EffectTarget.Video, EffectTarget.PreComposicao, EffectTarget.Ajuste)
    put("aurea.glitch.aurea_mosh", EffectMeta(R.string.fx_desc_aurea_mosh, temporalGlitchTargets,
        "motion mosh datamosh video feedback fluxo movimento rastro distorcao rgb"))
    put("aurea.stylize.pixel_galatic", EffectMeta(R.string.fx_desc_pixel_galatic, temporalGlitchTargets,
        "pixel galactic glitch feedback mosaic pixel blocos mosaico deriva rastro rgb"))
    // 1.1.5: vinte efeitos de estilo.
    put("aurea.color.dog_vision", EffectMeta(R.string.fx_desc_s115_dog_vision, AllTargets, "dogvision dog vision cachorro cao visao animal daltonismo dois canais cores"))
    put("aurea.color.vintage_2strip", EffectMeta(R.string.fx_desc_s115_vintage_2strip, AllTargets, "vintagecolor2strip vintage color 2 strip duas tiras technicolor filme antigo retro vermelho ciano"))
    put("aurea.color.vintage_3strip", EffectMeta(R.string.fx_desc_s115_vintage_3strip, AllTargets, "vintagecolor3strip vintage color 3 strip tres tiras technicolor filme classico hollywood retro saturado"))
    put("aurea.color.zebrafy", EffectMeta(R.string.fx_desc_s115_zebrafy, AllTargets, "zebrafy zebra listras faixas brilho contorno topografico psicodelico"))
    put("aurea.color.zebrafy_color", EffectMeta(R.string.fx_desc_s115_zebrafy_color, AllTargets, "zebrafycolor zebrafy color zebra colorido listras faixas rgb arco iris psicodelico"))
    put("aurea.stylize.band_pass", EffectMeta(R.string.fx_desc_s115_band_pass, AllTargets, "bandpass band pass passa banda detalhe textura relevo cinza frequencia"))
    put("aurea.light.glow_orthicon", EffectMeta(R.string.fx_desc_s115_glow_orthicon, AllTargets, "gloworthicon glow orthicon halo escuro tv antiga televisao retro preto brilho"))
    put("aurea.stylize.edge_colorize", EffectMeta(R.string.fx_desc_s115_edge_colorize, AllTargets, "edgecolorize edge colorize bordas coloridas contorno neon quatro cores direcao"))
    put("aurea.stylize.edges_in_direction", EffectMeta(R.string.fx_desc_s115_edges_in_direction, AllTargets, "edgesindirection edges in direction bordas direcao luz contorno relevo"))
    put("aurea.stylize.edge_detect_double", EffectMeta(R.string.fx_desc_s115_edge_detect_double, AllTargets, "edgedetectdouble edge detect double bordas duplas contorno duplo linhas neon"))
    put("aurea.distort.flys_eye_rect", EffectMeta(R.string.fx_desc_s115_flys_eye_rect, AllTargets, "flyseyerect flys eye rect olho de mosca quadrados multidao repetir grade mosaico"))
    put("aurea.distort.flys_eye_hex", EffectMeta(R.string.fx_desc_s115_flys_eye_hex, AllTargets, "flyseyehex flys eye hex olho de mosca hexagono colmeia repetir grade mosaico"))
    put("aurea.distort.flys_eye_circles", EffectMeta(R.string.fx_desc_s115_flys_eye_circles, AllTargets, "flyseyecircles flys eye circles olho de mosca circulos bolhas lentes repetir grade"))
    put("aurea.distort.kaleido_radial", EffectMeta(R.string.fx_desc_s115_kaleido_radial, AllTargets, "kaleidoradial kaleido radial caleidoscopio fatias espelho mandala simetria"))
    put("aurea.distort.stretch_frame_edges", EffectMeta(R.string.fx_desc_s115_stretch_frame_edges, AllTargets, "stretchframeedges stretch frame edges esticar laterais tela larga widescreen formato"))
    put("aurea.distort.warp_waves2", EffectMeta(R.string.fx_desc_s115_warp_waves2, AllTargets, "warpwaves2 warp waves 2 ondas duas ondulacao agua bandeira distorcer"))
    put("aurea.distort.warp_puddle", EffectMeta(R.string.fx_desc_s115_warp_puddle, AllTargets, "warppuddle warp puddle poca agua gota circulos ondulacao ripple"))
    put("aurea.distort.warp_puff", EffectMeta(R.string.fx_desc_s115_warp_puff, AllTargets, "warppuff warp puff inchar inflar bordas derreter estilizar"))
    put("aurea.distort.warp_chroma", EffectMeta(R.string.fx_desc_s115_warp_chroma, AllTargets, "warpchroma warp chroma aberracao cromatica rgb prisma arco iris zoom rastro"))
    put("aurea.blur.distort_blur", EffectMeta(R.string.fx_desc_s115_distort_blur, AllTargets, "distortblur distort blur desfoque direcional lente vidro textura derreter"))
    // Ajustes de cor: treze efeitos (Monochrome a ShowBadColors).
    put("aurea.color.weighted_mono", EffectMeta(R.string.fx_desc_adj_weighted_mono, AllTargets, "monochrome mono preto e branco pb cinza peso canais vermelho verde azul"))
    put("aurea.color.gamma_rgb", EffectMeta(R.string.fx_desc_adj_gamma_rgb, AllTargets, "gamma gama rgb canais claros escuros contraste correcao"))
    put("aurea.color.tint_lights_darks", EffectMeta(R.string.fx_desc_adj_tint_lights_darks, AllTargets, "tint tingir colorir claros escuros duas cores luzes sombras"))
    put("aurea.color.invert_luma_chroma", EffectMeta(R.string.fx_desc_adj_invert_luma_chroma, AllTargets, "invert inverter negativo luma croma brilho cores canais alfa"))
    put("aurea.color.duotone_soft", EffectMeta(R.string.fx_desc_adj_duotone_soft, AllTargets, "duotone duo tone duas cores bicolor gradiente brilho suave"))
    put("aurea.color.tritone", EffectMeta(R.string.fx_desc_adj_tritone, AllTargets, "tritone tri tone tres cores gradiente brilho"))
    put("aurea.color.quadtone_soft", EffectMeta(R.string.fx_desc_adj_quadtone_soft, AllTargets, "quadtone quad tone quatro cores gradiente brilho"))
    put("aurea.color.threshold_soft", EffectMeta(R.string.fx_desc_adj_threshold_soft, AllTargets, "threshold limiar alto contraste preto e branco corte suave canais"))
    put("aurea.light.hotspots_threshold", EffectMeta(R.string.fx_desc_adj_hotspots_threshold, AllTargets, "hotspots hot spots pontos claros luzes brilho limiar destaque"))
    put("aurea.color.hue_sat_bright", EffectMeta(R.string.fx_desc_adj_hue_sat_bright, AllTargets, "huesatbright hue sat bright matiz saturacao brilho cor"))
    put("aurea.color.clamp_chroma", EffectMeta(R.string.fx_desc_adj_clamp_chroma, AllTargets, "clampchroma clamp chroma limitar croma luma cores seguras tv"))
    put("aurea.color.channel_switcher", EffectMeta(R.string.fx_desc_adj_channel_switcher, AllTargets, "channelswitcher channel switcher trocar canais rgb alfa luma montar"))
    put("aurea.color.show_bad_colors", EffectMeta(R.string.fx_desc_adj_show_bad_colors, AllTargets, "showbadcolors show bad colors cores fora da faixa ilegais tv verificar"))
    // Desfoque: seis efeitos (FilterBlur a MedianChannels).
    put("aurea.blur.filter_box_gauss", EffectMeta(R.string.fx_desc_bfx_filter_box_gauss, AllTargets, "blur desfoque desfocar gauss gaussiano caixa box triangulo suave brilho"))
    put("aurea.blur.channel_amounts", EffectMeta(R.string.fx_desc_bfx_channel_amounts, AllTargets, "blur channels desfoque por canal canais rgb alfa vermelho verde azul"))
    put("aurea.blur.chroma_split", EffectMeta(R.string.fx_desc_bfx_chroma_split, AllTargets, "chroma blur desfoque croma cor cores luma brilho separado"))
    put("aurea.blur.line_direction", EffectMeta(R.string.fx_desc_bfx_line_direction, AllTargets, "directional linha line blur desfoque direcional angulo movimento rastro velocidade"))
    put("aurea.blur.soft_focus_glow", EffectMeta(R.string.fx_desc_bfx_soft_focus_glow, AllTargets, "soft focus foco suave sonho sonhador difuso glow brilho"))
    put("aurea.blur.median_window", EffectMeta(R.string.fx_desc_bfx_median_window, AllTargets, "median mediana ruido limpar pintura bordas canais"))
    // Desfoque 2: seis efeitos (DetailSharpen a PrismDefocus).
    put("aurea.blur.sharpen_detail_bands", EffectMeta(R.string.fx_desc_bfx_sharpen_detail_bands, AllTargets, "sharpen nitidez afiar nitido detalhe detalhes definicao foco"))
    put("aurea.blur.edge_aware_domain", EffectMeta(R.string.fx_desc_bfx_edge_aware_domain, AllTargets, "edge aware blur desfoque bordas suavizar pele limpar preserva"))
    put("aurea.blur.grain_remove_edges", EffectMeta(R.string.fx_desc_bfx_grain_remove_edges, AllTargets, "grain remove grao ruido limpar suavizar denoise bordas"))
    put("aurea.blur.deband_diffuse", EffectMeta(R.string.fx_desc_bfx_deband_diffuse, AllTargets, "deband faixas banding degrade gradiente suavizar ceu"))
    put("aurea.blur.transform_motion_shutter", EffectMeta(R.string.fx_desc_bfx_transform_motion_shutter, AllTargets, "motion blur movimento zoom giro rastro camera velocidade"))
    put("aurea.blur.defocus_prism_rings", EffectMeta(R.string.fx_desc_bfx_defocus_prism_rings, AllTargets, "defocus prism desfoque lente bokeh prisma aneis cor iris"))
    put("aurea.blur.rack_defocus_iris", EffectMeta(R.string.fx_desc_bfx_rack_defocus_iris, AllTargets, "rack defocus desfoque lente bokeh iris foco camera franja"))
    put("aurea.blur.edge_soften", EffectMeta(R.string.fx_desc_bfx_edge_soften, AllTargets, "edge blur desfocar bordas suavizar contorno serrilhado"))
    // 0.4.5 (pedidos de usuários).
    put("aurea.glitch.hyper_glitch", EffectMeta(R.string.fx045g_desc_hyper_glitch, AllTargets, "hyper glitch pesado blocos fatias rgb rastro compressao"))
    put("aurea.glitch.block_glitch", EffectMeta(R.string.fx045g_desc_block_glitch, AllTargets, "block glitch blocos davinci resolve canais trocados"))
    put("aurea.color.shift_channels", EffectMeta(R.string.fx045g_desc_shift_channels, AllTargets, "shift channels trocar canais alfa luminancia"))
    put("aurea.distort.displacement_map", EffectMeta(R.string.fx_desc_distort_displacement_map, AllTargets, "mapa deslocamento camada distorcer"))
    put("aurea.control.slider", EffectMeta(R.string.fx_desc_control_slider, AllTargets))
    put("aurea.control.angle", EffectMeta(R.string.fx_desc_control_angle, AllTargets))
    put("aurea.control.checkbox", EffectMeta(R.string.fx_desc_control_checkbox, AllTargets))
    put("aurea.control.color", EffectMeta(R.string.fx_desc_control_color, AllTargets))
    put("aurea.control.point", EffectMeta(R.string.fx_desc_control_point, AllTargets))
    // AE expressions (lote E).
    put("aurea.control.dropdown", EffectMeta(R.string.fx_desc_control_dropdown, AllTargets))
    put("aurea.control.layer", EffectMeta(R.string.fx_desc_control_layer, AllTargets))
    put("aurea.control.point3d", EffectMeta(R.string.fx_desc_control_point3d, AllTargets))
    // --- Pacote de paridade: movimento, transições por forma e acabamento ---
    put("aurea.motion.oscillate.cycles", EffectMeta(R.string.fx_desc_oscillate_cycles, AllTargets))
    put("aurea.motion.oscillate", EffectMeta(R.string.fx_desc_motion_oscillate, AllTargets))
    put("aurea.motion.swing", EffectMeta(R.string.fx_desc_motion_swing, AllTargets))
    put("aurea.motion.wiggle", EffectMeta(R.string.fx_desc_motion_wiggle, AllTargets))
    put("aurea.motion.twitch", EffectMeta(R.string.fx_desc_motion_twitch, AllTargets))
    put("aurea.transition.iris_wipe", EffectMeta(R.string.fx_desc_transition_iris_wipe, AllTargets))
    put("aurea.transition.box_wipe", EffectMeta(R.string.fx_desc_transition_box_wipe, AllTargets))
    put("aurea.transition.venetian_blinds", EffectMeta(R.string.fx_desc_transition_venetian_blinds, AllTargets))
    put("aurea.blur.radial", EffectMeta(R.string.fx_desc_blur_radial, AllTargets))
    put("aurea.blur.radial_blur_reference", EffectMeta(R.string.fx_desc_blur_radial, AllTargets))
    put("aurea.distort.mirror", EffectMeta(R.string.fx_desc_distort_mirror, AllTargets,
        "espelhar camada mirror layer flip dois eixos sobrepor copia alight motion"))
    put("aurea.distort.puppet", EffectMeta(R.string.fx_desc_puppet, AllTargets,
        "fantoche puppet pino pin marionete rig autorig 2d autoanimacao png personagem deformar"))
    put("aurea.rig.face", EffectMeta(R.string.fx_desc_face_rig, listOf(EffectTarget.Imagem, EffectTarget.Video),
        "rig rosto face live2d anime piscar olho boca falar virar cabeca acenar respirar sobrancelha sorriso personagem 2d"))
    put("aurea.rig.deformers", EffectMeta(R.string.fx_desc_deformers, AllTargets,
        "deformadores deformer warp live2d rig grade dobrar cabeca virar cabelo balancar respirar pendulo fisica keyform parametro personagem 2d"))
    put("aurea.transform.crop", EffectMeta(R.string.fx_desc_transform_crop, AllTargets))
    put("aurea.stylize.vignette", EffectMeta(R.string.fx_desc_stylize_vignette, AllTargets))
    put("aurea.stylize.mosaic", EffectMeta(R.string.fx_desc_stylize_mosaic, AllTargets))
    put("aurea.stylize.find_edges", EffectMeta(R.string.fx_desc_stylize_find_edges, AllTargets))
    put("aurea.color.hue_saturation", EffectMeta(R.string.fx_desc_color_hue_saturation, AllTargets))
    // --- Geradores e recorte do editor antigo ---
    put("aurea.generate.fractal_noise", EffectMeta(R.string.fx_desc_generate_fractal_noise, AllTargets,
        "fractal noise nuvem fumaca textura turbulencia"))
    put("aurea.generate.aurora", EffectMeta(R.string.fx030_desc_aurora, AllTargets,
        "aurora boreal northern lights ceu estrelas reflexo polar 3d camera"))
    put("aurea.generate.constellation", EffectMeta(R.string.fx030c_desc, AllTargets,
        "constelacao plexus rede pontos linhas triangulos conexoes 3d camera"))
    put("aurea.generate.gradient_ramp", EffectMeta(R.string.fx_desc_generate_gradient_ramp, AllTargets,
        "ramp gradiente degrade linear radial"))
    put("aurea.generate.four_color_gradient", EffectMeta(R.string.fx_desc_generate_four_color_gradient, AllTargets,
        "4 color gradient quatro cores degrade"))
    put("aurea.generate.audio_spectrum", EffectMeta(R.string.fx_desc_generate_audio_spectrum, AllTargets,
        "audio spectrum espectro som musica barras visualizador"))
    put("aurea.generate.raster_extrude", EffectMeta(R.string.fx_desc_raster_extrude,
        listOf(EffectTarget.Texto, EffectTarget.Forma, EffectTarget.Vetor, EffectTarget.Imagem, EffectTarget.Video, EffectTarget.PreComposicao),
        "extrusao extrusion extrude depth profundidade volume silhueta alpha alfa 3d"))
    put("aurea.stylize.stroke_outline", EffectMeta(R.string.fx_desc_stylize_stroke_outline, AllTargets,
        "stroke contorno traco borda silhueta outline"))
    put("aurea.key.matte_refine", EffectMeta(R.string.fx_desc_key_matte_refine,
        listOf(EffectTarget.Imagem, EffectTarget.Video, EffectTarget.PreComposicao, EffectTarget.Texto, EffectTarget.Forma),
        "choke feather encolher suavizar mascara matte recorte"))
    // --- Pacote do editor antigo: o que só ele tinha ---
    put("aurea.color.fill", EffectMeta(R.string.fx_desc_color_fill, AllTargets,
        "preencher fill cor chapada tinta solido"))
    put("aurea.color.balance_hls", EffectMeta(R.string.fx_desc_color_balance_hls, AllTargets,
        "equilibrio balanco cor hls matiz luz saturacao"))
    put("aurea.transition.range_wipe", EffectMeta(R.string.fx_desc_range_wipe, AllTargets))
    put("aurea.blur.chromatic_zoom", EffectMeta(R.string.fx_desc_chromatic_zoom, AllTargets))
    put("aurea.blur.zoom", EffectMeta(R.string.fx_desc_blur_zoom, AllTargets,
        "zoom rastro radial lente empurrar desfoque cc radial fast blur mais claro mais escuro"))
    put("aurea.distort.bulge", EffectMeta(R.string.fx_desc_distort_bulge, AllTargets,
        "bojo bulge pinca estufar puxar lente centro"))
    put("aurea.pattern.checkerboard", EffectMeta(R.string.fx_desc_pattern_checkerboard, AllTargets,
        "xadrez checkerboard quadriculado tabuleiro celulas padrao"))
    put("aurea.pattern.hexagonal", EffectMeta(R.string.fx_desc_pattern_hexagonal, AllTargets,
        "hexagonal favos abelha painel led malha matriz"))
    put("aurea.stylize.drop_shadow", EffectMeta(R.string.fx_desc_stylize_drop_shadow, AllTargets,
        "sombra projetada drop shadow atras texto caixa distancia"))
    put("aurea.stylize.border", EffectMeta(R.string.fx_desc_stylize_border, AllTargets,
        "borda contorno moldura traco outline"))
    // --- Pacote de áudio: efeitos de SOM (categoria Áudio) e os visuais ---
    put(AudioFxKeys.Backwards, EffectMeta(R.string.afx_desc_backwards, SoundTargets,
        "reverso backwards tras para frente inverter som audio trocar canais"))
    put(AudioFxKeys.Delay, EffectMeta(R.string.afx_desc_delay, SoundTargets,
        "atraso delay eco echo repeticao realimentacao feedback audio"))
    put(AudioFxKeys.FlangeChorus, EffectMeta(R.string.afx_desc_flange_chorus, SoundTargets,
        "flange flanger chorus coro vozes modulacao audio"))
    put(AudioFxKeys.HighLowPass, EffectMeta(R.string.afx_desc_high_low_pass, SoundTargets,
        "passa alta passa baixa high low pass filtro corte graves agudos audio"))
    put(AudioFxKeys.StereoMixer, EffectMeta(R.string.afx_desc_stereo_mixer, SoundTargets,
        "mixer estereo stereo pan balanco nivel fase canais audio"))
    put(AudioFxKeys.Modulator, EffectMeta(R.string.afx_desc_modulator, SoundTargets,
        "modulador modulator vibrato tremolo audio"))
    put(AudioFxKeys.ParametricEq, EffectMeta(R.string.afx_desc_parametric_eq, SoundTargets,
        "eq equalizador parametrico parametric bandas graves agudos audio"))
    put(AudioFxKeys.Reverb, EffectMeta(R.string.afx_desc_reverb, SoundTargets,
        "reverb reverberacao sala eco ambiencia audio"))
    put(AudioFxKeys.Tone, EffectMeta(R.string.afx_desc_tone, AllTargets,
        "tom tone gerador seno onda quadrada bip nota acorde audio"))
    put("aurea.generate.audio_waveform", EffectMeta(R.string.afx_desc_audio_waveform, AllTargets,
        "forma de onda waveform audio osciloscopio som visualizador"))
    put("aurea.generate.spectrum_analyzer", EffectMeta(R.string.afx_desc_spectrum, AllTargets,
        "espectro spectrum audio barras frequencias visualizador equalizador"))
    put("aurea.stylize.ball_grid", EffectMeta(R.string.afx_desc_balls,
        listOf(EffectTarget.Imagem, EffectTarget.Video, EffectTarget.Texto, EffectTarget.Vetor, EffectTarget.Forma, EffectTarget.PreComposicao),
        "bolas esferas balls spheres grade particulas explodir dispersar"))
    put("aurea.transition.disintegrate", EffectMeta(R.string.afx_desc_disintegrate,
        listOf(EffectTarget.Imagem, EffectTarget.Video, EffectTarget.Texto, EffectTarget.Vetor, EffectTarget.Forma, EffectTarget.PreComposicao),
        "desintegrar disintegrate particulas particles fragmentos poeira dust cinzas dissolver explodir transicao"))
    put("aurea.generate.particular", EffectMeta(R.string.afx_desc_particular, AllTargets,
        "particulas particles particular emissor emitter neve snow chuva rain fogo fire faiscas sparks fogos fireworks poeira dust bokeh"))
    put("aurea.3d.part_transform", EffectMeta(R.string.fx3d_desc_part_transform, listOf(EffectTarget.Cena3D),
        "animar parte 3d animate part mover girar escala objeto modelo forma keyframe peca"))
    put("aurea.3d.spacing", EffectMeta(R.string.fx3d_desc_spacing, listOf(EffectTarget.Cena3D),
        "3d spacing espacamento separar afastar partes modelo spread separate parts exploded view"))
    put("aurea.3d.part_hide", EffectMeta(R.string.fx3d_desc_part_hide, listOf(EffectTarget.Cena3D),
        "esconder partes 3d hide parts sumir ocultar visibilidade objeto modelo forma peca"))
    put("aurea.3d.part_texture", EffectMeta(R.string.fx3d_desc_part_texture, listOf(EffectTarget.Cena3D),
        "trocar textura 3d swap texture imagem image material parte objeto modelo forma galeria"))
    put("aurea.3d.explode", EffectMeta(R.string.fx3d_desc_explode, listOf(EffectTarget.Cena3D),
        "explosão explosao explodir explode explosion fratura fracture estilhaçar estilhacar shatter pedaços pedacos fragments desintegrar disintegrate montar assemble 3d modelo texto forma"))
    put("aurea.3d.deform", EffectMeta(R.string.fx3d_desc_deform, listOf(EffectTarget.Cena3D),
        "deformar deform torcer twist dobrar bend afunilar taper esticar stretch onda wave ruido noise esfera sphere bandeira gelatina modificador 3d"))
    put("aurea.3d.scatter_surface", EffectMeta(R.string.fx3d_desc_scatter, listOf(EffectTarget.Cena3D),
        "espalhar superficie scatter surface distribuir copias instancias grama flores pedras distribute grass 3d"))
    put("aurea.3d.physics", EffectMeta(R.string.fx3d_desc_physics, listOf(EffectTarget.Cena3D),
        "fisica physics queda cair fall gravidade gravity colisao collision empilhar pile rigido rigid quicar bounce letras montar 3d"))
    put("aurea.3d.force_field", EffectMeta(R.string.fx3d_desc_force, listOf(EffectTarget.Cena3D),
        "force field campo de forca ima magnet atrair attract puxar pull repelir repel afastar push orbita orbit gravidade gravity girar em volta swirl galaxia galaxy 3d"))
    put("aurea.camera.motion", EffectMeta(R.string.fx3d_desc_camera_motion, listOf(EffectTarget.Cena3D),
        "camera tremor shake mao handheld orbita orbit dolly zoom vertigem vertigo foco focus automatico 3d"))
    put("aurea.3d.shatter", EffectMeta(R.string.fx3d_desc_shatter,
        listOf(EffectTarget.Imagem, EffectTarget.Video, EffectTarget.Texto, EffectTarget.Vetor, EffectTarget.Forma, EffectTarget.PreComposicao, EffectTarget.Cena3D),
        "3d shatter quebrar estilhacar explodir explosao pecas vidro cacos shatter break glass"))
    put("aurea.3d.stroke", EffectMeta(R.string.fx3d_desc_stroke,
        listOf(EffectTarget.Imagem, EffectTarget.Video, EffectTarget.Texto, EffectTarget.Vetor, EffectTarget.Forma, EffectTarget.PreComposicao, EffectTarget.Cena3D),
        "3d stroke traco linha contorno caminho mascara circulo espiral neon trapcode write on"))
    // --- Pacote CC ---
    put("aurea.distort.kaleidoscope", EffectMeta(R.string.cc_desc_kaleidoscope,
        listOf(EffectTarget.Imagem, EffectTarget.Video, EffectTarget.Texto, EffectTarget.Vetor, EffectTarget.Forma, EffectTarget.PreComposicao, EffectTarget.Cena3D),
        "cc kaleida caleidoscopio kaleidoscope espelho mirror simetria symmetry mandala flor flower"))
    put("aurea.distort.sphere_wrap", EffectMeta(R.string.cc_desc_sphere_wrap,
        listOf(EffectTarget.Imagem, EffectTarget.Video, EffectTarget.Texto, EffectTarget.Vetor, EffectTarget.Forma, EffectTarget.PreComposicao, EffectTarget.Cena3D),
        "cc sphere esfera sphere globo globe planeta planet bola ball 3d embrulhar wrap"))
    put("aurea.distort.cylinder_wrap", EffectMeta(R.string.cc_desc_cylinder_wrap,
        listOf(EffectTarget.Imagem, EffectTarget.Video, EffectTarget.Texto, EffectTarget.Vetor, EffectTarget.Forma, EffectTarget.PreComposicao, EffectTarget.Cena3D),
        "cc cylinder cilindro cylinder tubo tube lata can rolo roll 3d embrulhar wrap"))
    put("aurea.distort.twister", EffectMeta(R.string.cc_desc_twister,
        listOf(EffectTarget.Imagem, EffectTarget.Video, EffectTarget.Texto, EffectTarget.Vetor, EffectTarget.Forma, EffectTarget.PreComposicao, EffectTarget.Cena3D),
        "cc twister torcer twist fita ribbon girar espiral spiral virar flip"))
    put("aurea.distort.flow_pinch", EffectMeta(R.string.cc_desc_flow_pinch,
        listOf(EffectTarget.Imagem, EffectTarget.Video, EffectTarget.Texto, EffectTarget.Vetor, EffectTarget.Forma, EffectTarget.PreComposicao, EffectTarget.Cena3D),
        "cc flo motion flow fluxo pinca pinch sugar suck buraco negro black hole liquify liquido"))
    put("aurea.distort.griddler", EffectMeta(R.string.cc_desc_griddler,
        listOf(EffectTarget.Imagem, EffectTarget.Video, EffectTarget.Texto, EffectTarget.Vetor, EffectTarget.Forma, EffectTarget.PreComposicao, EffectTarget.Cena3D),
        "cc griddler grade grid ladrilhos tiles mosaico mosaic quadrados squares cartoes cards"))
    put("aurea.stylize.repeat_tile", EffectMeta(R.string.cc_desc_repeat_tile,
        listOf(EffectTarget.Imagem, EffectTarget.Video, EffectTarget.Texto, EffectTarget.Vetor, EffectTarget.Forma, EffectTarget.PreComposicao, EffectTarget.Cena3D),
        "cc repetile repetir repeat ladrilho tile espelhar mirror expandir expand padrao pattern tijolos bricks"))
    put("aurea.distort.smear", EffectMeta(R.string.cc_desc_smear,
        listOf(EffectTarget.Imagem, EffectTarget.Video, EffectTarget.Texto, EffectTarget.Vetor, EffectTarget.Forma, EffectTarget.PreComposicao, EffectTarget.Cena3D),
        "cc smear borrar smear arrastar drag dedo finger liquify esticar stretch"))
    put("aurea.distort.split", EffectMeta(R.string.cc_desc_split,
        listOf(EffectTarget.Imagem, EffectTarget.Video, EffectTarget.Texto, EffectTarget.Vetor, EffectTarget.Forma, EffectTarget.PreComposicao, EffectTarget.Cena3D),
        "cc split 2 rasgar split abrir open corte cut fenda slit rachar crack rasgo tear"))
    put("aurea.distort.slant", EffectMeta(R.string.cc_desc_slant,
        listOf(EffectTarget.Imagem, EffectTarget.Video, EffectTarget.Texto, EffectTarget.Vetor, EffectTarget.Forma, EffectTarget.PreComposicao, EffectTarget.Cena3D),
        "cc slant inclinar slant italico italic cisalhar shear sombra projetada cast shadow"))
    put("aurea.stylize.tiler", EffectMeta(R.string.cc_desc_tiler,
        listOf(EffectTarget.Imagem, EffectTarget.Video, EffectTarget.Texto, EffectTarget.Vetor, EffectTarget.Forma, EffectTarget.PreComposicao, EffectTarget.Cena3D),
        "cc tiler mosaico tiler copias copies repetir repeat grade grid"))
    // 0.4.5 (pedidos de usuários): ladrilhos que se mexem, caixa oca e deslocamento no tempo.
    put("aurea.distort.tile_shift", EffectMeta(R.string.fx045d_desc_tile_shift, listOf(EffectTarget.Imagem, EffectTarget.Video, EffectTarget.Texto, EffectTarget.Vetor, EffectTarget.Forma, EffectTarget.PreComposicao, EffectTarget.Cena3D),
        "tile shift deslocar ladrilhos mosaico grade blocos alight motion"))
    put("aurea.distort.hex_tile_rotate", EffectMeta(R.string.fx045d_desc_hex_tile_rotate, listOf(EffectTarget.Imagem, EffectTarget.Video, EffectTarget.Texto, EffectTarget.Vetor, EffectTarget.Forma, EffectTarget.PreComposicao, EffectTarget.Cena3D),
        "hexagon tile rotate hexagono colmeia girar celulas alight motion"))
    put("aurea.distort.hex_tile_shift", EffectMeta(R.string.fx045d_desc_hex_tile_shift, listOf(EffectTarget.Imagem, EffectTarget.Video, EffectTarget.Texto, EffectTarget.Vetor, EffectTarget.Forma, EffectTarget.PreComposicao, EffectTarget.Cena3D),
        "hexagon tile shift hexagono colmeia deslocar celulas alight motion"))
    put("aurea.distort.hollow_box", EffectMeta(R.string.fx045d_desc_hollow_box, listOf(EffectTarget.Imagem, EffectTarget.Video, EffectTarget.Texto, EffectTarget.Vetor, EffectTarget.Forma, EffectTarget.PreComposicao, EffectTarget.Cena3D),
        "hollow box caixa oca cubo 3d lados recorte alight motion"))
    put("aurea.time.time_displacement", EffectMeta(R.string.fx045d_desc_time_displacement,
        listOf(EffectTarget.Video, EffectTarget.PreComposicao),
        "time displacement deslocamento no tempo slit scan mapa luminancia after effects"))
    put("aurea.time.time_displacement_reference", EffectMeta(R.string.fx045d_desc_time_displacement,
        listOf(EffectTarget.Video, EffectTarget.PreComposicao),
        "time displacement deslocamento no tempo slit scan mapa luminancia after effects"))
    put("aurea.stylize.hex_tile", EffectMeta(R.string.cc_desc_hex_tile,
        listOf(EffectTarget.Imagem, EffectTarget.Video, EffectTarget.Texto, EffectTarget.Vetor, EffectTarget.Forma, EffectTarget.PreComposicao, EffectTarget.Cena3D),
        "cc hextile hexagono hexagon colmeia honeycomb ladrilho tile mosaico mosaic"))
    put("aurea.blur.vector_blur", EffectMeta(R.string.cc_desc_vector_blur,
        listOf(EffectTarget.Imagem, EffectTarget.Video, EffectTarget.Texto, EffectTarget.Vetor, EffectTarget.Forma, EffectTarget.PreComposicao, EffectTarget.Cena3D),
        "cc vector blur desfoque vetorial vector blur pinceladas brush strokes pintura painting"))
    put("aurea.light.light_burst", EffectMeta(R.string.cc_desc_light_burst,
        listOf(EffectTarget.Imagem, EffectTarget.Video, EffectTarget.Texto, EffectTarget.Vetor, EffectTarget.Forma, EffectTarget.PreComposicao, EffectTarget.Cena3D),
        "cc light burst explosao de luz light burst raios rays brilho glow zoom radial"))
    put("aurea.stylize.star_field", EffectMeta(R.string.cc_desc_star_field,
        listOf(EffectTarget.Imagem, EffectTarget.Video, EffectTarget.Texto, EffectTarget.Vetor, EffectTarget.Forma, EffectTarget.PreComposicao, EffectTarget.Cena3D),
        "cc star burst estrelas stars campo field pontos dots espaco space warp voar fly"))
    put("aurea.color.threshold_rgb", EffectMeta(R.string.cc_desc_threshold_rgb,
        listOf(EffectTarget.Imagem, EffectTarget.Video, EffectTarget.Texto, EffectTarget.Vetor, EffectTarget.Forma, EffectTarget.PreComposicao, EffectTarget.Cena3D),
        "cc threshold rgb limiar limite threshold canais channels pop art contraste"))
    put("aurea.color.color_offset", EffectMeta(R.string.cc_desc_color_offset,
        listOf(EffectTarget.Imagem, EffectTarget.Video, EffectTarget.Texto, EffectTarget.Vetor, EffectTarget.Forma, EffectTarget.PreComposicao, EffectTarget.Cena3D),
        "cc color offset deslocar cor color shift fase phase psicodelico psychedelic matiz hue"))
    put("aurea.stylize.scatter", EffectMeta(R.string.cc_desc_scatter,
        listOf(EffectTarget.Imagem, EffectTarget.Video, EffectTarget.Texto, EffectTarget.Vetor, EffectTarget.Forma, EffectTarget.PreComposicao, EffectTarget.Cena3D),
        "cc scatterize espalhar scatter spray grao grain dispersar desintegrar poeira dust"))
    put("aurea.stylize.blobby", EffectMeta(R.string.cc_desc_blobby,
        listOf(EffectTarget.Imagem, EffectTarget.Video, EffectTarget.Texto, EffectTarget.Vetor, EffectTarget.Forma, EffectTarget.PreComposicao, EffectTarget.Cena3D),
        "cc blobbylize bolhas blobs liquido liquid gosma goo derretido melt relevo"))
    put("aurea.stylize.glass", EffectMeta(R.string.cc_desc_glass,
        listOf(EffectTarget.Imagem, EffectTarget.Video, EffectTarget.Texto, EffectTarget.Vetor, EffectTarget.Forma, EffectTarget.PreComposicao, EffectTarget.Cena3D),
        "cc glass vidro glass relevo emboss refracao refraction bump transparente"))
    put("aurea.stylize.kernel", EffectMeta(R.string.cc_desc_kernel,
        listOf(EffectTarget.Imagem, EffectTarget.Video, EffectTarget.Texto, EffectTarget.Vetor, EffectTarget.Forma, EffectTarget.PreComposicao, EffectTarget.Cena3D),
        "cc kernel nucleo kernel convolucao convolution matriz matrix nitidez sharpen relevo emboss bordas edges"))
    put("aurea.light.spotlight", EffectMeta(R.string.cc_desc_spotlight,
        listOf(EffectTarget.Imagem, EffectTarget.Video, EffectTarget.Texto, EffectTarget.Vetor, EffectTarget.Forma, EffectTarget.PreComposicao, EffectTarget.Cena3D),
        "cc spotlight holofote spotlight luz light palco stage cone foco focus lanterna"))
    put("aurea.distort.drizzle", EffectMeta(R.string.cc_desc_drizzle,
        listOf(EffectTarget.Imagem, EffectTarget.Video, EffectTarget.Texto, EffectTarget.Vetor, EffectTarget.Forma, EffectTarget.PreComposicao, EffectTarget.Cena3D),
        "cc drizzle garoa drizzle chuva rain gotas drops ondas ripples agua water poca puddle"))
    put("aurea.transition.jaws", EffectMeta(R.string.cc_desc_jaws,
        listOf(EffectTarget.Imagem, EffectTarget.Video, EffectTarget.Texto, EffectTarget.Vetor, EffectTarget.Forma, EffectTarget.PreComposicao, EffectTarget.Cena3D),
        "cc jaws mandibulas jaws dentes teeth transicao transition abrir open serra saw"))
    put("aurea.transition.scale_wipe", EffectMeta(R.string.cc_desc_scale_wipe,
        listOf(EffectTarget.Imagem, EffectTarget.Video, EffectTarget.Texto, EffectTarget.Vetor, EffectTarget.Forma, EffectTarget.PreComposicao, EffectTarget.Cena3D),
        "cc scale wipe esticar stretch varredura wipe riscos streaks transicao transition"))
    put("aurea.transition.radial_scale_wipe", EffectMeta(R.string.cc_desc_radial_scale_wipe,
        listOf(EffectTarget.Imagem, EffectTarget.Video, EffectTarget.Texto, EffectTarget.Vetor, EffectTarget.Forma, EffectTarget.PreComposicao, EffectTarget.Cena3D),
        "cc radial scalewipe scale wipe varredura radial radial wipe furo hole escala scale transicao transition"))
    put("aurea.transition.burn_film", EffectMeta(R.string.cc_desc_burn_film,
        listOf(EffectTarget.Imagem, EffectTarget.Video, EffectTarget.Texto, EffectTarget.Vetor, EffectTarget.Forma, EffectTarget.PreComposicao, EffectTarget.Cena3D),
        "cc burn film queimar burn filme film fogo fire brasa ember transicao transition"))
    put("aurea.transition.block_load", EffectMeta(R.string.cc_desc_block_load,
        listOf(EffectTarget.Imagem, EffectTarget.Video, EffectTarget.Texto, EffectTarget.Vetor, EffectTarget.Forma, EffectTarget.PreComposicao, EffectTarget.Cena3D),
        "cc block load blocos blocks carregar loading pixel jpeg progressivo progressive transicao transition"))
    // --- 0.1.8 BETA 2 (também em camada de ajuste: a luz/o dissolver vale para o que está abaixo) ---
    put("aurea.light.saber", EffectMeta(R.string.saber_desc,
        listOf(EffectTarget.Imagem, EffectTarget.Video, EffectTarget.Texto, EffectTarget.Vetor, EffectTarget.Forma, EffectTarget.PreComposicao, EffectTarget.Cena3D, EffectTarget.Ajuste),
        "saber sabre lightsaber neon energia energy brilho glow laser eletrico electric fogo fire plasma световой меч неон नियॉन نيون"))
    put("aurea.transition.luma_dissolve", EffectMeta(R.string.luma_dissolve_desc,
        listOf(EffectTarget.Imagem, EffectTarget.Video, EffectTarget.Texto, EffectTarget.Vetor, EffectTarget.Forma, EffectTarget.PreComposicao, EffectTarget.Cena3D, EffectTarget.Ajuste),
        "luma dissolve dissolveluma dissolver luminancia luminance transicao transition fade disolver растворение विलय تلاشي"))
    // --- 0.2.5: o vetor primeiro (corte exato do traço); nas outras, varredura ---
    put("aurea.draw.drawing_progress", EffectMeta(R.string.drawing_progress_desc,
        listOf(EffectTarget.Vetor, EffectTarget.Imagem, EffectTarget.Video, EffectTarget.Texto, EffectTarget.Forma, EffectTarget.PreComposicao),
        "write on progreso del dibujo dibujar trazo прорисовка рисование штрих रेखांकन ड्रॉइंग स्ट्रोक رسم تقدم خط progres gambar goresan menggambar"))
    put("aurea.shape3d.layout", EffectMeta(R.string.fx_desc_shape3d_layout, listOf(EffectTarget.Cena3D),
        "forma 3d shape partes parts girar espalhar explodir atraso aleatorio"))
    put("aurea.shape3d.cloud", EffectMeta(R.string.fx_desc_cloud3d, listOf(EffectTarget.Cena3D),
        "nuvem nuvens ceu sky cloud clouds cumulo cumulus estrato stratus cirro cirrus tempestade storm neblina fog nevoa mist fumaca smoke poeira dust cinzas ash bigorna anvil 3d"))
    // --- Ferramentas que moram no catálogo (EffectTool): a ficha e os sinônimos ---
    put(EffectTool.Captions.key, EffectMeta(R.string.fxui_tool_captions_desc, AllTargets,
        "legenda legendas automaticas captions subtitles subtitulos transcrever transcribe fala voz speech субтитры कैप्शन ترجمة teks"))
    put(EffectTool.CameraTrack.key, EffectMeta(R.string.fxui_tool_camera_track_desc, listOf(EffectTarget.Video),
        "rastreio rastrear camera tracking track 3d cena match move seguimiento трекинг ट्रैकिंग تتبع pelacakan"))
    put(EffectTool.Mask.key, EffectMeta(R.string.fxui_tool_mask_desc, AllTargets,
        "mascara mask roto recorte desenhar forma esconder mostrar mascara маска मास्क قناع masker"))
    // Funções do AUREA (13/11/2026): as funções da camada que abrem pelo navegador.
    put(EffectTool.Animation.key, EffectMeta(R.string.fn_tool_animation_desc, AllTargets,
        "animacao animadores animators animator entrada saida in out wiggle texto letras text animation анимация एनिमेशन تحريك animasi"))
    put(EffectTool.Tracking.key, EffectMeta(R.string.fn_tool_tracking_desc, listOf(EffectTarget.Video),
        "rastreio rastrear tracking track ponto point planar cantos corner pin estabilizar stabilize stabilizer трекинг ट्रैकिंग تتبع pelacakan"))
    put(EffectTool.PreciseCut.key, EffectMeta(R.string.fn_tool_precise_cut_desc, listOf(EffectTarget.Video, EffectTarget.Audio),
        "corte preciso slip roll slide deslizar rolar escorregar congelar quadro freeze frame quadro a quadro trim обрезка कट قص potong"))
    put(EffectTool.Puppet.key, EffectMeta(R.string.fn_tool_puppet_desc, listOf(EffectTarget.Imagem),
        "fantoche marionete puppet pinos pins deformar warp boneco марионетка कठपुतली دمية boneka"))
    put(EffectTool.RigMocap.key, EffectMeta(R.string.fn_tool_rig_desc, listOf(EffectTarget.Cena3D),
        "rig esqueleto ossos bones skeleton ik mocap motion capture captura de movimento auto rig скелет कंकाल هيكل kerangka"))
    put(EffectTool.ShapeOperators.key, EffectMeta(R.string.fn_tool_operators_desc, listOf(EffectTarget.Vetor),
        "operadores operators juntar merge modificadores modifiers repetidor repeater offset pucker roughen wiggle twist zigzag оператор ऑपरेटर عوامل operator"))
    put(EffectTool.Layer3D.key, EffectMeta(R.string.fn_tool_layer3d_desc, AllTargets,
        "3d camada 3d layer 3d profundidade depth osso bone objeto 3d object luzes lights camera grupo 3д त्रिविम ثلاثي"))
    put(EffectTool.TextLayout.key, EffectMeta(R.string.fn_text_layout_desc, listOf(EffectTarget.Texto),
        "layout texto text espacamento spacing entrelinha leading letras tracking caixa box paragrafo caminho path dinamico dynamic contador counter макет लेआउट تخطيط tata letak"))
    put(EffectTool.LayerOptions.key, EffectMeta(R.string.fn_tool_layer_options_desc, AllTargets,
        "camada layer ajuste adjustment guia guide transparencia transparency shy timida linha magnetica magnetic qualidade quality слой परत طبقة lapisan"))
    put(EffectTool.AreaDeepLight.key, EffectMeta(R.string.deep_light_intro, listOf(EffectTarget.Imagem, EffectTarget.Video, EffectTarget.Cena3D),
        "area deep light iluminar relight separar camadas assunto sujeito subject fundo background recorte color luz luzes lights scene escena"))
    put(EffectTool.DepthScene.key, EffectMeta(R.string.depth_scene_intro, listOf(EffectTarget.Imagem, EffectTarget.Video, EffectTarget.Cena3D),
        "cena 3d scene profundidade depth parallax paralaxe relevo relief camera câmera orbitar orbit dolly luz volumetrica volumetric light raios god rays nevoa fog poeira dust blender after effects 3д गहराई عمق kedalaman"))
    put(EffectTool.Bones.key, EffectMeta(R.string.bones2d_desc, listOf(EffectTarget.Imagem, EffectTarget.Texto, EffectTarget.Forma, EffectTarget.Vetor, EffectTarget.PreComposicao),
        "ossos bones osso bone rig rigging esqueleto skeleton junta joint ik cinematica inversa inverse kinematics personagem character prender attach кости скелет हड्डी कंकाल عظام هيكل tulang kerangka 骨骼 骨头"))
    put(EffectTool.Live2D.key, EffectMeta(R.string.l2d_desc, listOf(EffectTarget.Imagem),
        "live2d vtuber avatar personagem character anime rosto face rig autorig animar animate falar talk piscar blink cabeca head expressao expression персонаж лицо पात्र चेहरा شخصية وجه karakter wajah 角色 脸"))
    // --- IA: a rede lê a FONTE da camada (foto ou vídeo) ---
    put("aurea.ai.depth_relief", EffectMeta(R.string.fx_desc_depth_relief, listOf(EffectTarget.Imagem, EffectTarget.Video, EffectTarget.Cena3D),
        "relevo 3d relief profundidade depth malha mesh paralaxe parallax displacement deslocamento ia ai camera"))
    put("aurea.ai.volumetric_light", EffectMeta(R.string.fx_desc_volumetric_light, listOf(EffectTarget.Imagem, EffectTarget.Video),
        "luz volumetrica volumetric light raios god rays feixes shafts nevoa fog poeira dust particulas janela window ia ai profundidade"))
    put("aurea.ai.depth_light", EffectMeta(R.string.fx_desc_depth_light, listOf(EffectTarget.Imagem, EffectTarget.Video),
        "luz 3d light iluminacao relight lanterna flashlight point light escuro dark sombra shadow reflexo specular halo profundidade depth map mir blender ia ai malha mesh 3d lighting"))
    put("aurea.color.area_deep_light", EffectMeta(R.string.fx_desc_area_deep_light, listOf(EffectTarget.Imagem, EffectTarget.Video),
        "area deep light iluminação relight cor profundidade"))
    put("aurea.ai.depth_map", EffectMeta(R.string.fx_desc_ai_depth_map, listOf(EffectTarget.Imagem, EffectTarget.Video),
        "profundidade depth mapa ia ai midas distancia perto longe z matte fundo"))
    // --- 0.4.5: pedidos de usuários (mesma tabela no iOS, EffectsHuman.swift) ---
    put("aurea.distort.water_reflection", EffectMeta(R.string.fx045_desc_water_reflection,
        listOf(EffectTarget.Imagem, EffectTarget.Video, EffectTarget.Texto, EffectTarget.Vetor, EffectTarget.Forma, EffectTarget.PreComposicao, EffectTarget.Cena3D),
        "reflejo agua отражение вода प्रतिबिंब पानी انعكاس ماء pantulan air"))
    put("aurea.light.light_wrap", EffectMeta(R.string.fx045_desc_light_wrap,
        listOf(EffectTarget.Imagem, EffectTarget.Video, EffectTarget.Texto, EffectTarget.Vetor, EffectTarget.Forma, EffectTarget.PreComposicao, EffectTarget.Cena3D),
        "envoltura de luz световое обтекание लाइट रैप التفاف الضوء bungkus cahaya"))
    put("aurea.color.looks", EffectMeta(R.string.fx045_desc_looks, AllTargets,
        "looks de cine кинолуки सिनेमैटिक लुक्स مظاهر سينمائية look sinematik"))
    put("aurea.transition.ballpoint", EffectMeta(R.string.fx045_desc_ballpoint,
        listOf(EffectTarget.Imagem, EffectTarget.Video, EffectTarget.Texto, EffectTarget.Vetor, EffectTarget.Forma, EffectTarget.PreComposicao, EffectTarget.Cena3D),
        "boligrafo garabato шариковая ручка बॉलपॉइंट पेन قلم حبر جاف pulpen coretan"))
    put("aurea.transition.dust", EffectMeta(R.string.fx045_desc_dust,
        listOf(EffectTarget.Imagem, EffectTarget.Video, EffectTarget.Texto, EffectTarget.Vetor, EffectTarget.Forma, EffectTarget.PreComposicao, EffectTarget.Cena3D),
        "polvo viento пыль ветер धूल हवा غبار رياح debu angin"))
    put("aurea.distort.warp_transform_plane", EffectMeta(R.string.fx_desc_dst1_warp_transform_plane, AllTargets, "transform transformar escala girar cisalhar perspectiva inclinar"))
    put("aurea.distort.warp_corner_pin", EffectMeta(R.string.fx_desc_dst1_warp_corner_pin, AllTargets, "corner pin cantos prender tela outdoor perspectiva"))
    put("aurea.distort.warp_polar_disk", EffectMeta(R.string.fx_desc_dst1_warp_polar_disk, AllTargets, "polar disco circulo enrolar planeta coordenadas"))
    put("aurea.distort.warp_vortex_twist", EffectMeta(R.string.fx_desc_dst1_warp_vortex_twist, AllTargets, "vortex vortice redemoinho torcer girar espiral"))
    put("aurea.distort.warp_waves_sine", EffectMeta(R.string.fx_desc_dst1_warp_waves_sine, AllTargets, "waves ondas ondular agua seno balançar"))
    put("aurea.distort.warp_fisheye_lens", EffectMeta(R.string.fx_desc_dst1_warp_fisheye_lens, AllTargets, "fisheye olho de peixe lente grande angular barril"))
    put("aurea.distort.warp_magnify_glass", EffectMeta(R.string.fx_desc_dst1_warp_magnify_glass, AllTargets, "magnify lupa aumentar lente vidro zoom"))
    put("aurea.distort.warp_perspective_plane", EffectMeta(R.string.fx_desc_dst1_warp_perspective_plane, AllTargets, "perspective perspectiva chao plano infinito horizonte"))
    put("aurea.distort.warp_repeat_average", EffectMeta(R.string.fx_desc_dst1_warp_repeat_average, AllTargets, "repeat repetir copias eco zoom rastro"))
    put("aurea.stylize.solarize_fold", EffectMeta(R.string.fx_desc_sty1_solarize_fold, AllTargets, "solarize solarizar inverter tons psicodelico"))
    put("aurea.stylize.bleach_bypass_luma", EffectMeta(R.string.fx_desc_sty1_bleach_bypass_luma, AllTargets, "bleach bypass filme contraste dessaturar cinema"))
    put("aurea.stylize.pseudo_color_hue", EffectMeta(R.string.fx_desc_sty1_pseudo_color_hue, AllTargets, "pseudo color pseudocor termico arco iris colorir"))
    put("aurea.stylize.vignette_ellipse", EffectMeta(R.string.fx_desc_sty1_vignette_ellipse, AllTargets, "vignette vinheta bordas escurecer cinema foco"))
    put("aurea.stylize.mosaic_center", EffectMeta(R.string.fx_desc_sty1_mosaic_center, AllTargets, "mosaic mosaico pixelar censura blocos pixel"))
    put("aurea.stylize.edge_detect_single", EffectMeta(R.string.fx_desc_sty2_edge_detect_single, AllTargets, "edge detect bordas contorno linhas desenho"))
    put("aurea.stylize.kaleido_polar_mirror", EffectMeta(R.string.fx_desc_sty2_kaleido_polar_mirror, AllTargets, "kaleido caleidoscopio espelho disco mandala"))
    put("aurea.transition.wipe_circle_shape", EffectMeta(R.string.fx_desc_tr1_wipe_circle_shape, AllTargets, "wipe circle cortina circulo iris transicao"))
    put("aurea.transition.wipe_rectangle_shape", EffectMeta(R.string.fx_desc_tr1_wipe_rectangle_shape, AllTargets, "wipe rectangle cortina retangulo caixa transicao"))
    put("aurea.transition.wipe_clock_hands", EffectMeta(R.string.fx_desc_tr1_wipe_clock_hands, AllTargets, "wipe clock cortina relogio radial ponteiro transicao"))
    put("aurea.transition.wipe_line_edge", EffectMeta(R.string.fx_desc_tr1_wipe_line_edge, AllTargets, "wipe line cortina linha reta lateral transicao"))
    put("aurea.transition.wipe_wedge_point", EffectMeta(R.string.fx_desc_tr1_wipe_wedge_point, AllTargets, "wipe wedge cortina cunha seta ponta transicao"))
    put("aurea.transition.wipe_double_wedge", EffectMeta(R.string.fx_desc_tr1_wipe_double_wedge, AllTargets, "wipe double wedge cortina cunha dupla transicao"))
    put("aurea.transition.wipe_four_wedges", EffectMeta(R.string.fx_desc_tr1_wipe_four_wedges, AllTargets, "wipe four wedges cortina quatro cunhas x transicao"))
    put("aurea.transition.wipe_star_points", EffectMeta(R.string.fx_desc_tr1_wipe_star_points, AllTargets, "wipe star cortina estrela pontas transicao"))
    put("aurea.transition.wipe_checker_grid", EffectMeta(R.string.fx_desc_tr1_wipe_checker_grid, AllTargets, "wipe checker cortina xadrez quadrados grade transicao"))
    put("aurea.transition.wipe_stripes_band", EffectMeta(R.string.fx_desc_tr1_wipe_stripes_band, AllTargets, "wipe stripes cortina listras faixas persiana transicao"))
    put("aurea.transition.wipe_dots_grid", EffectMeta(R.string.fx_desc_tr1_wipe_dots_grid, AllTargets, "wipe dots cortina pontos bolinhas grade transicao"))
    put("aurea.transition.wipe_rings_band", EffectMeta(R.string.fx_desc_tr1_wipe_rings_band, AllTargets, "wipe rings cortina aneis circulos alvo transicao"))
    put("aurea.transition.wipe_tiles_grid", EffectMeta(R.string.fx_desc_tr1_wipe_tiles_grid, AllTargets, "wipe tiles cortina ladrilhos hexagonos triangulos losangos transicao"))
    put("aurea.transition.wipe_pixelate_blocks", EffectMeta(R.string.fx_desc_tr1_wipe_pixelate_blocks, AllTargets, "wipe pixelate cortina pixel blocos aleatorio transicao"))
    put("aurea.transition.wipe_diffuse_grain", EffectMeta(R.string.fx_desc_tr1_wipe_diffuse_grain, AllTargets, "wipe diffuse cortina difusa graos pontos aleatorio transicao"))
    put("aurea.transition.dissolve_ease", EffectMeta(R.string.fx_desc_tr1_dissolve_ease, AllTargets, "dissolve dissolver fade cruzado mistura transicao"))
    put("aurea.transition.dissolve_luma_pattern", EffectMeta(R.string.fx_desc_tr2_dissolve_luma_pattern, AllTargets, "dissolve luma brilho padrao surgir transicao"))
    put("aurea.transition.dissolve_film_gamma", EffectMeta(R.string.fx_desc_tr2_dissolve_film_gamma, AllTargets, "dissolve film filme gama luzes transicao"))
    put("aurea.transition.dissolve_static_pixels", EffectMeta(R.string.fx_desc_tr2_dissolve_static_pixels, AllTargets, "dissolve static estatica chuvisco tv pixels transicao"))
    put("aurea.transition.dissolve_speckle_noise", EffectMeta(R.string.fx_desc_tr2_dissolve_speckle_noise, AllTargets, "dissolve speckle salpicos ruido manchas transicao"))
    put("aurea.transition.dissolve_diffuse_scatter", EffectMeta(R.string.fx_desc_tr2_dissolve_diffuse_scatter, AllTargets, "dissolve diffuse difusa espalhar pixels transicao"))
    put("aurea.transition.dissolve_blur_cross", EffectMeta(R.string.fx_desc_tr2_dissolve_blur_cross, AllTargets, "dissolve blur desfoque foco transicao"))
    put("aurea.transition.dissolve_waves_warp", EffectMeta(R.string.fx_desc_tr2_dissolve_waves_warp, AllTargets, "dissolve waves ondas deformar transicao"))
    put("aurea.transition.dissolve_vortex_warp", EffectMeta(R.string.fx_desc_tr2_dissolve_vortex_warp, AllTargets, "dissolve vortex vortice redemoinho giro transicao"))
    put("aurea.transition.dissolve_bubble_warp", EffectMeta(R.string.fx_desc_tr2_dissolve_bubble_warp, AllTargets, "dissolve bubble bolhas deformar transicao"))
    put("aurea.transition.dissolve_distort_gradient", EffectMeta(R.string.fx_desc_tr2_dissolve_distort_gradient, AllTargets, "dissolve distort distorcer relevo transicao"))
    put("aurea.transition.dissolve_puddle_rings", EffectMeta(R.string.fx_desc_tr2_dissolve_puddle_rings, AllTargets, "dissolve puddle poca agua ondas circulares transicao"))
    put("aurea.generate.gradient_linear_two", EffectMeta(R.string.fx_desc_r1_gradient_linear_two, AllTargets, "gradient gradiente degrade linear cores fundo"))
    put("aurea.generate.gradient_radial_ellipse", EffectMeta(R.string.fx_desc_r1_gradient_radial_ellipse, AllTargets, "gradient radial gradiente circular elipse vinheta"))
    put("aurea.generate.gradient_multi_point", EffectMeta(R.string.fx_desc_r1_gradient_multi_point, AllTargets, "gradient multi gradiente pontos cores mesh"))
    put("aurea.generate.grid_lines_plane", EffectMeta(R.string.fx_desc_r1_grid_lines_plane, AllTargets, "grid grade linhas quadriculado perspectiva"))
    put("aurea.generate.shape_star_polygon", EffectMeta(R.string.fx_desc_r1_shape_star_polygon, AllTargets, "shape forma estrela poligono circulo flor"))
    put("aurea.transition.swish_pan_slide", EffectMeta(R.string.fx_desc_tr3_swish_pan_slide, AllTargets, "swish pan deslizar empurrar slide transicao"))
    put("aurea.transition.card_flip_spin", EffectMeta(R.string.fx_desc_tr3_card_flip_spin, AllTargets, "card flip carta virar girar transicao"))
    put("aurea.transition.swish_3d_move", EffectMeta(R.string.fx_desc_tr3_swish_3d_move, AllTargets, "swish 3d zoom movimento aproximar transicao"))
    put("aurea.stylize.emboss_relief_light", EffectMeta(R.string.fx_desc_s3_emboss_relief_light, AllTargets, "emboss relevo luz alto relevo bump"))
    put("aurea.stylize.emboss_shiny_relief", EffectMeta(R.string.fx_desc_s3_emboss_shiny_relief, AllTargets, "emboss shiny relevo brilhante reflexo metal"))
    put("aurea.stylize.emboss_distort_relief", EffectMeta(R.string.fx_desc_s3_emboss_distort_relief, AllTargets, "emboss distort relevo lente deformar"))
    put("aurea.stylize.emboss_glass_relief", EffectMeta(R.string.fx_desc_s3_emboss_glass_relief, AllTargets, "emboss glass relevo vidro cristal arco iris"))
    put("aurea.stylize.posterize_levels", EffectMeta(R.string.fx_desc_s3_posterize_levels, AllTargets, "posterize posterizar degraus cores cartaz"))
    put("aurea.stylize.diffuse_scatter", EffectMeta(R.string.fx_desc_s3_diffuse_scatter, AllTargets, "diffuse difusao espalhar vidro fosco granulado"))
    put("aurea.stylize.zfog_linear_depth", EffectMeta(R.string.fx_desc_s3_zfog_linear_depth, AllTargets, "fog neblina profundidade z depth nevoa"))
    put("aurea.stylize.zfog_exponential_depth", EffectMeta(R.string.fx_desc_s3_zfog_exponential_depth, AllTargets, "fog neblina exponencial profundidade z depth"))
    put("aurea.stylize.halftone_dots_mono", EffectMeta(R.string.fx_desc_s4_halftone_dots_mono, AllTargets, "halftone meio tom pontos retícula quadrinho impressão"))
    put("aurea.stylize.halftone_dots_color", EffectMeta(R.string.fx_desc_s4_halftone_dots_color, AllTargets, "halftone color meio tom colorido cmy pontos pop art"))
    put("aurea.stylize.halftone_rings", EffectMeta(R.string.fx_desc_s4_halftone_rings, AllTargets, "halftone rings meio tom aneis circulos"))
    put("aurea.stylize.scan_lines_color", EffectMeta(R.string.fx_desc_s4_scan_lines_color, AllTargets, "scan lines linhas tv antiga crt varredura"))
    put("aurea.stylize.scan_lines_mono", EffectMeta(R.string.fx_desc_s4_scan_lines_mono, AllTargets, "scan lines mono linhas tv antiga monitor"))
    put("aurea.stylize.grain_film_noise", EffectMeta(R.string.fx_desc_s4_grain_film_noise, AllTargets, "grain grao filme ruido pelicula"))
    put("aurea.stylize.grain_static_noise", EffectMeta(R.string.fx_desc_s4_grain_static_noise, AllTargets, "grain static grao estatico ruido chuvisco"))
    put("aurea.composite.original", EffectMeta(R.string.fx_desc_composite_original, AllTargets.filter { it != EffectTarget.Audio }, "composite original compor com o original antes dos efeitos mesclar modo opacidade apenas rgb atras na frente"))
    put("aurea.composite.layer_blend_modes", EffectMeta(R.string.fx_desc_cp_layer_blend_modes, AllTargets, "layer blend mesclar modo camada multiplicar tela sobrepor"))
    put("aurea.composite.math_ops_layers", EffectMeta(R.string.fx_desc_cp_math_ops_layers, AllTargets, "math ops matematica somar subtrair camadas"))
    put("aurea.composite.matte_ops_edges", EffectMeta(R.string.fx_desc_cp_matte_ops_edges, AllTargets, "matte ops fosco alfa borda crescer encolher chroma"))
    put("aurea.composite.matte_ops_comp", EffectMeta(R.string.fx_desc_cp_matte_ops_comp, AllTargets, "matte ops comp fosco compor fundo chroma"))
    put("aurea.composite.z_comp_depth", EffectMeta(R.string.fx_desc_cp_z_comp_depth, AllTargets, "z comp profundidade compor depth 3d"))
    put("aurea.composite.edge_flash_light", EffectMeta(R.string.fx_desc_cp_edge_flash_light, AllTargets, "edge flash luz borda vazamento compor"))
    put("aurea.time.freeze_frames", EffectMeta(R.string.fx_desc_t1_freeze_frames, AllTargets, "freeze frame congelar quadro segurar stop motion"))
    put("aurea.time.get_frame", EffectMeta(R.string.fx_desc_t1_get_frame, AllTargets, "get frame pegar quadro velocidade remapear"))
    put("aurea.time.jitter_frames", EffectMeta(R.string.fx_desc_t1_jitter_frames, AllTargets, "jitter frames tremor quadros aleatorio glitch"))
    put("aurea.time.reverse_edits", EffectMeta(R.string.fx_desc_t1_reverse_edits, AllTargets, "reverse edits inverter trechos reverso"))
    put("aurea.time.reverse_clip", EffectMeta(R.string.fx_desc_t1_reverse_clip, AllTargets, "reverse clip inverter clipe reverso de tras para frente"))
    put("aurea.time.repair_frames", EffectMeta(R.string.fx_desc_t1_repair_frames, AllTargets, "repair frames reparar quadros ruins consertar"))
    put("aurea.time.cut_to_dissolve", EffectMeta(R.string.fx_desc_t1_cut_to_dissolve, AllTargets, "cut to dissolve corte dissolucao transicao"))
    put("aurea.time.time_average", EffectMeta(R.string.fx_desc_t1_time_average, AllTargets, "time average media tempo borrao rastro"))
    put("aurea.time.time_warp_channels", EffectMeta(R.string.fx_desc_t1_time_warp_channels, AllTargets, "time warp rgb canais tempo atraso cromatico"))
    put("aurea.time.trails_feedback", EffectMeta(R.string.fx_desc_t1_trails_feedback, AllTargets, "trails rastro eco quadros anteriores"))
    put("aurea.time.flicker_light", EffectMeta(R.string.fx_desc_t1_flicker_light, AllTargets, "flicker cintilar piscar brilho luz"))
    put("aurea.time.flicker_remove_level", EffectMeta(R.string.fx_desc_t2_flicker_remove_level, AllTargets, "flicker remove deflicker tirar cintilacao piscar brilho estabilizar timelapse"))
    put("aurea.time.flicker_remove_color", EffectMeta(R.string.fx_desc_t2_flicker_remove_color, AllTargets, "flicker remove color deflicker cor cintilacao estabilizar"))
    put("aurea.time.flicker_remove_matte", EffectMeta(R.string.fx_desc_t2_flicker_remove_matte, AllTargets, "flicker remove matte deflicker fosco cintilacao"))
    put("aurea.time.flicker_remove_matte_color", EffectMeta(R.string.fx_desc_t2_flicker_remove_matte_color, AllTargets, "flicker remove matte color deflicker fosco cor"))
    put("aurea.time.flicker_match_level", EffectMeta(R.string.fx_desc_t2_flicker_match_level, AllTargets, "flicker match casar piscar luz sincronizar"))
    put("aurea.time.flicker_match_color", EffectMeta(R.string.fx_desc_t2_flicker_match_color, AllTargets, "flicker match color casar piscar cor"))
    put("aurea.time.flicker_match_matte", EffectMeta(R.string.fx_desc_t2_flicker_match_matte, AllTargets, "flicker match matte casar piscar fosco"))
    put("aurea.time.flicker_match_matte_color", EffectMeta(R.string.fx_desc_t2_flicker_match_matte_color, AllTargets, "flicker match matte color casar piscar fosco cor"))
    put("aurea.time.motion_detect_frames", EffectMeta(R.string.fx_desc_t3_motion_detect_frames, AllTargets, "motion detect detectar movimento diferenca quadros"))
    put("aurea.light.glow_threshold", EffectMeta(R.string.fx_desc_l1_glow_threshold, AllTargets, "glow brilho luz halo limiar neon"))
    put("aurea.light.glow_noise_spread", EffectMeta(R.string.fx_desc_l1_glow_noise_spread, AllTargets, "glow noise brilho ruido fumaca neon atmosfera"))
    put("aurea.light.glow_darks_spread", EffectMeta(R.string.fx_desc_l1_glow_darks_spread, AllTargets, "glow darks brilho escuro sombra escurecer"))
    put("aurea.light.glow_rings_color", EffectMeta(R.string.fx_desc_l2_glow_rings_color, AllTargets, "glow rings aneis brilho halo arco cor"))
    put("aurea.transition.dissolve_glow_flash", EffectMeta(R.string.fx_desc_dg_dissolve_glow_flash, AllTargets, "dissolve glow dissolver brilho flash clarao transicao"))
    put("aurea.stylize.strip_slide_off", EffectMeta(R.string.fx_desc_st_strip_slide_off, AllTargets, "strip slide faixas deslizar listras fatias"))
    put("aurea.transition.strip_slide_reveal", EffectMeta(R.string.fx_desc_st_strip_slide_reveal, AllTargets, "strip slide transition faixas deslizar transicao listras"))
    put("aurea.transition.flutter_cut_frames", EffectMeta(R.string.fx_desc_fc_flutter_cut_frames, AllTargets, "flutter cut cortes rapidos piscar flash estrobo transicao"))
    put("aurea.transition.wipe_blobs_noise", EffectMeta(R.string.fx_desc_wn_wipe_blobs_noise, AllTargets, "wipe blobs cortina manchas ruido transicao"))
    put("aurea.transition.wipe_clouds_noise", EffectMeta(R.string.fx_desc_wn_wipe_clouds_noise, AllTargets, "wipe clouds cortina nuvens fumaca transicao"))
    put("aurea.transition.wipe_cells_grow", EffectMeta(R.string.fx_desc_wn_wipe_cells_grow, AllTargets, "wipe cells cortina celulas bolinhas discos transicao"))
    put("aurea.transition.wipe_weave_strands", EffectMeta(R.string.fx_desc_wn_wipe_weave_strands, AllTargets, "wipe weave cortina tramas tecido transicao"))
    put("aurea.transition.wipe_pointalize_cells", EffectMeta(R.string.fx_desc_wn_wipe_pointalize_cells, AllTargets, "wipe pointalize cortina pontilhar celulas mosaico transicao"))
    put("aurea.transition.wipe_bubble_front", EffectMeta(R.string.fx_desc_wn_wipe_bubble_front, AllTargets, "wipe bubble cortina bolhas ondulada transicao"))
    put("aurea.generate.clouds_noise", EffectMeta(R.string.fx_desc_cl_clouds_noise, AllTargets, "clouds nuvens fumaca ruido textura ceu"))
    put("aurea.generate.clouds_color_smooth", EffectMeta(R.string.fx_desc_cl_clouds_color_smooth, AllTargets, "clouds color nuvens coloridas ruido arco iris"))
    put("aurea.generate.clouds_mult_color", EffectMeta(R.string.fx_desc_cl_clouds_mult_color, AllTargets, "clouds mult color nuvens tingidas cor"))
    put("aurea.generate.clouds_psyko", EffectMeta(R.string.fx_desc_cl_clouds_psyko, AllTargets, "clouds psyko nuvens psicodelico bandas cores"))
    put("aurea.generate.clouds_vortex", EffectMeta(R.string.fx_desc_cl_clouds_vortex, AllTargets, "clouds vortex nuvens redemoinho espiral"))
    put("aurea.generate.clouds_perspective", EffectMeta(R.string.fx_desc_cl_clouds_perspective, AllTargets, "clouds perspective nuvens perspectiva ceu chao"))
    put("aurea.generate.texture_cells", EffectMeta(R.string.fx_desc_tx_texture_cells, AllTargets, "texture cells celulas voronoi favo textura"))
    put("aurea.generate.texture_spots", EffectMeta(R.string.fx_desc_tx_texture_spots, AllTargets, "texture spots manchas pontos bolinhas textura"))
    put("aurea.generate.texture_ridges", EffectMeta(R.string.fx_desc_tx_texture_ridges, AllTargets, "texture ridges cristas pedra rocha fractal"))
    put("aurea.generate.texture_folded", EffectMeta(R.string.fx_desc_tx_texture_folded, AllTargets, "texture folded dobras tecido metal liquido"))
    put("aurea.generate.texture_flux", EffectMeta(R.string.fx_desc_tx_texture_flux, AllTargets, "texture flux fluxo fios agua torcido"))
    put("aurea.generate.texture_loops", EffectMeta(R.string.fx_desc_tx_texture_loops, AllTargets, "texture loops lacos linhas curvas nivel"))
    put("aurea.generate.texture_plasma", EffectMeta(R.string.fx_desc_tx_texture_plasma, AllTargets, "texture plasma linhas brilho energia"))
    put("aurea.generate.texture_micro", EffectMeta(R.string.fx_desc_tx_texture_micro, AllTargets, "texture micro filamentos fumaca fina"))
    put("aurea.generate.texture_noise_emboss", EffectMeta(R.string.fx_desc_tx_texture_noise_emboss, AllTargets, "texture noise emboss relevo rocha superficie"))
    put("aurea.generate.texture_weave", EffectMeta(R.string.fx_desc_tx_texture_weave, AllTargets, "texture weave trama tecido fios"))
    put("aurea.generate.texture_tiles", EffectMeta(R.string.fx_desc_tx_texture_tiles, AllTargets, "texture tiles ladrilhos azulejo estrelas hexagono padrao"))
    put("aurea.generate.texture_chroma_spiral", EffectMeta(R.string.fx_desc_tx_texture_chroma_spiral, AllTargets, "texture chroma spiral espiral arco iris raios"))
    put("aurea.generate.texture_noise_paint", EffectMeta(R.string.fx_desc_tx_texture_noise_paint, AllTargets, "texture noise paint pintura pinceladas tinta"))
    put("aurea.generate.texture_neurons", EffectMeta(R.string.fx_desc_tx_texture_neurons, AllTargets, "texture neurons neuronios rede fios brilho"))
    put("aurea.generate.caustics", EffectMeta(R.string.fx_desc_r6_caustics, AllTargets, "caustics causticas agua piscina luz rede"))
    put("aurea.generate.laser_beam", EffectMeta(R.string.fx_desc_r6_laser_beam, AllTargets, "laser beam raio feixe luz sabre"))
    put("aurea.stylize.tile_scramble", EffectMeta(R.string.fx_desc_s5_tile_scramble, AllTargets, "tile scramble embaralhar ladrilhos blocos glitch mosaico"))
    put("aurea.stylize.ultra_grain", EffectMeta(R.string.fx_desc_s5_ultra_grain, AllTargets, "ultra grain grao filme ruido pelicula"))
    put("aurea.stylize.etching", EffectMeta(R.string.fx_desc_s5_etching, AllTargets, "etching gravura linhas hachura nota dinheiro"))
    put("aurea.stylize.sketch", EffectMeta(R.string.fx_desc_s5_sketch, AllTargets, "sketch esboco desenho lapis contorno"))
    put("aurea.distort.distort_lens", EffectMeta(R.string.fx_desc_d2_distort_lens, AllTargets, "distort distorcer lente refracao vidro deformar"))
    put("aurea.distort.distort_chroma", EffectMeta(R.string.fx_desc_d2_distort_chroma, AllTargets, "distort chroma distorcer cromatico arco iris lente"))
    put("aurea.distort.distort_rgb", EffectMeta(R.string.fx_desc_d2_distort_rgb, AllTargets, "distort rgb distorcer canais separar cores lente"))
    put("aurea.distort.warp_bubble", EffectMeta(R.string.fx_desc_d2_warp_bubble, AllTargets, "warp bubble bolhas ondular deformar agua"))
    put("aurea.distort.warp_bubble2", EffectMeta(R.string.fx_desc_d2_warp_bubble2, AllTargets, "warp bubble 2 bolhas duplas ondular deformar"))
    put("aurea.light.spot_light", EffectMeta(R.string.fx_desc_l3_spot_light, AllTargets, "spot light refletor holofote luz cone palco"))
    put("aurea.light.drop_shadow", EffectMeta(R.string.fx_desc_l3_drop_shadow, AllTargets, "drop shadow sombra projetada texto"))
    put("aurea.transition.wipe_flux_noise", EffectMeta(R.string.fx_desc_wn2_wipe_flux_noise, AllTargets, "wipe flux cortina fluxo bolhas ruido transicao"))
    put("aurea.transition.wipe_plasma_noise", EffectMeta(R.string.fx_desc_wn2_wipe_plasma_noise, AllTargets, "wipe plasma cortina camadas ruido transicao"))
    put("aurea.stylize.cartoon", EffectMeta(R.string.fx_desc_s6_cartoon, AllTargets, "cartoon desenho animado contorno quadrinhos"))
    put("aurea.stylize.roman_tile", EffectMeta(R.string.fx_desc_s6_roman_tile, AllTargets, "roman tile mosaico romano azulejo pastilha"))
    put("aurea.stylize.crosshatch", EffectMeta(R.string.fx_desc_s6_crosshatch, AllTargets, "crosshatch hachura caneta desenho rabisco"))
    put("aurea.stylize.auto_paint", EffectMeta(R.string.fx_desc_s7_auto_paint, AllTargets, "auto paint pintura pincel oleo van gogh quadro"))
    put("aurea.stylize.cartoon_paint", EffectMeta(R.string.fx_desc_s7_cartoon_paint, AllTargets, "cartoon paint desenho pintado contorno pincel"))
    put("aurea.light.flashbulbs", EffectMeta(R.string.fx_desc_s7_flashbulbs, AllTargets, "flashbulbs flash camera paparazzi estadio"))
    put("aurea.distort.parallax_strips", EffectMeta(R.string.fx_desc_ps_parallax_strips, AllTargets, "parallax strips faixas vidro glitch deslocar"))
    put("aurea.light.edge_rays", EffectMeta(R.string.fx_desc_er_edge_rays, AllTargets, "edge rays raios bordas luz feixe god rays"))
    put("aurea.light.streaks", EffectMeta(R.string.fx_desc_er_streaks, AllTargets, "streaks rastros luz zoom exposicao longa"))
    put("aurea.transition.dissolve_edge_rays", EffectMeta(R.string.fx_desc_dis_edge_rays, AllTargets, "dissolve edge rays dissolver raios luz transicao"))
    put("aurea.transition.dissolve_flashbulbs", EffectMeta(R.string.fx_desc_dis_flashbulbs, AllTargets, "dissolve flashbulbs dissolver flash camera transicao"))
    put("aurea.transition.dissolve_auto_paint", EffectMeta(R.string.fx_desc_dis_auto_paint, AllTargets, "dissolve auto paint dissolver pintura pincel transicao"))
    put("aurea.transition.dissolve_tiles", EffectMeta(R.string.fx_desc_dis_tiles, AllTargets, "dissolve tiles dissolver ladrilhos blocos embaralhar transicao"))
    put("aurea.transition.dissolve_shake", EffectMeta(R.string.fx_desc_d3_shake, AllTargets, "dissolve shake dissolver tremer camera transicao"))
    put("aurea.transition.dissolve_defocus", EffectMeta(R.string.fx_desc_d3_defocus, AllTargets, "dissolve defocus dissolver desfocar lente transicao"))
    put("aurea.color.ocio_transform", EffectMeta(R.string.fx_desc_oc_ocio_transform, AllTargets, "ocio color space espaco de cor aces rec709 rec2020 linear log cineon conversao"))
    put("aurea.generate.night_sky", EffectMeta(R.string.fx_desc_r7_night_sky, AllTargets, "night sky ceu noturno estrelas noite constelacao"))
    put("aurea.generate.dust_particles", EffectMeta(R.string.fx_desc_r7_dust_particles, AllTargets, "dust poeira particulas flutuando ar"))
    put("aurea.light.light_leak_elements", EffectMeta(R.string.fx_desc_ll_light_leak_elements, AllTargets, "light leak vazamento luz filme analogico vintage"))
    put("aurea.generate.aurora_curtain", EffectMeta(R.string.fx_desc_au_aurora_curtain, AllTargets, "aurora boreal luz norte ceu noturno faixa"))
    put("aurea.generate.zap_bolts", EffectMeta(R.string.fx_desc_zp_zap_bolts, AllTargets, "raio eletrico relampago trovao energia zap"))
    put("aurea.transition.dissolve_zap", EffectMeta(R.string.fx_desc_dz_dissolve_zap, AllTargets, "dissolve zap dissolver raio eletrico relampago transicao"))
    put("aurea.generate.bokeh_lights", EffectMeta(R.string.fx_desc_bk_bokeh_lights, AllTargets, "bokeh luzes desfocadas lente bolhas de luz brilho"))
    put("aurea.generate.sparkles", EffectMeta(R.string.fx_desc_sk_sparkles, AllTargets, "faiscas brilho estrelas cintilar glitter raios sparkles"))
    put("aurea.generate.sparkles_color", EffectMeta(R.string.fx_desc_skc_sparkles_color, AllTargets, "faiscas coloridas brilho estrelas cintilar glitter raios cores sparkles color"))
    put("aurea.color.auto_levels", EffectMeta(R.string.fx_desc_tp_auto_levels, AllTargets, "auto levels niveis automaticos correcao rapida contraste"))
    put("aurea.color.auto_contrast", EffectMeta(R.string.fx_desc_tp_auto_contrast, AllTargets, "auto contrast contraste automatico correcao"))
    put("aurea.color.auto_color", EffectMeta(R.string.fx_desc_tp_auto_color, AllTargets, "auto color cor automatica balanco branco neutro correcao"))
    put("aurea.color.equalize", EffectMeta(R.string.fx_desc_tp_equalize, AllTargets, "equalize equalizar histograma tons contraste"))
    put("aurea.color.shadow_highlight", EffectMeta(R.string.fx_desc_tp_shadow_highlight, AllTargets, "shadow highlight sombras realces recuperar contraluz escuro claro hdr"))
    put("aurea.color.tone_balance", EffectMeta(R.string.fx_desc_tp_tone_balance, AllTargets, "color balance equilibrio de cor sombras meios tons realces teal orange"))
    put("aurea.key.spill_advanced", EffectMeta(R.string.fx_desc_tp_spill_advanced, AllTargets, "spill suppressor vazamento verde azul chroma key tela verde fundo"))
    put("aurea.blur.compound", EffectMeta(R.string.fx_desc_tp_compound_blur, AllTargets, "compound blur desfoque composto mapa profundidade foco camada"))
    put("aurea.restore.dust_scratches", EffectMeta(R.string.fx_desc_tp_dust_scratches, AllTargets, "dust scratches poeira riscos ruido limpar restaurar filme"))
    put("aurea.generate.radio_waves", EffectMeta(R.string.fx_desc_tp_radio_waves, AllTargets, "radio waves ondas circulos pulso sonar sinal estrela explosao"))
    put("aurea.light.contour_lights", EffectMeta(R.string.fx_desc_tp_contour_lights, AllTargets, "vegas contorno luz correndo neon letreiro luminoso borda animada"))
    put("aurea.generate.scribble", EffectMeta(R.string.fx_desc_tp_scribble, AllTargets, "scribble rabisco desenho mao lapis giz preencher tremido"))
    put("aurea.generate.write_on", EffectMeta(R.string.fx_desc_tp_write_on, AllTargets, "write on escrever pincel assinatura caligrafia revelar traco"))
    put("aurea.generate.path_stroke", EffectMeta(R.string.fx_desc_tp_path_stroke, AllTargets, "stroke traco caminho mascara linha desenhar revelar"))
    put("aurea.distort.curl_flow", EffectMeta(R.string.fx_desc_tp_curl_flow, AllTargets, "curl noise fluxo redemoinho fumaca tinta liquido derreter turbulencia"))
    put("aurea.audio.voice_changer", EffectMeta(R.string.fx_desc_tp_voice_changer, SoundTargets, "voz voice changer pitch tom grossa fina robo monstro esquilo radio"))
    put("aurea.audio.leveler", EffectMeta(R.string.fx_desc_tp_leveler, SoundTargets, "nivelar volume compressor compressao dialogo fala voz loudness"))
}

/** As chaves dos efeitos de SOM (espelho de `audio::fx_keys`). */
object AudioFxKeys {
    const val Backwards = "aurea.audio.backwards"
    const val Delay = "aurea.audio.delay"
    const val FlangeChorus = "aurea.audio.flange_chorus"
    const val HighLowPass = "aurea.audio.high_low_pass"
    const val StereoMixer = "aurea.audio.stereo_mixer"
    const val Modulator = "aurea.audio.modulator"
    const val ParametricEq = "aurea.audio.parametric_eq"
    const val Reverb = "aurea.audio.room_reverb"
    const val Tone = "aurea.audio.tone"
}



/** Descrição, alvos e palavras extras de um efeito. */
class EffectMeta(
    @StringRes val description: Int,
    val targets: List<EffectTarget> = AllTargets,
    val keywords: String = "",
)

/**
 * A descrição de gente. Efeito sem ficha não fica mudo: diz o que ele é.
 *
 * @Composable porque a frase padrão é texto de interface — e ela leva a
 * CATEGORIA dentro, que é rótulo traduzido, não o nome que o motor publica.
 */
@Composable
fun effectDescription(typeId: Int, category: String): String =
    Table[typeId]?.let { stringResource(it.description) }
        // Plugin (0.3.0): a descrição do plugin.json, no idioma do app.
        ?: PluginTexts.description(typeId, androidx.compose.ui.platform.LocalConfiguration.current.locales[0].toLanguageTag())
        ?: stringResource(R.string.effect_default_description, effectCategoryLabel(category))

/** Onde ele funciona. Fora da tabela, em todo lugar (é o que o motor faz). */
fun effectTargets(typeId: Int): List<EffectTarget> = Table[typeId]?.targets ?: AllTargets

/** A linha curta de compatibilidade: "Vídeo, imagem e pré-composição". */
@Composable
fun effectCompatibilityLine(typeId: Int): String = when (val t = effectTargets(typeId)) {
    AllTargets -> stringResource(R.string.effect_any_layer)
    else -> t.map { stringResource(it.label) }.joinToString(", ")
}

/**
 * A linha de custo do cartão: "Desfoque · pesado para o celular".
 *
 * Sem custo acima do normal é só a categoria — a frase inteira existe porque a
 * montagem com `·` e a palavra "para o celular" são texto de interface.
 */
@Composable
fun effectCostLine(category: String, cost: Int): String {
    val label = effectCategoryLabel(category)
    return if (cost > 1) stringResource(R.string.effect_cost_heavy, label) else label
}

/**
 * O RÓTULO de uma categoria, no idioma do app.
 *
 * A categoria em si é IDENTIDADE do motor (a string "Distorcer" viaja no
 * catálogo e no `.aurea`): o que muda é só o que o usuário lê. Categoria que a
 * UI ainda não conhece cai no próprio nome — melhor um rótulo em português do
 * que um espaço vazio.
 */
@Composable
fun effectCategoryLabel(category: String): String = when (normalizeSearch(category)) {
    "distorcer" -> stringResource(R.string.cat_distort)
    "glitch" -> stringResource(R.string.cat_glitch)
    "estilizar" -> stringResource(R.string.cat_stylize)
    "cor" -> stringResource(R.string.cat_colour)
    "luz", "glow e luz" -> stringResource(R.string.cat_light)
    "desfoque" -> stringResource(R.string.cat_blur)
    "ruido" -> stringResource(R.string.cat_noise)
    "nitidez" -> stringResource(R.string.cat_sharpen)
    "tempo" -> stringResource(R.string.cat_time)
    "transicao" -> stringResource(R.string.cat_transition)
    "recorte" -> stringResource(R.string.cat_cutout)
    "composicao" -> stringResource(R.string.fxs_compositing)   // 1.2.5: Compor com o original e o lote Composição
    "gerar" -> stringResource(R.string.cat_generate)
    "utilitario" -> stringResource(R.string.cat_utility)
    "controles de expressao" -> stringResource(R.string.cat_expr)
    "pattern" -> stringResource(R.string.cat_pattern)
    "repetir", "repeat" -> stringResource(R.string.fxui_group_repeat)
    "audio" -> stringResource(R.string.cat_audio)
    "plugins" -> stringResource(R.string.fxui_group_plugins)
    // Ferramentas que viraram efeito (EffectTool): categoria em pt fixa.
    "texto" -> stringResource(R.string.panel_texto)
    "rastreio" -> stringResource(R.string.panel_rastreio)
    "mascara" -> stringResource(R.string.sh_dock_mask)
    "ferramentas" -> stringResource(R.string.fn_group_aurea_tools)   // funções do AUREA (13/11/2026)
    // Efeitos mais novos publicam a categoria em inglês: traduz igual.
    "distort" -> stringResource(R.string.cat_distort)
    "light" -> stringResource(R.string.cat_light)
    "color" -> stringResource(R.string.cat_colour)
    "stylize" -> stringResource(R.string.cat_stylize)
    "generate" -> stringResource(R.string.cat_generate)
    "keying" -> stringResource(R.string.cat_cutout)
    "text" -> stringResource(R.string.panel_texto)
    "transform" -> stringResource(R.string.panel_transformar)
    // Progresso do desenho (0.2.5): o mesmo "Desenho" da aba de adicionar.
    "desenho", "drawing" -> stringResource(R.string.sh_add_tab_draw)
    else -> category
}

/** Categorias do catálogo, na ordem do navegador. */
fun effectCategories(catalog: List<EffectCatalogEntry>): List<String> {
    val names = catalog.map { it.category }.distinct()
    return names.sortedWith(
        compareBy(
            { n -> EffectCategoryOrder.indexOf(n).let { if (it < 0) EffectCategoryOrder.size else it } },
            { n -> n.lowercase() },
        ),
    )
}

/**
 * Os efeitos agrupados por categoria, na ordem das fichas e por nome humano.
 *
 * A ordenação NÃO pode depender do idioma (senão a lista se reordena ao trocar
 * de língua): dentro da categoria vale a ordem em que a tabela humana declara
 * os efeitos, e o nome do motor decide o que não está na tabela.
 */
fun arrangeCatalog(catalog: List<EffectCatalogEntry>, categories: List<String>): List<EffectCatalogEntry> =
    catalog.sortedWith(compareBy({ categories.indexOf(it.category) }, { effectNameRank(it.typeId) }, { it.name }))

/** Ícone da categoria — o rótulo visual do cartão (não é a prévia). */
fun categoryGlyph(category: String): Char = when (normalizeSearch(category)) {
    "cor" -> CupertinoGlyph.ColorFilter
    "desfoque" -> CupertinoGlyph.DropFill
    "luz", "glow e luz" -> CupertinoGlyph.Sparkles
    "estilizar" -> CupertinoGlyph.SquareGrid2x2
    "distorcer" -> CupertinoGlyph.Move
    "recorte" -> CupertinoGlyph.Scissors
    "tempo", "transicao" -> CupertinoGlyph.Timer
    "ruido" -> CupertinoGlyph.Waveform
    "nitidez" -> CupertinoGlyph.Eyedropper
    "glitch" -> CupertinoGlyph.Bolt
    "gerar" -> CupertinoGlyph.WandStars
    "controles de expressao" -> CupertinoGlyph.SliderHorizontal3
    "audio" -> CupertinoGlyph.MusicNote
    "desenho", "drawing" -> CupertinoGlyph.PencilOutline
    else -> CupertinoGlyph.WandStars
}

/**
 * O texto onde a busca procura: nome humano, nome do motor, categoria,
 * sinônimos do painel e a descrição. "vhs" acha o VHS pelo nome; "analogico"
 * acha pela descrição.
 */
@Composable
private fun catalogSearchText(entry: EffectCatalogEntry): String = normalizeSearch(
    listOf(
        effectSearchText(entry.typeId, entry.name, entry.category),
        effectDescription(entry.typeId, entry.category),
        Table[entry.typeId]?.keywords.orEmpty(),
    ).joinToString(" "),
)

/** O que o seletor de categoria mostra. */
sealed interface EffectFilter {
    data object All : EffectFilter
    data object Recent : EffectFilter
    data object Favorite : EffectFilter
    data class Category(val name: String) : EffectFilter
}

/**
 * Os efeitos que passam pelo filtro e pela busca, na ordem de exibição.
 * Busca vazia = o filtro manda; busca cheia = a busca manda (em todo o catálogo).
 */
fun filterCatalog(
    catalog: List<EffectCatalogEntry>,
    sorted: List<EffectCatalogEntry>,
    haystack: Map<Int, String>,
    query: String,
    filter: EffectFilter,
    recents: List<Int>,
    favorites: Set<Int>,
): List<EffectCatalogEntry> {
    val q = normalizeSearch(query)
    if (q.isNotEmpty()) {
        val terms = q.split(' ').filter { it.isNotEmpty() }
        return sorted.filter { e -> terms.all { haystack[e.typeId].orEmpty().contains(it) } }
    }
    return when (filter) {
        EffectFilter.All -> sorted
        EffectFilter.Recent -> recents.mapNotNull { id -> catalog.firstOrNull { it.typeId == id } }
        EffectFilter.Favorite -> sorted.filter { it.typeId in favorites }
        is EffectFilter.Category -> sorted.filter { it.category == filter.name }
    }
}

/**
 * Índice de busca do catálogo inteiro.
 *
 * O texto indexado é LOCALIZADO (nome humano e descrição vêm do catálogo do
 * idioma), então isto precisa de contexto composable — e o `remember` é
 * chaveado no IDIOMA: trocar de idioma reindexa a busca, senão "blur" não
 * acharia nada depois de mudar para inglês.
 *
 * A parte cara (`normalizeSearch`, que passa regex em cada descrição) fica
 * DENTRO do `remember`; a montagem das frases, que `stringResource` obriga a
 * fazer fora, é só concatenação.
 */
@Composable
fun catalogHaystack(catalog: List<EffectCatalogEntry>): Map<Int, String> {
    val locale = androidx.compose.ui.platform.LocalConfiguration.current.locales[0]
    val parts = catalog.associate { e ->
        e.typeId to listOf(
            effectDisplayName(e.typeId, e.name),
            e.name,
            e.category,
            Table[e.typeId]?.keywords.orEmpty(),
            effectDescription(e.typeId, e.category),
            com.aurea.aurea.editor.panels.tileSearchTerms(e.typeId, androidx.compose.ui.platform.LocalContext.current.resources),
        ).joinToString(" ")
    }
    return remember(catalog, locale) { parts.mapValues { (_, text) -> normalizeSearch(text) } }
}

// --- A tela "Adicionar efeito": grupos e ferramentas --------------------------

/** O rótulo de uma ferramenta-efeito, no idioma do app. */
@StringRes
fun toolLabelRes(tool: EffectTool): Int = when (tool) {
    EffectTool.Captions -> R.string.fxui_tool_captions
    EffectTool.CameraTrack -> R.string.fxui_tool_camera_track
    EffectTool.Mask -> R.string.fxui_tool_mask
    EffectTool.Animation -> R.string.la_animators
    EffectTool.Tracking -> R.string.trk_motion_title
    EffectTool.PreciseCut -> R.string.fn_tool_precise_cut
    EffectTool.Puppet -> R.string.fx_name_puppet
    EffectTool.RigMocap -> R.string.fn_tool_rig
    EffectTool.ShapeOperators -> R.string.edt_vec_operators
    EffectTool.Layer3D -> R.string.fn_tool_layer3d
    EffectTool.LayerOptions -> R.string.fn_tool_layer_options
    EffectTool.AreaDeepLight -> R.string.deep_light_title
    EffectTool.DepthScene -> R.string.depth_scene_title
    EffectTool.Live2D -> R.string.l2d_title
    EffectTool.TextLayout -> R.string.fn_text_layout
    EffectTool.Bones -> R.string.bones2d_title
}

/** O desenho da ferramenta no cartão (ela não tem prévia renderizada). */
fun toolGlyph(tool: EffectTool): Char = when (tool) {
    EffectTool.Captions -> CupertinoGlyph.CaptionsBubble
    EffectTool.CameraTrack -> com.aurea.aurea.ui.theme.CupertinoGlyph.Camera
    EffectTool.Mask -> CupertinoGlyph.PencilOutline
    EffectTool.Animation -> CupertinoGlyph.Sparkles
    EffectTool.Tracking -> com.aurea.aurea.editor.ShellGlyph.Viewfinder
    EffectTool.PreciseCut -> CupertinoGlyph.Scissors
    EffectTool.Puppet -> CupertinoGlyph.PersonCropCircle
    EffectTool.RigMocap -> CupertinoGlyph.Person3
    EffectTool.ShapeOperators -> CupertinoGlyph.Scribble
    EffectTool.Layer3D -> CupertinoGlyph.Cube
    EffectTool.LayerOptions -> CupertinoGlyph.SliderHorizontal3
    EffectTool.AreaDeepLight -> CupertinoGlyph.Lightbulb
    EffectTool.DepthScene -> CupertinoGlyph.Cube
    EffectTool.Live2D -> CupertinoGlyph.PersonCropCircle
    EffectTool.TextLayout -> CupertinoGlyph.DocText
    EffectTool.Bones -> CupertinoGlyph.Person3
}

/** O nome que o cartão mostra: o da ferramenta traduzido, ou o do efeito. */
@Composable
fun pickerEntryName(entry: EffectCatalogEntry): String =
    effectToolOf(entry.typeId)?.let { stringResource(toolLabelRes(it)) } ?: effectDisplayName(entry.typeId, entry.name)

/** O rótulo do ladrilho de um grupo. */
@StringRes
fun effectGroupLabelRes(group: EffectGroup): Int = when (group) {
    EffectGroup.AureaTools -> R.string.fn_group_aurea_tools
    EffectGroup.ColorLight -> R.string.fxui_group_color_light
    EffectGroup.HalosReflections -> R.string.fxui_group_halos_reflections
    EffectGroup.Blur -> R.string.fxui_group_blur
    EffectGroup.Distort -> R.string.fxui_group_distort
    EffectGroup.Motion -> R.string.fxui_group_motion
    EffectGroup.Repeat -> R.string.fxui_group_repeat
    EffectGroup.Visibility -> R.string.fxui_group_visibility
    EffectGroup.Stylize -> R.string.fxui_group_stylize
    EffectGroup.VideoFilm -> R.string.fxui_group_video_film
    EffectGroup.Glitch -> R.string.fxui_group_glitch
    EffectGroup.DrawEdge -> R.string.fxui_group_draw_edge
    EffectGroup.Procedural -> R.string.fxui_group_procedural
    EffectGroup.Matte -> R.string.fxui_group_matte
    EffectGroup.Time -> R.string.fxui_group_time
    EffectGroup.Text -> R.string.fxui_group_text
    EffectGroup.ThreeD -> R.string.fxui_group_3d
    EffectGroup.Audio -> R.string.fxui_group_audio
    EffectGroup.Utility -> R.string.fxui_group_utility
    EffectGroup.Plugins -> R.string.fxui_group_plugins
    EffectGroup.Other -> R.string.fxui_group_other
}

// --- Omega efeitos (navegador, P2-4): ETIQUETAS do catálogo --------------------
//
// Ids estáveis (testTag `effects.search.tag.<id>`, `effects.detail.tag.<id>`) e
// rótulo `om_fxtag_<id>` nos 7 idiomas. A etiqueta vem de três fontes: a
// categoria do motor, o grupo da tela e uma tabela por CHAVE de efeito (o que
// mais ele faz). A mesma tabela está no iOS (EffectsBrowser.swift,
// `fxEffectTags`). Quando o motor ganhar `tags` por efeito, esta tabela sai.

/** As etiquetas, na ordem em que aparecem (sugestões da busca e fichas do detalhe). */
val EffectTagIds: List<String> = listOf(
    "glitch", "glow", "blur", "color", "retro", "distort", "transition", "3d", "text", "mask",
    "noise", "light", "repeat", "motion", "stylize", "time", "audio", "particles", "outline", "shadow",
)

/** O rótulo traduzido de uma etiqueta. */
@StringRes
fun effectTagLabelRes(tag: String): Int? = when (tag) {
    "glitch" -> R.string.om_fxtag_glitch
    "glow" -> R.string.om_fxtag_glow
    "blur" -> R.string.om_fxtag_blur
    "color" -> R.string.om_fxtag_color
    "retro" -> R.string.om_fxtag_retro
    "distort" -> R.string.om_fxtag_distort
    "transition" -> R.string.om_fxtag_transition
    "3d" -> R.string.om_fxtag_3d
    "text" -> R.string.om_fxtag_text
    "mask" -> R.string.om_fxtag_mask
    "noise" -> R.string.om_fxtag_noise
    "light" -> R.string.om_fxtag_light
    "repeat" -> R.string.om_fxtag_repeat
    "motion" -> R.string.om_fxtag_motion
    "stylize" -> R.string.om_fxtag_stylize
    "time" -> R.string.om_fxtag_time
    "audio" -> R.string.om_fxtag_audio
    "particles" -> R.string.om_fxtag_particles
    "outline" -> R.string.om_fxtag_outline
    "shadow" -> R.string.om_fxtag_shadow
    else -> null
}

/** Categoria do motor (normalizada) → etiqueta. */
private val TagByCategory: Map<String, String> = buildMap {
    listOf("cor", "color", "colour").forEach { put(it, "color") }
    listOf("luz", "light", "glow e luz").forEach { put(it, "light") }
    listOf("desfoque", "blur").forEach { put(it, "blur") }
    listOf("distorcer", "distort", "distorcao").forEach { put(it, "distort") }
    put("glitch", "glitch")
    listOf("estilizar", "stylize", "stylise").forEach { put(it, "stylize") }
    listOf("ruido", "noise").forEach { put(it, "noise") }
    listOf("tempo", "time").forEach { put(it, "time") }
    listOf("transicao", "transition").forEach { put(it, "transition") }
    listOf("recorte", "keying", "key", "mascara", "matte").forEach { put(it, "mask") }
    listOf("texto", "text").forEach { put(it, "text") }
    put("3d", "3d")
    listOf("audio", "som", "sound").forEach { put(it, "audio") }
    listOf("desenho", "drawing", "contorno", "edge").forEach { put(it, "outline") }
    listOf("transform", "transformar", "movimento", "motion", "rastreio", "tracking").forEach { put(it, "motion") }
    listOf("repetir", "repeat", "pattern").forEach { put(it, "repeat") }
}

/** Grupo da tela → etiqueta (os grupos que dizem o que o efeito é). */
private val TagByGroup: Map<EffectGroup, String> = mapOf(
    EffectGroup.HalosReflections to "light", EffectGroup.VideoFilm to "retro",
    EffectGroup.DrawEdge to "outline", EffectGroup.Blur to "blur", EffectGroup.Distort to "distort",
    EffectGroup.ThreeD to "3d", EffectGroup.Motion to "motion", EffectGroup.Repeat to "repeat",
    EffectGroup.Matte to "mask", EffectGroup.Text to "text", EffectGroup.Stylize to "stylize",
    EffectGroup.Glitch to "glitch", EffectGroup.Time to "time", EffectGroup.Audio to "audio",
)

/** O que mais cada efeito faz, pela chave estável (o `typeId` é o FNV dela). */
private val TagByKey: Map<Int, List<String>> by lazy {
    val table = mapOf(
        "retro" to listOf(
            "aurea.glitch.vhs", "aurea.glitch.uni_vhs", "aurea.stylize.crt_emulator", "aurea.stylize.film_damage",
            "aurea.stylize.scanlines", "aurea.stylize.jpeg_damage", "aurea.stylize.eight_bit", "aurea.stylize.pix_dither",
            "aurea.time.low_fps", "aurea.stylize.grain", "aurea.stylize.halftone", "aurea.transition.burn_film",
            "aurea.stylize.pixel_encoder", "aurea.time.posterize_reference",
            "aurea.stylize.halftone_dots_mono", "aurea.stylize.halftone_dots_color", "aurea.stylize.halftone_rings", "aurea.stylize.scan_lines_color", "aurea.stylize.scan_lines_mono", "aurea.stylize.grain_film_noise", "aurea.stylize.grain_static_noise"),
        "glow" to listOf(
            "aurea.light.glow", "aurea.light.deep_glow", "aurea.light.glow_scan", "aurea.light.saber",
            "aurea.light.light_burst", "aurea.light.halation", "aurea.light.rays", "aurea.light.sweep",
            "aurea.light.glow_threshold",
            "aurea.light.glow_noise_spread", "aurea.light.glow_darks_spread",
            "aurea.light.glow_rings_color",
            "aurea.light.spot_light", "aurea.light.drop_shadow",
            "aurea.light.edge_rays", "aurea.light.streaks",
            "aurea.light.light_leak_elements"),
        "light" to listOf(
            "aurea.light.spotlight", "aurea.light.lens_flare", "aurea.generate.aurora", "aurea.light.saber",
            "aurea.light.light_burst", "aurea.color.exposure",
            "aurea.light.contour_lights"),
        "noise" to listOf(
            "aurea.generate.fractal_noise", "aurea.stylize.grain", "aurea.stylize.film_damage",
            "aurea.transition.noise_dissolve", "aurea.stylize.scatter", "aurea.distort.turbulence", "aurea.distort.turbulent_displace_reference",
        ),
        "particles" to listOf(
            "aurea.generate.particular", "aurea.transition.disintegrate", "aurea.stylize.ball_grid",
            "aurea.stylize.star_field", "aurea.stylize.scatter", "aurea.generate.constellation", "aurea.3d.shatter",
            "aurea.3d.explode", "aurea.transition.dust",
            "aurea.generate.radio_waves"),
        "shadow" to listOf("aurea.stylize.drop_shadow", "aurea.stylize.drop_shadow_reference", "aurea.distort.slant", "aurea.stylize.bevel_alpha"),
        "outline" to listOf(
            "aurea.stylize.stroke_outline", "aurea.stylize.border", "aurea.stylize.find_edges", "aurea.stylize.find_edges_reference", "aurea.3d.stroke",
            "aurea.draw.drawing_progress", "aurea.light.saber", "aurea.transition.ballpoint",
            "aurea.stylize.edge_colorize", "aurea.stylize.edges_in_direction", "aurea.stylize.edge_detect_double",
            "aurea.light.contour_lights", "aurea.generate.scribble", "aurea.generate.write_on", "aurea.generate.path_stroke"),
        "3d" to listOf(
            "aurea.distort.sphere_wrap", "aurea.distort.cylinder_wrap", "aurea.generate.raster_extrude",
            "aurea.3d.part_transform", "aurea.3d.part_hide", "aurea.3d.part_texture", "aurea.3d.spacing", "aurea.3d.shatter",
            "aurea.3d.deform", "aurea.3d.scatter_surface", "aurea.3d.physics", "aurea.3d.force_field", "aurea.camera.motion",
            "aurea.3d.explode", "aurea.3d.stroke", "aurea.shape3d.layout", "aurea.shape3d.cloud", "aurea.generate.aurora", "aurea.generate.constellation",
            "aurea.ai.depth_map", EffectTool.CameraTrack.key, "aurea.distort.hollow_box",
        ),
        "transition" to listOf(
            "aurea.transition.luma_dissolve", "aurea.distort.ripple_dissolve", "aurea.glitch.dissolve_shake",
            "aurea.transition.disintegrate", "aurea.transition.noise_dissolve",
            "aurea.transition.wipe_circle_shape", "aurea.transition.wipe_rectangle_shape", "aurea.transition.wipe_clock_hands", "aurea.transition.wipe_line_edge", "aurea.transition.wipe_wedge_point", "aurea.transition.wipe_double_wedge", "aurea.transition.wipe_four_wedges", "aurea.transition.wipe_star_points", "aurea.transition.wipe_checker_grid", "aurea.transition.wipe_stripes_band", "aurea.transition.wipe_dots_grid", "aurea.transition.wipe_rings_band", "aurea.transition.wipe_tiles_grid", "aurea.transition.wipe_pixelate_blocks", "aurea.transition.wipe_diffuse_grain", "aurea.transition.dissolve_ease",
            "aurea.transition.dissolve_luma_pattern", "aurea.transition.dissolve_film_gamma", "aurea.transition.dissolve_static_pixels", "aurea.transition.dissolve_speckle_noise", "aurea.transition.dissolve_diffuse_scatter", "aurea.transition.dissolve_blur_cross", "aurea.transition.dissolve_waves_warp", "aurea.transition.dissolve_vortex_warp", "aurea.transition.dissolve_bubble_warp", "aurea.transition.dissolve_distort_gradient", "aurea.transition.dissolve_puddle_rings",
            "aurea.transition.swish_pan_slide", "aurea.transition.card_flip_spin", "aurea.transition.swish_3d_move",
            "aurea.transition.dissolve_glow_flash",
            "aurea.stylize.strip_slide_off", "aurea.transition.strip_slide_reveal",
            "aurea.transition.flutter_cut_frames",
            "aurea.transition.wipe_blobs_noise", "aurea.transition.wipe_clouds_noise", "aurea.transition.wipe_cells_grow", "aurea.transition.wipe_weave_strands", "aurea.transition.wipe_pointalize_cells", "aurea.transition.wipe_bubble_front",
            "aurea.transition.wipe_flux_noise", "aurea.transition.wipe_plasma_noise",
            "aurea.transition.dissolve_edge_rays", "aurea.transition.dissolve_flashbulbs", "aurea.transition.dissolve_auto_paint", "aurea.transition.dissolve_tiles",
            "aurea.transition.dissolve_shake", "aurea.transition.dissolve_defocus",
            "aurea.transition.dissolve_zap"),
        "text" to listOf(EffectTool.Captions.key),
        "mask" to listOf(
            EffectTool.Mask.key, "aurea.key.background_remove", "aurea.key.chroma", "aurea.key.luma", "aurea.key.matte_refine", "aurea.key.rotobrush",
            "aurea.utility.copy_background", "aurea.transform.crop", "aurea.ai.depth_map",
            "aurea.composite.layer_blend_modes", "aurea.composite.math_ops_layers", "aurea.composite.matte_ops_edges", "aurea.composite.matte_ops_comp", "aurea.composite.z_comp_depth", "aurea.composite.edge_flash_light",
            "aurea.key.spill_advanced"),
        "motion" to listOf(
            "aurea.distort.shake", "aurea.time.vector_motion_blur", "aurea.blur.directional", EffectTool.CameraTrack.key,
            "aurea.motion.swing", "aurea.motion.wiggle", "aurea.motion.twitch", "aurea.motion.oscillate.cycles",
            "aurea.generate.radio_waves"),
        "repeat" to listOf("aurea.pattern.checkerboard", "aurea.pattern.hexagonal", "aurea.stylize.mosaic",
            "aurea.distort.tile_shift", "aurea.distort.hex_tile_rotate", "aurea.distort.hex_tile_shift",
            "aurea.distort.flys_eye_rect", "aurea.distort.flys_eye_hex", "aurea.distort.flys_eye_circles", "aurea.distort.kaleido_radial",
            "aurea.generate.grid_lines_plane", "aurea.generate.shape_star_polygon"),
        "color" to listOf("aurea.color.studio_grade", "aurea.color.studio_look",
            "aurea.time.warp_rgb", "aurea.color.color_offset", "aurea.color.threshold_rgb", "aurea.color.rgb_split", "aurea.color.grade",
            "aurea.color.shift_channels",
            "aurea.color.dog_vision", "aurea.color.vintage_2strip", "aurea.color.vintage_3strip", "aurea.color.zebrafy", "aurea.color.zebrafy_color", "aurea.distort.warp_chroma",
            "aurea.color.weighted_mono", "aurea.color.gamma_rgb", "aurea.color.tint_lights_darks", "aurea.color.invert_luma_chroma", "aurea.color.duotone_soft", "aurea.color.tritone", "aurea.color.quadtone_soft", "aurea.color.threshold_soft", "aurea.light.hotspots_threshold", "aurea.color.hue_sat_bright", "aurea.color.clamp_chroma", "aurea.color.channel_switcher", "aurea.color.show_bad_colors",
            "aurea.generate.gradient_linear_two", "aurea.generate.gradient_radial_ellipse", "aurea.generate.gradient_multi_point",
            "aurea.generate.clouds_noise", "aurea.generate.clouds_color_smooth", "aurea.generate.clouds_mult_color", "aurea.generate.clouds_psyko", "aurea.generate.clouds_vortex", "aurea.generate.clouds_perspective",
            "aurea.generate.texture_cells", "aurea.generate.texture_spots", "aurea.generate.texture_ridges", "aurea.generate.texture_folded", "aurea.generate.texture_flux", "aurea.generate.texture_loops", "aurea.generate.texture_plasma", "aurea.generate.texture_micro", "aurea.generate.texture_noise_emboss", "aurea.generate.texture_weave",
            "aurea.generate.texture_tiles", "aurea.generate.texture_chroma_spiral", "aurea.generate.texture_noise_paint", "aurea.generate.texture_neurons",
            "aurea.generate.caustics", "aurea.generate.laser_beam",
            "aurea.color.ocio_transform",
            "aurea.generate.night_sky", "aurea.generate.dust_particles",
            "aurea.generate.aurora_curtain",
            "aurea.generate.zap_bolts",
            "aurea.generate.bokeh_lights",
            "aurea.generate.sparkles",
            "aurea.generate.sparkles_color",
            "aurea.color.auto_levels", "aurea.color.auto_contrast", "aurea.color.auto_color", "aurea.color.equalize", "aurea.color.shadow_highlight", "aurea.color.tone_balance"),
        "distort" to listOf("aurea.glitch.datamosh", "aurea.distort.displacement_map",
            "aurea.distort.warp_waves2", "aurea.distort.warp_puddle", "aurea.distort.warp_puff", "aurea.distort.warp_chroma", "aurea.distort.stretch_frame_edges",
            "aurea.distort.warp_transform_plane", "aurea.distort.warp_corner_pin", "aurea.distort.warp_polar_disk", "aurea.distort.warp_vortex_twist", "aurea.distort.warp_waves_sine", "aurea.distort.warp_fisheye_lens", "aurea.distort.warp_magnify_glass", "aurea.distort.warp_perspective_plane", "aurea.distort.warp_repeat_average",
            "aurea.distort.distort_lens", "aurea.distort.distort_chroma", "aurea.distort.distort_rgb", "aurea.distort.warp_bubble", "aurea.distort.warp_bubble2",
            "aurea.distort.parallax_strips",
            "aurea.distort.curl_flow"),
        "glitch" to listOf(
            "aurea.stylize.pixel_sort", "aurea.stylize.jpeg_damage", "aurea.color.rgb_split", "aurea.stylize.pixel_encoder",
            "aurea.glitch.aurea_mosh", "aurea.stylize.pixel_galatic", "aurea.glitch.video_glitch",
            "aurea.glitch.datamosh", "aurea.time.random_edits", "aurea.color.shift_channels",
        ),
        "time" to listOf("aurea.time.echo", "aurea.time.wide_time", "aurea.enhance.video", "aurea.time.time_displacement_reference",
            "aurea.time.freeze_frames", "aurea.time.get_frame", "aurea.time.jitter_frames", "aurea.time.reverse_edits", "aurea.time.reverse_clip", "aurea.time.repair_frames", "aurea.time.cut_to_dissolve", "aurea.time.time_average", "aurea.time.time_warp_channels", "aurea.time.trails_feedback", "aurea.time.flicker_light",
            "aurea.time.flicker_remove_level", "aurea.time.flicker_remove_color", "aurea.time.flicker_remove_matte", "aurea.time.flicker_remove_matte_color", "aurea.time.flicker_match_level", "aurea.time.flicker_match_color", "aurea.time.flicker_match_matte", "aurea.time.flicker_match_matte_color",
            "aurea.time.motion_detect_frames"),
        "audio" to listOf(
            "aurea.generate.audio_spectrum", "aurea.generate.audio_waveform", "aurea.generate.spectrum_analyzer",
            AudioFxKeys.Tone,
            "aurea.audio.voice_changer", "aurea.audio.leveler"),
        "blur" to listOf("aurea.time.vector_motion_blur", "aurea.blur.vector_blur", "aurea.blur.distort_blur",
            "aurea.blur.filter_box_gauss", "aurea.blur.channel_amounts", "aurea.blur.chroma_split", "aurea.blur.line_direction", "aurea.blur.soft_focus_glow", "aurea.blur.median_window",
            "aurea.blur.sharpen_detail_bands", "aurea.blur.edge_aware_domain", "aurea.blur.grain_remove_edges", "aurea.blur.deband_diffuse", "aurea.blur.transform_motion_shutter", "aurea.blur.defocus_prism_rings",
            "aurea.blur.rack_defocus_iris", "aurea.blur.edge_soften",
            "aurea.blur.compound", "aurea.restore.dust_scratches"),
        "stylize" to listOf("aurea.stylize.holomatrix", "aurea.stylize.vignette", "aurea.stylize.band_pass",
            "aurea.light.glow_orthicon",
            "aurea.stylize.solarize_fold", "aurea.stylize.bleach_bypass_luma", "aurea.stylize.pseudo_color_hue", "aurea.stylize.vignette_ellipse", "aurea.stylize.mosaic_center",
            "aurea.stylize.edge_detect_single", "aurea.stylize.kaleido_polar_mirror",
            "aurea.stylize.emboss_relief_light", "aurea.stylize.emboss_shiny_relief", "aurea.stylize.emboss_distort_relief", "aurea.stylize.emboss_glass_relief", "aurea.stylize.posterize_levels", "aurea.stylize.diffuse_scatter", "aurea.stylize.zfog_linear_depth", "aurea.stylize.zfog_exponential_depth",
            "aurea.stylize.tile_scramble", "aurea.stylize.ultra_grain", "aurea.stylize.etching", "aurea.stylize.sketch",
            "aurea.stylize.cartoon", "aurea.stylize.roman_tile", "aurea.stylize.crosshatch",
            "aurea.stylize.auto_paint", "aurea.stylize.cartoon_paint", "aurea.light.flashbulbs"),
    )
    val out = HashMap<Int, MutableList<String>>()
    table.forEach { (tag, keys) -> keys.forEach { out.getOrPut(effectTypeId(it)) { ArrayList() } += tag } }
    out
}

/**
 * As etiquetas de um efeito (ou ferramenta), na ordem de [EffectTagIds]: a da
 * categoria do motor, a do grupo da tela e as da tabela por chave. Efeito novo
 * sem nada na tabela ainda ganha a da categoria e a do grupo.
 */
fun effectTags(entry: EffectCatalogEntry): List<String> {
    val found = HashSet<String>()
    TagByCategory[normalizeSearch(entry.category)]?.let { found += it }
    TagByGroup[effectGroupOf(entry)]?.let { found += it }
    TagByKey[entry.typeId]?.let { found += it }
    return EffectTagIds.filter { it in found }
}

/** O glifo do ladrilho quando o grupo não tem prévia (Texto, 3D, Áudio). */
fun effectGroupGlyph(group: EffectGroup): Char = when (group) {
    EffectGroup.AureaTools -> CupertinoGlyph.Wrench
    EffectGroup.ColorLight, EffectGroup.HalosReflections -> CupertinoGlyph.Sparkles
    EffectGroup.Blur -> CupertinoGlyph.DropFill
    EffectGroup.Distort, EffectGroup.Motion -> CupertinoGlyph.Move
    EffectGroup.Repeat -> CupertinoGlyph.SquareGrid2x2
    EffectGroup.Visibility -> CupertinoGlyph.Sparkles
    EffectGroup.Stylize -> CupertinoGlyph.SquareGrid2x2
    EffectGroup.Glitch -> CupertinoGlyph.Bolt
    EffectGroup.VideoFilm -> CupertinoGlyph.Film
    EffectGroup.DrawEdge -> CupertinoGlyph.PencilOutline
    EffectGroup.Procedural -> CupertinoGlyph.WandStars
    EffectGroup.Matte -> CupertinoGlyph.Scissors
    EffectGroup.Time -> CupertinoGlyph.Timer
    EffectGroup.Text -> CupertinoGlyph.CaptionsBubble
    EffectGroup.Audio -> CupertinoGlyph.MusicNote
    EffectGroup.Utility -> CupertinoGlyph.SliderHorizontal3
    EffectGroup.ThreeD, EffectGroup.Other -> CupertinoGlyph.WandStars
    EffectGroup.Plugins -> CupertinoGlyph.SquareStack3dUp
}
