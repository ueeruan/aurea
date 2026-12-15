// =============================================================================
//  Oráculo do Retime óptico e do Motion Blur por vetores (1.2.0), opt-in.
//
//  AUREA_VECTOR_ORACLE=<matrix.json> (build/reference/revision-rsmb-twixtor-
//  20261214/oracle, gerado por cases.py) roda cada caso com os MESMOS clipes
//  PNG que o After Effects usa (pasta clips/ ao lado da matriz) e grava o
//  quadro do Aurea em aurea/<id>_<quadro>.png (sRGB 8 bits). compare.py mede
//  PSNR/SSIM contra a saída do AE. Sem a variável, o teste não faz nada.
//  Incluído no fim de test_gpu.cpp, depois do EnhanceTests.inl (usa enh::).
// =============================================================================
#include <map>

namespace vector_oracle_test {

struct Clip {
    u32 w = 0, h = 0, n = 0;
    std::vector<u8> luma;   // n quadros × h × w, código Y (faixa limitada)
};

/// Os PNGs (cinza, faixa cheia) viram o código Y de vídeo de faixa limitada,
/// o que o decoder entrega: o Aurea vê o mesmo cinza que o AE.
/// `<nome>.raw` (make_clips.py): os mesmos pixels dos PNGs do AE, cinza 8 bits.
bool load_clip(const std::filesystem::path& dir, const std::string& name, u32 w, u32 h, u32 frames, Clip& out) {
    std::ifstream f(dir / (name + ".raw"), std::ios::binary);
    if (!f) return false;
    std::vector<u8> gray(static_cast<usize>(frames) * w * h);
    f.read(reinterpret_cast<char*>(gray.data()), static_cast<std::streamsize>(gray.size()));
    if (static_cast<usize>(f.gcount()) != gray.size()) return false;
    out.w = w;
    out.h = h;
    out.n = frames;
    out.luma.resize(gray.size());
    for (usize i = 0; i < gray.size(); ++i) out.luma[i] = static_cast<u8>(std::lround(16.0 + gray[i] * 219.0 / 255.0));
    return true;
}

} // namespace vector_oracle_test

AUREA_TEST(Gpu, VectorOracleMatrix) {
    using namespace vector_oracle_test;
    const char* configured = std::getenv("AUREA_VECTOR_ORACLE");
    if (!configured || !*configured) return;
    AUREA_REQUIRE_GPU();
    const std::filesystem::path matrixPath(configured);
    std::ifstream matrix(matrixPath, std::ios::binary);
    AUREA_CHECK_MSG(matrix.is_open(), "could not open AUREA_VECTOR_ORACLE");
    if (!matrix) return;
    const std::string source((std::istreambuf_iterator<char>(matrix)), std::istreambuf_iterator<char>());
    json::Value root;
    std::string error;
    AUREA_CHECK_MSG(json::parse(source, root, &error) && root.is_object(), ("matriz inválida: " + error).c_str());
    const json::Value* cases = root.get("cases");
    const json::Value* frames = root.get("frames");
    if (!cases || !cases->is_array() || !frames || !frames->is_number()) return;
    const auto folder = matrixPath.parent_path();
    const auto outDir = folder / "aurea";
    std::filesystem::create_directories(outDir);
    const char* only = std::getenv("AUREA_VECTOR_ORACLE_ONLY");
    std::map<std::string, Clip> clips;
    u32 written = 0;
    for (const json::Value& c : cases->array) {
        const json::Value* id = c.get("id");
        const json::Value* effect = c.get("effect");
        const json::Value* clipName = c.get("clip");
        const json::Value* outFrames = c.get("frames");
        const json::Value* params = c.get("aurea");
        if (!id || !effect || !clipName || !outFrames || !params) continue;
        if (only && id->string.find(only) == std::string::npos) continue;
        Clip& clip = clips[clipName->string];
        const json::Value* width = root.get("width");
        const json::Value* height = root.get("height");
        if (clip.n == 0 && (!width || !height || !load_clip(folder / "clips", clipName->string, static_cast<u32>(width->number),
                                                               static_cast<u32>(height->number), static_cast<u32>(frames->number), clip))) {
            AUREA_CHECK_MSG(false, ("clipe não lido: " + clipName->string).c_str());
            continue;
        }
        const Clip* data = &clip;
        enh::FnFactory video(clip.w, clip.h, clip.n, [data](u32 x, u32 y, u32 i) {
            return data->luma[(static_cast<usize>(std::min(i, data->n - 1)) * data->h + y) * data->w + x];
        });
        Scene s(clip.w, clip.h);
        const LayerId layer = enh::add_video(s, s.comp, video, clip.w, clip.h, clip.n);
        if (Layer* l = s.comp->layer(layer)) l->end = FrameIndex{400};   // retime lento passa do fim da fonte
        s.comp->set_duration(FrameIndex{400});
        EffectInstance& fx = s.add_effect(layer, effect->string.c_str());
        const ParameterRegistry* registry = gpu().effects.params(fx.type);
        if (!registry) continue;
        for (const auto& [key, value] : params->object) {
            const u32 slot = registry->find(key);
            AUREA_CHECK_MSG(slot < registry->count(), ("parâmetro desconhecido: " + key).c_str());
            if (slot >= registry->count()) continue;
            fx.params[slot].constant = value.type == json::Value::Type::Bool ? ParamValue::boolean(value.boolean)
                                                                             : ParamValue::scalar(static_cast<f32>(value.number));
        }
        for (const json::Value& f : outFrames->array) {
            const i64 t = static_cast<i64>(f.number);
            const FloatImage img = s.render(FrameIndex{t}, 1, true);
            char name[160];
            std::snprintf(name, sizeof(name), "%s_%03lld.png", id->string.c_str(), static_cast<long long>(t));
            AUREA_CHECK(write_png((outDir / name).string(), img.encoded()));
            ++written;
        }
    }
    std::printf("    oráculo de vetores: %u quadros em %s\n", written, outDir.string().c_str());
}

