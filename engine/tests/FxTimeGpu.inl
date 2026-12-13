// Lote Tempo 1: que quadros (e com que peso) cada efeito de tempo mostra, contra o
// que o After Effects mostrou numa pré-composição de 600 quadros cujo vermelho é
// o número do quadro (e em impulsos: um quadro branco entre pretos). O vídeo de
// teste é o FrameGray (cinza = quadro): o esperado é a soma, em luz linear, do
// cinza de cada quadro medido no AE vezes o peso medido (LOTE_TEMPO1.md).
namespace fx_time_test {

struct Tap { f32 at, weight; i32 channel; };   // channel −1 = os três
struct Param { const char* id; f32 value; };
struct Case { const char* key; Param params[4]; i64 frame; Tap taps[16]; };

constexpr f32 kT = 0.2f;   // Trails padrão: (1 − 0,8)·0,8^k, o mais antigo 0,8^14

const Case kCases[] = {
    {"aurea.time.freeze_frames", {{"freeze_frames", 5}, {"frame_start", 2}}, 1, {{0, 1, -1}}},
    {"aurea.time.freeze_frames", {{"freeze_frames", 5}, {"frame_start", 2}}, 6, {{2, 1, -1}}},
    {"aurea.time.freeze_frames", {{"freeze_frames", 5}, {"frame_start", 2}}, 7, {{7, 1, -1}}},
    {"aurea.time.freeze_frames", {{"freeze_frames", 5}, {"frame_start", 2}}, 23, {{22, 1, -1}}},
    {"aurea.time.get_frame", {{"get_frame", 7.4f}, {"interp_frames", 1}}, 3, {{7, 0.6f, -1}, {8, 0.4f, -1}}},
    {"aurea.time.get_frame", {{"get_frame", 7.6f}}, 10, {{7, 1, -1}}},
    {"aurea.time.reverse_edits", {{"edit_frame_length", 5}, {"edits_start", 2}}, 2, {{6, 1, -1}}},
    {"aurea.time.reverse_edits", {{"edit_frame_length", 5}, {"edits_start", 2}}, 6, {{2, 1, -1}}},
    {"aurea.time.reverse_edits", {{"edit_frame_length", 5}, {"edits_start", 2}}, 23, {{25, 1, -1}}},
    {"aurea.time.reverse_edits", {{"edit_frame_length", 5}, {"reverse_all", 1}}, 2, {{597, 1, -1}}},
    {"aurea.time.reverse_edits", {{"edit_frame_length", 5}, {"reverse_all", 1}}, 100, {{495, 1, -1}}},
    {"aurea.time.reverse_clip", {}, 0, {{599, 1, -1}}},
    {"aurea.time.reverse_clip", {}, 100, {{499, 1, -1}}},
    {"aurea.time.repair_frames", {{"first_bad_frame", 20}, {"bad_frame_count", 3}}, 22, {{19, 1, -1}}},
    {"aurea.time.repair_frames", {{"first_bad_frame", 20}, {"bad_frame_count", 3}}, 23, {{23, 1, -1}}},
    {"aurea.time.cut_to_dissolve", {{"cut_point", 20}, {"dissolve_length", 6}}, 17, {{17, 31.0f / 32, -1}, {21, 1.0f / 32, -1}}},
    {"aurea.time.cut_to_dissolve", {{"cut_point", 20}, {"dissolve_length", 6}}, 19, {{19, 23.0f / 32, -1}, {21, 9.0f / 32, -1}}},
    {"aurea.time.cut_to_dissolve", {{"cut_point", 20}, {"dissolve_length", 6}}, 20, {{18, 9.0f / 32, -1}, {20, 23.0f / 32, -1}}},
    {"aurea.time.cut_to_dissolve", {{"cut_point", 20}, {"dissolve_length", 6}}, 22, {{18, 1.0f / 32, -1}, {22, 31.0f / 32, -1}}},
    {"aurea.time.time_average", {{"ave_over_frames", 4}}, 30, {{30, 0.25f, -1}, {29, 0.25f, -1}, {28, 0.25f, -1}, {27, 0.25f, -1}}},
    {"aurea.time.time_warp_channels", {}, 20, {{21, 1, 0}, {20, 1, 1}, {19, 1, 2}}},
    {"aurea.time.trails_feedback", {{"max_steps", 4}, {"prev_brightness", 0.5f}, {"new_opacity", 0.5f}}, 40,
     {{40, 0.25f, -1}, {39, 0.25f, -1}, {38, 0.125f, -1}, {37, 0.125f, -1}}},
    {"aurea.time.trails_feedback", {{"max_steps", 3}}, 40, {{40, kT, -1}, {39, kT * 0.8f, -1}, {38, 0.64f, -1}}},
};

} // namespace fx_time_test

