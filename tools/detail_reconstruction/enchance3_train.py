"""Train AureaEnchance v3 on real pairs (enchance3_data.py) and export it for
the engine (AureaEnchanceNet.inl, run by aurea_enchance_*.comp).

Architecture (half-resolution space, what the GPU runs):
    pixel unshuffle 2 (3 -> 12 channels at half size)
    conv3x3 12->C, PReLU, N x (conv3x3 C->C, PReLU), conv3x3 C->3*(2s)^2
    pixel shuffle 2s, + bilinear 2x (s = 2) or identity (s = 1) of the input.
Every layer reads with replicate padding (clamped reads on the GPU). Working
at half size makes each layer a quarter of the pixels: twice the channels and
twice the field of view of v2 for less arithmetic.

    python enchance3_train.py --data dados.npz --val val.npz --out dir --sizes 32x6,48x5
    python enchance3_train.py --export dir/v3-t2-32x6.pt,dir/v3-t1-32x6.pt --inl ../../engine/src/effects/builtin/AureaEnchanceNet.inl
"""
import argparse
import sys
import time
from pathlib import Path

import numpy as np
import torch
from torch import nn
import torch.nn.functional as F

sys.path.insert(0, str(Path(__file__).parent))
from distill_train import layer_rows  # noqa: E402


class Student3(nn.Module):
    def __init__(self, channels=32, layers=6, scale=2):
        super().__init__()
        self.scale = scale
        conv = lambda i, o: nn.Conv2d(i, o, 3, padding=1, padding_mode='replicate')
        self.head = conv(12, channels)
        self.acts = nn.ModuleList([nn.PReLU(channels) for _ in range(layers + 1)])
        self.body = nn.ModuleList([conv(channels, channels) for _ in range(layers)])
        self.tail = conv(channels, 3 * (2 * scale) ** 2)
        nn.init.zeros_(self.tail.weight)
        nn.init.zeros_(self.tail.bias)

    def forward(self, x):
        h, w = x.shape[-2:]
        xe = F.pad(x, (0, w & 1, 0, h & 1), mode='replicate') if (h | w) & 1 else x
        y = self.acts[0](self.head(F.pixel_unshuffle(xe, 2)))
        for conv, act in zip(self.body, self.acts[1:]):
            y = act(conv(y))
        r = F.pixel_shuffle(self.tail(y), 2 * self.scale)[..., :h * self.scale, :w * self.scale]
        base = x if self.scale == 1 else F.interpolate(x, scale_factor=self.scale, mode='bilinear', align_corners=False)
        return base + r

    def macs_per_pixel(self):
        """Per input pixel (each half-size layer covers 4 input pixels)."""
        c = self.head.out_channels
        return 9 * (12 * c + len(self.body) * c * c + c * 3 * (2 * self.scale) ** 2) // 4


def sobel(x):
    k = torch.tensor([[-1, 0, 1], [-2, 0, 2], [-1, 0, 1]], dtype=x.dtype, device=x.device) / 8
    k = torch.stack([k, k.t()])[:, None].repeat(3, 1, 1, 1)
    return F.conv2d(F.pad(x, (1, 1, 1, 1), mode='replicate'), k, groups=3)


