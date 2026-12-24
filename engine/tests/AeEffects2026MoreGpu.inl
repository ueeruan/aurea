// =============================================================================
//  Lote de tom, limpeza e traço (AeToneEffects.cpp e AePaintEffects.cpp): o
//  comportamento de cada efeito e os contratos comuns do lote (neutro = a
//  entrada, extremos sem NaN, 1×1, 4K). Implementação própria; o AE é só a
//  especificação do significado dos parâmetros. Filtro: `AeFxMore`.
// =============================================================================

namespace {

constexpr const char* kAeMoreKeys[] = {
    "aurea.color.auto_levels",   "aurea.color.auto_contrast",    "aurea.color.auto_color",      "aurea.color.equalize",
    "aurea.color.shadow_highlight", "aurea.color.tone_balance",  "aurea.key.spill_advanced",    "aurea.blur.compound",
    "aurea.restore.dust_scratches", "aurea.generate.radio_waves", "aurea.light.contour_lights", "aurea.generate.scribble",
    "aurea.generate.write_on",   "aurea.generate.path_stroke",   "aurea.distort.curl_flow",
};

void aem_num(Scene& s, LayerId id, const char* key, const char* param, f32 v) { ae26_set(s, id, 0, key, param, ParamValue::scalar(v)); }

bool aem_finite(const FloatImage& a) {
    for (const f32 v : a.px) if (!std::isfinite(v)) return false;
    return true;
}

/// Cinza de `lo` a `hi` da esquerda para a direita, com um leve tom por canal.
ImagePixels aem_ramp(u32 w, u32 h, u8 lo, u8 hi, int tint = 0) {
    ImagePixels px = uniform_image(w, h, 0, 0, 0);
    for (u32 y = 0; y < h; ++y) for (u32 x = 0; x < w; ++x) {
        const int v = lo + static_cast<int>((hi - lo) * x / std::max(1u, w - 1));
        u8* p = &px.rgba[(static_cast<usize>(y) * w + x) * 4];
        p[0] = static_cast<u8>(std::clamp(v + tint, 0, 255));
        p[1] = static_cast<u8>(v);
        p[2] = static_cast<u8>(std::clamp(v - tint, 0, 255));
    }
    return px;
}

Mask aem_rect_mask(u32 id, f32 x0, f32 y0, f32 x1, f32 y1) {
    Mask m;
    m.id = id;
    m.operation = MaskOperation::None;
    m.points = {MaskPoint{Vec2{x0, y0}}, MaskPoint{Vec2{x1, y0}}, MaskPoint{Vec2{x1, y1}}, MaskPoint{Vec2{x0, y1}}};
    return m;
}

f32 aem_enc(f32 linear) { return linear <= 0.0f ? 0.0f : linear <= 0.0031308f ? linear * 12.92f : 1.055f * std::pow(linear, 1.0f / 2.4f) - 0.055f; }

} // namespace

// Extremos de TODOS os parâmetros (mínimo, máximo e um misto por parâmetro),
// camada com alfa, 1×1: nada de NaN nem infinito.
AUREA_TEST(AeFxMore, ExtremesStayFiniteEvenOnOnePixel) {
    AUREA_REQUIRE_GPU();
    for (const char* key : kAeMoreKeys) {
        const ParameterRegistry* reg = gpu().effects.params(effect_type_id(key));
        AUREA_CHECK_MSG(reg != nullptr, key);
        if (!reg) continue;
        for (const u32 size : {96u, 1u}) {
            Scene s(96, 96);
            ImagePixels px = size > 1 ? reference_image(size, size) : uniform_image(1, 1, 200, 90, 40);
            for (usize i = 3; i < px.rgba.size(); i += 4) px.rgba[i] = static_cast<u8>((i / 4) % 3 == 0 ? 0 : (i / 4) % 3 == 1 ? 120 : 255);
            const LayerId id = s.image(std::move(px), 48, 48);
            s.comp->layer(id)->masks.push_back(aem_rect_mask(1, 0, 0, static_cast<f32>(size), static_cast<f32>(size)));
            ae26_add(s, id, key);
            for (int pass = 0; pass < 3; ++pass) {
                EffectInstance& fx = s.comp->layer(id)->effects[0];
                for (u32 i = 0; i < reg->count(); ++i) {
                    const ParamSpec& d = reg->at(i);
                    if (d.type == ParamType::LayerReference || d.type == ParamType::Color) continue;
                    const bool low = pass == 0 || (pass == 2 && i % 2 == 0);
                    f32 lo = d.hardMin, hi = d.hardMax;
                    if (d.type == ParamType::Bool) { lo = 0; hi = 1; }
                    if (d.type == ParamType::Enum) { lo = 0; hi = static_cast<f32>(std::max(d.enumCount, 1u) - 1u); }
                    if (d.type == ParamType::Angle) { lo = -720; hi = 3600; }
                    for (int c = 0; c < 2; ++c) fx.params[i].constant.v[c] = low ? lo : hi;
                }
                AUREA_CHECK_MSG(aem_finite(s.render(FrameIndex{37})), key);
            }
        }
    }
}