AUREA_TEST(FxTimeGpu, ShowsTheFramesMeasuredInAfterEffects) {
    if (!gpu().ok) return;
    using namespace fx_time_test;
    Scene scene(64, 36, 30.0);
    scene.comp->set_duration(FrameIndex{600});
    SyntheticConfig source;
    source.width = 64;
    source.height = 36;
    source.pattern = SyntheticPattern::FrameGray;
    source.frameCount = 600;
    const LayerId video = scene.video(source, 32, 18);
    // O cinza (linear) de cada quadro, sem efeito.
    std::unordered_map<i64, f32> gray;
    const auto gray_of = [&](i64 f) {
        auto it = gray.find(f);
        if (it != gray.end()) return it->second;
        const FloatImage img = scene.render(FrameIndex{f}, 1, true);
        return gray[f] = img.at(32, 18)[1];
    };
    std::vector<std::pair<const Case*, std::array<f32, 3>>> want;
    for (const Case& c : kCases) {
        std::array<f32, 3> w{0, 0, 0};
        for (const Tap& t : c.taps) {
            if (t.weight == 0.0f) break;
            for (i32 ch = 0; ch < 3; ++ch)
                if (t.channel < 0 || t.channel == ch) w[ch] += t.weight * gray_of(static_cast<i64>(t.at));
        }
        want.push_back({&c, w});
    }
    for (const auto& [c, w] : want) {
        const ParameterRegistry* registry = gpu().effects.params(effect_type_id(c->key));
        AUREA_CHECK_MSG(registry != nullptr, c->key);
        if (!registry) continue;
        scene.comp->layer(video)->effects.clear();
        EffectInstance& effect = scene.add_effect(video, c->key);
        for (const Param& p : c->params) {
            if (!p.id) break;
            const u32 slot = registry->find(p.id);
            AUREA_CHECK_MSG(slot < registry->count(), p.id);
            if (slot < registry->count()) effect.params[slot].constant = ParamValue::scalar(p.value);
        }
        const FloatImage image = render_with_temporal_neighbors(scene, FrameIndex{c->frame}, true);
        const f32* px = image.at(32, 18);
        f32 worst = 0.0f;
        for (u32 ch = 0; ch < 3; ++ch)
            worst = std::max(worst, 255.0f * std::fabs(Color::linear_to_srgb(std::clamp(px[ch], 0.0f, 1.0f))
                                                       - Color::linear_to_srgb(std::clamp(w[ch], 0.0f, 1.0f))));
        std::printf("\n      %-34s quadro %3lld  erro %.3f  (%.4f %.4f %.4f | %.4f %.4f %.4f)", c->key, static_cast<long long>(c->frame), worst,
                    px[0], px[1], px[2], w[0], w[1], w[2]);
        AUREA_CHECK_MSG(worst < 1.0f, c->key);
    }
    scene.comp->layer(video)->effects.clear();
    std::printf("\n      ");
}

AUREA_TEST(FxTimeGpu, FlickerWaveMatchesTheMeasuredGain) {
    if (!gpu().ok) return;
    Scene scene(32, 32, 30.0);
    const LayerId layer = scene.solid(32, 32, Vec4{0.5f, 0.5f, 0.5f, 1.0f}, 16, 16);
    const FloatImage plain = scene.render();
    const f32 base = Color::linear_to_srgb(plain.at(16, 16)[0]);
    EffectInstance& fx = scene.add_effect(layer, "aurea.time.flicker_light");
    const ParameterRegistry* r = gpu().effects.params(fx.type);
    fx.params[r->find("rand_luma_amp")].constant = ParamValue::scalar(0.0f);
    fx.params[r->find("wave_amp")].constant = ParamValue::scalar(1.0f);
    // AE: 0,5 → 0,6 · 0,55 · 0,45 · 0,4 nos quadros 0, 1, 2, 3 (5 Hz a 30 qps, amplitude 0,2).
    const f32 gains[4] = {1.2f, 1.1f, 0.9f, 0.8f};
    for (i64 f = 0; f < 4; ++f) {
        const f32 got = Color::linear_to_srgb(scene.render(FrameIndex{f}).at(16, 16)[0]);
        std::printf("\n      flicker %lld: %.4f esperado %.4f", static_cast<long long>(f), got, base * gains[f]);
        AUREA_CHECK(std::fabs(got - base * gains[f]) * 255.0f < 1.0f);
    }
}

