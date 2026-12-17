"""Empacota os modelos de rosto de ANIME do Aurea Live2D:
  anime-landmarks.tnet  HRNetV2-W18, 28 pontos (hysts/anime-face-detector-hrnetv2, MIT)
  anime-face.casc       cascata LBP (nagadomi/lbpcascade_animeface, MIT)

    python -I tools/character/pack_anime.py <model.safetensors> <lbpcascade_animeface.xml> engine/assets/character

A rede e remontada pelos nomes dos pesos; a normalizacao em lote (BN) e
incorporada na convolucao anterior e os pesos viram fp16.
"""
import hashlib, json, pathlib, re, struct, sys
import numpy as np

CONV, ADD, RELU, CONCAT, BILINEAR = 1, 4, 10, 20, 23


def read(path):
    b = pathlib.Path(path).read_bytes()
    n = struct.unpack("<Q", b[:8])[0]
    h = json.loads(b[8:8 + n])
    h.pop("__metadata__", None)
    out = {}
    for k, v in h.items():
        a, e = v["data_offsets"]
        out[k] = np.frombuffer(b[8 + n + a:8 + n + e], {"F32": "<f4", "I64": "<i8"}[v["dtype"]]).reshape(v["shape"])
    return out


class Graph:
    def __init__(self, w):
        self.w, self.tensors, self.ops, self.blob, self.shape = w, [], [], bytearray(), {}

    def new(self, shape, data=None):
        offset = count = 0
        if data is not None:
            self.blob += b"\0" * (-len(self.blob) % 16)
            offset, count = len(self.blob), data.size
            self.blob += data.astype(np.float16).tobytes()
        self.tensors.append(struct.pack("<7i", int(data is not None), *([1] * (4 - len(shape)) + list(shape)), offset, count))
        self.shape[len(self.tensors) - 1] = list(shape)
        return len(self.tensors) - 1

    def op(self, code, ins, shape, act=0, pad=0, stride=1, p=(0, 0, 0, 0)):
        o = self.new(shape)
        self.ops.append(struct.pack("<16i", code, act, pad, stride, stride, len(ins), *(list(ins) + [-1] * (3 - len(ins))), o, *p, 0, 0))
        return o

    def conv(self, x, conv, bn=None, stride=1, relu=False):
        w = self.w[conv + ".weight"].astype(np.float64)
        bias = self.w[conv + ".bias"].astype(np.float64) if conv + ".bias" in self.w else np.zeros(len(w))
        if bn:
            k = self.w[bn + ".weight"] / np.sqrt(self.w[bn + ".running_var"].astype(np.float64) + 1e-5)
            w, bias = w * k[:, None, None, None], (bias - self.w[bn + ".running_mean"]) * k + self.w[bn + ".bias"]
        o, i, kh, kw = w.shape
        _, h, wd, c = self.shape[x]
        assert c == i and np.abs(w).max() < 6e4
        weights, b = self.new([o, kh, kw, i], w.transpose(0, 2, 3, 1)), self.new([o], bias)
        # pad 2 = borda simetrica (kernel // 2), a do PyTorch.
        return self.op(CONV, [x, weights, b], [1, (h + stride - 1) // stride, (wd + stride - 1) // stride, o], int(relu), 2, stride)

    def add(self, a, b, relu=False):
        return self.op(ADD, [a, b], self.shape[a], int(relu))

    def resize(self, x, size):
        return self.op(BILINEAR, [x], [1, size, size, self.shape[x][3]], p=(1, 0, 0, 0))

    def concat(self, a, b):
        s = self.shape[a]
        return self.op(CONCAT, [a, b], [1, s[1], s[2], s[3] + self.shape[b][3]], p=(3, 0, 0, 0))

    def save(self, inputs, outputs, path):
        body = struct.pack("<4s4i", b"ATN1", len(self.tensors), len(self.ops), len(inputs), len(outputs)) + b"".join(self.tensors) + b"".join(self.ops)
        body += struct.pack(f"<{len(inputs) + len(outputs)}i", *inputs, *outputs)
        body += b"\0" * (-(len(body) + 4) % 16)
        body += struct.pack("<i", len(body) + 4)
        write(path, body + bytes(self.blob))


def write(path, data):
    path.write_bytes(data)
    print(f"{path.name:24s} {len(data):9d}  {hashlib.sha256(data).hexdigest()}")


def hrnet(w, path):
    g = Graph(w)
    B = "backbone."
    image = x = g.new([1, 256, 256, 3])
    x = g.conv(x, B + "conv1", B + "bn1", 2, True)
    x = g.conv(x, B + "conv2", B + "bn2", 2, True)
    for k in range(4):
        n = f"{B}layer1.{k}."
        y = g.conv(x, n + "conv1", n + "bn1", 1, True)
        y = g.conv(y, n + "conv2", n + "bn2", 1, True)
        y = g.conv(y, n + "conv3", n + "bn3")
        x = g.add(y, g.conv(x, n + "downsample.0", n + "downsample.1") if k == 0 else x, True)

    def module(n, xs):
        for b in range(len(xs)):
            for k in range(4):
                q = f"{n}.branches.{b}.{k}."
                y = g.conv(xs[b], q + "conv1", q + "bn1", 1, True)
                xs[b] = g.add(g.conv(y, q + "conv2", q + "bn2"), xs[b], True)
        out = []
        for i in range(len(xs)):
            parts = []
            for j in range(len(xs)):
                q = f"{n}.fuse_layers.{i}.{j}"
                if j == i:
                    parts.append(xs[j])
                elif j > i:
                    parts.append(g.resize(g.conv(xs[j], q + ".0", q + ".1"), g.shape[xs[i]][1]))
                else:
                    y = xs[j]
                    for k in range(i - j):
                        y = g.conv(y, f"{q}.{k}.0", f"{q}.{k}.1", 2, k != i - j - 1)
                    parts.append(y)
            y = parts[0]
            for k in range(1, len(parts)):
                y = g.add(y, parts[k], k == len(parts) - 1)
            out.append(y)
        return out

    t = B + "transition"
    xs = [g.conv(x, t + "1.0.0", t + "1.0.1", 1, True), g.conv(x, t + "1.1.0.0", t + "1.1.0.1", 2, True)]
    xs = module(B + "stage2.0", xs)
    xs.append(g.conv(xs[-1], t + "2.2.0.0", t + "2.2.0.1", 2, True))
    for k in range(4):
        xs = module(f"{B}stage3.{k}", xs)
    xs.append(g.conv(xs[-1], t + "3.3.0.0", t + "3.3.0.1", 2, True))
    for k in range(3):
        xs = module(f"{B}stage4.{k}", xs)
    y = xs[0]
    for v in xs[1:]:
        y = g.concat(y, g.resize(v, g.shape[xs[0]][1]))
    y = g.conv(y, "keypoint_head.final_layer.0", "keypoint_head.final_layer.1", 1, True)
    g.save([image], [g.conv(y, "keypoint_head.final_layer.3")], path)


def cascade(xml, path):
    """ACF1: estagios (n, limiar), fracos (retangulo, 8 mascaras, 2 folhas), retangulos 4xu8."""
    t = re.sub(r"<!--.*?-->", "", pathlib.Path(xml).read_text(), flags=re.S)
    stages = re.split(r"<stageThreshold>", t)[1:]
    rects = [[int(v) for v in r.split()] for r in re.findall(r"<rect>(.*?)</rect>", t, re.S)]
    head, weak = b"", b""
    total = 0
    for s in stages:
        nodes = re.findall(r"<internalNodes>(.*?)</internalNodes>\s*<leafValues>(.*?)</leafValues>", s, re.S)
        head += struct.pack("<if", len(nodes), float(s.split("<")[0]))
        for a, b in nodes:
            v, leaf = [int(q) for q in a.split()], [float(q) for q in b.split()]
            assert len(v) == 11 and v[:2] == [0, -1] and len(leaf) == 2 and v[2] < len(rects)
            weak += struct.pack("<i8i2f", v[2], *v[3:], *leaf)
            total += 1
    assert all(len(r) == 4 and r[0] + 3 * r[2] <= 24 and r[1] + 3 * r[3] <= 24 for r in rects)
    write(path, struct.pack("<4s3i", b"ACF1", len(stages), total, len(rects)) + head + weak + b"".join(struct.pack("<4B", *r) for r in rects))


if __name__ == "__main__":
    out = pathlib.Path(sys.argv[3])
    hrnet(read(sys.argv[1]), out / "anime-landmarks.tnet")
    cascade(sys.argv[2], out / "anime-face.casc")
