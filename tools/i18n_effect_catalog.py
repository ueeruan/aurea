"""Tradução dos textos que o MOTOR publica nos efeitos: rótulo de parâmetro e
opções de lista (enum). O motor fala pt-BR e continua assim; a interface traduz
pela IDENTIDADE — chave do efeito + id do parâmetro (+ índice da opção) — e só
cai no texto do motor se a identidade não estiver na tabela.

Entrada:
  - o catálogo do motor (JSON gravado pelo teste
    `I18n.EffectCatalogHasStableIdsForEveryLabel` com `AUREA_CATALOG_JSON=<arquivo>`);
  - `tools/effect_i18n_texts.json`: {texto pt: {en, es, ru, hi, id, ar}} para os
    textos que ainda não têm recurso;
  - os catálogos do Android e a tabela humana (`EffectsHuman.kt`), cujos rótulos
    escritos à mão têm precedência e são reaproveitados.

Saída (tudo gerado, não editar à mão):
  - `tools/effect_i18n.tsv` — chave, índice, id, opção (-1 = rótulo, -2 = dica
    do parâmetro, -3 = título de seção: índice = ordinal, id = chave da seção),
    recurso.
    É o que o teste do motor `I18n.EveryEffectTextHasEnglish` confere;
  - `android/.../effects/EffectI18nTable.kt` e `engine/platform/ios/app/EffectI18nTable.swift`;
  - recursos `fxl_*` (rótulo) e `fxo_*` (opção) novos nos 7 catálogos.

Uso: `python tools/i18n_effect_catalog.py <catalogo.json>`
     `python tools/i18n_effect_catalog.py <catalogo.json> --todo`  (lista textos sem tradução)
"""
import json
import glob
import os
import re
import sys
import unicodedata
import xml.etree.ElementTree as ET

ROOT = os.path.normpath(os.path.join(os.path.dirname(os.path.abspath(__file__)), ".."))
sys.path.insert(0, os.path.join(ROOT, "tools"))
import i18n_add  # noqa: E402

RES = os.path.join(ROOT, "android", "app", "src", "main", "res")
HUMAN_KT = os.path.join(ROOT, "android/app/src/main/java/com/aurea/aurea/editor/panels/EffectsHuman.kt")
TEXTS = os.path.join(ROOT, "tools", "effect_i18n_texts.json")
TSV = os.path.join(ROOT, "tools", "effect_i18n.tsv")
OUT_KT = os.path.join(ROOT, "android/app/src/main/java/com/aurea/aurea/effects/EffectI18nTable.kt")
OUT_SWIFT = os.path.join(ROOT, "engine/platform/ios/app/EffectI18nTable.swift")
LANGS = [lang for lang in i18n_add.FOLDERS if lang != "pt"]
REUSE_PREFIXES = ("fx_", "afx_", "fxl_", "fxo_", "fx3_", "fx3o_", "core2_fx_", "core2_fxo_", "fx045g_")
REUSE_KEYS = {
    "scene_low", "scene_medium", "scene_high",
    "deep_light_output", "deep_light_legacy", "deep_light_tab_relight",
    "deep_light_pass_alpha", "deep_light_pass_depth", "deep_light_pass_normal",
    "deep_light_pass_base_color", "deep_light_pass_roughness", "deep_light_pass_specular",
    "deep_light_pass_metallic", "deep_light_material", "deep_light_light_type",
    "deep_light_light_directional", "deep_light_light_point", "deep_light_light_distance",
    "deep_light_light_geometry", "deep_light_delight",
    "deep_light_tab_passes", "deep_light_output_maps", "deep_light_base_color_map",
    "deep_light_normal_map", "deep_light_roughness_map", "deep_light_specular_map",
    "deep_light_depth_map", "deep_light_alpha_map", "deep_light_metallic_map",
    "deep_light_invert_depth", "deep_light_invert_linked_map",
}


def load_strings(folder):
    out = {}
    directory = os.path.join(RES, folder)
    paths = [os.path.join(directory, "strings.xml")] + sorted(glob.glob(os.path.join(directory, "strings_*.xml")))
    for path in paths:
        for el in ET.parse(path).getroot():
            if el.tag == "string":
                key = el.get("name")
                if key in out:
                    raise ValueError(f"recurso duplicado: {folder}/{key}")
                text = "".join(el.itertext())
                out[key] = text.replace("\\'", "'").replace('\\"', '"')
    return out