// Cada um tem um ponto neutro: a imagem sai igual, pixel por pixel.
AUREA_TEST(AeFxMore, NeutralValuesReturnTheInput) {
    AUREA_REQUIRE_GPU();
    struct Neutral { const char* key; const char* param; f32 value; };
    const Neutral neutral[] = {
        {"aurea.color.auto_levels", "blend", 100}, {"aurea.color.auto_contrast", "blend", 100}, {"aurea.color.auto_color", "blend", 100},
        {"aurea.color.equalize", "amount", 0}, {"aurea.color.shadow_highlight", "shadow_amount", 0}, {"aurea.color.tone_balance", "preserve_luminosity", 1},
        {"aurea.key.spill_advanced", "suppression", 0}, {"aurea.blur.compound", "maximum", 0}, {"aurea.restore.dust_scratches", "radius", 0},
        {"aurea.generate.radio_waves", "opacity", 0}, {"aurea.generate.scribble", "opacity", 0}, {"aurea.generate.write_on", "brush_opacity", 0},
        {"aurea.generate.path_stroke", "opacity", 0}, {"aurea.distort.curl_flow", "amount", 0},
    };
    for (const Neutral& n : neutral) {
        Scene s(96, 64);
        const LayerId id = s.image(reference_image(96, 64), 48, 32);
        const FloatImage plain = s.render(FrameIndex{20});
        ae26_add(s, id, n.key);
        aem_num(s, id, n.key, n.param, n.value);
        const f32 d = image_diff(plain, s.render(FrameIndex{20}));
        if (d > 0.002f) std::printf("    %s: diferença %.5f no neutro\n", n.key, d);
        AUREA_CHECK_MSG(d <= 0.002f, n.key);
    }
}

// 4K: cada efeito com os valores de demonstração cabe e termina.
AUREA_TEST(AeFxMore, FourKRendersEveryEffect) {
    AUREA_REQUIRE_GPU();
    const ImagePixels small = reference_image(960, 540);
    for (const char* key : kAeMoreKeys) {
        Scene s(3840, 2160);
        const LayerId id = s.image(small, 1920, 1080, 4.0f);
        s.comp->layer(id)->masks.push_back(aem_rect_mask(1, 100, 100, 800, 440));
        EffectInstance& fx = ae26_add(s, id, key);
        std::vector<ParamValue> v;
        for (const auto& p : fx.params) v.push_back(p.constant);
        if (gpu().effects.find(fx.type)->demo_values(fx, v))
            for (usize i = 0; i < v.size(); ++i) fx.params[i].constant = v[i];
        const auto t0 = std::chrono::steady_clock::now();
        const FloatImage img = s.render(FrameIndex{30});
        const f64 ms = std::chrono::duration<f64, std::milli>(std::chrono::steady_clock::now() - t0).count();
        std::printf("    4K %-32s %.0f ms com a leitura\n", key, ms);
        AUREA_CHECK_MSG(aem_finite(img), key);
    }
}

