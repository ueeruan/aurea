#!/usr/bin/env python3
"""Monta o ZIP offline do Guia de Plugins a partir da documentação e dos exemplos."""

import argparse
import io
import os
import stat
import tempfile
import zipfile
from pathlib import Path

from pack_plugin import Invalid, check


DOCS = ("Pluginv3.1.md", "README.en.md", "PLUGIN-V3.md", "PLUGIN-V3.en.md", "AUDIO_DSP.md")
EXAMPLE_EXTENSIONS = {".comp", ".frag", ".fs", ".js", ".json", ".png", ".wav"}
TEXT_EXTENSIONS = {".md", ".py", ".comp", ".frag", ".fs", ".js", ".json"}


def file_bytes(path):
    data = path.read_bytes()
    if path.suffix in TEXT_EXTENSIONS:
        data = data.replace(b"\r\n", b"\n")
    return data


def add_entry(archive, name, data):
    info = zipfile.ZipInfo(name, date_time=(2026, 1, 1, 0, 0, 0))
    info.create_system = 3
    info.external_attr = (stat.S_IFREG | 0o644) << 16
    archive.writestr(info, data)


def make_sdk(root):
    result = io.BytesIO()
    examples = root / "examples"
    count = 0
    # Stored ZIP avoids host zlib differences, including the nested example archives.
    with zipfile.ZipFile(result, "w") as archive:
        for name in DOCS + ("tools/pack_plugin.py",):
            add_entry(archive, name, file_bytes(root / name))
        for sample in sorted(examples.iterdir(), key=lambda path: path.name):
            if sample.is_file() and sample.suffix == ".fs":
                add_entry(archive, f"examples/{sample.name}", file_bytes(sample))
            if not sample.is_dir() or not (sample / "plugin.json").is_file():
                continue

            try:
                _, files = check(sample)
            except Invalid as error:
                raise Invalid(f"{sample.name}: {error}") from error
            package = io.BytesIO()
            with zipfile.ZipFile(package, "w") as plugin:
                for name in sorted(files):
                    source = sample / name
                    if source.suffix not in EXAMPLE_EXTENSIONS or source.is_symlink():
                        raise Invalid(f"{sample.name}: arquivo de exemplo não previsto: {name}")
                    data = file_bytes(source)
                    add_entry(plugin, name, data)
                    add_entry(archive, f"examples/{sample.name}/{name}", data)
            add_entry(archive, f"examples/{sample.name}.aureaplugin", package.getvalue())
            count += 1
    return result.getvalue(), count


def write_if_changed(output, data):
    if output.is_file() and output.read_bytes() == data:
        return
    output.parent.mkdir(parents=True, exist_ok=True)
    with tempfile.NamedTemporaryFile(dir=output.parent, delete=False) as file:
        temporary = Path(file.name)
        file.write(data)
    try:
        os.replace(temporary, output)
    finally:
        temporary.unlink(missing_ok=True)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--output", required=True, type=Path)
    args = parser.parse_args()
    try:
        data, count = make_sdk(Path(__file__).resolve().parents[1])
        write_if_changed(args.output, data)
    except (Invalid, OSError) as error:
        parser.exit(1, f"Falha ao empacotar o Guia de Plugins: {error}\n")
    print(f"{args.output.name}: {count} exemplos instaláveis, {len(data)} bytes")


if __name__ == "__main__":
    main()
