#include "aurea/project/Serialization.hpp"
#include "aurea/scene3d/StudioEnvironment.hpp"
#include "aurea/project/FileIO.hpp"
#include "aurea/vector/Vector.hpp"
#include "aurea/vector/VectorTree.hpp"
#include "aurea/timeline/PrecompControls.hpp"
#include "aurea/timeline/CutTransition.hpp"
#include "aurea/core/Log.hpp"
#include "aurea/core/Time.hpp"
#include "aurea/media/SourceWindow.hpp"
#include "aurea/expr/Expression.hpp"
#include "aurea/effects/EffectRegistry.hpp"
#include "aurea/effects/FlowTimeMigrate.hpp"
#include "aurea/effects/Deformers.hpp"
#include "aurea/tracking/CameraTrackData.hpp"
#include "aurea/tracking/MotionTrackData.hpp"
#include "aurea/timeline/LayerAnimator.hpp"
#include "aurea/text/TextAnimator.hpp"
#include "aurea/text/TextMotion.hpp"
#include <array>
#include <cmath>
#include <limits>

#include <algorithm>
#include <cerrno>
#include <cstdio>
#include <cstring>
#include <cstdlib>
#include <unordered_map>
#include <vector>

namespace aurea {
namespace {

// -----------------------------------------------------------------------------
// CRC-32 (polinômio IEEE, o mesmo do zlib).
//
// Serve para detectar corrupção de seção, não para segurança. Uma queda no meio
// de uma escrita produz uma seção com bytes faltando, e sem checksum o leitor
// tentaria interpretar lixo como layers — e um id inválido vindo de lixo pode
// fazer o motor acessar memória errada. Com checksum, a seção é recusada.
// -----------------------------------------------------------------------------
// Pronta na compilação: preenchida no primeiro uso com um `bool` comum, outra
// thread (autosave × abrir projeto) podia ver "pronta" com a tabela pela metade
// e recusar um projeto inteiro como corrompido.
constexpr std::array<u32, 256> kCrcTable = [] {
    std::array<u32, 256> table{};
    for (u32 i = 0; i < 256; ++i) {
        u32 c = i;
        for (u32 k = 0; k < 8; ++k) {
            c = (c & 1u) ? (0xEDB88320u ^ (c >> 1)) : (c >> 1);
        }
        table[i] = c;
    }
    return table;
}();

u32 crc32(const void* data, usize size) noexcept {
    const u8* p = static_cast<const u8*>(data);
    u32 crc = 0xFFFFFFFFu;
    for (usize i = 0; i < size; ++i) {
        crc = kCrcTable[(crc ^ p[i]) & 0xFFu] ^ (crc >> 8);
    }
    return crc ^ 0xFFFFFFFFu;
}

/// CRC do caminho combinado com o tamanho — usa uma semente diferente para
/// que dois arquivos de conteúdo idêntico em pastas diferentes não colidam.
u64 content_hash(const void* data, usize size) noexcept {
    const u32 a = crc32(data, size);
    const u32 b = crc32(data, size) ^ 0x5A5A5A5Au;   // segunda passada com sal
    return (static_cast<u64>(a) << 32) | b;
}

// -----------------------------------------------------------------------------
// Escritor e leitor de bytes.
//
// Sem <fstream>: o comportamento de exceção do iostream não combina com um
// motor compilado sem exceções, e o custo de formatar via stream é
// desnecessário para dados binários.
// -----------------------------------------------------------------------------
class ByteWriter {
public:
    void u8v(u8 v) { buf_.push_back(v); }
    void u16v(u16 v) { raw(&v, 2); }
    void u32v(u32 v) { raw(&v, 4); }
    void u64v(u64 v) { raw(&v, 8); }
    void i32v(i32 v) { raw(&v, 4); }
    void i64v(i64 v) { raw(&v, 8); }
    void f32v(f32 v) { raw(&v, 4); }
    void f64v(f64 v) { raw(&v, 8); }
    void boolv(bool v) { u8v(v ? 1 : 0); }

    void raw(const void* p, usize n) {
        const auto* b = static_cast<const u8*>(p);
        buf_.insert(buf_.end(), b, b + n);
    }

    void str(const std::string& s) {
        u32v(static_cast<u32>(s.size()));
        raw(s.data(), s.size());
    }

    void vec2(Vec2 v) { f32v(v.x); f32v(v.y); }
    void vec3(Vec3 v) { f32v(v.x); f32v(v.y); f32v(v.z); }
    void vec4(Vec4 v) { f32v(v.x); f32v(v.y); f32v(v.z); f32v(v.w); }
    void rect(Rect r) { f32v(r.x); f32v(r.y); f32v(r.w); f32v(r.h); }
    void color(Color c) { f32v(c.r); f32v(c.g); f32v(c.b); f32v(c.a); }

    [[nodiscard]] const std::vector<u8>& bytes() const noexcept { return buf_; }
    [[nodiscard]] usize size() const noexcept { return buf_.size(); }

private:
    std::vector<u8> buf_;
};

class ByteReader {
public:
    ByteReader(const u8* data, usize size) noexcept : data_(data), size_(size) {}

    [[nodiscard]] bool good() const noexcept { return !failed_; }
    [[nodiscard]] usize remaining() const noexcept { return failed_ ? 0 : size_ - pos_; }

    u8 u8v() {
        if (!need(1)) return 0;
        return data_[pos_++];
    }
    u16 u16v() { u16 v = 0; raw(&v, 2); return v; }
    u32 u32v() { u32 v = 0; raw(&v, 4); return v; }
    u64 u64v() { u64 v = 0; raw(&v, 8); return v; }
    i32 i32v() { i32 v = 0; raw(&v, 4); return v; }
    i64 i64v() { i64 v = 0; raw(&v, 8); return v; }
    f32 f32v() { f32 v = 0; raw(&v, 4); return v; }
    f64 f64v() { f64 v = 0; raw(&v, 8); return v; }
    bool boolv() { return u8v() != 0; }

    void raw(void* out, usize n) {
        if (!need(n)) {
            std::memset(out, 0, n);
            return;
        }
        std::memcpy(out, data_ + pos_, n);
        pos_ += n;
    }

    std::string str() {
        const u32 n = u32v();
        if (!good() || !need(n)) return {};
        std::string s(reinterpret_cast<const char*>(data_ + pos_), n);
        pos_ += n;
        return s;
    }

    Vec2 vec2() { Vec2 v; v.x = f32v(); v.y = f32v(); return v; }
    Vec3 vec3() { Vec3 v; v.x = f32v(); v.y = f32v(); v.z = f32v(); return v; }
    Vec4 vec4() { Vec4 v; v.x = f32v(); v.y = f32v(); v.z = f32v(); v.w = f32v(); return v; }
    Rect rect() { Rect r; r.x = f32v(); r.y = f32v(); r.w = f32v(); r.h = f32v(); return r; }
    Color color() { Color c; c.r = f32v(); c.g = f32v(); c.b = f32v(); c.a = f32v(); return c; }

    /// Consome até o fim sem falhar. Usado quando uma seção ganha campos novos
    /// numa versão futura (ou perde, numa anterior): a leitura do que existe é
    /// válida e o resto fica no padrão.
    void skip_to_end() noexcept { pos_ = size_; }
    void fail(int line = __builtin_LINE()) noexcept {
        // O log diz qual verificação parou a leitura: sem isto um projeto recusado
        // chega ao suporte só como "danificado".
        AUREA_LOG_WARN("projeto: leitura recusada em Serialization.cpp:%d", line);
        failed_ = true;
        pos_ = size_;
    }

private:
    [[nodiscard]] bool need(usize n) noexcept {
        if (failed_) return false;
        if (n > size_ - pos_) { failed_ = true; return false; }
        return true;
    }

