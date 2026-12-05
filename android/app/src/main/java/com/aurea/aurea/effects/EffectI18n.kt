package com.aurea.aurea.effects

import android.content.res.Resources
import com.aurea.aurea.R
import com.aurea.aurea.editor.panels.colorParamSpecType
import com.aurea.aurea.engine.EffectParam

// =============================================================================
//  O TEXTO QUE O MOTOR PUBLICA NUM EFEITO, NO IDIOMA DO APP.
//
//  O motor fala pt-BR (rótulo do parâmetro, opções de lista, unidade) e continua
//  assim. A interface traduz pela IDENTIDADE — `typeId` + índice do parâmetro
//  (+ índice da opção) — com a tabela gerada `EffectI18nTable` (chave + id do
//  parâmetro no catálogo do motor → recurso). Sem entrada na tabela, fica o
//  texto do motor: um efeito novo aparece, só não traduzido.
// =============================================================================

/** Unidades que o motor escreve em português; "%", "px", "Hz", "°"... ficam como estão. */
private val UnitRes = mapOf(
    "quadros" to R.string.fxu_frames,
    "px/quadro" to R.string.fxu_px_per_frame,
    "oitavas" to R.string.fxu_octaves,
    "voltas" to R.string.fxu_turns,
)

/** Rótulos do motor que a tabela gerada ainda não alcança (`tools/i18n_effect_catalog.py`). */
private val LabelFallback = mapOf(
    "Disposição" to R.string.fxf_arrangement,
    "Altura" to R.string.fxf_height,
    "Raio do núcleo" to R.string.fxf_core_radius,
    "Força do núcleo" to R.string.fxf_core_strength,
    "Força do halo" to R.string.fxf_halo_strength,
    "Halo em tela" to R.string.fxf_halo_screen,
    "Exposição" to R.string.fxf_exposure,
    "Traços" to R.string.fxf_strokes,
    "Altura máxima" to R.string.fxf_max_height,
    "Espaçamento" to R.string.fxf_spacing,
    "Pino (posição)" to R.string.fxf_pin_position,
)

/** Os parâmetros de um efeito do tipo [typeId] com rótulo, opções e unidade traduzidos. */
internal fun localizeEffectParams(res: Resources, typeId: Int, params: List<EffectParam>): List<EffectParam> {
    val specType = colorParamSpecType(typeId)
    val locale = res.configuration.locales[0].toLanguageTag()
    // Plugin (0.3.0): os textos vêm do plugin.json, no idioma do app.
    return PluginTexts.localize(typeId, params, locale) ?: params.map { p ->
        // 1.1.4: a tradução de uma linha só depende do texto que o motor mandou e
        // da identidade dela; o inspetor relê os parâmetros tocando e a cada passo
        // do arrasto, e cada `getString` custava na main thread. Fica guardada.
        val key = ParamTextKey(locale, typeId, p.index, p.label, p.unit, p.tip, p.section, p.sectionId, p.sectionLabel, p.enumLabels)
        val text = paramTextCache[key] ?: localizeParamText(res, typeId, specType, p).also {
            if (paramTextCache.size >= PARAM_TEXT_CACHE_MAX) paramTextCache.clear()
            paramTextCache[key] = it
        }
        if (text === ParamText.UNCHANGED) p else EffectParam(
            index = p.index, type = p.type, flags = p.flags, min = p.min, max = p.max,
            value = p.value, defaultValue = p.defaultValue, label = text.label, unit = text.unit,
            enumLabels = text.options, animated = p.animated, hardMin = p.hardMin, hardMax = p.hardMax,
            section = p.section, sectionId = p.sectionId, sectionLabel = text.sectionLabel, sectionToggle = p.sectionToggle,
            sectionOpen = p.sectionOpen, tip = text.tip,
            // Omega efeitos (P0-1): a apresentação passa intacta.
            control = p.control, step = p.step, origin = p.origin, enumStyle = p.enumStyle, rowFlags = p.rowFlags,
        )
    }
}

/** O que identifica a tradução de uma linha (idioma + efeito + índice + o texto do motor). */
private data class ParamTextKey(
    val locale: String, val typeId: Int, val index: Int, val label: String, val unit: String, val tip: String,
    val section: Int, val sectionId: String, val sectionLabel: String, val enumLabels: List<String>,
)

/** Os textos traduzidos de uma linha; [UNCHANGED] = a linha fica como o motor mandou. */
private class ParamText(val label: String, val unit: String, val tip: String, val sectionLabel: String, val options: List<String>) {
    companion object { val UNCHANGED = ParamText("", "", "", "", emptyList()) }
}

private val paramTextCache = java.util.concurrent.ConcurrentHashMap<ParamTextKey, ParamText>()
private const val PARAM_TEXT_CACHE_MAX = 4096

/** A tradução de uma linha (a regra de sempre, sem o cache). */
private fun localizeParamText(res: Resources, typeId: Int, specType: Int, p: EffectParam): ParamText {
    val ids = EffectI18nTable.entries[EffectI18nTable.slot(specType, p.index)]
    val unit = UnitRes[p.unit]?.let(res::getString) ?: p.unit
    // Dica (ⓘ) e título da seção: também pela identidade (efeito + índice / ordinal).
    val tip = if (p.tip.isEmpty()) p.tip else EffectI18nTable.tips[EffectI18nTable.slot(specType, p.index)]?.let(res::getString) ?: p.tip
    val sectionName = when {
        p.section <= 0 -> null
        specType != typeId && p.sectionId == "window" -> R.string.grade_window
        else -> EffectI18nTable.sections[EffectI18nTable.slot(specType, p.section)]
    }
    val sectionLabel = sectionName?.let(res::getString) ?: p.sectionLabel
    val fallback = if (ids == null) LabelFallback[p.label] else null
    if (ids == null && fallback == null && unit == p.unit && tip == p.tip && sectionLabel == p.sectionLabel) return ParamText.UNCHANGED
    val label = ids?.let { res.getString(it[0]) } ?: fallback?.let(res::getString) ?: p.label
    // Opções só pela identidade completa: se o motor mudou a lista, fica a dele.
    val options = if (ids != null && ids.size - 1 == p.enumLabels.size) {
        List(p.enumLabels.size) { res.getString(ids[it + 1]) }
    } else {
        p.enumLabels
    }
    return ParamText(label, unit, tip, sectionLabel, options)
}