// Níveis e contraste automáticos esticam a faixa; o contraste guarda o tom.
AUREA_TEST(AeFxMore, AutoTonesStretchTheRange) {
    AUREA_REQUIRE_GPU();
    Scene s(128, 64);
    const LayerId id = s.image(aem_ramp(128, 64, 80, 160, 15), 64, 32);
    ae26_add(s, id, "aurea.color.auto_levels");
    const FloatImage lev = s.render();
    const f32 lo = aem_enc(lev.v(1, 32).y), hi = aem_enc(lev.v(126, 32).y);
    std::printf("    níveis automáticos: G %.3f a %.3f (era 0,314 a 0,627)\n", lo, hi);
    AUREA_CHECK(lo < 0.05f && hi > 0.95f);
    const Vec4 mid = lev.v(64, 32);
    AUREA_CHECK_NEAR(aem_enc(mid.x), aem_enc(mid.z), 0.05);        // por canal: o tom sai
    s.comp->layer(id)->effects.clear();
    ae26_add(s, id, "aurea.color.auto_contrast");
    const Vec4 c = s.render().v(64, 32);
    AUREA_CHECK(aem_enc(c.x) - aem_enc(c.z) > 0.08f);              // junto: o tom fica
    s.comp->layer(id)->effects.clear();
    ae26_add(s, id, "aurea.color.auto_color");
    const Vec4 a = s.render().v(64, 32);
    AUREA_CHECK(std::fabs(aem_enc(a.x) - aem_enc(a.z)) < 0.06f);
}

// Equalizar: uma imagem escura passa a usar a faixa toda por igual.
AUREA_TEST(AeFxMore, EqualizeFlattensTheHistogram) {
    AUREA_REQUIRE_GPU();
    Scene s(128, 64);
    const LayerId id = s.image(aem_ramp(128, 64, 10, 70), 64, 32);
    ae26_add(s, id, "aurea.color.equalize");
    for (const f32 kind : {0.0f, 1.0f, 2.0f}) {
        aem_num(s, id, "aurea.color.equalize", "equalize", kind);
        const FloatImage img = s.render();
        const f32 q1 = aem_enc(img.v(32, 32).y), q2 = aem_enc(img.v(64, 32).y), q3 = aem_enc(img.v(96, 32).y);
        std::printf("    equalizar %d: %.3f %.3f %.3f\n", static_cast<int>(kind), q1, q2, q3);
        AUREA_CHECK_NEAR(q1, 0.25, 0.06);
        AUREA_CHECK_NEAR(q2, 0.50, 0.06);
        AUREA_CHECK_NEAR(q3, 0.75, 0.06);
    }
}

// Sombras e realces: a sombra clareia sem mexer no claro, e o contrário.
AUREA_TEST(AeFxMore, ShadowsAndHighlightsActOnTheirOwnRange) {
    AUREA_REQUIRE_GPU();
    Scene s(128, 64);
    const u8 dark[4] = {40, 40, 40, 255}, lit[4] = {225, 225, 225, 255};
    const LayerId id = s.image(ae26_split(128, 64, dark, lit), 64, 32);
    const FloatImage plain = s.render();
    const char* key = "aurea.color.shadow_highlight";
    ae26_add(s, id, key);
    aem_num(s, id, key, "shadow_radius", 4);
    aem_num(s, id, key, "highlight_radius", 4);
    const FloatImage up = s.render();
    AUREA_CHECK(aem_enc(up.v(10, 32).y) > aem_enc(plain.v(10, 32).y) + 0.05f);
    AUREA_CHECK(std::fabs(aem_enc(up.v(118, 32).y) - aem_enc(plain.v(118, 32).y)) < 0.02f);
    aem_num(s, id, key, "shadow_amount", 0);
    aem_num(s, id, key, "highlight_amount", 60);
    const FloatImage down = s.render();
    AUREA_CHECK(aem_enc(down.v(118, 32).y) < aem_enc(plain.v(118, 32).y) - 0.03f);
    AUREA_CHECK(std::fabs(aem_enc(down.v(10, 32).y) - aem_enc(plain.v(10, 32).y)) < 0.02f);
}

