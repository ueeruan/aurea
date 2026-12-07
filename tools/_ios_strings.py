# Gera engine/platform/ios/app/AureaStrings.swift a partir do catalogo do
# Android (values/ = pt-BR, values-en/ = ingles). As chaves usadas sao as MESMAS.
import io
from pathlib import Path
import re
import xml.etree.ElementTree as ET

ROOT = str(Path(__file__).resolve().parent.parent)
PT = ROOT + r"\android\app\src\main\res\values\strings.xml"
EN = ROOT + r"\android\app\src\main\res\values-en\strings.xml"
OUT = ROOT + r"\engine\platform\ios\app\AureaStrings.swift"

KEYS = [
    'pn_t3d_preset_ink_poster', 'trk_surface_quick', 'trk_surface_hint', 'trk_show_advanced', 'trk_hide_advanced', 'autobeat_hint', 'autobeat_source', 'autorig2d_action', 'autorig2d_busy', 'autorig2d_no_pose', 'autorig2d_existing',
    "export_range_content", "export_range_full",
    "real_camera_title", "real_camera_hint", "real_camera_record", "real_camera_stop", "real_camera_recording",
    "real_camera_recenter", "real_camera_invert", "real_camera_sensitivity", "real_camera_done", "real_camera_no_sensor",
    "roto_frame_ready", "roto_frame_pending", "roto_clip_status", "roto_failed", "roto_view_label",
    "roto_view_final", "roto_view_overlay", "roto_view_mask", "roto_propagate_count",
    "consent_title", "consent_accept", "consent_body",
    'pack_text_0', 'pack_text_1', 'pack_text_2', 'pack_text_3', 'pack_text_4', 'pack_text_5',
    'scene_studio', 'scene_none', 'scene_dark', 'scene_product', 'scene_sky', 'scene_floor', 'scene_quality', 'scene_auto', 'scene_low', 'scene_medium', 'scene_high', 'scene_ultra', 'scene_tonemap', 'scene_exposure', 'scene_bloom', 'social_title', 'social_body', 'social_open_error',
    "text_options", "text_content_3d_required", "text_content_save_failed",
    "pn_t3d_preset_cinematic",
    "world_embers", "world_snow", "world_bokeh", "world_fountain", "world_purple_crystals", "environment_texture", "environment_background", "environment_hint",
    "donation_launch_question", "donation_launch_yes", "donation_launch_later",
    "release_notes_title", "release_notes_body", "am_import_lossless_required", "am_import_read_failed",
    # comum
    "common_cancel", "common_delete", "common_duplicate", "common_remove", "common_rename",
    "common_save", "common_search", "common_open", "common_irreversible",
    # home
    "home_presets_short", "home_community_title", "home_community_caption_hint", "home_downloaded",
    "home_download", "home_downloading", "home_search_presets", "home_search_action", "home_retry",
    "home_no_presets", "home_community_unavailable", "home_preset_saved", "home_preset_parts_saved",
    "t3d_letters", "t3d_whole_object", "t3d_enable_letters",
    "home_tab_start", "home_tab_projects", "home_tab_settings",
    "home_title_start", "home_title_projects", "home_search_projects", "home_search_hint",
    "home_new_project", "home_no_projects", "home_no_projects_hint", "home_no_results",
    "home_sort_title", "home_ver_todos", "greeting_morning", "greeting_afternoon", "greeting_evening",
    "home_sort_recent", "home_sort_name", "home_sort_longest", "home_sort_created", "home_sort_size",
    "home_project_count", "home_continue", "home_continue_action", "home_import_media",
    "home_empty_hint", "home_selected_count", "home_select_all", "home_clear_selection",
    "home_clear_search",
    # casca do editor
    "editor_abrir", "editor_exportar", "editor_desfazer", "editor_refazer",
    "editor_reproduzir", "editor_pausar", "editor_voltar_editor", "editor_mais",
    "editor_projeto_cbe9", "editor_previa", "editor_tela_cheia", "editor_sair_tela_cheia",
    "editor_adicionar_camada", "editor_nenhum", "editor_projetos",
    "editor_quadro_atras_segure_inicio", "editor_quadro_frente_segure_fim",
    "editor_keyframe_anterior_segure_inicio", "editor_proximo_keyframe_segure_fim",
    "editor_repeticao_ligada_segure_desligar", "editor_reproduzir_segure_repetir",
    "editor_desligar_som_segure_volume", "editor_som_desligado_toque_ligar_segure_volume",
    "editor_voltar_composicao_principal", "editor_toque_num_objeto_tela_editar",
    "editor_selecione_menos_duas_camadas", "editor_selecionar_todas_camadas",
    "editor_limpar_selecao", "editor_cancelar_selecao", "editor_camada_bloqueada",
    "editor_camada_bloqueada_desbloqueie_editar",
    # operacoes de camada
    "editor_agrupar", "editor_desagrupar", "editor_duplicar_camada", "editor_excluir_camada",
    "editor_copiar_camada", "editor_copiar_efeitos", "editor_colar_efeitos",
    "editor_copiar_estilo", "editor_colar_estilo", "editor_copiar_keyframes_cabecote",
    "editor_colar_keyframes_cabecote", "editor_dividir_cabecote", "editor_mais_acoes_camada",
    "editor_mesclagem_opacidade_efeitos_cores", "editor_estilo_efeitos", "editor_keyframes",
    "editor_aparar_inicio_cabecote", "editor_aparar_fim_cabecote", "editor_puxar_cabecote",
    "editor_alinhar_esquerda_tela", "editor_alinhar_direita_tela", "editor_alinhar_topo_tela",
    "editor_alinhar_base_tela", "editor_centralizar_horizontal", "editor_centralizar_vertical",
    "editor_distribuir_horizontal_vaos_iguais", "editor_distribuir_vertical_vaos_iguais",
    "editor_agrupar_camadas_escolhidas", "editor_trazer_frente", "editor_enviar_tras",
    "editor_mostrar_camada", "editor_ocultar_camada", "editor_bloquear_camada",
    "editor_desbloquear_camada", "editor_renomear", "editor_etiqueta", "editor_guia_nao_exporta",
    "editor_camada_ajuste", "editor_solo", "editor_extrair_audio", "editor_remover_espacos_vazios",
    "editor_buscar_camadas", "editor_nome_ou_texto_camada",
    # abas da doca / paineis
    "sh_dock_transform", "sh_dock_effects", "sh_dock_opacity_blend", "sh_dock_edit_text",
    "sh_dock_edit_shape", "sh_dock_mask", "sh_dock_particles", "sh_dock_presets",
    "sh_dock_environment", "sh_dock_captions", "sh_dock_color_fill", "sh_dock_edit_vector",
    "panel_transformar", "panel_ajustar", "panel_largura", "panel_altura", "panel_centro",
    "panel_preencher", "panel_voltar_padrao", "panel_adicionar_expressao",
    "panel_deslize_mover_camada", "panel_deslize_mover_toque_z_profundidade",
    "panel_esconder_x_y_z_3d", "panel_mostrar_x_y_z_3d",
    "panel_adicionar_efeito", "panel_efeitos_camada", "panel_este_efeito_nao_tem_ajustes",
    "panel_opacidade", "panel_redefinir", "panel_remover_efeito", "panel_mover_cima",
    "panel_mover_baixo", "panel_ligar_efeito", "panel_desligar_efeito",
    # 3D
    "panel_material", "panel_cor", "panel_intensidade", "panel_exposicao",
    "panel_luz_ambiente", "panel_ambiente_do_objeto", "panel_do_projeto", "panel_proprio",
    "panel_estudio_neutro", "panel_imagem_ambiente", "panel_trocar_imagem", "panel_alinhamento",
    "pn_text3d_title", "pn_text3d_placeholder", "pn_depth", "pn_env_light_hint",
    # export
    "editor_formato", "editor_resolucao", "editor_qualidade", "editor_duracao",
    "editor_quadros_segundo", "editor_h_264_abre_qualquer_aparelho_rede",
    "editor_hevc_arquivo_menor_mesma_qualidade_alguns", "editor_mantenha_aurea_aberto_ate_terminar",
    "editor_video_pronto", "editor_salvando_galeria", "editor_salvando", "editor_tamanho_estimado",
    "editor_video", "editor_nenhum_app_abre_video", "editor_abrir",
    "sh_export_progress", "sh_export_above_device", "sh_export_fps_from_project",
    "unit_megabyte", "unit_gigabyte",
    # novo projeto (o mesmo catalogo do ProjectSpec.kt)
    "aspect_hint_tv", "aspect_hint_reels", "aspect_hint_feed", "aspect_hint_instagram",
    "aspect_hint_classic", "aspect_free", "aspect_free_hint",
    "new_project_title", "new_project_free", "new_project_width", "new_project_height",
    "new_project_name", "new_project_name_hint", "new_project_untitled", "new_project_create",
    "editor_nome_camada",
    # ajustes / aparelho
    "settings_group_language", "settings_language", "settings_language_system",
    "settings_group_device", "settings_device_auto", "settings_device_auto_note",
    "settings_group_general", "settings_dev_tools", "settings_dev_on", "settings_dev_off",
    "settings_technology",
    # usadas pelos paineis e pela casca (auditadas por check_api_swift.py)
    "editor_cor", "editor_foto", "editor_musica_ou_som", "editor_escala", "editor_rotacao",
    "editor_rastreio", "panel_digite_texto", "home_title_settings", "settings_aspect",
    "settings_resolution", "settings_fps", "panel_este_efeito_saiu_catalogo_ele_nao",
    "panel_cor_brilho_metalico_rugosidade_vem_arquivo",
]
KEYS = list(dict.fromkeys(KEYS))


