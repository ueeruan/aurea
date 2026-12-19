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
enum Channel : u32 { cTurn = 0, cNod, cTilt, cEyeL, cEyeR, cMouth, cSmile, cBrowL, cBrowR, cGazeX, cGazeY, cSway, cForm };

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
                                                        kSmile, kBrowLeft, kBrowRight, kGazeX, kGazeY, kBodySway, kMouthForm};
    return k;
}

bool motion_channel_on(u32 channel, const MotionOptions& o) noexcept {
    switch (channel) {
        case cTurn: case cNod: case cTilt: return o.head;
        case cEyeL: case cEyeR: case cGazeX: case cGazeY: return o.eyes;
        case cMouth: case cSmile: case cForm: return o.mouth;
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
    // A boca é a dos pontos: a rede de expressões quase não vê a fala (lábios
    // abrindo sem o queixo descer). Medida no rosto, não muda com a distância.
    s.mouth = std::hypot(up.x - low.x, up.y - low.y) / size;
    // Formato: "o"/"u" juntam os cantos, "i"/"e" esticam. Contra a largura do rosto.
    const Vec2 cornerL = f.at(61), cornerR = f.at(291), cheekL = f.at(234), cheekR = f.at(454);
    s.width = std::hypot(cornerL.x - cornerR.x, cornerL.y - cornerR.y) / std::max(std::hypot(cheekL.x - cheekR.x, cheekL.y - cheekR.y), 1.0f);
    s.round = std::max(x(kMouthFunnel), x(kMouthPucker));
    constexpr u32 kEyeAt[2][4] = {{159, 145, 33, 133}, {386, 374, 263, 362}};
    // Pálpebras: dois pares por olho (meio e um pouco para o lado), contra o tremor de um ponto só.
    constexpr u32 kLidAt[2][4] = {{159, 145, 158, 153}, {386, 374, 385, 380}};
    for (u32 e = 0; e < 2; ++e) {
        const Vec2 a = f.at(kEyeAt[e][0]), b = f.at(kEyeAt[e][1]), c = f.at(kEyeAt[e][2]), d = f.at(kEyeAt[e][3]);
        s.wide[e] = std::hypot(a.x - b.x, a.y - b.y) / std::max(std::hypot(c.x - d.x, c.y - d.y), 1.0f);
        const Vec2 p = f.at(kLidAt[e][2]), q = f.at(kLidAt[e][3]);
        s.lid[e] = 0.5f * (std::hypot(a.x - b.x, a.y - b.y) + std::hypot(p.x - q.x, p.y - q.y)) / size;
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
        v[cForm][i] = s.width;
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

    // Olhos pela geometria das pálpebras, contra o olho aberto DESTA pessoa: a
    // rede de expressões nunca fecha de todo, não vê o arregalar e, em quem aperta
    // os olhos ao sorrir, "pisca" um olho mais que o outro o vídeo inteiro.
    std::array<std::vector<f32>, 2> open;
    for (u32 e = 0; e < 2; ++e) {
        const u32 c = cEyeL + e, from = e ? R : L;
        std::vector<f32> lids;
        lids.reserve(count);
        for (usize i = 0; i < n; ++i) if (seen[i]) lids.push_back(samples[i].lid[from]);
        // O olho fica aberto quase o tempo todo: o normal é um pouco acima da mediana.
        const f32 usual = std::max(percentile(lids, 0.75f), 1e-4f);
        for (usize i = 0; i < n; ++i) {
            if (!seen[i]) continue;
            const f32 r = samples[i].lid[from] / usual;
            // Apertar um pouco (sorrindo, sol) ainda é o olho aberto do desenho; abaixo de
            // 70% do normal ele vai fechando, e some perto de 20%.
            f32 q = r < 1.0f ? saturate((r - 0.2f) / 0.5f) : 1.0f + 0.5f * saturate((r - 1.08f) / 0.32f);
            v[c][i] = q;
        }
        fill_gaps(v[c], seen, 1.0f, ease);
        // Um quadro solto (pálpebra de poucos px) não é piscada; a piscada dura 2+ quadros.
        despike(v[c]);
    }
    for (usize i = 0; i < n; ++i) {
        // Os dois olhos piscam juntos (o tremor de um não vira piscadela);
        // diferença grande é uma piscadela de verdade. Fresta mínima fecha.
        f32 &a = v[cEyeL][i], &b = v[cEyeR][i];
        const f32 d = std::fabs(a - b), t = saturate((d - 0.35f) / 0.25f), mean = 0.5f * (a + b);
        for (f32* q : {&a, &b}) { *q = mean + (*q - mean) * t; if (*q < 0.08f) *q = 0.0f; }
    }
    for (u32 e = 0; e < 2; ++e) {
        const u32 c = cEyeL + e;
        open[e] = v[c];
        for (f32& q : v[c]) q = q <= 1.0f ? saturate(1.0f - (1.0f - q) * gain) : std::min(1.0f + (q - 1.0f) * std::min(gain, 1.5f), 1.5f);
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
        // O ângulo da pessoa é o do personagem: inclinar é a mesma rotação; virar e
        // acenar ganham só um pouco, porque o desenho plano mostra menos do que uma
        // cabeça de verdade. Força abaixo de 1 encolhe a curva pronta, com a mesma forma.
        const f32 stage = c == cTurn ? 1.2f : c == cNod ? 1.15f : 1.0f;
        for (f32& q : v[c]) q = soft_limit((q - rest) * stage * std::max(gain, 1.0f), 24.0f, 30.0f) * std::min(gain, 1.0f);
    }
    {
        const std::vector<f32> all = seen_only(cMouth);
        // Vão dos lábios ÷ rosto, na mesma proporção da pessoa: fechada (a dela) é 0,
        // ~0,09 acima (queixo caído) é a boca toda aberta do desenho; a fala fica no meio.
        const f32 rest = std::min(percentile(all, 0.05f), 0.015f);
        fill_gaps(v[cMouth], seen, rest, ease);
        for (f32& q : v[cMouth]) { q = (q - rest) / 0.09f * gain; q = q < 0.04f ? 0.0f : std::min(q, 1.0f); }
    }
    {
        // Formato da boca contra a boca DESTA pessoa: abaixo do normal ela arredonda
        // ("o", "u"), acima estica ("i", "e"). O sorriso também estica, mas ele tem
        // canal próprio: esticar só conta o que passa do que o sorriso explica.
        std::vector<f32> widths;
        widths.reserve(count);
        for (usize i = 0; i < n; ++i) if (seen[i] && samples[i].width > 0.0f) widths.push_back(samples[i].width);
        const f32 usual = std::max(percentile(widths, 0.5f), 1e-4f);
        for (usize i = 0; i < n; ++i) {
            if (!seen[i] || !(samples[i].width > 0.0f)) continue;
            const MotionSample& s = samples[i];
            const f32 r = s.width / usual;
            // "o" se vê pela boca mais estreita OU pelo bico da rede; os dois juntos, mais.
            const f32 narrow = saturate((0.97f - r) / 0.16f), bico = saturate((s.round - 0.12f) / 0.35f);
            const f32 round = saturate(std::max(narrow, bico) + 0.3f * std::min(narrow, bico));
            const f32 stretch = saturate((r - 1.04f - 0.10f * std::max(s.smile, 0.0f)) / 0.14f);
            v[cForm][i] = (stretch - round) * gain;
        }
        fill_gaps(v[cForm], seen, 0.0f, ease);
        for (f32& q : v[cForm]) q = clampf(q, -1.0f, 1.0f);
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
    smooth(v[cForm], 0.6f * soft, 4.0f / f);
    for (u32 c : {u32{cEyeL}, u32{cEyeR}}) smooth(v[c], 0.6f * soft, 5.0f / f);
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
