"""AureaEnchance comparisons: image panels and before/after videos.

The v1/v2 pixels come from the Python model of aurea_enchance.comp (checked
against the engine's Vulkan output by build/adaptive-detail/enchance-v2/probe).
"""
import argparse
import subprocess
import sys
from pathlib import Path

import cv2 as cv
import numpy as np
from PIL import Image, ImageDraw, ImageFont

sys.path.insert(0, str(Path(__file__).parent))
from enchance_train import (CONFIGS, Model, ModelV1, SameSize, aurea_detail_same_size, bicubic_only,  # noqa: E402
                            degrade, video_frames)

FONT = 'C:/Windows/Fonts/segoeui.ttf'
BOLD = 'C:/Windows/Fonts/segoeuib.ttf'
BG, FG, MUTED, ACCENT = '#0f141c', '#f2f5fa', '#9fb0c8', '#ffb547'


def font(size, bold=False):
    path = BOLD if bold and Path(BOLD).exists() else FONT
    return ImageFont.truetype(path, size) if Path(path).exists() else ImageFont.load_default()


def busiest(img, size, edges=False, avoid=None):
    """Top-left corner of the size x size window with the most fine detail
    (or, with `edges`, the strongest contours), away from `avoid`."""
    y = cv.cvtColor(img, cv.COLOR_RGB2GRAY).astype(np.float32)
    if edges:
        energy = np.hypot(cv.Sobel(y, cv.CV_32F, 1, 0), cv.Sobel(y, cv.CV_32F, 0, 1))
        energy = np.where(energy > np.percentile(energy, 97), 1.0, 0.0)
    else:
        energy = np.abs(y - cv.GaussianBlur(y, (0, 0), 1.5))
    box = cv.boxFilter(energy, -1, (size, size), normalize=True)
    m = size // 2 + 4
    box[:m], box[-m:], box[:, :m], box[:, -m:] = 0, 0, 0, 0
    if avoid is not None:
        ax, ay = avoid
        box[max(0, ay - size // 2):ay + size * 3 // 2, max(0, ax - size // 2):ax + size * 3 // 2] = 0
    cy, cx = np.unravel_index(np.argmax(box), box.shape)
    return int(cx - size // 2), int(cy - size // 2)


def panel(path, images, labels, title, subtitle, width=560):
    """Columns: the full frame, then two zoomed crops (texture and contours),
    nearest neighbour so the pixels are honest."""
    h, w = images[0].shape[:2]
    cs = max(48, min(h, w) // 7)
    first = busiest(images[0], cs)
    crops = [first, busiest(images[0], cs, edges=True, avoid=first)]
    fh = round(h * width / w)
    zsize = width
    pad, head = 24, 96
    W = pad + len(images) * (width + pad)
    H = head + 34 + fh + len(crops) * (pad + zsize) + pad
    out = Image.new('RGB', (W, H), BG)
    d = ImageDraw.Draw(out)
    d.text((pad, 16), title, font=font(30, True), fill=FG)
    d.text((pad, 56), subtitle, font=font(18), fill=MUTED)
    for i, (img, label) in enumerate(zip(images, labels)):
        x = pad + i * (width + pad)
        d.text((x, head), label, font=font(21, True), fill=ACCENT if 'novo' in label.lower() else FG)
        out.paste(Image.fromarray(img).resize((width, fh), Image.Resampling.LANCZOS), (x, head + 34))
        r = width / w
        for k, (cx, cy) in enumerate(crops):
            sx, sy, ss = cx * img.shape[1] / w, cy * img.shape[0] / h, cs * img.shape[1] / w
            piece = Image.fromarray(img).crop((round(sx), round(sy), round(sx + ss), round(sy + ss)))
            out.paste(piece.resize((zsize, zsize), Image.Resampling.NEAREST), (x, head + 34 + fh + pad + k * (zsize + pad)))
            d.rectangle((x + cx * r, head + 34 + cy * r, x + (cx + cs) * r, head + 34 + (cy + cs) * r), outline=ACCENT, width=2)
    out.save(path, optimize=True)
    print('  ', path.name, flush=True)


def label_frame(img, text, align_right=False):
    pil = Image.fromarray(img)
    d = ImageDraw.Draw(pil)
    f = font(max(18, img.shape[0] // 28), True)
    tw = d.textlength(text, font=f)
    x = img.shape[1] - tw - 24 if align_right else 24
    d.rounded_rectangle((x - 12, 16, x + tw + 12, 16 + f.size + 16), radius=10, fill=(15, 20, 28))
    d.text((x, 22), text, font=f, fill=FG)
    return np.asarray(pil)


def split_video(path, frames_low, before, after, label_before, label_after, fps):
    """The same half-width window of the frame, before on the left and after
    on the right, so both sides show the same content."""
    first = before(frames_low[0])
    h, w = first.shape[:2]
    half = (w // 2) & ~1
    y = cv.cvtColor(first, cv.COLOR_RGB2GRAY).astype(np.float32)
    energy = np.abs(y - cv.GaussianBlur(y, (0, 0), 1.5)).mean(axis=0)
    centre = int(np.argmax(np.convolve(energy, np.ones(half) / half, mode='same')))
    x0 = int(np.clip(centre - half // 2, 0, w - half))
    ff = ['ffmpeg', '-v', 'error', '-y', '-f', 'rawvideo', '-pixel_format', 'rgb24', '-video_size', f'{2 * half}x{h}',
          '-framerate', str(fps), '-i', 'pipe:0', '-c:v', 'libx264', '-preset', 'slow', '-crf', '14',
          '-pix_fmt', 'yuv420p', '-movflags', '+faststart', str(path)]
    proc = subprocess.Popen(ff, stdin=subprocess.PIPE)
    for low in frames_low:
        frame = np.concatenate([before(low)[:, x0:x0 + half], after(low)[:, x0:x0 + half]], axis=1)
        frame[:, half - 1:half + 1] = (255, 181, 71)
        frame = label_frame(label_frame(frame, label_before), label_after, align_right=True)
        proc.stdin.write(np.ascontiguousarray(frame).tobytes())
    proc.stdin.close()
    proc.wait()
    print('  ', path.name, flush=True)


def clip(path, start, count, max_side=1920):
    cap = cv.VideoCapture(str(path))
    fps = cap.get(cv.CAP_PROP_FPS) or 30
    cap.set(cv.CAP_PROP_POS_MSEC, start * 1000)
    out = []
    for _ in range(count):
        ok, bgr = cap.read()
        if not ok:
            break
        h, w = bgr.shape[:2]
        r = min(1.0, max_side / max(h, w))
        rgb = cv.cvtColor(bgr, cv.COLOR_BGR2RGB)
        if r < 1:
            rgb = cv.resize(rgb, (int(w * r) & ~1, int(h * r) & ~1), interpolation=cv.INTER_AREA)
        out.append(rgb[:rgb.shape[0] & ~1, :rgb.shape[1] & ~1])
    return out, fps


def filters_at(store, key, mode, sharp):
    """The ridge solution is linear in the sharpening, so any value between two
    solved ones is their exact linear blend."""
    levels = sorted(float(k.rsplit('_', 1)[1]) for k in store.files if k.startswith(f'{key}_{mode}_'))
    if sharp in levels:
        return store[f'{key}_{mode}_{sharp:g}']
    lo = max(v for v in levels if v < sharp)
    hi = min(v for v in levels if v > sharp)
    t = (sharp - lo) / (hi - lo)
    return ((1 - t) * store[f'{key}_{mode}_{lo:g}'] + t * store[f'{key}_{mode}_{hi:g}']).astype(np.float32)


def main():
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument('--filters', type=Path, required=True, help='filtros.npz from enchance_train.py')
    ap.add_argument('--choice', required=True, metavar='CFG:SHARP2X:SHARP1X:HALO')
    ap.add_argument('--v1', type=Path, required=True)
    ap.add_argument('--out', type=Path, required=True)
    ap.add_argument('--real', action='append', default=[], metavar='NAME=VIDEO@SECONDS', help='low-quality source, no reference')
    ap.add_argument('--ref', action='append', default=[], metavar='NAME=VIDEO@SECONDS', help='clean reference to degrade')
    ap.add_argument('--video', action='append', default=[], metavar='NAME=VIDEO@SECONDS:FRAMES')
    args = ap.parse_args()
    args.out.mkdir(parents=True, exist_ok=True)
    key, s2, s1, halo = args.choice.split(':')
    store = np.load(args.filters)
    v2 = Model(**CONFIGS[key], halo=float(halo))
    v2.filters = filters_at(store, key, '2x', float(s2))
    one = SameSize(**CONFIGS[key], halo=float(halo))
    one.filters = filters_at(store, key, '1x', float(s1))
    v1 = ModelV1(args.v1)
    rng = np.random.default_rng(5)

    print('Imagens: vídeo real de baixa qualidade (2×)', flush=True)
    for spec in args.real:
        name, rest = spec.split('=', 1)
        path, t = rest.rsplit('@', 1)
        low = clip(path, float(t), 1)[0][0]
        h, w = low.shape[:2]
        panel(args.out / f'{name}-2x.png', [bicubic_only(low), v1.apply(low), v2.apply(low)],
              ['Antes (ampliação comum)', 'AureaEnchance atual (v1)', 'AureaEnchance novo (v2)'],
              f'{name} · {w}×{h} → {2 * w}×{2 * h}', 'Vídeo real em baixa resolução, sem referência. Recorte ampliado pixel a pixel.')

    print('Imagens: com a referência de verdade', flush=True)
    for spec in args.ref:
        name, rest = spec.split('=', 1)
        path, t = rest.rsplit('@', 1)
        hr = clip(path, float(t), 2)[0]
        low = degrade(hr, (0.25, None, 28, 0.0), rng)[0]
        hr = hr[0]
        panel(args.out / f'{name}-2x-referencia.png', [bicubic_only(low), v1.apply(low), v2.apply(low), hr],
              ['Antes (ampliação comum)', 'AureaEnchance v1', 'AureaEnchance novo (v2)', 'Original de verdade'],
              f'{name} · metade da resolução + H.264 → 2×', 'A referência mostra o que existia antes de reduzir e comprimir.', width=440)
        soft = degrade([hr], (0.7, None, 28, 0.0), rng, same_size=True)[0]
        panel(args.out / f'{name}-mesmo-tamanho.png', [soft, aurea_detail_same_size(soft), one.apply(soft), hr],
              ['Antes', 'Aurea Detail (o que roda hoje)', 'AureaEnchance novo (mesmo tamanho)', 'Original de verdade'],
              f'{name} · mesmo tamanho, vídeo suave e comprimido', 'O caminho que o app usa quando não dá para ampliar.', width=440)

    print('Vídeos: antes | depois', flush=True)
    for spec in args.video:
        name, rest = spec.split('=', 1)
        path, tail = rest.rsplit('@', 1)
        t, n = tail.split(':')
        frames, fps = clip(path, float(t), int(n))
        split_video(args.out / f'{name}-antes-depois-2x.mp4', frames, bicubic_only, v2.apply,
                    'Antes', 'AureaEnchance novo', fps)
        split_video(args.out / f'{name}-v1-vs-v2-2x.mp4', frames, v1.apply, v2.apply,
                    'AureaEnchance atual (v1)', 'Novo (v2)', fps)


if __name__ == '__main__':
    main()