def load(path, only_shared=False):
    # strings.xml + strings_<area>.xml da mesma pasta (cada area com chaves proprias).
    path = Path(path)
    out = {}
    for extra in [path] + sorted(path.parent.glob("strings_*.xml")):
        out.update(load_one(extra, only_shared))
    return out


def load_one(path, only_shared=False):
    tree = ET.parse(path)
    out = {}
    for node in tree.getroot().findall("string"):
        name = node.get("name")
        if not name or (only_shared and node.get("translatable") != "false"):
            continue
        out[name] = android_unescape("".join(node.itertext()))
    return out


def android_unescape(text):
    """Escapes do aapt dentro de <string>/<item>: \\' \\" \\n e \\uXXXX.

    O \\uXXXX importa no árabe: um isolamento bidi (U+2066..U+2069) escrito
    como escape no XML tem de virar o caractere invisível no Swift, não o texto
    "\\u2068" na tela.
    """
    text = re.sub(r"\\u([0-9a-fA-F]{4})", lambda m: chr(int(m.group(1), 16)), text)
    return text.replace("\\'", "'").replace('\\"', '"').replace("\\n", "\n")


def swift_literal(text):
    out = []
    for ch in text:
        if ch == "\\":
            out.append("\\\\")
        elif ch == '"':
            out.append('\\"')
        elif ch == "\n":
            out.append("\\n")
        elif ch == "\t":
            out.append("\\t")
        else:
            out.append(ch)
    return '"' + "".join(out) + '"'


