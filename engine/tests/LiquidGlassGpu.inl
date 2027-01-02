// Liquid Glass (aurea.stylize.liquid_lens): a peça de vidro sobre a camada de
// ajuste, sobre foto, texto e forma; junção, máscara, animação e tons.
namespace liquidglass {

constexpr const char* kKey = "aurea.stylize.liquid_lens";

inline ParamValue& value(EffectInstance& e, const char* id) { return e.params[gpu().effects.params(e.type)->find(id)].constant; }

inline LayerId adjustment(Scene& s) {
    const LayerId id = s.solid(static_cast<f32>(s.comp->width()), static_cast<f32>(s.comp->height()), Vec4{1, 0, 1, 1},
                               s.comp->width() * 0.5f, s.comp->height() * 0.5f);
    s.comp->layer(id)->adjustment = true;
    return id;
}

/// Listras diagonais coloridas: a refração aparece em qualquer direção.
inline ImagePixels stripes(u32 w, u32 h, u8 lo = 20, u8 hi = 235) {
    ImagePixels im = uniform_image(w, h, 0, 0, 0);
    for (u32 y = 0; y < h; ++y) for (u32 x = 0; x < w; ++x) {
        const u32 k = ((x + y / 2) / 9) % 3;
        u8* p = &im.rgba[(static_cast<usize>(y) * w + x) * 4];
        p[0] = k == 0 ? hi : lo; p[1] = k == 1 ? hi : lo; p[2] = k == 2 ? hi : lo; p[3] = 255;
    }
    return im;
}

inline f32 change(const FloatImage& a, const FloatImage& b, u32 x, u32 y) {
    f32 d = 0;
    for (int c = 0; c < 3; ++c) d = std::max(d, std::fabs(a.at(x, y)[c] - b.at(x, y)[c]));
    return d;
}
inline u32 changed(const FloatImage& a, const FloatImage& b, f32 limit = 0.02f) {
    u32 n = 0;
    for (u32 y = 0; y < a.height; ++y) for (u32 x = 0; x < a.width; ++x) n += change(a, b, x, y) > limit;
    return n;
}
inline u32 invalid(const FloatImage& im) {
    u32 n = 0;
    for (usize i = 0; i < im.px.size(); i += 4) {
        const f32 a = im.px[i + 3];
        n += !std::isfinite(a) || a < -0.001f || a > 1.001f;
        for (u32 c = 0; c < 3; ++c) n += !std::isfinite(im.px[i + c]) || im.px[i + c] < -0.001f || im.px[i + c] > a + 0.01f;
    }
    return n;
}
inline bool load(const std::string& path, ImagePixels& out) {
    std::FILE* f = std::fopen(path.c_str(), "rb");
    if (!f) return false;
    std::vector<u8> bytes;
    u8 buf[65536];
    for (usize n; (n = std::fread(buf, 1, sizeof(buf), f)) > 0;) bytes.insert(bytes.end(), buf, buf + n);
    std::fclose(f);
    int w = 0, h = 0, c = 0;
    u8* px = stbi_load_from_memory(bytes.data(), static_cast<int>(bytes.size()), &w, &h, &c, 4);
    if (!px) return false;
    out.width = static_cast<u32>(w); out.height = static_cast<u32>(h);
    out.rgba.assign(px, px + static_cast<usize>(w) * h * 4);
    stbi_image_free(px);
    return true;
}

} // namespace liquidglass