// Tempo 2: o ganho das versões de manter/casar cintilação é o modelo medido no AE
// (nível ÷ luma média 5/8/3 do retângulo; média da referência ÷ nível; fosco pondera).
AUREA_TEST(FxTimeGpu, FlickerFixUsesTheMeasuredRectangleMean) {
    if (!gpu().ok) return;
    const ImagePixels fix = fx115_test::fixture();
    const u32 W = fix.width, H = fix.height;
    Scene scene(W, H, 30.0);
    const LayerId layer = scene.image(fix, W * 0.5f, H * 0.5f);
    ImagePixels other = fix;
    for (usize i = 0; i + 3 < other.rgba.size(); i += 4) std::swap(other.rgba[i], other.rgba[i + 2]);
    const LayerId ref = scene.image(other, W * 0.5f, H * 0.5f);
    scene.comp->layer(ref)->visible = false;
    scene.comp->reorder_layer(layer, scene.comp->order().size() - 1);
    const auto enc = [](const f32* p, u32 c) { return Color::linear_to_srgb(std::clamp(p[c], 0.0f, 1.0f)); };
    const auto luma = [&](const ImagePixels& im, u32 x, u32 y) {
        const u8* p = &im.rgba[(static_cast<usize>(y) * im.width + x) * 4];
        return (5.0f * p[0] + 8.0f * p[1] + 3.0f * p[2]) / (16.0f * 255.0f);
    };
    const auto rect_mean = [&](const ImagePixels& im, f32 x0, f32 y0, f32 x1, f32 y1) {
        f64 s = 0; u32 n = 0;
        for (u32 y = static_cast<u32>(y0); y < static_cast<u32>(y1); ++y)
            for (u32 x = static_cast<u32>(x0); x < static_cast<u32>(x1); ++x) { s += luma(im, x, y); ++n; }
        return static_cast<f32>(s / std::max(n, 1u));
    };
    const FloatImage plain = scene.render();
    struct C { const char* key; bool match; f32 level; };
    const C cases[] = {{"aurea.time.flicker_remove_level", false, 0.5f}, {"aurea.time.flicker_match_level", true, 0.3f}};
    for (const C& c : cases) {
        scene.comp->layer(layer)->effects.clear();
        EffectInstance& fx = scene.add_effect(layer, c.key);
        const ParameterRegistry* r = gpu().effects.params(fx.type);
        fx.params[r->find("rect_corner1")].constant = ParamValue::vec2(0.1f, 0.15f);
        fx.params[r->find("rect_corner2")].constant = ParamValue::vec2(0.4f, 0.45f);
        fx.params[r->find(c.match ? "match_level" : "hold_level")].constant = ParamValue::scalar(c.level);
        if (c.match) { const u32 s = r->find("match"); fx.params[s].constant.ref = ref.pack(); fx.params[s].constant.v[0] = static_cast<f32>(ref.index); }
        const f32 mean = rect_mean(c.match ? other : fix, 0.1f * W, 0.15f * H, 0.4f * W, 0.45f * H);
        const f32 gain = c.match ? mean / c.level : c.level / mean;
        const FloatImage out = scene.render();
        f32 worst = 0.0f;
        for (u32 y = 8; y < H; y += 17)
            for (u32 x = 8; x < W; x += 23)
                for (u32 ch = 0; ch < 3; ++ch)
                    worst = std::max(worst, 255.0f * std::fabs(enc(out.at(x, y), ch) - std::min(1.0f, enc(plain.at(x, y), ch) * gain)));
        std::printf("\n      %-34s ganho %.4f  erro %.3f", c.key, gain, worst);
        AUREA_CHECK_MSG(worst < 2.0f, c.key);
    }
    std::printf("\n      ");
}

// Tempo 3: MotionDetect com o modelo medido no AE (|atual − anterior|, brilho e
// clarear escuros, juntar com a fonte), no vídeo FrameGray.
AUREA_TEST(FxTimeGpu, MotionDetectFollowsTheMeasuredModel) {
    if (!gpu().ok) return;
    Scene scene(64, 36, 30.0);
    SyntheticConfig source;
    source.width = 64;
    source.height = 36;
    source.pattern = SyntheticPattern::FrameGray;
    source.frameCount = 120;
    const LayerId video = scene.video(source, 32, 18);
    const auto enc_at = [&](i64 f) { return Color::linear_to_srgb(std::clamp(scene.render(FrameIndex{f}, 1, true).at(32, 18)[1], 0.0f, 1.0f)); };
    const f32 cur = enc_at(40), prev = enc_at(38);
    struct C { u32 combine; f32 bright, offset; };
    const C cases[] = {{0, 2.0f, 0.1f}, {2, 1.0f, 0.0f}, {3, 3.0f, 0.0f}};
    for (const C& c : cases) {
        scene.comp->layer(video)->effects.clear();
        EffectInstance& fx = scene.add_effect(video, "aurea.time.motion_detect_frames");
        const ParameterRegistry* r = gpu().effects.params(fx.type);
        fx.params[r->find("delay_frames")].constant = ParamValue::scalar(2.0f);
        fx.params[r->find("brightness")].constant = ParamValue::scalar(c.bright);
        fx.params[r->find("offset_darks")].constant = ParamValue::scalar(c.offset);
        fx.params[r->find("combine")].constant = ParamValue::scalar(static_cast<f32>(c.combine));
        const f32 d0 = std::fabs(cur - prev), d = d0 * c.bright + c.offset * (1.0f - d0);
        const f32 want = std::clamp(c.combine == 0 ? d : c.combine == 2 ? cur + d : 1.0f - (1.0f - cur) * (1.0f - d), 0.0f, 1.0f);
        const FloatImage img = render_with_temporal_neighbors(scene, FrameIndex{40}, true);
        const f32 got = Color::linear_to_srgb(std::clamp(img.at(32, 18)[1], 0.0f, 1.0f));
        std::printf("\n      juntar %u: %.4f esperado %.4f", c.combine, got, want);
        AUREA_CHECK(std::fabs(got - want) * 255.0f < 1.0f);
    }
    std::printf("\n      ");
}
