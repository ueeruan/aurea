"""Train the AureaEnchance student: a small convolutional network that imitates
Real-ESRGAN (general-x4v3) at a fraction of its cost.

Architecture (what aurea_enchance_*.comp runs on the GPU, in low-resolution space):
    conv3x3 3->C, PReLU, N x (conv3x3 C->C, PReLU), conv3x3 C->3*s*s, pixel shuffle s,
    + bilinear (s = 2) or identity (s = 1) of the input.
"""
import argparse
import json
import sys
import time
from pathlib import Path

import numpy as np
import torch
from torch import nn
import torch.nn.functional as F

sys.path.insert(0, str(Path(__file__).parent))


class Student(nn.Module):
    def __init__(self, channels=16, layers=4, scale=2):
        super().__init__()
        self.scale = scale
        # Replicate padding = the GPU reading each layer with clamp-to-edge.
        conv = lambda i, o: nn.Conv2d(i, o, 3, padding=1, padding_mode='replicate')
        self.head = conv(3, channels)
        self.acts = nn.ModuleList([nn.PReLU(channels) for _ in range(layers + 1)])
        self.body = nn.ModuleList([conv(channels, channels) for _ in range(layers)])
        self.tail = conv(channels, 3 * scale * scale)
        nn.init.zeros_(self.tail.weight)
        nn.init.zeros_(self.tail.bias)

    def base(self, x):
        if self.scale == 1:
            return x
        return F.interpolate(x, scale_factor=self.scale, mode='bilinear', align_corners=False)

    def forward(self, x):
        y = self.acts[0](self.head(x))
        for conv, act in zip(self.body, self.acts[1:]):
            y = act(conv(y))
        r = self.tail(y)
        if self.scale > 1:
            r = F.pixel_shuffle(r, self.scale)
        return self.base(x) + r

    def macs_per_pixel(self):
        c = self.head.out_channels
        return 9 * (3 * c + len(self.body) * c * c + c * 3 * self.scale * self.scale)


def batches(data, key, size, rng, crop=64, ctx=8):
    """Low crops are 104 px (the teacher's 80 px centre + 12 px margin). Take a
    crop x crop window of the centre plus `ctx` px of real context around it;
    the loss looks only at the window."""
    low, tgt = data['low'], data[key]
    sc = 2 if key == 't2' else 1
    n = len(low)
    while True:
        xs, ys = [], []
        for i in rng.integers(0, n, size):
            ty, tx = (int(v) for v in rng.integers(0, 80 - crop + 1, 2))
            a = low[i, ty + 12 - ctx:ty + 12 + crop + ctx, tx + 12 - ctx:tx + 12 + crop + ctx]
            b = tgt[i, ty * sc:(ty + crop) * sc, tx * sc:(tx + crop) * sc]
            k = int(rng.integers(0, 8))
            if k & 1:
                a, b = a[:, ::-1], b[:, ::-1]
            if k & 2:
                a, b = a[::-1], b[::-1]
            if k & 4:
                a, b = a.transpose(1, 0, 2), b.transpose(1, 0, 2)
            xs.append(np.ascontiguousarray(a))
            ys.append(np.ascontiguousarray(b))
        to = lambda v: torch.from_numpy(np.stack(v).astype(np.float32) / 255).permute(0, 3, 1, 2)
        yield to(xs), to(ys)


def train(data, key, channels, layers, steps, threads, seed=0, log=None):
    torch.manual_seed(seed)
    torch.set_num_threads(threads)
    rng = np.random.default_rng(seed)
    scale = 2 if key == 't2' else 1
    net = Student(channels, layers, scale)
    opt = torch.optim.Adam(net.parameters(), lr=2e-3)
    sched = torch.optim.lr_scheduler.OneCycleLR(opt, max_lr=2e-3, total_steps=steps, pct_start=0.05)
    gen = batches(data, key, 16, rng)
    t0 = time.time()
    for step in range(steps):
        x, y = next(gen)
        out = net(x)
        b = 8 * scale   # the context ring
        loss = F.l1_loss(out[:, :, b:-b, b:-b], y)
        opt.zero_grad(set_to_none=True)
        loss.backward()
        opt.step()
        sched.step()
        if (step + 1) % 500 == 0 and log:
            log(f'    {key} C{channels} N{layers} passo {step + 1}/{steps} L1 {loss.item() * 255:.2f} ({time.time() - t0:.0f} s)')
    return net.eval()