def to_swift_format(text):
    """printf do Android -> printf do Foundation.

    `%1$s` no Android e uma STRING; no Foundation o especificador de objeto e
    `%@`. `%1$d` com um Int do Swift (64 bits) pede `%1$ld`, senao o Foundation
    le so 32 bits do registrador. `%` solto continua `%`.
    """
    def fix(m):
        idx = (m.group(1) + "$") if m.group(1) else ""
        kind = m.group(2)
        if kind == "s":
            return "%" + idx + "@"
        if kind in ("d", "i", "u"):
            return "%" + idx + "l" + kind
        return m.group(0)

    return re.sub(r"%(?:(\d+)\$)?([sdifu])", fix, text)


pt = load(PT)
KEYS = sorted(pt)
languages = [('pt', 'pt-BR', 'Português (Brasil)', 'values'), ('en', 'en', 'English', 'values-en'),
             ('es', 'es', 'Español', 'values-es'), ('ru', 'ru', 'Русский', 'values-ru'),
             ('hi', 'hi', 'हिन्दी', 'values-hi'), ('ar', 'ar', 'العربية', 'values-ar'),
             ('id', 'id', 'Bahasa Indonesia', 'values-id'), ('zh', 'zh-Hans', '简体中文', 'values-b+zh+Hans')]
