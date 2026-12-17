"""Empacota redes TFLite do MediaPipe (Google, Apache-2.0) no formato .tnet do
executor proprio do motor (engine/src/ai/TinyNet.cpp): grafo em i32 + pesos fp16.

    python -I tools/character/pack_nets.py <pasta do face_landmarker extraido> <selfie_multiclass.tflite> engine/assets/character

Le o flatbuffer direto (sem o pacote tflite). Nenhum peso e alterado: os fp16 do
Google sao copiados e os fp32 viram fp16 (o erro medido esta no README da pasta).
"""
import hashlib, pathlib, struct, sys
import numpy as np

NAMES = {0: "ADD", 2: "CONCATENATION", 3: "CONV_2D", 4: "DEPTHWISE_CONV_2D", 6: "DEQUANTIZE", 14: "LOGISTIC",
         17: "MAX_POOL_2D", 18: "MUL", 19: "RELU", 22: "RESHAPE", 23: "RESIZE_BILINEAR", 25: "SOFTMAX", 34: "PAD",
         39: "TRANSPOSE", 40: "MEAN", 41: "SUB", 42: "DIV", 45: "STRIDED_SLICE", 54: "PRELU", 59: "NEG",
         67: "TRANSPOSE_CONV", 74: "SUM", 75: "SQRT", 76: "RSQRT", 97: "RESIZE_NEAREST", 99: "SQUARED_DIFFERENCE"}
CODE = {n: i + 1 for i, n in enumerate(["CONV_2D", "DEPTHWISE_CONV_2D", "TRANSPOSE_CONV", "ADD", "SUB", "MUL", "DIV",
        "SQUARED_DIFFERENCE", "PRELU", "RELU", "LOGISTIC", "SOFTMAX", "SQRT", "RSQRT", "NEG", "RESHAPE", "TRANSPOSE",
        "MEAN", "SUM", "CONCATENATION", "PAD", "MAX_POOL_2D", "RESIZE_BILINEAR", "RESIZE_NEAREST", "STRIDED_SLICE"])}
NP = {0: np.float32, 1: np.float16, 2: np.int32, 3: np.uint8, 4: np.int64, 9: np.int8}


class Table:
    def __init__(self, b, p):
        self.b, self.p = b, p
        self.v = p - struct.unpack_from("<i", b, p)[0]
        self.n = struct.unpack_from("<H", b, self.v)[0]

    def off(self, i):
        k = 4 + 2 * i
        return struct.unpack_from("<H", self.b, self.v + k)[0] if k < self.n else 0

    def scalar(self, i, f, default=0):
        o = self.off(i)
        return struct.unpack_from("<" + f, self.b, self.p + o)[0] if o else default

    def ref(self, i):
        o = self.off(i)
        return self.p + o + struct.unpack_from("<I", self.b, self.p + o)[0] if o else 0

    def table(self, i):
        q = self.ref(i)
        return Table(self.b, q) if q else None

    def tables(self, i):
        q = self.ref(i)
        n = struct.unpack_from("<I", self.b, q)[0] if q else 0
        return [Table(self.b, q + 4 + 4 * k + struct.unpack_from("<I", self.b, q + 4 + 4 * k)[0]) for k in range(n)]

    def vector(self, i, t):
        q = self.ref(i)
        return np.frombuffer(self.b, t, struct.unpack_from("<I", self.b, q)[0], q + 4) if q else np.zeros(0, t)


class Model:
    def __init__(self, data):
        root = Table(data, struct.unpack_from("<I", data, 0)[0])
        self.codes = [max(c.scalar(0, "b"), c.scalar(3, "i")) for c in root.tables(1)]
        g = root.tables(2)[0]
        self.buffers, self.tensors, self.ops = root.tables(4), g.tables(0), g.tables(3)
        self.inputs, self.outputs = [int(x) for x in g.vector(1, np.int32)], [int(x) for x in g.vector(2, np.int32)]
        self.producer = {int(o): op for op in self.ops for o in op.vector(2, np.int32)}

    def name(self, op):
        return NAMES.get(self.codes[op.scalar(0, "I")], str(self.codes[op.scalar(0, "I")]))

    def shape(self, t):
        return [int(x) for x in self.tensors[t].vector(0, np.int32)]

    def const(self, t):
        raw = self.buffers[self.tensors[t].scalar(2, "I")].vector(0, np.uint8)
        if raw.size:
            assert not self.tensors[t].off(6), "tensor esparso"
            return np.frombuffer(raw.tobytes(), NP[self.tensors[t].scalar(1, "b")]).reshape(self.shape(t))
        op = self.producer.get(t)
        return self.const(int(op.vector(1, np.int32)[0])) if op is not None and self.name(op) == "DEQUANTIZE" else None