// -----------------------------------------------------------------------------
//  Demonstração em vídeo real (opt-in): AUREA_VECTOR_DEMO=<pasta> com
//  clip.nv12 (ffmpeg -pix_fmt nv12 -f rawvideo) e clip.txt ("largura altura
//  quadros fps"). Grava em <pasta>/out/<variante>/NNNN.png: original, desfoque
//  por vetores (0,5 e 1,0), retime 25 % pelos vetores (Melhor) e 25 % sem
//  vetores (quadro repetido), para montar o vídeo lado a lado.
// -----------------------------------------------------------------------------
namespace vector_demo_test {

class RawDecoder final : public VideoDecoderBackend {
public:
    RawDecoder(const std::vector<u8>* data, u32 w, u32 h, u32 frames, f64 fps)
        : data_(data), w_(w), h_(h), frames_(frames), fps_(fps) {
        info_.codedWidth = w;
        info_.codedHeight = h;
        info_.fps = fps;
        info_.durationUs = static_cast<i64>(std::llround(frames * 1e6 / fps));
        std::snprintf(info_.codec, sizeof(info_.codec), "%s", "video/raw");
        std::snprintf(info_.decoderName, sizeof(info_.decoderName), "%s", "raw");
    }
    const VideoStreamInfo& info() const noexcept override { return info_; }
    Status seek_to_keyframe(i64 targetUs) noexcept override {
        pos_ = (frame_of(targetUs) / 10u) * 10u;
        return OkStatus;
    }
    Status next_frame(i64 deliverFromUs, FrameRef& out, i64& outPtsUs, bool& eos) noexcept override {
        eos = false;
        if (pos_ >= frames_) { eos = true; outPtsUs = pts_of(frames_ - 1); return OkStatus; }
        const u32 index = pos_++;
        outPtsUs = pts_of(index);
        eos = pos_ >= frames_;
        if (outPtsUs < deliverFromUs) return OkStatus;
        auto* f = new enh::FnFrame();
        f->ptsUs = outPtsUs;
        f->width = w_; f->height = h_; f->visibleWidth = w_; f->visibleHeight = h_;
        f->format = PixelFormat::NV12;
        f->bufferId = index;
        const usize ySize = static_cast<usize>(w_) * h_, uvSize = ySize / 2;
        const u8* src = data_->data() + index * (ySize + uvSize);
        f->y.assign(src, src + ySize);
        f->uv.assign(src + ySize, src + ySize + uvSize);
        f->planes[0] = f->y.data();
        f->planes[1] = f->uv.data();
        f->strides[0] = w_;
        f->strides[1] = w_;
        f->planeCount = 2;
        out = FrameRef::adopt(f);
        return OkStatus;
    }
    u32 max_live_frames() const noexcept override { return 12; }
    i64 keyframe_interval_us() const noexcept override { return static_cast<i64>(std::llround(10 * 1e6 / fps_)); }

private:
    i64 pts_of(u32 i) const { return static_cast<i64>(std::llround(i * 1e6 / fps_)); }
    u32 frame_of(i64 us) const {
        const f64 f = static_cast<f64>(us) * fps_ / 1e6 + 0.5;
        const u32 i = f <= 0.0 ? 0u : static_cast<u32>(f);
        return std::min(i, frames_ - 1);
    }
    const std::vector<u8>* data_;
    u32 w_, h_, frames_;
    f64 fps_;
    VideoStreamInfo info_{};
    u32 pos_ = 0;
};

class RawFactory final : public VideoSourceFactory {
public:
    RawFactory(const std::vector<u8>* data, u32 w, u32 h, u32 frames, f64 fps) : data_(data), w_(w), h_(h), n_(frames), fps_(fps) {}
    bool probe(const char*, MediaProbe& out) override {
        RawDecoder d(data_, w_, h_, n_, fps_);
        out.video = d.info();
        out.video.color.fromStream = true;
        out.hasVideo = true;
        return true;
    }
    std::unique_ptr<VideoDecoderBackend> open_video(const Asset&, MediaPriority) override {
        return std::make_unique<RawDecoder>(data_, w_, h_, n_, fps_);
    }

private:
    const std::vector<u8>* data_;
    u32 w_, h_, n_;
    f64 fps_;
};

} // namespace vector_demo_test