lines = ['// Generated from the official Android catalogs by tools/_ios_strings.py.',
         '// Do not edit this file; edit the corresponding Android resource.', 'import CoreGraphics', 'import Foundation', '',
         'enum AureaLanguage: String, CaseIterable, Identifiable {', '    case system = "system"']
for code, raw, label, folder in languages:
    lines.append(f'    case {code} = "{raw}"')
lines += ['    var id: String { rawValue }', '    var label: String {', '        switch self {',
          '        case .system: return AureaText.t("settings_language_system")']
for code, raw, label, folder in languages:
    lines.append(f'        case .{code}: return {swift_literal(label)}')
lines += ['        }', '    }', '    static var systemDefault: AureaLanguage { .system }',
          '    static func isSimplifiedChinese(_ language: String) -> Bool {',
          '        let parts = language.lowercased().split(whereSeparator: { $0 == "-" || $0 == "_" })',
          '        guard parts.first == "zh" else { return false }',
          '        let localeParts = parts.dropFirst().prefix { $0.count > 1 }',
          '        let script = localeParts.first { $0.count == 4 }',
          '        let traditionalRegion = localeParts.contains { ["tw", "hk", "mo"].contains($0) }',
          '        return script == "hans" || (script == nil && !traditionalRegion)', '    }',
          '    var resolved: AureaLanguage {', '        guard self == .system else { return self }',
          '        for language in Locale.preferredLanguages {',
          '            let code = language.split(whereSeparator: { $0 == "-" || $0 == "_" }).first?.lowercased()',
          '            if Self.isSimplifiedChinese(language) { return .zh }']
for code, raw, label, folder in languages:
    if code != 'zh':
        lines.append(f'            if code == "{code}" {{ return .{code} }}')
# Idioma do sistema sem catálogo: inglês (como o Android, AppLanguage.wrap),
# não português.
lines += ['            if code == "in" { return .id }', '        }', '        return .en', '    }', '}', '',
          'enum AureaText {', '    static var language: AureaLanguage = .system',
          '    static func english(_ key: String) -> String { en[key] ?? key }',
          '    static func t(_ key: String) -> String {', '        let table: [String: String]',
          '        switch language.resolved {']
for code, raw, label, folder in languages:
    lines.append(f'        case .{code}: table = {code}')