// Equilíbrio por faixa: o vermelho das sombras não chega aos realces.
AUREA_TEST(AeFxMore, ToneBalanceTargetsOneRange) {
    AUREA_REQUIRE_GPU();
    Scene s(128, 64);
    const LayerId id = s.image(aem_ramp(128, 64, 20, 235), 64, 32);
    const FloatImage plain = s.render();
    const char* key = "aurea.color.tone_balance";
    ae26_add(s, id, key);
    s.comp->layer(id)->effects[0].params[0].constant = ParamValue::scalar(100.0f);
    const FloatImage img = s.render();
    const f32 low = aem_enc(img.v(16, 32).x) - aem_enc(plain.v(16, 32).x), high = aem_enc(img.v(120, 32).x) - aem_enc(plain.v(120, 32).x);
    std::printf("    equilíbrio: vermelho nas sombras %+.3f, nos realces %+.3f\n", low, high);
    AUREA_CHECK(low > 0.05f && std::fabs(high) < 0.02f);
    AUREA_CHECK(std::fabs(aem_enc(img.v(16, 32).y) - aem_enc(plain.v(16, 32).y)) < 0.02f);
}

// Vazamento: a pele esverdeada perde o verde; o vermelho puro não muda.
AUREA_TEST(AeFxMore, AdvancedSpillRemovesTheKeyTintOnly) {
    AUREA_REQUIRE_GPU();
    Scene s(128, 64);
    const u8 skin[4] = {190, 215, 140, 255}, red[4] = {200, 30, 30, 255};
    const LayerId id = s.image(ae26_split(128, 64, skin, red), 64, 32);
    const FloatImage plain = s.render();
    const char* key = "aurea.key.spill_advanced";
    ae26_add(s, id, key);
    for (const f32 method : {0.0f, 1.0f}) {
        aem_num(s, id, key, "method", method);
        const FloatImage img = s.render();
        const Vec4 a = img.v(20, 32), r = img.v(110, 32), r0 = plain.v(110, 32);
        std::printf("    vazamento método %d: pele G−R %+.3f, vermelho mudou %.4f\n", static_cast<int>(method), aem_enc(a.y) - aem_enc(a.x), std::fabs(r.x - r0.x));
        AUREA_CHECK(aem_enc(a.y) - aem_enc(a.x) < 0.06f);
        AUREA_CHECK(std::fabs(r.x - r0.x) < 0.02f);
    }
}

// Desfoque guiado: borra onde o mapa é claro, deixa onde é preto.
AUREA_TEST(AeFxMore, CompoundBlurFollowsTheMap) {
    AUREA_REQUIRE_GPU();
    Scene s(128, 64);
    const u8 black[4] = {0, 0, 0, 255}, white[4] = {255, 255, 255, 255};
    ImagePixels stripes = uniform_image(128, 64, 0, 0, 0);
    for (u32 y = 0; y < 64; ++y) for (u32 x = 0; x < 128; ++x) if ((x / 4) % 2) for (int k = 0; k < 3; ++k) stripes.rgba[(static_cast<usize>(y) * 128 + x) * 4 + k] = 255;
    const LayerId map = s.image(ae26_split(128, 64, black, white), 64, 32);
    const LayerId id = s.image(std::move(stripes), 64, 32);
    const char* key = "aurea.blur.compound";
    ae26_add(s, id, key);
    aem_num(s, id, key, "maximum", 12);
    const u32 ref = ae26_param(key, "blur_layer");
    s.comp->layer(id)->effects[0].params[ref].constant.ref = map.pack();
    const auto contrast = [](const FloatImage& a, u32 from) {
        f32 lo = 9, hi = -9;
        for (u32 x = from; x < from + 16; ++x) { lo = std::min(lo, a.v(x, 32).y); hi = std::max(hi, a.v(x, 32).y); }
        return hi - lo;
    };
    const FloatImage img = s.render();
    std::printf("    desfoque guiado: contraste no preto %.3f, no branco %.3f\n", contrast(img, 16), contrast(img, 92));
    AUREA_CHECK(contrast(img, 16) > 0.95f && contrast(img, 92) < 0.35f);
    aem_num(s, id, key, "invert", 1);
    const FloatImage inv = s.render();
    AUREA_CHECK(contrast(inv, 92) > 0.95f && contrast(inv, 16) < 0.35f);
}

