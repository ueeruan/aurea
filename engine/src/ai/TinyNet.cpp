// Aurea / ai / TinyNet.cpp — ver o cabeçalho.
#include "aurea/ai/TinyNet.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <thread>

#if defined(__ARM_NEON) || defined(__aarch64__)
#include <arm_neon.h>
#elif defined(_M_X64) || defined(__SSE2__)
#include <emmintrin.h>
#endif

#if defined(_MSC_VER)
#define AUREA_RESTRICT __restrict
#else
#define AUREA_RESTRICT __restrict__
#endif

namespace aurea::ai {
namespace {

enum Code : i32 {
    Conv = 1, DwConv, TConv, Add, Sub, Mul, Div, SqDiff, PRelu, Relu, Logistic, Softmax, Sqrt, RSqrt, Neg,
    Reshape, Transpose, Mean, Sum, Concat, Pad, MaxPool, Bilinear, Nearest, Slice, CodeEnd,
};
constexpr i32 kMaxSide = 4096, kMaxTensors = 4096, kMaxOps = 4096;

f32 half_to_float(u16 h) noexcept {
    const u32 sign = static_cast<u32>(h & 0x8000u) << 16;
    u32 exponent = (h >> 10) & 31u, mantissa = h & 1023u, bits;
    if (exponent == 0) {
        if (!mantissa) bits = sign;
        else {
            exponent = 113;
            while (!(mantissa & 1024u)) { mantissa <<= 1; --exponent; }
            bits = sign | (exponent << 23) | ((mantissa & 1023u) << 13);
        }
    } else if (exponent == 31) bits = sign | 0x7f800000u | (mantissa << 13);
    else bits = sign | ((exponent + 112u) << 23) | (mantissa << 13);
    f32 out;
    std::memcpy(&out, &bits, 4);
    return out;
}

/// Fatia `rows` linhas entre as threads. `fn(primeira, fim)`.
template <class Fn>
void rows(i32 count, u32 threads, usize work, const Fn& fn) {
    // Abaixo disto criar a thread custa mais que a conta.
    const u32 useful = static_cast<u32>(std::min<usize>(work / 4000000u + 1u, threads));
    const i32 n = std::min<i32>(static_cast<i32>(std::max(useful, 1u)), count);
    if (n <= 1) { fn(0, count); return; }
    std::vector<std::thread> pool;
    // 18/12/2026 (vitals da 1.2.2): sem thread livre ("pthread_create failed: Try
    // again") o std::thread lançava e o app fechava. A faixa que não ganhou thread
    // roda aqui mesmo: mais lento, mas a conta sai igual.
    i32 started = 1;
    try {
        pool.reserve(static_cast<usize>(n - 1));
        for (; started < n; ++started) {
            const i32 t = started;
            pool.emplace_back([&fn, t, n, count] { fn(count * t / n, count * (t + 1) / n); });
        }
    } catch (...) {
    }
    fn(0, count / n);
    for (i32 t = started; t < n; ++t) fn(count * t / n, count * (t + 1) / n);
    for (std::thread& t : pool) t.join();
}

// Quatro floats por vez: NEON no celular, SSE no PC.
#if defined(__ARM_NEON) || defined(__aarch64__)
using V4 = float32x4_t;
inline V4 v_load(const f32* p) noexcept { return vld1q_f32(p); }
inline void v_store(f32* p, V4 a) noexcept { vst1q_f32(p, a); }
inline V4 v_set(f32 x) noexcept { return vdupq_n_f32(x); }
inline V4 v_mul(V4 a, V4 b) noexcept { return vmulq_f32(a, b); }
inline V4 v_add(V4 a, V4 b) noexcept { return vaddq_f32(a, b); }
#if defined(__aarch64__)
inline V4 v_mad(V4 a, V4 b, V4 c) noexcept { return vfmaq_f32(a, b, c); }
#else
inline V4 v_mad(V4 a, V4 b, V4 c) noexcept { return vmlaq_f32(a, b, c); }
#endif
inline V4 v_max(V4 a, V4 b) noexcept { return vmaxq_f32(a, b); }
inline V4 v_min(V4 a, V4 b) noexcept { return vminq_f32(a, b); }
#elif defined(_M_X64) || defined(__SSE2__)
using V4 = __m128;
inline V4 v_load(const f32* p) noexcept { return _mm_loadu_ps(p); }
inline void v_store(f32* p, V4 a) noexcept { _mm_storeu_ps(p, a); }
inline V4 v_set(f32 x) noexcept { return _mm_set1_ps(x); }
inline V4 v_mul(V4 a, V4 b) noexcept { return _mm_mul_ps(a, b); }
inline V4 v_add(V4 a, V4 b) noexcept { return _mm_add_ps(a, b); }
inline V4 v_mad(V4 a, V4 b, V4 c) noexcept { return _mm_add_ps(a, _mm_mul_ps(b, c)); }
inline V4 v_max(V4 a, V4 b) noexcept { return _mm_max_ps(a, b); }
inline V4 v_min(V4 a, V4 b) noexcept { return _mm_min_ps(a, b); }
#else
struct V4 { f32 v[4]; };
template <class F> inline V4 v_each(F f) noexcept { return V4{{f(0), f(1), f(2), f(3)}}; }
inline V4 v_load(const f32* p) noexcept { return V4{{p[0], p[1], p[2], p[3]}}; }
inline void v_store(f32* p, V4 a) noexcept { std::memcpy(p, a.v, 16); }
inline V4 v_set(f32 x) noexcept { return V4{{x, x, x, x}}; }
inline V4 v_mul(V4 a, V4 b) noexcept { return v_each([&](i32 i) { return a.v[i] * b.v[i]; }); }
inline V4 v_add(V4 a, V4 b) noexcept { return v_each([&](i32 i) { return a.v[i] + b.v[i]; }); }
inline V4 v_mad(V4 a, V4 b, V4 c) noexcept { return v_each([&](i32 i) { return a.v[i] + b.v[i] * c.v[i]; }); }
inline V4 v_max(V4 a, V4 b) noexcept { return v_each([&](i32 i) { return std::max(a.v[i], b.v[i]); }); }
inline V4 v_min(V4 a, V4 b) noexcept { return v_each([&](i32 i) { return std::min(a.v[i], b.v[i]); }); }
#endif
inline V4 v_act(V4 a, i32 act) noexcept {
    if (act == 1) return v_max(a, v_set(0.0f));
    if (act == 3) return v_min(v_max(a, v_set(0.0f)), v_set(6.0f));
    return a;
}
constexpr i32 kBlock = 8;   ///< saídas por bloco dos pesos empacotados

/// Convolução de `P` pixels vizinhos. `w` = [bloco de 8 saídas][toque][entrada][8].
template <i32 P>
void conv_pixels(f32* out, i32 oc, const f32* in, i32 step, const i32* taps, i32 count, i32 ic, const f32* w, const f32* bias, i32 act) noexcept {
    for (i32 b = 0; b < oc; b += kBlock) {
        const i32 n = std::min(oc - b, kBlock);
        f32 first[kBlock] = {};
        if (bias) std::memcpy(first, bias + b, static_cast<usize>(n) * 4);
        V4 lo[P], hi[P];
        for (i32 j = 0; j < P; ++j) { lo[j] = v_load(first); hi[j] = v_load(first + 4); }
        for (i32 t = 0; t < count; ++t) {
            const f32* s = in + taps[t];
            for (i32 i = 0; i < ic; ++i, w += kBlock) {
                const V4 k0 = v_load(w), k1 = v_load(w + 4);
                for (i32 j = 0; j < P; ++j) {
                    const V4 x = v_set(s[j * step + i]);
                    lo[j] = v_mad(lo[j], k0, x);
                    hi[j] = v_mad(hi[j], k1, x);
                }
            }
        }
        for (i32 j = 0; j < P; ++j) {
            f32* o = out + j * oc + b;
            if (n == kBlock) { v_store(o, v_act(lo[j], act)); v_store(o + 4, v_act(hi[j], act)); continue; }
            f32 last[kBlock];
            v_store(last, v_act(lo[j], act));
            v_store(last + 4, v_act(hi[j], act));
            std::memcpy(o, last, static_cast<usize>(n) * 4);
        }
    }
}

void depthwise_pixel(f32* out, i32 oc, const f32* in, const i32* taps, i32 count, const f32* w, const f32* bias, i32 act) noexcept {
    i32 c = 0;
    const V4 zero = v_set(0.0f);
    for (; c + 16 <= oc; c += 16) {
        V4 a0 = bias ? v_load(bias + c) : zero, a1 = bias ? v_load(bias + c + 4) : zero, a2 = bias ? v_load(bias + c + 8) : zero, a3 = bias ? v_load(bias + c + 12) : zero;
        const f32* k = w + c;
        for (i32 t = 0; t < count; ++t, k += oc) {
            const f32* s = in + taps[t] + c;
            a0 = v_mad(a0, v_load(s), v_load(k));
            a1 = v_mad(a1, v_load(s + 4), v_load(k + 4));
            a2 = v_mad(a2, v_load(s + 8), v_load(k + 8));
            a3 = v_mad(a3, v_load(s + 12), v_load(k + 12));
        }
        v_store(out + c, v_act(a0, act)); v_store(out + c + 4, v_act(a1, act)); v_store(out + c + 8, v_act(a2, act)); v_store(out + c + 12, v_act(a3, act));
    }
    for (; c + 4 <= oc; c += 4) {
        V4 a = bias ? v_load(bias + c) : zero;
        for (i32 t = 0; t < count; ++t) a = v_mad(a, v_load(in + taps[t] + c), v_load(w + static_cast<usize>(t) * oc + c));
        v_store(out + c, v_act(a, act));
    }
    for (; c < oc; ++c) {
        f32 a = bias ? bias[c] : 0.0f;
        for (i32 t = 0; t < count; ++t) a += in[taps[t] + c] * w[static_cast<usize>(t) * oc + c];
        out[c] = act == 1 ? std::max(a, 0.0f) : act == 3 ? std::min(std::max(a, 0.0f), 6.0f) : a;
    }
}

void axpy(f32* AUREA_RESTRICT out, const f32* AUREA_RESTRICT w, i32 n, f32 a) noexcept {
    for (i32 i = 0; i < n; ++i) out[i] += a * w[i];
}

/// o[i] = f(p[i], q[i]), com q (ou p) repetido quando o passo é 0.
template <class F, class G>
void each(f32* o, const f32* p, usize da, const f32* q, usize db, usize n, const F& f, const G& g) noexcept {
    usize i = 0;
    if (da && db) for (; i + 4 <= n; i += 4) v_store(o + i, f(v_load(p + i), v_load(q + i)));
    else if (da) { const V4 r = v_set(q[0]); for (; i + 4 <= n; i += 4) v_store(o + i, f(v_load(p + i), r)); }
    else if (db) { const V4 r = v_set(p[0]); for (; i + 4 <= n; i += 4) v_store(o + i, f(r, v_load(q + i))); }
    for (; i < n; ++i) o[i] = g(p[i * da], q[i * db]);
}

void activate(i32 act, f32* v, usize n) noexcept {
    if (act == 1) for (usize i = 0; i < n; ++i) v[i] = v[i] > 0.0f ? v[i] : 0.0f;
    else if (act == 3) for (usize i = 0; i < n; ++i) v[i] = std::min(std::max(v[i], 0.0f), 6.0f);
}

i32 pad_before(i32 pad, i32 in, i32 out, i32 stride, i32 kernel) noexcept {
    if (pad == 2) return kernel / 2;   // simétrica (redes do PyTorch)
    return pad == 0 ? std::max((out - 1) * stride + kernel - in, 0) / 2 : 0;
}

} // namespace

void TinyNet::clear() noexcept {
    tensors_.clear();
    ops_.clear();
    inputs_.clear();
    outputs_.clear();
    pool_.clear();
    pad_.clear();
}

bool TinyNet::load(const u8* data, usize size) {
    clear();
    i32 head[5];
    if (!data || size < sizeof head) return false;
    std::memcpy(head, data, sizeof head);
    if (std::memcmp(data, "ATN1", 4) != 0) return false;
    const i32 nt = head[1], no = head[2], ni = head[3], nu = head[4];
    if (nt <= 0 || nt > kMaxTensors || no <= 0 || no > kMaxOps || ni <= 0 || ni > 8 || nu <= 0 || nu > 8) return false;
    const usize opsAt = sizeof head + static_cast<usize>(nt) * 28, ioAt = opsAt + static_cast<usize>(no) * sizeof(Op);
    const usize tail = ioAt + static_cast<usize>(ni + nu) * 4;
    if (size < tail) return false;
    // O bloco de pesos começa no próximo múltiplo de 16 depois do contador final.
    const usize weightsAt = (tail + 4 + 15) / 16 * 16;
    if (size < weightsAt) return false;
    tensors_.resize(static_cast<usize>(nt));
    for (i32 i = 0; i < nt; ++i) {
        i32 raw[7];
        std::memcpy(raw, data + sizeof head + static_cast<usize>(i) * 28, 28);
        Tensor& t = tensors_[static_cast<usize>(i)];
        t.constant = raw[0] != 0;
        for (i32 k = 0; k < 4; ++k) {
            if (raw[1 + k] <= 0 || raw[1 + k] > kMaxSide) { clear(); return false; }
            t.dim[k] = raw[1 + k];
        }
        if (!t.constant) continue;
        const usize n = t.count(), at = weightsAt + static_cast<usize>(raw[5]);
        if (raw[5] < 0 || static_cast<usize>(raw[6]) != n || at + n * 2 > size) { clear(); return false; }
        t.value.resize(n);
        for (usize k = 0; k < n; ++k) {
            u16 h;
            std::memcpy(&h, data + at + k * 2, 2);
            t.value[k] = half_to_float(h);
        }
    }
    ops_.resize(static_cast<usize>(no));
    std::memcpy(ops_.data(), data + opsAt, static_cast<usize>(no) * sizeof(Op));
    inputs_.resize(static_cast<usize>(ni));
    outputs_.resize(static_cast<usize>(nu));
    std::memcpy(inputs_.data(), data + ioAt, inputs_.size() * 4);
    std::memcpy(outputs_.data(), data + ioAt + inputs_.size() * 4, outputs_.size() * 4);
    const auto valid = [&](i32 t) { return t >= 0 && t < nt; };
    for (i32 i = 0; i < no; ++i) {
        const Op& op = ops_[static_cast<usize>(i)];
        bool ok = op.code > 0 && op.code < CodeEnd && op.n >= 1 && op.n <= 3 && valid(op.out) && op.sx >= 1 && op.sy >= 1;
        for (i32 k = 0; ok && k < op.n; ++k) {
            ok = valid(op.in[k]);
            if (ok) tensors_[static_cast<usize>(op.in[k])].lastUse = i;
        }
        if (!ok) { clear(); return false; }
    }
    for (i32 t : inputs_) if (!valid(t)) { clear(); return false; }
    for (i32 t : outputs_) {
        if (!valid(t)) { clear(); return false; }
        tensors_[static_cast<usize>(t)].lastUse = no;
    }
    // Pesos de convolução: de [saída][ky][kx][entrada] para [ky][kx][entrada][saída]
    // (cada entrada soma uma coluna inteira da saída).
    std::vector<u8> done(static_cast<usize>(nt), 0);
    for (const Op& op : ops_) {
        if (op.code != Conv && op.code != TConv) continue;
        Tensor& w = tensors_[static_cast<usize>(op.in[1])];
        if (!w.constant || done[static_cast<usize>(op.in[1])]) continue;
        done[static_cast<usize>(op.in[1])] = 1;
        const usize O = static_cast<usize>(w.dim[0]), I = w.value.size() / O;
        std::vector<f32> flipped(w.value.size());
        for (usize o = 0; o < O; ++o)
            for (usize i = 0; i < I; ++i) flipped[i * O + o] = w.value[o * I + i];
        w.value = std::move(flipped);
        if (op.code != Conv) continue;
        // Conv: blocos de 8 saídas, na ordem em que conv_pixels lê.
        std::vector<f32> packed((O + kBlock - 1) / kBlock * kBlock * I, 0.0f);
        for (usize o = 0; o < O; ++o)
            for (usize i = 0; i < I; ++i) packed[(o / kBlock * I + i) * kBlock + o % kBlock] = w.value[i * O + o];
        w.value = std::move(packed);
    }
    return true;
}

bool TinyNet::run(const f32* input, u32 threads, const std::atomic<bool>* cancel) {
    if (ops_.empty() || !input) return false;
    Tensor& in = tensors_[static_cast<usize>(inputs_[0])];
    in.value.assign(input, input + in.count());
    for (usize i = 0; i < ops_.size(); ++i) {
        if (cancel && cancel->load(std::memory_order_relaxed)) return false;
        const Op& op = ops_[i];
        step(op, std::max(threads, 1u));
        for (i32 k = 0; k < op.n; ++k) {
            Tensor& t = tensors_[static_cast<usize>(op.in[k])];
            if (!t.constant && t.lastUse == static_cast<i32>(i)) recycle(t.value);
        }
    }
    return true;
}

void TinyNet::obtain(std::vector<f32>& v, usize n) {
    if (v.capacity() < n) {
        usize best = pool_.size();
        for (usize i = 0; i < pool_.size(); ++i)
            if (pool_[i].capacity() >= n && (best == pool_.size() || pool_[i].capacity() < pool_[best].capacity())) best = i;
        if (best < pool_.size()) { v.swap(pool_[best]); pool_.erase(pool_.begin() + static_cast<std::ptrdiff_t>(best)); }
    }
    v.resize(n);
}

void TinyNet::recycle(std::vector<f32>& v) {
    if (v.capacity()) pool_.push_back(std::move(v));
    v = {};
}

const f32* TinyNet::padded(const Op& op, const Tensor& a, const Tensor& w, const Tensor& out, i32& stride) {
    const i32 ih = a.dim[1], iw = a.dim[2], ic = a.dim[3], kh = w.dim[1], kw = w.dim[2];
    const i32 py = pad_before(op.pad, ih, out.dim[1], op.sy, kh), px = pad_before(op.pad, iw, out.dim[2], op.sx, kw);
    const i32 needH = (out.dim[1] - 1) * op.sy + kh, needW = (out.dim[2] - 1) * op.sx + kw;
    stride = iw * ic;
    pad_.clear();
    if (!py && !px && needH <= ih && needW <= iw) return a.value.data();
    const i32 H = std::max(needH, ih + py), W = std::max(needW, iw + px);
    stride = W * ic;
    pad_.assign(static_cast<usize>(a.dim[0]) * H * stride, 0.0f);
    for (i32 n = 0; n < a.dim[0]; ++n)
        for (i32 y = 0; y < ih; ++y)
            std::memcpy(&pad_[(static_cast<usize>(n) * H + y + py) * stride + static_cast<usize>(px) * ic],
                        a.value.data() + (static_cast<usize>(n) * ih + y) * iw * ic, static_cast<usize>(iw) * ic * 4);
    return pad_.data();
}

void TinyNet::step(const Op& op, u32 threads) {
    Tensor& out = tensors_[static_cast<usize>(op.out)];
    Tensor& a = tensors_[static_cast<usize>(op.in[0])];
    const Tensor* b = op.n > 1 ? &tensors_[static_cast<usize>(op.in[1])] : nullptr;
    const Tensor* c = op.n > 2 ? &tensors_[static_cast<usize>(op.in[2])] : nullptr;
    const usize total = out.count();
    if (op.code == Reshape) {
        if (!a.constant && a.lastUse >= 0 && &a != &out && op.in[0] != inputs_[0] && &ops_[static_cast<usize>(a.lastUse)] == &op) out.value = std::move(a.value);
        else { obtain(out.value, a.value.size()); std::copy(a.value.begin(), a.value.end(), out.value.begin()); }
        return;
    }
    obtain(out.value, total);
    // Estas escrevem todos os valores; as outras somam ou deixam zeros.
    const bool writesAll = op.code == Conv || op.code == DwConv || (op.code >= Add && op.code <= Neg && op.code != TConv);
    if (!writesAll) std::fill(out.value.begin(), out.value.end(), 0.0f);
    const i32 ih = a.dim[1], iw = a.dim[2], ic = a.dim[3], oh = out.dim[1], ow = out.dim[2], oc = out.dim[3];
    f32* const dst = out.value.data();
    const f32* const src = a.value.data();
    switch (op.code) {
        case Conv: {
            const i32 kh = b->dim[1], kw = b->dim[2];
            i32 stride = 0;
            const f32* const base = padded(op, a, *b, out, stride);
            std::vector<i32> taps(static_cast<usize>(kh) * kw);
            for (i32 ky = 0; ky < kh; ++ky)
                for (i32 kx = 0; kx < kw; ++kx) taps[static_cast<usize>(ky) * kw + kx] = ky * stride + kx * ic;
            const usize plane = a.dim[0] > 1 ? pad_.size() ? pad_.size() / static_cast<usize>(a.dim[0]) : static_cast<usize>(ih) * iw * ic : 0;
            const f32* const w = b->value.data();
            const f32* const bias = c ? c->value.data() : nullptr;
            rows(oh * a.dim[0], threads, total * static_cast<usize>(kh) * kw * ic, [&](i32 y0, i32 y1) {
                for (i32 yy = y0; yy < y1; ++yy) {
                    const f32* s = base + static_cast<usize>(yy / oh) * plane + static_cast<usize>(yy % oh) * op.sy * stride;
                    f32* o = dst + static_cast<usize>(yy) * ow * oc;
                    const i32 step = op.sx * ic;
                    i32 x = 0;
                    for (; x + 4 <= ow; x += 4, s += 4 * static_cast<usize>(step), o += 4 * static_cast<usize>(oc))
                        conv_pixels<4>(o, oc, s, step, taps.data(), static_cast<i32>(taps.size()), ic, w, bias, op.act);
                    for (; x < ow; ++x, s += step, o += oc)
                        conv_pixels<1>(o, oc, s, step, taps.data(), static_cast<i32>(taps.size()), ic, w, bias, op.act);
                }
            });
            return;
        }
        case DwConv: {
            const i32 kh = b->dim[1], kw = b->dim[2];
            i32 stride = 0;
            const f32* const base = padded(op, a, *b, out, stride);
            std::vector<i32> taps(static_cast<usize>(kh) * kw);
            for (i32 ky = 0; ky < kh; ++ky)
                for (i32 kx = 0; kx < kw; ++kx) taps[static_cast<usize>(ky) * kw + kx] = ky * stride + kx * ic;
            const f32* const w = b->value.data();
            const f32* const bias = c ? c->value.data() : nullptr;
            rows(oh, threads, total * static_cast<usize>(kh) * kw, [&](i32 y0, i32 y1) {
                for (i32 y = y0; y < y1; ++y) {
                    const f32* s = base + static_cast<usize>(y) * op.sy * stride;
                    f32* o = dst + static_cast<usize>(y) * ow * oc;
                    for (i32 x = 0; x < ow; ++x, s += op.sx * ic, o += oc)
                        depthwise_pixel(o, oc, s, taps.data(), static_cast<i32>(taps.size()), w, bias, op.act);
                }
            });
            return;
        }
        case TConv: {
            const i32 kh = b->dim[1], kw = b->dim[2];
            // Transposta da conv "same": o corte é o da conv direta (saída → entrada).
            const i32 py = pad_before(op.pad, oh, ih, op.sy, kh), px = pad_before(op.pad, ow, iw, op.sx, kw);
            for (i32 y = 0; y < ih; ++y)
                for (i32 x = 0; x < iw; ++x) {
                    const f32* s = src + (static_cast<usize>(y) * iw + x) * ic;
                    for (i32 ky = 0; ky < kh; ++ky)
                        for (i32 kx = 0; kx < kw; ++kx) {
                            const i32 ty = y * op.sy + ky - py, tx = x * op.sx + kx - px;
                            if (ty < 0 || ty >= oh || tx < 0 || tx >= ow) continue;
                            f32* o = dst + (static_cast<usize>(ty) * ow + tx) * oc;
                            const f32* k = b->value.data() + (static_cast<usize>(ky) * kw + kx) * ic * oc;
                            for (i32 i = 0; i < ic; ++i) axpy(o, k + static_cast<usize>(i) * oc, oc, s[i]);
                        }
                }
            if (c) for (usize i = 0; i < total; ++i) dst[i] += c->value[i % static_cast<usize>(oc)];
            activate(op.act, dst, total);
            return;
        }
        case Add: case Sub: case Mul: case Div: case SqDiff: case PRelu: {
            // Formas iguais ou eixos de tamanho 1 repetidos (broadcast).
            usize sa[4], sb[4], ca = 1, cb = 1;
            for (i32 k = 3; k >= 0; --k) {
                sa[k] = a.dim[k] == 1 ? 0 : ca;
                sb[k] = b->dim[k] == 1 ? 0 : cb;
                ca *= static_cast<usize>(a.dim[k]);
                cb *= static_cast<usize>(b->dim[k]);
            }
            const f32* const other = b->value.data();
            usize at = 0;
            for (i32 n = 0; n < out.dim[0]; ++n)
                for (i32 y = 0; y < oh; ++y)
                    for (i32 x = 0; x < ow; ++x) {
                        const f32* AUREA_RESTRICT p = src + static_cast<usize>(n) * sa[0] + static_cast<usize>(y) * sa[1] + static_cast<usize>(x) * sa[2];
                        const f32* AUREA_RESTRICT q = other + static_cast<usize>(n) * sb[0] + static_cast<usize>(y) * sb[1] + static_cast<usize>(x) * sb[2];
                        f32* AUREA_RESTRICT o = dst + at;
                        const usize da = sa[3], db = sb[3];
                        const usize n4 = static_cast<usize>(oc);
                        switch (op.code) {
                            case Add: each(o, p, da, q, db, n4, [](V4 u, V4 v) { return v_add(u, v); }, [](f32 u, f32 v) { return u + v; }); break;
                            case Mul: each(o, p, da, q, db, n4, [](V4 u, V4 v) { return v_mul(u, v); }, [](f32 u, f32 v) { return u * v; }); break;
                            case PRelu:
                                each(o, p, da, q, db, n4, [](V4 u, V4 v) { const V4 z = v_set(0.0f); return v_mad(v_max(u, z), v_min(u, z), v); },
                                     [](f32 u, f32 v) { return u >= 0.0f ? u : u * v; });
                                break;
                            case Sub: for (usize i = 0; i < n4; ++i) o[i] = p[i * da] - q[i * db]; break;
                            case Div: for (usize i = 0; i < n4; ++i) o[i] = p[i * da] / q[i * db]; break;
                            default: for (usize i = 0; i < n4; ++i) { const f32 d = p[i * da] - q[i * db]; o[i] = d * d; } break;
                        }
                        at += static_cast<usize>(oc);
                    }
            activate(op.act, dst, total);
            return;
        }
        case Relu: for (usize i = 0; i < total; ++i) dst[i] = std::max(src[i], 0.0f); return;
        case Logistic: for (usize i = 0; i < total; ++i) dst[i] = 1.0f / (1.0f + std::exp(-src[i])); return;
        case Sqrt: for (usize i = 0; i < total; ++i) dst[i] = std::sqrt(std::max(src[i], 0.0f)); return;
        case RSqrt: for (usize i = 0; i < total; ++i) dst[i] = 1.0f / std::sqrt(std::max(src[i], 1e-12f)); return;
        case Neg: for (usize i = 0; i < total; ++i) dst[i] = -src[i]; return;
        case Softmax: {
            const usize n = static_cast<usize>(oc);
            for (usize at = 0; at + n <= total; at += n) {
                f32 top = src[at], sum = 0.0f;
                for (usize i = 1; i < n; ++i) top = std::max(top, src[at + i]);
                for (usize i = 0; i < n; ++i) sum += dst[at + i] = std::exp(src[at + i] - top);
                for (usize i = 0; i < n; ++i) dst[at + i] /= sum;
            }
            return;
        }
        case Transpose: {
            usize stride[4], s = 1;
            for (i32 k = 3; k >= 0; --k) { stride[k] = s; s *= static_cast<usize>(a.dim[k]); }
            const usize t0 = stride[op.p[0] & 3], t1 = stride[op.p[1] & 3], t2 = stride[op.p[2] & 3], t3 = stride[op.p[3] & 3];
            usize at = 0;
            for (i32 n = 0; n < out.dim[0]; ++n)
                for (i32 y = 0; y < oh; ++y)
                    for (i32 x = 0; x < ow; ++x) {
                        const f32* q = src + static_cast<usize>(n) * t0 + static_cast<usize>(y) * t1 + static_cast<usize>(x) * t2;
                        for (i32 i = 0; i < oc; ++i) dst[at++] = q[static_cast<usize>(i) * t3];
                    }
            return;
        }
        case Mean: case Sum: {
            const i32 axis = op.p[0] & 3;
            usize inner = 1, outer = 1;
            for (i32 k = axis + 1; k < 4; ++k) inner *= static_cast<usize>(a.dim[k]);
            for (i32 k = 0; k < axis; ++k) outer *= static_cast<usize>(a.dim[k]);
            const usize n = static_cast<usize>(a.dim[axis]);
            for (usize o = 0; o < outer; ++o)
                for (usize k = 0; k < n; ++k)
                    for (usize i = 0; i < inner; ++i) dst[o * inner + i] += src[(o * n + k) * inner + i];
            if (op.code == Mean) for (usize i = 0; i < total; ++i) dst[i] /= static_cast<f32>(n);
            return;
        }
        case Concat: {
            const i32 axis = op.p[0] & 3;
            usize ia = 1, ib = 1, outer = 1;
            for (i32 k = axis; k < 4; ++k) { ia *= static_cast<usize>(a.dim[k]); ib *= static_cast<usize>(b->dim[k]); }
            for (i32 k = 0; k < axis; ++k) outer *= static_cast<usize>(a.dim[k]);
            for (usize o = 0; o < outer; ++o) {
                std::memcpy(dst + o * (ia + ib), src + o * ia, ia * 4);
                std::memcpy(dst + o * (ia + ib) + ia, b->value.data() + o * ib, ib * 4);
            }
            return;
        }
        case Pad: {
            const i32 top = op.p[1] & 0xffff, left = op.p[2] & 0xffff, ch = op.p[3] & 0xffff;
            for (i32 y = 0; y < ih; ++y)
                for (i32 x = 0; x < iw; ++x)
                    std::memcpy(dst + (static_cast<usize>(y + top) * ow + x + left) * oc + ch, src + (static_cast<usize>(y) * iw + x) * ic,
                                static_cast<usize>(ic) * 4);
            return;
        }
        case Slice: {
            usize at = 0;
            for (i32 n = 0; n < out.dim[0]; ++n)
                for (i32 y = 0; y < oh; ++y)
                    for (i32 x = 0; x < ow; ++x, at += static_cast<usize>(oc))
                        std::memcpy(dst + at, src + ((static_cast<usize>(n + op.p[0]) * ih + y + op.p[1]) * iw + x + op.p[2]) * ic + op.p[3],
                                    static_cast<usize>(oc) * 4);
            return;
        }
        case MaxPool: {
            const i32 kw = op.p[0], kh = op.p[1];
            const i32 py = pad_before(op.pad, ih, oh, op.sy, kh), px = pad_before(op.pad, iw, ow, op.sx, kw);
            for (i32 y = 0; y < oh; ++y)
                for (i32 x = 0; x < ow; ++x) {
                    f32* o = dst + (static_cast<usize>(y) * ow + x) * oc;
                    for (i32 i = 0; i < oc; ++i) o[i] = -3.4e38f;
                    for (i32 ky = 0; ky < kh; ++ky)
                        for (i32 kx = 0; kx < kw; ++kx) {
                            const i32 sy = y * op.sy + ky - py, sx = x * op.sx + kx - px;
                            if (sy < 0 || sy >= ih || sx < 0 || sx >= iw) continue;
                            const f32* s = src + (static_cast<usize>(sy) * iw + sx) * ic;
                            for (i32 i = 0; i < oc; ++i) o[i] = std::max(o[i], s[i]);
                        }
                }
            activate(op.act, dst, total);
            return;
        }
        case Bilinear: case Nearest: {
            const f32 fy = static_cast<f32>(ih) / static_cast<f32>(oh), fx = static_cast<f32>(iw) / static_cast<f32>(ow);
            const f32 half = op.p[0] ? 0.5f : 0.0f;
            for (i32 y = 0; y < oh; ++y)
                for (i32 x = 0; x < ow; ++x) {
                    f32* AUREA_RESTRICT o = dst + (static_cast<usize>(y) * ow + x) * oc;
                    if (op.code == Nearest) {
                        const i32 sy = std::min(static_cast<i32>((static_cast<f32>(y) + half) * fy), ih - 1);
                        const i32 sx = std::min(static_cast<i32>((static_cast<f32>(x) + half) * fx), iw - 1);
                        std::memcpy(o, src + (static_cast<usize>(sy) * iw + sx) * ic, static_cast<usize>(oc) * 4);
                        continue;
                    }
                    const f32 v = std::max((static_cast<f32>(y) + half) * fy - half, 0.0f), u = std::max((static_cast<f32>(x) + half) * fx - half, 0.0f);
                    const i32 y0 = std::min(static_cast<i32>(v), ih - 1), x0 = std::min(static_cast<i32>(u), iw - 1);
                    const i32 y1 = std::min(y0 + 1, ih - 1), x1 = std::min(x0 + 1, iw - 1);
                    const f32 ty = v - static_cast<f32>(y0), tx = u - static_cast<f32>(x0);
                    const f32 w00 = (1 - ty) * (1 - tx), w01 = (1 - ty) * tx, w10 = ty * (1 - tx), w11 = ty * tx;
                    const f32* AUREA_RESTRICT p = src + (static_cast<usize>(y0) * iw + x0) * ic;
                    const f32* AUREA_RESTRICT q = src + (static_cast<usize>(y0) * iw + x1) * ic;
                    const f32* AUREA_RESTRICT r = src + (static_cast<usize>(y1) * iw + x0) * ic;
                    const f32* AUREA_RESTRICT s = src + (static_cast<usize>(y1) * iw + x1) * ic;
                    for (i32 i = 0; i < oc; ++i) o[i] = p[i] * w00 + q[i] * w01 + r[i] * w10 + s[i] * w11;
                }
            return;
        }
        default: return;
    }
}

} // namespace aurea::ai
