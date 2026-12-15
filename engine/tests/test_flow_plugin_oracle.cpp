// =============================================================================
//  Retime óptico e Motion Blur por vetores contra os plugins de referência
//  (Twixtor 8 e RSMB 6, só OFX no PC do dono): o lado do Aurea da comparação.
//
//  Só roda com AUREA_FLOW_ORACLE=<pasta> (fora do CI). Grava, para cada cena
//  sintética de SyntheticVideo.hpp (LiveKind e HeroScene):
//    <pasta>/<cena>/src/NNNN.png       os quadros da fonte como o motor os vê
//                                      (4:2:0 e ruído do sensor), 0..kSrcFrames-1;
//    <pasta>/<cena>/aurea/<cfg>/NNNN.png  a saída do Aurea no quadro NNNN da timeline;
//    <pasta>/<cena>/truth/<chave>.png  a verdade analítica (R'G'B' 8 bits);
//    <pasta>/<cena>/mask/<chave>.png   onde a cena anda (branco), para o PSNR-mov;
//    <pasta>/manifest.tsv              uma linha por quadro: parâmetros e arquivos.
//  O host OFX (build/reference/natron) lê o manifest, renderiza os plugins com
//  os mesmos parâmetros e o script de comparação monta a tabela.
//  AUREA_FLOW_ORACLE_ONLY=trecho limita às cenas cujo nome contém o trecho;
//  AUREA_FLOW_ORACLE_BLURQ=0|1|2 troca a qualidade dos vetores do desfoque
//  (Rascunho/Normal/Alta) e grava em aurea-blurqN/ sem tocar no manifest.
// =============================================================================
#include "TestFramework.hpp"

#if defined(AUREA_TEST_VULKAN) && !defined(AUREA_TEST_GLES)

#include "ImageIO.hpp"
#include "SyntheticVideo.hpp"
#include "VulkanBackend.hpp"

#include "aurea/Engine.hpp"
#include "aurea/effects/EffectRegistry.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <map>
#include <string>
#include <thread>
#include <vector>

using namespace aurea;
using namespace aurea::test;