def hand_labels():
    """{chave: {índice: recurso}} dos rótulos escritos à mão em EffectsHuman.kt."""
    with open(HUMAN_KT, encoding="utf-8") as source:
        src = source.read()
    matrix = re.search(r"MatrixLabels = listOf\((.*?)\)", src, re.S)
    matrix = re.findall(r"R\.string\.(\w+)", matrix.group(1)) if matrix else []
    parts = re.split(r'put\(\s*"(aurea\.[a-z0-9_.]+)"', src)
    out = {}
    for i in range(1, len(parts), 2):
        body = parts[i + 1]
        m = {int(a): b for a, b in re.findall(r"(\d+) to ParamHuman\(label = R\.string\.(\w+)", body)}
        if parts[i] == "aurea.color.matrix":
            m.update({k: v for k, v in enumerate(matrix)})
        out.setdefault(parts[i], {}).update(m)
    return out


def slug(text, limit=40):
    s = unicodedata.normalize("NFKD", text).encode("ascii", "ignore").decode().lower()
    s = re.sub(r"[^a-z0-9]+", "_", s).strip("_")
    return (s[:limit].rstrip("_")) or "x"


def main():
    args = [a for a in sys.argv[1:] if not a.startswith("--")]
    todo_only = "--todo" in sys.argv
    with open(args[0], encoding="utf-8") as source:
        catalog = json.load(source)
    texts = {}
    if os.path.exists(TEXTS):
        with open(TEXTS, encoding="utf-8") as source:
            texts = json.load(source)
    catalogs = {lang: load_strings(folder) for lang, folder in i18n_add.FOLDERS.items()}
    pt, en = catalogs["pt"], catalogs["en"]
    hand = hand_labels()

    by_pt = {}
    # O mesmo texto pt pode servir a recursos com inglês diferente ("Quantidade"
    # = "Amount" ou "Count"): guarda todos, na ordem de preferência, e o id do
    # parâmetro desempata (ver `pick`).
    cands = {}
    for key in sorted(pt, key=lambda k: (not k.startswith(("fxl_", "fxo_")), len(k), k)):
        if (key.startswith(REUSE_PREFIXES) or key in REUSE_KEYS) and key in en:
            by_pt.setdefault(pt[key].strip(), key)
            cands.setdefault(pt[key].strip(), []).append(key)

    rows, new, todo = [], {}, []

    def pick(text, pid):
        """O recurso cujo INGLÊS mais se parece com o id do parâmetro (amount →
        "Amount", count → "Count"); empate fica com o preferido de sempre."""
        options = cands.get(text, [])
        if not pid or len(options) < 2:
            return by_pt[text]
        want = set(t for t in re.split(r"[^a-z0-9]+", pid.lower()) if t)

        def score(k):
            return len(want & set(slug(en.get(k, "")).split("_")))

        best = by_pt[text]
        for k in options:
            if score(k) > score(best):
                best = k
        return best

    def resource(text, prefix, pid=None):
        text = text.strip()
        if text in by_pt:
            return pick(text, pid)
        tr = texts.get(text)
        if not tr or not tr.get("en"):
            todo.append(text)
            return None
        # Texto do motor em inglês pode ter um pt próprio ("Seed" → "Semente").
        want = tr.get("pt", text)
        # Recurso que já existe com o MESMO pt e o MESMO inglês (escrito à mão,
        # com outro nome): reaproveita em vez de duplicar.
        for key, value in pt.items():
            if key.startswith(prefix) and value.strip() == want and en.get(key, "").strip() == tr["en"]:
                by_pt[text] = key
                return key
        base = prefix + slug(tr["en"])
        name, n = base, 2
        while (name in pt and pt[name].strip() != want) or (name in new and new[name].get("pt", pt.get(name)) != want):
            name, n = f"{base}_{n}", n + 1
        translations = {"pt": want, **{l: tr[l] for l in LANGS if tr.get(l)}}
        # An existing Portuguese key can still lack an English/localized entry.
        # Android merges every strings_*.xml; never duplicate or replace one.
        missing = {lang: value for lang, value in translations.items() if name not in catalogs[lang]}
        if missing:
            new[name] = missing
        by_pt[text] = name
        return name

    for e in catalog:
        for p in e["params"]:
            if p["hidden"]:
                continue
            res = hand.get(e["key"], {}).get(p["index"])
            if res is None or res not in en:
                res = resource(p["label"], "fxl_", p["id"])
            rows.append((e["key"], p["index"], p["id"], -1, res))
            for k, opt in enumerate(p["enum"]):
                rows.append((e["key"], p["index"], p["id"], k,
                             # "Intensidade" como opção é o canal (Intensity), não a quantidade (Amount).
                             # "Afastar" como opção é repelir (Push away), não deslocar (Shift).
                             "fx_intensidade" if opt.strip() == "Intensidade" else
                             "fxo_force_push" if opt.strip() == "Afastar" else resource(opt, "fxo_")))
            # Dica (ⓘ) do parâmetro: opção -2.
            if p.get("tip"):
                rows.append((e["key"], p["index"], p["id"], -2, resource(p["tip"], "fxt_")))
        # Título de cada seção do painel: opção -3, índice = ordinal.
        for sec in e.get("sections", []):
            rows.append((e["key"], sec["ordinal"], sec["id"], -3, resource(sec["label"], "fxs_")))

    if todo or todo_only:
        for t in dict.fromkeys(todo):
            print(t)
        print(f"{len(set(todo))} texto(s) sem tradução em {os.path.relpath(TEXTS, ROOT)}", file=sys.stderr)
        sys.exit(1 if todo else 0)

    if new:
        per_lang = {}
        for name, tr in new.items():
            for lang, text in tr.items():
                per_lang.setdefault(lang, {})[name] = text
        for lang, entries in per_lang.items():
            i18n_add.apply(lang, entries, only_missing=True)
        print(f"{len(new)} recurso(s) novo(s)")

    with open(TSV, "w", encoding="utf-8", newline="\n") as f:
        f.write("# GERADO por tools/i18n_effect_catalog.py. chave\tindice\tid\topcao(-1=rotulo)\trecurso\n")
        for r in rows:
            f.write("\t".join(str(x) for x in r) + "\n")
    write_kotlin(rows)
    write_swift(rows)
    print(f"{len(rows)} linha(s): {sum(1 for r in rows if r[3] == -1)} rótulos, {sum(1 for r in rows if r[3] >= 0)} opções, "
          f"{sum(1 for r in rows if r[3] == -2)} dicas, {sum(1 for r in rows if r[3] == -3)} seções")