// Poeira: o ponto solto some, a borda grande fica; o limiar protege o que
// difere pouco.
AUREA_TEST(AeFxMore, DustRemovesSpecksAndKeepsEdges) {
    AUREA_REQUIRE_GPU();
    Scene s(128, 64);
    const u8 l[4] = {60, 60, 60, 255}, r[4] = {190, 190, 190, 255};
    ImagePixels px = ae26_split(128, 64, l, r);
    for (const u32 x : {20u, 21u, 100u}) for (int k = 0; k < 3; ++k) px.rgba[(32u * 128u + x) * 4 + k] = x < 64 ? 255 : 0;
    const LayerId id = s.image(std::move(px), 64, 32);
    const char* key = "aurea.restore.dust_scratches";
    ae26_add(s, id, key);
    const FloatImage img = s.render();
    AUREA_CHECK_NEAR(aem_enc(img.v(20, 32).y), 60.0 / 255.0, 0.01);
    AUREA_CHECK_NEAR(aem_enc(img.v(100, 32).y), 190.0 / 255.0, 0.01);
    AUREA_CHECK_NEAR(aem_enc(img.v(62, 20).y), 60.0 / 255.0, 0.01);
    AUREA_CHECK_NEAR(aem_enc(img.v(65, 20).y), 190.0 / 255.0, 0.01);
    aem_num(s, id, key, "threshold", 230);
    AUREA_CHECK(aem_enc(s.render().v(20, 32).y) > 0.98f);
}

// Ondas: o anel anda com a expansão; nada antes da primeira onda.
AUREA_TEST(AeFxMore, RadioWavesExpandWithTime) {
    AUREA_REQUIRE_GPU();
    Scene s(256, 256);
    const LayerId id = s.image(uniform_image(256, 256, 0, 0, 0), 128, 128);
    const char* key = "aurea.generate.radio_waves";
    ae26_add(s, id, key);
    aem_num(s, id, key, "frequency", 0.1f);
    aem_num(s, id, key, "expansion", 90);
    aem_num(s, id, key, "end_width", 6);
    const auto radius = [&](i64 f) {
        const FloatImage a = s.render(FrameIndex{f});
        f32 best = 0; u32 at = 0;
        for (u32 x = 128; x < 256; ++x) { const Vec4 v = a.v(x, 128); const f32 e = v.x + v.y + v.z; if (e > best) { best = e; at = x - 128; } }
        return at;
    };
    const u32 r1 = radius(15), r2 = radius(30);
    std::printf("    ondas: raio %u em 0,5 s e %u em 1 s\n", r1, r2);
    AUREA_CHECK(r1 > 10 && r2 > r1 + r1 / 2 && r2 < 2 * r1 + 12);
}