namespace {

constexpr u32 kW = 1920, kH = 1080;
constexpr u32 kSrcFrames = 12;

f32 or_half(u16 h) {
    const u32 sign = (h & 0x8000u) << 16;
    u32 exp = (h >> 10) & 0x1F, mant = h & 0x3FF, bits;
    if (exp == 0) {
        if (mant == 0) bits = sign;
        else {
            exp = 127 - 15 + 1;
            while (!(mant & 0x400)) { mant <<= 1; --exp; }
            mant &= 0x3FF;
            bits = sign | (exp << 23) | (mant << 13);
        }
    } else if (exp == 31) bits = sign | 0x7F800000u | (mant << 13);
    else bits = sign | ((exp + 127 - 15) << 23) | (mant << 13);
    f32 f;
    std::memcpy(&f, &bits, 4);
    return f;
}
f64 or_encode(f64 c) {
    c = std::max(0.0, c);
    return c <= 0.0031308 ? c * 12.92 : 1.055 * std::pow(c, 1.0 / 2.4) - 0.055;
}
f64 or_decode(f64 c) {
    c = std::clamp(c, 0.0, 1.0);
    return c <= 0.04045 ? c / 12.92 : std::pow((c + 0.055) / 1.055, 2.4);
}

struct OracleScene {
    std::string name;
    SyntheticConfig cfg;
    bool hero = false;
};

std::vector<OracleScene> oracle_scenes() {
    std::vector<OracleScene> out;
    static const char* const kLive[] = {"membro-articulado", "rosto-girando", "desfoque-na-fonte", "braco-ocluindo", "jogo-hud"};
    for (u32 k = 0; k < static_cast<u32>(LiveKind::Count); ++k) {
        OracleScene s;
        s.name = kLive[k];
        s.cfg.width = kW; s.cfg.height = kH; s.cfg.frameCount = 30;
        s.cfg.pattern = SyntheticPattern::LiveAction;
        s.cfg.live.kind = static_cast<LiveKind>(k);
        if (s.cfg.live.kind == LiveKind::SourceBlur) s.cfg.live.shutter = 0.5;
        s.cfg.heroNoise = 2.0;
        out.push_back(s);
    }
    // As cenas de FlowQualityGpu (disco texturizado sobre fundo em panorâmica).
    auto hero = [&](const char* name, HeroScene h) {
        OracleScene s;
        s.name = name;
        s.hero = true;
        s.cfg.width = kW; s.cfg.height = kH; s.cfg.frameCount = 60;
        s.cfg.pattern = SyntheticPattern::Hero;
        s.cfg.hero = h;
        out.push_back(s);
    };
    hero("disco-grande", HeroScene{});
    HeroScene fast;
    fast.radius = 70.0; fast.vx = 120.0; fast.vy = 30.0; fast.startX = 120.0; fast.startY = 560.0;
    hero("disco-pequeno-rapido", fast);
    HeroScene whip;
    whip.pan = -90.0;
    hero("panoramica-rapida", whip);
    return out;
}

/// Valor exato da cena (R'G'B' 0..1) no instante `t` da fonte, centro do pixel
/// como o gerador o amostra.
void truth_instant(const OracleScene& s, u32 x, u32 y, f64 t, f64 out[3]) {
    if (s.hero) {
        const f64 v = std::clamp((hero_value(x, y, t, s.cfg.hero) - 16.0) / 219.0, 0.0, 1.0);
        out[0] = out[1] = out[2] = v;
        return;
    }
    live_value(x + 0.5, y + 0.5, t, s.cfg.live, out);
    for (int c = 0; c < 3; ++c) out[c] = std::clamp(out[c], 0.0, 1.0);
}

/// Verdade do quadro: `shutter` = 0 → o instante; > 0 → média em luz linear
/// dos instantes em ±shutter/2 (o obturador que o desfoque por vetores imita).
void truth_pixel(const OracleScene& s, u32 x, u32 y, f64 t, f64 shutter, f64 out[3]) {
    if (shutter <= 0.0) { truth_instant(s, x, y, t, out); return; }
    constexpr int kInstants = 16;
    f64 acc[3] = {0, 0, 0};
    for (int i = 0; i < kInstants; ++i) {
        f64 c[3];
        truth_instant(s, x, y, t + ((i + 0.5) / kInstants - 0.5) * shutter, c);
        for (int k = 0; k < 3; ++k) acc[k] += or_decode(c[k]);
    }
    for (int k = 0; k < 3; ++k) out[k] = or_encode(acc[k] / kInstants);
}

template <typename Fn>
void parallel_rows(u32 h, Fn&& fn) {
    const u32 workers = std::clamp(std::thread::hardware_concurrency(), 1u, 12u);
    std::vector<std::thread> pool;
    for (u32 k = 0; k < workers; ++k)
        pool.emplace_back([&, k] { for (u32 y = h * k / workers; y < h * (k + 1) / workers; ++y) fn(y); });
    for (std::thread& t : pool) t.join();
}

Image8 blank() {
    Image8 img;
    img.width = kW; img.height = kH;
    img.rgba.assign(static_cast<usize>(kW) * kH * 4, 255);
    return img;
}

struct OracleRig {
    SyntheticFactory factory;
    Engine e;
    u64 layer = 0;
    TextureHandle target{};
    std::vector<u16> half;
    bool ok = false;
    explicit OracleRig(const SyntheticConfig& config) : factory(config), half(static_cast<usize>(kW) * kH * 4) {
        EngineConfig ec;
        ec.backend = new vk::Backend();
        ec.backendConfig.framesInFlight = 2;
        ec.mediaFactory = &factory;
        ec.workerCount = 2;
        ec.disableAutosave = true;
        if (!e.initialize(ec).ok()) return;
        if (!e.new_project(kW, kH, 30.0, "flow oracle").ok()) return;
        VideoImport imp;
        imp.sourcePath = "sintetico";
        imp.displayName = "clipe";
        auto id = e.import_video(imp);
        if (!id.ok()) return;
        layer = *id;
        if (Layer* l = model()) {
            l->end = FrameIndex{l->start.value + 400};
            comp()->set_duration(FrameIndex{400});
        }
        TextureDesc d;
        d.width = kW;
        d.height = kH;
        d.format = SurfaceFormat::RGBA16F;
        d.renderTarget = true;
        d.transferSrc = true;
        auto t = e.gpu()->create_texture(d);
        if (!t.ok()) return;
        target = *t;
        ok = true;
    }
    ~OracleRig() {
        if (target.valid()) e.gpu()->destroy_texture(target);
        e.shutdown();
    }
    Composition* comp() { return e.project()->timeline().composition(e.project()->timeline().current()); }
    Layer* model() { return comp() ? comp()->layer(LayerId::unpack(layer)) : nullptr; }
    EffectInstance* add(const char* key) {
        Command c;
        c.type = CommandType::EffectAdd;
        c.effect_add.layer = LayerId::unpack(layer);
        c.effect_add.effectType = effect_type_id(key);
        c.effect_add.index = kInvalidIndex;
        AUREA_CHECK(e.apply_command(c).ok());
        Layer* l = model();
        return l && !l->effects.empty() ? &l->effects.back() : nullptr;
    }
    bool render(i64 frame) {
        Command seek;
        seek.type = CommandType::PlaybackSeek;
        seek.seek.time = tick_at(FrameIndex{frame}, 30.0);
        AUREA_CHECK(e.submit_commands(&seek, 1) == 1);
        // A cena com obturador leva segundos para "decodificar" na CPU; o
        // render que desiste esperando a fonte tenta de novo.
        bool rendered = false;
        for (int attempt = 0; attempt < 6 && !rendered; ++attempt) rendered = e.render_offscreen(target, kW, kH).ok();
        AUREA_CHECK(rendered);
        return rendered && e.gpu()->read_texture(target, half.data(), kW * 8).ok();
    }
    bool save(const std::filesystem::path& path) const {
        Image8 img = blank();
        parallel_rows(kH, [&](u32 y) {
            for (u32 x = 0; x < kW; ++x) {
                const u16* p = &half[(static_cast<usize>(y) * kW + x) * 4];
                u8* q = &img.rgba[(static_cast<usize>(y) * kW + x) * 4];
                for (int c = 0; c < 3; ++c) q[c] = static_cast<u8>(std::lround(std::clamp(or_encode(or_half(p[c])) * 255.0, 0.0, 255.0)));
            }
        });
        std::filesystem::create_directories(path.parent_path());
        return write_png(path.string(), img);
    }
};

/// Uma configuração de um dos dois efeitos e os quadros da timeline medidos.
struct OracleConfig {
    const char* name;
    bool blur;
    // Retime óptico: velocidade %, rastreio (0 sem vetores, 4 Melhor),
    // interpolação (0 mais próximo, 1 mistura, 2 ponderada), deformação (0 inverso, 1 direto).
    f32 speed = 50.0f, tracking = 4.0f, interp = 1.0f, warping = 0.0f;
    // Comum: sensibilidade. Desfoque: quantidade, rastrear (0 anterior, 1 próximo).
    f32 sens = 70.0f, amount = 0.5f, track = 0.0f;
    std::vector<i64> frames;
};

std::vector<OracleConfig> oracle_configs() {
    std::vector<OracleConfig> c;
    auto retime = [&](const char* name) { OracleConfig o{name, false}; o.frames = {9, 11}; return o; };
    c.push_back(retime("padrao"));                                   // 50 %: fonte 4,5 e 5,5
    { OracleConfig o = retime("sem-vetores"); o.tracking = 0.0f; c.push_back(o); }
    { OracleConfig o = retime("velocidade-25"); o.speed = 25.0f; o.frames = {17, 18, 19}; c.push_back(o); }
    { OracleConfig o = retime("velocidade-200"); o.speed = 200.0f; o.frames = {2, 3}; c.push_back(o); }
    { OracleConfig o = retime("interp-proximo"); o.interp = 0.0f; c.push_back(o); }
    { OracleConfig o = retime("interp-ponderada"); o.interp = 2.0f; c.push_back(o); }
    { OracleConfig o = retime("deformacao-direto"); o.warping = 1.0f; c.push_back(o); }
    { OracleConfig o = retime("sensibilidade-0"); o.sens = 0.0f; c.push_back(o); }
    { OracleConfig o = retime("sensibilidade-100"); o.sens = 100.0f; c.push_back(o); }
    auto blur = [&](const char* name) { OracleConfig o{name, true}; o.frames = {4, 5}; return o; };
    c.push_back(blur("blur-padrao"));                                // 0,5 = 180°, anterior, 70
    { OracleConfig o = blur("blur-025"); o.amount = 0.25f; c.push_back(o); }
    { OracleConfig o = blur("blur-1"); o.amount = 1.0f; c.push_back(o); }
    { OracleConfig o = blur("blur-sens-0"); o.sens = 0.0f; c.push_back(o); }
    { OracleConfig o = blur("blur-sens-100"); o.sens = 100.0f; c.push_back(o); }
    { OracleConfig o = blur("blur-proximo"); o.track = 1.0f; c.push_back(o); }
    return c;
}

f64 source_time(const OracleConfig& c, i64 frame) { return c.blur ? static_cast<f64>(frame) : frame * c.speed / 100.0; }

std::string key_of(f64 t, f64 shutter) {
    char buf[64];
    std::snprintf(buf, sizeof buf, "t%06.3f_s%04.2f", t, shutter);
    return buf;
}

/// Verdade e máscara do movimento (|T(t) − T(t ± 0,5)| > 6 em algum canal).
void write_truth(const OracleScene& s, const std::filesystem::path& dir, f64 t, f64 shutter) {
    const std::string key = key_of(t, shutter);
    const auto truthPath = dir / "truth" / (key + ".png");
    const auto maskPath = dir / "mask" / (key + ".png");
    if (std::filesystem::exists(truthPath) && std::filesystem::exists(maskPath)) return;
    Image8 truth = blank(), mask = blank();
    parallel_rows(kH, [&](u32 y) {
        for (u32 x = 0; x < kW; ++x) {
            f64 v[3], a[3], b[3];
            truth_pixel(s, x, y, t, shutter, v);
            truth_instant(s, x, y, t - 0.5, a);
            truth_instant(s, x, y, t + 0.5, b);
            f64 d = 0.0;
            for (int c = 0; c < 3; ++c) d = std::max({d, std::fabs(a[c] - v[c]), std::fabs(b[c] - v[c])});
            u8* q = &truth.rgba[(static_cast<usize>(y) * kW + x) * 4];
            for (int c = 0; c < 3; ++c) q[c] = static_cast<u8>(std::lround(v[c] * 255.0));
            u8* m = &mask.rgba[(static_cast<usize>(y) * kW + x) * 4];
            m[0] = m[1] = m[2] = d * 255.0 > 6.0 ? 255 : 0;
        }
    });
    std::filesystem::create_directories(truthPath.parent_path());
    std::filesystem::create_directories(maskPath.parent_path());
    (void)write_png(truthPath.string(), truth);
    (void)write_png(maskPath.string(), mask);
}

} // namespace