def grouped(rows):
    """[(chave, índice, id, rótulo, [opções])] na ordem do catálogo."""
    out, cur = [], None
    for key, index, pid, opt, res in rows:
        if opt < -1:
            continue   # dica / seção: tabelas próprias (`extras`)
        if opt == -1:
            cur = [key, index, pid, res, []]
            out.append(cur)
        else:
            cur[4].append(res)
    return out


def extras(rows, option):
    """[(chave, índice, id, recurso)] das dicas (-2) ou das seções (-3)."""
    return [(key, index, pid, res) for key, index, pid, opt, res in rows if opt == option]


def write_kotlin(rows):
    groups = grouped(rows)
    lines = [
        "// GERADO por tools/i18n_effect_catalog.py a partir do catálogo do motor — não editar.",
        "// Rótulo e opções de cada parâmetro de efeito pela IDENTIDADE (chave + id do parâmetro).",
        "package com.aurea.aurea.effects",
        "",
        "import com.aurea.aurea.R",
        "",
        "internal object EffectI18nTable {",
        "    /** (typeId << 16 | índice do parâmetro) → [rótulo, opção 0, opção 1, ...] (recursos). */",
        "    val entries: Map<Long, IntArray> by lazy {",
        "        HashMap<Long, IntArray>(" + str(len(groups) * 2) + ").apply {",
    ]
    chunks = [groups[i:i + 120] for i in range(0, len(groups), 120)]
    for n in range(len(chunks)):
        lines.append(f"            part{n}(this)")
    lines += ["        }", "    }", ""]
    for n, chunk in enumerate(chunks):
        lines.append(f"    private fun part{n}(m: HashMap<Long, IntArray>) {{")
        for key, index, pid, label, opts in chunk:
            ids = ", ".join(f"R.string.{r}" for r in [label] + opts)
            lines.append(f'        m.put("{key}", {index}, /* {pid} */ intArrayOf({ids}))')
        lines += ["    }", ""]
    for name, option, doc in (("tips", -2, "(typeId << 16 | índice do parâmetro) → dica (recurso)."),
                              ("sections", -3, "(typeId << 16 | ordinal da seção) → título (recurso).")):
        lines += [f"    /** {doc} */", f"    val {name}: Map<Long, Int> by lazy {{", "        HashMap<Long, Int>().apply {"]
        for key, index, pid, res in extras(rows, option):
            lines.append(f'            put(slot(com.aurea.aurea.editor.panels.effectTypeId("{key}"), {index}), R.string.{res}) // {pid}')
        lines += ["        }", "    }", ""]
    lines += [
        "    private fun HashMap<Long, IntArray>.put(key: String, index: Int, ids: IntArray) {",
        "        put(slot(com.aurea.aurea.editor.panels.effectTypeId(key), index), ids)",
        "    }",
        "",
        "    fun slot(typeId: Int, index: Int): Long = (typeId.toLong() shl 16) or (index.toLong() and 0xFFFF)",
        "}",
        "",
    ]
    with open(OUT_KT, "w", encoding="utf-8", newline="\n") as output:
        output.write("\n".join(lines))


