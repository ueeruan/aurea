// =============================================================================
//  Aurea / character / AutoRig.cpp — ver AutoRig.hpp.
// =============================================================================
#include "aurea/character/AutoRig.hpp"

#include <algorithm>
#include <cmath>

namespace aurea::character {
namespace {

using namespace face_rig;

/// Canais na ordem de motion_params().
enum Channel : u32 { cTurn = 0, cNod, cTilt, cEyeL, cEyeR, cMouth, cSmile, cBrowL, cBrowR, cGazeX, cGazeY, cSway };

f32 percentile(std::vector<f32> v, f32 p) {
    if (v.empty()) return 0.0f;
    const usize k = std::min(v.size() - 1, static_cast<usize>(p * static_cast<f32>(v.size() - 1) + 0.5f));
    std::nth_element(v.begin(), v.begin() + static_cast<std::ptrdiff_t>(k), v.end());
    return v[k];
}

/// Buracos (quadros sem rosto): os curtos viram a reta entre os vizinhos; nos
/// longos (a pessoa virou de costas, o vídeo mudou de cena) o personagem volta ao
/// repouso em `ease` quadros e sai dele do mesmo jeito.
void fill_gaps(std::vector<f32>& v, const std::vector<u8>& seen, f32 rest, f32 ease) {
    const usize n = v.size();
    const auto toward = [&](f32 from, usize away) {
        const f32 t = saturate(static_cast<f32>(away) / ease);
        return from + (rest - from) * t * t * (3.0f - 2.0f * t);
    };
    usize last = n;
    for (usize i = 0; i <= n; ++i) {
        if (i < n && !seen[i]) continue;
        const bool before = last != n, after = i < n;
        const usize first = before ? last + 1 : 0;
        if (before && after && static_cast<f32>(i - last) <= 1.5f * ease) {
            for (usize k = first; k < i; ++k) v[k] = v[last] + (v[i] - v[last]) * static_cast<f32>(k - last) / static_cast<f32>(i - last);
        } else {
            for (usize k = first; k < i; ++k) {
                const f32 a = before ? toward(v[last], k - last) : rest, b = after ? toward(v[i], i - k) : rest;
                v[k] = a + b - rest;
            }
        }
        last = i;
    }
}

/// Mediana de 3 vizinhos: tira o quadro solto que a rede errou.
void despike(std::vector<f32>& v) {
    if (v.size() < 3) return;
    f32 before = v[0];
    for (usize i = 1; i + 1 < v.size(); ++i) {
        const f32 a = before, b = v[i], c = v[i + 1];
        before = b;
        v[i] = std::max(std::min(a, b), std::min(std::max(a, b), c));
    }
}

std::vector<f32> gaussian(const std::vector<f32>& v, f32 sigma) {
    if (sigma < 0.2f) return v;
    const i32 n = static_cast<i32>(v.size()), r = static_cast<i32>(std::ceil(3.0f * sigma));
    std::vector<f32> w(static_cast<usize>(r) + 1), out(v.size());
    for (i32 k = 0; k <= r; ++k) w[static_cast<usize>(k)] = std::exp(-0.5f * static_cast<f32>(k * k) / (sigma * sigma));
    for (i32 i = 0; i < n; ++i) {
        f32 s = 0.0f, t = 0.0f;
        for (i32 k = -r; k <= r; ++k) {
            const f32 g = w[static_cast<usize>(std::abs(k))];
            s += g * v[static_cast<usize>(std::clamp(i + k, 0, n - 1))];
            t += g;
        }
        out[static_cast<usize>(i)] = s / t;
    }
    return out;
}

/// Suaviza sem atraso: parado usa o filtro largo (sem tremor), em movimento
/// rápido o estreito (sem perder o gesto). `quick` = mudança por quadro que já
/// conta como gesto.
void smooth(std::vector<f32>& v, f32 sigma, f32 quick) {
    const std::vector<f32> fine = gaussian(v, 0.3f * sigma), wide = gaussian(v, sigma);
    std::vector<f32> speed(v.size(), 0.0f);
    for (usize i = 1; i + 1 < v.size(); ++i) speed[i] = 0.5f * std::fabs(fine[i + 1] - fine[i - 1]) / quick;
    speed = gaussian(speed, 0.5f * sigma);
    for (usize i = 0; i < v.size(); ++i) {
        const f32 t = saturate(speed[i]);
        v[i] = wide[i] + (fine[i] - wide[i]) * t * t * (3.0f - 2.0f * t);
    }
}

/// Até `knee` igual; daí em diante encosta em `limit` sem quina.
f32 soft_limit(f32 x, f32 knee, f32 limit) noexcept {
    const f32 a = std::fabs(x);
    if (a <= knee) return x;
    const f32 room = limit - knee;
    return std::copysign(knee + room * std::tanh((a - knee) / room), x);
}

} // namespace

const std::array<u32, kMotionChannels>& motion_params() noexcept {
    static constexpr std::array<u32, kMotionChannels> k{kTurn, kNod, kTilt, kEyeOpenLeft, kEyeOpenRight, kMouthOpen,
                                                        kSmile, kBrowLeft, kBrowRight, kGazeX, kGazeY, kBodySway};
    return k;
}

bool motion_channel_on(u32 channel, const MotionOptions& o) noexcept {
    switch (channel) {
        case cTurn: case cNod: case cTilt: return o.head;
        case cEyeL: case cEyeR: case cGazeX: case cGazeY: return o.eyes;
        case cMouth: case cSmile: return o.mouth;
        case cBrowL: case cBrowR: return o.brows;
        default: return o.body;
    }
}

f32 motion_tolerance(u32 channel) noexcept {
    return channel <= cTilt ? 0.5f : channel == cSway ? 0.12f : 0.02f;
}

MotionSample measure(const Face& f) noexcept {
    MotionSample s;
    if (!f.found) return s;
    const auto x = [&f](u32 i) { return f.expression[i]; };
    s.found = true;
    s.yaw = f.yaw;
    s.pitch = f.pitch;
    s.roll = f.roll;
    // "Left" da rede é a esquerda da PESSOA = direita da imagem.
    s.blink[0] = x(kEyeBlinkRight);
    s.blink[1] = x(kEyeBlinkLeft);
    const Vec2 top = f.at(10), chin = f.at(152), up = f.at(13), low = f.at(14);
    const f32 size = std::max(std::hypot(top.x - chin.x, top.y - chin.y), 1.0f);
    // A abertura medida nos lábios e a da rede erram em casos diferentes.
    s.mouth = 0.5f * (std::hypot(up.x - low.x, up.y - low.y) / (0.15f * size)) + 0.5f * x(kJawOpen) / 0.5f;
    constexpr u32 kEyeAt[2][4] = {{159, 145, 33, 133}, {386, 374, 263, 362}};
    for (u32 e = 0; e < 2; ++e) {
        const Vec2 a = f.at(kEyeAt[e][0]), b = f.at(kEyeAt[e][1]), c = f.at(kEyeAt[e][2]), d = f.at(kEyeAt[e][3]);
        s.wide[e] = std::hypot(a.x - b.x, a.y - b.y) / std::max(std::hypot(c.x - d.x, c.y - d.y), 1.0f);
    }
    s.smile = 0.5f * (x(kMouthSmileLeft) + x(kMouthSmileRight)) - 0.5f * (x(kMouthFrownLeft) + x(kMouthFrownRight));
    // Bico fechado (bravo, beijo) puxa os cantos para dentro: no desenho, a boca vira para baixo.
    s.smile -= 0.55f * x(kMouthPucker) * saturate(1.0f - 4.0f * x(kJawOpen)) * saturate(1.0f - 2.0f * std::max(s.smile, 0.0f));
    s.brow[0] = 0.5f * x(kBrowInnerUp) + 0.5f * x(kBrowOuterUpRight) - x(kBrowDownRight);
    s.brow[1] = 0.5f * x(kBrowInnerUp) + 0.5f * x(kBrowOuterUpLeft) - x(kBrowDownLeft);
    s.gaze.x = 0.5f * (x(kEyeLookOutLeft) - x(kEyeLookInLeft) + x(kEyeLookInRight) - x(kEyeLookOutRight));
    s.gaze.y = 0.5f * (x(kEyeLookDownLeft) + x(kEyeLookDownRight) - x(kEyeLookUpLeft) - x(kEyeLookUpRight));
    s.center = Vec2{0.5f * (f.p[234].x + f.p[454].x) / size, 0.5f * (top.y + chin.y) / size};
    return s;
}

bool solve_motion(const std::vector<MotionSample>& samples, f64 fps, const MotionOptions& options, MotionCurves& out) {
    out = MotionCurves{};
    const usize n = samples.size();
    std::vector<u8> seen(n, 0);
    usize count = 0;
    for (usize i = 0; i < n; ++i) { seen[i] = samples[i].found; count += seen[i]; }
    if (n < 2 || count < 2) return false;
    out.foundFraction = static_cast<f32>(count) / static_cast<f32>(n);

    const u32 L = options.mirror ? 1u : 0u, R = 1u - L;
    const f32 side = options.mirror ? -1.0f : 1.0f;
    auto& v = out.value;
    for (auto& c : v) c.assign(n, 0.0f);
    for (usize i = 0; i < n; ++i) {
        const MotionSample& s = samples[i];
        if (!seen[i]) continue;
        v[cTurn][i] = side * s.yaw;
        v[cNod][i] = s.pitch;
        v[cTilt][i] = side * s.roll;
        v[cEyeL][i] = s.blink[L];
        v[cEyeR][i] = s.blink[R];
        v[cMouth][i] = s.mouth;
        v[cSmile][i] = s.smile;
        v[cBrowL][i] = s.brow[L];
        v[cBrowR][i] = s.brow[R];
        v[cGazeX][i] = side * s.gaze.x;
        v[cGazeY][i] = s.gaze.y;
        v[cSway][i] = side * s.center.x;
    }
    const auto seen_only = [&](u32 c) {
        std::vector<f32> r;
        r.reserve(count);
        for (usize i = 0; i < n; ++i) if (seen[i]) r.push_back(v[c][i]);
        return r;
    };
    const f32 gain = clampf(options.strength, 0.0f, 2.0f);
    const f32 ease = 0.45f * static_cast<f32>(fps > 0.0 ? fps : 30.0);
    // Suavização em segundos: igual a 24, 30 ou 60 fps.
    const f32 f = static_cast<f32>(fps > 0.0 ? fps : 30.0), k = 0.35f + 1.9f * saturate(options.smoothing);
    const f32 head = 0.055f * f * k, soft = 0.045f * f * k, quickHead = 45.0f / f;

    // Olhos primeiro: com a pálpebra fechada a rede chuta o olhar.
    std::array<std::vector<f32>, 2> open;
    for (u32 e = 0; e < 2; ++e) {
        const u32 c = cEyeL + e;
        const std::vector<f32> all = seen_only(c);
        const f32 rest = percentile(all, 0.25f), shut = std::max(percentile(all, 0.985f), rest + 0.38f);
        for (usize i = 0; i < n; ++i) {
            const f32 closed = saturate((v[c][i] - rest - 0.06f) / (0.92f * (shut - rest) - 0.06f));
            v[c][i] = 1.0f - closed;
        }
        fill_gaps(v[c], seen, 1.0f, ease);
    }
    for (usize i = 0; i < n; ++i) {
        // Os dois olhos piscam juntos; diferença grande é uma piscadela de verdade.
        // Quase fechado é fechado: rindo, a fresta some (o olho feliz do desenho).
        f32 &a = v[cEyeL][i], &b = v[cEyeR][i];
        const f32 d = std::fabs(a - b), t = saturate((d - 0.30f) / 0.25f), mean = 0.5f * (a + b);
        const f32 slack = 0.16f + 0.14f * saturate((samples[i].smile - 0.3f) / 0.3f) * (seen[i] ? 1.0f : 0.0f);
        for (f32* q : {&a, &b}) { *q = mean + (*q - mean) * t; *q = saturate((*q - slack) / (0.94f - slack)); }
    }
    for (u32 e = 0; e < 2; ++e) {
        const u32 c = cEyeL + e;
        open[e] = v[c];
        // Arregalar: o olho mais alto do que o normal DESTA pessoa. De lado o olho
        // encurta na largura, então só conta com a cabeça quase de frente.
        std::vector<f32> tall(n, 1.0f), lively;
        const u32 from = e ? R : L;
        for (usize i = 0; i < n; ++i) if (seen[i] && open[e][i] > 0.6f) lively.push_back(samples[i].wide[from]);
        const f32 usual = std::max(percentile(lively, 0.5f), 0.05f);
        for (usize i = 0; i < n; ++i)
            if (seen[i]) tall[i] = 1.0f + 0.5f * saturate((samples[i].wide[from] / usual - 1.10f) / 0.30f) * saturate((32.0f - std::fabs(samples[i].yaw)) / 12.0f);
        fill_gaps(tall, seen, 1.0f, ease);
        despike(tall);
        for (usize i = 0; i < n; ++i) v[c][i] = saturate(1.0f - (1.0f - v[c][i]) * gain) + (tall[i] - 1.0f) * std::min(gain, 1.5f) * open[e][i];
    }
    {
        std::vector<u8> look(n, 0);
        usize usable = 0;
        for (usize i = 0; i < n; ++i) { look[i] = seen[i] && open[0][i] + open[1][i] > 1.1f; usable += look[i]; }
        for (u32 c : {u32{cGazeX}, u32{cGazeY}}) {
            if (usable < 2) { std::fill(v[c].begin(), v[c].end(), 0.0f); continue; }
            std::vector<f32> all;
            for (usize i = 0; i < n; ++i) if (look[i]) all.push_back(v[c][i]);
            const f32 rest = percentile(all, 0.5f);
            fill_gaps(v[c], look, rest, ease);
            for (f32& q : v[c]) q = clampf((q - rest) / 0.55f * gain, -1.0f, 1.0f);
        }
    }
    // Ângulos: a câmera um pouco fora do lugar (celular baixo, de lado) é
    // descontada; quem passa o vídeo virado continua virado.
    for (u32 c : {u32{cTurn}, u32{cNod}, u32{cTilt}}) {
        const f32 most = c == cTurn ? 8.0f : c == cNod ? 14.0f : 5.0f;
        const f32 rest = clampf(percentile(seen_only(c), 0.5f), -most, most);
        fill_gaps(v[c], seen, rest, ease);
        despike(v[c]);
        // Suaviza na escala da pessoa e só depois amplia: o tremor da medição não
        // cresce a ponto de parecer gesto.
        smooth(v[c], 1.25f * head, quickHead);
        // Um desenho plano mostra menos do que uma cabeça de verdade: o gesto cresce.
        // Força abaixo de 1 encolhe a curva pronta, com a mesma forma.
        const f32 stage = c == cTurn ? 1.75f : c == cNod ? 1.6f : 1.3f;
        for (f32& q : v[c]) q = soft_limit((q - rest) * stage * std::max(gain, 1.0f), 20.0f, 30.0f) * std::min(gain, 1.0f);
    }
    {
        const std::vector<f32> all = seen_only(cMouth);
        const f32 rest = std::min(percentile(all, 0.1f), 0.12f);
        fill_gaps(v[cMouth], seen, rest, ease);
        for (f32& q : v[cMouth]) { q = (q - rest) / (1.0f - rest) * gain; q = q < 0.04f ? 0.0f : std::min(q, 1.0f); }
    }
    for (u32 c : {u32{cSmile}, u32{cBrowL}, u32{cBrowR}}) {
        // Sorriso: quem sorri o vídeo inteiro continua sorrindo.
        const std::vector<f32> all = seen_only(c);
        const f32 rest = c == cSmile ? std::min(percentile(all, 0.2f), 0.15f) : percentile(all, 0.5f);
        fill_gaps(v[c], seen, rest, ease);
        for (f32& q : v[c]) q = clampf((q - rest) / 0.6f * gain, -1.0f, 1.0f);
    }
    {
        const f32 rest = percentile(seen_only(cSway), 0.5f);
        fill_gaps(v[cSway], seen, rest, ease);
        // O tronco acompanha a cabeça, como numa pessoa.
        for (usize i = 0; i < n; ++i) v[cSway][i] = soft_limit((v[cSway][i] - rest) * 14.0f * gain + 0.28f * v[cTilt][i] + 0.12f * v[cTurn][i], 6.0f, 10.0f);
    }

    smooth(v[cSway], 2.2f * head, 12.0f / f);
    for (u32 c : {u32{cSmile}, u32{cBrowL}, u32{cBrowR}}) smooth(v[c], 1.3f * soft, 5.0f / f);
    for (u32 c : {u32{cGazeX}, u32{cGazeY}}) smooth(v[c], soft, 4.0f / f);
    smooth(v[cMouth], 0.5f * soft, 4.0f / f);
    for (u32 c : {u32{cEyeL}, u32{cEyeR}}) smooth(v[c], 0.35f * soft, 3.0f / f);
    return true;
}

std::vector<u32> reduce_keys(const std::vector<f32>& v, f32 tolerance) {
    const u32 n = static_cast<u32>(v.size());
    std::vector<u32> keys;
    if (!n) return keys;
    std::vector<u8> keep(n, 0);
    keep[0] = keep[n - 1] = 1;
    std::vector<std::pair<u32, u32>> stack{{0u, n - 1}};
    while (!stack.empty()) {
        const auto [a, b] = stack.back();
        stack.pop_back();
        f32 worst = tolerance;
        u32 at = 0;
        for (u32 i = a + 1; i < b; ++i) {
            const f32 line = v[a] + (v[b] - v[a]) * static_cast<f32>(i - a) / static_cast<f32>(b - a);
            if (const f32 d = std::fabs(v[i] - line); d > worst) { worst = d; at = i; }
        }
        if (at) { keep[at] = 1; stack.push_back({a, at}); stack.push_back({at, b}); }
    }
    for (u32 i = 0; i < n; ++i) if (keep[i]) keys.push_back(i);
    if (keys.size() == 2 && n > 1 && std::fabs(v[0] - v[n - 1]) <= tolerance) keys.pop_back();
    return keys;
}

} // namespace aurea::character
