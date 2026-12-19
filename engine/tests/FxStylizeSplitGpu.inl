// Família "estilizar" (shaders/effects/stylize/*.frag): um corpo comum (effects/fx115_stylize.glsl) compilado uma vez por
// efeito, só com o código dele. Na GPU Mali o shader único (75 mil instruções, 435 laços) levava segundos e centenas de MB
// para compilar com o renderMutex_ preso (Wipe Clock, 1.2.x).
namespace fx_stylize_split_test {

bool in_family(const Effect& fx, std::vector<PipelineKey>* keys = nullptr) {
    std::vector<PipelineKey> all;
    fx.pipelines(all, SurfaceFormat::RGBA16F);
    bool any = false;
    for (const PipelineKey& k : all)
        if (k.fragment != ShaderId::Count && static_cast<u32>(k.fragment) < kShaderCount
            && std::string_view(kShaderNames[static_cast<u32>(k.fragment)]).find("stylize") != std::string_view::npos) {
            any = true;
            if (keys) keys->push_back(k);
        }
    return any;
}

/// Parâmetros da variante `v`: 0 = padrão, 1 = demonstração, as outras varrem todas as escolhas e sorteiam os números.
void fill(EffectInstance& e, const Effect& fx, const ParameterRegistry& params, u32 v, LayerId other) {
    u64 seed = fx.type_id() * 0x9E3779B97F4A7C15ull + v * 0xD1B54A32D192ED03ull + 1;
    const auto rnd = [&]() { seed ^= seed >> 12; seed ^= seed << 25; seed ^= seed >> 27; return static_cast<f32>((seed * 0x2545F4914F6CDD1Dull) >> 40) / 16777216.0f; };
    if (v == 1) {
        std::vector<ParamValue> values(params.count());
        for (u32 p = 0; p < params.count(); ++p) values[p] = e.params[p].constant;
        if (fx.demo_values(e, values)) for (u32 p = 0; p < params.count(); ++p) e.params[p].constant = values[p];
    }
    for (u32 p = 0; p < params.count(); ++p) {
        const ParamSpec& s = params.at(p);
        ParamValue& out = e.params[p].constant;
        if (s.type == ParamType::LayerReference) { if (v & 1u) out.ref = other.pack(); continue; }
        if (v < 2) continue;
        const std::string_view id = s.id;
        const f32 r = rnd();
        // Cada controle fica no padrão numa parte das variantes, para as combinações não saírem todas extremas.
        const bool keep = rnd() < 0.35f;
        switch (s.type) {
        case ParamType::Float:
        case ParamType::Int:
            if (id.find("percent") != std::string_view::npos) out = ParamValue::scalar(4.0f + 92.0f * r);
            else if (!keep) out = ParamValue::scalar(s.minValue + (s.maxValue - s.minValue) * r * r);
            break;
        case ParamType::Angle: if (!keep) out = ParamValue::scalar(360.0f * r - 180.0f); break;
        case ParamType::Bool: if (id != "auto_transition") out = ParamValue::boolean(((v >> (p % 4u)) & 1u) != 0); break;
        case ParamType::Enum: out = ParamValue::scalar(static_cast<f32>((v + (p % 3u) * (v / std::max(s.enumCount, 1u))) % std::max(s.enumCount, 1u))); break;
        case ParamType::Point2D: if (!keep) out = ParamValue::vec2(0.2f + 0.6f * r, 0.2f + 0.6f * rnd()); break;
        case ParamType::Color: if (!keep) out = ParamValue::color(r, rnd(), rnd(), 1.0f); break;
        default: break;
        }
    }
}
u32 variants(const ParameterRegistry& params) {
    u32 n = 14;
    for (u32 p = 0; p < params.count(); ++p) if (params.at(p).type == ParamType::Enum) n = std::max(n, 2 + params.at(p).enumCount);
    return n;
}

} // namespace fx_stylize_split_test

