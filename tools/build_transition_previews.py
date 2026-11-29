"""Render and pack animated transition thumbnails using the Aurea host renderer.

Build the aurea_transition_preview_renderer target in a Vulkan host build,
then pass its executable and a scratch directory under build/ to this tool.
The bundled media contains only renders from the Aurea compositor using
original sample scenes generated here.
"""
from __future__ import annotations

import argparse
from concurrent.futures import ThreadPoolExecutor
import io
import json
from pathlib import Path
import random
import subprocess

from PIL import Image, ImageDraw


ROOT = Path(__file__).resolve().parents[1]
ASSETS = ROOT / "engine/assets/transitions"
FPS = 25
HEIGHT = 180
HOLD = 7
THUMB_FPS = 12
THUMB_WIDTH = 128
THUMB_HEIGHT = 72
THUMB_COLUMNS = 4


def draw_scene(path: Path, warm: bool) -> None:
    """Original landscape with angled edges, depth layers and contrasting sky."""
    width, height = 960, 540
    sky = ((25, 22, 65), (230, 106, 74)) if warm else ((9, 24, 53), (82, 157, 169))
    terrain = ((112, 58, 91), (74, 41, 78), (45, 31, 62), (27, 24, 45)) if warm else (
        (69, 127, 152), (40, 96, 120), (24, 68, 93), (13, 40, 66)
    )
    image = Image.new("RGB", (width, height))
    draw = ImageDraw.Draw(image)
    for y in range(height):
        t = min(1, y / (height * .75))
        color = tuple(round(a * (1 - t) + b * t) for a, b in zip(*sky))
        draw.line((0, y, width, y), fill=color)

    rng = random.Random(14 if warm else 26)
    for _ in range(105):
        x, y = rng.randrange(width), rng.randrange(240)
        intensity = rng.uniform(.13, .69) * (1 - y / height)
        background = image.getpixel((x, y))
        tint = tuple(round(a + intensity * (b - a)) for a, b in zip(background, (244, 237, 212)))
        radius = rng.choice((1, 1, 1, 2))
        draw.ellipse((x, y, x + radius, y + radius), fill=tint)

    x = 620 if warm else 324
    y = 196 if warm else 175
    radius = 69 if warm else 56
    draw.ellipse((x - radius, y - radius, x + radius, y + radius),
                 fill=(255, 215, 154) if warm else (188, 236, 231))

    for i, color in enumerate(terrain):
        step = 120 - 14 * i
        horizon = 330 + i * 53
        ridge = [(x, horizon - rng.randrange(15, 100 + i * 8)) for x in range(-step, width + step, step)]
        draw.polygon(ridge + [(width + step, height), (-step, height)], fill=color)
        lit = tuple(round(channel * .85 + 14) for channel in color)
        for j in range(1, len(ridge) - 1, 2):
            a, b, c = ridge[j - 1:j + 2]
            draw.polygon((a, b, ((b[0] + c[0]) // 2, horizon + 44)), fill=lit)

    image.resize((640, 360), Image.Resampling.LANCZOS).save(path)


def run(args: list[str]) -> None:
    subprocess.run(args, check=True)


def make_atlas(source: Path, ffmpeg: str) -> tuple[bytes, int]:
    rgb = subprocess.check_output([
        ffmpeg, "-v", "error", "-threads", "1", "-i", str(source), "-an",
        "-vf", f"fps={THUMB_FPS},scale={THUMB_WIDTH}:{THUMB_HEIGHT}:flags=lanczos,format=rgb24",
        "-threads", "1", "-f", "rawvideo", "pipe:1",
    ])
    frame_bytes = THUMB_WIDTH * THUMB_HEIGHT * 3
    count, remainder = divmod(len(rgb), frame_bytes)
    if count < 2 or remainder:
        raise ValueError(f"Invalid thumbnail frames in {source}")
    rows = (count + THUMB_COLUMNS - 1) // THUMB_COLUMNS
    atlas = Image.new("RGB", (THUMB_WIDTH * THUMB_COLUMNS, THUMB_HEIGHT * rows))
    for frame in range(count):
        image = Image.frombytes("RGB", (THUMB_WIDTH, THUMB_HEIGHT),
                                rgb[frame * frame_bytes:(frame + 1) * frame_bytes])
        atlas.paste(image, (frame % THUMB_COLUMNS * THUMB_WIDTH, frame // THUMB_COLUMNS * THUMB_HEIGHT))
    data = io.BytesIO()
    atlas.save(data, "JPEG", quality=70, optimize=True, subsampling=1)
    return data.getvalue(), count


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("renderer", type=Path)
    parser.add_argument("work", type=Path)
    parser.add_argument("--ffmpeg", default="ffmpeg")
    parser.add_argument("--pack-only", action="store_true")
    opts = parser.parse_args()
    work = opts.work.resolve()
    work.mkdir(parents=True, exist_ok=True)
    renders = work / "renders"
    catalog = json.loads((ASSETS / "transition_catalog.json").read_text(encoding="utf-8"))
    ids = sorted(entry["id"] for entry in catalog)
    if len(ids) != len(set(ids)):
        raise ValueError("Duplicate catalog IDs")

    if not opts.pack_only:
        max_side = max(round(entry["duration"] * FPS) for entry in catalog)
        for name, warm in (("chart-A", False), ("chart-B", True)):
            still = work / f"{name}.png"
            draw_scene(still, warm)
            x = "iw*0.4-iw/zoom/2" if warm else "iw*0.55-iw/zoom/2"
            zoom = f"zoompan=z='1.04+on*0.00055':x='{x}':y='ih/2-ih/zoom/2':d={2 * (max_side + HOLD)}:s=640x360:fps={FPS}"
            run([opts.ffmpeg, "-v", "error", "-y", "-i", str(still), "-vf", zoom,
                 "-pix_fmt", "yuv420p", "-c:v", "libx264", str(work / f"{name}.mp4")])
        batch = work / "catalog.tsv"
        with batch.open("w", encoding="ascii") as listing:
            for entry in catalog:
                side = max(1, round(entry["duration"] * FPS))
                cut = side + HOLD
                listing.write(f"{entry['id']}\t{cut}\t{2 * cut}\t{side}\n")
        run([str(opts.renderer.resolve()), "--batch", str(work), str(batch), str(renders),
             str(FPS), str(HEIGHT)])

    media = [renders / f"{preset}.mp4" for preset in ids]
    missing = [source.name for source in media if not source.is_file()]
    if missing:
        raise FileNotFoundError(f"Missing rendered clips: {', '.join(missing)}")
    index = {}
    pack = work / "transition_grid_previews.jpgpack"
    with pack.open("wb") as output, ThreadPoolExecutor(max_workers=4) as pool:
        atlases = pool.map(lambda path: make_atlas(path, opts.ffmpeg), media)
        for preset, (data, frames) in zip(ids, atlases, strict=True):
            index[str(preset)] = [output.tell(), len(data), frames, THUMB_FPS]
            output.write(data)
    pack.replace(ASSETS / pack.name)
    (ASSETS / "transition_grid_preview_index.json").write_text(
        json.dumps(index, separators=(",", ":")) + "\n", encoding="ascii"
    )
    print(f"Packed {len(index)} animated thumbnails ({(ASSETS / pack.name).stat().st_size:,} bytes)")


if __name__ == "__main__":
    main()
