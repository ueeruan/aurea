"""Real-ESRGAN general-x4v3 (the weights bundled in the app) as a PyTorch module.

Reads engine/assets/hyper/realesr-general-x4v3/{x4v3,wdn-x4v3}.bin16: the ncnn
fp32 .bin with every word in half precision. Layer order and the 4-byte type
tag before each convolution weight follow the ncnn layout of srvgg-x4.param.
`denoise` mixes the two weight sets word by word, as the engine does.
"""
from pathlib import Path

import numpy as np
import torch
from torch import nn
import torch.nn.functional as F

ROOT = Path(__file__).resolve().parents[2]
ASSETS = ROOT / 'engine/assets/hyper/realesr-general-x4v3'


class SRVGG(nn.Module):
    def __init__(self, feat=64, convs=32, scale=4):
        super().__init__()
        self.scale = scale
        self.body = nn.ModuleList([nn.Conv2d(3, feat, 3, padding=1), nn.PReLU(feat)])
        for _ in range(convs):
            self.body += [nn.Conv2d(feat, feat, 3, padding=1), nn.PReLU(feat)]
        self.body.append(nn.Conv2d(feat, 3 * scale * scale, 3, padding=1))

    def forward(self, x):
        out = x
        for layer in self.body:
            out = layer(out)
        return F.pixel_shuffle(out, self.scale) + F.interpolate(x, scale_factor=self.scale, mode='nearest')


def load_teacher(denoise=0.5):
    a = np.frombuffer((ASSETS / 'x4v3.bin16').read_bytes(), np.float16).astype(np.float32)
    b = np.frombuffer((ASSETS / 'wdn-x4v3.bin16').read_bytes(), np.float16).astype(np.float32)
    words = denoise * a + (1 - denoise) * b
    net = SRVGG()
    pos = 0

    def take(n):
        nonlocal pos
        out = words[pos:pos + n]
        pos += n
        return torch.from_numpy(out.copy())

    with torch.no_grad():
        for layer in net.body:
            if isinstance(layer, nn.Conv2d):
                pos += 1   # ncnn type tag (0 = raw fp32)
                layer.weight.copy_(take(layer.weight.numel()).view_as(layer.weight))
                layer.bias.copy_(take(layer.bias.numel()))
            else:
                layer.weight.copy_(take(layer.weight.numel()))
    assert pos == len(words), (pos, len(words))
    return net.eval()


@torch.inference_mode()
def teacher_2x(net, rgb8, tile=192):
    """x4 by the network, then a 2x2 area average: the 2x target (as the engine's Max path did)."""
    x = torch.from_numpy(rgb8.astype(np.float32) / 255).permute(2, 0, 1)[None]
    _, _, h, w = x.shape
    out = torch.zeros(1, 3, h * 2, w * 2)
    m = 10
    for y0 in range(0, h, tile):
        for x0 in range(0, w, tile):
            ya, xa = max(0, y0 - m), max(0, x0 - m)
            yb, xb = min(h, y0 + tile + m), min(w, x0 + tile + m)
            y4 = net(x[:, :, ya:yb, xa:xb]).clamp(0, 1)
            y2 = F.avg_pool2d(y4, 2)
            oy, ox = (y0 - ya) * 2, (x0 - xa) * 2
            th, tw = min(tile, h - y0) * 2, min(tile, w - x0) * 2
            out[:, :, y0 * 2:y0 * 2 + th, x0 * 2:x0 * 2 + tw] = y2[:, :, oy:oy + th, ox:ox + tw]
    return np.rint(out[0].permute(1, 2, 0).numpy() * 255).astype(np.uint8)


def check_reference():
    """The bundled meter reference: 32x32 pattern -> 128x128 at denoise 0.5."""
    ref = np.frombuffer((ASSETS / 'reference-dn50-32-x4.rgb').read_bytes(), np.uint8).reshape(128, 128, 3)
    return ref
