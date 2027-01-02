"""Monta as prévias dos modelos do editor (01/2027).

Os quadros saem do próprio motor (bancada `MockupLook.Sequence`, 864x1080 pedido a
360 de altura); aqui viram um atlas WebP por modelo (5 colunas, 288x360 por quadro)
e um índice {id: [começo, tamanho, quadros, quadros por segundo]}.

    python tools/build_mockup_previews.py <pasta dos quadros> [fps] [qualidade]
"""
import io
import json
import sys
from pathlib import Path

from PIL import Image

W, H, COLUMNS, MAX_FRAMES, LIMIT = 288, 360, 5, 60, 1_048_576
OUT = Path(__file__).resolve().parent.parent / "engine" / "assets" / "mockup_previews"


def main() -> None:
    source = Path(sys.argv[1])
    fps = int(sys.argv[2]) if len(sys.argv) > 2 else 10
    quality = int(sys.argv[3]) if len(sys.argv) > 3 else 62
    index, blob = {}, b""
    for folder in sorted(p for p in source.iterdir() if p.is_dir()):
        frames = sorted(folder.glob("*.png"))[:MAX_FRAMES]
        if not frames:
            continue
        rows = (len(frames) + COLUMNS - 1) // COLUMNS
        atlas = Image.new("RGB", (W * COLUMNS, H * rows))
        for i, path in enumerate(frames):
            with Image.open(path) as image:
                atlas.paste(image.convert("RGB").resize((W, H), Image.LANCZOS), (i % COLUMNS * W, i // COLUMNS * H))
        buffer = io.BytesIO()
        atlas.save(buffer, "WEBP", quality=quality, method=6)
        data = buffer.getvalue()
        assert len(data) <= LIMIT, (folder.name, len(data))
        index[folder.name] = [len(blob), len(data), len(frames), fps]
        blob += data
    OUT.mkdir(parents=True, exist_ok=True)
    (OUT / "mockup_previews.webppack").write_bytes(blob)
    (OUT / "mockup_preview_index.json").write_text(json.dumps(index, separators=(",", ":")) + "\n", encoding="utf-8")
    print(f"{len(index)} modelos, {len(blob) / 1e6:.2f} MB")


if __name__ == "__main__":
    main()
