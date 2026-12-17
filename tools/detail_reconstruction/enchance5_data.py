"""Pairs for AureaEnchance v5: phone-quality pictures x what a large network
makes of them with the "focus" trick.

The teacher is Real-ESRGAN general-x4v3 (BSD-3, its weights are already in the
app). Fed with the picture REDUCED it rebuilds crisp, clean edges that it does
not give at full size: the stair steps, halos and block marks of a re-uploaded
clip vanish in the reduction. How much to reduce was chosen by eye on real clips
(16/12/2026): at 0.5 small letters vanish with them, at 0.75 they stay. Pictures
that are still clean keep their detail: there the teacher works at full size.
The student sees only the picture, so it learns to tell the two apart by itself.

    python enchance5_data.py --low dados4.npz --clean dados3.npz --real jogo.mp4 --out dados5.npz
"""
import argparse
import sys
import time
from pathlib import Path

import cv2 as cv
import numpy as np
import torch
import torch.nn.functional as F

sys.path.insert(0, str(Path(__file__).parent))
from enchance3_data import h264  # noqa: E402
from esrgan_teacher import load_teacher  # noqa: E402

EDGE = 8                # px of a 96 px crop dropped on each side (the teacher lacks context there)
FOCUS = (0.75, 0.625)   # teacher's working size for the 2x and the 1x target