SAFE_FORMAT_SWIFT = r"""    static func t(_ key: String, _ args: CVarArg...) -> String {
        AureaText.format(t(key), args)
    }
    /// 1.0.6: `String(format:)` com argumento do tipo errado derruba o app (%@ com Int
    /// vira objc_msgSend num inteiro: SIGSEGV; argumento a menos lê lixo da pilha).
    /// Cada especificador é conferido com o argumento que consome: inteiro e real passam
    /// como estão, o resto vira texto (%@), e o que não tem argumento some.
    static func format(_ format: String, _ args: [CVarArg]) -> String {
        guard format.contains("%") else { return format }
        let chars = Array(format)
        var out = ""
        var safe: [CVarArg] = []
        var sequential = 0
        var i = 0
        while i < chars.count {
            let c = chars[i]
            if c != "%" { out.append(c); i += 1; continue }
            var j = i + 1
            if j >= chars.count { out += "%%"; break }
            if chars[j] == "%" { out += "%%"; i = j + 1; continue }
            var digits = ""
            var k = j
            while k < chars.count, chars[k].isASCII, chars[k].isNumber { digits.append(chars[k]); k += 1 }
            var position = 0
            if !digits.isEmpty, k < chars.count, chars[k] == "$" { position = Int(digits) ?? 0; j = k + 1 }
            var flags = ""
            while j < chars.count, "-+ #0123456789.".contains(chars[j]) { flags.append(chars[j]); j += 1 }
            while j < chars.count, "hlqLzjt".contains(chars[j]) { j += 1 }
            guard j < chars.count, "@dDiuUxXoOfFeEgGaAcCsSp".contains(chars[j]) else {
                // Não é especificador: o "%" sai literal e o resto segue como texto.
                out += "%%"; i += 1; continue
            }
            let conv = chars[j]
            i = j + 1
            let index: Int
            if position > 0 { index = position - 1 } else { index = sequential; sequential += 1 }
            guard index >= 0, index < args.count else { continue }
            let arg = args[index]
            if "dDiuUxXoO".contains(conv), let value = integer(arg) {
                let base: String = conv == "D" ? "d" : conv == "U" ? "u" : conv == "O" ? "o" : String(conv)
                out += "%" + flags + "ll" + base; safe.append(value)
            } else if "fFeEgGaA".contains(conv), let value = real(arg) {
                out += "%" + flags + String(conv); safe.append(value)
            } else {
                out += "%@"; safe.append(String(describing: arg))
            }
        }
        return String(format: out, arguments: safe)
    }
    private static func integer(_ value: CVarArg) -> Int64? {
        switch value {
        case let v as Int: return Int64(v)
        case let v as Int64: return v
        case let v as Int32: return Int64(v)
        case let v as Int16: return Int64(v)
        case let v as Int8: return Int64(v)
        case let v as UInt: return Int64(truncatingIfNeeded: v)
        case let v as UInt64: return Int64(truncatingIfNeeded: v)
        case let v as UInt32: return Int64(v)
        case let v as UInt16: return Int64(v)
        case let v as UInt8: return Int64(v)
        case let v as Double: return v.isFinite ? Int64(max(-9.0e18, min(9.0e18, v.rounded()))) : 0
        case let v as Float: return v.isFinite ? Int64(max(-9.0e18, min(9.0e18, Double(v).rounded()))) : 0
        case let v as CGFloat: return v.isFinite ? Int64(max(-9.0e18, min(9.0e18, Double(v).rounded()))) : 0
        case let v as NSNumber: return v.int64Value
        default: return nil
        }
    }
    private static func real(_ value: CVarArg) -> Double? {
        switch value {
        case let v as Double: return v
        case let v as Float: return Double(v)
        case let v as CGFloat: return Double(v)
        case let v as Int: return Double(v)
        case let v as Int64: return Double(v)
        case let v as Int32: return Double(v)
        case let v as UInt: return Double(v)
        case let v as UInt64: return Double(v)
        case let v as UInt32: return Double(v)
        case let v as NSNumber: return v.doubleValue
        default: return nil
        }
    }"""
lines += ['        case .system: table = en', '        }', '        return table[key] ?? en[key] ?? key', '    }',
          ]