def write_swift(rows):
    groups = grouped(rows)
    lines = [
        "// GERADO por tools/i18n_effect_catalog.py a partir do catálogo do motor — não editar.",
        "// Rótulo e opções de cada parâmetro de efeito pela IDENTIDADE (chave + id do parâmetro).",
        "// Uma linha por parâmetro: chave|índice|id|rótulo|opção 0,opção 1,...",
        "import Foundation",
        "",
        "enum EffectI18nTable {",
        "    /// \"typeId#índice\" → (rótulo, opções) como chaves do AureaText.",
        "    static let entries: [String: (label: String, options: [String])] = {",
        "        var out: [String: (label: String, options: [String])] = [:]",
        "        for line in table.split(separator: \"\\n\") {",
        "            let f = line.split(separator: \"|\", omittingEmptySubsequences: false).map(String.init)",
        "            guard f.count == 5, let index = Int(f[1]) else { continue }",
        "            let options = f[4].isEmpty ? [] : f[4].split(separator: \",\").map(String.init)",
        "            out[\"\\(fxEffectTypeId(f[0]))#\\(index)\"] = (f[3], options)",
        "        }",
        "        return out",
        "    }()",
        "",
        "    private static let table = \"\"\"",
    ]
    for key, index, pid, label, opts in groups:
        lines.append(f"    {key}|{index}|{pid}|{label}|{','.join(opts)}")
    lines += ['    """', ""]
    # Dicas (ⓘ) e títulos de seção: "typeId#índice" / "typeId#ordinal" → chave do AureaText.
    for name, option, doc in (("tips", -2, "dica do parâmetro"), ("sections", -3, "título da seção (índice = ordinal)")):
        lines += [f"    /// \"typeId#índice\" → {doc}.",
                  f"    static let {name}: [String: String] = {{",
                  "        var out: [String: String] = [:]",
                  f"        for line in {name}Table.split(separator: \"\\n\") {{",
                  "            let f = line.split(separator: \"|\", omittingEmptySubsequences: false).map(String.init)",
                  "            guard f.count == 4, let index = Int(f[1]) else { continue }",
                  "            out[\"\\(fxEffectTypeId(f[0]))#\\(index)\"] = f[3]",
                  "        }",
                  "        return out",
                  "    }()",
                  "",
                  f'    private static let {name}Table = """']
        for key, index, pid, res in extras(rows, option):
            lines.append(f"    {key}|{index}|{pid}|{res}")
        lines += ['    """', ""]
    lines += ["}", ""]
    with open(OUT_SWIFT, "w", encoding="utf-8", newline="\n") as output:
        output.write("\n".join(lines))


if __name__ == "__main__":
    main()
