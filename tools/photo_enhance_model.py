"""AureaEnchance Image 1.0: RealESRGAN_x4plus.pth (Xintao Wang, BSD-3-Clause) -> ncnn fp16.

Uso: python tools/photo_enhance_model.py RealESRGAN_x4plus.pth
Grava engine/assets/hyper/realesrgan-x4plus/{x4plus-fp16.param,x4plus-fp16.bin,manifest.json,
reference-32-x4.rgb}. A referencia e a saida do PyTorch (fp32, CPU) do padrao 32x32 do medidor.
"""
import hashlib, json, struct, sys
from pathlib import Path

import numpy as np
import torch
import torch.nn.functional as F

ROOT = Path(__file__).resolve().parents[1]
OUT = ROOT / 'engine/assets/hyper/realesrgan-x4plus'


class Writer:
    def __init__(self):
        self.lines, self.bin, self.blobs, self.uses = [], bytearray(), set(), {}

    def layer(self, kind, name, ins, outs, params=''):
        self.lines.append((kind, name, ins, outs, params))

    def conv(self, name, src, dst, w, b, lrelu):
        act = ' 9=2 -23310=1,2.000000e-01' if lrelu else ''
        self.layer('Convolution', name, [src], [dst], f'0={w.shape[0]} 1=3 4=1 5=1 6={w.size}{act}')
        half = w.astype(np.float16).tobytes()
        self.bin += struct.pack('<I', 0x01306B47) + half + b'\0' * (-len(half) % 4) + b.astype(np.float32).tobytes()

    def save(self, param, weights):
        # Um blob lido mais de uma vez vira um Split (regra do ncnn).
        count = {}
        for _, _, ins, _, _ in self.lines:
            for i in ins:
                count[i] = count.get(i, 0) + 1
        nxt, rows, blobs = {}, [], 0
        for kind, name, ins, outs, params in self.lines:
            real = []
            for i in ins:
                if count[i] > 1:
                    k = nxt.get(i, 0)
                    nxt[i] = k + 1
                    real.append(f'{i}_s{k}')
                else:
                    real.append(i)
            rows.append(f'{kind:<16} {name:<20} {len(real)} {len(outs)} {" ".join(real + outs)} {params}'.rstrip())
            blobs += len(outs)
            for o in outs:
                if count.get(o, 0) > 1:
                    s = [f'{o}_s{k}' for k in range(count[o])]
                    rows.append(f'{"Split":<16} {"split_" + o:<20} 1 {len(s)} {o} {" ".join(s)}')
                    blobs += len(s)
        param.write_text('7767517\n' + f'{len(rows)} {blobs}\n' + '\n'.join(rows) + '\n', newline='\n')
        weights.write_bytes(bytes(self.bin))


def torch_forward(sd, x):
    conv = lambda n, t: F.conv2d(t, sd[n + '.weight'], sd[n + '.bias'], padding=1)
    lr = lambda t: F.leaky_relu(t, 0.2)
    fea = conv('conv_first', x)
    t = fea
    for i in range(23):
        r = t
        for j in (1, 2, 3):
            p, cat = f'body.{i}.rdb{j}.conv', [r]
            for k in range(1, 5):
                cat.append(lr(conv(p + str(k), torch.cat(cat, 1))))
            r = r + 0.2 * conv(p + '5', torch.cat(cat, 1))
        t = t + 0.2 * r
    fea = fea + conv('conv_body', t)
    up = lambda t: F.interpolate(t, scale_factor=2, mode='nearest')
    fea = lr(conv('conv_up1', up(fea)))
    fea = lr(conv('conv_up2', up(fea)))
    return conv('conv_last', lr(conv('conv_hr', fea)))


def main():
    src = Path(sys.argv[1])
    sd = torch.load(src, map_location='cpu', weights_only=True)
    sd = {k: v.float() for k, v in (sd.get('params_ema') or sd.get('params') or sd).items()}
    OUT.mkdir(parents=True, exist_ok=True)
    w = Writer()
    w.layer('Input', 'in0', [], ['in0'])
    put = lambda n, a, b, act: w.conv(n.replace('body.', 'b').replace('.conv', '_').replace('.', '_'), a, b,
                                      sd[n + '.weight'].numpy(), sd[n + '.bias'].numpy(), act)
    add = lambda n, a, b, o, k: w.layer('Eltwise', n, [a, b], [o], f'0=1 -23301=2,1.000000e+00,{k:.6e}')
    put('conv_first', 'in0', 'f0', False)
    t = 'f0'
    for i in range(23):
        r = t
        for j in (1, 2, 3):
            p, cat, s = f'body.{i}.rdb{j}.conv', [r], f'b{i}r{j}'
            for k in range(1, 6):
                feed = cat[0]
                if k > 1:
                    feed = f'{s}c{k}'
                    w.layer('Concat', f'{s}cat{k}', list(cat), [feed])
                put(p + str(k), feed, f'{s}o{k}', k < 5)
                cat.append(f'{s}o{k}')
            add(f'{s}add', r, f'{s}o5', f'{s}', 0.2)
            r = s
        add(f'b{i}add', t, r, f'b{i}', 0.2)
        t = f'b{i}'
    put('conv_body', t, 'body', False)
    add('long', 'f0', 'body', 'fea', 1.0)
    w.layer('Interp', 'up1', ['fea'], ['u1'], '0=1 1=2.000000e+00 2=2.000000e+00')
    put('conv_up1', 'u1', 'v1', True)
    w.layer('Interp', 'up2', ['v1'], ['u2'], '0=1 1=2.000000e+00 2=2.000000e+00')
    put('conv_up2', 'u2', 'v2', True)
    put('conv_hr', 'v2', 'v3', True)
    put('conv_last', 'v3', 'out0', False)
    w.save(OUT / 'x4plus-fp16.param', OUT / 'x4plus-fp16.bin')

    # O padrao 32x32 do medidor (NeuralCommon: reference_pattern).
    sys.path.insert(0, str(ROOT / 'tools'))
    from hyper_models import reference_pattern
    rgb = np.asarray(reference_pattern(32, 32), np.uint8).reshape(32, 32, 3)
    with torch.inference_mode():
        y = torch_forward(sd, torch.from_numpy(rgb.astype(np.float32) / 255).permute(2, 0, 1)[None]).clamp(0, 1)
    (OUT / 'reference-32-x4.rgb').write_bytes(np.rint(y[0].permute(1, 2, 0).numpy() * 255).astype(np.uint8).tobytes())
    sha = lambda p: hashlib.sha256(p.read_bytes()).hexdigest()
    (OUT / 'manifest.json').write_text(json.dumps({
        'id': 'realesrgan-x4plus', 'use': 'AureaEnchance Image 1.0 (fotos)',
        'source': 'https://github.com/xinntao/Real-ESRGAN/releases/download/v0.1.0/RealESRGAN_x4plus.pth',
        'license': 'BSD-3-Clause (codigo e pesos), Copyright (c) 2021, Xintao Wang',
        'source_sha256': sha(src), 'converted_by': 'tools/photo_enhance_model.py', 'precision': 'fp16',
        'files': {p.name: {'sha256': sha(p), 'bytes': p.stat().st_size} for p in sorted(OUT.glob('x4plus*'))},
    }, indent=2) + '\n', newline='\n')
    print('ok', (OUT / 'x4plus-fp16.bin').stat().st_size)


if __name__ == '__main__':
    main()
