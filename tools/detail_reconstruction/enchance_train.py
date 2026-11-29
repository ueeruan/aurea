"""AureaEnchance v2: fit and evaluate the learned 2x detail filters.

The model is the one the GPU runs in engine/shaders/effects/aurea_enchance.comp:
  * a bicubic 2x base (a = -0.75) computed per output phase;
  * a luma correction: 24 neighbour differences in a 5x5 window times a
    per-class filter with 4 output phases;
  * the class comes from the 3x3 structure tensor (angle, strength, coherence).

Everything in `Model` mirrors the shader arithmetic, so the numbers measured
here are the numbers the app produces (up to float rounding).

Training data: scikit-image sample photos plus frames from local reference
videos given with --train. Evaluation videos (--test) never enter the fit.
The target is the high-resolution frame, optionally sharpened (unsharp mask),
so the filters learn to reconstruct and to restore crispness in one linear
step. Inputs are degraded the way phone video is: area downscale, light blur,
JPEG/H.264 compression and noise.
"""
import argparse
import json
import subprocess
from pathlib import Path

import cv2 as cv
import numpy as np
from skimage import data
from skimage.metrics import structural_similarity

LUMA = np.array((0.2126, 0.7152, 0.0722), np.float32)
# Cubic a = -0.75 at the two output phases (offsets -1.25, -0.25, 0.75, 1.75).
K_LO = np.array((-0.03515625, 0.26171875, 0.87890625, -0.10546875), np.float32)  # taps c-2..c+1
K_HI = K_LO[::-1].copy()                                                          # taps c-1..c+2
SAMPLE_PHOTOS = ('astronaut', 'coffee', 'chelsea', 'rocket', 'camera', 'brick', 'grass', 'gravel', 'cat',
                 'immunohistochemistry', 'hubble_deep_field', 'retina', 'coins', 'cell', 'clock', 'moon', 'text', 'page')


# ----------------------------------------------------------------------------- helpers
def luma(rgb):
    return np.ascontiguousarray(rgb @ LUMA)


def to_float(rgb8):
    return rgb8.astype(np.float32) / 255.0


def even(img):
    # Multiple of 4, so the half-size input is even (yuv420p needs it).
    return img[:img.shape[0] & ~3, :img.shape[1] & ~3]


def photo(name):
    img = getattr(data, name)()
    if img.ndim == 2:
        img = np.repeat(img[..., None], 3, axis=2)
    return even(img[..., :3].astype(np.uint8))


def video_frames(path, count, max_side, consecutive=0):
    cap = cv.VideoCapture(str(path))
    total = int(cap.get(cv.CAP_PROP_FRAME_COUNT))
    if total <= 0:
        raise ValueError(f'cannot open {path}')
    out = []
    starts = np.linspace(0.08, 0.92, count)
    for f in starts:
        cap.set(cv.CAP_PROP_POS_FRAMES, int(f * (total - 1)))
        for _ in range(max(1, consecutive)):
            ok, bgr = cap.read()
            if not ok:
                break
            h, w = bgr.shape[:2]
            r = min(1.0, max_side / max(h, w))
            rgb = cv.cvtColor(bgr, cv.COLOR_BGR2RGB)
            if r < 1.0:
                rgb = cv.resize(rgb, (int(w * r) & ~1, int(h * r) & ~1), interpolation=cv.INTER_AREA)
            out.append(even(rgb))
    cap.release()
    return out


def jpeg(rgb, q):
    _, enc = cv.imencode('.jpg', cv.cvtColor(rgb, cv.COLOR_RGB2BGR), [cv.IMWRITE_JPEG_QUALITY, int(q)])
    return cv.cvtColor(cv.imdecode(enc, cv.IMREAD_COLOR), cv.COLOR_BGR2RGB)


