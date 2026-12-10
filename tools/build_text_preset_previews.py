"""Quadros reais dos presets de texto para os cartões dos seletores (Android e iOS).

Compile o alvo aurea_text_preset_preview_renderer num build de PC com Vulkan e
passe o executável e uma pasta de trabalho em build/. Tudo o que entra no app
sai do próprio motor do Aurea (texto "Aurea / Editor" na Roboto do repositório).

Saída: engine/assets/text_presets/text_preset_previews.jpgpack (um atlas JPEG por
preset, FRAME×FRAME, COLUMNS colunas, fundo preto: os apps desenham em "tela",
o preto some sobre o cartão escuro) e text_preset_preview_index.json
{id: [início, bytes, quadros, fps]}.
"""
from __future__ import annotations

import argparse
import io
import json
from pathlib import Path
import struct
import subprocess

from PIL import Image

ROOT = Path(__file__).resolve().parents[1]
ASSETS = ROOT / "engine/assets/text_presets"
FONT = ROOT / "engine/assets/fonts/Roboto-Regular.ttf"
# Os presets do texto 2D nos seletores (BuiltinPresets.kt / AureaModel): Motion 1000..1010,
# títulos 1100..1106, os do pacote 11..18 e o Salto suave clássico 26; 0..10 e 19..25
# são do texto 3D, que o motor anima no 2D do mesmo jeito.
IDS = list(range(1000, 1011)) + list(range(1100, 1107)) + list(range(0, 27))
FRAMES = 45          # quadros guardados
STEP = 2             # de 2 em 2 quadros de 30 fps = 15 fps, 3 s
FPS = 15
FRAME = 144          # lado do quadro no atlas
COLUMNS = 6


def read_frames(path: Path) -> list[Image.Image]:
    data = path.read_bytes()
    w, h, n = struct.unpack_from("<III", data)
    size = w * h * 4
    if len(data) != 12 + size * n:
        raise ValueError(f"{path.name}: tamanho errado")
    frames = []
    for i in range(n):
        rgba = Image.frombytes("RGBA", (w, h), data[12 + i * size:12 + (i + 1) * size])
        black = Image.new("RGB", (w, h))
        black.paste(rgba, mask=rgba.getchannel("A"))
        frames.append(black.resize((FRAME, FRAME), Image.Resampling.LANCZOS) if (w, h) != (FRAME, FRAME) else black)
    return frames


def trim(frames: list[Image.Image]) -> list[Image.Image]:
    """Tira a cauda parada (o app segura o último quadro sozinho)."""
    last = frames[-1].tobytes()
    end = len(frames)
    while end > 2 and frames[end - 2].tobytes() == last:
        end -= 1
    return frames[:end]


def atlas(frames: list[Image.Image]) -> bytes:
    rows = (len(frames) + COLUMNS - 1) // COLUMNS
    sheet = Image.new("RGB", (FRAME * COLUMNS, FRAME * rows))
    for i, f in enumerate(frames):
        sheet.paste(f, (i % COLUMNS * FRAME, i // COLUMNS * FRAME))
    out = io.BytesIO()
    sheet.save(out, "JPEG", quality=78, optimize=True, subsampling=1)
    return out.getvalue()


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("renderer", type=Path)
    parser.add_argument("work", type=Path)
    parser.add_argument("--pack-only", action="store_true")
    opts = parser.parse_args()
    work = opts.work.resolve()
    raw = work / "raw"
    raw.mkdir(parents=True, exist_ok=True)
    if not opts.pack_only:
        ids = work / "ids.txt"
        ids.write_text("\n".join(map(str, IDS)) + "\n", encoding="ascii")
        subprocess.run([str(opts.renderer.resolve()), "--batch", str(FONT), str(ids), str(raw),
                        str(FRAMES), str(STEP), str(FRAME * 2)], check=False)
    ASSETS.mkdir(parents=True, exist_ok=True)
    index = {}
    pack = work / "text_preset_previews.jpgpack"
    with pack.open("wb") as output:
        for preset in IDS:
            source = raw / f"{preset}.rgba"
            if not source.is_file():
                print(f"sem quadros: {preset}")
                continue
            frames = trim(read_frames(source))
            data = atlas(frames)
            index[str(preset)] = [output.tell(), len(data), len(frames), FPS]
            output.write(data)
    pack.replace(ASSETS / pack.name)
    (ASSETS / "text_preset_preview_index.json").write_text(json.dumps(index, separators=(",", ":")) + "\n", encoding="ascii")
    print(f"{len(index)} presets ({(ASSETS / pack.name).stat().st_size:,} bytes)")


if __name__ == "__main__":
    main()