def pack(data, out):
    m = Model(data)
    ids, tensors, ops, blob = {}, [], [], bytearray()

    def tensor(t):
        if t in ids:
            return ids[t]
        shape, c = m.shape(t), m.const(t)
        dims = ([1] * (4 - len(shape)) + shape) if len(shape) <= 4 else None
        assert dims, shape
        offset, count = 0, 0
        if c is not None:
            while len(blob) % 16:
                blob.append(0)
            offset, count = len(blob), int(c.size)
            blob.extend(c.astype(np.float16).tobytes())
        ids[t] = len(tensors)
        tensors.append(struct.pack("<7i", int(c is not None), *dims, offset, count))
        return ids[t]

    alias = {}
    for op in m.ops:
        name = m.name(op)
        ins = [alias.get(int(x), int(x)) for x in op.vector(1, np.int32)]
        outs = [int(x) for x in op.vector(2, np.int32)]
        o = op.table(4)
        if name == "DEQUANTIZE":
            continue
        act = pad = 0
        sx = sy = 1
        p = [0, 0, 0, 0]
        rank = len(m.shape(ins[0]))
        axis = lambda a: (a % rank) + 4 - rank
        if name in ("CONV_2D", "DEPTHWISE_CONV_2D"):
            pad, sx, sy = o.scalar(0, "b"), o.scalar(1, "i"), o.scalar(2, "i")
            act = o.scalar(3 if name == "CONV_2D" else 4, "b")
            if name != "CONV_2D":
                assert o.scalar(3, "i") == 1
            assert o.scalar(4 if name == "CONV_2D" else 5, "i", 1) == 1
            f = m.shape(ins[1])
            # 1x1 por canal com viés = escala por canal: sai como a própria dw.
        elif name == "TRANSPOSE_CONV":
            pad, sx, sy, act = o.scalar(0, "b"), o.scalar(1, "i"), o.scalar(2, "i"), o.scalar(3, "b")
            ins = [ins[2], ins[1]] + ins[3:4]
        elif name in ("ADD", "SUB", "MUL", "DIV"):
            act = o.scalar(0, "b") if o else 0
        elif name == "MAX_POOL_2D":
            pad, sx, sy, p[0], p[1], act = o.scalar(0, "b"), o.scalar(1, "i"), o.scalar(2, "i"), o.scalar(3, "i"), o.scalar(4, "i"), o.scalar(5, "b")
        elif name == "STRIDED_SLICE":
            if np.prod(m.shape(ins[0])) == np.prod(m.shape(outs[0])):
                alias[outs[0]] = ins[0]
                continue
            # A saida pode perder eixos de tamanho 1; o executor so precisa do inicio e da forma.
            begin, stride = [int(x) for x in m.const(ins[1])], m.const(ins[3])
            assert (np.array(stride) == 1).all() and min(begin) >= 0
            mask, shrink = o.scalar(0, "i"), o.scalar(4, "i")
            begin = [0 if mask >> i & 1 else x for i, x in enumerate(begin)]
            end = [int(x) for x in m.const(ins[2])]
            full = m.shape(ins[0])
            ext = [1 if shrink >> i & 1 else (full[i] if o.scalar(1, "i") >> i & 1 else min(end[i], full[i])) - begin[i] for i in range(rank)]
            assert int(np.prod(ext)) == int(np.prod(m.shape(outs[0]))), (begin, ext)
            p = [0] * (4 - rank) + begin
            forced = [1] * (4 - rank) + ext
            ins = ins[:1]
        elif name == "RESHAPE":
            ins = ins[:1]
        elif name == "TRANSPOSE":
            perm = [int(x) for x in m.const(ins[1])]
            p = list(range(4 - rank)) + [x + 4 - rank for x in perm]
            ins = ins[:1]
        elif name in ("MEAN", "SUM"):
            a = [int(x) for x in np.atleast_1d(m.const(ins[1]))]
            assert len(a) == 1
            p[0] = axis(a[0])
            ins = ins[:1]
        elif name == "CONCATENATION":
            p[0] = axis(o.scalar(0, "i"))
            assert len(ins) == 2
        elif name == "PAD":
            c = np.array(m.const(ins[1])).reshape(-1, 2)
            assert len(c) == 4 and not c[0].any()
            p = [int(a) | int(b) << 16 for a, b in c]
            ins = ins[:1]
        elif name in ("RESIZE_BILINEAR", "RESIZE_NEAREST"):
            half = o.scalar(3 if name == "RESIZE_BILINEAR" else 1, "B") if o else 0
            corners = o.scalar(2 if name == "RESIZE_BILINEAR" else 0, "B") if o else 0
            assert not corners
            p[0] = int(half)
            ins = ins[:1]
        assert name in CODE and act in (0, 1, 3), (name, act)
        if name == "STRIDED_SLICE":
            ids[outs[0]] = len(tensors)
            tensors.append(struct.pack("<7i", 0, *forced, 0, 0))
        a = [tensor(t) for t in ins] + [-1] * (3 - len(ins))
        ops.append(struct.pack("<16i", CODE[name], act, pad, sx, sy, len(ins), *a[:3], tensor(outs[0]), *p, 0, 0))
    inputs = [tensor(t) for t in m.inputs]
    outputs = [tensor(alias.get(t, t)) for t in m.outputs]
    head = struct.pack("<4s4i", b"ATN1", len(tensors), len(ops), len(inputs), len(outputs))
    body = head + b"".join(tensors) + b"".join(ops) + struct.pack(f"<{len(inputs) + len(outputs)}i", *inputs, *outputs)
    body += b"\0" * (-(len(body) + 4) % 16 ) if (len(body) + 4) % 16 else b""
    body += struct.pack("<i", len(body) + 4)
    assert len(body) % 16 == 0
    pathlib.Path(out).write_bytes(body + bytes(blob))
    d = pathlib.Path(out).read_bytes()
    print(f"{pathlib.Path(out).name:24s} {len(d):9d}  {len(ops):3d} ops  {hashlib.sha256(d).hexdigest()}")


def main():
    face, multiclass, out = pathlib.Path(sys.argv[1]), sys.argv[2], pathlib.Path(sys.argv[3])
    pack((face / "face_detector.tflite").read_bytes(), out / "face-detector.tnet")
    pack((face / "face_landmarks_detector.tflite").read_bytes(), out / "face-landmarks.tnet")
    pack((face / "face_blendshapes.tflite").read_bytes(), out / "face-blendshapes.tnet")
    pack(pathlib.Path(multiclass).read_bytes(), out / "person-parts.tnet")


if __name__ == "__main__":
    main()
