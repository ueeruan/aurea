"""Training pairs for AureaEnchance v3: real high-quality frames and the same
frames made "phone low quality" (smaller, softer, H.264 like a re-uploaded
TikTok/Reels clip).

Each sample is a low crop (LOW x LOW) and its ground truth at 2x (the real
high-resolution pixels) and at 1x (the clean frame at the low size). The
network learns real detail instead of imitating another network.

    python enchance3_data.py --video a.mp4 --video b.mp4 ... --out dados.npz
"""
import argparse
import subprocess
from concurrent.futures import ProcessPoolExecutor
from pathlib import Path

import cv2 as cv
import numpy as np

LOW = 96          # low crop side (the 2x target is 192)


def read_frames(path, segments, run, max_side):
    """`segments` runs of `run` consecutive frames, spread over the clip, RGB."""
    cap = cv.VideoCapture(str(path))
    total = int(cap.get(cv.CAP_PROP_FRAME_COUNT))
    out = []
    for s in np.linspace(0.05, 0.95, segments):
        start = int(s * max(total - run, 1))
        cap.set(cv.CAP_PROP_POS_FRAMES, start)
        group = []
        for _ in range(run):
            ok, f = cap.read()
            if not ok:
                break
            h, w = f.shape[:2]
            k = max_side / max(h, w)
            if k < 1:
                f = cv.resize(f, (int(w * k), int(h * k)), interpolation=cv.INTER_AREA)
            group.append(cv.cvtColor(f, cv.COLOR_BGR2RGB))
        if len(group) == run:
            out.append(group)
    return out


def h264(frames, crf, preset):
    h, w = frames[0].shape[:2]
    ff = ['ffmpeg', '-v', 'error', '-threads', '2']
    enc = subprocess.run(ff + ['-f', 'rawvideo', '-pixel_format', 'rgb24', '-video_size', f'{w}x{h}', '-framerate', '30',
                               '-i', 'pipe:0', '-c:v', 'libx264', '-pix_fmt', 'yuv420p', '-preset', preset,
                               '-crf', str(crf), '-f', 'h264', 'pipe:1'],
                         input=np.ascontiguousarray(np.stack(frames)).tobytes(), capture_output=True, check=True).stdout
    dec = subprocess.run(ff + ['-f', 'h264', '-i', 'pipe:0', '-f', 'rawvideo', '-pix_fmt', 'rgb24', 'pipe:1'],
                         input=enc, capture_output=True, check=True).stdout
    return list(np.frombuffer(dec, np.uint8).reshape(len(frames), h, w, 3))


def degrade(group, rng):
    """High frames (even sizes) -> (low frames, 2x truth, 1x truth)."""
    h, w = group[0].shape[:2]
    # The 2x truth: the high frame at an exact even size, sometimes reduced first
    # (sources of different sharpness: 1080p, 1440p, 4K reduced).
    k = float(rng.choice([1.0, 1.0, 0.85, 0.7]))
    H2, W2 = (int(h * k) // 4) * 4, (int(w * k) // 4) * 4
    truth = [cv.resize(f, (W2, H2), interpolation=cv.INTER_AREA) if (W2, H2) != (w, h) else f[:H2, :W2] for f in group]
    clean = [cv.resize(f, (W2 // 2, H2 // 2), interpolation=cv.INTER_AREA) for f in truth]
    low = []
    blur = float(rng.uniform(0.2, 1.0)) if rng.random() < 0.45 else 0.0
    for f in clean:
        g = f
        if rng.random() < 0.3:   # scaler softness: bilinear down from a slightly bigger size
            s = float(rng.uniform(1.1, 1.6))
            g = cv.resize(cv.resize(f, None, fx=s, fy=s, interpolation=cv.INTER_LINEAR), (f.shape[1], f.shape[0]),
                          interpolation=cv.INTER_LINEAR)
        if blur:
            g = cv.GaussianBlur(g, (0, 0), blur)
        low.append(g)
    # Compression: one or two H.264 rounds (a clip re-uploaded by the apps).
    low = h264(low, int(rng.integers(20, 36)), str(rng.choice(['veryfast', 'medium'])))
    if rng.random() < 0.35:
        low = h264(low, int(rng.integers(24, 34)), 'veryfast')
    return low, truth, clean


def crops(low, truth, clean, rng, per_frame):
    h, w = low[0].shape[:2]
    y = cv.cvtColor(clean[0], cv.COLOR_RGB2GRAY).astype(np.float32)
    detail = np.abs(y - cv.GaussianBlur(y, (0, 0), 1.5))
    L, T2, T1 = [], [], []
    for i in range(len(low)):
        for _ in range(per_frame):
            for _try in range(10):   # mostly textured crops, some flat ones (they must stay clean)
                y0 = int(rng.integers(0, (h - LOW) // 2 + 1)) * 2
                x0 = int(rng.integers(0, (w - LOW) // 2 + 1)) * 2
                if detail[y0:y0 + LOW, x0:x0 + LOW].mean() > 2.5 or rng.random() < 0.15:
                    break
            L.append(low[i][y0:y0 + LOW, x0:x0 + LOW])
            T2.append(truth[i][2 * y0:2 * y0 + 2 * LOW, 2 * x0:2 * x0 + 2 * LOW])
            T1.append(clean[i][y0:y0 + LOW, x0:x0 + LOW])
    return L, T2, T1


def one_clip(args):
    path, seed, segments, run, per_frame = args
    rng = np.random.default_rng(seed)
    L, T2, T1 = [], [], []
    try:
        groups = read_frames(path, segments, run, 2160)
    except Exception as e:   # noqa: BLE001
        return path, [], [], [], str(e)
    for g in groups:
        g = [f[:f.shape[0] // 4 * 4, :f.shape[1] // 4 * 4] for f in g]
        low, truth, clean = degrade(g, rng)
        a, b, c = crops(low, truth, clean, rng, per_frame)
        L += a
        T2 += b
        T1 += c
    return path, L, T2, T1, ''


def main():
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument('--video', action='append', required=True)
    ap.add_argument('--out', type=Path, required=True)
    ap.add_argument('--segments', type=int, default=10)
    ap.add_argument('--run', type=int, default=3)
    ap.add_argument('--per-frame', type=int, default=8)
    ap.add_argument('--workers', type=int, default=10)
    ap.add_argument('--seed', type=int, default=3)
    args = ap.parse_args()
    jobs = [(v, args.seed * 1000 + i, args.segments, args.run, args.per_frame) for i, v in enumerate(args.video)]
    L, T2, T1 = [], [], []
    with ProcessPoolExecutor(args.workers) as pool:
        for path, a, b, c, err in pool.map(one_clip, jobs):
            print(f'  {Path(path).name}: {len(a)} recortes {err}', flush=True)
            L += a
            T2 += b
            T1 += c
    np.savez(args.out, low=np.stack(L), t2=np.stack(T2), t1=np.stack(T1))
    print(f'{len(L)} recortes -> {args.out}', flush=True)


if __name__ == '__main__':
    main()