AUREA_TEST(LiquidGlassGpu, AdjustmentBendsEverythingBelowAndKeepsTheRest) {
    AUREA_REQUIRE_GPU();
    using namespace liquidglass;
    Scene s(320, 180);
    (void)s.image(stripes(320, 180), 160, 90);
    (void)s.solid(60, 60, Vec4{1, 1, 1, 1}, 160, 90);   // uma forma por cima da foto: o vidro pega as duas
    const FloatImage plain = s.render();
    const LayerId adj = adjustment(s);
    EffectInstance& fx = s.add_effect(adj, kKey);
    value(fx, "shadow").v[0] = 0;
    const FloatImage glass = s.render();
    AUREA_CHECK_EQ(invalid(glass), 0u);
    // Cápsula no centro: 74 % x 24 % do lado menor = 133 x 43 px.
    AUREA_CHECK(change(plain, glass, 160, 90) > 0.01f || change(plain, glass, 110, 90) > 0.01f);
    u32 outside = 0, edge = 0;
    for (u32 y = 0; y < 180; ++y) for (u32 x = 0; x < 320; ++x) {
        const bool in = std::fabs(x + 0.5f - 160) < 69 && std::fabs(y + 0.5f - 90) < 24;
        if (!in) outside += change(plain, glass, x, y) > 0.001f;
    }
    for (u32 x = 110; x < 210; ++x) edge += change(plain, glass, x, 70) > 0.02f;
    AUREA_CHECK_EQ(outside, 0u);
    AUREA_CHECK(edge > 80u);
    // Sombra ligada: passa da peça, e só perto dela.
    value(s.comp->layer(adj)->effects[0], "shadow").v[0] = 100;
    const FloatImage shaded = s.render();
    AUREA_CHECK(change(plain, shaded, 90, 114) > 0.002f || change(plain, shaded, 160, 115) > 0.002f);
    AUREA_CHECK_NEAR(change(plain, shaded, 8, 8), 0.0f, 0.001f);
    value(s.comp->layer(adj)->effects[0], "mix").v[0] = 0;
    AUREA_CHECK_EQ(changed(plain, s.render(), 0.0001f), 0u);
}

AUREA_TEST(LiquidGlassGpu, TheEdgeMirrorsAndTheCenterStaysInPlace) {
    AUREA_REQUIRE_GPU();
    using namespace liquidglass;
    // Uma linha vermelha logo depois da borda de cima: no miolo ela fica no
    // lugar e reaparece espelhada perto da borda.
    ImagePixels im = uniform_image(400, 400, 30, 30, 30);
    for (u32 y = 179; y < 184; ++y) for (u32 x = 0; x < 400; ++x) im.rgba[(y * 400 + x) * 4] = 255;
    Scene s(400, 400);
    (void)s.image(std::move(im), 200, 200);
    EffectInstance& fx = s.add_effect(adjustment(s), kKey);
    value(fx, "shape").v[0] = 2;
    value(fx, "corner").v[0] = 30;
    value(fx, "width").v[0] = 70;
    value(fx, "height").v[0] = 20;       // borda de cima em y = 160
    value(fx, "edge").v[0] = 5;          // 20 px
    value(fx, "blur").v[0] = 0;
    value(fx, "adapt").v[0] = 0;
    value(fx, "rim").v[0] = 0;
    value(fx, "dispersion").v[0] = 0;
    const FloatImage g = s.render();
    f32 mirrored = 0;
    for (u32 y = 161; y < 172; ++y) mirrored = std::max(mirrored, g.v(200, y).x - g.v(200, y).y);
    AUREA_CHECK(mirrored > 0.2f);
    AUREA_CHECK(g.v(200, 182).x - g.v(200, 182).y > 0.5f);
    value(fx, "strength").v[0] = 0;
    const FloatImage flat = s.render();
    f32 straight = 0;
    for (u32 y = 161; y < 172; ++y) straight = std::max(straight, flat.v(200, y).x - flat.v(200, y).y);
    AUREA_CHECK_NEAR(straight, 0.0f, 0.02f);
}

AUREA_TEST(LiquidGlassGpu, FormsJoinLikeDrops) {
    AUREA_REQUIRE_GPU();
    using namespace liquidglass;
    Scene s(360, 200);
    (void)s.image(stripes(360, 200), 180, 100);
    const FloatImage plain = s.render();
    EffectInstance& fx = s.add_effect(adjustment(s), kKey);
    value(fx, "shadow").v[0] = 0;
    value(fx, "width").v[0] = 60; value(fx, "height").v[0] = 40;
    u32 area[5]{};
    for (u32 form : {1u, 2u, 3u}) {
        value(fx, "shape").v[0] = static_cast<f32>(form);
        const FloatImage g = s.render();
        AUREA_CHECK_EQ(invalid(g), 0u);
        area[form] = changed(plain, g, 0.004f);
    }
    AUREA_CHECK(area[2] > area[1] && area[1] > 6000u && area[3] > 4000u);
    // Dois círculos com 12 px de vão: separados sem junção, ponte com ela.
    value(fx, "shape").v[0] = 3;
    value(fx, "width").v[0] = 40; value(fx, "height").v[0] = 40;
    value(fx, "center").v[0] = (180 - 46) / 360.0f;
    value(fx, "join") = ParamValue::boolean(true);
    value(fx, "center_b").v[0] = (180 + 46) / 360.0f; value(fx, "center_b").v[1] = 0.5f;
    value(fx, "width_b").v[0] = 40; value(fx, "height_b").v[0] = 40;
    value(fx, "merge").v[0] = 0;
    const FloatImage apart = s.render();
    f32 gap = 0;
    for (u32 x = 177; x < 184; ++x) gap = std::max(gap, change(plain, apart, x, 100));
    AUREA_CHECK_NEAR(gap, 0.0f, 0.002f);
    value(fx, "merge").v[0] = 100;
    const FloatImage joined = s.render();
    f32 bridge = 0;
    for (u32 x = 177; x < 184; ++x) bridge = std::max(bridge, change(plain, joined, x, 100));
    AUREA_CHECK(bridge > 0.02f);
    AUREA_CHECK_EQ(invalid(joined), 0u);
}