// Contornos: a luz corre em volta do quadrado e não no meio dele.
AUREA_TEST(AeFxMore, ContourLightsTraceTheEdgeAndRotate) {
    AUREA_REQUIRE_GPU();
    Scene s(160, 160);
    ImagePixels px = uniform_image(160, 160, 0, 0, 0);
    for (u32 y = 40; y < 120; ++y) for (u32 x = 40; x < 120; ++x) for (int k = 0; k < 3; ++k) px.rgba[(static_cast<usize>(y) * 160 + x) * 4 + k] = 255;
    const LayerId id = s.image(std::move(px), 80, 80);
    const FloatImage plain = s.render();
    const char* key = "aurea.light.contour_lights";
    ae26_add(s, id, key);
    aem_num(s, id, key, "segments", 1);
    aem_num(s, id, key, "length", 50);
    aem_num(s, id, key, "start_opacity", 100);
    aem_num(s, id, key, "mid_opacity", 100);
    const auto edge = [&](const FloatImage& a) {
        u32 hit = 0, all = 0;
        for (u32 k = 44; k < 116; k += 4) for (const auto& [x, y] : {std::pair<u32, u32>{k, 38}, {k, 121}, {38, k}, {121, k}}) {
            ++all; hit += a.v(x, y).x > 0.1f ? 1u : 0u;
        }
        return static_cast<f32>(hit) / static_cast<f32>(all);
    };
    const FloatImage a = s.render();
    aem_num(s, id, key, "rotation", 180);
    const FloatImage b = s.render();
    aem_num(s, id, key, "length", 100);
    const FloatImage full = s.render();
    std::printf("    contorno: cobertura 50%% %.2f, girado %.2f, inteiro %.2f\n", edge(a), edge(b), edge(full));
    AUREA_CHECK_NEAR(edge(a), 0.5, 0.12);
    AUREA_CHECK_NEAR(edge(b), 0.5, 0.12);
    AUREA_CHECK(edge(full) > 0.97f);
    AUREA_CHECK(changed_pixels(a, b) > 300u);
    AUREA_CHECK(std::fabs(a.v(80, 80).y - plain.v(80, 80).y) < 0.01f);
    AUREA_CHECK(a.v(10, 10).x < 0.01f);
}

// Rabisco: desenha só dentro da forma, e o fim em 0% não desenha nada.
AUREA_TEST(AeFxMore, ScribbleFillsTheShape) {
    AUREA_REQUIRE_GPU();
    Scene s(160, 160);
    ImagePixels px = uniform_image(160, 160, 40, 40, 40, 0);
    for (u32 y = 40; y < 120; ++y) for (u32 x = 40; x < 120; ++x) px.rgba[(static_cast<usize>(y) * 160 + x) * 4 + 3] = 255;
    const LayerId id = s.image(std::move(px), 80, 80);
    const char* key = "aurea.generate.scribble";
    ae26_add(s, id, key);
    aem_num(s, id, key, "path_overlap_variation", 0);
    const FloatImage img = s.render();
    u32 in = 0, outside = 0;
    for (u32 y = 0; y < 160; ++y) for (u32 x = 0; x < 160; ++x) {
        if (img.v(x, y).y < 0.5f) continue;
        (x >= 36 && x < 124 && y >= 36 && y < 124 ? in : outside)++;
    }
    std::printf("    rabisco: %u px dentro, %u fora\n", in, outside);
    AUREA_CHECK(in > 1200u && in < 5600u && outside == 0u);
    AUREA_CHECK(changed_pixels(img, s.render(FrameIndex{11})) > 200u);      // treme
    aem_num(s, id, key, "end", 0);
    AUREA_CHECK(s.render().v(80, 80).y < 0.1f);
}

// Escrever: o traço segue a posição animada e some na cauda.
AUREA_TEST(AeFxMore, WriteOnFollowsTheAnimatedBrush) {
    AUREA_REQUIRE_GPU();
    Scene s(200, 80);
    const LayerId id = s.image(uniform_image(200, 80, 0, 0, 0), 100, 40);
    const char* key = "aurea.generate.write_on";
    ae26_add(s, id, key);
    Layer* l = s.comp->layer(id);
    const u32 pos = ae26_param(key, "brush_position");
    Track& tx = l->tracks.get_or_create(TrackProperty::EffectParam, l->effects[0].id, param_track_key(pos, 0));
    (void)tx.set(FrameIndex{0}, 0.1f, Interpolation::Linear);
    (void)tx.set(FrameIndex{30}, 0.9f, Interpolation::Linear);
    Track& ty = l->tracks.get_or_create(TrackProperty::EffectParam, l->effects[0].id, param_track_key(pos, 1));
    (void)ty.set(FrameIndex{0}, 0.5f, Interpolation::Linear);
    const FloatImage half = s.render(FrameIndex{15});
    AUREA_CHECK(half.v(40, 40).y > 0.9f && half.v(95, 40).y > 0.9f);
    AUREA_CHECK(half.v(140, 40).y < 0.05f && half.v(60, 60).y < 0.05f);
    const FloatImage done = s.render(FrameIndex{40});
    for (u32 x = 24; x < 178; x += 6) AUREA_CHECK_MSG(done.v(x, 40).y > 0.9f, "traço com buraco");
    aem_num(s, id, key, "stroke_length", 0.2f);
    const FloatImage tail = s.render(FrameIndex{30});
    AUREA_CHECK(tail.v(60, 40).y < 0.05f && tail.v(170, 40).y > 0.9f);
}