AUREA_TEST(FlowPluginOracle, ExportScenesAndAureaRenders) {
    const char* root = std::getenv("AUREA_FLOW_ORACLE");
    if (!root) { std::printf("(AUREA_FLOW_ORACLE não definido: pulado) "); return; }
    {
        vk::Backend probe;
        BackendConfig bc;
        if (!probe.initialize(bc).ok()) { std::printf("(sem GPU Vulkan: pulado) "); return; }
        probe.shutdown();
    }
    std::printf("\n");
    const std::filesystem::path base(root);
    std::filesystem::create_directories(base);
    const char* only = std::getenv("AUREA_FLOW_ORACLE_ONLY");
    const std::vector<OracleConfig> configs = oracle_configs();
    const char* blurQ = std::getenv("AUREA_FLOW_ORACLE_BLURQ");
    const std::string aureaDir = blurQ ? std::string("aurea-blurq") + blurQ : std::string("aurea");
    const std::string manifestName = blurQ ? "manifest_" + aureaDir + ".tsv" : std::string("manifest.tsv");
    const bool append = std::filesystem::exists(base / manifestName) && only;
    FILE* manifest = std::fopen((base / manifestName).string().c_str(), append ? "a" : "w");
    AUREA_CHECK(manifest != nullptr);
    if (!manifest) return;
    if (!append)
        std::fprintf(manifest, "cena\tefeito\tconfig\tquadro\tfonte\tvelocidade\trastreio\tinterp\tdeformacao\tsens\tquantidade\trastrear\t"
                               "aurea\tverdade\tmascara\n");
    for (const OracleScene& s : oracle_scenes()) {
        if (only && s.name.find(only) == std::string::npos) continue;
        const std::filesystem::path dir = base / s.name;
        std::printf("    %s\n", s.name.c_str());
        OracleRig rig(s.cfg);
        AUREA_CHECK(rig.ok);
        if (!rig.ok) continue;
        // A fonte como o motor a vê: sem efeito, quadro a quadro.
        for (u32 f = 0; f < kSrcFrames; ++f) {
            char name[16];
            std::snprintf(name, sizeof name, "%04u.png", f);
            if (rig.render(f)) AUREA_CHECK(rig.save(dir / "src" / name));
        }
        // Os dois na camada (o vetor de efeitos realoca: ponteiros depois dos dois add).
        AUREA_CHECK(rig.add(effect_keys::kOpticalRetime) != nullptr);
        AUREA_CHECK(rig.add(effect_keys::kVectorMotionBlur) != nullptr);
        Layer* layer = rig.model();
        if (!layer || layer->effects.size() < 2) continue;
        EffectInstance* retime = &layer->effects[layer->effects.size() - 2];
        EffectInstance* blur = &layer->effects.back();
        for (const OracleConfig& c : configs) {
            retime->enabled = !c.blur;
            blur->enabled = c.blur;
            if (c.blur) {
                blur->params[1].constant = ParamValue::scalar(c.track);
                blur->params[4].constant = ParamValue::scalar(c.amount);
                blur->params[5].constant = ParamValue::scalar(c.sens);
                if (blurQ) blur->params[6].constant = ParamValue::scalar(static_cast<f32>(std::atoi(blurQ)));
            } else {
                retime->params[2].constant = ParamValue::scalar(c.speed);
                retime->params[4].constant = ParamValue::scalar(c.tracking);
                retime->params[5].constant = ParamValue::scalar(c.interp);
                retime->params[6].constant = ParamValue::scalar(c.warping);
                retime->params[8].constant = ParamValue::scalar(c.sens);
            }
            // Outro quadro antes: o mesmo quadro duas vezes seguidas não desenha de novo.
            (void)rig.render(c.frames.front() + 40);
            for (i64 frame : c.frames) {
                const f64 t = source_time(c, frame);
                const f64 shutter = c.blur ? c.amount : 0.0;
                char name[16];
                std::snprintf(name, sizeof name, "%04lld.png", static_cast<long long>(frame));
                const std::filesystem::path out = dir / aureaDir / c.name / name;
                if (rig.render(frame)) AUREA_CHECK(rig.save(out));
                write_truth(s, dir, t, shutter);
                const std::string key = key_of(t, shutter);
                std::fprintf(manifest, "%s\t%s\t%s\t%lld\t%.4f\t%.1f\t%.0f\t%.0f\t%.0f\t%.0f\t%.3f\t%.0f\t%s\t%s\t%s\n", s.name.c_str(),
                             c.blur ? "vector_motion_blur" : "optical_retime", c.name, static_cast<long long>(frame), t, c.speed,
                             c.tracking, c.interp, c.warping, c.sens, c.amount, c.track,
                             std::filesystem::relative(out, base).generic_string().c_str(),
                             (s.name + "/truth/" + key + ".png").c_str(), (s.name + "/mask/" + key + ".png").c_str());
                std::fflush(manifest);
            }
            std::printf("      %-20s ok\n", c.name);
        }
    }
    std::fclose(manifest);
}

#endif