# 1.0.6: formatação conferida por tipo (ver AureaText.format).
lines += SAFE_FORMAT_SWIFT.splitlines()
lines += ['    static func plural(_ key: String, _ count: Int, _ args: CVarArg...) -> String {',
          '        let lang = language.resolved', '        let n = abs(count)', '        let quantity: String',
          '        switch lang {',
          '        case .ar:',
          '            quantity = n == 0 ? "zero" : n == 1 ? "one" : n == 2 ? "two" : (3...10).contains(n % 100) ? "few" : (11...99).contains(n % 100) ? "many" : "other"',
          '        case .ru:',
          '            quantity = n % 10 == 1 && n % 100 != 11 ? "one" : (2...4).contains(n % 10) && !(12...14).contains(n % 100) ? "few" : n % 10 == 0 || (5...9).contains(n % 10) || (11...14).contains(n % 100) ? "many" : "other"',
          '        case .pt, .hi: quantity = n <= 1 ? "one" : "other"',
          '        case .id, .zh: quantity = "other"',
          '        default: quantity = n == 1 ? "one" : "other"', '        }',
          '        let forms = plurals[lang.rawValue]?[key]',
          '        let english = plurals["en"]?[key]',
          '        let format = forms?[quantity] ?? forms?["other"] ?? english?[n == 1 ? "one" : "other"] ?? english?["other"] ?? key',
          '        return AureaText.format(format, args.isEmpty ? [count] : args)', '    }']
lines += ['    private static func joined(_ parts: [[String: String]]) -> [String: String] {',
          '        var out: [String: String] = [:]',
          '        out.reserveCapacity(parts.reduce(0) { $0 + $1.count })',
          '        for part in parts { out.merge(part) { _, last in last } }',
          '        return out', '    }']
PART_SIZE = 400
plurals = {}
en_table = load(EN)
shared = load(PT, only_shared=True)
import json as _json
IOS_ONLY = {k: v for k, v in _json.load(io.open(Path(ROOT) / 'tools' / 'ios_only_strings.json', encoding='utf-8')).items()
            if not k.startswith('_')}
for code, raw, label, folder in languages:
    path = Path(ROOT) / 'android/app/src/main/res' / folder / 'strings.xml'
    if not path.exists() and code == 'id':
        path = Path(ROOT) / 'android/app/src/main/res/values-id/strings.xml'
    table = load(path)
    # <plurals> de strings.xml e de strings_<area>.xml (o Android lê todos).
    plurals[raw] = {}
    for part in [path] + sorted(path.parent.glob("strings_*.xml")):
        for node in ET.parse(part).getroot().findall('plurals'):
            plurals[raw][node.get('name')] = {item.get('quantity'): to_swift_format(android_unescape(''.join(item.itertext())))
                                              for item in node.findall('item')}
    entries = []
    fallback = pt if code == 'pt' else {**shared, **en_table}
    for key in KEYS:
        text = table.get(key, fallback.get(key))
        if text is not None:
            entries.append('        "%s": %s,' % (key, swift_literal(to_swift_format(text))))
    # Textos que só existem no iOS (sem par no catálogo do Android): sem isto
    # a regeneração os apagava (1.0.3 e 1.0.4) e a tela mostrava a chave crua.
    for key, literal in IOS_ONLY.get(code, {}).items():
        if key not in KEYS:
            entries.append('        "%s": %s,' % (key, literal))
    # 1.1.5: um literal com 10 mil textos passou do limite do compilador da Apple
    # ("unable to type-check this expression in reasonable time"); vai em partes.
    parts = [entries[i:i + PART_SIZE] for i in range(0, len(entries), PART_SIZE)]
    lines.append(f'    private static let {code}: [String: String] = joined([')
    lines += [f'        {code}Part{i},' for i in range(len(parts))]
    lines.append('    ])')
    for i, part in enumerate(parts):
        lines.append(f'    private static var {code}Part{i}: [String: String] {{ [')
        lines += part
        lines.append('    ] }')
lines.append('    private static let plurals: [String: [String: [String: String]]] = [')
for language, table in plurals.items():
    lines.append(f'        {swift_literal(language)}: [')
    for key, forms in table.items():
        lines.append('            ' + swift_literal(key) + ': [' + ', '.join(swift_literal(q) + ': ' + swift_literal(v) for q, v in forms.items()) + '],')
    lines.append('        ],')
lines.append('    ]')
lines += ['}', '']
io.open(OUT, 'w', encoding='utf-8', newline='\n').write('\n'.join(lines))
print(f'AureaStrings.swift: {len(KEYS)} keys, {len(languages)} Android catalogs plus system language')