// Traço: a máscara vira linha; início e fim cortam o comprimento.
AUREA_TEST(AeFxMore, PathStrokeDrawsTheMaskBetweenStartAndEnd) {
    AUREA_REQUIRE_GPU();
    Scene s(200, 200);
    const LayerId id = s.image(uniform_image(200, 200, 0, 0, 0), 100, 100);
    s.comp->layer(id)->masks.push_back(aem_rect_mask(1, 40, 40, 160, 160));
    const char* key = "aurea.generate.path_stroke";
    ae26_add(s, id, key);
    const FloatImage all = s.render();
    for (const auto& [x, y] : {std::pair<u32, u32>{100, 40}, {160, 100}, {100, 160}, {40, 100}}) AUREA_CHECK_MSG(all.v(x, y).y > 0.9f, "lado sem traço");
    AUREA_CHECK(all.v(100, 100).y < 0.01f);
    aem_num(s, id, key, "end", 50);
    const FloatImage half = s.render();
    AUREA_CHECK(half.v(100, 40).y > 0.9f && half.v(160, 100).y > 0.9f);
    AUREA_CHECK(half.v(100, 160).y < 0.05f && half.v(40, 100).y < 0.05f);
}

// Fluxo: desloca, é o mesmo no mesmo instante e anda com a velocidade.
AUREA_TEST(AeFxMore, CurlFlowIsDeterministicAndMoves) {
    AUREA_REQUIRE_GPU();
    Scene s(160, 160);
    const LayerId id = s.image(reference_image(160, 160), 80, 80);
    const FloatImage plain = s.render();
    const char* key = "aurea.distort.curl_flow";
    ae26_add(s, id, key);
    aem_num(s, id, key, "turbulence_speed", 120);
    const FloatImage a = s.render(FrameIndex{4}), again = s.render(FrameIndex{4}), later = s.render(FrameIndex{24});
    AUREA_CHECK(changed_pixels(a, plain) > 160u * 160u / 3u);
    AUREA_CHECK(image_diff(a, again) < 1e-5f);
    AUREA_CHECK(changed_pixels(a, later) > 800u);
}

