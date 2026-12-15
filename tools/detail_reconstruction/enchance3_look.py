"""The finish of aurea_enchance_out.comp in NumPy (for panels and videos):
detail gain is applied by the caller; this is the edit colour and the grain.

Edit colour = measured from the Paqueta quality edit (14/12/2026) against the
TikTok copy of the same scene: luma S curve, saturation x0.61, cool balance.
"""
import numpy as np

CURVE = np.array([0.0, 0.0375, 0.0814, 0.1335, 0.1966, 0.2753, 0.3672, 0.4617, 0.5506,
                  0.6310, 0.7002, 0.7575, 0.8060, 0.8486, 0.8847, 0.9106, 0.9261], np.float32)
LUMA = np.array([0.2126, 0.7152, 0.0722], np.float32)


def edit_look(rgb, k):
    """rgb float 0..1 (sRGB), k 0..1."""
    if k <= 0:
        return rgb
    l = rgb @ LUMA
    y = np.interp(np.clip(l, 0, 1), np.linspace(0, 1, 17), CURVE)
    r = np.where(l[..., None] > 1e-3, rgb * (y / np.maximum(l, 1e-3))[..., None], y[..., None])
    lr = r @ LUMA
    r = (lr[..., None] + 0.61 * (r - lr[..., None])) * np.array([0.9948, 0.9964, 1.0511], np.float32)
    return rgb + (r - rgb) * k


def grain(rgb, g, seed):
    if g <= 0:
        return rgb
    rng = np.random.default_rng(seed)
    n = rng.random(rgb.shape[:2], np.float32) + rng.random(rgb.shape[:2], np.float32) - 1
    l = np.clip(rgb, 0, 1) @ LUMA
    return rgb + (n * g * 0.045 * (0.35 + 2.6 * l * (1 - l)))[..., None]


def finish(rgb8, look=0.0, grain_amount=0.0, seed=0):
    x = rgb8.astype(np.float32) / 255
    x = np.clip(edit_look(np.clip(x, 0, 1), look), 0, 1)
    x = np.clip(grain(x, grain_amount, seed), 0, 1)
    return np.rint(x * 255).astype(np.uint8)
