#include "CleanStft.hpp"

#include <algorithm>
#include <cmath>

namespace aurea::audio::clean {
namespace { constexpr f64 kPi = 3.14159265358979323846; }

RealFft::RealFft(u32 n) : n_(n), half_(n / 2), order_(half_), splitRe_(half_ / 2 + 1), splitIm_(half_ / 2 + 1), re_(half_), im_(half_) {
    u32 bits = 0;
    while ((1u << bits) < half_) ++bits;
    for (u32 i = 0; i < half_; ++i) {
        u32 r = 0;
        for (u32 b = 0; b < bits; ++b) if (i & (1u << b)) r |= 1u << (bits - 1 - b);
        order_[i] = r;
    }
    for (u32 len = 2; len <= half_; len <<= 1)
        for (u32 k = 0; k < len / 2; ++k) {
            const f64 a = -2.0 * kPi * k / len;
            stageRe_.push_back(static_cast<f32>(std::cos(a)));
            stageIm_.push_back(static_cast<f32>(std::sin(a)));
        }
    for (u32 k = 0; k <= half_ / 2; ++k) {
        const f64 a = -2.0 * kPi * k / n_;
        splitRe_[k] = static_cast<f32>(std::cos(a));
        splitIm_[k] = static_cast<f32>(std::sin(a));
    }
}

void RealFft::transform(bool inverse) noexcept {
    f32* re = re_.data();
    f32* im = im_.data();
    const f32 sign = inverse ? -1.0f : 1.0f;
    usize table = 0;
    for (u32 len = 2; len <= half_; len <<= 1) {
        const u32 h = len / 2;
        const f32* wr = stageRe_.data() + table;
        const f32* wi = stageIm_.data() + table;
        for (u32 first = 0; first < half_; first += len) {
            f32* ar = re + first; f32* ai = im + first;
            f32* br = ar + h; f32* bi = ai + h;
            for (u32 k = 0; k < h; ++k) {
                const f32 c = wr[k], s = wi[k] * sign;
                const f32 xr = br[k] * c - bi[k] * s, xi = br[k] * s + bi[k] * c;
                br[k] = ar[k] - xr; bi[k] = ai[k] - xi;
                ar[k] += xr; ai[k] += xi;
            }
        }
        table += h;
    }
}

void RealFft::forward(const f32* in, cf* out) noexcept {
    for (u32 i = 0; i < half_; ++i) { re_[order_[i]] = in[2 * i]; im_[order_[i]] = in[2 * i + 1]; }
    transform(false);
    out[0] = cf(re_[0] + im_[0], 0.0f);
    out[half_] = cf(re_[0] - im_[0], 0.0f);
    for (u32 k = 1; k <= half_ / 2; ++k) {
        const u32 m = half_ - k;
        const f32 er = 0.5f * (re_[k] + re_[m]), ei = 0.5f * (im_[k] - im_[m]);
        const f32 hr = 0.5f * (im_[k] + im_[m]), hi = -0.5f * (re_[k] - re_[m]);
        const f32 tr = hr * splitRe_[k] - hi * splitIm_[k], ti = hr * splitIm_[k] + hi * splitRe_[k];
        out[k] = cf(er + tr, ei + ti);
        out[m] = cf(er - tr, -(ei - ti));
    }
}

void RealFft::inverse(const cf* in, f32* out) noexcept {
    const auto put = [&](u32 k, f32 r, f32 i) { re_[order_[k]] = r; im_[order_[k]] = i; };
    put(0, 0.5f * (in[0].real() + in[half_].real()), 0.5f * (in[0].real() - in[half_].real()));
    for (u32 k = 1; k <= half_ / 2; ++k) {
        const u32 m = half_ - k;
        const f32 er = 0.5f * (in[k].real() + in[m].real()), ei = 0.5f * (in[k].imag() - in[m].imag());
        const f32 tr = 0.5f * (in[k].real() - in[m].real()), ti = 0.5f * (in[k].imag() + in[m].imag());
        const f32 hr = tr * splitRe_[k] + ti * splitIm_[k], hi = ti * splitRe_[k] - tr * splitIm_[k];
        put(k, er - hi, ei + hr);
        if (m != k) put(m, er + hi, -ei + hr);
    }
    transform(true);
    const f32 scale = 1.0f / static_cast<f32>(half_);
    for (u32 i = 0; i < half_; ++i) { out[2 * i] = re_[i] * scale; out[2 * i + 1] = im_[i] * scale; }
}

Stft::Stft() : fft_(kFft), window_(kFft), frame_(kFft) {
    for (u32 i = 0; i < kFft; ++i) window_[i] = static_cast<f32>(std::sin(kPi * (i + 0.5) / kFft));
}

void Stft::analyze(const f32* x, usize n, Grid<cf>& out) {
    out.reset(frames_for(n), kBins);
    for (u32 t = 0; t < out.frames; ++t) {
        const i64 at = static_cast<i64>(t) * kHop - static_cast<i64>(kFft / 2);
        for (u32 i = 0; i < kFft; ++i) {
            const i64 s = at + i;
            frame_[i] = s >= 0 && s < static_cast<i64>(n) ? x[s] * window_[i] : 0.0f;
        }
        fft_.forward(frame_.data(), out.row(t));
    }
}

void Stft::synthesize(const Grid<cf>& in, f32* x, usize n) {
    sum_.assign(n + kFft * 2, 0.0f);
    for (u32 t = 0; t < in.frames; ++t) {
        fft_.inverse(in.row(t), frame_.data());
        f32* to = sum_.data() + static_cast<usize>(t) * kHop + kFft / 2;
        if (static_cast<usize>(t) * kHop + kFft / 2 + kFft > sum_.size()) break;
        for (u32 i = 0; i < kFft; ++i) to[i] += frame_[i] * window_[i];
    }
    // 4 janelas sobrepostas: soma de sen² = 2.
    for (usize i = 0; i < n; ++i) x[i] = 0.5f * sum_[i + kFft];
}

} // namespace aurea::audio::clean