AUREA_TEST(LiquidGlassGpu, MaskTextAndShapeBecomeTheGlass) {
    AUREA_REQUIRE_GPU();
    using namespace liquidglass;
    // Máscara da camada de ajuste: duas caixas com um vão de 8 px.
    {
        Scene s(320, 200);
        (void)s.image(stripes(320, 200), 160, 100);
        const FloatImage plain = s.render();
        const LayerId adj = adjustment(s);
        EffectInstance& fx = s.add_effect(adj, kKey);
        value(fx, "shadow").v[0] = 0;
        Mask a = aem_rect_mask(1, 30, 30, 120, 90), b = aem_rect_mask(2, 128, 30, 220, 90);
        a.operation = b.operation = MaskOperation::Add;
        s.comp->layer(adj)->masks = {a, b};
        const FloatImage g = s.render();
        AUREA_CHECK_EQ(invalid(g), 0u);
        AUREA_CHECK(change(plain, g, 60, 33) > 0.01f && change(plain, g, 200, 60) + change(plain, g, 190, 50) > 0.01f);
        AUREA_CHECK_NEAR(change(plain, g, 160, 150), 0.0f, 0.001f);   // o centro do efeito não vale
        AUREA_CHECK_NEAR(change(plain, g, 124, 60), 0.0f, 0.01f);      // o vão
        value(s.comp->layer(adj)->effects[0], "join") = ParamValue::boolean(true);
        value(s.comp->layer(adj)->effects[0], "merge").v[0] = 100;
        const FloatImage joined = s.render();
        AUREA_CHECK(change(plain, joined, 124, 60) > 0.01f || change(plain, joined, 124, 50) > 0.01f);
        AUREA_CHECK_NEAR(change(plain, joined, 160, 150), 0.0f, 0.001f);
        // Com outro efeito junto, a máscara continua limitando o outro.
        EffectInstance& blur = s.add_effect(adj, effect_keys::kGaussianBlur);
        blur.params[0].constant.v[0] = 12;
        AUREA_CHECK_NEAR(change(plain, s.render(), 160, 150), 0.0f, 0.001f);
    }
    // Forma e texto: a cor da camada some e o fundo aparece dentro dela.
    for (int kind = 0; kind < 2; ++kind) {
        Scene s(320, 200);
        (void)s.image(stripes(320, 200), 160, 100);
        const FloatImage plain = s.render();
        LayerId id;
        if (kind == 0) id = s.solid(120, 70, Vec4{1, 0, 1, 1}, 200, 100);
        else {
            id = s.comp->add_layer(LayerKind::Text, "vidro");
            Layer* l = s.comp->layer(id);
            l->text.content = "OI";
            l->text.size = 110;
            l->transform.position = Vec3{160, 100, 0};
        }
        const FloatImage solid = s.render();
        EffectInstance& fx = s.add_effect(id, kKey);
        value(fx, "shadow").v[0] = 0;
        const FloatImage g = s.render();
        AUREA_CHECK_EQ(invalid(g), 0u);
        u32 covered = 0, glassed = 0, leaked = 0;
        for (u32 y = 0; y < 200; ++y) for (u32 x = 0; x < 320; ++x) {
            const bool in = change(plain, solid, x, y) > 0.004f;
            covered += in;
            glassed += in && change(plain, g, x, y) > 0.004f;
            leaked += !in && change(plain, g, x, y) > 0.02f;
        }
        std::printf("\n    %s: coberto %u, vidro %u, fora %u", kind ? "texto" : "forma", covered, glassed, leaked);
        AUREA_CHECK(covered > 1000u && glassed > covered * 7 / 10 && leaked < covered / 50);
        if (kind == 0) AUREA_CHECK(g.v(200, 100).y > 0.01f || g.v(206, 100).y > 0.01f);   // não é o magenta da camada
        value(fx, "mix").v[0] = 0;   // sem efeito a camada volta inteira
        AUREA_CHECK_EQ(changed(solid, s.render(), 0.001f), 0u);
    }
}

