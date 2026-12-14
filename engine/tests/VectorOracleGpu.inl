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