class Batches:
    """Random even-aligned crops with flips/transposes, built on the GPU."""

    def __init__(self, data, key, dev, crop=64):
        self.low = torch.from_numpy(data['low'])           # N,96,96,3 uint8 (CPU)
        self.tgt = torch.from_numpy(data[key])
        self.sc = 2 if key == 't2' else 1
        self.crop, self.dev = crop, dev
        self.side = self.low.shape[1]

    def __call__(self, size, gen):
        n, c, sc = len(self.low), self.crop, self.sc
        idx = torch.randint(0, n, (size,), generator=gen)
        oy = torch.randint(0, (self.side - c) // 2 + 1, (size,), generator=gen) * 2
        ox = torch.randint(0, (self.side - c) // 2 + 1, (size,), generator=gen) * 2
        r = torch.arange(c)
        xs = self.low[idx[:, None, None], (oy[:, None] + r)[:, :, None], (ox[:, None] + r)[:, None, :]]
        r = torch.arange(c * sc)
        ys = self.tgt[idx[:, None, None], (oy[:, None] * sc + r)[:, :, None], (ox[:, None] * sc + r)[:, None, :]]
        to = lambda t: t.to(self.dev, non_blocking=True).permute(0, 3, 1, 2).float() / 255
        xs, ys = to(xs), to(ys)
        k = int(torch.randint(0, 8, (1,), generator=gen))
        if k & 1:
            xs, ys = xs.flip(3), ys.flip(3)
        if k & 2:
            xs, ys = xs.flip(2), ys.flip(2)
        if k & 4:
            xs, ys = xs.transpose(2, 3), ys.transpose(2, 3)
        return xs, ys


def psnr(a, b):
    return float(10 * torch.log10(1 / F.mse_loss(a.clamp(0, 1), b).clamp_min(1e-10)))


@torch.inference_mode()
def evaluate(net, val, key, dev, base_only=False):
    sc = 2 if key == 't2' else 1
    out = []
    for i in range(0, len(val['low']), 64):
        x = torch.from_numpy(val['low'][i:i + 64]).to(dev).permute(0, 3, 1, 2).float() / 255
        y = torch.from_numpy(val[key][i:i + 64]).to(dev).permute(0, 3, 1, 2).float() / 255
        if base_only:
            p = x if sc == 1 else F.interpolate(x, scale_factor=2, mode='bicubic', align_corners=False)
        else:
            p = net(x)
        b = 8 * sc   # ignore the outer ring (the crop's own border)
        out.append(psnr(p[..., b:-b, b:-b], y[..., b:-b, b:-b]))
    return float(np.mean(out))


def train(data, val, key, channels, layers, steps, dev, log, seed=0, batch=32, grad=0.5):
    torch.manual_seed(seed)
    gen = torch.Generator().manual_seed(seed)
    scale = 2 if key == 't2' else 1
    net = Student3(channels, layers, scale).to(dev)
    opt = torch.optim.AdamW(net.parameters(), lr=1e-3, weight_decay=0)
    sched = torch.optim.lr_scheduler.OneCycleLR(opt, max_lr=1e-3, total_steps=steps, pct_start=0.04)
    batches = Batches(data, key, dev)
    t0 = time.time()
    for step in range(steps):
        x, y = batches(batch, gen)
        out = net(x)
        b = 4 * scale
        o, t = out[..., b:-b, b:-b], y[..., b:-b, b:-b]
        loss = torch.sqrt((o - t) ** 2 + 1e-6).mean() + grad * (sobel(o) - sobel(t)).abs().mean()
        opt.zero_grad(set_to_none=True)
        loss.backward()
        opt.step()
        sched.step()
        if (step + 1) % 2000 == 0:
            net.eval()
            log(f'    {key} C{channels} N{layers} passo {step + 1}/{steps} perda {loss.item() * 255:.2f} '
                f'PSNR val {evaluate(net, val, key, dev):.3f} ({time.time() - t0:.0f} s)')
            net.train()
    return net.eval()


def export_inl(nets, path, note):
    """`nets` = {'2x': Student3(scale 2), '1x': Student3(scale 1)} -> AureaEnchanceNet.inl."""
    rows, out = [], []
    for name, net in nets.items():
        net = net.cpu()
        desc = []
        layers = [layer_rows(net.head, net.acts[0])]
        layers += [layer_rows(c, a) for c, a in zip(net.body, net.acts[1:])]
        layers.append(layer_rows(net.tail, None))
        for gin, gout, prelu, r in layers:
            desc.append(f'{{{gin}u, {gout}u, {len(rows)}u, {"true" if prelu else "false"}}}')
            rows += r
        out.append((name, desc))
    while len(rows) % 256:
        rows.append(np.zeros(4, np.float32))
    lit = lambda v: (t if any(ch in t for ch in '.en') else t + '.0') + 'f' if (t := f'{float(v):.8g}') else t
    c = next(iter(nets.values()))
    lines = ['// AureaEnchance v3 network weights. Generated by tools/detail_reconstruction/enchance3_train.py:',
             f'// {c.head.out_channels} channels, {len(c.body) + 2} layers at half resolution (pixel unshuffle 2),',
             f'// trained on real high-quality frames against phone-quality copies. {note}',
             '// Layout: see aurea_enchance_conv.comp. Rows are 256 vec4 wide in the data texture.',
             f'inline constexpr u32 kEnchanceWeightRows = {len(rows) // 256}u;']
    for name, desc in out:
        lines.append(f'inline constexpr EnchanceLayer kEnchance{name}[] = {{' + ', '.join(desc) + '};')
    lines.append('inline constexpr Vec4 kEnchanceWeights[] = {')
    lines += ['    {' + ', '.join(lit(v) for v in r) + '},' for r in rows]
    lines.append('};')
    Path(path).write_text(chr(10).join(lines) + chr(10), encoding='utf-8')
    return len(rows)


def load(path):
    sd = torch.load(path, map_location='cpu')
    c = sd['head.weight'].shape[0]
    n = sum(1 for k in sd if k.startswith('body.') and k.endswith('.weight'))
    scale = 2 if sd['tail.weight'].shape[0] == 48 else 1
    net = Student3(c, n, scale)
    net.load_state_dict(sd)
    return net.eval()


def main():
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument('--data', type=Path, action='append')
    ap.add_argument('--val', type=Path)
    ap.add_argument('--out', type=Path)
    ap.add_argument('--sizes', default='32x6')
    ap.add_argument('--keys', default='t2,t1')
    ap.add_argument('--steps', type=int, default=30000)
    ap.add_argument('--grad', type=float, default=0.5)
    ap.add_argument('--export', help='2x.pt,1x.pt')
    ap.add_argument('--inl', type=Path)
    ap.add_argument('--note', default='')
    args = ap.parse_args()
    if args.export:
        a, b = args.export.split(',')
        n = export_inl({'2x': load(a), '1x': load(b)}, args.inl, args.note)
        print(f'{n} linhas -> {args.inl}')
        return
    dev = 'cuda' if torch.cuda.is_available() else 'cpu'
    args.out.mkdir(parents=True, exist_ok=True)
    parts = [np.load(p) for p in args.data]
    data = {k: np.concatenate([p[k] for p in parts]) for k in ('low', 't2', 't1')}
    val = dict(np.load(args.val))
    log = lambda s: print(s, flush=True)
    log(f'{len(data["low"])} recortes de treino, {len(val["low"])} de validação, {dev}')
    for key in args.keys.split(','):
        log(f'  base bicúbica/identidade {key}: PSNR val {evaluate(None, val, key, dev, base_only=True):.3f}')
        for size in args.sizes.split(','):
            c, n = (int(v) for v in size.split('x'))
            net = train(data, val, key, c, n, args.steps, dev, log, grad=args.grad)
            torch.save(net.state_dict(), args.out / f'v3-{key}-{c}x{n}.pt')
            log(f'  pronto {key} C{c} N{n}: {net.macs_per_pixel()} MAC por pixel de entrada, '
                f'PSNR val {evaluate(net, val, key, dev):.3f}')


if __name__ == '__main__':
    main()
