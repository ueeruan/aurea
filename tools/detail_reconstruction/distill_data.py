"""Training pairs for the AureaEnchance student: low-quality crops -> Real-ESRGAN.

Each sample is an 80x80 low-resolution crop (video frames reduced to phone
"low quality" sizes and recompressed with H.264/JPEG, plus sample photos) and
the teacher's answer for it: 2x (x4 network + 2x2 average) and 1x (x4 + 4x4
average, the cleaned frame at its own size). The test clips of the
comparisons never enter this set.
"""
import argparse
import sys
from pathlib import Path

import cv2 as cv
import numpy as np
import torch

sys.path.insert(0, str(Path(__file__).parent))
from enchance_train import SAMPLE_PHOTOS, h264, jpeg, photo, video_frames  # noqa: E402
from esrgan_teacher import load_teacher  # noqa: E402
import torch.nn.functional as F  # noqa: E402

PATCH, MARGIN = 80, 12


def lowres_variants(frames, rng):
    """Phone-style low quality: a smaller size, then H.264 or JPEG."""
    out = []
    for f in frames:
        h, w = f.shape[:2]
        target = int(rng.choice([240, 288, 360, 432, 480, 540, 720]))
        if target >= min(h, w):
            target = min(h, w)
        s = target / min(h, w)
        small = cv.resize(f, (max(96, int(w * s)) & ~3, max(96, int(h * s)) & ~3), interpolation=cv.INTER_AREA)
        if rng.random() < 0.3:
            small = cv.GaussianBlur(small, (0, 0), float(rng.uniform(0.3, 0.8)))
        out.append(small)
    sizes = {o.shape for o in out}
    if len(sizes) == 1 and rng.random() < 0.7:
        return h264(out, int(rng.integers(20, 33)))
    return [jpeg(o, int(rng.integers(45, 92))) if rng.random() < 0.6 else o for o in out]


@torch.inference_mode()
def teach(net, crop):
    x = torch.from_numpy(crop.astype(np.float32) / 255).permute(2, 0, 1)[None]
    y4 = net(x).clamp(0, 1)
    m = MARGIN
    y2 = F.avg_pool2d(y4, 2)[:, :, 2 * m:-2 * m, 2 * m:-2 * m]
    y1 = F.avg_pool2d(y4, 4)[:, :, m:-m, m:-m]
    q = lambda t: np.rint(t[0].permute(1, 2, 0).numpy() * 255).astype(np.uint8)
    return q(y2), q(y1)


def main():
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument('--video', action='append', required=True)
    ap.add_argument('--out', type=Path, required=True)
    ap.add_argument('--per-frame', type=int, default=6)
    ap.add_argument('--segments', type=int, default=10)
    ap.add_argument('--threads', type=int, default=8)
    ap.add_argument('--seed', type=int, default=1)
    args = ap.parse_args()
    torch.set_num_threads(args.threads)
    rng = np.random.default_rng(args.seed)
    net = load_teacher(0.5)
    sources = []
    for v in args.video:
        frames = video_frames(v, args.segments, 1920, consecutive=2)
        for i in range(0, len(frames), 2):
            sources.append(frames[i:i + 2])
    sources += [[photo(n)] for n in SAMPLE_PHOTOS]
    lows, t2, t1 = [], [], []
    for k, group in enumerate(sources):
        for low in lowres_variants(group, rng):
            h, w = low.shape[:2]
            y = cv.cvtColor(low, cv.COLOR_RGB2GRAY).astype(np.float32)
            detail = np.abs(y - cv.GaussianBlur(y, (0, 0), 1.5))
            size = PATCH + 2 * MARGIN
            if h < size or w < size:
                continue
            for _ in range(args.per_frame):
                # Mostly textured crops, some flat ones (they must stay clean).
                for _try in range(8):
                    y0, x0 = int(rng.integers(0, h - size + 1)), int(rng.integers(0, w - size + 1))
                    if detail[y0:y0 + size, x0:x0 + size].mean() > 2.0 or rng.random() < 0.2:
                        break
                crop = np.ascontiguousarray(low[y0:y0 + size, x0:x0 + size])
                a, b = teach(net, crop)
                lows.append(crop)
                t2.append(a)
                t1.append(b)
        print(f'  {k + 1}/{len(sources)} grupos, {len(lows)} recortes', flush=True)
        if (k + 1) % 10 == 0 or k + 1 == len(sources):
            np.savez_compressed(args.out, low=np.stack(lows), t2=np.stack(t2), t1=np.stack(t1))


if __name__ == '__main__':
    main()