// Com AUREA_STYLIZE_DUMP=<arquivo>: grava cada quadro (RGBA em meia precisão, sem arredondar) de todas as variantes de todos
// os efeitos da família. Dois arquivos, de antes e depois de mexer nos shaders, têm de sair iguais.
AUREA_TEST(FxStylizeSplitGpu, DrawsEveryVariantWithTheDeclaredShaders) {
    if (!gpu().ok) return;
    using namespace fx_stylize_split_test;
    const char* dumpPath = std::getenv("AUREA_STYLIZE_DUMP");
    std::FILE* dump = dumpPath ? std::fopen(dumpPath, "wb") : nullptr;
    AUREA_CHECK(!dumpPath || dump);
    ShaderLibrary& lib = gpu().renderer.shaders();
    u32 effects = 0, frames = 0;
    for (u32 i = 0; i < gpu().effects.count(); ++i) {
        const Effect& fx = gpu().effects.at(i);
        std::vector<PipelineKey> own;
        if (gpu().effects.retired_at(i) || !in_family(fx, &own)) continue;
        const ParameterRegistry& params = gpu().effects.params_at(i);
        const std::string key = fx.info().key;
        const bool temporal = key.rfind("aurea.time.", 0) == 0;
        Scene scene(320, 180, 30.0);
        scene.comp->set_transparent_background(true);
        ImagePixels swapped = fx115_test::fixture();
        for (usize k = 0; k + 3 < swapped.rgba.size(); k += 4) std::swap(swapped.rgba[k], swapped.rgba[k + 2]);
        const LayerId other = scene.image(swapped, 160.0f, 90.0f);
        scene.comp->layer(other)->visible = false;
        LayerId layers[2];
        if (temporal) {
            SyntheticConfig source;
            source.width = 320, source.height = 180, source.pattern = SyntheticPattern::MovingSquare;
            layers[0] = layers[1] = scene.video(source, 160.0f, 90.0f);
        } else {
            layers[0] = scene.image(fx115_test::fixture(), 160.0f, 90.0f);
            layers[1] = scene.image(fx115_test::disc(), 160.0f, 90.0f); // recorte com alfa
        }
        std::vector<PipelineKey> declared;
        fx.pipelines(declared, SurfaceFormat::RGBA16F);
        for (const PipelineKey& k : declared) AUREA_CHECK_MSG(lib.pipeline(k).ok(), key.c_str());
        // Nenhum shader da família nasce no meio do quadro: o efeito declara todos os que usa.
        std::vector<bool> had(kShaderCount);
        for (u32 s = 0; s < kShaderCount; ++s) had[s] = lib.has_pipeline(PipelineKey::fullscreen(static_cast<ShaderId>(s), SurfaceFormat::RGBA16F));
        for (u32 v = 0, n = variants(params); v < n; ++v) {
            const LayerId layer = layers[(v / 2u) & 1u];
            for (const LayerId l : layers) { scene.comp->layer(l)->effects.clear(); scene.comp->layer(l)->visible = l == layer; }
            fill(scene.add_effect(layer, fx.info().key), fx, params, v, other);
            const FrameIndex t{static_cast<i64>(20 + (v * 7u) % 60u)};
            const FloatImage image = temporal ? render_with_temporal_neighbors(scene, t, true) : scene.render(t, 1, true);
            AUREA_CHECK_MSG(all_finite(image), key.c_str());
            ++frames;
            if (!dump) continue;
            std::vector<u16> half(image.px.size());
            for (usize k = 0; k < half.size(); ++k) half[k] = scene3d::float_to_half(image.px[k]);
            char name[96] = {};
            std::snprintf(name, sizeof(name), "%s#%u", key.c_str(), v);
            AUREA_CHECK(std::fwrite(name, 1, sizeof(name), dump) == sizeof(name)
                        && std::fwrite(half.data(), sizeof(u16), half.size(), dump) == half.size());
        }
        for (u32 s = 0; s < kShaderCount; ++s)
            if (!had[s] && std::string_view(kShaderNames[s]).find("stylize") != std::string_view::npos)
                AUREA_CHECK_MSG(!lib.has_pipeline(PipelineKey::fullscreen(static_cast<ShaderId>(s), SurfaceFormat::RGBA16F)), key.c_str());
        ++effects;
    }
    if (dump) std::fclose(dump);
    std::printf("\n      %u efeitos, %u quadros\n      ", effects, frames);
    AUREA_CHECK(effects > 100);
}

// O compilador da Mali trava a thread de desenho com shader grande: cada efeito leva só o seu código, e todo efeito da
// família tem o seu shader (ShaderId::Count = tipo novo sem linha na tabela).
AUREA_TEST(FxStylizeSplitGpu, KeepsEveryShaderSmall) {
    if (!gpu().ok) return;
    constexpr usize kMaxBytes = 96u * 1024u; // o shader único tinha 1 368 156; o maior de hoje tem menos de 70 mil
    for (u32 s = 0; s < kShaderCount; ++s)
        if (std::string_view(kShaderNames[s]).find("stylize") != std::string_view::npos)
            AUREA_CHECK_MSG(shader_blob(static_cast<ShaderId>(s)).bytes < kMaxBytes, kShaderNames[s]);
    for (u32 i = 0; i < gpu().effects.count(); ++i) {
        std::vector<PipelineKey> keys;
        gpu().effects.at(i).pipelines(keys, SurfaceFormat::RGBA16F);
        for (const PipelineKey& k : keys)
            AUREA_CHECK_MSG(k.compute != ShaderId::Count || k.fragment != ShaderId::Count, gpu().effects.at(i).info().key);
    }
}
