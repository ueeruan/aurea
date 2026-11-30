"""AureaEnchance (network) comparisons: image panels and before/after videos.

The network's pixels come from PyTorch, checked equal to the engine's Vulkan
output (max 1 code of 255) by build/adaptive-detail/enchance-v2/probe/compare_net.py.
"""
import argparse
import subprocess
import sys
from pathlib import Path

import numpy as np
import torch

sys.path.insert(0, str(Path(__file__).parent))
from distill_train import Student, run  # noqa: E402
from enchance_compare import clip, label_frame, panel  # noqa: E402
from enchance_train import ModelV1, bicubic_only  # noqa: E402
from esrgan_teacher import load_teacher, teacher_2x  # noqa: E402

import cv2 as cv  # noqa: E402


def side_by_side(path, frames, before, after, label_before, label_after, fps):
    """The same half-width window of the 2x frame: before on the left, after on the right."""
    first = before(frames[0])
    h, w = first.shape[:2]
    half = (w // 2) & ~1
    y = cv.cvtColor(first, cv.COLOR_RGB2GRAY).astype(np.float32)
    energy = np.abs(y - cv.GaussianBlur(y, (0, 0), 1.5)).mean(axis=0)
    centre = int(np.argmax(np.convolve(energy, np.ones(half) / half, mode='same')))
    x0 = int(np.clip(centre - half // 2, 0, w - half))
    ff = ['ffmpeg', '-v', 'error', '-y', '-f', 'rawvideo', '-pixel_format', 'rgb24', '-video_size', f'{2 * half}x{h}',
          '-framerate', f'{fps:.3f}', '-i', 'pipe:0', '-c:v', 'libx264', '-preset', 'slow', '-crf', '14',
          '-pix_fmt', 'yuv420p', '-movflags', '+faststart', str(path)]
    proc = subprocess.Popen(ff, stdin=subprocess.PIPE)
    for low in frames:
        frame = np.concatenate([before(low)[:, x0:x0 + half], after(low)[:, x0:x0 + half]], axis=1)
        frame[:, half - 1:half + 1] = (255, 181, 71)
        frame = label_frame(label_frame(frame, label_before), label_after, align_right=True)
        proc.stdin.write(np.ascontiguousarray(frame).tobytes())
    proc.stdin.close()
    proc.wait()
    print('  ', path.name, flush=True)


def main():
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument('--net', type=Path, required=True)
    ap.add_argument('--size', default='24x6')
    ap.add_argument('--v1', type=Path, required=True)
    ap.add_argument('--out', type=Path, required=True)
    ap.add_argument('--image', action='append', default=[], metavar='NAME=VIDEO@SECONDS')
    ap.add_argument('--video', action='append', default=[], metavar='NAME=VIDEO@SECONDS:FRAMES')
    ap.add_argument('--teacher', action='store_true', help='add the Real-ESRGAN column (slow on CPU)')
    args = ap.parse_args()
    args.out.mkdir(parents=True, exist_ok=True)
    torch.set_num_threads(6)
    c, n = (int(v) for v in args.size.split('x'))
    net = Student(c, n, 2)
    net.load_state_dict(torch.load(args.net))
    net.eval()
    v1 = ModelV1(args.v1)
    teacher = load_teacher(0.5) if args.teacher else None
    new = lambda low: run(net, low)

    for spec in args.image:
        name, rest = spec.split('=', 1)
        path, t = rest.rsplit('@', 1)
        low = clip(path, float(t), 1)[0][0]
        h, w = low.shape[:2]
        imgs = [bicubic_only(low), v1.apply(low), new(low)]
        labels = ['Antes (ampliação comum)', 'AureaEnchance atual', 'AureaEnchance novo']
        if teacher is not None:
            imgs.append(teacher_2x(teacher, low))
            labels.append('Real-ESRGAN (referência pesada)')
        panel(args.out / f'{name}-2x.png', imgs, labels, f'{name} · {w}×{h} → {2 * w}×{2 * h}',
              'Vídeo real em baixa resolução. Recortes ampliados pixel a pixel.', width=440 if len(imgs) > 3 else 560)

    for spec in args.video:
        name, rest = spec.split('=', 1)
        path, tail = rest.rsplit('@', 1)
        t, count = tail.split(':')
        frames, fps = clip(path, float(t), int(count))
        side_by_side(args.out / f'{name}-antes-depois.mp4', frames, bicubic_only, new, 'Antes', 'AureaEnchance novo', fps)


if __name__ == '__main__':
    main()