def h264(frames, crf):
    """Round trip a list of same-size RGB frames through libx264 (yuv420p)."""
    h, w = frames[0].shape[:2]
    ff = ['ffmpeg', '-v', 'error', '-threads', '4']
    enc = subprocess.run(ff + ['-f', 'rawvideo', '-pixel_format', 'rgb24', '-video_size', f'{w}x{h}', '-framerate', '30',
                               '-i', 'pipe:0', '-c:v', 'libx264', '-pix_fmt', 'yuv420p', '-preset', 'veryfast',
                               '-crf', str(crf), '-f', 'matroska', 'pipe:1'],
                         input=b''.join(np.ascontiguousarray(f).tobytes() for f in frames), capture_output=True, check=True).stdout
    raw = subprocess.run(ff + ['-i', 'pipe:0', '-f', 'rawvideo', '-pix_fmt', 'rgb24', 'pipe:1'],
                         input=enc, capture_output=True, check=True).stdout
    return list(np.frombuffer(raw, np.uint8).reshape(len(frames), h, w, 3))


def downscale(hr, blur=0.0):
    src = cv.GaussianBlur(hr, (0, 0), blur) if blur > 0 else hr
    return cv.resize(src, (hr.shape[1] // 2, hr.shape[0] // 2), interpolation=cv.INTER_AREA)


def sharpen_target(y, amount, sigma):
    if amount <= 0:
        return y
    return y + amount * (y - cv.GaussianBlur(y, (0, 0), sigma))


DIHEDRAL = [lambda a: a, lambda a: a[:, ::-1], lambda a: a[::-1], lambda a: a[::-1, ::-1],
            lambda a: a.transpose(1, 0, 2), lambda a: a.transpose(1, 0, 2)[:, ::-1],
            lambda a: a.transpose(1, 0, 2)[::-1], lambda a: a.transpose(1, 0, 2)[::-1, ::-1]]


# ----------------------------------------------------------------------------- shader model
class Model:
    """The arithmetic of aurea_enchance.comp, vectorised."""

    def __init__(self, angles=8, strength=(0.008, 0.035), coherence=(0.25, 0.5), halo=0.01, limit=0.12):
        self.angles = angles
        self.strength = tuple(strength)
        self.coherence = tuple(coherence)
        self.halo = halo
        self.limit = limit
        self.filters = None   # (classes, 24, 4)

    @property
    def classes(self):
        return self.angles * (len(self.strength) + 1) * (len(self.coherence) + 1)

    @staticmethod
    def windows(y):
        return np.lib.stride_tricks.sliding_window_view(np.pad(y, 2, mode='edge'), (5, 5))

    def classify(self, win):
        # Central differences at the inner 3x3, weighted [1 2 1] x [1 2 1] / 16.
        gx = (win[:, :, 1:4, 2:5] - win[:, :, 1:4, 0:3]) * 0.5
        gy = (win[:, :, 2:5, 1:4] - win[:, :, 0:3, 1:4]) * 0.5
        k = np.array([1, 2, 1], np.float32)
        wgt = (k[:, None] * k[None, :]) / 16.0
        ixx = np.einsum('hwij,ij->hw', gx * gx, wgt)
        iyy = np.einsum('hwij,ij->hw', gy * gy, wgt)
        ixy = np.einsum('hwij,ij->hw', gx * gy, wgt)
        half = 0.5 * (ixx + iyy)
        root = np.sqrt(np.maximum(0.25 * (ixx - iyy) ** 2 + ixy * ixy, 0.0))
        l1 = np.sqrt(np.maximum(half + root, 0.0))
        l2 = np.sqrt(np.maximum(half - root, 0.0))
        # -pi/2..pi/2, gradient direction; a flat window takes angle 0 (GLSL atan(0, 0) is undefined).
        theta = np.where(root > 1e-12, 0.5 * np.arctan2(2.0 * ixy, ixx - iyy), 0.0)
        a = np.floor((theta / np.pi + 0.5) * self.angles + 0.5).astype(np.int32) % self.angles
        s = np.digitize(l1, self.strength)
        c = np.digitize((l1 - l2) / (l1 + l2 + 1e-4), self.coherence)
        ns, nc = len(self.strength) + 1, len(self.coherence) + 1
        return (a * ns + s) * nc + c

    @staticmethod
    def features(win):
        flat = win.reshape(win.shape[0], win.shape[1], 25)
        return np.delete(flat, 12, axis=2) - flat[:, :, 12:13]

    @staticmethod
    def bicubic(img):
        """Bicubic 2x of an (h, w[, c]) image in the shader's phase order."""
        def axis(a, ax):
            pad = [(0, 0)] * a.ndim
            pad[ax] = (2, 2)
            p = np.pad(a, pad, mode='edge')
            n = a.shape[ax]
            take = lambda o: np.take(p, np.arange(o, o + n), axis=ax)
            lo = sum(K_LO[i] * take(i) for i in range(4))          # taps -2..+1
            hi = sum(K_HI[i] * take(i + 1) for i in range(4))      # taps -1..+2
            st = np.stack((lo, hi), axis=ax + 1)
            shape = list(a.shape)
            shape[ax] *= 2
            return st.reshape(shape)
        return axis(axis(img, 0), 1)

    @staticmethod
    def phases(img2x):
        h, w = img2x.shape[0] // 2, img2x.shape[1] // 2
        return img2x.reshape(h, 2, w, 2).transpose(0, 2, 1, 3).reshape(h, w, 4)

    @staticmethod
    def unphase(p):
        h, w = p.shape[:2]
        return p.reshape(h, w, 2, 2).transpose(0, 2, 1, 3).reshape(h * 2, w * 2)

    def correction(self, y):
        win = self.windows(y)
        cls = self.classify(win)
        feat = self.features(win)
        corr = np.einsum('hwk,hwkp->hwp', feat, self.filters[cls])
        return np.clip(corr, -self.limit, self.limit), win

    def apply(self, rgb8, amount=1.0):
        rgb = to_float(rgb8)
        y = luma(rgb)
        base_rgb = self.bicubic(rgb)
        corr, win = self.correction(y)
        base_y = luma(base_rgb)
        target = self.phases(base_y) + corr
        if self.halo is not None:
            # Keep each output phase inside its 3x3 input neighbourhood (+ a
            # small overshoot) so stronger detail does not ring.
            n = win[:, :, 1:4, 1:4].reshape(win.shape[0], win.shape[1], 9)
            target = np.clip(target, n.min(axis=2, keepdims=True) - self.halo, n.max(axis=2, keepdims=True) + self.halo)
        gain = np.clip(target, 0, 1) - self.phases(base_y)
        out = np.clip(base_rgb + self.unphase(gain)[..., None] * amount, 0, 1)
        return np.rint(out * 255).astype(np.uint8)

    def to_inl(self, path, same_size=None):
        """Rows 0..classes-1: the 2x filters (one vec4 = 4 phases per offset).
        Rows classes..2*classes-1: the 1x filters in .x (yzw = 0)."""
        f = self.filters.reshape(-1, 4)
        rows = [f]
        if same_size is not None:
            one = np.zeros((same_size.filters.shape[0] * 24, 4), np.float32)
            one[:, 0] = same_size.filters.reshape(-1)
            rows.append(one)
        lines = [f'// AureaEnchance v2: {self.classes} classes ({self.angles} angles x '
                 f'{len(self.strength) + 1} strengths x {len(self.coherence) + 1} coherences), 24 offsets.',
                 '// First block: 2x (4 output phases). Second block: 1x (.x). '
                 'Generated by tools/detail_reconstruction/enchance_train.py.']
        lit = lambda v: (t if any(ch in t for ch in '.en') else t + '.0') + 'f' if (t := f'{v:.9g}') else t
        lines += ['    {' + ', '.join(lit(float(v)) for v in row) + '},' for row in np.concatenate(rows)]
        Path(path).write_text('\n'.join(lines) + '\n', encoding='utf-8')


class SameSize(Model):
    """1x restoration: the same classes and window, one output per pixel."""

    def apply(self, rgb8, amount=1.0):
        rgb = to_float(rgb8)
        y = luma(rgb)
        corr, win = self.correction(y)
        target = y + corr[..., 0]
        if self.halo is not None:
            n = win[:, :, 1:4, 1:4].reshape(win.shape[0], win.shape[1], 9)
            target = np.clip(target, n.min(axis=2) - self.halo, n.max(axis=2) + self.halo)
        gain = np.clip(target, 0, 1) - y
        return np.rint(np.clip(rgb + gain[..., None] * amount, 0, 1) * 255).astype(np.uint8)


def srgb_to_linear(c):
    return np.where(c <= 0.04045, c / 12.92, ((c + 0.055) / 1.055) ** 2.4)


def linear_to_srgb(c):
    c = np.maximum(c, 0)
    return np.where(c <= 0.0031308, c * 12.92, 1.055 * c ** (1 / 2.4) - 0.055)


def smoothstep(a, b, x):
    t = np.clip((x - a) / (b - a), 0, 1)
    return t * t * (3 - 2 * t)


def aurea_detail_same_size(rgb8, strength=0.7):
    """adaptive_detail.frag, same-size branch (today's AureaEnchance fallback at 1x)."""
    lin = srgb_to_linear(to_float(rgb8))
    p = np.pad(lin, ((1, 1), (1, 1), (0, 0)), mode='edge')
    c, l, r, t, b = lin, p[1:-1, :-2], p[1:-1, 2:], p[:-2, 1:-1], p[2:, 1:-1]
    Y = lambda v: np.sqrt(np.maximum(v @ LUMA, 0))
    yl, yr, yt, yb_, yc = Y(l), Y(r), Y(t), Y(b), Y(c)
    lo = np.minimum.reduce([yc, yl, yr, yt, yb_])
    hi = np.maximum.reduce([yc, yl, yr, yt, yb_])
    span = hi - lo
    weight = smoothstep(0.009, 0.035, span) * (1 - smoothstep(0.22, 0.60, span))
    grad = np.hypot(yr - yl, yb_ - yt)
    align = np.clip(grad / np.maximum(np.abs(yl - yc) + np.abs(yr - yc) + np.abs(yt - yc) + np.abs(yb_ - yc), 1e-4), 0, 1)
    mean = 0.5 * (0.5 * (yl + yr) + 0.5 * (yt + yb_))
    gain = 1.15 * (0.45 + 0.55 * align)
    resid = np.clip((yc - mean) * gain * weight, -0.033, 0.033) * strength
    adj = np.clip(yc + resid, np.minimum(yc, lo), np.maximum(yc, hi))
    out = c * (1 + (adj * adj - yc * yc) / np.maximum(yc * yc, 0.012))[..., None]
    out = np.clip(out, np.minimum.reduce([c, l, r, t, b]), np.maximum.reduce([c, l, r, t, b]))
    return np.rint(np.clip(linear_to_srgb(out), 0, 1) * 255).astype(np.uint8)


# ----------------------------------------------------------------------------- training
class Fit:
    """Normal equations per class. The target is hr + s * (hr - blur(hr)), so the
    cross terms split into a plain part and a detail part: any sharpening `s`
    is solved at the end from one pass over the data."""

    def __init__(self, model):
        self.m = model
        self.np = 1 if isinstance(model, SameSize) else 4
        self.gram = np.zeros((model.classes, 24, 24))
        self.cross0 = np.zeros((model.classes, 24, self.np))
        self.crossd = np.zeros((model.classes, 24, self.np))
        self.count = np.zeros(model.classes, np.int64)

    def add(self, low8, hr_y, detail_y, sel=None):
        y = luma(to_float(low8))
        win = Model.windows(y)
        cls = self.m.classify(win).reshape(-1)
        x = Model.features(win).reshape(-1, 24).astype(np.float64)
        if self.np == 1:
            res = (hr_y - y).reshape(-1, 1).astype(np.float64)
            det = detail_y.reshape(-1, 1).astype(np.float64)
        else:
            base = Model.phases(luma(Model.bicubic(to_float(low8))))
            res = (Model.phases(hr_y) - base).reshape(-1, 4).astype(np.float64)
            det = Model.phases(detail_y).reshape(-1, 4).astype(np.float64)
        if sel is not None:
            cls, x, res, det = cls[sel], x[sel], res[sel], det[sel]
        order = np.argsort(cls, kind='stable')
        cls, x, res, det = cls[order], x[order], res[order], det[order]
        bounds = np.searchsorted(cls, np.arange(self.m.classes + 1))
        for k in range(self.m.classes):
            a, b = bounds[k], bounds[k + 1]
            if b > a:
                xs = x[a:b]
                self.gram[k] += xs.T @ xs
                self.cross0[k] += xs.T @ res[a:b]
                self.crossd[k] += xs.T @ det[a:b]
                self.count[k] += b - a

    def solve(self, ridge, sharp):
        eye = np.eye(24)
        out = np.zeros((self.m.classes, 24, self.np), np.float32)
        for k in range(self.m.classes):
            if self.count[k] < 200:
                continue
            reg = ridge * max(np.trace(self.gram[k]) / 24.0, 1e-9)
            out[k] = np.linalg.solve(self.gram[k] + reg * eye, self.cross0[k] + sharp * self.crossd[k])
        return out


def degradations(rng):
    """(blur, jpeg quality or None, h264 crf or None, noise sigma) choices."""
    return [(0.0, None, None, 0.0), (0.45, None, None, 0.0), (0.0, 80, None, 0.0), (0.3, 55, None, 0.0),
            (0.0, None, 24, 0.0), (0.35, None, 30, 0.0), (0.0, None, None, 2.0 / 255)]


def degrade(hrs, deg, rng, same_size=False):
    blur, q, crf, noise = deg
    if same_size:
        lows = [cv.GaussianBlur(hr, (0, 0), blur) if blur > 0 else hr.copy() for hr in hrs]
    else:
        lows = [downscale(hr, blur) for hr in hrs]
    if noise > 0:
        lows = [np.clip(l.astype(np.float32) + rng.normal(0, noise * 255, l.shape), 0, 255).astype(np.uint8) for l in lows]
    if q is not None:
        lows = [jpeg(l, q) for l in lows]
    if crf is not None:
        lows = h264(lows, crf)
    return lows


def degradations_same_size():
    return [(0.0, None, None, 0.0), (0.6, None, None, 0.0), (0.9, None, None, 0.0), (0.0, 75, None, 0.0),
            (0.5, 55, None, 0.0), (0.0, None, 26, 0.0), (0.5, None, 31, 0.0), (0.4, None, None, 2.0 / 255)]


def train(models, groups, sigma, keep, seed=7):
    """Accumulate every model (2x and 1x) in one pass. `groups` = lists of
    same-size HR frames (a photo is a group of one)."""
    rng = np.random.default_rng(seed)
    fits = [Fit(m) for m in models]
    for gi, hrs in enumerate(groups):
        transforms = DIHEDRAL if len(hrs) == 1 else [DIHEDRAL[i] for i in rng.choice(8, 2, replace=False)]
        for t in transforms:
            ths = [np.ascontiguousarray(even(t(hr))) for hr in hrs]
            hr_y = [luma(to_float(h)) for h in ths]
            det_y = [y - cv.GaussianBlur(y, (0, 0), sigma) for y in hr_y]
            for same in (False, True):
                group = [f for f in fits if isinstance(f.m, SameSize) == same]
                if not group:
                    continue
                for deg in (degradations_same_size() if same else degradations(rng)):
                    for low, hy, dy in zip(degrade(ths, deg, rng, same), hr_y, det_y):
                        n = low.shape[0] * low.shape[1]
                        sel = rng.random(n) < keep if (keep < 1.0 and len(hrs) > 1) else None
                        for f in group:
                            f.add(low, hy, dy, sel)
        print(f'  treino {gi + 1}/{len(groups)}', flush=True)
    return fits


# ----------------------------------------------------------------------------- metrics
def gmsd(ref_y, test_y):
    """Gradient magnitude similarity deviation (Xue et al. 2014), full resolution, 0..255 scale."""
    kx = np.array([[1, 0, -1]] * 3, np.float32) / 3.0
    def mag(y):
        y = y * 255.0
        return np.sqrt(cv.filter2D(y, -1, kx) ** 2 + cv.filter2D(y, -1, kx.T) ** 2)
    mr, md = mag(ref_y), mag(test_y)
    gms = (2 * mr * md + 170.0) / (mr * mr + md * md + 170.0)
    return float(gms.std())


def detail_ratio(ref_y, test_y):
    """Energy of the fine band (difference of Gaussians), output / reference. 1.0 = as crisp as the source."""
    band = lambda y: y - cv.GaussianBlur(y, (0, 0), 1.2)
    return float(np.mean(band(test_y) ** 2) / max(np.mean(band(ref_y) ** 2), 1e-12))


def score(ref8, out8, crop=8):
    r = luma(to_float(ref8))[crop:-crop, crop:-crop]
    t = luma(to_float(out8))[crop:-crop, crop:-crop]
    mse = float(np.mean((r - t) ** 2))
    return {'psnr': -10 * np.log10(max(mse, 1e-12)), 'ssim': float(structural_similarity(r, t, data_range=1.0)),
            'gmsd': gmsd(r, t), 'detalhe': detail_ratio(r, t)}


def bicubic_only(low8):
    return np.rint(np.clip(Model.bicubic(to_float(low8)), 0, 1) * 255).astype(np.uint8)


# ----------------------------------------------------------------------------- old v1 (12 classes) for comparison
class ModelV1(Model):
    def __init__(self, inl):
        super().__init__(halo=None, limit=0.08)
        vals = [float(v.strip().rstrip('f')) for line in Path(inl).read_text(encoding='utf-8').splitlines()
                if line.strip().startswith('{') for v in line.strip().strip('{},').split(',')]
        self.filters = np.array(vals, np.float32).reshape(12, 24, 4)

    @property
    def classes(self):
        return 12

    def classify(self, win):
        y = win.reshape(win.shape[0], win.shape[1], 25)
        gx = (y[..., 8] - y[..., 6] + y[..., 13] - y[..., 11] + y[..., 18] - y[..., 16]) / 3.0
        gy = (y[..., 16] - y[..., 6] + y[..., 17] - y[..., 7] + y[..., 18] - y[..., 8]) / 3.0
        ax, ay = np.abs(gx), np.abs(gy)
        d = np.select((ay < ax * 0.41421356, ax < ay * 0.41421356, gx * gy >= 0), (0, 1, 2), default=3)
        g = np.maximum(ax, ay)
        s = np.where(g < 6 / 255, 0, np.where(g < 27 / 255, 1, 2))
        return d * 3 + s


def test_sets(paths):
    sets = {}
    for spec in paths:
        name, path = spec.split('=', 1)
        sets[name] = video_frames(path, 3, 1920, consecutive=4)
    return sets


def evaluate(models, sets, rng):
    """models: {label: callable(low8) -> out8}. Returns {set: {condition: {label: metrics}}}."""
    report = {}
    conditions = {'Limpo': (0.0, None, None, 0.0), 'JPEG 60': (0.0, 60, None, 0.0),
                  'H.264 CRF 28': (0.25, None, 28, 0.0)}
    for name, frames in sets.items():
        report[name] = {}
        for cond, deg in conditions.items():
            lows = degrade(frames, deg, rng)
            acc = {}
            for label, fn in models.items():
                rows = [score(hr, fn(low)) for hr, low in zip(frames, lows)]
                acc[label] = {k: round(float(np.mean([r[k] for r in rows])), 4) for k in rows[0]}
            report[name][cond] = acc
    return report


def evaluate_same(models, sets, rng):
    """1x: the input is the frame itself, softened and/or compressed."""
    report = {}
    conditions = {'Suave': (0.8, None, None, 0.0), 'JPEG 60': (0.0, 60, None, 0.0),
                  'H.264 CRF 28 suave': (0.5, None, 28, 0.0)}
    for name, frames in sets.items():
        report[name] = {}
        for cond, deg in conditions.items():
            lows = degrade(frames, deg, rng, same_size=True)
            acc = {}
            for label, fn in models.items():
                rows = [score(hr, fn(low)) for hr, low in zip(frames, lows)]
                acc[label] = {k: round(float(np.mean([r[k] for r in rows])), 4) for k in rows[0]}
            report[name][cond] = acc
    return report


def print_report(report):
    for name, conds in report.items():
        for cond, rows in conds.items():
            print(f'\n== {name} / {cond}')
            for label, r in rows.items():
                print(f'  {label:30s} PSNR {r["psnr"]:.2f}  SSIM {r["ssim"]:.4f}  GMSD {r["gmsd"]:.4f}  detalhe {r["detalhe"]:.2f}')


CONFIGS = {
    'A': dict(angles=8, strength=(0.008, 0.035), coherence=(0.25, 0.5)),
    'B': dict(angles=8, strength=(0.0025, 0.012), coherence=(0.45, 0.7)),
    'C': dict(angles=12, strength=(0.0025, 0.012), coherence=(0.45, 0.7)),
}


def main():
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument('--train', action='append', default=[], metavar='VIDEO')
    ap.add_argument('--test', action='append', required=True, metavar='NAME=VIDEO')
    ap.add_argument('--v1', type=Path, required=True, help='current AureaEnchanceWeights.inl')
    ap.add_argument('--out', type=Path, required=True)
    ap.add_argument('--configs', default='ABC')
    ap.add_argument('--sharp', type=float, nargs='+', default=[0.0, 0.5, 1.0, 1.5])
    ap.add_argument('--sharp1', type=float, nargs='+', default=[0.5, 1.0, 1.5])
    ap.add_argument('--halo', type=float, nargs='+', default=[0.03])
    ap.add_argument('--sigma', type=float, default=1.0)
    ap.add_argument('--ridge', type=float, default=0.002)
    ap.add_argument('--keep', type=float, default=0.35, help='fraction of video pixels used per pass')
    ap.add_argument('--frames', type=int, default=4, help='video segments per training video')
    ap.add_argument('--export', metavar='CFG:SHARP2X:SHARP1X:HALO', help='write the .inl for this choice')
    args = ap.parse_args()
    cv.setNumThreads(6)
    args.out.mkdir(parents=True, exist_ok=True)

    groups = [[photo(n)] for n in SAMPLE_PHOTOS]
    for v in args.train:
        frames = video_frames(v, args.frames, 1920, consecutive=3)
        for i in range(0, len(frames), 3):
            groups.append(frames[i:i + 3])
    sets = {}
    for spec in args.test:
        name, path = spec.split('=', 1)
        sets[name] = video_frames(path, 2, 1920, consecutive=2)
    print(f'{len(groups)} grupos de treino; testes: {list(sets)}', flush=True)

    models = []
    for key in args.configs:
        models += [Model(**CONFIGS[key]), SameSize(**CONFIGS[key])]
    fits = train(models, groups, args.sigma, args.keep)
    store = {}
    for key, (f2, f1) in zip(args.configs, zip(fits[0::2], fits[1::2])):
        for sharp in args.sharp:
            store[(key, '2x', sharp)] = f2.solve(args.ridge, sharp)
        for sharp in args.sharp1:
            store[(key, '1x', sharp)] = f1.solve(args.ridge, sharp)
    np.savez(args.out / 'filtros.npz', **{f'{k}_{m}_{s:g}': v for (k, m, s), v in store.items()})

    if args.export:
        key, s2, s1, halo = args.export.split(':')
        m2 = Model(**CONFIGS[key], halo=float(halo))
        m2.filters = store[(key, '2x', float(s2))]
        m1 = SameSize(**CONFIGS[key], halo=float(halo))
        m1.filters = store[(key, '1x', float(s1))]
        m2.to_inl(args.out / 'AureaEnchanceWeights.inl', m1)
        print('exportado', args.export)

    v1 = ModelV1(args.v1)
    two = {'Bicúbica': bicubic_only, 'AureaEnchance v1': v1.apply}
    one = {'Original': lambda x: x, 'Aurea Detail (hoje)': aurea_detail_same_size}
    for (key, mode, sharp), filt in store.items():
        for halo in args.halo:
            m = (Model if mode == '2x' else SameSize)(**CONFIGS[key], halo=halo)
            m.filters = filt
            (two if mode == '2x' else one)[f'{key} n{sharp:g} h{halo:g}'] = m.apply
    rng = np.random.default_rng(3)
    report = {'2x': evaluate(two, sets, rng), '1x': evaluate_same(one, sets, rng)}
    (args.out / 'avaliacao.json').write_text(json.dumps(report, indent=1, ensure_ascii=False), encoding='utf-8')
    for mode in ('2x', '1x'):
        print('\n################', mode)
        print_report(report[mode])


if __name__ == '__main__':
    main()