AUREA_TEST(LiquidGlassGpu, ToneFollowsTheBackdropWithoutClipping) {
    AUREA_REQUIRE_GPU();
    using namespace liquidglass;
    f32 last = -1;
    for (u8 level : {u8{0}, u8{60}, u8{128}, u8{190}, u8{235}}) {
        Scene s(240, 240);
        (void)s.image(uniform_image(240, 240, level, level, level), 120, 120);
        EffectInstance& fx = s.add_effect(adjustment(s), kKey);
        value(fx, "height").v[0] = 60;
        const Vec4 c = s.render().v(120, 120);
        const f32 code = srgb_encode(c.x) * 255.0f;
        std::printf("\n    fundo %3u -> vidro %.1f", level, code);
        if (level == 0) AUREA_CHECK(code > 4.0f);                         // sobre preto o vidro ainda aparece
        if (level == 235) AUREA_CHECK(code > 236.0f && code < 253.0f);    // claro sobre claro, sem estourar
        AUREA_CHECK(code > last);
        last = code;
        AUREA_CHECK_EQ(invalid(s.render()), 0u);
    }
}

AUREA_TEST(LiquidGlassGpu, KeyframesStretchAndEveryDensityAgrees) {
    AUREA_REQUIRE_GPU();
    using namespace liquidglass;
    Scene s(640, 360);
    SyntheticConfig video;
    video.width = 640; video.height = 360; video.frameCount = 60;
    (void)s.video(video, 320, 180);
    const LayerId adj = adjustment(s);
    EffectInstance& fx = s.add_effect(adj, kKey);
    Layer* l = s.comp->layer(adj);
    const u32 width = gpu().effects.params(fx.type)->find("width"), center = gpu().effects.params(fx.type)->find("center");
    Track& w = l->tracks.get_or_create(TrackProperty::EffectParam, l->effects[0].id, param_track_key(width, 0));
    (void)w.set(FrameIndex{0}, 24.0f); (void)w.set(FrameIndex{30}, 110.0f);
    Track& x = l->tracks.get_or_create(TrackProperty::EffectParam, l->effects[0].id, param_track_key(center, 0));
    (void)x.set(FrameIndex{0}, 0.2f); (void)x.set(FrameIndex{30}, 0.6f);
    const FloatImage a = s.render(FrameIndex{5}), b = s.render(FrameIndex{25}), again = s.render(FrameIndex{5});
    AUREA_CHECK_EQ(changed(a, again, 0.0001f), 0u);
    AUREA_CHECK(changed(a, b) > 2000u);
    AUREA_CHECK_EQ(invalid(a) + invalid(b), 0u);
    // A prévia em metade da resolução mostra a mesma peça que o export.
    const FloatImage half = s.render(FrameIndex{25}, 2);
    f64 sum = 0;
    for (u32 yy = 0; yy < half.height; ++yy) for (u32 xx = 0; xx < half.width; ++xx) for (int c = 0; c < 3; ++c) {
        const f32 full = 0.25f * (b.at(xx * 2, yy * 2)[c] + b.at(xx * 2 + 1, yy * 2)[c] + b.at(xx * 2, yy * 2 + 1)[c] + b.at(xx * 2 + 1, yy * 2 + 1)[c]);
        sum += std::fabs(full - half.at(xx, yy)[c]);
    }
    const f64 mean = sum / (half.width * half.height * 3.0);
    std::printf("\n    metade x cheia: %.5f", mean);
    AUREA_CHECK(mean < 0.006);
}

AUREA_TEST(LiquidGlassGpu, ExtremesStayFinite) {
    AUREA_REQUIRE_GPU();
    using namespace liquidglass;
    const ParameterRegistry& params = *gpu().effects.params(effect_type_id(kKey));
    for (int host = 0; host < 3; ++host) for (u32 k = 0; k < params.count(); ++k) for (int end = 0; end < 2; ++end) {
        const ParamSpec& spec = params.at(k);
        if (spec.type == ParamType::LayerReference) continue;
        Scene s(96, 64);
        s.comp->set_transparent_background(true);
        const LayerId photo = s.image(reference_image(64, 48), 48, 32);
        const LayerId id = host == 0 ? adjustment(s) : host == 1 ? photo : s.solid(40, 24, Vec4{1, 1, 1, 1}, 48, 32);
        EffectInstance& fx = s.add_effect(id, kKey);
        value(fx, "join") = ParamValue::boolean(k % 2 == 0);
        const f32 v = end ? spec.hardMax : spec.hardMin;
        for (f32& c : fx.params[k].constant.v) c = v;
        AUREA_CHECK_MSG(invalid(s.render()) == 0, spec.id);
    }
}