AUREA_TEST(Gpu, VectorDemoRealFootage) {
    using namespace vector_demo_test;
    const char* configured = std::getenv("AUREA_VECTOR_DEMO");
    if (!configured || !*configured) return;
    AUREA_REQUIRE_GPU();
    const std::filesystem::path dir(configured);
    u32 w = 0, h = 0, n = 0;
    f64 fps = 0;
    {
        std::ifstream meta(dir / "clip.txt");
        meta >> w >> h >> n >> fps;
    }
    AUREA_CHECK(w > 0 && h > 0 && n > 0 && fps > 0);
    if (!(w > 0 && h > 0 && n > 0 && fps > 0)) return;
    std::vector<u8> data(static_cast<usize>(w) * h * 3 / 2 * n);
    {
        std::ifstream raw(dir / "clip.nv12", std::ios::binary);
        raw.read(reinterpret_cast<char*>(data.data()), static_cast<std::streamsize>(data.size()));
        AUREA_CHECK(static_cast<usize>(raw.gcount()) == data.size());
    }
    RawFactory factory(&data, w, h, n, fps);
    struct Variant { const char* name; const char* key; std::vector<std::pair<const char*, f32>> params; u32 frames; };
    const std::vector<Variant> variants = {
        {"original", nullptr, {}, n},
        {"rsmb_05", effect_keys::kVectorMotionBlur, {}, n},
        {"rsmb_10", effect_keys::kVectorMotionBlur, {{"blur_amount", 1.0f}}, n},
        {"twixtor_25", effect_keys::kOpticalRetime, {{"speed", 25.0f}}, n * 4},
        {"twixtor_25_dup", effect_keys::kOpticalRetime, {{"speed", 25.0f}, {"replace_duplicates", 1.0f}}, n * 4},
        {"repetido_25", effect_keys::kOpticalRetime, {{"speed", 25.0f}, {"tracking", 0.0f}, {"frame_interp", 0.0f}}, n * 4},
    };
    const char* only = std::getenv("AUREA_VECTOR_DEMO_ONLY");
    for (const Variant& v : variants) {
        if (only && std::strstr(v.name, only) == nullptr) continue;
        Scene s(w, h, fps);
        s.media.set_factory(&factory);
        Asset a;
        a.kind = AssetKind::Video;
        a.video.width = w;
        a.video.height = h;
        a.video.fps = fps;
        const AssetId aid = s.project.add_asset(std::move(a));
        const LayerId id = s.comp->add_layer(LayerKind::Video, "anime");
        Layer* l = s.comp->layer(id);
        l->source = aid;
        l->end = FrameIndex{static_cast<i64>(v.frames)};
        l->transform.anchor = Vec3{w * 0.5f, h * 0.5f, 0};
        l->transform.position = Vec3{w * 0.5f, h * 0.5f, 0};
        s.comp->set_duration(FrameIndex{static_cast<i64>(v.frames)});
        if (v.key) {
            EffectInstance& fx = s.add_effect(id, v.key);
            const ParameterRegistry* reg = gpu().effects.params(fx.type);
            for (const auto& [pid, value] : v.params) fx.params[reg->find(pid)].constant = ParamValue::scalar(value);
            // AUREA_VECTOR_DEMO_EXTRA="id=valor,...": parâmetros a mais (só para medir).
            if (const char* extra = std::getenv("AUREA_VECTOR_DEMO_EXTRA")) {
                std::string list(extra);
                for (usize pos = 0; pos < list.size();) {
                    const usize comma = list.find(',', pos);
                    const std::string item = list.substr(pos, comma == std::string::npos ? std::string::npos : comma - pos);
                    const usize eq = item.find('=');
                    if (eq != std::string::npos && reg->find(item.substr(0, eq)) < reg->count())
                        fx.params[reg->find(item.substr(0, eq))].constant = ParamValue::scalar(std::strtof(item.c_str() + eq + 1, nullptr));
                    if (comma == std::string::npos) break;
                    pos = comma + 1;
                }
            }
        }
        u32 first = 0, last = v.frames;
        if (const char* range = std::getenv("AUREA_VECTOR_DEMO_RANGE")) std::sscanf(range, "%u:%u", &first, &last);
        const auto out = dir / "out" / (std::string(v.name) + (std::getenv("AUREA_VECTOR_DEMO_SUFFIX") ? std::getenv("AUREA_VECTOR_DEMO_SUFFIX") : ""));
        std::filesystem::create_directories(out);
        const auto t0 = std::chrono::steady_clock::now();
        for (u32 f = first; f < std::min(last, v.frames); ++f) {
            const FloatImage img = s.render(FrameIndex{static_cast<i64>(f)}, 1, true);
            char name[32];
            std::snprintf(name, sizeof(name), "%04u.png", f);
            AUREA_CHECK(write_png((out / name).string(), img.encoded()));
        }
        const f64 ms = std::chrono::duration<f64, std::milli>(std::chrono::steady_clock::now() - t0).count();
        std::printf("    %-12s %u quadros, %.1f ms/quadro (render + leitura + PNG)\n", v.name, v.frames, ms / v.frames);
    }
}