// Área livre das redes (output.frag, bits 3-4 das guias): fora dela a imagem
// escurece, dentro fica igual, e o quadro final (exportação) nunca a mostra.
AUREA_TEST(AeFxMore, SocialZoneShadesOnlyOutsideTheFreeArea) {
    AUREA_REQUIRE_GPU();
    Scene s(270, 480);
    s.image(uniform_image(270, 480, 128, 128, 128), 135, 240);
    RenderSettings rs;
    rs.dither = false;
    const DisplayImage plain = render_display(s, 270, 480, SurfaceRotation::None, rs);
    if (plain.rgba.empty()) return;
    const auto at = [](const DisplayImage& i, u32 x, u32 y) { return static_cast<int>(i.rgba[(static_cast<usize>(y) * i.width + x) * 4]); };
    // Margens (esquerda, topo, direita, base) em px de 1080 × 1920; aqui, um quarto delas.
    const f32 margins[3][4] = {{40, 220, 150, 440}, {65, 269, 65, 672}, {48, 288, 192, 672}};
    for (u32 zone = 1; zone <= 3; ++zone) {
        rs.previewGuides = zone << 3;
        const DisplayImage img = render_display(s, 270, 480, SurfaceRotation::None, rs);
        if (img.rgba.empty()) return;
        const f32* m = margins[zone - 1];
        const u32 left = static_cast<u32>(m[0] / 4), top = static_cast<u32>(m[1] / 4), right = 270 - static_cast<u32>(m[2] / 4),
                  bottom = 480 - static_cast<u32>(m[3] / 4);
        AUREA_CHECK_EQ(at(img, 135, 240), at(plain, 135, 240));
        AUREA_CHECK_EQ(at(img, left + 5, top + 5), at(plain, left + 5, top + 5));
        AUREA_CHECK_EQ(at(img, right - 5, bottom - 5), at(plain, right - 5, bottom - 5));
        AUREA_CHECK(at(img, 135, top - 5) < at(plain, 135, top - 5) - 30);
        AUREA_CHECK(at(img, 135, bottom + 5) < at(plain, 135, bottom + 5) - 30);
        AUREA_CHECK(at(img, left - 5, 240) < at(plain, left - 5, 240) - 30);
        AUREA_CHECK(at(img, right + 5, 240) < at(plain, right + 5, 240) - 30);
        rs.finalQuality = true;
        const DisplayImage last = render_display(s, 270, 480, SurfaceRotation::None, rs);
        rs.finalQuality = false;
        if (!last.rgba.empty()) AUREA_CHECK_EQ(at(last, 135, top - 5), at(plain, 135, top - 5));
    }
}

// Para olhar: a miniatura do catálogo e um quadro 640 × 360 de cada efeito
// (só com AUREA_AEMORE_IMAGES=<pasta>, com a barra no fim).
AUREA_TEST(AeFxMore, WritesReviewImages) {
    AUREA_REQUIRE_GPU();
    const char* dir = std::getenv("AUREA_AEMORE_IMAGES");
    if (!dir || !*dir) return;
    Gpu& g = gpu();
    const auto file = [&](const char* key, const char* suffix) { return std::string(dir) + (std::strrchr(key, '.') + 1) + suffix; };
    std::vector<const char*> keys(std::begin(kAeMoreKeys), std::end(kAeMoreKeys));
    keys.push_back("aurea.audio.voice_changer");
    keys.push_back("aurea.audio.leveler");
    for (const char* key : keys) {
        Image8 thumb;
        thumb.width = 192;
        thumb.height = 120;
        const bool sound = std::strncmp(key, "aurea.audio.", 12) == 0;
        if (g.renderer.render_effect_preview(g.effects, effect_type_id(key), 192, 120, thumb.rgba).ok())
            AUREA_CHECK(write_png(file(key, "_mini.png"), thumb));
        else AUREA_CHECK_MSG(sound, key);
        if (sound) continue;
        Scene s(640, 360);
        s.solid(640, 360, Vec4{0.03f, 0.03f, 0.05f, 1.0f}, 320, 180);
        const LayerId id = s.image(reference_image(480, 270), 320, 180);
        s.comp->layer(id)->masks.push_back(aem_rect_mask(1, 60, 40, 420, 230));
        EffectInstance& fx = ae26_add(s, id, key);
        std::vector<ParamValue> v;
        for (const auto& p : fx.params) v.push_back(p.constant);
        if (g.effects.find(fx.type)->demo_values(fx, v))
            for (usize i = 0; i < v.size(); ++i) fx.params[i].constant = v[i];
        AUREA_CHECK(write_png(file(key, ".png"), s.render(FrameIndex{36}).encoded()));
    }
    Scene s(270, 480);
    s.image(reference_image(270, 480), 135, 240);
    RenderSettings rs;
    rs.dither = false;
    for (u32 zone = 1; zone <= 3; ++zone) {
        rs.previewGuides = zone << 3;
        const DisplayImage d = render_display(s, 540, 960, SurfaceRotation::None, rs);
        Image8 out;
        out.width = d.width;
        out.height = d.height;
        out.rgba = d.rgba;
        AUREA_CHECK(write_png(std::string(dir) + "area_livre_" + std::to_string(zone) + ".png", out));
    }
}