AUREA_TEST(LiquidGlassGpu, TheOldGlassStaysRegisteredAndOutOfTheCatalog) {
    AUREA_REQUIRE_GPU();
    using namespace liquidglass;
    AUREA_CHECK(gpu().effects.find(effect_type_id("aurea.distort.liquid_glass")) != nullptr);
    AUREA_CHECK(gpu().effects.find(effect_type_id(kKey)) != nullptr);
    AUREA_CHECK_EQ(gpu().effects.params(effect_type_id("aurea.distort.liquid_glass"))->count(), 13u);
}

// Folha, vídeo e comparação: AUREA_GLASS_SCRIPT aponta um arquivo com um
// quadro por linha. Termos separados por espaço:
//   bg=<png> out=<png>      o fundo (define o tamanho) e a saída
//   old | new               camada de ajuste com o efeito antigo ou o novo
//   text=<texto>:<tamanho>  camada de texto com o efeito novo
//   photo                   o efeito novo na própria foto
//   <parametro>=<v>[,<v>]   valor do último efeito
//   at=x,y                  posição da camada
//   mask=x0,y0,x1,y1        máscara retangular somada à camada
AUREA_TEST(LiquidGlassGpu, RenderScript) {
    const char* path = std::getenv("AUREA_GLASS_SCRIPT");
    if (!path || !*path) return;
    AUREA_REQUIRE_GPU();
    using namespace liquidglass;
    std::ifstream file(path);
    std::string line, loaded;
    ImagePixels background;
    while (std::getline(file, line)) {
        std::istringstream words(line);
        std::string word, out;
        std::unique_ptr<Scene> s;
        LayerId photo, current;
        while (words >> word) {
            const usize eq = word.find('=');
            const std::string key = word.substr(0, eq), val = eq == std::string::npos ? "" : word.substr(eq + 1);
            if (key == "bg") {
                if (val != loaded) { AUREA_CHECK_MSG(load(val, background), val.c_str()); loaded = val; }
                s = std::make_unique<Scene>(background.width, background.height);
                photo = s->image(background, background.width * 0.5f, background.height * 0.5f);
            } else if (key == "out") out = val;
            else if (!s) continue;
            else if (key == "old" || key == "new") {
                current = adjustment(*s);
                (void)s->add_effect(current, key == "old" ? "aurea.distort.liquid_glass" : kKey);
            } else if (key == "photo") { current = photo; (void)s->add_effect(photo, kKey); }
            else if (key == "text") {
                const usize c = val.rfind(':');
                current = s->comp->add_layer(LayerKind::Text, "vidro");
                Layer* l = s->comp->layer(current);
                l->text.content = val.substr(0, c);
                l->text.size = std::stof(val.substr(c + 1));
                l->transform.position = Vec3{s->comp->width() * 0.5f, s->comp->height() * 0.5f, 0};
                (void)s->add_effect(current, kKey);
            } else {
                f32 v[4]{};
                u32 n = 0;
                std::istringstream list(val);
                for (std::string part; n < 4 && std::getline(list, part, ',');) v[n++] = std::stof(part);
                Layer* l = s->comp->layer(current);
                if (!l) continue;
                if (key == "at") { l->transform.position = Vec3{v[0], v[1], 0}; continue; }
                if (key == "mask") {
                    Mask m = aem_rect_mask(static_cast<u32>(l->masks.size()) + 1, v[0], v[1], v[2], v[3]);
                    m.operation = MaskOperation::Add;
                    l->masks.push_back(m);
                    continue;
                }
                EffectInstance& fx = l->effects.back();
                const u32 index = gpu().effects.params(fx.type)->find(key);
                AUREA_CHECK_MSG(index != kInvalidIndex, key.c_str());
                if (index == kInvalidIndex) continue;
                for (u32 k = 0; k < n; ++k) fx.params[index].constant.v[k] = v[k];
            }
        }
        if (s && !out.empty()) AUREA_CHECK(write_png(out, s->render(FrameIndex{0}, 1, true).encoded()));
    }
}