    const u8* data_ = nullptr;
    usize     size_ = 0;
    usize     pos_  = 0;
    bool      failed_ = false;
};

// -----------------------------------------------------------------------------
// Gravação de filhos — helpers que percorrem o modelo.
// -----------------------------------------------------------------------------

/// Versão da seção Timeline que está sendo LIDA (ver o histórico em read_layer).
thread_local u32 g_readingTimelineVersion = kTimelineSectionVersion;
// Same record layout as v79. Older readers refuse v80 instead of silently opening
// a composition above their 4096-layer limit as an empty composition.
constexpr u32 kLegacyLayerCount = 4096;
constexpr u32 kExtendedLayerTimelineVersion = 80;
constexpr u32 kCutPresetTimelineVersion = 81;
constexpr u32 kCutAdjustmentTimelineVersion = 82;
constexpr u32 kMaterialFinishTimelineVersion = 83;
constexpr u32 kSceneVfxTimelineVersion = 84;
/// v85: ALTURA DA LUZ do objeto (Layer::environmentElevation), no fim do
/// registro de cada camada. Só grava v85 quando alguma camada inclina a luz:
/// projeto sem isso sai com os mesmos bytes de antes. As trilhas
/// TrackProperty::ObjectLight (luz do objeto com keyframe) vão com as outras.
constexpr u32 kObjectLightTimelineVersion = 85;
/// v86 (1.2.0, relatório #21): Layer::model.sceneLightsFileUnlit no fim do registro.
/// Só grava v86 quando alguma camada o liga; ler um v85 deixa falso (o de antes).
constexpr u32 kSceneLightsUnlitTimelineVersion = 86;
/// v87 (1.2.0 F2): traçado de raios do grupo 3D (PostProcessSettings::rayTracing
/// e a força do GI) no registro da composição, logo depois dos campos v84. Só
/// grava v87 quando alguma composição liga o modo: o resto sai como antes.
constexpr u32 kRayTracingTimelineVersion = 87;
/// v88: material avançado (MaterialOverride::lobes), Model3DData::fileLobes no fim
/// do registro da camada e PostProcessSettings::rayTracingVersion na composição. Só
/// grava v88 quando algum deles está em uso.
constexpr u32 kMaterialLobesTimelineVersion = 88;
/// A versão mais nova da seção Timeline que esta versão lê.
constexpr u32 kLatestTimelineVersion = kMaterialLobesTimelineVersion;
/// Teto de leitura de trilhas, efeitos e máscaras por camada. NÃO é o limite do
/// editor (kMaxTrackCount...): nem todo caminho que grava respeita aquele, e uma
/// camada muito animada que passava dele tornava o projeto inteiro ilegível.
constexpr u32 kReadCountLimit = 1u << 20;

// Caption look bits 8–15 carry a motion profile. Old readers mask the look
// word to kCaptionLookAll, so they still load the same static appearance.
constexpr u32 kCaptionMotionShift = 8;
static_assert(text::kCaptionLookAll < (1u << kCaptionMotionShift));
u32 caption_look_word(const text::CaptionOptions& options) noexcept {
    return (options.look & text::kCaptionLookAll) | (static_cast<u32>(options.motion) << kCaptionMotionShift);
}
void read_caption_look_word(text::CaptionOptions& options, u32 word) noexcept {
    options.look = word & text::kCaptionLookAll;
    const u32 motion = (word >> kCaptionMotionShift) & 0xffu;
    options.motion = motion <= static_cast<u32>(text::kLastCaptionMotion)
        ? static_cast<text::CaptionMotion>(motion) : text::CaptionMotion::None;
}

void write_track(ByteWriter& w, const Track& t) {
    w.u16v(static_cast<u16>(t.property));
    w.u32v(t.effectIndex);
    w.u32v(t.effectParamIndex);
    w.f32v(t.staticValue);
    w.u32v(static_cast<u32>(t.keys.size()));
    for (const Keyframe& k : t.keys) {
        w.i64v(k.time.value);
        w.f32v(k.value);
        w.u8v(static_cast<u8>(k.interp));
        w.f32v(k.bx1); w.f32v(k.by1); w.f32v(k.bx2); w.f32v(k.by2);
        w.f32v(k.tangentIn); w.f32v(k.tangentOut);
        w.u16v(k.easingPreset);
        w.u8v(clamp_ease_power(k.easePower));   // v35
        w.u8v(static_cast<u8>(k.flags & kKeyFlagMask));   // v73 (lote K)
    }
}

/// Enum lido de arquivo: valor fora da faixa é corrupção (ou fuzz) e vira o
/// padrão. Sem isto um byte ruim chega ao renderer como índice de tabela.
template <typename E, typename Raw>
E checked_enum(Raw raw, E last, E fallback) noexcept {
    return static_cast<u32>(raw) <= static_cast<u32>(last) ? static_cast<E>(raw) : fallback;
}

void read_track(ByteReader& r, Track& t) {
    t.property = checked_enum(r.u16v(), static_cast<TrackProperty>(static_cast<u16>(TrackProperty::_Count) - 1),
                              TrackProperty::_Count);
    t.effectIndex = r.u32v();
    t.effectParamIndex = r.u32v();
    t.staticValue = r.f32v();
    const u32 count = r.u32v();

    // Guarda contra um arquivo corrompido que declare um bilhão de keyframes:
    // o limite é o mesmo do motor, então um valor acima é lixo.
    if (count > kMaxKeyframes) { r.skip_to_end(); return; }

    t.keys.clear();
    t.keys.reserve(count);
    for (u32 i = 0; i < count && r.good(); ++i) {
        Keyframe k;
        k.time = FrameIndex{r.i64v()};
        k.value = r.f32v();
        k.interp = checked_enum(r.u8v(), kLastInterpolation, Interpolation::Linear);
        k.bx1 = r.f32v(); k.by1 = r.f32v(); k.bx2 = r.f32v(); k.by2 = r.f32v();
        k.tangentIn = r.f32v(); k.tangentOut = r.f32v();
        k.easingPreset = r.u16v();
        k.easePower = g_readingTimelineVersion >= 35 ? clamp_ease_power(r.u8v()) : u8{1};
        k.flags = g_readingTimelineVersion >= 73 ? static_cast<u8>(r.u8v() & kKeyFlagMask) : u8{0};
        // Arquivo corrompido: NaN/Inf nas alças ou no valor entravam no
        // avaliador e no gráfico (só os comandos checavam). Como a malha de
        // deformação: o padrão no lugar do lixo.
        if (!std::isfinite(k.value)) k.value = 0.0f;
        if (!std::isfinite(k.bx1) || !std::isfinite(k.by1) || !std::isfinite(k.bx2) || !std::isfinite(k.by2)) {
            const Keyframe neutral{};
            k.bx1 = neutral.bx1; k.by1 = neutral.by1; k.bx2 = neutral.bx2; k.by2 = neutral.by2;
        }
        if (!std::isfinite(k.tangentIn)) k.tangentIn = 0.0f;
        if (!std::isfinite(k.tangentOut)) k.tangentOut = 0.0f;
        t.keys.push_back(k);
    }
    // Projetos antigos podem trazer tempos repetidos ou fora de ordem.
    // O último registro vence, como na importação de presets: preservamos o
    // keyframe completo (valor, curva e tangentes), não só o valor visível.
    // Evita o caso em que find_exact edita uma duplicata e sample lê outra.
    const auto byTime = [](const Keyframe& a, const Keyframe& b) { return a.time < b.time; };
    if (!std::is_sorted(t.keys.begin(), t.keys.end(), byTime)) {
        std::stable_sort(t.keys.begin(), t.keys.end(), byTime);
    }
    usize countUnique = 0;
    for (usize i = 0; i < t.keys.size(); ++i) {
        if (countUnique > 0 && t.keys[countUnique - 1].time == t.keys[i].time) {
            t.keys[countUnique - 1] = t.keys[i];
        } else {
            if (countUnique != i) t.keys[countUnique] = t.keys[i];
            ++countUnique;
        }
    }
    t.keys.resize(countUnique);
    t.lastIndex = 0;
}

// Efeito no formato da API nova: o tipo é o id estável (hash da chave), e cada
// parâmetro é um slot genérico (4 componentes + referência + origem). Um tipo
// desconhecido é lido e guardado inteiro — o projeto abre, o efeito não
// desenha, e nada do que a pessoa configurou se perde ao salvar de novo.
void write_effect(ByteWriter& w, const EffectInstance& e) {
    w.u32v(e.id);
    w.u32v(e.type);
    w.boolv(e.enabled);
    // Bit 0 = `expanded`; bits 1..7 = seções do painel trocadas (sectionsFlipped).
    // Leitor antigo lê o byte como bool: nada muda para ele.
    w.u8v(static_cast<u8>((e.expanded ? 1u : 0u) | ((e.sectionsFlipped & 0x7Fu) << 1)));
    w.u32v(static_cast<u32>(e.params.size()));
    for (const ParamSlot& s : e.params) {
        for (f32 f : s.constant.v) w.f32v(f);
        w.u64v(s.constant.ref);
        w.u32v(s.expression);
        w.u8v(static_cast<u8>(s.source));
    }
    w.u32v(static_cast<u32>(e.curves.size()));
    for (const CurveData& c : e.curves) {
        for (const auto& ch : c.channel) {
            w.u32v(static_cast<u32>(ch.size()));
            for (const CurveData::Point& p : ch) { w.f32v(p.x); w.f32v(p.y); }
        }
    }
    w.u32v(static_cast<u32>(e.gradients.size()));
    for (const GradientData& g : e.gradients) {
        w.u32v(static_cast<u32>(g.stops.size()));
        for (const GradientStop& s : g.stops) { w.f32v(s.position); w.vec4(s.color); }
    }
    w.u64v(e.mask.pack());
    // Malha de deformação: bloco SÓ deste tipo (efeito novo — projeto antigo
    // não tem nenhum, então nada antigo muda de formato).
    if (e.type == effect_type_id(kMeshWarpKey)) {
        w.u32v(static_cast<u32>(e.meshes.size()));
        for (const MeshWarpData& m : e.meshes) {
            w.u32v(m.rows);
            w.u32v(m.cols);
            w.u32v(static_cast<u32>(m.values.size()));
            for (f32 f : m.values) w.f32v(f);
            w.u32v(static_cast<u32>(m.keys.size()));
            for (const MeshWarpKey& k : m.keys) {
                w.i64v(k.frame);
                w.u8v(k.interp);
                // v49: a curva própria do trecho (0.2.7).
                w.u8v(k.curve);
                w.u8v(k.easePower);
                w.f32v(k.bx1); w.f32v(k.by1); w.f32v(k.bx2); w.f32v(k.by2);
                w.u32v(static_cast<u32>(k.values.size()));
                for (f32 f : k.values) w.f32v(f);
            }
        }
    }
}

void read_effect(ByteReader& r, EffectInstance& e) {
    e.id = r.u32v();
    e.type = r.u32v();
    e.enabled = r.boolv();
    {
        const u8 panel = r.u8v();
        e.expanded = (panel & 1u) != 0;
        e.sectionsFlipped = static_cast<u8>(panel >> 1);
    }
    const u32 paramCount = r.u32v();
    // The full-body Headbop rig stores 260 bounded parameter slots.
    if (paramCount > 1024) { r.skip_to_end(); return; }
    e.params.resize(paramCount);
    for (ParamSlot& s : e.params) {
        for (f32& f : s.constant.v) f = r.f32v();
        s.constant.ref = r.u64v();
        s.expression = r.u32v();
        const u8 src = r.u8v();
        s.source = src <= static_cast<u8>(ParamSource::Expression) ? static_cast<ParamSource>(src)
                                                                   : ParamSource::Constant;
    }
    // v76: o "Trocar textura 3D" ganhou deslocamento, giro e rolar NO FIM
    // (Object3DEffects.cpp). A instância de um projeto antigo recebe os
    // padrões (zeros): desenha igual e o painel 3D mostra as réguas novas.
    if ((e.type == effect_type_id(effect_keys::kPart3DTexture) && e.params.size() >= 4)
        || (e.type == effect_type_id(effect_keys::kPart3DTransform) && e.params.size() >= 8)
        // Rig 2D de rosto: o olhar, piscar sozinho e "Vida" (Aurea Live2D) entraram no fim.
        || (e.type == effect_type_id("aurea.rig.part") && e.params.size() >= 6)
        || (e.type == effect_type_id("aurea.rig.face") && e.params.size() >= 23)) {
        if (const ParameterRegistry* specs = expr::builtin_effects().params(e.type); specs && e.params.size() < specs->count()) {
            EffectInstance defaults;
            initialize_instance(defaults, *specs);
            for (usize p = e.params.size(); p < specs->count() && p < defaults.params.size(); ++p) e.params.push_back(defaults.params[p]);
        }
    }
    const u32 curveCount = r.u32v();

    if (curveCount > 64) { r.skip_to_end(); return; }
    e.curves.resize(curveCount);
    for (CurveData& c : e.curves) {
        for (auto& ch : c.channel) {
            const u32 n = r.u32v();
            if (n > 4096) { r.skip_to_end(); return; }
            ch.resize(n);
            for (CurveData::Point& p : ch) { p.x = r.f32v(); p.y = r.f32v(); }
        }
    }
    const u32 gradientCount = r.u32v();
    if (gradientCount > 64) { r.skip_to_end(); return; }
    e.gradients.resize(gradientCount);
    for (GradientData& g : e.gradients) {
        const u32 n = r.u32v();
        if (n > 4096) { r.skip_to_end(); return; }
        g.stops.resize(n);
        for (GradientStop& s : g.stops) { s.position = r.f32v(); s.color = r.vec4(); }
    }
    e.mask = MaskId::unpack(r.u64v());
    if (e.type == effect_type_id(kMeshWarpKey)) {
        const u32 meshCount = r.u32v();
        if (meshCount > 4) { r.fail(); return; }
        constexpr u32 kMaxValues = mesh_warp::value_count(kMeshWarpMaxDivisions, kMeshWarpMaxDivisions);
        auto readValues = [&](std::vector<f32>& v) {
            const u32 n = r.u32v();
            if (n > kMaxValues || r.remaining() < static_cast<u64>(n) * 4) { r.fail(); return false; }
            v.resize(n);
            for (f32& f : v) { f = r.f32v(); if (!std::isfinite(f)) f = 0.0f; }
            return true;
        };
        e.meshes.resize(meshCount);
        for (MeshWarpData& m : e.meshes) {
            m.rows = r.u32v();
            m.cols = r.u32v();
            if (!readValues(m.values)) return;
            const u32 nk = r.u32v();
            if (nk > kMeshWarpMaxKeys) { r.fail(); return; }
            m.keys.resize(nk);
            for (MeshWarpKey& k : m.keys) {
                k.frame = r.i64v();
                k.interp = std::min<u8>(r.u8v(), 2);
                if (g_readingTimelineVersion >= 49) {
                    const u8 curve = r.u8v();
                    k.curve = curve <= static_cast<u8>(kLastInterpolation) ? curve : kMeshCurveLegacy;
                    k.easePower = clamp_ease_power(r.u8v());
                    k.bx1 = r.f32v(); k.by1 = r.f32v(); k.bx2 = r.f32v(); k.by2 = r.f32v();
                    if (!std::isfinite(k.bx1) || !std::isfinite(k.by1) || !std::isfinite(k.bx2) || !std::isfinite(k.by2)) {
                        k.bx1 = 0.33f; k.by1 = 0.0f; k.bx2 = 0.67f; k.by2 = 1.0f;
                    }
                }
                if (!readValues(k.values)) return;
            }
            std::stable_sort(m.keys.begin(), m.keys.end(),
                             [](const MeshWarpKey& a, const MeshWarpKey& b) { return a.frame < b.frame; });
        }
    }
}

void write_mask(ByteWriter& w, const Mask& m) {
    w.u32v(m.id);
    w.str(m.name);
    w.u8v(static_cast<u8>(m.operation));
    w.boolv(m.inverted);
    w.f32v(m.feather);
    w.f32v(m.expansion);
    w.f32v(m.opacity);
    w.boolv(m.closed);
    w.u32v(static_cast<u32>(m.points.size()));
    for (const MaskPoint& p : m.points) {
        w.vec2(p.position);
        w.vec2(p.inTangent);
        w.vec2(p.outTangent);
    }
    w.u32v(m.previewPointLimit);
}

void read_mask(ByteReader& r, Mask& m) {
    m.id = r.u32v();
    m.name = r.str();
    m.operation = checked_enum(r.u8v(), kLastMaskOperation, MaskOperation::Add);
    m.inverted = r.boolv();
    m.feather = r.f32v();
    m.expansion = r.f32v();
    m.opacity = r.f32v();
    m.closed = r.boolv();
    const u32 count = r.u32v();
    m.points.clear();
    // Uma máscara com mais pontos que isso não é útil e indica corrupção.
    if (count > 100000u) { r.skip_to_end(); return; }
    m.points.reserve(count);
    for (u32 i = 0; i < count && r.good(); ++i) {
        MaskPoint p;
        p.position = r.vec2();
        p.inTangent = r.vec2();
        p.outTangent = r.vec2();
        m.points.push_back(p);
    }
    m.previewPointLimit = r.u32v();
    // O cache da máscara é derivado; a chave gravada não vale porque a
    // rasterização depende da GPU desta sessão.
    m.cacheKey = 0;
}

void write_motion_track(ByteWriter& w, const tracking::MotionTrackData& d) {
    w.u32v(static_cast<u32>(d.tool)); w.u32v(static_cast<u32>(d.model));
    w.u32v(d.sourceW); w.u32v(d.sourceH); w.u32v(d.analysisW); w.u32v(d.analysisH);
    w.u32v(d.lost); w.u32v(d.reacquired); w.u32v(d.pointCount); w.f64v(d.fps);
    w.u32v(static_cast<u32>(d.path.size()));
    for (usize i=0;i<d.path.size();++i) {
        w.i64v(d.localFrames[i]); w.i64v(d.sourceUs[i]);
        const auto& p=d.path[i]; w.boolv(p.valid); w.f32v(p.confidence); w.f32v(p.rms); w.u32v(p.inliers);
        for (auto v:p.path.m) w.f64v(v);
        for (auto q:d.points[i]) w.vec2(q);
    }
}
std::shared_ptr<const tracking::MotionTrackData> read_motion_track(ByteReader& r) {
    auto d=std::make_shared<tracking::MotionTrackData>();
    const auto tool=r.u32v(),model=r.u32v();d->tool=static_cast<tracking::MotionTool>(tool);d->model=static_cast<tracking::MotionModel>(model);
    d->sourceW=r.u32v();d->sourceH=r.u32v();d->analysisW=r.u32v();d->analysisH=r.u32v();
    d->lost=r.u32v();d->reacquired=r.u32v();d->pointCount=r.u32v();d->fps=r.f64v();const auto n=r.u32v();
    if(tool>4||model>3||d->pointCount!=(tool==0?1u:tool==1?2u:tool==4?0u:4u)||n<2||n>tracking::kMaxMotionTrackFrames||d->lost>n||!std::isfinite(d->fps)||d->fps<=0||d->fps>1000||
       !d->sourceW||!d->sourceH||d->sourceW>65536||d->sourceH>65536||!d->analysisW||!d->analysisH||d->analysisW>d->sourceW||d->analysisH>d->sourceH||r.remaining()<static_cast<u64>(n)*133){r.fail();return {};}
    d->path.resize(n);d->localFrames.resize(n);d->sourceUs.resize(n);d->points.resize(n);
    for(u32 i=0;i<n;++i){
        d->localFrames[i]=r.i64v();d->sourceUs[i]=r.i64v();auto& p=d->path[i];p.valid=r.boolv();p.confidence=r.f32v();p.rms=r.f32v();p.inliers=r.u32v();
        if(d->localFrames[i]<0||d->localFrames[i]>2147483646||d->sourceUs[i]<0||!std::isfinite(p.confidence)||p.confidence<0||p.confidence>1||!std::isfinite(p.rms)||p.rms<0){r.fail();return {};}
        for(auto& v:p.path.m){v=r.f64v();if(!std::isfinite(v)){r.fail();return {};}}
        for(auto& q:d->points[i]){q=r.vec2();if(!tracking::Tracks2D::present(q)){r.fail();return {};}}
        if(i&&std::abs(d->localFrames[i]-d->localFrames[i-1])!=1){r.fail();return {};}
        if(i>1&&(d->localFrames[i]-d->localFrames[i-1])!=(d->localFrames[1]-d->localFrames[0])){r.fail();return {};}
    }
    if(d->lost!=std::count_if(d->path.begin(),d->path.end(),[](const auto& p){return !p.valid;})){r.fail();return {};}
    return d;
}

void write_camera_track(ByteWriter& w, const tracking::CameraTrackData& d) {
    w.u64v(d.cacheKey); w.u32v(d.mode);
    w.u32v(d.frames); w.u32v(d.analysisW); w.u32v(d.analysisH);
    for (i64 us : d.sourceUs) w.i64v(us);
    const auto& s = d.solution;
    w.boolv(s.ok); w.boolv(s.rotationOnly); w.f32v(s.fovY);
    w.u32v(s.tracks); w.u32v(s.inliers); w.u32v(s.framesSolved);
    w.f32v(s.rmsError); w.f32v(s.confidence); w.str(s.failure);
    w.u32v(static_cast<u32>(s.poses.size()));
    for (const auto& p : s.poses) {
        w.boolv(p.valid);
        for (f64 v : p.R) w.f64v(v);
        for (f64 v : p.t) w.f64v(v);
    }
    w.u32v(static_cast<u32>(s.points.size()));
    for (Vec3 p : s.points) w.vec3(p);
    w.u32v(static_cast<u32>(d.tracks.pos.size()));
    for (usize t = 0; t < d.tracks.pos.size(); ++t) {
        w.u8v(t < s.trackSolved.size() ? s.trackSolved[t] : 0);
        const auto& row = d.tracks.pos[t];
        u32 count = 0;
        for (Vec2 p : row) if (tracking::Tracks2D::present(p)) ++count;
        w.u32v(count);
        // Sparse observations: absent frames consume no coordinates on disk.
        for (u32 f = 0; f < row.size(); ++f) if (tracking::Tracks2D::present(row[f])) {
            w.u16v(static_cast<u16>(f)); w.vec2(row[f]);
        }
    }
}

std::shared_ptr<const tracking::CameraTrackData> read_camera_track(ByteReader& r) {
    auto d = std::make_shared<tracking::CameraTrackData>();
    d->cacheKey = r.u64v(); d->mode = r.u32v();
    d->frames = r.u32v(); d->analysisW = r.u32v(); d->analysisH = r.u32v();
    if (!r.good() || d->frames < 10 || d->frames > tracking::kMaxCameraTrackFrames ||
        !d->analysisW || !d->analysisH || d->analysisW > 8192 || d->analysisH > 8192 || d->mode > 2 ||
        r.remaining() < d->frames * sizeof(i64)) { r.fail(); return {}; }
    d->sourceUs.resize(d->frames);
    for (i64& us : d->sourceUs) { us = r.i64v(); if (us < 0) { r.fail(); return {}; } }
    auto& s = d->solution;
    s.ok = r.boolv(); s.rotationOnly = r.boolv(); s.fovY = r.f32v();
    s.tracks = r.u32v(); s.inliers = r.u32v(); s.framesSolved = r.u32v();
    s.rmsError = r.f32v(); s.confidence = r.f32v(); s.failure = r.str();
    const u32 poses = r.u32v();
    if (!r.good() || poses != d->frames || !std::isfinite(s.fovY) || s.fovY <= 0 || s.fovY >= kPi ||
        !std::isfinite(s.rmsError) || s.rmsError < 0 || !std::isfinite(s.confidence) || s.confidence < 0 || s.confidence > 1 ||
        s.framesSolved > d->frames || r.remaining() < static_cast<u64>(poses) * 97) { r.fail(); return {}; }
    s.poses.resize(poses);
    for (auto& p : s.poses) {
        p.valid = r.boolv();
        for (f64& v : p.R) { v = r.f64v(); if (!std::isfinite(v)) { r.fail(); return {}; } }
        for (f64& v : p.t) { v = r.f64v(); if (!std::isfinite(v)) { r.fail(); return {}; } }
    }
    const u32 points = r.u32v();
    if (points > 100000 || r.remaining() < static_cast<u64>(points) * 12) { r.fail(); return {}; }
    s.points.resize(points);
    for (Vec3& p : s.points) {
        p = r.vec3();
        if (!std::isfinite(p.x) || !std::isfinite(p.y) || !std::isfinite(p.z)) { r.fail(); return {}; }
    }
    const u32 tracks = r.u32v();
    if (tracks > 100000 || static_cast<u64>(tracks) * d->frames > tracking::kMaxCameraTrackCells ||
        r.remaining() < static_cast<u64>(tracks) * 5) { r.fail(); return {}; }
    d->tracks.frames = d->frames; d->tracks.width = d->analysisW; d->tracks.height = d->analysisH;
    d->tracks.pos.resize(tracks); s.trackSolved.resize(tracks);
    u32 solved = 0;
    for (u32 t = 0; t < tracks; ++t) {
        s.trackSolved[t] = r.u8v(); solved += s.trackSolved[t] ? 1 : 0;
        const u32 count = r.u32v();
        if (s.trackSolved[t] > 1 || count > d->frames || r.remaining() < static_cast<u64>(count) * 10) { r.fail(); return {}; }
        auto& row = d->tracks.pos[t]; row.assign(d->frames, Vec2{NAN, NAN});
        i32 previous = -1;
        for (u32 i = 0; i < count; ++i) {
            const u32 frame = r.u16v(); const Vec2 p = r.vec2();
            if (frame >= d->frames || static_cast<i32>(frame) <= previous || !tracking::Tracks2D::present(p) ||
                p.x < 0 || p.y < 0 || p.x >= d->analysisW || p.y >= d->analysisH) { r.fail(); return {}; }
            row[frame] = p; previous = static_cast<i32>(frame);
        }
    }
    if (!r.good() || (!s.rotationOnly && solved != points) || s.inliers != solved || s.tracks > tracks ||
        s.framesSolved != std::count_if(s.poses.begin(), s.poses.end(), [](const auto& p) { return p.valid; })) { r.fail(); return {}; }
    return d;
}

// v50: o que o solve da câmera ganhou (tomada, método, lente, zoom, erros).
void write_camera_lens(ByteWriter& w, const tracking::CameraTrackData& d) {
    const auto& s = d.solution;
    w.u8v(s.shotType); w.u8v(s.method);
    w.f32v(s.k1); w.f32v(s.k2);
    w.u8v(static_cast<u8>((s.lensSolved ? 1u : 0u) | (s.k2Solved ? 2u : 0u)));
    w.f32v(s.averageErrorPx);
    w.u32v(static_cast<u32>(s.frameFovY.size()));
    for (f32 v : s.frameFovY) w.f32v(v);
    w.u32v(static_cast<u32>(s.frameErrorPx.size()));
    for (f32 v : s.frameErrorPx) w.f32v(v);
}

std::shared_ptr<const tracking::CameraTrackData> read_camera_lens(ByteReader& r, const tracking::CameraTrackData& base) {
    auto d = std::make_shared<tracking::CameraTrackData>(base);
    auto& s = d->solution;
    s.shotType = r.u8v(); s.method = r.u8v();
    s.k1 = r.f32v(); s.k2 = r.f32v();
    const u8 flags = r.u8v();
    s.lensSolved = (flags & 1u) != 0; s.k2Solved = (flags & 2u) != 0;
    s.averageErrorPx = r.f32v();
    const u32 fovs = r.u32v();
    if (!r.good() || s.shotType > 2 || s.method > 3 || !std::isfinite(s.k1) || !std::isfinite(s.k2) || std::fabs(s.k1) > 2 ||
        std::fabs(s.k2) > 2 || !std::isfinite(s.averageErrorPx) || s.averageErrorPx < 0 || (fovs != 0 && fovs != d->frames) ||
        r.remaining() < static_cast<u64>(fovs) * 4 + 4) { r.fail(); return {}; }
    s.frameFovY.resize(fovs);
    for (f32& v : s.frameFovY) { v = r.f32v(); if (!std::isfinite(v) || v <= 0 || v >= kPi) { r.fail(); return {}; } }
    const u32 errors = r.u32v();
    if (!r.good() || (errors != 0 && errors != d->frames) || r.remaining() < static_cast<u64>(errors) * 4) { r.fail(); return {}; }
    s.frameErrorPx.resize(errors);
    for (f32& v : s.frameErrorPx) { v = r.f32v(); if (!std::isfinite(v) || v < -1.0f) { r.fail(); return {}; } }
    return d;
}

void write_layer(ByteWriter& w, const Layer& l, u32 timelineVersion) {
    w.u8v(static_cast<u8>(l.kind));
    w.str(l.name);

    w.i64v(l.start.value);
    w.i64v(l.end.value);
    w.i64v(l.offset.value);
    write_track(w, l.timeRemap);
    w.boolv(l.timeRemapEnabled);

    w.u64v(l.parent.pack());
    w.u32v(l.zOrder);
    w.u16v(static_cast<u16>(l.blendMode));
    w.boolv(l.visible);
    w.boolv(l.locked);
    w.boolv(l.solo);
    w.boolv(l.threeD);

    w.u64v(l.source.pack());
    w.u64v(l.nested.composition.pack());
    w.boolv(l.nested.collapsed);

    // Transform
    w.vec3(l.transform.position);
    w.vec3(l.transform.scale);
    w.vec3(l.transform.rotation);
    w.vec3(l.transform.anchor);
    w.f32v(l.transform.opacity);
    w.f32v(l.transform.skewX);
    w.f32v(l.transform.skewY);
    w.f32v(l.transform.motionBlurAmount);
    w.boolv(l.transform.motionBlurEnabled);

    // Tracks
    w.u32v(l.tracks.size());
    for (u32 i = 0; i < l.tracks.size(); ++i) write_track(w, l.tracks.at(i));

    // Efeitos
    w.u32v(static_cast<u32>(l.effects.size()));
    for (const EffectInstance& e : l.effects) write_effect(w, e);

    // Máscaras
    w.u32v(static_cast<u32>(l.masks.size()));
    for (const Mask& m : l.masks) write_mask(w, m);

    // Específico de tipo — gravado sempre, mesmo quando não se aplica. É mais
    // bytes e muito menos código de migração, e o custo é de dezenas de bytes
    // por layer.
    w.str(l.text.content);
    w.u64v(l.text.font.pack());
    w.f32v(l.text.size);
    w.vec4(l.text.color);
    w.f32v(l.text.strokeWidth);
    w.vec4(l.text.strokeColor);
    w.u32v(l.text.alignment);
    w.f32v(l.text.lineHeight);
    w.f32v(l.text.tracking);
    w.boolv(l.text.rtl);
    w.boolv(l.text.autoSize);
    w.rect(l.text.box);

    w.u32v(l.shape.shapeType);
    w.rect(l.shape.bounds);
    w.f32v(l.shape.cornerRadius);
    w.f32v(l.shape.points);
    w.f32v(l.shape.innerRadius);
    w.vec4(l.shape.fillColor);
    w.vec4(l.shape.strokeColor);
    w.f32v(l.shape.strokeWidth);
    w.boolv(l.shape.filled);
    // B4: o trim das formas paramétricas saiu do modelo; os 4 campos ficam no
    // arquivo com os padrões (início 0, fim 1, deslocamento 0, desligado).
    w.f32v(0.0f);
    w.f32v(1.0f);
    w.f32v(0.0f);
    w.boolv(false);
    w.u32v(static_cast<u32>(l.shape.path.size()));
    for (const Vec2& p : l.shape.path) w.vec2(p);

    w.f32v(l.camera.fov);
    w.f32v(l.camera.focalLength);
    w.f32v(l.camera.nearPlane);
    w.f32v(l.camera.farPlane);
    w.f32v(l.camera.focusDistance);
    w.f32v(l.camera.aperture);
    w.boolv(l.camera.active);

    w.u8v(static_cast<u8>(l.light.kind));
    w.vec4(l.light.color);
    w.f32v(l.light.intensity);
    w.f32v(l.light.range);
    w.f32v(l.light.coneAngle);
    w.f32v(l.light.penumbra);
    w.boolv(l.light.castShadows);
    w.f32v(l.light.shadowBias);

    w.u64v(l.model.scene.pack());
    w.i32v(l.model.animationClip);
    w.f32v(l.model.timeScale);
    w.boolv(l.model.castShadows);
    w.boolv(l.model.receiveShadows);
    w.i32v(l.model.forcedLod);
    w.f32v(l.model.unitScale);
    w.f32v(l.model.pivot.x);
    w.f32v(l.model.pivot.y);
    w.f32v(l.model.pivot.z);

    w.u32v(l.particles.emitterType);
    w.f32v(l.particles.rate);
    w.f32v(l.particles.lifetime);
    w.vec3(l.particles.gravity);
    w.f32v(l.particles.startSize);
    w.f32v(l.particles.endSize);
    w.f32v(l.particles.startOpacity);
    w.f32v(l.particles.endOpacity);
    w.f32v(l.particles.speed);
    w.f32v(l.particles.spread);
    w.u32v(l.particles.maxParticles);
    w.u32v(l.particles.blendMode);
    w.boolv(l.particles.collideEnvironment);

    w.f32v(l.gain);
    w.f32v(l.pan);
    w.boolv(l.muted);
    w.i64v(l.fadeIn.value);
    w.i64v(l.fadeOut.value);

    w.u32v(l.nextEffectId);
    w.u32v(l.nextMaskId);
    // v3
    w.f32v(l.speed);
    w.boolv(l.reversed);
    // v6
    w.boolv(l.motionBlur);
    // v7
    w.vec4(l.particles.startColor);
    w.vec4(l.particles.endColor);
    w.f32v(l.particles.direction);
    w.u32v(l.particles.seed);
    w.f32v(l.particles.emitterSize.x);
    w.f32v(l.particles.emitterSize.y);
    w.f32v(l.particles.emitterOffset.x);
    w.f32v(l.particles.emitterOffset.y);
    // v8
    if (timelineVersion >= kCutPresetTimelineVersion) {
        w.u16v(l.transitionIn);
        w.u16v(l.transitionOut);
    } else {
        w.u8v(static_cast<u8>(l.transitionIn));
        w.u8v(static_cast<u8>(l.transitionOut));
    }
    w.u32v(l.transitionInFrames);
    w.u32v(l.transitionOutFrames);
    // v9
    w.u32v(l.echoCount);
    w.f32v(l.echoDelay);
    w.f32v(l.echoDecay);
    w.f32v(l.rgbDelay);
    // v10
    w.u8v(l.frameBlend);
    // v11
    w.f32v(l.vectorBlur);
    // v12
    w.str(l.text.fontFamily);
    w.u32v(l.text.fontWeight);
    w.boolv(l.text.fontItalic);
    w.str(l.text.fontPath);
    // v13: rich text, caixa, fundo, sombra
    w.u32v(l.text.boxMode);
    w.u32v(static_cast<u32>(l.text.spans.size()));
    for (const TextSpan& sp : l.text.spans) {
        w.u32v(sp.start);
        w.u32v(sp.end);
        w.boolv(sp.hasColor);
        w.vec4(sp.color);
        w.u32v(sp.weight);
        w.f32v(sp.scale);
    }
    w.boolv(l.text.background);
    w.vec4(l.text.backgroundColor);
    w.f32v(l.text.backgroundPadding);
    w.f32v(l.text.backgroundRadius);
    w.boolv(l.text.shadow);
    w.vec4(l.text.shadowColor);
    w.f32v(l.text.shadowOffset.x);
    w.f32v(l.text.shadowOffset.y);
    w.f32v(l.text.shadowBlur);
    // v14: animadores de texto
    w.u32v(static_cast<u32>(l.text.animators.size()));
    for (const TextAnimator& a : l.text.animators) {
        w.str(a.name);
        w.boolv(a.enabled);
        const TextSelector& s = a.selector;
        w.u32v(s.basedOn); w.u32v(s.type); w.u32v(s.shape); w.boolv(s.randomOrder); w.u32v(static_cast<u32>(s.seed));
        w.f32v(s.start); w.f32v(s.end); w.f32v(s.offset); w.f32v(s.amount); w.f32v(s.easeHigh); w.f32v(s.easeLow); w.f32v(s.wiggleRate);
        w.u32v(a.props);
        w.f32v(a.position.x); w.f32v(a.position.y); w.f32v(a.position.z);
        w.f32v(a.scale.x); w.f32v(a.scale.y);
        w.f32v(a.rotation.x); w.f32v(a.rotation.y); w.f32v(a.rotation.z);
        w.f32v(a.opacity); w.f32v(a.tracking); w.f32v(a.blur); w.f32v(a.skew); w.f32v(a.strokeWidth); w.f32v(a.charOffset);
        w.vec4(a.fill); w.vec4(a.stroke);
    }
    // v15: legenda de qual camada
    w.u64v(l.text.captionSource);
    // v16: camada de ajuste, guia e etiqueta de cor
    w.boolv(l.adjustment);
    w.boolv(l.guide);
    w.u8v(l.label);
    // v17: track matte e caminho animado das máscaras (na ordem de l.masks)
    w.u64v(l.matteSource.pack());
    w.u8v(static_cast<u8>(l.matteMode));
    w.u32v(static_cast<u32>(l.masks.size()));
    for (const Mask& m : l.masks) {
        w.u32v(static_cast<u32>(m.pathKeys.size()));
        for (const MaskPathKey& k : m.pathKeys) {
            w.i64v(k.frame);
            w.u8v(k.interp);
            w.u32v(static_cast<u32>(k.points.size()));
            for (const MaskPoint& pt : k.points) {
                w.vec2(pt.position);
                w.vec2(pt.inTangent);
                w.vec2(pt.outTangent);
            }
            // v56: a curva do trecho.
            w.u8v(k.curve);
            w.u8v(k.easePower);
            w.f32v(k.bx1); w.f32v(k.by1); w.f32v(k.bx2); w.f32v(k.by2);
        }
    }
    // v18: expressões por trilha (a chave da trilha + ligada + fonte). Só as
    // trilhas que têm expressão; o programa é recompilado na leitura.
    u32 exprCount = l.timeRemap.expression ? 1u : 0u;
    for (u32 i = 0; i < l.tracks.size(); ++i) exprCount += l.tracks.at(i).expression ? 1u : 0u;
    w.u32v(exprCount);
    auto writeExpr = [&](const Track& t, u8 where) {
        w.u8v(where);   // 0 = TrackSet, 1 = time remap
        w.u16v(static_cast<u16>(t.property));
        w.u32v(t.effectIndex);
        w.u32v(t.effectParamIndex);
        w.boolv(t.expressionEnabled);
        w.str(t.expression->source);
    };
    if (l.timeRemap.expression) writeExpr(l.timeRemap, 1);
    for (u32 i = 0; i < l.tracks.size(); ++i) {
        if (l.tracks.at(i).expression) writeExpr(l.tracks.at(i), 0);
    }
    // v19: camada vetorial (o documento em floats, o mesmo codec da UI) e texto no caminho
    {
        std::vector<f32> doc;
        std::string names;
        vector::encode_document(l.shape.vector, doc, names);
        w.str(names);
        w.u32v(static_cast<u32>(doc.size()));
        for (f32 v : doc) w.f32v(v);
        w.u64v(l.text.pathLayer);
        w.f32v(l.text.pathOffset);
        w.boolv(l.text.pathPerpendicular);
        w.boolv(l.text.pathReverse);
    }
    // v20: Aurea Particular. O sistema de particulas deixou de ser uma taxonomia
    // de tres presets fixos e virou UM sistema parametrizavel — emissor, fisica,
    // rastro, aux e colisao. Os tres nomes antigos (Faiscas/Neve/Poeira de luz)
    // continuam existindo como PRESET, nao como sistema separado.
    w.u32v(l.particles.emitterType);
    w.f32v(l.particles.emitterRadius);
    w.f32v(l.particles.emitterRotation);
    w.f32v(l.particles.emitterDepth);
    w.u32v(l.particles.gridX);
    w.u32v(l.particles.gridY);
    w.boolv(l.particles.emitFill);
    w.u32v(l.particles.burst);
    w.f32v(l.particles.lifeRandom);
    w.f32v(l.particles.speedRandom);
    w.f32v(l.particles.inheritVelocity);
    w.u32v(l.particles.particleType);
    w.f32v(l.particles.softness);
    w.f32v(l.particles.rotation);
    w.f32v(l.particles.rotationRandom);
    w.f32v(l.particles.spin);
    w.f32v(l.particles.drag);
    w.vec3(l.particles.wind);
    w.f32v(l.particles.turbulence);
    w.f32v(l.particles.turbulenceScale);
    w.f32v(l.particles.turbulenceSpeed);
    w.f32v(l.particles.vortex);
    w.f32v(l.particles.attractor);
    w.f32v(l.particles.trailLength);
    w.f32v(l.particles.trailTaper);
    w.u32v(l.particles.auxCount);
    w.f32v(l.particles.auxAt);
    w.f32v(l.particles.auxLife);
    w.f32v(l.particles.auxSpeed);
    w.f32v(l.particles.auxSize);
    w.f32v(l.particles.auxSpread);
    w.vec4(l.particles.auxColor);
    w.u32v(l.particles.collision);
    w.f32v(l.particles.collisionY);
    w.f32v(l.particles.collisionBounce);
    // v21: Aurea Particular completo (espaço, fonte do emissor, textura/malha,
    // aleatórios, colisão esfera/caixa, curvas ao longo da vida).
    const ParticleData& pp = l.particles;
    w.u32v(pp.emitterSpace);
    w.u32v(pp.emitFrom);
    w.u64v(pp.emitterSource);
    w.u64v(pp.textureAsset);
    w.u64v(pp.meshSource);
    w.f32v(pp.auxProbability);
    w.f32v(pp.trailWidth);
    w.f32v(pp.trailOpacity);
    w.f32v(pp.sizeRandom);
    w.f32v(pp.opacityRandom);
    w.f32v(pp.colorRandom);
    w.vec3(pp.collisionCenter);
    w.f32v(pp.collisionRadius);
    w.vec3(pp.collisionBox);
    w.f32v(pp.meshScale);
    w.boolv(pp.meshLit);
    w.u32v(pp.colorStopCount);
    for (u32 i = 0; i < pp.colorStopCount; ++i) w.vec4(pp.colorStops[i]);
    w.u32v(pp.sizeCurveCount);
    for (u32 i = 0; i < pp.sizeCurveCount; ++i) { w.f32v(pp.sizeCurve[i].x); w.f32v(pp.sizeCurve[i].y); }
    w.u32v(pp.opacityCurveCount);
    for (u32 i = 0; i < pp.opacityCurveCount; ++i) { w.f32v(pp.opacityCurve[i].x); w.f32v(pp.opacityCurve[i].y); }
    // v22: ambiente por objeto (a luz que o objeto usa é dele, não do projeto).
    w.u32v(l.environmentSource);
    w.u64v(l.environmentAsset);
    w.f32v(l.environmentIntensity);
    w.f32v(l.environmentExposure);
    w.f32v(l.environmentRotation);
    w.boolv(l.environmentBackground);
    // v23: retired remap aliases remain recoverable, but cannot create ghost keys.
    w.boolv(l.timeRemapLegacyMigrated);
    w.u32v(static_cast<u32>(l.timeRemapLegacyTracks.size()));
    for (const Track& track : l.timeRemapLegacyTracks) {
        write_track(w, track);
        w.boolv(track.expressionEnabled);
        w.str(track.expression ? track.expression->source : std::string{});
    }
    // v24: material factors belong to the object, not its shared scene asset.
    w.u32v(static_cast<u32>(l.model.materials.size()));
    for (const MaterialOverride& material : l.model.materials) {
        w.u32v(material.materialIndex);
        w.u32v(material.mask);
        w.vec4(material.baseColor);
        w.f32v(material.metallic);
        w.f32v(material.roughness);
        if (timelineVersion >= kMaterialFinishTimelineVersion) w.u32v(material.finishProfile);
    }
    // v25: one caption track with timed words; old text layers remain readable.
    w.u32v(l.captionOptions.style); w.boolv(l.captionOptions.highlight); w.vec4(l.captionOptions.highlightColor);
    w.u32v(static_cast<u32>(l.captions.size()));
    for (const auto& segment : l.captions) {
        w.u64v(segment.id); w.i64v(segment.start); w.i64v(segment.end); w.str(segment.text);
        w.u32v(static_cast<u32>(segment.words.size()));
        for (const auto& word : segment.words) { w.str(word.text); w.i64v(word.start); w.i64v(word.end); }
    }
    // v27: exact 3D parent bind space, independent of animated TRS.
    w.boolv(l.hasParentBasis);
    if (l.hasParentBasis) for (const Vec4& column : l.parentBasis.col) w.vec4(column);
    // v28: portable camera analysis and generated-layer provenance.
    w.boolv(l.cameraTrack != nullptr);
    if (l.cameraTrack) write_camera_track(w, *l.cameraTrack);
    w.u64v(l.cameraTrackSource.pack()); w.u64v(l.cameraTrackKey);
    w.boolv(l.motionTrack != nullptr);
    if (l.motionTrack) write_motion_track(w, *l.motionTrack);
    w.vec2(l.camera.trackingSourceSize);
    w.u32v(l.motionTrackEffect);
    if(l.cameraTrack)for(const auto& c:l.cameraTrack->sceneCalibration.col)w.vec4(c);
    if(l.cameraTrack)w.u64v(l.cameraTrack->sourceSignature);
    if(l.motionTrack)w.u64v(l.motionTrack->sourceSignature);
    // v33: lente da câmera 3D (profundidade de campo e força do desfoque).
    w.boolv(l.camera.dofEnabled);
    w.f32v(l.camera.blurAmount);
    // v34: linha magnética da camada (edição de vídeo por faixa) e a linha a
    // que o trecho pertence — o split dá a MESMA linha aos dois pedaços.
    w.boolv(l.magneticTrack);
    w.u32v(l.trackId);
    // v36: animadores de camada (entrada/saída/wiggle), camadas afetadas pelo
    // ajuste e a câmera que atravessa o grupo.
    w.u32v(static_cast<u32>(l.layerAnimators.size()));
    for (const LayerAnimator& a : l.layerAnimators) {
        w.str(a.name);
        w.boolv(a.enabled);
        // Loop no bit alto do byte da curva: leitor antigo lê curva 3 e segue.
        w.u8v(a.unit); w.boolv(a.exit); w.u8v(static_cast<u8>(std::min<u8>(a.ease, 3) | (a.loop ? 0x80u : 0u)));
        w.boolv(a.scaleSeparated);
        w.u32v(a.wiggleSeed);
        for (f32 v : {a.progress, a.strength, a.delayMs, a.fromOpacity, a.fromPosX, a.fromPosY, a.fromScale, a.fromScaleY,
                      a.fromRotation, a.fromRotX, a.fromRotY, a.fromTracking, a.wigglePosX, a.wigglePosY, a.wiggleScale,
                      a.wiggleRotation, a.wiggleSpeed, a.wiggleHold})
            w.f32v(v);
    }
    w.u8v(l.adjustmentScope);
    w.boolv(l.nested.cameraPassThrough);
    // v37: as camadas escolhidas do ajuste (escopo 2).
    w.u32v(static_cast<u32>(l.adjustmentTargets.size()));
    for (LayerId t : l.adjustmentTargets) w.u64v(t.pack());
    // v38: rig 2D (juntas: id, pai, posição de montagem). A pose está nas
    // trilhas RigBone, que já viajam com as outras.
    w.u32v(l.rig.nextJointId);
    w.u32v(static_cast<u32>(l.rig.joints.size()));
    for (const RigJoint& j : l.rig.joints) {
        w.u32v(j.id);
        w.u32v(j.parent);
        w.vec2(j.pos);
    }
    // v39: manter o tom do áudio (remapeamento/velocidade).
    w.boolv(l.keepPitch);
    w.f32v(l.light.shadowStrength);
    // v43: mostrar interior (dupla face) do objeto 3D.
    w.u8v(static_cast<u8>(l.model.interior));
    // v44: parâmetros das formas paramétricas (shape::Param 7..14).
    w.f32v(l.shape.depth);
    w.f32v(l.shape.tip);
    w.f32v(l.shape.thickness);
    w.f32v(l.shape.sweep);
    w.f32v(l.shape.head);
    w.f32v(l.shape.shaft);
    w.f32v(l.shape.amplitude);
    w.f32v(l.shape.seed);
    // v45: "aceita luzes" da camada 2D no espaço 3D.
    w.boolv(l.acceptsLights);
    // v46: efeitos de imagem valem sobre o resultado 3D do modelo.
    w.boolv(l.modelEffects);
    // v47: preserve the camera's projection of 2D layers below it.
    w.boolv(l.camera.affectsLayersBelow);
    // v48: máscara de recorte (recortada pela camada abaixo).
    w.boolv(l.clipToBelow);
    // v49: texto no caminho completo (máscara como caminho, margem final,
    // forçar alinhamento e o layout antigo de projetos anteriores).
    w.u32v(l.text.pathMask);
    w.f32v(l.text.pathLastMargin);
    w.boolv(l.text.pathForceAlign);
    w.boolv(l.text.pathLegacyLayout);
    // v50: lente e zoom da análise de câmera (só quando a camada tem uma).
    if (l.cameraTrack) write_camera_lens(w, *l.cameraTrack);
    // Omega aparência — v51: papel de cada efeito (decorações de Borda e
    // sombra) e o preenchimento em degradê da forma.
    w.u32v(static_cast<u32>(l.effects.size()));
    for (const EffectInstance& e : l.effects) w.u8v(e.role);
    w.u8v(l.shape.fillKind);
    w.u8v(l.shape.gradType);
    w.vec4(l.shape.gradColor0);
    w.vec4(l.shape.gradColor1);
    w.vec2(l.shape.gradStart);
    w.vec2(l.shape.gradEnd);
    // v52 (0.3.6): textura de cada material (imagem ou camada), na ordem da
    // lista da v24 — o leitor já sabe quantos são.
    for (const MaterialOverride& material : l.model.materials) {
        w.u64v(material.textureImage);
        w.u64v(material.textureLayer);
    }
    // v53 (0.4.6): texto dinâmico (contador/timecode).
    w.boolv(l.text.dynamic);
    w.f64v(l.text.counterFrom);
    w.f64v(l.text.counterTo);
    w.u8v(l.text.counterDecimals);
    w.boolv(l.text.counterGrouping);
    w.u8v(l.text.counterEase);
    w.boolv(l.camera.parallel);
    w.boolv(l.loopMedia);
    w.u32v(static_cast<u32>(l.positionTangents.size()));
    for (const SpatialTangent& t : l.positionTangents) {
        w.i64v(t.time);
        w.f32v(t.in.x); w.f32v(t.in.y); w.f32v(t.in.z);
        w.f32v(t.out.x); w.f32v(t.out.y); w.f32v(t.out.z);
    }
    // v54 (0.4.6): o resto das opções da faixa de legendas — agrupamento,
    // caixa alta, altura, tamanho e a aparência própria (fonte, cores, fundo).
    const text::CaptionOptions& co = l.captionOptions;
    w.u32v(co.mode); w.u32v(co.maxWords); w.u32v(co.maxChars); w.u32v(co.maxLines);
    w.boolv(co.uppercase); w.boolv(co.breakOnPause);
    w.f32v(co.pauseSec); w.f32v(co.posY); w.f32v(co.sizeFrac);
    w.u32v(caption_look_word(co)); w.str(co.fontFamily); w.u32v(co.fontWeight); w.boolv(co.fontItalic); w.str(co.fontPath);
    w.vec4(co.fill); w.vec4(co.stroke); w.f32v(co.strokeFrac);
    w.boolv(co.box); w.vec4(co.boxColor); w.boolv(co.shadow);
    // v55 (0.4.6): estilo próprio de cada bloco (só a aparência), na ordem dos blocos.
    w.u32v(static_cast<u32>(l.captions.size()));
    for (const auto& segment : l.captions) {
        w.boolv(segment.look.has_value());
        if (!segment.look) continue;
        const text::CaptionOptions& b = *segment.look;
        w.u32v(b.style); w.boolv(b.highlight); w.boolv(b.uppercase); w.vec4(b.highlightColor);
        w.u32v(caption_look_word(b)); w.str(b.fontFamily); w.u32v(b.fontWeight); w.boolv(b.fontItalic); w.str(b.fontPath);
        w.vec4(b.fill); w.vec4(b.stroke); w.f32v(b.strokeFrac);
        w.boolv(b.box); w.vec4(b.boxColor); w.boolv(b.shadow);
    }
    // v57 (0.5.0): onda dos animadores de camada, na ordem dos animadores.
    w.u32v(static_cast<u32>(l.layerAnimators.size()));
    for (const LayerAnimator& a : l.layerAnimators) {
        w.u8v(a.waveShape);
        for (f32 v : {a.wavePosX, a.wavePosY, a.waveFreqX, a.waveFreqY, a.waveRotation, a.waveRotFreq, a.waveScale,
                      a.waveScaleFreq, a.waveOpacityLow, a.waveOpacityHigh, a.waveOpacityFreq, a.wavePhase})
            w.f32v(v);
    }
    // v59 (0.5.0): animador universal (o bloco v14 segue com os campos antigos).
    const auto write_selector = [&w](const TextSelector& s) {
        w.boolv(s.enabled); w.u32v(s.mode); w.u32v(s.units); w.boolv(s.lockDimensions);
        for (const f32 v : {s.smoothness, s.wiggleMin, s.wiggleMax, s.correlation, s.temporalPhase, s.spatialPhase,
                            s.exprAmount.x, s.exprAmount.y, s.exprAmount.z, s.overlap}) w.f32v(v);
    };
    w.u32v(static_cast<u32>(l.text.animators.size()));
    for (const TextAnimator& a : l.text.animators) {
        write_selector(a.selector);
        w.u32v(static_cast<u32>(a.moreSelectors.size()));
        for (const TextSelector& s : a.moreSelectors) {
            w.u32v(s.basedOn); w.u32v(s.type); w.u32v(s.shape); w.boolv(s.randomOrder); w.u32v(static_cast<u32>(s.seed));
            for (const f32 v : {s.start, s.end, s.offset, s.amount, s.easeHigh, s.easeLow, s.wiggleRate}) w.f32v(v);
            write_selector(s);
        }
        w.u32v(a.rig); w.u32v(a.rigAnchor); w.u32v(a.anchorGrouping); w.u32v(a.cursor); w.boolv(a.cursorBlink); w.u32v(a.charset); w.boolv(a.preserveSpace);
        for (const f32 v : {a.groupAlign.x, a.groupAlign.y, a.anchor.x, a.anchor.y, a.lineSpacing.x, a.lineSpacing.y, a.fillHue, a.fillSaturation,
                            a.fillBrightness, a.fillOpacity, a.randAmount, a.randEvolution, a.randSeed, a.letterSpacing, a.lineSpacingEm}) w.f32v(v);
    }
    // v60 (0.5.0): modelo de cada animador.
    for (const TextAnimator& a : l.text.animators) w.u32v(a.aeModel);
    // v58 (0.5.0): keyframe por ponto das máscaras.
    w.u32v(static_cast<u32>(l.masks.size()));
    for (const Mask& m : l.masks) {
        w.u32v(static_cast<u32>(m.pathKeys.size()));
        for (const MaskPathKey& k : m.pathKeys) {
            w.u32v(static_cast<u32>(k.pointMask.size()));
            for (const u8 on : k.pointMask) w.boolv(on != 0);
        }
    }
    // v77 (0.5.3): o resto das opções da legenda (só nas faixas de legenda).
    w.boolv(!l.captions.empty());
    if (!l.captions.empty()) {
        const text::CaptionOptions& o = l.captionOptions;
        w.f32v(o.minDurationSec); w.u32v(o.gapFrames); w.boolv(o.breakOnSentence);
        auto look = [&w](const text::CaptionOptions& x) {
            w.u32v(x.align); w.f32v(x.lineSpacing); w.f32v(x.boxPadding); w.f32v(x.boxRadius);
            w.vec4(x.shadowColor); w.f32v(x.shadowBlur);
        };
        look(o);
        w.u32v(static_cast<u32>(l.captions.size()));
        for (const auto& segment : l.captions) {
            w.boolv(segment.look.has_value());
            if (segment.look) look(*segment.look);
        }
    }
    w.boolv(l.model.unlitColors);
    w.boolv(l.force2D);
    w.boolv(l.maskOnComposition.has_value());
    if (l.maskOnComposition) for (Vec4 column : l.maskOnComposition->col) w.vec4(column);
    if (timelineVersion >= kCutAdjustmentTimelineVersion) {
        w.u16v(l.cutPreset);
        if (l.cutPreset) {
            w.u64v(l.cutOutgoing.pack());
            w.u64v(l.cutIncoming.pack());
            w.u32v(l.cutFrames);
            w.u32v(l.cutOutFrames);
            w.u32v(l.cutInFrames);
        }
    }
    // v85: altura da luz do objeto.
    if (timelineVersion >= kObjectLightTimelineVersion) w.f32v(l.environmentElevation);
    // v86: a luz da cena vale nos materiais "sem iluminação" do arquivo.
    if (timelineVersion >= kSceneLightsUnlitTimelineVersion) w.boolv(l.model.sceneLightsFileUnlit);
    if (timelineVersion >= kMaterialLobesTimelineVersion) {
        w.boolv(l.model.fileLobes);
        for (const MaterialOverride& material : l.model.materials) {   // na ordem da v24
            const u32 bits = material.mask & kMaterialLobeMask;
            w.u32v(bits);
            for (u32 p = kMaterialBaseParamCount; p < kMaterialParamCount; ++p)
                if (bits & (1u << p)) w.f32v(material_override_field(material, p));
        }
    }
}

/// Versão da seção Timeline. v2: layer de modelo 3D guarda escala de unidade
/// e pivô (o enquadramento do import). v1 continua sendo lida (campos novos
/// com o padrão).
/// v3: velocidade e reverso da layer.
/// v16: camada de ajuste, guia (não exporta) e etiqueta de cor.
/// v17: track matte (camada + modo) e keyframes do caminho das máscaras.
/// v18: expressões por trilha (fonte + ligada), no fim de cada layer.
/// v19: camada vetorial (VectorData) e texto no caminho, no fim da camada.
/// v20: Aurea Particular (emissor, fisica, rastro, aux e colisao).
/// v21: Aurea Particular completo (espaço, emissor de camada/texto/caminho/malha,
///      textura/malha, colisão esfera/caixa, curvas ao longo da vida).
/// v22: ambiente por objeto 3D (Scene ou Custom, com HDRI, intensidade,
///      exposição e rotação próprios).
// v26: Particle World emitter/model IDs 10..12. Byte layout is unchanged,
// but older renderers must not silently reinterpret these as legacy emitters.
// v27: lossless 3D parenting compensation, including nested nulls.
// v28 also persists camera observations; generated layers refer back to this
// analysis after reopening instead of relying on an in-memory worker result.
// v32: ambiente de estúdio procedural e o chão do grupo 3D (FloorSettings).
// v33: lente da câmera (DOF ligado e força do desfoque) no fim da camada.
// v34: linha magnética da camada, no fim da camada. Projeto anterior a ela lê
//      com a opção DESLIGADA e continua com o modo Edição da composição.
// v36: animadores de camada, escopo do ajuste e câmera que atravessa o grupo,
//      no fim da camada. Antes dela: nenhum animador, ajuste em tudo abaixo e
//      grupo fechado para a câmera (o render de sempre).
// v43: mostrar interior do objeto 3D (Model3DData::interior, um byte no fim
//      da camada). Antes dela: automático.
// v48: máscara de recorte da camada (Layer::clipToBelow, um bool no fim da
//      camada). Antes dela: desligada — nenhuma camada recortada.
// v49: texto no caminho (máscara-caminho, margem final, forçar alinhamento,
//      layout antigo), no fim da camada. Antes dela: o layout antigo.
// v50: lente e zoom do rastreio de câmera (tipo de tomada, método, k1/k2,
//      FOV por quadro, erro médio e por quadro em px da fonte), no fim da
//      camada que tem a análise. Antes dela: FOV fixa, sem distorção.
// v47: CameraData::affectsLayersBelow, one bool at the end of each layer.
//      Earlier timelines retain the original 3D-only camera behavior.
// v46: efeitos de imagem no modelo 3D valem (Layer::modelEffects, um bool no
//      fim da camada). Antes dela: desligado — os efeitos eram ignorados.
// v47: câmera "afeta camadas abaixo" (CameraData::affectsLayersBelow, um bool
//      no fim da camada). Antes dela: desligado — só as camadas 3D passam pela câmera.
// v47: câmera "afeta camadas abaixo" (CameraData::affectsLayersBelow, um bool
//      no fim da camada). Antes dela: desligado — só as camadas 3D passam pela câmera.
// v45: "aceita luzes" da camada (Layer::acceptsLights, um bool no fim da
//      camada). Antes dela: desligado — as luzes não tocam as camadas 2D.
// v44: parâmetros das formas paramétricas (profundidade, ponta, espessura,
//      abertura, ponta e haste da seta, amplitude, variante), 8 floats no fim
//      da camada. Antes dela: os padrões da ShapeData — profundidade, ponta,
//      espessura e ponta da seta "da forma" (negativos), abertura 270°, haste
//      0,44 —, que desenham cada forma antiga exatamente como antes.
// v37: camadas escolhidas do ajuste (escopo 2), depois da câmera do grupo.
//      Antes dela a lista é vazia (e o escopo só vai até 1).
// v38: rig 2D da camada de imagem (juntas), no fim da camada. Antes dela: sem
//      rig. A rotação dos ossos são trilhas (TrackProperty::RigBone).
// v39: "Manter o tom do áudio" da camada, no fim dela. Antes dela: desligado
//      (o som reamostra e o tom acompanha a velocidade, como sempre).
// v35: força da bézier (Keyframe::easePower) depois de cada keyframe; antes
//      dela todo keyframe lê com força 1 — a mesma curva de sempre.
// O número vive no cabeçalho público (Serialization.hpp) para os testes o
// compararem sem escrever um literal que envelhece (declarado lá em cima, com
// read_track, que é quem mais o consulta).

void read_layer(ByteReader& r, Layer& l) {
    l.kind = checked_enum(r.u8v(), LayerKind::Composition, LayerKind::Unknown);
    l.name = r.str();

    l.start = FrameIndex{r.i64v()};
    l.end = FrameIndex{r.i64v()};
    l.offset = FrameIndex{r.i64v()};
    read_track(r, l.timeRemap);
    l.timeRemapEnabled = r.boolv();

    l.parent = LayerId::unpack(r.u64v());
    l.zOrder = r.u32v();
    l.blendMode = checked_enum(r.u16v(), kLastBlendMode, BlendMode::Normal);
    l.visible = r.boolv();
    l.locked = r.boolv();
    l.solo = r.boolv();
    l.threeD = r.boolv();

    l.source = AssetId::unpack(r.u64v());
    l.nested.composition = CompositionId::unpack(r.u64v());
    l.nested.collapsed = r.boolv();

    l.transform.position = r.vec3();
    l.transform.scale = r.vec3();
    l.transform.rotation = r.vec3();
    l.transform.anchor = r.vec3();
    l.transform.opacity = r.f32v();
    l.transform.skewX = r.f32v();
    l.transform.skewY = r.f32v();
    l.transform.motionBlurAmount = r.f32v();
    // Recover malformed legacy/project values without passing NaN into
    // exposure timestamps (and subsequent floating-to-integer conversions).
    l.transform.motionBlurAmount = std::isfinite(l.transform.motionBlurAmount)
        ? std::clamp(l.transform.motionBlurAmount, 0.f, 4.f) : 0.f;
    l.transform.motionBlurEnabled = r.boolv();

    const u32 trackCount = r.u32v();
    if (trackCount > kReadCountLimit) { r.skip_to_end(); return; }
    l.tracks.clear();
    for (u32 i = 0; i < trackCount && r.good(); ++i) {
        Track t;
        read_track(r, t);
        // Propriedade fora do enum (corrupção): a trilha não tem dono, cai fora.
        if (t.property == TrackProperty::_Count) continue;
        l.tracks.get_or_create(t.property, t.effectIndex, t.effectParamIndex) = t;
    }

    const u32 effectCount = r.u32v();
    if (effectCount > kReadCountLimit) { r.skip_to_end(); return; }
    l.effects.clear();
    l.effects.reserve(effectCount);
    for (u32 i = 0; i < effectCount && r.good(); ++i) {
        EffectInstance e;
        read_effect(r, e);
        l.effects.push_back(e);
    }

    const u32 maskCount = r.u32v();
    if (maskCount > kReadCountLimit) { r.skip_to_end(); return; }
    l.masks.clear();
    l.masks.reserve(maskCount);
    for (u32 i = 0; i < maskCount && r.good(); ++i) {
        Mask m;
        read_mask(r, m);
        l.masks.push_back(m);
    }

    l.text.content = r.str();
    l.text.font = FontId::unpack(r.u64v());
    l.text.size = r.f32v();
    l.text.color = r.vec4();
    l.text.strokeWidth = r.f32v();
    l.text.strokeColor = r.vec4();
    l.text.alignment = r.u32v();
    l.text.lineHeight = r.f32v();
    l.text.tracking = r.f32v();
    l.text.rtl = r.boolv();
    l.text.autoSize = r.boolv();
    l.text.box = r.rect();

    l.shape.shapeType = r.u32v();
    l.shape.bounds = r.rect();
    l.shape.cornerRadius = r.f32v();
    l.shape.points = r.f32v();
    l.shape.innerRadius = r.f32v();
    l.shape.fillColor = r.vec4();
    l.shape.strokeColor = r.vec4();
    l.shape.strokeWidth = r.f32v();
    l.shape.filled = r.boolv();
    // B4: trim antigo da forma paramétrica — lido e descartado (o render nunca
    // o usou, então o quadro do projeto antigo continua igual).
    (void)r.f32v();
    (void)r.f32v();
    (void)r.f32v();
    (void)r.boolv();
    {
        const u32 pathCount = r.u32v();
        l.shape.path.clear();
        if (pathCount <= 100000u) {
            l.shape.path.reserve(pathCount);
            for (u32 i = 0; i < pathCount && r.good(); ++i) l.shape.path.push_back(r.vec2());
        }
    }

    l.camera.fov = r.f32v();
    l.camera.focalLength = r.f32v();
    l.camera.nearPlane = r.f32v();
    l.camera.farPlane = r.f32v();
    l.camera.focusDistance = r.f32v();
    l.camera.aperture = r.f32v();
    // 0.3.0: "ativa" era desligada nas outras câmeras ao criar uma nova, e
    // nada na interface religava: a câmera antiga morria no projeto salvo.
    // Agora vale a visível mais de cima (Renderer), então todas voltam ativas.
    (void)r.boolv();
    l.camera.active = true;

    l.light.kind = checked_enum(r.u8v(), LightKind::Ambient, LightKind::Directional);
    l.light.color = r.vec4();
    l.light.intensity = r.f32v();
    l.light.range = r.f32v();
    l.light.coneAngle = r.f32v();
    l.light.penumbra = r.f32v();
    l.light.castShadows = r.boolv();
    l.light.shadowBias = r.f32v();

    l.model.scene = AssetId::unpack(r.u64v());
    l.model.animationClip = r.i32v();
    l.model.timeScale = r.f32v();
    l.model.castShadows = r.boolv();
    l.model.receiveShadows = r.boolv();
    l.model.forcedLod = r.i32v();
    if (g_readingTimelineVersion >= 2) {
        l.model.unitScale = r.f32v();
        l.model.pivot.x = r.f32v();
        l.model.pivot.y = r.f32v();
        l.model.pivot.z = r.f32v();
    }

    l.particles.emitterType = r.u32v();
    l.particles.rate = r.f32v();
    l.particles.lifetime = r.f32v();
    l.particles.gravity = r.vec3();
    l.particles.startSize = r.f32v();
    l.particles.endSize = r.f32v();
    l.particles.startOpacity = r.f32v();
    l.particles.endOpacity = r.f32v();
    l.particles.speed = r.f32v();
    l.particles.spread = r.f32v();
    l.particles.maxParticles = r.u32v();
    l.particles.blendMode = r.u32v();
    l.particles.collideEnvironment = r.boolv();
    // Projeto antigo: o emissor dos três presets de antes era sempre a caixa.
    migrate_legacy_particles(l.particles, g_readingTimelineVersion);

    l.gain = r.f32v();
    l.pan = r.f32v();
    l.muted = r.boolv();
    l.fadeIn = FrameIndex{r.i64v()};
    l.fadeOut = FrameIndex{r.i64v()};

    l.nextEffectId = r.u32v();
    l.nextMaskId = r.u32v();
    if (g_readingTimelineVersion >= 3) {
        l.speed = r.f32v();
        l.reversed = r.boolv();
    }
    if (g_readingTimelineVersion >= 6) l.motionBlur = r.boolv();
    if (g_readingTimelineVersion >= 7) {
        l.particles.startColor = r.vec4();
        l.particles.endColor = r.vec4();
        l.particles.direction = r.f32v();
        l.particles.seed = r.u32v();
        l.particles.emitterSize.x = r.f32v();
        l.particles.emitterSize.y = r.f32v();
        l.particles.emitterOffset.x = r.f32v();
        l.particles.emitterOffset.y = r.f32v();
    }
    if (g_readingTimelineVersion >= 8) {
        l.transitionIn = g_readingTimelineVersion >= kCutPresetTimelineVersion ? r.u16v() : r.u8v();
        l.transitionOut = g_readingTimelineVersion >= kCutPresetTimelineVersion ? r.u16v() : r.u8v();
        l.transitionInFrames = r.u32v();
        l.transitionOutFrames = r.u32v();
    }
    if (g_readingTimelineVersion >= 9) {
        l.echoCount = r.u32v();
        l.echoDelay = r.f32v();
        l.echoDecay = r.f32v();
        l.rgbDelay = r.f32v();
    }
    if (g_readingTimelineVersion >= 10) l.frameBlend = r.u8v();
    if (g_readingTimelineVersion >= 11) l.vectorBlur = r.f32v();
    if (g_readingTimelineVersion >= 12) {
        l.text.fontFamily = r.str();
        l.text.fontWeight = static_cast<u16>(r.u32v());
        l.text.fontItalic = r.boolv();
        l.text.fontPath = r.str();
    }
    if (g_readingTimelineVersion >= 13) {
        l.text.boxMode = r.u32v();
        const u32 n = std::min<u32>(r.u32v(), 4096);
        l.text.spans.resize(n);
        for (TextSpan& sp : l.text.spans) {
            sp.start = r.u32v();
            sp.end = r.u32v();
            sp.hasColor = r.boolv();
            sp.color = r.vec4();
            sp.weight = static_cast<u16>(r.u32v());
            sp.scale = r.f32v();
        }
        l.text.background = r.boolv();
        l.text.backgroundColor = r.vec4();
        l.text.backgroundPadding = r.f32v();
        l.text.backgroundRadius = r.f32v();
        l.text.shadow = r.boolv();
        l.text.shadowColor = r.vec4();
        l.text.shadowOffset.x = r.f32v();
        l.text.shadowOffset.y = r.f32v();
        l.text.shadowBlur = r.f32v();
    }
    if (g_readingTimelineVersion >= 14) {
        const u32 n = std::min<u32>(r.u32v(), 64);
        l.text.animators.resize(n);
        for (TextAnimator& a : l.text.animators) {
            a.name = r.str();
            a.enabled = r.boolv();
            TextSelector& s = a.selector;
            s.basedOn = static_cast<u8>(r.u32v()); s.type = static_cast<u8>(r.u32v()); s.shape = static_cast<u8>(r.u32v());
            s.randomOrder = r.boolv(); s.seed = static_cast<f32>(r.u32v());
            s.start = r.f32v(); s.end = r.f32v(); s.offset = r.f32v(); s.amount = r.f32v(); s.easeHigh = r.f32v(); s.easeLow = r.f32v();
            s.wiggleRate = r.f32v();
            a.props = r.u32v();
            a.position.x = r.f32v(); a.position.y = r.f32v(); a.position.z = r.f32v();
            a.scale.x = r.f32v(); a.scale.y = r.f32v();
            a.rotation.x = r.f32v(); a.rotation.y = r.f32v(); a.rotation.z = r.f32v();
            a.opacity = r.f32v(); a.tracking = r.f32v(); a.blur = r.f32v(); a.skew = r.f32v(); a.strokeWidth = r.f32v(); a.charOffset = r.f32v();
            a.fill = r.vec4(); a.stroke = r.vec4();
        }
    }
    if (g_readingTimelineVersion >= 15) l.text.captionSource = r.u64v();
    if (g_readingTimelineVersion >= 16) {
        l.adjustment = r.boolv();
        l.guide = r.boolv();
        const u8 label = r.u8v();
        l.label = label < kLayerLabelCount ? label : 0;   // etiqueta de versão futura: nenhuma
    }
    if (g_readingTimelineVersion >= 17) {
        l.matteSource = LayerId::unpack(r.u64v());
        const u8 mm = r.u8v();
        l.matteMode = mm <= static_cast<u8>(MatteMode::LumaInverted) ? static_cast<MatteMode>(mm) : MatteMode::None;
        const u32 nm = r.u32v();
        for (u32 i = 0; i < nm && r.good(); ++i) {
            const u32 nk = r.u32v();
            if (nk > 100000u) { r.skip_to_end(); return; }
            std::vector<MaskPathKey> keys(nk);
            for (MaskPathKey& k : keys) {
                k.frame = r.i64v();
                k.interp = r.u8v();
                const u32 np = r.u32v();
                if (np > 100000u || !r.good()) { r.skip_to_end(); return; }
                k.points.resize(np);
                for (MaskPoint& pt : k.points) {
                    pt.position = r.vec2();
                    pt.inTangent = r.vec2();
                    pt.outTangent = r.vec2();
                }
                if (g_readingTimelineVersion >= 56) {
                    k.curve = r.u8v();
                    k.easePower = r.u8v();
                    k.bx1 = r.f32v(); k.by1 = r.f32v(); k.bx2 = r.f32v(); k.by2 = r.f32v();
                }
            }
            if (i < l.masks.size()) l.masks[i].pathKeys = std::move(keys);
        }
    }
    if (g_readingTimelineVersion >= 18) {
        const u32 n = r.u32v();
        if (n > kReadCountLimit) { r.skip_to_end(); return; }
        for (u32 i = 0; i < n && r.good(); ++i) {
            const u8 where = r.u8v();
            const auto prop = checked_enum(r.u16v(), static_cast<TrackProperty>(static_cast<u16>(TrackProperty::_Count) - 1),
                                           TrackProperty::Opacity);
            const u32 effectIndex = r.u32v();
            const u32 paramIndex = r.u32v();
            const bool enabled = r.boolv();
            std::string source = r.str();
            if (!r.good() || source.size() > expr::kMaxSourceBytes) break;
            Track& t = where == 1 ? l.timeRemap : l.tracks.get_or_create(prop, effectIndex, paramIndex);
            t.expression = expr::compile(source);
            t.expressionEnabled = enabled;
        }
    }
    if (g_readingTimelineVersion >= 19) {
        const std::string names = r.str();
        const u32 n = r.u32v();
        if (n <= 64u * 1024u * 1024u && r.good()) {
            std::vector<f32> doc(n);
            for (u32 i = 0; i < n && r.good(); ++i) doc[i] = r.f32v();
            if (r.good() && n > 0 && !vector::decode_document(doc.data(), doc.size(), names, l.shape.vector)) l.shape.vector = VectorData{};
        }
        l.text.pathLayer = r.u64v();
        l.text.pathOffset = r.f32v();
        l.text.pathPerpendicular = r.boolv();
        l.text.pathReverse = r.boolv();
    }
    if (g_readingTimelineVersion >= 20) {
        l.particles.emitterType = r.u32v();
        l.particles.emitterRadius = r.f32v();
        l.particles.emitterRotation = r.f32v();
        l.particles.emitterDepth = r.f32v();
        l.particles.gridX = r.u32v();
        l.particles.gridY = r.u32v();
        l.particles.emitFill = r.boolv();
        l.particles.burst = r.u32v();
        l.particles.lifeRandom = r.f32v();
        l.particles.speedRandom = r.f32v();
        l.particles.inheritVelocity = r.f32v();
        l.particles.particleType = r.u32v();
        l.particles.softness = r.f32v();
        l.particles.rotation = r.f32v();
        l.particles.rotationRandom = r.f32v();
        l.particles.spin = r.f32v();
        l.particles.drag = r.f32v();
        l.particles.wind = r.vec3();
        l.particles.turbulence = r.f32v();
        l.particles.turbulenceScale = r.f32v();
        l.particles.turbulenceSpeed = r.f32v();
        l.particles.vortex = r.f32v();
        l.particles.attractor = r.f32v();
        l.particles.trailLength = r.f32v();
        l.particles.trailTaper = r.f32v();
        l.particles.auxCount = r.u32v();
        l.particles.auxAt = r.f32v();
        l.particles.auxLife = r.f32v();
        l.particles.auxSpeed = r.f32v();
        l.particles.auxSize = r.f32v();
        l.particles.auxSpread = r.f32v();
        l.particles.auxColor = r.vec4();
        l.particles.collision = r.u32v();
        l.particles.collisionY = r.f32v();
        l.particles.collisionBounce = r.f32v();
    }
    if (g_readingTimelineVersion >= 21) {
        ParticleData& pp = l.particles;
        pp.emitterSpace = r.u32v();
        pp.emitFrom = r.u32v();
        pp.emitterSource = r.u64v();
        pp.textureAsset = r.u64v();
        pp.meshSource = r.u64v();
        pp.auxProbability = r.f32v();
        pp.trailWidth = r.f32v();
        pp.trailOpacity = r.f32v();
        pp.sizeRandom = r.f32v();
        pp.opacityRandom = r.f32v();
        pp.colorRandom = r.f32v();
        pp.collisionCenter = r.vec3();
        pp.collisionRadius = r.f32v();
        pp.collisionBox = r.vec3();
        pp.meshScale = r.f32v();
        pp.meshLit = r.boolv();
        auto stops = [&]() { return std::min<u32>(r.u32v(), ParticleData::kMaxLifeStops); };
        pp.colorStopCount = stops();
        for (u32 i = 0; i < pp.colorStopCount && r.good(); ++i) pp.colorStops[i] = r.vec4();
        pp.sizeCurveCount = stops();
        for (u32 i = 0; i < pp.sizeCurveCount && r.good(); ++i) { pp.sizeCurve[i].x = r.f32v(); pp.sizeCurve[i].y = r.f32v(); }
        pp.opacityCurveCount = stops();
        for (u32 i = 0; i < pp.opacityCurveCount && r.good(); ++i) { pp.opacityCurve[i].x = r.f32v(); pp.opacityCurve[i].y = r.f32v(); }
    }
    if (g_readingTimelineVersion >= 22) {
        l.environmentSource = r.u32v();
        l.environmentAsset = r.u64v();
        l.environmentIntensity = r.f32v();
        l.environmentExposure = r.f32v();
        l.environmentRotation = r.f32v();
        l.environmentBackground = r.boolv();
    }
    if (g_readingTimelineVersion >= 23) {
        l.timeRemapLegacyMigrated = r.boolv();
        const u32 count = r.u32v();
        if (count > kReadCountLimit) { r.skip_to_end(); return; }
        l.timeRemapLegacyTracks.resize(count);
        for (Track& track : l.timeRemapLegacyTracks) {
            read_track(r, track);
            track.expressionEnabled = r.boolv();
            const std::string source = r.str();
            if (source.size() > expr::kMaxSourceBytes) { r.skip_to_end(); return; }
            if (!source.empty()) track.expression = expr::compile(source);
        }
    }
    if (g_readingTimelineVersion >= 24) {
        const u32 count = r.u32v();
        if (count > 4096) { r.fail(); return; }
        l.model.materials.resize(count);
        std::vector<u32> indices;
        indices.reserve(count);
        // Valor fora da faixa num material não vale o projeto inteiro: volta à faixa.
        auto factor = [](f32 value) { return std::isfinite(value) ? std::clamp(value, 0.0f, 1.0f) : 0.0f; };
        for (MaterialOverride& material : l.model.materials) {
            material.materialIndex = r.u32v();
            material.mask = r.u32v();
            material.baseColor = r.vec4();
            material.metallic = r.f32v();
            material.roughness = r.f32v();
            if (g_readingTimelineVersion >= kMaterialFinishTimelineVersion) material.finishProfile = r.u32v();
            material.mask &= 63u;
            material.baseColor = Vec4{factor(material.baseColor.x), factor(material.baseColor.y),
                                      factor(material.baseColor.z), factor(material.baseColor.w)};
            material.metallic = factor(material.metallic);
            material.roughness = factor(material.roughness);
            // Índice inválido ou repetido: o material fica sem efeito. Não sai da lista
            // porque a v52 lê as texturas na mesma ordem.
            if (material.materialIndex >= 4096 || std::find(indices.begin(), indices.end(), material.materialIndex) != indices.end()) {
                material.mask = 0;
                material.finishProfile = 0;
            }
            indices.push_back(material.materialIndex);
        }
    }
    if (g_readingTimelineVersion >= 25) {
        l.captionOptions.style = r.u32v(); l.captionOptions.highlight = r.boolv(); l.captionOptions.highlightColor = r.vec4();
        const u32 count = r.u32v();
        if (count > 100000 || l.captionOptions.style >= text::kCaptionStyleCount) { r.fail(); return; }
        l.captions.resize(count);
        for (auto& segment : l.captions) {
            segment.id = r.u64v(); segment.start = r.i64v(); segment.end = r.i64v(); segment.text = r.str();
            const u32 words = r.u32v(); if (words > 1024) { r.fail(); return; }
            segment.words.resize(words);
            for (auto& word : segment.words) { word.text = r.str(); word.start = r.i64v(); word.end = r.i64v(); }
        }
        // A faixa inválida é consertada no fim desta função: a v55 lê um item por bloco.
    }
    if (g_readingTimelineVersion >= 27) {
        l.hasParentBasis = r.boolv();
        if (l.hasParentBasis) {
            for (Vec4& column : l.parentBasis.col) {
                column = r.vec4();
                if (!std::isfinite(column.x) || !std::isfinite(column.y) || !std::isfinite(column.z) || !std::isfinite(column.w)) { r.fail(); return; }
            }
            if (l.parentBasis.col[0].w != 0 || l.parentBasis.col[1].w != 0 || l.parentBasis.col[2].w != 0 || l.parentBasis.col[3].w != 1) { r.fail(); return; }
        }
    }
    if (g_readingTimelineVersion >= 28) {
        if (r.boolv()) l.cameraTrack = read_camera_track(r);
        l.cameraTrackSource = LayerId::unpack(r.u64v()); l.cameraTrackKey = r.u64v();
    }
    if (g_readingTimelineVersion >= 29) {
        if (r.boolv()) l.motionTrack = read_motion_track(r);
        l.camera.trackingSourceSize = r.vec2();
        const auto size = l.camera.trackingSourceSize;
        if (!std::isfinite(size.x) || !std::isfinite(size.y) || size.x<0 || size.y<0 || size.x>65536 || size.y>65536) r.fail();
        l.motionTrackEffect=r.u32v();
        if(l.cameraTrack){
            auto data=std::make_shared<tracking::CameraTrackData>(*l.cameraTrack);
            for(auto& c:data->sceneCalibration.col){c=r.vec4();if(!std::isfinite(c.x)||!std::isfinite(c.y)||!std::isfinite(c.z)||!std::isfinite(c.w))r.fail();}
            if(data->sceneCalibration.col[0].w!=0||data->sceneCalibration.col[1].w!=0||data->sceneCalibration.col[2].w!=0||data->sceneCalibration.col[3].w!=1)r.fail();
            l.cameraTrack=std::move(data);
        }
    }
    if (g_readingTimelineVersion >= 30) {
        if(l.cameraTrack){auto data=std::make_shared<tracking::CameraTrackData>(*l.cameraTrack);data->sourceSignature=r.u64v();l.cameraTrack=std::move(data);}
        if(l.motionTrack){auto data=std::make_shared<tracking::MotionTrackData>(*l.motionTrack);data->sourceSignature=r.u64v();l.motionTrack=std::move(data);}
    }
    if (g_readingTimelineVersion >= 33) {
        l.camera.dofEnabled = r.boolv();
        const f32 blur = r.f32v();
        l.camera.blurAmount = std::isfinite(blur) ? std::clamp(blur, 0.0f, 4.0f) : 1.0f;
    }
    if (g_readingTimelineVersion >= 34) {
        l.magneticTrack = r.boolv();
        l.trackId = r.u32v();
    } else {
        // Projeto gravado antes da linha magnética: a camada segue o modo
        // Edição da composição, que é o comportamento com que ela foi montada.
        l.magneticTrack = false;
        l.trackId = 0;   // sem linha: cada trecho antigo é a linha dele
    }
    if (g_readingTimelineVersion >= 36) {
        const u32 n = r.u32v();
        if (n > 1024 || r.remaining() < static_cast<u64>(n) * 80) { r.fail(); return; }
        l.layerAnimators.resize(n);
        auto fin = [&](f32 v, f32 fallback) { return std::isfinite(v) ? v : fallback; };
        for (LayerAnimator& a : l.layerAnimators) {
            a.name = r.str();
            a.enabled = r.boolv();
            a.unit = std::min<u8>(r.u8v(), 3);
            a.exit = r.boolv();
            const u8 ease = r.u8v();
            a.loop = (ease & 0x80u) != 0;
            a.ease = std::min<u8>(static_cast<u8>(ease & 0x7Fu), 3);
            a.scaleSeparated = r.boolv();
            a.wiggleSeed = r.u32v();
            for (f32* v : {&a.progress, &a.strength, &a.delayMs, &a.fromOpacity, &a.fromPosX, &a.fromPosY, &a.fromScale,
                           &a.fromScaleY, &a.fromRotation, &a.fromRotX, &a.fromRotY, &a.fromTracking, &a.wigglePosX,
                           &a.wigglePosY, &a.wiggleScale, &a.wiggleRotation, &a.wiggleSpeed, &a.wiggleHold})
                *v = fin(r.f32v(), *v);
        }
        l.adjustmentScope = std::min<u8>(r.u8v(), g_readingTimelineVersion >= 37 ? 2 : 1);
        l.nested.cameraPassThrough = r.boolv();
        l.adjustmentTargets.clear();
        if (g_readingTimelineVersion >= 37) {
            const u32 n = r.u32v();
            if (n > 256 || r.remaining() < static_cast<u64>(n) * 8) { r.fail(); return; }
            l.adjustmentTargets.reserve(n);
            for (u32 i = 0; i < n; ++i) l.adjustmentTargets.push_back(LayerId::unpack(r.u64v()));
        }
    } else {
        // Projeto anterior: nenhum animador de camada, o ajuste vale para tudo
        // abaixo e o grupo é fechado para a câmera — o mesmo quadro de antes.
        l.layerAnimators.clear();
        l.adjustmentScope = 0;
        l.nested.cameraPassThrough = false;
    }
    l.rig = RigData{};
    if (g_readingTimelineVersion >= 38) {
        // Projeto anterior: sem rig (a imagem desenha como sempre).
        l.rig.nextJointId = r.u32v();
        const u32 jointCount = r.u32v();
        if (jointCount > 64 || r.remaining() < static_cast<u64>(jointCount) * 16) { r.fail(); return; }
        l.rig.joints.resize(jointCount);
        for (RigJoint& j : l.rig.joints) {
            j.id = r.u32v();
            j.parent = r.u32v();
            j.pos = r.vec2();
            if (!std::isfinite(j.pos.x) || !std::isfinite(j.pos.y)) j.pos = Vec2{0.0f, 0.0f};
            l.rig.nextJointId = std::max(l.rig.nextJointId, j.id + 1);
        }
    }
    // Projeto anterior à v39: o tom acompanha a velocidade (reamostra).
    l.keepPitch = g_readingTimelineVersion >= 39 ? r.boolv() : false;
    l.light.shadowStrength = g_readingTimelineVersion >= 40 ? r.f32v() : 1.0f;
    if (!std::isfinite(l.light.shadowStrength)) l.light.shadowStrength = 1.0f;
    l.light.shadowStrength = std::clamp(l.light.shadowStrength, 0.0f, 1.0f);
    // Projeto anterior à v43: automático (a forma 3D pronta mostra o lado de
    // dentro; modelo importado e texto 3D abrem como antes).
    l.model.interior = g_readingTimelineVersion >= 43
        ? checked_enum(r.u8v(), ModelInterior::Off, ModelInterior::Auto) : ModelInterior::Auto;
    {
        // v44: parâmetros das formas paramétricas. Valor estragado (não
        // finito) volta ao padrão; negativo é válido ("o padrão da forma").
        const ShapeData defaults{};
        auto read_param = [&](f32& field, f32 fallback) {
            const f32 v = r.f32v();
            field = std::isfinite(v) ? v : fallback;
        };
        l.shape.depth = defaults.depth;
        l.shape.tip = defaults.tip;
        l.shape.thickness = defaults.thickness;
        l.shape.sweep = defaults.sweep;
        l.shape.head = defaults.head;
        l.shape.shaft = defaults.shaft;
        l.shape.amplitude = defaults.amplitude;
        l.shape.seed = defaults.seed;
        if (g_readingTimelineVersion >= 44) {
            read_param(l.shape.depth, defaults.depth);
            read_param(l.shape.tip, defaults.tip);
            read_param(l.shape.thickness, defaults.thickness);
            read_param(l.shape.sweep, defaults.sweep);
            read_param(l.shape.head, defaults.head);
            read_param(l.shape.shaft, defaults.shaft);
            read_param(l.shape.amplitude, defaults.amplitude);
            read_param(l.shape.seed, defaults.seed);
        }
    }
    // Projeto anterior à v45: a camada não recebe luz (as luzes da composição
    // iluminavam só os modelos 3D) — abre exatamente como foi feito.
    l.acceptsLights = g_readingTimelineVersion >= 45 ? r.boolv() : false;
    // Projeto anterior à v46: efeitos num modelo 3D eram ignorados — continuam
    // assim até a pessoa mexer nos efeitos da camada.
    l.modelEffects = g_readingTimelineVersion >= 46 ? r.boolv() : false;
    l.camera.affectsLayersBelow = g_readingTimelineVersion >= 47 ? r.boolv() : false;
    // Projeto anterior à v48: nenhuma camada recortada (abre como foi feito).
    l.clipToBelow = g_readingTimelineVersion >= 48 ? r.boolv() : false;
    if (g_readingTimelineVersion >= 49) {
        l.text.pathMask = r.u32v();
        const f32 last = r.f32v();
        l.text.pathLastMargin = std::isfinite(last) ? std::clamp(last, -100000.0f, 100000.0f) : 0.0f;
        l.text.pathForceAlign = r.boolv();
        l.text.pathLegacyLayout = r.boolv();
    } else {
        // Projeto anterior à v49: o texto no caminho continua onde estava
        // (margem + posição na caixa, sem o alinhamento do After Effects).
        l.text.pathMask = kInvalidIndex;
        l.text.pathLastMargin = 0.0f;
        l.text.pathForceAlign = false;
        l.text.pathLegacyLayout = l.text.pathLayer != 0;
    }
    // v50: lente e zoom da análise de câmera. Antes dela: FOV fixa, sem
    // distorção, método típico/tripé (os padrões da CameraSolution).
    if (g_readingTimelineVersion >= 50 && l.cameraTrack) {
        auto lens = read_camera_lens(r, *l.cameraTrack);
        if (!lens) return;
        l.cameraTrack = std::move(lens);
    } else if (l.cameraTrack && l.cameraTrack->solution.rotationOnly) {
        auto data = std::make_shared<tracking::CameraTrackData>(*l.cameraTrack);
        data->solution.method = static_cast<u8>(tracking::SolveMethod::Tripod);
        l.cameraTrack = std::move(data);
    }
    // Omega aparência — v51: papel dos efeitos e degradê da forma. Antes dela,
    // todo efeito é comum e o preenchimento é a cor sólida (os padrões).
    if (g_readingTimelineVersion >= 51) {
        const u32 roles = r.u32v();
        if (roles != l.effects.size() || r.remaining() < roles) { r.fail(); return; }
        for (EffectInstance& e : l.effects) {
            const u8 role = r.u8v();
            e.role = role <= kLastEffectRole ? role : kEffectRoleNone;
        }
        // Decorações sempre DEPOIS dos comuns, na ordem do papel (a mesma
        // regra que os comandos mantêm): um arquivo mexido à mão não inverte.
        std::stable_sort(l.effects.begin(), l.effects.end(),
                         [](const EffectInstance& a, const EffectInstance& b) { return a.role < b.role; });
        const u8 kind = r.u8v();
        const u8 type = r.u8v();
        l.shape.fillKind = kind <= 1 ? kind : 0;
        l.shape.gradType = type <= 2 ? type : 0;
        auto color = [](Vec4 c, Vec4 fallback) {
            return std::isfinite(c.x) && std::isfinite(c.y) && std::isfinite(c.z) && std::isfinite(c.w)
                ? Vec4{std::clamp(c.x, 0.0f, 1.0f), std::clamp(c.y, 0.0f, 1.0f), std::clamp(c.z, 0.0f, 1.0f), std::clamp(c.w, 0.0f, 1.0f)}
                : fallback;
        };
        auto point = [](Vec2 p, Vec2 fallback) {
            return std::isfinite(p.x) && std::isfinite(p.y) ? Vec2{std::clamp(p.x, -2.0f, 3.0f), std::clamp(p.y, -2.0f, 3.0f)} : fallback;
        };
        l.shape.gradColor0 = color(r.vec4(), Vec4{1.0f, 1.0f, 1.0f, 1.0f});
        l.shape.gradColor1 = color(r.vec4(), Vec4{0.0f, 0.0f, 0.0f, 1.0f});
        l.shape.gradStart = point(r.vec2(), Vec2{0.0f, 0.5f});
        l.shape.gradEnd = point(r.vec2(), Vec2{1.0f, 0.5f});
    }
    // v52 (0.3.6): textura de cada material. Antes dela: o mapa do arquivo
    // (os dois zeros do padrão) — o projeto abre exatamente como era.
    if (g_readingTimelineVersion >= 52) {
        if (r.remaining() < l.model.materials.size() * 16u) { r.fail(); return; }
        for (MaterialOverride& material : l.model.materials) {
            material.textureImage = r.u64v();
            material.textureLayer = r.u64v();
            // As duas juntas não existem (a escolha é uma só): fica a camada.
            if (material.textureImage && material.textureLayer) material.textureImage = 0;
        }
    }
    // v53 (0.4.6): texto dinâmico. Antes dela: texto comum (as marcas, se
    // houver, aparecem como foram digitadas).
    if (g_readingTimelineVersion >= 53) {
        l.text.dynamic = r.boolv();
        const f64 from = r.f64v(), to = r.f64v();
        l.text.counterFrom = std::isfinite(from) ? std::clamp(from, -1e12, 1e12) : 0.0;
        l.text.counterTo = std::isfinite(to) ? std::clamp(to, -1e12, 1e12) : 100.0;
        l.text.counterDecimals = std::min<u8>(r.u8v(), 6);
        l.text.counterGrouping = r.boolv();
        const u8 ease = r.u8v();
        l.text.counterEase = ease <= static_cast<u8>(kLastInterpolation) ? ease : static_cast<u8>(Interpolation::Linear);
        l.camera.parallel = r.boolv();   // 0.4.6: câmera paralela (antes: perspectiva)
        l.loopMedia = r.boolv();         // 0.4.6: repetir o vídeo
        // 0.4.6: tangentes espaciais da posição (caminho curvo).
        const u32 count = r.u32v();
        if (count > 100000u || r.remaining() < static_cast<usize>(count) * 32u) { r.fail(); return; }
        l.positionTangents.resize(count);
        for (SpatialTangent& t : l.positionTangents) {
            t.time = r.i64v();
            const f32 v[6]{r.f32v(), r.f32v(), r.f32v(), r.f32v(), r.f32v(), r.f32v()};
            auto fin = [](f32 x) { return std::isfinite(x) ? std::clamp(x, -1.0e6f, 1.0e6f) : 0.0f; };
            t.in = Vec3{fin(v[0]), fin(v[1]), fin(v[2])};
            t.out = Vec3{fin(v[3]), fin(v[4]), fin(v[5])};
        }
    }
    // v54 (0.4.6): opções completas da legenda. Antes dela: os padrões (a
    // aparência já estava no texto da camada; só não dava para mexer nela).
    if (g_readingTimelineVersion >= 54) {
        text::CaptionOptions& co = l.captionOptions;
        auto unit = [](f32 x, f32 lo, f32 hi, f32 def) { return std::isfinite(x) ? std::clamp(x, lo, hi) : def; };
        auto color = [&](Vec4 c) { return Vec4{unit(c.x, 0, 1, 1), unit(c.y, 0, 1, 1), unit(c.z, 0, 1, 1), unit(c.w, 0, 1, 1)}; };
        co.mode = std::min(r.u32v(), 1u);
        co.maxWords = std::clamp(r.u32v(), 1u, 20u);
        co.maxChars = std::clamp(r.u32v(), 4u, 80u);
        co.maxLines = std::clamp(r.u32v(), 1u, 5u);
        co.uppercase = r.boolv(); co.breakOnPause = r.boolv();
        co.pauseSec = unit(r.f32v(), 0.05f, 5.0f, 0.6f);
        co.posY = unit(r.f32v(), 0.1f, 0.9f, 0.78f);
        co.sizeFrac = unit(r.f32v(), 0.02f, 0.25f, 0.065f);
        read_caption_look_word(co, r.u32v());
        co.fontFamily = r.str();
        co.fontWeight = static_cast<u16>(std::clamp(r.u32v(), 100u, 1000u));
        co.fontItalic = r.boolv();
        co.fontPath = r.str();
        co.fill = color(r.vec4()); co.stroke = color(r.vec4());
        co.strokeFrac = unit(r.f32v(), 0.0f, 0.3f, 0.08f);
        co.box = r.boolv(); co.boxColor = color(r.vec4()); co.shadow = r.boolv();
        if (co.fontFamily.size() > 1024 || co.fontPath.size() > 4096) { r.fail(); return; }
    }
    // v55 (0.4.6): estilo próprio dos blocos. Antes dela: todos com o da faixa.
    if (g_readingTimelineVersion >= 55) {
        auto unit = [](f32 x, f32 lo, f32 hi, f32 def) { return std::isfinite(x) ? std::clamp(x, lo, hi) : def; };
        auto color = [&](Vec4 c) { return Vec4{unit(c.x, 0, 1, 1), unit(c.y, 0, 1, 1), unit(c.z, 0, 1, 1), unit(c.w, 0, 1, 1)}; };
        if (r.u32v() != l.captions.size()) { r.fail(); return; }
        for (auto& segment : l.captions) {
            if (!r.boolv()) continue;
            text::CaptionOptions b;
            b.style = r.u32v(); b.highlight = r.boolv(); b.uppercase = r.boolv(); b.highlightColor = color(r.vec4());
            read_caption_look_word(b, r.u32v());
            b.fontFamily = r.str();
            b.fontWeight = static_cast<u16>(std::clamp(r.u32v(), 100u, 1000u));
            b.fontItalic = r.boolv();
            b.fontPath = r.str();
            b.fill = color(r.vec4()); b.stroke = color(r.vec4());
            b.strokeFrac = unit(r.f32v(), 0.0f, 0.3f, 0.08f);
            b.box = r.boolv(); b.boxColor = color(r.vec4()); b.shadow = r.boolv();
            if (b.style >= text::kCaptionStyleCount || b.fontFamily.size() > 1024 || b.fontPath.size() > 4096) { r.fail(); return; }
            segment.look = std::move(b);
        }
    }
    // v57 (0.5.0): onda dos animadores. Antes dela: sem onda (os padrões).
    if (g_readingTimelineVersion >= 57) {
        if (r.u32v() != l.layerAnimators.size()) { r.fail(); return; }
        for (LayerAnimator& a : l.layerAnimators) {
            a.waveShape = std::min<u8>(r.u8v(), 1);
            u32 p = layeranim::kFirstWaveParam;
            for (f32* v : {&a.wavePosX, &a.wavePosY, &a.waveFreqX, &a.waveFreqY, &a.waveRotation, &a.waveRotFreq, &a.waveScale,
                           &a.waveScaleFreq, &a.waveOpacityLow, &a.waveOpacityHigh, &a.waveOpacityFreq, &a.wavePhase})
                *v = layeranim::clamp_param(p++, r.f32v());
        }
    }
    // v59 (0.5.0): animador universal.
    if (g_readingTimelineVersion >= 59) {
        const auto read_selector = [&r](TextSelector& s) {
            s.enabled = r.boolv(); s.mode = static_cast<u8>(r.u32v()); s.units = static_cast<u8>(r.u32v()); s.lockDimensions = r.boolv();
            for (f32* v : {&s.smoothness, &s.wiggleMin, &s.wiggleMax, &s.correlation, &s.temporalPhase, &s.spatialPhase,
                           &s.exprAmount.x, &s.exprAmount.y, &s.exprAmount.z, &s.overlap}) *v = r.f32v();
        };
        if (r.u32v() != l.text.animators.size()) { r.fail(); return; }
        for (TextAnimator& a : l.text.animators) {
            read_selector(a.selector);
            const u32 more = r.u32v();
            if (more >= text::kMaxTextSelectors) { r.fail(); return; }
            a.moreSelectors.resize(more);
            for (TextSelector& s : a.moreSelectors) {
                s.basedOn = static_cast<u8>(r.u32v()); s.type = static_cast<u8>(r.u32v()); s.shape = static_cast<u8>(r.u32v());
                s.randomOrder = r.boolv(); s.seed = static_cast<f32>(r.u32v());
                for (f32* v : {&s.start, &s.end, &s.offset, &s.amount, &s.easeHigh, &s.easeLow, &s.wiggleRate}) *v = r.f32v();
                read_selector(s);
            }
            a.rig = static_cast<u8>(r.u32v()); a.rigAnchor = static_cast<u8>(r.u32v()); a.anchorGrouping = static_cast<u8>(r.u32v());
            a.cursor = static_cast<u8>(r.u32v()); a.cursorBlink = r.boolv(); a.charset = static_cast<u8>(r.u32v()); a.preserveSpace = r.boolv();
            for (f32* v : {&a.groupAlign.x, &a.groupAlign.y, &a.anchor.x, &a.anchor.y, &a.lineSpacing.x, &a.lineSpacing.y, &a.fillHue, &a.fillSaturation,
                           &a.fillBrightness, &a.fillOpacity, &a.randAmount, &a.randEvolution, &a.randSeed, &a.letterSpacing, &a.lineSpacingEm}) *v = r.f32v();
        }
    }
    // v60 (0.5.0): o que foi gravado antes continua com a matemática de quando foi feito.
    for (TextAnimator& a : l.text.animators) a.aeModel = g_readingTimelineVersion >= 60 ? static_cast<u8>(r.u32v() != 0 ? 1 : 0) : 0;
    // Efeitos antigos de texto viram animadores (projetos até v58 e colagens).
    text::migrate_text_effects(l);
    // 1.2.0: Flow Retime / Flow Motion Blur viram Retime óptico / Motion Blur por vetores.
    migrate_flow_time_effects(l);
    // v58 (0.5.0): keyframe por ponto das máscaras.
    if (g_readingTimelineVersion >= 58) {
        if (r.u32v() != l.masks.size()) { r.fail(); return; }
        for (Mask& m : l.masks) {
            if (r.u32v() != m.pathKeys.size()) { r.fail(); return; }
            for (MaskPathKey& k : m.pathKeys) {
                const u32 n = r.u32v();
                if (n > 100000u) { r.fail(); return; }
                k.pointMask.resize(n);
                for (u8& on : k.pointMask) on = r.boolv() ? 1 : 0;
                if (n != k.points.size()) k.pointMask.clear();
            }
        }
    }
    // v77 (0.5.3): duração mínima, intervalo, fim de frase e a aparência nova
    // (alinhamento, entrelinha, fundo, sombra). Antes dela: os padrões, que são
    // o que o motor desenhava (o projeto abre e renderiza igual).
    if (g_readingTimelineVersion >= 77 && r.boolv()) {
        auto unit = [](f32 x, f32 lo, f32 hi, f32 def) { return std::isfinite(x) ? std::clamp(x, lo, hi) : def; };
        auto color = [&](Vec4 c) { return Vec4{unit(c.x, 0, 1, 0), unit(c.y, 0, 1, 0), unit(c.z, 0, 1, 0), unit(c.w, 0, 1, 0.6f)}; };
        auto look = [&](text::CaptionOptions& x) {
            x.align = std::min(r.u32v(), 2u);
            x.lineSpacing = unit(r.f32v(), 0.6f, 3.0f, 1.15f);
            x.boxPadding = unit(r.f32v(), 0.0f, 2.0f, 0.3f);
            x.boxRadius = unit(r.f32v(), 0.0f, 2.0f, 0.25f);
            x.shadowColor = color(r.vec4());
            x.shadowBlur = unit(r.f32v(), 0.0f, 1.0f, 0.12f);
        };
        text::CaptionOptions& co = l.captionOptions;
        co.minDurationSec = unit(r.f32v(), 0.1f, 10.0f, 0.8f);
        co.gapFrames = std::min(r.u32v(), 600u);
        co.breakOnSentence = r.boolv();
        look(co);
        if (r.u32v() != l.captions.size()) { r.fail(); return; }
        for (auto& segment : l.captions) {
            if (!r.boolv()) continue;
            if (segment.look) look(*segment.look);
            else { text::CaptionOptions scratch; look(scratch); }
        }
    }
    if (g_readingTimelineVersion >= 78) l.model.unlitColors = r.boolv();
    if (g_readingTimelineVersion >= 79) {
        l.force2D = r.boolv();
        if (r.boolv()) {
            Mat4 pinned;
            for (Vec4& column : pinned.col) column = r.vec4();
            l.maskOnComposition = pinned;
        }
    }
    if (g_readingTimelineVersion >= kCutAdjustmentTimelineVersion) {
        const u16 preset = r.u16v();
        if (preset) {
            l.cutOutgoing = LayerId::unpack(r.u64v());
            l.cutIncoming = LayerId::unpack(r.u64v());
            l.cutFrames = r.u32v();
            l.cutOutFrames = r.u32v();
            l.cutInFrames = r.u32v();
            if (l.kind == LayerKind::Adjustment && l.adjustment && cut_transition::find(preset))
                l.cutPreset = preset;
        }
    }
    if (g_readingTimelineVersion >= kObjectLightTimelineVersion) {
        const f32 elevation = r.f32v();
        l.environmentElevation = std::isfinite(elevation) ? std::clamp(elevation, -90.0f, 90.0f) : 0.0f;
    }
    if (g_readingTimelineVersion >= kSceneLightsUnlitTimelineVersion) l.model.sceneLightsFileUnlit = r.boolv();
    if (g_readingTimelineVersion >= kMaterialLobesTimelineVersion) {
        l.model.fileLobes = r.boolv();
        for (MaterialOverride& material : l.model.materials) {
            const u32 bits = r.u32v();
            if (bits & ~kMaterialLobeMask) { r.fail(); return; }
            for (u32 p = kMaterialBaseParamCount; p < kMaterialParamCount; ++p) {
                if (!(bits & (1u << p))) continue;
                const f32 v = r.f32v();
                set_material_override_field(material, p, std::isfinite(v) ? std::clamp(v, material_param_min(p), material_param_max(p))
                                                                          : scene3d::kLobeRanges[p - kMaterialBaseParamCount].neutral);
            }
            if (material.materialIndex < 4096) material.mask |= bits;
        }
    }
    // Um bloco de legenda fora da regra (ordem, palavra vazia, id repetido) perdia o
    // projeto INTEIRO: a camada recusada derrubava a timeline e o .bak tinha o mesmo.
    if (!text::valid_caption_track(l.captions)) {
        AUREA_LOG_WARN("projeto: faixa de legendas consertada ao abrir (%llu blocos)",
                       static_cast<unsigned long long>(l.captions.size()));
        text::repair_caption_track(l.captions);
    }
}

// Values in the old effect's time parameter are seconds; direct TimeRemap
// tracks already store composition frames. Never infer units from magnitudes,
// source FPS, file duration or VFR sample count.
void migrate_legacy_time_remap(Layer& layer, f64 fps) {
    if (layer.timeRemapLegacyMigrated || !std::isfinite(fps) || fps <= 0.0) return;
    auto units = [&](const Track& track) -> f64 {
        if (track.property == TrackProperty::TimeRemap) return 1.0;
        if (track.property != TrackProperty::EffectParam || track.effectParamIndex != 0) return 0.0;
        for (const EffectInstance& effect : layer.effects)
            if (effect.id == track.effectIndex && effect.type == effect_type_id(effect_keys::kTimeRemap)) return fps;
        return 0.0; // Dangling IDs/other components are ambiguous, so leave them alone.
    };
    auto valid = [](const Track& track, f64 scale) {
        if (track.keys.empty() || track.expression) return false;
        auto fits = [scale](f32 value) {
            const f64 converted = static_cast<f64>(value) * scale;
            return std::isfinite(converted) && std::abs(converted) <= std::numeric_limits<f32>::max();
        };
        if (!fits(track.staticValue)) return false;
        for (const Keyframe& key : track.keys)
            if (!fits(key.value) || !fits(key.tangentIn) || !fits(key.tangentOut)) return false;
        return true;
    };
    // Existing canonical animation wins as a whole: merging conflicting curves
    // would invent timing between keys even when their timestamps differ.
    bool hasLegacy = false;
    for (u32 i = 0; i < layer.tracks.size(); ++i) hasLegacy |= units(layer.tracks.at(i)) != 0.0;
    if (!hasLegacy) return;
    const bool canonical = valid(layer.timeRemap, 1.0) || layer.timeRemap.has_expression();
    if (!canonical) {
        const Track* chosen = nullptr;
        f64 scale = 0.0;
        bool ambiguous = false;
        for (u32 i = 0; i < layer.tracks.size(); ++i) {
            const Track& track = layer.tracks.at(i);
            const f64 candidate = units(track);
            if (candidate == 0.0 || !valid(track, candidate)) continue;
            if (!chosen || (track.property == TrackProperty::TimeRemap && chosen->property != TrackProperty::TimeRemap)) {
                chosen = &track;
                scale = candidate;
                ambiguous = false;
            } else if (track.property == chosen->property) ambiguous = true;
        }
        if (!chosen || ambiguous) return;
        // Preserve even an unusable previous canonical record for recovery.
        if (!layer.timeRemap.keys.empty() || layer.timeRemap.expression)
            layer.timeRemapLegacyTracks.push_back(layer.timeRemap);
        layer.timeRemap = *chosen;
        layer.timeRemap.property = TrackProperty::TimeRemap;
        layer.timeRemap.effectIndex = kInvalidIndex;
        layer.timeRemap.effectParamIndex = 0;
        layer.timeRemap.staticValue = static_cast<f32>(static_cast<f64>(layer.timeRemap.staticValue) * scale);
        for (Keyframe& key : layer.timeRemap.keys) {
            key.value = static_cast<f32>(static_cast<f64>(key.value) * scale);
            key.tangentIn = static_cast<f32>(static_cast<f64>(key.tangentIn) * scale);
            key.tangentOut = static_cast<f32>(static_cast<f64>(key.tangentOut) * scale);
        }
        layer.timeRemap.lastIndex = 0;
        if (chosen->property == TrackProperty::TimeRemap) layer.timeRemapEnabled = true;
        else {
            for (const EffectInstance& effect : layer.effects)
                if (effect.id == chosen->effectIndex) layer.timeRemapEnabled = effect.enabled;
        }
    }
    layer.tracks.remove_if([&](const Track& track) {
        if (units(track) == 0.0) return false;
        layer.timeRemapLegacyTracks.push_back(track);
        return true;
    });
    layer.timeRemapLegacyMigrated = true;
}

void write_asset(ByteWriter& w, const Asset& a) {
    w.u8v(static_cast<u8>(a.kind));
    w.str(a.name);
    w.str(a.sourcePath);
    w.str(a.proxyPath);
    w.u32v(a.proxyWidth);
    w.u32v(a.proxyHeight);
    w.str(a.thumbnailPath);
    w.str(a.waveformPath);
    w.u32v(a.waveformBuckets);

    w.u32v(a.profile.codecTag);
    w.u32v(a.profile.profile);
    w.u32v(a.profile.level);
    w.u8v(a.profile.bitDepth);
    w.u8v(a.profile.chromaSubsampling);
    w.boolv(a.profile.hdr);
    w.u16v(static_cast<u16>(a.profile.transfer));
    w.u16v(static_cast<u16>(a.profile.primaries));

    w.u32v(a.video.index);
    w.u32v(a.video.width);
    w.u32v(a.video.height);
    w.f64v(a.video.fps);
    w.i64v(a.video.frameCount.value);
    w.boolv(a.video.variableFrameRate);
    w.u32v(a.video.timescale);

    w.u32v(a.audio.index);
    w.u32v(a.audio.sampleRate);
    w.u32v(a.audio.channels);
    w.i64v(a.audio.sampleCount.value);

    w.i64v(a.duration.value);
    w.f64v(a.timebaseFps);
    w.u64v(a.fileSizeBytes);
    w.u64v(a.contentHash);
    w.str(a.originalFilename);

    w.u32v(a.model.meshCount);
    w.u32v(a.model.materialCount);
    w.u32v(a.model.animationCount);
    w.u32v(a.model.triangleCount);
    w.u32v(a.model.lodCount);
    w.boolv(a.model.hasSkeleton);
    w.boolv(a.model.hasMorphTargets);
    w.u32v(static_cast<u32>(a.model.animationNames.size()));
    for (const std::string& n : a.model.animationNames) w.str(n);
    w.u32v(static_cast<u32>(a.model.lodTriangleCounts.size()));
    for (u32 n : a.model.lodTriangleCounts) w.u32v(n);
}

void read_asset(ByteReader& r, Asset& a) {
    a.kind = checked_enum(r.u8v(), AssetKind::Shape, AssetKind::Unknown);
    a.name = r.str();
    a.sourcePath = r.str();
    a.proxyPath = r.str();
    a.proxyWidth = r.u32v();
    a.proxyHeight = r.u32v();
    a.thumbnailPath = r.str();
    a.waveformPath = r.str();
    a.waveformBuckets = r.u32v();

    a.profile.codecTag = r.u32v();
    a.profile.profile = r.u32v();
    a.profile.level = r.u32v();
    a.profile.bitDepth = r.u8v();
    a.profile.chromaSubsampling = r.u8v();
    a.profile.hdr = r.boolv();
    a.profile.transfer = checked_enum(r.u16v(), ColorSpace::HLG, ColorSpace::Unknown);
    a.profile.primaries = checked_enum(r.u16v(), ColorSpace::HLG, ColorSpace::Unknown);

    a.video.index = r.u32v();
    a.video.width = r.u32v();
    a.video.height = r.u32v();
    a.video.fps = r.f64v();
    a.video.frameCount = FrameIndex{r.i64v()};
    a.video.variableFrameRate = r.boolv();
    a.video.timescale = r.u32v();

    a.audio.index = r.u32v();
    a.audio.sampleRate = r.u32v();
    a.audio.channels = r.u32v();
    a.audio.sampleCount = FrameIndex{r.i64v()};

    a.duration = FrameIndex{r.i64v()};
    a.timebaseFps = r.f64v();
    a.fileSizeBytes = r.u64v();
    a.contentHash = r.u64v();
    a.originalFilename = r.str();

    a.model.meshCount = r.u32v();
    a.model.materialCount = r.u32v();
    a.model.animationCount = r.u32v();
    a.model.triangleCount = r.u32v();
    a.model.lodCount = r.u32v();
    a.model.hasSkeleton = r.boolv();
    a.model.hasMorphTargets = r.boolv();
    {
        const u32 n = r.u32v();
        a.model.animationNames.clear();
        if (n <= 4096u) {
            for (u32 i = 0; i < n && r.good(); ++i) a.model.animationNames.push_back(r.str());
        }
    }
    {
        const u32 n = r.u32v();
        a.model.lodTriangleCounts.clear();
        if (n <= 64u) {
            for (u32 i = 0; i < n && r.good(); ++i) a.model.lodTriangleCounts.push_back(r.u32v());
        }
    }
}

// -----------------------------------------------------------------------------
// Seções
// -----------------------------------------------------------------------------

std::vector<u8> build_project_section(const Project& p) {
    ByteWriter w;
    w.str(p.metadata().title);
    w.str(p.metadata().author);
    w.str(p.metadata().description);
    w.u64v(p.metadata().createdUnixMs);
    w.u64v(p.metadata().modifiedUnixMs);
    w.u32v(p.metadata().appVersionMajor);
    w.u32v(p.metadata().appVersionMinor);
    w.u32v(p.metadata().appVersionPatch);
    w.str(p.metadata().appVersionLabel);

    const ExportSettings& e = p.export_settings();
    w.u32v(e.width); w.u32v(e.height); w.f64v(e.fps);
    w.u16v(static_cast<u16>(e.videoCodec)); w.u32v(e.videoBitrateMbps);
    w.u32v(e.rateMode); w.u32v(e.keyframeIntervalFrames);
    w.u16v(static_cast<u16>(e.audioCodec)); w.u32v(e.audioBitrateKbps);
    w.u32v(e.audioSampleRate); w.u32v(e.audioChannels);
    w.u32v(e.container);
    w.u16v(static_cast<u16>(e.outputColorSpace));
    w.boolv(e.toneMapToSdr);
    w.u32v(e.parallelSegments);
    w.u32v(e.motionBlurSamples);
    w.u32v(e.opticalFlowQuality);
    w.f32v(e.scale);

    const EditorSettings& ed = p.editor_settings();
    w.u8v(static_cast<u8>(ed.previewScale));
    w.f32v(ed.timelineZoom);
    w.f32v(ed.timelineScroll);
    w.f32v(ed.viewportZoom);
    w.vec2(ed.viewportPan);
    w.boolv(ed.loop);
    w.boolv(ed.snapEnabled);
    w.boolv(ed.showSafeArea);
    w.boolv(ed.showGrid);
    w.u32v(static_cast<u32>(ed.selectedLayers.size()));
    for (u64 id : ed.selectedLayers) w.u64v(id);
    // 0.2.5: a interface do projeto vai no FIM — quem lê um arquivo antigo
    // não acha o byte e fica na Composição; versão antiga ignora o que sobra.
    w.u8v(ed.uiMode);
    // 0.3.6: o ímã de antes da Edição (logo depois da interface; leitor antigo ignora).
    w.u8v(ed.magnetReviewed ? EditMagnetBefore::Reviewed : u8{0});   // 1.2.6: leitor antigo só olha com Recorded

    return std::vector<u8>(w.bytes().begin(), w.bytes().end());
}

std::vector<u8> build_timeline_section(const Project& p, u32 timelineVersion) {
    ByteWriter w;
    const Timeline& t = p.timeline();

    w.u64v(t.root().pack());
    w.u64v(t.current().pack());
    w.i64v(t.playhead().value);
    w.f32v(t.speed());
    w.boolv(t.loop());

    w.u32v(t.composition_count());
    t.for_each_composition([&w, timelineVersion](CompositionId id, const Composition& c) {
        w.u64v(id.pack());
        w.str(c.name());
        w.u32v(c.width());
        w.u32v(c.height());
        w.f64v(c.fps());
        w.i64v(c.duration().value);
        w.color(c.background());
        w.boolv(c.transparent_background());
        w.u32v(c.nesting_depth());

        w.u64v(c.active_camera().pack());

        // Layers na ordem vertical — a ordem é dado, não derivada.
        w.u32v(c.order().size());
        for (u32 i = 0; i < c.order().size(); ++i) {
            const LayerId lid = c.order().at(i);
            w.u64v(lid.pack());
            write_layer(w, *c.layer(lid), timelineVersion);
        }

        const ShadowSettings& sh = c.shadows();
        w.boolv(sh.enabled);
        w.u32v(sh.mapResolution);
        w.u32v(sh.cascadeCount);
        w.f32v(sh.cascadeSplitLambda);
        w.f32v(sh.bias);
        w.f32v(sh.normalBias);
        w.boolv(sh.softShadows);
        w.u32v(sh.pcfSamples);

        const EnvironmentSettings& env = c.environment();
        w.u64v(env.hdri.pack());
        w.f32v(env.intensity);
        w.f32v(env.rotation);
        w.color(env.ambientColor);
        w.boolv(env.showBackground);
        w.f32v(env.backgroundBlur);

        const PostProcessSettings& pp = c.post_process();
        w.boolv(pp.ssao); w.f32v(pp.ssaoRadius); w.f32v(pp.ssaoIntensity);
        w.boolv(pp.bloom); w.f32v(pp.bloomThreshold); w.f32v(pp.bloomIntensity);
        w.boolv(pp.dof); w.f32v(pp.dofAperture);
        w.boolv(pp.fog); w.vec4(pp.fogColor); w.f32v(pp.fogDensity);
        w.boolv(pp.vignette); w.f32v(pp.vignetteAmount);
        w.boolv(pp.colorGrade); w.u32v(pp.lutIndex);

        const MotionBlurSettings& mb = c.motion_blur();
        w.boolv(mb.enabled);
        w.u32v(mb.samples);
        w.u32v(mb.previewSamples);
        w.f32v(mb.shutterAngle);
        w.boolv(mb.vectorBlur);

        w.u64v(c.scene().pack());

        // v4: marcas.
        w.u32v(static_cast<u32>(c.markers().size()));
        for (const Marker& m : c.markers()) {
            w.i64v(m.frame.value);
            w.u32v(m.color);
            w.u32v(m.kind);
            w.str(m.label);
        }
        // v5: modo da timeline.
        w.boolv(c.edit_mode());
        // v31: qualidade do 3D, operador de tone map e exposição do grupo.
        w.u32v(pp.quality3d);
        w.u32v(pp.toneMapper);
        w.f32v(pp.exposure);
        // v32: estúdio procedural e chão do grupo 3D.
        w.u32v(c.environment().studioPreset);
        {
            const FloorSettings& fl = c.floor();
            w.u32v(fl.mode);
            w.color(fl.color);
            w.f32v(fl.roughness);
            w.f32v(fl.reflectivity);
            w.f32v(fl.contactShadow);
            w.f32v(fl.fade);
        }
        // v41: explicit shutter phase and adaptive sampling. Append only: old
        // files keep every preceding field at its original offset.
        w.f32v(mb.shutterPhase);
        w.u32v(mb.adaptiveLimit);
        // v42: independently timed panorama; legacy files stay unbounded.
        w.i64v(env.backgroundStart.value);
        w.i64v(env.backgroundEnd.value);
        // v62: oclusão ambiente do grupo 3D.
        w.boolv(pp.aoEnabled);
        w.f32v(pp.aoStrength);
        w.f32v(pp.aoRadius);
        if (timelineVersion >= kSceneVfxTimelineVersion) {
            w.f32v(pp.contactShadowStrength);
            w.boolv(pp.fogHeightEnabled);
            w.f32v(pp.fogHeightMeters);
            w.f32v(pp.fogBaseHeightMeters);
        }
        // v87: traçado de raios (beta) do grupo 3D.
        if (timelineVersion >= kRayTracingTimelineVersion) {
            w.u32v(pp.rayTracing);
            w.f32v(pp.rayTracingGi);
            if (timelineVersion >= kMaterialLobesTimelineVersion) w.u32v(pp.rayTracingVersion);
        }
        // v63: faixas e marcas da Edição antiga (vazias desde a 1.1.5) e o áudio separado.
        w.u32v(0);
        w.i64v(-1);
        w.i64v(-1);
        w.u32v(c.order().size());
        for (u32 i = 0; i < c.order().size(); ++i) {
            const Layer* l = c.layer(c.order().at(i));
            w.u32v(0);
            w.boolv(l && l->audioUnlinked);
        }
        // v64: o osso do pai ("Prender a um osso"), só das camadas que têm.
        u32 boned = 0;
        for (u32 i = 0; i < c.order().size(); ++i)
            if (const Layer* l = c.layer(c.order().at(i)); l && l->parentBone >= 0) ++boned;
        w.u32v(boned);
        for (u32 i = 0; i < c.order().size(); ++i) {
            const Layer* l = c.layer(c.order().at(i));
            if (!l || l->parentBone < 0) continue;
            w.u32v(i);
            w.i32v(l->parentBone);
        }
        // v64: chão molhado (poças).
        w.f32v(c.floor().wetness);
        w.f32v(c.floor().puddleSize);
        // v65: composição do AE. "Ocultar tímidas" da composição; por camada
        // (na ordem) bit 0 tímida, bit 1 preservar transparência, e a queda
        // do feather de cada máscara.
        w.boolv(c.hide_shy());
        w.u32v(c.order().size());
        for (u32 i = 0; i < c.order().size(); ++i) {
            const Layer* l = c.layer(c.order().at(i));
            w.u32v(l ? ((l->shy ? 1u : 0u) | (l->preserveTransparency ? 2u : 0u)) : 0u);
            w.u32v(l ? static_cast<u32>(l->masks.size()) : 0u);
            if (l) for (const Mask& m : l->masks) w.u8v(m.featherFalloff);
        }
        // v67: timeline do AE. Duração e comentário de cada marca da
        // composição (na ordem da v4), a área de trabalho e as marcas de cada
        // camada (na ordem; quadro LOCAL).
        w.u32v(static_cast<u32>(c.markers().size()));
        for (const Marker& m : c.markers()) { w.i64v(m.duration); w.str(m.comment); }
        w.i64v(c.work_in_raw());
        w.i64v(c.work_out_raw());
        w.u32v(c.order().size());
        for (u32 i = 0; i < c.order().size(); ++i) {
            const Layer* l = c.layer(c.order().at(i));
            w.u32v(l ? static_cast<u32>(l->markers.size()) : 0u);
            if (l) for (const Marker& m : l->markers) {
                w.i64v(m.frame.value); w.u32v(m.color); w.u32v(m.kind); w.str(m.label);
                w.i64v(m.duration); w.str(m.comment);
            }
        }
        // v68: AE animation. Por camada (na ordem): auto-orientar, câmera de
        // dois nós + Ponto de Interesse e os keys do texto-fonte.
        w.u32v(c.order().size());
        for (u32 i = 0; i < c.order().size(); ++i) {
            const Layer* l = c.layer(c.order().at(i));
            w.u8v(l ? l->autoOrient : u8{0});
            w.boolv(l && l->camera.twoNode);
            const Vec3 poi = l ? l->camera.poi : Vec3{};
            w.f32v(poi.x); w.f32v(poi.y); w.f32v(poi.z);
            const bool text = l && l->kind == LayerKind::Text;
            w.u32v(text ? static_cast<u32>(l->text.sourceKeys.size()) : 0u);
            if (!text) continue;
            for (const TextKey& k : l->text.sourceKeys) {
                w.i64v(k.frame);
                w.str(k.content);
                w.u32v(static_cast<u32>(k.spans.size()));
                for (const TextSpan& sp : k.spans) {
                    w.u32v(sp.start); w.u32v(sp.end); w.boolv(sp.hasColor);
                    w.f32v(sp.color.x); w.f32v(sp.color.y); w.f32v(sp.color.z); w.f32v(sp.color.w);
                    w.u32v(sp.weight); w.f32v(sp.scale);
                }
                w.f32v(k.size);
                w.f32v(k.color.x); w.f32v(k.color.y); w.f32v(k.color.z); w.f32v(k.color.w);
                w.f32v(k.strokeWidth);
                w.f32v(k.strokeColor.x); w.f32v(k.strokeColor.y); w.f32v(k.strokeColor.z); w.f32v(k.strokeColor.w);
                w.str(k.fontFamily); w.u32v(k.fontWeight); w.boolv(k.fontItalic); w.str(k.fontPath);
                w.u32v(k.alignment);
            }
            // O eixo da inclinação parado de cada animador de texto.
            w.u32v(static_cast<u32>(l->text.animators.size()));
            for (const TextAnimator& a : l->text.animators) w.f32v(a.skewAxis);
        }
        // v69: preenchimento com TEXTURA do texto (text/TextTexture.hpp). Só as
        // camadas de texto com textura: o índice na ordem e os campos.
        u32 textured = 0;
        for (u32 i = 0; i < c.order().size(); ++i) {
            const Layer* l = c.layer(c.order().at(i));
            if (l && l->kind == LayerKind::Text && l->text.texture.kind != 0) ++textured;
        }
        w.u32v(textured);
        for (u32 i = 0; i < c.order().size(); ++i) {
            const Layer* l = c.layer(c.order().at(i));
            if (!l || l->kind != LayerKind::Text || l->text.texture.kind == 0) continue;
            const TextTexture& t = l->text.texture;
            w.u32v(i);
            w.u8v(t.kind); w.u8v(t.mapping); w.boolv(t.stroke);
            w.f32v(t.scale); w.f32v(t.rotation); w.f32v(t.offset.x); w.f32v(t.offset.y);
            w.f32v(t.contrast); w.f32v(t.brightness);
            w.f32v(t.tint.x); w.f32v(t.tint.y); w.f32v(t.tint.z); w.f32v(t.tint.w);
            w.f32v(t.speed); w.f32v(t.relief); w.f32v(t.lightAngle);
            w.u32v(t.seed); w.u64v(t.image);
        }
        // v70: o restante do animador de texto do AE (HSB e opacidade do traço,
        // valor e intervalo de caractere, tipo de tracking, âncora da linha) e a
        // ordem preenchimento/traço. Só as camadas de texto: índice e campos.
        u32 texts = 0;
        for (u32 i = 0; i < c.order().size(); ++i) {
            const Layer* l = c.layer(c.order().at(i));
            if (l && l->kind == LayerKind::Text) ++texts;
        }
        w.u32v(texts);
        for (u32 i = 0; i < c.order().size(); ++i) {
            const Layer* l = c.layer(c.order().at(i));
            if (!l || l->kind != LayerKind::Text) continue;
            w.u32v(i);
            w.u8v(l->text.renderOrder);
            w.u32v(static_cast<u32>(l->text.animators.size()));
            for (const TextAnimator& a : l->text.animators) {
                for (f32 v : {a.strokeHue, a.strokeSaturation, a.strokeBrightness, a.strokeOpacity, a.charValue, a.lineAnchor}) w.f32v(v);
                w.u8v(a.charRange); w.u8v(a.trackingType);
            }
            // A expressão do texto-fonte (ligada e o texto; vazio = nenhuma).
            w.boolv(l->text.sourceExpressionEnabled);
            w.str(l->text.sourceExpression ? l->text.sourceExpression->source : std::string{});
            // v72: mistura entre caracteres e o alinhamento de caractere de cada animador.
            w.u16v(l->text.interCharBlend);
            for (const TextAnimator& a : l->text.animators) w.u8v(a.charAlign);
        }
        // v74: AE layers — qualidade e amostragem de cada camada (só as que
        // fogem do padrão Melhor/bilinear): índice na ordem e o byte
        // (bits 0..1 qualidade, bit 2 bicúbica).
        u32 qualified = 0;
        for (u32 i = 0; i < c.order().size(); ++i)
            if (const Layer* l = c.layer(c.order().at(i)); l && (l->quality != 0 || l->sampling != 0)) ++qualified;
        w.u32v(qualified);
        for (u32 i = 0; i < c.order().size(); ++i) {
            const Layer* l = c.layer(c.order().at(i));
            if (!l || (l->quality == 0 && l->sampling == 0)) continue;
            w.u32v(i);
            w.u8v(static_cast<u8>((l->quality & 3u) | (l->sampling ? 4u : 0u)));
        }
        // v75: painel 3D › Animação — Evolução parada e Repetir do clipe de
        // cada modelo 3D (só os que fogem do padrão: tocando sozinho, em laço).
        // A trilha da Evolução vai com as outras trilhas da camada.
        auto animated_model = [](const Layer* l) {
            return l && l->kind == LayerKind::Model3D && (l->model.animProgress >= 0.0f || !l->model.animLoop);
        };
        u32 models = 0;
        for (u32 i = 0; i < c.order().size(); ++i) if (animated_model(c.layer(c.order().at(i)))) ++models;
        w.u32v(models);
        for (u32 i = 0; i < c.order().size(); ++i) {
            const Layer* l = c.layer(c.order().at(i));
            if (!animated_model(l)) continue;
            w.u32v(i);
            w.f32v(l->model.animProgress);
            w.boolv(l->model.animLoop);
        }
        // v76: painel 3D (opções extras) — Começar em, De trás para frente e
        // Ida e volta do clipe e a EMISSÃO (cor e força) de cada material de
        // cada modelo 3D (só os que fogem do padrão). A trilha da Velocidade
        // (TrackProperty::ModelAnimSpeed) e os keyframes da emissão
        // (MaterialParam 6..9) vão com as outras trilhas.
        auto extra_model = [](const Layer* l) {
            if (!l || l->kind != LayerKind::Model3D) return false;
            if (l->model.animStart > 0.0f || l->model.animReverse || l->model.animPingPong) return true;
            for (const MaterialOverride& o : l->model.materials) if (o.mask & kMaterialEmissionMask) return true;
            return false;
        };
        u32 extras = 0;
        for (u32 i = 0; i < c.order().size(); ++i) if (extra_model(c.layer(c.order().at(i)))) ++extras;
        w.u32v(extras);
        for (u32 i = 0; i < c.order().size(); ++i) {
            const Layer* l = c.layer(c.order().at(i));
            if (!extra_model(l)) continue;
            w.u32v(i);
            w.f32v(l->model.animStart);
            w.u8v(static_cast<u8>((l->model.animReverse ? 1u : 0u) | (l->model.animPingPong ? 2u : 0u)));
            u32 glowing = 0;
            for (const MaterialOverride& o : l->model.materials) if (o.mask & kMaterialEmissionMask) ++glowing;
            w.u32v(glowing);
            for (const MaterialOverride& o : l->model.materials) {
                if (!(o.mask & kMaterialEmissionMask)) continue;
                w.u32v(o.materialIndex);
                w.u32v(o.mask & kMaterialEmissionMask);
                w.f32v(o.emissive.x); w.f32v(o.emissive.y); w.f32v(o.emissive.z);
                w.f32v(o.emissiveStrength);
            }
        }
    });

    return std::vector<u8>(w.bytes().begin(), w.bytes().end());
}

std::vector<u8> build_assets_section(const Project& p) {
    ByteWriter w;
    u32 count = 0;
    p.for_each_asset([&](AssetId, const Asset&) { ++count; });
    w.u32v(count);
    p.for_each_asset([&w](AssetId id, const Asset& a) {
        w.u64v(id.pack());
        write_asset(w, a);
    });
    return std::vector<u8>(w.bytes().begin(), w.bytes().end());
}

void apply_project_section(const u8* data, usize size, Project& p) {
    ByteReader r(data, size);
    ProjectMetadata& m = p.metadata();
    m.title = r.str();
    m.author = r.str();
    m.description = r.str();
    m.createdUnixMs = r.u64v();
    m.modifiedUnixMs = r.u64v();
    m.appVersionMajor = r.u32v();
    m.appVersionMinor = r.u32v();
    m.appVersionPatch = r.u32v();
    m.appVersionLabel = r.str();

    ExportSettings& e = p.export_settings();
    e.width = r.u32v();
    e.height = r.u32v();
    e.fps = r.f64v();
    e.videoCodec = checked_enum(r.u16v(), ExportCodec::ProRes, ExportCodec::H264);
    e.videoBitrateMbps = r.u32v();
    e.rateMode = r.u32v();
    e.keyframeIntervalFrames = r.u32v();
    e.audioCodec = checked_enum(r.u16v(), AudioCodec::PCM, AudioCodec::AAC);
    e.audioBitrateKbps = r.u32v();
    e.audioSampleRate = r.u32v();
    e.audioChannels = r.u32v();
    e.container = r.u32v();
    e.outputColorSpace = checked_enum(r.u16v(), ColorSpace::HLG, ColorSpace::Rec709);
    e.toneMapToSdr = r.boolv();
    e.parallelSegments = r.u32v();
    e.motionBlurSamples = r.u32v();
    e.opticalFlowQuality = r.u32v();
    e.scale = r.f32v();

    EditorSettings& ed = p.editor_settings();
    ed.previewScale = checked_enum(r.u8v(), PreviewScale::Eighth, PreviewScale::Auto);
    ed.timelineZoom = r.f32v();
    ed.timelineScroll = r.f32v();
    ed.viewportZoom = r.f32v();
    ed.viewportPan = r.vec2();
    ed.loop = r.boolv();
    ed.snapEnabled = r.boolv();
    ed.showSafeArea = r.boolv();
    ed.showGrid = r.boolv();
    {
        const u32 n = r.u32v();
        ed.selectedLayers.clear();
        if (n <= kMaxLayerCount) {
            for (u32 i = 0; i < n && r.good(); ++i) ed.selectedLayers.push_back(r.u64v());
        }
    }
    // Interface do projeto (0.2.5): ausente = Composição; valor desconhecido também.
    ed.uiMode = 0;
    if (r.good() && r.remaining() >= 1) {
        const u8 mode = r.u8v();
        ed.uiMode = mode == kUiModeEdit || mode == kUiModeLegacyEdit || mode == kUiModeCut ? mode : kUiModeComposition;
    }
    // 0.3.6: ausente (arquivo antigo) = não registrado.
    ed.magnetBeforeEdit = 0;
    if (r.good() && r.remaining() >= 1) {
        const u8 bits = r.u8v();
        ed.magnetBeforeEdit = (bits & (EditMagnetBefore::Recorded | EditMagnetBefore::Reviewed)) ? static_cast<u8>(bits & 15u) : u8{0};
    }
}

/// A Edição de trilha magnética saiu na 1.1.5: o projeto deixado nela abre na
/// Edição nova com a mesma imagem e o mesmo som. O ímã que ela ligava desliga;
/// o que a pessoa já usava antes dela fica.
void retire_legacy_edit(Project& p) {
    EditorSettings& ed = p.editor_settings();
    const bool legacy = ed.uiMode == kUiModeLegacyEdit;
    const u8 before = ed.magnetBeforeEdit;
    p.timeline().for_each_composition([&](CompositionId id, const Composition&) {
        Composition* c = p.timeline().composition(id);
        if (!c) return;
        c->retire_edit_tracks(legacy);
        if (!legacy) return;
        if (!(before & EditMagnetBefore::CompMagnet)) c->set_edit_mode(false);
        if (!(before & EditMagnetBefore::AnyLine))
            for (u32 i = 0; i < c->order().size(); ++i)
                if (Layer* l = c->layer(c->order().at(i))) l->magneticTrack = false;
    });
    // 1.2.6 ("a timeline está extremamente magnética"): na Composição o ímã herdado fazia
    // arrastar reordenar a fita e aparar empurrar as vizinhas. Solta uma vez; o tempo e a
    // imagem de cada camada não mudam, e quem quiser liga de novo.
    if (!legacy && ed.uiMode == kUiModeComposition && !(before & EditMagnetBefore::Reviewed))
        p.timeline().for_each_composition([&](CompositionId id, const Composition&) {
            Composition* c = p.timeline().composition(id);
            if (!c) return;
            c->set_edit_mode(false);
            c->release_magnetic_lines();
        });
    if (legacy) ed.uiMode = kUiModeEdit;
    ed.magnetBeforeEdit = 0;
}

/// `salvage` (abertura de último recurso): uma camada que não dá para ler encerra a
/// leitura, mas o que veio antes dela fica; sem isto a pessoa perdia o projeto inteiro.
/// `salvaged` conta se algo ficou de fora.
bool apply_timeline_section(const u8* data, usize size, Project& p, bool salvage = false, bool* salvaged = nullptr) {
    ByteReader r(data, size);
    Timeline& t = p.timeline();

    const u64 rootPack = r.u64v();
    const u64 currentPack = r.u64v();
    t.seek(FrameIndex{r.i64v()});
    t.set_speed(r.f32v());
    t.set_loop(r.boolv());

    const u32 compCount = r.u32v();
    if (compCount > 256u) return false;
    std::vector<std::pair<u64, CompositionId>> compMap;
    compMap.reserve(compCount);

    for (u32 ci = 0; ci < compCount && r.good(); ++ci) {
        const u64 idPack = r.u64v();
        const std::string name = r.str();
        const u32 w = r.u32v();
        const u32 h = r.u32v();
        const f64 fps = r.f64v();

        const CompositionId cid = t.create_composition(name, w, h, fps);
        Composition* c = t.composition(cid);
        if (!c) { r.skip_to_end(); break; }

        // O id original é reatribuído ao criado: os slots desta sessão nascem
        // na ordem do arquivo, sem os buracos de composições apagadas — o
        // pack gravado só vale como chave, e as referências (pré-composição,
        // raiz, atual) são remapeadas no fim.
        compMap.emplace_back(idPack, cid);

        c->set_duration(FrameIndex{r.i64v()});
        c->set_background(r.color());
        c->set_transparent_background(r.boolv());
        c->set_nesting_depth(r.u32v());
        c->set_active_camera(LayerId::unpack(r.u64v()));

        const u32 layerCount = r.u32v();
        if (layerCount > kMaxLayerCount) {
            r.fail();
            return false;
        }

        // Ids do arquivo → ids desta sessão. Os slots nascem na ordem VERTICAL,
        // não na de criação: sem remapear, pai e câmera ativa apontariam para
        // outra camada (ou nenhuma) ao reabrir.
        std::unordered_map<u64, LayerId> idMap;
        idMap.reserve(layerCount);
        c->layers().reserve(layerCount);
        const u64 activeCamPack = c->active_camera().pack();
        for (u32 li = 0; li < layerCount && r.good(); ++li) {
            const u64 layerPack = r.u64v();
            Layer layer;
            read_layer(r, layer);
            if (!r.good()) {
                if (!salvage) return false;
                if (salvaged) *salvaged = true;
                break;
            }
            migrate_legacy_time_remap(layer, fps);
            const LayerId lid = c->add_layer(std::move(layer));
            idMap.emplace(layerPack, lid);
        }
        auto remap = [&idMap](LayerId old) {
            if (!old.valid()) return LayerId{};
            const auto found = idMap.find(old.pack());
            return found == idMap.end() ? LayerId{} : found->second;
        };
        // TODA referência a camada passa pelo mapa. Antes só pai e câmera
        // passavam: track matte, legenda (camada de origem) e texto no caminho
        // apontavam para OUTRA camada depois de duplicar/reordenar/apagar e
        // reabrir (teste Stability.LayerReferencesSurviveReopen…).
        auto remapPack = [&remap](u64 old) {
            const LayerId now = old ? remap(LayerId::unpack(old)) : LayerId{};
            return now.valid() ? now.pack() : u64{0};   // 0 = nenhuma (contrato desses campos)
        };
        for (const LayerId now : c->order().raw()) {
            if (Layer* dst = c->layer(now)) {
                dst->parent = remap(dst->parent);
                dst->cutOutgoing = remap(dst->cutOutgoing);
                dst->cutIncoming = remap(dst->cutIncoming);
                dst->matteSource = remap(dst->matteSource);
                dst->cameraTrackSource = remap(dst->cameraTrackSource);
                dst->text.captionSource = remapPack(dst->text.captionSource);
                dst->text.pathLayer = remapPack(dst->text.pathLayer);
                // 0.3.6: a camada que cobre um material do objeto 3D.
                for (MaterialOverride& material : dst->model.materials)
                    material.textureLayer = remapPack(material.textureLayer);
                // Parâmetro de efeito que aponta para outra camada ("Camada de
                // áudio" da Forma de onda / do Espectro): o mesmo mapa.
                for (EffectInstance& fx : dst->effects) {
                    const ParameterRegistry* specs = expr::builtin_effects().params(fx.type);
                    if (!specs) continue;
                    for (u32 k = 0; k < specs->count() && k < fx.params.size(); ++k) {
                        if (specs->at(k).type != ParamType::LayerReference) continue;
                        ParamValue& v = fx.params[k].constant;
                        v.ref = remapPack(v.ref);
                        v.v[0] = v.ref ? static_cast<f32>(LayerId::unpack(v.ref).index) : -1.0f;
                    }
                }
            }
        }
        c->set_active_camera(remap(LayerId::unpack(activeCamPack)));

        if (ShadowSettings* sh = &c->shadows(); true) {
            sh->enabled = r.boolv();
            sh->mapResolution = r.u32v();
            sh->cascadeCount = r.u32v();
            sh->cascadeSplitLambda = r.f32v();
            sh->bias = r.f32v();
            sh->normalBias = r.f32v();
            sh->softShadows = r.boolv();
            sh->pcfSamples = r.u32v();
        }

        EnvironmentSettings& env = c->environment();
        env.hdri = AssetId::unpack(r.u64v());
        env.intensity = r.f32v();
        env.rotation = r.f32v();
        env.ambientColor = r.color();
        env.showBackground = r.boolv();
        env.backgroundBlur = r.f32v();

        PostProcessSettings& pp = c->post_process();
        pp.ssao = r.boolv(); pp.ssaoRadius = r.f32v(); pp.ssaoIntensity = r.f32v();
        pp.bloom = r.boolv(); pp.bloomThreshold = r.f32v(); pp.bloomIntensity = r.f32v();
        pp.dof = r.boolv(); pp.dofAperture = r.f32v();
        pp.fog = r.boolv(); pp.fogColor = r.vec4(); pp.fogDensity = r.f32v();
        pp.vignette = r.boolv(); pp.vignetteAmount = r.f32v();
        pp.colorGrade = r.boolv(); pp.lutIndex = r.u32v();

        MotionBlurSettings& mb = c->motion_blur();
        mb.enabled = r.boolv();
        mb.samples = r.u32v();
        mb.previewSamples = r.u32v();
        mb.shutterAngle = r.f32v();
        mb.vectorBlur = r.boolv();

        c->set_scene(Scene3DId::unpack(r.u64v()));
        if (g_readingTimelineVersion >= 4) {
            const u32 mc = r.u32v();
            if (mc > 100000u) { r.skip_to_end(); break; }
            for (u32 mi = 0; mi < mc && r.good(); ++mi) {
                Marker m;
                m.frame = FrameIndex{r.i64v()};
                m.color = r.u32v();
                m.kind = r.u32v();
                m.label = r.str();
                c->put_marker(std::move(m));
            }
        }
        if (g_readingTimelineVersion >= 5) c->set_edit_mode(r.boolv());
        if (g_readingTimelineVersion >= 31) {
            pp.quality3d = std::min<u32>(r.u32v(), 4u);
            pp.toneMapper = std::min<u32>(r.u32v(), 5u);
            const f32 ev = r.f32v();
            pp.exposure = std::isfinite(ev) ? std::clamp(ev, 0.01f, 64.0f) : 1.0f;
        }
        if (g_readingTimelineVersion >= 32) {
            auto fin = [](f32 v, f32 lo, f32 hi, f32 def) { return std::isfinite(v) ? std::clamp(v, lo, hi) : def; };
            c->environment().studioPreset = std::min<u32>(r.u32v(), scene3d::kStudioPresetCount - 1u);
            FloorSettings& fl = c->floor();
            fl.mode = std::min<u32>(r.u32v(), 2u);
            fl.color = r.color();
            fl.roughness = fin(r.f32v(), 0.0f, 1.0f, 0.35f);
            fl.reflectivity = fin(r.f32v(), 0.0f, 1.0f, 0.5f);
            fl.contactShadow = fin(r.f32v(), 0.0f, 1.0f, 0.8f);
            fl.fade = fin(r.f32v(), 1.0f, 100.0f, 6.0f);
        }
        mb.shutterAngle = std::isfinite(mb.shutterAngle) ? std::clamp(mb.shutterAngle, 0.0f, 720.0f) : 180.0f;
        mb.samples = std::clamp(mb.samples, 2u, 64u);
        mb.previewSamples = std::clamp(mb.previewSamples, 1u, 64u);
        mb.shutterPhase = -0.5f * mb.shutterAngle;
        mb.adaptiveLimit = std::max(128u, mb.samples);
        if (g_readingTimelineVersion >= 41) {
            const f32 phase = r.f32v();
            mb.shutterPhase = std::isfinite(phase) ? std::clamp(phase, -360.0f, 360.0f) : mb.shutterPhase;
            mb.adaptiveLimit = std::clamp(r.u32v(), mb.samples, 256u);
        }
        if (g_readingTimelineVersion >= 42) {
            env.backgroundStart = FrameIndex{std::max<i64>(0, r.i64v())};
            env.backgroundEnd = FrameIndex{r.i64v()};
            if (env.backgroundEnd.value < 0) env.backgroundEnd = FrameIndex{-1};
            else env.backgroundEnd = FrameIndex{std::max(env.backgroundStart.value, env.backgroundEnd.value)};
        }
        if (g_readingTimelineVersion >= 62) {
            pp.aoEnabled = r.boolv();
            const f32 strength = r.f32v(), radius = r.f32v();
            pp.aoStrength = std::isfinite(strength) ? std::clamp(strength, 0.f, 3.f) : 1.f;
            pp.aoRadius = std::isfinite(radius) ? std::clamp(radius, .02f, .2f) : .07f;
        }
        if (g_readingTimelineVersion >= kSceneVfxTimelineVersion) {
            const f32 contact = r.f32v();
            pp.fogHeightEnabled = r.boolv();
            const f32 height = r.f32v(), base = r.f32v();
            pp.contactShadowStrength = std::isfinite(contact) ? std::clamp(contact, 0.f, 2.f) : 1.f;
            pp.fogHeightMeters = std::isfinite(height) ? std::clamp(height, .1f, 50.f) : 3.f;
            pp.fogBaseHeightMeters = std::isfinite(base) ? std::clamp(base, -50.f, 50.f) : 0.f;
        }
        if (g_readingTimelineVersion >= kRayTracingTimelineVersion) {
            pp.rayTracing = std::min<u32>(r.u32v(), kRayTracingModeCount - 1u);
            const f32 gi = r.f32v();
            pp.rayTracingGi = std::isfinite(gi) ? std::clamp(gi, 0.f, 2.f) : 1.f;
            if (g_readingTimelineVersion >= kMaterialLobesTimelineVersion)
                pp.rayTracingVersion = std::min(r.u32v(), kRayTracingVersion);
        }
        if (g_readingTimelineVersion >= 63) {
            const u32 trackCount = r.u32v();
            for (u32 i = 0; i < trackCount && i < 128u; ++i) {
                const u32 id = r.u32v(), bits = r.u32v();
                c->restore_edit_track(id, bits);
            }
            (void)r.i64v(); (void)r.i64v();   // marcas da Edição antiga
            const u32 layerCount = r.u32v();
            for (u32 i = 0; i < layerCount; ++i) {
                const u32 lane = r.u32v();
                const bool unlinked = r.boolv();
                if (i >= c->order().size()) continue;
                if (Layer* l = c->layer(c->order().at(i))) { l->audioTrackId = lane; l->audioUnlinked = unlinked; }
            }
        }
        if (g_readingTimelineVersion >= 64) {
            const u32 boned = r.u32v();
            if (boned > c->order().size()) { r.fail(); return false; }
            for (u32 i = 0; i < boned; ++i) {
                const u32 index = r.u32v();
                const i32 node = r.i32v();
                if (index >= c->order().size() || node < 0 || node > 1'000'000) { r.fail(); return false; }
                if (Layer* l = c->layer(c->order().at(index)); l && l->parent.valid()) l->parentBone = node;
            }
            const f32 wet = r.f32v(), size = r.f32v();
            c->floor().wetness = std::isfinite(wet) ? std::clamp(wet, 0.0f, 1.0f) : 0.0f;
            c->floor().puddleSize = std::isfinite(size) ? std::clamp(size, 20.0f, 4000.0f) : 260.0f;
        }
        if (g_readingTimelineVersion >= 65) {
            c->set_hide_shy(r.boolv());
            const u32 layerCount = r.u32v();
            if (layerCount > c->order().size()) { r.fail(); return false; }
            for (u32 i = 0; i < layerCount; ++i) {
                const u32 bits = r.u32v();
                const u32 maskCount = r.u32v();
                Layer* l = c->layer(c->order().at(i));
                if (maskCount > kMaxMaskCount * 4u || (l && maskCount != l->masks.size())) { r.fail(); return false; }
                if (l) { l->shy = (bits & 1u) != 0; l->preserveTransparency = (bits & 2u) != 0; }
                for (u32 k = 0; k < maskCount; ++k) {
                    const u8 falloff = r.u8v();
                    if (l) l->masks[k].featherFalloff = falloff == 1 ? u8{1} : u8{0};
                }
            }
        }
        if (g_readingTimelineVersion >= 67) {
            const auto duration = [](i64 d) { return std::clamp<i64>(d, 0, kMaxMarkerDuration); };
            const u32 compMarkers = r.u32v();
            if (compMarkers > 100000u) { r.fail(); return false; }
            std::vector<Marker> marks = c->markers();
            for (u32 i = 0; i < compMarkers && r.good(); ++i) {
                const i64 d = r.i64v();
                std::string comment = r.str();
                if (i < marks.size()) { marks[i].duration = duration(d); marks[i].comment = std::move(comment); }
            }
            for (Marker& m : marks) c->put_marker(std::move(m));   // mesmo quadro: troca no lugar
            const i64 workIn = r.i64v(), workOut = r.i64v();
            c->set_work_area(workIn >= 0 && workOut > workIn ? workIn : -1, workIn >= 0 && workOut > workIn ? workOut : -1);
            const u32 layerCount = r.u32v();
            if (layerCount > c->order().size()) { r.fail(); return false; }
            for (u32 i = 0; i < layerCount && r.good(); ++i) {
                const u32 n = r.u32v();
                if (n > 100000u) { r.fail(); return false; }
                Layer* l = c->layer(c->order().at(i));
                for (u32 k = 0; k < n && r.good(); ++k) {
                    Marker m;
                    m.frame = FrameIndex{r.i64v()};
                    m.color = r.u32v();
                    m.kind = r.u32v();
                    m.label = r.str();
                    m.duration = duration(r.i64v());
                    m.comment = r.str();
                    if (l) l->markers.push_back(std::move(m));
                }
                if (l) {
                    std::stable_sort(l->markers.begin(), l->markers.end(),
                                     [](const Marker& a, const Marker& b) { return a.frame.value < b.frame.value; });
                    l->markers.erase(std::unique(l->markers.begin(), l->markers.end(),
                                                 [](const Marker& a, const Marker& b) { return a.frame == b.frame; }),
                                     l->markers.end());
                }
            }
        }
        // v68 (AE animation): auto-orientar, câmera de dois nós + POI e os keys
        // do texto-fonte de cada camada (na ordem). Antes dela: tudo desligado.
        if (g_readingTimelineVersion >= 68) {
            const u32 layerCount = r.u32v();
            if (layerCount > c->order().size()) { r.fail(); return false; }
            const auto fin = [](f32 v, f32 lo, f32 hi, f32 fallback) { return std::isfinite(v) ? std::clamp(v, lo, hi) : fallback; };
            const auto color = [&r, &fin]() {
                Vec4 c4;
                c4.x = fin(r.f32v(), 0.0f, 1.0f, 1.0f); c4.y = fin(r.f32v(), 0.0f, 1.0f, 1.0f);
                c4.z = fin(r.f32v(), 0.0f, 1.0f, 1.0f); c4.w = fin(r.f32v(), 0.0f, 1.0f, 1.0f);
                return c4;
            };
            for (u32 i = 0; i < layerCount && r.good(); ++i) {
                Layer* l = c->layer(c->order().at(i));
                const u8 orient = r.u8v();
                const bool twoNode = r.boolv();
                const f32 px = r.f32v(), py = r.f32v(), pz = r.f32v();
                const u32 keyCount = r.u32v();
                if (keyCount > 100000u) { r.fail(); return false; }
                std::vector<TextKey> keys;
                for (u32 k = 0; k < keyCount && r.good(); ++k) {
                    TextKey key;
                    key.frame = r.i64v();
                    key.content = r.str();
                    const u32 spans = r.u32v();
                    if (spans > 100000u) { r.fail(); return false; }
                    for (u32 s = 0; s < spans && r.good(); ++s) {
                        TextSpan sp;
                        sp.start = r.u32v(); sp.end = r.u32v(); sp.hasColor = r.boolv();
                        sp.color = color();
                        sp.weight = static_cast<u16>(std::min<u32>(r.u32v(), 1000u));
                        sp.scale = fin(r.f32v(), 0.1f, 10.0f, 1.0f);
                        if (sp.end > sp.start) key.spans.push_back(sp);
                    }
                    key.size = fin(r.f32v(), 1.0f, 2000.0f, 72.0f);
                    key.color = color();
                    key.strokeWidth = fin(r.f32v(), 0.0f, 200.0f, 0.0f);
                    key.strokeColor = color();
                    key.fontFamily = r.str();
                    key.fontWeight = static_cast<u16>(std::clamp<u32>(r.u32v(), 100u, 1000u));
                    key.fontItalic = r.boolv();
                    key.fontPath = r.str();
                    key.alignment = std::min(r.u32v(), 2u);
                    keys.push_back(std::move(key));
                }
                if (l && l->kind == LayerKind::Text) {
                    const u32 animators = r.u32v();
                    if (animators != l->text.animators.size()) { r.fail(); return false; }
                    for (TextAnimator& a : l->text.animators) a.skewAxis = fin(r.f32v(), -36000.0f, 36000.0f, 0.0f);
                }
                if (!l) continue;
                l->autoOrient = orient <= 2 ? orient : u8{0};
                if (l->kind == LayerKind::Camera) {
                    l->camera.twoNode = twoNode;
                    l->camera.poi = Vec3{fin(px, -1.0e6f, 1.0e6f, 0.0f), fin(py, -1.0e6f, 1.0e6f, 0.0f), fin(pz, -1.0e6f, 1.0e6f, 0.0f)};
                }
                if (l->kind == LayerKind::Text) {
                    std::stable_sort(keys.begin(), keys.end(), [](const TextKey& a, const TextKey& b) { return a.frame < b.frame; });
                    keys.erase(std::unique(keys.begin(), keys.end(), [](const TextKey& a, const TextKey& b) { return a.frame == b.frame; }),
                               keys.end());
                    l->text.sourceKeys = std::move(keys);
                }
            }
        }
        // v69: preenchimento com TEXTURA do texto. Antes dela: cor lisa.
        if (g_readingTimelineVersion >= 69) {
            const u32 textured = r.u32v();
            if (textured > c->order().size()) { r.fail(); return false; }
            for (u32 i = 0; i < textured && r.good(); ++i) {
                const u32 index = r.u32v();
                TextTexture t;
                t.kind = r.u8v(); t.mapping = r.u8v(); t.stroke = r.boolv();
                t.scale = r.f32v(); t.rotation = r.f32v(); t.offset.x = r.f32v(); t.offset.y = r.f32v();
                t.contrast = r.f32v(); t.brightness = r.f32v();
                t.tint.x = r.f32v(); t.tint.y = r.f32v(); t.tint.z = r.f32v(); t.tint.w = r.f32v();
                t.speed = r.f32v(); t.relief = r.f32v(); t.lightAngle = r.f32v();
                t.seed = r.u32v(); t.image = r.u64v();
                if (index >= c->order().size()) { r.fail(); return false; }
                Layer* l = c->layer(c->order().at(index));
                if (l && l->kind == LayerKind::Text) l->text.texture = sanitized(t);
            }
        }
        // v70: o restante do animador de texto do AE e a ordem preenchimento/traço.
        // Antes dela: os padrões (traço sem mudança, tracking só para depois).
        if (g_readingTimelineVersion >= 70) {
            const u32 texts = r.u32v();
            if (texts > c->order().size()) { r.fail(); return false; }
            const auto fin = [](f32 v, f32 lo, f32 hi, f32 fallback) { return std::isfinite(v) ? std::clamp(v, lo, hi) : fallback; };
            for (u32 i = 0; i < texts && r.good(); ++i) {
                const u32 index = r.u32v();
                const u8 order = r.u8v();
                const u32 animators = r.u32v();
                if (index >= c->order().size() || animators > 10000u) { r.fail(); return false; }
                Layer* l = c->layer(c->order().at(index));
                const bool text = l && l->kind == LayerKind::Text;
                if (text && animators != l->text.animators.size()) { r.fail(); return false; }
                if (text) l->text.renderOrder = order <= 2 ? order : u8{0};
                for (u32 k = 0; k < animators && r.good(); ++k) {
                    const f32 hue = r.f32v(), sat = r.f32v(), bri = r.f32v(), op = r.f32v(), value = r.f32v(), anchor = r.f32v();
                    const u8 range = r.u8v(), type = r.u8v();
                    if (!text) continue;
                    TextAnimator& a = l->text.animators[k];
                    a.strokeHue = fin(hue, -36000.0f, 36000.0f, 0.0f);
                    a.strokeSaturation = fin(sat, -100.0f, 100.0f, 0.0f);
                    a.strokeBrightness = fin(bri, -100.0f, 100.0f, 0.0f);
                    a.strokeOpacity = fin(op, 0.0f, 100.0f, 100.0f);
                    a.charValue = fin(value, 0.0f, 1114111.0f, 0.0f);
                    a.lineAnchor = fin(anchor, -1000.0f, 1000.0f, 0.0f);
                    a.charRange = range == 1 ? u8{1} : u8{0};
                    a.trackingType = type <= 2 ? type : u8{2};
                }
                if (g_readingTimelineVersion < 71) continue;   // v71: a expressão do texto-fonte
                const bool exprOn = r.boolv();
                std::string exprSource = r.str();
                if (exprSource.size() > expr::kMaxSourceBytes) { r.fail(); return false; }
                if (text) {
                    l->text.sourceExpressionEnabled = exprOn;
                    l->text.sourceExpression = exprSource.empty() ? nullptr : expr::compile(exprSource);
                }
                if (g_readingTimelineVersion < 72) continue;   // v72: mistura entre caracteres e alinhamento
                const u16 blend = r.u16v();
                if (text) l->text.interCharBlend = blend <= static_cast<u16>(kLastBlendMode) ? blend : u16{0};
                for (u32 k = 0; k < animators && r.good(); ++k) {
                    const u8 align = r.u8v();
                    if (text) l->text.animators[k].charAlign = align <= 3 ? align : u8{3};
                }
            }
        }
        // v74: qualidade e amostragem (AE layers). Antes dela: Melhor/bilinear.
        if (g_readingTimelineVersion >= 74) {
            const u32 qualified = r.u32v();
            if (qualified > c->order().size()) { r.fail(); return false; }
            for (u32 i = 0; i < qualified && r.good(); ++i) {
                const u32 index = r.u32v();
                const u8 bits = r.u8v();
                if (index >= c->order().size()) { r.fail(); return false; }
                if (Layer* l = c->layer(c->order().at(index))) {
                    const u8 q = static_cast<u8>(bits & 3u);
                    l->quality = q <= 2 ? q : u8{0};
                    l->sampling = (bits & 4u) != 0 ? u8{1} : u8{0};
                }
            }
        }
        // v75: Evolução parada e Repetir do clipe dos modelos 3D. Antes dela:
        // o clipe toca sozinho, em laço (Model3DData padrão).
        if (g_readingTimelineVersion >= 75) {
            const u32 models = r.u32v();
            if (models > c->order().size()) { r.fail(); return false; }
            for (u32 i = 0; i < models && r.good(); ++i) {
                const u32 index = r.u32v();
                const f32 progress = r.f32v();
                const bool loop = r.boolv();
                if (index >= c->order().size()) { r.fail(); return false; }
                Layer* l = c->layer(c->order().at(index));
                if (!l || l->kind != LayerKind::Model3D) continue;
                l->model.animProgress = std::isfinite(progress) && progress >= 0.0f ? std::min(progress, 1.0f) : -1.0f;
                l->model.animLoop = loop;
            }
        }
        // v76: Começar em / De trás para frente / Ida e volta e a emissão dos
        // materiais. Antes dela: o clipe do começo, para frente, só de ida, e a
        // emissão do arquivo (Model3DData e MaterialOverride padrão).
        if (g_readingTimelineVersion >= 76) {
            const u32 extras = r.u32v();
            if (extras > c->order().size()) { r.fail(); return false; }
            const auto unit = [](f32 v, f32 hi) { return std::isfinite(v) ? std::clamp(v, 0.0f, hi) : 0.0f; };
            for (u32 i = 0; i < extras && r.good(); ++i) {
                const u32 index = r.u32v();
                const f32 start = r.f32v();
                const u8 flags = r.u8v();
                const u32 glowing = r.u32v();
                if (index >= c->order().size() || glowing > 4096u) { r.fail(); return false; }
                Layer* l = c->layer(c->order().at(index));
                const bool model = l && l->kind == LayerKind::Model3D;
                if (model) {
                    l->model.animStart = unit(start, 1.0f);
                    l->model.animReverse = (flags & 1u) != 0;
                    l->model.animPingPong = (flags & 2u) != 0;
                }
                for (u32 k = 0; k < glowing && r.good(); ++k) {
                    const u32 material = r.u32v();
                    const u32 bits = r.u32v() & kMaterialEmissionMask;
                    const f32 er = r.f32v(), eg = r.f32v(), eb = r.f32v(), strength = r.f32v();
                    if (!model || !bits || material >= 4096u) continue;
                    MaterialOverride* target = nullptr;
                    for (MaterialOverride& o : l->model.materials) if (o.materialIndex == material) { target = &o; break; }
                    if (!target) {
                        MaterialOverride o;
                        o.materialIndex = material;
                        l->model.materials.push_back(o);
                        target = &l->model.materials.back();
                    }
                    target->mask |= bits;
                    target->emissive = Vec3{unit(er, 1.0f), unit(eg, 1.0f), unit(eb, 1.0f)};
                    target->emissiveStrength = unit(strength, kMaterialEmissionMax);
                }
            }
        }

        c->rebuild_draw_order();
        // Máscara de recorte de um arquivo mexido à mão (ou de versão futura):
        // só as regras de validade (fundo, elegibilidade, base).
        (void)enforce_clip_chains(*c, nullptr);
    }

    // Pré-composições apontam para a composição pelo id do ARQUIVO: com uma
    // composição apagada no meio (buraco de slot) ou reaproveitada (geração
    // nova), o id desta sessão é outro e a pré-composição abriria vazia.
    auto remapComp = [&compMap](CompositionId old) {
        if (!old.valid()) return CompositionId{};
        for (const auto& [pack, now] : compMap) if (pack == old.pack()) return now;
        return CompositionId{};
    };
    for (const auto& [pack, cid] : compMap) {
        (void)pack;
        if (Composition* c = t.composition(cid)) {
            c->layers().for_each([&](LayerId, Layer& l) {
                if (l.nested.composition.valid()) l.nested.composition = remapComp(l.nested.composition);
            });
        }
    }
    if (const CompositionId root = remapComp(CompositionId::unpack(rootPack)); root.valid()) t.set_root(root);
    else if (rootPack != 0) t.set_root(t.current());
    if (const CompositionId cur = remapComp(CompositionId::unpack(currentPack)); cur.valid()) (void)t.set_current(cur);
    if (salvage && !r.good()) {
        if (salvaged) *salvaged = true;
        return !compMap.empty();
    }
    return r.good();
}

void apply_assets_section(const u8* data, usize size, Project& p) {
    ByteReader r(data, size);
    const u32 count = r.u32v();
    if (count > 65536u) { r.skip_to_end(); return; }
    for (u32 i = 0; i < count && r.good(); ++i) {
        r.u64v();   // id antigo, remapeado
        Asset a;
        read_asset(r, a);
        (void)p.add_asset(std::move(a));
    }
}

/// Seção Scene3D (v1): o "Otimizar modelo" de cada asset, na MESMA ordem da
/// seção Assets (os ids são remapeados na leitura; a ordem não). Seção à parte
/// de propósito: a Assets (v1) tem layout fixo e um leitor antigo pula seção
/// desconhecida sem perder nada; o novo, sem esta seção, abre tudo Original.
///   u32 quantos · por asset: u8 qualidade · u32 triângulos do arquivo
std::vector<u8> build_scene3d_section(const Project& p) {
    ByteWriter w;
    u32 count = 0;
    p.for_each_asset([&](AssetId, const Asset&) { ++count; });
    w.u32v(count);
    p.for_each_asset([&w](AssetId, const Asset& a) {
        w.u8v(a.model.importQuality);
        w.u32v(a.model.sourceTriangles);
    });
    return std::vector<u8>(w.bytes().begin(), w.bytes().end());
}

bool project_has_optimized_models(const Project& p) {
    bool any = false;
    p.for_each_asset([&](AssetId, const Asset& a) { any = any || a.model.importQuality != 0 || a.model.sourceTriangles != 0; });
    return any;
}

void apply_scene3d_section(const u8* data, usize size, Project& p) {
    ByteReader r(data, size);
    const u32 count = r.u32v();
    u32 assets = 0;
    p.for_each_asset([&](AssetId, const Asset&) { ++assets; });
    if (!r.good() || count != assets) return;   // outra lista de assets: não adivinha
    p.for_each_asset([&](AssetId, Asset& a) {
        if (!r.good()) return;
        const u8 q = r.u8v();
        const u32 tris = r.u32v();
        if (!r.good() || a.kind != AssetKind::Model3D) return;
        a.model.importQuality = q <= 2 ? q : 0;
        a.model.sourceTriangles = tris;
    });
}

/// Seção Rig3D (v1, 0.3.6 AutoRig): a receita do rig de cada asset, na mesma
/// ordem da seção Assets (como a Scene3D). Seção à parte: leitor antigo pula
/// e abre o modelo sem o rig; projeto sem rig não grava a seção.
///   u32 quantos · por asset: string receita (vazia = sem rig)
std::vector<u8> build_rig3d_section(const Project& p) {
    ByteWriter w;
    u32 count = 0;
    p.for_each_asset([&](AssetId, const Asset&) { ++count; });
    w.u32v(count);
    p.for_each_asset([&w](AssetId, const Asset& a) { w.str(a.model.rig); });
    return std::vector<u8>(w.bytes().begin(), w.bytes().end());
}

bool project_has_rigs(const Project& p) {
    bool any = false;
    p.for_each_asset([&](AssetId, const Asset& a) { any = any || !a.model.rig.empty(); });
    return any;
}

void apply_rig3d_section(const u8* data, usize size, Project& p) {
    ByteReader r(data, size);
    const u32 count = r.u32v();
    u32 assets = 0;
    p.for_each_asset([&](AssetId, const Asset&) { ++assets; });
    if (!r.good() || count != assets) return;   // outra lista de assets: não adivinha
    p.for_each_asset([&](AssetId, Asset& a) {
        if (!r.good()) return;
        std::string spec = r.str();
        if (!r.good() || a.kind != AssetKind::Model3D || spec.size() > 8192) return;
        a.model.rig = std::move(spec);
    });
}

/// Seção SourceWindow (v1, 1.0.2 "importar só o trecho"): a janela de cada
/// asset, na ordem da seção Assets. Seção à parte: o leitor antigo pula e o
/// projeto sem trecho cortado não grava a seção (fica byte a byte igual).
///   u32 quantos · por asset: i64 início da janela (µs), string origem
std::vector<u8> build_source_window_section(const Project& p) {
    ByteWriter w;
    u32 count = 0;
    p.for_each_asset([&](AssetId, const Asset&) { ++count; });
    w.u32v(count);
    p.for_each_asset([&w](AssetId, const Asset& a) {
        w.i64v(a.windowStartUs);
        w.str(a.originRef);
    });
    return std::vector<u8>(w.bytes().begin(), w.bytes().end());
}

bool project_has_source_windows(const Project& p) {
    bool any = false;
    p.for_each_asset([&](AssetId, const Asset& a) { any = any || a.windowStartUs > 0 || !a.originRef.empty(); });
    return any;
}

void apply_source_window_section(const u8* data, usize size, Project& p) {
    ByteReader r(data, size);
    const u32 count = r.u32v();
    u32 assets = 0;
    p.for_each_asset([&](AssetId, const Asset&) { ++assets; });
    if (!r.good() || count != assets) return;   // outra lista de assets: não adivinha
    p.for_each_asset([&](AssetId, Asset& a) {
        if (!r.good()) return;
        const i64 start = r.i64v();
        std::string origin = r.str();
        if (!r.good() || origin.size() > 4096) return;
        // Uma hora de vídeo cabe com folga; um valor absurdo é dado ruim.
        if (start > 0 && start < (i64{1} << 46) && (a.kind == AssetKind::Video || a.kind == AssetKind::Audio)) {
            a.windowStartUs = start;
            register_source_window(a.sourcePath, start);
        }
        a.originRef = std::move(origin);
    });
}

/// Seção Plugins (v1): u32 quantos · por plugin: id, versão, u32 número do efeito.
std::vector<u8> build_plugins_section(const Project& p) {
    ByteWriter w;
    w.u32v(static_cast<u32>(p.plugin_refs().size()));
    for (const PluginRef& ref : p.plugin_refs()) { w.str(ref.id); w.str(ref.version); w.u32v(ref.typeId); }
    return std::vector<u8>(w.bytes().begin(), w.bytes().end());
}

/// Seção Expressions (v1), AE expressions (lote E): o que as expressões
/// ganharam e que não cabe nas trilhas — os itens do Menu suspenso
/// (`EffectInstance::menuItems`) e a expressão do caminho da máscara
/// (`Mask::pathExpression`). Seção à parte de propósito: a Timeline não muda
/// de versão, projeto sem nenhum dos dois fica byte a byte igual, e um leitor
/// antigo pula a seção (o menu volta a "Item 1..3", a máscara ao caminho
/// gravado). Camada = (composição na ordem da timeline, posição na ordem de
/// desenho), como a v74; efeito e máscara pelo id local.
///   u32 menus · por menu: u32 comp · u32 camada · u32 efeito · u32 itens · str…
///   u32 caminhos · por caminho: u32 comp · u32 camada · u32 máscara · bool ligada · str fonte
template <typename Fn>
void for_each_ordered_layer(const Project& p, Fn&& fn) {
    u32 ci = 0;
    p.timeline().for_each_composition([&](CompositionId, const Composition& c) {
        for (u32 i = 0; i < c.order().size(); ++i) {
            if (const Layer* l = c.layer(c.order().at(i))) fn(ci, i, *l);
        }
        ++ci;
    });
}

/// Seção VectorTree (v1), lote X do AE: o que a árvore de formas acrescenta ao
/// documento vetorial de cada camada (ordem livre, vários Preencher/Contorno/
/// Aparar/Repetidor/Mesclar, grupos de dentro, inclinação do grupo) — o fluxo
/// de vector::encode_tree. Seção à parte de propósito: a Timeline e o
/// documento vetorial de sempre não mudam de versão, projeto sem árvore fica
/// byte a byte igual, e um leitor antigo pula a seção (a camada abre com o
/// primeiro item de cada tipo, na ordem de sempre). Camada = (composição na
/// ordem da timeline, posição na ordem de desenho), como a seção Expressions.
///   u32 camadas · por camada: u32 comp · u32 camada · u32 floats · f32…
std::vector<u8> build_precomp_controls_section(const Project& project) {
    struct Row { u32 comp, layer; const Layer* value; };
    std::vector<Row> rows;
    for_each_ordered_layer(project, [&](u32 ci, u32 li, const Layer& layer) {
        if (layer.precompExposed || !layer.nested.overrides.empty()) rows.push_back({ci, li, &layer});
    });
    if (rows.empty()) return {};
    ByteWriter w;
    w.u32v(static_cast<u32>(rows.size()));
    for (const auto& row : rows) {
        const Layer& layer = *row.value;
        const auto* child = project.timeline().composition(layer.nested.composition);
        w.u32v(row.comp); w.u32v(row.layer); w.u8v(layer.precompExposed);
        w.u32v(child ? static_cast<u32>(layer.nested.overrides.size()) : 0);
        if (!child) continue;
        for (const auto& edit : layer.nested.overrides) {
            u32 target = kInvalidIndex;
            for (u32 i = 0; i < child->order().size(); ++i) {
                if (child->order().at(i) == edit.target) { target = i; break; }
            }
            w.u32v(target); w.u8v(static_cast<u8>(edit.kind));
            w.str(edit.text);
            w.vec4(edit.rgba);
        }
    }
    return {w.bytes().begin(), w.bytes().end()};
}

void apply_precomp_controls_section(const u8* data, usize size, Project& project) {
    ByteReader r(data, size);
    std::vector<Composition*> comps;
    auto& timeline = project.timeline();
    timeline.for_each_composition([&](CompositionId, Composition& c) { comps.push_back(&c); });
    const u32 count = r.u32v();
    if (count > 1000000u || count > r.remaining() / 13) return;
    for (u32 index = 0; index < count && r.good(); ++index) {
        const u32 ci = r.u32v(), li = r.u32v();
        const u8 bits = r.u8v();
        const u32 edits = r.u32v();
        if (edits > kMaxPrecompControls || edits > r.remaining() / 25) return;
        Layer* layer = ci < comps.size() && li < comps[ci]->order().size()
            ? comps[ci]->layer(comps[ci]->order().at(li)) : nullptr;
        const auto* child = layer && layer->kind == LayerKind::Composition ? timeline.composition(layer->nested.composition) : nullptr;
        std::vector<PrecompControlValue> values;
        for (u32 i = 0; i < edits && r.good(); ++i) {
            const u32 target = r.u32v();
            const u8 kind = r.u8v();
            std::string text = r.str();
            const Vec4 rgba = r.vec4();
            if (!child || kind > static_cast<u8>(PrecompControl::Opacity) || text.size() > kMaxPrecompText ||
                !std::isfinite(rgba.x) || !std::isfinite(rgba.y) || !std::isfinite(rgba.z) || !std::isfinite(rgba.w)) continue;
            const auto id = target < child->order().size() ? child->order().at(target) : LayerId{};
            values.push_back({id, static_cast<PrecompControl>(kind), std::move(text),
                {std::clamp(rgba.x, 0.f, 1.f), std::clamp(rgba.y, 0.f, 1.f), std::clamp(rgba.z, 0.f, 1.f), std::clamp(rgba.w, 0.f, 1.f)}});
        }
        if (layer && r.good()) {
            layer->precompExposed = bits & 7u;
            layer->nested.overrides = std::move(values);
        }
    }
}

bool project_has_vector_tree(const Project& p) {
    bool any = false;
    for_each_ordered_layer(p, [&](u32, u32, const Layer& l) {
        any = any || (l.kind == LayerKind::Shape && l.shape.shapeType == kShapeVector && vector::data_has_tree(l.shape.vector));
    });
    return any;
}

std::vector<u8> build_vector_tree_section(const Project& p) {
    ByteWriter w;
    u32 layers = 0;
    for_each_ordered_layer(p, [&](u32, u32, const Layer& l) {
        if (l.kind == LayerKind::Shape && l.shape.shapeType == kShapeVector && vector::data_has_tree(l.shape.vector)) ++layers;
    });
    w.u32v(layers);
    for_each_ordered_layer(p, [&](u32 ci, u32 li, const Layer& l) {
        if (l.kind != LayerKind::Shape || l.shape.shapeType != kShapeVector || !vector::data_has_tree(l.shape.vector)) return;
        std::vector<f32> tree;
        vector::encode_tree(l.shape.vector, tree);
        w.u32v(ci); w.u32v(li);
        w.u32v(static_cast<u32>(tree.size()));
        for (f32 v : tree) w.f32v(v);
    });
    return std::vector<u8>(w.bytes().begin(), w.bytes().end());
}

void apply_vector_tree_section(const u8* data, usize size, Project& p) {
    ByteReader r(data, size);
    std::vector<Composition*> comps;
    p.timeline().for_each_composition([&](CompositionId, Composition& c) { comps.push_back(&c); });
    const u32 layers = r.u32v();
    if (!r.good() || layers > 1000000u) return;
    for (u32 i = 0; i < layers && r.good(); ++i) {
        const u32 ci = r.u32v(), li = r.u32v(), n = r.u32v();
        if (!r.good() || n > 64u * 1024u * 1024u) return;
        std::vector<f32> tree(n);
        for (u32 k = 0; k < n && r.good(); ++k) tree[k] = r.f32v();
        if (!r.good()) return;
        if (ci >= comps.size() || li >= comps[ci]->order().size()) continue;
        Layer* l = comps[ci]->layer(comps[ci]->order().at(li));
        // Camada que não é mais vetorial, ou árvore que não casa com os grupos: fica o documento de sempre.
        if (!l || l->kind != LayerKind::Shape || l->shape.shapeType != kShapeVector) continue;
        (void)vector::decode_tree(tree.data(), tree.size(), l->shape.vector);
    }
}

/// Seção MotionSculpt (v1, 1.1.1): as gravações aplicadas de cada camada
/// (Layer::sculptTakes) para o painel reabrir e ajustar. Seção à parte: a
/// Timeline não muda de versão, projeto sem Motion Sculpt fica byte a byte
/// igual, e um leitor antigo pula (os keys continuam; só não dá para reabrir).
/// Camada = (composição na ordem da timeline, posição na ordem de desenho).
///   u32 camadas · por camada: u32 comp · u32 camada · u32 gravações ·
///   por gravação: u32 opções · f64… · u32 amostras (f64) · f64…
bool project_has_motion_sculpt(const Project& p) {
    bool any = false;
    for_each_ordered_layer(p, [&](u32, u32, const Layer& l) { any = any || (l.sculptTakes && !l.sculptTakes->empty()); });
    return any;
}

std::vector<u8> build_motion_sculpt_section(const Project& p) {
    ByteWriter w;
    u32 rows = 0;
    for_each_ordered_layer(p, [&](u32, u32, const Layer& l) { rows += l.sculptTakes && !l.sculptTakes->empty(); });
    w.u32v(rows);
    for_each_ordered_layer(p, [&](u32 ci, u32 li, const Layer& l) {
        if (!l.sculptTakes || l.sculptTakes->empty()) return;
        w.u32v(ci); w.u32v(li); w.u32v(static_cast<u32>(l.sculptTakes->size()));
        for (const MotionSculptTake& t : *l.sculptTakes) {
            w.u32v(MotionSculptTake::kOptions);
            for (const f64 v : t.options) w.f64v(v);
            w.u32v(static_cast<u32>(t.samples.size()));
            for (const f64 v : t.samples) w.f64v(v);
        }
    });
    return std::vector<u8>(w.bytes().begin(), w.bytes().end());
}

void apply_motion_sculpt_section(const u8* data, usize size, Project& p) {
    ByteReader r(data, size);
    std::vector<Composition*> comps;
    p.timeline().for_each_composition([&](CompositionId, Composition& c) { comps.push_back(&c); });
    const u32 rows = r.u32v();
    if (!r.good() || rows > 1000000u || rows > r.remaining() / 12) return;
    for (u32 row = 0; row < rows && r.good(); ++row) {
        const u32 ci = r.u32v(), li = r.u32v(), count = r.u32v();
        if (!r.good() || count > 4096u) return;
        auto takes = std::make_shared<std::vector<MotionSculptTake>>();
        bool valid = true;
        for (u32 k = 0; k < count && r.good(); ++k) {
            MotionSculptTake t;
            const u32 options = r.u32v();
            if (!r.good() || options > 64u || options > r.remaining() / 8) return;
            for (u32 i = 0; i < options; ++i) {
                const f64 v = r.f64v();
                if (i < MotionSculptTake::kOptions) t.options[i] = v;
                valid = valid && std::isfinite(v);
            }
            const u32 n = r.u32v();
            // 60 s de gesto a 240 Hz cabem com folga.
            if (!r.good() || n > (3u << 20) || n > r.remaining() / 8) return;
            t.samples.resize(n);
            for (u32 i = 0; i < n; ++i) { t.samples[i] = r.f64v(); valid = valid && std::isfinite(t.samples[i]); }
            valid = valid && n % 3 == 0 && n >= 6;
            takes->push_back(std::move(t));
        }
        if (!r.good()) return;
        if (!valid || takes->empty() || ci >= comps.size() || li >= comps[ci]->order().size()) continue;
        if (Layer* l = comps[ci]->layer(comps[ci]->order().at(li))) l->sculptTakes = std::move(takes);
    }
}

/// Seção TextMotion (v1, 1.1.5): as animações prontas do texto. Seção à parte:
/// a Timeline não muda de versão, projeto sem elas fica byte a byte igual, e um
/// leitor antigo pula (o animador fica neutro e o texto, parado). As trilhas do
/// progresso vão com as outras da camada.
///   u32 linhas · por linha: u32 comp · u32 camada · u32 animador · u16 id ·
///   f32 progresso · u32 ajustes · f32 por ajuste
/// 1.1.5: a curva do contador do texto dinâmico, só onde ela não é a padrão.
std::vector<u8> build_counter_curve_section(const Project& p) {
    const Vec4 standard = TextData{}.counterCurve;
    auto custom = [&](const Layer& l) {
        const Vec4& c = l.text.counterCurve;
        return c.x != standard.x || c.y != standard.y || c.z != standard.z || c.w != standard.w;
    };
    u32 rows = 0;
    for_each_ordered_layer(p, [&](u32, u32, const Layer& l) { rows += custom(l); });
    if (!rows) return {};
    ByteWriter w;
    w.u32v(rows);
    for_each_ordered_layer(p, [&](u32 ci, u32 li, const Layer& l) {
        if (!custom(l)) return;
        const Vec4& c = l.text.counterCurve;
        w.u32v(ci); w.u32v(li); w.f32v(c.x); w.f32v(c.y); w.f32v(c.z); w.f32v(c.w);
    });
    return std::vector<u8>(w.bytes().begin(), w.bytes().end());
}

void apply_counter_curve_section(const u8* data, usize size, Project& p) {
    ByteReader r(data, size);
    std::vector<Composition*> comps;
    p.timeline().for_each_composition([&](CompositionId, Composition& c) { comps.push_back(&c); });
    const u32 rows = r.u32v();
    if (!r.good() || rows > r.remaining() / 24) return;
    for (u32 row = 0; row < rows; ++row) {
        const u32 ci = r.u32v(), li = r.u32v();
        const f32 x = r.f32v(), y = r.f32v(), z = r.f32v(), v = r.f32v();
        if (!r.good()) return;
        if (!std::isfinite(x) || !std::isfinite(y) || !std::isfinite(z) || !std::isfinite(v)) continue;
        if (ci >= comps.size() || li >= comps[ci]->order().size()) continue;
        if (Layer* l = comps[ci]->layer(comps[ci]->order().at(li))) l->text.counterCurve = text::clamp_counter_curve(Vec4{x, y, z, v});
    }
}

/// Seção PuppetRig (v1, 1.1.6): nomes e poses dos parâmetros do rig de cada
/// Fantoche. Os valores (animáveis) vão nos parâmetros do efeito; só o que não
/// cabe num número fica aqui. Leitor antigo pula: o rig fica sem poses.
///   u32 linhas · por linha: u32 comp · u32 camada · u32 efeito (posição) ·
///   u32 id · u32 parâmetros · por parâmetro: str nome · 2× (u32 chaves ·
///   por chave u32 pino · f32 dx · f32 dy · f32 ângulo)
std::vector<u8> build_puppet_rig_section(const Project& p) {
    u32 rows = 0;
    for_each_ordered_layer(p, [&](u32, u32, const Layer& l) {
        for (const EffectInstance& e : l.effects) rows += !e.puppetRig.empty();
    });
    if (!rows) return {};
    ByteWriter w;
    w.u32v(rows);
    for_each_ordered_layer(p, [&](u32 ci, u32 li, const Layer& l) {
        for (u32 ei = 0; ei < l.effects.size(); ++ei) {
            const EffectInstance& e = l.effects[ei];
            if (e.puppetRig.empty()) continue;
            w.u32v(ci); w.u32v(li); w.u32v(ei); w.u32v(e.id);
            w.u32v(static_cast<u32>(e.puppetRig.size()));
            for (const PuppetRigParam& r : e.puppetRig) {
                w.str(r.name);
                for (const auto* keys : {&r.low, &r.high}) {
                    w.u32v(static_cast<u32>(keys->size()));
                    for (const PuppetPoseKey& k : *keys) { w.u32v(k.pin); w.f32v(k.delta.x); w.f32v(k.delta.y); w.f32v(k.angle); }
                }
            }
        }
    });
    return std::vector<u8>(w.bytes().begin(), w.bytes().end());
}

void apply_puppet_rig_section(const u8* data, usize size, Project& p) {
    ByteReader r(data, size);
    std::vector<Composition*> comps;
    p.timeline().for_each_composition([&](CompositionId, Composition& c) { comps.push_back(&c); });
    const u32 rows = r.u32v();
    if (!r.good() || rows > r.remaining() / 20) return;
    for (u32 row = 0; row < rows; ++row) {
        const u32 ci = r.u32v(), li = r.u32v(), ei = r.u32v(), id = r.u32v(), count = r.u32v();
        if (!r.good() || count > 64) return;
        std::vector<PuppetRigParam> rig(count);
        for (PuppetRigParam& param : rig) {
            param.name = r.str();
            if (param.name.size() > 64) param.name.resize(64);
            for (auto* keys : {&param.low, &param.high}) {
                const u32 n = r.u32v();
                if (!r.good() || n > 256 || n > r.remaining() / 16) return;
                for (u32 k = 0; k < n; ++k) {
                    PuppetPoseKey key;
                    key.pin = r.u32v();
                    key.delta.x = r.f32v(); key.delta.y = r.f32v(); key.angle = r.f32v();
                    if (!std::isfinite(key.delta.x) || !std::isfinite(key.delta.y) || !std::isfinite(key.angle) || key.pin >= 64) continue;
                    keys->push_back(key);
                }
            }
            if (!r.good()) return;
        }
        if (rig.size() > 8) rig.resize(8);
        if (ci >= comps.size() || li >= comps[ci]->order().size()) continue;
        Layer* l = comps[ci]->layer(comps[ci]->order().at(li));
        if (!l || ei >= l->effects.size() || l->effects[ei].id != id) continue;
        l->effects[ei].puppetRig = std::move(rig);
    }
}

/// Seção Bones2D (v1, 20/12/2026 — criador de Ossos): o que o rig 2D de cada
/// camada guarda além das juntas da Timeline (v38). Leitor antigo pula: os
/// ossos abrem sem nome, sem giro parado e com o raio automático.
///   u32 linhas · por linha: u32 comp · u32 camada · f32 raio · u32 juntas ·
///   por junta: u32 id · str nome · f32 ângulo · f32 dx · f32 dy
std::vector<u8> build_bones2d_section(const Project& p) {
    auto extra = [](const Layer& l) {
        if (l.rig.joints.empty()) return false;
        if (l.rig.influence != 0.0f) return true;
        for (const RigJoint& j : l.rig.joints)
            if (!j.name.empty() || j.angle != 0.0f || j.move.x != 0.0f || j.move.y != 0.0f) return true;
        return false;
    };
    u32 rows = 0;
    for_each_ordered_layer(p, [&](u32, u32, const Layer& l) { rows += extra(l); });
    if (!rows) return {};
    ByteWriter w;
    w.u32v(rows);
    for_each_ordered_layer(p, [&](u32 ci, u32 li, const Layer& l) {
        if (!extra(l)) return;
        w.u32v(ci); w.u32v(li);
        w.f32v(l.rig.influence);
        w.u32v(static_cast<u32>(l.rig.joints.size()));
        for (const RigJoint& j : l.rig.joints) {
            w.u32v(j.id);
            w.str(j.name);
            w.f32v(j.angle);
            w.f32v(j.move.x);
            w.f32v(j.move.y);
        }
    });
    return std::vector<u8>(w.bytes().begin(), w.bytes().end());
}

void apply_bones2d_section(const u8* data, usize size, Project& p) {
    ByteReader r(data, size);
    std::vector<Composition*> comps;
    p.timeline().for_each_composition([&](CompositionId, Composition& c) { comps.push_back(&c); });
    const u32 rows = r.u32v();
    if (!r.good() || rows > r.remaining() / 16) return;
    for (u32 row = 0; row < rows; ++row) {
        const u32 ci = r.u32v(), li = r.u32v();
        const f32 influence = r.f32v();
        const u32 count = r.u32v();
        if (!r.good() || count > 64) return;
        Layer* l = ci < comps.size() && li < comps[ci]->order().size() ? comps[ci]->layer(comps[ci]->order().at(li)) : nullptr;
        if (l) l->rig.influence = std::isfinite(influence) && influence > 0.0f ? std::min(influence, 16384.0f) : 0.0f;
        for (u32 k = 0; k < count; ++k) {
            const u32 id = r.u32v();
            std::string name = r.str();
            const f32 angle = r.f32v(), dx = r.f32v(), dy = r.f32v();
            if (!r.good()) return;
            if (!l) continue;
            for (RigJoint& j : l->rig.joints) {
                if (j.id != id) continue;
                if (name.size() > 64) name.resize(64);
                j.name = std::move(name);
                j.angle = std::isfinite(angle) ? angle : 0.0f;
                j.move = Vec2{std::isfinite(dx) ? dx : 0.0f, std::isfinite(dy) ? dy : 0.0f};
                break;
            }
        }
    }
}

/// Seção AudioClean (v1): o som limpo de cada camada. Leitor antigo pula e toca
/// o som original.
///   u32 linhas · por linha: u32 comp · u32 camada · u64 asset · f32 ruído · f32 voz
std::vector<u8> build_audio_clean_section(const Project& p) {
    const auto has = [&](const Layer& l) { return l.cleanSound.asset.valid() && l.cleanSound.of == l.source && p.asset(l.cleanSound.asset); };
    u32 rows = 0;
    for_each_ordered_layer(p, [&](u32, u32, const Layer& l) { rows += has(l); });
    if (!rows) return {};
    ByteWriter w;
    w.u32v(rows);
    for_each_ordered_layer(p, [&](u32 ci, u32 li, const Layer& l) {
        if (!has(l)) return;
        w.u32v(ci); w.u32v(li);
        w.u64v(l.cleanSound.asset.pack());
        w.f32v(l.cleanSound.denoise); w.f32v(l.cleanSound.voice);
    });
    return std::vector<u8>(w.bytes().begin(), w.bytes().end());
}

void apply_audio_clean_section(const u8* data, usize size, Project& p) {
    ByteReader r(data, size);
    std::vector<Composition*> comps;
    p.timeline().for_each_composition([&](CompositionId, Composition& c) { comps.push_back(&c); });
    const u32 rows = r.u32v();
    if (!r.good() || rows > r.remaining() / 24) return;
    for (u32 row = 0; row < rows; ++row) {
        const u32 ci = r.u32v(), li = r.u32v();
        const AssetId asset = AssetId::unpack(r.u64v());
        const f32 denoise = r.f32v(), voice = r.f32v();
        if (!r.good()) return;
        Layer* l = ci < comps.size() && li < comps[ci]->order().size() ? comps[ci]->layer(comps[ci]->order().at(li)) : nullptr;
        const Asset* a = p.asset(asset);
        if (!l || !a || a->kind != AssetKind::Audio || !std::isfinite(denoise) || !std::isfinite(voice)) continue;
        l->cleanSound = Layer::CleanSound{asset, l->source, std::clamp(denoise, 0.0f, 1.0f), std::clamp(voice, 0.0f, 1.0f)};
    }
}

/// Seção Mockups (v1): a composição que nasceu de um modelo do editor. Leitor
/// antigo pula: o grupo abre com as camadas, sem os campos fáceis.
///   u32 linhas · por linha: u32 comp · str modelo · str idioma · f32 escala ·
///   u32 n + n× (str chave, str valor) · u32 n + n× i32 camada (posição; −1) ·
///   u32 n + n× (str campo, i32 camada) · i32 comp da música · i32 camada · u64 asset
std::vector<u8> build_mockups_section(const Project& p) {
    std::vector<const Composition*> comps;
    u32 rows = 0;
    p.timeline().for_each_composition([&](CompositionId, const Composition& c) { comps.push_back(&c); rows += c.mockup() != nullptr; });
    if (!rows) return {};
    ByteWriter w;
    w.u32v(rows);
    for (u32 ci = 0; ci < comps.size(); ++ci) {
        const MockupData* m = comps[ci]->mockup().get();
        if (!m) continue;
        w.u32v(ci);
        w.str(m->model); w.str(m->lang); w.f32v(m->scale);
        w.u32v(static_cast<u32>(m->values.size()));
        for (const auto& [k, v] : m->values) { w.str(k); w.str(v); }
        w.u32v(static_cast<u32>(m->layers.size()));
        for (const LayerId id : m->layers) w.i32v(comps[ci]->order().index_of(id));
        w.u32v(static_cast<u32>(m->media.size()));
        for (const auto& [f, id] : m->media) { w.str(f); w.i32v(comps[ci]->order().index_of(id)); }
        i32 mc = -1, ml = -1;
        for (u32 i = 0; i < comps.size(); ++i)
            if (m->musicComp.valid() && comps[i] == p.timeline().composition(m->musicComp)) { mc = static_cast<i32>(i); ml = comps[i]->order().index_of(m->musicLayer); }
        w.i32v(mc); w.i32v(ml); w.u64v(m->musicAsset.pack());
    }
    return std::vector<u8>(w.bytes().begin(), w.bytes().end());
}

void apply_mockups_section(const u8* data, usize size, Project& p) {
    ByteReader r(data, size);
    std::vector<Composition*> comps;
    std::vector<CompositionId> ids;
    p.timeline().for_each_composition([&](CompositionId id, Composition& c) { comps.push_back(&c); ids.push_back(id); });
    const u32 rows = r.u32v();
    if (!r.good() || rows > r.remaining() / 20) return;
    for (u32 row = 0; row < rows; ++row) {
        const u32 ci = r.u32v();
        auto m = std::make_shared<MockupData>();
        m->model = r.str(); m->lang = r.str(); m->scale = r.f32v();
        if (!std::isfinite(m->scale) || m->scale <= 0.0f) m->scale = 1.0f;
        const Composition* c = ci < comps.size() ? comps[ci] : nullptr;
        auto layer = [&](const Composition* from, i32 i) {
            return from && i >= 0 && static_cast<u32>(i) < from->order().size() ? from->order().at(static_cast<u32>(i)) : LayerId{};
        };
        u32 n = r.u32v();
        if (!r.good() || n > r.remaining() / 2) return;
        for (u32 i = 0; i < n; ++i) { std::string k = r.str(); m->values.emplace_back(std::move(k), r.str()); }
        n = r.u32v();
        if (!r.good() || n > r.remaining() / 4) return;
        for (u32 i = 0; i < n; ++i) m->layers.push_back(layer(c, r.i32v()));
        n = r.u32v();
        if (!r.good() || n > r.remaining() / 5) return;
        for (u32 i = 0; i < n; ++i) { std::string f = r.str(); m->media.emplace_back(std::move(f), layer(c, r.i32v())); }
        const i32 mc = r.i32v(), ml = r.i32v();
        m->musicAsset = AssetId::unpack(r.u64v());
        if (!r.good()) return;
        if (mc >= 0 && static_cast<u32>(mc) < comps.size()) {
            m->musicComp = ids[static_cast<u32>(mc)];
            m->musicLayer = layer(comps[static_cast<u32>(mc)], ml);
        }
        if (!p.asset(m->musicAsset)) { m->musicAsset = {}; m->musicComp = {}; m->musicLayer = {}; }
        if (ci < comps.size()) comps[ci]->set_mockup(std::move(m));
    }
}

/// Seção Deformers (v1, 1.2.0 F9): o rig dos Deformadores de cada efeito
/// aurea.rig.deformers. Os VALORES (animáveis) vão nos parâmetros do efeito;
/// aqui o que não cabe num número. Leitor antigo pula: o efeito abre vazio.
///   u32 linhas · por linha: u32 comp · u32 camada · u32 efeito (posição) ·
///   u32 id · u32 parâmetros · por parâmetro: str nome · f32 mín · f32 máx ·
///   f32 padrão · u32 pêndulos · por pêndulo: i32 entrada · i32 saída ·
///   f32 duração · f32 reação · f32 amortecimento · u8 ligado · u32
///   deformadores · por deformador: str nome · i32 pai · u32 colunas · u32
///   linhas · f32 x0 · f32 y0 · f32 x1 · f32 y1 · i32 A · i32 B · u8 visível ·
///   u32 n + n× (f32 dx, f32 dy) da base · u32 keyforms · por keyform: f32 a ·
///   f32 b · u32 n + n× (f32 dx, f32 dy)
std::vector<u8> build_deformers_section(const Project& p) {
    u32 rows = 0;
    for_each_ordered_layer(p, [&](u32, u32, const Layer& l) {
        for (const EffectInstance& e : l.effects) rows += !e.deformerRig.empty();
    });
    if (!rows) return {};
    ByteWriter w;
    w.u32v(rows);
    auto offsets = [&](const std::vector<Vec2>& v) {
        w.u32v(static_cast<u32>(v.size()));
        for (const Vec2& o : v) { w.f32v(o.x); w.f32v(o.y); }
    };
    for_each_ordered_layer(p, [&](u32 ci, u32 li, const Layer& l) {
        for (u32 ei = 0; ei < l.effects.size(); ++ei) {
            const EffectInstance& e = l.effects[ei];
            const DeformerRig& rig = e.deformerRig;
            if (rig.empty()) continue;
            w.u32v(ci); w.u32v(li); w.u32v(ei); w.u32v(e.id);
            w.u32v(static_cast<u32>(rig.params.size()));
            for (const DeformerParam& q : rig.params) { w.str(q.name); w.f32v(q.min); w.f32v(q.max); w.f32v(q.def); }
            w.u32v(static_cast<u32>(rig.pendulums.size()));
            for (const DeformerPendulum& q : rig.pendulums) {
                w.i32v(q.input); w.i32v(q.output);
                w.f32v(q.duration); w.f32v(q.reaction); w.f32v(q.damping);
                w.u8v(q.on ? 1 : 0);
            }
            w.u32v(static_cast<u32>(rig.deformers.size()));
            for (const DeformerNode& d : rig.deformers) {
                w.str(d.name);
                w.i32v(d.parent);
                w.u32v(d.cols); w.u32v(d.rows);
                w.f32v(d.x0); w.f32v(d.y0); w.f32v(d.x1); w.f32v(d.y1);
                w.i32v(d.paramA); w.i32v(d.paramB);
                w.u8v(d.visible ? 1 : 0);
                offsets(d.base);
                w.u32v(static_cast<u32>(d.keyforms.size()));
                for (const DeformerKeyform& k : d.keyforms) { w.f32v(k.a); w.f32v(k.b); offsets(k.offsets); }
            }
        }
    });
    return std::vector<u8>(w.bytes().begin(), w.bytes().end());
}

void apply_deformers_section(const u8* data, usize size, Project& p) {
    ByteReader r(data, size);
    std::vector<Composition*> comps;
    p.timeline().for_each_composition([&](CompositionId, Composition& c) { comps.push_back(&c); });
    const u32 rows = r.u32v();
    if (!r.good() || rows > r.remaining() / 28) return;
    auto finite = [](f32 v, f32 def) { return std::isfinite(v) ? v : def; };
    auto offsets = [&](std::vector<Vec2>& v) {
        const u32 n = r.u32v();
        if (!r.good() || n > 121 || n > r.remaining() / 8) return false;
        v.resize(n);
        for (Vec2& o : v) { o.x = finite(r.f32v(), 0.0f); o.y = finite(r.f32v(), 0.0f); }
        return r.good();
    };
    for (u32 row = 0; row < rows; ++row) {
        const u32 ci = r.u32v(), li = r.u32v(), ei = r.u32v(), id = r.u32v();
        DeformerRig rig;
        const u32 np = r.u32v();
        if (!r.good() || np > 64) return;
        rig.params.resize(np);
        for (DeformerParam& q : rig.params) {
            q.name = r.str();
            if (q.name.size() > 64) q.name.resize(64);
            q.min = finite(r.f32v(), -1.0f); q.max = finite(r.f32v(), 1.0f); q.def = finite(r.f32v(), 0.0f);
            if (!(q.max > q.min)) { q.min = -1.0f; q.max = 1.0f; }
            q.def = std::clamp(q.def, q.min, q.max);
        }
        const u32 nq = r.u32v();
        if (!r.good() || nq > 64) return;
        rig.pendulums.resize(nq);
        for (DeformerPendulum& q : rig.pendulums) {
            q.input = r.i32v(); q.output = r.i32v();
            q.duration = std::clamp(finite(r.f32v(), 0.5f), 0.05f, 10.0f);
            q.reaction = std::clamp(finite(r.f32v(), 0.5f), 0.0f, 2.0f);
            q.damping = std::clamp(finite(r.f32v(), 0.3f), 0.0f, 1.0f);
            q.on = r.u8v() != 0;
        }
        const u32 nd = r.u32v();
        if (!r.good() || nd > 256) return;
        rig.deformers.resize(nd);
        for (DeformerNode& d : rig.deformers) {
            d.name = r.str();
            if (d.name.size() > 64) d.name.resize(64);
            d.parent = r.i32v();
            d.cols = r.u32v(); d.rows = r.u32v();
            d.x0 = r.f32v(); d.y0 = r.f32v(); d.x1 = r.f32v(); d.y1 = r.f32v();
            d.paramA = r.i32v(); d.paramB = r.i32v();
            d.visible = r.u8v() != 0;
            if (!offsets(d.base)) return;
            const u32 nk = r.u32v();
            if (!r.good() || nk > 1024) return;
            d.keyforms.resize(nk);
            for (DeformerKeyform& k : d.keyforms) {
                k.a = finite(r.f32v(), 0.0f); k.b = finite(r.f32v(), 0.0f);
                if (!offsets(k.offsets)) return;
            }
            if (!r.good()) return;
        }
        if (!r.good()) return;
        // Tetos do motor e consistência (grade, pai, parâmetros).
        if (rig.params.size() > deformer::kMaxParams) rig.params.resize(deformer::kMaxParams);
        if (rig.pendulums.size() > deformer::kMaxPendulums) rig.pendulums.resize(deformer::kMaxPendulums);
        if (rig.deformers.size() > deformer::kMaxDeformers) rig.deformers.resize(deformer::kMaxDeformers);
        for (u32 i = 0; i < rig.deformers.size(); ++i) {
            DeformerNode& d = rig.deformers[i];
            if (d.keyforms.size() > deformer::kMaxKeyforms) d.keyforms.resize(deformer::kMaxKeyforms);
            deformer::sanitize(d);
            if (!deformer::param_used(rig, d.paramA)) d.paramA = -1;
            if (d.paramA < 0 || !deformer::param_used(rig, d.paramB) || d.paramB == d.paramA) d.paramB = -1;
        }
        for (u32 i = 0; i < rig.deformers.size(); ++i)
            if (!deformer::valid_parent(rig, i, rig.deformers[i].parent)) rig.deformers[i].parent = -1;
        if (ci >= comps.size() || li >= comps[ci]->order().size()) continue;
        Layer* l = comps[ci]->layer(comps[ci]->order().at(li));
        if (!l || ei >= l->effects.size() || l->effects[ei].id != id) continue;
        if (l->effects[ei].type != effect_type_id(deformer::kDeformersKey)) continue;
        l->effects[ei].deformerRig = std::move(rig);
    }
}

std::vector<u8> build_text_motion_section(const Project& p) {
    ByteWriter w;
    u32 rows = 0;
    for_each_ordered_layer(p, [&](u32, u32, const Layer& l) {
        for (const TextAnimator& a : l.text.animators) rows += a.motion != 0;
    });
    if (!rows) return {};
    w.u32v(rows);
    for_each_ordered_layer(p, [&](u32 ci, u32 li, const Layer& l) {
        for (u32 ai = 0; ai < l.text.animators.size(); ++ai) {
            const TextAnimator& a = l.text.animators[ai];
            if (!a.motion) continue;
            w.u32v(ci); w.u32v(li); w.u32v(ai); w.u16v(a.motion); w.f32v(a.motionProgress);
            w.u32v(text::kMotionParamCount);
            for (const f32 v : a.motionParams) w.f32v(v);
        }
    });
    return std::vector<u8>(w.bytes().begin(), w.bytes().end());
}

void apply_text_motion_section(const u8* data, usize size, Project& p) {
    ByteReader r(data, size);
    std::vector<Composition*> comps;
    p.timeline().for_each_composition([&](CompositionId, Composition& c) { comps.push_back(&c); });
    const u32 rows = r.u32v();
    if (!r.good() || rows > r.remaining() / 22) return;
    for (u32 row = 0; row < rows && r.good(); ++row) {
        const u32 ci = r.u32v(), li = r.u32v(), ai = r.u32v();
        const u16 id = r.u16v();
        const f32 progress = r.f32v();
        const u32 count = r.u32v();
        if (!r.good() || count > 64u) return;
        // Animação de uma versão mais nova: o animador fica neutro.
        TextAnimator made = text::make_motion_animator(id);
        made.motionProgress = std::isfinite(progress) ? std::clamp(progress, 0.0f, 100.0f) : 100.0f;
        for (u32 k = 0; k < count; ++k) {
            const f32 v = r.f32v();
            if (made.motion && k < text::kMotionParamCount && std::isfinite(v))
                made.motionParams[k] = text::clamp_animator_param(made, text::kMotionParam0 + k, v);
        }
        if (!r.good()) return;
        if (!made.motion || ci >= comps.size() || li >= comps[ci]->order().size()) continue;
        Layer* l = comps[ci]->layer(comps[ci]->order().at(li));
        if (!l || ai >= l->text.animators.size()) continue;
        TextAnimator& a = l->text.animators[ai];
        a.motion = made.motion;
        a.motionProgress = made.motionProgress;
        std::copy(std::begin(made.motionParams), std::end(made.motionParams), std::begin(a.motionParams));
    }
}

std::vector<u8> build_camera_targets_section(const Project& p) {
    struct Row { u32 comp, camera, target; };
    std::vector<Row> rows;
    u32 ci = 0;
    p.timeline().for_each_composition([&](CompositionId, const Composition& comp) {
        for (u32 i = 0; i < comp.order().size(); ++i) {
            const Layer* camera = comp.layer(comp.order().at(i));
            if (!camera || camera->kind != LayerKind::Camera || !camera->camera.lookTarget.valid()) continue;
            const i32 target = comp.z_index_of(camera->camera.lookTarget);
            if (target >= 0) rows.push_back({ci, i, static_cast<u32>(target)});
        }
        ++ci;
    });
    if (rows.empty()) return {};
    ByteWriter w;
    w.u32v(static_cast<u32>(rows.size()));
    for (const auto& row : rows) {
        w.u32v(row.comp);
        w.u32v(row.camera);
        w.u32v(row.target);
    }
    return std::vector<u8>(w.bytes().begin(), w.bytes().end());
}

void apply_camera_targets_section(const u8* data, usize size, Project& p) {
    ByteReader r(data, size);
    const u32 rows = r.u32v();
    if (!r.good() || rows > r.remaining() / 12) return;
    std::vector<Composition*> comps;
    p.timeline().for_each_composition([&](CompositionId, Composition& comp) { comps.push_back(&comp); });
    for (u32 i = 0; i < rows; ++i) {
        const u32 ci = r.u32v(), camera = r.u32v(), target = r.u32v();
        if (ci >= comps.size() || camera == target) continue;
        Composition& comp = *comps[ci];
        if (camera >= comp.order().size() || target >= comp.order().size()) continue;
        Layer* layer = comp.layer(comp.order().at(camera));
        if (layer && layer->kind == LayerKind::Camera) layer->camera.lookTarget = comp.order().at(target);
    }
}

/// Seção FreeEase (v1, dez/2026): os pontos das curvas livres
/// (Interpolation::FreeCurve, Track::freeEases). Seção à parte: a Timeline não
/// muda de versão, projeto sem curva livre fica byte a byte igual, e um leitor
/// antigo pula (lê o trecho como Linear). Só as entradas cujo keyframe é
/// FreeCurve vão para o arquivo. Camada = (composição na ordem da timeline,
/// posição na ordem de desenho), como a MotionSculpt; trilha = 0 as trilhas da
/// camada (propriedade, efeito, parâmetro) ou 1 o Remapear tempo.
///   u32 linhas · por linha: u32 comp · u32 camada · u8 trilha · u16 propriedade ·
///   u32 efeito · u32 parâmetro · i64 tempo · u32 pontos · f32×6 por ponto
template <typename Fn>
void for_each_free_ease(const Layer& l, Fn&& fn) {
    auto visit = [&](u8 which, const Track& t) {
        for (const FreeEaseKey& e : t.freeEases) {
            if (!e.points || e.points->size() < 2) continue;
            const u32 at = t.find_exact(e.time);
            if (at == kInvalidIndex || t.keys[at].interp != Interpolation::FreeCurve) continue;
            fn(which, t, e);
        }
    };
    for (u32 i = 0; i < l.tracks.size(); ++i) visit(0, l.tracks.at(i));
    visit(1, l.timeRemap);
}

std::vector<u8> build_free_ease_section(const Project& p) {
    u32 rows = 0;
    for_each_ordered_layer(p, [&](u32, u32, const Layer& l) {
        for_each_free_ease(l, [&](u8, const Track&, const FreeEaseKey&) { ++rows; });
    });
    if (rows == 0) return {};
    ByteWriter w;
    w.u32v(rows);
    for_each_ordered_layer(p, [&](u32 ci, u32 li, const Layer& l) {
        for_each_free_ease(l, [&](u8 which, const Track& t, const FreeEaseKey& e) {
            w.u32v(ci); w.u32v(li); w.u8v(which);
            w.u16v(static_cast<u16>(t.property));
            w.u32v(t.effectIndex); w.u32v(t.effectParamIndex);
            w.i64v(e.time.value);
            w.u32v(static_cast<u32>(e.points->size()));
            for (const FreeEasePoint& q : *e.points) {
                w.f32v(q.x); w.f32v(q.y); w.f32v(q.inX); w.f32v(q.inY); w.f32v(q.outX); w.f32v(q.outY);
            }
        });
    });
    return std::vector<u8>(w.bytes().begin(), w.bytes().end());
}

void apply_free_ease_section(const u8* data, usize size, Project& p) {
    ByteReader r(data, size);
    std::vector<Composition*> comps;
    p.timeline().for_each_composition([&](CompositionId, Composition& c) { comps.push_back(&c); });
    const u32 rows = r.u32v();
    // Linha mínima: 4+4+1+2+4+4+8+4 = 31 bytes.
    if (!r.good() || rows > r.remaining() / 31) return;
    for (u32 row = 0; row < rows && r.good(); ++row) {
        const u32 ci = r.u32v(), li = r.u32v();
        const u8 which = r.u8v();
        const u16 property = r.u16v();
        const u32 effect = r.u32v(), param = r.u32v();
        const FrameIndex time{r.i64v()};
        const u32 n = r.u32v();
        if (!r.good() || n > kFreeEaseMaxPoints || n > r.remaining() / (4 * kFreeEaseFloats)) return;
        std::vector<f32> v(static_cast<usize>(n) * kFreeEaseFloats);
        for (f32& f : v) f = r.f32v();
        if (!r.good()) return;
        if (ci >= comps.size() || li >= comps[ci]->order().size() || n < 2
            || property >= static_cast<u16>(TrackProperty::_Count)) continue;
        Layer* l = comps[ci]->layer(comps[ci]->order().at(li));
        if (!l) continue;
        Track* t = which == 1 ? &l->timeRemap
                              : l->tracks.find(static_cast<TrackProperty>(property), effect, param);
        if (!t) continue;
        const u32 at = t->find_exact(time);
        if (at == kInvalidIndex || t->keys[at].interp != Interpolation::FreeCurve) continue;
        std::vector<FreeEasePoint> points;
        free_ease_from_floats(v.data(), n, points);
        t->put_free_ease(time, std::move(points));
    }
}

bool project_has_expression_extras(const Project& p) {
    bool any = false;
    for_each_ordered_layer(p, [&](u32, u32, const Layer& l) {
        for (const EffectInstance& e : l.effects) any = any || !e.menuItems.empty();
        for (const Mask& m : l.masks) any = any || m.pathExpression != nullptr;
    });
    return any;
}

std::vector<u8> build_expressions_section(const Project& p) {
    ByteWriter w;
    u32 menus = 0, paths = 0;
    for_each_ordered_layer(p, [&](u32, u32, const Layer& l) {
        for (const EffectInstance& e : l.effects) if (!e.menuItems.empty()) ++menus;
        for (const Mask& m : l.masks) if (m.pathExpression) ++paths;
    });
    w.u32v(menus);
    for_each_ordered_layer(p, [&](u32 ci, u32 li, const Layer& l) {
        for (const EffectInstance& e : l.effects) {
            if (e.menuItems.empty()) continue;
            w.u32v(ci); w.u32v(li); w.u32v(e.id);
            w.u32v(static_cast<u32>(e.menuItems.size()));
            for (const std::string& s : e.menuItems) w.str(s);
        }
    });
    w.u32v(paths);
    for_each_ordered_layer(p, [&](u32 ci, u32 li, const Layer& l) {
        for (const Mask& m : l.masks) {
            if (!m.pathExpression) continue;
            w.u32v(ci); w.u32v(li); w.u32v(m.id);
            w.boolv(m.pathExpressionEnabled);
            w.str(m.pathExpression->source);
        }
    });
    return std::vector<u8>(w.bytes().begin(), w.bytes().end());
}

void apply_expressions_section(const u8* data, usize size, Project& p) {
    ByteReader r(data, size);
    std::vector<Composition*> comps;
    p.timeline().for_each_composition([&](CompositionId, Composition& c) { comps.push_back(&c); });
    auto layer_at = [&](u32 ci, u32 li) -> Layer* {
        if (ci >= comps.size() || li >= comps[ci]->order().size()) return nullptr;
        return comps[ci]->layer(comps[ci]->order().at(li));
    };
    const u32 menus = r.u32v();
    if (!r.good() || menus > 65536u) return;
    for (u32 i = 0; i < menus && r.good(); ++i) {
        const u32 ci = r.u32v(), li = r.u32v(), effectId = r.u32v(), count = r.u32v();
        if (!r.good() || count > expr::kMaxMenuItems) return;
        std::vector<std::string> items;
        items.reserve(count);
        for (u32 k = 0; k < count && r.good(); ++k) {
            std::string s = r.str();
            if (s.size() > 256) s.resize(256);
            items.push_back(std::move(s));
        }
        if (!r.good()) return;
        Layer* l = layer_at(ci, li);
        if (!l) continue;
        for (EffectInstance& e : l->effects) {
            if (e.id == effectId && expr::is_menu_control(e.type)) e.menuItems = items;
        }
    }
    const u32 paths = r.u32v();
    if (!r.good() || paths > 65536u) return;
    for (u32 i = 0; i < paths && r.good(); ++i) {
        const u32 ci = r.u32v(), li = r.u32v(), maskId = r.u32v();
        const bool enabled = r.boolv();
        std::string source = r.str();
        if (!r.good() || source.size() > expr::kMaxSourceBytes) return;
        Layer* l = layer_at(ci, li);
        if (!l || source.empty()) continue;
        for (Mask& m : l->masks) {
            if (m.id != maskId) continue;
            m.pathExpression = expr::compile(source);
            m.pathExpressionEnabled = enabled;
            m.cacheKey = 0;
        }
    }
}

/// Seção MaskRig (v1), lote M: o que as máscaras e o rig do AE ganharam.
/// Seção à parte, como a Expressions: a Timeline não muda de versão, projeto
/// sem nada disso fica byte a byte igual e um leitor antigo pula a seção (as
/// máscaras voltam ao feather comum e os nulos ficam onde estavam). Camadas
/// pelo par (composição na ordem da timeline, posição na ordem de desenho);
/// máscara e efeito pelo id local.
///   u32 máscaras · por máscara: u32 comp · u32 camada · u32 id · u8 chaves
///     (1 travada, 2 oculta, 4 RotoBezier) · f32 featherY · u32 tensões · f32…
///     · u32 pontos de feather · (u32 trecho · f32 t · f32 raio · f32 tensão ·
///     u8 segurar)… · u32 vértices ligados · (u32 vértice · u32 camada)…
///   u32 camadas · por camada: u32 comp · u32 camada · u8 modo · u8 tipo do
///     caminho · u32 camada de origem · u32 a · u32 b · u32 vértice · f32
///     progresso · u32 efeito do progresso · u8 bits (1 laço, 2 orientar) ·
///     u32 vértices vetoriais · (u32 grupo · u32 caminho · u32 vértice · u32 camada)…
bool mask_has_rig(const Mask& m) noexcept {
    return m.locked || m.hidden || m.rotoBezier || m.featherY >= 0.0f || !m.rotoTension.empty()
        || !m.featherPoints.empty() || !m.drivers.empty();
}
bool layer_has_rig(const Layer& l) noexcept {
    return l.pathFollow.mode != PathFollow::kNone || !l.vectorDrivers.empty();
}

bool project_has_mask_rig(const Project& p) {
    bool any = false;
    p.timeline().for_each_composition([&](CompositionId, const Composition& c) {
        for (u32 i = 0; i < c.order().size() && !any; ++i) {
            const Layer* l = c.layer(c.order().at(i));
            if (!l) continue;
            any = layer_has_rig(*l);
            for (const Mask& m : l->masks) any = any || mask_has_rig(m);
        }
    });
    return any;
}

std::vector<u8> build_mask_rig_section(const Project& p) {
    ByteWriter w;
    constexpr u32 kNoLayer = 0xFFFFFFFFu;
    auto order_of = [](const Composition& c, LayerId id) {
        for (u32 i = 0; i < c.order().size(); ++i) if (c.order().at(i) == id) return i;
        return kNoLayer;
    };
    u32 masks = 0, layers = 0;
    p.timeline().for_each_composition([&](CompositionId, const Composition& c) {
        for (u32 i = 0; i < c.order().size(); ++i) {
            const Layer* l = c.layer(c.order().at(i));
            if (!l) continue;
            if (layer_has_rig(*l)) ++layers;
            for (const Mask& m : l->masks) if (mask_has_rig(m)) ++masks;
        }
    });
    w.u32v(masks);
    u32 ci = 0;
    p.timeline().for_each_composition([&](CompositionId, const Composition& c) {
        for (u32 i = 0; i < c.order().size(); ++i) {
            const Layer* l = c.layer(c.order().at(i));
            if (!l) continue;
            for (const Mask& m : l->masks) {
                if (!mask_has_rig(m)) continue;
                w.u32v(ci); w.u32v(i); w.u32v(m.id);
                w.u8v(static_cast<u8>((m.locked ? 1u : 0u) | (m.hidden ? 2u : 0u) | (m.rotoBezier ? 4u : 0u)));
                w.f32v(m.featherY);
                w.u32v(static_cast<u32>(m.rotoTension.size()));
                for (const f32 t : m.rotoTension) w.f32v(t);
                w.u32v(static_cast<u32>(m.featherPoints.size()));
                for (const MaskFeatherPoint& f : m.featherPoints) {
                    w.u32v(f.segment); w.f32v(f.t); w.f32v(f.radius); w.f32v(f.tension); w.u8v(f.hold ? 1 : 0);
                }
                w.u32v(static_cast<u32>(m.drivers.size()));
                for (const PathVertexDriver& d : m.drivers) { w.u32v(d.vertex); w.u32v(order_of(c, d.driver)); }
            }
        }
        ++ci;
    });
    w.u32v(layers);
    ci = 0;
    p.timeline().for_each_composition([&](CompositionId, const Composition& c) {
        for (u32 i = 0; i < c.order().size(); ++i) {
            const Layer* l = c.layer(c.order().at(i));
            if (!l || !layer_has_rig(*l)) continue;
            const PathFollow& f = l->pathFollow;
            w.u32v(ci); w.u32v(i);
            w.u8v(f.mode); w.u8v(f.pathKind);
            w.u32v(order_of(c, f.source));
            w.u32v(f.a); w.u32v(f.b); w.u32v(f.vertex);
            w.f32v(f.progress);
            w.u32v(f.progressEffect);
            w.u8v(static_cast<u8>((f.loop ? 1u : 0u) | (f.orient ? 2u : 0u)));
            w.u32v(static_cast<u32>(l->vectorDrivers.size()));
            for (const VectorPathDriver& d : l->vectorDrivers) {
                w.u32v(d.group); w.u32v(d.path); w.u32v(d.vertex); w.u32v(order_of(c, d.driver));
            }
        }
        ++ci;
    });
    return std::vector<u8>(w.bytes().begin(), w.bytes().end());
}

void apply_mask_rig_section(const u8* data, usize size, Project& p) {
    ByteReader r(data, size);
    std::vector<Composition*> comps;
    p.timeline().for_each_composition([&](CompositionId, Composition& c) { comps.push_back(&c); });
    auto layer_at = [&](u32 ci, u32 li) -> Layer* {
        if (ci >= comps.size() || li >= comps[ci]->order().size()) return nullptr;
        return comps[ci]->layer(comps[ci]->order().at(li));
    };
    auto id_at = [&](u32 ci, u32 li) -> LayerId {
        if (ci >= comps.size() || li >= comps[ci]->order().size()) return LayerId{};
        return comps[ci]->order().at(li);
    };
    auto unit = [](f32 v, f32 fallback) { return std::isfinite(v) ? std::clamp(v, 0.0f, 1.0f) : fallback; };
    const u32 masks = r.u32v();
    if (!r.good() || masks > 1'000'000u) return;
    for (u32 i = 0; i < masks && r.good(); ++i) {
        const u32 ci = r.u32v(), li = r.u32v(), maskId = r.u32v();
        const u8 bits = r.u8v();
        const f32 featherY = r.f32v();
        const u32 tensions = r.u32v();
        if (!r.good() || tensions > 4096u) return;
        std::vector<f32> tension(tensions);
        for (f32& t : tension) t = unit(r.f32v(), 1.0f);
        const u32 feathers = r.u32v();
        if (!r.good() || feathers > kMaxFeatherPoints) return;
        std::vector<MaskFeatherPoint> feather(feathers);
        for (MaskFeatherPoint& f : feather) {
            f.segment = std::min<u32>(r.u32v(), 4096u);
            f.t = unit(r.f32v(), 0.0f);
            const f32 radius = r.f32v();
            f.radius = std::isfinite(radius) ? std::clamp(radius, -2000.0f, 2000.0f) : 0.0f;
            f.tension = unit(r.f32v(), 0.0f);
            f.hold = r.u8v() != 0;
        }
        const u32 drivers = r.u32v();
        if (!r.good() || drivers > kMaxPathDrivers) return;
        std::vector<PathVertexDriver> driver;
        driver.reserve(drivers);
        for (u32 k = 0; k < drivers && r.good(); ++k) {
            const u32 vertex = r.u32v(), other = r.u32v();
            const LayerId id = id_at(ci, other);
            if (id.valid() && other != li && vertex <= 4096u) driver.push_back(PathVertexDriver{vertex, id});
        }
        if (!r.good()) return;
        Layer* l = layer_at(ci, li);
        if (!l) continue;
        for (Mask& m : l->masks) {
            if (m.id != maskId) continue;
            m.locked = (bits & 1u) != 0;
            m.hidden = (bits & 2u) != 0;
            m.rotoBezier = (bits & 4u) != 0;
            m.featherY = std::isfinite(featherY) && featherY >= 0.0f ? std::min(featherY, 2000.0f) : -1.0f;
            m.rotoTension = tension;
            m.featherPoints = feather;
            m.drivers = driver;
            m.cacheKey = 0;
        }
    }
    const u32 layers = r.u32v();
    if (!r.good() || layers > 1'000'000u) return;
    for (u32 i = 0; i < layers && r.good(); ++i) {
        const u32 ci = r.u32v(), li = r.u32v();
        PathFollow f;
        const u8 mode = r.u8v(), pathKind = r.u8v();
        const u32 source = r.u32v();
        f.a = r.u32v(); f.b = r.u32v(); f.vertex = r.u32v();
        const f32 progress = r.f32v();
        f.progressEffect = r.u32v();
        const u8 bits = r.u8v();
        const u32 drivers = r.u32v();
        if (!r.good() || drivers > kMaxPathDrivers) return;
        std::vector<VectorPathDriver> driver;
        driver.reserve(drivers);
        for (u32 k = 0; k < drivers && r.good(); ++k) {
            const u32 group = r.u32v(), path = r.u32v(), vertex = r.u32v(), other = r.u32v();
            const LayerId id = id_at(ci, other);
            if (id.valid() && other != li && vertex <= 4096u) driver.push_back(VectorPathDriver{group, path, vertex, id});
        }
        if (!r.good()) return;
        Layer* l = layer_at(ci, li);
        if (!l) continue;
        f.source = id_at(ci, source);
        f.mode = mode <= PathFollow::kTrace && f.source.valid() && source != li ? mode : PathFollow::kNone;
        f.pathKind = pathKind <= PathFollow::kVector ? pathKind : PathFollow::kMask;
        f.progress = std::isfinite(progress) ? std::clamp(progress, -100000.0f, 100000.0f) : 0.0f;
        f.loop = (bits & 1u) != 0;
        f.orient = (bits & 2u) != 0;
        l->pathFollow = f.mode == PathFollow::kNone ? PathFollow{} : f;
        l->vectorDrivers = std::move(driver);
        if (!l->vectorDrivers.empty()) pathrig::note_vector_drivers();
    }
}

void apply_plugins_section(const u8* data, usize size, Project& p) {
    ByteReader r(data, size);
    const u32 count = r.u32v();
    if (!r.good() || count > 4096) return;
    std::vector<PluginRef> refs;
    refs.reserve(count);
    for (u32 i = 0; i < count; ++i) {
        PluginRef ref;
        ref.id = r.str();
        ref.version = r.str();
        ref.typeId = r.u32v();
        if (!r.good()) return;
        refs.push_back(std::move(ref));
    }
    p.set_plugin_refs(std::move(refs));
}

// -----------------------------------------------------------------------------
// Migrações registradas. A E/S de arquivo mora em FileIO (escrita atômica com
// fsync checado, .bak e injeção de falha para os testes de disco cheio).
// -----------------------------------------------------------------------------

struct MigrationEntry {
    SectionKind kind;
    u32 fromVersion;
    SectionMigrationFn fn;
};
MigrationEntry g_migrations[32]{};
u32 g_migrationCount = 0;

// -----------------------------------------------------------------------------
// Índice de seções no arquivo.
//
// Layout:
//   [FileHeader]
//   [SectionHeader x sectionCount]
//   [bytes da secao 0]
//   [bytes da secao 1]
//   ...
//
// Os cabeçalhos ficam TODOS no início, contíguos. Assim `peek` lê só o começo
// do arquivo para montar o índice completo — a Home lista 200 projetos sem ler
// 200 vezes dezenas de MB.
// -----------------------------------------------------------------------------
constexpr usize kFileHeaderSize = 64;
constexpr usize kSectionHeaderSize = 40;

void encode_file_header(u8* buf, const FileHeader& h) noexcept {
    std::memset(buf, 0, kFileHeaderSize);
    ByteWriter w;
    w.u32v(h.magic);
    w.u16v(h.formatVersion);
    w.u16v(h.minReaderVersion);
    w.u32v(h.sectionCount);
    w.u64v(h.indexOffset);
    w.u64v(h.totalSize);
    w.raw(h.appVersion, 32);
    std::memcpy(buf, w.bytes().data(), w.size() < kFileHeaderSize ? w.size() : kFileHeaderSize);
}

void decode_file_header(const u8* buf, FileHeader& h) noexcept {
    ByteReader r(buf, kFileHeaderSize);
    h.magic = r.u32v();
    h.formatVersion = r.u16v();
    h.minReaderVersion = r.u16v();
    h.sectionCount = r.u32v();
    h.indexOffset = r.u64v();
    h.totalSize = r.u64v();
    r.raw(h.appVersion, 32);
}

void encode_section_header(u8* buf, const SectionHeader& s) noexcept {
    std::memset(buf, 0, kSectionHeaderSize);
    ByteWriter w;
    w.u16v(static_cast<u16>(s.kind));
    w.u32v(s.version);
    w.u64v(s.offset);
    w.u64v(s.size);
    w.u64v(s.rawSize);
    w.u32v(s.crc32);
    w.u32v(s.flags);
    std::memcpy(buf, w.bytes().data(), w.size() < kSectionHeaderSize ? w.size() : kSectionHeaderSize);
}

void decode_section_header(const u8* buf, SectionHeader& s) noexcept {
    ByteReader r(buf, kSectionHeaderSize);
    s.kind = static_cast<SectionKind>(r.u16v());
    s.version = r.u32v();
    s.offset = r.u64v();
    s.size = r.u64v();
    s.rawSize = r.u64v();
    s.crc32 = r.u32v();
    s.flags = r.u32v();
}

} // namespace

// -----------------------------------------------------------------------------
// API pública
// -----------------------------------------------------------------------------
Status ProjectSerializer::encode(const Project& project, const SaveOptions& options,
                                 std::vector<u8>& file) {
    (void)options;
    struct PendingSection {
        SectionKind kind;
        u32 version;
        std::vector<u8> data;
    };

    std::vector<PendingSection> sections;
    sections.push_back(PendingSection{SectionKind::Project, 1, build_project_section(project)});
    u32 timelineVersion = project.editor_settings().selectedLayers.size() > kLegacyLayerCount
        ? kExtendedLayerTimelineVersion : kTimelineSectionVersion;
    project.timeline().for_each_composition([&](CompositionId, const Composition& comp) {
        const auto& pp = comp.post_process();
        if (pp.contactShadowStrength != 1.0f || pp.fogHeightEnabled
            || pp.fogHeightMeters != 3.0f || pp.fogBaseHeightMeters != 0.0f) {
            timelineVersion = kSceneVfxTimelineVersion;
        }
        if (timelineVersion >= kMaterialFinishTimelineVersion) return;
        if (comp.order().size() > kLegacyLayerCount)
            timelineVersion = std::max(timelineVersion, kExtendedLayerTimelineVersion);
        comp.layers().for_each([&](LayerId, const Layer& layer) {
            if (timelineVersion >= kMaterialFinishTimelineVersion) return;
            if (layer.transitionIn > 5 || layer.transitionOut > 5)
                timelineVersion = std::max(timelineVersion, kCutPresetTimelineVersion);
            if (layer.cutPreset) timelineVersion = kCutAdjustmentTimelineVersion;
            if (std::any_of(layer.model.materials.begin(), layer.model.materials.end(),
                            [](const MaterialOverride& material) { return material.finishProfile != 0; }))
                timelineVersion = kMaterialFinishTimelineVersion;
        });
    });
    // v85 só quando alguma camada inclina a luz própria (o resto grava como antes).
    project.timeline().for_each_composition([&](CompositionId, const Composition& comp) {
        comp.layers().for_each([&](LayerId, const Layer& layer) {
            if (layer.environmentElevation != 0.0f) timelineVersion = std::max(timelineVersion, kObjectLightTimelineVersion);
            if (layer.model.sceneLightsFileUnlit) timelineVersion = std::max(timelineVersion, kSceneLightsUnlitTimelineVersion);
        });
        // v87 só quando alguma composição liga o traçado de raios (F2).
        if (comp.post_process().rayTracing != 0) timelineVersion = std::max(timelineVersion, kRayTracingTimelineVersion);
        // v88 só com material avançado ou o traçado em meia resolução.
        if (comp.post_process().rayTracing != 0 && comp.post_process().rayTracingVersion != 0) timelineVersion = kMaterialLobesTimelineVersion;
        comp.layers().for_each([&](LayerId, const Layer& layer) {
            if (layer.model.fileLobes || std::any_of(layer.model.materials.begin(), layer.model.materials.end(), [](const MaterialOverride& o) {
                    return (o.mask & kMaterialLobeMask) != 0 || scene3d::has_library_surface(o.finishProfile);
                })) timelineVersion = kMaterialLobesTimelineVersion;
        });
    });
    sections.push_back(PendingSection{SectionKind::Timeline, timelineVersion,
        build_timeline_section(project, timelineVersion)});
    sections.push_back(PendingSection{SectionKind::Assets, 1, build_assets_section(project)});
    // Só quando algum modelo foi otimizado: projeto sem 3D fica byte a byte igual.
    if (project_has_optimized_models(project))
        sections.push_back(PendingSection{SectionKind::Scene3D, 1, build_scene3d_section(project)});
    if (project_has_rigs(project))
        sections.push_back(PendingSection{SectionKind::Rig3D, 1, build_rig3d_section(project)});
    if (project_has_source_windows(project))
        sections.push_back(PendingSection{SectionKind::SourceWindow, 1, build_source_window_section(project)});
    if (!project.plugin_refs().empty())
        sections.push_back(PendingSection{SectionKind::Plugins, 1, build_plugins_section(project)});
    // AE expressions: só quando há Menu suspenso com itens ou expressão de caminho.
    if (project_has_expression_extras(project))
        sections.push_back(PendingSection{SectionKind::Expressions, 1, build_expressions_section(project)});
    // Lote M: só quando alguma máscara/camada usa as chaves novas ou uma ligação de caminho.
    if (project_has_mask_rig(project))
        sections.push_back(PendingSection{SectionKind::MaskRig, 1, build_mask_rig_section(project)});
    // Lote X: só quando alguma camada vetorial usa a árvore de formas.
    if (project_has_vector_tree(project))
        sections.push_back(PendingSection{SectionKind::VectorTree, 1, build_vector_tree_section(project)});
    // 1.1.1: só quando alguma camada guarda um Motion Sculpt.
    if (project_has_motion_sculpt(project))
        sections.push_back(PendingSection{SectionKind::MotionSculpt, 1, build_motion_sculpt_section(project)});
    if (auto targets = build_camera_targets_section(project); !targets.empty())
        sections.push_back(PendingSection{SectionKind::CameraTargets, 1, std::move(targets)});
    // Dez/2026: só quando algum trecho usa a curva livre.
    if (auto free = build_free_ease_section(project); !free.empty())
        sections.push_back(PendingSection{SectionKind::FreeEase, 1, std::move(free)});
    if (auto motions = build_text_motion_section(project); !motions.empty())
        sections.push_back(PendingSection{SectionKind::TextMotion, 1, std::move(motions)});
    if (auto counters = build_counter_curve_section(project); !counters.empty())
        sections.push_back(PendingSection{SectionKind::CounterCurve, 1, std::move(counters)});
    // 1.1.6: só quando algum Fantoche tem parâmetros de rig.
    if (auto rig = build_puppet_rig_section(project); !rig.empty())
        sections.push_back(PendingSection{SectionKind::PuppetRig, 1, std::move(rig)});
    // 1.2.0 (F9): só quando algum efeito Deformadores tem rig.
    if (auto deformers = build_deformers_section(project); !deformers.empty())
        sections.push_back(PendingSection{SectionKind::Deformers, 1, std::move(deformers)});
    // 20/12/2026 (Ossos): só quando algum rig 2D tem nome, giro parado ou raio.
    if (auto bones = build_bones2d_section(project); !bones.empty())
        sections.push_back(PendingSection{SectionKind::Bones2D, 1, std::move(bones)});
    // 01/2027: só quando alguma camada tem o som limpo.
    if (auto clean = build_audio_clean_section(project); !clean.empty())
        sections.push_back(PendingSection{SectionKind::AudioClean, 1, std::move(clean)});
    // 01/2027: só quando alguma composição nasceu de um modelo do editor.
    if (auto models = build_mockups_section(project); !models.empty())
        sections.push_back(PendingSection{SectionKind::Mockups, 1, std::move(models)});
    if (auto controls = build_precomp_controls_section(project); !controls.empty())
        sections.push_back(PendingSection{SectionKind::PrecompControls, 1, std::move(controls)});

    // As seções Animations, Effects, Scene3D, Particles, Fonts e Thumbnails
    // existem no enum e no índice, mas ainda não são gravadas separadamente:
    // keyframes vão dentro da seção Timeline junto com as layers. Declarar as
    // seções vazias seria pior do que não as declarar — um leitor futuro as
    // encontraria vazias e concluiria que o projeto não tem animação.
    //
    // A gravação incremental por seção (`SaveOptions::incremental`) depende
    // disso estar separado e NÃO está implementada. Está registrado aqui e em
    // Serialization.hpp.

    const u64 indexOffset = kFileHeaderSize;
    const u64 dataOffset = indexOffset + kSectionHeaderSize * sections.size();

    usize total = static_cast<usize>(dataOffset);
    for (const PendingSection& s : sections) total += s.data.size();
    file.clear();
    file.reserve(total);
    file.resize(static_cast<usize>(dataOffset));

    std::vector<SectionHeader> headers;
    headers.reserve(sections.size());

    u64 cursor = dataOffset;
    for (const PendingSection& s : sections) {
        SectionHeader h;
        h.kind = s.kind;
        h.version = s.version;
        h.offset = cursor;
        h.size = s.data.size();
        h.rawSize = s.data.size();
        h.crc32 = crc32(s.data.data(), s.data.size());
        // Bit 0 = comprimido. Fica DESLIGADO porque a compressão (deflate) não
        // está implementada. Ligar sem comprimir produziria um arquivo que
        // mente sobre o próprio conteúdo.
        h.flags = 0;
        headers.push_back(h);

        file.insert(file.end(), s.data.begin(), s.data.end());
        cursor += s.data.size();
    }

    for (usize i = 0; i < headers.size(); ++i) {
        encode_section_header(file.data() + indexOffset + kSectionHeaderSize * i, headers[i]);
    }

    FileHeader fh;
    fh.sectionCount = static_cast<u32>(sections.size());
    fh.indexOffset = indexOffset;
    fh.totalSize = cursor;
    std::snprintf(fh.appVersion, sizeof(fh.appVersion), "%d.%d.%d",
                  AUREA_VERSION_MAJOR, AUREA_VERSION_MINOR, AUREA_VERSION_PATCH);
    encode_file_header(file.data(), fh);
    return OkStatus;
}

Status ProjectSerializer::write_encoded(const std::vector<u8>& file, const std::string& path,
                                        const SaveOptions& options, std::string* outError) {
    // Escrita atômica (FileIO): temporário → fflush/fsync/fclose checados →
    // .bak da versão anterior → rename. Uma queda ou um disco cheio no meio
    // deixa o arquivo antigo intacto — nunca um .aurea pela metade, que seria
    // pior do que não ter salvado.
    fileio::AtomicWriteOptions wo;
    wo.fsync = options.fsyncOnComplete;
    wo.keepBackup = options.keepBackup;
    const Status s = fileio::write_atomic(path, file.data(), file.size(), wo, outError);
    if (!s.ok()) return s;
    AUREA_LOG_INFO("projeto gravado (%llu bytes)", static_cast<unsigned long long>(file.size()));
    return OkStatus;
}

Status ProjectSerializer::save(const Project& project, const std::string& path,
                               const SaveOptions& options,
                               std::string* outError) {
    std::vector<u8> file;
    if (const Status s = encode(project, options, file); !s.ok()) return s;
    return write_encoded(file, path, options, outError);
}

Status ProjectSerializer::load(Project& out, const std::string& path,
                               const LoadOptions& options,
                               LoadReport* outReport,
                               std::string* outError) {
    std::vector<u8> file;
    // Teto de 2 GB: um .aurea maior que isso é corrupção ou um arquivo que não
    // é do Aurea, e tentar alocar seria o caminho para o OOM killer.
    if (!fileio::read_all(path, file, 2ull * 1024 * 1024 * 1024)) {
        const bool present = fileio::exists(path);
        if (outError) *outError = present ? "nao foi possivel ler o arquivo" : "arquivo nao encontrado";
        return present ? Status{Errc::IoError, "nao foi possivel ler o arquivo"}
                       : Status{Errc::NotFound, "arquivo nao encontrado"};
    }
    return load_bytes(out, file.data(), file.size(), options, outReport, outError);
}

// Até o v60 o grupo nascia com a chave de motion blur desligada, e as camadas
// entravam nele com a flag ligada e sem efeito. Repete até a chave descer por
// grupos dentro de grupos (a ordem do percurso não acompanha o aninhamento).
void inherit_group_motion_blur(Project& project) {
    Timeline& tl = project.timeline();
    bool changed = true;
    for (u32 pass = 0; changed && pass < 64; ++pass) {
        changed = false;
        tl.for_each_composition([&](CompositionId, const Composition& parent) {
            if (!parent.motion_blur().enabled) return;
            parent.layers().for_each([&](LayerId, const Layer& layer) {
                if (layer.kind != LayerKind::Composition) return;
                Composition* child = tl.composition(layer.nested.composition);
                if (!child || child->motion_blur().enabled) return;
                bool flagged = false;
                child->layers().for_each([&](LayerId, const Layer& inner) { flagged |= inner.motionBlur; });
                if (!flagged) return;
                child->motion_blur() = parent.motion_blur();
                changed = true;
            });
        });
    }
}

Status ProjectSerializer::load_bytes(Project& out, const u8* fileData, usize fileSize,
                                     const LoadOptions& options,
                                     LoadReport* outReport,
                                     std::string* outError) {
    auto fail = [&](Errc code, const char* msg) -> Status {
        if (outError) *outError = msg;
        return Status{code, msg};
    };

    if (!fileData || fileSize < kFileHeaderSize) {
        return fail(Errc::CorruptData, "arquivo menor que o cabecalho");
    }

    FileHeader fh;
    decode_file_header(fileData, fh);
    if (fh.magic != FileHeader::kMagic) {
        return fail(Errc::UnsupportedFormat, "nao e um arquivo .aurea");
    }
    if (fh.minReaderVersion > FileHeader::kCurrentFormatVersion) {
        // O arquivo exige um leitor mais novo. Recusar com mensagem clara é
        // melhor do que abrir e perder silenciosamente o que esta versão não
        // entende.
        return fail(Errc::UnsupportedVersion,
                    "projeto gravado por uma versao mais nova do Aurea");
    }
    if (fh.sectionCount > 64u) {
        return fail(Errc::CorruptData, "indice de secoes invalido");
    }

    LoadReport report;

    for (u32 i = 0; i < fh.sectionCount; ++i) {
        // Aritmética sem estouro: `indexOffset`, `offset` e `size` vêm do
        // arquivo, e um u64 perto do máximo somado a qualquer coisa dá a volta
        // e passaria no teste de limite — leitura fora do buffer.
        const u64 hdrRel = static_cast<u64>(kSectionHeaderSize) * i;
        if (fh.indexOffset > fileSize || hdrRel > fileSize - fh.indexOffset
            || kSectionHeaderSize > fileSize - fh.indexOffset - hdrRel) {
            if (!options.tolerateCorruptSections) {
                return fail(Errc::CorruptData, "indice de secoes truncado");
            }
            report.partial = true;
            break;
        }
        const u64 hdrOffset = fh.indexOffset + hdrRel;

        SectionHeader sh;
        decode_section_header(fileData + hdrOffset, sh);

        if (sh.offset > fileSize || sh.size > fileSize - sh.offset) {
            report.sectionsCorrupt.push_back(sh.kind);
            report.partial = true;
            if (!options.tolerateCorruptSections) {
                return fail(Errc::CorruptData, "secao aponta para fora do arquivo");
            }
            continue;
        }

        const u8* data = fileData + sh.offset;
        const usize dataSize = static_cast<usize>(sh.size);

        // Checksum antes de interpretar. Interpretar lixo como layers pode
        // produzir handles inválidos e, a partir daí, acesso a memória errada.
        const u32 actual = crc32(data, dataSize);
        if (actual != sh.crc32) {
            report.sectionsCorrupt.push_back(sh.kind);
            report.partial = true;
            if (!options.tolerateCorruptSections) {
                return fail(Errc::ChecksumMismatch, "secao corrompida");
            }
            continue;
        }

        // Migração quando a versão da seção é antiga.
        std::vector<u8> migrated;
        const u8* effective = data;
        usize effectiveSize = dataSize;

        // Versões lidas nativamente (sem migração): 1 de toda seção e todas
        // as versões da Timeline até a extensão mais recente.
        const bool native = sh.version == 1 || (sh.kind == SectionKind::Timeline && sh.version >= 1
                                                && sh.version <= kLatestTimelineVersion);
        if (!native) {
            bool handled = false;
            for (u32 m = 0; m < g_migrationCount; ++m) {
                if (g_migrations[m].kind == sh.kind && g_migrations[m].fromVersion == sh.version) {
                    const Status s = g_migrations[m].fn(sh.kind, sh.version, data, dataSize, migrated);
                    if (!s.ok()) {
                        return fail(s.code(), "falha ao migrar secao");
                    }
                    effective = migrated.data();
                    effectiveSize = migrated.size();
                    report.sectionsMigrated.push_back(sh.kind);
                    handled = true;
                    break;
                }
            }
            if (!handled) {
                const bool known = sh.kind == SectionKind::Project || sh.kind == SectionKind::Timeline
                                || sh.kind == SectionKind::Assets;
                const u32 current = sh.kind == SectionKind::Timeline ? kLatestTimelineVersion : 1u;
                if (known && sh.version > current && !options.metadataOnly) {
                    // Seção que ESTA versão sabe ler, gravada numa versão mais
                    // nova do formato: abrir sem ela e o usuário salvar por cima
                    // apagaria a timeline. Recusa com a causa (§124).
                    return fail(Errc::UnsupportedVersion,
                                "projeto gravado por uma versao mais nova do Aurea");
                }
                // Sem caminho de migração: pular a seção e reportar. Abrir o
                // resto é melhor que recusar o arquivo inteiro, e o usuário é
                // avisado de que algo não veio.
                report.sectionsSkipped.push_back(sh.kind);
                report.partial = true;
                continue;
            }
        }

        if (options.metadataOnly && sh.kind != SectionKind::Project
            && sh.kind != SectionKind::Thumbnails) {
            report.sectionsSkipped.push_back(sh.kind);
            continue;
        }

        switch (sh.kind) {
            case SectionKind::Project:
                apply_project_section(effective, effectiveSize, out);
                break;
            case SectionKind::Timeline: {
                report.timelineVersion = sh.version;
                if (sh.version < kTimelineSectionVersion) report.olderFormat = true;
                g_readingTimelineVersion = sh.version;
                bool salvaged = false;
                const bool valid = apply_timeline_section(effective, effectiveSize, out, options.tolerateCorruptSections, &salvaged);
                g_readingTimelineVersion = kTimelineSectionVersion;
                if (salvaged) {
                    report.sectionsCorrupt.push_back(sh.kind);
                    report.partial = true;
                }
                if (!valid) {
                    report.sectionsCorrupt.push_back(sh.kind);
                    report.partial = true;
                    if (outReport) *outReport = report;
                    return fail(Errc::CorruptData, "invalid timeline data");
                }
                if (sh.version < 61) inherit_group_motion_blur(out);
                break;
            }
            case SectionKind::Assets:
                apply_assets_section(effective, effectiveSize, out);
                break;
            case SectionKind::Scene3D:
                apply_scene3d_section(effective, effectiveSize, out);
                break;
            case SectionKind::Rig3D:
                apply_rig3d_section(effective, effectiveSize, out);
                break;
            case SectionKind::SourceWindow:
                apply_source_window_section(effective, effectiveSize, out);
                break;
            case SectionKind::Plugins:
                apply_plugins_section(effective, effectiveSize, out);
                break;
            case SectionKind::Expressions:
                apply_expressions_section(effective, effectiveSize, out);
                break;
            case SectionKind::MaskRig:
                apply_mask_rig_section(effective, effectiveSize, out);
                break;
            case SectionKind::VectorTree:
                apply_vector_tree_section(effective, effectiveSize, out);
                break;
            case SectionKind::MotionSculpt:
                apply_motion_sculpt_section(effective, effectiveSize, out);
                break;
            case SectionKind::CameraTargets:
                if (sh.version == 1) apply_camera_targets_section(effective, effectiveSize, out);
                else report.sectionsSkipped.push_back(sh.kind);
                break;
            case SectionKind::FreeEase:
                if (sh.version == 1) apply_free_ease_section(effective, effectiveSize, out);
                else report.sectionsSkipped.push_back(sh.kind);
                break;
            case SectionKind::TextMotion:
                if (sh.version == 1) apply_text_motion_section(effective, effectiveSize, out);
                else report.sectionsSkipped.push_back(sh.kind);
                break;
            case SectionKind::CounterCurve:
                if (sh.version == 1) apply_counter_curve_section(effective, effectiveSize, out);
                else report.sectionsSkipped.push_back(sh.kind);
                break;
            case SectionKind::PuppetRig:
                if (sh.version == 1) apply_puppet_rig_section(effective, effectiveSize, out);
                else report.sectionsSkipped.push_back(sh.kind);
                break;
            case SectionKind::Deformers:
                if (sh.version == 1) apply_deformers_section(effective, effectiveSize, out);
                else report.sectionsSkipped.push_back(sh.kind);
                break;
            case SectionKind::Bones2D:
                if (sh.version == 1) apply_bones2d_section(effective, effectiveSize, out);
                else report.sectionsSkipped.push_back(sh.kind);
                break;
            case SectionKind::AudioClean:
                if (sh.version == 1) apply_audio_clean_section(effective, effectiveSize, out);
                else report.sectionsSkipped.push_back(sh.kind);
                break;
            case SectionKind::Mockups:
                if (sh.version == 1) apply_mockups_section(effective, effectiveSize, out);
                else report.sectionsSkipped.push_back(sh.kind);
                break;
            case SectionKind::PrecompControls:
                if (sh.version == 1) apply_precomp_controls_section(effective, effectiveSize, out);
                else report.sectionsSkipped.push_back(sh.kind);
                break;
            default:
                // Seções que esta versão não grava ainda. Se aparecerem, foram
                // gravadas por outra versão — pular e registrar é honesto.
                report.sectionsSkipped.push_back(sh.kind);
                break;
        }
        report.sectionsRead.push_back(sh.kind);
    }

    if (report.sectionsRead.empty()) {
        return fail(Errc::CorruptData, "nenhuma secao legivel no arquivo");
    }
    if (report.partial) {
        report.warning = "o projeto abriu com partes faltando";
    }
    if (!report.sectionsMigrated.empty()) report.olderFormat = true;
    retire_legacy_edit(out);

    out.mark_clean();
    if (outReport) *outReport = report;
    return OkStatus;
}

Status ProjectSerializer::peek(const std::string& path, FileHeader& outHeader,
                               std::vector<SectionHeader>& outSections,
                               std::string* outError) {
    std::vector<u8> head;
    std::FILE* f = std::fopen(path.c_str(), "rb");
    if (!f) {
        if (outError) *outError = "arquivo nao encontrado";
        return Errc::NotFound;
    }

    // Lê só o suficiente para o cabeçalho e o índice: 64 bytes + 64 * 40 bytes.
    head.resize(kFileHeaderSize + kSectionHeaderSize * 64u);
    const usize read = std::fread(head.data(), 1, head.size(), f);
    std::fclose(f);

    // O magic é checado ANTES do tamanho quando há bytes suficientes para ele.
    // A diferença de diagnóstico importa: "não é um arquivo .aurea" e "arquivo
    // truncado" levam a ações diferentes de quem recebeu o erro — um é escolher
    // outro arquivo, o outro é baixar de novo.
    if (read >= 4) {
        u32 magic = 0;
        std::memcpy(&magic, head.data(), 4);
        if (magic != FileHeader::kMagic) {
            if (outError) *outError = "nao e um arquivo .aurea";
            return Errc::UnsupportedFormat;
        }
    }
    if (read < kFileHeaderSize) {
        if (outError) *outError = "arquivo truncado";
        return Errc::CorruptData;
    }

    decode_file_header(head.data(), outHeader);
    if (outHeader.magic != FileHeader::kMagic) {
        if (outError) *outError = "nao e um arquivo .aurea";
        return Errc::UnsupportedFormat;
    }

    outSections.clear();
    const u32 count = outHeader.sectionCount < 64u ? outHeader.sectionCount : 64u;
    for (u32 i = 0; i < count; ++i) {
        // Sem estouro: `indexOffset` vem do arquivo (ver load_bytes).
        const u64 rel = static_cast<u64>(kSectionHeaderSize) * i;
        if (outHeader.indexOffset > read || rel > read - outHeader.indexOffset
            || kSectionHeaderSize > read - outHeader.indexOffset - rel) break;
        const u64 off = outHeader.indexOffset + rel;
        SectionHeader sh;
        decode_section_header(head.data() + off, sh);
        outSections.push_back(sh);
    }
    return OkStatus;
}

// -----------------------------------------------------------------------------
// Journal de comandos (autosave incremental)
//
// Formato: um cabeçalho com a contagem, seguido pelos comandos crus e pelo
// blob de strings. É append-only: cada gravação acrescenta um bloco novo, e a
// leitura concatena todos. Uma queda no meio deixa um bloco truncado, e o
// leitor para ali — os blocos anteriores continuam válidos.
// -----------------------------------------------------------------------------
namespace {

struct JournalBlockHeader {
    static constexpr u32 kMagic = 0x4A524E4C;   // 'JRNL'
    u32 magic = kMagic;
    u32 version = 1;
    u32 commandCount = 0;
    u32 stringBlobSize = 0;
    u64 commandsCrc = 0;
};

} // namespace

Status ProjectSerializer::append_journal(const std::string& journalPath,
                                         const Command* commands, u32 count,
                                         const char* stringBlob, u32 stringBlobSize) {
    if (journalPath.empty()) return Errc::InvalidArgument;
    if (!commands || count == 0) return OkStatus;

    std::FILE* f = std::fopen(journalPath.c_str(), "ab");
    if (!f) return Errc::IoError;

    JournalBlockHeader h;
    h.commandCount = count;
    h.stringBlobSize = stringBlobSize;
    h.commandsCrc = content_hash(commands, sizeof(Command) * count);

    // Cada escrita é checada: disco cheio no meio deixa um bloco truncado que
    // o leitor descarta, mas quem chamou precisa saber que o autosave falhou.
    bool ok = std::fwrite(&h, sizeof(h), 1, f) == 1;
    ok = ok && std::fwrite(commands, sizeof(Command), count, f) == count;
    if (ok && stringBlob && stringBlobSize) ok = std::fwrite(stringBlob, 1, stringBlobSize, f) == stringBlobSize;
    ok = ok && std::fflush(f) == 0;
    const int err = ok ? 0 : errno;
    ok = (std::fclose(f) == 0) && ok;
    if (!ok) return err == ENOSPC ? Status{Errc::StorageFull, "armazenamento cheio"} : Status{Errc::IoError};
    return OkStatus;
}

Status ProjectSerializer::read_journal(const std::string& journalPath,
                                       std::vector<Command>& outCommands) {
    outCommands.clear();
    if (journalPath.empty()) return Errc::NotFound;

    std::vector<u8> bytes;
    if (!fileio::read_all(journalPath, bytes, 512ull * 1024 * 1024)) return Errc::NotFound;

    // Lido da memória: as contagens do cabeçalho são checadas contra o que
    // SOBROU do arquivo antes de qualquer alocação — um bloco corrompido
    // declarando 4 GB de strings não pode virar um `vector` de 4 GB.
    usize pos = 0;
    while (bytes.size() - pos >= sizeof(JournalBlockHeader)) {
        JournalBlockHeader h;
        std::memcpy(&h, bytes.data() + pos, sizeof(h));
        pos += sizeof(h);
        if (h.magic != JournalBlockHeader::kMagic) break;
        const usize remaining = bytes.size() - pos;
        const u64 cmdBytes = static_cast<u64>(h.commandCount) * sizeof(Command);
        if (cmdBytes > remaining || h.stringBlobSize > remaining - cmdBytes) break;   // bloco truncado

        std::vector<Command> block(h.commandCount);
        if (cmdBytes) std::memcpy(block.data(), bytes.data() + pos, static_cast<usize>(cmdBytes));
        pos += static_cast<usize>(cmdBytes) + h.stringBlobSize;

        // Checksum por bloco: um bloco corrompido é descartado sozinho, sem
        // invalidar os anteriores. É o que faz a recuperação funcionar mesmo
        // quando a queda aconteceu exatamente no meio da última gravação.
        if (content_hash(block.data(), sizeof(Command) * block.size()) != h.commandsCrc) {
            break;
        }

        outCommands.insert(outCommands.end(), block.begin(), block.end());
    }

    return outCommands.empty() ? Status{Errc::NotFound, "journal vazio"} : Status{OkStatus};
}

void ProjectSerializer::register_migration(SectionKind kind, u32 fromVersion,
                                           SectionMigrationFn fn) noexcept {
    if (!fn || g_migrationCount >= 32) return;
    g_migrations[g_migrationCount++] = MigrationEntry{kind, fromVersion, fn};
}

} // namespace aurea