@torch.inference_mode()
def run(net, rgb8):
    x = torch.from_numpy(rgb8.astype(np.float32) / 255).permute(2, 0, 1)[None]
    return np.rint(net(x).clamp(0, 1)[0].permute(1, 2, 0).numpy() * 255).astype(np.uint8)


def layer_rows(conv, act):
    """One layer for aurea_enchance_conv.comp: per output group, per input group,
    per tap (ky * 3 + kx), 4 rows (one per output channel) of 4 input channels;
    then one bias row and one PReLU slope row per output group."""
    w = conv.weight.detach().numpy()
    cout, cin = w.shape[:2]
    gout, gin = (cout + 3) // 4, (cin + 3) // 4
    wp = np.zeros((gout * 4, gin * 4, 3, 3), np.float32)
    wp[:cout, :cin] = w
    rows = []
    for og in range(gout):
        for ig in range(gin):
            for t in range(9):
                for r in range(4):
                    rows.append(wp[og * 4 + r, ig * 4:ig * 4 + 4, t // 3, t % 3])
    bias = np.zeros(gout * 4, np.float32)
    bias[:cout] = conv.bias.detach().numpy()
    slope = np.zeros(gout * 4, np.float32)
    if act is not None:
        slope[:cout] = act.weight.detach().numpy()
    rows += list(bias.reshape(gout, 4)) + list(slope.reshape(gout, 4))
    return gin, gout, act is not None, rows


def net_layers(net):
    layers = [layer_rows(net.head, net.acts[0])]
    layers += [layer_rows(c, a) for c, a in zip(net.body, net.acts[1:])]
    layers.append(layer_rows(net.tail, None))
    return layers


def export_inl(nets, path):
    """`nets` = {'2x': Student(scale 2), '1x': Student(scale 1)} -> AureaEnchanceNet.inl."""
    rows, out = [], []
    for name, net in nets.items():
        desc = []
        for gin, gout, prelu, r in net_layers(net):
            desc.append(f'{{{gin}u, {gout}u, {len(rows)}u, {"true" if prelu else "false"}}}')
            rows += r
        out.append((name, desc))
    while len(rows) % 256:
        rows.append(np.zeros(4, np.float32))
    lit = lambda v: (t if any(ch in t for ch in '.en') else t + '.0') + 'f' if (t := f'{float(v):.8g}') else t
    c = next(iter(nets.values()))
    lines = ['// AureaEnchance network weights. Generated by tools/detail_reconstruction/distill_train.py:',
             f'// a {c.head.out_channels}-channel, {len(c.body) + 2}-layer student of Real-ESRGAN general-x4v3.',
             '// Layout: see aurea_enchance_conv.comp. Rows are 256 vec4 wide in the data texture.',
             f'inline constexpr u32 kEnchanceWeightRows = {len(rows) // 256}u;']
    for name, desc in out:
        tag = 'k2x' if name == '2x' else 'k1x'
        lines.append(f'inline constexpr EnchanceLayer kEnchance{tag[1:]}[] = {{' + ', '.join(desc) + '};')
    lines.append('inline constexpr Vec4 kEnchanceWeights[] = {')
    lines += ['    {' + ', '.join(lit(v) for v in r) + '},' for r in rows]
    lines.append('};')
    Path(path).write_text(chr(10).join(lines) + chr(10), encoding='utf-8')
    return len(rows)


def main():
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument('--data', type=Path, action='append', required=True)
    ap.add_argument('--out', type=Path, required=True)
    ap.add_argument('--sizes', default='16x4,24x5,32x6')
    ap.add_argument('--key', default='t2', choices=('t2', 't1'))
    ap.add_argument('--steps', type=int, default=8000)
    ap.add_argument('--threads', type=int, default=6)
    args = ap.parse_args()
    args.out.mkdir(parents=True, exist_ok=True)
    parts = [np.load(p) for p in args.data]
    data = {k: np.concatenate([p[k] for p in parts]) for k in ('low', 't2', 't1')}
    print(f'{len(data["low"])} recortes', flush=True)
    for size in args.sizes.split(','):
        c, n = (int(v) for v in size.split('x'))
        net = train(data, args.key, c, n, args.steps, args.threads, log=lambda s: print(s, flush=True))
        torch.save(net.state_dict(), args.out / f'aluno-{args.key}-{c}x{n}.pt')
        print(f'  pronto C{c} N{n}: {net.macs_per_pixel()} MAC por pixel', flush=True)


if __name__ == '__main__':
    main()