// Avaliação sem verdade externa (opt-in): AUREA_VECTOR_DEMO_EVAL=<tag> monta um
// clipe só com os quadros PARES e cria os ímpares com o Retime óptico a 50 %;
// grava out/eval_<tag>/NNNN.png (o quadro ímpar NNNN da fonte) para comparar
// com out/original/NNNN.png. AUREA_VECTOR_DEMO_EVAL_PARAMS="id=valor,..." muda
// os parâmetros do efeito.
AUREA_TEST(Gpu, VectorDemoEvalOddFrames) {
    using namespace vector_demo_test;
    const char* dirEnv = std::getenv("AUREA_VECTOR_DEMO");
    const char* tag = std::getenv("AUREA_VECTOR_DEMO_EVAL");
    if (!dirEnv || !*dirEnv || !tag || !*tag) return;
    AUREA_REQUIRE_GPU();
    const std::filesystem::path dir(dirEnv);
    u32 w = 0, h = 0, n = 0;
    f64 fps = 0;
    { std::ifstream meta(dir / "clip.txt"); meta >> w >> h >> n >> fps; }
    const usize frameBytes = static_cast<usize>(w) * h * 3 / 2;
    std::vector<u8> all(frameBytes * n);
    { std::ifstream raw(dir / "clip.nv12", std::ios::binary); raw.read(reinterpret_cast<char*>(all.data()), static_cast<std::streamsize>(all.size())); }
    const u32 half = n / 2;
    std::vector<u8> even(frameBytes * half);
    for (u32 k = 0; k < half; ++k) std::memcpy(even.data() + k * frameBytes, all.data() + 2 * k * frameBytes, frameBytes);
    RawFactory factory(&even, w, h, half, fps);
    Scene s(w, h, fps);
    s.media.set_factory(&factory);
    Asset a;
    a.kind = AssetKind::Video;
    a.video.width = w;
    a.video.height = h;
    a.video.fps = fps;
    const AssetId aid = s.project.add_asset(std::move(a));
    const LayerId id = s.comp->add_layer(LayerKind::Video, "anime");
    Layer* l = s.comp->layer(id);
    l->source = aid;
    l->end = FrameIndex{static_cast<i64>(n)};
    l->transform.anchor = Vec3{w * 0.5f, h * 0.5f, 0};
    l->transform.position = Vec3{w * 0.5f, h * 0.5f, 0};
    s.comp->set_duration(FrameIndex{static_cast<i64>(n)});
    EffectInstance& fx = s.add_effect(id, effect_keys::kOpticalRetime);
    const ParameterRegistry* reg = gpu().effects.params(fx.type);
    fx.params[reg->find("speed")].constant = ParamValue::scalar(50.0f);
    if (const char* extra = std::getenv("AUREA_VECTOR_DEMO_EVAL_PARAMS")) {
        std::string list(extra);
        usize pos = 0;
        while (pos < list.size()) {
            const usize comma = list.find(',', pos);
            const std::string item = list.substr(pos, comma == std::string::npos ? std::string::npos : comma - pos);
            const usize eq = item.find('=');
            if (eq != std::string::npos) {
                const u32 slot = reg->find(item.substr(0, eq));
                if (slot < reg->count()) fx.params[slot].constant = ParamValue::scalar(std::strtof(item.c_str() + eq + 1, nullptr));
            }
            if (comma == std::string::npos) break;
            pos = comma + 1;
        }
    }
    const auto out = dir / "out" / (std::string("eval_") + tag);
    std::filesystem::create_directories(out);
    for (u32 f = 1; f + 1 < 2 * half; f += 2) {
        const FloatImage img = s.render(FrameIndex{static_cast<i64>(f)}, 1, true);
        char name[32];
        std::snprintf(name, sizeof(name), "%04u.png", f);
        AUREA_CHECK(write_png((out / name).string(), img.encoded()));
    }
}
