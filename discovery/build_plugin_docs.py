"""Gera discovery/plugin_docs_data.js a partir de docs/plugins (a fonte única).

O AureaMCP serve a documentação de plugins ao agente (plugin_docs.js). Rode depois
de mudar docs/plugins e antes do deploy:

    python discovery/build_plugin_docs.py            grava
    python discovery/build_plugin_docs.py --check    falha se o arquivo estiver velho
"""
import json
import sys
from pathlib import Path

HERE = Path(__file__).resolve().parent
ROOT = HERE.parent / "docs" / "plugins"
OUT = HERE / "plugin_docs_data.js"
DOCS = {
    "guide": ("README.en.md", "Complete plugin reference (English)"),
    "v3": ("PLUGIN-V3.en.md", "Plugin V3 creator guide (English)"),
    "audio": ("AUDIO_DSP.md", "Audio DSP plugins (Portuguese)"),
    "guia": ("Pluginv3.1.md", "Referência completa, com o formato 3.1 (Portuguese; newest)"),
    "v3-pt": ("PLUGIN-V3.md", "Guia do criador V3 (Portuguese)"),
}
TEXT = {".json", ".js", ".frag", ".comp", ".fs"}


def text(path):
    return path.read_text(encoding="utf-8").replace("\r\n", "\n")


def build():
    docs = {k: {"file": f, "title": t, "text": text(ROOT / f)} for k, (f, t) in DOCS.items()}
    examples = {}
    for item in sorted((ROOT / "examples").iterdir(), key=lambda p: p.name):
        if item.suffix == ".fs":
            examples[item.stem] = {"files": {item.name: text(item)}, "binary": {}}
        elif item.is_dir() and (item / "plugin.json").is_file():
            files = sorted(p for p in item.rglob("*") if p.is_file())
            examples[item.name] = {
                "files": {p.relative_to(item).as_posix(): text(p) for p in files if p.suffix in TEXT},
                "binary": {p.relative_to(item).as_posix(): p.stat().st_size for p in files if p.suffix not in TEXT},
            }
    return ("// GERADO por build_plugin_docs.py a partir de docs/plugins. Não edite à mão.\n"
            f"export const DOCS = {json.dumps(docs, ensure_ascii=False)};\n"
            f"export const EXAMPLES = {json.dumps(examples, ensure_ascii=False)};\n").replace("\u2028", "\\u2028").replace("\u2029", "\\u2029")


if __name__ == "__main__":
    new = build()
    if "--check" in sys.argv:
        old = OUT.read_text(encoding="utf-8").replace("\r\n", "\n") if OUT.exists() else ""
        sys.exit(0 if old == new else "plugin_docs_data.js desatualizado: rode python discovery/build_plugin_docs.py")
    OUT.write_text(new, encoding="utf-8", newline="\n")
    print(OUT.name, len(new.encode("utf-8")), "bytes")
