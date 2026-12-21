// =============================================================================
//  Aurea / export / WebpEncode.cpp — ver WebpEncode.hpp.
//
//  Escrito a partir da especificação pública do formato (RFC 9649, "WebP
//  Image Format"): cabeçalho VP8L, transformações, códigos de prefixo e o
//  contêiner RIFF. Nenhum código de outra implementação.
// =============================================================================
#include "aurea/export/WebpEncode.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <queue>

namespace aurea {
namespace {

// --- Bits (LSB primeiro, como o VP8L lê) --------------------------------------
class BitWriter {
public:
    explicit BitWriter(std::vector<u8>& out) : out_(out) {}
    void put(u32 bits, u32 n) {
        if (n == 0) return;
        acc_ |= static_cast<u64>(bits & ((n >= 32) ? 0xffffffffu : ((1u << n) - 1u))) << used_;
        used_ += n;
        while (used_ >= 8) {
            out_.push_back(static_cast<u8>(acc_ & 0xff));
            acc_ >>= 8;
            used_ -= 8;
        }
    }
    void flush() {
        if (used_ > 0) out_.push_back(static_cast<u8>(acc_ & 0xff));
        acc_ = 0;
        used_ = 0;
    }

private:
    std::vector<u8>& out_;
    u64 acc_ = 0;
    u32 used_ = 0;
};

// --- Códigos de prefixo (Huffman canônico) ------------------------------------
struct PrefixCode {
    std::vector<u8> lengths;   ///< por símbolo (0 = não usado)
    std::vector<u16> codes;    ///< já invertidos (prontos para o BitWriter)
    /// Código "simples" de 1 ou 2 símbolos (< 256): o leitor não gasta bit com 1 símbolo.
    bool simple = false;
    u32 simpleCount = 0;
    u32 simpleSymbols[2] = {0, 0};
};

u32 reverse_bits(u32 code, u32 len) {
    u32 r = 0;
    for (u32 i = 0; i < len; ++i) r |= ((code >> i) & 1u) << (len - 1 - i);
    return r;
}

/// Comprimentos de Huffman limitados a `limit` bits. Pelo menos 2 símbolos com
/// comprimento (o leitor exige código completo); quem chama trata 0/1 símbolo.
std::vector<u8> huffman_lengths(std::vector<u32> freq, u32 limit) {
    const usize n = freq.size();
    std::vector<u8> len(n, 0);
    for (;;) {
        struct Node { u64 w; i32 left, right; };
        std::vector<Node> nodes;
        nodes.reserve(n * 2);
        using Item = std::pair<u64, i32>;   // peso, índice do nó
        std::priority_queue<Item, std::vector<Item>, std::greater<Item>> heap;
        for (usize s = 0; s < n; ++s)
            if (freq[s]) {
                nodes.push_back({freq[s], -1 - static_cast<i32>(s), 0});
                heap.push({freq[s], static_cast<i32>(nodes.size() - 1)});
            }
        if (heap.size() < 2) return len;
        while (heap.size() > 1) {
            const Item a = heap.top(); heap.pop();
            const Item b = heap.top(); heap.pop();
            nodes.push_back({a.first + b.first, a.second, b.second});
            heap.push({a.first + b.first, static_cast<i32>(nodes.size() - 1)});
        }
        // Profundidades (pilha explícita).
        std::fill(len.begin(), len.end(), 0);
        u32 maxDepth = 0;
        std::vector<std::pair<i32, u32>> stack{{heap.top().second, 0}};
        while (!stack.empty()) {
            const auto [idx, depth] = stack.back();
            stack.pop_back();
            const Node& nd = nodes[static_cast<usize>(idx)];
            if (nd.left < 0) {
                len[static_cast<usize>(-1 - nd.left)] = static_cast<u8>(depth);
                maxDepth = std::max(maxDepth, depth);
            } else {
                stack.push_back({nd.left, depth + 1});
                stack.push_back({nd.right, depth + 1});
            }
        }
        if (maxDepth <= limit) return len;
        // Comprido demais: achata as frequências (continua uma árvore completa).
        for (u32& f : freq)
            if (f) f = (f >> 1) | 1u;
    }
}

/// Códigos canônicos a partir dos comprimentos (os mesmos do deflate).
void canonical_codes(PrefixCode& c) {
    const usize n = c.lengths.size();
    c.codes.assign(n, 0);
    std::array<u32, 16> count{};
    for (u8 l : c.lengths) if (l) ++count[l];
    // count[0] conta os sem comprimento: não entram no código.
    std::array<u32, 16> next{};
    u32 code = 0;
    for (u32 bits = 1; bits < 16; ++bits) {
        code = (code + (bits > 1 ? count[bits - 1] : 0)) << 1;
        next[bits] = code;
    }
    for (usize s = 0; s < n; ++s) {
        const u8 l = c.lengths[s];
        if (!l) continue;
        c.codes[s] = static_cast<u16>(reverse_bits(next[l]++, l));
    }
}

/// Monta o código de um alfabeto a partir do histograma.
PrefixCode build_code(const std::vector<u32>& freq) {
    PrefixCode c;
    std::vector<u32> used;
    for (usize s = 0; s < freq.size(); ++s) if (freq[s]) used.push_back(static_cast<u32>(s));
    if (used.size() <= 2 && (used.empty() || used.back() < 256)) {
        c.simple = true;
        c.simpleCount = used.empty() ? 1u : static_cast<u32>(used.size());
        c.simpleSymbols[0] = used.empty() ? 0u : used[0];
        c.simpleSymbols[1] = used.size() > 1 ? used[1] : 0u;
        c.lengths.assign(freq.size(), 0);
        c.codes.assign(freq.size(), 0);
        if (c.simpleCount == 2) {
            c.lengths[c.simpleSymbols[0]] = 1; c.codes[c.simpleSymbols[0]] = 0;
            c.lengths[c.simpleSymbols[1]] = 1; c.codes[c.simpleSymbols[1]] = 1;
        }
        return c;
    }
    std::vector<u32> f = freq;
    if (used.size() == 1) f[used[0] == 0 ? 1 : 0] = 1;   // o leitor exige 2 símbolos num código normal
    c.lengths = huffman_lengths(f, 15);
    canonical_codes(c);
    return c;
}

inline void put_symbol(BitWriter& bw, const PrefixCode& c, u32 s) {
    if (c.simple && c.simpleCount == 1) return;   // 0 bits
    bw.put(c.codes[s], c.lengths[s]);
}

constexpr std::array<u8, 19> kCodeLengthOrder = {17, 18, 0, 1, 2, 3, 4, 5, 16, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15};

/// Grava o código (simples ou normal, com os comprimentos em RLE pelo código de comprimentos).
void write_code(BitWriter& bw, const PrefixCode& c) {
    if (c.simple) {
        bw.put(1, 1);
        bw.put(c.simpleCount - 1, 1);
        const u32 s0 = c.simpleSymbols[0];
        if (s0 < 2) { bw.put(0, 1); bw.put(s0, 1); }
        else { bw.put(1, 1); bw.put(s0, 8); }
        if (c.simpleCount == 2) bw.put(c.simpleSymbols[1], 8);
        return;
    }
    bw.put(0, 1);
    // Tokens: 0..15 literal; 16 repete o último não zero (3..6); 17 zeros 3..10; 18 zeros 11..138.
    struct Tok { u8 sym; u8 extra; };
    std::vector<Tok> toks;
    const auto& L = c.lengths;
    u8 prevNonZero = 8;
    for (usize i = 0; i < L.size();) {
        const u8 v = L[i];
        usize run = 1;
        while (i + run < L.size() && L[i + run] == v) ++run;
        usize left = run;
        if (v == 0) {
            while (left >= 3) {
                if (left >= 11) { const usize k = std::min<usize>(left, 138); toks.push_back({18, static_cast<u8>(k - 11)}); left -= k; }
                else { const usize k = std::min<usize>(left, 10); toks.push_back({17, static_cast<u8>(k - 3)}); left -= k; }
            }
            while (left--) toks.push_back({0, 0});
        } else {
            if (prevNonZero != v) { toks.push_back({v, 0}); --left; prevNonZero = v; }
            while (left >= 3) { const usize k = std::min<usize>(left, 6); toks.push_back({16, static_cast<u8>(k - 3)}); left -= k; }
            while (left--) toks.push_back({v, 0});
        }
        i += run;
    }
    std::vector<u32> freq(19, 0);
    for (const Tok& t : toks) ++freq[t.sym];
    std::vector<u32> used;
    for (u32 s = 0; s < 19; ++s) if (freq[s]) used.push_back(s);
    if (used.size() == 1) freq[used[0] == 0 ? 1 : 0] = 1;
    PrefixCode cl;
    cl.lengths = huffman_lengths(freq, 7);
    canonical_codes(cl);
    u32 count = 19;
    while (count > 4 && cl.lengths[kCodeLengthOrder[count - 1]] == 0) --count;
    bw.put(count - 4, 4);
    for (u32 i = 0; i < count; ++i) bw.put(cl.lengths[kCodeLengthOrder[i]], 3);
    bw.put(0, 1);   // max_symbol = o alfabeto inteiro
    for (const Tok& t : toks) {
        bw.put(cl.codes[t.sym], cl.lengths[t.sym]);
        if (t.sym == 16) bw.put(t.extra, 2);
        else if (t.sym == 17) bw.put(t.extra, 3);
        else if (t.sym == 18) bw.put(t.extra, 7);
    }
}

/// Valor ≥ 1 (comprimento ou distância) → código de prefixo + bits extras.
inline void prefix_of(u32 value, u32& code, u32& extraBits, u32& extra) {
    const u32 n = value - 1;
    if (n < 4) { code = n; extraBits = 0; extra = 0; return; }
    u32 h = 31;
    while (!((n >> h) & 1u)) --h;
    const u32 second = (n >> (h - 1)) & 1u;
    code = 2 * h + second;
    extraBits = h - 1;
    extra = n & ((1u << extraBits) - 1u);
}

// --- Imagem com entropia (pixels literais + cópias) ----------------------------
struct Token {
    u32 argb;     ///< literal
    u32 length;   ///< 0 = literal; senão, cópia
    u32 distCode; ///< código de distância (já mapeado: 1 = de cima, 2 = esquerda, d+120)
};

constexpr u32 kMaxCopy = 4096;

std::vector<Token> tokenize(const std::vector<u32>& px, u32 w, u32 h) {
    std::vector<Token> toks;
    toks.reserve(px.size() / 4 + 16);
    const usize n = static_cast<usize>(w) * h;
    usize i = 0;
    while (i < n) {
        // Repetição do pixel da esquerda (d = 1) e da linha de cima (d = w).
        usize runL = 0, runT = 0;
        if (i >= 1) while (i + runL < n && runL < kMaxCopy && px[i + runL] == px[i + runL - 1]) ++runL;
        if (i >= w) while (i + runT < n && runT < kMaxCopy && px[i + runT] == px[i + runT - w]) ++runT;
        const usize best = std::max(runL, runT);
        if (best >= 3) {
            // A cópia de cima vale o código 1 ((0,1) na tabela); a da esquerda, o 2 ((1,0)).
            const u32 code = runT >= runL ? 1u : 2u;
            toks.push_back({0, static_cast<u32>(best), code});
            i += best;
        } else {
            toks.push_back({px[i], 0, 0});
            ++i;
        }
    }
    return toks;
}

/// Grava cor-cache (nenhum), [meta: nenhum], os 5 códigos e os pixels.
void write_entropy_image(BitWriter& bw, const std::vector<u32>& px, u32 w, u32 h, bool isMain) {
    const std::vector<Token> toks = tokenize(px, w, h);
    std::vector<u32> fG(256 + 24, 0), fR(256, 0), fB(256, 0), fA(256, 0), fD(40, 0);
    for (const Token& t : toks) {
        if (t.length == 0) {
            ++fG[(t.argb >> 8) & 0xff]; ++fR[(t.argb >> 16) & 0xff]; ++fB[t.argb & 0xff]; ++fA[t.argb >> 24];
        } else {
            u32 c, eb, e;
            prefix_of(t.length, c, eb, e); ++fG[256 + c];
            prefix_of(t.distCode, c, eb, e); ++fD[c];
        }
    }
    const PrefixCode g = build_code(fG), r = build_code(fR), b = build_code(fB), a = build_code(fA), d = build_code(fD);
    bw.put(0, 1);              // sem cache de cor
    if (isMain) bw.put(0, 1);  // sem códigos meta (um grupo só)
    write_code(bw, g); write_code(bw, r); write_code(bw, b); write_code(bw, a); write_code(bw, d);
    for (const Token& t : toks) {
        if (t.length == 0) {
            put_symbol(bw, g, (t.argb >> 8) & 0xff);
            put_symbol(bw, r, (t.argb >> 16) & 0xff);
            put_symbol(bw, b, t.argb & 0xff);
            put_symbol(bw, a, t.argb >> 24);
        } else {
            u32 c, eb, e;
            prefix_of(t.length, c, eb, e);
            put_symbol(bw, g, 256 + c);
            bw.put(e, eb);
            prefix_of(t.distCode, c, eb, e);
            put_symbol(bw, d, c);
            bw.put(e, eb);
        }
    }
}

// --- Preditor -------------------------------------------------------------------
inline u32 ch(u32 p, u32 s) { return (p >> s) & 0xff; }
inline u32 avg2(u32 a, u32 b) {
    return (((a ^ b) & 0xfefefefeu) >> 1) + (a & b);
}
inline u32 clip255(i32 v) { return static_cast<u32>(v < 0 ? 0 : v > 255 ? 255 : v); }
u32 select_pred(u32 L, u32 T, u32 TL) {
    i32 pL = 0, pT = 0;
    for (u32 s = 0; s < 32; s += 8) {
        const i32 p = static_cast<i32>(ch(L, s)) + static_cast<i32>(ch(T, s)) - static_cast<i32>(ch(TL, s));
        pL += std::abs(p - static_cast<i32>(ch(L, s)));
        pT += std::abs(p - static_cast<i32>(ch(T, s)));
    }
    return pL < pT ? L : T;
}
u32 clamp_full(u32 a, u32 b, u32 c) {
    u32 out = 0;
    for (u32 s = 0; s < 32; s += 8)
        out |= clip255(static_cast<i32>(ch(a, s)) + static_cast<i32>(ch(b, s)) - static_cast<i32>(ch(c, s))) << s;
    return out;
}
u32 clamp_half(u32 a, u32 b) {
    u32 out = 0;
    for (u32 s = 0; s < 32; s += 8) {
        const i32 av = static_cast<i32>(ch(a, s));
        out |= clip255(av + (av - static_cast<i32>(ch(b, s))) / 2) << s;
    }
    return out;
}

/// Previsão do modo `m` (0..13) com os vizinhos.
u32 predict(u32 m, u32 L, u32 T, u32 TR, u32 TL) {
    switch (m) {
        case 0: return 0xff000000u;
        case 1: return L;
        case 2: return T;
        case 3: return TR;
        case 4: return TL;
        case 5: return avg2(avg2(L, TR), T);
        case 6: return avg2(L, TL);
        case 7: return avg2(L, T);
        case 8: return avg2(TL, T);
        case 9: return avg2(T, TR);
        case 10: return avg2(avg2(L, TL), avg2(T, TR));
        case 11: return select_pred(L, T, TL);
        case 12: return clamp_full(L, T, TL);
        default: return clamp_half(avg2(L, T), TL);
    }
}

inline u32 sub_pixels(u32 a, u32 b) {
    u32 out = 0;
    for (u32 s = 0; s < 32; s += 8) out |= ((ch(a, s) - ch(b, s)) & 0xff) << s;
    return out;
}

/// Previsão de (x, y) com as regras de borda do formato.
inline u32 predicted(const std::vector<u32>& px, u32 w, u32 x, u32 y, u32 mode) {
    const usize i = static_cast<usize>(y) * w + x;
    if (y == 0) return x == 0 ? 0xff000000u : px[i - 1];
    if (x == 0) return px[i - w];
    // Na última coluna, o "TR" é o primeiro pixel da linha atual (memória contínua).
    return predict(mode, px[i - 1], px[i - w], px[i - w + 1], px[i - w - 1]);
}

constexpr u32 kPredBits = 5;   // blocos de 32×32
constexpr std::array<u32, 6> kModes = {1, 2, 11, 12, 7, 13};

} // namespace

Status encode_vp8l(const u8* rgba, u32 width, u32 height, bool withAlpha, std::vector<u8>& out) noexcept {
    out.clear();
    if (!rgba || width == 0 || height == 0 || width > kWebpMaxSide || height > kWebpMaxSide) return Errc::InvalidArgument;
    const usize n = static_cast<usize>(width) * height;
    std::vector<u32> argb(n);
    for (usize i = 0; i < n; ++i) {
        const u8* p = rgba + i * 4;
        const u32 a = withAlpha ? p[3] : 255u;
        // Pixel transparente: a cor não aparece; zerar deixa o fundo chapado (comprime).
        argb[i] = a == 0 ? 0u : (a << 24) | (u32{p[0]} << 16) | (u32{p[1]} << 8) | p[2];
    }
    // Subtrair verde (a primeira gravada é a primeira aplicada).
    for (u32& p : argb) {
        const u32 g = (p >> 8) & 0xff;
        p = (p & 0xff00ff00u) | ((((p >> 16) & 0xff) - g) & 0xff) << 16 | (((p & 0xff) - g) & 0xff);
    }
    // Preditor: para cada bloco, o modo de menor soma de resíduos.
    const u32 bw = (width + (1u << kPredBits) - 1) >> kPredBits, bh = (height + (1u << kPredBits) - 1) >> kPredBits;
    std::vector<u32> modes(static_cast<usize>(bw) * bh, 0);
    for (u32 by = 0; by < bh; ++by)
        for (u32 bx = 0; bx < bw; ++bx) {
            u64 bestCost = ~0ull;
            u32 best = 1;
            for (u32 m : kModes) {
                u64 cost = 0;
                for (u32 y = by << kPredBits; y < std::min(height, (by + 1) << kPredBits); ++y)
                    for (u32 x = bx << kPredBits; x < std::min(width, (bx + 1) << kPredBits); ++x) {
                        const u32 r = sub_pixels(argb[static_cast<usize>(y) * width + x], predicted(argb, width, x, y, m));
                        for (u32 s = 0; s < 32; s += 8) { const u32 v = ch(r, s); cost += v < 128 ? v : 256 - v; }
                    }
                if (cost < bestCost) { bestCost = cost; best = m; }
            }
            modes[static_cast<usize>(by) * bw + bx] = best;
        }
    std::vector<u32> residual(n);
    for (u32 y = 0; y < height; ++y)
        for (u32 x = 0; x < width; ++x) {
            const u32 m = modes[static_cast<usize>(y >> kPredBits) * bw + (x >> kPredBits)];
            const usize i = static_cast<usize>(y) * width + x;
            residual[i] = sub_pixels(argb[i], predicted(argb, width, x, y, m));
        }
    std::vector<u32> modeImage(modes.size());
    for (usize i = 0; i < modes.size(); ++i) modeImage[i] = 0xff000000u | (modes[i] << 8);

    out.reserve(n + 64);
    BitWriter bits(out);
    bits.put(0x2f, 8);
    bits.put(width - 1, 14);
    bits.put(height - 1, 14);
    bits.put(withAlpha ? 1u : 0u, 1);
    bits.put(0, 3);
    bits.put(1, 1); bits.put(2, 2);                    // SUBTRACT_GREEN
    bits.put(1, 1); bits.put(0, 2);                    // PREDICTOR
    bits.put(kPredBits - 2, 3);
    write_entropy_image(bits, modeImage, bw, bh, false);
    bits.put(0, 1);                                    // fim das transformações
    write_entropy_image(bits, residual, width, height, true);
    bits.flush();
    return OkStatus;
}

namespace {
void put_le32(std::vector<u8>& v, u32 x) { for (u32 i = 0; i < 4; ++i) v.push_back(static_cast<u8>(x >> (8 * i))); }
void put_le24(std::vector<u8>& v, u32 x) { for (u32 i = 0; i < 3; ++i) v.push_back(static_cast<u8>(x >> (8 * i))); }
void put_fourcc(std::vector<u8>& v, const char* c) { v.insert(v.end(), c, c + 4); }
/// Chunk "VP8L" com o preenchimento par.
void put_vp8l_chunk(std::vector<u8>& v, const std::vector<u8>& vp8l) {
    put_fourcc(v, "VP8L");
    put_le32(v, static_cast<u32>(vp8l.size()));
    v.insert(v.end(), vp8l.begin(), vp8l.end());
    if (vp8l.size() & 1) v.push_back(0);
}
} // namespace

Status encode_webp(const u8* rgba, u32 width, u32 height, bool withAlpha, std::vector<u8>& out) noexcept {
    out.clear();
    std::vector<u8> vp8l;
    if (const Status s = encode_vp8l(rgba, width, height, withAlpha, vp8l); !s.ok()) return s;
    put_fourcc(out, "RIFF");
    put_le32(out, 0);
    put_fourcc(out, "WEBP");
    put_vp8l_chunk(out, vp8l);
    const u32 riff = static_cast<u32>(out.size() - 8);
    std::memcpy(out.data() + 4, &riff, 4);   // little-endian nos alvos do motor
    return OkStatus;
}

u32 webp_frame_duration_ms(u32 i, f64 fps) noexcept {
    if (!(fps > 0.0)) fps = 15.0;
    const auto at = [fps](u32 k) { return static_cast<i64>(std::llround(static_cast<f64>(k) * 1000.0 / fps)); };
    return static_cast<u32>(std::max<i64>(1, at(i + 1) - at(i)));
}

// --- WebpWriter -----------------------------------------------------------------
WebpWriter::~WebpWriter() { if (f_) abort(); }

Status WebpWriter::open(const char* path, u32 width, u32 height, bool alpha) noexcept {
    if (!path || !*path || width == 0 || height == 0 || width > kWebpMaxSide || height > kWebpMaxSide) return Errc::InvalidArgument;
    f_ = std::fopen(path, "wb");
    if (!f_) return Status{Errc::IoError, "nao foi possivel criar o WebP"};
    path_ = path;
    w_ = width; h_ = height; alpha_ = alpha;
    return OkStatus;
}

Status WebpWriter::open_memory(u32 width, u32 height, bool alpha) noexcept {
    if (width == 0 || height == 0 || width > kWebpMaxSide || height > kWebpMaxSide) return Errc::InvalidArgument;
    toMemory_ = true;
    mem_.clear();
    w_ = width; h_ = height; alpha_ = alpha;
    return OkStatus;
}

Status WebpWriter::write(const void* p, usize n) noexcept {
    if (toMemory_) {
        const u8* b = static_cast<const u8*>(p);
        mem_.insert(mem_.end(), b, b + n);
    } else if (!f_ || std::fwrite(p, 1, n, f_) != n) {
        return Status{Errc::StorageFull, "falha ao gravar o WebP (armazenamento cheio?)"};
    }
    total_ += n;
    return OkStatus;
}

Status WebpWriter::add_frame(const u8* rgba, u32 durationMs) noexcept {
    if (!rgba || (!f_ && !toMemory_)) return Errc::InvalidState;
    const usize bytes = static_cast<usize>(w_) * h_ * 4;
    if (hasPending_ && std::memcmp(pending_.data(), rgba, bytes) == 0) {
        pendingMs_ += durationMs;
        return OkStatus;
    }
    if (hasPending_) if (const Status s = flush_pending(); !s.ok()) return s;
    pending_.assign(rgba, rgba + bytes);
    pendingMs_ = durationMs;
    hasPending_ = true;
    return OkStatus;
}

Status WebpWriter::flush_pending() noexcept {
    if (!hasPending_) return OkStatus;
    hasPending_ = false;
    std::vector<u8> vp8l;
    if (const Status s = encode_vp8l(pending_.data(), w_, h_, alpha_, vp8l); !s.ok()) return s;
    const u32 ms = std::min<u32>(pendingMs_, 0xffffffu);
    auto anmf = [&](const std::vector<u8>& data, u32 dur) {
        scratch_.clear();
        put_fourcc(scratch_, "ANMF");
        put_le32(scratch_, static_cast<u32>(16 + 8 + data.size() + (data.size() & 1)));
        put_le24(scratch_, 0); put_le24(scratch_, 0);          // x/2, y/2
        put_le24(scratch_, w_ - 1); put_le24(scratch_, h_ - 1);
        put_le24(scratch_, std::max<u32>(1, dur));
        scratch_.push_back(0x02);                              // sem mistura, sem descarte
        put_vp8l_chunk(scratch_, data);
        return write(scratch_.data(), scratch_.size());
    };
    if (written_ == 0) {
        // O primeiro fica guardado: um quadro só vira o WebP simples no fim.
        firstVp8l_ = std::move(vp8l);
        firstMs_ = ms;
        ++written_;
        return OkStatus;
    }
    if (!headerWritten_) {
        std::vector<u8> head;
        put_fourcc(head, "RIFF"); put_le32(head, 0); put_fourcc(head, "WEBP");
        put_fourcc(head, "VP8X"); put_le32(head, 10);
        head.push_back(static_cast<u8>(0x02 | (alpha_ ? 0x10 : 0x00)));   // animação (+ alfa)
        put_le24(head, 0);
        put_le24(head, w_ - 1); put_le24(head, h_ - 1);
        put_fourcc(head, "ANIM"); put_le32(head, 6);
        put_le32(head, 0);                                     // fundo transparente
        head.push_back(0); head.push_back(0);                  // laço infinito
        if (const Status s = write(head.data(), head.size()); !s.ok()) return s;
        headerWritten_ = true;
        if (const Status s = anmf(firstVp8l_, firstMs_); !s.ok()) return s;
        firstVp8l_.clear(); firstVp8l_.shrink_to_fit();
    }
    if (const Status s = anmf(vp8l, ms); !s.ok()) return s;
    ++written_;
    return OkStatus;
}

Status WebpWriter::finish() noexcept {
    if (!f_ && !toMemory_) return Errc::InvalidState;
    Status result = flush_pending();
    if (result.ok() && written_ == 0) result = Status{Errc::InvalidState, "WebP sem quadros"};
    if (result.ok() && !headerWritten_) {
        std::vector<u8> file;
        put_fourcc(file, "RIFF"); put_le32(file, 0); put_fourcc(file, "WEBP");
        put_vp8l_chunk(file, firstVp8l_);
        const u32 riff = static_cast<u32>(file.size() - 8);
        std::memcpy(file.data() + 4, &riff, 4);
        result = write(file.data(), file.size());
    } else if (result.ok()) {
        // Tamanho do RIFF = tudo menos os 8 primeiros bytes.
        const u32 riff = static_cast<u32>(total_ - 8);
        u8 le[4];
        for (u32 i = 0; i < 4; ++i) le[i] = static_cast<u8>(riff >> (8 * i));
        if (toMemory_) std::memcpy(mem_.data() + 4, le, 4);
        else if (std::fseek(f_, 4, SEEK_SET) != 0 || std::fwrite(le, 1, 4, f_) != 4)
            result = Status{Errc::IoError, "falha ao fechar o WebP"};
    }
    if (f_) {
        const bool flushed = std::fflush(f_) == 0;
        std::fclose(f_);
        f_ = nullptr;
        if (result.ok() && !flushed) result = Status{Errc::StorageFull, "falha ao gravar o WebP (armazenamento cheio?)"};
        if (!result.ok()) { std::error_code ec; std::filesystem::remove(std::filesystem::u8path(path_), ec); }
    }
    return result;
}

void WebpWriter::abort() noexcept {
    if (f_) {
        std::fclose(f_);
        f_ = nullptr;
        std::error_code ec;
        std::filesystem::remove(std::filesystem::u8path(path_), ec);
    }
    hasPending_ = false;
}

} // namespace aurea