def reprocessed(crops, rng):
    """Clean 96 px crops -> sharp looking but reprocessed ones: a slightly smaller
    picture enlarged with hard steps (luma or only chroma), sharpened and
    compressed, as broadcasts and fan edits arrive. Done on sheets of 8 x 12."""
    out = []
    for i in range(0, len(crops) // 96 * 96, 96):
        sheet = crops[i:i + 96].reshape(8, 12, 96, 96, 3).transpose(0, 2, 1, 3, 4).reshape(768, 1152, 3)
        eff = float(rng.uniform(1.0, 1.7))
        size = (int(1152 / eff) // 2 * 2, int(768 / eff) // 2 * 2)
        small = cv.resize(sheet, size, interpolation=cv.INTER_AREA)
        hard = cv.resize(small, (1152, 768), interpolation=cv.INTER_NEAREST)
        soft = cv.resize(small, (1152, 768), interpolation=int(rng.choice((cv.INTER_LINEAR, cv.INTER_CUBIC, cv.INTER_LANCZOS4))))
        kind = rng.random()
        if kind < 0.35:          # steps in the colour only (4:2:0 enlarged by repetition)
            y = cv.cvtColor(soft, cv.COLOR_RGB2YCrCb)
            c = cv.cvtColor(sheet, cv.COLOR_RGB2YCrCb)[::2, ::2]
            y[..., 1:] = np.repeat(np.repeat(c, 2, 0), 2, 1)[..., 1:]
            f = cv.cvtColor(y, cv.COLOR_YCrCb2RGB)
        elif kind < 0.7:
            m = float(rng.uniform(0.3, 1.0))
            f = cv.addWeighted(hard, m, soft, 1 - m, 0)
        else:
            f = soft
        g = f.astype(np.float32)
        f = np.clip(g + float(rng.uniform(0.2, 1.6)) * (g - cv.GaussianBlur(g, (0, 0), float(rng.uniform(0.6, 1.4)))), 0, 255)
        f = np.ascontiguousarray(f.astype(np.uint8))
        f = h264([f, f, f], int(rng.integers(16, 30)), 'veryfast')[2]
        out.append(f.reshape(8, 96, 12, 96, 3).transpose(0, 2, 1, 3, 4).reshape(96, 96, 96, 3))
    return np.concatenate(out)


def teach(net, x, k, side):
    """x (N,3,H,W) -> a picture `side` wide, the teacher working at k times the size."""
    p, n = 16, round(x.shape[-1] * k)
    q = x if n == x.shape[-1] else F.interpolate(x, size=(n, n), mode='area')
    y = net(F.pad(q, (p, p, p, p), mode='reflect'))[..., 4 * p:-4 * p, 4 * p:-4 * p].float()
    return F.interpolate(y, size=(side, side), mode='bicubic', antialias=True, align_corners=False).clamp(0, 1)


def lettered(crops, rng, share=0.15):
    """Words over some crops: captions and shirt letters must survive."""
    from PIL import Image, ImageDraw, ImageFont
    fonts = [f for f in (Path('C:/Windows/Fonts') / n for n in
             ('arial.ttf', 'arialbd.ttf', 'ariblk.ttf', 'impact.ttf', 'georgiab.ttf', 'segoeuib.ttf', 'verdana.ttf', 'calibrib.ttf')) if f.exists()]
    letters = list('ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789')
    out = crops.copy()
    for i in np.flatnonzero(rng.random(len(crops)) < share):
        im = Image.fromarray(out[i])
        d = ImageDraw.Draw(im)
        size = int(rng.integers(7, 40))
        font = ImageFont.truetype(str(rng.choice(fonts)), size)
        ink = tuple(int(v) for v in (rng.integers(200, 256, 3) if rng.random() < 0.6 else rng.integers(0, 256, 3)))
        for row in range(int(rng.integers(1, 4))):
            d.text((int(rng.integers(-20, 30)), int(rng.integers(0, 80)) if row == 0 else row * size * 1.2),
                   ''.join(rng.choice(letters, 14)), font=font, fill=ink,
                   stroke_width=int(rng.integers(0, 3)) if size > 14 else 0, stroke_fill=(0, 0, 0))
        out[i] = np.asarray(im)
    return out


def main():
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument('--low', type=Path, action='append', default=[], help='npz with degraded crops ("low")')
    ap.add_argument('--clean', type=Path, action='append', default=[], help='npz whose "t1" crops are still clean')
    ap.add_argument('--clean-share', type=float, default=0.12)
    ap.add_argument('--sharp', type=Path, action='append', default=[], help='npz whose "t1" crops are reprocessed')
    ap.add_argument('--real', action='append', default=[], help='compressed clips used as they are')
    ap.add_argument('--frames', type=int, default=40)
    ap.add_argument('--per-frame', type=int, default=60)
    ap.add_argument('--out', type=Path, required=True)
    a = ap.parse_args()
    net = load_teacher(1.0).cuda().half().to(memory_format=torch.channels_last)
    rng, t0 = np.random.default_rng(5), time.time()
    L, T2, T1 = [], [], []
    back = lambda t: (t.float() * 255).round().byte().permute(0, 2, 3, 1).contiguous().cpu().numpy()

    def add(crops, k2, k1):
        for i in range(0, len(crops), 32):
            x = torch.from_numpy(crops[i:i + 32].copy()).cuda().permute(0, 3, 1, 2).half() / 255
            with torch.inference_mode():
                y2 = teach(net, x, k2, 2 * x.shape[-1])
                y1 = F.avg_pool2d(y2, 2) if k1 == k2 else teach(net, x, k1, x.shape[-1])
            T2.append(back(y2[..., 2 * EDGE:-2 * EDGE, 2 * EDGE:-2 * EDGE]))
            T1.append(back(y1[..., EDGE:-EDGE, EDGE:-EDGE]))
            L.append(crops[i:i + 32, EDGE:-EDGE, EDGE:-EDGE].copy())

    for f in a.low:
        c = np.load(f)['low']
        add(c, *FOCUS)
        print(f'{f}: {len(c)} recortes ({time.time() - t0:.0f} s)', flush=True)
    total = sum(map(len, L))
    for f in a.clean:
        c = np.load(f)['t1']
        c = c[np.sort(rng.permutation(len(c))[:int(total * a.clean_share)])]
        add(lettered(c, rng), 1.0, 1.0)
        print(f'{f}: {len(c)} limpos ({time.time() - t0:.0f} s)', flush=True)
    for f in a.sharp:
        c = reprocessed(lettered(np.load(f)['t1'], rng), rng)
        add(c, *FOCUS)
        print(f'{f}: {len(c)} reprocessados ({time.time() - t0:.0f} s)', flush=True)
    for f in a.real:
        cap, crops = cv.VideoCapture(f), []
        n = int(cap.get(cv.CAP_PROP_FRAME_COUNT))
        for s in np.linspace(0.03, 0.97, a.frames):
            cap.set(cv.CAP_PROP_POS_FRAMES, int(s * n))
            ok, im = cap.read()
            if not ok:
                continue
            im = cv.cvtColor(im, cv.COLOR_BGR2RGB)
            g = cv.cvtColor(im, cv.COLOR_RGB2GRAY).astype(np.float32)
            d = np.abs(g - cv.GaussianBlur(g, (0, 0), 1.5))
            H, W = g.shape
            for _ in range(a.per_frame):
                for _try in range(8):
                    y, q = int(rng.integers(0, (H - 96) // 2 + 1)) * 2, int(rng.integers(0, (W - 96) // 2 + 1)) * 2
                    if d[y:y + 96, q:q + 96].mean() > 2.0 or rng.random() < 0.12:
                        break
                crops.append(im[y:y + 96, q:q + 96])
        add(np.stack(crops), *FOCUS)
        print(f'{f}: {len(crops)} reais ({time.time() - t0:.0f} s)', flush=True)
    L, T2, T1 = np.concatenate(L), np.concatenate(T2), np.concatenate(T1)
    np.savez(a.out, low=L, t2=T2, t1=T1)
    print(f'{len(L)} recortes -> {a.out}', flush=True)


if __name__ == '__main__':
    main()
